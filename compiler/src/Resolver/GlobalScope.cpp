// GlobalScope's own methods (resolver.hpp), over GlobalScope::Impl (GlobalScopeImpl.hpp): a translation unit of its
// own since 2026-11-05 (resolver.cpp split, stage 2), moved without a change.
#include "GlobalScopeImpl.hpp"
#include "Parallel.hpp"

namespace
{
  std::mutex programNumbersMutex;
  bool programNumbersTaken[std::size(instanceAskers)] = {};
}

void noteAskers(uint8_t program, Dependencies* unit, const DependencyList& part)
{
  InstanceAskers* index = instanceAskers[program].load(std::memory_order_acquire);
  if (!index)
    return;
  for (uint64_t u : part.uses)
    if (const auto [kind, what] = unpackedUse(u); kind == USE_Instance || kind == USE_ClassInstance)
      index->note(unit, kind, what);
}

GlobalScope::GlobalScope(SymbolTable& symbols) : impl(new Impl(symbols))
{
  impl->outer = this;
  // A number no other GlobalScope alive has (Dependencies::program); 0, none, when 255 are (whatever needs the index of
  // instances' askers then makes it anew, for itself: indexAskers).
  std::lock_guard numbers(programNumbersMutex);
  for (uint32_t n = 1; n < std::size(instanceAskers) && !impl->program; ++n)
    if (!programNumbersTaken[n])
    {
      programNumbersTaken[n] = true;
      impl->program = uint8_t(n);
    }
  std::lock_guard lock(membersOutsideMutex);
  membersOutsideSink = &impl->membersReadOutside;
  enumsLaidOutSink = &impl->enumsReadByLayouts;
}

GlobalScope::~GlobalScope()
{
  Impl::instanceGeneration.fetch_add(1, std::memory_order_acq_rel); // (another GlobalScope's records may get these addresses)
  if (impl->program)
  {
    instanceAskers[impl->program].store(nullptr, std::memory_order_release);
    std::lock_guard numbers(programNumbersMutex);
    programNumbersTaken[impl->program] = false;
  }
  {
    std::lock_guard lock(membersOutsideMutex);
    if (membersOutsideSink == &impl->membersReadOutside)
      membersOutsideSink = nullptr;
    if (enumsLaidOutSink == &impl->enumsReadByLayouts)
      enumsLaidOutSink = nullptr;
  }
  delete impl;
}

void GlobalScope::indexImported(ParsedFile& file, size_t from, size_t to)
{
  for (size_t i = from; i < std::min<size_t>(to, file.decls.size()); ++i)
    impl->indexDecl(file.decls[i], &impl->root);
}

void GlobalScope::indexFile(ParsedFile& file, size_t count)
{
  // A file's private names (design.md 15) are a scope of their own, the file's view of the global scope, which the
  // lookups made for the file reach first (ParsedFile::privateScope); every other declaration is global.
  // A scoped library's file (design.md 16) is as if its top level were in a namespace of the
  // library's name, which its top-level declarations get for their parent: the library's names are
  // NAME::name to everyone else, and bare inside it.
  Scope* top = &impl->root;
  if (file.libraryScope != UINT32_MAX)
  {
    if (!file.libraryNamespace)
    {
      NamespaceDecl* ns = file.arena.make<NamespaceDecl>();
      ns->kind = NodeKind::NamespaceDecl;
      ns->token = 0;
      ns->file = &file;
      ns->name = file.libraryScope;
      NamePart* part = file.arena.make<NamePart>();
      part->symbol = file.libraryScope;
      ns->nested.parts.data = part;
      ns->nested.parts.count = 1;
      file.libraryNamespace = ns;
    }
    NamespaceDecl* ns = file.libraryNamespace;
    ns->decls = file.decls;
    for (Decl* d : file.decls)
      d->parent = ns;
    bool made = false;
    top = impl->root.getOrCreateNamespaceWith(file.libraryScope, [&](Scope*) -> Decl* { return made = true, ns; });
    ns->ownScope = top;
    std::lock_guard lock(impl->deferredMutex);
    if (made)
      impl->namespaces.push_back(top);
    if (!top->library)
    {
      top->library = true; // (whichever namespace of the name came first: the program's is an error, topLevelClashes)
      impl->libraryScopes.push_back(top);
    }
    if (file.isLibrary)
      impl->stdScope = top;
  }
  else
  {
    if (!file.library.empty())
    {
      uint32_t name = impl->symbols.intern(file.library);
      std::lock_guard lock(impl->deferredMutex);
      impl->unscopedLibraries.insert(name);
    }
    std::vector<NamespaceDecl*> blocks;
    for (Decl* d : file.decls)
      if (d->kind == NodeKind::NamespaceDecl && static_cast<NamespaceDecl*>(d)->name != UINT32_MAX)
        blocks.push_back(static_cast<NamespaceDecl*>(d));
    if (!blocks.empty())
    {
      std::lock_guard lock(impl->deferredMutex);
      impl->programNamespaces.insert(impl->programNamespaces.end(), blocks.begin(), blocks.end());
    }
  }
  file.namespaceViews.clear();
  file.namespacePrivateScopes.clear();
  file.privateScope = new Scope(ScopeKind::Namespace, top, nullptr, 1);
  file.privateScope->privateTo = &file;
  if (file.libraryNamespace)
    file.libraryNamespace->view = file.privateScope;
  if (std::any_of(file.decls.begin(), file.decls.end(), [](const Decl* d) { return d->filePrivate; }))
  {
    std::lock_guard lock(impl->deferredMutex);
    impl->privateScopes.push_back({&file, file.privateScope});
  }
  // Its package's and its library's names (design.md 15) are the scopes of those audiences' names, which their files' lookups
  // see after their own private ones.
  file.audience = impl->audienceOf(file);
  for (ParsedFile::AudienceList& list : file.audienceLists)
    list.audience = nullptr; // (a file indexed again, by another program)
  for (Decl* d : Span<Decl*>{file.decls.data, uint32_t(std::min<size_t>(count, file.decls.size()))})
    impl->indexDecl(d, d->filePrivate ? file.privateScope : d->audience ? impl->audienceScopeMade(impl->audienceMade(d, top), top) : top);
  if (!file.audienceLists.empty())
  {
    // (a list on a class's label hides no name: no scope)
    for (size_t i = 0; i < file.audienceLists.size(); ++i)
      if (const Decl* in = file.audienceLists[i].in; in && in->kind == NodeKind::ClassDecl)
        impl->listAudienceMade(file, uint16_t(i + 1), nullptr);
    std::lock_guard lock(impl->deferredMutex);
    impl->listFiles.push_back(&file);
  }
  if (!file.absentDecls.empty())
  {
    // The namespace-scope declarations a false `when` dropped (design.md 19): names lookups stop at.
    std::lock_guard lock(impl->deferredMutex);
    for (Decl* a : file.absentDecls)
      if (uint32_t symbol = impl->absentName(a); symbol != UINT32_MAX)
      {
        Scope* in = a->parent && a->parent->kind == NodeKind::NamespaceDecl && a->parent->ownScope ? a->parent->ownScope : top;
        in->absent.emplace(symbol, a);
      }
  }
  if (!file.castCandidates.empty())
  {
    std::lock_guard lock(impl->deferredMutex);
    impl->castFiles.push_back(&file);
  }
  if (!file.templateLambdas.empty() || !file.typedLambdas.empty())
  {
    std::lock_guard lock(impl->deferredMutex);
    impl->lambdaFiles.push_back(&file);
  }
  if (!file.splitDefaults.empty())
  {
    std::lock_guard lock(impl->deferredMutex);
    impl->splitDefaultFiles.push_back(&file);
  }
  if (!file.elaboratedNames.empty())
  {
    std::lock_guard lock(impl->deferredMutex);
    impl->elaboratedFiles.push_back(&file);
  }
  if (!file.tagNames.empty())
  {
    std::lock_guard lock(impl->deferredMutex);
    impl->importedTags.insert(file.tagNames.begin(), file.tagNames.end());
  }
}

void GlobalScope::unindexFile(const ParsedFile& file)
{
  auto ofFile = [&](const auto& listed) { return listed.first == &file; };
  std::erase_if(impl->privateScopes, ofFile);
  std::erase_if(impl->namespacePrivateScopes, ofFile);
}

// Whether class c, defined outside the class template it is a member of (qualifier: its name's, as written, found to be
// the class scope `in`), has the template's header and none of its own: `template<typename Value> class
// SparseArray<Value>::IndexValue { ... }` (re2's sparse_array.h), whose qualifier gives the header's parameters in order
// as the template's arguments. Such a class is each instance's member class, as one defined inside the template, its body
// naming the template's parameters by the header's names (Scope::headerParams; until 2026-12-23 one with other names than
// the template's, Eigen's MappedSuperNodalMatrix<Scalar, StorageIndex>::InnerIterator of `template <typename Scalar_,
// typename StorageIndex_>`, was kept as written); its header kept, it was a member template of parameters of its own, and
// `IndexValue` without arguments (the template's `PODArray<IndexValue> dense_;`) a type nothing makes, which only codegen
// said. A member template's (`template<class T> template<class U> class A<T>::B`: more parameters than the qualifier's
// arguments) and a specialisation's (`template<> class A<int>::B`) are kept as written.
// outer: the template parameters of the class scope's instances (effectiveParams).
static bool headerIsEnclosingTemplates(const ClassDecl* c, const QualifiedName& qualifier, const Scope* in, Span<Decl*> outer)
{
  if (c->templateParams.empty() || (c->flags & DF_Specialization) || !in || in->kind != ScopeKind::Class || !in->owner ||
      in->owner->kind != NodeKind::ClassDecl || outer.size() != c->templateParams.size())
    return false;
  size_t i = 0;
  for (const NamePart& part : qualifier.parts)
    for (Node* a : part.templateArgs)
    {
      const bool pack = a && a->kind == NodeKind::PackType; // (`Ts...` of `template<typename... Ts> struct Row<Ts...>::Cell`)
      if (pack)
        a = static_cast<PackType*>(a)->pattern;
      const QualifiedName* written = !a                                ? nullptr
                                     : a->kind == NodeKind::NamedType ? &static_cast<NamedType*>(a)->name
                                     : a->kind == NodeKind::NameExpr  ? &static_cast<NameExpr*>(a)->name
                                                                      : nullptr;
      if (i >= c->templateParams.size() || !written || written->parts.size() != 1 || written->parts[0].hasTemplateArgs ||
          c->templateParams[i]->kind != NodeKind::TemplateParamDecl || outer[i]->kind != NodeKind::TemplateParamDecl)
        return false;
      auto* own = static_cast<const TemplateParamDecl*>(c->templateParams[i]);
      auto* theirs = static_cast<const TemplateParamDecl*>(outer[i]);
      if (written->parts[0].symbol != own->name || own->isType != theirs->isType || own->isPack != pack || theirs->isPack != pack)
        return false;
      ++i;
    }
  return i == c->templateParams.size();
}

// Whether class c, defined outside the partial specialization it is a member of (`template <typename A> class
// Evaluator<Block<A>, Sparse>::Iterator { ... }`), has the specialization's header and none of its own: its parameters, in
// order, of the same kinds (outer: effectiveParams of the specialization). Such a class is each instance's
// member class, as one written inside the specialization is (headerIsEnclosingTemplates, the primary's).
static bool headerIsSpecializations(const ClassDecl* c, Span<Decl*> outer)
{
  if (c->templateParams.empty() || outer.size() != c->templateParams.size())
    return false;
  for (size_t i = 0; i < outer.size(); ++i)
  {
    if (!c->templateParams[i] || !outer[i] || c->templateParams[i]->kind != NodeKind::TemplateParamDecl ||
        outer[i]->kind != NodeKind::TemplateParamDecl)
      return false;
    auto* own = static_cast<const TemplateParamDecl*>(c->templateParams[i]);
    auto* theirs = static_cast<const TemplateParamDecl*>(outer[i]);
    if (own->isType != theirs->isType || own->isPack != theirs->isPack)
      return false;
  }
  return true;
}

void GlobalScope::finishIndex(unsigned threads)
{
  // The index phase appended to these from several threads: in declaration order, what follows
  // is the same in every run.
  auto byDecl = [](const auto& a, const auto& b) { return Impl::declaredBefore(a.first, b.first); };
  std::stable_sort(impl->deferredQualified.begin(), impl->deferredQualified.end(), byDecl);
  std::stable_sort(impl->deferredFunctions.begin(), impl->deferredFunctions.end(), byDecl);
  std::stable_sort(impl->deferredVariables.begin(), impl->deferredVariables.end(), byDecl);
  impl->noteListedNames();
  if (impl->anyAudience.load(std::memory_order_relaxed))
    impl->specializationsToTheirAudience();
  // The entries in declaration order before the qualified definitions below are looked up, as a lookup takes a name's
  // first entry (with several threads indexing, the first to arrive; a qualified class defined in a class template's
  // partial specialization went to that one: a name in its body found that entry's member in one run and nothing in the
  // next, kpp's check of Blender's conversion, Eigen's SparseBlock).
  auto joined = [](const std::vector<std::vector<Scope*>>& parts)
  {
    std::vector<Scope*> all;
    for (const std::vector<Scope*>& part : parts)
      all.insert(all.end(), part.begin(), part.end());
    return all;
  };
  auto inOrder = [&] // (gives the namespaces with using-directives)
  {
    auto ofName = [](std::vector<Scope*>&, Scope*, uint32_t, std::vector<Entry>& entries) { Impl::putInOrder(entries); };
    auto ofScope = [&](std::vector<Scope*>& nominating, Scope* s)
    {
      impl->sortRelations(s);
      if (s->kind == ScopeKind::Namespace && !s->usingDirectives.empty())
        nominating.push_back(s);
    };
    return joined(impl->walkScopes<std::vector<Scope*>>(impl->programScopes(), threads, false, ofName, ofScope));
  };
  impl->resolveUsingDirectives(inOrder());
  // `struct A::B { ... }`: resolve A, then index B inside it. Repeat for nested chains.
  for (int round = 0; round < 4 && !impl->deferredQualified.empty(); ++round)
  {
    std::vector<std::pair<Decl*, Scope*>> pending;
    pending.swap(impl->deferredQualified);
    for (auto& [d, context] : pending)
    {
      std::optional<Impl::PlacedBy> place(std::in_place, *impl);
      const LocalStack ofDefinition(d);
      const QualifiedName& name = d->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(d)->name
                                                                 : static_cast<EnumDecl*>(d)->name;
      QualifiedName qualifier = name;
      qualifier.parts.count -= 1;
      Lookup l = impl->lookupQualified(qualifier, context, &ofDefinition, 0);
      if (!l.scope || impl->qualifiedByTwo(l, name, context, ofDefinition))
      {
        impl->deferredQualified.push_back({d, context});
        continue;
      }
      // A member class of a partial specialization (`template <typename A> class Evaluator<Block<A>, Sparse>::Iterator`,
      // Eigen's unary_evaluator<Block<...>, IteratorBased>::OuterVectorInnerIterator): the specialization the qualifier's
      // arguments write, as an out-of-line member function's (attachOutOfLine). The name alone finds the template's first
      // entry with a scope, another specialization.
      bool ofPartial = false;
      if (d->kind == NodeKind::ClassDecl && !d->templateParams.empty() && !(d->flags & DF_Specialization) && l.overloads &&
          qualifier.last().hasTemplateArgs)
      {
        bool tied = false;
        if (Scope* partial = impl->partialSpecializationScope(qualifier, l, context, d, &tied))
        {
          l.scope = partial;
          ofPartial = true;
        }
        else if (tied)
        {
          impl->reportTiedSpecializations(d, name);
          continue;
        }
        else if (l.scope->owner && l.scope->owner->kind == NodeKind::ClassDecl && (l.scope->owner->flags & DF_Specialization) &&
                 !l.scope->owner->templateParams.empty())
        {
          // Its arguments match no partial specialization: the primary's member, when they are the primary's parameters.
          Decl* primary = Impl::primaryOf(*l.overloads);
          auto* c = static_cast<ClassDecl*>(d);
          if (primary && primary->ownScope &&
              headerIsEnclosingTemplates(c, qualifier, primary->ownScope, Impl::effectiveParams(primary)))
            l.scope = primary->ownScope;
          else
          {
            if (d->file && !d->file->isLibrary && !d->file->isImported)
              impl->reportCheckerError(d->file, d->token,
                                       "the definition of " + std::string(impl->symbols.name(name.last().symbol)) +
                                           " names no partial specialization of " +
                                           std::string(impl->symbols.name(qualifier.last().symbol)) +
                                           " whose parameters and arguments are its own");
            continue;
          }
        }
      }
      // `template<> struct Outer<f64>::Plain { ... }`, `template<> template<> struct Outer<f64>::Inner<i32> { ... }`: that one
      // instance's of Outer. Until 2026-12-22 the first was ignored and the second every Outer's, silently.
      if (d->kind == NodeKind::ClassDecl && impl->ofOneInstance(d, qualifier, l.scope))
      {
        if (d->file && !d->file->isLibrary && !d->file->isImported)
          impl->reportCheckerError(d->file, d->token, "kpp does not support a specialization of " + std::string(impl->symbols.name(name.last().symbol)) +
                                                        " for one instance of " + std::string(impl->symbols.name(qualifier.last().symbol)) + " yet");
        continue;
      }
      Impl::PlacedBy::in(place, l.scope);
      // Re-index as a simple name inside the found scope.
      QualifiedName simple;
      simple.parts.data = name.parts.data + (name.parts.size() - 1);
      simple.parts.count = 1;
      if (d->kind == NodeKind::ClassDecl)
        static_cast<ClassDecl*>(d)->name = simple;
      else
        static_cast<EnumDecl*>(d)->name = simple;
      // Declared where it is found: `class First::Resolver` is First's (its names and its members' are
      // First::Resolver's, a second class's Resolver another), as written inside First.
      Impl::declaredIn(d, l.scope);
      Span<Decl*> outer = l.scope->owner ? Impl::effectiveParams(l.scope->owner) : Span<Decl*>{};
      Span<Decl*> header;
      if (d->kind == NodeKind::ClassDecl && l.scope->owner &&
          (ofPartial ? headerIsSpecializations(static_cast<ClassDecl*>(d), outer)
                     : headerIsEnclosingTemplates(static_cast<ClassDecl*>(d), qualifier, l.scope, outer)))
      {
        header = d->templateParams;
        d->templateParams = {};
        d->isTemplate = false;
      }
      impl->indexDecl(d, l.scope);
      if (d->ownScope && !Impl::sameNames(header, outer))
      {
        d->ownScope->headerParams = header;
        impl->anyHeaderParams = true;
      }
    }
  }
  // A qualified definition whose scope nothing declares (`template<> struct fmt::formatter<Label> { ... }` without fmt,
  // `struct Missing::Inner { ... }`) is an error naming the first part of its qualifier that names no scope. Until
  // 2026-12-01 it stayed unattached and unreported: a partial specialization's went silently, and code generation stopped
  // at a member function's body ("fatal: unknown exception").
  for (auto& [d, context] : impl->deferredQualified)
  {
    if (!d->file || d->file->isLibrary || d->file->isImported)
      continue;
    const LocalStack ofDefinition(d);
    const QualifiedName& name = d->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(d)->name : static_cast<EnumDecl*>(d)->name;
    if (impl->reportTwoQualifiers(d, name, context, ofDefinition))
      continue;
    std::string written = name.global ? "::" : "";
    for (uint32_t k = 0; k < name.parts.size(); ++k)
      written += (k ? "::" : "") + std::string(name.parts[k].symbol != UINT32_MAX ? impl->symbols.name(name.parts[k].symbol) : "");
    QualifiedName prefix = name;
    std::string spelled = name.global ? "::" : "";
    for (uint32_t k = 1; k < name.parts.size(); ++k)
    {
      prefix.parts.count = k;
      spelled += (k > 1 ? "::" : "") + std::string(name.parts[k - 1].symbol != UINT32_MAX ? impl->symbols.name(name.parts[k - 1].symbol) : "");
      if (!impl->lookupQualified(prefix, context, &ofDefinition, 0).scope)
      {
        impl->reportCheckerError(d->file, d->token, "'" + spelled + "' is not declared (a definition of " + written + " names it as its scope)");
        break;
      }
    }
  }
  // `template<Kind K>` is a constant parameter of the type Kind, or a type parameter constrained by the concept Kind
  // (classifyTemplateParam): told apart here, before the out-of-line definitions below convert the first types, with the
  // names in declaration order (what a lookup finds does not depend on which thread indexed a name first), and again
  // below for what they index. Until 2026-12-02 it was told only below: the member `template <> i32
  // Registry<StationID>::count()` converted `using StationID = ID<u16, struct StationTag, 65535, 65535>;` while ID's `T
  // TEnd` was a type parameter, so its arguments stayed int 65535 (normalizeValueArgs converts a constant parameter's
  // only), the alias kept that instance, and `ID<u16, StationTag, 65535, 65535>` written elsewhere was another class
  // (u16 65535): a parameter of StationID's type took no StationID, and Registry<StationID>'s specialization was not the
  // one an instance written so used, silently (OpenTTD's `using AirportClassID = PoolID<uint8_t, struct AirportClassIDTag,
  // 16, UINT8_MAX>;`, whose NewGRFClass<AirportSpec, AirportClassID> newgrf_airport.cpp's `template <> void
  // AirportClass::InsertDefaults()` specializes, failed its static_assert of std::isBaseOf<NewGRFSpecBase<Tindex>, Tspec>).
  std::sort(impl->privateScopes.begin(), impl->privateScopes.end(), [](const auto& a, const auto& b) { return a.first->index < b.first->index; });
  // (an inline namespace's private names, whose namespace another file's block made inline after the index made them:
  // linked now; then a file's in the order its index made them)
  for (size_t i = 0; i < impl->namespacePrivateScopes.size(); ++i)
  {
    auto [file, own] = impl->namespacePrivateScopes[i];
    impl->linkInlinePrivate(const_cast<ParsedFile&>(*file), own);
  }
  std::stable_sort(impl->namespacePrivateScopes.begin(), impl->namespacePrivateScopes.end(),
                   [](const auto& a, const auto& b) { return a.first->index < b.first->index; });
  // (an audience's names in an inline namespace likewise; then the audiences' scopes by audience, then by namespace)
  for (size_t i = 0; i < impl->audienceScopes.size(); ++i)
  {
    auto [audience, own] = impl->audienceScopes[i];
    impl->linkInlineAudience(audience, own);
  }
  auto placeOf = [](const Scope* s)
  {
    const Decl* o = s->parent ? s->parent->owner : nullptr;
    return std::make_tuple(o ? 1 : 0, o && o->file ? o->file->index : 0u, o ? o->token : 0u);
  };
  auto orderOf = [&](const std::pair<const Audience*, Scope*>& a)
  {
    const Audience& audience = *a.first; // (packages, libraries, then the lists of each file)
    return std::make_tuple(audience.listIn ? 2 + audience.listIn->index : uint32_t(audience.library), uint32_t(audience.list), std::string_view(audience.name),
                           std::string_view(audience.root), placeOf(a.second));
  };
  std::sort(impl->audienceScopes.begin(), impl->audienceScopes.end(), [&](const auto& a, const auto& b) { return orderOf(a) < orderOf(b); });
  inOrder();
  impl->collectTemplateParamNames(threads);
  for (auto& [f, context] : impl->deferredFunctions)
    impl->noteOpenParams(f->templateParams, impl->lexicalScopeOf(f));
  for (auto& [v, context] : impl->deferredVariables)
    impl->noteOpenParams(v->templateParams, context);
  impl->classifyOpenParams();
  // Attach out-of-line member function definitions to their class scope.
  std::vector<FunctionDecl*> attached; // to a class: each must match a declaration (checked below)
  std::vector<std::pair<FunctionDecl*, Scope*>> ownerless;
  impl->attachOutOfLine(attached, ownerless);
  // `const Style Widget::style(base, Mode::Plain);`: a static data member's definition when base and Mode::Plain are
  // variables (its arguments looked up in the class first, [basic.lookup.unqual]).
  std::stable_sort(impl->memberObjectCandidates.begin(), impl->memberObjectCandidates.end(), byDecl);
  for (auto& [f, context] : impl->memberObjectCandidates)
  {
    const LocalStack ofDefinition(f);
    QualifiedName qualifier = f->name;
    qualifier.parts.count -= 1;
    Lookup l = impl->lookupQualified(qualifier, context, &ofDefinition, 0);
    if (VariableDecl* v = impl->objectFromFunctionDeclaration(f, context, l.scope && l.scope->kind == ScopeKind::Class ? l.scope : nullptr))
      impl->deferredVariables.push_back({v, context});
  }
  if (!impl->memberObjectCandidates.empty())
    std::stable_sort(impl->deferredVariables.begin(), impl->deferredVariables.end(), byDecl);
  impl->memberObjectCandidates.clear();
  // Attach out-of-line static data member definitions to the declarations in their classes.
  std::vector<std::pair<VariableDecl*, Scope*>> templateVariables; // (their template parameters classified below)
  std::vector<std::pair<VariableDecl*, Scope*>> ownerlessVariables;
  std::vector<std::pair<VariableDecl*, Decl*>> undeclaredMembers; // of a class or an enum that declares no variable of the name
  std::map<std::pair<const Decl*, const Ty*>, VariableDecl*> membersDefined; // (by the declaration, and the instance that one is for)
  for (auto& [v, context] : impl->deferredVariables)
  {
    std::optional<Impl::PlacedBy> place(std::in_place, *impl);
    if (!v->templateParams.empty())
      templateVariables.emplace_back(v, context);
    QualifiedName qualifier = v->name;
    qualifier.parts.count -= 1;
    LocalStack params(v);
    for (Decl* p : v->templateParams)
      params.push(static_cast<TemplateParamDecl*>(p)->name, p);
    Lookup l;
    if (qualifier.parts.empty())
      l.scope = &impl->root; // (`const auto ::limit = 7;`: namesTheGlobal)
    else
      l = impl->lookupQualified(qualifier, context, &params, 0);
    if (impl->qualifiedByTwo(l, v->name, context, params)) // (neither's member; until 2026-12-29 one's, silently)
    {
      ownerlessVariables.emplace_back(v, context);
      continue;
    }
    // `int Flag<true>::counter = 100;`, `template<class T> int Box<T*>::made = 20;`: the specialisation's member, or that of a
    // class nested in it, never the primary's (its initializer reads that one's members too: declContextFor, the walk)
    if (!l.scope || l.scope->kind == ScopeKind::Class)
    {
      bool tied = false;
      if (Scope* special = impl->specializationScope(qualifier, l, context, &params, v, v->file, v->token, &tied))
        l.scope = impl->specializationMembers[v] = special;
      else if (Scope* partial = l.scope ? impl->partialSpecializationMembers(v, v->name, l.scope) : nullptr)
        l.scope = impl->specializationMembers[v] = partial;
      if (tied)
        impl->reportTiedSpecializations(v, v->name);
    }
    Impl::PlacedBy::in(place, l.scope);
    if (l.scope)
      impl->checkDefinedAround(v, v->name, context, l.scope);
    // (a kpp enum's static data member too, `const std::Array<Dir, 2> Dir::vertical = {...};`: until 2026-11-11 the definition was
    // another variable, and the member read zeros, silently)
    // `template<> constexpr i32 Plain::rank<f64> = 3;`, `template<typename T> constexpr i32 Plain::rank<T*> = 5;`: a
    // specialization of a static data member template, the same as written in its class. Until 2026-12-22 it was the template's
    // definition, whose value no instance took: each had the primary's, silently.
    if (const std::vector<Entry>* entries = l.scope && l.scope->kind == ScopeKind::Class && v->name.last().hasTemplateArgs
                                              ? l.scope->find(v->name.last().symbol) : nullptr;
        entries && std::any_of(entries->begin(), entries->end(), [](const Entry& e)
        {
          return e.decl && e.decl->kind == NodeKind::VariableDecl && !e.decl->templateParams.empty();
        }))
    {
      const std::string name(impl->symbols.name(v->name.last().symbol));
      const std::string of(impl->symbols.name(qualifier.last().symbol));
      if (l.scope->owner && !Impl::effectiveParams(l.scope->owner).empty())
      {
        if (v->file && !v->file->isLibrary && !v->file->isImported)
          impl->reportCheckerError(v->file, v->token,
                                   impl->ofOneInstance(v, qualifier, l.scope)
                                     ? "kpp does not support a specialization of " + name + " for one instance of " + of + " yet"
                                     : "kpp does not support a specialization of " + name + " outside the class template " + of + " yet: write it in the class");
        continue;
      }
      QualifiedName simple;
      simple.parts.data = v->name.parts.data + (v->name.parts.size() - 1);
      simple.parts.count = 1;
      v->name = simple;
      v->flags |= DF_Static;
      Impl::declaredIn(v, l.scope);
      impl->indexDecl(v, l.scope);
      continue;
    }
    if (l.scope && (l.scope->kind == ScopeKind::Class || l.scope->kind == ScopeKind::Enum))
    {
      // `template<> const uint32_t ElectricNetworkStatistics::smoothingTicks = 0;` (an instance of
      // a class template, through an alias or with its arguments): that instance's definition
      // only, not the template's, which every other instance keeps (variableDefinitionFor).
      const Ty* written = nullptr;
      if ((v->flags & DF_Specialization) && v->templateParams.empty() && l.scope->owner && !Impl::effectiveParams(l.scope->owner).empty())
      {
        Impl::TokenScope tokenScope(v->file ? v->file->tokens : nullptr, v->file ? v->file->text : std::string_view());
        written = impl->specializedClassOf(v, v->name);
      }
      const bool instanceOnly = written && TypeTable::ofInstance(written);
      v->flags &= ~DF_ExternC; // (in an `extern "C"` block too, as a member function's definition: attachOutOfLine)
      if (l.scope->kind == ScopeKind::Class)
        impl->noteOutOfLineParams(v, l.scope);
      bool declared = false;
      if (const std::vector<Entry>* entries = l.scope->find(v->name.last().symbol))
        for (const Entry& e : *entries)
          if (e.decl && e.decl->kind == NodeKind::VariableDecl)
          {
            // A second definition is an error (until 2026-12-22 the last one was the member's, the first one an instance's, silently).
            // One of an instance without an initializer only declares it where there is another ([temp.expl.spec] 14: `template<> i32
            // Box<f64>::count;` before `template<> i32 Box<f64>::count = 3;`, which until 2026-12-22 read 0, silently).
            auto [first, added] = membersDefined.try_emplace({e.decl, instanceOnly ? written : nullptr}, v);
            VariableDecl* earlier = added ? nullptr : first->second;
            const bool declares = instanceOnly && earlier && (!v->init || !earlier->init);
            if (earlier && !declares && !v->when && !earlier->when && !static_cast<VariableDecl*>(e.decl)->init && v->file && !v->file->isImported)
              impl->reportCheckerError(v->file, v->token, "the variable " + impl->namePartText(v->name.last()) + " is defined twice (first at " +
                                                              Impl::placeFrom(v->file, earlier->file, earlier->token) + ")");
            if (declares && !earlier->init && v->init)
            {
              first->second = v;
              std::vector<VariableDecl*>& of = impl->variableSpecializations[e.decl];
              std::replace(of.begin(), of.end(), earlier, v);
            }
            else if (declares)
              ; // (the one before it is the definition)
            else if (instanceOnly)
              impl->variableSpecializations[e.decl].push_back(v);
            else
            {
              // (no instance would take its initializer: until 2026-12-22 each was zero, silently)
              if (v->init && !e.decl->templateParams.empty() && v->file && !v->file->isImported)
                impl->reportCheckerError(v->file, v->token, "kpp does not support a definition of the static data member template " +
                                                                impl->namePartText(v->name.last()) + " outside its class yet: write its initializer in the class");
              // Of one whose value stands in the class (`static constexpr i32 empty = -1;`, `static const i32 five = 5;`) a definition
              // outside it, `constexpr i32 Helper::empty;`, says nothing new ([class.static.data] 3, [depr.static.constexpr]). Until
              // 2026-12-23 it was the definition, and the object zero, silently: `std::fill_n(p, n, Helper::empty)`, which takes it by
              // reference, wrote zeros (Eigen's sparse Cholesky, which then never ended).
              if (v->init || !static_cast<VariableDecl*>(e.decl)->init)
                impl->variableDefinitions[e.decl] = v;
            }
            declared = true;
            break;
          }
      if (!declared)
        undeclaredMembers.emplace_back(v, l.scope->owner);
    }
    else if (l.scope && l.scope->kind == ScopeKind::Namespace)
    {
      // `int Config::limit = 5;` outside its namespace: the same as written inside it.
      QualifiedName simple;
      simple.parts.data = v->name.parts.data + (v->name.parts.size() - 1);
      simple.parts.count = 1;
      v->name = simple;
      Impl::declaredIn(v, l.scope);
      impl->indexDecl(v, l.scope);
    }
    else if (!l.scope)
      ownerlessVariables.emplace_back(v, context);
  }
  impl->deferredVariables.clear();
  // What the lambdas written outside functions declare, once each class is known that a static member's definition outside it
  // names (`i32 Belt::length = [] { struct Part { Size size; }; return sizeof(Part); }();`: Belt's Size).
  std::stable_sort(impl->lambdaFiles.begin(), impl->lambdaFiles.end(), [](ParsedFile* a, ParsedFile* b) { return a->index < b->index; });
  for (ParsedFile* file : impl->lambdaFiles)
    for (LambdaExpr* l : file->typedLambdas)
      impl->indexOwnFunction(l);
  impl->resolveAudienceLists();
  // The names in order once more, with what was indexed since, and what their entries say.
  struct Sorted
  {
    Impl::NameLinks links;
    std::vector<Scope*> nominating, derived;                  // the namespaces with using-directives, the classes with bases
    std::vector<std::pair<Scope*, uint32_t>> specializations; // the names that only specializations of class templates have
  };
  auto ofName = [&](Sorted& found, Scope* s, uint32_t symbol, std::vector<Entry>& entries)
  {
    Impl::putInOrder(entries);
    impl->linkName(found.links, s, symbol, entries);
    if (s->kind == ScopeKind::Namespace && !entries.empty() && isClassSpecialization(entries.front().decl))
      found.specializations.push_back({s, symbol});
  };
  auto ofScope = [&](Sorted& found, Scope* s)
  {
    impl->sortRelations(s);
    if (s->kind == ScopeKind::Namespace && !s->usingDirectives.empty())
      found.nominating.push_back(s);
    if (s->kind == ScopeKind::Class && !s->baseTypes.empty())
      found.derived.push_back(s);
  };
  const std::vector<Sorted> sorted = impl->walkScopes<Sorted>(impl->programScopes(), threads, false, ofName, ofScope);
  std::vector<const Impl::NameLinks*> links;
  std::vector<Scope*> withUsings, derived;
  std::vector<std::pair<Scope*, uint32_t>> specializations;
  for (const Sorted& part : sorted)
  {
    links.push_back(&part.links);
    impl->takeLinks(part.links);
    withUsings.insert(withUsings.end(), part.nominating.begin(), part.nominating.end());
    derived.insert(derived.end(), part.derived.begin(), part.derived.end());
    specializations.insert(specializations.end(), part.specializations.begin(), part.specializations.end());
  }
  std::sort(impl->externCRedeclarations.begin(), impl->externCRedeclarations.end(), [](const auto& a, const auto& b)
  {
    return a.first != b.first ? Impl::declaredBefore(a.first, b.first) : Impl::declaredBefore(a.second, b.second);
  });
  impl->takeCNames(links);
  impl->reportSpecializationsOfNothing(std::move(specializations));
  std::sort(impl->libraryScopes.begin(), impl->libraryScopes.end(),
            [&](const Scope* a, const Scope* b) { return impl->symbols.name(a->name) < impl->symbols.name(b->name); });
  std::sort(impl->programNamespaces.begin(), impl->programNamespaces.end(),
            [](const NamespaceDecl* a, const NamespaceDecl* b) { return std::make_pair(a->file->index, a->token) < std::make_pair(b->file->index, b->token); });
  impl->linkCVariables();
  impl->collectTemplateParamNames(threads);
  // An out-of-line static data member of a class template (`template <typename E, E First> i32 Range<E, First>::count =
  // ...;`), which no scope's entry is: its constant parameters of a named type, as a member function's (outOfLineMembers);
  // until 2026-12-01 First stayed a type parameter constrained by E.
  for (auto& [v, context] : templateVariables)
    impl->noteOpenParams(v->templateParams, context);
  impl->classifyOpenParams();
  // `using enum E;` in classes and namespaces: resolved here, single-threaded, so that the
  // parallel lookups only read them.
  for (Scope* s : impl->scopesWithUsingEnums)
    impl->ensureUsingEnums(s, 0);
  if (!impl->listedUsingEnums.empty())
    impl->noteListedNames();
  impl->scopesWithUsingEnums.clear();
  // `using namespace X;` in namespaces likewise: resolved lazily, a lookup on another thread while
  // they were being resolved went on without them (a name found in one run and not the next).
  std::sort(withUsings.begin(), withUsings.end(), [](Scope* a, Scope* b)
  {
    return a->owner && b->owner ? Impl::declaredBefore(a->owner, b->owner) : !a->owner && b->owner;
  });
  for (Scope* s : withUsings)
    impl->ensureUsing(s, 0);
  // `class Cache* getCache();` where the program declares no class Cache: the class the elaborated type specifier declares, in
  // the namespace around the declaration ([basic.scope.pdecl] 7), which a plain `Cache` names in any file (the definition
  // `Cache* getCache()` the same function). Here, in declaration order, with every name indexed and the using directives
  // resolved, so that a class declared anywhere is found instead.
  std::stable_sort(impl->elaboratedFiles.begin(), impl->elaboratedFiles.end(), [](ParsedFile* a, ParsedFile* b) { return a->index < b->index; });
  for (ParsedFile* file : impl->elaboratedFiles)
  {
    Impl::TokenScope tokenScope(file->tokens, file->text);
    for (ParsedFile::ElaboratedName& e : file->elaboratedNames)
      impl->declareElaborated(*file, e);
  }
  impl->elaboratedFiles.clear();
  impl->breakBaseCycles(std::move(derived));
  // Deduction guides, by the class template each names: a function (template) of the guide's
  // parameters returning the class it gives, for class template argument deduction to try.
  std::stable_sort(impl->deferredGuides.begin(), impl->deferredGuides.end(), byDecl);
  for (auto& [g, context] : impl->deferredGuides)
  {
    if (!g->target)
      continue; // (the parser's error)
    const LocalStack ofGuide(g);
    Lookup l = impl->lookupQualified(g->name, context, &ofGuide, 0);
    Decl* cls = l.overloads ? Impl::primaryOf(*l.overloads) : l.decl;
    const std::string name(impl->symbols.name(g->name.last().symbol));
    if (!cls || cls->kind != NodeKind::ClassDecl || cls->templateParams.empty())
    {
      // Errors in C++ too ([temp.deduct.guide] 3): until 2026-12-22 a guide of no class template, another file's private one
      // (design.md 15) among them, and one that gives another class were dropped, silently.
      const bool declared = l.found != Found::No;
      std::string hidden = declared ? std::string() : impl->hiddenBy(g->name.last().symbol, g->file, context, nullptr);
      impl->reportCheckerError(g->file, g->token,
                               "'" + name + "' is " + (declared ? "no class template" : hidden.empty() ? "not declared" : "private to " + hidden) +
                                 " (a deduction guide names its class template)");
      continue;
    }
    const QualifiedName* gives = g->target->kind == NodeKind::NamedType ? &static_cast<NamedType*>(g->target)->name : nullptr;
    if (!gives || gives->empty() || gives->last().symbol != g->name.last().symbol || !gives->last().hasTemplateArgs)
    {
      impl->reportCheckerError(g->file, g->token, "a deduction guide of '" + name + "' gives an instance of it: '" + name + "(...) -> " + name + "<...>;'");
      continue;
    }
    auto f = std::make_unique<FunctionDecl>();
    f->kind = NodeKind::FunctionDecl;
    f->token = g->token;
    f->endToken = g->endToken;
    f->file = g->file;
    f->parent = g->parent;
    f->templateParams = g->templateParams;
    // (`template<typename T, ContainerSize N> Span(T (&array)[N]) -> Span<T, N>;`: N a constant of a named type, as a
    // function template's is, collectTemplateParamNames's; until 2026-12-01 it stayed a type parameter constrained by
    // ContainerSize, and the guide took no array)
    for (Decl* p : f->templateParams)
      impl->classifyTemplateParam(static_cast<TemplateParamDecl*>(p), context, f->templateParams);
    f->isTemplate = g->isTemplate;
    f->flags = g->flags & (DF_Explicit | DF_Variadic);
    f->name = g->name;
    f->params = g->params;
    // Its parameters belong to it, as a function's do (the parser's finishFunction): their types name its template
    // parameters, also where the target names a parameter (`TRangeView(T&& Arg) -> TRangeView<decltype(Arg.begin()),
    // ...>`), which is typed anew under the deduced arguments. Until 2026-12-02 they were the namespace's, so such a
    // parameter's T&& was no type there and the guide gave no class: "a local of unknown type" (VerseCompiler's
    // IRGenerator, `uLang::Invoke(F, TRangeView(Elements), ...)` "a call that did not resolve").
    for (Decl* p : f->params)
      p->parent = f.get();
    f->trailingReturn = g->target;
    f->requiresClause = g->requiresClause; // `template<class U> requires Small<U> G(U) -> G<char>;`
    impl->guidesOf[cls].push_back(f.get());
    impl->guideClasses[g] = impl->guideClasses[f.get()] = cls;
    impl->guideFunctions.push_back(std::move(f));
  }
  impl->deferredGuides.clear();
  // `constexpr Pair<int, Mode> five(a, m);`: an object when a and m are variables.
  std::stable_sort(impl->objectCandidates.begin(), impl->objectCandidates.end(), byDecl);
  for (auto& [f, context] : impl->objectCandidates)
    impl->objectFromFunctionDeclaration(f, context);
  impl->objectCandidates.clear();
  // `(HANDLE) -1`: a cast when HANDLE is a type (every type name is known now, no walk has begun).
  std::stable_sort(impl->castFiles.begin(), impl->castFiles.end(), [](ParsedFile* a, ParsedFile* b) { return a->index < b->index; });
  for (ParsedFile* file : impl->castFiles)
    for (auto& [b, where] : file->castCandidates)
      impl->castFromBinary(*file, b, where);
  impl->castFiles.clear();
  // `[]<u32 N>`: a lambda's constant parameter of a named type, as a function template's (classifyLambdaTemplateParams).
  for (ParsedFile* file : impl->lambdaFiles)
    for (LambdaExpr* l : file->templateLambdas)
      impl->classifyLambdaTemplateParams(l);
  impl->lambdaFiles.clear();
  impl->classifyLocalTemplates();
  impl->namedAs = {}; // (what a compile server's build adds is told by its lookup)
  // A later declaration of an extern "C" function with its parameter types is that function, with
  // C linkage; an overload (`float sqrtf2(float)` beside C's `double sqrtf2(double)`) is not.
  for (auto& [c, e] : impl->externCRedeclarations)
    if (impl->redeclaresC(c, e))
    {
      e->flags |= DF_ExternC;
      // (its type, kept above, is a C function's now: one that takes or returns a class by value passes it as C does. Until
      // 2026-12-22 the kept one stayed, so that the two were an overload set, ambiguous in every call and in `&name`)
      e->cachedType.store(nullptr, std::memory_order_release);
    }
  // A C function is one function whatever namespace declares it (C++ [dcl.link] 6), so two
  // declarations of one name with two types (a header's and the library's) are an error, never two
  // overloads a call chooses between.
  impl->checkCFunctionTypes();
  impl->linkCFunctions();
  impl->cFunctions.clear();
  impl->externCRedeclarations.clear();
  // An out-of-line member definition that matches no declaration of its class is an error, as in
  // C++: never a definition silently dropped (its calls would fail only at link time). So is one of no class at all: until
  // 2026-12-22 `void Missing::f() {...}` was a function that nothing could name, silently, and `i32 Known::missing = 3;` a variable.
  for (auto& [f, context] : ownerless)
    impl->reportNoOwner(f, f->name, context);
  for (auto& [v, context] : ownerlessVariables)
    impl->reportNoOwner(v, v->name, context);
  for (auto& [v, cls] : undeclaredMembers)
    impl->reportCheckerError(v->file, v->token,
                             "the out-of-line definition of " + writtenName(cls) + "::" + std::string(impl->symbols.name(v->name.last().symbol)) +
                               " matches no declaration in " + writtenName(cls));
  for (FunctionDecl* f : attached)
  {
    // `Box::get() { ... }`, a member with no type before it, is a constructor's definition, whose name is its class's own
    // (`Alias::Box() { ... }` where an alias names the class): any other function lacks its return type.
    if ((f->flags & DF_Constructor) && f->name.parts.size() > 1 && f->name.last().symbol != f->name.parts[f->name.parts.size() - 2].symbol)
      if (Decl* cls = impl->owningClassOf(f); cls && (cls->kind == NodeKind::ClassDecl || cls->kind == NodeKind::EnumDecl))
      {
        const QualifiedName& own = cls->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(cls)->name : static_cast<EnumDecl*>(cls)->name;
        if (own.empty() || own.last().symbol != f->name.last().symbol)
        {
          Impl::TokenScope tokenScope(f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view());
          impl->reportCheckerError(f->file, f->token, writtenName(f) + " has no return type: only a constructor has none, and its name is its class's");
          continue;
        }
      }
    if (Impl::isMemberSpecialization(f) || f->name.last().hasTemplateArgs || ((f->flags & DF_Specialization) && f->templateParams.empty()))
    {
      // `template<> R Button<RecipeID>::f()`, `template<> T* Pool::get()`: matched by their arguments
      // (a member defaulted for one instance alone: which members of a class are defaulted is asked of its declarations. Until
      // 2026-12-23 every instance's was, silently: `template<> Gauge<i32>::Gauge() = default;` took the f64's constructor.)
      if ((f->flags & DF_Default) && !f->body)
      {
        Impl::TokenScope tokenScope(f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view());
        impl->reportCheckerError(f->file, f->token, "an explicit specialization of " + writtenName(f) + " that is defaulted is not supported yet: write its body");
      }
      else if (Impl::isExplicitSpecialization(f))
      {
        // `static` and `virtual` are written on the member alone, and a walk, the evaluator and code generation ask for them. (Until
        // 2026-12-29 the first question that found the specialization for its arguments wrote them here, or code generation as it
        // began: `this` in a static member's specialization that no code called compiled, silently, one beside an overload that is
        // not static took an object that a call through its address never passed, and whether a copy of one was static went by
        // which thread was first. Specs templates/this_in_a_specialization_of_a_static_member_is_error,
        // templates/specialization_of_a_static_member_beside_one_that_is_not_is_static.)
        bool untold = false;
        if (const FunctionDecl* member = impl->specializedMember(f, untold))
          f->flags |= member->flags & (DF_Static | DF_Virtual);
        // (until 2026-12-23 one of no member was dropped, silently: every instance ran the class template's own)
        else if (untold)
          impl->reportCheckerError(f->file, f->token,
                                   "an explicit specialization of " + writtenName(f) + " (`template<>`), but no member of " +
                                     writtenName(impl->owningClassOf(f)) + " has its name and its type");
      }
      continue;
    }
    Impl::TokenScope tokenScope(f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view());
    if (impl->declaredInItsClass(f))
      continue;
    // (one whose constraint is none of its class's specializations', attached to the primary template: said already,
    // reportTiedSpecializations)
    auto ofThis = [&](const auto& error) { return error.first.file == f->file && error.first.token == f->token; };
    if (std::none_of(impl->checkerErrorSet.begin(), impl->checkerErrorSet.end(), ofThis))
      impl->reportCheckerError(f->file, f->token,
                               "the out-of-line definition of " + writtenName(f) + " matches no declaration in " + writtenName(impl->owningClassOf(f)));
  }
  for (FunctionDecl* f : attached)
    settleDefaulted(f);
  std::stable_sort(impl->splitDefaultFiles.begin(), impl->splitDefaultFiles.end(), [](ParsedFile* a, ParsedFile* b) { return a->index < b->index; });
  for (ParsedFile* file : impl->splitDefaultFiles)
  {
    Impl::TokenScope tokenScope(file->tokens, file->text);
    for (FunctionDecl* f : file->splitDefaults)
      mergeDefaultArguments(f);
  }
  impl->splitDefaultFiles.clear();
  // The index is complete: the scope chains' answers and the declared types under a substitution are kept from here
  // (Lookup.hpp, keptChain; Instantiation.hpp, DeclaredAnswer).
  if (impl->converting)
    impl->joinOwnNames();
  impl->forgetKeptAnswers();
  impl->answersKept.store(true, std::memory_order_relaxed);
}

// `Flow(); ... Flow::Flow() = default;`: the declaration in the class is defaulted too, by the definition after it (and
// user-provided: FunctionDecl::defaultedOutOfLine). Decided with the index, so that the walks, the evaluator and codegen
// read one answer from the start. Until 2026-12-08 codegen set it as it began (settleDefinitionFlags), after the walks had
// read it unset: the walk never default-constructed a defaulted default constructor's members, so that a member's ambiguous
// default constructor compiled, codegen choosing one, where one defaulted in its class is an error; a trait that codegen's
// evaluations read answered otherwise than the walk's (`isTriviallyDestructible` printed true where `if constexpr` took
// false); and a compile server's next build walked again with it set, reaching the members' instances only codegen had
// made: not incremental.
void GlobalScope::settleDefaulted(FunctionDecl* def)
{
  if (!(def->flags & DF_Default) || def->body || def->name.parts.size() <= 1 || Impl::isMemberSpecialization(def) ||
      def->name.last().hasTemplateArgs || ((def->flags & DF_Specialization) && def->templateParams.empty()))
    return; // (an explicit specialisation's defaults that instance's only)
  Impl::TokenScope tokenScope(def->file ? def->file->tokens : nullptr, def->file ? def->file->text : std::string_view());
  auto settle = [](FunctionDecl* declaration)
  {
    declaration->flags |= DF_Default;
    declaration->defaultedOutOfLine = true;
  };
  if (FunctionDecl* declaration = impl->declarationOfDefinition(def))
  {
    if (!(declaration->flags & DF_Default))
      settle(declaration);
    return;
  }
  // A constructor or a destructor, which is no entry of its class's scope: the member it is the definition of.
  Decl* cls = impl->owningClassOf(def);
  if (!cls || cls->kind != NodeKind::ClassDecl)
    return;
  const uint32_t special = DF_Constructor | DF_Destructor | DF_Conversion;
  for (Decl* m : static_cast<ClassDecl*>(cls)->members)
    if (m->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(m)->body && !(m->flags & DF_Default) &&
        (m->flags & special) == (def->flags & special) && definitionOf(m) == def)
      settle(static_cast<FunctionDecl*>(m));
}

// `int f(int a, int b = 2); int f(int a = 1, int b) { ... }`: C++ adds a declaration's default arguments
// to the ones before it. Here every declaration of the function, in the one file (a default's tokens are
// read in its function's), has them all; symbols are order-independent, so a call before the declaration
// that adds one sees it too (and C++ rejects that call). Until 2026-11-06 no declaration took `f()`.
void GlobalScope::mergeDefaultArguments(FunctionDecl* f)
{
  // (a C function's definition in another namespace, linkCFunctions, has default arguments of its own: [dcl.fct.default] 4)
  auto defined = [&](Decl* d) { return impl->cDefinitions.count(d) ? f : definitionOf(d); };
  Decl* definition = defined(f);
  std::vector<FunctionDecl*> declarations;
  auto add = [&](Decl* d)
  {
    if (d->kind != NodeKind::FunctionDecl || d->file != f->file || static_cast<FunctionDecl*>(d)->params.size() != f->params.size())
      return;
    if (defined(d) == definition && std::find(declarations.begin(), declarations.end(), d) == declarations.end())
      declarations.push_back(static_cast<FunctionDecl*>(d));
  };
  add(f);
  add(definition);
  const uint32_t special = DF_Constructor | DF_Destructor | DF_Conversion;
  uint32_t symbol = impl->functionSymbol(f->name);
  if (Decl* cls = impl->owningClassOf(f); cls && cls->kind == NodeKind::ClassDecl)
  {
    for (Decl* m : static_cast<ClassDecl*>(cls)->members)
      if (m->kind == NodeKind::FunctionDecl && (m->flags & special) == (f->flags & special) &&
          ((f->flags & special) || impl->functionSymbol(static_cast<FunctionDecl*>(m)->name) == symbol))
        add(m);
  }
  else if (f->name.parts.size() == 1)
    impl->forEachDeclarationOf(f, symbol, add);
  // (As in C++ ([dcl.fct.default] 4): an instance's defaults are its declaration's, in terms of that
  // declaration's template parameters.)
  if (declarations.size() > 1 && (!f->templateParams.empty() || isTemplateContext(f)))
  {
    impl->reportCheckerError(f->file, f->token, "a redeclaration of the template " + writtenName(f) +
                                                    " adds a default argument: give them all on its first declaration");
    return;
  }
  for (size_t i = 0; i < f->params.size(); ++i)
  {
    Expr* value = nullptr;
    for (FunctionDecl* d : declarations)
      if (auto* p = static_cast<ParamDecl*>(d->params[i]); !value && p->defaultValue)
        value = p->defaultValue;
    for (FunctionDecl* d : declarations)
      if (auto* p = static_cast<ParamDecl*>(d->params[i]); value && !p->defaultValue)
      {
        p->defaultValue = value;
        p->inheritedDefault = true;
      }
  }
  // Then every parameter after one with a default argument has one, from this declaration or another, or is a pack
  // ([dcl.fct.default] 4; a Text parameter, the last, takes the remaining arguments as a pack does), else C++'s "missing
  // default argument": until 2026-11-10 `int f(int a = 1, int b)` was accepted, its default of no use (`f(5)` was
  // codegen's "a call to f without an argument for its parameter b").
  auto named = [&](size_t i)
  {
    uint32_t name = static_cast<ParamDecl*>(f->params[i])->name;
    return name != UINT32_MAX ? std::string(impl->symbols.name(name)) : "parameter " + std::to_string(i + 1);
  };
  size_t first = SIZE_MAX;
  for (size_t i = 0; i < f->params.size(); ++i)
  {
    auto* p = static_cast<ParamDecl*>(f->params[i]);
    if (p->defaultValue && first == SIZE_MAX)
      first = i;
    if (p->defaultValue || first == SIZE_MAX || p->isPack || (i + 1 == f->params.size() && impl->namesTextLast(f)))
      continue;
    impl->reportCheckerError(f->file, p->token, named(i) + " needs a default argument: " + named(first) + ", before it, has one ([dcl.fct.default] 4)");
    return;
  }
}

void GlobalScope::setClassLayouts(std::unordered_map<const Ty*, std::pair<uint64_t, uint64_t>> layouts)
{
  impl->classLayouts = std::move(layouts);
}

std::optional<std::pair<uint64_t, uint64_t>> GlobalScope::classLayout(const Ty* t) const
{
  if (!impl->codeGenerated)
    return std::nullopt; // (the front end changed the program since: the layouts may be older)
  auto it = impl->classLayouts.find(t);
  return it == impl->classLayouts.end() ? std::nullopt : std::optional<std::pair<uint64_t, uint64_t>>(it->second);
}

std::optional<GlobalScope::ClassBytes> GlobalScope::classBytes(const Ty* t)
{
  Impl::ByteLayoutScope scope;
  std::shared_ptr<const Impl::ByteLayout> l = impl->byteLayoutOf(t, 0);
  if (!l)
    return std::nullopt;
  return ClassBytes{l->size, l->align, l->polymorphic, l->members, l->bases, l->anonymous};
}

struct GlobalScope::LayoutRecord::Recording
{
  explicit Recording(Dependencies* into) : record(into) {}

  RecordReads record; // (its errors are codegen's, as they are in a build that records nothing)
};

GlobalScope::LayoutRecord::LayoutRecord(GlobalScope& scope, const Ty* key, bool further)
{
  if (!recordingDependencies)
    return;
  Dependencies* deps;
  {
    std::lock_guard lock(scope.impl->layoutRecordsMutex);
    std::unique_ptr<Dependencies>& slot = scope.impl->layoutRecords[key];
    if (!slot)
      slot = std::make_unique<Dependencies>();
    deps = slot.get();
  }
  if (!further)
  {
    std::lock_guard lock(deps->mutex);
    deps->list = {}; // (laid out again: what it read before is not what it reads now)
  }
  recording = std::make_unique<Recording>(deps);
}

GlobalScope::LayoutRecord::~LayoutRecord() = default;

bool GlobalScope::layoutHoldsAny(const Ty* t, const std::vector<const Decl*>& classes)
{
  Impl::ByteLayoutScope scope;
  return impl->layoutHoldsAny(t, std::unordered_set<const void*>(classes.begin(), classes.end()), 0);
}

std::optional<std::pair<int64_t, int64_t>> GlobalScope::fieldSizeAndAlign(const Ty* t)
{
  Impl::ByteLayoutScope scope;
  std::optional<Impl::FieldBytes> f = impl->fieldBytes(t, 0);
  return f ? std::optional<std::pair<int64_t, int64_t>>({f->size, f->align}) : std::nullopt;
}

std::vector<GlobalScope::LayoutStaticAssert> GlobalScope::layoutStaticAsserts()
{
  std::lock_guard lock(impl->checkerErrorsMutex);
  std::vector<LayoutStaticAssert> out;
  std::set<std::vector<const void*>> seen; // an instance's assert met by several walks once
  for (const Impl::LayoutAssert& a : impl->layoutAsserts)
  {
    if (a.inFunction && !impl->used(a.inFunction))
      continue; // in a template instance's function the program does not use (copyUsed)
    // (By the instance's arguments, not by its name: `Box<one::Local>` is two instances where one's body declares Local and two
    // instances of one are used. Until 2026-12-24 the second's assert was taken for the first's and never checked, SILENTLY;
    // spec templates/static_assert_on_a_size_in_instances_of_one_name_is_error.)
    std::vector<const void*> key{a.decl};
    for (const Subst::Pair& p : a.subst.pairs)
      key.push_back(p.type);
    if (!seen.insert(key).second)
      continue;
    LayoutStaticAssert& l = out.emplace_back();
    l.decl = a.decl;
    l.args = impl->templateArgs(a.subst, a.decl);
    l.instance = a.instance;
    l.key = std::move(key);
  }
  // The arguments of the function instances whose bodies declare what a's instance is made of (`Local of one<Big>`).
  auto declaredWith = [&](const LayoutStaticAssert& a)
  {
    std::string names;
    for (const auto& [param, t] : a.args.pairs)
      if (const Subst* around = t && t->decl ? impl->instanceSubstOf(t->decl) : nullptr)
        for (const Subst::Pair& q : around->pairs)
          names += impl->types.toString(q.type, &impl->symbols) + ",";
    return names;
  };
  // (in a fixed order: checkInstanceStaticAsserts adds them from every thread)
  std::sort(out.begin(), out.end(), [&](const LayoutStaticAssert& a, const LayoutStaticAssert& b)
  {
    const std::string& pa = a.decl && a.decl->file ? a.decl->file->path : std::string();
    const std::string& pb = b.decl && b.decl->file ? b.decl->file->path : std::string();
    if (pa != pb)
      return pa < pb;
    uint32_t ta = a.decl ? a.decl->token : 0, tb = b.decl ? b.decl->token : 0;
    if (ta != tb)
      return ta < tb;
    if (a.instance != b.instance)
      return a.instance < b.instance;
    return declaredWith(a) < declaredWith(b);
  });
  return out;
}

size_t GlobalScope::checkInstanceStaticAsserts(size_t from, size_t after, bool initializersToo)
{
  // A check may look into further instances, whose checks look into others: until none is left. (So may those of the initializers
  // that constants read, which come after: an assert's own evaluation reads one.)
  for (size_t depth = after;; ++depth)
  {
    const std::vector<const Ty*> next = impl->types.instancesLookedInto(std::max(from, impl->instanceChecksStanding.load()));
    // `static_assert(Row<Array<T>>::fits);` in Row<T> has no end, each instance looking into the next: an error, as a C++ compiler's
    // for instantiations nested too deep. (Two in each: 2^depth of them, stopped long before that depth.)
    if (!next.empty() && (depth >= Impl::maxInstanceBases || (depth >= 16 && next.size() >= 65536)))
    {
      impl->reportWithoutEnd(impl->shortestNamesFirst(next).front(), "more than " + std::to_string(depth));
      impl->checksOfAll = true;
      return std::max(from, impl->instanceChecksStanding.load()) + next.size();
    }
    const bool ends = checkClassInstances(from);
    const bool read = initializersToo && impl->checkReadInitializers();
    const size_t more = impl->types.instancesLookedInto(from).size();
    if (!ends || (!more && !read))
      return from + more; // (what an instance without an end looks into is not checked)
  }
}

auto GlobalScope::Impl::madeOf(const Ty* t, const std::unordered_set<const Decl*>& decls, int depth) -> bool
{
  if (!t || depth > 64)
    return false;
  return (t->decl && decls.count(t->decl)) || madeOf(t->inner, decls, depth + 1) ||
         std::any_of(t->args.begin(), t->args.end(), [&](const Ty* a) { return madeOf(a, decls, depth + 1); });
}

auto GlobalScope::Impl::madeOfLocal(const Ty* t, int depth) -> bool
{
  if (!t || depth > 64)
    return false;
  return t->kind == TyKind::Lambda || (t->decl && declaredInFunction(t->decl)) || madeOfLocal(t->inner, depth + 1) ||
         std::any_of(t->args.begin(), t->args.end(), [&](const Ty* a) { return madeOfLocal(a, depth + 1); });
}

auto GlobalScope::Impl::madeAsWritten(const Ty* t, int depth) -> bool
{
  if (!t || depth > 64)
    return false;
  if (t->kind == TyKind::Lambda || (t->decl && declaredInFunction(t->decl)))
  {
    std::shared_lock lock(writtenTypesMutex);
    if (writtenTypes.count(t->kind == TyKind::Lambda ? static_cast<const void*>(types.unqualified(t)) : t->decl))
      return true;
  }
  return madeAsWritten(t->inner, depth + 1) ||
         std::any_of(t->args.begin(), t->args.end(), [&](const Ty* a) { return madeAsWritten(a, depth + 1); });
}

auto GlobalScope::Impl::shortestNamesFirst(const std::vector<const Ty*>& instances) -> std::vector<const Ty*>
{
  std::vector<std::pair<std::string, const Ty*>> named;
  named.reserve(instances.size());
  for (const Ty* t : instances)
    named.push_back({types.toString(t, &symbols), t});
  std::stable_sort(named.begin(), named.end(), [](const auto& a, const auto& b)
  {
    return a.first.size() != b.first.size() ? a.first.size() < b.first.size() : a.first < b.first;
  });
  std::vector<const Ty*> out;
  out.reserve(named.size());
  for (const auto& [name, t] : named)
    out.push_back(t);
  return out;
}

auto GlobalScope::Impl::reportWithoutEnd(const Ty* instance, const std::string& howDeep) -> void
{
  std::string name = types.toString(instance, &symbols);
  if (name.size() > 200)
    name = name.substr(0, 200) + "...";
  Restore restoreChecked(checkedInstance);
  checkedInstance = instance;
  reportCheckerError(instance->decl->file, instance->decl->token,
                     "instances of class templates are nested " + howDeep + " deep, each in what the one before declares: " + name);
}

bool GlobalScope::checkClassInstances(size_t& from)
{
  // The static_asserts in the bodies of class templates, once per instance that something looks into (a
  // template's own walk leaves them to its instances). Those checked by an earlier build whose answers stand
  // (Impl::instanceChecksStanding: a compile server's edit that cannot change them) are not checked again: what
  // they reported stands too, outside any walk (kovarex, 2026-11-18: each language-server check checked all of the
  // game's again, 0.15 s).
  from = std::max(from, impl->instanceChecksStanding.load());
  const bool partly = std::exchange(impl->checksPartly, false);
  std::vector<const Ty*> instances;            // those that an edit has checked again, then those looked into since
  std::vector<Impl::InstanceChecks*> records;  // each one's (null where nothing is recorded: in a build in its own process)
  for (Impl::InstanceChecks* c : std::exchange(impl->checkedAgain, {}))
  {
    c->again = false;
    instances.insert(instances.end(), c->instances.begin(), c->instances.end());
    records.resize(instances.size(), c);
  }
  const std::vector<const Ty*> since = impl->types.instancesLookedInto(from);
  for (const Ty* t : since)
  {
    instances.push_back(t);
    records.push_back(recordingDependencies && t->decl ? impl->checksOf(t) : nullptr);
  }
  impl->checksOfAll = impl->checksOfAll || !recordingDependencies;
  // An instance made of a class, an enumeration or a closure that a compile server's edit took out (Impl::takenOut: `Box<Small>`
  // of the Small that the edit adding a base to it made again, the old closure's `Box<__lambda_1a806dfe_0>` beside the new
  // one's), which the type table keeps and a build from scratch never makes: none of it is checked. (Until 2026-12-19 the
  // static_assert that the old closure's check left to the layouts was taken for the new one's, of the same name: a new closure
  // of 16 bytes built, SILENTLY, where a build from scratch fails; spec
  // kpp/server_edit_dropping_a_lambda_s_instances_checks_only_the_new_class_instances.) Any other that an edit dropped may still
  // be looked into, by its name alone: it is checked (undecidedInstanceError).
  std::unordered_set<const Decl*> takenOut;
  {
    std::lock_guard lock(impl->takenOutMutex);
    takenOut = impl->takenOut;
  }
  // What the declarations of each class template write that its instances are checked in, found once: most have none. (What that reads,
  // each of them has read.)
  struct Written
  {
    std::vector<Impl::WrittenPart> parts;
    std::vector<Impl::InstanceChecks*> by;
  };
  std::unordered_map<const Decl*, Written> written;
  {
    std::vector<std::pair<Decl*, Written*>> classes;
    for (size_t i = 0; i < instances.size(); ++i)
      if (Decl* c = instances[i]->decl; c && c->file && !c->file->isImported)
      {
        auto [it, first] = written.try_emplace(c);
        Written& w = it->second;
        if (first)
          classes.push_back({c, &w});
        if (records[i] && (w.by.empty() || w.by.back() != records[i]))
          w.by.push_back(records[i]);
      }
    parallelFor(classes.size(), unsigned(std::min<size_t>(std::max(1u, std::thread::hardware_concurrency()), std::max<size_t>(1, classes.size() / 256))),
                [&](size_t i)
    {
      Written& w = *classes[i].second;
      Dependencies reads;
      {
        const RecordReads into(w.by.empty() ? nullptr : &reads);
        w.parts = impl->writtenThroughArguments(classes[i].first);
      }
      DependencyList list = reads.list.unpacked();
      for (Impl::InstanceChecks* c : w.by)
        c->deps.add(list);
    });
  }
  // The static_asserts among c's members, under the arguments of its instance.
  auto checkAsserts = [&](const Ty* instance, Decl* c, Span<Decl*> members)
  {
    if (std::none_of(members.begin(), members.end(), [](Decl* m) { return m->kind == NodeKind::StaticAssertDecl; }))
      return; // (most have none: no substitution and context to build for them)
    Subst subst = impl->substFor(instance);
    LocalStack params(c);
    for (Decl* p : Impl::effectiveParams(c))
      params.push(static_cast<TemplateParamDecl*>(p)->name, p);
    Impl::TypeContext ctx{c->ownScope ? c->ownScope : impl->lexicalScopeOf(c), &params, subst.empty() ? nullptr : &subst,
                          c->file ? c->file->tokens : nullptr, c->file ? c->file->text : std::string_view()};
    checkingInstanceAsserts = true;
    for (Decl* m : members)
      if (m->kind == NodeKind::StaticAssertDecl)
        impl->checkStaticAssert(static_cast<StaticAssertDecl*>(m), ctx, impl->instanceText(instance));
    checkingInstanceAsserts = false;
  };
  auto checkOne = [&](const Ty* cls)
  {
    if (!cls->decl || (cls->decl->kind != NodeKind::ClassDecl && cls->decl->kind != NodeKind::EnumDecl) || !cls->isKnown() || impl->types.isDependent(cls) ||
        Impl::mentionsUnknown(cls) || (!takenOut.empty() && Impl::madeOf(cls, takenOut)))
      return;
    // (`total({a, b})`: the list as given, `InitializerList<Point&>` of two variables, is no class's instance)
    if (cls->isBraceList())
      return;
    // (`Box<decltype(f)>` of a lambda f in a function template, as the template is written: a capture of T has no type there.
    // Until 2026-12-24 a static_assert on the size of what Box<T> holds was asked of it too: "the closure ... could not be laid
    // out" of a right program; spec templates/static_assert_on_a_size_is_not_asked_of_a_template_s_own_types.)
    if (impl->madeAsWritten(cls))
      return;
    // The primary's arguments that pick a specialisation (`Atomic<SharedPtr<Config>>`) instantiate
    // the specialisation's body, not the primary's: its own instance is walked by itself.
    if (cls->kind == TyKind::Class && impl->resolveSpecialization(cls, 0) != cls)
      return;
    Restore restoreChecked(checkedInstance);
    checkedInstance = cls;
    // What it writes through its arguments: the types its declarations name, their access, the arguments they give templates.
    auto checkWritten = [&](Decl* c)
    {
      if (auto it = written.find(c); it != written.end() && !it->second.parts.empty())
      {
        impl->checkInstanceDeclarations(cls, c, it->second.parts);
        impl->checkInstanceNames(cls, c, it->second.parts);
      }
    };
    // An instance's enumeration (design.md 8.4): its members are declarations as a class's are.
    if (cls->kind == TyKind::Enum)
    {
      checkWritten(cls->decl);
      return checkAsserts(cls, cls->decl, static_cast<EnumDecl*>(cls->decl)->members);
    }
    auto* c = static_cast<ClassDecl*>(cls->decl);
    // Required `override` per instance (design.md 23b, Q7): an instance overrides through a member nothing
    // calls by name, which no walk reaches (a virtual call does not), so each instance says what its members
    // override, an error naming the instance.
    if (c->file && !c->file->isImported)
    {
      Impl::TokenScope tokenScope(c->file->tokens, c->file->text);
      impl->checkInstanceBases(cls, c, [&](uint32_t token, const std::string& message) { impl->reportCheckerError(c->file, token, message); });
    }
    // An unscoped enumeration of the instance with a fixed underlying type, which C++ makes with its class: the values
    // its arguments give are values of that type (a scoped one is made where it is used: the evaluator's). One without a fixed
    // type, whose values may not ask for its size (one without a name: said where its value is used).
    if (c->file && !c->file->isImported)
      for (Decl* m : membersRead(c))
        if (auto* e = m->kind == NodeKind::EnumDecl ? static_cast<EnumDecl*>(m) : nullptr; e && !e->isClass)
        {
          if (e->underlying)
            impl->checkInstanceEnumerators(e, cls, impl->types.toString(cls, &impl->symbols));
          else if (!e->name.empty())
            impl->checkInstanceEnumeration(e, cls);
        }
    // Its using-declarations of its bases' members, under its arguments (`using T::value;`, `using Base<T>::value;`).
    if (c->file && !c->file->isImported &&
        std::any_of(membersRead(c).begin(), membersRead(c).end(),
                    [](Decl* m) { return m->kind == NodeKind::UsingNameDecl && Impl::Walker::namesBaseMember(static_cast<UsingNameDecl*>(m)); }))
      impl->checkInstanceUsingDeclarations(cls, c);
    checkWritten(c);
    if (c->file && !c->file->isImported)
      impl->checkInstanceConditions(cls, c);
    if (c->file && !c->file->isImported && c->keyword == Kw::union_)
      impl->checkInstanceUnion(cls, c);
    if (c->file && !c->file->isImported)
      impl->checkInstanceDestructor(cls, c);
    checkAsserts(cls, c, membersRead(c));
  };
  // On every thread (the code generator's levels are done when it runs: 87,252 instances in the game, 1.7 s on
  // one thread, B's profile 2026-11-07): what an instance reports goes into sets and layoutAsserts, which
  // layoutStaticAsserts puts in a fixed order, so nothing depends on which thread took which instance.
  unsigned threads = unsigned(std::min<size_t>(std::max(1u, std::thread::hardware_concurrency()), std::max<size_t>(1, instances.size() / 256)));
  // (A check that meets a bound of nesting, as that of `using Next = typename Chain<Chain<T>>::Next;` in Chain<T> does, has looked
  // into some thousand instances on its way, each of which would meet it likewise: the checks end with it.)
  auto meetsBound = [&](const Ty* cls)
  {
    const uint64_t trips = Impl::evaluationTrips;
    checkOne(cls);
    return Impl::evaluationTrips != trips;
  };
  // (An endless chain of bases, `struct G : G<N + 1>`, whose limit directBases says, is an error of its own: the checks end with the
  // instances there are, and what those looked into, further links of the chain, is not checked.)
  std::atomic<bool> endless{false}, basesEndless{false};
  auto check = [&](const Ty* cls)
  {
    if (endless.load(std::memory_order_relaxed))
      return;
    const uint64_t bases = Impl::endlessBases;
    if (meetsBound(cls))
      endless.store(true, std::memory_order_relaxed);
    if (Impl::endlessBases != bases)
      basesEndless.store(true, std::memory_order_relaxed);
  };
  // Where what they read is recorded, a thread that has checked an instance goes on with the next one of its record: most of what the
  // instances of a class read is the same, and is noted once then. Each place of the list leads a thread to its record, to help with what
  // is left there: a class whose checks take long holds up no more than one of them does.
  for (size_t i = 0; i < instances.size(); ++i)
    if (records[i])
      records[i]->asked.push_back(instances[i]);
  parallelFor(instances.size(), threads, [&](size_t i)
  {
    Impl::InstanceChecks* const record = records[i];
    if (!record)
      return check(instances[i]);
    size_t k = record->taken.fetch_add(1, std::memory_order_relaxed);
    if (k >= record->asked.size())
      return;
    const RecordReads reads(&record->deps); // (what they report stays each instance's)
    for (; k < record->asked.size(); k = record->taken.fetch_add(1, std::memory_order_relaxed))
      check(record->asked[k]);
  });
  for (Impl::InstanceChecks* record : records)
    if (record)
    {
      record->asked = {};
      record->taken.store(0, std::memory_order_relaxed);
    }
  if (partly && (endless || basesEndless))
  {
    // (which of them are told of depends on all that there are)
    impl->checkAllInstancesAgain();
    return checkClassInstances(from = 0);
  }
  if (endless || basesEndless)
    impl->checksOfAll = true;
  if (endless)
  {
    // One by one then, the shortest names first, up to the first that meets it: the same errors whatever the threads came to.
    {
      const std::unordered_set<const Ty*> these(instances.begin(), instances.end());
      std::lock_guard lock(impl->checkerErrorsMutex);
      std::erase_if(impl->classInstanceErrors, [&](const auto& found) { return these.count(found.first) != 0; });
      std::erase_if(impl->layoutAsserts,
                    [&](const Impl::LayoutAssert& a) { return a.ofInstanceCheck && these.count(a.instanceTy) != 0; });
    }
    const std::vector<const Ty*> ordered = impl->shortestNamesFirst(instances);
    const auto first = std::find_if(ordered.begin(), ordered.end(), meetsBound);
    endless = first != ordered.end();
    std::unique_lock lock(impl->checkerErrorsMutex);
    if (endless && !impl->classInstanceErrors.count(*first))
    {
      lock.unlock();
      impl->reportWithoutEnd(*first, "too");
    }
  }
  from += since.size();
  impl->instanceChecksStanding = from;
  impl->instancesChecked += instances.size();
  return !endless && !basesEndless;
}

size_t GlobalScope::instancesChecked() const { return impl->instancesChecked.load(); }

void GlobalScope::forgetInstanceChecks()
{
  if (impl->checksOfAll || !recordingDependencies)
    return impl->checkAllInstancesAgain();
  impl->checksPartly = true;
  // The instances that edits took out of the tables since the last call: what one of them reads is no longer found (invalidateReaders),
  // so a check that asked for it asks again, and has it made again.
  std::unordered_set<const void*> dropped;
  for (size_t& n = impl->droppedInstancesKnown; n < impl->droppedInstances.size(); ++n)
    dropped.insert(impl->droppedInstances[n].get());
  for (size_t& n = impl->droppedClassesKnown; n < impl->droppedClasses.size(); ++n)
    dropped.insert(impl->droppedClasses[n].get());
  // (Until 2026-12-24 an instance's error stayed when an edit of another file had made it right.)
  std::unordered_set<const Ty*> wrong;
  {
    std::lock_guard lock(impl->checkerErrorsMutex);
    for (const auto& [cls, errors] : impl->classInstanceErrors)
      wrong.insert(cls);
  }
  if (!dropped.empty() || !wrong.empty())
    impl->checkAgainWhere([&](Impl::InstanceChecks& c)
    {
      if (!wrong.empty() && std::any_of(c.instances.begin(), c.instances.end(), [&](const Ty* t) { return wrong.count(t) != 0; }))
        return true;
      if (!dropped.empty())
        for (auto [kind, what] : c.deps.list.uses())
          if ((kind == USE_Instance || kind == USE_ClassInstance) && dropped.count(what))
            return true;
      return false;
    });
  std::unordered_set<const Decl*> takenOut;
  bool takenSince = false; // (since the last call)
  {
    std::lock_guard lock(impl->takenOutMutex);
    takenSince = std::exchange(impl->takenOutForgotten, impl->takenOut.size()) != impl->takenOut.size();
    if (takenSince || !impl->checkedAgain.empty())
      takenOut = impl->takenOut;
  }
  if (impl->checkedAgain.empty() && !takenSince)
    return;
  std::unordered_set<const Ty*> again;
  bool gone = false;
  for (Impl::InstanceChecks* c : impl->checkedAgain)
  {
    c->deps.list = {};
    again.insert(c->instances.begin(), c->instances.end());
    // (one made of what an edit took out is checked no more: checkClassInstances)
    std::erase_if(c->instances, [&](const Ty* t) { return Impl::madeOf(t, takenOut); });
    gone = gone || c->instances.empty();
  }
  if (gone)
  {
    std::erase_if(impl->checkedAgain, [](const Impl::InstanceChecks* c) { return c->instances.empty(); });
    std::erase_if(impl->newestChecks, [](const auto& newest) { return newest.second->instances.empty(); });
    std::erase_if(impl->instanceChecks, [](const auto& c) { return c->instances.empty(); });
  }
  // What they reported goes, and the asserts they left to the code generator's layouts (`static_assert(sizeof(T) <= 8)` of a class): the
  // checks leave them again, for the instances there are now. Until 2026-12-15 they stayed, and of an instance's two the code generator
  // took the first, the old one: a class whose head an edit changed, made again under its name, was checked as the old class, SILENTLY:
  // `Box<Small>` built, its assert of 8 bytes at most passed, after a base of 16 bytes was added to Small, where a build from scratch
  // fails (found by the edit fuzzer, seed 159, library/atomic_ref, as a missing error:
  // kpp/server_class_instance_s_static_assert_follows_its_argument_s_new_base).
  std::lock_guard lock(impl->checkerErrorsMutex);
  std::erase_if(impl->layoutAsserts, [&](const Impl::LayoutAssert& a)
                { return a.ofInstanceCheck && (again.count(a.instanceTy) || (takenSince && Impl::madeOf(a.instanceTy, takenOut))); });
  std::erase_if(impl->classInstanceErrors, [&](const auto& found) { return again.count(found.first) != 0; });
}

// Has the class instances checked again by the next checks whose record `changed` says yes to.
auto GlobalScope::Impl::checkAgainWhere(const std::function<bool(InstanceChecks&)>& changed) -> void
{
  constexpr size_t part = 64;
  std::vector<std::vector<InstanceChecks*>> found((instanceChecks.size() + part - 1) / part);
  parallelFor(found.size(), std::max(1u, std::thread::hardware_concurrency()), [&](size_t i)
  {
    for (size_t k = i * part, end = std::min(instanceChecks.size(), (i + 1) * part); k < end; ++k)
      if (InstanceChecks& c = *instanceChecks[k]; !c.again && changed(c))
      {
        c.again = true;
        found[i].push_back(&c);
      }
  });
  for (const std::vector<InstanceChecks*>& some : found)
    checkedAgain.insert(checkedAgain.end(), some.begin(), some.end());
}

// Has every class instance checked again by the next checks, as if none had been.
auto GlobalScope::Impl::checkAllInstancesAgain() -> void
{
  instanceChecksStanding = 0;
  instanceChecks.clear();
  newestChecks.clear();
  checkedAgain.clear();
  checksPartly = checksOfAll = false;
  droppedInstancesKnown = droppedInstances.size();
  droppedClassesKnown = droppedClasses.size();
  {
    std::lock_guard lock(takenOutMutex);
    takenOutForgotten = takenOut.size();
  }
  std::lock_guard lock(checkerErrorsMutex);
  std::erase_if(layoutAsserts, [](const LayoutAssert& a) { return a.ofInstanceCheck; });
  classInstanceErrors.clear();
}

void GlobalScope::takeOut(const std::unordered_set<Node*>& nodes)
{
  std::lock_guard lock(impl->takenOutMutex);
  for (Node* n : nodes)
    if (n->kind == NodeKind::ClassDecl || n->kind == NodeKind::EnumDecl)
      impl->takenOut.insert(static_cast<const Decl*>(n));
}

void GlobalScope::layoutAssertFailed() { impl->layoutAssertsFail = true; }

std::string GlobalScope::undecidedInstanceError(bool layoutsToo)
{
  layoutsToo = impl->layoutAssertsFail.exchange(false) || layoutsToo; // (one that failed in the build before may be gone)
  // (The initializers that constants read are checked once the edit's code is generated, as in a build from scratch: rebuildModules.
  // Checked here, before it, one was who first asked for an instance that only its evaluation runs, and the error of a static_assert in
  // that one named the place, "asked for at limits.kpp:13": spec kpp/server_error_in_an_instance_that_only_a_constant_runs.)
  const bool partly = impl->checksPartly;
  checkInstanceStaticAsserts(0, 0, false);
  // (with KPP_CHECK_BARRIER, the specification's runs, all are checked again too, and compared)
  static const bool compared = std::getenv("KPP_CHECK_BARRIER") != nullptr;
  if (partly && compared)
    impl->compareInstanceChecks(*this);
  std::vector<const Ty*> found;
  std::vector<Impl::LayoutAssert> asserts;
  {
    std::lock_guard lock(impl->checkerErrorsMutex);
    for (const auto& [cls, errors] : impl->classInstanceErrors)
      found.push_back(cls);
    for (const Impl::LayoutAssert& a : impl->layoutAsserts)
      if (layoutsToo && a.ofInstanceCheck)
        asserts.push_back(a);
  }
  // Whether a walk asks for cls, itself or through other instances (what the checks alone made is there too: `Box<T>().value` in
  // the decltype of an alias of Inner<T> makes Box<int32> for the check of Inner<int32>).
  std::unordered_map<const void*, bool> known;
  bool indexed = false;
  auto asked = [&](const Ty* cls)
  {
    if (!std::exchange(indexed, true))
      impl->indexAskers();
    return impl->classAskedFromARoot(cls, known);
  };
  std::string undecided;
  for (const Ty* cls : found)
    if (undecided.empty() && !asked(cls))
      undecided = impl->types.toString(cls, &impl->symbols);
  // (one left to the code generator's layouts, which decide it once this build cannot be made from scratch any more: by the
  // checker's own layouts, where they say that it holds)
  std::vector<uint8_t> holds(asserts.size());
  const size_t threads = std::min<size_t>(std::max(1u, std::thread::hardware_concurrency()), std::max<size_t>(1, asserts.size() / 64));
  parallelFor(asserts.size(), unsigned(threads), [&](size_t i)
  {
    auto* c = static_cast<ClassDecl*>(asserts[i].instanceTy->decl);
    LocalStack params(c);
    for (Decl* p : Impl::effectiveParams(c))
      params.push(static_cast<TemplateParamDecl*>(p)->name, p);
    const Subst& subst = asserts[i].subst;
    Impl::TypeContext ctx{c->ownScope ? c->ownScope : impl->lexicalScopeOf(c), &params, subst.empty() ? nullptr : &subst,
                          c->file ? c->file->tokens : nullptr, c->file ? c->file->text : std::string_view()};
    Impl::TokenScope tokenScope(ctx.tokens, ctx.text);
    Dependencies dropped; // (asked at each edit: what it reads is no unit's, nor outside of all)
    const RecordReads into(&dropped);
    holds[i] = impl->constCondition(asserts[i].decl->cond, ctx, 0) == std::optional<bool>(true);
  });
  for (size_t i = 0; i < asserts.size(); ++i)
    if (undecided.empty() && !holds[i] && !asked(asserts[i].instanceTy))
      undecided = impl->types.toString(asserts[i].instanceTy, &impl->symbols);
  if (indexed && !impl->program)
    impl->forgetAskers();
  return undecided;
}

std::vector<const Ty*> GlobalScope::askedByNoWalk(const std::vector<const Ty*>& classes)
{
  std::vector<const Ty*> found;
  if (classes.empty())
    return found;
  impl->indexAskers();
  std::unordered_map<const void*, bool> known;
  for (const Ty* cls : classes)
    if (!impl->classAskedFromARoot(impl->types.unqualified(cls), known))
      found.push_back(cls);
  if (!impl->program)
    impl->forgetAskers();
  return found;
}

// What the checks of the class instances say, some of them checked again for an edit, is what they say when all are checked again: an error
// of kpp's where it is not. The records stay as they were, so that the next edit is followed as in a build without the comparison.
auto GlobalScope::Impl::compareInstanceChecks(GlobalScope& global) -> void
{
  struct Said
  {
    std::map<const Ty*, std::multiset<std::string>> errors;
    std::multiset<std::pair<const Ty*, const Decl*>> asserts;
    size_t instances = 0;
  };
  auto said = [&]
  {
    Said out;
    std::lock_guard lock(checkerErrorsMutex);
    for (const auto& [cls, errors] : classInstanceErrors)
      for (const CheckerError& e : errors)
        out.errors[cls].insert(e.text());
    for (const LayoutAssert& a : layoutAsserts)
      if (a.ofInstanceCheck)
        out.asserts.insert({a.instanceTy, a.decl});
    out.instances = types.instancesLookedInto(0).size();
    return out;
  };
  const Said kept = said();
  auto records = std::move(instanceChecks);
  auto newest = std::move(newestChecks);
  const bool all = checksOfAll;
  const size_t checked = instancesChecked;
  checkAllInstancesAgain();
  global.checkInstanceStaticAsserts(0, 0, false);
  const Said now = said();
  instanceChecks = std::move(records);
  newestChecks = std::move(newest);
  checksOfAll = all;
  instancesChecked = checked;
  std::string other = kept.instances != now.instances ? std::to_string(now.instances - kept.instances) + " further instances looked into" : std::string();
  auto differs = [&](const auto& these, const auto& those, const char* which)
  {
    for (const auto& [cls, what] : these)
      if (auto it = those.find(cls); it == those.end() || it->second != what)
        other = types.toString(cls, &symbols) + which;
  };
  differs(kept.errors, now.errors, ", an error of which stays");
  differs(now.errors, kept.errors, ", an error of which is missing");
  for (const auto* list : {&kept.asserts, &now.asserts})
    for (const auto& a : *list)
      if (kept.asserts.count(a) != now.asserts.count(a))
        other = types.toString(a.first, &symbols) + ", an assert of which is left to the layouts " +
                (kept.asserts.count(a) > now.asserts.count(a) ? "no more" : "now");
  if (!other.empty())
    std::fprintf(stderr, "error: KPP_CHECK_BARRIER: an edit's checks of some class instances are not those of all: %s (kpp's error)\n", other.c_str());
}

std::vector<std::string> GlobalScope::checkerErrors(size_t instancesChecked, const std::vector<std::string>& codegenErrors)
{
  checkInstanceStaticAsserts(instancesChecked);
  impl->askQuestionsLeft();
  // By file, then line number, then text: as a build outside a compile server writes them, a
  // server's marked places too (plainDiagnostic, source.hpp).
  auto key = [](const std::string& marked)
  {
    std::string e = plainDiagnostic(marked);
    size_t error = e.find(": error: ");
    size_t colon = e.rfind(':', error == std::string::npos ? std::string::npos : error - 1);
    if (error == std::string::npos || colon == std::string::npos || colon == 0)
      return std::make_tuple(e, 0L, e);
    return std::make_tuple(e.substr(0, colon), std::strtol(e.c_str() + colon + 1, nullptr, 10), e);
  };
  // An error without the instance it names, `... (in T = int32)`, `... (in inner<int32>(int32), requested by main())`.
  auto withoutInstance = [](const std::string& text) { return text.substr(0, text.find(" (in ")); };
  std::unordered_set<std::string> said;
  for (const std::string& e : codegenErrors)
    said.insert(withoutInstance(e));
  auto saidByCodegen = [&](const CheckerError& e) { return e.codegenSays && !said.empty() && said.count(withoutInstance(e.text())) != 0; };
  const bool missing = missingNameReported();
  std::unordered_map<const Ty*, bool> holdUnknown; // (CheckerError::madeFor)
  if (missing)
  {
    {
      std::lock_guard lock(impl->checkerErrorsMutex);
      auto note = [&](const CheckerError& e)
      {
        for (const Ty* t : e.madeFor)
          holdUnknown.emplace(t, false);
      };
      auto take = [&](const auto& errorsOf, auto shown)
      {
        for (const auto& [of, errors] : errorsOf)
          if (shown(of))
            for (const CheckerError& e : errors)
              note(e);
      };
      for (const auto& [e, units] : impl->checkerErrorSet)
        note(e); // (an instance's static data member's or default member initializer's, whose walk no function owns)
      take(impl->classInstanceErrors, [](const Ty*) { return true; });
      take(impl->instanceAssertErrors, [&](const FunctionDecl* f) { return impl->used(f); });
      take(impl->instanceNameErrors, [&](const FunctionDecl* f) { return impl->used(f); });
      take(impl->instanceDefaultErrors, [&](const ParamDecl* p) { return impl->used(p); });
      take(impl->instanceInitializerErrors, [&](const void* check) { return impl->used(check); });
      take(impl->instanceLambdaErrors, [&](const LambdaExpr* l) { return impl->used(l); });
    }
    Dependencies dropped; // (no unit of the program's reads this)
    RecordInto into(&dropped);
    for (auto& [t, holds] : holdUnknown)
      holds = impl->holdsUnknown(t);
  }
  std::lock_guard lock(impl->checkerErrorsMutex);
  std::unordered_set<std::string> all; // (rendered: two errors that read the same are one)
  std::unordered_set<std::string> messages;
  struct HeldBack
  {
    const CheckerError* error;
    ErrorLists beside;
  };
  std::vector<HeldBack> heldBack; // (those that another error in their text hides, which may be hidden itself)
  auto ofUnknown = [&](const CheckerError& e) { return missing && std::any_of(e.madeFor.begin(), e.madeFor.end(), [&](const Ty* t) { return holdUnknown.at(t); }); };
  // (the name's own error is shown, the program's or one of beside, the errors of the same instance)
  auto hidden = [&](const CheckerError& e, const ErrorLists& beside)
  {
    auto misses = [](const auto* errors) { return std::any_of(errors->begin(), errors->end(), [](const CheckerError& other) { return other.missesName(); }); };
    if (e.alone && impl->errorOn(e.file, e.because, beside, [&](const CheckerError& other) { return other.because != e.because && !other.follows; }))
    {
      heldBack.push_back({&e, beside}); // (one that follows is not shown beside this one)
      return true;
    }
    if ((e.follows || e.because) && (missing || std::any_of(beside.begin(), beside.end(), misses)) &&
        (e.follows || impl->errorOn(e.file, e.because, beside, [&](const CheckerError& other) { return other.because != e.because; })))
      return true;
    return ofUnknown(e);
  };
  auto say = [&](const CheckerError& e, const ErrorLists& beside)
  {
    if (saidByCodegen(e) || hidden(e, beside))
      return;
    std::string text = e.text();
    messages.insert(text);
    all.insert(std::move(text));
  };
  // (what an instance's code fails at in the words of the template, `the bound of the array row is no constant`, is no instance's own)
  ErrorLists instances;
  for (const auto* table : {&impl->instanceNameErrors, &impl->instanceAssertErrors})
    for (const auto& [f, errors] : *table)
      if (impl->used(f))
        instances.push_back(&errors);
  for (const auto& [e, units] : impl->checkerErrorSet)
    say(e, instances);
  // (one that the template's own walk reported is that error)
  const std::unordered_set<std::string> plain = messages;
  for (const auto& [cls, errors] : impl->classInstanceErrors)
    for (const CheckerError& e : errors)
      if (!plain.count(withoutInstance(e.text())))
        say(e, {&errors});
  for (const auto& [f, errors] : impl->instanceAssertErrors)
    if (impl->used(f))
      for (const CheckerError& e : errors)
        if (!hidden(e, impl->errorsOfInstance(f)))
          all.insert(e.text());
  // A function argument's braces in template code, which its instances decide: one error where they agree on the fix
  // (no instance named, as the same at every thread count); where it differs by instance
  // (`ScriptObjectHelper<T>::SelectAction({a, b})`, a specialization's parameter in each) no one fix fits the line, so
  // none is offered, each instance naming its type (the editor's fix and C's converter wrote one instance's type).
  static const std::string bracedFix = "the braces of a function argument name their type: write `";
  // (an instance whose type no fix can write, of a class local to a function, `Info<Hull>{...}`, disagrees with every
  // fix: Unreal's TFastWindingTree<FHullMeshWrapper>, given TFastWindingTree<FDynamicMesh3>'s fix by C's converter)
  static const std::string bracedNoFix = "the braces of a function argument name their type: ";
  std::map<std::pair<const ParsedFile*, uint32_t>, std::set<std::string>> bracedFixes;
  for (const auto& [f, errors] : impl->instanceNameErrors)
  {
    if (!impl->used(f))
      continue;
    for (const CheckerError& e : errors)
    {
      if (size_t at = e.message.find(bracedFix); at != std::string::npos)
      {
        if (size_t end = e.message.find('`', at + bracedFix.size()); end != std::string::npos)
          bracedFixes[{e.file, e.token}].insert(e.message.substr(at + bracedFix.size(), end - at - bracedFix.size()));
      }
      else if (e.message.find(bracedNoFix) != std::string::npos)
        bracedFixes[{e.file, e.token}].insert(std::string()); // (no fix: no text a fix has)
    }
  }
  // (one the template's own walk reported at the definition already is that error, whichever walk
  // ran first)
  for (const auto& [f, errors] : impl->instanceNameErrors)
    if (impl->used(f))
      for (const CheckerError& e : errors)
      {
        if (saidByCodegen(e) || hidden(e, impl->errorsOfInstance(f)))
          continue;
        CheckerError shown = e;
        if (auto fixes = bracedFixes.find({e.file, e.token}); fixes != bracedFixes.end() && fixes->second.size() == 1)
          if (size_t in = shown.message.find(" (in "); in != std::string::npos && shown.message.find(bracedFix) != std::string::npos)
            shown.message.erase(in); // (every instance's: one error)
        if (auto fixes = bracedFixes.find({e.file, e.token}); fixes != bracedFixes.end() && fixes->second.size() > 1)
          if (size_t at = shown.message.find(bracedFix); at != std::string::npos)
            if (size_t fixEnd = shown.message.find('`', at + bracedFix.size()); fixEnd != std::string::npos)
              if (size_t oldStart = shown.message.find(", not `", fixEnd); oldStart == fixEnd + 1)
                if (size_t oldEnd = shown.message.find('`', oldStart + 7); oldEnd != std::string::npos)
                {
                  std::string fix = shown.message.substr(at + bracedFix.size(), fixEnd - at - bracedFix.size());
                  shown.message = shown.message.substr(0, at) + "the braces of a function argument name their type, here " + fix +
                                  ", another in another instance, so no fix fits the line" + shown.message.substr(oldEnd + 1);
                }
        if (std::string text = shown.text(); !messages.count(withoutInstance(text)))
          all.insert(std::move(text));
      }
  // An instance's default argument where a call uses it: not one a walk of plain code found too.
  for (const auto& [p, errors] : impl->instanceDefaultErrors)
    if (impl->used(p))
      for (const CheckerError& e : errors)
        if (std::string text = e.text(); !messages.count(withoutInstance(text)) && !saidByCodegen(e) && !hidden(e, {&errors}))
          all.insert(std::move(text));
  // An instance's initializer where code that counts uses it (instanceInitializer, checkReadInitializers): likewise.
  for (const auto& [check, errors] : impl->instanceInitializerErrors)
    if (impl->used(check))
      for (const CheckerError& e : errors)
        if (std::string text = e.text(); !messages.count(withoutInstance(text)) && !saidByCodegen(e) && !hidden(e, {&errors}))
          all.insert(std::move(text));
  // A generic lambda's call operator's for a call's arguments: not one the lambda's walk where it is written found too, in
  // plain code or in the instance around it (`T inner = 9;` in its body is Holder<Number>'s, whatever the call's arguments),
  // whose instance is a beginning of this one's (`in T = Number` of `in T = Number, __auto_0 = int32`); the shorter first,
  // a lambda's around another's (the same at every thread count).
  std::vector<std::string> lambdaErrors;
  for (const auto& [l, errors] : impl->instanceLambdaErrors)
    if (impl->used(l))
      for (const CheckerError& e : errors)
        if (!saidByCodegen(e) && !hidden(e, {&errors}))
          lambdaErrors.push_back(e.text());
  std::sort(lambdaErrors.begin(), lambdaErrors.end(), [](const std::string& a, const std::string& b) {
    return a.size() != b.size() ? a.size() < b.size() : a < b;
  });
  for (std::string& text : lambdaErrors)
  {
    size_t in = text.find(" (in ");
    bool known = messages.count(text.substr(0, in)) > 0;
    if (in != std::string::npos)
      for (size_t comma = text.find(", ", in); !known && comma != std::string::npos; comma = text.find(", ", comma + 2))
        known = all.count(text.substr(0, comma) + ")") > 0;
    if (!known)
      all.insert(std::move(text));
  }
  // Of errors that hide each other (each one's text names what the other is in, two enumerators of one enumeration) the first is shown.
  std::sort(heldBack.begin(), heldBack.end(), [&](const HeldBack& a, const HeldBack& b) { return key(a.error->text()) < key(b.error->text()); });
  for (const auto& [error, beside] : heldBack)
  {
    auto shown = [&, because = error->because](const CheckerError& other)
    {
      return other.because != because && !other.follows && (saidByCodegen(other) || all.count(other.text()));
    };
    if (std::string text = error->text(); !ofUnknown(*error) && !messages.count(withoutInstance(text)) && !impl->errorOn(error->file, error->because, beside, shown))
      all.insert(std::move(text));
  }
  std::vector<std::string> out(all.begin(), all.end());
  std::sort(out.begin(), out.end(), [&](const std::string& a, const std::string& b) { return key(a) < key(b); });
  return out;
}

std::vector<std::string> GlobalScope::checkerWarnings()
{
  std::lock_guard lock(impl->checkerErrorsMutex);
  std::vector<std::pair<std::pair<std::string, uint32_t>, std::string>> keyed;
  for (const auto& [w, units] : impl->checkerWarningSet)
    keyed.push_back({{w.file ? w.file->path : std::string(), w.token}, Impl::locationOf(w.file, w.token) + ": warning: " + w.message});
  for (const auto& [f, warnings] : impl->instanceWarnings)
    if (impl->used(f))
      for (const CheckerError& w : warnings)
        keyed.push_back({{w.file ? w.file->path : std::string(), w.token}, Impl::locationOf(w.file, w.token) + ": warning: " + w.message});
  for (const auto& [check, warnings] : impl->instanceInitializerWarnings)
    if (impl->used(check))
      for (const CheckerError& w : warnings)
        keyed.push_back({{w.file ? w.file->path : std::string(), w.token}, Impl::locationOf(w.file, w.token) + ": warning: " + w.message});
  std::sort(keyed.begin(), keyed.end());
  std::vector<std::string> out;
  for (auto& [key, text] : keyed)
    if (out.empty() || out.back() != text)
      out.push_back(std::move(text));
  return out;
}

bool GlobalScope::hasCheckerErrors()
{
  std::lock_guard lock(impl->checkerErrorsMutex);
  return impl->anyCheckerError([](const CheckerError&) { return true; });
}

bool GlobalScope::hasCheckerErrorsCodegenFails()
{
  std::lock_guard lock(impl->checkerErrorsMutex);
  return impl->anyCheckerError([](const CheckerError& e) { return !e.unused; });
}

void GlobalScope::copyUsed(const void* copy)
{
  if (impl->usedCopies.insert(copy)) // (its shard's lock alone: Impl::UsedCopies)
    impl->constCountedChanged();
}

void GlobalScope::forgetUsedCopies()
{
  // What an earlier generation alone asked for and whose check found an error of its own, or left a static_assert to the layouts, is
  // made anew where this one asks for it: until 2026-12-22 the error of a generic lambda that a static member's initializer calls stayed
  // when nothing named that member any more, until the compile server started anew (spec kpp/server_error_of_a_use_that_an_edit_takes_out).
  const std::vector<Impl::InstanceRecord*> failed = impl->lateWithErrors();
  std::unordered_set<Impl::InstanceRecord*> drop(failed.begin(), failed.end());
  impl->takeOutLate(drop);
  parallelFor(std::size(impl->instanceShards), std::max(1u, std::thread::hardware_concurrency()), [&](size_t i)
  {
    Impl::InstanceShard& shard = impl->instanceShards[i];
    std::lock_guard lock(shard.mutex);
    for (auto& [key, record] : shard.map)
      record->generated.store(false, std::memory_order_relaxed);
  });
  std::lock_guard lock(impl->checkerErrorsMutex);
  impl->usedCopies.clear();
  impl->usesSetAside.clear();
  impl->setAsideBefore.clear();
  impl->constCountedStale = true;
}

bool GlobalScope::declaredInCopy(const FunctionDecl* f)
{
  for (const Decl* p = f ? f->parent : nullptr; p; p = p->parent)
    if (p->kind == NodeKind::FunctionDecl && (p->attributes & ATTR_InstanceCopy))
      return true;
  return false;
}

std::vector<const void*> GlobalScope::countingUses(std::vector<const FunctionDecl*>& functions)
{
  std::lock_guard lock(impl->checkerErrorsMutex);
  // From what is wrong back to what runs or reads it.
  std::unordered_set<const void*> reached = impl->wrongCopies();
  if (reached.empty())
    return {};
  for (const auto* table : {&impl->instanceAssertErrors, &impl->instanceNameErrors, &impl->instanceWarnings})
    for (const auto& [f, found] : *table)
      if (!f->instanceMark && !declaredInCopy(f) && reached.erase(f) && impl->usedCopies.contains(f))
        functions.push_back(f);
  const std::unordered_map<const void*, std::vector<const void*>>& usersOf = impl->askWhatRan(reached).by;
  std::vector<const void*> out, pending(reached.begin(), reached.end());
  while (!pending.empty())
  {
    const void* copy = pending.back();
    pending.pop_back();
    if (impl->usedCopies.contains(copy))
      out.push_back(copy);
    if (auto users = usersOf.find(copy); users != usersOf.end())
      for (const void* user : users->second)
        if (reached.insert(user).second)
          pending.push_back(user);
  }
  return out;
}

std::unordered_map<const void*, const void*> GlobalScope::olderCopies(const std::unordered_set<const void*>& of)
{
  std::lock_guard lock(impl->checkerErrorsMutex);
  std::unordered_map<const void*, const void*> older;
  for (const void* copy : of)
    if (auto it = impl->firstCopies.find(static_cast<const Node*>(copy)); it != impl->firstCopies.end())
      older.emplace(it->second, copy);
  if (!older.empty())
    for (const auto& [copy, first] : impl->firstCopies)
      if (auto it = older.find(first); it != older.end() && copy != it->second)
        older.emplace(copy, it->second);
  return older;
}

// Each step finds what ran the copies asked about, and the next one asks about those that were not yet: one or two steps, most times.
void GlobalScope::Impl::askWhatRanThese(std::unordered_set<const void*> asked) const
{
  const ConstRuns::Whole whole(constRuns);
  size_t walks = 0;
  for (const ConstRuns::Shard& shard : constRuns.shards)
    walks += shard.in.size();
  const unsigned threads = unsigned(std::min<size_t>(std::max(1u, std::thread::hardware_concurrency()), walks / 1024 + 1));
  while (!asked.empty())
  {
    for (const void* copy : asked)
      runsAsked.by.try_emplace(copy);
    std::vector<std::vector<std::pair<const void*, const void*>>> found(constRuns.shards.size() + 1); // (what ran, and the copy)
    parallelFor(constRuns.shards.size(), threads, [&](size_t i)
    {
      for (const auto& [in, ran] : constRuns.shards[i].in)
        for (const void* copy : ran.copies)
          if (asked.count(copy))
            found[i].push_back({in, copy});
    });
    for (const auto& [read, check] : initializerChecks)
      if (asked.count(check))
        found.back().push_back({read, check});
    asked.clear();
    for (const std::vector<std::pair<const void*, const void*>>& part : found)
      for (auto [by, copy] : part)
      {
        runsAsked.by[copy].push_back(by);
        if (!runsAsked.by.count(by))
          asked.insert(by);
      }
  }
  // Those that code generation used or that plain code's constants ran count, and what a constant of one that counts ran.
  std::unordered_map<const void*, std::vector<const void*>> ran;
  std::vector<const void*> counting;
  for (const auto& [copy, by] : runsAsked.by)
  {
    for (const void* user : by)
      ran[user].push_back(copy);
    const ConstRuns::Shard& shard = constRuns.of(copy);
    if (auto plain = shard.plain.find(copy); usedCopies.contains(copy) || (plain != shard.plain.end() && !plain->second.empty()))
      counting.push_back(copy);
  }
  runsAsked.counting.clear();
  while (!counting.empty())
  {
    const void* copy = counting.back();
    counting.pop_back();
    if (runsAsked.counting.insert(copy).second)
      if (auto it = ran.find(copy); it != ran.end())
        counting.insert(counting.end(), it->second.begin(), it->second.end());
  }
}

void GlobalScope::Impl::noteCounted()
{
  if (std::exchange(countedNoted, true))
    return;
  std::vector<const FunctionDecl*> functions;
  const std::vector<const void*> counting = outer->countingUses(functions);
  countedBefore.insert(counting.begin(), counting.end());
}

bool GlobalScope::forgetUses(const std::vector<const void*>& copies)
{
  std::lock_guard lock(impl->checkerErrorsMutex);
  for (const void* copy : copies)
    if (impl->setAsideBefore.count(copy) || (impl->countedNoted && !impl->countedBefore.count(copy)))
      impl->usedCopies.erase(copy);
  impl->constCountedStale = true;
  std::unordered_set<const void*> counted;
  for (const void* copy : impl->wrongCopies())
    if (impl->used(copy))
      counted.insert(copy);
  for (const void* copy : copies)
    impl->usedCopies.erase(copy);
  impl->constCountedStale = true;
  return std::all_of(counted.begin(), counted.end(), [&](const void* copy) { return impl->used(copy); });
}

void GlobalScope::setUsesAside(const std::vector<const void*>& copies)
{
  std::lock_guard lock(impl->checkerErrorsMutex);
  impl->usesSetAside.insert(copies.begin(), copies.end());
}

void GlobalScope::countSetAside()
{
  std::lock_guard lock(impl->checkerErrorsMutex);
  impl->setAsideBefore.clear();
  for (const void* copy : std::exchange(impl->usesSetAside, {}))
    impl->setAsideBefore.insert(impl->currentCopyOf(static_cast<const Node*>(copy)));
  for (const void* copy : impl->setAsideBefore)
    impl->usedCopies.insert(copy);
  if (!impl->setAsideBefore.empty())
    impl->constCountedStale = true;
}

void GlobalScope::countUses() noexcept
{
  try
  {
    std::lock_guard lock(impl->checkerErrorsMutex);
    if (!impl->codeGenerated)
      return;
    for (const void* copy : impl->wrongCopies())
      if (!impl->usedCopies.contains(copy))
      {
        impl->askWhatRan(std::initializer_list<const void*>{copy});
        return;
      }
  }
  catch (const std::bad_alloc&) // (whoever asks next finds them, or tells that there is no memory)
  {
  }
}

size_t GlobalScope::unusedFailedAsserts()
{
  std::lock_guard lock(impl->checkerErrorsMutex);
  size_t n = 0;
  for (const auto& [f, errors] : impl->instanceAssertErrors)
    if (!impl->used(f))
      n += errors.size();
  return n;
}

void GlobalScope::setCodeGenerated(bool generated)
{
  std::lock_guard lock(impl->checkerErrorsMutex);
  impl->codeGenerated = generated;
}

void GlobalScope::enableAccessErrors() { impl->accessErrors = true; }

void GlobalScope::setConverting(bool converting) { impl->converting = converting; }

void GlobalScope::setDebug(bool debug) { impl->debug = debug; }

bool GlobalScope::isDebug() const { return impl->debug; }

void GlobalScope::setMsvcAbi(bool msvc) { impl->msvcAbi = msvc; }

void GlobalScope::setWindowsTarget(bool windows) { impl->windowsTarget = windows; }

void GlobalScope::setCLongDoubleWider(bool wider) { impl->cLongDoubleWider = wider; }

Decl* GlobalScope::cLongDoubleMember(ClassDecl* c) { return impl->cLongDoubleMember(c); }

GlobalScope::FrontLayouts GlobalScope::takeFrontLayouts()
{
  FrontLayouts out;
  std::lock_guard lock(impl->frontLayoutsMutex);
  for (const auto& [t, layout] : impl->frontLayouts)
    out.sizes.emplace_back(t, layout.first, layout.second);
  for (const auto& [key, offset] : impl->frontOffsets)
    out.offsets.emplace_back(key.first, key.second, offset);
  impl->frontLayouts.clear();
  impl->frontOffsets.clear();
  return out;
}

void GlobalScope::setLP64(bool lp64, bool wcharUnsigned)
{
  impl->cLong64 = lp64;
  impl->types.setDataModel(lp64, wcharUnsigned);
  for (auto& [symbol, t] : impl->builtinNames)
    if (impl->symbols.name(symbol) == "wchar_t")
      t = impl->types.wcharType();
}

std::string GlobalScope::errorOfNoUnit()
{
  std::lock_guard lock(impl->checkerErrorsMutex);
  for (const auto& [e, units] : impl->checkerErrorSet)
    if (units.size() == 1 && !units.front())
      return e.text();
  return {};
}

bool GlobalScope::unitlessErrorIn(const std::string& path)
{
  std::lock_guard lock(impl->checkerErrorsMutex);
  for (const auto& [e, units] : impl->checkerErrorSet)
    if (e.file && e.file->path == path && std::find(units.begin(), units.end(), nullptr) != units.end())
      return true;
  return false;
}

bool GlobalScope::checkerErrorIn(const FunctionDecl* f, const LambdaExpr* lambda)
{
  if (!f && !lambda)
    return false;
  std::lock_guard lock(impl->checkerErrorsMutex);
  if (lambda && impl->instanceLambdaErrors.count(lambda))
    return true; // (a generic lambda's copy for a call: its own errors)
  if (!f)
    return false;
  if (impl->instanceAssertErrors.count(f))
    return true; // (an instance's copy: its own errors)
  if (auto it = impl->instanceNameErrors.find(f); it != impl->instanceNameErrors.end())
    if (std::any_of(it->second.begin(), it->second.end(), [](const CheckerError& e) { return !e.codegenSays; }))
      return true;
  return impl->anyCheckerError([&](const CheckerError& e)
  {
    return e.file == f->file && e.token >= f->token && e.token < f->endToken && !e.codegenSays;
  });
}

bool GlobalScope::checkerErrorWithin(const ParsedFile* file, uint32_t from, uint32_t to, const FunctionDecl* owner, const LambdaExpr* lambda)
{
  if (impl->checkerErrorBetween(file, from, to))
    return true;
  std::lock_guard lock(impl->checkerErrorsMutex);
  for (auto it = impl->everyAlternativeErrors.lower_bound({file, from}); it != impl->everyAlternativeErrors.end() && it->first == file && it->second <= to; ++it)
    return true;
  for (const auto& [check, errors] : impl->instanceInitializerErrors)
    for (const CheckerError& e : errors)
      if (e.file == file && e.token >= from && e.token <= to && !e.codegenSays)
        return true;
  // (owner's own, which its emission reports: an instance's copy's, and those of the elements of a `for constexpr` in it,
  // `Node has no member 'twice' (in m = member node)`; and those of a generic lambda's copy for a call)
  auto here = [&](const std::vector<CheckerError>& errors)
  {
    return std::any_of(errors.begin(), errors.end(), [&](const CheckerError& e) { return e.file == file && e.token >= from && e.token <= to && !e.codegenSays; });
  };
  if (owner)
    for (const auto* table : {&impl->instanceNameErrors, &impl->instanceAssertErrors})
      if (auto it = table->find(owner); it != table->end() && here(it->second))
        return true;
  if (lambda)
    if (auto it = impl->instanceLambdaErrors.find(lambda); it != impl->instanceLambdaErrors.end() && here(it->second))
      return true;
  return false;
}

bool GlobalScope::holdsUnknown(const Ty* t)
{
  return impl->holdsUnknown(t);
}

bool GlobalScope::checkerErrorOn(const ParsedFile* file, Node* n, const FunctionDecl* owner, const LambdaExpr* lambda)
{
  std::lock_guard lock(impl->checkerErrorsMutex);
  return impl->errorOn(file, n, impl->errorsOfInstance(owner, lambda));
}

bool GlobalScope::undeclaredReported(const std::string& name)
{
  const std::string undeclared = "'" + name + "' is not declared", hidden = "'" + name + "' is private to ";
  std::lock_guard lock(impl->checkerErrorsMutex);
  return impl->anyCheckerError([&](const CheckerError& e) { return !e.follows && (e.message.ends_with(undeclared) || e.message.starts_with(hidden)); });
}

bool GlobalScope::missingNameReported(const FunctionDecl* in, const LambdaExpr* lambda)
{
  auto misses = [](const CheckerError& e) { return e.missesName(); };
  std::lock_guard lock(impl->checkerErrorsMutex);
  if (impl->anyCheckerError(misses))
    return true;
  const ErrorLists instance = impl->errorsOfInstance(in, lambda);
  return std::any_of(instance.begin(), instance.end(), [&](const auto* errors) { return std::any_of(errors->begin(), errors->end(), misses); });
}


void GlobalScope::resolveAll(size_t count, unsigned threads, const std::function<void(size_t)>& resolveOne)
{
  // A worker takes the next file while there is one, then what the walks queued.
  std::atomic<size_t> next{0};
  auto worker = [&]
  {
    for (size_t i; (i = next.fetch_add(1)) < count;)
      resolveOne(i);
    typeQueuedInstances();
  };
  threads = std::max(1u, threads);
  queueInstances(threads);
  std::vector<std::thread> pool;
  for (unsigned t = 1; t < threads; ++t)
    pool.emplace_back(worker);
  worker();
  for (auto& t : pool)
    t.join();
  queueInstances(0);
  for (auto& [into, stats] : impl->deferredStats)
    into->add(*stats);
  impl->deferredStats.clear();
}

void GlobalScope::queueInstances(unsigned threads)
{
  std::lock_guard lock(impl->memberTaskMutex);
  impl->memberTasksRunning = int(threads);
  impl->queueMemberBodies.store(threads != 0);
  if (threads == 0)
    impl->memberTasks.clear(); // (none is left, but of a build that ran out of memory)
}

bool GlobalScope::typeQueuedInstances(size_t most)
{
  Impl& im = *impl;
  // This thread at a task, which may queue more: counted among those at work, and the queue not held.
  struct AtTask
  {
    AtTask(Impl& of, std::unique_lock<std::mutex>& held) : im(of), lock(held)
    {
      ++im.memberTasksRunning;
      lock.unlock();
    }
    ~AtTask()
    {
      lock.lock();
      im.memberTaskDone();
    }
    AtTask(const AtTask&) = delete;
    AtTask& operator=(const AtTask&) = delete;

    Impl& im;
    std::unique_lock<std::mutex>& lock;
  };
  std::unique_lock lock(im.memberTaskMutex);
  im.memberTaskDone(); // (what it had of its own)
  for (;;)
  {
    im.memberTaskCv.wait(lock, [&] { return !im.memberTasks.empty() || im.memberTasksRunning == 0; });
    if (im.memberTasks.empty())
      return true;
    if (im.memberTasks.size() > most)
      return false;
    const Impl::MemberTask task = std::move(im.memberTasks.front());
    im.memberTasks.pop_front();
    const AtTask at(im, lock);
    im.runMemberTask(task);
  }
}

void GlobalScope::resolveFile(ParsedFile& file, const std::vector<Token>& tokens, std::string_view text, ResolveStats& stats)
{
  Impl::Walker walker(*impl, stats, LocalStack(&file), tokens, text);
  walker.file = &file;
  walker.queuesBodies = true;
  if (file.libraryNamespace && file.libraryNamespace->ownScope)
    walker.scope = file.libraryNamespace->ownScope; // a scoped library's top level (design.md 16)
  if (impl->structRuleErrors)
    for (const Diagnostic& d : file.structRule)
      impl->reportCheckerError(&file, d.token, d.message);
  walker.walkDecls(file.decls);
}

void GlobalScope::checkDeclarationConditions(const std::vector<std::unique_ptr<ParsedFile>>& files)
{
  Impl& impl = *this->impl;
  impl.forgetErrorsOf({&impl.conditionUnit}); // (the last build's: what is still wrong is said again)
  {
    std::lock_guard lock(impl.conditionUnit.mutex);
    impl.conditionUnit.putBackRewrites();
    impl.conditionUnit.list = {};
  }
  std::vector<ParsedFile*> with;
  for (const std::unique_ptr<ParsedFile>& f : files)
    if (f && !f->declarationConditions.empty() && f->tokens)
      with.push_back(f.get());
  parallelFor(with.size(), with.size() < 64 ? 1 : std::max(1u, std::thread::hardware_concurrency()), [&](size_t i)
  {
    ParsedFile& file = *with[i];
    RecordInto into(&impl.conditionUnit);
    ResolveStats stats;
    Impl::Walker walker(impl, stats, LocalStack(&file), *file.tokens, file.text);
    walker.file = &file;
    if (file.libraryNamespace && file.libraryNamespace->ownScope)
      walker.scope = file.libraryNamespace->ownScope;
    for (const ParsedFile::DeclarationCondition& c : file.declarationConditions)
      walker.checkDeclarationCondition(c);
  });
}

TypeTable& GlobalScope::types() { return impl->types; }


FunctionDecl* GlobalScope::findFreeOperator(uint32_t punctuator, const Ty* lhs, const Ty* rhs, Decl* context, uint32_t at)
{
  std::vector<const Ty*> argTypes{lhs};
  if (rhs)
    argTypes.push_back(rhs);
  FunctionDecl* f = findFree(impl->opSymbols[punctuator], argTypes, context, at);
  if (!f)
    return nullptr;
  // None when the built-in operator on the operands' conversions is the better (the resolver's
  // operatorFunction; an ambiguous one it reported).
  const Ty* friendOf = hiddenFriendClass(f, argTypes);
  Subst friendArgs = friendOf ? impl->substFor(friendOf) : Subst{};
  return impl->freeOperatorAgainstBuiltin(f, friendArgs.empty() ? nullptr : &friendArgs, P(punctuator), argTypes) == 0 ? nullptr : f;
}

FunctionDecl* GlobalScope::findFreeFunction(std::string_view name, const std::vector<const Ty*>& argTypes, Decl* context)
{
  return findFree(impl->symbols.intern(name), argTypes, context);
}

FunctionDecl* GlobalScope::rangeFunction(std::string_view name, const Ty* range, Decl* context)
{
  const LocalStack code(context); // (whose code the loop is in, design.md 15)
  return impl->rangeFunction(impl->symbols.intern(name), range, impl->lexicalScopeOf(context), &code).function;
}

FunctionDecl* GlobalScope::libraryFunction(std::string_view name)
{
  return static_cast<FunctionDecl*>(impl->libraryDecl(name, NodeKind::FunctionDecl));
}

bool GlobalScope::hasImplicitEquality(const Ty* t) { return impl->hasImplicitEquality(t); }

GlobalScope::PartComparison GlobalScope::partComparison(uint32_t op, const Ty* t, ClassDecl* of, bool changeable)
{
  return Impl::Walker::partComparison(*impl, P(op), t, of, changeable);
}

bool GlobalScope::comparesCopies(FunctionDecl* f, const Ty* in) { return impl->comparesCopies(f, impl->substFor(in)); }

bool GlobalScope::ordersPartially(FunctionDecl* f, const Ty* in) { return impl->ordersPartially(f, f ? impl->substFor(in) : Subst{}); }

bool GlobalScope::isLibraryClass(const Ty* t, std::string_view name)
{
  return t && t->kind == TyKind::Class && t->decl && t->decl == impl->libraryDecl(name, NodeKind::ClassDecl);
}

FunctionDecl* GlobalScope::findFree(uint32_t symbol, const std::vector<const Ty*>& argTypes, Decl* context, uint32_t at)
{
  // The arguments' classes' friend functions are candidates beside the namespaces' (hiddenFriendClass
  // gives the class instance of the one chosen); those of several instances of one class template each with its
  // instance's arguments, as the walk's operatorFunction has them (InstanceArgs).
  Subst friendArgs;
  Impl::InstanceArgs friendInstances;
  Lookup friends = impl->hiddenFriendLookup(symbol, argTypes, friendArgs, nullptr, &friendInstances);
  Impl::InstanceArgs allInstances; // (friendInstances as entries of `all`, below)
  allInstances.substs = friendInstances.substs;
  allInstances.classes = friendInstances.classes;
  auto choose = [&](const Lookup& look) -> FunctionDecl*
  {
    Impl::EntrySubsts entrySubsts;
    const std::vector<const Subst*>* each = entrySubsts.build(allInstances.empty() ? nullptr : &allInstances, &friendArgs) ? &entrySubsts.perEntry : nullptr;
    std::vector<FunctionDecl*> candidates;
    std::vector<const Subst*> substs;
    if (look.overloads)
    {
      for (size_t i = 0; i < look.overloads->size(); ++i)
        if (const Entry& e = (*look.overloads)[i]; e.decl && e.decl->kind == NodeKind::FunctionDecl)
        {
          candidates.push_back(static_cast<FunctionDecl*>(e.decl));
          substs.push_back(each && i < each->size() ? (*each)[i] : nullptr);
        }
    }
    else
      candidates.push_back(static_cast<FunctionDecl*>(look.decl));
    bool ambiguous = false;
    return impl->chooseAmong(candidates, argTypes, friendArgs.empty() ? nullptr : &friendArgs, nullptr, ambiguous, nullptr, nullptr, nullptr, nullptr,
                             each && substs.size() == candidates.size() ? &substs : nullptr);
  };
  Impl::DeclContext code;
  code.scope = impl->lexicalScopeOf(context);
  code.params = LocalStack(context);
  if (context && at != UINT32_MAX)
    impl->declContextFor(context, code, at);
  Impl::FreeCandidates found = impl->freeCandidates(symbol, argTypes, code.scope, &code.params);
  std::vector<Entry>& all = found.all;
  allInstances.entry.resize(all.size(), -1); // (none of them a friend)
  if (friends.decl && !friendInstances.empty())
  {
    // (each instance's friends, one declaration as often as the instances have it)
    for (size_t i = 0; i < friends.overloads->size(); ++i)
      if (const Entry& e = (*friends.overloads)[i]; e.decl && e.decl->kind == NodeKind::FunctionDecl && !found.seen.count(e.decl))
      {
        all.push_back(e);
        allInstances.entry.push_back(i < friendInstances.entry.size() ? friendInstances.entry[i] : -1);
      }
  }
  else if (friends.decl)
  {
    found.add(friends);
    allInstances.entry.resize(all.size(), -1);
  }
  if (all.empty())
    return nullptr;
  Lookup merged;
  merged.decl = all[0].decl;
  merged.overloads = &all;
  return choose(merged);
}

const Ty* GlobalScope::hiddenFriendClass(FunctionDecl* f, const std::vector<const Ty*>& argTypes) { return impl->hiddenFriendClass(f, argTypes); }

const Ty* GlobalScope::memberInstance(const Ty* t, FunctionDecl* f, const std::vector<const Ty*>& argTypes, const Ty* object)
{
  return impl->memberInstance(t, f, argTypes, object);
}

const Ty* GlobalScope::memberInstance(const Ty* t, const Decl* member, const Ty* type) { return impl->memberInstance(t, member, type); }

GlobalScope::Deallocation GlobalScope::usualDeallocation(const Ty* t, bool overAligned)
{
  return impl->usualDeallocation(impl->memberFunctions(t, impl->symOperatorDelete), t, overAligned);
}

FunctionDecl* GlobalScope::chooseMember(const Ty* t, const UsingNameDecl* named, const std::vector<const Ty*>& argTypes, const Ty* object, bool templates,
                                        const Ty*& in)
{
  Impl::MemberFunctions set = impl->memberFunctions(t, impl->functionSymbol(named->name));
  if (!templates)
    set.filter([](const FunctionDecl* f) { return f->templateParams.empty(); });
  bool ambiguous = false;
  const Ty* through = nullptr;
  FunctionDecl* f = impl->chooseMember(set, argTypes, object, ambiguous, &through);
  if (f)
    in = closureOfCallOperator(f);
  if (f && !in)
    in = impl->declaringClass(t, f, through);
  return in ? f : nullptr;
}

const Ty* GlobalScope::scalarConversionOf(const Ty* classType) { return impl->scalarConversionOf(classType); }
bool GlobalScope::takesObject(const FunctionDecl* f, const Ty* object) const { return impl->takesObject(f, object); }
const Ty* GlobalScope::subscriptPointerOf(const Ty* object, bool* ambiguousOut) { return impl->subscriptPointerOf(object, ambiguousOut); }
const Ty* GlobalScope::dereferencedPointerOf(const Ty* object)
{
  const Ty* only = impl->scalarConversionOf(object);
  return only && only->kind == TyKind::Pointer ? only : impl->subscriptPointerOf(object, nullptr, true);
}
bool GlobalScope::builtinOperands(uint32_t op, const Ty* l, const Ty* r, const Ty** lc, const Ty** rc, bool* ambiguousOut)
{
  return impl->builtinOperands(P(op), l, r, lc, rc, ambiguousOut);
}

void GlobalScope::noteConvertedDivisions() { impl->convertedDivisionNotes = true; }

std::vector<std::pair<Expr*, std::string>> GlobalScope::convertedDivisionsOf(const ParsedFile& file)
{
  std::lock_guard lock(impl->checkerErrorsMutex);
  std::vector<std::pair<Expr*, std::string>> out;
  for (auto& [at, type] : impl->convertedDivisions)
    if (at.first == &file && !type.empty())
      out.push_back({at.second, type});
  std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.first->token < b.first->token; });
  return out;
}

std::vector<GlobalScope::ExplicitInstantiation> GlobalScope::explicitInstantiationsOf(const ParsedFile& file)
{
  std::vector<ExplicitInstantiation> out;
  auto collect = [&](auto& self, Span<Decl*> decls) -> void
  {
    for (Decl* d : decls)
      if (d->kind == NodeKind::NamespaceDecl)
        self(self, static_cast<NamespaceDecl*>(d)->decls);
      else if (d->kind == NodeKind::ExplicitInstantiationDecl && static_cast<ExplicitInstantiationDecl*>(d)->type)
      {
        LocalStack locals(d);
        Impl::TokenScope tokenScope(file.tokens, file.text);
        if (ExplicitInstantiation e = impl->instantiatedBy(static_cast<ExplicitInstantiationDecl*>(d), impl->contextOf(d, locals, nullptr)); e.cls)
          out.push_back(e);
      }
  };
  collect(collect, file.decls);
  return out;
}

std::vector<std::pair<VariableDecl*, const Ty*>> GlobalScope::specializedStaticMembers()
{
  std::vector<std::pair<VariableDecl*, VariableDecl*>> written; // (the specialization, the member)
  for (const auto& [member, specializations] : impl->variableSpecializations)
    for (VariableDecl* v : specializations)
      written.push_back({v, static_cast<VariableDecl*>(member)});
  std::sort(written.begin(), written.end(), [](const auto& a, const auto& b)
            { return std::make_pair(a.first->file->index, a.first->token) < std::make_pair(b.first->file->index, b.first->token); });
  std::vector<std::pair<VariableDecl*, const Ty*>> out;
  for (const auto& [v, member] : written)
  {
    Impl::TokenScope tokenScope(v->file->tokens, v->file->text);
    if (const Ty* cls = impl->specializedClassOf(v, v->name); cls && !v->file->isImported)
      out.push_back({member, cls});
  }
  return out;
}

ClassDecl* GlobalScope::nestedClassOf(const ClassDecl* cls, Decl* m)
{
  if (m->kind != NodeKind::ClassDecl || !m->templateParams.empty() || (m->flags & DF_Specialization) || static_cast<ClassDecl*>(m)->isClosure)
    return nullptr;
  Decl* def = definitionOf(m);
  auto* c = def && def->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(def) : nullptr;
  return c && c->isDefinition && c->parent == cls ? c : nullptr;
}

void GlobalScope::traceLine(const std::string& fileSuffix, uint32_t line)
{
  impl->whyAt.push_back({fileSuffix, line});
}

namespace
{
  // Whether d gives its name a new entity at the top level: not a forward declaration, an extern
  // declaration of something defined elsewhere, or a specialisation of a template declared
  // elsewhere (`template<> struct Hash<ItemID>` extends the library's Hash). A variable written
  // `extern T x = value;` is a definition, as in C++, so a second definition of x is an error (until
  // 2026-12-05 none was, and one of the two initializers was dropped silently).
  bool claimsTopLevelName(const Decl* d)
  {
    bool initialized = d->kind == NodeKind::VariableDecl && static_cast<const VariableDecl*>(d)->init;
    if ((d->flags & (DF_Specialization | DF_Friend)) || ((d->flags & DF_Extern) && !initialized))
      return false;
    // (a variable template's partial specialisation, `constexpr bool isSaved<T, VoidT<...>> = true`)
    if (d->kind == NodeKind::VariableDecl && !static_cast<const VariableDecl*>(d)->name.empty() && static_cast<const VariableDecl*>(d)->name.last().hasTemplateArgs)
      return false;
    switch (d->kind)
    {
      case NodeKind::ClassDecl: return static_cast<const ClassDecl*>(d)->isDefinition;
      case NodeKind::EnumDecl: return static_cast<const EnumDecl*>(d)->isDefinition;
      // (an unscoped enum's enumerator is a name of the scope around its enum, `COPY` beside a
      // constant COPY: two entities)
      case NodeKind::FunctionDecl: case NodeKind::VariableDecl: case NodeKind::UsingAliasDecl: case NodeKind::EnumeratorDecl: return true;
      // A using-declaration (`using blender::float4;`) gives the scope the name of what it names (design.md, the standard
      // library in std: it reaches the whole program, and a clash is the usual error), not `using enum`, a pack's or an
      // operator's.
      case NodeKind::UsingNameDecl:
      {
        auto* u = static_cast<const UsingNameDecl*>(d);
        return !u->isEnum && !u->isPack && !u->name.empty() && u->name.last().special == 0;
      }
      default: return false;
    }
  }

  // A name only its own file sees: `static` at namespace scope, or in an unnamed namespace.
  bool fileLocal(const Decl* d)
  {
    if ((d->kind == NodeKind::FunctionDecl || d->kind == NodeKind::VariableDecl) && (d->flags & DF_Static))
      return true;
    for (const Decl* p = d->parent; p; p = p->parent)
      if (p->kind == NodeKind::NamespaceDecl && static_cast<const NamespaceDecl*>(p)->name == UINT32_MAX &&
          !static_cast<const NamespaceDecl*>(p)->isInline)
        return true;
    return false;
  }

  std::string whereIs(const Decl* d)
  {
    uint32_t line = 0;
    if (d->file && d->file->tokens && d->token < d->file->tokens->size())
    {
      std::string_view text = d->file->text;
      size_t offset = std::min<size_t>((*d->file->tokens)[d->token].offset, text.size());
      line = 1 + uint32_t(std::count(text.begin(), text.begin() + offset, '\n'));
    }
    return sourceLocation(d->file ? d->file->path : std::string("?"), line);
  }
}

std::vector<std::string> GlobalScope::topLevelClashes(unsigned threads)
{
  std::vector<std::string> out;
  Scope& root = impl->root;
  // Whether two free functions take the same parameters (the same function declared twice): the
  // same types, a template's parameters matched by position; never when a parameter type is
  // unknown or either is constrained (constraints make overloads). A type that an expression or a value of a template's
  // parameters decides (Impl::asPattern) is told by its words.
  auto sameParameters = [&](FunctionDecl* a, FunctionDecl* b)
  {
    // Declaring a function again is fine (`int printf(const char*, ...);`); defining it twice is not.
    if (!a->body || !b->body)
      return false;
    if (a->templateParams.size() != b->templateParams.size() || a->params.size() != b->params.size() || a->requiresClause ||
        b->requiresClause)
      return false;
    const Ty* ta = impl->declaredTypeOf(a, nullptr, 0);
    const Ty* tb = impl->declaredTypeOf(b, nullptr, 0);
    if (!ta || !tb || ta->kind != TyKind::Function || tb->kind != TyKind::Function || ta->variadic != tb->variadic ||
        ta->args.size() != tb->args.size())
      return false;
    Subst s;
    for (size_t i = 0; i < a->templateParams.size(); ++i)
      s.pairs.push_back({b->templateParams[i], impl->types.param(a->templateParams[i])});
    bool decided = false;
    for (size_t i = 0; i < ta->args.size(); ++i)
    {
      const Ty* pb = s.empty() ? tb->args[i] : impl->substitute(tb->args[i], s);
      const bool unknown = !ta->args[i] || Impl::mentionsUnknown(ta->args[i]);
      if ((unknown && s.empty()) || pb != ta->args[i])
        return false;
      decided = decided || unknown;
    }
    return !decided || impl->writtenDifference(a, nullptr, ta, Impl::Words::Qualified) == impl->writtenDifference(b, nullptr, ta, Impl::Words::Qualified);
  };
  // The type a top-level declaration names (a class, an enum, an alias), or null: two declarations
  // naming one type are one name (`typedef struct LoadF {...} LoadF;`, an alias written in two files).
  auto typeNamed = [&](const Decl* d) -> const Ty*
  {
    Decl* m = const_cast<Decl*>(d);
    const Ty* t = nullptr;
    if (!d->templateParams.empty())
      return nullptr;
    if (d->kind == NodeKind::ClassDecl)
      t = impl->types.classType(m, {});
    else if (d->kind == NodeKind::EnumDecl)
      t = impl->enumTypeIn(m, nullptr);
    else if (d->kind == NodeKind::UsingAliasDecl || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)))
      t = impl->declaredTypeOf(m, nullptr, 0);
    return t && t->isKnown() && !Impl::mentionsUnknown(t) ? t : nullptr;
  };
  // Whether two alias templates are one that is declared again ([temp.alias], as C++ takes it in one file too: Unreal's
  // `template<typename ShaderType> using TShaderRef = ...;` in four headers): parameters of the same kinds by position and
  // the same type, b's parameters read as a's, what an expression or a value of them decides told by its words. One with a default
  // argument, a constraint or a parameter that is itself a template is not compared: two templates.
  auto sameAliasTemplate = [&](const Decl* a, const Decl* b)
  {
    if (a->kind != NodeKind::UsingAliasDecl || b->kind != NodeKind::UsingAliasDecl || a->templateParams.empty() ||
        a->templateParams.size() != b->templateParams.size())
      return false;
    Subst s, itself;
    for (size_t i = 0; i < a->templateParams.size(); ++i)
    {
      auto* pa = static_cast<TemplateParamDecl*>(a->templateParams[i]);
      auto* pb = static_cast<TemplateParamDecl*>(b->templateParams[i]);
      if (pa->isType != pb->isType || pa->isPack != pb->isPack || pa->defaultArg || pb->defaultArg || !pa->innerParams.empty() ||
          !pb->innerParams.empty() || (pa->isType && (pa->valueType || pb->valueType)))
        return false;
      const Ty* constant = pa->isType ? nullptr : impl->constantParamType(pa, nullptr, nullptr, 0);
      if (!pa->isType && (!constant || !constant->isKnown() || constant != impl->constantParamType(pb, nullptr, nullptr, 0)))
        return false;
      s.pairs.push_back({pb, impl->types.param(pa)});
      itself.pairs.push_back({pa, impl->types.param(pa)});
    }
    auto written = [&](const Decl* d, const Subst& as) -> const Ty*
    {
      auto* alias = static_cast<UsingAliasDecl*>(const_cast<Decl*>(d));
      const Ty* t = impl->asPattern(impl->declaredTypeOf(alias, nullptr, 0));
      return t ? impl->withComputedNamed(impl->substitute(t, as), alias->type, alias, as, a->templateParams[0]) : nullptr;
    };
    const Ty* ta = written(a, itself);
    return ta && ta == written(b, s);
  };
  // Two declarations of one name that are one entity, or one overload set: functions, two names of
  // one type, one alias template, or one constant written alike in two files (`const auto M_1_2_PI = 0.159154943091895335769;`
  // from a macro of the game's and one of Lua's; in C++ each file had its own, of the same value). A
  // using-declaration is what it names: `using Gpu::Vec4;` beside `using Vec4 = Gpu::Vec4;` is one name, and
  // `using Gpu::count;` beside a function count one overload set; one that names nothing is an error of its own.
  auto together = [&](const Decl* a0, const Decl* b0)
  {
    const Decl* a = impl->throughUsing(const_cast<Decl*>(a0), 0);
    const Decl* b = impl->throughUsing(const_cast<Decl*>(b0), 0);
    if (a == b || a->kind == NodeKind::UsingNameDecl || b->kind == NodeKind::UsingNameDecl)
      return true;
    if (a->kind == NodeKind::FunctionDecl && b->kind == NodeKind::FunctionDecl)
      return true;
    if (const Ty* ta = typeNamed(a); ta && ta == typeNamed(b))
      return true;
    if (sameAliasTemplate(a, b))
      return true;
    std::vector<std::string> sa = Impl::constantSpelling(a);
    return !sa.empty() && sa == Impl::constantSpelling(b);
  };
  // A name local to its file in C++ (`static`, or in an unnamed namespace) is the program's in kpp, which writes a
  // file's own names private (design.md 15; a top-level `static` is the parser's error since 2026-12-06), so one that
  // another declaration also claims is two entities merged: an error, which says to write it private.
  auto clash = [&](const Decl* d, uint32_t symbol, const Decl* other)
  {
    std::string text = whereIs(d) + ": error: '" + std::string(impl->symbols.name(symbol)) + "' is declared here and " +
                       (other->file->isLibrary  ? "in the standard library (" + whereIs(other) + ")"
                        : other->file->isImported ? "in the imported C headers (" + whereIs(other) + ")"
                        : !other->file->library.empty() && other->file->library != d->file->library
                          ? "in the library " + other->file->library + " (" + whereIs(other) + ")"
                          : "at " + whereIs(other));
    if (other->file->isImported)
      text += "; a C header's names are the program's, rename the program's";
    else if (fileLocal(d) || fileLocal(other))
      text += "; a name local to its file in C++ (static, or in an unnamed namespace) is the program's in kpp: write private for a name of its file (design.md 15), or rename one of them";
    else
      text += "; top-level names are global, rename one of them";
    out.push_back(text);
  };
  // The first block, by path and place, that opens the namespace whose scope is space (its entry has whichever a thread
  // came to first).
  auto firstBlock = [&](const Scope* space) -> const Decl*
  {
    const Decl* first = nullptr;
    auto look = [&](auto&& self, const NamespaceDecl* ns) -> void
    {
      const Scope* s = ns->ownScope;
      for (size_t part = 0; s && part < ns->nested.parts.size(); ++part, s = s->parent)
        if (s == space && (!first || std::make_tuple(std::string_view(ns->file->path), ns->token) <
                                       std::make_tuple(std::string_view(first->file->path), first->token)))
          first = ns;
      for (const Decl* d : ns->decls)
        if (d->kind == NodeKind::NamespaceDecl)
          self(self, static_cast<const NamespaceDecl*>(d));
    };
    for (const NamespaceDecl* ns : impl->programNamespaces)
      look(look, ns);
    return first ? first : space->owner;
  };
  // A scoped library's name is what its names are qualified with (design.md 16): no other
  // declaration has it at the top level, and no namespace of the program opens it (its names would
  // join the library's).
  auto libraryNameTaken = [&](const Decl* d, const Scope* library)
  {
    std::string name(impl->symbols.name(library->name));
    out.push_back(whereIs(d) + ": error: '" + name + "' is the name of the library " + name +
                  ", which qualifies its names (design.md 16); rename the program's");
  };
  for (const Scope* library : impl->libraryScopes)
    if (const std::vector<Entry>* entries = root.find(library->name))
      for (const Entry& e : *entries)
        if (e.decl->kind != NodeKind::NamespaceDecl)
          libraryNameTaken(e.decl, library);
  for (const NamespaceDecl* ns : impl->programNamespaces)
    for (const Scope* s = ns->ownScope; s && s != &root; s = s->parent)
      if (s->library)
      {
        libraryNameTaken(ns, s);
        break;
      }
  // The global namespace and every namespace in it (each one scope however many blocks open it):
  // a namespace's members are names of the program as the global ones are. Each file's private names
  // (design.md 15), among themselves: they hide the global ones and never meet another file's. Each package's
  // and library's, likewise: two files' of one package clash, two packages' never meet.
  const std::vector<Impl::NamePiece> pieces = Impl::namePieces(impl->programScopes());
  std::vector<std::vector<std::pair<uint32_t, const std::vector<Entry>*>>> declaredAgain(pieces.size()); // the names with several entries
  parallelFor(pieces.size(), threads, [&](size_t i)
  {
    std::vector<std::pair<uint32_t, const std::vector<Entry>*>> found;
    for (uint32_t k = pieces[i].from; k < pieces[i].to; ++k)
      for (const auto& [symbol, entries] : pieces[i].scope->shards[k].map)
        if (entries.size() > 1)
          found.push_back({symbol, &entries});
    declaredAgain[i] = std::move(found);
  });
  for (const auto& names : declaredAgain)
    for (const auto& [symbol, declared] : names)
    {
      const std::vector<Entry>& entries = *declared;
      const Decl* library = nullptr;
      for (const Entry& e : entries)
        if (!library && e.decl->file && e.decl->file->isLibrary && claimsTopLevelName(e.decl))
          library = e.decl;
      // A using-declaration of a declaration of the name in this same scope declares it again, no other entity
      // (gflags' DEFINE_string: `namespace fLS { extern clstring& FLAGS_x; using fLS::FLAGS_x; clstring& FLAGS_x =
      // ...; }`; a converted `using FILE;` of C's FILE), and one that names nothing is an error of its own.
      auto again = [&](const Decl* d)
      {
        if (d->kind != NodeKind::UsingNameDecl)
          return false;
        const Decl* target = impl->throughUsing(const_cast<Decl*>(d), 0);
        return target == d || std::any_of(entries.begin(), entries.end(), [&](const Entry& o) { return o.decl == target; });
      };
      // The program's own declarations of the name, in source order (the order of indexing varies).
      std::vector<const Decl*> program;
      for (const Entry& e : entries)
        if (e.decl->file && !e.decl->file->isLibrary && !e.decl->file->isImported && claimsTopLevelName(e.decl) && !again(e.decl))
          program.push_back(e.decl);
      // A namespace of the name is another entity of the scope, as in C++. Until 2026-12-29 it was none here, and
      // `Mode::EARLY` beside `namespace Mode {...}` and `struct Mode {...}` was that of whichever stood in the first file.
      const Scope* space = nullptr;
      for (const Entry& e : entries)
        if (e.decl->kind == NodeKind::NamespaceDecl && e.scope && !e.scope->library) // (a library's: libraryNameTaken)
          space = e.scope;
      const Decl* const block = space ? firstBlock(space) : nullptr;
      if (block && !block->file->isLibrary)
        program.push_back(block);
      // (an unscoped library's first: the program's is the one in the error, design.md 16)
      std::sort(program.begin(), program.end(), [](const Decl* a, const Decl* b)
                { return std::make_tuple(a->file->library.empty(), std::string_view(a->file->path), a->token) <
                         std::make_tuple(b->file->library.empty(), std::string_view(b->file->path), b->token); });
      // Two of the standard library's own that are two entities (`const InPlaceTag inPlace;` in Optional.kpp and a
      // second inPlace in another of its files): each file's uses took the first indexed, silently, since a clash was
      // looked for only where the program declares the name. The second, in source order, is the error, as the program's.
      std::vector<const Decl*> ofLibrary;
      for (const Entry& e : entries)
        if (e.decl->file && e.decl->file->isLibrary && claimsTopLevelName(e.decl) && !again(e.decl))
          ofLibrary.push_back(e.decl);
      if (block && block->file->isLibrary)
        ofLibrary.push_back(block);
      std::sort(ofLibrary.begin(), ofLibrary.end(), [](const Decl* a, const Decl* b)
                { return std::make_tuple(std::string_view(a->file->path), a->token) < std::make_tuple(std::string_view(b->file->path), b->token); });
      for (size_t k = 1; k < ofLibrary.size(); ++k)
        for (size_t j = 0; j < k; ++j)
          if (!together(ofLibrary[j], ofLibrary[k]))
          {
            out.push_back(whereIs(ofLibrary[k]) + ": error: '" + std::string(impl->symbols.name(symbol)) +
                          "' is declared here and at " + whereIs(ofLibrary[j]) +
                          ", both in the standard library; top-level names are global, rename one of them");
            break;
          }
      // The imported C headers' (`extern "C" import`) of the name, which every file sees as the
      // program's own are.
      std::vector<const Decl*> imported;
      for (const Entry& e : entries)
        if (e.decl->file && e.decl->file->isImported && claimsTopLevelName(e.decl))
          imported.push_back(e.decl);
      for (size_t k = 0; k < program.size(); ++k)
      {
        const Decl* d = program[k];
        // The program's namespace beside the C library's or an imported C header's names, which every file sees whether it
        // asked for them or not: a type is the error, a function or a variable none, as no use can mean either
        // (`time::now()`, `time(nullptr)`: preferValue).
        if (d == block)
        {
          auto cType = [&](const Entry& e)
          {
            return e.decl->file && (e.decl->file->isLibrary || e.decl->file->isImported) && claimsTopLevelName(e.decl) &&
                   (e.decl->kind == NodeKind::ClassDecl || e.decl->kind == NodeKind::EnumDecl || e.decl->kind == NodeKind::UsingAliasDecl ||
                    (e.decl->kind == NodeKind::VariableDecl && (e.decl->flags & DF_Typedef)));
          };
          if (auto type = std::find_if(entries.begin(), entries.end(), cType); type != entries.end())
            clash(d, symbol, type->decl);
          else if (k > 0)
            clash(d, symbol, program[0]);
          continue;
        }
        if (library)
        {
          if (library->kind == NodeKind::FunctionDecl && d->kind == NodeKind::FunctionDecl)
          {
            // Overloads of one function; but the parameters of one of the library's is that function
            // declared again (`gcd(long long, long long)`), which the program cannot have twice.
            // (a replacement of the library's allocation functions, `void* operator new(size_t)`, is no
            // second definition: the program's replaces it, design.md "Allocation functions")
            for (const Entry& l : entries)
              if (l.decl->kind == NodeKind::FunctionDecl && l.decl->file && l.decl->file->isLibrary && claimsTopLevelName(l.decl) &&
                  !impl->replacedAllocation(static_cast<FunctionDecl*>(l.decl)) &&
                  sameParameters(static_cast<FunctionDecl*>(l.decl), static_cast<FunctionDecl*>(const_cast<Decl*>(d))))
              {
                out.push_back(whereIs(d) + ": error: '" + std::string(impl->symbols.name(symbol)) +
                              "' with these parameters is defined here and in the standard library (" + whereIs(l.decl) +
                              "); top-level names are global, rename one of them");
                break;
              }
            continue;
          }
          clash(d, symbol, library);
          continue;
        }
        // A C header's name is the program's unless the program's is that entity too (a function
        // the header declares, or overloads of it; an alias of the header's type; a constant
        // written alike); otherwise one of the two silently stood for the other in every file (a
        // struct of another layout, whose sizeof the header's own users then got). Every one of
        // the header's: its `typedef struct X X;` names the program's X when both define X, so
        // that one alone would excuse the header's own definition (a forward declaration's
        // typedef, kpp_directx.h's COM interfaces, is the only one there).
        if (!imported.empty() && !std::all_of(imported.begin(), imported.end(), [&](const Decl* c) { return together(c, d); }))
        {
          clash(d, symbol, imported[0]);
          continue;
        }
        // Two of the program's: the second is the error, at the first that is another entity.
        for (size_t j = 0; j < k; ++j)
          if (!together(program[j], d))
          {
            clash(d, symbol, program[j]);
            break;
          }
      }
    }
  // Every declaration of one entity says private alike (design.md 15): a file's private declaration and its declaration
  // without private of one function (the same parameters), class, enumeration or variable, in the same namespace, are one
  // entity in C++ (`int f(); static int f() {...}` is its error), and in kpp a name of its file and the program's at once.
  // Until 2026-12-20 such declarations linked together: `i32 mf();` and `private i32 mf() {...}` in one file, another
  // file's call of mf ran the private body, silently.
  auto oneEntity = [&](Decl* a, Decl* b)
  {
    if (a->kind != b->kind || ((a->flags | b->flags) & (DF_Specialization | DF_Friend)) || a->isTemplate != b->isTemplate)
      return false;
    switch (a->kind)
    {
      case NodeKind::FunctionDecl:
        return impl->sameFunction(static_cast<FunctionDecl*>(a), static_cast<FunctionDecl*>(b), true);
      case NodeKind::ClassDecl: case NodeKind::EnumDecl: return true;
      case NodeKind::VariableDecl: return !((a->flags | b->flags) & DF_Typedef);
      default: return false;
    }
  };
  // So with a package's or a library's (design.md 15): its declaration and one of a wider audience (or none) in a file of
  // its audience are one entity, which has one audience.
  auto audienceWord = [](const Decl* d)
  {
    std::string written = audienceWritten(d);
    return written.empty() ? std::string("without private") : written;
  };
  std::vector<std::pair<Scope*, std::vector<Scope*>>> narrowAndWider; // (a scope of narrower names, the wider ones beside it)
  for (const auto* scopes : {&impl->privateScopes, &impl->namespacePrivateScopes})
    for (const auto& [file, own] : *scopes)
      if (own->parent)
      {
        std::vector<Scope*> wider;
        impl->eachAudienceScopeIn(file, own->parent, [&](Scope* theirs) { return wider.push_back(theirs), false; });
        wider.push_back(own->parent);
        narrowAndWider.push_back({own, std::move(wider)});
      }
  for (const auto& [audience, own] : impl->audienceScopes)
    if (own->parent && !audience->listIn) // (a list hides nothing, and nothing hides its names: listClashes)
    {
      std::vector<Scope*> wider;
      for (const Audience* a = audience->wider; a; a = a->wider)
        if (Scope* theirs = a->scopeIn(own->parent))
          wider.push_back(theirs);
      wider.push_back(own->parent);
      narrowAndWider.push_back({own, std::move(wider)});
    }
  auto within = [](const Scope* own, const Decl* d)
  {
    return own->privateTo ? d->file == own->privateTo : d->file && own->audience->holds(d->file->audience);
  };
  for (const auto& [own, wider] : narrowAndWider)
    for (uint32_t i = 0; i < own->shardCount; ++i)
      for (const auto& [symbol, entries] : own->shards[i].map)
        for (Scope* level : wider)
          if (const std::vector<Entry>* around = level->find(symbol))
            for (const Entry& p : entries)
              for (const Entry& g : *around)
                if (p.decl && g.decl && within(own, p.decl) && within(own, g.decl) && (p.decl->filePrivate || p.decl->audience) &&
                    (p.decl->filePrivate != g.decl->filePrivate || p.decl->audience != g.decl->audience) && oneEntity(p.decl, g.decl))
                {
                  bool privateLater = std::make_pair(p.decl->file->index, p.decl->token) > std::make_pair(g.decl->file->index, g.decl->token);
                  const Decl* later = privateLater ? p.decl : g.decl;
                  const Decl* earlier = privateLater ? g.decl : p.decl;
                  bool fileAlone = !p.decl->audience && !g.decl->audience;
                  out.push_back(whereIs(later) + ": error: '" + std::string(impl->symbols.name(symbol)) + "' is declared " +
                                audienceWord(later) + " here and " + audienceWord(earlier) + " at " + whereIs(earlier) +
                                (fileAlone ? ": its declarations are one entity, a name of its file or the program's: write private on "
                                             "each of them, or on none (design.md 15)"
                                           : ": in the files of its audience a name has one audience, which the other declaration's "
                                             "would hide or be hidden by: write the same private(...) on each declaration, or rename one "
                                             "(design.md 15)"));
                  break;
                }
  impl->listClashes(out, [&](Decl* a, Decl* b) { return oneEntity(a, b) || (claimsTopLevelName(a) && claimsTopLevelName(b) && !together(a, b)); });
  std::sort(out.begin(), out.end());
  return out;
}

FunctionDecl* GlobalScope::enumOperator(uint32_t punctuator, const Ty* lhs, const Ty* rhs, Decl* context, uint32_t at)
{
  FunctionDecl* f = lhs && rhs ? findFreeOperator(punctuator, lhs, rhs, context, at) : nullptr;
  if (!f)
    return nullptr;
  std::vector<size_t> tied;
  bool builtinTied = false;
  return impl->chooseOperator({{f}}, P(punctuator), {lhs, rhs}, tied, builtinTied) == 0 && tied.empty() ? f : nullptr;
}

const Ty* GlobalScope::typeOfDecl(Decl* d) { return impl->declaredTypeOf(d, nullptr, 0); }
const Ty* GlobalScope::bindingType(const VariableDecl* v, uint32_t symbol, const Ty* object) { return impl->bindingType(v, symbol, object, nullptr); }

void GlobalScope::forgetTypesFromWalks(const std::vector<const Decl*>& decls)
{
  impl->forgetDeclaredAnswers(); // (one may hold a type forgotten here)
  for (const Decl* d : decls)
  {
    const_cast<Decl*>(d)->cachedType.store(nullptr, std::memory_order_release);
    // What the old walk gave the expressions it is made from goes too: a walk of another file that asks first would make the old type
    // of them again. (Until 2026-12-23 it did: `auto ONE = &take;` kept the type it had before an edit gave take another one, in about
    // one of five builds: spec kpp/server_type_that_a_walk_gave_an_expression_is_the_edits_for_every_walk.)
    auto forget = [](Node* type)
    {
      if (type)
        forEachNode(type, [](Node* n)
        {
          if (n->kind == NodeKind::DecltypeType)
            if (Expr* e = static_cast<DecltypeType*>(n)->expr)
              e->ty = nullptr;
        });
    };
    if (d->kind == NodeKind::VariableDecl)
    {
      auto* v = static_cast<const VariableDecl*>(d);
      forget(v->type);
      if (v->init)
        v->init->ty = nullptr;
    }
    else if (d->kind == NodeKind::UsingAliasDecl)
      forget(static_cast<const UsingAliasDecl*>(d)->type);
    else if (d->kind == NodeKind::FunctionDecl)
    {
      auto* f = static_cast<const FunctionDecl*>(d);
      forget(f->returnType);
      forget(f->trailingReturn);
      if (!f->name.empty())
        forget(f->name.last().convType);
      for (Decl* p : f->params)
        if (p && p->kind == NodeKind::ParamDecl)
        {
          forget(static_cast<ParamDecl*>(p)->type);
          p->cachedType.store(nullptr, std::memory_order_release); // (a type of its own: declaredTypeOf)
        }
    }
    if (Dependencies* deps = d->typeDependencies.load(std::memory_order_acquire))
    {
      {
        std::lock_guard lock(deps->mutex);
        deps->putBackRewrites();
        deps->list = {};
      }
      impl->forgetErrorsOf({deps});
    }
  }
}

thread_local const std::vector<Token>* GlobalScope::Impl::fallbackTokens = nullptr;
thread_local bool GlobalScope::Impl::exactLayoutOnly = false;
thread_local bool GlobalScope::Impl::walksNoElement = false;
thread_local bool GlobalScope::Impl::constRequired = false;
thread_local bool GlobalScope::Impl::argumentsByTypeAllowed = false;
thread_local GlobalScope::Impl::ArgumentsByType GlobalScope::Impl::lastArgumentsByType;
thread_local bool GlobalScope::Impl::layoutNeeded = false;
thread_local int GlobalScope::Impl::nameEvaluations = 0;
thread_local int GlobalScope::Impl::deepestNames = 0;
thread_local int GlobalScope::Impl::deepestCalls = 0;
thread_local int GlobalScope::Impl::deepestLevels = 0;
thread_local int GlobalScope::Impl::cachedLevels = 0;
thread_local uint64_t GlobalScope::Impl::evaluationTrips = 0;
thread_local uint64_t GlobalScope::Impl::endlessBases = 0;
thread_local uint64_t GlobalScope::Impl::outermostTrips = 0;
thread_local GlobalScope::Impl::SubstTypeMemo* GlobalScope::Impl::substTypeMemo = nullptr;
thread_local GlobalScope::Impl::ArgumentsTold* GlobalScope::Impl::argumentsTold = nullptr;
thread_local std::vector<GlobalScope::Impl::TypeInProgress> GlobalScope::Impl::typesInProgress;
thread_local std::vector<GlobalScope::Impl::UseInProgress> GlobalScope::Impl::usesInProgress;
thread_local std::vector<GlobalScope::Impl::BasesInProgress> GlobalScope::Impl::basesInProgress;
thread_local int GlobalScope::Impl::cycleCutAt = INT_MAX;
thread_local uint64_t GlobalScope::Impl::pointerComparisons = 0;
thread_local uint64_t GlobalScope::Impl::placeRanWrites = 0;
thread_local uint64_t GlobalScope::Impl::placeRanReads = 0;
thread_local uint64_t GlobalScope::Impl::staticPlaces = 0;
thread_local uint64_t GlobalScope::Impl::globalValueReads = 0;
thread_local uint64_t GlobalScope::Impl::layoutReads = 0;
thread_local uint64_t GlobalScope::Impl::variablesTold = 0;
thread_local uint64_t GlobalScope::Impl::failedStatements = 0;
thread_local std::vector<GlobalScope::Impl::ValueInProgress> GlobalScope::Impl::valuesInProgress;
thread_local uint64_t GlobalScope::Impl::valueCycles = 0;
thread_local bool GlobalScope::Impl::constCallPlaceRan = false;
thread_local CallExpr* GlobalScope::Impl::constSiteCall = nullptr;
thread_local const FunctionDecl* GlobalScope::Impl::constBodyOf = nullptr;
thread_local const GlobalScope::Impl::ConstRunOf* GlobalScope::Impl::constRunOf = nullptr;
thread_local GlobalScope::Impl::Walker* GlobalScope::Impl::walkOnStack = nullptr;
thread_local const GlobalScope::Impl::TypeContext* GlobalScope::Impl::constSiteCtx = nullptr;
thread_local const GlobalScope::Impl::ConstDefaultRun* GlobalScope::Impl::constDefaultRun = nullptr;
thread_local const GlobalScope::Impl::EnumeratorValues* GlobalScope::Impl::enumeratorValues = nullptr;
thread_local GlobalScope::Impl::OwnSizeAsked GlobalScope::Impl::ownSizeAsked;
thread_local int GlobalScope::Impl::matchesUnderWay = 0;
thread_local uint64_t GlobalScope::Impl::matchesCut = 0;
thread_local std::string_view GlobalScope::Impl::fallbackText;

const Ty* GlobalScope::typeOfAst(Type* t, Decl* context)
{
  Impl::DeclContext dc;
  impl->declContextFor(context, dc);
  ParsedFile* file = context ? context->file : nullptr;
  Impl::TokenScope tokenScope(file ? file->tokens : nullptr, file ? file->text : std::string_view());
  return impl->convertType(t, Impl::TypeContext{dc.scope, &dc.params, nullptr, file ? file->tokens : nullptr, file ? file->text : std::string_view()}, 0);
}

FunctionDecl* GlobalScope::declarationOf(FunctionDecl* def) { return impl->declarationOfDefinition(def); }
uint64_t GlobalScope::signatureMark(FunctionDecl* f) { return impl->signatureMark(f); }
std::vector<FunctionDecl*> GlobalScope::templatesBeside(FunctionDecl* f) { return impl->templatesBeside(f); }

Decl* GlobalScope::owningClass(Decl* d) { return impl->owningClassOf(d); }
bool GlobalScope::programAllocationFunctions() { return impl->programAllocationFunctions(); }
std::optional<ConstValue> GlobalScope::argumentObject(const Ty* t) { return impl->argumentObject(t); }
bool GlobalScope::replacedAllocation(const FunctionDecl* f) { return impl->replacedAllocation(f); }
FunctionDecl* GlobalScope::globalDeallocation(bool array, bool sized, bool aligned) { return impl->globalDeallocation(array, sized, aligned); }

TemplateArgs GlobalScope::definitionArgs(Decl* def, const TemplateArgs& classArgs)
{
  // `template<typename T> const typename Search<T>::Iterator Search<T>::endIterator = Iter<T>();`:
  // the out-of-class definition declares the class's parameters anew; they take its arguments.
  TemplateArgs out = classArgs;
  if (!def || def->kind != NodeKind::VariableDecl || def->templateParams.empty() || static_cast<VariableDecl*>(def)->name.parts.size() < 2)
    return out;
  auto* v = static_cast<VariableDecl*>(def);
  QualifiedName qualifier = v->name;
  qualifier.parts.count -= 1;
  LocalStack params(v);
  for (Decl* p : v->templateParams)
    params.push(static_cast<TemplateParamDecl*>(p)->name, p);
  Lookup l = impl->lookupQualified(qualifier, impl->lexicalScopeOf(v), &params, 0);
  Decl* cls = l.scope && l.scope->kind == ScopeKind::Class ? l.scope->owner : nullptr;
  // (`template<class T> int Box<T*>::size = sizeof(T);`: the partial specialisation's parameters,
  // which its instances' arguments name: T is Box<double*>'s double)
  if (!l.scope || cls)
    if (Scope* special = impl->specializationScope(qualifier, l, impl->lexicalScopeOf(v), &params, v, v->file, v->token))
      cls = special->owner;
  // (those of the class templates around a nested class too, the outermost's first: `template<class T> usize
  // Box<T>::Result::size = sizeof(T);`, until 2026-12-22 "codegen does not support this sizeof yet")
  if (!cls)
    return out;
  Subst named = toSubst(classArgs);
  impl->nameDefinitionParameters(v, Impl::effectiveParams(cls), named);
  for (size_t i = classArgs.pairs.size(); i < named.pairs.size(); ++i)
    out.pairs.push_back({named.pairs[i].param, named.pairs[i].type});
  return out;
}

Decl* GlobalScope::initializerListDecl() { return impl->initializerListDecl(); }
Decl* GlobalScope::braceListDecl() { return impl->braceListDecl(); }
const Ty* GlobalScope::textType() { return impl->textType(); }
int GlobalScope::intrinsicOf(const FunctionDecl* f) { return impl->intrinsicOf(f); }
GlobalScope::CallIntrinsic GlobalScope::callIntrinsicOf(const FunctionDecl* f) { return impl->callIntrinsicOf(f); }
TextPieceKind GlobalScope::textPieceOf(const Expr* e, const Ty* t) { return impl->textPieceOf(e, t); }
Decl* GlobalScope::typeInfoDecl() { return impl->typeInfoDecl(); }
Decl* GlobalScope::enumFromStrDecl() { return impl->enumFromStrDecl(); }
Decl* GlobalScope::strongOrderingDecl() { return impl->strongOrderingDecl(); }

Decl* GlobalScope::definitionOf(Decl* d, const TemplateArgs& classArgs)
{
  // A static data member of a class template instance: the explicit specialisation written for
  // that instance (`template<> const uint32_t ElectricNetworkStatistics::smoothingTicks = 0;`), if any.
  if (d && d->kind == NodeKind::VariableDecl && !classArgs.empty())
  {
    Subst s;
    for (auto& [p, t] : classArgs.pairs)
      s.pairs.push_back({p, t});
    return impl->variableDefinitionFor(static_cast<VariableDecl*>(d), &s);
  }
  // A function template with its arguments: the explicit specialisation written for them
  // (`template<> ForceID parse<ForceID>(...)`), when there is one.
  if (d && d->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(d)->templateParams.empty() && !classArgs.empty())
  {
    Subst s;
    for (auto& [p, t] : classArgs.pairs)
      s.pairs.push_back({p, t});
    if (FunctionDecl* spec = impl->functionSpecializationFor(static_cast<FunctionDecl*>(d), s))
      return spec;
  }
  // A member of a class template instantiation: the explicit specialisation written for that
  // instantiation (`template<> const char* Button<RecipeID>::tooltip()`), when there is one.
  // (A member of a class nested in one, `template<> int Outer<int>::Inner::f()`, too: the
  // nested class has the enclosing template's parameters.)
  Decl* cls = d && d->kind == NodeKind::FunctionDecl && d->templateParams.empty() && !Impl::isFunctionSpecialization(static_cast<FunctionDecl*>(d)) &&
                      !classArgs.empty()
                  ? owningClass(d)
                  : nullptr;
  if (cls && cls->ownScope && !Impl::effectiveParams(cls).empty())
  {
    auto* f = static_cast<FunctionDecl*>(d);
    uint32_t symbol = impl->functionSymbol(f->name);
    Subst s;
    for (auto& [p, t] : classArgs.pairs)
      s.pairs.push_back({p, t});
    const Ty* ft = nullptr;
    FunctionDecl* declared = nullptr; // a specialisation without a body: only declared (`template<> void Buffer<Update>::f();`), or deleted
    for (FunctionDecl* candidate : cls->ownScope->outOfLineMembers)
    {
      // (of the function for the same objects: until 2026-12-23 the specialization of `at() const` ran for `at()` too, and
      // one of `to() &&` for `to() &`, silently)
      if (!Impl::isMemberSpecialization(candidate) || impl->functionSymbol(candidate->name) != symbol || !Impl::sameObjects(candidate, f))
        continue;
      Impl::TokenScope tokenScope(candidate->file ? candidate->file->tokens : nullptr, candidate->file ? candidate->file->text : std::string_view());
      const Ty* written = impl->specializedClassOf(candidate);
      if (!written)
        continue;
      Subst ws = impl->substFor(written);
      bool same = true;
      for (Decl* p : Impl::effectiveParams(cls))
        same = same && ws.find(p) && ws.find(p) == s.find(p);
      if (!same)
        continue;
      if (!ft)
        ft = impl->declaredTypeOf(f, &s, 0); // (its text under the arguments: a `Conditional<sizeof(T) == 4, u32, u64>` is decided)
      // Its type read for the instance it specialises (`Nanoseconds Item::*` with the class's
      // `using Item = T;`), as the template's member's is.
      if (impl->declaredTypeOf(candidate, &ws, 0) != ft && impl->declaredTypeOf(candidate, nullptr, 0) != ft)
        continue; // another overload's specialisation
      if (!candidate->body)
      {
        // Declared first, defined later (through an alias of the instance, `template<> void
        // UpdateBuffer::TimeChecker::addTime(...) {...}`): the definition is the one with the body.
        if (!declared)
          declared = candidate;
        continue;
      }
      return candidate;
    }
    if (declared)
      return declared;
  }
  return definitionOf(d);
}

std::vector<FunctionDecl*> GlobalScope::specializationsOf(FunctionDecl* f, const TemplateArgs& known, bool& decided)
{
  decided = true;
  if (Impl::isFunctionSpecialization(f) || Impl::isMemberSpecialization(f))
    return {}; // (it is one)
  Decl* cls = owningClass(f);
  const bool ofTemplate = cls && !Impl::effectiveParams(cls).empty();
  auto isKnown = [&](Decl* p)
  {
    for (auto& [param, type] : known.pairs)
      if (param == p)
        return type && type->isKnown() && !impl->types.isDependent(type);
    return false;
  };
  for (Decl* p : f->templateParams)
    decided = decided && isKnown(p);
  if (ofTemplate)
    for (Decl* p : Impl::effectiveParams(cls))
      decided = decided && isKnown(p);
  if (f->templateParams.empty() && !ofTemplate)
    return {};
  if (decided)
  {
    Decl* d = definitionOf(f, known);
    auto* found = d && d != f && d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d) : nullptr;
    if (found && (Impl::isFunctionSpecialization(found) || Impl::isMemberSpecialization(found)))
      return {found};
    return {};
  }
  if (!f->templateParams.empty())
    return impl->functionSpecializationsOf(f);
  std::vector<FunctionDecl*> out;
  const uint32_t symbol = impl->functionSymbol(f->name);
  if (cls->ownScope)
    for (FunctionDecl* candidate : cls->ownScope->outOfLineMembers)
    {
      if (!candidate->body || !Impl::isMemberSpecialization(candidate) || impl->functionSymbol(candidate->name) != symbol)
        continue;
      Impl::TokenScope tokenScope(candidate->file ? candidate->file->tokens : nullptr, candidate->file ? candidate->file->text : std::string_view());
      const Ty* written = impl->specializedClassOf(candidate);
      if (!written)
        continue;
      Subst of = impl->substFor(written);
      const Ty* type = impl->substitute(impl->declaredTypeOf(f, nullptr, 0), of);
      if (impl->declaredTypeOf(candidate, &of, 0) == type || impl->declaredTypeOf(candidate, nullptr, 0) == type)
        out.push_back(candidate);
    }
  return out;
}

Decl* GlobalScope::throughUsing(Decl* d)
{
  return impl->throughUsing(d, 0);
}

bool GlobalScope::dependentBase(ClassDecl* c, Type* base)
{
  const Scope* s = c->ownScope;
  if (!s)
    return false;
  const LocalStack clause = impl->baseClauseLocals(s);
  Impl::TokenScope tokenScope(c->file ? c->file->tokens : nullptr, c->file ? c->file->text : std::string_view());
  const Ty* type = impl->convertType(base, Impl::TypeContext{s->parent, &clause, nullptr}, 0);
  if (!impl->isDependentBase(type, base, s->parent, clause))
    return false;
  const Ty* t = impl->types.unqualified(type);
  for (Decl* around = owningClass(c); t->decl && around; around = owningClass(around))
    if (definitionOf(around) == definitionOf(t->decl))
      return t != impl->selfType(t->decl);
  return true;
}

Decl* GlobalScope::definitionOf(Decl* d)
{
  if (!d)
    return nullptr;
  if (d->kind == NodeKind::VariableDecl)
  {
    // A static data member: the out-of-line definition carries the initializer.
    auto it = impl->variableDefinitions.find(d);
    return it != impl->variableDefinitions.end() ? it->second : d;
  }
  if (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl)
  {
    if (d->ownScope)
      return d;
    Entry e{d, nullptr};
    Scope* s = impl->scopeOfEntry(e, 0);
    return s ? s->owner : nullptr;
  }
  if (d->kind == NodeKind::FunctionDecl)
  {
    auto* f = static_cast<FunctionDecl*>(d);
    if (f->body)
      return f;
    // (an explicit specialization of a function template, `template<> i32 Kind::get<void>() { ... }`, defines neither the
    // template nor a function of its name: definitionOf with the arguments finds it. Until 2026-12-22 one written before the
    // template's own definition was taken for it, so that every instance ran the specialization, silently.)
    const bool specialization = Impl::isFunctionSpecialization(f);
    Decl* cls = owningClass(f);
    if (cls && cls->ownScope)
    {
      uint32_t symbol = impl->functionSymbol(f->name);
      // The declaration alone of a member's specialization for one instance, which nothing indexes (`template<>
      // Registry<Tag>::Registry(i32 more);`, or `TagRegistry::Registry` through an alias): the definition of that specialization,
      // itself where the program has none, never the template's own, which was taken for it until 2026-12-22.
      if ((f->flags & DF_Specialization) && f->templateParams.empty() && f->name.parts.size() > 1 && !f->name.last().hasTemplateArgs &&
          !Impl::effectiveParams(cls).empty())
      {
        Impl::TokenScope tokenScope(f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view());
        if (const Ty* instance = impl->specializedClassOf(f); instance && TypeTable::ofInstance(instance))
        {
          const Subst args = impl->substFor(instance);
          const Ty* type = impl->declaredTypeOf(f, &args, 0);
          for (FunctionDecl* candidate : cls->ownScope->outOfLineMembers)
          {
            if (!candidate->body || !Impl::isMemberSpecialization(candidate) || impl->functionSymbol(candidate->name) != symbol ||
                !Impl::sameObjects(candidate, f))
              continue;
            Impl::TokenScope candidateTokens(candidate->file ? candidate->file->tokens : nullptr, candidate->file ? candidate->file->text : std::string_view());
            if (impl->specializedClassOf(candidate) == instance && impl->declaredTypeOf(candidate, &args, 0) == type)
              return candidate;
          }
          return f;
        }
      }
      const Ty* ft = impl->matchedType(f);
      // A declaration returning `auto` against a definition whose type has its return deduced:
      // the parameters and the method's constness decide.
      auto matches = [&](FunctionDecl* candidate)
      {
        if (!Impl::sameObjects(candidate, f) || !Impl::headerFits(candidate, f, cls))
          return false;
        const Ty* ct = impl->typeAs(candidate, f);
        if (ct == ft)
          return impl->definesDeclaration(candidate, f, cls);
        if (!ft || !ct || ft->kind != TyKind::Function || ct->kind != TyKind::Function || !impl->containsAuto(ft->inner) ||
            ct->args.size() != ft->args.size() || ct->variadic != ft->variadic)
          return false;
        for (size_t i = 0; i < ct->args.size(); ++i)
          if (ct->args[i] != ft->args[i])
            return false;
        return true;
      };
      for (FunctionDecl* candidate : cls->ownScope->outOfLineMembers)
        if (impl->functionSymbol(candidate->name) == symbol && !Impl::isMemberSpecialization(candidate) &&
            Impl::isFunctionSpecialization(candidate) == specialization && matches(candidate))
        {
          // `static` and `virtual` are written on the declaration only; the definition is emitted
          // (with or without `this`) by what the declaration says.
          candidate->flags |= f->flags & (DF_Static | DF_Virtual);
          return candidate;
        }
      static bool debugCalls = getenv("KPP_DEBUG_CALLS") != nullptr;
      if (debugCalls)
      {
        std::string line = "definitionOf " + qualifiedName(f) + " : " + impl->types.toString(ft, &impl->symbols) + " candidates:";
        for (FunctionDecl* candidate : cls->ownScope->outOfLineMembers)
          if (impl->functionSymbol(candidate->name) == symbol)
            line += " " + impl->types.toString(impl->typeAs(candidate, f), &impl->symbols);
        line += " (" + std::to_string(cls->ownScope->outOfLineMembers.size()) + " out-of-line members)";
        fprintf(stderr, "%s\n", line.c_str());
      }
    }
    else if (!cls && f->name.parts.size() == 1)
    {
      // A free function declared and defined separately: find the entry with a body. (Of its audience: until 2026-12-22 a
      // file's private function without a definition ran the program's of its parameters, silently.)
      uint32_t symbol = impl->functionSymbol(f->name);
      const Ty* ft = impl->matchedType(f);
      // (one of a plain function's type is its definition, but where a part of the type is not known: definesDeclaration)
      const bool several = !f->templateParams.empty() || Impl::mentionsUnknown(ft);
      std::vector<FunctionDecl*> bodies;
      impl->forEachDeclarationOf(f, symbol, [&](Decl* d)
      {
        if ((bodies.empty() || several) && d->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(d)->body && impl->withinAudienceOf(f, d) &&
            Impl::isFunctionSpecialization(static_cast<FunctionDecl*>(d)) == specialization &&
            Impl::headerFits(static_cast<FunctionDecl*>(d), f, nullptr) && impl->typeAs(static_cast<FunctionDecl*>(d), f) == ft)
          bodies.push_back(static_cast<FunctionDecl*>(d));
      });
      if (bodies.size() == 1 && impl->definesDeclaration(bodies[0], f, nullptr))
        return bodies[0];
      // (several of its type: the one that writes what f does, definesDeclaration)
      if (bodies.size() > 1)
        for (Impl::Words words : {Impl::Words::Qualified, Impl::Words::Meant, Impl::Words::LastParts})
        {
          std::string written = impl->writtenDifference(f, nullptr, ft, words);
          std::vector<FunctionDecl*> alike;
          for (FunctionDecl* body : bodies)
            if (impl->writtenDifference(body, nullptr, ft, words) == written)
              alike.push_back(body);
          if (alike.size() == 1 || (words != Impl::Words::LastParts && !alike.empty()))
            return alike[0];
        }
      // (of C linkage, and defined in another namespace: linkCFunctions)
      if (auto it = impl->cDefinitions.find(f); it != impl->cDefinitions.end())
        return it->second;
    }
    return f;
  }
  return d;
}

std::string GlobalScope::draftName(const Decl* d)
{
  if (!d || !(d->attributes & ATTR_Draft) || !d->ownScope || d->ownScope->name == UINT32_MAX)
    return "?";
  return std::string(impl->symbols.name(d->ownScope->name));
}

std::string GlobalScope::qualifiedName(Decl* d)
{
  // (a conversion's: the C++ name, by which it finds what other files have of it)
  if (impl->converting)
    return writtenName(d);
  // (a member defined out of line, `int Packer::add(int)`, is its class's: private when it is)
  return filePrivatePrefix(owningClass(d) ? owningClass(d) : d) + writtenName(d);
}

std::string GlobalScope::writtenName(Decl* d)
{
  auto own = [&](Decl* x) -> std::string
  {
    switch (x->kind)
    {
      case NodeKind::NamespaceDecl: return TypeTable::namespaceName(x, impl->symbols); // (every part of `namespace A::B`)
      case NodeKind::ClassDecl: case NodeKind::EnumDecl:
      {
        const QualifiedName& q = x->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(x)->name : static_cast<EnumDecl*>(x)->name;
        if (q.empty() || q.last().symbol == UINT32_MAX)
          return std::string("(anonymous)");
        std::string_view name = impl->symbols.name(q.last().symbol);
        std::string_view shown = alternativeStructShown(x, name); // (an anonymous struct alternative: the alternative's name)
        return std::string(shown.empty() ? name : shown);
      }
      case NodeKind::FunctionDecl:
      {
        const NamePart& p = static_cast<FunctionDecl*>(x)->name.last();
        if (p.special == 1)
          return "~" + std::string(impl->symbols.name(p.symbol));
        if (p.special == 2 && p.opToken < uint32_t(P::Count))
        {
          P op = P(p.opToken);
          return op == P::LBracket ? "operator[]" : op == P::LParen ? "operator()" : "operator" + std::string(punctuatorSpelling(op));
        }
        if (p.special == 3)
        {
          // A conversion operator: named by what it converts to (`operator bool`, `operator String`).
          const Ty* ft = impl->declaredTypeOf(x, nullptr, 0);
          if (ft && ft->kind == TyKind::Function && ft->inner)
            return "operator " + impl->types.toString(ft->inner, &impl->symbols);
        }
        if (p.special != 0 || p.symbol == UINT32_MAX)
          return "operator?";
        return std::string(impl->symbols.name(p.symbol));
      }
      case NodeKind::VariableDecl:
      {
        const QualifiedName& q = static_cast<VariableDecl*>(x)->name;
        return q.empty() ? std::string("(unnamed)") : std::string(impl->symbols.name(q.last().symbol));
      }
      case NodeKind::EnumeratorDecl: return std::string(impl->symbols.name(static_cast<EnumeratorDecl*>(x)->name));
      case NodeKind::UsingAliasDecl: return std::string(impl->symbols.name(static_cast<UsingAliasDecl*>(x)->name));
      default: return "?";
    }
  };
  std::vector<std::string> parts;
  Decl* start = owningClass(d);
  if (!start || (d->parent == start))
    start = d->parent;
  for (Decl* p = start; p; p = p->parent)
  {
    if (p->kind == NodeKind::NamespaceDecl || p->kind == NodeKind::ClassDecl || p->kind == NodeKind::EnumDecl)
    {
      std::string n = own(p);
      if (!n.empty())
        parts.push_back(n);
    }
  }
  std::string result;
  for (size_t i = parts.size(); i-- > 0;)
    result += parts[i] + "::";
  return result + own(d);
}

bool GlobalScope::isExternC(FunctionDecl* f) { return (f->flags & DF_ExternC) != 0; }

bool GlobalScope::isExternC(VariableDecl* v)
{
  if ((v->flags & DF_ExternC) || !v->parent || v->parent->kind != NodeKind::NamespaceDecl || !v->parent->ownScope || v->name.empty())
    return (v->flags & DF_ExternC) != 0;
  // (a name private to its file is listed in the file's scope of the namespace, not here: another variable)
  const std::vector<Entry>* entries = v->parent->ownScope->find(v->name.last().symbol);
  bool listed = false, isC = false;
  if (entries)
    for (const Entry& e : *entries)
    {
      listed = listed || e.decl == v;
      isC = isC || (e.decl && e.decl->kind == NodeKind::VariableDecl && (e.decl->flags & DF_ExternC));
    }
  return listed && isC;
}

VariableDecl* GlobalScope::namedReturnVariable(const FunctionDecl* f, std::string* why)
{
  if (!f || !f->body)
  {
    if (why)
      *why = "no body";
    return nullptr;
  }
  const Ty* ft = typeOfDecl(const_cast<FunctionDecl*>(f));
  return namedReturnVariable(f->body, ft && ft->kind == TyKind::Function ? ft->inner : nullptr, why);
}

VariableDecl* GlobalScope::namedReturnVariable(const Stmt* body, const Ty* result, std::string* why, const TemplateArgs* args)
{
  auto no = [&](std::string reason) -> VariableDecl*
  {
    if (why)
      *why = std::move(reason);
    return nullptr;
  };
  if (!body)
    return no("no body");
  if (!result || (result->kind != TyKind::Class && result->kind != TyKind::Lambda))
    return no("the function returns no class by value"); // (a reference, a scalar, void, unknown)
  VariableDecl* v = Impl::namedReturnCandidate(body, why);
  if (!v)
    return nullptr;
  const Ty* vt = args ? typeOfDeclIn(v, *args) : typeOfDecl(v);
  if (vt && vt->isVolatile)
    return no("the variable is volatile");
  if (!vt || impl->types.unqualified(vt) != impl->types.unqualified(result))
    return no(std::string("the variable's type, ") + (vt ? impl->types.toString(vt, &impl->symbols) : std::string("?")) + ", is not the returned " +
              impl->types.toString(result, &impl->symbols) + ": a copy or a conversion");
  return v;
}

std::vector<std::string> GlobalScope::implicitUses(const std::vector<ParsedFile*>& files)
{
  std::map<std::pair<const void*, uint32_t>, ImplicitRecord> records;
  for (ImplicitRecord& r : takeImplicitRecords())
    records[{r.file, r.token}] = std::move(r);
  std::vector<std::string> out;
  for (ParsedFile* file : files)
  {
    if (!file || file->isImported || !file->tokens)
      continue;
    LineStarts starts(file->text);
    forEachNode(file->decls, [&](Node* n)
    {
      if (n->kind != NodeKind::FunctionDecl)
        return;
      auto* f = static_cast<FunctionDecl*>(n);
      if (!(f->flags & DF_Implicit) || !(f->flags & (DF_Constructor | DF_Conversion)) || f->file != file || f->token >= file->tokens->size())
        return;
      auto it = records.find({file, f->token});
      uint64_t asked = it == records.end() ? 0 : it->second.asked;
      size_t uses = it == records.end() ? 0 : it->second.places.size();
      std::string line = sourceLocation(file->path, starts.line((*file->tokens)[f->token].offset)) + "	" +
                         ((f->flags & DF_Constructor) ? "constructor" : "conversion") + "	" + writtenName(f) + "	uses " + std::to_string(uses) +
                         "	asked " + std::to_string(asked) + (f->explicitCondition ? "	conditional" : "");
      out.push_back(line);
      if (it != records.end())
        for (const std::string& place : it->second.places)
          out.push_back("	at " + place);
    });
  }
  return out;
}

std::vector<std::string> GlobalScope::returnCopyWarnings(const std::vector<ParsedFile*>& files)
{
  std::vector<std::string> out;
  for (ParsedFile* file : files)
  {
    if (!file || file->isImported || file->isLibrary)
      continue;
    forEachNode(file->decls, [&](Node* n)
    {
      if (n->kind != NodeKind::FunctionDecl)
        return;
      auto* f = static_cast<FunctionDecl*>(n);
      if (!f->body || !f->templateParams.empty() || isTemplateContext(f))
        return; // (a template's: decided per instance, not warned of yet)
      std::string why;
      if (namedReturnVariable(f, &why))
        return;
      // Each `return x;` of a local of class type: copied or moved, not built in place.
      std::unordered_set<const Node*> nested;
      forEachNode(f->body, [&](Node* m)
      {
        if ((m->kind == NodeKind::LambdaExpr || m->kind == NodeKind::ClassDecl) && !nested.count(m))
          forEachNode(m, [&](Node* inner) { if (inner != m) nested.insert(inner); });
        if (m->kind != NodeKind::ReturnStmt || nested.count(m))
          return;
        const Expr* e = static_cast<ReturnStmt*>(m)->value;
        const Decl* d = e && e->kind == NodeKind::NameExpr ? static_cast<const NameExpr*>(e)->resolved : nullptr;
        if (!d || (d->kind != NodeKind::VariableDecl && d->kind != NodeKind::ParamDecl) || (d->flags & (DF_Static | DF_Extern)))
          return;
        const Ty* t = typeOfDecl(const_cast<Decl*>(d));
        if (!t || t->kind != TyKind::Class)
          return;
        uint32_t name = d->kind == NodeKind::ParamDecl ? static_cast<const ParamDecl*>(d)->name : static_cast<const VariableDecl*>(d)->name.last().symbol;
        out.push_back(Impl::locationOf(f->file, m->token) + ": warning: the return of '" + std::string(impl->symbols.name(name)) +
                      "' copies or moves it, not built in the result's place: " + why);
      });
    });
  }
  sortDiagnostics(out);
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

bool GlobalScope::isTemplateContext(Decl* d)
{
  for (Decl* p = d; p; p = p->parent)
    if (!p->templateParams.empty())
      return true;
  // An explicit specialisation of a class template's member or of a function template: emitted
  // as that instantiation (definitionOf with its arguments), never on its own.
  return d && d->kind == NodeKind::FunctionDecl &&
         (Impl::isMemberSpecialization(static_cast<FunctionDecl*>(d)) || Impl::isFunctionSpecialization(static_cast<FunctionDecl*>(d)));
}

bool GlobalScope::freeOperatorBeatsMember(FunctionDecl* f, const TemplateArgs& freeArgs, FunctionDecl* member, const TemplateArgs& memberArgs,
                                          const Ty* lhs, const Ty* rhs)
{
  return impl->freeOperatorBeatsMember(f, toSubst(freeArgs), member, toSubst(memberArgs), lhs, rhs);
}

bool GlobalScope::implicitAssignmentBeats(FunctionDecl* member, const TemplateArgs& memberArgs, const Ty* lhs, const Ty* rhs)
{
  const Ty* self = lhs ? impl->types.unqualified(impl->types.stripRef(lhs)) : nullptr;
  return self && self->kind == TyKind::Class && impl->implicitAssignmentBeats(impl->classDefinition(self), self, member, toSubst(memberArgs), rhs);
}

const Ty* GlobalScope::typeInInstanceOf(Decl* d, const Decl* in)
{
  const Subst* s = impl->instanceSubstOf(in); // (an entry is kept once recorded)
  return s ? impl->declaredTypeOf(d, s, 0) : nullptr;
}

std::vector<Decl*> GlobalScope::packsNamedIn(Node* written, const TemplateArgs& args)
{
  std::vector<Decl*> packs;
  impl->packsNamedIn(written, wholeSubst(args), packs);
  return packs;
}

const Ty* TemplateArgs::argumentOf(const Decl* parameter) const
{
  for (const auto& [param, bound] : pairs)
    if (param == parameter && bound)
    {
      const bool one = bound->kind == TyKind::Pack && elementIndex < bound->args.size() &&
                       std::find(elementPacks.begin(), elementPacks.end(), parameter) != elementPacks.end();
      return one ? bound->args[elementIndex] : bound;
    }
  return nullptr;
}

ElementClosure::ElementClosure(const LambdaExpr* lambda, const std::vector<Decl*>& packs, const std::vector<std::pair<Decl*, const Ty*>>& args,
                               uint32_t index)
  : PatternLambda{lambda, {}, index}, around(elementClosures)
{
  for (const auto& [param, type] : args)
    if (type && type->kind == TyKind::Pack && index < type->args.size() && std::find(packs.begin(), packs.end(), param) != packs.end())
      this->packs.push_back({param, type});
  elementClosures = this;
}

ElementClosure::ElementClosure(const PatternLambda& of) : PatternLambda(of), around(elementClosures)
{
  elementClosures = this;
}

ElementClosure::~ElementClosure()
{
  elementClosures = around;
}

void PatternPlace::bindElement(TemplateArgs& args) const
{
  for (const PatternLambda& l : lambdas)
    for (const auto& [pack, whole] : l.packs)
      for (auto& [param, bound] : args.pairs)
        if (param == pack)
          bound = whole;
  if (lambdas.empty())
    return;
  args.elementPacks.clear();
  for (const auto& [pack, whole] : lambdas.back().packs)
    args.elementPacks.push_back(pack);
  args.elementIndex = lambdas.back().index;
}

CodeArguments::CodeArguments(GlobalScope& global, const Decl* d, const TemplateArgs& given) : args(&given)
{
  const PatternPlace place = global.patternPlace(d);
  if (place.empty())
    return;
  own = global.argumentsThere(d, given);
  args = &own;
  lambdas.emplace(place);
}

std::optional<bool> GlobalScope::whenMemberHolds(Decl* m, const TemplateArgs& args)
{
  return m->when && m->whenKnown < 0 ? impl->whenMemberHolds(m, toSubst(args)) : std::optional<bool>(m->whenKnown != 0);
}

const Ty* GlobalScope::typeOfDeclIn(Decl* d, const TemplateArgs& args)
{
  if (args.empty())
    return typeOfDecl(d);
  const Subst s = wholeSubst(args); // (a pack of parameters is the pack there: what is one element's says so itself, boundToElement)
  const Ty* t = impl->declaredTypeOf(d, &s, 0);
  if (d->kind == NodeKind::VariableDecl && d->parent && d->parent->kind == NodeKind::FunctionDecl && Impl::mentionsUnknown(t))
    if (const Ty* cached = d->cachedType.load(std::memory_order_acquire); cached && !Impl::mentionsUnknown(cached) && !impl->containsAuto(cached))
      return cached; // `Vector<ToCall> calls;` with ToCall a class of the instance's own body: as its walk typed it
  if (d->kind == NodeKind::VariableDecl && d->parent && d->parent->kind == NodeKind::FunctionDecl && impl->isUndeducedClassTemplate(t))
    if (const Ty* cached = d->cachedType.load(std::memory_order_acquire);
        cached && cached->kind == TyKind::Class && cached->decl == t->decl && !impl->types.isDependent(cached))
      return cached; // `Failed result = this->canSet(id)` in an instance's copy: the arguments its walk deduced
  if (d->kind == NodeKind::FunctionDecl && t && t->kind == TyKind::Function && impl->containsAuto(t->inner))
  {
    // `template<typename T> auto f(T)`: the return type its body deduced for these arguments.
    if (const Ty* r = impl->deducedReturnOf(static_cast<FunctionDecl*>(d), toSubst(args)))
      return impl->types.functionLike(t, r, t->args);
  }
  if (impl->containsAuto(t) && d->kind == NodeKind::VariableDecl)
  {
    auto* v = static_cast<VariableDecl*>(d);
    // A braced initializer (`auto x{e}`, an init-capture `[callback{::move(callback)}]`) is no
    // value of its own: the type the walk deduced from its element.
    bool braced = v->init && v->init->kind == NodeKind::BraceInitExpr;
    // `auto& r(x);`, the parser's `T x(args)`: from its one argument, as the walk deduces it (until 2026-12-02 from the
    // cast `auto&(x)`, of no type: an instance's such local was codegen's local of unknown type)
    Expr* initExpr = v->init;
    if (initExpr && initExpr->kind == NodeKind::FunctionalCastExpr && !static_cast<FunctionalCastExpr*>(initExpr)->braced &&
        static_cast<FunctionalCastExpr*>(initExpr)->type == v->type && static_cast<FunctionalCastExpr*>(initExpr)->args.size() == 1)
      initExpr = static_cast<FunctionalCastExpr*>(initExpr)->args[0];
    if (initExpr && initExpr->ty && !braced)
    {
      // (`decltype(auto) r = (x);` is a reference, as the walk deduces it: until 2026-11-30 an instance's such local was
      // the initializer's type, a copy of x, silently, and of an `int&& r` member's `(o.r)` an int&& given an lvalue)
      const Ty* init = t == impl->types.decltypeAutoType() ? Impl::decltypeOfExpression(initExpr, initExpr->ty, impl->types) : initExpr->ty;
      return impl->deduceVariable(v, t, init, initExpr);
    }
    if (const Ty* cached = v->cachedType.load(std::memory_order_acquire); cached && !impl->containsAuto(cached))
      return cached; // a range-for variable: the element type the loop deduced
  }
  return t;
}

std::optional<ConstValue> GlobalScope::evaluate(Expr* e, ParsedFile* file, Decl* context, const TemplateArgs& args, const ConstHooks& hooks)
{
  return evaluateInitializer(nullptr, e, file, context, args, hooks);
}

// t null: the value of e as an expression (evaluate).
const Ty* GlobalScope::surrogateFunction(const Ty* object, const std::vector<const Ty*>& args)
{
  bool ambiguous = false;
  const Ty* t = impl->surrogateFunction(object, args, ambiguous);
  return ambiguous ? nullptr : t;
}

bool GlobalScope::castNamesBytes(const Ty* reference, const Ty* given) { return impl->castNamesBytes(reference, given); }

const Ty* GlobalScope::underlyingOf(const Ty* enumeration)
{
  ParsedFile* file = enumeration->decl ? enumeration->decl->file : nullptr;
  Impl::TokenScope tokenScope(file ? file->tokens : nullptr, file ? file->text : std::string_view());
  return impl->declaredUnderlying(enumeration);
}

std::optional<ConstValue> GlobalScope::evaluateEnumerator(Decl* enumerator, const Ty* enumType, const ConstHooks& hooks)
{
  struct Lent
  {
    explicit Lent(const ConstHooks& h) { Impl::constHooks() = &h; }
    ~Lent() { Impl::constHooks() = saved; }

    const ConstHooks* saved = Impl::constHooks();
  };
  ParsedFile* file = enumerator->parent ? enumerator->parent->file : nullptr;
  Impl::TokenScope tokenScope(file ? file->tokens : nullptr, file ? file->text : std::string_view());
  Lent lent(hooks);
  Subst s = impl->substFor(enumType);
  if (impl->instanceSubstOf(enumerator->parent)) // (one that the copy of a `for constexpr` body declares, or a generic lambda's)
    s = impl->withInstanceSubst(enumerator->parent, &s);
  const LocalStack ofEnumeration(enumerator->parent);
  Impl::TypeContext ctx{impl->lexicalScopeOf(enumerator->parent), &ofEnumeration, nullptr, file ? file->tokens : nullptr, file ? file->text : std::string_view()};
  return impl->constValueOfDecl(enumerator, ctx, 0, s.empty() ? nullptr : &s);
}

// What use gives of the context of the expression e, written in context (its tokens file's) under args, as typeOfAstIn makes it
// for a type written there, with the code generator's hooks lent.
template<typename Impl, typename Use>
static auto inExpressionContext(Impl* impl, Expr* e, ParsedFile* file, Decl* context, const TemplateArgs& args, const ConstHooks& hooks, const Use& use)
{
  struct Lent
  {
    explicit Lent(const ConstHooks& h) { Impl::constHooks() = &h; }
    ~Lent() { Impl::constHooks() = saved; }

    const ConstHooks* saved = Impl::constHooks();
  };
  if (!file)
    file = context ? context->file : nullptr;
  const bool inContext = context && file == context->file;
  typename Impl::DeclContext dc;
  impl->declContextFor(context, dc, inContext ? e->token : UINT32_MAX);
  if (context && (context->kind == NodeKind::ClassDecl || context->kind == NodeKind::EnumDecl) && context->ownScope)
    impl->enterOwnScope(context, dc);
  if (context && context->kind == NodeKind::EnumDecl)
    dc.params.enumeratorValuesOf = context->ownScope; // (the code generator's: e is an enumerator's value, typeAmongItsOwn)
  const Subst s = impl->argumentsIn(context, args);
  for (const Subst::Pair& p : s.pairs)
    if (Impl::namedIn(p.param, context) && !dc.params.find(static_cast<TemplateParamDecl*>(p.param)->name))
      dc.params.push(static_cast<TemplateParamDecl*>(p.param)->name, p.param);
  if (inContext)
    impl->collectLambdaBodyAliases(context, e->token, dc.params); // (in a lambda's body, the closure as the context)
  typename Impl::TokenScope tokenScope(file ? file->tokens : nullptr, file ? file->text : std::string_view());
  typename Impl::TypeContext ctx{dc.scope, &dc.params, s.empty() ? nullptr : &s, file ? file->tokens : nullptr, file ? file->text : std::string_view()};
  if (!args.elementPacks.empty())
  {
    ctx.elementPacks = &args.elementPacks;
    ctx.elementIndex = args.elementIndex;
  }
  Lent lent(hooks);
  return use(ctx);
}

std::optional<ConstValue> GlobalScope::evaluateInitializer(const Ty* t, Expr* e, ParsedFile* file, Decl* context, const TemplateArgs& args,
                                                           const ConstHooks& hooks)
{
  struct Lent
  {
    explicit Lent(const ConstHooks& h) { Impl::constHooks() = &h; }
    ~Lent() { Impl::constHooks() = saved; }

    const ConstHooks* saved = Impl::constHooks();
  };
  if (!e)
  {
    // `constexpr P p;`, a global no initializer initializes: default-initialized, as a local is (a
    // user-provided default constructor run, members from their defaults); one nothing sets is
    // unset, which static storage holds as zero (constantText). Thread B's init-order bug: built
    // at startup, p read zero in a dynamic initializer that ran first.
    if (!t)
      return std::nullopt;
    if (!file)
      file = context ? context->file : nullptr;
    Impl::TokenScope tokenScope(file ? file->tokens : nullptr, file ? file->text : std::string_view());
    Lent lent(hooks);
    return impl->constEmpty(t, false, 0);
  }
  return impl->withoutChangeable(inExpressionContext(impl, e, file, context, args, hooks, [&](const auto& ctx)
  { return t ? impl->constInitialize(t, e, ctx, 0) : impl->constValue(e, ctx, 0); }));
}

bool GlobalScope::variableTemplateArgs(NameExpr* n, VariableDecl* v, const Ty* owner, ParsedFile* file, Decl* context, const TemplateArgs& args,
                                       const ConstHooks& hooks, TemplateArgs& own)
{
  Subst chosen, bound, classes;
  if (owner)
    classes = impl->substFor(owner);
  bool known = inExpressionContext(impl, n, file, context, args, hooks, [&](const auto& ctx)
  { return impl->variableTemplateSource(v, n->name.last(), ctx, 0, false, chosen, nullptr, &bound, owner ? &classes : nullptr) != nullptr; });
  own = impl->templateArgs(known ? bound : Subst{}, v);
  return known;
}

std::optional<ConstValue> GlobalScope::variableTemplateValueFor(VariableDecl* source, const std::vector<std::pair<Decl*, const Ty*>>& args,
                                                                const ConstHooks& hooks)
{
  struct Lent
  {
    explicit Lent(const ConstHooks& h) { Impl::constHooks() = &h; }
    ~Lent() { Impl::constHooks() = saved; }

    const ConstHooks* saved = Impl::constHooks();
  };
  Subst s;
  for (const auto& [param, type] : args)
    s.pairs.push_back({param, type});
  ParsedFile* file = source->file;
  Impl::TokenScope tokenScope(file ? file->tokens : nullptr, file ? file->text : std::string_view());
  Lent lent(hooks);
  return impl->withoutChangeable(impl->variableInstanceValue(source, std::move(s), true));
}

void GlobalScope::forgetMeasuredAnswers()
{
  impl->forgetCachedAnswers([](const CollectedUse& u) { return u.first == USE_MeasuredLayout; });
}

std::optional<ConstValue> GlobalScope::keptVariableTemplateValue(VariableDecl* source, const std::vector<std::pair<Decl*, const Ty*>>& args)
{
  std::vector<const void*> key{source}; // (variableInstanceValue's)
  for (const auto& [param, type] : args)
  {
    key.push_back(param);
    key.push_back(type);
  }
  if (const Impl::MemberConstant* kept = impl->variableTemplateValues.find(key))
    return kept->value;
  return std::nullopt;
}

std::optional<bool> GlobalScope::keptTraitValue(std::string_view name, const std::vector<const Ty*>& args)
{
  return impl->keptTraitValue(name, args);
}

bool GlobalScope::constantRequired(const VariableDecl* v, const VariableDecl* def, const Ty* t)
{
  if (((v->flags | def->flags) & DF_Constexpr) != 0)
    return true;
  // `static const int size = A * B;` in its class: an integral (or enumeration) member's initializer there is a
  // constant expression ([class.static.data] 4); one outside the class, or a const variable's, may be built at startup, and so
  // may an `inline` member's, `inline static const i32 index = registerField(...);` (until 2026-12-23 an error: 101 of a large program's).
  bool inClass = def->init && def->parent && def->parent->kind == NodeKind::ClassDecl && (def->flags & DF_Static) && !((v->flags | def->flags) & DF_Inline);
  return inClass && t && t->isConst && (t->kind == TyKind::Int || t->kind == TyKind::Char || t->kind == TyKind::Bool || t->kind == TyKind::Enum);
}

std::string GlobalScope::constantReason()
{
  return Impl::constWhy();
}

void GlobalScope::clearConstantReason()
{
  Impl::constWhy().clear();
}

std::optional<std::string> GlobalScope::runBuild(std::string_view configuration, std::string& error, unsigned threads)
{
  return impl->runBuild(configuration, error, threads);
}

// typeOfAstIn's and templateArgumentIn's context: the scope, parameters and aliases at node t written in context, under args.
template<typename Use>
auto GlobalScope::withTypeContextOf(Node* t, Decl* context, const TemplateArgs& args, bool inClass, Use&& use)
{
  // What the functions around t declare before it is in sight there too (`nl::min()` after `using nl = Limits<T1>;`,
  // `List::forEach` after `using List = TypeList<int, Small>;`, a lambda's parameter `const Layers::value_type&` with `using
  // Layers = ...;` in the function around the lambda), as the walk had it as locals, and hides any other declaration of the
  // name (the library's List): each function's outside what a class in it declares. Until 2026-12-23 all of them were
  // searched before the classes' own: `using Item = Box<T>; struct Deeper : Item {};` in a class of a function that has an
  // `Item` too had the function's for a base, "a base class whose type is unknown".
  Impl::DeclContext dc;
  impl->declContextFor(context, dc, t ? t->token : UINT32_MAX);
  // A type written inside a class (`super` in `using super::super;`, the base initializer of an
  // inherited constructor): its members and the injected names of its bases are in scope.
  if (inClass && context && (context->kind == NodeKind::ClassDecl || context->kind == NodeKind::EnumDecl) && context->ownScope)
    impl->enterOwnScope(context, dc);
  const Subst s = impl->argumentsIn(context, args); // `ElemProvider<ElemType>` based on by a class of an instance's body
  // A parameter args binds that context does not declare: a for constexpr variable
  // (`sizeof(E)` in `for constexpr (typename E : types<A, B>)`), found by its name too.
  for (const Subst::Pair& p : s.pairs)
    if (Impl::namedIn(p.param, context) && !dc.params.find(static_cast<TemplateParamDecl*>(p.param)->name))
      dc.params.push(static_cast<TemplateParamDecl*>(p.param)->name, p.param);
  if (t)
    impl->collectLambdaBodyAliases(context, t->token, dc.params); // innermost: they hide the function's
  ParsedFile* file = context ? context->file : nullptr;
  Impl::TokenScope tokenScope(file ? file->tokens : nullptr, file ? file->text : std::string_view());
  Impl::TypeContext ctx{dc.scope, &dc.params, s.empty() ? nullptr : &s, file ? file->tokens : nullptr, file ? file->text : std::string_view()};
  if (!args.elementPacks.empty())
  {
    ctx.elementPacks = &args.elementPacks;
    ctx.elementIndex = args.elementIndex;
  }
  return use(ctx);
}

const Ty* GlobalScope::inTypeContextOf(Node* t, Decl* param, bool asArgument, Decl* context, const TemplateArgs& args, bool inClass,
                                       const TemplateArgs* earlier, const Ty* destroyed)
{
  return withTypeContextOf(t, context, args, inClass, [&](const Impl::TypeContext& ctx) -> const Ty*
  {
    if (destroyed)
      return impl->memberQualifier(static_cast<NamedType*>(t), destroyed, ctx, 0);
    Subst before = earlier ? toSubst(*earlier) : Subst{};
    return asArgument ? impl->templateArgument(t, param, ctx, 0, earlier ? &before : nullptr) : impl->convertType(static_cast<Type*>(t), ctx, 0);
  });
}

bool GlobalScope::forConstexprElementsIn(ForConstexprStmt* loop, FunctionDecl* function, const TemplateArgs& args, const Ty* held,
                                         std::vector<const Ty*>& out)
{
  if (held)
    return impl->reflectedElementsOf(held, Impl::ReflectionList::Alternatives, out, 0);
  return withTypeContextOf(loop->list, function, args, true, [&](const Impl::TypeContext& ctx) { return impl->constForConstexprElements(loop, ctx, out, 0); });
}

const Ty* GlobalScope::typeOfAstIn(Type* t, Decl* context, const TemplateArgs& args)
{
  return inTypeContextOf(t, nullptr, false, context, args);
}

const Ty* GlobalScope::memberQualifierIn(NamedType* qualifier, const Ty* object, Decl* context, const TemplateArgs& args)
{
  return inTypeContextOf(qualifier, nullptr, false, context, args, true, nullptr, object);
}

bool GlobalScope::basesOf(const Ty* cls, const ClassDecl* def, std::vector<Base>& out)
{
  const Impl::ClassBases bases = impl->classBases(cls, def->ownScope, 0);
  for (const Impl::ClassBase& b : bases.list)
    out.push_back({b.type, &def->bases[b.written]});
  return bases.known;
}

bool GlobalScope::methodDescriptorsOf(const Ty* cls, std::vector<const Ty*>& out)
{
  return impl->reflectedElementsOf(cls, Impl::ReflectionList::Methods, out, 0);
}

bool GlobalScope::enumeratorDescriptorsOf(const Ty* enumType, std::vector<const Ty*>& out)
{
  return impl->enumeratorDescriptorsOf(enumType, out, 0);
}

const Ty* GlobalScope::templateArgumentIn(Node* arg, Decl* param, Decl* context, const TemplateArgs& args, const TemplateArgs* earlier)
{
  return inTypeContextOf(arg, param, true, context, args, true, earlier);
}

Decl* GlobalScope::primaryTemplateOf(ClassDecl* spec)
{
  if (!spec || spec->name.empty() || spec->name.last().symbol == UINT32_MAX)
    return nullptr;
  Lookup l;
  if (!impl->lookupAtDeclaration(spec, spec->name.last().symbol, l, 0) || !l.overloads)
    return nullptr;
  return Impl::primaryOf(*l.overloads);
}

bool GlobalScope::definedWithout(Decl* spec)
{
  Impl::TokenScope tokenScope(spec->file ? spec->file->tokens : nullptr, spec->file ? spec->file->text : std::string_view());
  auto defined = [&](Decl* general)
  {
    if (!general || general == spec)
      return false;
    if (general->kind == NodeKind::ClassDecl)
      return static_cast<ClassDecl*>(general)->isDefinition;
    Decl* definition = definitionOf(general);
    if (general->kind == NodeKind::FunctionDecl)
      return definition && definition->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(definition)->body;
    return definition && definition != spec && (definition != general || static_cast<VariableDecl*>(general)->init);
  };
  if (spec->kind == NodeKind::ClassDecl)
  {
    auto* c = static_cast<ClassDecl*>(spec);
    Lookup l;
    if (c->name.empty() || c->name.last().symbol == UINT32_MAX ||
        !impl->lookupAtDeclaration(c, c->name.last().symbol, l, 0) || !l.overloads)
      return false;
    Decl* primary = Impl::primaryOf(*l.overloads);
    if (!primary || defined(primary) || !c->templateParams.empty())
      return defined(primary);
    // (another specialization that takes the arguments, of a template that is only declared)
    std::vector<Entry> others = *l.overloads;
    std::erase_if(others, [&](const Entry& e) { return e.decl == spec; });
    l.overloads = &others;
    const std::vector<const Ty*> args = impl->specializedArguments(c, primary, 0, nullptr);
    if (const Ty* other = impl->matchSpecialization(l, args, 1))
      return defined(other->decl);
    // (or one that a trait of the C++ library decides, which a conversion does not know, `Name<T, typename
    // std::enable_if<std::is_floating_point<T>::value>::type>`: taken where its other arguments fit)
    return std::any_of(others.begin(), others.end(), [&](const Entry& e)
    {
      if (!e.decl || e.decl->kind != NodeKind::ClassDecl || !(e.decl->flags & DF_Specialization) ||
          e.decl->templateParams.empty() || !defined(e.decl))
        return false;
      const Span<Node*> written = static_cast<ClassDecl*>(e.decl)->name.last().templateArgs;
      std::vector<const Ty*> patterns;
      std::vector<size_t> valueDependent;
      if (!impl->specializationPatterns(e.decl, primary, patterns, 0, &valueDependent) || patterns.size() != args.size())
        return false;
      bool undecided = false;
      for (size_t i = 0; i < args.size(); ++i)
        if (std::find(valueDependent.begin(), valueDependent.end(), i) == valueDependent.end())
        {
          if (!args[i] || !impl->patternFits(patterns[i], args[i], true))
            return false;
        }
        else if (i < written.size())
          forEachNode(written[i], [&](Node* n)
          {
            const QualifiedName* named = n->kind == NodeKind::NamedType  ? &static_cast<NamedType*>(n)->name
                                         : n->kind == NodeKind::NameExpr ? &static_cast<NameExpr*>(n)->name
                                                                         : nullptr;
            undecided = undecided || (named && named->parts.size() > 1 && named->parts[0].symbol == impl->symStd);
          });
      return undecided;
    });
  }
  const QualifiedName* name = spec->kind == NodeKind::FunctionDecl   ? &static_cast<FunctionDecl*>(spec)->name
                              : spec->kind == NodeKind::VariableDecl ? &static_cast<VariableDecl*>(spec)->name
                                                                     : nullptr;
  if (!name || name->empty())
    return false;
  Decl* cls = name->parts.size() > 1 && !name->last().hasTemplateArgs ? owningClass(spec) : nullptr;
  if (spec->kind == NodeKind::VariableDecl && name->parts.size() > 1 && !name->last().hasTemplateArgs)
  {
    // (a static data member's definition outside its class, which owningClass() does not know)
    QualifiedName qualifier = *name;
    qualifier.parts.count -= 1;
    LocalStack params(spec);
    for (Decl* p : spec->templateParams)
      params.push(static_cast<TemplateParamDecl*>(p)->name, p);
    Scope* context = impl->lexicalScopeOf(spec);
    Lookup l = impl->lookupQualified(qualifier, context, &params, 0);
    Scope* special = impl->specializationScope(qualifier, l, context, &params, spec, spec->file, spec->token);
    cls = special ? special->owner : l.scope && l.scope->kind == ScopeKind::Class ? l.scope->owner : nullptr;
  }
  if (cls && cls->kind == NodeKind::ClassDecl)
  {
    if (cls->flags & DF_Specialization)
      return definedWithout(cls); // (its class's own member: it goes with its class)
    if (!cls->ownScope || Impl::effectiveParams(cls).empty())
      return false;
    const Ty* written = impl->specializedClassOf(spec, *name);
    const Subst of = written ? impl->substFor(written) : Subst{};
    for (Decl* m : static_cast<ClassDecl*>(cls)->members)
      if (m->kind != spec->kind)
        continue;
      else if (m->kind == NodeKind::VariableDecl)
      {
        const QualifiedName& member = static_cast<VariableDecl*>(m)->name;
        if (!member.empty() && member.last().symbol == name->last().symbol)
          return defined(m);
      }
      else if (auto *f = static_cast<FunctionDecl*>(m), *s = static_cast<FunctionDecl*>(spec);
               written && f->templateParams.empty() && impl->functionSymbol(f->name) == impl->functionSymbol(s->name) &&
               Impl::sameObjects(f, s) &&
               impl->substitute(impl->declaredTypeOf(f, nullptr, 0), of) == impl->declaredTypeOf(s, &of, 0))
        return defined(m);
    return false;
  }
  if (spec->kind == NodeKind::VariableDecl)
    return defined(specializedVariableTemplate(static_cast<VariableDecl*>(spec)));
  Lookup l;
  if (!impl->lookupAtDeclaration(spec, impl->functionSymbol(*name), l, 0, true))
    return false;
  for (FunctionDecl* f : impl->functionsNamed(l))
    if (!f->templateParams.empty())
      for (FunctionDecl* s : impl->functionSpecializationsOf(f))
        if (s == spec)
          return defined(f);
  return false;
}

std::optional<bool> GlobalScope::typeTraitValue(NameExpr* e, Decl* context, const TemplateArgs& args)
{
  Impl::DeclContext dc;
  impl->declContextFor(context, dc, e->token);
  const NamePart* trait = impl->boolTraitPart(e->name, dc.scope, &dc.params, 0);
  if (!trait)
    return std::nullopt;
  Subst s = toSubst(args);
  ParsedFile* file = context ? context->file : nullptr;
  Impl::TypeContext ctx{dc.scope, &dc.params, args.empty() ? nullptr : &s, file ? file->tokens : nullptr, file ? file->text : std::string_view()};
  std::vector<const Ty*> a = impl->traitArgs(*trait, ctx, 0);
  bool hasPack = false;
  for (Node* arg : trait->templateArgs)
    hasPack = hasPack || arg->kind == NodeKind::PackType; // `isConstructible<T, Args...>`: any number of types
  if (a.empty() || (!hasPack && a.size() != trait->templateArgs.size()))
    return std::nullopt;
  return impl->traitValue(impl->symbols.name(trait->symbol), a);
}

void GlobalScope::deduceArgs(FunctionDecl* f, const std::vector<const Ty*>& argTypes, TemplateArgs& args)
{
  Subst s = toSubst(args);
  const Ty* ft = impl->declaredTypeOf(f, s.empty() ? nullptr : &s, 0);
  impl->deduceCall(f, ft, argTypes, s);
  impl->fillDefaultTemplateArgs(f, s); // `template<typename = EnableIf<...>>`: the default, as C++ fills it
  for (Decl* p : f->templateParams)
  {
    const Ty* t = s.find(p);
    if (!t && static_cast<TemplateParamDecl*>(p)->isPack)
      t = impl->types.pack({}); // a pack no argument deduces is empty (`OnHeap(Args&&...)` default-constructing)
    if (!t)
      continue;
    auto known = std::find_if(args.pairs.begin(), args.pairs.end(), [&](const auto& pair) { return pair.first == p; });
    if (known == args.pairs.end())
      args.pairs.push_back({p, t});
    else if (t->kind == TyKind::Pack && known->second && known->second->kind == TyKind::Pack && t->args.size() > known->second->args.size())
      known->second = t; // (a pack of which args has the first elements: `count<i32>(1, 2)`)
  }
}

bool GlobalScope::bindWrittenIn(FunctionDecl* f, NameExpr* name, Decl* context, const TemplateArgs& args, TemplateArgs& bound)
{
  return withTypeContextOf(name, context, args, true, [&](const Impl::TypeContext& ctx)
  {
    Subst s = toSubst(bound);
    if (!impl->bindWritten(f, name->name.last(), ctx, 0, s))
      return false;
    for (Decl* p : f->templateParams)
      if (const Ty* given = s.find(p))
        bound.pairs.push_back({p, given});
    return true;
  });
}

bool GlobalScope::deduceArgsFromType(FunctionDecl* f, const Ty* t, TemplateArgs& args)
{
  Subst s = toSubst(args);
  if (!impl->deduceFromType(f, t, s, 0) || !impl->fillDefaultTemplateArgs(f, s))
    return false;
  for (Decl* p : f->templateParams)
  {
    const Ty* argument = s.find(p);
    if (!argument && static_cast<TemplateParamDecl*>(p)->isPack)
      argument = impl->types.pack({});
    if (!argument)
      return false;
    // (a pack of which args has the first elements has all of them now)
    auto known = std::find_if(args.pairs.begin(), args.pairs.end(), [&](const auto& pair) { return pair.first == p; });
    if (known == args.pairs.end())
      args.pairs.push_back({p, argument});
    else
      known->second = argument;
  }
  return true;
}

bool GlobalScope::constraintsHold(FunctionDecl* f, const TemplateArgs& args)
{
  return impl->constraintsHold(f, toSubst(args));
}

FunctionDecl* GlobalScope::chooseOverload(const std::vector<FunctionDecl*>& candidates, const std::vector<const Ty*>& argTypes,
                                          const TemplateArgs& classArgs, const Ty* objectType, bool* ambiguous,
                                          const std::vector<bool>* nullConstants)
{
  Subst s = toSubst(classArgs);
  bool amb = false;
  FunctionDecl* f = impl->chooseAmong(candidates, argTypes, classArgs.empty() ? nullptr : &s, objectType, amb, nullptr, nullConstants);
  if (ambiguous)
    *ambiguous = amb;
  return f;
}

FunctionDecl* GlobalScope::closureCallOperator(const Ty* lambdaTy)
{
  Impl::ClosureCall* c = impl->closureCall(lambdaTy);
  return c ? &c->decl : nullptr;
}

const Ty* GlobalScope::closureOfCallOperator(const FunctionDecl* f)
{
  Impl::ClosureCall* c = impl->closureCallOf(f);
  return c ? c->closure : nullptr;
}

FunctionDecl* GlobalScope::chooseConstructor(const Ty* classType, const std::vector<const Ty*>& argTypes,
                                            const std::vector<bool>* nullConstants, const Ty** inheritedFrom, bool implicitOnly, bool* ambiguous)
{
  return impl->chooseConstructor(classType, argTypes, nullConstants, inheritedFrom, implicitOnly, ambiguous);
}

GlobalScope::ObjectFrom GlobalScope::objectFrom(const Ty* t, const Ty* given, bool copyInit) { return impl->objectFrom(t, given, copyInit); }

GlobalScope::BindingFault GlobalScope::bindingFault(const Ty* reference, const Ty* given, bool direct)
{
  return impl->bindingFault(reference, given, direct);
}

bool GlobalScope::elementIsOwnerRead(const Ty* element, const Ty* variable) { return impl->elementIsOwnerRead(element, variable); }

GlobalScope::BindingFault GlobalScope::castFault(const Ty* reference, const Ty* given, const Expr* cast)
{
  return impl->castFault(reference, given, cast);
}

std::string GlobalScope::bindingFaultText(BindingFault fault, std::string_view what, const Ty* reference, const Ty* given)
{
  return impl->bindingFaultText(fault, what, reference, given);
}

std::string GlobalScope::castFaultText(BindingFault fault, const Expr* cast, const Ty* reference, const Ty* given)
{
  return impl->castFaultText(fault, cast, reference, given);
}

std::string GlobalScope::castNeeded(const Ty* given, const Ty* to, bool direct) { return impl->castNeeded(given, to, direct); }
std::string GlobalScope::enumOperatorRefused(uint32_t op, const Ty* left, const Ty* right) { return impl->enumOperatorRefused(P(op), left, right); }
const Ty* GlobalScope::implicitConversionOfExplicitType(const Ty* t) { return impl->implicitConversionOfExplicitType(t); }
FunctionDecl* GlobalScope::enumConversion(const Ty* from, const Ty* to, bool direct) { return impl->enumConversion(from, to, direct); }

GlobalScope::ObjectFrom GlobalScope::referenceFrom(const Ty* reference, const Ty* given, bool direct)
{
  return impl->referenceFrom(reference, given, direct);
}

GlobalScope::ObjectFrom GlobalScope::assignedFrom(const Ty* t, const Ty* given, const Ty*& reference) { return impl->assignedFrom(t, given, reference); }
GlobalScope::ObjectFrom GlobalScope::conversionResultFrom(const Ty* t, const Ty* result, bool copyInit)
{
  return impl->conversionResultFrom(t, result, copyInit);
}

FunctionDecl* GlobalScope::chooseListConstructor(const Ty* classType, const Ty* list, const Ty** inheritedFrom, bool* ambiguous, const Ty** element)
{
  return impl->chooseListConstructor(classType, list, inheritedFrom, ambiguous, element);
}

const Ty* GlobalScope::inheritingBase(const Ty* classType, const Ty* declaring)
{
  return impl->inheritingBase(classType, declaring);
}

bool GlobalScope::inheritedConstructorBases(const Ty* classType, std::vector<const Ty*>& out)
{
  ClassDecl* def = impl->classDefinition(classType);
  bool known = def != nullptr;
  if (def)
    for (Decl* m : membersRead(def))
      if (m->kind == NodeKind::UsingNameDecl && inheritsConstructors(static_cast<UsingNameDecl*>(m), def))
        known = impl->inheritedConstructorBases(def, classType, static_cast<UsingNameDecl*>(m), 0, out) && known;
  return known;
}

EnumDecl* GlobalScope::enumWithConstructors(const Ty* t)
{
  return impl->enumWithConstructors(t);
}

bool GlobalScope::closureHasCaptures(const Ty* t) { return impl->closureWithCaptures(t) != nullptr; }

FunctionDecl* GlobalScope::chooseConversion(const Ty* from, const Ty* to, ConversionKind kind, bool explicitCast, const Ty** foundIn, TemplateArgs* opArgs,
                                            bool contextualBool, bool* ambiguous)
{
  Subst args;
  FunctionDecl* f = impl->chooseConversion(from, to, kind, explicitCast, foundIn, &args, contextualBool, ambiguous);
  if (opArgs)
    *opArgs = impl->templateArgs(args, f);
  return f;
}

TemplateArgs GlobalScope::classArgsOf(const Ty* classType)
{
  return impl->templateArgs(impl->substFor(classType), classType ? classType->decl : nullptr);
}

// f's template parameters bound to args, `this` of objectType.
// What is walked in a class of one element's copy of a `for constexpr` body: the loops' variables, which no declaration
// around it has as its template parameters do, as locals of the walk.
template<typename Locals>
static void pushLoopVariables(Locals& locals, const Subst& subst)
{
  for (const Subst::Pair& p : subst.pairs)
    if (p.param && p.param->kind == NodeKind::TemplateParamDecl && !locals.find(static_cast<TemplateParamDecl*>(p.param)->name))
      locals.push(static_cast<TemplateParamDecl*>(p.param)->name, p.param);
}

// w types what it walks for the element of the packs that args name, where they name a pattern's (codegen's forEachPackElement; not
// a closure's, which its code has everywhere: PatternPlace::bindElement).
template<typename Walker>
static void walkForElement(Walker& w, const TemplateArgs& args)
{
  if (args.elementPacks.empty() || !args.elementPattern)
    return;
  w.elementArgs = &args;
  w.elementClosure = elementClosures;
}

// w walks f's code under of's arguments, as Impl::setUpInitializerWalk does an initializer; objectType: what `this` points to, null
// for the class it is in.
template<typename Impl, typename Walker, typename Arguments>
static void walkCodeOf(Impl& impl, Walker& w, FunctionDecl* f, const Arguments& of, const Ty* objectType)
{
  for (Decl* p = f; p; p = p->parent)
    for (Decl* tp : p->templateParams)
      w.locals.push(static_cast<TemplateParamDecl*>(tp)->name, tp);
  pushLoopVariables(w.locals, of.args);
  impl.pushEnclosingLocals(f, w.locals); // (a member function of a class a function's body declares)
  // The qualifier of an out-of-line definition (`ScrollBar<Policy>::ScrollBar`) is looked up
  // from the definition's own namespace, where the class is visible.
  w.scope = impl.lexicalScopeOf(f);
  if (f->name.parts.size() > 1)
    w.scope = w.semanticScopeFor(f, f->name);
  Impl::walkUnder(w, of);
  if (objectType)
    w.thisType = impl.thisTypeOf(objectType);
  else if (Decl* cls = Impl::enclosingClassDecl(w.scope))
    w.thisType = impl.thisTypeOf(impl.substitute(impl.selfType(cls), of.args));
}

const Ty* GlobalScope::typeFunctionFor(FunctionDecl* f, FunctionDecl* nodes, const TemplateArgs& args, const Ty* objectType,
                                       const InstanceCopier* copier, bool retypingElements, bool keepBranches, const std::vector<Stmt*>* path,
                                       bool checked, Rewrites* rewrites, const Ty** result)
{
  Impl& impl = *this->impl;
  if (!f->file || !f->file->tokens)
    return nullptr;
  const Impl::ArgumentsOfCode of(impl, f, toSubst(args));
  ResolveStats scratch;
  Impl::Walker w(impl, scratch, LocalStack(f), *f->file->tokens, f->file->text);
  w.file = checked ? f->file : nullptr;
  w.retypingElements = retypingElements;
  w.localTypesKept = retypingElements || (copier && copier->keepClosures);
  w.keepConstexprBranches = keepBranches;
  w.retypePath = path;
  w.elementRewrites = rewrites;
  if (retypingElements && f->body) // (a declaration alone, privateDefaultArguments', has its default arguments typed for the element)
    w.typedAgain = f;
  walkForElement(w, args);
  walkCodeOf(impl, w, f, of, objectType);
  static bool debugCalls = getenv("KPP_DEBUG_CALLS") != nullptr;
  if (debugCalls)
  {
    std::string line = "retype " + impl.debugName(f->name.last().symbol) + ":";
    for (const Subst::Pair& p : of.args.pairs)
      line += " " + impl.debugName(static_cast<TemplateParamDecl*>(p.param)->name) + "=" + impl.types.toString(p.type, &impl.symbols);
    fprintf(stderr, "%s\n", line.c_str());
  }
  if (copier)
    impl.indexCopy(*copier, nodes, w.scope, &of.args, nodes); // the copy's local classes and enums: scopes of their own members
  const Ty* own = nullptr;
  w.walkInstance(nodes, result ? *result : own);
  return result ? *result : own;
}

void GlobalScope::retypeFor(FunctionDecl* f, const TemplateArgs& args, const Ty* objectType, bool packElement, const std::vector<Stmt*>* path,
                            Rewrites* rewrites)
{
  typeFunctionFor(f, f, args, objectType, nullptr, true, packElement, path, false, rewrites);
}

// The copies being typed by this thread, each with its level (Impl::cachedLevels): one asked for meanwhile, by a constant in
// the code copied, is what it is a copy of, and what is computed from that is not kept (Impl::cycleCutAt).
static thread_local std::vector<std::pair<const void*, int>> constantsCopiesInProgress;
struct ConstantsCopyInProgress
{
  ConstantsCopyInProgress(const void* of, int level) { constantsCopiesInProgress.push_back({of, level}); }
  ~ConstantsCopyInProgress() { constantsCopiesInProgress.pop_back(); }
  ConstantsCopyInProgress(const ConstantsCopyInProgress&) = delete;
  ConstantsCopyInProgress& operator=(const ConstantsCopyInProgress&) = delete;
  static bool cut(const void* of, int& cutAt)
  {
    for (const auto& [copied, level] : constantsCopiesInProgress)
      if (copied == of)
      {
        cutAt = std::min(cutAt, level);
        return true;
      }
    return false;
  }
};

// body (a function's or a call operator's whose statements are statements) or the copy of it that make makes: where a loop
// outside its lambdas and classes, which have copies of their own, was typed for one element after another.
template<typename Make>
auto GlobalScope::Impl::constantsCopyOf(Node* body, Stmt* statements, const Make& make) -> Node*
{
  if (!mayHaveForConstexpr(statements))
    return body;
  {
    std::shared_lock lock(constantsBodiesMutex);
    if (auto it = constantsBodies.find(body); it != constantsBodies.end())
      return it->second;
  }
  if (ConstantsCopyInProgress::cut(body, cycleCutAt))
    return body;
  auto typedInPlace = [](Node* n)
  { return n->kind == NodeKind::ForConstexprStmt && static_cast<ForConstexprStmt*>(n)->listed && static_cast<ForConstexprStmt*>(n)->elementBodies.empty(); };
  bool inPlace = false;
  forEachNodeExcept(statements, [&](Node* n) { inPlace = inPlace || typedInPlace(n); },
                    [](Node* n) { return n->kind == NodeKind::LambdaExpr || n->kind == NodeKind::ClassDecl; });
  Node* copy = body;
  if (inPlace)
  {
    ConstantsCopyInProgress making(body, cachedLevels);
    // (what its walk reads, the walk of the nodes copied read: in no unit's record, but in one, as an edit of what is read outside of
    // any is a build from scratch)
    Dependencies dropped;
    RecordInto apart(&dropped);
    CollectNothing apartFromAnswers;
    OwnBudget budget;
    OrdinaryLayout ordinary; // (whoever asks first, a static_assert too: the copy is every constant's)
    InstanceCopier copier(instanceArena());
    copier.forConstants = copier.keepClosures = true;
    copy = make(copier);
  }
  std::unique_lock lock(constantsBodiesMutex);
  return constantsBodies.emplace(body, copy).first->second; // (two threads may each make one: the first is everyone's)
}

// The function whose parameters, initializers and statements a constant runs for body, an instance's body.
auto GlobalScope::Impl::constantsBody(FunctionDecl* body) -> FunctionDecl*
{
  if (!(body->attributes & ATTR_InstanceCopy) || !body->file || !body->file->tokens)
    return body;
  return static_cast<FunctionDecl*>(constantsCopyOf(body, body->body, [&](InstanceCopier& copier) -> Node*
  {
    FunctionDecl* copy = copier.function(body);
    copy->instanceMark = body->instanceMark;
    const Subst* const given = argumentsOfCopy(body); // (what its walk had: Walker::walkDecl)
    const ArgumentsOfCode of(*this, body, given ? *given : Subst{});
    ResolveStats scratch;
    Walker w(*this, scratch, LocalStack(body), *body->file->tokens, body->file->text);
    w.walkForConstants();
    walkCodeOf(*this, w, body, of, nullptr);
    w.returnFrames.push_back(nullptr);
    w.walkDecl(copy);
    w.returnFrames.pop_back();
    return copy;
  }));
}

// So for body, a generic lambda's call operator for the arguments own of its own parameters (runLambdaInstance).
auto GlobalScope::Impl::constantsCallOperator(LambdaExpr* body, const Ty* lambdaTy, const Subst& own) -> LambdaExpr*
{
  return static_cast<LambdaExpr*>(constantsCopyOf(body, body->body, [&](InstanceCopier& copier) -> Node*
  {
    LambdaEnv env;
    if (!lambdaEnvOf(lambdaTy, env))
      return body;
    LambdaExpr* copy = copier.lambdaInstance(body);
    const ArgumentsOfCode of(env, own);
    ResolveStats scratch;
    Walker w(*this, scratch, env.locals, env.tokensNow(), env.textNow());
    w.walkForConstants();
    w.scope = env.scope;
    w.thisType = env.thisType;
    walkUnder(w, of);
    w.instantiationDepth = env.depth + 1;
    w.constCopyCaptures = env.constCopies;
    nameOwnCaptures(w, copy, env);
    std::vector<const Ty*> params;
    const Ty* result = nullptr;
    walkCallOperator(w, copy, copier, of.args, params, result);
    return copy;
  }));
}

// The nodes of l, of closure type type, that a constant reads and runs: of a lambda with a `for constexpr` in its body the ones
// with a body for each element of its loops (constLambdas). Null, constWhy saying so, where l's nodes are not those of that closure
// and it is not known where the lambda was written.
auto GlobalScope::Impl::constLambdaNodes(LambdaExpr* l, const Ty* type) -> LambdaExpr*
{
  const Ty* const t = type ? types.unqualified(types.stripRef(type)) : nullptr;
  // (one that no walk has typed yet: the lambda of the copy of the function that made the closure, constCallClosure)
  auto typedAsIs = [&]
  {
    LambdaExpr* typed = l->ty ? nullptr : constTypedCopyOf(l, type);
    return typed ? typed : l;
  };
  if (!t || !mayHaveForConstexpr(l->body))
    return typedAsIs();
  LambdaEnv env;
  {
    std::shared_lock lock(constLambdasMutex);
    if (auto it = constLambdas.find(t); it != constLambdas.end())
    {
      if (it->second.nodes)
        return it->second.nodes;
      env = it->second.around.now();
    }
  }
  if (env.tokens && env.depth <= 16 && !ConstantsCopyInProgress::cut(t, cycleCutAt))
  {
    ConstantsCopyInProgress making(t, cachedLevels);
    Dependencies dropped; // (as in constantsCopyOf)
    RecordInto apart(&dropped);
    CollectNothing apartFromAnswers;
    OwnBudget budget;
    OrdinaryLayout ordinary;
    InstanceCopier copier(instanceArena());
    copier.forConstants = copier.keepClosures = true;
    auto* copy = static_cast<LambdaExpr*>(copier.expression(env.lambda));
    ResolveStats scratch;
    Walker w(*this, scratch, env.locals, env.tokensNow(), env.textNow());
    w.walkForConstants();
    w.scope = env.scope;
    w.thisType = env.thisType;
    w.activeSubst = env.subst.pairs.empty() ? nullptr : &env.subst;
    w.instantiationDepth = env.depth + 1;
    w.constCopyCaptures = env.constCopies;
    if (const Ty* made = w.walkExpr(copy); made && types.unqualified(made) == t) // (which keeps it: Walker::noteConstLambda)
      return copy;
  }
  LambdaExpr* const typed = typedAsIs();
  if (typed->ty && types.unqualified(types.stripRef(typed->ty)) == t)
    return typed;
  if (constWhy().empty())
    constWhy() = "a call of a lambda of a `for constexpr`, whose code is not known for this element of the loop";
  return nullptr;
}

FunctionDecl* GlobalScope::instanceBody(FunctionDecl* f, const TemplateArgs& args, const Ty* objectType)
{
  if (args.empty() || !f->file || !f->file->tokens)
    return f;
  const Impl::InstanceRecord* record = impl->functionInstance(f, args, objectType);
  return record->body ? record->body : f;
}

auto GlobalScope::Impl::functionInstance(FunctionDecl* f, const TemplateArgs& args, const Ty* objectType) -> InstanceRecord*
{
  // The record the checker's instantiation checks use too (the same `this` type as theirs), so
  // that what they typed is used as it is.
  Subst subst = toSubst(args);
  const Ty* thisType = nullptr;
  if (objectType)
    thisType = thisTypeOf(objectType);
  else if (Decl* cls = owningClassOf(f))
    thisType = thisTypeOf(substitute(selfType(cls), subst));
  bool producer;
  InstanceRecord* record = claimInstance(f, subst, thisType, producer);
  if (!producer)
  {
    // (queued by a walk, and not started: its code is needed now, so it is typed here, not waited for, as the threads that would
    // type it may each wait here for another. GlobalScope::queueInstances)
    if (record->state.load(std::memory_order_acquire) != 2 && record->queued.exchange(0) == 1)
      runQueuedInstance(record);
    else
      waitForInstance(record); // (asked for again while being typed: what exists so far)
    return record;
  }
  RecordInto into(&record->deps); // what typing the instance reads is its own
  declarationOfDefinition(f);     // `static` and `virtual` onto an out-of-line definition before it is copied
  InstanceCopier copier(instanceArena());
  FunctionDecl* copy = copier.function(f);
  copy->instanceMark = instanceMarkOf(subst);
  record->body = copy;
  noteCopied(record);
  // (an instance that no walk asked for, as no call names it: a conversion function, a destructor, an operator that a defaulted
  // one calls. Its errors are said as those of the others, where code generation emits it.)
  record->deducedReturn = outer->typeFunctionFor(f, copy, args, objectType, &copier, false, false, nullptr, true, nullptr, &record->deducedReturn);
  markBuilt(record->state);
  return record;
}

// KPP_CHECK_PRIVATE_COPY (privateInstance): where two copies of the same nodes differ, kept the copy that kept the types,
// typed the one typed by a walk of its own. The copiers allocate their blocks in the same order: each pair byte for byte, a
// pointer into one copy's blocks matching the same place in the other's. A declaration in a `for constexpr` body may have
// no type in kept where the walk gave it the last element's (the elements' walks type it). A declaration's type that its
// walk does not write, which someone asking for it cached on the instance's node before the copy (a captured local's,
// the function's own), is in kept only: the same as typeOf (the type asked for) gives typed's. The first difference, as a
// sentence ("" for none); differences counts them all.
static std::string privateCopyDifference(const std::vector<InstanceCopier::Block>& kept, const std::vector<InstanceCopier::Block>& typed,
                                         const std::function<size_t(uint32_t token)>& lineOf, const std::function<const Ty*(Decl*)>& typeOf,
                                         size_t& differences)
{
  if (kept.size() != typed.size())
  {
    ++differences;
    return "the copies allocated " + std::to_string(kept.size()) + " and " + std::to_string(typed.size()) + " blocks";
  }
  using Starts = std::vector<std::pair<uintptr_t, uint32_t>>;
  auto startsOf = [](const std::vector<InstanceCopier::Block>& blocks)
  {
    Starts starts;
    starts.reserve(blocks.size());
    for (uint32_t i = 0; i < blocks.size(); ++i)
      starts.push_back({uintptr_t(blocks[i].at), i});
    std::sort(starts.begin(), starts.end());
    return starts;
  };
  Starts keptStarts = startsOf(kept), typedStarts = startsOf(typed);
  // A pointer's block and offset in it, or (UINT32_MAX, 0) outside the copy.
  auto place = [](const std::vector<InstanceCopier::Block>& blocks, const Starts& starts, uintptr_t p) -> std::pair<uint32_t, uintptr_t>
  {
    auto it = std::upper_bound(starts.begin(), starts.end(), std::make_pair(p, UINT32_MAX));
    if (it == starts.begin())
      return {UINT32_MAX, 0};
    --it;
    if (p - it->first >= blocks[it->second].size)
      return {UINT32_MAX, 0};
    return {it->second, p - it->first};
  };
  std::string first;
  for (size_t i = 0; i < kept.size(); ++i)
  {
    auto* a = static_cast<const unsigned char*>(kept[i].at);
    auto* b = static_cast<const unsigned char*>(typed[i].at);
    if (kept[i].size != typed[i].size || kept[i].node != typed[i].node || (kept[i].node && a[0] != b[0]))
    {
      ++differences;
      if (first.empty())
        first = "block " + std::to_string(i) + " is not the same node";
      continue;
    }
    bool isDecl = kept[i].node && NodeKind(a[0]) >= NodeKind::NamespaceDecl && NodeKind(a[0]) <= NodeKind::ImportDecl;
    for (size_t at = 0; at < kept[i].size; at += 8)
    {
      size_t length = std::min<size_t>(8, kept[i].size - at);
      if (std::memcmp(a + at, b + at, length) == 0)
        continue;
      uintptr_t wordA = 0, wordB = 0;
      std::memcpy(&wordA, a + at, length);
      std::memcpy(&wordB, b + at, length);
      if (length == 8)
      {
        std::pair<uint32_t, uintptr_t> pa = place(kept, keptStarts, wordA), pb = place(typed, typedStarts, wordB);
        if (pa.first != UINT32_MAX && pa == pb)
          continue;
        bool cachedType = isDecl && a + at == reinterpret_cast<const unsigned char*>(&reinterpret_cast<const Decl*>(a)->cachedType);
        if (cachedType && kept[i].inElementBody && wordA == 0)
          continue;
        if (cachedType && wordB == 0 && uintptr_t(typeOf(static_cast<Decl*>(const_cast<void*>(typed[i].at)))) == wordA)
          continue;
      }
      ++differences;
      if (!first.empty())
        continue;
      char hex[64];
      std::snprintf(hex, sizeof hex, "%llx, typed %llx", (unsigned long long)wordA, (unsigned long long)wordB);
      first = (kept[i].node ? std::string(nodeKindName(NodeKind(a[0]))) + " (line " + std::to_string(lineOf(reinterpret_cast<const Node*>(a)->token)) + ")"
                            : "an array of " + std::to_string(kept[i].size) + " bytes") +
              " at byte " + std::to_string(at) + ": kept " + hex;
    }
  }
  return first;
}

void GlobalScope::Impl::noteSharedLocals(const InstanceCopier& copier)
{
  if (copier.sharedLocals.empty())
    return;
  std::lock_guard lock(sharedLocalsMutex);
  for (const auto& [copy, copied] : copier.sharedLocals)
  {
    auto earlier = sharedLocals.find(copied); // (a copy of a copy)
    sharedLocals.insert_or_assign(copy, earlier == sharedLocals.end() ? copied : earlier->second);
  }
}

VariableDecl* GlobalScope::sharedLocalOf(VariableDecl* v)
{
  std::lock_guard lock(impl->sharedLocalsMutex);
  auto it = impl->sharedLocals.find(v);
  return it == impl->sharedLocals.end() ? v : it->second;
}

TemplateArgs GlobalScope::argumentsAround(const Decl* d)
{
  const Subst* own = nullptr;
  for (const Decl* p = d; p && !own; p = p->parent)
    if (p->elementMark && p->kind == NodeKind::VariableDecl)
      own = impl->recordedArguments(p);
    else if (p->kind == NodeKind::FunctionDecl)
      own = impl->argumentsOfCopy(static_cast<const FunctionDecl*>(p));
  return own ? impl->templateArgs(*own, d) : TemplateArgs{};
}

FunctionDecl* GlobalScope::privateInstance(FunctionDecl* f, const TemplateArgs& args, const Ty* objectType)
{
  if (!f->file || !f->file->tokens)
    return f;
  FunctionDecl* shared = instanceBody(f, args, objectType);
  impl->declarationOfDefinition(f);
  // The instantiation's nodes copied with the types their walk wrote, which a walk of the copy's own wrote again until
  // 2026-12-01: 6.8% of codegen's CPU time in the game's debug build. Nodes that hold what that walk made of its own
  // (InstanceCopier::keepTypes) are copied again without the types, and typed.
  static const bool check = std::getenv("KPP_CHECK_PRIVATE_COPY") != nullptr;
  std::vector<InstanceCopier::Block> keptBlocks;
  InstanceCopier copier(impl->instanceArena());
  copier.keepClosures = true; // its lambdas and its classes are the instantiation's types
  copier.keepTypes = true;
  if (check)
    copier.blocks = &keptBlocks;
  FunctionDecl* copy = copier.function(shared);
  if (copy)
  {
    impl->noteSharedLocals(copier);
    copy->instanceMark = shared->instanceMark;
    // What a walk of the copy records before it types it: its arguments (Impl::instanceSubstOf).
    if (Subst s = impl->codeSubst(f, toSubst(args)); !s.pairs.empty())
      impl->recordInstanceSubst(copy, s);
    if (!check)
      return copy;
  }
  std::vector<InstanceCopier::Block> typedBlocks;
  InstanceCopier typing(impl->instanceArena());
  typing.keepClosures = true;
  if (check)
    typing.blocks = &typedBlocks;
  FunctionDecl* typed = typing.function(shared);
  impl->noteSharedLocals(typing);
  typed->instanceMark = shared->instanceMark;
  typeFunctionFor(f, typed, args, objectType, &typing);
  if (!copy)
    return typed;
  static std::atomic<size_t> checked{0}, differing{0};
  auto lineOf = [&](uint32_t token)
  {
    size_t line = 1;
    for (size_t i = 0, end = (*f->file->tokens)[std::min<size_t>(token, f->file->tokens->size() - 1)].offset; i < end && i < f->file->text.size(); ++i)
      line += f->file->text[i] == '\n';
    return line;
  };
  size_t differences = 0;
  std::string first = privateCopyDifference(keptBlocks, typedBlocks, lineOf, [&](Decl* d) { return typeOfDecl(d); }, differences);
  size_t n = ++checked, d = differing += !first.empty();
  if (!first.empty())
    std::fprintf(stderr, "%s:%zu: error: KPP_CHECK_PRIVATE_COPY: the private copy of %s that kept its types differs from one typed by its own walk in %zu places, the first %s\n",
                 f->file->path.c_str(), lineOf(f->token), impl->debugName(f->name.last().symbol).c_str(), differences, first.c_str());
  if (n % 2000 == 0)
    std::fprintf(stderr, "KPP_CHECK_PRIVATE_COPY: %zu copies checked, %zu differ\n", n, d);
  return copy;
}

bool GlobalScope::converts(const Ty* from, const Ty* to)
{
  return from && to && impl->conversionRank(from, to) < Impl::NotViable;
}

const Ty* GlobalScope::compositePointer(const Ty* a, const Ty* b) { return a && b ? impl->compositePointer(a, b) : nullptr; }

std::optional<bool> GlobalScope::aggregateClass(const Ty* t) { return impl->aggregateClass(t); }

bool GlobalScope::isExplicit(FunctionDecl* f, const TemplateArgs& args)
{
  Subst s = toSubst(args);
  return impl->isExplicit(f, args.empty() ? nullptr : &s);
}

bool GlobalScope::isNoexcept(FunctionDecl* f, const TemplateArgs& args)
{
  Subst s = toSubst(args);
  std::optional<bool> v = impl->isNoexcept(f, args.empty() ? nullptr : &s);
  return !v || *v; // (a condition that is no constant: as declared, noexcept)
}

GlobalScope::CopyConstructors GlobalScope::copyConstructorsOf(const Ty* t)
{
  ClassDecl* def = impl->classDefinition(t);
  if (!def)
    return {};
  const Impl::SpecialMembers s = impl->specialMembersOf(def, t);
  return {s.copyCtor, s.copyCtorNonConst, s.moveCtor, s.moveCtorConst, s.copyTied, s.copyNonConstTied, s.moveTied, s.copyCtorDeclared, s.moveCtorDeclared};
}

GlobalScope::Given GlobalScope::givenAs(const Ty* argument)
{
  const Ty* object = argument->isReference() ? argument->inner : argument;
  bool constant = object->isConst;
  for (; object->kind == TyKind::Array && object->inner; constant = constant || object->isConst)
    object = object->inner; // (a const array's elements are const)
  if (argument->kind == TyKind::LRef)
    return constant ? Given::ConstLvalue : Given::Lvalue;
  return constant ? Given::ConstEnding : Given::Ending;
}

bool GlobalScope::refersTo(const Ty* reference, const Ty* result, TypeTable& types)
{
  return result->isReference() && (types.unqualified(reference->inner)->kind == TyKind::Class || types.referenceCompatible(result->inner, reference->inner));
}

const Ty* GlobalScope::givenType(const Ty* t, Given given, TypeTable& types)
{
  const Ty* object = types.qualified(types.unqualified(t), given == Given::ConstLvalue || given == Given::ConstEnding, false);
  return given == Given::Ending || given == Given::ConstEnding ? types.rref(object) : types.lref(object);
}

GlobalScope::Given GlobalScope::partGiven(Given whole, bool constant, bool isMutable)
{
  const bool ends = whole == Given::Ending || whole == Given::ConstEnding;
  if (isMutable)
    return ends ? Given::Ending : Given::Lvalue;
  if (constant)
    return ends ? Given::ConstEnding : Given::ConstLvalue;
  return whole;
}

GlobalScope::ObjectCopy GlobalScope::objectCopy(const Ty* t, Given given, std::string* why, std::vector<const Ty*>* classes)
{
  return impl->objectCopy(t, given, why, classes);
}

FunctionDecl* GlobalScope::destructorOf(const Ty* t)
{
  ClassDecl* def = impl->classDefinition(t);
  return def ? impl->eligibleDestructor(def, t) : nullptr;
}

bool GlobalScope::constructsWithoutThrowing(const Ty* t, Given given)
{
  return impl->constructibleFrom(t, given, Impl::TraitForm::Nothrow).value_or(false);
}

bool GlobalScope::alternativeAssigned(const Ty* alternative, Given given, const Ty* u)
{
  return impl->alternativeAssigned(alternative, given, impl->types.unqualified(u)).value_or(false);
}

bool GlobalScope::alternativeTakes(const Ty* alternative, const Ty* given, const BinaryExpr* assignment, const Ty* u)
{
  return impl->alternativeTakes(alternative, given, assignment, impl->types.unqualified(u)).value_or(false);
}

GlobalScope::Given GlobalScope::assignedPartsAs(const Ty* t, Given given)
{
  return impl->assignedPartsAs(t, given);
}

GlobalScope::Given GlobalScope::assignedObjectAs(const Ty* t, const Ty* given)
{
  return impl->assignedObjectAs(t, given);
}

bool GlobalScope::assignsNonConstAlone(const Ty* t)
{
  return impl->assignsNonConstAlone(t);
}

FunctionDecl* GlobalScope::otherAssignment(const Ty* t, Given given)
{
  return impl->otherAssignment(t, given);
}

bool GlobalScope::assignedByOther(const Ty* t, Given given)
{
  return impl->traitValue("assignedByOwn", {givenType(t, given, impl->types)}) == std::optional<bool>(false);
}

bool GlobalScope::alternativeBuiltInPlace(const Ty* t, const Ty* given, bool direct)
{
  return impl->alternativeBuiltInPlace(t, given, direct);
}

bool GlobalScope::typedUnionMoves(const Ty* u)
{
  u = impl->types.unqualified(u);
  ClassDecl* def = impl->classDefinition(u);
  return def && impl->typedUnionAssigned(u, def, true, Impl::TraitForm::Plain, 0).value_or(true);
}

std::optional<bool> GlobalScope::destructorMayThrow(const Ty* t)
{
  return impl->destructorMayThrow(t);
}

GlobalScope::LambdaNames GlobalScope::closureNames(LambdaExpr* l, const Ty* closure)
{
  return impl->closureNames(l, closure);
}

GlobalScope::LambdaNames GlobalScope::namesOfLambda(LambdaExpr* l, bool everyBranch)
{
  return impl->namesOfLambda(l, everyBranch);
}

std::optional<GlobalScope::ClosureMaker> GlobalScope::closureMaker(const Ty* closure)
{
  std::lock_guard lock(impl->closureInstanceMutex);
  auto it = impl->closureMakers.find(impl->types.unqualified(closure));
  return it == impl->closureMakers.end() ? std::nullopt : std::optional<ClosureMaker>(it->second);
}

void GlobalScope::lambdaNames(Node* n, std::unordered_set<Decl*>& inner, std::vector<Decl*>& used, bool& usesThis,
                              std::unordered_map<Decl*, const Ty*>* useTypes, int depth, bool keptBranches, std::vector<BindingUse>* bindingUses)
{
  impl->lambdaNames(n, inner, used, usesThis, useTypes, depth, keptBranches, bindingUses);
}

const Ty* GlobalScope::capturedType(Decl* d, Expr* init, const LambdaNames& names, const LambdaExpr* l, const Ty* lambdaTy)
{
  return impl->capturedType(d, init, names, l, lambdaTy);
}

const Ty* GlobalScope::capturedBindingType(const VariableDecl* object, uint32_t name, const Ty* use, const Ty* lambdaTy)
{
  return impl->capturedBindingType(object, name, use, lambdaTy);
}

bool GlobalScope::capturedFromConst(const Decl* d, const Ty* lambdaTy, uint32_t binding)
{
  std::optional<Impl::CapturedAs> noted = impl->notedCapture(lambdaTy, d, binding);
  return noted && noted->constant;
}

std::optional<std::vector<GlobalScope::ClosurePart>> GlobalScope::closureValueParts(const Ty* lambdaTy)
{
  return impl->closureValueParts(lambdaTy);
}

const Ty* GlobalScope::destructorLoosens(const Ty* t)
{
  return impl->destructorLoosens(t);
}

bool GlobalScope::hasVirtualDestructor(const Ty* t)
{
  return impl->hasVirtualDestructor(t);
}

bool GlobalScope::hasForeignVtable(const Ty* t)
{
  return impl->foreignVtableClass(t) != nullptr;
}

void GlobalScope::Impl::setUpInitializerWalk(Walker& w, VariableDecl* v, const ArgumentsOfCode& of)
{
  const Subst& subst = of.args;
  for (Decl* p = v; p; p = p->parent)
    for (Decl* tp : p->templateParams)
      w.locals.push(static_cast<TemplateParamDecl*>(tp)->name, tp);
  pushLoopVariables(w.locals, subst);
  pushEnclosingLocals(v, w.locals); // (a data member's of a class a function template's body declares)
  w.scope = lexicalScopeOf(v);
  if (v->name.parts.size() > 1)
    w.scope = w.semanticScopeFor(v, v->name);
  walkUnder(w, of);
  w.thisType = thisIn(TypeContext{w.scope, &w.locals, &subst});
}

void GlobalScope::Impl::walkInitializerCopy(Walker& w, VariableDecl* v, const ArgumentsOfCode& of, Expr* init, const InstanceCopier* copier)
{
  setUpInitializerWalk(w, v, of);
  if (copier)
    indexCopy(*copier, init, w.scope, &of.args); // (the classes its lambdas declare: the copy's, as a function instance's are)
  w.walkExpr(init);
  // (of a name of several functions the one of the declared type, as in a class that is no template: until 2026-12-24 the first of the
  // name, so that `Fn f = &Pool::of;` of a class template called a function of another type, silently)
  w.bindInitializerAddresses(v, init, of.args);
}

void GlobalScope::Impl::typeInitializerCopy(VariableDecl* v, const Subst& args, InstanceRecord* record)
{
  const ArgumentsOfCode of(*this, v, args);
  InstanceCopier copier(instanceArena());
  record->init = copier.expression(v->init);
  ResolveStats scratch;
  Walker w(*this, scratch, LocalStack(v), *v->file->tokens, v->file->text);
  walkInitializerCopy(w, v, of, record->init, &copier);
  markBuilt(record->state);
}

auto GlobalScope::Impl::checkInitializer(VariableDecl* v, const Subst& args, Expr* source) -> InstanceRecord*
{
  if ((v->flags & (DF_Typedef | DF_Extern)) || !std::all_of(args.pairs.begin(), args.pairs.end(), [&](const Subst::Pair& p)
      {
        return p.type && p.type->isKnown() && !types.isDependent(p.type) && !mentionsUnknown(p.type);
      }))
    return nullptr;
  // (keyed apart from the typing's record, which has no this type)
  bool producer = false;
  InstanceRecord* checked = claimInstance(v, args, types.pointer(types.voidType()), producer);
  if (!producer)
    return checked;
  {
    const ArgumentsOfCode of(*this, v, args);
    const Subst& subst = of.args;
    RecordInto into(&checked->deps);
    const bool closuresKept = source != v->init;
    InstanceCopier copier(instanceArena());
    copier.keepClosures = closuresKept;
    Expr* copy = copier.expression(source);
    noteSharedLocals(copier);
    ResolveStats scratch;
    Walker w(*this, scratch, LocalStack(v), *v->file->tokens, v->file->text);
    setUpInitializerWalk(w, v, of);
    indexCopy(copier, copy, w.scope, &subst); // (the classes its lambdas' bodies declare: `struct Box { T a; };` in one)
    w.file = v->file;
    w.initializerOf = checked;
    w.localTypesKept = closuresKept;
    const Ty* initTy = w.walkExpr(copy);
    w.checkUnevaluated(copy, true); // (a part that a constant's value leaves out: code generation never sees it)
    const Ty* declared = declaredTypeOf(v, &subst, 0);
    if (declared && declared->isKnown() && !containsAuto(declared) && !mentionsUnknown(declared))
    {
      if (!astMentionsAuto(v->type)) // (a type that copy itself gives chooses nothing for it)
        w.bindTemplateAddresses(copy, declared);
      w.checkInitialization(v, copy, copy->ty ? copy->ty : initTy, declared); // (the type of the function chosen)
      if (!v->parent || v->parent->kind != NodeKind::ClassDecl || (v->flags & DF_Static))
        w.noteDestroyed(copy, declared);
    }
    // (until 2026-12-28 `static constexpr auto CALL = &T::over;` of several functions was the first of them, silently)
    w.checkFunctionNamesBound(0);
    // And what it names against their access, in v's class under this instance's arguments, as walkDecl checks a plain
    // class's static member's initializer after it walks it ([class.access] 8: the initializer is in its member's scope).
    // Until 2026-12-02 no one checked an instance's copy: Counted<V>'s `static i32 total = T::secret() + 1;` called V's
    // private secret, which C++ refuses.
    if (accessWarnings || accessErrors)
    {
      const Ty* self = nullptr;
      if (Decl* cls = enclosingClassDecl(w.scope); cls && cls->kind == NodeKind::ClassDecl)
        self = substitute(selfType(cls), subst);
      checkAccessIn(v, w.namingClasses, self, copy);
    }
  }
  markBuilt(checked->state);
  return checked;
}

bool GlobalScope::Impl::checkReadInitializers()
{
  if (!codeGenerated)
    return false; // (none counts)
  std::vector<InitializerRead*> reads;
  {
    std::lock_guard lock(uncheckedInitializersMutex);
    reads.swap(uncheckedInitializers);
  }
  // One whose check a compile server's edit took out, only where a constant that counts reads it still: what it names may have
  // gone with the code that read it.
  if (std::any_of(reads.begin(), reads.end(), [](const InitializerRead* read) { return read->again; }))
  {
    std::vector<InitializerRead*> uncounted;
    {
      std::lock_guard lock(checkerErrorsMutex);
      std::vector<const void*> again;
      for (const InitializerRead* read : reads)
        if (read->again)
          again.push_back(read);
      const std::unordered_set<const void*>& counted = askWhatRan(again).counting;
      auto gone = std::stable_partition(reads.begin(), reads.end(),
                                        [&](const InitializerRead* read) { return !read->again || counted.count(read) || usedCopies.contains(read); });
      uncounted.assign(gone, reads.end());
      reads.erase(gone, reads.end());
    }
    std::lock_guard lock(uncheckedInitializersMutex);
    uncheckedInitializers.insert(uncheckedInitializers.end(), uncounted.begin(), uncounted.end());
  }
  if (reads.empty())
    return false;
  unsigned threads = unsigned(std::min<size_t>(std::max(1u, std::thread::hardware_concurrency()), std::max<size_t>(1, reads.size() / 64)));
  std::vector<std::pair<const InstanceRecord*, const void*>> checks(reads.size());
  parallelFor(reads.size(), threads, [&](size_t i) { checks[i] = checkReadInitializer(*reads[i]); });
  std::lock_guard lock(checkerErrorsMutex);
  for (size_t i = 0; i < reads.size(); ++i)
  {
    reads[i]->again = false;
    if (auto [record, check] = checks[i]; check)
    {
      initializerChecks[reads[i]] = check;
      readsCheckedBy[record].push_back(reads[i]);
    }
  }
  constCountedStale = true;
  return true;
}

auto GlobalScope::Impl::checkReadInitializer(const InitializerRead& read) -> std::pair<const InstanceRecord*, const void*>
{
  if (read.of->kind == NodeKind::VariableDecl)
  {
    auto* v = static_cast<VariableDecl*>(read.of);
    const InstanceRecord* record = checkInitializer(v, read.subst, hasLambda(v->init) ? constInitializerOf(v, &read.subst) : v->init);
    return {record, record};
  }
  // (a default argument: found by the walk of the declaration's copy, that of the call's in code generation)
  const InstanceRecord* record = functionInstance(static_cast<FunctionDecl*>(read.of), templateArgs(read.subst, read.of), nullptr);
  return {record, record->body ? record->body->params[read.parameter] : nullptr};
}

Expr* GlobalScope::instanceInitializer(VariableDecl* v, const TemplateArgs& args, const void** checked)
{
  if (args.empty() || !v->init || !v->file || !v->file->tokens)
    return v->init;
  Impl& impl = *this->impl;
  Subst subst = toSubst(args);
  // Code generation uses it here (checked): a data member's default initializer where it emits a construction that leaves the
  // member to it, a static member's or a variable template's where it emits the variable, which is where C++ instantiates it
  // ([class.base.init] 9, [temp.inst] 3, 7), so it is checked in this instance now, once (Impl::checkInitializer), by a walk of
  // a copy of its own, the one code generation reads typed as before. Until 2026-12-01 none was: an instance's copy was typed
  // alone, and `T held = 5;` or `static T shared = 5;` of a T that two constructors take equally well ran the first, silently.
  // One holding a lambda is checked by a copy of the typed copy that keeps its closures, as privateInstance's is, once that is
  // typed: its closures are the classes the typed copy declares (indexCopy), which a copy of v's initializer would
  // declare again; and its generic lambdas' environments stay the typed copy's (Walker::localTypesKept). (Until 2026-12-01 none
  // was checked: `T held = [] { return 6; }();` ran Number(i64) silently.)
  const bool lambda = Impl::hasLambda(v->init);
  auto check = [&](Expr* source) { *checked = impl.checkInitializer(v, subst, source); };
  if (checked && !lambda)
    check(v->init);
  bool producer;
  Impl::InstanceRecord* record = impl.claimInstance(v, subst, nullptr, producer);
  std::optional<RecordInto> into; // what typing the instance reads is its own
  if (producer)
    into.emplace(&record->deps);
  if (!producer)
  {
    const bool built = impl.waitForInstance(record);
    if (checked && lambda && record->init && built)
      check(record->init); // (not while this thread types it: the copy so far)
    return record->init ? record->init : v->init; // (on the producing thread while it types: the copy so far)
  }
  impl.typeInitializerCopy(v, subst, record);
  into.reset();
  if (checked && lambda)
    check(record->init);
  return record->init;
}

void GlobalScope::typeInitializerFor(VariableDecl* v, Expr* init, const TemplateArgs& args, const InstanceCopier* copier, bool keepBranches, Rewrites* rewrites)
{
  if (!v->file || !v->file->tokens)
    return;
  Impl& impl = *this->impl;
  const Impl::ArgumentsOfCode of(impl, v, toSubst(args));
  ResolveStats scratch;
  Impl::Walker w(impl, scratch, LocalStack(v), *v->file->tokens, v->file->text);
  w.retypingElements = !copier;
  w.localTypesKept = !copier || copier->keepClosures;
  w.keepConstexprBranches = keepBranches;
  w.elementRewrites = rewrites;
  walkForElement(w, args);
  impl.walkInitializerCopy(w, v, of, init, copier);
}

Expr* GlobalScope::privateInitializer(VariableDecl* v, Expr* init, const TemplateArgs& args)
{
  InstanceCopier copier(impl->instanceArena());
  copier.keepClosures = true; // its lambdas and their classes are init's types
  Expr* copy = copier.expression(init);
  impl->noteSharedLocals(copier);
  typeInitializerFor(v, copy, args, &copier);
  return copy;
}

void GlobalScope::retypeInitializerFor(VariableDecl* v, Expr* init, const TemplateArgs& args, bool packElement, Rewrites* rewrites)
{
  typeInitializerFor(v, init, args, nullptr, packElement, rewrites);
}

FunctionDecl* GlobalScope::privateDefaultArguments(FunctionDecl* f, const TemplateArgs& args, const Ty* objectType)
{
  InstanceCopier copier(impl->instanceArena());
  copier.keepClosures = true; // its lambdas and their classes are f's types
  FunctionDecl* copy = copier.declaration(f);
  impl->noteSharedLocals(copier);
  typeFunctionFor(f, copy, args, objectType, &copier);
  return copy;
}

std::optional<bool> GlobalScope::requirementsHold(RequiresExpr* r, Decl* owner, const TemplateArgs& args)
{
  Subst s = toSubst(args);
  return impl->requirementsHold(r, owner, s);
}

VariableDecl* GlobalScope::variableTemplateFor(VariableDecl* primary, const TemplateArgs& args, const Ty* owner, TemplateArgs& sourceArgs)
{
  ConstTarget target;
  target.decl = primary;
  target.owner = owner;
  target.args = args.pairs;
  Subst s;
  VariableDecl* source = impl->constVariableInstance(target, s);
  sourceArgs = impl->templateArgs(s, source);
  return source;
}

VariableDecl* GlobalScope::specializedVariableTemplate(VariableDecl* v)
{
  Impl::TokenScope tokenScope(v->file ? v->file->tokens : nullptr, v->file ? v->file->text : std::string_view());
  Lookup l;
  if (v->name.qualified())
  {
    LocalStack own(v);
    l = impl->lookupQualified(v->name, impl->lexicalScopeOf(v), &own, 1, nullptr);
  }
  else
    impl->lookupAtDeclaration(v, v->name.last().symbol, l, 0, true);
  return Impl::primaryVariableTemplate(l);
}

const Ty* GlobalScope::lambdaInstance(const Ty* lambdaTy, const TemplateArgs& own, TemplateArgs* fullArgs, LambdaExpr** body)
{
  const Subst s = toSubst(own);
  Impl::LambdaEnv env;
  const Ty* callTy = impl->checkLambdaInstance(lambdaTy, s, &env, nullptr, body);
  if (fullArgs)
    *fullArgs = Impl::codeArguments(env, s);
  return callTy;
}

PatternPlace GlobalScope::patternPlace(const Ty* lambdaTy)
{
  Impl::LambdaEnv env;
  return impl->lambdaEnvOf(lambdaTy, env) ? std::move(env.place) : PatternPlace{};
}

PatternPlace GlobalScope::patternPlace(const Decl* d) { return impl->patternPlaceOf(d); }

TemplateArgs GlobalScope::argumentsThere(const Decl* d, const TemplateArgs& given)
{
  return impl->templateArgs(impl->codeSubst(d, toSubst(given)), d);
}

bool GlobalScope::closureForPointer(const Ty* lambdaTy, const Ty* fn, TemplateArgs& own)
{
  Subst arguments;
  if (std::optional<const Ty*> call = impl->closureForPointer(lambdaTy, fn, arguments); !call || !*call)
    return false;
  own.pairs = Impl::argumentsOf(arguments);
  return true;
}

bool GlobalScope::closurePlace(const Ty* lambdaTy, TemplateArgs& args, const Ty*& classType)
{
  Impl::LambdaEnv env;
  if (!impl->lambdaEnvOf(lambdaTy, env))
  {
    // One in a function's body, whose environment is kept only for its default arguments: the arguments its type was made under.
    const Ty* t = impl->types.unqualified(lambdaTy);
    const std::optional<Subst> around = t->decl && t->value != 0 ? impl->lambdaInstanceSubst(t) : std::nullopt;
    if (!around)
      return false;
    args = {};
    args.pairs = Impl::argumentsOf(*around);
    Decl* writer = t->decl->parent;
    while (writer && writer->kind != NodeKind::FunctionDecl)
      writer = writer->parent;
    Decl* cls = writer ? owningClass(writer) : nullptr;
    classType = !cls ? nullptr : cls->kind == NodeKind::EnumDecl ? impl->types.enumType(cls) : impl->substitute(impl->selfType(cls), *around);
    return true;
  }
  args = Impl::codeArguments(env, {});
  const Ty* self = env.thisType && env.thisType->kind == TyKind::Pointer ? env.thisType->inner : env.thisType;
  classType = self ? impl->types.unqualified(impl->types.stripRef(self)) : nullptr;
  return true;
}

std::vector<size_t> GlobalScope::parameterCounts(const LambdaExpr* l, size_t slots, const TemplateArgs& args)
{
  const Subst s = toSubst(args);
  return impl->parameterCounts(l, slots, &s);
}

LambdaExpr* GlobalScope::privateLambdaInstance(const Ty* lambdaTy, LambdaExpr* body, const TemplateArgs& args, bool withBody)
{
  Impl::LambdaEnv env;
  if (!body || !impl->lambdaEnvOf(lambdaTy, env))
    return nullptr;
  LambdaExpr parameters = *body;
  parameters.body = nullptr;
  InstanceCopier copier(impl->instanceArena());
  copier.keepClosures = true; // its lambdas and its classes are the instance's types
  LambdaExpr* copy = copier.lambdaInstance(withBody ? body : &parameters);
  impl->noteSharedLocals(copier);
  impl->typeLambdaCopy(copy, env, toSubst(args), nullptr, false);
  return copy;
}

FunctionDecl* GlobalScope::contextOfCopy(LambdaExpr* l, Decl* context)
{
  auto* instance = context->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(context) : nullptr;
  const bool ofItself = !instance || (instance->lambda && instance->lambda->closure == l->closure); // (else of the lambda around it)
  auto* own = impl->instanceArena().make<FunctionDecl>();
  own->kind = NodeKind::FunctionDecl;
  own->token = l->token;
  own->file = context->file;
  own->parent = ofItself ? context->parent : context;
  own->elementMark = l->closure->elementMark;
  own->name = static_cast<ClassDecl*>(l->closure)->name;
  own->templateParams = ofItself && instance ? instance->templateParams : l->templateParams;
  own->lambda = l;
  own->params = l->params;
  own->body = l->body;
  own->lambdaInstance = true;
  if (const Subst* s = impl->instanceSubstOf(context))
  {
    own->attributes = ATTR_InstanceCopy;
    impl->recordInstanceSubst(own, *s, impl->patternPlaceOf(context));
  }
  return own;
}

void GlobalScope::retypeLambdaFor(const Ty* lambdaTy, LambdaExpr* body, const TemplateArgs& args, bool packElement, Rewrites* rewrites)
{
  Impl::LambdaEnv env;
  if (body && impl->lambdaEnvOf(lambdaTy, env))
    impl->typeLambdaCopy(body, env, toSubst(args), &args, packElement, rewrites);
}

size_t GlobalScope::scopeCount() const { return impl->scopes.load(); }
size_t GlobalScope::entryCount() const { return impl->entries.load(); }
size_t GlobalScope::typeCount() const { return impl->types.size(); }
size_t GlobalScope::typeCountWithoutUnknown(unsigned threads) const { return impl->types.sizeWithoutUnknown(threads); }

void GlobalScope::recordDependencies(bool on) { recordingDependencies = on; }
void GlobalScope::countStatistics(bool on) { countingStatistics = on; }

bool GlobalScope::recordsDependencies() { return recordingDependencies; }

bool GlobalScope::unusedFieldsStand() const
{
  return !impl->fieldNamesChanged && impl->fieldErrorsReported == 0 && impl->fieldChecksWereOn == unusedFieldChecksOn();
}

void GlobalScope::reportUnusedFields(const std::vector<std::unique_ptr<ParsedFile>>& files)
{
  Impl& impl = *this->impl;
  impl.forgetErrorsOf({&impl.fieldCheckUnit}); // (the last report's: what is still unused is reported again)
  {
    std::lock_guard lock(impl.fieldCheckUnit.mutex);
    impl.fieldCheckUnit.putBackRewrites();
    impl.fieldCheckUnit.list = {};
  }
  impl.fieldNamesChanged = false; // (read below: unusedFieldsStand)
  impl.fieldErrorsReported = 0;
  impl.fieldChecksWereOn = unusedFieldChecksOn();
  if (!unusedFieldChecksOn())
    return;
  // What the walk units named (Walker::recordFieldNames), each class's names in one of the parts, sorted.
  using FieldName = std::pair<const Decl*, uint32_t>;
  constexpr size_t parts = std::extent_v<decltype(impl.fieldNames)>;
  const unsigned threads = files.size() < 256 ? 1 : std::max(1u, std::thread::hardware_concurrency()); // (a small program is read sooner than threads start)
  auto partOf = [](const Decl* cls) { return (reinterpret_cast<uintptr_t>(cls) >> 6) % parts; };
  std::vector<std::vector<FieldName>> byShard[parts], named(parts);
  parallelFor(parts, threads, [&](size_t s)
  {
    byShard[s].resize(parts);
    std::lock_guard lock(impl.fieldNames[s].mutex);
    for (const auto& [unit, list] : impl.fieldNames[s].map)
      for (const FieldName& name : list)
        byShard[s][partOf(name.first)].push_back(name);
  });
  parallelFor(parts, threads, [&](size_t p)
  {
    for (std::vector<std::vector<FieldName>>& shard : byShard)
      named[p].insert(named[p].end(), shard[p].begin(), shard[p].end());
    std::sort(named[p].begin(), named[p].end());
  });
  auto isNamed = [&](const ClassDecl* c, uint32_t symbol)
  {
    const std::vector<FieldName>& names = named[partOf(c)];
    return std::binary_search(names.begin(), names.end(), FieldName(c, symbol));
  };
  // What another configuration's code spells, which the parser dropped for this one (a false `when` at namespace or class
  // scope, a declaration-scope `if constexpr` branch not taken: ParsedFile::droppedTokens), by file: a field that code
  // in its class's files names is used there, by its spelling (`when (config::steam) void Window::notify() { this.taskBar...
  // }`), as the locals' rule takes a dropped branch's names.
  std::unordered_map<const ParsedFile*, std::unordered_set<uint32_t>> spelledElsewhere;
  for (const std::unique_ptr<ParsedFile>& f : files)
    if (f && !f->isImported && f->tokens)
      for (const auto& [from, to] : f->droppedTokens)
        for (uint32_t k = from; k < to && k < f->tokens->size(); ++k)
          if ((*f->tokens)[k].getKind() == TokenKind::Identifier)
            spelledElsewhere[f.get()].insert((*f->tokens)[k].id);
  auto spelledInFilesOf = [&](const ClassDecl* c, uint32_t symbol)
  {
    auto in = [&](const ParsedFile* f) { auto it = spelledElsewhere.find(f); return it != spelledElsewhere.end() && it->second.count(symbol); };
    if (in(c->file))
      return true;
    if (c->ownScope)
      for (const FunctionDecl* m : c->ownScope->outOfLineMembers)
        if (m->file != c->file && in(m->file))
          return true;
    return false;
  };
  // What this reads and reports is its own unit's (a compile server's reads outside any unit build an edit from scratch).
  RecordInto into(&impl.fieldCheckUnit);
  TypeTable& types = impl.types;
  // Whether making or ending an object of type t does nothing a program sees (Walker::checkUnusedNames' rule for locals):
  // no class with a constructor or a destructor of its own (nor a base or member with one), no reference to a class.
  std::function<bool(const Ty*, int)> plain = [&](const Ty* t, int depth) -> bool
  {
    if (!t || depth > 16)
      return false;
    if (t->isReference())
      return types.unqualified(types.stripRef(t))->kind != TyKind::Class;
    t = types.unqualified(t);
    while (t->kind == TyKind::Array && t->inner)
      t = types.unqualified(t->inner);
    if (t->kind != TyKind::Class)
      return true;
    ClassDecl* def = impl.classDefinition(t);
    if (!def || def->isTypedUnion || impl.triviallyDestructible(t) != std::optional<bool>(true) || impl.polymorphicClass(t) != std::optional<bool>(false))
      return false; // (a polymorphic class's construction sets its vtable)
    for (Decl* m : membersRead(def))
      if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor) && !defaultedWhereDeclared(static_cast<FunctionDecl*>(m)))
        return false;
      else if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)) && !plain(impl.declaredTypeOf(m, nullptr, 0), depth + 1))
        return false;
    std::vector<const Ty*> bases;
    impl.directBases(t, def, bases);
    for (const Ty* b : bases)
      if (!plain(b, depth + 1))
        return false;
    return true;
  };
  // The private fields of c that nothing names, to be reported unless their types' objects do something of their own.
  using Unnamed = std::vector<std::pair<ClassDecl*, VariableDecl*>>;
  auto unnamedOf = [&](ClassDecl* c, Unnamed& out)
  {
    if (!c->isDefinition || c->isClosure || c->isTypedUnion || c->keyword == Kw::union_ || c->name.empty() || !c->file || c->file->isImported)
      return;
    for (Decl* m : c->members)
    {
      if (m && (m->kind == NodeKind::FriendDecl || (m->flags & DF_Friend)))
        return; // (a friend may name them, from anywhere)
      // A defaulted comparison compares every member (`bool operator==(const C&) const = default;`, a defaulted friend
      // comparison too, which the parser makes that member).
      if (m && m->kind == NodeKind::FunctionDecl && (m->flags & DF_Default) && !static_cast<FunctionDecl*>(m)->name.empty())
        if (const NamePart& n = static_cast<FunctionDecl*>(m)->name.last(); n.special == 2)
          if (P op = P(n.opToken); op == P::EqEq || op == P::NotEq || op == P::Less || op == P::LessEq || op == P::Greater || op == P::GreaterEq ||
                                   op == P::Spaceship)
            return;
    }
    for (Decl* m : c->members)
    {
      // (one under a label with an audience, `private(package):`, is that audience's code's too, in any of its files, as
      // a friend's: design.md 15)
      if (!m || m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef | DF_Extern)) || (m->attributes & ATTR_MaybeUnused) ||
          !(m->access == Access::Private || (m->access == Access::Default && c->keyword == Kw::class_)) || m->labelAudience)
        continue;
      auto* v = static_cast<VariableDecl*>(m);
      if (v->name.parts.size() != 1 || v->name.parts[0].symbol == UINT32_MAX || v->when)
        continue;
      if (!isNamed(c, v->name.parts[0].symbol) && !spelledInFilesOf(c, v->name.parts[0].symbol))
        out.push_back({c, v});
    }
  };
  auto visit = [&](auto& self, Span<Decl*> decls, Unnamed& out) -> void
  {
    for (Decl* d : decls)
      if (d && d->kind == NodeKind::NamespaceDecl)
        self(self, static_cast<NamespaceDecl*>(d)->decls, out);
      else if (d && d->kind == NodeKind::ClassDecl)
      {
        self(self, static_cast<ClassDecl*>(d)->members, out);
        unnamedOf(static_cast<ClassDecl*>(d), out);
      }
  };
  std::vector<Unnamed> unnamed(files.size());
  parallelFor(files.size(), threads, [&](size_t i)
  {
    if (files[i] && !files[i]->isImported)
      visit(visit, files[i]->decls, unnamed[i]);
  });
  for (const Unnamed& ofFile : unnamed)
    for (const auto& [c, v] : ofFile)
    {
      const Ty* t = impl.declaredTypeOf(v, nullptr, 0);
      if (!t || !t->isKnown() || types.isDependent(t) || Impl::mentionsUnknown(t) || impl.containsAuto(t) || !plain(t, 0))
        continue;
      ++impl.fieldErrorsReported;
      impl.reportCheckerError(v->file ? v->file : c->file, v->token,
                              "the private field " + std::string(impl.symbols.name(v->name.parts[0].symbol)) + " of " +
                                  std::string(impl.symbols.name(c->name.last().symbol)) +
                                  " is never used: remove it, or keep it with [[maybe_unused]]",
                              true);
    }
}

void GlobalScope::resolveDone()
{
  impl->afterResolve = true;
  std::lock_guard lock(membersOutsideMutex);
  if (membersOutsideSink == &impl->membersReadOutside)
    membersOutsideSink = nullptr; // (codegen's reads: a layout edit runs it in full)
}

void GlobalScope::beginRewalk(bool further)
{
  {
    std::lock_guard lock(membersOutsideMutex);
    membersOutsideSink = &impl->membersReadOutside;
    enumsLaidOutSink = &impl->enumsReadByLayouts; // (another GlobalScope's, a build from scratch beside it, may have taken it)
  }
  {
    // (what the last build's constants took: a type it named may be gone, and another at its address)
    std::lock_guard lock(impl->frontLayoutsMutex);
    impl->frontLayouts.clear();
    impl->frontOffsets.clear();
  }
  {
    std::lock_guard made(impl->rewalkMadeMutex);
    impl->rewalkRecords.clear();
    impl->rewalkClasses.clear();
    impl->rewalkAskedLate.clear();
  }
  {
    std::lock_guard lock(impl->lambdasWalkedMutex);
    impl->lambdasWalked.clear();
  }
  impl->rewalkCopiesStale = false;
  if (!further)
  {
    impl->countedNoted = false;
    impl->countedBefore.clear();
    impl->noteCounted();
  }
  impl->rewalking = true;
  impl->forgetDeclaredAnswers(); // (what an edit's walks may change, computed before them)
}

void GlobalScope::releaseAnswers()
{
  impl->releaseKeptAnswers();
  std::lock_guard lock(impl->recordsByFileMutex);
  impl->listRecords(); // (those that the build made, so that the next edit need not)
}

void GlobalScope::forgetConstantsCopies()
{
  {
    std::unique_lock lock(impl->constantsBodiesMutex);
    impl->constantsBodies.clear();
  }
  std::unique_lock lock(impl->constLambdasMutex);
  for (auto& [type, lambda] : impl->constLambdas)
    lambda.nodes = nullptr;
}

bool GlobalScope::endRewalk(std::string& why, std::vector<const Decl*>& instancesOf, std::vector<const Ty*>& droppedClasses, DecidedAnew& anew)
{
  const bool checked = !impl->rewalkCopiesStale && impl->checkLateAsked(why, instancesOf, droppedClasses);
  {
    std::lock_guard lock(membersOutsideMutex);
    if (membersOutsideSink == &impl->membersReadOutside)
      membersOutsideSink = nullptr;
  }
  impl->rewalking = false;
  if (impl->rewalkCopiesStale)
    return why = "a for constexpr's copies of its body are of another number of elements (members(T) or enumerators(E) changed)", false;
  if (!checked || !impl->takeLateAsked(why))
    return false;
  impl->toldStand(anew);
  return true;
}

namespace
{
  void localTypesOfCopy(TypeTable& types, const FunctionDecl* body, Node* lambda, std::vector<const Ty*>& out, std::vector<const Decl*>& gone);
}

// The instances that codegen typed for itself, unchecked (GlobalScope::instanceBody: `end()` of a class template's instance that only a
// range-based for has named, a virtual function that its class's table alone names), and that a walk done again asked for: each checked now,
// as that walk's request of a new one would have it, in a new copy, and so are those that its check asks for. The code that codegen has of
// the old copy is the new one's: it stays, but where the copy declares lambdas, classes or statics, which are its own; there the
// template's instances are emitted again (instancesOf) and the old copy's classes go (droppedClasses). Until 2026-12-23 such an edit was a
// build from scratch, 3.3 s in a program of 4,600 files where it is 0.3 now: the first `items.end()` written beside loops over items (spec
// kpp/server_first_use_of_an_instance_that_codegen_typed_for_itself_is_incremental). And so are the members that the check of a class
// instance asks for, where codegen alone had made that one: the first use of a `std::Vector<std::Vector<Order>> all;` that until then only
// its class held (spec kpp/server_first_use_of_a_member_of_an_instance_that_only_its_class_named_is_incremental).
bool GlobalScope::Impl::checkLateAsked(std::string& why, std::vector<const Decl*>& instancesOf, std::vector<const Ty*>& droppedClasses)
{
  std::unordered_set<const InstanceRecord*> done;
  std::unordered_set<const Dependencies*> lookedThrough;
  if (!rewalkAskedLate.empty())
    noteCounted();
  for (size_t from = 0;;)
  {
    std::vector<LateAsked> asked, through;
    std::vector<std::pair<Dependencies*, LateAsked>> goneClasses; // (with what asked for each)
    {
      std::lock_guard made(rewalkMadeMutex);
      for (size_t i = from; i < rewalkAskedLate.size(); ++i)
        (rewalkAskedLate[i].task || rewalkAskedLate[i].memberOf ? asked : through).push_back(rewalkAskedLate[i]);
      from = rewalkAskedLate.size();
    }
    while (!through.empty())
    {
      const LateAsked a = through.back();
      through.pop_back();
      Dependencies& deps = a.record ? a.record->deps : a.instance->deps;
      if ((a.record && typedUnchecked(*a.record)) || !lookedThrough.insert(&deps).second)
        continue;
      std::lock_guard lock(deps.mutex);
      for (auto [kind, what] : deps.list.uses())
      {
        LateAsked b{nullptr, nullptr, a.requestFile, a.requestToken, a.rootFile, a.rootToken};
        if (kind == USE_Instance)
          b.record = static_cast<InstanceRecord*>(const_cast<void*>(what));
        else if (kind == USE_ClassInstance)
          b.instance = static_cast<Instantiation*>(const_cast<void*>(what));
        if (b.instance && b.instance->gone)
        {
          goneClasses.push_back({&deps, b});
          continue;
        }
        if (!(b.record ? b.record->late : b.instance && b.instance->late))
          continue;
        if (!b.record || !typedUnchecked(*b.record))
          through.push_back(b);
        else if (const Ty* cls = memberInstanceOf(*b.record))
        {
          b.memberOf = cls;
          b.depth = 1;
          asked.push_back(b);
        }
      }
    }
    // A class instance that an edit took out, as no walk asked for it any more, while what had asked for it stayed for code generation
    // (keptForCodegen): asked for again, and checked with the members that are checked with it.
    for (const auto& [deps, b] : goneClasses)
    {
      {
        std::lock_guard lock(deps->mutex);
        deps->forgetUse(USE_ClassInstance, b.instance);
      }
      bool producer;
      Instantiation* made;
      {
        RecordInto into(deps);
        made = claimClass(b.instance->classTy, producer);
      }
      if (!producer)
        continue;
      RecordInto into(&made->deps);
      MemberTask task;
      task.ofClass = {made->classTy, b.requestFile, b.requestToken, 1, b.rootFile, b.rootToken};
      runMemberTask(task);
      markBuilt(made->state);
    }
    if (asked.empty() && goneClasses.empty())
      return true;
    std::stable_sort(asked.begin(), asked.end(), earlierAsked);
    for (const LateAsked& a : asked)
    {
      InstanceRecord& r = *a.record;
      if (!done.insert(&r).second)
        continue;
      const FunctionDecl* const before = r.body;
      const Ty* const deducedBefore = r.deducedReturn;
      bool declaresOwn = false;
      forEachDefinitionNode(before, [&](Node* n)
      {
        declaresOwn = declaresOwn || n->kind == NodeKind::LambdaExpr || n->kind == NodeKind::ClassDecl || n->kind == NodeKind::EnumDecl ||
                      n->kind == NodeKind::ForConstexprStmt ||
                      (n->kind == NodeKind::VariableDecl && (static_cast<VariableDecl*>(n)->flags & (DF_Static | DF_Constexpr)));
      });
      if (declaresOwn)
      {
        std::vector<const Decl*> gone;
        localTypesOfCopy(types, before, nullptr, droppedClasses, gone);
        instancesOf.push_back(r.of);
        std::lock_guard lock(takenOutMutex);
        takenOut.insert(gone.begin(), gone.end());
      }
      // (as for an instance checked again: recheckInstancesOf)
      {
        std::lock_guard lock(r.deps.mutex);
        r.deps.putBackRewrites();
        r.deps.list = {};
      }
      forgetErrorsOf({&r.deps});
      {
        std::lock_guard lock(checkerErrorsMutex);
        instanceAssertErrors.erase(before);
        instanceNameErrors.erase(before);
        instanceWarnings.erase(before);
        forgetDefaultErrors(before);
        forgetConstRuns(&r);
      }
      {
        std::lock_guard lock(instanceStatsMutex);
        std::erase_if(instanceContributions, [&](const InstanceContribution& c) { return c.owner == &r; });
      }
      r.late = r.left = false;
      if (a.task)
        r.task = std::make_unique<FunctionInstanceTask>(*a.task);
      else
        r.memberTask = std::make_unique<ClassInstanceTask>(ClassInstanceTask{a.memberOf, a.requestFile, a.requestToken, a.depth, a.rootFile, a.rootToken});
      runQueuedInstance(&r);
      if (r.body != before)
      {
        copyReplaced(before, r.body);
        // (what ran the old copy, or emitted it, has this one)
        std::unordered_map<const void*, const void*> copies{{before, r.body}};
        for (size_t i = 0; i < std::min(before->params.size(), r.body->params.size()); ++i)
          copies[before->params[i]] = r.body->params[i];
        std::lock_guard lock(checkerErrorsMutex);
        moveConstRuns(copies);
      }
      if (r.deducedReturn != deducedBefore && (!r.body->returnType || (astMentionsAuto(r.body->returnType) && !r.body->trailingReturn)))
        return why = "the new code asks for " + accessName(const_cast<Decl*>(r.of)) + ", which deduces another return type than codegen typed", false;
    }
  }
}

// The instances that codegen alone had asked for until a walk done again did (rewalkAskedLate): the resolve's from now on, as in a build
// from scratch, with those that their checks asked for: counted, checked again when what they read changes (not taken out for codegen to
// make anew), and a function's asked for where the first of those walks did, in the files' order. False where that would not be what a build from
// scratch has: an instance that codegen typed for itself, unchecked, and that no walk but a late check asked for (checkLateAsked), or one
// with an error, which would be the checker's. Until 2026-12-22 every one of them made the build one from scratch: a static_assert on a
// constant that the code before it had only named, an array of its size.
bool GlobalScope::Impl::takeLateAsked(std::string& why)
{
  std::lock_guard made(rewalkMadeMutex);
  if (rewalkAskedLate.empty())
    return true;
  std::stable_sort(rewalkAskedLate.begin(), rewalkAskedLate.end(), earlierAsked);
  std::vector<LateAsked> all; // (the ones the walks asked for, and then what each one's check asked for)
  std::unordered_set<const void*> seen, units;
  for (const LateAsked& a : rewalkAskedLate)
    if (seen.insert(a.record ? static_cast<const void*>(a.record) : a.instance).second)
      all.push_back(a);
  for (size_t n = 0; n < all.size(); ++n)
  {
    const LateAsked a = all[n];
    if (a.record ? a.record->state.load() != 2 || (!a.record->constant && !a.record->recheck) : a.instance->state.load() != 2)
      return why = "the new code asks for " + (a.record ? accessName(const_cast<Decl*>(a.record->of)) : types.toString(a.instance->classTy, &symbols)) +
                   ", which codegen typed for itself, unchecked", false;
    Dependencies& deps = a.record ? a.record->deps : a.instance->deps;
    units.insert(&deps);
    std::lock_guard lock(deps.mutex);
    for (auto [kind, what] : deps.list.uses())
      if (kind == USE_Instance || kind == USE_ClassInstance)
      {
        LateAsked b;
        if (kind == USE_Instance)
          b.record = static_cast<InstanceRecord*>(const_cast<void*>(what));
        else
          b.instance = static_cast<Instantiation*>(const_cast<void*>(what));
        b.rootFile = a.rootFile;
        b.rootToken = a.rootToken;
        if ((b.record ? b.record->late : b.instance->late) && seen.insert(what).second)
          all.push_back(b);
      }
  }
  {
    std::lock_guard lock(checkerErrorsMutex);
    for (const auto* set : {&checkerErrorSet, &checkerWarningSet})
      for (const auto& [error, reported] : *set)
        for (const void* unit : reported)
          if (unit && units.count(unit))
            return why = "the new code asks for an instance that codegen made, which has an error: " + error.message, false;
    for (const LateAsked& a : all)
      if (a.record && ((a.record->body && (instanceAssertErrors.count(a.record->body) || instanceNameErrors.count(a.record->body) || instanceWarnings.count(a.record->body))) ||
                       (a.record->lambda && instanceLambdaErrors.count(a.record->lambda))))
        return why = "the new code asks for " + accessName(const_cast<Decl*>(a.record->of)) + ", an instance that codegen made, which has an error", false;
  }
  for (const LateAsked& a : all)
    if (!a.record)
    {
      a.instance->late = false;
      rewalkClasses.push_back(a.instance);
    }
    else
    {
      InstanceRecord& r = *a.record;
      r.late = r.left = false;
      rewalkRecords.push_back(&r);
      if (!a.rootFile || !r.recheck || r.recheck->lambdaTy)
        continue;
      FunctionInstanceTask* task = r.recheck->task.get();
      const ParsedFile*& requestFile = task ? task->requestFile : r.recheck->requestFile;
      uint32_t& requestToken = task ? task->requestToken : r.recheck->requestToken;
      if (a.requestFile)
      {
        requestFile = a.requestFile;
        requestToken = a.requestToken;
      }
      (task ? task->rootFile : r.recheck->rootFile) = r.rootFile = a.rootFile;
      (task ? task->rootToken : r.recheck->rootToken) = r.rootToken = a.rootToken;
      r.noteAskedAt(requestFile, requestToken, r.rootFile, r.rootToken);
    }
  std::lock_guard lock(instanceStatsMutex);
  for (InstanceContribution& c : instanceContributions)
    if (c.late && seen.count(c.owner))
      c.late = false;
  return true;
}

namespace
{
  // The walk unit's declaration, from its key in Impl::declDependencies (its address and the
  // unit's kind in the low bits a declaration's alignment leaves free).
  const Decl* walkUnitDecl(uintptr_t key) { return reinterpret_cast<const Decl*>(key & ~uintptr_t(7)); }

  // What the walks decided of an `if constexpr` (IfStmt::constexprKnown, constexprSeen), and of those in the copies of a
  // `for constexpr`'s body for its elements: undecided, as a build from scratch parses them.
  void forgetConstexprDecision(Node* n)
  {
    if (n->kind == NodeKind::IfStmt)
    {
      static_cast<IfStmt*>(n)->constexprKnown = -1;
      static_cast<IfStmt*>(n)->constexprSeen = 0;
    }
    else if (n->kind == NodeKind::ForConstexprStmt)
      for (Stmt* copy : static_cast<ForConstexprStmt*>(n)->elementBodies)
        forEachNode(copy, forgetConstexprDecision);
  }
}

// Forgets the types that a walk cached on what a function declares in its definition, or a lambda outside any function in
// itself (LambdaExpr::ownFunction: in the initializer of a global, a static member or a data member, in a default argument):
// their locals, their lambdas' parameters and captures. Until 2026-12-22 only what a function's body declares was forgotten:
// `i32 size = [] { auto x = value(); return i32(sizeof(x)); }();` kept the size of what value() gave before an edit, and so did
// a lambda in a constructor's member initializers, without a word (kpp/server_lambdas_of_initializers_follow_what_they_read).
// Those of the hidden variables of a tuple-like structured binding too, which its names hold and the tree does not
// (Walker::tupleBindings). Until 2026-12-24 these stayed: after `make` was edited to return a Pair<i8, f64>, `auto [a, b] = make();`
// had the i32& that b was before, an error that a build from scratch does not give, and `const auto [a, b]` the f64 converted to an
// i32, silently.
// Nor until 2026-12-24 the member functions of its local classes and enumerations: in a function template, `i32 at(decltype(level) x)` of
// one took what `level` was before an edit elsewhere, and its walk said that an argument of the new type does not convert to the old one
// (kpp/server_member_function_of_a_template_s_local_class_takes_the_new_type). A `decltype` is typed anew too: a member may be asked for by
// the body of one before it, which the walk comes to first.
static void forgetLocalTypes(Node* n)
{
  auto forget = [](Node* m)
  {
    const Decl* parent = m->kind == NodeKind::FunctionDecl ? static_cast<Decl*>(m)->parent : nullptr;
    if (m->kind == NodeKind::VariableDecl || m->kind == NodeKind::ParamDecl ||
        (parent && (parent->kind == NodeKind::EnumDecl || (parent->kind == NodeKind::ClassDecl && !static_cast<const ClassDecl*>(parent)->isClosure))))
      static_cast<Decl*>(m)->cachedType.store(nullptr, std::memory_order_release);
    if (m->kind == NodeKind::DecltypeType)
      if (Expr* e = static_cast<DecltypeType*>(m)->expr)
        e->ty = nullptr;
    if (m->kind == NodeKind::VariableDecl)
      for (Expr* b : static_cast<VariableDecl*>(m)->structuredBindings)
        if (Decl* own = b->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(b)->resolved : nullptr;
            own && own->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(own)->tupleBinding)
          own->cachedType.store(nullptr, std::memory_order_release);
  };
  if (n->kind == NodeKind::FunctionDecl)
    forEachDefinitionNode(static_cast<FunctionDecl*>(n), forget);
  else if (n->kind == NodeKind::LambdaExpr && static_cast<LambdaExpr*>(n)->ownFunction)
    forEachNode(n, forget);
}

void GlobalScope::forgetWalks(const ParsedFile& file)
{
  impl->forgetDeclaredAnswers(); // (one may hold what a walk forgotten here gave)
  std::unordered_set<const void*> units;
  std::vector<const Decl*> walkedDecls;
  for (Impl::DeclDependencyShard& shard : impl->declDependencies)
  {
    std::lock_guard lock(shard.mutex);
    auto keys = shard.byFile.find(&file); // (the file's walks, DeclDependencyShard::byFile)
    if (keys == shard.byFile.end())
      continue;
    for (uintptr_t key : keys->second)
      if (auto it = shard.map.find(key); it != shard.map.end() && walkUnitDecl(key)->file == &file)
      {
        std::unique_ptr<Dependencies>& deps = it->second;
        std::lock_guard l(deps->mutex);
        deps->putBackRewrites(); // (the file's walks find it as written: Walker::noteRewrite)
        deps->list = {};
        units.insert(deps.get());
        walkedDecls.push_back(walkUnitDecl(key));
      }
  }
  // (and the errors they reported: the walk reports what it still finds)
  impl->forgetErrorsOf(units);
  // So do a function's errors and warnings in the walks of its `for constexpr` elements, which it holds as an instance's copy
  // holds its own (Walker::reportInInstance, reportWarning), shown where no walk reported the same text without its element.
  // Until 2026-12-13 they stayed: `'outer' is not declared (in v = 2)`, hidden behind the body's own walk's error once the
  // local was taken out, failed the server's build after it was put back, where a build from scratch builds
  // (kpp/server_error_in_a_for_constexpr_element_goes_when_its_cause_does).
  impl->forgetElementErrors(walkedDecls);
  // The types the old walk cached on its functions' locals (a deduced auto, a class template's
  // arguments from its initializer): kept, the walk again took them for the answer instead of
  // deducing them from what they read now (a return type edited: `Boxed b(unitDepth())` kept
  // Boxed<int>, its initializer Boxed<long long>).
  // So are the branches it took of each `if constexpr`, which codegen and the flow checks read: a condition the walk no longer
  // evaluates kept the old walk's. (Until 2026-12-15 a constant that a function's `if constexpr` read, taken out, left the
  // function the branch it took, where a build from scratch has codegen evaluate the condition, which says it is no
  // constant: kpp/server_if_constexpr_reading_a_name_taken_out_is_decided_again; found by the edit fuzzer, seed 159.)
  forEachNode(file.decls, [](Node* n)
  {
    forgetConstexprDecision(n);
    forgetLocalTypes(n);
  });
}

bool GlobalScope::walksAlone(const FunctionDecl* f)
{
  // (not one whose walk types its signature, a deduced `auto` return: what its callers read of it is its file's to give)
  if (Impl::Walker::signatureFromWalk(const_cast<FunctionDecl*>(f)))
    return false;
  Impl::WalkContextShard& shard = impl->walkContextShard(f);
  std::lock_guard lock(shard.mutex);
  return shard.map.count(f) != 0;
}

void GlobalScope::forgetWalk(const FunctionDecl* f)
{
  impl->forgetDeclaredAnswers(); // (one may hold what the walk forgotten here gave)
  std::unordered_set<const void*> units;
  {
    uintptr_t key = reinterpret_cast<uintptr_t>(f) + Impl::UNIT_Walk;
    Impl::DeclDependencyShard& shard = impl->declDependencies[(key >> 6) % std::size(impl->declDependencies)];
    std::lock_guard lock(shard.mutex);
    if (auto it = shard.map.find(key); it != shard.map.end())
    {
      std::unique_ptr<Dependencies>& deps = it->second;
      std::lock_guard l(deps->mutex);
      deps->putBackRewrites(); // (its walk finds it as written: Walker::noteRewrite)
      deps->list = {};
      units.insert(deps.get());
    }
  }
  impl->forgetErrorsOf(units);
  impl->forgetElementErrors({f});
  // (what the old walk decided of its `if constexpr`s and cached on its locals, as forgetWalks forgets a file's)
  forEachNode(const_cast<FunctionDecl*>(f), [](Node* n)
  {
    forgetConstexprDecision(n);
    forgetLocalTypes(n);
  });
}

// (Until 2026-12-29 nobody gave them before the function's own walk: a constant in a file or on a line before it, `using Held =
// Array<i32, measured()>;`, whose evaluation measures such a class was "a constant the compiler could not evaluate" after an edit elsewhere in
// the function's file, for a right program: spec kpp/server_local_class_of_a_function_a_constant_runs_keeps_its_variables_types.)
void GlobalScope::giveTypesAgain(const std::vector<FunctionDecl*>& changed, const std::vector<const void*>& readers)
{
  std::lock_guard lock(impl->typesGivenMutex);
  std::erase_if(impl->typesGiven, [](const auto& given) { return !given.first->key; }); // (taken out)
  if (impl->typesGiven.empty())
    return;
  std::unordered_set<const void*> stale(readers.begin(), readers.end());
  stale.insert(changed.begin(), changed.end());
  for (const auto& [by, given] : impl->typesGiven)
    if (!stale.count(by) && !stale.count(by->of))
      for (const auto& [v, type] : given)
        if (!v->cachedType.load(std::memory_order_acquire))
          v->cachedType.store(type, std::memory_order_release);
}

std::vector<const void*> GlobalScope::instancesWalkUses(const FunctionDecl* f)
{
  std::vector<const void*> out;
  uintptr_t key = reinterpret_cast<uintptr_t>(f) + Impl::UNIT_Walk;
  Impl::DeclDependencyShard& shard = impl->declDependencies[(key >> 6) % std::size(impl->declDependencies)];
  std::lock_guard lock(shard.mutex);
  if (auto it = shard.map.find(key); it != shard.map.end())
  {
    std::lock_guard l(it->second->mutex);
    for (auto [kind, what] : it->second->list.uses())
      if (kind == USE_Instance || kind == USE_ClassInstance)
        out.push_back(what);
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

void GlobalScope::resolveFunction(FunctionDecl* f, ResolveStats& stats)
{
  Impl::WalkContext context;
  {
    Impl::WalkContextShard& shard = impl->walkContextShard(f);
    std::lock_guard lock(shard.mutex);
    context = shard.map.at(f);
  }
  const ParsedFile* file = f->file;
  Impl::Walker walker(*impl, stats, std::move(context.locals), *file->tokens, file->text);
  walker.file = file;
  walker.scope = context.scope;
  walker.thisType = context.thisType;
  walker.walkDecl(f);
}

std::vector<const void*> GlobalScope::instancesWalksUse(const ParsedFile& file)
{
  std::vector<const void*> out;
  for (Impl::DeclDependencyShard& shard : impl->declDependencies)
  {
    std::lock_guard lock(shard.mutex);
    auto keys = shard.byFile.find(&file); // (the file's walks, DeclDependencyShard::byFile)
    if (keys == shard.byFile.end())
      continue;
    for (uintptr_t key : keys->second)
      if (auto it = shard.map.find(key); it != shard.map.end() && walkUnitDecl(key)->file == &file)
      {
        std::unique_ptr<Dependencies>& deps = it->second;
        std::lock_guard l(deps->mutex);
        for (auto [kind, what] : deps->list.uses())
          if (kind == USE_Instance || kind == USE_ClassInstance)
            out.push_back(what);
      }
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

uint32_t GlobalScope::functionSymbolOf(const FunctionDecl* f) { return impl->functionSymbol(f->name); }

const VariableDecl* GlobalScope::memberDefinedBy(const VariableDecl* definition)
{
  if (definition->name.parts.size() > 1)
    for (const auto& [member, defined] : impl->variableDefinitions)
      if (defined == definition && member->parent && (member->parent->kind == NodeKind::ClassDecl || member->parent->kind == NodeKind::EnumDecl))
        return static_cast<const VariableDecl*>(member);
  return nullptr;
}

GlobalScope::ChangedName GlobalScope::changedNameOf(const VariableDecl* v)
{
  if (const VariableDecl* member = memberDefinedBy(v))
    v = member;
  ChangedName out{v->name.empty() ? UINT32_MAX : v->name.last().symbol, nullptr};
  if (v->parent && v->parent->kind == NodeKind::ClassDecl)
    out.classScope = v->parent->ownScope ? static_cast<const void*>(v->parent->ownScope) : ChangedName::anyClass;
  out.memberOnly = out.classScope != nullptr;
  return out;
}

GlobalScope::ChangedName GlobalScope::changedMemberOf(const Decl* c, uint32_t symbol)
{
  return ChangedName{symbol, c->ownScope ? static_cast<const void*>(c->ownScope) : ChangedName::anyClass, true};
}

GlobalScope::ChangedName GlobalScope::changedMethodsOf(const Decl* c) { return changedMemberOf(c, METHOD_LIST_SYMBOL); }

GlobalScope::ChangedName GlobalScope::changedNameOf(const UsingAliasDecl* a)
{
  ChangedName out{a->name, nullptr};
  if (a->parent && a->parent->kind == NodeKind::ClassDecl)
    out.classScope = a->parent->ownScope ? static_cast<const void*>(a->parent->ownScope) : ChangedName::anyClass;
  out.memberOnly = out.classScope != nullptr;
  return out;
}

GlobalScope::ChangedName GlobalScope::changedNameOf(const ClassDecl* c)
{
  const uint32_t symbol = c->name.empty() ? UINT32_MAX : c->name.last().symbol;
  return c->parent && c->parent->kind == NodeKind::ClassDecl ? changedMemberOf(c->parent, symbol) : ChangedName{symbol, nullptr};
}

GlobalScope::ChangedName GlobalScope::changedNameOf(const EnumDecl* e)
{
  const uint32_t symbol = e->name.empty() ? UINT32_MAX : e->name.last().symbol;
  return e->parent && e->parent->kind == NodeKind::ClassDecl ? changedMemberOf(e->parent, symbol) : ChangedName{symbol, nullptr};
}

GlobalScope::ChangedName GlobalScope::changedNameOf(const FunctionDecl* f)
{
  ChangedName out{impl->functionSymbol(f->name), nullptr};
  if (f->parent && f->parent->kind == NodeKind::ClassDecl)
    out.classScope = f->parent->ownScope ? static_cast<const void*>(f->parent->ownScope) : ChangedName::anyClass;
  else if (auto it = impl->outOfLineScope.find(f); it != impl->outOfLineScope.end() && it->second->kind == ScopeKind::Class)
    out.classScope = it->second;
  else if (f->name.parts.size() > 1)
    out.classScope = ChangedName::anyClass; // `X::f` whose class is not known here, or a kpp enum's method: every class's f
  out.memberOnly = out.classScope && !(f->flags & DF_Friend); // (a friend defined in its class is found by ADL, recorded by name)
  return out;
}

namespace
{
  // Who read one of the changed names: a lookup of the symbol recorded by name alone (a namespace's
  // scope, a using-declaration's), or in a changed member's class or a class derived from it (the
  // lookups there reach the base), or in any class for a member whose class is not known.
  struct NameReaders
  {
    bool reads(const PackedReads& l) const
    {
      if (!any())
        return false; // (no name changed: a body edit's; a list of millions is not walked for nothing)
      for (RecordedName n : l.names())
        if (readsName(n))
          return true;
      return false;
    }
    bool readsName(RecordedName n) const
    {
      uint32_t symbol = recordedSymbol(n);
      return ((mask >> maskBit(symbol)) & 1) && (!isMemberName(n) ? symbols.count(symbol) != 0 : members.count(n) || anyClass.count(symbol));
    }
    bool any() const { return !symbols.empty() || !members.empty() || !anyClass.empty(); }
    // The bits that a unit's list has which holds one (Dependencies::mayHold).
    uint32_t bits() const
    {
      uint32_t out = 0;
      for (uint32_t s : symbols)
        out |= Dependencies::bitOf(RecordedName(s));
      for (RecordedName n : members)
        out |= Dependencies::bitOf(n);
      for (uint32_t s : anyClass)
        out |= Dependencies::bitOf(RecordedName(s));
      return out;
    }
    // The sets filled: the mask of their symbols, which every name a set holds has.
    void masked()
    {
      mask = 0;
      for (uint32_t s : symbols)
        mask |= uint64_t(1) << maskBit(s);
      for (RecordedName n : members)
        mask |= uint64_t(1) << maskBit(recordedSymbol(n));
      for (uint32_t s : anyClass)
        mask |= uint64_t(1) << maskBit(s);
    }
    static unsigned maskBit(uint32_t symbol) { return (symbol * 0x9E3779B1u) >> 26; }

    std::unordered_set<uint32_t> symbols;
    std::unordered_set<RecordedName> members;
    std::unordered_set<uint32_t> anyClass;
    // A bit per symbol of the names (maskBit): a name whose bit is not set is in none of the sets, which the scans of every
    // unit's names (millions in the game) test first (kovarex, 2026-11-18: a language server's check read every walk's
    // names for an edited function's readers, 38 ms on 32 threads).
    uint64_t mask = ~uint64_t(0);
  };

  // byClassOnly: a member's name is read only through its class or a class derived from it: a lookup
  // by name alone (a namespace's) never reaches a member, whose readers look it up in a class, and a
  // class's lookup that finds a using-declaration is recorded with the class too (Scope::find). A
  // friend defined in its class is found by ADL, recorded by name: it is no memberOnly name.
  // f(i) for every i in [0, count) on the machine's threads. A compile server's edit scans every
  // unit's recorded dependencies (millions of names and uses; 0.8 s on one thread for the game): each
  // scan keeps what it finds per shard, joined in shard order after, as one thread finds it.
  template<typename F>
  void forEachParallel(size_t count, F&& f)
  {
    parallelFor(count, std::max(1u, std::thread::hardware_concurrency()), f);
  }

  NameReaders nameReaders(const std::vector<GlobalScope::ChangedName>& changed, const std::vector<const Scope*>& relationScopes, bool byClassOnly = false)
  {
    NameReaders out;
    std::vector<std::pair<const Scope*, const Scope*>> derived; // each base a class scope names, and the scope
    bool derivedKnown = false;
    size_t asked = 0; // (a small edit asks of a few classes, the pairs gone through for each: sorted once it is many)
    auto forEachDerived = [&](const Scope* base, auto&& f)
    {
      if (++asked == 64)
        std::sort(derived.begin(), derived.end());
      auto it = asked < 64 ? derived.begin() : std::lower_bound(derived.begin(), derived.end(), std::pair<const Scope*, const Scope*>{base, nullptr});
      for (; it != derived.end() && (asked < 64 || it->first == base); ++it)
        if (it->first == base)
          f(it->second);
    };
    for (const GlobalScope::ChangedName& c : changed)
    {
      if (!byClassOnly || !c.memberOnly)
        out.symbols.insert(c.symbol);
      if (c.classScope == GlobalScope::ChangedName::anyClass)
        out.anyClass.insert(c.symbol);
      else if (c.classScope)
      {
        if (!derivedKnown)
        {
          for (const Scope* s : relationScopes)
            if (s->baseState.load(std::memory_order_acquire) == 2)
              for (const Scope* b : s->baseScopes)
                derived.push_back({b, s});
          derivedKnown = true;
        }
        std::vector<const Scope*> pending{static_cast<const Scope*>(c.classScope)};
        std::unordered_set<const Scope*> seen;
        while (!pending.empty())
        {
          const Scope* s = pending.back();
          pending.pop_back();
          if (!seen.insert(s).second)
            continue;
          out.members.insert(memberName(s->id, c.symbol));
          forEachDerived(s, [&](const Scope* d) { pending.push_back(d); });
        }
      }
    }
    out.masked();
    return out;
  }
}

std::vector<FunctionDecl*> GlobalScope::outOfLineDefinitions(const Decl* type)
{
  return type && type->ownScope ? type->ownScope->outOfLineMembers : std::vector<FunctionDecl*>{};
}

// Moves the records that the shards noted into recordsByFile (whose mutex the caller holds).
void GlobalScope::Impl::listRecords()
{
  for (InstanceShard& shard : instanceShards)
  {
    std::vector<std::pair<InstanceRecord*, const ParsedFile*>> made;
    {
      std::lock_guard lock(shard.mutex);
      made.swap(shard.toList);
    }
    for (auto [record, file] : made)
    {
      if (!record->key) // (taken out since)
        continue;
      RecordsOfFile& list = recordsByFile[file];
      list.records.push_back(record);
      list.mayRepeat = list.mayRepeat || file != record->of->file;
    }
  }
}

// The records that `wanted` says yes to, each once: all of them are of a declaration, or hold a copy of a body, that is written in one of files.
auto GlobalScope::Impl::recordsWhere(std::vector<const ParsedFile*> files, const std::function<bool(const InstanceRecord*)>& wanted) -> std::vector<InstanceRecord*>
{
  // (on every thread where there are many: a library's file may have 50,000 instances)
  auto found = [](size_t parts, auto&& part)
  {
    std::vector<std::vector<InstanceRecord*>> of(parts);
    forEachParallel(parts, [&](size_t i) { part(i, of[i]); });
    std::vector<InstanceRecord*> out;
    for (const std::vector<InstanceRecord*>& some : of)
      out.insert(out.end(), some.begin(), some.end());
    return out;
  };
  auto ofAll = [&]
  {
    return found(std::size(instanceShards), [&](size_t i, std::vector<InstanceRecord*>& out)
    {
      std::lock_guard lock(instanceShards[i].mutex);
      for (auto& [key, record] : instanceShards[i].map)
        if (wanted(record.get()))
          out.push_back(record.get());
    });
  };
  if (recordsUnlisted.load(std::memory_order_relaxed))
    return ofAll();
  std::sort(files.begin(), files.end());
  files.erase(std::unique(files.begin(), files.end()), files.end());
  std::vector<InstanceRecord*> listed;
  {
    std::lock_guard lock(recordsByFileMutex);
    listRecords();
    auto eachOnce = [](std::vector<InstanceRecord*>& records)
    {
      std::sort(records.begin(), records.end());
      records.erase(std::unique(records.begin(), records.end()), records.end());
    };
    for (const ParsedFile* file : files)
      if (auto it = recordsByFile.find(file); it != recordsByFile.end())
      {
        if (std::exchange(it->second.mayRepeat, false))
          eachOnce(it->second.records);
        listed.insert(listed.end(), it->second.records.begin(), it->second.records.end());
      }
    if (files.size() > 1) // (its declaration in one of them, the body copied in another)
      eachOnce(listed);
  }
  constexpr size_t part = 2048;
  std::vector<InstanceRecord*> out = found((listed.size() + part - 1) / part, [&](size_t i, std::vector<InstanceRecord*>& some)
  {
    for (size_t k = i * part, end = std::min(listed.size(), (i + 1) * part); k < end; ++k)
      if (listed[k]->key && wanted(listed[k])) // (no key: taken out)
        some.push_back(listed[k]);
  });
  // (with KPP_CHECK_BARRIER, the specification's runs, all are looked at too, and compared)
  static const bool check = std::getenv("KPP_CHECK_BARRIER") != nullptr;
  if (check)
  {
    std::vector<InstanceRecord*> all = ofAll(), sorted = out;
    std::sort(all.begin(), all.end());
    std::sort(sorted.begin(), sorted.end());
    if (all != sorted)
    {
      std::fprintf(stderr, "error: KPP_CHECK_BARRIER: %zu instances are listed by their files where %zu are of what an edit changed (kpp's error)\n", sorted.size(), all.size());
      return all;
    }
  }
  return out;
}

// The instances of these declarations: a record's template, or the declaration that its body was copied from.
auto GlobalScope::Impl::recordsOf(const std::unordered_set<const Decl*>& declarations) -> std::vector<InstanceRecord*>
{
  if (declarations.empty())
    return {};
  std::vector<const ParsedFile*> files;
  for (const Decl* d : declarations)
    files.push_back(d->file);
  return recordsWhere(std::move(files), [&](const InstanceRecord* r)
  {
    return declarations.count(r->of) || (r->recheck && declarations.count(r->recheck->source));
  });
}

void GlobalScope::forEachInstanceCopy(const ParsedFile& file, const std::function<void(Node* copy, const Decl* source)>& visit)
{
  auto writtenHere = [&](const Impl::InstanceRecord* r) { return r->of && r->of->file == &file; };
  const auto records = impl->recordsWhere({&file}, [&](const Impl::InstanceRecord* r)
  {
    return (r->body && r->body->file == &file) || ((r->init || r->lambda) && writtenHere(r));
  });
  for (const Impl::InstanceRecord* r : records)
  {
    const Decl* source = r->recheck ? r->recheck->source : r->of;
    if (r->body && r->body->file == &file)
      visit(r->body, source);
    if (r->init && writtenHere(r))
      visit(r->init, source);
    if (r->lambda && writtenHere(r))
      visit(r->lambda, source);
  }
}

void GlobalScope::forEachInstanceCopy(const std::function<void(Node* copy, const Decl* source, const ParsedFile& file)>& visit)
{
  for (Impl::InstanceShard& shard : impl->instanceShards)
  {
    std::lock_guard lock(shard.mutex);
    for (auto& [key, record] : shard.map)
    {
      const Decl* source = record->recheck ? record->recheck->source : record->of;
      if (record->body && record->body->file)
        visit(record->body, source, *record->body->file);
      if (record->init && record->of && record->of->file)
        visit(record->init, source, *record->of->file);
      if (record->lambda && record->of && record->of->file)
        visit(record->lambda, source, *record->of->file);
    }
  }
}

void GlobalScope::forEachFunctionInstance(const std::function<void(const FunctionInstance& instance)>& visit)
{
  for (Impl::InstanceShard& shard : impl->instanceShards)
  {
    std::lock_guard lock(shard.mutex);
    for (auto& [key, record] : shard.map)
    {
      if (!record->body && !record->lambda)
        continue;
      // (the key: the declaration, the type of `this`, then each parameter with its argument: claimInstance)
      FunctionInstance instance;
      instance.body = record->body;
      instance.lambda = record->lambda;
      instance.source = record->recheck && record->recheck->source ? record->recheck->source : record->of;
      if (key.size() >= 16)
        memcpy(&instance.thisType, key.data() + 8, 8);
      for (size_t at = 16; at + 16 <= key.size(); at += 16)
      {
        std::pair<Decl*, const Ty*> pair;
        memcpy(&pair.first, key.data() + at, 8);
        memcpy(&pair.second, key.data() + at + 8, 8);
        instance.args.pairs.push_back(pair);
      }
      visit(instance);
    }
  }
}

void GlobalScope::forEachListedName(const ParsedFile& file, const std::function<void(const QualifiedName& name, uint32_t token, const std::vector<Decl*>& named)>& visit) const
{
  for (const ParsedFile::AudienceList& list : file.audienceLists)
    if (const Audience* a = list.audience)
    {
      // (lists of the same names in one namespace are one audience, each in its own order)
      const std::vector<ParsedFile::AudienceList::Name>& looked = a->listIn->audienceLists[a->list - 1].names;
      for (const ParsedFile::AudienceList::Name& n : list.names)
        if (auto it = std::find_if(looked.begin(), looked.end(), [&](const auto& l) { return l.text == n.text; }); it != looked.end())
          visit(n.name, n.token, a->named[it - looked.begin()]);
    }
}

uint32_t GlobalScope::Impl::tokenNow(const ParsedFile* file, uint32_t offset, uint32_t editsThen)
{
  offset = file && file->tokens ? file->offsetNow(offset, editsThen) : UINT32_MAX;
  if (offset == UINT32_MAX)
    return lostStatsPlace;
  const std::vector<Token>& tokens = *file->tokens;
  auto it = std::lower_bound(tokens.begin(), tokens.end(), offset, [](const Token& t, uint32_t at) { return t.offset < at; });
  return it != tokens.end() && it->offset == offset ? uint32_t(it - tokens.begin()) : lostStatsPlace;
}

void GlobalScope::Impl::InstanceRecord::noteAskedAt(const ParsedFile* requestFile, uint32_t requestToken, const ParsedFile* rootFile, uint32_t rootToken)
{
  auto note = [](const ParsedFile* file, uint32_t token, uint32_t& offset, uint32_t& edits)
  {
    offset = file && file->tokens && token < file->tokens->size() ? (*file->tokens)[token].offset : UINT32_MAX;
    edits = file ? uint32_t(file->edits.size()) : 0;
  };
  note(requestFile, requestToken, this->recheck->requestOffset, this->recheck->requestEdits);
  note(rootFile, rootToken, this->recheck->rootOffset, this->recheck->rootEdits);
}

void GlobalScope::forEachInstanceRoot(const std::function<void(Node* copy, const ParsedFile& file, const ParsedFile* rootFile, uint32_t rootToken)>& visit)
{
  for (Impl::InstanceShard& shard : impl->instanceShards)
  {
    std::lock_guard lock(shard.mutex);
    for (auto& [key, record] : shard.map)
      if (record->body && record->body->file)
      {
        const Impl::InstanceRecord::Recheck* r = record->recheck.get();
        const bool moved = r && record->rootFile && r->rootEdits != record->rootFile->edits.size();
        visit(record->body, *record->body->file, record->rootFile, moved ? Impl::tokenNow(record->rootFile, r->rootOffset, r->rootEdits) : record->rootToken);
      }
  }
}

void GlobalScope::forEachInstanceStatsPlace(const ParsedFile* file, const std::function<void(uint32_t& token)>& visit)
{
  std::lock_guard lock(impl->instanceStatsMutex);
  for (Impl::InstanceContribution& c : impl->instanceContributions)
  {
    if (!c.places)
      continue;
    for (auto& [symbol, where] : c.stats->unresolvedFirst)
      if (where.file == file)
        visit(where.token);
    for (auto& [symbol, where] : c.stats->missingMembersFirst)
      if (where.file == file)
        visit(where.token);
    for (auto& [key, site] : c.stats->why)
      if (site.file == file)
        visit(site.token);
  }
}

bool GlobalScope::instanceStatsPlaceLost(const ResolveStats& total)
{
  auto lost = [](const ResolveStats& s)
  {
    for (auto& [symbol, where] : s.unresolvedFirst)
      if (where.token == lostStatsPlace)
        return true;
    for (auto& [symbol, where] : s.missingMembersFirst)
      if (where.token == lostStatsPlace)
        return true;
    for (auto& [key, site] : s.why)
      if (site.token == lostStatsPlace)
        return true;
    return false;
  };
  if (lost(total))
    return true;
  std::lock_guard lock(impl->instanceStatsMutex);
  for (const Impl::InstanceContribution& c : impl->instanceContributions)
    if (c.places && lost(*c.stats))
      return true;
  return false;
}

void GlobalScope::moveCheckerPlaces(const ParsedFile* file, const std::function<void(uint32_t& token)>& visit)
{
  std::lock_guard lock(impl->checkerErrorsMutex);
  // (a key's token is in its hash: taken out, moved and put back; two places the edit made one keep both their units)
  using Reported = std::unordered_map<CheckerError, std::vector<const void*>, CheckerError::Hash>;
  auto moveKeys = [&](Reported& set)
  {
    std::vector<Reported::node_type> taken;
    for (auto it = set.begin(); it != set.end();)
      if (it->first.file == file)
        taken.push_back(set.extract(it++));
      else
        ++it;
    for (Reported::node_type& node : taken)
    {
      visit(node.key().token);
      auto placed = set.insert(std::move(node));
      if (!placed.inserted)
        for (const void* unit : placed.node.mapped())
          if (std::find(placed.position->second.begin(), placed.position->second.end(), unit) == placed.position->second.end())
            placed.position->second.push_back(unit);
    }
  };
  moveKeys(impl->checkerErrorSet);
  moveKeys(impl->checkerWarningSet);
  // What a collected USE_ReportedError points at moves in its node, so that the pointer stays (one whose place is another's
  // now is kept apart: its pointers stay too).
  {
    std::vector<decltype(impl->reportedErrors)::node_type> taken;
    for (auto it = impl->reportedErrors.begin(); it != impl->reportedErrors.end();)
      if (it->file == file)
        taken.push_back(impl->reportedErrors.extract(it++));
      else
        ++it;
    for (auto& node : taken)
    {
      visit(node.value().token);
      auto placed = impl->reportedErrors.insert(std::move(node));
      if (!placed.inserted)
        impl->reportedErrorsMerged.push_back(std::move(placed.node));
    }
  }
  auto moveEach = [&](auto& byOwner)
  {
    for (auto& [owner, errors] : byOwner)
      for (CheckerError& e : errors)
        if (e.file == file)
          visit(e.token);
  };
  moveEach(impl->instanceAssertErrors);
  moveEach(impl->instanceNameErrors);
  moveEach(impl->instanceLambdaErrors);
  moveEach(impl->instanceDefaultErrors);
  moveEach(impl->instanceInitializerErrors);
  moveEach(impl->instanceWarnings);
  moveEach(impl->instanceInitializerWarnings);
  std::vector<uint32_t> alternatives;
  for (auto it = impl->everyAlternativeErrors.lower_bound({file, 0}); it != impl->everyAlternativeErrors.end() && it->first == file;)
  {
    alternatives.push_back(it->second);
    it = impl->everyAlternativeErrors.erase(it);
  }
  for (uint32_t token : alternatives)
  {
    visit(token);
    impl->everyAlternativeErrors.insert({file, token});
  }
}

void GlobalScope::moveMessagePlaces(const std::string& path, const std::function<bool(size_t& line, size_t& column)>& place)
{
  // A mark of the file: `\1PATH:LINE\3`, `\1PATH:LINE\2COLUMN\3` (--diagnostic-columns), `\1PATH:LINE\4\3` (a place in the
  // message's own file, written `line N`: sourceLine) or `\1PATH:LINE\5\3` (written by the file's name alone: sourceNameLine),
  // each moved; false when one has no place now (the message keeps it).
  const std::string prefix = '\1' + path + ':';
  auto rewrite = [&](std::string& message)
  {
    auto number = [](std::string_view s, size_t& n)
    {
      if (s.empty() || s.size() > 9 || !std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; }))
        return false;
      n = std::stoul(std::string(s));
      return true;
    };
    std::string out;
    size_t from = 0;
    bool placed = true;
    for (size_t at = message.find(prefix); at != std::string::npos; at = message.find(prefix, at + 1))
    {
      size_t start = at + prefix.size(), close = message.find('\3', start);
      if (close == std::string::npos)
        break;
      std::string_view mark(message.data() + start, close - start);
      const char form = !mark.empty() && (mark.back() == '\4' || mark.back() == '\5') ? mark.back() : '\0';
      if (form)
        mark.remove_suffix(1);
      size_t columnAt = mark.find('\2');
      size_t line = 0, column = 0;
      bool hasColumn = columnAt != std::string_view::npos;
      if (!number(mark.substr(0, columnAt), line) || (hasColumn && !number(mark.substr(columnAt + 1), column)))
        continue;
      if (!place(line, column))
      {
        placed = false;
        continue;
      }
      out.append(message, from, start - from);
      out += std::to_string(line);
      if (hasColumn)
        out += '\2' + std::to_string(column);
      if (form)
        out += form;
      from = close;
    }
    if (from > 0)
      message = out + message.substr(from);
    return placed;
  };
  std::lock_guard lock(impl->checkerErrorsMutex);
  // (a key's message is in its hash: taken out, rewritten and put back, as moveCheckerPlaces moves a token)
  using Reported = std::unordered_map<CheckerError, std::vector<const void*>, CheckerError::Hash>;
  auto moveKeys = [&](Reported& set)
  {
    std::vector<Reported::node_type> taken;
    for (auto it = set.begin(); it != set.end();)
      if (it->first.message.find(prefix) != std::string::npos)
        taken.push_back(set.extract(it++));
      else
        ++it;
    for (Reported::node_type& node : taken)
    {
      if (!rewrite(node.key().message))
        node.key().token = lostStatsPlace;
      auto placed = set.insert(std::move(node));
      if (!placed.inserted)
        for (const void* unit : placed.node.mapped())
          if (std::find(placed.position->second.begin(), placed.position->second.end(), unit) == placed.position->second.end())
            placed.position->second.push_back(unit);
    }
  };
  moveKeys(impl->checkerErrorSet);
  moveKeys(impl->checkerWarningSet);
  {
    std::vector<decltype(impl->reportedErrors)::node_type> taken;
    for (auto it = impl->reportedErrors.begin(); it != impl->reportedErrors.end();)
      if (it->message.find(prefix) != std::string::npos)
        taken.push_back(impl->reportedErrors.extract(it++));
      else
        ++it;
    for (auto& node : taken)
    {
      if (!rewrite(node.value().message))
        node.value().token = lostStatsPlace;
      auto placed = impl->reportedErrors.insert(std::move(node));
      if (!placed.inserted)
        impl->reportedErrorsMerged.push_back(std::move(placed.node));
    }
  }
  auto moveEach = [&](auto& byOwner)
  {
    for (auto& [owner, errors] : byOwner)
      for (CheckerError& e : errors)
        if (e.message.find(prefix) != std::string::npos && !rewrite(e.message))
          e.token = lostStatsPlace;
  };
  moveEach(impl->instanceAssertErrors);
  moveEach(impl->instanceNameErrors);
  moveEach(impl->instanceLambdaErrors);
  moveEach(impl->instanceDefaultErrors);
  moveEach(impl->instanceInitializerErrors);
  moveEach(impl->instanceWarnings);
  moveEach(impl->instanceInitializerWarnings);
}

bool GlobalScope::checkerPlaceLost()
{
  if (impl->askerPlaceLost)
    return true;
  // (what a unit reports: the ones the code generator may print, and their pointers, reportedErrors, are not: a lost one there
  // is reported only by a unit done again, whose report lands in these)
  std::lock_guard lock(impl->checkerErrorsMutex);
  for (const auto* set : {&impl->checkerErrorSet, &impl->checkerWarningSet})
    for (const auto& [e, units] : *set)
      if (e.token == lostStatsPlace)
        return true;
  auto lost = [](const auto& byOwner)
  {
    for (const auto& [owner, errors] : byOwner)
      for (const CheckerError& e : errors)
        if (e.token == lostStatsPlace)
          return true;
    return false;
  };
  return lost(impl->instanceAssertErrors) || lost(impl->instanceNameErrors) || lost(impl->instanceLambdaErrors) ||
         lost(impl->instanceDefaultErrors) || lost(impl->instanceInitializerErrors) || lost(impl->instanceWarnings) ||
         lost(impl->instanceInitializerWarnings);
}

ResolveStats GlobalScope::instanceStatsAtResolveEnd()
{
  // (each thread adds up a part of them: what is added gives the same in any order)
  std::lock_guard lock(impl->instanceStatsMutex);
  const std::vector<Impl::InstanceContribution>& list = impl->instanceContributions;
  const size_t chunk = 4096;
  std::vector<ResolveStats> parts((list.size() + chunk - 1) / chunk);
  forEachParallel(parts.size(), [&](size_t p)
  {
    for (size_t n = p * chunk; n < std::min(list.size(), (p + 1) * chunk); ++n)
      if (!list[n].late)
        parts[p].add(*list[n].stats);
  });
  ResolveStats total;
  for (const ResolveStats& part : parts)
    total.add(part);
  return total;
}

std::vector<FunctionDecl*> GlobalScope::withBodyCopies(const std::vector<FunctionDecl*>& functions)
{
  std::unordered_set<const Decl*> found;
  for (const Impl::InstanceRecord* r : impl->recordsOf({functions.begin(), functions.end()}))
  {
    found.insert(r->of);
    if (r->recheck)
      found.insert(r->recheck->source);
  }
  std::vector<FunctionDecl*> out;
  for (FunctionDecl* f : functions)
    if (found.count(f))
      out.push_back(f);
  return out;
}

std::vector<FunctionDecl*> GlobalScope::ranFromOwnBodies(const std::vector<FunctionDecl*>& functions)
{
  std::vector<FunctionDecl*> out;
  std::lock_guard lock(impl->ranOutsideMutex);
  for (FunctionDecl* f : functions)
    if (impl->ranOwnBodies.count(f))
      out.push_back(f);
  return out;
}

bool GlobalScope::Impl::typedByAWalk(Node* n)
{
  bool found = false;
  if (n)
    forEachNode(n, [&](Node* part)
    {
      found = found || part->kind == NodeKind::DecltypeType || part->kind == NodeKind::NameExpr || part->kind == NodeKind::MemberExpr ||
              part->kind == NodeKind::CallExpr || part->kind == NodeKind::RequiresExpr || part->kind == NodeKind::LambdaExpr;
    });
  return found;
}

bool GlobalScope::Impl::headerFromWalk(const ClassDecl* c)
{
  if ((c->flags & DF_Specialization) && !c->name.empty())
    for (Node* a : c->name.last().templateArgs)
      if (typedByAWalk(a))
        return true;
  return typedByAWalk(c->alignment) || std::any_of(c->bases.begin(), c->bases.end(), [](const ClassDecl::Base& b) { return typedByAWalk(b.type); });
}

bool GlobalScope::writtenOnce(const std::vector<const Decl*>& variables, std::string& why)
{
  for (const Decl* d : variables)
    if (auto* v = static_cast<const VariableDecl*>(d);
        !v->filePrivate && (!v->parent || v->parent->kind == NodeKind::NamespaceDecl) && v->name.parts.size() == 1 && v->file)
    {
      uint32_t symbol = v->name.last().symbol;
      Scope::Shard& shard = (v->parent && v->parent->ownScope ? v->parent->ownScope : &impl->root)->shardFor(symbol);
      std::lock_guard lock(shard.mutex);
      auto declared = shard.map.find(symbol);
      if (declared != shard.map.end() && std::ranges::any_of(declared->second, [&](const Entry& e)
                                                              { return e.decl != v && e.decl->kind == NodeKind::VariableDecl && !(e.decl->flags & DF_Extern) && e.decl->templateParams.empty(); }))
        return why = "an edited constant is written in another file too: " + impl->accessName(const_cast<Decl*>(d)), false;
    }
  return true;
}

bool GlobalScope::takeOutInitializerCopies(const std::vector<const Decl*>& variables, std::string& why)
{
  const std::vector<Impl::InstanceRecord*> found = impl->recordsOf({variables.begin(), variables.end()});
  for (const Impl::InstanceRecord* r : found)
    if (r->state.load() != 2)
      return why = "the copy of an edited initializer is unfinished: " + impl->accessName(const_cast<Decl*>(r->of)), false;
  std::unordered_set<const void*> drop, units;
  for (Impl::InstanceRecord* r : found)
  {
    drop.insert(r);
    units.insert(&r->deps);
    impl->takeOutInstance(r);
  }
  if (drop.empty())
    return true;
  {
    std::lock_guard lock(impl->instanceStatsMutex);
    auto& list = impl->instanceContributions;
    list.erase(std::remove_if(list.begin(), list.end(), [&](const Impl::InstanceContribution& c) { return drop.count(c.owner) != 0; }), list.end());
  }
  impl->forgetErrorsOf(units);
  impl->forgetAnswersOf(drop);
  std::lock_guard lock(impl->checkerErrorsMutex);
  for (const Impl::InstanceRecord* r : found)
  {
    impl->forgetInitializerChecks(r);
    impl->forgetConstRuns(r);
  }
  return true;
}

namespace
{
  // A declaration's place in the program's order: the one that a message names of several is the first there, whichever order the units
  // or the threads come in.
  std::pair<uint32_t, uint32_t> programOrder(const Decl* d) { return {d && d->file ? d->file->index : UINT32_MAX, d ? d->token : UINT32_MAX}; }

  // The classes and enumerations an instance's copy declares (its function's body, a generic lambda's call operator's), which go
  // with the copy, as a replaced body's do (BodyGraft): their names and layouts in codegen, and what was made of them. The
  // instance made again (checked again, or asked for again once taken out) is a new copy of its template's body, whose classes
  // are new types. gone: them, and its lambdas' closures.
  void localTypesOfCopy(TypeTable& types, const FunctionDecl* body, Node* lambda, std::vector<const Ty*>& out,
                        std::vector<const Decl*>& gone)
  {
    auto localTypes = [&](Node* n)
    {
      if (n->kind == NodeKind::EnumDecl || n->kind == NodeKind::ClassDecl)
        gone.push_back(static_cast<const Decl*>(n));
      if (n->kind == NodeKind::EnumDecl)
        out.push_back(types.enumType(static_cast<Decl*>(n)));
      if (n->kind != NodeKind::ClassDecl)
        return;
      auto* c = static_cast<ClassDecl*>(n);
      if (!c->lambda && c->isDefinition && c->templateParams.empty())
        out.push_back(types.classType(c, {}));
    };
    if (body)
      forEachDefinitionNode(body, localTypes);
    if (lambda)
      forEachNode(lambda, localTypes);
  }
}

// Checks r again: a new copy of its template's body as it is now, typed as the first one was (InstanceRecord::Recheck). At its turn in
// GlobalScope::recheckInstancesOf, or before that by the first check that needs what it gives (waitForInstance).
void GlobalScope::Impl::checkAgain(InstanceRecord* r)
{
  r->again = false;
  r->buildHere(); // (its own body asking for its result finds it being built, as in a build from scratch)
  KeptWalk kept;  // (an evaluation that needs the instance first may be who asks)
  const FunctionDecl* bodyBefore = r->body;
  const LambdaExpr* lambdaBefore = r->lambda;
  auto failed = [&](const char* why) // (the edit is given up: what the walks still ask of it is the old copy's)
  {
    againFailed = why;
    markBuilt(r->state);
  };
  InstanceRecord::Recheck& rc = *r->recheck;
  if (rc.member)
  {
    RecordInto into(&r->deps);
    FunctionDecl* copy = copyInstance(rc.source, rc.scope, rc.subst);
    r->body = copy;
    noteCopied(r);
    r->rootFile = rc.rootFile;
    r->rootToken = rc.rootToken;
    ResolveStats mine;
    mine.file = rc.statsFile;
    mine.collectWhy = rc.collectWhy;
    Walker member(*this, mine, LocalStack(rc.source), *rc.file->tokens, rc.file->text);
    member.file = rc.file;
    member.scope = rc.scope;
    member.thisType = rc.thisType;
    member.activeSubst = &rc.subst;
    member.instantiationDepth = rc.depth;
    member.requestFile = rc.requestFile;
    member.requestToken = rc.requestToken;
    member.rootFile = rc.rootFile;
    member.rootToken = rc.rootToken;
    member.locals.items = rc.locals;
    member.locals.classFrames = rc.classFrames;
    member.walkInstance(copy, r->deducedReturn);
    mine.instExprsTyped += mine.exprsTyped;
    mine.instExprsDependent += mine.exprsDependent;
    mine.instExprsUnknown += mine.exprsUnknown;
    addInstanceStats(mine, r);
    markBuilt(r->state);
  }
  else if (rc.lambdaTy)
  {
    // A generic lambda's call operator: copied from the lambda as written and walked again (the
    // lambda's own walk, if its file was walked again, registered it anew).
    LambdaEnv env;
    {
      std::lock_guard lock(lambdaEnvMutex);
      if (auto it = lambdaEnvs.find(rc.lambdaTy); it != lambdaEnvs.end())
        env = it->second.now();
    }
    if (!env.lambda || !env.tokens || !env.file || env.lambda->closure != r->of)
      return failed("a generic lambda's instance whose lambda is gone");
    RecordInto into(&r->deps);
    ResolveStats stats;
    stats.file = env.file;
    runLambdaInstance(r, env, rc.subst, &stats);
  }
  else
  {
    FunctionInstanceTask task = *rc.task;
    const ParsedFile* f = task.def ? task.def->file : nullptr;
    if (!f || !f->tokens)
      return failed("an instance of a changed template without its file");
    ResolveStats scratch;
    Walker w(*this, scratch, LocalStack(task.def), *f->tokens, f->text);
    w.file = f;
    w.runFunctionInstance(r, task); // (the record keeps a new Recheck, the same: rc is freed)
  }
  if (bodyBefore && r->body && r->body != bodyBefore)
    copyReplaced(bodyBefore, r->body);
  if (lambdaBefore && r->lambda && r->lambda != lambdaBefore)
    copyReplaced(lambdaBefore, r->lambda);
}

bool GlobalScope::recheckInstancesOf(const std::vector<FunctionDecl*>& sources, const std::vector<const void*>& readers, std::string& why, size_t* dropped,
                                     std::vector<const Decl*>* instancesOf, std::vector<const Ty*>* droppedClasses,
                                     std::vector<const void*>* unasked, const std::unordered_set<const Decl*>& removed, DecidedAnew* anew)
{
  // The classes and enumerations of the old copies of the instances checked again or taken out go with them (localTypesOfCopy).
  // Until 2026-12-13 the polymorphic local class of a function template's instances, checked again as they read a class that a
  // data member was added to, kept the old copies' IR names, and the new ones were named with `.2` after them
  // (--verify-incremental: "what it wrote differs"; spec kpp/server_local_class_of_an_instance_checked_again_keeps_its_name).
  auto oldCopyTypes = [&](const Impl::InstanceRecord* r)
  {
    if (r->keepsTypes())
      return;
    std::vector<const Ty*> types;
    std::vector<const Decl*> gone;
    localTypesOfCopy(impl->types, r->body, r->lambda, types, gone);
    if (droppedClasses)
      droppedClasses->insert(droppedClasses->end(), types.begin(), types.end());
    std::lock_guard lock(impl->takenOutMutex);
    impl->takenOut.insert(gone.begin(), gone.end());
  };
  std::unordered_set<const void*> changed(sources.begin(), sources.end());
  // (an instance of a function template taken out: its record's template, or the declaration it was copied from)
  auto ofRemoved = [&](const Impl::InstanceRecord* r)
  {
    return !removed.empty() && (removed.count(r->of) || (r->recheck && removed.count(r->recheck->source)));
  };
  std::vector<const void*> askedByRemoved; // what the instances of removed templates asked for (unasked, below)
  std::vector<Impl::InstanceRecord*> stale;
  // An instance codegen made (late) is taken out of the table instead of checked again, with the
  // instances codegen made whose checks used it: codegen asks for them again and they are made anew
  // from the bodies as they are, as in a build from scratch (where codegen makes them). Among them
  // the copy of a plain function the evaluator ran for codegen (a constant a global's initializer
  // or a body folds): until 2026-11-02 such a copy made every edit of the function a build from
  // scratch (the game's MapPosition::operator+, the wide edit: 1.9 s -> 20 to 60 s).
  std::unordered_set<Impl::InstanceRecord*> drop;
  std::unordered_set<const Decl*> asked(sources.begin(), sources.end());
  asked.insert(removed.begin(), removed.end());
  for (Impl::InstanceRecord* record : impl->recordsOf(asked))
  {
    if (ofRemoved(record))
    {
      drop.insert(record);
      std::lock_guard l(record->deps.mutex);
      for (auto [kind, what] : record->deps.list.uses())
        if (kind == USE_Instance || kind == USE_ClassInstance)
          askedByRemoved.push_back(what);
      continue;
    }
    if (record->state.load() != 2)
      return why = "an instance of a changed function not finished" +
                   (record->of ? ": " + impl->accessName(const_cast<Decl*>(record->of)) + " (" + Impl::locationOf(record->of->file, record->of->token) + ")"
                               : std::string()),
             false;
    if (record->late)
      drop.insert(record);
    else if (!record->recheck)
      return why = "an instance of a changed function with no record of how it was checked" +
                   (record->of ? ": " + impl->accessName(const_cast<Decl*>(record->of)) : std::string()),
             false;
    else
      stale.push_back(record);
  }
  // The instances whose recorded reads met the change (invalidateReaders), checked again from their
  // templates' bodies as they are; a late one dropped, as above.
  size_t unrecorded = 0, unfinished = 0;
  for (const void* r : readers)
  {
    auto* record = static_cast<Impl::InstanceRecord*>(const_cast<void*>(r));
    // (taken out already: with its template, above or by an earlier call, or by the earlier call with the changed function whose copy
    // it asked for. Until 2026-12-22 the latter was taken out once more, which crashed the server: an instance that only codegen ran,
    // whose static_assert calls the edited function; spec kpp/server_edit_of_a_function_that_only_codegen_ran)
    if (ofRemoved(record) || !record->key)
      continue;
    if (record->state.load() != 2)
      ++unfinished;
    // (the copy of a constant's initializer goes too: whoever asks next types it anew. Whether the constant is decided otherwise now, its own
    // walk says, which read the change as well: decisionsStand. Until 2026-12-30 it made the build one from scratch.)
    else if (record->late || record->ofPlainConstant())
      drop.insert(record);
    else if (!record->recheck)
      ++unrecorded;
    else
      stale.push_back(record);
  }
  if (unrecorded || unfinished)
    return why = "instances read a change and cannot be checked again: " + std::to_string(unrecorded) + " with no record of how they were checked, " +
                 std::to_string(unfinished) + " unfinished (of " + std::to_string(readers.size()) + ")",
           false;
  if (!drop.empty() || !stale.empty())
    impl->noteCounted();
  impl->takeOutLate(drop);
  if (dropped)
    *dropped += drop.size();
  for (const Impl::InstanceRecord* r : drop)
    oldCopyTypes(r);
  if (!removed.empty())
    impl->dropInitializerReads(removed);
  std::sort(stale.begin(), stale.end());
  stale.erase(std::unique(stale.begin(), stale.end()), stale.end());
  if (!stale.empty())
  {
    impl->forgetAnswersOf({stale.begin(), stale.end()});
    // Their statistics go (they add their new ones).
    std::unordered_set<const void*> old(stale.begin(), stale.end());
    std::lock_guard lock(impl->instanceStatsMutex);
    std::erase_if(impl->instanceContributions, [&](const Impl::InstanceContribution& c) { return old.count(c.owner) != 0; });
  }
  if (instancesOf)
  {
    // (the dropped records are kept in droppedInstances: their pointers still hold)
    std::unordered_set<const Decl*> templates;
    auto add = [&](const Impl::InstanceRecord* r)
    {
      if (r->of)
        templates.insert(r->of);
      if (r->recheck && r->recheck->source)
        templates.insert(r->recheck->source);
    };
    for (const Impl::InstanceRecord* r : stale)
      add(r);
    for (const Impl::InstanceRecord* r : drop)
      add(r);
    instancesOf->assign(templates.begin(), templates.end());
    std::sort(instancesOf->begin(), instancesOf->end(), [](const Decl* a, const Decl* b)
    {
      uint32_t fa = a->file ? a->file->index : UINT32_MAX, fb = b->file ? b->file->index : UINT32_MAX;
      return fa != fb ? fa < fb : a->token < b->token;
    });
  }
  impl->rechecking = true;
  Restore<bool> done(impl->rechecking, false);
  const Decl* deducesAnew = nullptr; // (the first template of those whose instances deduce another return type)
  std::unordered_set<const void*> requestedBefore(askedByRemoved.begin(), askedByRemoved.end()); // the instances the old checks asked for
  // Each one's old check is taken back before the first is checked again, and one whose result another's check needs, as a constant of its
  // body runs the function, is checked before that one goes on (Impl::waitForInstance): it is what the edit leaves, whichever of the two
  // comes first here. Until 2026-12-24 they were checked one after another, in the order of the records' addresses, and what a check
  // read of one behind it was that one's old copy, silently: a function and a function template that runs it edited at once, the new
  // body of the first with a division by zero, built without the error (spec kpp/server_function_edited_with_the_template_that_runs_it).
  struct Before
  {
    Impl::InstanceRecord* record;
    const FunctionDecl* body;
    const LambdaExpr* lambda;
    const Ty* deduced;
    bool lambdaCall; // a generic lambda's call operator
  };
  std::vector<Before> before;
  before.reserve(stale.size());
  for (Impl::InstanceRecord* r : stale)
  {
    before.push_back({r, r->body, r->lambda, r->deducedReturn, r->recheck->lambdaTy != nullptr});
    oldCopyTypes(r);
    {
      std::lock_guard lock(r->deps.mutex);
      for (auto [kind, what] : r->deps.list.uses())
        if (kind == USE_Instance || kind == USE_ClassInstance)
          requestedBefore.insert(what);
    }
    {
      // (what it reads is recorded anew)
      std::lock_guard lock(r->deps.mutex);
      r->deps.putBackRewrites();
      r->deps.list = {};
    }
    // Its errors go too: the check again reports what it still finds (in the new copy's body).
    impl->forgetErrorsOf({&r->deps});
    if (r->body)
    {
      std::lock_guard lock(impl->checkerErrorsMutex);
      impl->instanceAssertErrors.erase(r->body);
      impl->instanceNameErrors.erase(r->body);
      impl->instanceWarnings.erase(r->body);
      impl->forgetDefaultErrors(r->body);
    }
    if (r->lambda)
    {
      std::lock_guard lock(impl->checkerErrorsMutex);
      impl->instanceLambdaErrors.erase(r->lambda); // (a generic lambda's call operator: its new copy's walk reports them)
    }
    {
      std::lock_guard lock(impl->checkerErrorsMutex);
      impl->forgetConstRuns(r);
    }
    Impl::InstanceRecord::Recheck& rc = *r->recheck;
    // Where it was asked for, by the asking file's tokens now: an error of its body names the place ("asked for at sizes.kpp:12").
    // Until 2026-12-22 it named the line the call had when the instance was made, whatever the edits since moved (spec
    // kpp/server_place_an_instance_was_asked_for_at_follows_an_edit).
    if (!rc.lambdaTy)
    {
      auto askedAt = [&](const ParsedFile* requestFile, uint32_t& requestToken, const ParsedFile* rootFile, uint32_t& rootToken)
      {
        if (requestFile && rc.requestEdits != requestFile->edits.size())
          requestToken = Impl::tokenNow(requestFile, rc.requestOffset, rc.requestEdits);
        if (rootFile && rc.rootEdits != rootFile->edits.size())
          rootToken = Impl::tokenNow(rootFile, rc.rootOffset, rc.rootEdits);
        r->noteAskedAt(requestFile, requestToken, rootFile, rootToken);
      };
      if (rc.task)
        askedAt(rc.task->requestFile, rc.task->requestToken, rc.task->rootFile, rc.task->rootToken);
      else
        askedAt(rc.requestFile, rc.requestToken, rc.rootFile, rc.rootToken);
    }
    r->again = true;
    r->owner = std::thread::id(); // (no thread's until it is checked)
    r->state.store(1);
  }
  impl->againFailed.clear();
  for (const Before& was : before)
    if (was.record->again)
      impl->checkAgain(was.record);
  if (!impl->againFailed.empty())
    return why = std::exchange(impl->againFailed, {}), false;
  std::unordered_map<const void*, const void*> copies; // the old copies with the new ones (Impl::moveConstRuns)
  for (const auto& [r, bodyBefore, lambdaBefore, deducedBefore, lambdaCall] : before)
  {
    // What the body's first return gives is read by the instance's callers only when the function's return type is
    // `auto` (instantiateFunction's autoReturn, a generic lambda's call operator): one it declares is what they typed,
    // whatever the body now gives (kovarex, 2026-11-20: an error typed into the game's LuaHelper::pushContainer, an
    // i32 function whose `return undeclared;` gives no type, made that build and the one after the fix full ones).
    bool callersRead = lambdaCall || !r->body ||
                       (r->body->returnType && Impl::astMentionsAuto(r->body->returnType) && !r->body->trailingReturn);
    if (callersRead && r->deducedReturn != deducedBefore)
    {
      if (!anew)
        return why = "an instance of a changed template deduces another return type", false;
      anew->instances.push_back(r);
      if (r->of && (!deducesAnew || programOrder(r->of) < programOrder(deducesAnew)))
        deducesAnew = r->of;
    }
    if (bodyBefore && r->body)
    {
      copies[bodyBefore] = r->body;
      for (size_t i = 0; i < std::min(bodyBefore->params.size(), r->body->params.size()); ++i)
        copies[bodyBefore->params[i]] = r->body->params[i];
    }
    if (lambdaBefore && r->lambda)
      copies[lambdaBefore] = r->lambda;
  }
  if (!copies.empty())
  {
    std::lock_guard lock(impl->checkerErrorsMutex);
    impl->moveConstRuns(copies);
  }
  if (anew && !anew->instances.empty() && anew->why.empty())
    anew->why = (deducesAnew ? walkNamed(deducesAnew) + ", an instance of which" : std::string("an instance of a changed template")) + " deduces another return type";
  // An instance the old checks asked for and nothing asks for now would not be in a build from scratch: the caller takes it out
  // once the files are walked again (unasked: dropUnusedInstances, with what only it asked for), or the build is from scratch.
  // Until 2026-12-13 every such instance made it one: taking back an edit of the game's ObjectPool::returnObject that called
  // `this.freeObjects.reserve(...)` took 37 s, where the edit took 5 (kpp/server_template_body_that_asks_for_an_instance_no_
  // more_is_incremental).
  if (!requestedBefore.empty())
  {
    // Those of them that an instance checked again asks for again (most of them), and of the others those that another unit does.
    for (Impl::InstanceRecord* r : stale)
    {
      std::lock_guard lock(r->deps.mutex);
      for (auto [kind, what] : r->deps.list.uses())
        requestedBefore.erase(what);
      if (requestedBefore.empty())
        break;
    }
    if (!requestedBefore.empty())
    {
      impl->indexAskers();
      std::erase_if(requestedBefore, [&](const void* what) { return impl->askedByAny(what); });
      if (!impl->program)
        impl->forgetAskers();
    }
    if (!requestedBefore.empty() && !unasked)
      return why = "an instance an old template body asked for that nothing asks for now", false;
    if (unasked)
      unasked->insert(unasked->end(), requestedBefore.begin(), requestedBefore.end());
  }
  return true;
}

namespace
{
  // Whether a declaration's declared type, changed, changes only what reads it through the recorded
  // uses: a function's or a parameter's, a template parameter's, an alias's (whose readers are
  // followed in turn), a local variable's of a function (not of a lambda or a local class). A data
  // member's is a class layout, a global's or a static member's a global codegen defines: what
  // uses those reads no declared type it records.
  bool typeChangeFollowed(const Decl* d)
  {
    switch (d->kind)
    {
      case NodeKind::FunctionDecl:
      case NodeKind::ParamDecl:
      case NodeKind::TemplateParamDecl:
      case NodeKind::UsingAliasDecl:
        return true;
      case NodeKind::VariableDecl:
        return (d->flags & DF_Typedef) || (d->parent && d->parent->kind == NodeKind::FunctionDecl);
      default:
        return false;
    }
  }

  bool typeFromWalk(const Decl* d);

  // Whether a variable is a data member that its class's objects hold.
  bool isDataMember(const Decl* v) { return v->parent && v->parent->kind == NodeKind::ClassDecl && !(v->flags & DF_Static); }

  // Whether a declaration is a variable of which codegen makes anew what its declared type, changed, changes: its class's layout, a data
  // member's; its definition, a static data member's or a variable's of a namespace or the top level. Of a class, one that is no
  // template's, a union's or a lambda's.
  bool variableMadeAnew(GlobalScope& global, const Decl* d)
  {
    if (d->kind != NodeKind::VariableDecl || (d->flags & (DF_Typedef | DF_Friend)) || global.isTemplateContext(const_cast<Decl*>(d)))
      return false;
    if (d->parent && d->parent->kind == NodeKind::ClassDecl)
      if (auto* c = static_cast<const ClassDecl*>(d->parent);
          !c->isDefinition || c->keyword == Kw::union_ || c->isTypedUnion || c->lambda || c->isClosure || c->name.empty())
        return false;
    if (isDataMember(d))
      return true;
    auto* v = static_cast<const VariableDecl*>(d);
    return (!d->parent || d->parent->kind == NodeKind::NamespaceDecl || d->parent->kind == NodeKind::ClassDecl) &&
           !(d->flags & (DF_ThreadLocal | DF_Extern | DF_ExternC)) && !v->isTemplate && v->structuredBindings.empty() && !v->when && !v->builtin &&
           !v->tupleBinding && !v->name.empty() && !(v->file && v->file->isImported);
  }

  // Whether a declaration is written for template arguments (`template<> i32 sizeOf<Item>()`, `i32 Box<T>::size()`): what finds it by them
  // reads none of its walk's decisions.
  bool writtenForArguments(const Decl* d)
  {
    const QualifiedName* name = d->kind == NodeKind::ClassDecl      ? &static_cast<const ClassDecl*>(d)->name
                                : d->kind == NodeKind::FunctionDecl ? &static_cast<const FunctionDecl*>(d)->name
                                : d->kind == NodeKind::VariableDecl ? &static_cast<const VariableDecl*>(d)->name
                                                                    : nullptr;
    return name && std::any_of(name->parts.begin(), name->parts.end(), [](const NamePart& p) { return !p.templateArgs.empty(); });
  }

  // Whether a declaration's declared type is taken from its own walk: a `decltype(expr)` (the type
  // the walk gave expr) or a deduced `auto` in a variable's type or a function's signature. Its
  // declared-type unit records nothing of what the walk read, so a change its walk read cannot be
  // followed to its declared type (and from there to a layout or to the callers' types).
  bool typeFromWalk(const Decl* d)
  {
    bool found = false;
    auto look = [&](Node* t)
    {
      if (t)
        forEachNode(t, [&](Node* n) { found = found || n->kind == NodeKind::DecltypeType || n->kind == NodeKind::AutoType; });
    };
    if (d->kind == NodeKind::VariableDecl)
    {
      auto* v = static_cast<const VariableDecl*>(d);
      if (!v->type)
        return true;
      look(v->type);
    }
    else if (d->kind == NodeKind::UsingAliasDecl)
      look(static_cast<const UsingAliasDecl*>(d)->type);
    else if (d->kind == NodeKind::FunctionDecl)
    {
      auto* f = static_cast<const FunctionDecl*>(d);
      look(f->returnType);
      look(f->trailingReturn);
      if (!f->name.empty())
        look(f->name.last().convType); // (`operator Held<decltype(make())>()`)
      for (Decl* p : f->params)
        look(static_cast<ParamDecl*>(p)->type);
    }
    return found;
  }

  // Whether the declared type of a local class's member is made of what the walk of the function around it typed: itself, or by an
  // expression in it (`u8 bytes[sizeof(level)];`) or a local alias (`using T = decltype(level); struct Local { T held; };`, of the
  // names localAliases).
  bool memberTypeFromWalk(const Decl* m, const std::unordered_set<uint32_t>& localAliases)
  {
    if (typeFromWalk(m))
      return true;
    bool found = false;
    auto look = [&](Node* type)
    {
      if (type)
        forEachNode(type, [&](Node* n)
        {
          found = found || n->kind == NodeKind::NameExpr ||
                  (n->kind == NodeKind::NamedType && (static_cast<NamedType*>(n)->sizeofOperand || // (`sizeof(level)`, read as a type)
                                                      (!static_cast<NamedType*>(n)->name.empty() &&
                                                       localAliases.count(static_cast<NamedType*>(n)->name.parts[0].symbol))));
        });
    };
    if (m->kind == NodeKind::VariableDecl)
      look(static_cast<const VariableDecl*>(m)->type);
    else if (m->kind == NodeKind::UsingAliasDecl)
      look(static_cast<const UsingAliasDecl*>(m)->type);
    else if (m->kind == NodeKind::FunctionDecl)
    {
      auto* f = static_cast<const FunctionDecl*>(m);
      look(f->returnType);
      look(f->trailingReturn);
      if (!f->name.empty())
        look(f->name.last().convType);
      for (Decl* p : f->params)
        look(static_cast<ParamDecl*>(p)->type);
    }
    return found;
  }

  // The scope a declaration's members are indexed in: its own (a namespace, a class, an enum), or
  // the global one for the file's top level.
  Scope* containerScope(Decl* container, Scope& root) { return container && container->ownScope ? container->ownScope : &root; }
}

uint64_t GlobalScope::indexVersion() const { return impl->indexVersion; }

std::string GlobalScope::aliasNameOf(const Ty* t)
{
  if (!t)
    return {};
  t = impl->types.unqualified(t);
  std::lock_guard lock(impl->aliasNamesMutex);
  makeAliasNames();
  auto it = impl->aliasNames.find(t);
  return it == impl->aliasNames.end() ? std::string() : it->second;
}

void GlobalScope::prepareAliasNames()
{
  std::lock_guard lock(impl->aliasNamesMutex);
  makeAliasNames();
}

std::string GlobalScope::withAliasNames(const std::string& message)
{
  if (message.find('<') == std::string::npos)
    return message; // (no instance's name in it: the table is not made for it)
  std::lock_guard lock(impl->aliasNamesMutex);
  makeAliasNames();
  impl->makeMessageAliases();
  std::string out = message;
  for (Impl::MessageAlias& m : impl->messageAliases)
  {
    size_t at = out.find(m.name);
    if (at == std::string::npos || impl->printsAlike(m))
      continue;
    for (; at != std::string::npos; at = out.find(m.name, at))
    {
      char before = at ? out[at - 1] : ' ';
      if (std::isalnum(uint8_t(before)) || before == '_' || before == ':')
      {
        at += m.name.size(); // (part of a longer name: `Game::ID<A>`, `MyID<A>`)
        continue;
      }
      out.replace(at, m.name.size(), m.alias);
      at += m.alias.size();
    }
  }
  return out;
}

// Longest first: an aliased instance whose arguments hold another is replaced whole (`Pair<ID<A>, B>`), and by name within a length, as
// the same at every thread count.
static bool longerName(const std::string& a, const std::string& b) { return a.size() != b.size() ? a.size() > b.size() : a < b; }

// The symbol of the name that t's class was given: what two types that print alike have the same.
static uint32_t ownNameOf(const Ty* t)
{
  const QualifiedName* name = !t->decl                                  ? nullptr
                              : t->decl->kind == NodeKind::ClassDecl ? &static_cast<const ClassDecl*>(t->decl)->name
                              : t->decl->kind == NodeKind::EnumDecl  ? &static_cast<const EnumDecl*>(t->decl)->name
                                                                     : nullptr;
  return !name || name->empty() ? UINT32_MAX : name->last().symbol;
}

void GlobalScope::Impl::makeMessageAliases()
{
  if (messageAliasesMade)
    return;
  // The names messages print (TypeTable::toString, the short form).
  messageAliases.clear();
  for (const auto& [t, alias] : aliasNames)
    messageAliases.push_back({types.toString(t, &symbols), alias, t});
  std::sort(messageAliases.begin(), messageAliases.end(), [](const MessageAlias& a, const MessageAlias& b) { return longerName(a.name, b.name); });
  for (size_t i = 0; i < messageAliases.size(); ++i)
    messageAliases[i].alike = (i && messageAliases[i - 1].name == messageAliases[i].name) ||
                              (i + 1 < messageAliases.size() && messageAliases[i + 1].name == messageAliases[i].name);
  std::erase_if(messageAliases, [](const MessageAlias& m) { return m.alike || m.alias.empty() || m.name == m.alias; });
  for (auto& [name, of] : instancesOfName)
    of.compared = 0;
  messageAliasesMade = true;
}

// Whether a class instance made so far, another than m's, prints as m's does (two ID<ItemPrototype> of two namespaces' ItemPrototype):
// both stay as printed then. Only instances of classes of one name can, so only those are printed, for a name that a message holds. Until
// 2026-12-29 the first message with a `<` in it had every class instance of the program printed: 1.9 s of a clean debug build of
// Blender, on one thread, for its warnings; and a compile server never looked at those that a later edit made (spec
// kpp/server_error_names_an_instance_by_its_alias_as_a_build_from_scratch_does).
bool GlobalScope::Impl::printsAlike(MessageAlias& m)
{
  for (const Ty* t : types.classInstances(instancesTaken))
  {
    ++instancesTaken;
    if (!t->isConst && !t->isVolatile)
      instancesOfName[ownNameOf(t)].instances.push_back(t);
  }
  InstancesOfName& of = instancesOfName[ownNameOf(m.instance)];
  for (; of.compared < of.instances.size(); ++of.compared)
  {
    const Ty* t = of.instances[of.compared];
    const std::string name = types.toString(t, &symbols);
    auto it = std::lower_bound(messageAliases.begin(), messageAliases.end(), name, [](const MessageAlias& a, const std::string& n) { return longerName(a.name, n); });
    if (it != messageAliases.end() && it->name == name && it->instance != t)
      it->alike = true;
  }
  return m.alike;
}

std::string GlobalScope::listedArguments(Span<Expr*> args, const std::vector<const Ty*>& argTypes)
{
  return this->impl->listedArguments(args, argTypes);
}

void GlobalScope::makeAliasNames()
{
  // (again once an edit indexed a class with aliases or took one out, or forgot an alias's declared type: a constant's edit
  // makes `using Label = Limited<MAXIMUM>;` name another instance. Until 2026-12-13 only the first: the table kept the
  // instance the alias had named, so that a compile server's qualifiednameof wrote its alias for the old instance, which it
  // names no more, and for the new instance the template's spelling, as the messages printed it, where a build from scratch
  // writes the alias for the new one)
  const uint64_t typesForgotten = impl->aliasTypesForgotten.load(std::memory_order_relaxed);
  if (!impl->aliasNamesMade || impl->aliasNamesVersion != impl->aliasesVersion || impl->aliasNamesTypes != typesForgotten)
  {
    impl->messageAliasesMade = false;
    // Every namespace's and class's entries, from the global scope down (classes that are no template's), with each alias
    // declaration once. Of an instance's aliases the one closest to the global scope is its name (kovarex, 2026-11-21: "if 2
    // use it, and one is closer to global scope, use the one that is closer"): a top-level one before one in a namespace or
    // a class, and so on; two names at that closest depth decide nothing, and the template's own spelling stays.
    impl->aliasNames.clear();
    std::unordered_set<Scope*> seen;
    std::unordered_set<Decl*> aliases;
    std::vector<Scope*> pending{&impl->root};
    seen.insert(&impl->root);
    while (!pending.empty())
    {
      Scope* s = pending.back();
      pending.pop_back();
      std::vector<Entry> entries;
      for (uint32_t i = 0; i < s->shardCount; ++i)
      {
        std::lock_guard shardLock(s->shards[i].mutex);
        for (const auto& [symbol, list] : s->shards[i].map)
          entries.insert(entries.end(), list.begin(), list.end());
      }
      for (const Entry& e : entries)
      {
        Decl* d = e.decl;
        if (!d)
          continue;
        if (e.scope && (e.scope->kind == ScopeKind::Namespace ||
                        (e.scope->kind == ScopeKind::Class && d->kind == NodeKind::ClassDecl && d->templateParams.empty() && !d->isTemplate)))
          if (seen.insert(e.scope).second)
            pending.push_back(e.scope);
        if (d->kind == NodeKind::UsingAliasDecl && d->templateParams.empty() && !d->isTemplate && !d->filePrivate && d->whenKnown != 0)
          aliases.insert(d);
      }
    }
    // By the instance: the depth of its closest aliases (the namespaces and classes around them) and their names (an alias
    // declared again, in two files, is one name).
    std::unordered_map<const Ty*, std::pair<size_t, std::set<std::string>>> found;
    for (Decl* d : aliases)
    {
      if (d->access == Access::Private || d->access == Access::Protected)
        continue; // (a name code outside the class cannot write)
      if (impl->symbols.name(static_cast<UsingAliasDecl*>(d)->name) == "super")
        continue; // (the built-in one of a class with a base: `Belt::super` is no name for `Component<Belt>`)
      if (d->parent && d->parent->kind == NodeKind::ClassDecl && d->access == Access::Default &&
          static_cast<ClassDecl*>(d->parent)->keyword == Kw::class_)
        continue;
      std::string why;
      std::string path = TypeTable::enclosingSourcePath(d, impl->symbols, why);
      if (!why.empty())
        continue;
      const Ty* aliased = impl->declaredTypeOf(d, nullptr, 0);
      if (!aliased || (aliased->kind != TyKind::Class && aliased->kind != TyKind::Enum) || !TypeTable::ofInstance(aliased) || aliased->isConst ||
          aliased->isVolatile || Impl::mentionsUnknown(aliased) || impl->types.isDependent(aliased))
        continue; // (`using Named = Imm<opaqueLength("...")>;`, whose argument is no constant, names no instance)
      size_t depth = 0;
      for (const Decl* p = d->parent; p; p = p->parent)
        if (p->kind != NodeKind::NamespaceDecl || static_cast<const NamespaceDecl*>(p)->name != UINT32_MAX)
          ++depth; // (an anonymous namespace adds no name)
      auto [it, made] = found.try_emplace(aliased, depth, std::set<std::string>());
      if (!made && depth > it->second.first)
        continue;
      if (!made && depth < it->second.first)
        it->second = {depth, {}};
      it->second.second.insert(path + std::string(impl->symbols.name(static_cast<UsingAliasDecl*>(d)->name)));
    }
    for (auto& [aliased, closest] : found)
      impl->aliasNames[aliased] = closest.second.size() == 1 ? *closest.second.begin() : std::string();
    impl->aliasNamesMade = true;
    impl->aliasNamesVersion = impl->aliasesVersion;
    impl->aliasNamesTypes = typesForgotten;
  }
}

void GlobalScope::beginEdit()
{
  if (impl->placeReads.empty())
    impl->placeReads.swap(impl->recentPlaceReads); // (the first edit since the index was made)
  for (auto& [scope, reads] : impl->recentPlaceReads)
  {
    DependencyList part = reads.list.unpacked();
    impl->placeReads[scope].add(part);
  }
  impl->recentPlaceReads.clear();
  impl->namesEdited.clear();
  impl->aliasesBefore = impl->aliasesVersion;
  impl->aliasTypesBefore = impl->aliasTypesForgotten;
}

bool GlobalScope::matchesStand(FunctionDecl* f)
{
  Impl::TokenScope tokenScope(f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view());
  const uint32_t symbol = impl->functionSymbol(f->name);
  // The declarations of a C function, in whichever namespace, have one type (checkCFunctionTypes), and a function declared beside one of
  // them with its parameters is C's too (redeclaresC).
  const bool isC = Impl::isCFunction(f);
  const auto otherwise = [&](Scope* scope)
  {
    const std::vector<Entry>* entries = scope->kind == ScopeKind::Namespace && f->templateParams.empty() ? scope->find(symbol) : nullptr;
    return entries && std::any_of(entries->begin(), entries->end(), [&](const Entry& e)
    {
      if (!e.decl || e.decl == f || e.decl->kind != NodeKind::FunctionDecl || !e.decl->templateParams.empty())
        return false;
      auto* other = static_cast<FunctionDecl*>(e.decl);
      const bool otherIsC = Impl::isCFunction(other);
      return isC && otherIsC ? !impl->oneCType(f, other) : isC != otherIsC && impl->redeclaresC(f, other);
    });
  };
  if (isC ? otherwise(&impl->root) || std::any_of(impl->namespaces.begin(), impl->namespaces.end(), otherwise) : otherwise(impl->homeScope(f)))
    return false;
  // (which declarations give each other their default arguments is told by their types too: mergeDefaultArguments)
  auto ofItsName = [&](const FunctionDecl* s) { return impl->functionSymbol(s->name) == symbol; };
  if (f->file && std::any_of(f->file->splitDefaults.begin(), f->file->splitDefaults.end(), ofItsName))
    return false;
  // Whether definition d, outside its class, still is of a declaration in it, and of one with the `static` and `virtual` that it took
  // from the one it was of (declarationOfDefinition, specializedMember): the walks and code generation read them on the definition.
  constexpr uint32_t onDeclaration = DF_Static | DF_Virtual;
  const auto stands = [&](FunctionDecl* d)
  {
    const uint32_t taken = d->flags & onDeclaration;
    if (Impl::isExplicitSpecialization(d))
    {
      bool untold = false;
      const FunctionDecl* member = impl->specializedMember(d, untold);
      return member ? (member->flags & onDeclaration) == taken : !untold;
    }
    if (Impl::isMemberSpecialization(d) || d->name.last().hasTemplateArgs || ((d->flags & DF_Specialization) && d->templateParams.empty()))
      return true;
    if ((d->flags & DF_Default) && !d->body)
      return false; // (its declaration is defaulted by it: settleDefaulted)
    const FunctionDecl* declaration = impl->declarationOfDefinition(d);
    return declaration ? (declaration->flags & onDeclaration) == taken : impl->declaredInItsClass(d);
  };
  if (impl->outOfLineScope.count(f))
    return stands(f);
  if (!f->parent || !f->parent->ownScope || (f->parent->kind != NodeKind::ClassDecl && f->parent->kind != NodeKind::EnumDecl))
    return true;
  const uint32_t special = DF_Constructor | DF_Destructor | DF_Conversion;
  const std::vector<FunctionDecl*>& outside = f->parent->ownScope->outOfLineMembers;
  return std::all_of(outside.begin(), outside.end(), [&](FunctionDecl* d)
  {
    const bool named = (d->flags & special) == (f->flags & special) && ((f->flags & special) || impl->functionSymbol(d->name) == symbol);
    return !named || stands(d);
  });
}

void GlobalScope::unindexFunction(FunctionDecl* f)
{
  ++impl->indexVersion;
  impl->forgetKeptAnswers(); // (an answer may hold an entry this changes)
  impl->specializationMembers.erase(f); // (the walk reads it for any declaration: semanticScopeFor)
  impl->nameWrittenIn.erase(f);
  auto attachedTo = impl->outOfLineScope.find(f);
  if (attachedTo != impl->outOfLineScope.end())
  {
    std::vector<FunctionDecl*>& members = attachedTo->second->outOfLineMembers;
    members.erase(std::remove(members.begin(), members.end(), f), members.end());
    impl->outOfLineScope.erase(attachedTo);
    for (const Decl* p : f->templateParams)
    {
      impl->outOfLineParamClass.erase(p);
      impl->renamedHeaders.erase(p);
    }
  }
  else if (f->name.parts.size() == 1)
  {
    impl->takeOutEntry(f, impl->functionSymbol(f->name));
  }
  impl->takeOutTypes(f);
  impl->forgetUnitsOf(f);
  impl->forgetMergedOverloads();
}

Scope* GlobalScope::Impl::scopeOfEntry(const Decl* d)
{
  Scope* scope = containerScope(d->parent, root);
  if (!d->filePrivate || !d->file)
    return scope;
  // (a private scope stays when it holds nothing more, as the global one seen through it)
  if (!d->parent)
    return d->file->privateScope ? d->file->privateScope : scope;
  if (d->parent->kind == NodeKind::NamespaceDecl && d->parent != d->file->libraryNamespace)
    if (Scope* own = filePrivateScopeIn(d->file, scope))
      return own;
  return scope;
}

Scope* GlobalScope::Impl::scopeToIndexIn(Decl* d)
{
  Scope* scope = containerScope(d->parent, root);
  if (!d->filePrivate || !d->file)
    return scope;
  // A file's private name is in its file's private scope, listed with the file's first one, as indexFile lists it (the file's
  // view of the global scope: what read the name is walked again from it).
  if (!d->parent)
  {
    ParsedFile& file = *d->file;
    if (std::none_of(privateScopes.begin(), privateScopes.end(), [&](const auto& listed) { return listed.first == &file; }))
    {
      privateScopes.push_back({&file, file.privateScope});
      std::sort(privateScopes.begin(), privateScopes.end(), [](const auto& a, const auto& b) { return a.first->index < b.first->index; });
    }
    return file.privateScope;
  }
  // (one in a namespace: its file's private scope there, which its file's first private name there makes)
  if (d->parent->kind == NodeKind::NamespaceDecl && d->parent != d->file->libraryNamespace && scope != &root)
  {
    scope = namespacePrivateScopeMade(*d->file, scope);
    std::stable_sort(namespacePrivateScopes.begin(), namespacePrivateScopes.end(),
                     [](const auto& a, const auto& b) { return a.first->index < b.first->index; });
  }
  return scope;
}

void GlobalScope::Impl::takeOutEntry(const Decl* d, uint32_t symbol)
{
  noteNameEdited(symbol);
  Scope* scope = scopeOfEntry(d);
  Scope::Shard& shard = scope->shardFor(symbol);
  std::lock_guard lock(shard.mutex);
  auto it = shard.map.find(symbol);
  if (it == shard.map.end())
    return;
  size_t before = it->second.size();
  it->second.erase(std::remove_if(it->second.begin(), it->second.end(), [&](const Entry& e) { return e.decl == d; }), it->second.end());
  entries -= before - it->second.size();
  if (it->second.empty())
    shard.map.erase(it);
}

void GlobalScope::Impl::forgetTyping(const Decl* d)
{
  if (Dependencies* type = d->typeDependencies.load(std::memory_order_acquire))
  {
    std::lock_guard l(type->mutex);
    type->putBackRewrites();
    type->list = {};
  }
}

void GlobalScope::Impl::takeOut(Node* root, const IndexedIn& indexed)
{
  {
    std::lock_guard lock(takenOutMutex);
    forEachNode(root, [&](Node* n)
    {
      if (n->kind == NodeKind::ClassDecl || n->kind == NodeKind::EnumDecl)
        takenOut.insert(static_cast<const Decl*>(n));
    });
  }
  if (!indexed.own.empty())
  {
    // (a build from scratch never computes their relations: their reads would make a later edit of a base's name a build from
    // scratch, invalidateReaders' "a scope's relations read a changed name", and count in the dependency statistics)
    std::lock_guard lock(relationScopesMutex);
    std::erase_if(relationScopes, [&](const Scope* s) { return indexed.own.count(s) != 0; });
    // (and the definitions that the edit leaves outside such a class were placed by names of before: none is one of its functions now)
    for (const Scope* s : indexed.own)
    {
      placeReads.erase(s);
      recentPlaceReads.erase(s);
    }
  }
  entries -= std::min(entries.load(), indexed.entries);
  scopes -= std::min(scopes.load(), indexed.scopes);
}

void GlobalScope::unindexMember(VariableDecl* v)
{
  ++impl->indexVersion;
  impl->forgetKeptAnswers(); // (an answer may hold an entry this changes)
  for (const Decl* p : v->templateParams)
  {
    impl->outOfLineParamClass.erase(p); // (an out-of-line static member's: noteOutOfLineParams)
    impl->renamedHeaders.erase(p);
  }
  impl->specializationMembers.erase(v);
  if (v->name.parts.size() == 1)
    impl->takeOutEntry(v, v->name.parts[0].symbol);
  impl->takeOutTypes(v);
  impl->forgetUnitsOf(v); // (its initializer's walk)
  impl->forgetTyping(v); // (taken out with the alias its type names: unindexClass)
}

void GlobalScope::unindexAside(Decl* d)
{
  if (d->kind == NodeKind::UsingAliasDecl)
  {
    ++impl->indexVersion;
    ++impl->aliasesVersion;
    impl->forgetKeptAnswers(); // (an answer may hold an entry this changes)
    impl->takeOutEntry(d, static_cast<UsingAliasDecl*>(d)->name);
  }
  impl->forgetUnitsOf(d);
  impl->forgetTyping(d);
}

void GlobalScope::indexAside(const std::vector<Decl*>& added)
{
  if (std::none_of(added.begin(), added.end(), [](const Decl* d) { return d->kind == NodeKind::UsingAliasDecl; }))
    return;
  ++impl->indexVersion;
  ++impl->aliasesVersion;
  impl->forgetKeptAnswers(); // (an answer may hold an entry this changes)
  std::vector<std::pair<Scope*, uint32_t>> names;
  NotedEntries noting(&names);
  for (Decl* d : added)
    impl->indexDecl(d, containerScope(d->parent, impl->root));
  for (Decl* d : added)
    impl->indexLambdasIn(d);
  impl->sortAdded(names, {});
  impl->forgetMergedOverloads();
}

void GlobalScope::forgetAliasNames() { ++impl->aliasesVersion; }

void GlobalScope::unindexEnumerator(EnumDecl* e, EnumeratorDecl* en)
{
  ++impl->indexVersion;
  impl->forgetKeptAnswers(); // (an answer may hold an entry this changes)
  if (Scope* own = e->ownScope)
  {
    Scope::Shard& shard = own->shardFor(en->name);
    std::lock_guard lock(shard.mutex);
    if (auto it = shard.map.find(en->name); it != shard.map.end())
    {
      size_t before = it->second.size();
      it->second.erase(std::remove_if(it->second.begin(), it->second.end(), [&](const Entry& x) { return x.decl == en; }), it->second.end());
      impl->entries -= before - it->second.size();
      if (it->second.empty())
        shard.map.erase(it);
    }
  }
  impl->takeOutTypes(en); // (in a lambda in its value)
  impl->forgetUnitsOf(en); // (its declared type's record)
}

void GlobalScope::indexEnumerators(EnumDecl* e, const std::vector<EnumeratorDecl*>& added)
{
  ++impl->indexVersion;
  impl->forgetKeptAnswers(); // (an answer may hold an entry this changes)
  if (!e->ownScope)
    return;
  for (EnumeratorDecl* en : added)
  {
    e->ownScope->add(en->name, en, nullptr); // (as indexDecl indexes an enumeration's: an enum class's stay in its scope)
    ++impl->entries;
    impl->indexLambdasIn(en);
  }
  impl->sortEntries({e->ownScope}); // in declaration order, as finishIndex leaves them
  impl->forgetMergedOverloads();
}

auto GlobalScope::Impl::valuesFollowed(const EnumDecl* e) -> bool
{
  if (!e->isDefinition || (!e->isClass && !e->underlying) || e->name.empty() || (e->underlying && typedByAWalk(e->underlying)))
    return false;
  for (const Decl* d = e; d; d = d->parent)
    if (d->isTemplate || !d->templateParams.empty() || d->kind == NodeKind::FunctionDecl || (d->flags & DF_Specialization) ||
        (d->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(d)->lambda))
      return false;
  return true;
}

void GlobalScope::forgetEnumerators(EnumDecl* e)
{
  // Their values, kept by the enumeration's type for the GlobalScope's life (keptEnumerators), and each thread's copy of them.
  {
    std::lock_guard lock(impl->enumeratorTablesMutex);
    impl->enumeratorTables.erase(impl->types.enumType(e));
  }
  {
    Impl::EnumerationReadsShard& shard = impl->enumerationReadsOf(e);
    std::lock_guard lock(shard.mutex);
    shard.reads.erase(e);
  }
  impl->cacheOwner.store(Impl::nextCacheOwner(), std::memory_order_relaxed);
  // E::values, an array of count elements: its declared type made again (what read it is found as a changed declaration's type
  // is: invalidateReaders).
  for (Decl* m : e->members)
    if (m->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(m)->builtin == BUILTIN_EnumValues)
    {
      m->cachedType.store(nullptr, std::memory_order_release);
      if (Dependencies* deps = m->typeDependencies.load(std::memory_order_acquire))
      {
        {
          std::lock_guard l(deps->mutex);
          deps->putBackRewrites();
          deps->list = {};
        }
        impl->forgetErrorsOf({deps});
      }
    }
}

// Whether c, or a class in it, declares an alias (makeAliasNames).
static bool declaresAlias(const ClassDecl* c)
{
  return std::any_of(c->members.begin(), c->members.end(), [](const Decl* m)
  {
    return m && (m->kind == NodeKind::UsingAliasDecl || (m->kind == NodeKind::ClassDecl && declaresAlias(static_cast<const ClassDecl*>(m))));
  });
}

void GlobalScope::unindexClass(ClassDecl* c)
{
  impl->aliasesVersion += declaresAlias(c);
  impl->unindexType(c, c->name.parts.size() == 1 ? c->name.parts[0].symbol : UINT32_MAX);
}

void GlobalScope::unindexEnum(EnumDecl* e) { impl->unindexType(e, e->name.parts.size() == 1 ? e->name.parts[0].symbol : UINT32_MAX); }

void GlobalScope::Impl::takeOutTypes(Node* root)
{
  // (a type's scope and the entries in it, those of the types declared in it and of what a function's or a lambda's body in it declares)
  IndexedIn indexed;
  auto scopeGoes = [&](const Decl* type)
  {
    if (type->ownScope && type->ownScope->owner == type)
      indexed.add(type->ownScope, 0);
  };
  if (root->kind == NodeKind::ClassDecl || root->kind == NodeKind::EnumDecl)
  {
    scopeGoes(static_cast<Decl*>(root));
    forEachMember(static_cast<Decl*>(root), scopeGoes);
  }
  indexed.addLocalTypes(root);
  takeOut(root, indexed);
}

void GlobalScope::Impl::unindexType(Decl* d, uint32_t symbol)
{
  ++indexVersion;
  forgetKeptAnswers(); // (an answer may hold an entry this changes)
  takeOutTypes(d);
  if (symbol != UINT32_MAX)
    takeOutEntry(d, symbol);
  // (the walks of the class and of its members, with what they reported and read; and what typing them read: a removed member's
  // declared type is no one's now, and one that read a name changed with it, its own class's in a pointer to it, would make the
  // edit a build from scratch, invalidateReaders' "the declared type of a data member ... read a changed function". What they
  // asked for was taken first: GlobalScope::instancesUsedBy.)
  forgetUnitsOf(d);
  forgetTyping(d);
  forEachMember(d, [&](const Decl* m)
  {
    forgetUnitsOf(m);
    forgetTyping(m);
  });
  forgetMergedOverloads();
}

bool GlobalScope::declaredOnlyBy(const Decl* container, uint32_t symbol, const std::unordered_set<const Decl*>& decls)
{
  Scope* scope = containerScope(const_cast<Decl*>(container), impl->root);
  Scope::Shard& shard = scope->shardFor(symbol);
  std::lock_guard lock(shard.mutex);
  auto it = shard.map.find(symbol);
  if (it == shard.map.end())
    return true;
  for (const Entry& e : it->second)
    if (!decls.count(e.decl))
      return false;
  return true;
}

const Scope* GlobalScope::scopeOfNames(const Decl* container) const { return containerScope(const_cast<Decl*>(container), impl->root); }

bool GlobalScope::namedByElaborated(uint32_t symbol) const { return impl->elaboratedSymbols.count(symbol) != 0; }

bool GlobalScope::audienceListsStand()
{
  auto within = [](const std::vector<Audience::Place>& a, const std::vector<Audience::Place>& b)
  {
    return std::all_of(a.begin(), a.end(), [&](const Audience::Place& x)
                       { return std::any_of(b.begin(), b.end(), [&](const Audience::Place& y) { return Impl::samePlace(x, y); }); });
  };
  for (const auto& audience : impl->listAudiences)
  {
    Audience again;
    again.listIn = audience->listIn;
    again.list = audience->list;
    again.named.resize(audience->named.size());
    again.found.resize(audience->found.size());
    impl->resolveAudienceList(again, false);
    if (again.found != audience->found || !within(again.listed, audience->listed) || !within(audience->listed, again.listed))
      return false;
    audience->named = std::move(again.named); // (the declarations of the names now)
  }
  return true;
}

std::vector<const void*> GlobalScope::instancesUsedBy(const std::vector<const Decl*>& decls)
{
  std::vector<const void*> out;
  auto take = [&](Dependencies& deps)
  {
    std::lock_guard l(deps.mutex);
    for (auto [kind, what] : deps.list.uses())
      if (kind == USE_Instance || kind == USE_ClassInstance)
        out.push_back(what);
  };
  for (const Decl* d : decls)
  {
    uintptr_t key = reinterpret_cast<uintptr_t>(d) + Impl::UNIT_Walk;
    Impl::DeclDependencyShard& shard = impl->declDependencies[(key >> 6) % std::size(impl->declDependencies)];
    {
      std::lock_guard lock(shard.mutex);
      if (auto it = shard.map.find(key); it != shard.map.end())
        take(*it->second);
    }
    if (Dependencies* type = d->typeDependencies.load(std::memory_order_acquire))
      take(*type);
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

std::vector<const void*> GlobalScope::instancesMadeOf(const std::vector<const Decl*>& decls)
{
  const std::vector<Impl::InstanceRecord*> found = impl->recordsOf({decls.begin(), decls.end()});
  return {found.begin(), found.end()};
}

bool GlobalScope::indexClasses(const std::vector<ClassDecl*>& added)
{
  ++impl->indexVersion;
  impl->aliasesVersion += std::any_of(added.begin(), added.end(), declaresAlias);
  impl->forgetKeptAnswers(); // (an answer may hold an entry this changes)
  std::vector<std::pair<Scope*, uint32_t>> names;
  NotedEntries noting(&names);
  for (ClassDecl* c : added)
    impl->indexDecl(c, containerScope(c->parent, impl->root));
  // (its function templates' and its lambdas' template parameters, those of the types in it too, as finishIndex tells a parsed file's)
  for (ClassDecl* c : added)
    if (c->ownScope)
      impl->collectTemplateParamNames({c->ownScope}, 1);
  impl->classifyOpenParams();
  for (ClassDecl* c : added)
    impl->indexLambdasIn(c);
  std::vector<FunctionDecl*> attached;
  std::vector<std::pair<FunctionDecl*, Scope*>> ownerless;
  impl->attachOutOfLine(attached, ownerless);
  bool whole = attached.empty() && ownerless.empty() && impl->objectCandidates.empty() && impl->deferredQualified.empty() && impl->deferredVariables.empty();
  impl->objectCandidates.clear();
  impl->sortAdded(names, attached); // in declaration order, as finishIndex leaves them
  impl->forgetMergedOverloads();
  return whole;
}

GlobalScope::Overrides GlobalScope::overridesInInstances(FunctionDecl* f, const std::vector<const Ty*>& instances, std::vector<ClassDecl*>& introducedBy)
{
  introducedBy.clear();
  Impl::TokenScope tokenScope(f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view());
  std::vector<std::pair<const Ty*, bool>> asked; // (each instance, as checkInstanceStaticAsserts takes them, and whether f overrides in it)
  bool named = true;
  for (const Ty* t : instances)
  {
    if (t->isConst || t->isVolatile || !t->isKnown() || impl->types.isDependent(t) || Impl::mentionsUnknown(t) || impl->resolveSpecialization(t, 0) != t)
      continue;
    const std::string key = impl->overrideKey(f, t);
    std::optional<bool> overrides = impl->overridesVirtual(t, key);
    if (!overrides)
      return Overrides::No;
    asked.push_back({t, *overrides});
    std::vector<std::pair<FunctionDecl*, const Ty*>> functions;
    if (*overrides)
      impl->overriddenFunctions(t, key, functions);
    for (const auto& [function, base] : functions)
      if (ClassDecl* c = impl->classDefinition(base); c && base == impl->selfType(c) && !isTemplateContext(c))
      {
        if (std::find(introducedBy.begin(), introducedBy.end(), c) == introducedBy.end())
          introducedBy.push_back(c);
      }
      else
        named = false;
  }
  const size_t overriding = std::count_if(asked.begin(), asked.end(), [](const auto& a) { return a.second; });
  for (const auto& [t, overrides] : asked)
    named = named && overrides == std::any_of(introducedBy.begin(), introducedBy.end(), [&](ClassDecl* c) { return impl->isBaseClass(impl->selfType(c), t); });
  if (!named || overriding == asked.size())
    introducedBy.clear();
  return !overriding ? Overrides::No : overriding == asked.size() ? Overrides::Yes : Overrides::Some;
}

bool GlobalScope::indexEnums(const std::vector<EnumDecl*>& added)
{
  ++impl->indexVersion;
  impl->forgetKeptAnswers(); // (an answer may hold an entry this changes)
  std::vector<std::pair<Scope*, uint32_t>> names;
  NotedEntries noting(&names);
  for (EnumDecl* e : added)
    impl->indexDecl(e, containerScope(e->parent, impl->root));
  // (its functions' and their lambdas' template parameters, as finishIndex tells a parsed file's: checkValid()'s, which the parser
  // declares in every one of kpp's)
  for (EnumDecl* e : added)
  {
    for (Decl* m : e->members)
      for (Decl* p : m->templateParams)
      {
        impl->templateParamNames.insert(static_cast<TemplateParamDecl*>(p)->name);
        impl->classifyTemplateParam(static_cast<TemplateParamDecl*>(p), impl->lexicalScopeOf(m), m->templateParams);
      }
    impl->indexLambdasIn(e);
  }
  std::vector<FunctionDecl*> attached;
  std::vector<std::pair<FunctionDecl*, Scope*>> ownerless;
  impl->attachOutOfLine(attached, ownerless);
  bool whole = attached.empty() && ownerless.empty() && impl->objectCandidates.empty() && impl->deferredQualified.empty() && impl->deferredVariables.empty();
  impl->objectCandidates.clear();
  impl->sortAdded(names, attached); // in declaration order, as finishIndex leaves them
  impl->forgetMergedOverloads();
  return whole;
}

void GlobalScope::indexNamespaces(const std::vector<NamespaceDecl*>& added, std::vector<uint32_t>& names)
{
  if (added.empty())
    return;
  ++impl->indexVersion;
  impl->forgetKeptAnswers(); // (an answer may hold an entry this changes)
  std::vector<std::pair<Scope*, uint32_t>> made;
  NotedEntries noting(&made);
  for (NamespaceDecl* ns : added) // (an outer one before those in it)
  {
    impl->indexDecl(ns, containerScope(ns->parent, impl->root));
    if (!ns->parent)
      impl->programNamespaces.push_back(ns);
  }
  std::sort(impl->programNamespaces.begin(), impl->programNamespaces.end(), // (as finishIndex leaves them)
            [](const NamespaceDecl* a, const NamespaceDecl* b) { return std::make_pair(a->file->index, a->token) < std::make_pair(b->file->index, b->token); });
  for (auto& [scope, symbol] : made)
    names.push_back(symbol);
}

bool GlobalScope::unindexNamespaces(const std::vector<NamespaceDecl*>& gone, const std::vector<std::unique_ptr<ParsedFile>>& files,
                                    std::vector<uint32_t>& names)
{
  ++impl->indexVersion;
  impl->forgetKeptAnswers(); // (an answer may hold an entry this changes)
  const std::unordered_set<const Decl*> blocks(gone.begin(), gone.end());
  std::erase_if(impl->programNamespaces, [&](const NamespaceDecl* ns) { return blocks.count(ns) != 0; });
  std::unordered_map<const Scope*, NamespaceDecl*> opened; // the scopes that a block opens, itself or around it -> its first block
  auto open = [&](auto& self, Span<Decl*> decls) -> void
  {
    for (Decl* d : decls)
      if (d && d->kind == NodeKind::NamespaceDecl)
      {
        auto* ns = static_cast<NamespaceDecl*>(d);
        for (const Scope* s = ns->ownScope; s && s != &impl->root; s = s->parent)
          if (NamespaceDecl*& first = opened.emplace(s, nullptr).first->second; !first && s == ns->ownScope)
            first = ns;
        self(self, ns->decls);
      }
  };
  for (const auto& file : files)
    if (file)
      open(open, file->decls);
  std::vector<Scope*> last;
  std::unordered_set<const Scope*> seen;
  auto depth = [](const Scope* s)
  {
    size_t n = 0;
    for (; s; s = s->parent)
      ++n;
    return n;
  };
  auto entryOf = [&](Scope* s, auto&& visit) // (its entry in the namespace around it)
  {
    Scope::Shard& shard = s->parent->shardFor(s->name);
    std::lock_guard lock(shard.mutex);
    if (auto it = shard.map.find(s->name); it != shard.map.end())
      visit(shard, it);
  };
  for (const NamespaceDecl* ns : gone)
    for (Scope* s = ns->ownScope; s && s != &impl->root && !s->library; s = s->parent)
    {
      if (!seen.insert(s).second)
        continue;
      auto it = opened.find(s);
      if (it == opened.end())
        last.push_back(s);
      else if (it->second && blocks.count(s->owner))
      {
        s->owner = it->second;
        entryOf(s, [&](Scope::Shard&, auto listed)
        {
          for (Entry& e : listed->second)
            if (e.scope == s)
              e.decl = s->owner;
        });
      }
    }
  std::stable_sort(last.begin(), last.end(), [&](const Scope* a, const Scope* b) { return depth(a) > depth(b); });
  for (Scope* s : last)
  {
    for (uint32_t i = 0; i < s->shardCount; ++i)
      for (const auto& [symbol, entries] : s->shards[i].map)
        if (!entries.empty())
          return false;
    entryOf(s, [&](Scope::Shard& shard, auto listed)
    {
      std::erase_if(listed->second, [&](const Entry& e) { return e.scope == s; });
      if (listed->second.empty())
        shard.map.erase(listed);
    });
    --impl->scopes;
    names.push_back(s->name);
  }
  if (!last.empty())
  {
    std::erase_if(impl->namespaces, [&](const Scope* s) { return std::find(last.begin(), last.end(), s) != last.end(); });
    for (const Scope* s : last) // (the definitions placed in one are gone with it)
    {
      impl->placeReads.erase(s);
      impl->recentPlaceReads.erase(s);
    }
    // (no relations of theirs are asked for again: unindexType)
    std::lock_guard lock(impl->relationScopesMutex);
    std::erase_if(impl->relationScopes, [&](const Scope* s) { return std::find(last.begin(), last.end(), s) != last.end(); });
  }
  impl->forgetMergedOverloads();
  return true;
}

bool GlobalScope::overriddenFunctions(FunctionDecl* f, ClassDecl*& owner, std::vector<FunctionDecl*>& out, std::string& why)
{
  out.clear();
  owner = nullptr;
  Decl* cls = f ? impl->owningClassOf(f) : nullptr;
  const Ty* self = cls && cls->kind == NodeKind::ClassDecl ? impl->selfType(cls) : nullptr;
  if (!self || !self->isKnown() || impl->types.isDependent(self))
    return why = "an override outside a known class", false;
  owner = static_cast<ClassDecl*>(cls);
  Impl::TokenScope tokenScope(f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view());
  if (!impl->collectOverridden(self, impl->overrideKey(f, self), out))
    return why = "an override of a class whose bases are not known here", false;
  if (out.empty())
    return why = "an override that overrides no virtual function", false;
  for (FunctionDecl* o : out)
  {
    if (o->flags & DF_Pure)
      return why = "an override of a pure function (whether its class is abstract changes with it)", false;
    if (isTemplateContext(o))
      return why = "an override of a template's function", false;
  }
  return true;
}

bool GlobalScope::virtualIntroduced(FunctionDecl* f, const std::unordered_set<const Decl*>& edited, ClassDecl*& owner,
                                     std::string& why)
{
  owner = nullptr;
  Decl* cls = f ? impl->owningClassOf(f) : nullptr;
  const Ty* self = cls && cls->kind == NodeKind::ClassDecl ? impl->selfType(cls) : nullptr;
  if (!self || !self->isKnown() || impl->types.isDependent(self))
    return why = "a virtual function outside a known class", false;
  owner = static_cast<ClassDecl*>(cls);
  Impl::TokenScope tokenScope(f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view());
  std::vector<FunctionDecl*> overridden;
  if (!impl->collectOverridden(self, impl->overrideKey(f, self), overridden))
    return why = "a virtual function of a class whose bases are not known here", false;
  if (!overridden.empty())
    return why = "a virtual function that overrides a base's without saying so", false;
  if (impl->polymorphicBaseOf(owner, false))
    return true;
  for (Decl* m : owner->members)
    if (m && m->kind == NodeKind::FunctionDecl && (saysVirtual(m) || (m->flags & (DF_Final | DF_Pure))) && !edited.count(m))
      return true;
  return why = "a class's first virtual function or its last (whether the class is polymorphic changes)", false;
}

void GlobalScope::indexMembers(const std::vector<VariableDecl*>& added)
{
  ++impl->indexVersion;
  impl->forgetKeptAnswers(); // (an answer may hold an entry this changes)
  std::vector<std::pair<Scope*, uint32_t>> names;
  NotedEntries noting(&names);
  for (VariableDecl* v : added)
    impl->indexDecl(v, impl->scopeToIndexIn(v));
  for (VariableDecl* v : added)
    impl->indexLambdasIn(v);
  impl->sortAdded(names, {});
  impl->forgetMergedOverloads();
}

bool GlobalScope::declaredExtern(const VariableDecl* v)
{
  const std::vector<Entry>* entries = v->name.empty() ? nullptr : impl->scopeOfEntry(v)->find(v->name.last().symbol);
  return entries && std::any_of(entries->begin(), entries->end(), [&](const Entry& e)
  {
    return e.decl && e.decl != v && e.decl->kind == NodeKind::VariableDecl && (e.decl->flags & DF_Extern);
  });
}

bool GlobalScope::membersReadOutsideUnits(const Decl* cls)
{
  std::lock_guard lock(membersOutsideMutex);
  return impl->membersReadOutside.count(cls) != 0;
}

bool GlobalScope::indexFunctions(const std::vector<FunctionDecl*>& added)
{
  ++impl->indexVersion;
  impl->forgetKeptAnswers(); // (an answer may hold an entry this changes)
  std::vector<std::pair<Scope*, uint32_t>> names;
  NotedEntries noting(&names);
  for (FunctionDecl* f : added)
    impl->indexDecl(f, impl->scopeToIndexIn(f));
  // A function template's parameters, as finishIndex tells a parsed file's once every name is indexed: `template<Kind K>` a
  // constant of the type Kind, or a type constrained by the concept Kind (classifyTemplateParam), with their names.
  for (FunctionDecl* f : added)
    for (Decl* p : f->templateParams)
    {
      impl->templateParamNames.insert(static_cast<TemplateParamDecl*>(p)->name);
      impl->classifyTemplateParam(static_cast<TemplateParamDecl*>(p), impl->lexicalScopeOf(f), f->templateParams);
    }
  std::vector<FunctionDecl*> attached;
  std::vector<std::pair<FunctionDecl*, Scope*>> ownerless;
  impl->attachOutOfLine(attached, ownerless);
  for (FunctionDecl* f : added)
    impl->indexLambdasIn(f);
  bool whole = ownerless.empty() && impl->objectCandidates.empty() && impl->deferredQualified.empty() && impl->deferredVariables.empty();
  impl->objectCandidates.clear();
  for (FunctionDecl* f : attached)
  {
    Impl::TokenScope tokenScope(f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view());
    whole = whole && impl->declarationOfDefinition(f);
  }
  impl->sortAdded(names, attached); // in declaration order, as finishIndex leaves them
  impl->forgetMergedOverloads();
  // One that declares a C function again is C's (finishIndex), and the callers of the name in every namespace call it: a build
  // from scratch. Until 2026-12-29 it was followed as another function, which only the calls in its own namespace reached, silently
  // (spec kpp/server_c_function_defined_by_an_edit_is_every_namespace_s).
  return !impl->redeclaredC() && whole;
}

void GlobalScope::indexGraftedBody(FunctionDecl* f)
{
  if (!f->body || !f->declaresTypes)
    return;
  impl->forgetKeptAnswers();
  auto outOfLine = impl->outOfLineScope.find(f);
  Scope* scope = outOfLine != impl->outOfLineScope.end() ? outOfLine->second : impl->lexicalScopeOf(f);
  impl->indexFunctionLocalTypes(f, scope);
  impl->classifyLocalTemplates();
  std::lock_guard lock(impl->deferredMutex);
  impl->localTypesOfOutOfLine.erase(f); // (their parent is the class's scope already)
}

void GlobalScope::classifyLambdaTemplateParams(const std::vector<LambdaExpr*>& lambdas)
{
  for (LambdaExpr* l : lambdas)
    impl->classifyLambdaTemplateParams(l);
}

void GlobalScope::decideCasts(const ParsedFile& file, const std::vector<std::pair<BinaryExpr*, Decl*>>& casts)
{
  for (auto& [b, where] : casts)
    impl->castFromBinary(file, b, where);
}

bool GlobalScope::anyClassAsksItself() const { return impl->anyAsksItself.load(std::memory_order_acquire); }

void GlobalScope::askBaseQuestionsLeft() { impl->askQuestionsLeft(); }

bool GlobalScope::anyBaseQuestionLeft() const { return impl->anyQuestionLeft.load(std::memory_order_acquire); }

std::vector<const Decl*> GlobalScope::walksReading(const std::vector<ChangedName>& changed)
{
  std::vector<const Scope*> relations;
  {
    std::lock_guard lock(impl->relationScopesMutex);
    relations = impl->relationScopes;
  }
  NameReaders names = nameReaders(changed, relations, true);
  const uint32_t wanted = names.bits();
  std::vector<std::vector<const Decl*>> found(std::size(impl->declDependencies));
  forEachParallel(std::size(impl->declDependencies), [&](size_t i)
  {
    Impl::DeclDependencyShard& shard = impl->declDependencies[i];
    std::lock_guard lock(shard.mutex);
    for (auto& [key, deps] : shard.map)
    {
      if (!deps->mayHold(wanted))
        continue;
      std::lock_guard l(deps->mutex);
      if (names.reads(deps->list))
        found[i].push_back(reinterpret_cast<const Decl*>(key & ~uintptr_t(7)));
    }
  });
  std::vector<const Decl*> out;
  for (const std::vector<const Decl*>& f : found)
    out.insert(out.end(), f.begin(), f.end());
  return out;
}

// The functions of the lambdas written outside any function in a variable's initializer (LambdaExpr::ownFunction), whose bodies the
// variable's walk decides.
static void lambdaFunctionsOf(const Decl* d, std::unordered_set<const void*>& into)
{
  if (d->kind == NodeKind::VariableDecl && static_cast<const VariableDecl*>(d)->init)
    forEachNode(static_cast<const VariableDecl*>(d)->init, [&](Node* n)
    {
      if (n->kind == NodeKind::LambdaExpr && static_cast<LambdaExpr*>(n)->ownFunction)
        into.insert(static_cast<LambdaExpr*>(n)->ownFunction);
    });
}

bool GlobalScope::invalidateReaders(const std::vector<ChangedName>& changed, const std::vector<const Decl*>& decls, std::vector<const ParsedFile*>& files,
                                    std::vector<const Decl*>* walks, const std::vector<const Decl*>& bodies, std::string* why,
                                    std::vector<const void*>* instances, std::vector<const Decl*>* typedByWalk,
                                    const std::vector<const Decl*>& classes, std::vector<std::pair<const Decl*, const Ty*>>* retyped,
                                    std::vector<const Ty*>* layouts, std::vector<const Decl*>* variables, const DecidedAnew* anew)
{
  std::unordered_set<const void*> lists(classes.begin(), classes.end()); // classes whose member lists changed
  std::vector<const Scope*> relations;
  {
    std::lock_guard lock(impl->relationScopesMutex);
    relations = impl->relationScopes;
  }
  std::vector<ChangedName> asked = changed;
  std::unordered_set<const void*> types(decls.begin(), decls.end()); // declarations whose declared types are no more what was read
  std::unordered_set<const void*> ran(bodies.begin(), bodies.end());  // changed bodies the evaluator may have run, constants it may have read
  std::unordered_set<const void*> ranNow;                             // copies of instances that a unit ran, walked again beside what was followed (DecidedAnew)
  std::unordered_set<const void*> deduced;                            // instances that deduce another return type
  std::unordered_set<const Decl*> typedAgain;                         // declarations whose declared types are made with a decision made anew
  std::unordered_set<const void*> valuesAnew;                         // variables that are in types for their values alone
  std::unordered_set<const Decl*> enumerations;                       // those whose values ran a changed body or read a changed constant
  auto fail = [&](std::string_view reason)
  {
    if (why)
      *why = reason;
    return false;
  };
  // Why what a run of a changed body, or a read of a changed constant, gave cannot be found and made again: null where every unit that has it
  // is recorded.
  auto keptRun = [&](const Node* ran) -> const char*
  {
    const bool constant = ran->kind == NodeKind::VariableDecl;
    auto* function = ran->kind == NodeKind::FunctionDecl ? static_cast<const FunctionDecl*>(ran) : nullptr;
    std::lock_guard lock(impl->ranOutsideMutex);
    if (impl->ranOutside.count(ran))
      return constant ? "the evaluator read a changed constant outside any recorded unit" : "the evaluator ran a changed body outside any recorded unit";
    // (an instance's copy, decided anew, is noted there by the function it copies: ranForKept)
    const Node* f = ran;
    if (auto copied = function ? impl->keptCopySources.find(function) : impl->keptCopySources.end(); copied != impl->keptCopySources.end() && copied->second)
      f = copied->second;
    if (auto read = impl->readByEnumerations.find(f); read != impl->readByEnumerations.end())
      for (const EnumDecl* e : read->second)
      {
        if (!Impl::valuesFollowed(e))
          return constant ? "an enumeration's values read a changed constant (they are kept as they were computed)"
                          : "an enumeration's values ran a changed body (they are kept as they were computed)";
        enumerations.insert(e);
      }
    if (impl->readByLayouts.count(f))
      return constant ? "a class's layout read a changed constant (an alignment, a bit-field's width: layouts are kept as they were made)"
                      : "a class's layout ran a changed body (a member's type, an alignment: layouts are kept as they were made)";
    // (an instance's copy a layout or an enumeration's values ran, noted by its file where its function was not found beside it)
    if (function && impl->keptCopiesUnplaced.count(function->file))
      return "a class's layout or an enumeration's values ran a copy of a function in a changed body's file (they are kept as they were made)";
    return nullptr;
  };
  for (const Decl* f : bodies)
    if (const char* kept = keptRun(f))
      return fail(kept);
  // A variable whose declared type is another now, as if the edit had written it anew: its name, its value and a data member's class's member
  // list are what readers read too.
  std::vector<const Decl*> variablesFollowed;
  auto followVariable = [&](const Decl* v) -> const char*
  {
    variablesFollowed.push_back(v);
    asked.push_back(changedNameOf(static_cast<const VariableDecl*>(v)));
    if (static_cast<const VariableDecl*>(v)->init && !isDataMember(v))
    {
      ran.insert(v);
      if (const char* kept = keptRun(v))
        return kept;
    }
    if (isDataMember(v) && lists.insert(v->parent).second && membersReadOutsideUnits(v->parent))
      return "a changed class's member list was read outside any recorded unit";
    return nullptr;
  };
  // What the round of walks before decided anew.
  if (anew)
  {
    auto named = [&](const Decl* d)
    {
      if (d->kind == NodeKind::FunctionDecl)
        asked.push_back(changedNameOf(static_cast<const FunctionDecl*>(d)));
      else if (d->kind == NodeKind::VariableDecl)
        asked.push_back(changedNameOf(static_cast<const VariableDecl*>(d)));
      else if (d->kind == NodeKind::UsingAliasDecl)
        asked.push_back(changedNameOf(static_cast<const UsingAliasDecl*>(d)));
    };
    for (const auto& [d, before] : anew->typed)
    {
      const bool made = variableMadeAnew(*this, d);
      if (writtenForArguments(d) || (!made && !typeChangeFollowed(d)) || (made && !variables))
        return fail("a declaration typed by its walk (decltype, auto) got another type");
      types.insert(d);
      if (made)
      {
        if (const char* kept = followVariable(d))
          return fail(kept);
        continue;
      }
      named(d);
      if (retyped && d->kind == NodeKind::FunctionDecl)
        retyped->push_back({d, before});
      if (d->kind == NodeKind::UsingAliasDecl)
        impl->aliasTypesForgotten.fetch_add(1, std::memory_order_relaxed); // (aliasNameOf's table is made again)
    }
    for (const Decl* d : anew->declared)
    {
      if (writtenForArguments(d))
        return fail("the arguments that a specialization is written for were decided anew");
      typedAgain.insert(d);
      if (d->kind == NodeKind::FunctionDecl) // (each parameter's type is kept apart from its function's)
        for (const Decl* p : static_cast<const FunctionDecl*>(d)->params)
          if (p && p->kind == NodeKind::ParamDecl)
            typedAgain.insert(p);
      named(d);
    }
    for (const Node* f : anew->ran)
    {
      ran.insert(f);
      // (a concept's or a variable template's value is recorded as the declared type of it alone, as decisionsStand reads it)
      if (f->kind == NodeKind::VariableDecl && types.insert(f).second)
        valuesAnew.insert(f);
      if (const char* kept = keptRun(f))
        return fail(kept);
    }
    ranNow.insert(anew->ranNow.begin(), anew->ranNow.end());
    deduced.insert(anew->instances.begin(), anew->instances.end());
  }
  NameReaders names = nameReaders(asked, relations, true);
  // The bits of the names, bodies, lists and declared types asked for: a unit's list with none of them holds none (the types' again once
  // those that follow from the change are among them, below).
  auto bitsOf = [](uint8_t kind, const std::unordered_set<const void*>& asked)
  {
    uint32_t out = 0;
    for (const void* what : asked)
      out |= Dependencies::bitOf(kind, what);
    return out;
  };
  auto bitsWanted = [&]
  {
    return names.bits() | bitsOf(USE_RanBody, ran) | bitsOf(USE_RanBody, ranNow) | bitsOf(USE_ClassMembers, lists) | bitsOf(USE_DeclaredType, types);
  };
  uint32_t wanted = 0;
  // (a request for an instance has no bit: where instances are asked for, any list may hold one)
  auto mayRead = [&](const Dependencies& d) { return !deduced.empty() || d.mayHold(wanted); };
  auto reads = [&](Dependencies& d, bool ofUnit = false)
  {
    if (!mayRead(d))
      return false;
    ofUnit = ofUnit && !ranNow.empty() && !anew->followed.count(&d);
    std::lock_guard lock(d.mutex);
    if (names.reads(d.list))
      return true;
    for (auto [kind, what] : d.list.uses())
      if ((kind == USE_DeclaredType && types.count(what)) || (kind == USE_RanBody && (ran.count(what) || (ofUnit && ranNow.count(what)))) ||
          (kind == USE_ClassMembers && lists.count(what)) || (kind == USE_Instance && deduced.count(what)))
        return true;
    return false;
  };
  {
    std::lock_guard lock(membersOutsideMutex);
    for (const Decl* c : classes)
      if (c->kind == NodeKind::EnumDecl && impl->enumsReadByLayouts.count(c))
        return fail("a class's layout read a changed enumeration's enumerators (its count: layouts are kept as they were made)");
  }
  for (const Decl* c : classes)
    if (membersReadOutsideUnits(c))
      return fail(c->kind == NodeKind::EnumDecl ? "a changed enumeration's enumerators were read outside any recorded unit"
                                                : "a changed class's member list was read outside any recorded unit");
  if (anew)
    lists.insert(anew->told.begin(), anew->told.end()); // (recorded as a member list read)
  wanted = bitsWanted();
  // Whether a declared type that read a change is followed: typeChangeFollowed, or a variable's of which codegen makes anew what it
  // made. (Until 2026-12-30 a variable's was a build from scratch, 3.3 s on the game: of an enumeration given another underlying type,
  // `Mode mode;`, of an alias, of a constant that its array's bound named; spec
  // kpp/server_data_member_of_an_enumeration_given_another_underlying_type_is_incremental.) One whose type its walk gives (`auto`) has a
  // record of its own where something asked for the type before the walk (`auto second = first;` above first), and none else: its own walk
  // says then whether it is another (typesStand).
  auto followed = [&](const Decl* d) { return typeChangeFollowed(d) || (variables && variableMadeAnew(*this, d)); };
  // The declared types that read them, and what read those: one pass for the direct readers, then
  // (only when there are some to follow) one for who reads what, followed from them. Again with what a variable among them adds
  // (followVariable), until no other is found.
  bool again = true;
  for (bool first = true; again; first = false)
  {
    again = false;
    std::lock_guard lock(impl->typeDependenciesMutex);
    std::unordered_map<const void*, std::vector<std::pair<const Decl*, Dependencies*>>> readersOf; // declaration -> declared types that read its type
    std::vector<std::pair<const Decl*, Dependencies*>> pending;
    {
      // (in chunks on all threads, each its direct readers and its first reason to fail, joined in order)
      const auto& owners = impl->typeDependencyOwners;
      constexpr size_t chunks = 256;
      std::vector<std::pair<const Decl*, Dependencies*>> direct[chunks];
      const char* failed[chunks] = {};
      forEachParallel(chunks, [&](size_t c)
      {
        for (size_t k = owners.size() * c / chunks, end = owners.size() * (c + 1) / chunks; k < end && !failed[c]; ++k)
        {
          auto [owner, deps] = owners[k];
          if (!mayRead(*deps))
            continue;
          std::lock_guard l(deps->mutex);
          bool reads = names.reads(deps->list);
          for (auto [kind, what] : deps->list.uses())
            if (kind == USE_DeclaredType)
              reads = reads || types.count(what);
            else if (kind == USE_Instance)
              reads = reads || deduced.count(what);
            else if (kind == USE_RanBody && ranNow.count(what))
              reads = reads || impl->declaredInFunction(owner); // (a local's, made again by its function's walk)
            else if (kind == USE_RanBody && ran.count(what))
            {
              // A changed body run, or a changed constant's value read: followed where a changed name's would be (a function's
              // declared type, a local's: `u8 bytes[size()]`), as its readers may not have named it (`*pointer` of a pointer to
              // it). (A body until 2026-12-22 was a build from scratch: spec
              // kpp/server_constants_follow_a_constructor_put_in_or_taken_out.)
              if (followed(owner))
                reads = true;
              else
                failed[c] = "a declared type ran a changed body or read a changed constant (an array bound, a constant template argument)";
            }
            else if (kind == USE_ClassMembers && lists.count(what))
            {
              // A changed class's member list read (the constructor that a constant's evaluation ran), or an edited
              // enumeration's enumerators (its count: `std::Array<i32, Color::count>`): followed where a changed name's would be
              // (a function's declared type), as a changed constant's value is.
              if (followed(owner))
                reads = true;
              else
                failed[c] = static_cast<const Decl*>(what)->kind == NodeKind::EnumDecl
                              ? "a declared type read a changed enumeration's enumerators (its count: a layout may change)"
                              : "a declared type read a changed class's member list";
            }
          if (reads)
            direct[c].push_back({owner, deps});
        }
      });
      for (size_t c = 0; c < chunks; ++c)
      {
        if (failed[c])
          return fail(failed[c]);
        pending.insert(pending.end(), direct[c].begin(), direct[c].end());
      }
    }
    if (first)
      for (const Decl* d : typedAgain)
        pending.push_back({d, d->typeDependencies.load(std::memory_order_acquire)});
    if (!pending.empty())
      for (auto& [owner, deps] : impl->typeDependencyOwners)
      {
        std::lock_guard l(deps->mutex);
        for (auto [kind, what] : deps->list.uses())
          if (kind == USE_DeclaredType)
            readersOf[what].push_back({owner, deps});
      }
    while (!pending.empty())
    {
      auto [owner, deps] = pending.back();
      pending.pop_back();
      if (!types.insert(owner).second && !valuesAnew.erase(owner))
        continue;
      if (!followed(owner))
        return fail("the declared type of a data member, a global or a class read a changed function or constant (a layout may change)");
      if (!typeChangeFollowed(owner))
      {
        if (const char* kept = followVariable(owner))
          return fail(kept);
        again = true;
      }
      if (retyped && owner->kind == NodeKind::FunctionDecl)
        retyped->push_back({owner, owner->cachedType.load(std::memory_order_acquire)});
      if (owner->kind == NodeKind::UsingAliasDecl)
        impl->aliasTypesForgotten.fetch_add(1, std::memory_order_relaxed); // (aliasNameOf's table is made again)
      const_cast<Decl*>(owner)->cachedType.store(nullptr, std::memory_order_release);
      if (deps)
      {
        {
          std::lock_guard l(deps->mutex);
          deps->putBackRewrites();
          deps->list = {};
        }
        impl->forgetErrorsOf({deps});
      }
      if (auto it = readersOf.find(owner); it != readersOf.end())
        pending.insert(pending.end(), it->second.begin(), it->second.end());
    }
    if (again)
      names = nameReaders(asked, relations, true);
    wanted = bitsWanted();
  }
  // An enumeration's values and the type that holds them, kept as they were computed: those of one that the edit changes are
  // forgotten (forgetEnumerators), any other that read a change is walked again (valuesFollowed) or made from scratch.
  {
    // (copied: a layout asked below may compute a type noted there)
    std::vector<std::pair<const EnumDecl*, std::set<CollectedUse>>> kept;
    for (Impl::EnumerationReadsShard& shard : impl->enumerationReads)
    {
      std::lock_guard lock(shard.mutex);
      kept.insert(kept.end(), shard.reads.begin(), shard.reads.end());
    }
    const Impl::ByteLayoutScope scope;
    for (const auto& [e, uses] : kept)
      if (!lists.count(e))
        for (const auto& [kind, what] : uses)
          if ((kind == USE_ClassMembers && what != e && lists.count(what)) || (kind == USE_DeclaredType && types.count(what)) ||
              (kind == USE_MeasuredLayout && !lists.empty() && impl->layoutHoldsAny(static_cast<const Ty*>(what), lists, 0)) ||
              (kind == 0 && names.readsName(RecordedName(reinterpret_cast<uintptr_t>(what)))))
          {
            if (!Impl::valuesFollowed(e))
              return fail("an enumeration's values read a changed class or declared type (they are kept as they were computed)");
            enumerations.insert(e);
            break;
          }
  }
  if (!variablesFollowed.empty())
  {
    // (the copies of their initializers go, as an edited initializer's do: made anew by whoever asks)
    std::string unfinished;
    if (!takeOutInitializerCopies(variablesFollowed, unfinished))
      return fail("the copy of a variable's initializer, whose type read a change, is unfinished");
    variables->insert(variables->end(), variablesFollowed.begin(), variablesFollowed.end());
  }
  {
    std::vector<std::vector<const void*>> reading(std::size(impl->instanceShards));
    std::vector<const char*> failed(std::size(impl->instanceShards), nullptr);
    forEachParallel(std::size(impl->instanceShards), [&](size_t i)
    {
      Impl::InstanceShard& shard = impl->instanceShards[i];
      std::lock_guard lock(shard.mutex);
      for (auto& [key, record] : shard.map)
        if (!failed[i] && reads(record->deps, true))
        {
          if (!instances)
            failed[i] = "an instance read a changed function's name or ran a changed body";
          // One that cannot be checked again fails the build here, before any file is walked again
          // (recheckInstancesOf would refuse it after the walks).
          else if (record->state.load() != 2 || (!record->late && !record->recheck && !record->ofPlainConstant()))
            failed[i] = "an instance read a change and cannot be checked again (no record of how it was checked, or unfinished)";
          else
            reading[i].push_back(record.get()); // checked again (recheckInstancesOf)
        }
    });
    for (size_t i = 0; i < std::size(impl->instanceShards); ++i)
    {
      if (failed[i])
        return fail(failed[i]);
      if (instances)
        instances->insert(instances->end(), reading[i].begin(), reading[i].end());
    }
  }
  std::atomic<bool> readByOne{false};
  forEachParallel(std::size(impl->instShards), [&](size_t i)
  {
    Impl::InstShard& shard = impl->instShards[i];
    std::lock_guard lock(shard.mutex);
    for (auto& [key, inst] : shard.classes)
      if (readByOne.load(std::memory_order_relaxed) || reads(inst->deps))
      {
        readByOne = true;
        return;
      }
  });
  if (readByOne)
    return fail("a class instance read a changed function's name or ran a changed body");
  forEachParallel((relations.size() + 255) / 256, [&](size_t c)
  {
    for (size_t k = c * 256, end = std::min(relations.size(), k + 256); k < end && !readByOne.load(std::memory_order_relaxed); ++k)
      if (reads(const_cast<Scope*>(relations[k])->relationDeps))
        readByOne = true;
  });
  if (readByOne)
    return fail("a scope's relations read a changed function's name or ran a changed body");
  // The layouts codegen made that read them: a class template's instance read the changed name through its argument alone, where no walk
  // of the template's class did (`typename T::Count n;` of a Cell<Item> once `using Count = i32;` of Item is i64), and so did a class's
  // `when` condition or alignment. (Until 2026-12-23 no one read it, and a function put in or taken out, which a compile server has followed
  // since November, left such a layout as it was, SILENT: `decltype(T::make()) n;` kept 4 bytes where a build from scratch has 8; spec
  // kpp/server_layout_that_reads_a_changed_name_through_a_template_argument_is_made_again.)
  // So did one that used an instance that read it: the typed copy of an enumerator's or a constant's value, whose requires-expression its
  // own walk decided (`u8 bytes[i32(Kind::First)];`, spec kpp/server_enumerator_of_an_instance_that_reads_a_change_has_its_new_value).
  {
    std::unordered_set<const void*> reading = deduced;
    if (instances)
      reading.insert(instances->begin(), instances->end());
    std::lock_guard lock(impl->layoutRecordsMutex);
    for (auto& [key, deps] : impl->layoutRecords)
      if ((!reading.empty() || deps->mayHold(wanted)) && key->decl && !lists.count(key->decl)) // (a class whose member list changed is laid out again as it is)
      {
        std::lock_guard l(deps->mutex);
        bool reads = names.reads(deps->list);
        for (auto [kind, what] : deps->list.uses())
          reads = reads || (kind == USE_DeclaredType && types.count(what)) || (kind == USE_ClassMembers && lists.count(what)) ||
                  (kind == USE_Instance && reading.count(what));
        if (reads)
        {
          if (!layouts)
            return fail("a class's layout read a changed name");
          layouts->push_back(key);
        }
      }
  }
  // An enumeration's underlying type is kept as it was found (declaredUnderlying: `enum Kind : typename T::Count { A, B };`).
  if (reads(impl->underlyingReads))
    return fail("an enumeration's underlying type read a changed name (it is kept as it was found)");
  // A definition outside its class, its enumeration or its namespace stays where the names before its own placed it. Until 2026-12-29
  // no one asked for them, SILENT: `i32 Short::size() const { ... }` was still Plain's function after an edit that made `using Short =
  // Plain;` name another class (spec kpp/server_definition_outside_its_class_follows_the_alias_that_names_the_class).
  auto placedAnew = [&](const Scope* scope)
  {
    return fail("a definition outside " + (scope && scope->owner ? writtenName(scope->owner) : "its class") + " was placed by a name that is another now");
  };
  for (auto& [scope, by] : impl->placeReads)
    if (reads(by))
      return placedAnew(scope);
  // (one that this edit put in found the edit's names, but may have read the type that an alias of a changed one had until now)
  for (auto& [scope, by] : impl->recentPlaceReads)
    for (auto [kind, what] : by.list.uses())
      if (kind == USE_DeclaredType && types.count(what))
        return placedAnew(scope);
  // Until 2026-12-29 a parameter told a type while nothing declared Mode, `template<Mode M> i32 count() { return i32(M); }`, stayed one
  // once `using Mode = Kind;` was put in, and `(N::Value) - 1` a subtraction once `namespace N = numbers;` named a namespace whose Value
  // is a type (spec kpp/server_name_that_becomes_a_type_is_told_again).
  const bool aliases = impl->aliasesVersion != impl->aliasesBefore || impl->aliasTypesForgotten != impl->aliasTypesBefore;
  for (const auto& [symbol, told] : impl->toldByName)
    if ((aliases || impl->namesEdited.count(symbol)) &&
        std::any_of(told.begin(), told.end(), [](const Impl::ToldByName& t) { return t.again() != t.type && Impl::inProgram(t); }))
      return fail(std::string(impl->symbols.name(symbol)) + ", which a template parameter or a cast is written with, is declared as something else now");
  // The cached answers that ran a changed body are computed again by whoever asks next (every
  // unit that read one recorded its bodies, and is found above or below). So is every one that measured a layout with the code
  // generator's hooks (USE_MeasuredLayout: a class's, or one holding it, whose members changed), which recorded no member list,
  // and every one that looked up a changed name (a use of kind 0, the name: its readers had it replayed, and are found as
  // the name's): until 2026-12-12 those stayed, and a reader walked again took the answer it had read, `template<typename T>
  // constexpr bool callable = requires(T t) { probe(t); };` false for Box after `void probe(Box)` was added, silently (a
  // build from scratch: true; kpp/server_variable_template_value_follows_an_edit). And so is every one that ran a function, or read a
  // constant, whose walk read a change (an instance's: its copy), as what that walk decides may be another now, a requires-expression
  // in it. Until 2026-12-23 code generation took the one kept, SILENT: `bool kept = keeps<Item>();` (spec
  // kpp/server_global_that_ran_a_function_with_a_requires_expression_has_its_new_value).
  std::unordered_set<const ParsedFile*> found;
  std::vector<std::vector<const Decl*>> reading(std::size(impl->declDependencies));
  forEachParallel(std::size(impl->declDependencies), [&](size_t i)
  {
    Impl::DeclDependencyShard& shard = impl->declDependencies[i];
    std::lock_guard lock(shard.mutex);
    for (auto& [key, deps] : shard.map)
      if (const auto* d = reinterpret_cast<const Decl*>(key & ~uintptr_t(7));
          reads(*deps, true) || (!typedAgain.empty() && typedAgain.count(d)) || (!enumerations.empty() && enumerations.count(d)))
        reading[i].push_back(d);
  });
  // So are the checks of the class instances, once the walks are done (forgetInstanceChecks).
  impl->checkAgainWhere([&](Impl::InstanceChecks& c) { return reads(c.deps, true); });
  if (!ran.empty() || !lists.empty() || !types.empty() || !deduced.empty() || names.any())
  {
    std::unordered_set<const void*> walkedAgain;
    for (const std::vector<const Decl*>& shardReading : reading)
      walkedAgain.insert(shardReading.begin(), shardReading.end());
    if (instances)
      for (const void* r : *instances)
        walkedAgain.insert({static_cast<const Impl::InstanceRecord*>(r)->body, static_cast<const Impl::InstanceRecord*>(r)->lambda});
    for (const std::vector<const Decl*>& shardReading : reading)
      for (const Decl* d : shardReading)
        lambdaFunctionsOf(d, walkedAgain);
    impl->forgetCachedAnswers([&](const CollectedUse& u)
                              { return (u.first == 0 && names.readsName(RecordedName(reinterpret_cast<uintptr_t>(u.second)))) ||
                                       (u.first == USE_RanBody && (ran.count(u.second) || walkedAgain.count(u.second))) ||
                                       (u.first == USE_DeclaredIn && (ran.count(u.second) || walkedAgain.count(u.second))) ||
                                       (u.first == USE_ClassMembers && lists.count(u.second)) ||
                                       (u.first == USE_DeclaredType && types.count(u.second)) || (u.first == USE_Instance && deduced.count(u.second)) ||
                                       (u.first == USE_MeasuredLayout && !lists.empty()); });
  }
  for (const std::vector<const Decl*>& shardReading : reading)
    for (const Decl* d : shardReading)
    {
      if (typeFromWalk(d))
      {
        if (!typedByWalk)
          return fail("a declaration whose type its walk gives (decltype, auto) read a changed function");
        typedByWalk->push_back(d); // its type compared after the walk (forgetTypesFromWalks, typeOfDecl)
      }
      // Its values are kept: found again by its walk, and compared then (decisionsStand). So is an underlying type that its walk typed, `enum
      // Kind : decltype(make())`.
      if (d->kind == NodeKind::EnumDecl)
      {
        if (!Impl::valuesFollowed(static_cast<const EnumDecl*>(d)))
          return fail("an enumeration's values read a changed name (they are kept as they were computed)");
        forgetEnumerators(const_cast<EnumDecl*>(static_cast<const EnumDecl*>(d)));
      }
      // (nor do these make a type to compare: the layout takes them from the walk)
      if (d->kind == NodeKind::VariableDecl && d->parent && d->parent->kind == NodeKind::ClassDecl)
        for (Expr* measure : {static_cast<const VariableDecl*>(d)->alignment, static_cast<const VariableDecl*>(d)->bitfield})
          if (measure && Impl::typedByAWalk(measure))
            return fail("a data member's alignment or width, which its walk typed, read a changed name");
      // (A class or an enumeration declared in its body stays as the walk is done again: what it is made of is compared, decisionsStand.)
      found.insert(d->file);
      if (walks)
        walks->push_back(d);
    }
  files.assign(found.begin(), found.end());
  std::sort(files.begin(), files.end(), [](const ParsedFile* a, const ParsedFile* b) { return a->index < b->index; });
  return true;
}

namespace
{
  // What decisionsUnder gives for a name read as a type that names one, whichever: what reads a declared type is followed by it.
  const void* const namesType = reinterpret_cast<const void*>(uintptr_t(8)); // (no node's address)
  // What it gives for an expression's type, told from a node's address, and the type of one given (null for another).
  const void* decidedType(const Ty* t) { return reinterpret_cast<const void*>(reinterpret_cast<uintptr_t>(t) | 2); }
  const Ty* typeDecided(const void* d)
  {
    const auto v = reinterpret_cast<uintptr_t>(d);
    return v > 8 && (v & 3) == 2 ? reinterpret_cast<const Ty*>(v & ~uintptr_t(3)) : nullptr;
  }
  // What it gives for the answer of a requires-expression or of noexcept (-1: none yet), told from all of these.
  const void* decidedAnswer(int answer) { return reinterpret_cast<const void*>(uintptr_t(answer + 2) << 3 | 4); }
  // Whether a walk made the decisions: what no walk has reached has none (a body that this build put in).
  bool walkDecided(const std::vector<const void*>& decisions)
  {
    return std::any_of(decisions.begin(), decisions.end(), [](const void* d) { return d && (reinterpret_cast<uintptr_t>(d) & 7) != 4; });
  }

  // What a walk decided in the nodes under the roots, in their order (GlobalScope::Decisions): the declaration a name or a
  // member was found to be, the function an operator, an object's call or a subscript calls, a call's template arguments.
  // And the type it gave each expression, which the evaluator and a declared type take where a walk gave one.
  // A decision that is a declaration under the roots (a local, a parameter) is given as its place among them, so that an instance's
  // new copy, whose nodes are its own, decides alike where its old one did.
  // around: the locals that the roots see, each given as its place too.
  std::vector<const void*> decisionsUnder(std::initializer_list<Node*> roots, const LocalStack* around = nullptr)
  {
    std::unordered_map<const void*, size_t> own;
    if (around)
      for (const LocalStack::Item& item : around->items)
        own.emplace(item.decl, own.size());
    for (Node* root : roots)
      if (root)
        forEachNode(root, [&](Node* n)
        {
          if (n->kind >= NodeKind::NamespaceDecl && n->kind <= NodeKind::ImportDecl)
            own.emplace(n, own.size());
        });
    // Whether a type is made of a closure, or of a class that the roots declare: another type in a new copy.
    std::unordered_map<const Ty*, bool> ofOwn;
    std::function<bool(const Ty*)> madeOfOwn = [&](const Ty* t)
    {
      if (!t)
        return false;
      if (t->kind == TyKind::Lambda || (t->decl && own.count(t->decl)))
        return true;
      if (auto it = ofOwn.find(t); it != ofOwn.end())
        return it->second;
      ofOwn.emplace(t, false);
      const bool made = madeOfOwn(t->inner) || std::any_of(t->args.begin(), t->args.end(), madeOfOwn);
      return ofOwn[t] = made;
    };
    std::vector<const void*> out;
    auto decided = [&](const void* d)
    {
      auto it = d ? own.find(d) : own.end();
      out.push_back(it == own.end() ? d : reinterpret_cast<const void*>(it->second << 1 | 1)); // (odd: no node's address)
    };
    for (Node* root : roots)
      if (root)
        forEachNode(root, [&](Node* n)
        {
          switch (n->kind)
          {
            case NodeKind::NameExpr: decided(static_cast<NameExpr*>(n)->resolved); break;
            // (`sizeof(limit)`, `Num<LIMIT>`: read as a type, the name of a value. Until 2026-12-23 not compared: the old constraint
            // `requires (sizeof(T) == sizeof(limit))` still chose the overload after an edit of limit's type, and the old size of
            // `template<typename T, i32 N = i32(sizeof(limit))>` stayed, silently: spec
            // kpp/server_name_in_a_declared_type_that_is_another_or_back_is_read_again)
            case NodeKind::NamedType:
            {
              const Decl* r = static_cast<NamedType*>(n)->resolved;
              const bool value = r && (r->kind == NodeKind::ParamDecl || r->kind == NodeKind::EnumeratorDecl || r->kind == NodeKind::FunctionDecl ||
                                       (r->kind == NodeKind::VariableDecl && !(r->flags & DF_Typedef)) ||
                                       (r->kind == NodeKind::TemplateParamDecl && !static_cast<const TemplateParamDecl*>(r)->isType));
              if (value)
                decided(r);
              else
                out.push_back(r ? namesType : nullptr);
              break;
            }
            case NodeKind::MemberExpr: decided(static_cast<MemberExpr*>(n)->resolved); break;
            case NodeKind::UnaryExpr: decided(static_cast<UnaryExpr*>(n)->callee); break;
            case NodeKind::BinaryExpr: decided(static_cast<BinaryExpr*>(n)->callee); break;
            case NodeKind::IndexExpr: decided(static_cast<IndexExpr*>(n)->callee); break;
            case NodeKind::CallExpr:
            {
              auto* c = static_cast<CallExpr*>(n);
              decided(c->callOperator);
              const Span<const Ty*> recorded = c->templateArgs();
              out.insert(out.end(), recorded.begin(), recorded.end());
              break;
            }
            // (their answers. Until 2026-12-23 not compared, SILENT: `if constexpr (keeps<Item>())`, with `template<typename T> constexpr
            // bool keeps() { return requires (const T& t) { t.hidden(); }; }`, went on after an edit that gave Item a hidden: spec
            // kpp/server_requires_expression_in_a_constexpr_function_follows_an_edit)
            case NodeKind::RequiresExpr: out.push_back(decidedAnswer(static_cast<RequiresExpr*>(n)->value)); break;
            case NodeKind::NoexceptExpr: out.push_back(decidedAnswer(static_cast<NoexceptExpr*>(n)->value)); break;
            default: break;
          }
          // (Until 2026-12-23 not compared, SILENT where another file's walk came first: `requires (sizeof(made()) == 4)` of a made()
          // that returns an alias, given another type, still chose the overload: spec
          // kpp/server_type_that_a_walk_gave_an_expression_is_the_edits_for_every_walk)
          if (n->kind >= NodeKind::NameExpr)
          {
            const Ty* t = static_cast<Expr*>(n)->ty;
            out.push_back(!t || !t->isKnown() ? nullptr : madeOfOwn(t) ? namesType : decidedType(t));
          }
        });
    return out;
  }

  // The nodes that a walk's declaration is made of: those of its declared type (declared), and the others (rest): walkDecisions.
  void walkRoots(const Decl* d, std::vector<Node*>& declared, std::vector<Node*>& rest);

  // What a class or an enumeration that a walk's nodes declare, in a function's body or in a lambda's, is made of, as that walk decided it:
  // its bases, its alignment, its members' types, initializers and values, and what the locals are that these name: a variable's type, a
  // constant's initializer, an alias's type, what a lambda holds. (A member function is compared as a walk's declaration is: decisionsOf.)
  class LocalMaking
  {
  public:
    explicit LocalMaking(const Decl* d)
    {
      if (d->kind == NodeKind::EnumDecl)
      {
        made(static_cast<const EnumDecl*>(d)->underlying);
        for (Decl* m : static_cast<const EnumDecl*>(d)->enumerators)
          made(m);
        return;
      }
      auto* c = static_cast<const ClassDecl*>(d);
      for (const ClassDecl::Base& b : c->bases)
        made(b.type);
      made(c->alignment);
      for (Decl* m : c->members)
        if (m->kind != NodeKind::FunctionDecl)
          made(m);
        else if (resultDeduced(static_cast<const FunctionDecl*>(m)))
          made(static_cast<const FunctionDecl*>(m)->body);
    }
    // (so what the nodes under the roots are made of, a member function's: localDecisions)
    explicit LocalMaking(const std::vector<Node*>& roots)
    {
      for (Node* root : roots)
      {
        made(root);
        of.push_back(nullptr);
      }
    }

    std::vector<const void*> of;

  private:
    static bool resultDeduced(const FunctionDecl* f)
    {
      bool found = false;
      for (Node* type : {f->returnType, f->trailingReturn})
        if (type)
          forEachNode(type, [&](Node* n) { found = found || n->kind == NodeKind::AutoType; });
      return found;
    }
    static bool inFunction(const Decl* d)
    {
      while (d && d->kind != NodeKind::FunctionDecl)
        d = d->parent;
      return d != nullptr;
    }

    void made(Node* root)
    {
      if (!root)
        return;
      const std::vector<const void*> decided = decisionsUnder({root});
      of.insert(of.end(), decided.begin(), decided.end());
      forEachNode(root, [&](Node* n)
      {
        const Decl* named = n->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(n)->resolved : n->kind == NodeKind::NamedType ? static_cast<NamedType*>(n)->resolved : nullptr;
        if (named && inFunction(named->parent) && seen.insert(named).second)
          local(named);
      });
    }
    void local(const Decl* d)
    {
      if (d->kind == NodeKind::UsingAliasDecl)
        return made(static_cast<const UsingAliasDecl*>(d)->type);
      if (d->kind != NodeKind::VariableDecl && d->kind != NodeKind::ParamDecl)
        return; // (another class or enumeration: compared by itself)
      typed(d->cachedType.load(std::memory_order_acquire));
      if (d->kind != NodeKind::VariableDecl)
        return;
      auto* v = static_cast<const VariableDecl*>(d);
      if (d->flags & DF_Typedef)
        return made(v->type);
      if (v->init && !v->structuredBindings.empty())
        typed(v->init->ty);
      if (v->init && ((d->flags & DF_Constexpr) || (v->type && v->type->kind == NodeKind::ConstType)))
        made(v->init);
    }
    void typed(const Ty* t)
    {
      of.push_back(t && t->isKnown() ? decidedType(t) : nullptr);
      held(t);
    }
    // A lambda's type is the one it was as long as its parameters and its result are, whatever it holds.
    void held(const Ty* t)
    {
      if (!t || !types.insert(t).second)
        return;
      if (t->kind == TyKind::Lambda && t->decl && t->decl->kind == NodeKind::ClassDecl && inFunction(t->decl->parent))
        if (LambdaExpr* l = static_cast<const ClassDecl*>(t->decl)->lambda)
          made(l->ofElement(t->value));
      held(t->inner);
      for (const Ty* a : t->args)
        held(a);
    }

    std::unordered_set<const Decl*> seen;
    std::unordered_set<const Ty*> types;
  };

  // The classes and enumerations that a walk's nodes declare, each with what it is made of. None of a template's walk: each instance has
  // its own, in its copy.
  std::vector<std::pair<const Decl*, std::vector<const void*>>> localTypes(const Decl* walk)
  {
    std::vector<std::pair<const Decl*, std::vector<const void*>>> out;
    for (const Decl* d = walk; d; d = d->parent)
      if (!d->templateParams.empty())
        return out;
    std::vector<Node*> roots, rest;
    walkRoots(walk, roots, rest);
    roots.insert(roots.end(), rest.begin(), rest.end());
    if (walk->kind == NodeKind::StaticAssertDecl)
      roots.push_back(static_cast<const StaticAssertDecl*>(walk)->cond);
    std::unordered_set<const Decl*> seen; // (a node may stand in two of the roots)
    for (Node* root : roots)
      if (root)
        forEachNode(root, [&](Node* n)
        {
          if ((n->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(n)->isDefinition) ||
              (n->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(n)->isDefinition && !static_cast<ClassDecl*>(n)->isClosure))
            if (auto* d = static_cast<const Decl*>(n); d != walk && seen.insert(d).second)
              out.push_back({d, LocalMaking(d).of});
        });
    return out;
  }

  // A walk's decisions (GlobalScope::Decisions): in the nodes its declaration's declared type is made from (an alias's or a
  // variable's type, a data member's width and alignment, a function's return and parameter types and its conditions, a template's
  // parameters and requires clause, the arguments a specialization's name gives, a class's bases and alignment, an enumeration's
  // values), and in the others: a function's body, its member initializers and default arguments, a variable's initializer. A
  // class's or an enumeration's members are walks of their own.
  void walkRoots(const Decl* d, std::vector<Node*>& typeNodes, std::vector<Node*>& restNodes)
  {
    typeNodes.assign(d->templateParams.begin(), d->templateParams.end());
    auto named = [&](const QualifiedName& name) // (`operator Held<decltype(limit)>()`, `struct Size<i32(sizeof(limit))>`)
    {
      for (const NamePart& part : name.parts)
      {
        typeNodes.push_back(part.convType);
        typeNodes.insert(typeNodes.end(), part.templateArgs.begin(), part.templateArgs.end());
      }
    };
    switch (d->kind)
    {
      case NodeKind::UsingAliasDecl: typeNodes.push_back(static_cast<const UsingAliasDecl*>(d)->type); break;
      case NodeKind::VariableDecl:
      {
        auto* v = static_cast<const VariableDecl*>(d);
        typeNodes.insert(typeNodes.end(), {v->type, v->requiresClause, v->bitfield, v->alignment});
        named(v->name);
        restNodes.push_back(v->init);
        break;
      }
      case NodeKind::FunctionDecl:
      {
        auto* f = static_cast<const FunctionDecl*>(d);
        typeNodes.insert(typeNodes.end(),
                         {f->returnType, f->trailingReturn, f->requiresClause, f->condition, f->explicitCondition, f->noexceptCondition, f->overrideCondition});
        named(f->name);
        for (Decl* p : f->params)
          if (p && p->kind == NodeKind::ParamDecl)
          {
            typeNodes.push_back(static_cast<ParamDecl*>(p)->type);
            restNodes.push_back(static_cast<ParamDecl*>(p)->defaultValue);
          }
        restNodes.push_back(f->body);
        for (const FunctionDecl::CtorInit& init : f->ctorInits)
          restNodes.insert(restNodes.end(), init.args.begin(), init.args.end());
        break;
      }
      case NodeKind::ClassDecl:
        for (const ClassDecl::Base& b : static_cast<const ClassDecl*>(d)->bases)
          typeNodes.push_back(b.type);
        typeNodes.insert(typeNodes.end(), {static_cast<const ClassDecl*>(d)->requiresClause, static_cast<const ClassDecl*>(d)->alignment});
        named(static_cast<const ClassDecl*>(d)->name);
        break;
      case NodeKind::EnumDecl:
        typeNodes.push_back(static_cast<const EnumDecl*>(d)->underlying);
        typeNodes.insert(typeNodes.end(), static_cast<const EnumDecl*>(d)->enumerators.begin(), static_cast<const EnumDecl*>(d)->enumerators.end());
        break;
      default: break;
    }
  }

  void walkDecisions(const Decl* d, std::vector<const void*>& declared, std::vector<const void*>& rest)
  {
    std::vector<Node*> typeNodes, restNodes;
    walkRoots(d, typeNodes, restNodes);
    auto under = [](const std::vector<Node*>& nodes)
    {
      std::vector<const void*> out;
      for (Node* n : nodes)
      {
        std::vector<const void*> one = decisionsUnder({n});
        out.insert(out.end(), one.begin(), one.end());
        out.push_back(nullptr); // (where one root's end)
      }
      return out;
    };
    declared = under(typeNodes);
    rest = under(restNodes);
  }

  // Those of a member function of a class that a walk's nodes declare, and what the locals are that it names: `return pick(LIMIT);` is
  // decided as before when LIMIT has another value.
  void localDecisions(const Decl* method, std::vector<const void*>& declared, std::vector<const void*>& rest)
  {
    std::vector<Node*> typeNodes, restNodes;
    walkRoots(method, typeNodes, restNodes);
    declared = LocalMaking(typeNodes).of;
    rest = LocalMaking(restNodes).of;
  }

  // Whether two types are one, but for classes that an edit took out and put in again under their names (moved within a file, given
  // another base: replaced says so of two): what read such a class's members or its size is found by that (USE_ClassMembers).
  bool sameButReplaced(const Ty* a, const Ty* b, const std::function<bool(const Decl*, const Decl*)>& replaced)
  {
    if (a == b)
      return true;
    if (!a || !b || a->kind != b->kind || a->bits != b->bits || a->isUnsigned != b->isUnsigned || a->isConst != b->isConst ||
        a->isVolatile != b->isVolatile || a->variadic != b->variadic || a->isExpansion != b->isExpansion || a->count != b->count ||
        a->value != b->value || a->args.size() != b->args.size())
      return false;
    if (a->decl != b->decl && !((a->kind == TyKind::Class || a->kind == TyKind::MemberPointer) && replaced(a->decl, b->decl)))
      return false;
    for (size_t i = 0; i < a->args.size(); ++i)
      if (!sameButReplaced(a->args[i], b->args[i], replaced))
        return false;
    return sameButReplaced(a->inner, b->inner, replaced);
  }

  // Whether a decision an old walk made (not null) is not the one made now: what read it without a lookup of its own read
  // another answer. (One the old walk did not make, a body grafted in since, no one read. But in the nodes of a declared type,
  // declared, it was the error of a name not found, which made the type unknown to whoever read it: until 2026-12-23
  // `i32 all[sizeof(limit())]` and `using Limits = Held<decltype(limit())>` kept the unknown type once limit was back, silently in the
  // array's case, spec kpp/server_name_in_a_declared_type_that_is_another_or_back_is_read_again.) A name of a type that is another
  // type's now, or none's, is followed by the declared types.
  bool decidedAnew(const std::vector<const void*>& before, const std::vector<const void*>& now, bool declared,
                   const std::function<bool(const Decl*, const Decl*)>& replaced)
  {
    auto decided = [](const void* d) { return d && d != namesType; };
    if (before.size() != now.size())
      return std::any_of(before.begin(), before.end(), decided);
    for (size_t i = 0; i < before.size(); ++i)
      if (before[i] != now[i] && (decided(before[i]) || (decided(now[i]) && (declared || before[i]))) &&
          !(typeDecided(before[i]) && typeDecided(now[i]) && sameButReplaced(typeDecided(before[i]), typeDecided(now[i]), replaced)))
        return true;
    return false;
  }

  // The object of an answer among those told of one lambda (Impl::ToldAnswer), made the first time.
  template<typename Told>
  const Told* toldIn(std::vector<std::unique_ptr<Told>>& answers, std::vector<const void*> answer)
  {
    for (const std::unique_ptr<Told>& a : answers)
      if (a->answer == answer)
        return a.get();
    answers.push_back(std::make_unique<Told>(std::move(answer)));
    return answers.back().get();
  }

  // An instance's copy that its check walked: a function's body, a variable's initializer, a generic lambda's call operator.
  template<typename Record>
  Node* instanceCopy(const Record* r)
  {
    return r->body ? static_cast<Node*>(r->body) : r->init ? static_cast<Node*>(r->init) : static_cast<Node*>(r->lambda);
  }
} // namespace

GlobalScope::Decisions GlobalScope::decisionsOf(const std::vector<const Decl*>& walks, const std::vector<const void*>& instances,
                                                const std::vector<const Decl*>& retyped)
{
  Decisions out;
  // The classes declared in a body that have a member whose declared type is made anew. There is nothing to compare it with, as it is forgotten
  // already, and what ran the body names neither the member nor the class: `struct Local { Amount n = 0; }; return i32(sizeof(Local));` in the
  // function of another file's `u8 bytes[measured()]` (spec kpp/server_class_in_a_function_s_body_with_a_member_of_another_type_now).
  std::unordered_set<const Node*> ofAnotherType;
  for (const Decl* v : retyped)
    if (impl->declaredInFunction(v))
      ofAnotherType.insert(v->parent);
  auto holdsOne = [&](Node* root)
  {
    bool found = false;
    if (root && !ofAnotherType.empty())
      forEachNode(root, [&](Node* n) { found = found || ofAnotherType.count(n); });
    return found;
  };
  std::unordered_set<const Decl*> seen;
  for (const Decl* d : walks)
  {
    if (!d || !seen.insert(d).second)
      continue;
    Decisions::Unit u;
    u.walk = d;
    walkDecisions(d, u.declared, u.rest);
    if (d->kind == NodeKind::EnumDecl)
      u.values = impl->ownValues(static_cast<const EnumDecl*>(d));
    if (!ofAnotherType.empty())
    {
      std::vector<Node*> roots, rest;
      walkRoots(d, roots, rest);
      u.retyped = std::any_of(rest.begin(), rest.end(), holdsOne);
    }
    // The classes and enumerations it declares, which keep their types as it is done again, and so what is kept of those: their layouts,
    // values and instances. (Until 2026-12-23 `struct Local { u8 bytes[sizeof(level)]; };` kept its size when an edit elsewhere gave
    // `auto level = made();` another type, SILENT, and so did what is made of a local alias, a base, an alignment, an enumerator's
    // value: spec kpp/server_local_class_follows_the_type_of_a_local_it_is_made_of.)
    u.locals = localTypes(d);
    impl->addOwnValues(u.locals);
    for (const auto& [type, made] : u.locals)
      for (Decl* m : type->kind == NodeKind::EnumDecl ? static_cast<const EnumDecl*>(type)->members : static_cast<const ClassDecl*>(type)->members)
        if (m->kind == NodeKind::FunctionDecl && !m->builtin)
        {
          Decisions::Unit method;
          method.walk = m;
          method.ran = static_cast<FunctionDecl*>(m)->body ? m : nullptr;
          method.ofLocal = true;
          method.retyped = holdsOne(static_cast<FunctionDecl*>(m)->body);
          localDecisions(m, method.declared, method.rest);
          if (walkDecided(method.declared) || walkDecided(method.rest))
            out.units.push_back(std::move(method));
        }
    std::erase_if(u.locals, [](const auto& local) { return !walkDecided(local.second); });
    // What the evaluator's runs record: a function's body (its definition's), and a constant's initializer, read through its
    // declared type (constValueOfDecl).
    if (d->kind == NodeKind::FunctionDecl && static_cast<const FunctionDecl*>(d)->body)
      u.ran = d;
    else if (d->kind == NodeKind::VariableDecl)
    {
      auto* v = static_cast<const VariableDecl*>(d);
      if (v->init && !(d->flags & DF_Typedef) && ((d->flags & DF_Constexpr) || (v->type && v->type->kind == NodeKind::ConstType)))
        u.ran = d;
    }
    out.units.push_back(std::move(u));
  }
  for (const void* r : instances)
  {
    auto* record = static_cast<const Impl::InstanceRecord*>(r);
    Node* copy = instanceCopy(record);
    if (!copy)
      continue;
    Decisions::Unit u;
    u.instance = r;
    u.ran = record->body; // (the old copy, which the runs before record: Impl::ranBody, constCallClosure)
    if (!record->body)
      u.ran = record->lambda;
    u.rest = decisionsUnder({copy});
    u.retyped = holdsOne(copy);
    out.units.push_back(std::move(u));
  }
  return out;
}

std::vector<const void*> GlobalScope::decisionsIn(Node* root) { return decisionsUnder({root}); }

void GlobalScope::Impl::eachRecord(const std::function<void(Dependencies&)>& fn)
{
  forEachParallel(std::size(declDependencies), [&](size_t i)
  {
    DeclDependencyShard& shard = declDependencies[i];
    std::lock_guard lock(shard.mutex);
    for (auto& [key, deps] : shard.map)
      fn(*deps);
  });
  {
    std::lock_guard lock(typeDependenciesMutex);
    const auto& owners = typeDependencyOwners;
    constexpr size_t chunks = 256;
    forEachParallel(chunks, [&](size_t c)
    {
      for (size_t k = owners.size() * c / chunks, end = owners.size() * (c + 1) / chunks; k < end; ++k)
        fn(*owners[k].second);
    });
  }
  forEachParallel(std::size(instanceShards), [&](size_t i)
  {
    InstanceShard& shard = instanceShards[i];
    std::lock_guard lock(shard.mutex);
    for (auto& [key, record] : shard.map)
      fn(record->deps);
  });
  forEachParallel(std::size(instShards), [&](size_t i)
  {
    InstShard& shard = instShards[i];
    std::lock_guard lock(shard.mutex);
    for (auto& [key, inst] : shard.classes)
      fn(inst->deps);
  });
  forEachParallel((instanceChecks.size() + 63) / 64, [&](size_t c)
  {
    for (size_t k = c * 64, end = std::min(instanceChecks.size(), k + 64); k < end; ++k)
      fn(instanceChecks[k]->deps);
  });
  std::lock_guard lock(relationScopesMutex);
  for (const Scope* s : relationScopes)
    fn(const_cast<Scope*>(s)->relationDeps);
}

void GlobalScope::Impl::tellSlots(const Ty* lambdaTy, std::vector<const void*> answer)
{
  const ToldAnswer* told = nullptr;
  {
    ToldShard& shard = toldShard(lambdaTy);
    std::lock_guard lock(shard.mutex);
    told = toldIn(shard.slots[lambdaTy], std::move(answer));
  }
  recordUse(USE_ClassMembers, told);
}

void GlobalScope::Impl::tellEnvironment(const LambdaEnv& env)
{
  if (!recordingDependencies || !recordingInto || !env.type)
    return;
  const ToldAnswer* told = nullptr;
  {
    ToldShard& shard = toldShard(env.type);
    std::lock_guard lock(shard.mutex);
    told = toldIn(shard.environments[env.type], env.answers);
  }
  recordUse(USE_ClassMembers, told);
}

// What the walk around the generic lambda l gave the locals that it names, as every walk of the same text gives it again: the type of one
// that the walk typed (`auto level = made();`), and what it decided in a constant's initializer, which an instance of the call operator may
// evaluate. known: every one has a type (an error of the walk leaves one without).
std::vector<const void*> GlobalScope::Impl::environmentAnswers(const LocalStack& locals, LambdaExpr* l, bool& known)
{
  known = true;
  std::unordered_set<uint32_t> named;
  auto name = [&](Node* n)
  {
    const QualifiedName* q = n->kind == NodeKind::NameExpr ? &static_cast<NameExpr*>(n)->name : n->kind == NodeKind::NamedType ? &static_cast<NamedType*>(n)->name : nullptr;
    if (q && !q->empty())
      named.insert(q->parts[0].symbol);
  };
  forEachNode(l, name);
  for (const LambdaCapture& c : l->captures)
    named.insert(c.symbol);
  std::unordered_set<uint32_t> aliases; // (those of the walk, of which a local of a written type may be made)
  for (const LocalStack::Item& item : locals.items)
    if (item.decl && item.decl->kind == NodeKind::UsingAliasDecl && memberTypeFromWalk(item.decl, aliases))
      aliases.insert(item.symbol);
  std::vector<const void*> out;
  auto typed = [&](const Ty* t)
  {
    known = known && t && t->isKnown();
    out.push_back(t);
  };
  for (size_t i = locals.items.size(); i-- > 0;) // (a constant's initializer names what is declared before it)
  {
    const LocalStack::Item& item = locals.items[i];
    Decl* d = item.decl;
    if (!d || !named.count(item.symbol) || (d->kind != NodeKind::VariableDecl && d->kind != NodeKind::ParamDecl && d->kind != NodeKind::UsingAliasDecl))
      continue;
    if (!declaredInFunction(d))
      continue; // (what a using-declaration brings in: found by its name)
    if (d->kind == NodeKind::UsingAliasDecl) // (its type is kept nowhere: what it is made of)
    {
      Type* type = static_cast<UsingAliasDecl*>(d)->type;
      forEachNode(type, [&](Node* n)
      {
        name(n);
        if (n->kind == NodeKind::DecltypeType)
          if (Expr* e = static_cast<DecltypeType*>(n)->expr; !e || !e->ty || !e->ty->isKnown())
            known = false;
      });
      out.push_back(reinterpret_cast<const void*>(uintptr_t(item.symbol) << 1 | 1));
      const std::vector<const void*> decided = decisionsUnder({type}, &locals);
      out.insert(out.end(), decided.begin(), decided.end());
      continue;
    }
    auto* v = d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d) : nullptr;
    const bool ofWalk = d->kind == NodeKind::ParamDecl ? typedByAWalk(static_cast<ParamDecl*>(d)->type) : memberTypeFromWalk(d, aliases);
    out.push_back(reinterpret_cast<const void*>(uintptr_t(item.symbol) << 1 | 1));
    if (item.type || ofWalk)
      typed(item.type ? item.type : d->cachedType.load(std::memory_order_acquire));
    if (!v)
      continue;
    for (Expr* b : v->structuredBindings)
      if (b && b->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(b)->name.empty() && static_cast<NameExpr*>(b)->name.last().symbol == item.symbol)
        typed(b->ty);
    if (v->init && !(v->flags & DF_Typedef) && ((v->flags & DF_Constexpr) || (v->type && v->type->kind == NodeKind::ConstType)))
    {
      forEachNode(v->init, name);
      const std::vector<const void*> decided = decisionsUnder({v->init}, &locals);
      out.insert(out.end(), decided.begin(), decided.end());
    }
  }
  return out;
}

void GlobalScope::Impl::toldStand(DecidedAnew& anew)
{
  std::vector<const Ty*> walked;
  {
    std::lock_guard lock(lambdasWalkedMutex);
    walked.swap(lambdasWalked);
  }
  std::sort(walked.begin(), walked.end());
  walked.erase(std::unique(walked.begin(), walked.end()), walked.end());
  std::mutex staleMutex;
  std::unordered_map<const void*, const Ty*> stale; // what was told and is another now, and the lambda's type
  bool closuresChanged = false;
  forEachParallel(walked.size(), [&](size_t i)
  {
    const Ty* t = walked[i];
    ToldShard& shard = toldShard(t);
    auto compare = [&](std::unordered_map<const Ty*, std::vector<std::unique_ptr<ToldAnswer>>>& answers, const std::vector<const void*>& now)
    {
      std::lock_guard lock(shard.mutex);
      if (auto it = answers.find(t); it != answers.end())
        for (std::unique_ptr<ToldAnswer>& a : it->second)
          if (a->answer != now)
          {
            {
              std::lock_guard l(staleMutex);
              stale.emplace(a.get(), t);
              closuresChanged = closuresChanged || &answers == &shard.slots;
            }
            shard.forgotten.push_back(std::move(a)); // (held by nothing once this build is done: found below, or forgotten)
          }
      if (auto it = answers.find(t); it != answers.end())
        std::erase_if(it->second, [](const std::unique_ptr<ToldAnswer>& a) { return !a; });
    };
    bool slots = false, environment = false;
    {
      std::lock_guard lock(shard.mutex);
      slots = shard.slots.count(t) != 0;
      environment = shard.environments.count(t) != 0;
    }
    // (What a walk with an error cannot tell is not compared: the error's correction walks it again, and tells it.)
    if (slots)
      if (const std::optional<std::vector<ClosureSlot>> now = slotsOfClosure(t))
        compare(shard.slots, slotsTold(now));
    if (environment)
    {
      std::vector<const void*> now;
      bool known = false;
      {
        std::lock_guard lock(lambdaEnvMutex);
        if (auto it = lambdaEnvs.find(t); it != lambdaEnvs.end())
        {
          now = it->second.answers;
          known = it->second.answersKnown;
        }
      }
      if (known)
        compare(shard.environments, now);
    }
  });
  if (stale.empty())
    return;
  // Who holds one: a unit that was not walked again, or was checked again before the walk that tells another.
  std::mutex foundMutex;
  const Decl* found = nullptr;
  eachRecord([&](Dependencies& d)
  {
    std::lock_guard lock(d.mutex);
    for (auto [kind, what] : d.list.uses())
      if (auto it = kind == USE_ClassMembers ? stale.find(what) : stale.end(); it != stale.end())
      {
        std::lock_guard l(foundMutex);
        if (const Decl* closure = it->second->decl; !found || programOrder(closure) < programOrder(found))
          found = closure;
      }
  });
  if (!found)
  {
    forgetCachedAnswers([&](const CollectedUse& u)
                        { return (u.first == USE_ClassMembers && stale.count(u.second)) || (u.first == USE_MeasuredLayout && closuresChanged); });
    return;
  }
  for (const auto& [told, lambdaTy] : stale)
    anew.told.push_back(told);
  if (anew.why.empty())
    anew.why = locationOf(found->file, found->token) + ": what this lambda holds, or a local that a generic one names, is of another type now, and an instance or a constant was made for the old one";
}

std::string GlobalScope::walkNamed(const Decl* d)
{
  std::string name;
  if (d->kind == NodeKind::UsingAliasDecl && static_cast<const UsingAliasDecl*>(d)->name != UINT32_MAX)
  {
    if (d->parent && (d->parent->kind == NodeKind::ClassDecl || d->parent->kind == NodeKind::NamespaceDecl))
      name = writtenName(d->parent) + "::";
    name += impl->symbols.name(static_cast<const UsingAliasDecl*>(d)->name);
  }
  else
    name = writtenName(const_cast<Decl*>(d));
  return Impl::locationOf(d->file, d->token) + ": the walk of " + name;
}

void GlobalScope::typesStand(const std::vector<const Decl*>& typedByWalk, const std::vector<const Ty*>& before, DecidedAnew& anew)
{
  const Decl* first = nullptr;
  for (size_t n = 0; n < typedByWalk.size(); ++n)
    if (const Decl* d = typedByWalk[n]; typeOfDecl(const_cast<Decl*>(d)) != before[n])
    {
      anew.typed.push_back({d, before[n]});
      if (!first || programOrder(d) < programOrder(first))
        first = d;
    }
  if (first && anew.why.empty())
    anew.why = walkNamed(first) + " gave it another type (decltype, auto)";
}

// The values of the enumerators, as the last walk found them, among what the local enumerations are made of: none, or two numbers (told
// from a node's address, as decidedAnswer's) for each one written.
void GlobalScope::Impl::addOwnValues(std::vector<std::pair<const Decl*, std::vector<const void*>>>& locals)
{
  for (auto& [type, made] : locals)
    if (type->kind == NodeKind::EnumDecl)
    {
      std::lock_guard lock(ownEnumeratorsMutex);
      for (const Decl* en : static_cast<const EnumDecl*>(type)->enumerators)
        if (auto it = ownEnumerators.find(en); it != ownEnumerators.end() && it->second)
          for (uint64_t half : {uint64_t(*it->second) >> 32, uint64_t(*it->second) & UINT32_MAX})
            made.push_back(reinterpret_cast<const void*>(uintptr_t(half << 3 | 4)));
        else
          made.push_back(nullptr);
    }
}

auto GlobalScope::Impl::ownValues(const EnumDecl* e) -> std::vector<std::pair<const Decl*, std::optional<int64_t>>>
{
  std::vector<std::pair<const Decl*, std::optional<int64_t>>> out;
  std::lock_guard lock(ownEnumeratorsMutex);
  for (const Decl* en : e->enumerators)
    if (auto it = ownEnumerators.find(en); it != ownEnumerators.end())
      out.push_back({en, it->second});
  return out;
}

bool GlobalScope::decisionsStand(const Decisions& before, DecidedAnew& anew, std::string& why)
{
  const std::function<bool(const Decl*, const Decl*)> replaced = [&](const Decl* a, const Decl* b)
  {
    return a && b && a->kind == NodeKind::ClassDecl && b->kind == NodeKind::ClassDecl &&
           qualifiedName(const_cast<Decl*>(a)) == qualifiedName(const_cast<Decl*>(b));
  };
  const std::function<bool(const Decl*, const Decl*)> neither = [](const Decl*, const Decl*) { return false; };
  const Decl* localAnew = nullptr; // a class or an enumeration that a walk declares, made of something else now
  for (const Decisions::Unit& u : before.units)
  {
    if (u.locals.empty())
      continue;
    std::unordered_map<const Decl*, std::vector<const void*>> now;
    auto locals = localTypes(u.walk);
    impl->addOwnValues(locals);
    for (auto& [type, made] : locals)
      now.emplace(type, std::move(made));
    for (const auto& [type, made] : u.locals)
      if (auto it = now.find(type); it == now.end() || decidedAnew(made, it->second, true, neither))
        if (!localAnew || programOrder(type) < programOrder(localAnew))
          localAnew = type;
  }
  if (localAnew)
  {
    why = Impl::locationOf(localAnew->file, localAnew->token) + ": this class or enumeration, declared in a body, is made of a type or a value that is another now";
    return false;
  }
  // An enumerator that has another value now, as what its value reads changed, and the ones after it that count on from it: who reads them is
  // told in a further round, as if the edit had written them. (Until 2026-12-30 a build from scratch; and where the edit wrote others of the same
  // enumeration, their readers kept the values they had, SILENT: `Least = LIMIT`, once one edit gave LIMIT another value and the enumeration an
  // enumerator at its end: spec kpp/server_enumerator_s_value_that_reads_a_change_beside_an_edit_of_its_enumeration.)
  const Decl* valueAnew = nullptr;
  for (const Decisions::Unit& u : before.units)
    if (!u.values.empty())
    {
      auto* e = static_cast<const EnumDecl*>(u.walk);
      const auto found = impl->ownValues(e);
      const std::unordered_map<const Decl*, std::optional<int64_t>> now(found.begin(), found.end());
      std::unordered_set<const Decl*> others;
      for (const auto& [en, value] : u.values)
        if (auto it = now.find(en); it == now.end() || it->second != value)
          others.insert(en);
      bool another = false;
      for (const Decl* en : others.empty() ? Span<Decl*>{} : e->enumerators)
        if (en->kind == NodeKind::EnumeratorDecl)
        {
          another = others.count(en) || (another && !static_cast<const EnumeratorDecl*>(en)->value);
          if (!another)
            continue;
          anew.enumerators.push_back(en);
          if (!valueAnew || programOrder(en) < programOrder(valueAnew))
            valueAnew = en;
        }
    }
  if (valueAnew && anew.why.empty())
    anew.why = Impl::locationOf(valueAnew->file, valueAnew->token) + ": the enumerator " + writtenName(valueAnew->parent) +
               "::" + std::string(impl->symbols.name(static_cast<const EnumeratorDecl*>(valueAnew)->name)) + " has another value now";
  // A declared type that read a decision made anew: what its readers have may be the old one's (a type its readers' walks
  // got before the declaration's walk was done again, or kept when no name it recorded changed). Not a variable's that its walk gives,
  // which is compared with the one it had (typesStand).
  auto comparedByType = [](const Decl* d) { return d->kind == NodeKind::VariableDecl && typeFromWalk(d) && d->templateParams.empty() && !writtenForArguments(d); };
  const Decl* declaredAnew = nullptr;
  std::unordered_map<const void*, const Decl*> ran; // a body or a constant whose decisions changed -> its walk's declaration
  for (const Decisions::Unit& u : before.units)
  {
    std::vector<const void*> declared, rest;
    if (u.walk)
      (u.ofLocal ? localDecisions : walkDecisions)(u.walk, declared, rest);
    else if (Node* copy = instanceCopy(static_cast<const Impl::InstanceRecord*>(u.instance)))
      rest = decisionsUnder({copy});
    // (an enumeration's enumerators are compared by their values, above)
    if (u.walk && u.walk->kind != NodeKind::EnumDecl && decidedAnew(u.declared, declared, true, replaced) && !comparedByType(u.walk))
    {
      if (impl->declaredInFunction(u.walk)) // (a member function of a class that a walk declares)
      {
        if (!localAnew || programOrder(u.walk) < programOrder(localAnew))
          localAnew = u.walk;
        continue;
      }
      anew.declared.push_back(u.walk);
      if (!declaredAnew || programOrder(u.walk) < programOrder(declaredAnew))
        declaredAnew = u.walk;
    }
    if (u.ran && (u.retyped || decidedAnew(u.rest, rest, false, replaced)))
      ran.emplace(u.ran, u.walk ? u.walk : static_cast<const Impl::InstanceRecord*>(u.instance)->of);
  }
  impl->addOlderCopies(ran);
  // The instances' copies as they are now too, for the units that ran one and are none of these: a walk done again only because another in its
  // file read the change has the new answer, and its code the old one's. Until 2026-12-30 not looked for, SILENT: `if constexpr (keeps<Item>())`
  // below an Item that the edit gave what keeps<Item> asks for (spec kpp/server_function_beside_the_edit_follows_what_an_instance_decides).
  std::unordered_map<const void*, const Decl*> ranNow;
  std::unordered_set<const Dependencies*> followed;
  if (!ran.empty())
    for (const Decisions::Unit& u : before.units)
    {
      auto* r = static_cast<const Impl::InstanceRecord*>(u.instance);
      if (r || !u.ofLocal) // (a local class's function is of the walk of the function around it)
        followed.insert(r ? &r->deps : impl->dependenciesOf(u.walk, Impl::UNIT_Walk));
      const Node* now = !r || !u.ran || !ran.count(u.ran) ? nullptr : r->body ? static_cast<const Node*>(r->body) : static_cast<const Node*>(r->lambda);
      if (now && now != u.ran)
        ranNow.emplace(now, r->of);
    }
  if (!ranNow.empty())
  {
    std::lock_guard made(impl->rewalkMadeMutex);
    for (const Impl::InstanceRecord* r : impl->rewalkRecords) // (what they made is new)
      followed.insert(&r->deps);
  }
  if (localAnew)
  {
    why = Impl::locationOf(localAnew->file, localAnew->token) + ": this member function of a class declared in a body has another declared type now";
    return false;
  }
  if (declaredAnew && anew.why.empty())
    anew.why = walkNamed(declaredAnew) + " decided anew what its declared type evaluates (a name in an array bound or a constant template argument)";
  if (ran.empty())
    return true;
  // Who ran one of them (or read the constant): a walk, a declared type, an instance, a class instance or a scope's relations,
  // as their records say (scanned in parallel, by shard), or a run outside any unit. What it holds may be the old decisions'
  // answer: it may have run before the body's walk was done again, or have been kept.
  std::mutex foundMutex;
  const Decl* found = nullptr;
  std::atomic<bool> read{false};
  uint32_t wanted = 0;
  for (const auto& [what, walk] : ran)
    wanted |= Dependencies::bitOf(USE_RanBody, what) | Dependencies::bitOf(USE_DeclaredType, what);
  for (const auto& [what, walk] : ranNow)
    wanted |= Dependencies::bitOf(USE_RanBody, what);
  auto runs = [&](Dependencies& d)
  {
    if (!d.mayHold(wanted))
      return;
    std::lock_guard lock(d.mutex);
    for (auto [kind, what] : d.list.uses())
    {
      auto it = kind == USE_RanBody || kind == USE_DeclaredType ? ran.find(what) : ran.end();
      const Decl* walk = nullptr;
      // (a declared type's use reads a constant's value: a function's is its callers' typing, no run)
      if (it != ran.end() && (kind == USE_RanBody || static_cast<const Decl*>(it->first)->kind == NodeKind::VariableDecl))
        walk = it->second;
      else if (auto now = kind == USE_RanBody ? ranNow.find(what) : ranNow.end(); now != ranNow.end() && !followed.count(&d))
        walk = now->second;
      if (!walk)
        continue;
      std::lock_guard l(foundMutex);
      if (!found || programOrder(walk) < programOrder(found))
        found = walk;
      read = true;
    }
  };
  impl->eachRecord(runs);
  {
    std::lock_guard lock(impl->ranOutsideMutex);
    for (auto& [what, walk] : ran)
      if (impl->ranOutside.count(static_cast<const Node*>(what)) && (!found || programOrder(walk) < programOrder(found)))
      {
        found = walk;
        read = true;
      }
  }
  if (!read)
    return true;
  for (const auto& [what, walk] : ran)
    anew.ran.push_back(static_cast<const Node*>(what));
  for (const auto& [what, walk] : ranNow)
    anew.ranNow.push_back(static_cast<const Node*>(what));
  anew.followed.insert(followed.begin(), followed.end());
  if (anew.why.empty())
    anew.why = (found ? walkNamed(found) : std::string("a walk")) + " decided anew what the compile-time evaluator ran of it";
  return true;
}

GlobalScope::InstantiationStats GlobalScope::rewalkCounts() const
{
  InstantiationStats out{};
  std::lock_guard made(impl->rewalkMadeMutex);
  for (const Impl::Instantiation* c : impl->rewalkClasses)
    out.classes += c->counted;
  for (const Impl::InstanceRecord* r : impl->rewalkRecords)
  {
    out.bodies += (r->counted & 1) != 0;
    out.functions += (r->counted & 2) != 0;
  }
  return out;
}

bool GlobalScope::hasClassInstance(const Ty* classTy) const
{
  Impl::InstShard& shard = impl->instShards[(reinterpret_cast<uintptr_t>(classTy) >> 4) % Impl::instShardCount];
  std::lock_guard lock(shard.mutex);
  return shard.classes.count(classTy) != 0;
}

namespace
{
  // Whether t is a lambda's closure type (one an edit's replaced body takes out with its lambda).
  bool isClosureType(const Ty* t)
  {
    return t->kind == TyKind::Lambda && t->decl && t->decl->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(t->decl)->lambda;
  }
}

// What instances name (GlobalScope::Impl::indexAskers): a generic lambda's call operator its closure, a member function its class
// instance, and the closures its arguments, its `this` and its closure's type name (once its check has started, recheck:
// noteInstanceChecked). One for each thread, with its own answers of which types name a closure.
struct GlobalScope::Impl::InstanceNames
{
  bool namesClosure(const Ty* t)
  {
    if (!t)
      return false;
    if (auto known = named.find(t); known != named.end())
      return known->second;
    named[t] = false;
    bool found = isClosureType(t) || namesClosure(t->inner);
    for (const Ty* a : t->args)
      found = found || namesClosure(a);
    return named[t] = found;
  }

  void closuresOf(const Ty* t, std::vector<const Decl*>& out)
  {
    if (!namesClosure(t))
      return;
    std::vector<const Ty*> pending{t};
    std::unordered_set<const Ty*> seen;
    while (!pending.empty())
    {
      const Ty* u = pending.back();
      pending.pop_back();
      if (!namesClosure(u) || !seen.insert(u).second)
        continue;
      if (isClosureType(u))
        out.push_back(u->decl);
      pending.push_back(u->inner);
      for (const Ty* a : u->args)
        pending.push_back(a);
    }
  }

  void of(const void* instance, uint8_t kind, TypeTable& types)
  {
    std::vector<const Decl*> found;
    if (kind == USE_ClassInstance)
      closuresOf(static_cast<const Instantiation*>(instance)->classTy, found);
    else
    {
      const InstanceRecord* r = static_cast<const InstanceRecord*>(instance);
      if (r->of && r->of->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(r->of)->lambda)
        found.push_back(r->of);
      if (const InstanceRecord::Recheck* c = r->recheck.get())
      {
        closuresOf(c->thisType, found);
        closuresOf(c->lambdaTy, found);
        for (const Subst::Pair& p : c->subst.pairs)
          closuresOf(p.type, found);
        if (c->task)
          for (const Subst::Pair& p : c->task->full.pairs)
            closuresOf(p.type, found);
        if (c->member && c->thisType && c->thisType->kind == TyKind::Pointer)
          members.push_back({types.unqualified(c->thisType->inner), instance});
      }
    }
    std::sort(found.begin(), found.end());
    found.erase(std::unique(found.begin(), found.end()), found.end());
    for (const Decl* c : found)
      closures.push_back({c, instance});
  }

  std::unordered_map<const Ty*, bool> named;
  std::vector<std::pair<const Decl*, const void*>> closures; // (a lambda's class, an instance made for its closure)
  std::vector<std::pair<const Ty*, const void*>> members;    // (a class instance, an instance of a member function of it)
};

// The index of who asks for each instance (InstanceAskers), made at the first call that needs it from every root's and live
// instance's requests, with every live instance and what each names (closureUsers, memberUsers); after that, what the instances
// made or checked since name (madeSinceNoted: an instance's check sets what its arguments are, Walker's noteInstanceChecked).
// Without a number of its own (255 GlobalScopes alive) a program makes it anew in each call (forgetAskers after it).
void GlobalScope::Impl::indexAskers()
{
  auto take = [&](InstanceNames& names)
  {
    for (auto& [c, instance] : names.closures)
    {
      closureUsers[c].push_back(instance);
      closuresByFile[c->file].insert(c);
    }
    for (auto& [t, instance] : names.members)
      memberUsers[t].push_back(instance);
  };
  if (askers)
  {
    std::lock_guard lock(liveMutex);
    std::vector<const void*> made = std::move(madeSinceNoted);
    madeSinceNoted.clear();
    std::sort(made.begin(), made.end());
    made.erase(std::unique(made.begin(), made.end()), made.end());
    InstanceNames names;
    for (const void* instance : made)
      if (auto it = live.find(instance); it != live.end())
        names.of(instance, it->second.kind, types);
    take(names);
    return;
  }
  auto index = std::make_unique<InstanceAskers>();
  {
    std::lock_guard lock(liveMutex);
    size_t count = 0;
    for (InstanceShard& shard : instanceShards)
      count += shard.map.size();
    for (InstShard& shard : instShards)
      count += shard.classes.size();
    live.reserve(count);
    liveByUnit.reserve(count);
    for (InstanceShard& shard : instanceShards)
    {
      std::lock_guard l(shard.mutex);
      for (auto& [key, r] : shard.map)
      {
        live[r.get()] = LiveInstance{USE_Instance, &r->deps};
        liveByUnit[&r->deps] = r.get();
      }
    }
    for (InstShard& shard : instShards)
    {
      std::lock_guard l(shard.mutex);
      for (auto& [classTy, inst] : shard.classes)
      {
        live[inst.get()] = LiveInstance{USE_ClassInstance, &inst->deps};
        liveByUnit[&inst->deps] = inst.get();
      }
    }
    std::vector<std::pair<const void*, uint8_t>> all;
    all.reserve(live.size());
    for (auto& [instance, l] : live)
      all.push_back({instance, l.kind});
    const size_t chunk = 16384, chunks = (all.size() + chunk - 1) / chunk;
    std::vector<InstanceNames> parts(chunks);
    forEachParallel(chunks, [&](size_t c)
    {
      for (size_t n = c * chunk; n < std::min(all.size(), (c + 1) * chunk); ++n)
        parts[c].of(all[n].first, all[n].second, types);
    });
    for (InstanceNames& part : parts)
      take(part);
  }
  // Every root's requests and every live instance's, by the target's shard of the index (each thread its own shards).
  std::vector<Dependencies*> units;
  for (DeclDependencyShard& shard : declDependencies)
  {
    std::lock_guard lock(shard.mutex);
    for (auto& [key, deps] : shard.map)
      units.push_back(deps.get());
  }
  {
    std::lock_guard lock(typeDependenciesMutex);
    for (auto& deps : typeDependencies)
      units.push_back(deps.get());
  }
  for (auto& [instance, l] : live)
    units.push_back(l.deps);
  // (each chunk of units sorts its requests by the index's shard, and each shard takes its parts in the chunks' order)
  const size_t chunk = 8192, chunks = (units.size() + chunk - 1) / chunk;
  struct Request
  {
    const void* target;
    Dependencies* unit;
    uint8_t kind;
  };
  std::vector<std::vector<std::vector<Request>>> parts(chunks);
  forEachParallel(chunks, [&](size_t c)
  {
    std::vector<std::vector<Request>>& mine = parts[c];
    mine.resize(std::size(index->shards));
    for (size_t n = c * chunk; n < std::min(units.size(), (c + 1) * chunk); ++n)
    {
      Dependencies* unit = units[n];
      std::lock_guard l(unit->mutex);
      for (auto [kind, what] : unit->list.uses())
        if (kind == USE_Instance || kind == USE_ClassInstance)
          mine[&index->shardOf(what) - index->shards].push_back(Request{what, unit, kind});
    }
  });
  forEachParallel(std::size(index->shards), [&](size_t s)
  {
    InstanceAskers::Shard& shard = index->shards[s];
    for (std::vector<std::vector<Request>>& part : parts)
      for (const Request& r : part[s])
      {
        InstanceAskers::Askers& a = shard.map[r.target];
        a.kind = r.kind;
        if (a.units.empty() || a.units.back() != r.unit)
          a.units.push_back(r.unit);
      }
  });
  askers = std::move(index);
  if (program)
    instanceAskers[program].store(askers.get(), std::memory_order_release);
}

void GlobalScope::Impl::forgetAskers()
{
  askers.reset();
  std::lock_guard lock(liveMutex);
  live.clear();
  liveByUnit.clear();
  madeSinceNoted.clear();
  closureUsers.clear();
  closuresByFile.clear();
  memberUsers.clear();
  forgottenUnits.clear();
}

// Takes the instances in drop, which codegen alone asked for (late), out of the table, with the ones whose checks used one of them (added
// to drop), and what was made of them: codegen asks for them again and they are made anew, as in a build from scratch.
void GlobalScope::Impl::takeOutLate(std::unordered_set<InstanceRecord*>& drop)
{
  if (drop.empty())
    return;
  // The late instances whose checks used a dropped one, transitively (only late ones can: an instance of the resolve that used a
  // late one would be late itself).
  indexAskers();
  std::vector<InstanceRecord*> pending(drop.begin(), drop.end());
  while (!pending.empty())
  {
    InstanceRecord* r = pending.back();
    pending.pop_back();
    for (InstanceRecord* u : functionInstancesAsking(r))
      if (u->late && drop.insert(u).second)
        pending.push_back(u);
  }
  if (!program)
    forgetAskers();
  std::unordered_set<const void*> units, records, bodies;
  for (InstanceRecord* r : drop)
  {
    takeOutInstance(r);
    units.insert(&r->deps);
    records.insert(r);
    bodies.insert({static_cast<const void*>(r->body), static_cast<const void*>(r->of)});
    if (r->recheck)
      bodies.insert(static_cast<const void*>(r->recheck->source));
  }
  bodies.erase(nullptr);
  // (what their checks reported goes too: the one made again reports what it finds. Until 2026-12-22 an error in a generic lambda that
  // only a static member's initializer calls stayed once it was corrected; spec kpp/server_error_in_a_lambda_that_only_codegen_typed)
  forgetErrorsOf(units);
  {
    // (and the static_asserts their copies failed, which count once the copy is emitted: the new copies check theirs)
    std::lock_guard lock(checkerErrorsMutex);
    for (const InstanceRecord* r : drop)
    {
      if (r->body)
      {
        instanceAssertErrors.erase(r->body);
        instanceNameErrors.erase(r->body);
        instanceWarnings.erase(r->body);
        forgetDefaultErrors(r->body);
      }
      if (r->lambda)
        instanceLambdaErrors.erase(r->lambda);
      forgetInitializerChecks(r);
      forgetConstRuns(r);
    }
  }
  // (and the answers kept of evaluations that ran them, a static member's value: codegen evaluates it again, which asks for the instance
  // and checks it as it is now. Until 2026-12-22 a static_assert that an edit made fail in a function which only a static member's
  // constant runs was no error in the server's build; spec kpp/server_error_in_an_instance_that_only_a_constant_runs)
  forgetCachedAnswers([&](const CollectedUse& u)
                      { return (u.first == USE_RanBody && bodies.count(u.second)) || (u.first == USE_Instance && records.count(u.second)); });
  std::lock_guard lock(instanceStatsMutex);
  std::erase_if(instanceContributions, [&](const InstanceContribution& c) { return records.count(c.owner) != 0; });
}

// The function instances in the table that ask for instance now (InstanceAskers).
auto GlobalScope::Impl::functionInstancesAsking(const void* instance) -> std::vector<InstanceRecord*>
{
  std::vector<InstanceRecord*> asking;
  InstanceAskers::Shard& shard = askers->shardOf(instance);
  std::lock_guard lock(shard.mutex);
  if (auto it = shard.map.find(instance); it != shard.map.end())
    for (Dependencies* unit : it->second.units)
      if (auto owner = liveByUnit.find(unit); owner != liveByUnit.end() && live.at(owner->second).kind == USE_Instance && unit->asksFor(it->second.kind, instance))
        asking.push_back(static_cast<InstanceRecord*>(const_cast<void*>(owner->second)));
  return asking;
}

// Whether a root or an instance in the tables, whatever asks for that one, asks for instance now (InstanceAskers).
bool GlobalScope::Impl::askedByAny(const void* instance)
{
  InstanceAskers::Shard& shard = askers->shardOf(instance);
  std::lock_guard lock(shard.mutex);
  auto it = shard.map.find(instance);
  return it != shard.map.end() && std::any_of(it->second.units.begin(), it->second.units.end(), [&](Dependencies* unit)
  {
    return (unit->root || liveByUnit.count(unit)) && unit->asksFor(it->second.kind, instance);
  });
}

bool GlobalScope::Impl::classAskedFromARoot(const Ty* cls, std::unordered_map<const void*, bool>& known)
{
  const void* instance = nullptr;
  {
    InstShard& shard = instShards[(reinterpret_cast<uintptr_t>(cls) >> 4) % instShardCount];
    std::lock_guard lock(shard.mutex);
    if (auto it = shard.classes.find(cls); it != shard.classes.end())
      instance = it->second.get();
  }
  return instance && askedFromARoot(instance, known);
}

// Whether a root (a walk, a declared type) asks for instance, itself or through live instances that ask for one another: its askers
// followed back (InstanceAskers), each as it asks now. known: the answers found, also for the instances the search went through
// when it found no root (none of them leads to one).
bool GlobalScope::Impl::askedFromARoot(const void* instance, std::unordered_map<const void*, bool>& known)
{
  if (auto it = known.find(instance); it != known.end())
    return it->second;
  std::vector<const void*> visited{instance};
  std::unordered_set<const void*> seen{instance};
  bool reached = false;
  for (size_t next = 0; next < visited.size() && !reached; ++next)
  {
    const void* target = visited[next];
    if (auto it = known.find(target); it != known.end())
    {
      reached = it->second;
      continue;
    }
    InstanceAskers::Shard& shard = askers->shardOf(target);
    std::lock_guard lock(shard.mutex);
    auto it = shard.map.find(target);
    if (it == shard.map.end())
      continue;
    InstanceAskers::Askers& a = it->second;
    // Each asker as it asks now: one that no longer asks for it (a walk done again, a record taken) goes, once all are looked at.
    std::vector<Dependencies*> still;
    for (Dependencies* unit : a.units)
    {
      ++askersLookedAt;
      if (!unit->asksFor(a.kind, target))
        continue;
      if (unit->root)
      {
        reached = true;
        break;
      }
      still.push_back(unit);
      if (auto owner = liveByUnit.find(unit); owner != liveByUnit.end() && seen.insert(owner->second).second)
        visited.push_back(owner->second);
    }
    if (!reached)
    {
      std::sort(still.begin(), still.end());
      still.erase(std::unique(still.begin(), still.end()), still.end());
      a.units = std::move(still);
      a.pruned = uint32_t(a.units.size());
    }
  }
  if (reached)
    known[instance] = true;
  else
    for (const void* v : visited)
      known[v] = false;
  return reached;
}

void GlobalScope::dropUnusedInstances(const std::vector<const void*>& instances, const std::vector<const ParsedFile*>& files,
                                      bool closuresGone, InstantiationStats& dropped, std::vector<const Decl*>& templates,
                                      std::vector<const Ty*>& droppedClasses, const std::vector<const void*>& ofRemoved,
                                      const std::unordered_set<const Node*>& oldCopies)
{
  // The instances the old walks asked for that no one asks for now, and what only they asked for: a build from scratch never
  // makes them. The candidates are those and what they asked for, through the live instances; each is used when a root (a walk,
  // the files' new ones too, or a declaration's typing) asks for it, itself or through live instances: its askers are followed
  // back (askedFromARoot, the index of instances' askers), not every unit's requests forward from every root (all the files at
  // once: what one file's old walks asked for that another's asks for now stays, what neither asks for goes, as one file after
  // another would leave it).
  auto isInstance = [](uint8_t kind) { return kind == USE_Instance || kind == USE_ClassInstance; };
  impl->askersLookedAt = 0;
  impl->instancesTakenOut = 0;
  // (A declaration's typing whose declaration its file no longer has, a local of a body replaced by
  // its edit, is no root: what it asked for is the old body's.)
  std::unordered_set<const ParsedFile*> walkedFiles(files.begin(), files.end());
  std::unordered_set<const Node*> current;
  for (const ParsedFile* file : walkedFiles)
    forEachNode(file->decls, [&](Node* n) { current.insert(n); });
  std::vector<const void*> staleUses = instances; // the old walks' requests, and those of the declarations they made
  if (!walkedFiles.empty())
  {
    std::lock_guard lock(impl->typeDependenciesMutex);
    for (const ParsedFile* file : walkedFiles)
      if (auto places = impl->typeOwnersByFile.find(file); places != impl->typeOwnersByFile.end())
        for (size_t place : places->second)
          if (auto& [owner, deps] = impl->typeDependencyOwners[place]; !current.count(owner))
          {
            std::lock_guard l(deps->mutex);
            for (auto [kind, what] : deps->list.uses())
              if (isInstance(kind))
                staleUses.push_back(what); // (a removed local's: `Boxed extra(2.5)`'s Boxed<double>)
            deps->putBackRewrites();
            deps->list = {}; // (taken now: its declaration is gone, a later edit has nothing to find in it)
          }
  }
  // (The instances of a closure the edit took out are looked for below also when no old request is gone: codegen alone made
  // the instance of a generic lambda converted to a pointer to function. Until 2026-12-14 it stayed when the old walks' requests
  // were all asked for again, its copy holding the tokens of the version before, and the next edit of its file was a build from
  // scratch, "a kept node's token has no place in the new version".)
  if (staleUses.empty() && !closuresGone)
    return; // nothing the old walks or their declarations asked for is gone (and no pass over every unit's uses: kovarex, 2026-11-18)
  impl->indexAskers();
  std::unordered_set<const void*> unused;
  std::unordered_map<const void*, bool> known; // (askedFromARoot's answers)
  if (!staleUses.empty())
  {
    std::unordered_set<const void*> candidates;
    std::vector<const void*> pending;
    for (const void* p : staleUses)
      if (candidates.insert(p).second)
        pending.push_back(p);
    while (!pending.empty())
    {
      const void* p = pending.back();
      pending.pop_back();
      auto it = impl->live.find(p);
      if (it == impl->live.end())
        continue; // (one taken out of the tables asks for nothing)
      Dependencies& d = *it->second.deps;
      std::lock_guard l(d.mutex);
      for (auto [kind, what] : d.list.uses())
        if (isInstance(kind) && candidates.insert(what).second)
          pending.push_back(what);
    }
    for (const void* p : candidates)
      if (!impl->askedFromARoot(p, known))
        unused.insert(p);
  }
  // Of those, what code generation asked for stays (keptForCodegen), late from now on, as what it makes for itself. Until 2026-12-23 it
  // went, and with it what an edit had to find that changes what it read, SILENT: once the `tank.end()` beside a loop over tank was taken
  // out, another default argument of the function of Item that Tank<Item>::end calls left the loop's end() as it was (spec
  // kpp/server_instance_that_only_codegen_asks_for_now_follows_what_it_reads); and a class that such a function declares lost its debug
  // definition.
  const std::vector<Impl::InstanceRecord*> staying = impl->keptForCodegen(unused, {ofRemoved.begin(), ofRemoved.end()}, oldCopies, [&](const Decl* closure)
  {
    return walkedFiles.count(closure->file) && !current.count(static_cast<const ClassDecl*>(closure)->lambda);
  });
  const std::unordered_set<const void*> stays(staying.begin(), staying.end());
  // And every instance made for a closure whose lambda its file no longer has (the edit replaced its
  // body): nothing can name that closure, whether or not a recorded request led to the instance (a
  // class instance's, `Hold<Hold<...<closure>>>` ten deep, is no one's recorded request). But a lambda in an instance's copy of
  // a template (of its body, or of a default argument a call takes) is in no file, and what a walk asks for through that
  // instance stays: until 2026-12-22 it went with each edit that walked the template's file again, codegen made it anew,
  // and the error of a static_assert in such a lambda was missing (spec kpp/server_error_of_a_use_that_an_edit_takes_out).
  for (const ParsedFile* file : walkedFiles)
    if (auto it = impl->closuresByFile.find(file); it != impl->closuresByFile.end())
      for (auto c = it->second.begin(); c != it->second.end();)
      {
        if (current.count(static_cast<const ClassDecl*>(*c)->lambda))
        {
          ++c;
          continue;
        }
        if (auto users = impl->closureUsers.find(*c); users != impl->closureUsers.end())
        {
          std::vector<const void*> stay;
          for (const void* instance : users->second)
            if (impl->live.count(instance))
            {
              if (stays.count(instance) || impl->askedFromARoot(instance, known))
                stay.push_back(instance);
              else
                unused.insert(instance);
            }
          if (!stay.empty())
          {
            users->second = std::move(stay);
            ++c;
            continue;
          }
          impl->closureUsers.erase(users);
        }
        {
          std::lock_guard taken(impl->takenOutMutex);
          impl->takenOut.insert(*c); // (what is made of it is checked no more: checkClassInstances)
        }
        c = it->second.erase(c);
      }
  // A class instance's members' bodies go with it (they are not among its recorded requests).
  std::vector<const Ty*> droppedClassTypes;
  for (const void* p : unused)
    if (auto it = impl->live.find(p); it != impl->live.end() && it->second.kind == USE_ClassInstance)
      droppedClassTypes.push_back(static_cast<const Impl::Instantiation*>(p)->classTy);
  for (const Ty* t : droppedClassTypes)
    if (auto users = impl->memberUsers.find(t); users != impl->memberUsers.end())
    {
      std::erase_if(users->second, [&](const void* instance)
      {
        if (!stays.count(instance) && impl->live.count(instance))
          unused.insert(instance);
        return !stays.count(instance);
      });
      if (users->second.empty())
        impl->memberUsers.erase(users);
    }
  if (!staying.empty())
  {
    std::unordered_set<const void*> warned; // (the units of warnings)
    {
      std::lock_guard lock(impl->checkerErrorsMutex);
      for (const auto& [warning, of] : impl->checkerWarningSet)
        warned.insert(of.begin(), of.end());
      for (const Impl::InstanceRecord* r : staying)
        if (r->body && impl->instanceWarnings.count(r->body))
          warned.insert(&r->deps);
    }
    std::vector<const Impl::InstanceRecord*> unchecked;
    std::unordered_set<const void*> units;
    for (Impl::InstanceRecord* r : staying)
    {
      unused.erase(r);
      if (r->late)
        continue;
      dropped.bodies += (r->counted & 1) != 0;
      dropped.functions += (r->counted & 2) != 0;
      templates.push_back(r->of);
      r->late = r->left = true;
      // (a build from scratch gives no warning of what code generation alone asks for: as if typed by it, to be checked again when new
      // code asks for it)
      if (warned.count(&r->deps))
      {
        r->recheck.reset();
        r->task.reset();
        unchecked.push_back(r);
        units.insert(&r->deps);
      }
    }
    impl->forgetErrorsOf(units);
    impl->forgetReportsOf(unchecked);
    std::lock_guard lock(impl->instanceStatsMutex);
    for (Impl::InstanceContribution& c : impl->instanceContributions)
      c.late = c.late || stays.count(c.owner) != 0;
  }
  std::vector<Impl::InstanceRecord*> unusedFunctions;
  std::vector<Impl::Instantiation*> unusedClasses;
  for (const void* p : unused)
    if (auto it = impl->live.find(p); it != impl->live.end())
    {
      if (it->second.kind == USE_Instance)
        unusedFunctions.push_back(static_cast<Impl::InstanceRecord*>(const_cast<void*>(p)));
      else
        unusedClasses.push_back(static_cast<Impl::Instantiation*>(const_cast<void*>(p)));
    }
  // Out of the tables (kept: their addresses stay theirs), with their statistics and errors; the
  // report's counts lose what each added (not codegen's own, which the report never counted).
  std::unordered_set<const void*> drop;
  std::vector<const Decl*> gone;
  const size_t instancesBefore = impl->droppedInstances.size(), classesBefore = impl->droppedClasses.size();
  impl->instancesTakenOut = unusedFunctions.size() + unusedClasses.size();
  for (Impl::InstanceRecord* r : unusedFunctions)
  {
    if (!r->late)
    {
      dropped.bodies += (r->counted & 1) != 0;
      dropped.functions += (r->counted & 2) != 0;
    }
    if (r->of)
      templates.push_back(r->of);
    if (r->recheck && r->recheck->source)
      templates.push_back(r->recheck->source);
    // The classes and enumerations its body declares go with it (localTypesOfCopy): the instance asked for again is a new
    // copy. Until 2026-12-13 a function template's local struct, its instance no longer called and then called again, kept
    // the old type's IR name, and the new one was named with `.2` after it (--verify-incremental: "what it wrote differs";
    // spec kpp/server_local_struct_of_an_instance_used_again_keeps_its_name).
    if (!r->keepsTypes())
      localTypesOfCopy(impl->types, r->body, r->lambda, droppedClasses, gone);
    drop.insert(r);
    impl->takeOutInstance(r);
  }
  for (Impl::Instantiation* c : unusedClasses)
  {
    if (!c->late && c->counted)
      ++dropped.classes;
    if (c->classTy && c->classTy->decl)
      templates.push_back(c->classTy->decl);
    if (c->classTy)
    {
      droppedClasses.push_back(c->classTy);
    }
    drop.insert(c);
    impl->takeOutClass(c);
  }
  {
    std::lock_guard lock(impl->takenOutMutex);
    impl->takenOut.insert(gone.begin(), gone.end());
  }
  if (!drop.empty())
  {
    std::lock_guard lock(impl->instanceStatsMutex);
    std::erase_if(impl->instanceContributions, [&](const Impl::InstanceContribution& c) { return drop.count(c.owner) != 0; });
  }
  // (this call's are the last ones in the dropped lists, which keep every edit's)
  std::unordered_set<const void*> units;
  for (size_t n = instancesBefore; n < impl->droppedInstances.size(); ++n)
    units.insert(&impl->droppedInstances[n]->deps);
  for (size_t n = classesBefore; n < impl->droppedClasses.size(); ++n)
    units.insert(&impl->droppedClasses[n]->deps);
  impl->forgetErrorsOf(units);
  // (an answer kept from before ran the copy that goes: until 2026-12-24 a constant that an edit took out and the next put back
  // took it, and what was wrong in the instance made anew counted for nobody, silently)
  if (!drop.empty())
    impl->forgetAnswersOf(drop);
  impl->forgetReportsOf(std::vector<const Impl::InstanceRecord*>(unusedFunctions.begin(), unusedFunctions.end()));
  if (!impl->program)
    impl->forgetAskers();
}

// What the checks of these instances reported by their copies: errors and warnings that count once code generation emits the copy, or an
// evaluation runs it.
void GlobalScope::Impl::forgetReportsOf(const std::vector<const InstanceRecord*>& records)
{
  std::lock_guard lock(checkerErrorsMutex);
  for (const InstanceRecord* r : records)
  {
    if (r->body)
    {
      instanceAssertErrors.erase(r->body);
      instanceNameErrors.erase(r->body);
      instanceWarnings.erase(r->body);
      forgetDefaultErrors(r->body);
    }
    if (r->lambda)
      instanceLambdaErrors.erase(r->lambda);
    forgetInitializerChecks(r);
    forgetConstRuns(r);
  }
}

// Of instances that no walk asks for any more (unused, and the members' bodies of a class instance among them), the ones that code generation
// may hold: those it asked for (InstanceRecord::generated), those that one it asked for alone (late) asks for, and what their checks asked
// for, which their types may be made of. Not what is made of what the edit took out (a function's: ofRemoved; a class, a lambda's:
// closureGone), nor what was copied from a body that the edit replaced (oldCopies: a constexpr function's local class, which the evaluator
// ran), whose tokens are the old text's, nor what has an error, whose code is no program's, nor what asks for such a one: code generation
// makes it anew.
std::vector<GlobalScope::Impl::InstanceRecord*> GlobalScope::Impl::keptForCodegen(const std::unordered_set<const void*>& unused,
                                                                                  const std::unordered_set<const void*>& ofRemoved,
                                                                                  const std::unordered_set<const Node*>& oldCopies,
                                                                                  const std::function<bool(const Decl*)>& closureGone)
{
  if (!codeGenerated)
    return {}; // (an editor's check: what was asked for after the walks is other checks')
  std::unordered_set<InstanceRecord*> going;
  for (const void* p : unused)
    if (auto it = live.find(p); it != live.end())
    {
      if (it->second.kind == USE_Instance)
        going.insert(static_cast<InstanceRecord*>(const_cast<void*>(p)));
      else if (auto users = memberUsers.find(static_cast<const Instantiation*>(p)->classTy); users != memberUsers.end())
        for (const void* member : users->second)
          if (live.count(member))
            going.insert(static_cast<InstanceRecord*>(const_cast<void*>(member)));
    }
  std::vector<InstanceRecord*> roots;
  for (InstanceRecord* r : going)
    if (const std::vector<InstanceRecord*> asking = r->generated.load(std::memory_order_relaxed) ? std::vector<InstanceRecord*>() : functionInstancesAsking(r);
        r->generated.load(std::memory_order_relaxed) || std::any_of(asking.begin(), asking.end(), [&](InstanceRecord* a) { return a->late && !going.count(a); }))
      roots.push_back(r);
  if (roots.empty())
    return roots;
  std::unordered_set<const void*> failed, warned; // (the units of errors and of static_asserts left to the layouts, and those of warnings)
  {
    std::lock_guard lock(checkerErrorsMutex);
    for (const auto& [error, of] : checkerErrorSet)
      failed.insert(of.begin(), of.end());
    for (const LayoutAssert& a : layoutAsserts)
      if (a.unit)
        failed.insert(a.unit);
    for (const auto& [warning, of] : checkerWarningSet)
      warned.insert(of.begin(), of.end());
  }
  InstanceNames names;
  std::unordered_set<const Decl*> taken; // (the classes and enumerations taken out)
  {
    std::lock_guard lock(takenOutMutex);
    taken = takenOut;
  }
  auto stands = [&](const InstanceRecord& r)
  {
    // (a warning goes with its check, which only a function's body has done again: dropUnusedInstances)
    const bool body = r.body && !r.constant && !r.lambda && !r.init;
    if (r.state.load() != 2 || ofRemoved.count(&r) || failed.count(&r.deps) || (!body && warned.count(&r.deps)))
      return false;
    if ((r.body && oldCopies.count(r.body)) || (r.init && oldCopies.count(r.init)) || (r.lambda && oldCopies.count(r.lambda)))
      return false;
    for (const Decl* d = r.of; d; d = d->parent)
      if (taken.count(d))
        return false;
    std::vector<const Decl*> closures;
    if (r.of && r.of->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(r.of)->lambda)
      closures.push_back(r.of);
    bool gone = false;
    forEachTypeOf(r, [&](const Ty* t)
    {
      gone = gone || madeOf(t, taken);
      names.closuresOf(t, closures);
    });
    if (gone || std::any_of(closures.begin(), closures.end(), closureGone))
      return false;
    std::lock_guard lock(checkerErrorsMutex);
    return !(r.body && (instanceAssertErrors.count(r.body) || instanceNameErrors.count(r.body))) && !(r.lambda && instanceLambdaErrors.count(r.lambda)) &&
           !(r.body && std::any_of(r.body->params.begin(), r.body->params.end(), [&](Decl* p) { return instanceDefaultErrors.count(static_cast<const ParamDecl*>(p)); }));
  };
  // (what they ask for, from each to those that ask for it; one that cannot stay takes its askers with it)
  std::unordered_map<InstanceRecord*, std::vector<InstanceRecord*>> askersOf;
  auto reach = [&](std::vector<InstanceRecord*> from, bool noteAskers)
  {
    std::unordered_set<InstanceRecord*> seen(from.begin(), from.end());
    for (size_t n = 0; n < from.size(); ++n)
    {
      InstanceRecord* const r = from[n];
      std::lock_guard lock(r->deps.mutex);
      for (auto [kind, what] : r->deps.list.uses())
        if (auto* asked = static_cast<InstanceRecord*>(const_cast<void*>(what)); kind == USE_Instance && going.count(asked))
        {
          if (noteAskers)
            askersOf[asked].push_back(r);
          if (seen.insert(asked).second)
            from.push_back(asked);
        }
    }
    return from;
  };
  std::unordered_set<InstanceRecord*> goes;
  std::vector<InstanceRecord*> pending;
  for (InstanceRecord* r : reach(roots, true))
    if (!stands(*r) && goes.insert(r).second)
      pending.push_back(r);
  while (!pending.empty())
  {
    InstanceRecord* const r = pending.back();
    pending.pop_back();
    for (InstanceRecord* asker : askersOf[r])
      if (goes.insert(asker).second)
        pending.push_back(asker);
  }
  std::erase_if(roots, [&](InstanceRecord* r) { return goes.count(r) != 0; });
  return reach(std::move(roots), false);
}

// The record of an instance as instanceBody asks for it, if there is one (impl: the GlobalScope's).
static auto* madeInstance(GlobalScope& global, auto& impl, const GlobalScope::TypedInstance& i)
{
  Subst subst = toSubst(i.args);
  const Ty* thisType = nullptr;
  if (i.objectType)
    thisType = impl.thisTypeOf(i.objectType);
  else if (Decl* cls = global.owningClass(i.f))
    thisType = impl.thisTypeOf(impl.substitute(impl.selfType(cls), subst));
  return impl.findInstance(i.f, subst, thisType);
}

const FunctionDecl* GlobalScope::madeInstanceBody(const TypedInstance& instance)
{
  const Impl::InstanceRecord* r = instance.args.empty() ? nullptr : madeInstance(*this, *impl, instance);
  return r && r->state.load() == 2 ? r->body : nullptr;
}

void GlobalScope::dropTypedInstances(const std::vector<TypedInstance>& instances)
{
  std::vector<Impl::InstanceRecord*> records;
  for (const TypedInstance& i : instances)
    if (!i.args.empty())
      if (Impl::InstanceRecord* r = madeInstance(*this, *impl, i); r && !r->constant && r->state.load() == 2)
      {
        r->generated.store(false, std::memory_order_relaxed);
        if (r->late && (!r->recheck || r->left))
          records.push_back(r);
      }
  if (records.empty())
    return;
  impl->indexAskers();
  // (one that another's check asked for goes once that one is gone, and so does what only its own check asked for)
  std::vector<const Impl::InstanceRecord*> gone;
  std::unordered_set<const void*> units, owners;
  for (size_t before = SIZE_MAX; !records.empty() && gone.size() != before;)
  {
    before = gone.size();
    std::sort(records.begin(), records.end());
    records.erase(std::unique(records.begin(), records.end()), records.end());
    std::vector<Impl::InstanceRecord*> left;
    for (Impl::InstanceRecord* r : records)
    {
      if (impl->askedByAny(r))
      {
        left.push_back(r);
        continue;
      }
      {
        std::lock_guard lock(r->deps.mutex);
        for (auto [kind, what] : r->deps.list.uses())
          if (kind == USE_Instance)
            if (auto* asked = static_cast<Impl::InstanceRecord*>(const_cast<void*>(what));
                asked != r && asked->key && asked->left && !asked->generated.load(std::memory_order_relaxed))
              left.push_back(asked);
      }
      impl->takeOutInstance(r);
      gone.push_back(r);
      units.insert(&r->deps);
      owners.insert(r);
    }
    std::erase_if(left, [](const Impl::InstanceRecord* r) { return !r->key; });
    records = std::move(left);
  }
  impl->forgetErrorsOf(units);
  impl->forgetReportsOf(gone);
  {
    std::lock_guard lock(impl->instanceStatsMutex);
    std::erase_if(impl->instanceContributions, [&](const Impl::InstanceContribution& c) { return owners.count(c.owner) != 0; });
  }
  if (!impl->program)
    impl->forgetAskers();
}

std::pair<size_t, size_t> GlobalScope::lastDrop() const { return {impl->instancesTakenOut, impl->askersLookedAt}; }

GlobalScope::DependencyStats GlobalScope::dependencyStats()
{
  DependencyStats out;
  auto count = [&](Dependencies& d, size_t& units)
  {
    std::lock_guard lock(d.mutex);
    if (d.list.empty())
      return;
    ++units;
    out.names += d.list.names().size();
    out.uses += d.list.uses().size();
  };
  for (Impl::DeclDependencyShard& shard : impl->declDependencies)
  {
    std::lock_guard lock(shard.mutex);
    for (auto& [key, deps] : shard.map)
      count(*deps, out.walks);
  }
  {
    std::lock_guard lock(impl->typeDependenciesMutex);
    for (auto& deps : impl->typeDependencies)
      count(*deps, out.declaredTypes);
  }
  for (Impl::InstanceShard& shard : impl->instanceShards)
  {
    std::lock_guard lock(shard.mutex);
    for (auto& [key, record] : shard.map)
      count(record->deps, out.instances);
  }
  for (Impl::InstShard& shard : impl->instShards)
  {
    std::lock_guard lock(shard.mutex);
    for (auto& [key, inst] : shard.classes)
      count(inst->deps, out.classInstances);
  }
  std::lock_guard lock(impl->relationScopesMutex);
  std::vector<const Scope*> scopes = impl->relationScopes;
  std::sort(scopes.begin(), scopes.end());
  scopes.erase(std::unique(scopes.begin(), scopes.end()), scopes.end());
  for (const Scope* s : scopes)
    count(const_cast<Scope*>(s)->relationDeps, out.scopes);
  return out;
}

ResolveStats GlobalScope::instanceStats()
{
  std::lock_guard lock(impl->instanceStatsMutex);
  return impl->instanceStatsTotal;
}

GlobalScope::InstantiationStats GlobalScope::instantiationStats() const
{
  return {impl->instClasses.load(), impl->instFunctions.load(), impl->instBodies.load(), impl->instRequests.load(),
          impl->instWaits.load(), impl->instNanos.load() / 1e9};
}

void GlobalScope::enableAccessWarnings() { impl->accessWarnings = true; }
void GlobalScope::enableStructRule() { impl->structRuleErrors = true; }

std::vector<std::string> GlobalScope::accessReport(const std::vector<ParsedFile*>& files, std::string& summary)
{
  std::vector<std::string> out;
  Impl::StructCounts counts;
  for (ParsedFile* f : files)
    if (f)
      impl->structRule(f->decls, out, counts);
  size_t structWarnings = std::count_if(out.begin(), out.end(), [](const std::string& w) { return w.find(": warning: struct ") != std::string::npos; });
  std::map<std::string, size_t> byGroup, byKind;
  size_t protectedUses = 0;
  {
    std::lock_guard lock(impl->accessMutex);
    out.insert(out.end(), impl->accessFriendUses.begin(), impl->accessFriendUses.end());
    out.insert(out.end(), impl->accessAudienceUses.begin(), impl->accessAudienceUses.end());
    for (const auto& [message, v] : impl->accessViolations)
    {
      out.push_back(message);
      ++byGroup[v.group];
      ++byKind[v.kind];
      protectedUses += v.isProtected;
    }
    auto list = [](const std::map<std::string, size_t>& m)
    {
      std::string text;
      for (const auto& [name, n] : m)
        text += (text.empty() ? "" : ", ") + std::to_string(n) + " " + name;
      return text.empty() ? std::string("none") : text;
    };
    summary = "access: " + std::to_string(impl->accessViolations.size()) + " uses of private or protected members their code may not name (" +
              list(byGroup) + "; " + std::to_string(impl->accessViolations.size() - protectedUses) + " private, " + std::to_string(protectedUses) +
              " protected; " + list(byKind) + "), " + std::to_string(impl->accessFriendUses.size()) + " more that " +
              std::to_string(impl->accessFriendsUsed.size()) + " of the " + std::to_string(counts.friends) + " friend declarations allow, " +
              std::to_string(impl->accessAudienceUses.size()) + " more that the audiences of class labels allow\n";
  }
  for (const auto& [group, n] : counts.byGroup)
    summary += "structs (" + group + "): " + std::to_string(n[0]) + " structs and " + std::to_string(n[1]) + " classes; " +
               std::to_string(n[2]) + " structs with a private or protected member, " + std::to_string(n[3]) + " with a base that is not public, " +
               std::to_string(n[4]) + " with a virtual function, " + std::to_string(n[5]) + " more polymorphic through a base only\n";
  summary += "  (" + std::to_string(structWarnings) + " structs would have to become classes; constructors are checked where code calls them)";
  // By file, then line number, then text, as checkerErrors.
  auto key = [](const std::string& marked)
  {
    std::string w = plainDiagnostic(marked);
    size_t kind = w.find(": warning: ") != std::string::npos ? w.find(": warning: ") : w.find(": note: ");
    size_t colon = kind == std::string::npos || kind == 0 ? std::string::npos : w.rfind(':', kind - 1);
    if (colon == std::string::npos || colon == 0)
      return std::make_tuple(w, 0L, w);
    return std::make_tuple(w.substr(0, colon), std::strtol(w.c_str() + colon + 1, nullptr, 10), w);
  };
  std::sort(out.begin(), out.end(), [&](const std::string& a, const std::string& b) { return key(a) < key(b); });
  return out;
}
