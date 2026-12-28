// GlobalScope::Impl, its data: the tables, the instantiation records, the generic lambdas: part of resolver.cpp, included in the class's body there (a file of its
// own since 2026-11-05, moved without a change; docs/design.md, "Compilation model").
  SymbolTable& symbols;
  TypeTable types;
  // The tokens of the file being resolved on this thread: constants in template arguments
  // (`Num<1>::Type`) are read from them when a lookup's own TypeContext carries none.
  static thread_local const std::vector<Token>* fallbackTokens;
  static thread_local std::string_view fallbackText;
  struct TokenScope
  {
    TokenScope(const std::vector<Token>* tokens, std::string_view text) : savedTokens(fallbackTokens), savedText(fallbackText)
    {
      fallbackTokens = tokens;
      fallbackText = text;
    }
    ~TokenScope()
    {
      fallbackTokens = savedTokens;
      fallbackText = savedText;
    }

    const std::vector<Token>* savedTokens;
    std::string_view savedText;
  };
  Scope root{ScopeKind::Namespace, nullptr, nullptr, 256};
  std::mutex deferredMutex;
  std::vector<Scope*> namespaces; // every namespace's scope, as the index's threads made them: in no order that two runs share
  std::vector<std::pair<const ParsedFile*, Scope*>> privateScopes; // each file's private names (design.md 15), as indexFile made them
  // Each file's private names in a namespace (design.md 15), as the index made them (namespacePrivateScopeMade).
  std::vector<std::pair<const ParsedFile*, Scope*>> namespacePrivateScopes;
  // The packages and libraries as audiences (design.md 15: private(package), private(library)), made by the index for each
  // file's (audienceOf), under audienceMutex: by its library and its root's directory and path, by its name.
  std::mutex audienceMutex;
  std::map<std::tuple<std::string, std::string, std::string>, std::unique_ptr<Audience>> packageAudiences;
  std::map<std::string, std::unique_ptr<Audience>> libraryAudiences;
  // The scopes of their names, in each namespace (audienceScopeMade), sorted as the private ones by finishIndex: by the
  // audience's name, then the namespace's first declaration.
  std::vector<std::pair<const Audience*, Scope*>> audienceScopes;
  Scope* stdScope = nullptr;          // the standard library's names, std (design.md 16); null without a standard library (--no-std)
  // Where the compiler finds what it names in the standard library: std, or the global scope without one.
  Scope* stdlibScope() { return stdScope ? stdScope : &root; }
  std::vector<Scope*> libraryScopes; // each scoped library's names (design.md 16), by name once the index is finished
  std::vector<NamespaceDecl*> programNamespaces; // the top-level namespace blocks of the files of no scoped library
  std::unordered_set<uint32_t> unscopedLibraries; // the unscoped libraries' names, which qualify nothing (design.md 16)
  std::vector<std::pair<Decl*, Scope*>> deferredQualified; // Out-of-line class/enum definitions.
  std::vector<std::pair<FunctionDecl*, Scope*>> deferredFunctions; // Out-of-line member function definitions.
  std::vector<std::pair<VariableDecl*, Scope*>> deferredVariables; // Out-of-line static data member definitions.
  std::vector<std::pair<DeductionGuideDecl*, Scope*>> deferredGuides; // Deduction guides, attached to their class templates by finishIndex.
  std::vector<std::pair<FunctionDecl*, Scope*>> memberObjectCandidates; // `T C::five(a, m);` likewise
  std::vector<std::pair<FunctionDecl*, Scope*>> objectCandidates; // `T five(a, m);`: an object when a and m are variables (finishIndex).
  std::vector<ParsedFile*> castFiles; // files with `(name) op x` candidates (ParsedFile::castCandidates), for finishIndex
  std::vector<ParsedFile*> lambdaFiles; // files with ParsedFile::templateLambdas or typedLambdas, for finishIndex
  std::vector<ParsedFile*> splitDefaultFiles; // files with ParsedFile::splitDefaults, for finishIndex
  std::vector<ParsedFile*> elaboratedFiles; // files with ParsedFile::elaboratedNames, for finishIndex (declareElaborated)
  std::unordered_set<uint32_t> elaboratedSymbols; // the names of those, for a compile server's graft (namedByElaborated)
  std::unordered_set<uint32_t> importedTags; // the names the imported C headers write `struct NAME` (ParsedFile::tagNames)
  std::vector<std::pair<FunctionDecl*, FunctionDecl*>> externCRedeclarations; // (extern "C" declaration, a later one): linkName, decided by finishIndex
  std::unordered_map<uint32_t, std::vector<FunctionDecl*>> cFunctions; // C functions declared more than once by name, in every namespace: takeCNames, compared by finishIndex
  std::unordered_map<uint32_t, std::vector<VariableDecl*>> cVariables; // C variables likewise, each declaration: linkCVariables

  // `(HANDLE) -1` (also `(T) +x`, `(T) *p`, `(T) &x`), which the parser read as `(HANDLE) - 1`:
  // when the name is a type where it is written, the cast of the unary expression it reads as in
  // C++, `(HANDLE)(-1)`, rewritten in place before any walk. The cast takes the leftmost operand
  // of what the parser took for the right side (`(T) -a * b` is `((T)(-a)) * b`). A parameter of
  // the function of the same name hides the type, so stays a subtraction. `(uint32)(uint8) *p`, which
  // the parser read as the call `(uint32)(uint8)` times p, is two casts when both names are types
  // (until 2026-11-30 "codegen does not support the type uint8 used as a value": Unreal's
  // Utf8Iterator). Run by finishIndex.
  void castFromBinary(const ParsedFile& file, BinaryExpr* b, Decl* where)
  {
    Expr** paren = &b->lhs; // `(long long)(HANDLE) -2`: the parenthesised name under the casts before it
    while ((*paren)->kind == NodeKind::CastExpr)
      paren = &static_cast<CastExpr*>(*paren)->operand;
    auto parenthesisedName = [](Expr* x) {
      return x && x->kind == NodeKind::ParenExpr && static_cast<ParenExpr*>(x)->inner &&
             static_cast<ParenExpr*>(x)->inner->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(static_cast<ParenExpr*>(x)->inner) : nullptr;
    };
    NameExpr* name = parenthesisedName(*paren);
    NameExpr* second = nullptr; // `(uint8)` of `(uint32)(uint8)`
    if (!name && (*paren)->kind == NodeKind::CallExpr && static_cast<CallExpr*>(*paren)->args.size() == 1 &&
        static_cast<CallExpr*>(*paren)->args[0]->kind == NodeKind::NameExpr && (name = parenthesisedName(static_cast<CallExpr*>(*paren)->callee)))
      second = static_cast<NameExpr*>(static_cast<CallExpr*>(*paren)->args[0]);
    if (!name)
      return;
    const Decl* in = declarationAt(file, where, b->token);
    LocalStack locals = in ? LocalStack(in) : LocalStack(&file);
    Scope* scope = lexicalScopeOf(where ? where : const_cast<Decl*>(in)); // (at the top of a scoped library's file: the library's)
    // The initializer of a variable at a namespace's or a class's scope has the namespace or the class for its place (the
    // parser's currentParent): its names are visible, as C++ looks the name up from inside it. (Until 2026-12-14 from the
    // scope around it, so that `(Handler)&target` in a namespace stayed the bitwise and of a type and a function: oneTBB's
    // MallocLinkTable, `(pointer_to_handler)&scalable_malloc`, code generation's "the type used as a value".)
    if (where && where->ownScope && (where->kind == NodeKind::NamespaceDecl || where->kind == NodeKind::ClassDecl))
      scope = where->ownScope;
    if (where && where->kind == NodeKind::VariableDecl)
      if (Scope* cls = classAroundInitializer(static_cast<VariableDecl*>(where)))
        scope = cls; // `i32 A::length = (IndexType) -1;`
    if (where && where->kind == NodeKind::FunctionDecl)
    {
      auto* f = static_cast<FunctionDecl*>(where);
      if (f->name.parts.size() > 1)
        if (Decl* cls = owningClassOf(f); cls && cls->ownScope)
          scope = cls->ownScope; // `void A::f() { (IndexType) -1; }`: A's members are visible
      if (f->parent && f->parent->kind == NodeKind::ClassDecl)
        for (Decl* p : effectiveParams(f->parent))
          locals.push(static_cast<TemplateParamDecl*>(p)->name, p);
      for (Decl* p : f->templateParams)
        locals.push(static_cast<TemplateParamDecl*>(p)->name, p);
      for (Decl* p : f->params)
        if (static_cast<ParamDecl*>(p)->name != UINT32_MAX)
          locals.push(static_cast<ParamDecl*>(p)->name, p);
    }
    auto isType = [&](NameExpr* n) {
      const auto tell = [this, scope, locals, n]
      {
        Decl* d = lookupQualified(n->name, scope, &locals, 0).decl;
        return d && (declaresType(d) || (d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isType));
      };
      const bool type = tell();
      noteToldByName(n->name.last().symbol, {&file, b, type, tell});
      return type;
    };
    if (!isType(name) || (second && !isType(second)))
      return;
    Arena& arena = instanceArena();
    Expr** slot = &b->rhs;
    while ((*slot)->kind == NodeKind::BinaryExpr)
      slot = &static_cast<BinaryExpr*>(*slot)->lhs;
    auto* u = arena.make<UnaryExpr>();
    u->kind = NodeKind::UnaryExpr;
    u->token = b->token;
    u->operand = *slot;
    u->op = b->op;
    u->isKeyword = false;
    u->postfix = false;
    auto castTo = [&](NameExpr* n, Expr* operand, uint32_t token) {
      auto* t = arena.make<NamedType>();
      t->kind = NodeKind::NamedType;
      t->token = n->token;
      t->name = n->name;
      auto* c = arena.make<CastExpr>();
      c->kind = NodeKind::CastExpr;
      c->token = token;
      c->type = t;
      c->operand = operand;
      return c;
    };
    *paren = castTo(name, second ? static_cast<Expr*>(castTo(second, u, second->token)) : u, (*paren)->token);
    if (slot == &b->rhs)
    {
      static_assert(sizeof(CastExpr) <= sizeof(BinaryExpr) && alignof(CastExpr) <= alignof(BinaryExpr));
      new (b) CastExpr(*static_cast<CastExpr*>(b->lhs)); // the node its parent points to becomes the (outermost) cast
      return;
    }
    *slot = b->lhs;
    *b = *static_cast<BinaryExpr*>(b->rhs); // `(T) -a * b`: the node becomes the multiplication, the cast its left operand
  }

  // `constexpr Pair<int, Mode> five(a, m);` at namespace scope, which the parser read as a function
  // with unnamed parameters of the types a and m: when every name is a variable (or an enumerator
  // or a function) instead, an object constructed from them (design.md rule 2: no most vexing
  // parse), which replaces the function in its scope and among its file's or namespace's
  // declarations. Run by finishIndex, when every name is known. cls: the class of a static data member's definition,
  // `T C::five(a, m);`, whose names are looked up in it first. The object, or null where the function stands.
  VariableDecl* objectFromFunctionDeclaration(FunctionDecl* f, Scope* scope, Scope* cls = nullptr)
  {
    const LocalStack ofDeclaration(f);
    for (Expr* a : f->objectArgs)
    {
      Decl* d = cls ? lookupQualified(static_cast<NameExpr*>(a)->name, cls, &ofDeclaration, 0).decl : nullptr;
      if (!d)
        d = lookupQualified(static_cast<NameExpr*>(a)->name, scope, &ofDeclaration, 0).decl;
      bool value = d && ((d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef)) || d->kind == NodeKind::EnumeratorDecl ||
                         d->kind == NodeKind::FunctionDecl);
      if (!value)
        return nullptr; // a type (or nothing known): the function stands
    }
    Arena& arena = instanceArena();
    auto* v = arena.make<VariableDecl>();
    v->kind = NodeKind::VariableDecl;
    v->token = f->token;
    v->endToken = f->endToken;
    v->file = f->file;
    v->parent = f->parent;
    v->access = f->access;
    v->attributes = f->attributes;
    v->flags = f->flags & (DF_Constexpr | DF_Static | DF_Extern | DF_Inline | DF_ThreadLocal);
    v->type = f->returnType;
    v->name = f->name;
    auto* init = arena.make<FunctionalCastExpr>();
    init->kind = NodeKind::FunctionalCastExpr;
    init->token = f->token;
    init->type = f->returnType; // the parser's `T x(args)`
    init->args = f->objectArgs;
    init->braced = false;
    v->init = init;
    uint32_t symbol = functionSymbol(f->name);
    if (const std::vector<Entry>* entries = f->name.parts.size() == 1 ? scope->find(symbol) : nullptr)
      for (Entry& e : const_cast<std::vector<Entry>&>(*entries))
      {
        if (e.decl == f)
          e.decl = v;
        else if (scope->kind == ScopeKind::Namespace && e.decl && e.decl->kind == NodeKind::VariableDecl &&
                 (e.decl->flags & DF_Extern) && !static_cast<VariableDecl*>(e.decl)->init && !variableDefinitions.count(e.decl))
          variableDefinitions[e.decl] = v; // `extern Box box;` before it: its definition (as linkName links)
      }
    Span<Decl*> siblings = f->parent && f->parent->kind == NodeKind::NamespaceDecl ? static_cast<NamespaceDecl*>(f->parent)->decls
                           : f->file ? f->file->decls : Span<Decl*>{};
    for (Decl*& sibling : siblings)
      if (sibling == f)
        sibling = v;
    return v;
  }
  // A class template's deduction guides, each as a function (template) returning the class it
  // deduces: built by finishIndex (single-threaded), only read after.
  std::unordered_map<Decl*, std::vector<FunctionDecl*>> guidesOf;
  // Each guide that names a class template, and the function made of it, with that template, whose code it is.
  std::unordered_map<const Decl*, Decl*> guideClasses;
  std::vector<std::unique_ptr<FunctionDecl>> guideFunctions;
  std::unordered_map<FunctionDecl*, std::vector<Scope*>> localTypesOfOutOfLine; // Scopes of classes and enums declared in their bodies.
  std::vector<Scope*> scopesWithUsingEnums; // `using enum E;` in them: resolved once by finishIndex, before parallel lookups
  std::unordered_map<Decl*, VariableDecl*> variableDefinitions;    // Static data member -> its `T C::x = ...;` definition.
  std::unordered_map<const Decl*, FunctionDecl*> cDefinitions;     // A C function's declaration -> its definition in another namespace (linkCFunctions).
  // A class template's static data member -> its explicit specialisations for single instances
  // (`template<> const uint32_t ElectricNetworkStatistics::smoothingTicks = 0;`, variableDefinitionFor).
  std::unordered_map<Decl*, std::vector<VariableDecl*>> variableSpecializations;
  std::unordered_map<Decl*, Scope*> specializationMembers;         // `int Flag<true>::value() {...}` -> Flag<true>'s scope (finishIndex).
  std::mutex checkerErrorsMutex;
  // Each error the checker reported (its file, token and message; rendered as text only when the
  // errors are asked for, checkerErrors), with the units that reported it (reportingUnit; null: none,
  // or a build that records no units).
  std::unordered_map<CheckerError, std::vector<const void*>, CheckerError::Hash> checkerErrorSet;
  // The warnings it reported likewise ([[nodiscard]] discarded, [[deprecated]] called): no error,
  // forgotten with their units as errors are (forgetErrorsOf), rendered by checkerWarnings.
  std::unordered_map<CheckerError, std::vector<const void*>, CheckerError::Hash> checkerWarningSet;
  // A conversion's C++ (GlobalScope::noteConvertedDivisions): each integer division its C++ converts to a floating type
  // implicitly, which the slip check refuses (FlowChecks' floatContext), with that type as C++ spells it (`float`,
  // `double`; "" where two walks of it name two types). Under checkerErrorsMutex.
  bool convertedDivisionNotes = false;
  std::map<std::pair<const ParsedFile*, Expr*>, std::string> convertedDivisions;
  std::unordered_set<CheckerError, CheckerError::Hash> reportedErrors; // what a collected USE_ReportedError points at (never erased)
  // Those a compile server's edit moved to the place of another (GlobalScope::moveCheckerPlaces): their pointers stay.
  std::vector<std::unordered_set<CheckerError, CheckerError::Hash>::node_type> reportedErrorsMerged;
  struct LayoutAssert                                              // a static_assert on a class's size or alignment
  {
    StaticAssertDecl* decl = nullptr;
    Subst subst;                                                   // the instance's arguments, in a template
    std::string instance;
    const FunctionDecl* inFunction = nullptr;                      // the instance's function body it is in: counts if emitted
    const void* unit = nullptr;                                    // the unit that met it (reportingUnit)
    bool ofInstanceCheck = false;                                  // met by checkInstanceStaticAsserts, and forgotten with that check
    const Ty* instanceTy = nullptr;                                // the class instance it checked then
  };
  std::vector<LayoutAssert> layoutAsserts;                          // (under checkerErrorsMutex) for the code generator
  // The code generator's class layouts of the last build (size, alignment): GlobalScope::setClassLayouts.
  std::unordered_map<const Ty*, std::pair<uint64_t, uint64_t>> classLayouts;
  // (under checkerErrorsMutex) Failed static_asserts in template instances' function bodies, by
  // that body, errors once the code generator emits it (GlobalScope::copyUsed).
  std::unordered_map<const FunctionDecl*, std::vector<CheckerError>> instanceAssertErrors;
  // (under checkerErrorsMutex) What the check of a class template's instance found (GlobalScope::checkClassInstances), by the
  // instance: forgotten when the instance is checked again (forgetInstanceChecks). No walk's, which would take it back.
  std::unordered_map<const Ty*, std::vector<CheckerError>> classInstanceErrors;
  // (under checkerErrorsMutex) Names a template instance's function body uses that its arguments'
  // lookup does not find either, by that body: errors once the code generator emits it.
  std::unordered_map<const FunctionDecl*, std::vector<CheckerError>> instanceNameErrors;
  // (under checkerErrorsMutex) A generic lambda's call operator's errors for one call's arguments (runLambdaInstance), by
  // its copy for them: errors once the code generator emits that copy (GlobalScope::lambdaInstance), as a function template's
  // instance's are.
  std::unordered_map<const LambdaExpr*, std::vector<CheckerError>> instanceLambdaErrors;
  // The copies of the instances' code that the code generator used (GlobalScope::copyUsed): its threads add to the set as they
  // emit, each shard under its own mutex (not checkerErrorsMutex, on which 32 emitters queued); read once the emission is done,
  // as the errors that count only for used code are asked for, and never walked, only asked by address.
  struct UsedCopies
  {
    static constexpr size_t shardBits = 6;
    struct alignas(64) Shard
    {
      std::mutex mutex;
      std::unordered_set<const void*> set;
    };
    std::array<Shard, size_t(1) << shardBits> shards;
    Shard& shardOf(const void* copy) const
    {
      size_t at = size_t((uint64_t(reinterpret_cast<uintptr_t>(copy)) >> 4) * 0x9E3779B97F4A7C15ull >> (64 - shardBits));
      return const_cast<Shard&>(shards[at]);
    }
    bool insert(const void* copy) // (true: it was not there)
    {
      Shard& shard = shardOf(copy);
      std::lock_guard lock(shard.mutex);
      return shard.set.insert(copy).second;
    }
    void erase(const void* copy)
    {
      Shard& shard = shardOf(copy);
      std::lock_guard lock(shard.mutex);
      shard.set.erase(copy);
    }
    bool contains(const void* copy) const
    {
      Shard& shard = shardOf(copy);
      std::lock_guard lock(shard.mutex);
      return shard.set.count(copy) > 0;
    }
    void clear()
    {
      for (Shard& shard : shards)
      {
        std::lock_guard lock(shard.mutex);
        shard.set.clear();
      }
    }
  } usedCopies;
  // (under checkerErrorsMutex) A default argument's errors in a template instance's function, by the instance's parameter (the
  // copy's, instanceBody's): errors once code generation evaluates it for a call, as C++ instantiates a default argument only
  // where a call uses it ([temp.inst] 12).
  std::unordered_map<const ParamDecl*, std::vector<CheckerError>> instanceDefaultErrors;
  // (under checkerErrorsMutex) The errors and warnings of the initializer of a template instance's variable (a data member's
  // default, a static member's, a variable template's), by the record of its check (checkInitializer): they count where code
  // generation uses the initializer (GlobalScope::instanceInitializer) or a constant that counts reads it (initializerChecks),
  // as C++ instantiates it there alone ([temp.inst] 3, 7).
  struct InstanceRecord;
  std::unordered_map<const InstanceRecord*, std::vector<CheckerError>> instanceInitializerErrors, instanceInitializerWarnings;
  // What a constant evaluation reads of them (InitializerRead), by address: what its check's errors belong to, once it was made
  // (checkReadInitializer).
  struct InitializerRead;
  std::unordered_map<const void*, const void*> initializerChecks;                          // (under checkerErrorsMutex)
  std::unordered_map<const InstanceRecord*, std::vector<InitializerRead*>> readsCheckedBy; // (likewise) by the record its check is in
  void forgetElementErrors(const std::vector<const Decl*>& walked) // (walks forgotten: GlobalScope::forgetWalks, forgetUnitsOf)
  {
    std::lock_guard lock(checkerErrorsMutex);
    for (const Decl* d : walked)
      if (d && d->kind == NodeKind::FunctionDecl)
      {
        instanceNameErrors.erase(static_cast<const FunctionDecl*>(d));
        instanceWarnings.erase(static_cast<const FunctionDecl*>(d));
      }
  }
  void forgetDefaultErrors(const FunctionDecl* body) // (an instance's copy dropped or typed again: under checkerErrorsMutex)
  {
    for (Decl* p : body->params)
      instanceDefaultErrors.erase(static_cast<const ParamDecl*>(p));
  }
  // (under checkerErrorsMutex) Where a template instance's `u[]` was reported as not valid for some alternatives
  // (design.md 8.5): the code generator's error on the same statement repeats it (checkerErrorWithin).
  std::set<std::pair<const ParsedFile*, uint32_t>> everyAlternativeErrors;
  // (under checkerErrorsMutex) Warnings in template instances' function bodies, by that body: printed
  // once the code generator emits it, as C++ warns in the instances it makes only (the checker walks
  // some that C++ never makes: a primary template's body for arguments an explicit specialization takes).
  std::unordered_map<const FunctionDecl*, std::vector<CheckerError>> instanceWarnings;
  // Template instances' copies (functions', and generic lambdas' for a call) that a constant evaluation of the checker ran
  // (ranInChecker), counting as emitted functions do, as C++ instantiates a function a constant expression calls: for code whose
  // errors count wherever (plain code's walk, a used member initializer's, the checks outside any walk), by the units whose walks
  // asked (a compile server's edit takes a unit's back with its errors: forgetErrorsOf); for an instance's walk, by what that
  // walk's errors belong to (an instance's function, a generic lambda's copy for a call, an instance's parameter for its default
  // argument), counting where that does. The code generator's evaluations add to them as it emits. Every kept answer that is taken
  // tells what it ran (replayUses), so they are in shards with a lock of their own, taken inside checkerErrorsMutex where both are
  // held, behind what the thread noted lately (NotedLately). Until 2026-12-29 one lock held them all, for reading where a run was
  // noted already, and its counter, which each reader writes, went from core to core: a program that uses Eigen in 48 files took
  // 70 to 120 s of processor time in its instances with 32 threads, and 43 s with 16.
  struct ConstRuns
  {
    // The copies that the evaluations of one walk ran, each once: a few most times, looked for one by one; in a set as well where there
    // are more.
    struct Ran
    {
      static constexpr size_t few = 16;
      std::vector<const void*> copies;
      std::unordered_set<const void*> many;

      bool insert(const void* copy) // (true: it was not there)
      {
        if (many.empty() ? std::find(copies.begin(), copies.end(), copy) != copies.end() : many.count(copy) != 0)
          return false;
        copies.push_back(copy);
        if (!many.empty())
          many.insert(copy);
        else if (copies.size() > few)
          many.insert(copies.begin(), copies.end());
        return true;
      }
      // Each copy that has another in its place now (moveConstRuns).
      void replace(const std::unordered_map<const void*, const void*>& by)
      {
        if (std::none_of(copies.begin(), copies.end(), [&](const void* copy) { return by.count(copy) != 0; }))
          return;
        const std::vector<const void*> before = std::exchange(copies, {});
        many.clear();
        for (const void* copy : before)
        {
          auto now = by.find(copy);
          insert(now == by.end() ? copy : now->second);
        }
      }
    };
    struct alignas(64) Shard
    {
      std::mutex mutex;
      std::unordered_map<const void*, std::vector<const void*>> plain; // by the copy, the units
      std::unordered_map<const void*, Ran> in;                         // by what the walk's errors belong to, the copies
    };
    std::array<Shard, 256> shards;
    std::atomic<uint64_t> number{nextCacheOwner()}; // (another one when anything is taken out of them: NotedLately)

    Shard& of(const void* key) { return shards[(uint64_t(reinterpret_cast<uintptr_t>(key)) >> 4) * 0x9E3779B97F4A7C15ull >> 56]; }
    void changed() { number.store(nextCacheOwner(), std::memory_order_relaxed); }
    void forgetIn(const void* in)
    {
      Shard& shard = of(in);
      std::lock_guard lock(shard.mutex);
      if (shard.in.erase(in))
        changed();
    }
    // All of them, for who reads them whole or moves what they hold (a thread that notes a run holds one shard alone).
    struct Whole
    {
      explicit Whole(ConstRuns& of) : runs(of)
      {
        for (Shard& shard : runs.shards)
          shard.mutex.lock();
      }
      ~Whole()
      {
        for (Shard& shard : runs.shards)
          shard.mutex.unlock();
      }
      Whole(const Whole&) = delete;
      Whole& operator=(const Whole&) = delete;
      ConstRuns& runs;
    };
  };
  mutable ConstRuns constRuns;
  // (r taken out by a compile server's edit, and with it what it checked of the initializers that constants read: under
  // checkerErrorsMutex)
  void forgetInitializerChecks(const InstanceRecord* r)
  {
    instanceInitializerErrors.erase(r);
    instanceInitializerWarnings.erase(r);
    auto of = readsCheckedBy.find(r);
    if (of == readsCheckedBy.end())
      return;
    std::lock_guard lock(uncheckedInitializersMutex);
    for (InitializerRead* read : of->second)
    {
      read->again = true;
      initializerChecks.erase(read);
      uncheckedInitializers.push_back(read);
    }
    readsCheckedBy.erase(of);
  }
  void forgetConstRuns(const InstanceRecord* r) // (an instance's record dropped or typed again)
  {
    const FunctionDecl* body = r->body;
    const LambdaExpr* lambda = r->lambda;
    constRuns.forgetIn(r);
    if (body)
    {
      constRuns.forgetIn(body);
      for (Decl* p : body->params)
        constRuns.forgetIn(p);
    }
    if (lambda)
      constRuns.forgetIn(lambda);
    constCountedStale = true;
  }
  // The instances an edit copied anew, each old copy with its new one (under checkerErrorsMutex). What ran an old one and is not
  // evaluated again, as its value reads nothing that the edit changed, ran the new one: what the edit made wrong in a branch that
  // the evaluation did not take counts by it. Likewise the code that folded it: codegen's build finds whether it has it still.
  void moveConstRuns(const std::unordered_map<const void*, const void*>& copies)
  {
    for (const auto& [before, now] : copies)
    {
      copyReplaced(static_cast<const Node*>(before), static_cast<const Node*>(now));
      if (!usedCopies.contains(before))
        continue;
      usedCopies.insert(now);
      if (countedBefore.count(before))
        countedBefore.insert(now);
    }
    const ConstRuns::Whole whole(constRuns);
    for (const auto& [before, now] : copies)
      if (auto ran = constRuns.of(before).plain.extract(before); !ran.empty())
      {
        std::vector<const void*>& units = constRuns.of(now).plain[now];
        for (const void* unit : ran.mapped())
          if (std::find(units.begin(), units.end(), unit) == units.end())
            units.push_back(unit);
      }
    for (ConstRuns::Shard& shard : constRuns.shards)
      for (auto& [in, ran] : shard.in)
        ran.replace(copies);
    constRuns.changed();
    constCountedStale = true;
  }
  // (under checkerErrorsMutex) The copies by whose use an error or a warning counted before the edit that is being built, taken by its
  // first check again of an instance (noteCounted), with those that have taken their places since (moveConstRuns): what any other copy
  // has wrong is new, so no error goes where no code uses it (forgetUses).
  std::unordered_set<const void*> countedBefore;
  bool countedNoted = false;
  void noteCounted();
  // (under checkerErrorsMutex) GlobalScope::setUsesAside's, and those of the build before, which count again in this one.
  std::unordered_set<const void*> usesSetAside, setAsideBefore;
  // The copies an instance had: a compile server's edit checks one again with a new copy (recheckInstancesOf). Each copy's first one,
  // and a first one's copy as it is now. What an evaluation ran is the instance, whichever copy it had then: the notes above and the
  // uses of an answer kept (replayUses) name the older one, and the errors are the current one's. Until 2026-12-22 a static_assert
  // that an edit made fail in a function which only a global constant's evaluation runs was no error in the server's build, where one
  // from scratch has it (spec kpp/server_error_in_an_instance_that_only_a_global_constant_runs).
  // (A generic lambda's copies for its calls too, LambdaExpr's.)
  std::unordered_map<const Node*, const Node*> firstCopies, currentCopies;
  const Node* currentCopyOf(const Node* copy) const
  {
    if (currentCopies.empty())
      return copy;
    auto first = firstCopies.find(copy);
    auto now = currentCopies.find(first == firstCopies.end() ? copy : first->second);
    return now == currentCopies.end() ? copy : now->second;
  }
  const FunctionDecl* currentCopy(const FunctionDecl* f) const { return static_cast<const FunctionDecl*>(currentCopyOf(f)); }
  void copyReplaced(const Node* before, const Node* now)
  {
    auto it = firstCopies.find(before);
    const Node* first = it == firstCopies.end() ? before : it->second;
    firstCopies[now] = first;
    currentCopies[first] = now;
  }
  // What was run, with the walk it is of: the copies that the instances among them had before too. A unit that ran an instance names the
  // copy of then, and is not walked again when a check gives a new copy with the same decisions. Until 2026-12-23 it was not found when
  // a later one decided otherwise, SILENT: `if constexpr (runs(3) == 3)` (spec
  // kpp/server_instance_checked_again_before_is_followed_to_who_ran_it).
  void addOlderCopies(std::unordered_map<const void*, const Decl*>& ran) const
  {
    std::unordered_map<const Node*, const Decl*> firsts;
    if (!firstCopies.empty())
      for (const auto& [what, walk] : ran)
        if (auto it = firstCopies.find(static_cast<const Node*>(what)); it != firstCopies.end())
          firsts.emplace(it->second, walk);
    if (firsts.empty())
      return;
    for (const auto& [copy, first] : firstCopies)
      if (auto it = firsts.find(first); it != firsts.end() && copy != currentCopies.find(first)->second)
        ran.emplace(copy, it->second);
    for (const auto& [first, walk] : firsts)
      ran.emplace(first, walk);
  }
  // What is wrong in a copy of an instance's code counts where code generation used the copy (usedCopies), and where a constant that
  // counts ran it or read the initializer it is the check of: one of plain code, or of code that counts so itself. That is asked from the
  // copies with something wrong, which are few, back to what ran them, and what that ran, and the answers are kept until the runs or the
  // uses change. (Until 2026-12-30 it was worked out from the other end, from all that counts to all that its constants ran, and what code
  // generation has to use for it to count (GlobalScope::countingUses) from a map of all runs, twice in a build: 25 of the 130 ms that an
  // edit of one function's body took in a program of 4,600 files.)
  struct RunsAsked
  {
    // Each copy asked about, and each that led to one: what ran it, or read the initializer that it is the check of.
    std::unordered_map<const void*, std::vector<const void*>> by;
    std::unordered_set<const void*> counting; // those of them that count
  };
  mutable RunsAsked runsAsked;
  // (an emitter's add sets it without checkerErrorsMutex: an atomic, stored only when it was not set yet)
  mutable std::atomic<bool> constCountedStale{true};
  void constCountedChanged()
  {
    if (!constCountedStale.load(std::memory_order_relaxed))
      constCountedStale.store(true);
  }
  // Asks about these copies, and about all that may be asked about next, unless the answers are there: those that have something wrong and
  // that code generation did not use (used). (under checkerErrorsMutex)
  template<typename Copies>
  const RunsAsked& askWhatRan(const Copies& copies) const
  {
    if (!constCountedStale && std::all_of(std::begin(copies), std::end(copies), [&](const void* copy) { return runsAsked.by.count(copy) != 0; }))
      return runsAsked;
    try
    {
      if (constCountedStale.exchange(false))
        runsAsked = {};
      std::unordered_set<const void*> asked = wrongCopies();
      for (const LayoutAssert& a : layoutAsserts)
        if (a.inFunction)
          asked.insert(a.inFunction);
      std::erase_if(asked, [&](const void* copy) { return usedCopies.contains(copy); });
      asked.insert(std::begin(copies), std::end(copies));
      std::erase_if(asked, [&](const void* copy) { return runsAsked.by.count(copy) != 0; });
      askWhatRanThese(std::move(asked));
    }
    catch (...)
    {
      constCountedStale = true; // (no memory: not all of them)
      throw;
    }
    return runsAsked;
  }
  void askWhatRanThese(std::unordered_set<const void*> asked) const;
  // (under checkerErrorsMutex) The copies of the instances' code with an error or a warning, whether it counts or not.
  std::unordered_set<const void*> wrongCopies() const
  {
    std::unordered_set<const void*> out;
    auto add = [&](const auto& table)
    {
      for (const auto& [copy, found] : table)
        if (!found.empty())
          out.insert(copy);
    };
    add(instanceAssertErrors);
    add(instanceNameErrors);
    add(instanceLambdaErrors);
    add(instanceDefaultErrors);
    add(instanceInitializerErrors);
    add(instanceInitializerWarnings);
    add(instanceWarnings);
    return out;
  }
  GlobalScope* outer = nullptr; // the GlobalScope this is the Impl of (its findFreeOperator: implicitEqualityOf)
  bool codeGenerated = true; // GlobalScope::setCodeGenerated: false, none of usedCopies counts
  bool converting = false;   // GlobalScope::setConverting: both branches of a plain function's if constexpr walked
  bool debug = true;         // GlobalScope::setDebug: config::debug (false: an assert's expression is discarded code)
  bool cLong64 = false;      // GlobalScope::setCLong64: the target's C long is 64 bits (printf's %ld)
  bool msvcAbi = false;      // GlobalScope::setMsvcAbi: MSVC's C++ ABI (a pointer to a data member is 4 bytes)
  bool windowsTarget = false; // GlobalScope::setWindowsTarget: Windows' C (bit fields by MSVC's rules, windows-gnu's too)
  bool cLongDoubleWider = false; // GlobalScope::setCLongDoubleWider: C's long double is no double
  // The layouts constants took from the front end's (noteFrontLayout, noteFrontOffset): GlobalScope::takeFrontLayouts.
  std::mutex frontLayoutsMutex;
  std::unordered_map<const Ty*, std::pair<int64_t, int64_t>> frontLayouts;                     // size, alignment
  std::map<std::pair<const Ty*, const Decl*>, int64_t> frontOffsets;                          // a data member's offset
  // Whether what is wrong in a copy of an instance's code counts: code generation used it, or a constant that counts did.
  bool used(const void* copy) const
  {
    return codeGenerated && (usedCopies.contains(copy) || askWhatRan(std::initializer_list<const void*>{copy}).counting.count(copy));
  }
  std::atomic<size_t> scopes{1};
  // Draft types: created during Phase 2 for unresolved type names, stored separately from the
  // scope tree so Phase 2 lookups remain lock-free. Keyed by (scope*, symbol).
  struct DraftKey
  {
    bool operator==(const DraftKey&) const = default;

    Scope* scope;
    uint32_t symbol;
  };
  struct DraftHash { size_t operator()(const DraftKey& k) const { return std::hash<uintptr_t>()(reinterpret_cast<uintptr_t>(k.scope)) ^ (k.symbol * 2654435761u); } };
  static constexpr uint32_t draftShardCount = 16;
  struct DraftShard
  {
    std::mutex mutex;
    std::unordered_map<DraftKey, ClassDecl*, DraftHash> map;
  };
  DraftShard draftShards[draftShardCount];
  std::mutex draftStorageMutex;
  std::vector<std::unique_ptr<ClassDecl>> draftClasses;
  // Classes an elaborated type specifier declares (`class ScaleTag` in a template argument), made
  // the same way, one per (namespace scope, name): real classes with a name, not drafts.
  DraftShard tagShards[draftShardCount];
  std::deque<NamePart> tagNames; // their names' storage (under draftStorageMutex)
  std::unordered_set<uint32_t> templateParamNames;
  // What the index tells of code once, by whether a name in it names a type, by the name's symbol: whether the parameter of
  // `template<Kind K>` is a constant, of a type Kind, or a type (classifyTemplateParam), and whether `(HANDLE) -1` is a cast or a
  // subtraction (castFromBinary). Noted in a compile server, where an edit may put such a name in or take it out, wherever (namesEdited),
  // or change an alias that it is found through (aliasesBefore): what is told otherwise then (again) makes it a build from scratch,
  // unless the code is none of the program's any more (GlobalScope::invalidateReaders).
  struct ToldByName
  {
    const ParsedFile* file;
    const Node* code; // the parameter, or the cast
    bool type;        // what was told
    std::function<bool()> again;
  };
  std::unordered_map<uint32_t, std::vector<ToldByName>> toldByName;
  std::unordered_set<uint32_t> namesEdited;
  uint64_t aliasesBefore = 0;    // (aliasesVersion when the edit began)
  uint64_t aliasTypesBefore = 0; // (aliasTypesForgotten then)
  void noteToldByName(uint32_t symbol, ToldByName told)
  {
    if (recordingDependencies)
      toldByName[symbol].push_back(std::move(told));
  }
  void noteNameEdited(uint32_t symbol)
  {
    if (toldByName.count(symbol))
      namesEdited.insert(symbol);
  }
  static bool inProgram(const ToldByName& told)
  {
    bool found = false;
    forEachNode(told.file->decls, [&](Node* n) { found = found || n == told.code; });
    return found;
  }
  static bool declaresType(const Decl* d)
  {
    return d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl ||
           (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef));
  }
  // What each name is declared as anywhere in the program, by its symbol, while finishIndex runs (collectTemplateParamNames).
  enum : uint8_t { NAMED_Type = 1, NAMED_Concept = 2, NAMED_Parameter = 4 };
  std::vector<uint8_t> namedAs;
  // The template parameters that the parser left open (classifyTemplateParam), for classifyOpenParams: the scope that the name
  // of the type or of the concept is looked up from, and the parameters of the same list.
  struct OpenParam
  {
    TemplateParamDecl* param;
    Scope* scope;
    Span<Decl*> siblings;
  };
  std::vector<OpenParam> openParams;
  // What one thread finds of them, and the names of the template parameters that no other thread found before.
  struct TemplateNames
  {
    std::vector<OpenParam> open;
    std::vector<uint32_t> parameters;
  };
  // The scopes of the classes that functions declare with templates among their members (indexFunctionLocalTypes), until those
  // templates' parameters are told (classifyLocalTemplates).
  std::vector<Scope*> localTemplateScopes;

  void noteOpenParams(Span<Decl*> params, Scope* scope) { noteOpenParams(openParams, params, scope); }
  void noteOpenParams(std::vector<OpenParam>& open, Span<Decl*> params, Scope* scope)
  {
    for (Decl* d : params)
    {
      auto* p = static_cast<TemplateParamDecl*>(d);
      if (!p->innerParams.empty() || (p->isType && p->valueType))
        open.push_back({p, scope, params});
      else if (p->isType)
        noteNamed(p->name, NAMED_Type); // (`template<typename E> struct Bits { template<E Mask> struct Id; };`)
    }
  }

  // Whether it was not noted before (several threads note names at once).
  bool noteNamed(uint32_t symbol, uint8_t as)
  {
    if (symbol >= namedAs.size())
      return true;
    std::atomic_ref<uint8_t> named(namedAs[symbol]);
    return !(named.load(std::memory_order_relaxed) & as) && !(named.fetch_or(as, std::memory_order_relaxed) & as);
  }

  // A file's private names are in its own scope, which no entry of the global scope reaches: their templates' parameters
  // too (until 2026-11-30 `private template<i32 N>` kept N a constrained type parameter, so `times<5>(2)` had no candidate,
  // "a call that did not resolve": Unreal's UnrealNames.cpp, CompareDifferentIdsAlphabetically<ESearchCase::IgnoreCase>).
  void collectTemplateParamNames(unsigned threads)
  {
    namedAs.resize(symbols.size());
    collectTemplateParamNames(programScopes(), threads);
  }

  // What these scopes and the scopes inside them declare: the names of the template parameters, those left open, and each name that is a
  // type's or a concept's.
  void collectTemplateParamNames(const std::vector<Scope*>& scopes, unsigned threads)
  {
    auto names = [&](TemplateNames& found, Span<Decl*> params)
    {
      for (Decl* p : params)
        if (const uint32_t name = static_cast<TemplateParamDecl*>(p)->name; noteNamed(name, NAMED_Parameter))
          found.parameters.push_back(name);
    };
    auto collect = [&](TemplateNames& found, const Decl* d, Scope* scope)
    {
      names(found, d->templateParams);
      noteOpenParams(found.open, d->templateParams, scope);
    };
    auto ofName = [&](TemplateNames& found, Scope* scope, uint32_t symbol, const std::vector<Entry>& entries)
    {
      for (const Entry& e : entries)
      {
        if (declaresType(e.decl))
          noteNamed(symbol, NAMED_Type);
        else if (conceptOf(e.decl))
          noteNamed(symbol, NAMED_Concept);
        collect(found, e.decl, scope);
      }
    };
    auto ofScope = [&](TemplateNames& found, Scope* scope)
    {
      names(found, scope->templateParams);
      names(found, scope->headerParams);
      // A class's constructors, conversion functions and friends are no names of its scope (they are reached
      // through the class): their template parameters are classified here, or `template<Size N>
      // View(T (&a)[N])` kept N a constrained type parameter and the bound of its array no bound.
      if (scope->kind == ScopeKind::Class && scope->owner && scope->owner->kind == NodeKind::ClassDecl)
        for (Decl* m : static_cast<ClassDecl*>(scope->owner)->members)
          if ((m->flags & DF_Friend) || (m->kind == NodeKind::FunctionDecl && (m->flags & (DF_Constructor | DF_Conversion))))
            collect(found, m, scope);
      for (FunctionDecl* f : scope->outOfLineMembers)
        noteOpenParams(found.open, f->templateParams, lexicalScopeOf(f));
    };
    for (const TemplateNames& found : walkScopes<TemplateNames>(scopes, threads, true, ofName, ofScope))
    {
      openParams.insert(openParams.end(), found.open.begin(), found.open.end());
      templateParamNames.insert(found.parameters.begin(), found.parameters.end());
    }
  }

  // Tells the parameters left open apart, by their names alone (constantByName) all that these tell, before any lookup: one that
  // goes through a class's bases makes instances, whose argument for a parameter not told yet keeps a type of its own, an i32 1
  // for `usize N = 1`, and so another class than the instance made later. Until 2026-12-24 each was looked up, by the order of a
  // hash table: `struct User : Space<i64> { template<Mode M> i32 number() const; };`, with `template<typename T, usize N = 1>
  // struct Space : Holder<T>`, derived from no Space<i64> where its M came first (std::isBaseOf<Space<i64>, User> false),
  // silently, and in some runs only. The others are looked up in the order of their declarations.
  void classifyOpenParams()
  {
    std::erase_if(openParams, [&](const OpenParam& o) { return classifyTemplateParam(o.param, o.scope, o.siblings, {}, true); });
    classifyByLookup();
  }
  void classifyByLookup()
  {
    std::stable_sort(openParams.begin(), openParams.end(), [](const OpenParam& a, const OpenParam& b) { return declaredBefore(a.param, b.param); });
    for (const OpenParam& o : openParams)
      classifyTemplateParam(o.param, o.scope, o.siblings);
    openParams.clear();
  }

  // The same for the member templates of the classes that functions declare, each looked up, for what the function declares hides
  // the program's names: `enum class Kind { A, B }; struct Local { template<Kind K> static i32 get(); };`. Once the program's
  // own templates are told, whose instances these lookups may make.
  void classifyLocalTemplates()
  {
    std::sort(localTemplateScopes.begin(), localTemplateScopes.end(), [](const Scope* a, const Scope* b) { return declaredBefore(a->owner, b->owner); });
    collectTemplateParamNames(localTemplateScopes, 1);
    localTemplateScopes.clear();
    classifyByLookup();
  }

  // Whether a parameter whose type or concept is written so is a constant one, where the names of the program's types and concepts
  // tell it wherever the name is found: no concept has the name, or no type has it. Nothing otherwise, nor once the index is
  // finished (namedAs is empty then).
  std::optional<bool> constantByName(const QualifiedName& name) const
  {
    const uint32_t symbol = name.last().symbol;
    const uint8_t as = symbol < namedAs.size() ? namedAs[symbol] & (NAMED_Type | NAMED_Concept) : 0;
    if (as)
      return as == (NAMED_Type | NAMED_Concept) ? std::nullopt : std::optional<bool>(as == NAMED_Type);
    return !namedAs.empty() && name.parts.size() == 1 && !name.last().hasTemplateArgs && builtinByName(symbol) ? std::optional<bool>(true) : std::nullopt;
  }

  // `template<Kind K>`: the parser cannot tell a constant parameter of a named type from a
  // constrained type parameter (`template<Concept T>`) and takes it for the latter; a name that
  // turns out to be a type, not a concept, makes it a constant parameter of that type: a class
  // template's instance too (`template<Box<2> B>`, C++20 [temp.param] 6; until 2026-12-07 a type
  // parameter constrained by Box<2>, and a call giving it an object did not resolve), and a class
  // template named without arguments, a placeholder for a deduced class type (`template<FixedString S>`).
  // around: the parameter whose own list p is in, for a template template parameter's (siblings: those of that list).
  // byNameAlone: without a lookup. Whether p is told.
  bool classifyTemplateParam(TemplateParamDecl* p, Scope* scope, Span<Decl*> siblings, const std::vector<Decl*>& around = {}, bool byNameAlone = false)
  {
    const bool named = p->isType && p->valueType && p->valueType->kind == NodeKind::NamedType && !static_cast<NamedType*>(p->valueType)->name.empty();
    const bool told = tellTemplateParam(p, scope, siblings, around, byNameAlone);
    if (named && told && p->file)
      noteToldByName(static_cast<NamedType*>(p->valueType)->name.last().symbol, {p->file, p, !p->isType, [=, this]
      {
        const bool before = std::exchange(p->isType, true);
        tellTemplateParam(p, scope, siblings, around, false);
        return !std::exchange(p->isType, before);
      }});
    return told;
  }
  bool tellTemplateParam(TemplateParamDecl* p, Scope* scope, Span<Decl*> siblings, const std::vector<Decl*>& around, bool byNameAlone)
  {
    // `template<template<typename, Kind K> typename Store>`: K as a parameter of any template is told. (Until 2026-12-24 none
    // was, and nothing asked.)
    if (!p->innerParams.empty())
    {
      std::vector<Decl*> outer = around;
      for (Decl* sibling : siblings)
      {
        if (sibling == p)
          break;
        outer.push_back(sibling);
      }
      bool told = true;
      for (Decl* inner : p->innerParams)
        told = classifyTemplateParam(static_cast<TemplateParamDecl*>(inner), scope, p->innerParams, outer, byNameAlone) && told;
      return told;
    }
    if (!p->isType || !p->valueType || p->valueType->kind != NodeKind::NamedType)
      return true;
    const QualifiedName& name = static_cast<NamedType*>(p->valueType)->name;
    if (name.empty())
      return true;
    // `template<typename T, T V>`: an earlier type parameter of the same list. `template<typename T, T::Size S>`: a type that its
    // argument declares, whatever concept has that name, for a concept is no class's.
    auto names = [&](Decl* earlier)
    {
      auto* s = static_cast<TemplateParamDecl*>(earlier);
      return s->isType && s->name == name.parts[0].symbol;
    };
    bool ofEarlier = std::any_of(around.begin(), around.end(), names);
    for (size_t i = 0; i < siblings.size() && siblings[i] != p; ++i)
      ofEarlier |= names(siblings[i]);
    if (ofEarlier)
    {
      p->isType = false;
      return true;
    }
    const bool inFunction = declaredInFunction(p);
    if (const std::optional<bool> constant = inFunction ? std::nullopt : constantByName(name))
    {
      p->isType = !*constant;
      return true;
    }
    if (byNameAlone)
      return false;
    LocalStack ofParameter(p); // (its file's private names first, design.md 15: `template<Kind K>` with a private Kind)
    if (inFunction)
    {
      pushEnclosingTemplateParams(p->parent, ofParameter);
      pushEnclosingLocals(p, ofParameter);
    }
    Decl* d = throughUsing(lookupQualified(name, scope, &ofParameter, 0).decl, 0);
    if (d && declaresType(d))
      p->isType = false;
    // A type parameter of a template around this one, `template<typename E> struct Bits { template<E Mask> struct Id; };`
    // (Unreal's FBitManip::FRepMask). Until 2026-12-22 a type parameter constrained by E: `Id<5>` was "a template argument
    // for Id's Mask, a type parameter, is a value", and Mask an int whatever E is before that was an error.
    // So is `TT<i8>`, or `TT<i8>::Kind`, of a template template parameter TT.
    else if (d && d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isType &&
             (name.parts.size() > 1 || name.last().hasTemplateArgs || static_cast<TemplateParamDecl*>(d)->innerParams.empty()))
      p->isType = false;
    else if (!d && name.parts.size() == 1 && !name.last().hasTemplateArgs && builtinByName(name.parts[0].symbol))
      p->isType = false; // `template<typename T, size_t N>`: size_t is a type by its name
    else if (!d && name.parts.size() > 1) // `template<typename T, Traits<T>::Kind K>`, whose specializations alone declare Kind
    {
      QualifiedName qualifier = name;
      --qualifier.parts.count;
      const Decl* of = throughUsing(lookupQualified(qualifier, scope, &ofParameter, 0).decl, 0);
      p->isType = !of || of->kind == NodeKind::NamespaceDecl;
    }
    return true;
  }

  // A lambda's template parameters (`[]<u32 N>`, `[]<class T, T V>`), as a function template's: its scope, the function's
  // or the class's or namespace's it is written in. Until 2026-12-04 none was told: `u32 N` stayed a type parameter
  // constrained by u32, so a value given it kept its own type, an int, unconverted (`N - 5 > 0` false for N 4, sizeof(N) 4
  // for a usize N), silently. A whole index tells those its files' parses list (ParsedFile::templateLambdas); a compile
  // server's build, those of a body it grafts (GlobalScope::classifyLambdaTemplateParams) and of the functions, classes
  // and members it adds (indexLambdasIn).
  void classifyLambdaTemplateParams(LambdaExpr* l)
  {
    for (Decl* p : l->templateParams)
    {
      Scope* scope = lexicalScopeOf(p);
      if (p->parent && p->parent->kind == NodeKind::FunctionDecl)
        if (auto it = outOfLineScope.find(static_cast<FunctionDecl*>(p->parent)); it != outOfLineScope.end())
          scope = it->second; // `void A::f() { auto l = []<Size N>() {...}; }`: A's Size, as the body sees it
      classifyTemplateParam(static_cast<TemplateParamDecl*>(p), scope, l->templateParams);
    }
  }

  // The lambdas of a declaration that a compile server's build adds to the index, as finishIndex has a parsed file's: what the
  // body of one written outside any function declares (ParsedFile::typedLambdas) gets its scopes, and the template parameters
  // of each are told, with those of the member templates of the classes that the declaration's functions declare.
  void indexLambdasIn(Node* root)
  {
    forEachNode(root, [&](Node* n)
    {
      if (n->kind != NodeKind::LambdaExpr)
        return;
      auto* l = static_cast<LambdaExpr*>(n);
      indexOwnFunction(l);
      if (!l->templateParams.empty())
        classifyLambdaTemplateParams(l);
    });
    classifyLocalTemplates();
  }

  // The classes and enumerations that l declares, written outside any function: in the scope that its body's names are looked up
  // from.
  void indexOwnFunction(LambdaExpr* l)
  {
    if (auto* own = static_cast<FunctionDecl*>(l->ownFunction); own && own->declaresTypes)
      indexFunctionLocalTypes(own, lexicalScopeOf(own));
  }

  // The class `class ScaleTag` declares where nothing named ScaleTag is visible: one per namespace
  // scope and name, with its name and namespace, so that it mangles and prints as written, and no
  // definition, as C++'s is incomplete (only its identity matters to a tag). Until 2026-12-01 it was
  // an empty class, and `sizeof(struct Missing)` of a name nothing declares, a misspelt class's, 1.
  ClassDecl* getOrCreateTag(Scope* scope, uint32_t symbol)
  {
    DraftKey key{scope, symbol};
    DraftShard& shard = tagShards[symbol % draftShardCount];
    {
      std::lock_guard lock(shard.mutex);
      if (auto it = shard.map.find(key); it != shard.map.end())
        return it->second;
    }
    auto cd = std::make_unique<ClassDecl>();
    cd->kind = NodeKind::ClassDecl;
    cd->keyword = Kw::class_;
    cd->parent = scope->owner;
    ClassDecl* raw = cd.get();
    {
      std::lock_guard lock(draftStorageMutex);
      NamePart& part = tagNames.emplace_back();
      part.symbol = symbol;
      cd->name.parts = Span<NamePart>{&part, 1};
      draftClasses.push_back(std::move(cd));
    }
    std::lock_guard lock(shard.mutex);
    auto [it, inserted] = shard.map.emplace(key, raw);
    return it->second; // If another thread beat us, theirs.
  }

  // Whether an alias is C's `typedef struct Handle Handle;`, a typedef of the class of its own name. That class is what
  // `struct Handle` names wherever the lookup finds the typedef ([dcl.typedef] 3), and what the typedef itself names. (t:
  // the type looked up, which is not to be the typedef's own.) Until 2026-12-22 one written in a namespace was that
  // namespace's class: libheif's C++ header has `struct heif_image_handle* handle;` in namespace heif, and no constructor
  // took it.
  bool aliasOfItsTag(const Decl* alias, const NamedType* t) const
  {
    const Type* type = alias->kind == NodeKind::UsingAliasDecl ? static_cast<const UsingAliasDecl*>(alias)->type : static_cast<const VariableDecl*>(alias)->type;
    if (!type || type == t || type->kind != NodeKind::NamedType)
      return false;
    auto* named = static_cast<const NamedType*>(type);
    return named->elaborated && named->name.parts.size() == 1 && !named->name.global && !named->name.parts[0].hasTemplateArgs &&
           named->name.parts[0].symbol == t->name.parts[0].symbol;
  }

  // The class the index declared for an elaborated type specifier (declareElaborated), the one getOrCreateTag gives for
  // its namespace and name too.
  void adoptTag(Scope* scope, uint32_t symbol, ClassDecl* c)
  {
    DraftShard& shard = tagShards[symbol % draftShardCount];
    std::lock_guard lock(shard.mutex);
    shard.map.emplace(DraftKey{scope, symbol}, c);
  }

  // The class getOrCreateTag made for a namespace and name already, if any.
  ClassDecl* madeTag(Scope* scope, uint32_t symbol)
  {
    DraftShard& shard = tagShards[symbol % draftShardCount];
    std::lock_guard lock(shard.mutex);
    auto it = shard.map.find(DraftKey{scope, symbol});
    return it == shard.map.end() ? nullptr : it->second;
  }

  ClassDecl* getOrCreateDraft(Scope* scope, uint32_t symbol)
  {
    DraftKey key{scope, symbol};
    DraftShard& shard = draftShards[symbol % draftShardCount];
    {
      std::lock_guard lock(shard.mutex);
      auto it = shard.map.find(key);
      if (it != shard.map.end())
        return it->second;
    }
    auto cd = std::make_unique<ClassDecl>();
    cd->kind = NodeKind::ClassDecl;
    cd->attributes = ATTR_Draft;
    cd->name.parts = {};
    cd->ownScope = new Scope(ScopeKind::Class, scope, cd.get(), 4);
    cd->ownScope->name = symbol;
    ClassDecl* raw = cd.get();
    {
      std::lock_guard lock(draftStorageMutex);
      draftClasses.push_back(std::move(cd));
    }
    {
      std::lock_guard lock(shard.mutex);
      auto [it, inserted] = shard.map.emplace(key, raw);
      return it->second; // If another thread beat us, return theirs.
    }
  }

  // The hash of an instance key (pointers appended as bytes): eight bytes at a time, where
  // std::hash<std::string> takes them one by one (the instance maps were 8% of the front end).
  struct PointerKeyHash
  {
    using is_transparent = void; // (claimInstance looks a key on its stack up: std::string_view)
    size_t operator()(const std::string& key) const { return (*this)(std::string_view(key)); }
    size_t operator()(std::string_view key) const
    {
      uint64_t h = 0x9E3779B97F4A7C15ull ^ key.size();
      size_t i = 0;
      for (; i + 8 <= key.size(); i += 8)
      {
        uint64_t w;
        memcpy(&w, key.data() + i, 8);
        h = (h ^ w) * 0xFF51AFD7ED558CCDull;
        h ^= h >> 32;
      }
      for (; i < key.size(); ++i)
        h = (h ^ (unsigned char)key[i]) * 0x100000001B3ull;
      return size_t(h ^ (h >> 29));
    }
  };

  // ---- instantiations' own bodies (docs/design.md, "Instantiations own their typed bodies") ----
  // One record per (function, arguments, `this` type): the copy of the function's nodes typed for
  // them, built once by whichever asks first (the checker's instantiation checks, or codegen for an
  // instantiation the checker did not reach) and read by everyone after.
  // A function instance's check queued while the files are resolved (Walker::instantiateFunction):
  // what running it later needs.
  struct FunctionInstanceTask
  {
    FunctionDecl* f;
    FunctionDecl* def;
    Subst full, defFull;
    Scope* bodyScope;
    const Ty* bodyThis;
    const ParsedFile* requestFile;
    uint32_t requestToken;
    int depth;
    const ParsedFile* rootFile = nullptr; // Walker::rootFile
    uint32_t rootToken = UINT32_MAX;
  };
  // What a check of a class template's instance, or of a member of it, needs: the class, and the walk that asked for it.
  struct ClassInstanceTask
  {
    const Ty* classTy = nullptr;
    const ParsedFile* requestFile = nullptr;
    uint32_t requestToken = UINT32_MAX;
    int depth = 0;
    const ParsedFile* rootFile = nullptr; // Walker::rootFile
    uint32_t rootToken = UINT32_MAX;
  };
  struct InstanceRecord
  {
    // How it was checked, for checking it again when its template's body changes (a compile
    // server's build keeps it: step 4). A member of a class instance (member) or a function instance.
    struct Recheck
    {
      bool member = false;
      FunctionDecl* source = nullptr;          // the declaration whose body was copied
      std::unique_ptr<FunctionInstanceTask> task; // a function instance's
      // a member's walker, as set up
      Scope* scope = nullptr;
      const Ty* thisType = nullptr;
      Subst subst;
      std::vector<LocalStack::Item> locals;
      std::vector<LocalStack::ClassFrame> classFrames;
      const ParsedFile* file = nullptr; // the template's: walked in its tokens and text as they are now (a graft replaces them)
      int depth = 0;
      const ParsedFile* requestFile = nullptr;
      uint32_t requestToken = UINT32_MAX;
      const ParsedFile* rootFile = nullptr; // Walker::rootFile
      uint32_t rootToken = UINT32_MAX;
      const ParsedFile* statsFile = nullptr; // (ResolveStats::file)
      bool collectWhy = false;
      const Ty* lambdaTy = nullptr; // a generic lambda's call operator: its closure type (subst: its own arguments)
      // Where it was asked for (requestFile's token and rootFile's, a function instance's those of its task): each token's offset, and
      // the number of edits its file had had then. An edit of that file since moves the token (Impl::tokenNow).
      uint32_t requestOffset = UINT32_MAX, requestEdits = 0, rootOffset = UINT32_MAX, rootEdits = 0;
    };
    // Notes in recheck where it was asked for, by the files' tokens now.
    void noteAskedAt(const ParsedFile* requestFile, uint32_t requestToken, const ParsedFile* rootFile, uint32_t rootToken);
    // Whether the copy keeps the types that the function's code declares (Walker::runFunctionInstance): that of a function that is no
    // template, typed for its result. They are the function's, and stay when its copy is taken out or made again.
    bool keepsTypes() const { return this->recheck && this->recheck->task && this->recheck->task->full.pairs.empty(); }

    std::atomic<int> state{0}; // 1 being built (by owner), 2 built
    std::atomic<std::thread::id> owner; // who builds it: its claimer, or whoever takes its queued check over (none while queued)
    int level = 0;                      // cachedLevels as its owner began
    void buildHere()
    {
      this->level = cachedLevels;
      this->owner = std::this_thread::get_id();
    }
    std::atomic<int> queued{0};         // 1: its check is queued, not started; taken by whoever exchanges it to 0 first
    bool again = false;                 // a server's edit checks it again, and has not yet (GlobalScope::recheckInstancesOf, checkAgain)
    bool late = false;                  // made after the resolve (by codegen): a clean resolve may not make it (step 3b)
    bool constant = false;              // the copy of a constant's expression that the evaluator reads (constWalkedCopy)
    bool forItsAsker = false;           // that copy was typed for who asked first alone, and is not kept: each asker has its own
    std::atomic<bool> generated{false}; // code generation asked for it (claimInstance): what it wrote may be made of it
    bool left = false;                  // late since an edit after which no walk asks for it, while code generation may hold it (keptForCodegen)
    std::unique_ptr<Recheck> recheck;
    const Decl* of = nullptr; // what it is an instance of (claimInstance's f)
    // Where the program's own code asked for it in the end, through the instances that asked for one
    // another (Walker::rootFile; null when no walk of the program's code did: codegen's)
    const ParsedFile* rootFile = nullptr;
    uint32_t rootToken = UINT32_MAX;
    std::unique_ptr<FunctionInstanceTask> task;
    std::unique_ptr<ClassInstanceTask> memberTask; // a member's queued check, until it runs (demandMember)
    FunctionDecl* body = nullptr;
    const Ty* deducedReturn = nullptr; // what the body's returns deduced, for an `auto` function
    Expr* init = nullptr;              // for a variable: its initializer's copy (GlobalScope::instanceInitializer)
    LambdaExpr* lambda = nullptr;      // for a generic lambda's call operator: the copy of its body (checkLambdaInstance)
    Dependencies deps;                 // what its walk read (step 2 of the persistent compiler)
    uint8_t counted = 0;               // the report's counters it added to: 1 instBodies, 2 instFunctions (a server's edit that drops it takes them off)
    uint8_t shard = 0;                 // its place in instanceShards, and its key there (null once taken out: takeOutInstance)
    const std::string* key = nullptr;
    // Whether it is the copy of the initializer of a constant that is no template's: typed as the constant's own walk types it, from what that
    // walk reads. (Its key has the constant and `this` alone: InstanceKey.)
    // Or of the value of an enumerator that is no template's.
    bool ofPlainConstant() const
    {
      return constant && of && (of->kind == NodeKind::VariableDecl || of->kind == NodeKind::EnumeratorDecl) && key && key->size() == 16;
    }
  };
  // The token of a kept file that was at offset when the file had had editsThen edits: lostStatsPlace when one since replaced it.
  static uint32_t tokenNow(const ParsedFile* file, uint32_t offset, uint32_t editsThen);
  std::atomic<bool> askerPlaceLost{false}; // an error of an instance's was to say where the instance was asked for, a place an edit replaced (checkerPlaceLost)
  struct InstanceShard
  {
    std::mutex mutex;
    std::unordered_map<std::string, std::unique_ptr<InstanceRecord>, PointerKeyHash, std::equal_to<>> map; // key: f, this type, sorted argument pointers
    std::vector<std::pair<InstanceRecord*, const ParsedFile*>> toList; // in a compile server: not in recordsByFile yet
  };
  static constexpr size_t instanceShardCount = 64;
  InstanceShard instanceShards[instanceShardCount];
  // A compile server's records by the file whose nodes they hold copies of: that of the declaration a record is of (claimInstance), and,
  // where the body copied is written in another file, that one too (noteCopied). One that is taken out stays listed. An edit asks which
  // copies are of a changed file's nodes and which instances are of a few declarations, three to five times (recordsWhere). Until
  // 2026-12-30 each of these questions went over every instance of the program, on all threads: 5 of the 130 ms that a small edit of a program
  // of 4,600 files took.
  struct RecordsOfFile
  {
    std::vector<InstanceRecord*> records;
    bool mayRepeat = false; // (a body copied again is listed again)
  };
  std::mutex recordsByFileMutex;
  std::unordered_map<const ParsedFile*, RecordsOfFile> recordsByFile;
  std::atomic<bool> recordsUnlisted{false}; // some are not listed: made in a process of its own, whose program the language server may ask
  void noteCopied(InstanceRecord* record)
  {
    const ParsedFile* file = record->body ? record->body->file : nullptr;
    if (!recordingDependencies || !file || !record->of || file == record->of->file)
      return;
    InstanceShard& shard = instanceShards[record->shard];
    std::lock_guard lock(shard.mutex);
    shard.toList.push_back({record, file});
  }
  void listRecords();
  std::vector<InstanceRecord*> recordsWhere(std::vector<const ParsedFile*> files, const std::function<bool(const InstanceRecord*)>& wanted);
  std::vector<InstanceRecord*> recordsOf(const std::unordered_set<const Decl*>& declarations);
  // In a compile server, the types that the walk of a copy which keeps the classes declared in it (InstanceCopier::keepClosures) gave the
  // variables copied (Walker::typeVariable), by the copy's record: GlobalScope::giveTypesAgain.
  using TypesGiven = std::vector<std::pair<VariableDecl*, const Ty*>>;
  std::mutex typesGivenMutex;
  std::unordered_map<const InstanceRecord*, TypesGiven> typesGiven;
  void noteTypesGiven(const InstanceRecord* by, TypesGiven given)
  {
    if (!recordingDependencies)
      return;
    std::lock_guard lock(typesGivenMutex);
    if (given.empty())
      typesGiven.erase(by); // (a copy made again, of a function that an edit changed)
    else
      typesGiven[by] = std::move(given);
  }
  // An initializer that a constant evaluation reads in an instance (readInstanceInitializer), of that no walk need have checked:
  // of's, a variable's, or the default argument of its parameter, where of declares a function whose definition stands elsewhere
  // (the instance that runs is the definition's, which has none). One for each and the instance's arguments, whose address the
  // evaluations note as that of an instance's function's copy they run (ranInChecker), kept for the GlobalScope's life. The
  // evaluation takes the value from a copy typed alone (typeInitializerCopy) or from the declaration; the check waits for the end of
  // the walks (checkReadInitializers), as one made in the middle of an evaluation would wait for other threads' evaluations.
  struct InitializerRead
  {
    Decl* of = nullptr;
    size_t parameter = 0;
    Subst subst;
    bool again = false; // its check was taken out by a compile server's edit
  };
  struct InitializerReadShard
  {
    std::mutex mutex;
    std::unordered_map<std::string, std::unique_ptr<InitializerRead>, PointerKeyHash> reads; // key: of, the parameter, the arguments
  };
  InitializerReadShard initializerReads[16];
  std::vector<std::unique_ptr<InitializerRead>> droppedInitializerReads; // (of declarations an edit took out: no address is used again)
  std::mutex uncheckedInitializersMutex;
  std::vector<InitializerRead*> uncheckedInitializers;
  // Those of declarations that a compile server's edit took out: what read them is walked again, or gone too.
  void dropInitializerReads(const std::unordered_set<const Decl*>& removed)
  {
    std::scoped_lock lock(checkerErrorsMutex, uncheckedInitializersMutex);
    std::erase_if(uncheckedInitializers, [&](const InitializerRead* read) { return removed.count(read->of) != 0; });
    for (InitializerReadShard& shard : initializerReads)
      for (auto it = shard.reads.begin(); it != shard.reads.end();)
        if (removed.count(it->second->of))
        {
          initializerChecks.erase(it->second.get());
          droppedInitializerReads.push_back(std::move(it->second));
          it = shard.reads.erase(it);
        }
        else
          ++it;
  }

  // A thread's last answers of claimInstance by key (direct-mapped): an instance asked for again (92%
  // of the game's 1,288,637 requests) is found without its shard's lock and without allocating. An
  // entry holds for one generation of the table: one is a GlobalScope's life (a new one may reuse
  // addresses) until a record leaves the table (takeOutInstance).
  static inline std::atomic<uint64_t> instanceGeneration{1};
  struct InstanceCacheEntry
  {
    uint64_t generation = 0;
    size_t hash = 0;
    uint32_t size = 0;
    char key[16 + 16 * 6];
    InstanceRecord* record = nullptr;
  };
  static constexpr size_t instanceCacheSize = 1024;
  // Instances a compile server's edit took out of the table: kept, not freed, so that no address the recorded reads mention is
  // ever another record's.
  std::vector<std::unique_ptr<InstanceRecord>> droppedInstances;
  void takeOutInstance(InstanceRecord* record)
  {
    noteInstanceDropped(record);
    InstanceShard& shard = instanceShards[record->shard];
    std::lock_guard lock(shard.mutex);
    auto it = shard.map.find(*record->key);
    droppedInstances.push_back(std::move(it->second));
    shard.map.erase(it);
    record->key = nullptr;
    instanceGeneration.fetch_add(1, std::memory_order_acq_rel); // (no thread's claimInstance answers with it now)
  }

  // The instances that code generation alone asked for (late) whose checks reported errors of their own, a generic lambda's
  // static_assert's, or left a static_assert to the code generator's layouts, which may fail there. (An instance's function's are its
  // copy's, instanceAssertErrors, and an initializer's its check's, instanceInitializerErrors.)
  std::vector<InstanceRecord*> lateWithErrors()
  {
    std::unordered_set<const void*> units;
    {
      std::lock_guard lock(checkerErrorsMutex);
      for (const auto& [error, of] : checkerErrorSet)
        units.insert(of.begin(), of.end());
      for (const LayoutAssert& a : layoutAsserts)
        if (a.unit)
          units.insert(a.unit);
    }
    std::vector<InstanceRecord*> out;
    if (units.empty())
      return out;
    for (InstanceShard& shard : instanceShards)
    {
      std::lock_guard lock(shard.mutex);
      for (const auto& [key, record] : shard.map)
        if (record->late && units.count(&record->deps))
          out.push_back(record.get());
    }
    return out;
  }

  // An instance's key in instanceShards, on the stack for up to 8 arguments: f, the this type, the argument pairs sorted.
  struct InstanceKey
  {
    InstanceKey(const Decl* f, const Subst& subst, const Ty* thisType)
    {
      size_t n = subst.pairs.size();
      std::pair<const void*, const void*> fewPairs[8];
      std::vector<std::pair<const void*, const void*>> manyPairs;
      std::pair<const void*, const void*>* pairs = n <= std::size(fewPairs) ? fewPairs : (manyPairs.resize(n), manyPairs.data());
      for (size_t i = 0; i < n; ++i)
        pairs[i] = {subst.pairs[i].param, subst.pairs[i].type};
      std::sort(pairs, pairs + n);
      this->size = 16 + 16 * n;
      this->bytes = this->size <= sizeof this->few ? this->few : (this->many.resize(this->size), this->many.data());
      memcpy(this->bytes, &f, 8);
      memcpy(this->bytes + 8, &thisType, 8);
      for (size_t i = 0; i < n; ++i)
      {
        memcpy(this->bytes + 16 + 16 * i, &pairs[i].first, 8);
        memcpy(this->bytes + 24 + 16 * i, &pairs[i].second, 8);
      }
      this->hash = PointerKeyHash()(this->view());
    }
    InstanceKey(const InstanceKey&) = delete;
    std::string_view view() const { return std::string_view(this->bytes, this->size); }
    size_t shard() const { return (this->hash >> 58) % instanceShardCount; } // the top bits: the map inside buckets by the low ones

    char few[16 + 16 * 8];
    std::string many;
    char* bytes;
    size_t size, hash;
  };

  // The record there is of an instantiation (claimInstance's), null for none.
  InstanceRecord* findInstance(const Decl* f, const Subst& subst, const Ty* thisType)
  {
    const InstanceKey key(f, subst, thisType);
    InstanceShard& shard = instanceShards[key.shard()];
    std::lock_guard lock(shard.mutex);
    auto it = shard.map.find(key.view());
    return it != shard.map.end() ? it->second.get() : nullptr;
  }

  // The record of f's instantiation for subst with `this` of thisType (null: none), whatever the
  // order of subst's pairs; producer: the caller just claimed it and builds it. f: a function, or
  // a variable whose initializer is instantiated.
  InstanceRecord* claimInstance(const Decl* f, const Subst& subst, const Ty* thisType, bool& producer)
  {
    const InstanceKey own(f, subst, thisType);
    const char* key = own.bytes;
    const size_t size = own.size, hash = own.hash;
    const std::string_view keyView = own.view();
    auto found = [&](InstanceRecord* record)
    {
      producer = false;
      const bool rewalk = rewalking.load(std::memory_order_relaxed);
      if (record->late && rewalk)
        askedLate({record, nullptr});
      if (!rewalk && afterResolve.load(std::memory_order_relaxed) && !record->generated.load(std::memory_order_relaxed))
        record->generated.store(true, std::memory_order_relaxed);
      recordUse(USE_Instance, record);
      return record;
    };
    // This thread's cache: a record the table held for this key in this generation is still its.
    thread_local std::unique_ptr<InstanceCacheEntry[]> cache;
    uint64_t generation = instanceGeneration.load(std::memory_order_acquire);
    InstanceCacheEntry* cached = nullptr;
    if (size <= sizeof(InstanceCacheEntry::key))
    {
      if (!cache)
        cache = std::make_unique<InstanceCacheEntry[]>(instanceCacheSize);
      cached = &cache[hash % instanceCacheSize];
      if (cached->generation == generation && cached->hash == hash && cached->size == size && !memcmp(cached->key, key, size))
        return found(cached->record);
    }
    auto remember = [&](InstanceRecord* record)
    {
      if (!cached)
        return;
      cached->generation = generation;
      cached->hash = hash;
      cached->size = uint32_t(size);
      memcpy(cached->key, key, size);
      cached->record = record;
    };
    InstanceShard& shard = instanceShards[own.shard()];
    std::lock_guard lock(shard.mutex);
    if (auto it = shard.map.find(keyView); it != shard.map.end())
    {
      remember(it->second.get());
      return found(it->second.get());
    }
    auto& [ownKey, slot] = *shard.map.emplace(std::string(keyView), std::make_unique<InstanceRecord>()).first;
    slot->late = afterResolve.load(std::memory_order_relaxed) && !rewalking.load(std::memory_order_relaxed);
    slot->generated.store(slot->late, std::memory_order_relaxed);
    slot->of = f;
    slot->shard = uint8_t(&shard - instanceShards);
    slot->key = &ownKey;
    if (recordingDependencies)
      shard.toList.push_back({slot.get(), f->file});
    else if (!recordsUnlisted.load(std::memory_order_relaxed))
      recordsUnlisted.store(true, std::memory_order_relaxed);
    noteInstanceMade(slot.get(), USE_Instance, &slot->deps);
    // (Made by a rewalk: a build from scratch makes it too; what the old walks asked for and no one
    // uses now goes, GlobalScope::dropUnusedInstances.)
    if (rewalking.load(std::memory_order_relaxed))
    {
      std::lock_guard made(rewalkMadeMutex);
      rewalkRecords.push_back(slot.get());
    }
    slot->buildHere();
    slot->state.store(1, std::memory_order_relaxed);
    producer = true;
    recordUse(USE_Instance, slot.get());
    return slot.get();
  }

  // A copy of f's own nodes for one instantiation, its local classes and enums given scopes of
  // their own under scope (the copy is typed next). An out-of-line definition takes `static` and
  // `virtual` from its declaration first, so that the copy has them. keepTypes: f is no template's, and the types that its code
  // declares are the copy's too (InstanceCopier::keepClosures); originals takes f's variables (InstanceCopier::originals).
  FunctionDecl* copyInstance(FunctionDecl* f, Scope* scope, const Subst& subst, bool keepTypes = false, InstanceCopier::Variables* originals = nullptr)
  {
    declarationOfDefinition(f);
    InstanceCopier copier(instanceArena());
    copier.keepClosures = keepTypes;
    FunctionDecl* copy = copier.function(f);
    noteSharedLocals(copier);
    copy->instanceMark = instanceMarkOf(subst);
    indexCopy(copier, copy, scope, &subst, copy);
    if (originals)
      *originals = std::move(copier.originals);
    return copy;
  }

  // An instantiation's mark: a hash of its arguments as printed (with their classes' full paths), in
  // parameter-name order, the same in every run; 0 for none. A lambda type in it carries the same
  // (its instance), and the names of its local classes too (FunctionDecl::instanceMark).
  uint64_t instanceMarkOf(const Subst& subst)
  {
    if (subst.pairs.empty())
      return 0;
    std::vector<std::string> printed;
    for (const Subst::Pair& p : subst.pairs)
      if (p.param && p.param->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(p.param)->name != UINT32_MAX)
        printed.push_back(std::string(symbols.name(static_cast<TemplateParamDecl*>(p.param)->name)) + "=" +
                          (p.type ? types.toString(p.type, &symbols, true) : std::string("?")));
    std::sort(printed.begin(), printed.end());
    uint64_t h = 1469598103934665603ull;
    for (const std::string& p : printed)
      for (unsigned char c : p + ";")
        h = (h ^ c) * 1099511628211ull;
    return h ? h : 1;
  }

  // GlobalScope::programAllocationFunctions, replacedAllocation, globalDeallocation.
  bool programAllocationFunctions()
  {
    for (uint32_t s : {symOperatorNew, symOperatorNewArray, symOperatorDelete, symOperatorDeleteArray})
    {
      Lookup l;
      if (!lookupInScope(&root, s, l, 0))
        continue;
      auto own = [](const Decl* d) { return d && d->kind == NodeKind::FunctionDecl && d->file && !d->file->isLibrary && !d->file->isImported; };
      if (l.overloads)
      {
        for (const Entry& e : *l.overloads)
          if (own(e.decl))
            return true;
      }
      else if (own(l.decl))
        return true;
    }
    return false;
  }

  // Whether the program declares a global operator new or new[] whose parameter at position (1 for the first placement
  // argument) is a reference, which `new (this) T` gives the object to: C++'s `new (*this) T` (Unreal's TChunkedArray's
  // `operator new(size_t, TChunkedArray&)`, MemStack's `operator new(size_t, FMemStackBase&, int32)`).
  bool allocationTakesAnObject(size_t position)
  {
    auto takes = [&](const Decl* d)
    {
      if (!d || d->kind != NodeKind::FunctionDecl || !d->file || d->file->isLibrary || d->file->isImported)
        return false;
      const auto* f = static_cast<const FunctionDecl*>(d);
      const Type* t = position < f->params.size() ? static_cast<const ParamDecl*>(f->params[position])->type : nullptr;
      return t && (t->kind == NodeKind::LRefType || t->kind == NodeKind::RRefType);
    };
    for (uint32_t s : {symOperatorNew, symOperatorNewArray})
    {
      Lookup l;
      if (!lookupInScope(&root, s, l, 0))
        continue;
      if (l.overloads)
      {
        for (const Entry& e : *l.overloads)
          if (takes(e.decl))
            return true;
      }
      else if (takes(l.decl))
        return true;
    }
    return false;
  }

  bool replacedAllocation(const FunctionDecl* f)
  {
    if (!f || !f->file || !f->file->isLibrary || f->name.parts.size() != 1 || f->name.last().special != 0 || (f->parent && f->parent->kind != NodeKind::NamespaceDecl))
      return false;
    uint32_t s = f->name.last().symbol;
    if (s != symOperatorNew && s != symOperatorNewArray && s != symOperatorDelete && s != symOperatorDeleteArray)
      return false;
    Lookup l;
    if (!lookupInScope(&root, s, l, 0) || !l.overloads)
      return false;
    const Ty* mine = declaredTypeOf(const_cast<FunctionDecl*>(f), nullptr, 0);
    for (const Entry& e : *l.overloads)
    {
      if (!e.decl || e.decl == f || e.decl->kind != NodeKind::FunctionDecl || !e.decl->file || e.decl->file->isLibrary || e.decl->file->isImported)
        continue;
      const Ty* theirs = declaredTypeOf(e.decl, nullptr, 0);
      if (mine && theirs && mine->kind == TyKind::Function && theirs->kind == TyKind::Function && mine->args.size() == theirs->args.size() &&
          std::equal(mine->args.begin(), mine->args.end(), theirs->args.begin()))
        return true;
    }
    return false;
  }

  FunctionDecl* globalDeallocation(bool array, bool sized, bool aligned)
  {
    Lookup l;
    if (!lookupInScope(&root, array ? symOperatorDeleteArray : symOperatorDelete, l, 0))
      return nullptr;
    std::vector<Decl*> all;
    if (l.overloads)
      for (const Entry& e : *l.overloads)
        all.push_back(e.decl);
    else
      all.push_back(l.decl);
    // A usual one: `operator delete(void*)`, or `operator delete(void*, size_t)` when sized, never a placement form of two
    // parameters (until 2026-11-29 the first of those was called with the size: Unreal's `operator delete(void*, const
    // FSparseArrayAllocationInfo&)`; library/usual_operator_delete_is_never_a_placement_form); for an over-aligned type's
    // block, aligned, the ones taking a std::align_val_t last, `(void*, align_val_t)` and `(void*, size_t, align_val_t)`
    Decl* alignDecl = aligned ? libraryDecl("align_val_t", NodeKind::EnumDecl) : nullptr;
    const Ty* alignTy = alignDecl ? selfType(alignDecl) : nullptr;
    if (aligned && !alignTy)
      return nullptr;
    auto paramIs = [&](FunctionDecl* f, size_t i, const Ty* want)
    {
      const Ty* p = declaredTypeOf(f->params[i], nullptr, 0);
      return p && types.unqualified(types.stripRef(p)) == want;
    };
    for (Decl* d : all)
    {
      if (!d || d->kind != NodeKind::FunctionDecl || replacedAllocation(static_cast<FunctionDecl*>(d)))
        continue;
      auto* f = static_cast<FunctionDecl*>(d);
      if (f->params.size() != 1u + (sized ? 1u : 0u) + (aligned ? 1u : 0u) || !f->templateParams.empty())
        continue;
      if ((!sized || paramIs(f, 1, types.sizeType())) && (!aligned || paramIs(f, f->params.size() - 1, alignTy)))
        return f;
    }
    return nullptr;
  }

  // The class a member (possibly defined out of line) belongs to (GlobalScope::owningClass).
  Decl* owningClassOf(Decl* d)
  {
    if (!d)
      return nullptr;
    if (d->parent && (d->parent->kind == NodeKind::ClassDecl || d->parent->kind == NodeKind::EnumDecl))
      return d->parent;
    if (d->kind == NodeKind::FunctionDecl)
    {
      auto* f = static_cast<FunctionDecl*>(d);
      if (f->name.parts.size() > 1)
      {
        if (auto it = specializationMembers.find(f); it != specializationMembers.end())
          return it->second->owner; // `int Flag<true>::value() {...}`: the specialisation's member
        QualifiedName qualifier = f->name;
        qualifier.parts.count -= 1;
        LocalStack params(f);
        for (Decl* p : f->templateParams)
          params.push(static_cast<TemplateParamDecl*>(p)->name, p);
        Lookup l = lookupQualified(qualifier, lexicalScopeOf(f), &params, 0);
        // (an instance's copy of a specialisation's member; until 2026-12-22 the primary template's, which granted it no
        // access to its own class: GTEngine's `Real& LexicoArray2<true, Real>::operator()(int r, int c) { return
        // mMatrix[c + mNumCols*r]; }`, "LexicoArray2::mMatrix is private, named in LexicoArray2::operator()")
        if (Scope* special = copiedSpecializationScope(f, qualifier, l, params))
          return special->owner;
        if (l.scope && (l.scope->kind == ScopeKind::Class || l.scope->kind == ScopeKind::Enum)) // (a kpp enum's method too)
          return l.scope->owner;
      }
    }
    return nullptr;
  }

  // `auto C::operator<=>(const C&) const = default;` of its class's `auto operator<=>(const C&) const;`: the definition
  // returns the ordering (computeDeclaredType), the declaration `auto` until the definition defaults it too
  // (GlobalScope::settleDefaulted, which finds it here), so their parameters and qualifiers decide.
  bool defaultedThreeWayOf(FunctionDecl* def, FunctionDecl* decl)
  {
    if (!(def->flags & DF_Default) || !autoThreeWay(def) || !autoThreeWay(decl) ||
        (def->flags & (DF_Const | DF_Volatile)) != (decl->flags & (DF_Const | DF_Volatile)))
      return false;
    const Ty* dt = typeAs(def, decl);
    const Ty* mt = matchedType(decl);
    if (!dt || !mt || dt->kind != TyKind::Function || mt->kind != TyKind::Function || dt->args.size() != mt->args.size() ||
        dt->variadic != mt->variadic)
      return false;
    for (size_t i = 0; i < dt->args.size(); ++i)
      if (dt->args[i] != mt->args[i])
        return false;
    return true;
  }

  // The in-class declaration of an out-of-line member definition, whose `static` and `virtual`
  // def takes (GlobalScope::declarationOf); null when there is none.
  FunctionDecl* declarationOfDefinition(FunctionDecl* def)
  {
    if (!def || def->name.parts.size() <= 1)
      return nullptr;
    Decl* cls = owningClassOf(def);
    if (!cls || !cls->ownScope)
      return nullptr;
    uint32_t symbol = functionSymbol(def->name);
    if (const std::vector<Entry>* entries = cls->ownScope->find(symbol))
      for (const Entry& e : *entries)
      {
        if (!e.decl || e.decl->kind != NodeKind::FunctionDecl || e.decl == def)
          continue;
        auto* decl = static_cast<FunctionDecl*>(e.decl);
        if (decl->body)
          continue;
        // (`f() &` and `f() &&`: two)
        if (decl->refQualifier == def->refQualifier &&
            ((typeAs(def, decl) == matchedType(decl) && definesDeclaration(def, decl, cls)) || defaultedThreeWayOf(def, decl)))
        {
          uint32_t taken = decl->flags & (DF_Static | DF_Virtual);
          if ((def->flags & taken) != taken)
            def->flags |= taken; // written once (codegen settles it before emitting on several threads)
          return decl;
        }
      }
    return nullptr;
  }
  std::mutex instanceArenasMutex;
  std::vector<std::unique_ptr<Arena>> instanceArenas;
  // This resolver's number among the process's (a compile server makes one for each build from scratch). What a thread
  // keeps for a resolver, its arena, is told by it and not by the resolver's address, which a later resolver is given
  // once the earlier one is freed with its arenas: then the thread copied into a freed arena (a server's build from
  // scratch after one that was not incremental, its predecessor freed on a thread of its own, aborted copying a
  // requires-expression with an arena's garbage capacity).
  static inline std::atomic<uint64_t> resolversMade{0};
  const uint64_t number = ++resolversMade;
  // The arena this thread copies instantiations' bodies into (one per thread: no locking per node).
  Arena& instanceArena()
  {
    thread_local Arena* mine = nullptr;
    thread_local uint64_t owner = 0;
    if (!mine || owner != number)
    {
      std::lock_guard lock(instanceArenasMutex);
      instanceArenas.push_back(std::make_unique<Arena>());
      mine = instanceArenas.back().get();
      owner = number;
    }
    return *mine;
  }

  // ---- template instantiations: each (template, arguments) pair is checked exactly once ----
  struct Instantiation
  {
    std::atomic<int> state{0}; // 0 claimed-not-started is never visible: created in state 1 by the producer.
    std::thread::id owner;
    bool late = false; // made after the resolve (by codegen)
    const Ty* deducedReturn = nullptr; // For function templates with `auto` return.
    Dependencies deps; // what checking it read
    const Ty* classTy = nullptr; // a class instance's type (its template's declaration: classTy->decl)
    bool counted = false;        // added to instClasses
    bool gone = false;           // taken out of the tables (takeOutClass)
  };
  struct InstShard
  {
    std::mutex mutex;
    std::unordered_map<const Ty*, std::unique_ptr<Instantiation>> classes;
    std::unordered_map<std::string, std::unique_ptr<Instantiation>, PointerKeyHash> functions; // key: decl + arg pointers
  };
  static constexpr uint32_t instShardCount = 64;
  InstShard instShards[instShardCount];
  std::atomic<size_t> instClasses{0}, instFunctions{0}, instBodies{0}, instRequests{0}, instWaits{0};
  std::atomic<uint64_t> instNanos{0};
  // Step 3b (the compile server's fast path): the resolve is over (what is made from now on is
  // codegen's), and a changed file's walk is being redone (what it makes or reuses of codegen's).
  // (on a cache line of their own: every request of an instance reads them, claimInstance, and the counters above are written all the time)
  alignas(64) std::atomic<bool> afterResolve{false};
  std::atomic<bool> rewalking{false};
  // A rewalk's `for constexpr` whose copies of its body (copyElementBodies: one with a local class or a static) were made for
  // another number of elements than its list has now (members(T), enumerators(E) of an edited class or enumeration): a build
  // from scratch makes them anew (endRewalk).
  std::atomic<bool> rewalkCopiesStale{false};
  // The instances a rewalk made (a build from scratch makes them too; the report counts them in):
  // GlobalScope::rewalkCounts.
  std::mutex rewalkMadeMutex;
  std::vector<const InstanceRecord*> rewalkRecords;
  std::vector<const Instantiation*> rewalkClasses;
  // The instances that codegen alone had made and that a rewalk asked for, a function's with where it did, as the request of a new one
  // would say it (FunctionInstanceTask): the resolve's from the rewalk's end on (takeLateAsked). One that codegen typed for itself,
  // unchecked (typedUnchecked), with what its check takes (checkLateAsked): a function instance's task, or the class instance whose member
  // it is and the walk's depth.
  struct LateAsked
  {
    InstanceRecord* record = nullptr;
    Instantiation* instance = nullptr; // (a class's)
    const ParsedFile* requestFile = nullptr;
    uint32_t requestToken = UINT32_MAX;
    const ParsedFile* rootFile = nullptr;
    uint32_t rootToken = UINT32_MAX;
    std::shared_ptr<const FunctionInstanceTask> task;
    const Ty* memberOf = nullptr;
    int depth = 0;
  };
  static bool earlierAsked(const LateAsked& a, const LateAsked& b) // by the files' order
  {
    auto place = [](const LateAsked& l)
    {
      return std::tuple(l.rootFile ? l.rootFile->index : UINT32_MAX, l.rootToken, l.requestFile ? l.requestFile->index : UINT32_MAX, l.requestToken);
    };
    return place(a) < place(b);
  }
  static bool typedUnchecked(const InstanceRecord& r)
  {
    return r.state.load(std::memory_order_acquire) == 2 && r.late && r.body && !r.constant && !r.recheck && !r.lambda && !r.init;
  }
  // The class instance whose member function, no template of its own, a record is an instance of: null for another's.
  static const Ty* memberInstanceOf(const InstanceRecord& r)
  {
    const Ty* thisType = nullptr;
    if (r.key && r.key->size() >= 2 * sizeof(thisType))
      std::memcpy(&thisType, r.key->data() + sizeof(thisType), sizeof(thisType)); // (InstanceKey: what it is of, and then this)
    const bool member = thisType && thisType->kind == TyKind::Pointer && thisType->inner && thisType->inner->kind == TyKind::Class &&
                        r.of && r.of->kind == NodeKind::FunctionDecl && static_cast<const FunctionDecl*>(r.of)->templateParams.empty();
    return member ? thisType->inner : nullptr;
  }
  // f(t) for the type of `this` and each argument that a record in the tables is an instance for (InstanceKey).
  template<typename F>
  static void forEachTypeOf(const InstanceRecord& r, F&& f)
  {
    for (size_t at = 8; at + sizeof(const Ty*) <= r.key->size(); at += 16)
    {
      const Ty* t;
      std::memcpy(&t, r.key->data() + at, sizeof(t));
      if (t)
        f(t);
    }
  }
  std::vector<LateAsked> rewalkAskedLate; // (rewalkMadeMutex)
  void askedLate(const LateAsked& asked)
  {
    std::lock_guard made(rewalkMadeMutex);
    rewalkAskedLate.push_back(asked);
  }
  bool checkLateAsked(std::string& why, std::vector<const Decl*>& instancesOf, std::vector<const Ty*>& droppedClasses);
  bool takeLateAsked(std::string& why);
  // The ones a server's edit took out of the tables (dropUnusedInstances): kept, not freed, so that no
  // address the recorded reads mention is ever another record's.
  std::vector<std::unique_ptr<Instantiation>> droppedClasses;
  void takeOutClass(Instantiation* instance)
  {
    noteInstanceDropped(instance);
    InstShard& shard = instShards[(reinterpret_cast<uintptr_t>(instance->classTy) >> 4) % instShardCount];
    std::lock_guard lock(shard.mutex);
    auto it = shard.classes.find(instance->classTy);
    it->second->gone = true;
    droppedClasses.push_back(std::move(it->second));
    shard.classes.erase(it);
  }
  // Every instance walk's statistics (GlobalScope::instanceStats), not its asker's: an instance
  // first asked for by a probe (a requires-expression's, whose statistics are dropped) would
  // otherwise go uncounted in some runs and counted in others.
  std::mutex instanceStatsMutex;
  ResolveStats instanceStatsTotal;
  // A compile server's build keeps each walk's own statistics too, with the instance it typed (null:
  // a class instance's check apart from its members'), so that one instance's can be replaced and
  // the total made again (step 4: a template's body changed).
  struct InstanceContribution
  {
    const void* owner;
    std::unique_ptr<ResolveStats> stats;
    bool late;   // added after the resolve (codegen's instances): not in the resolve's report
    bool places; // its statistics name places in the sources ("first at"), which an edit moves: hardly any one's do
  };
  std::vector<InstanceContribution> instanceContributions;
  bool rechecking = false; // an instance checked again counts as the resolve's (step 4)
  void addInstanceStats(const ResolveStats& s, const void* owner = nullptr)
  {
    // (Until 2026-12-30 a quiet compile server, whose report nobody sees, kept each one's too, and added them all up after an edit that
    // typed an instance anew.)
    if (!countingStatistics)
      return;
    // (the copy a compile server keeps is made before the lock: copying the statistics' maps under
    // it made a server's resolve 3 times as long at 32 threads, the instance checks waiting in line)
    std::unique_ptr<ResolveStats> kept = recordingDependencies ? std::make_unique<ResolveStats>(s) : nullptr;
    std::lock_guard lock(instanceStatsMutex);
    instanceStatsTotal.add(s);
    if (kept)
    {
      const bool places = !kept->unresolvedFirst.empty() || !kept->missingMembersFirst.empty() || !kept->why.empty();
      instanceContributions.push_back({owner, std::move(kept), afterResolve.load() && !rechecking && !rewalking.load(), places}); // (a rewalk is the resolve's)
    }
  }

  // This program's number for its units (Dependencies::program), and the index of who asks for each instance (InstanceAskers),
  // made at the first edit that needs it (indexAskers), with what it keeps beside it: every class and function instance in the
  // tables (live) and by its unit (liveByUnit), the instances made since the closures and classes they name were noted
  // (madeSinceNoted: closureUsers, memberUsers), and the walks taken out with their declarations (forgottenUnits: an asker the
  // index holds is never freed).
  uint8_t program = 0;
  std::unique_ptr<InstanceAskers> askers;
  struct LiveInstance
  {
    uint8_t kind; // USE_Instance (an InstanceRecord) or USE_ClassInstance (an Instantiation of a class)
    Dependencies* deps;
  };
  std::mutex liveMutex;
  std::unordered_map<const void*, LiveInstance> live;
  std::unordered_map<const Dependencies*, const void*> liveByUnit;
  std::vector<const void*> madeSinceNoted;
  // The instances made for each closure (a generic lambda's call operator, an instance whose arguments or `this` name the closure's
  // type: Hold<Hold<closure>>), by the lambda's class, and those classes by their files; and the instances of the member functions
  // of each class instance, by its type: what goes with a closure an edit took out, or with a class instance dropped.
  std::unordered_map<const Decl*, std::vector<const void*>> closureUsers;
  std::unordered_map<const ParsedFile*, std::unordered_set<const Decl*>> closuresByFile;
  std::unordered_map<const Ty*, std::vector<const void*>> memberUsers;
  std::vector<std::unique_ptr<Dependencies>> forgottenUnits;
  // Where each function's walk starts in its file's (a compile server's: Walker::walkDeclUnchecked), so that an edit of its
  // body alone walks it again alone (GlobalScope::resolveFunction): the scope, `this` and the locals around it, as a queued
  // walk takes them (DeclWalk). A walk of its file again notes them again.
  struct WalkContext
  {
    Scope* scope;
    const Ty* thisType;
    LocalStack locals = LocalStack::unknown();
  };
  struct WalkContextShard
  {
    std::mutex mutex;
    std::unordered_map<const FunctionDecl*, WalkContext> map;
  };
  WalkContextShard walkContexts[16];
  WalkContextShard& walkContextShard(const FunctionDecl* f) { return walkContexts[(reinterpret_cast<uintptr_t>(f) >> 6) % std::size(walkContexts)]; }
  void noteWalkContext(const FunctionDecl* f, Scope* scope, const Ty* thisType, const LocalStack& locals)
  {
    WalkContextShard& shard = walkContextShard(f);
    std::lock_guard lock(shard.mutex);
    WalkContext& c = shard.map[f];
    c.scope = scope;
    c.thisType = thisType;
    c.locals = locals;
  }
  size_t askersLookedAt = 0, instancesTakenOut = 0; // (the last dropUnusedInstances': GlobalScope::lastDrop)
  struct InstanceNames;
  void indexAskers();
  void forgetAskers();
  void takeOutLate(std::unordered_set<InstanceRecord*>& drop);
  void checkAgain(InstanceRecord* r);
  std::string againFailed; // why checkAgain could not check one
  // The wait for a state that the thread builder is building (markBuilt). False, at once, where the wait would never end: that thread
  // waits itself, or a thread it waits for does, for what this one builds. The asker answers then as it answers a thread that asks
  // for what it is building itself, which is what one thread alone meets here. Until 2026-12-24 it waited: `auto even(i32 n)` and
  // `auto odd(i32 n)` that call each other, their results asked for by two files at the same time, and the build never ended, for
  // a small program of four files 7 times in 60 (spec language/functions_that_deduce_their_results_from_each_other).
  // level: cachedLevels as the builder began, null for what tells no cycle. The base clauses that each of those threads has begun to
  // read since are on the way round, as one thread alone would find them (goRound). Where one of them is another thread's to go on
  // without, that thread stops waiting, and this one waits for what it builds.
  bool waitBuilt(std::atomic<int>& state, const std::atomic<std::thread::id>& builder, const int* level)
  {
    if (state.load(std::memory_order_acquire) == 2)
      return true;
    struct Wait
    {
      std::atomic<int>* state;
      const std::atomic<std::thread::id>* builder;
      const int* level;
      std::vector<BasesInProgress>* reading; // the clauses that the waiting thread reads
      bool over = false;                     // it is to go on without what it waits for
    };
    static std::mutex mutex;
    static std::unordered_map<std::thread::id, Wait> waits; // what each waiting thread waits for
    const std::thread::id self = std::this_thread::get_id();
    const Wait own{&state, &builder, level, &basesInProgress};
    struct OnRound
    {
      Wait* wait;
      size_t first; // of its clauses that are on the way round
    };
    std::vector<OnRound> round;
    bool closed = false, clausesTold = true;
    Wait here = own;
    {
      // (A waiting thread waits for one state, which one thread builds: the way from here ends at a thread that works, or here.
      // The last thread of such a circle finds it, as the others have told what they wait for.)
      std::lock_guard lock(mutex);
      for (Wait next = own; !closed && next.state->load(std::memory_order_acquire) != 2;)
      {
        const std::thread::id by = next.builder->load(std::memory_order_acquire);
        closed = by == self;
        const auto it = waits.find(by);
        if (!closed && (it == waits.end() || it->second.over))
          break;
        Wait* const waiting = closed ? &here : &it->second;
        clausesTold = clausesTold && next.level;
        round.push_back({waiting, next.level ? begunSince(*waiting->reading, *next.level) : 0});
        if (!closed)
          next = it->second;
      }
      if (closed && clausesTold)
      {
        // (the others wait until this thread goes on: what they read stays as it is)
        struct Clause
        {
          Wait* wait;
          BasesInProgress* reading;
        };
        std::vector<Clause> clauses; // each asks for the one behind it, the last one for the first
        for (const OnRound& r : round)
          for (size_t i = r.first; i < r.wait->reading->size(); ++i)
            if (decidesBases((*r.wait->reading)[i].type))
              clauses.push_back({r.wait, &(*r.wait->reading)[i]});
        // (this thread's own first. Two threads may each read the clause of one class: the one that the other's leads to is asked for in
        // its own clause, as one thread alone would find it, askedInItself)
        const Clause* without = nullptr;
        for (size_t i = clauses.size(); !without && i > 0; --i)
          if (const Clause& from = clauses[i > 1 ? i - 2 : clauses.size() - 1]; canGoWithout(*clauses[i - 1].reading, from.reading->type == clauses[i - 1].reading->type))
            without = &clauses[i - 1];
        if (without)
          without->reading->leftOut = true;
        else
          for (const Clause& c : clauses)
            clauseAsksItself(c.reading->type, c.reading->cls);
        if (without && without->wait != &here)
        {
          // (a wait ends where the state is another: 3 and all above are being built as 1 is, markBuilt's 2 stays)
          closed = false;
          without->wait->over = true;
          std::atomic<int>& waitedFor = *without->wait->state;
          for (int seen = waitedFor.load(); seen != 2 && !waitedFor.compare_exchange_weak(seen, std::max(seen, 2) + 1);)
          {
          }
          waitedFor.notify_all();
        }
      }
      if (!closed)
        waits[self] = own;
    }
    if (closed)
      return false;
    for (int seen = state.load(std::memory_order_acquire); seen != 2; seen = state.load(std::memory_order_acquire))
    {
      {
        std::lock_guard lock(mutex);
        if (const auto it = waits.find(self); it->second.over)
        {
          waits.erase(it);
          return false;
        }
      }
      state.wait(seen, std::memory_order_acquire); // blocks (C++20 atomic wait) instead of spinning on yield
    }
    std::lock_guard lock(mutex);
    waits.erase(self);
    return true;
  }
  // Waits until r is built (waitBuilt). One that an edit checks again, whose turn has not come, is checked here, as a build from scratch
  // has the walk that needs an instance's result take its check over.
  bool waitForInstance(InstanceRecord* r)
  {
    if (r->again)
      checkAgain(r);
    const bool built = waitBuilt(r->state, r->owner, &r->level);
    if (!built)
      cycleCutAt = std::min(cycleCutAt, 0); // (what this thread computes on the way in rests on what is not there yet: no answer to keep)
    return built;
  }
  void forgetReportsOf(const std::vector<const InstanceRecord*>& records);
  std::vector<InstanceRecord*> keptForCodegen(const std::unordered_set<const void*>& unused, const std::unordered_set<const void*>& ofRemoved,
                                              const std::unordered_set<const Node*>& oldCopies, const std::function<bool(const Decl*)>& closureGone);
  std::vector<InstanceRecord*> functionInstancesAsking(const void* instance);
  bool askedByAny(const void* instance);
  bool askedFromARoot(const void* instance, std::unordered_map<const void*, bool>& known);
  bool classAskedFromARoot(const Ty* cls, std::unordered_map<const void*, bool>& known); // (of a class instance; false where there is none)
  void noteInstanceMade(const void* instance, uint8_t kind, Dependencies* deps)
  {
    deps->program = program;
    if (!askers)
      return;
    std::lock_guard lock(liveMutex);
    live[instance] = LiveInstance{kind, deps};
    liveByUnit[deps] = instance;
    madeSinceNoted.push_back(instance);
  }
  // One whose check started (InstanceRecord::recheck: what its arguments and `this` are, which closures they name).
  void noteInstanceChecked(const void* instance)
  {
    if (!askers)
      return;
    std::lock_guard lock(liveMutex);
    madeSinceNoted.push_back(instance);
  }
  // One taken out of the tables (kept in droppedInstances or droppedClasses: its address stays its own).
  void noteInstanceDropped(const void* instance)
  {
    if (!askers)
      return;
    std::lock_guard lock(liveMutex);
    if (auto it = live.find(instance); it != live.end())
    {
      liveByUnit.erase(it->second.deps);
      live.erase(it);
    }
  }

  // The dependencies of the units that are declarations: a function's or a variable's walk (its
  // body, its initializer) and a declaration's declared type, keyed by the declaration and the
  // kind. Instances keep theirs in their records, scopes theirs in the scope.
  enum : uint8_t { UNIT_Walk = 1 };
  struct DeclDependencyShard
  {
    std::mutex mutex;
    std::unordered_map<uintptr_t, std::unique_ptr<Dependencies>> map;
    // The keys by their declaration's file: a compile server's edit reads and forgets the walks of the files it walks
    // again (forgetWalks, instancesWalksUse) without a pass over the whole program's (kovarex, 2026-11-18: those passes
    // were 0.05 to 0.14 s of each language-server check, where the walk of the edited file was 1.5 ms).
    std::unordered_map<const ParsedFile*, std::vector<uintptr_t>> byFile;
  };
  DeclDependencyShard declDependencies[64];
  Dependencies* dependenciesOf(const Decl* d, uint8_t unit)
  {
    uintptr_t key = reinterpret_cast<uintptr_t>(d) + unit; // a declaration is larger than the kinds
    DeclDependencyShard& shard = declDependencies[(key >> 6) % std::size(declDependencies)];
    std::lock_guard lock(shard.mutex);
    std::unique_ptr<Dependencies>& slot = shard.map[key];
    if (!slot)
    {
      slot = std::make_unique<Dependencies>();
      slot->program = program;
      slot->root = true;
      shard.byFile[d->file].push_back(key);
    }
    return slot.get();
  }
  // How many class instances (TypeTable::classInstances, in the order made) have had their static_asserts and overrides
  // checked (checkInstanceStaticAsserts): the next checks are of those made since, and of those in checkedAgain.
  std::atomic<size_t> instanceChecksStanding{0};
  std::atomic<size_t> instancesChecked{0}; // (GlobalScope::instancesChecked)
  // In a compile server, what the checks of up to `most` instances of one class or enumeration read. An edit has them checked again where
  // that is something it changes (invalidateReaders), an instance that it took out, or where one of them found an error
  // (forgetInstanceChecks). (Until 2026-12-30 an edit of any declaration had every instance checked again, 36,670 in a program of 4,600 files:
  // 17 of the 180 ms of one that adds a function.)
  struct InstanceChecks
  {
    static constexpr size_t most = 32;
    Dependencies deps; // (in no program's index of askers: no instance stays because a check asked for it)
    std::vector<const Ty*> instances;
    bool again = false; // (in checkedAgain)
    // While the checks run (GlobalScope::checkClassInstances): those of them that are asked now, and how many of these a thread has taken.
    std::vector<const Ty*> asked;
    std::atomic<size_t> taken{0};
  };
  std::vector<std::unique_ptr<InstanceChecks>> instanceChecks;
  std::unordered_map<const Decl*, InstanceChecks*> newestChecks; // the one that the next instance of a class goes into (checksOf)
  std::vector<InstanceChecks*> checkedAgain;
  bool checksPartly = false; // the next checks are an edit's, of some of the instances
  bool checksOfAll = false;  // the next edit has every instance checked again: some were checked with nothing recorded
  size_t droppedInstancesKnown = 0, droppedClassesKnown = 0; // how many droppedInstances and droppedClasses there were at the last edit's
  // The record that instance's check goes into. One made of a closure or a class that a function declares has its own, and goes with it when
  // an edit of that function takes the closure out.
  InstanceChecks* checksOf(const Ty* instance)
  {
    InstanceChecks* own = nullptr;
    InstanceChecks*& newest = madeOfLocal(instance) ? own : newestChecks[instance->decl];
    if (!newest || newest->instances.size() >= InstanceChecks::most)
      newest = instanceChecks.emplace_back(std::make_unique<InstanceChecks>()).get();
    newest->instances.push_back(instance);
    return newest;
  }
  void checkAgainWhere(const std::function<bool(InstanceChecks&)>& changed);
  void checkAllInstancesAgain();
  void compareInstanceChecks(GlobalScope& global);
  std::atomic<bool> layoutAssertsFail{false}; // GlobalScope::layoutAssertFailed
  // GlobalScope::indexVersion: one more for each edit's indexing or unindexing of declarations.
  uint64_t indexVersion = 0;
  // GlobalScope::aliasNameOf: each template instance one alias names, by its type, with the alias as qualifiednameof writes
  // it; an instance two or more name has an empty one. Made at the first ask, again after an edit indexed a class with aliases
  // or took one out (aliasesVersion, one more each time: no other declaration an edit adds or takes out has an alias in it
  // that a scope lists) or forgot an alias's declared type (aliasTypesForgotten, likewise: invalidateReaders), which may name
  // another instance now.
  uint64_t aliasesVersion = 0;
  std::mutex aliasNamesMutex;
  bool aliasNamesMade = false;
  uint64_t aliasNamesVersion = 0; // (aliasesVersion as it was made)
  uint64_t aliasNamesTypes = 0; // (aliasTypesForgotten as it was made)
  std::atomic<uint64_t> aliasTypesForgotten{0};
  std::unordered_map<const Ty*, std::string> aliasNames;
  // GlobalScope::withAliasNames: each aliased instance's name as a message prints it (`ID<EntityPrototype>`) with its alias,
  // longest first, for the aliasNames it was made from (made again with them); none where two of them print alike.
  struct MessageAlias
  {
    std::string name;
    std::string alias;
    const Ty* instance;
    bool alike = false; // another class instance prints so too, of those that printsAlike has compared
  };
  bool messageAliasesMade = false;
  std::vector<MessageAlias> messageAliases;
  // The class instances of TypeTable::classInstances, the first instancesTaken of them, by the names of their classes (the symbols), and
  // how many of a name's were compared with messageAliases.
  struct InstancesOfName
  {
    std::vector<const Ty*> instances;
    size_t compared = 0;
  };
  std::unordered_map<uint32_t, InstancesOfName> instancesOfName;
  size_t instancesTaken = 0;
  void makeMessageAliases();
  bool printsAlike(MessageAlias& m);
  // A declaration's declared type's: on the declaration, made once (asked for constantly).
  std::mutex typeDependenciesMutex;
  std::vector<std::unique_ptr<Dependencies>> typeDependencies;
  std::vector<std::pair<const Decl*, Dependencies*>> typeDependencyOwners; // the same, with their declarations
  std::unordered_map<const ParsedFile*, std::vector<size_t>> typeOwnersByFile; // their places in it, by their declarations' files
  Dependencies* typeDependenciesOf(Decl* d)
  {
    if (Dependencies* own = d->typeDependencies.load(std::memory_order_acquire))
      return own;
    std::lock_guard lock(typeDependenciesMutex);
    if (Dependencies* own = d->typeDependencies.load(std::memory_order_acquire))
      return own;
    typeDependencies.push_back(std::make_unique<Dependencies>());
    typeDependencies.back()->program = program;
    typeDependencies.back()->root = true;
    typeDependencyOwners.push_back({d, typeDependencies.back().get()});
    typeOwnersByFile[d->file].push_back(typeDependencyOwners.size() - 1);
    d->typeDependencies.store(typeDependencies.back().get(), std::memory_order_release);
    return typeDependencies.back().get();
  }
  std::mutex relationScopesMutex;
  std::vector<const Scope*> relationScopes; // the scopes whose relations were resolved (their relationDeps)
  // --unused-field-checks: the private fields of the classes around each walk unit that its code names (class, the
  // field's symbol), by the unit's declaration (Walker::recordFieldNames): a walk again replaces its record, a
  // declaration taken out takes its record with it (forgetUnitsOf). GlobalScope::reportUnusedFields reads them all after
  // a build's walks, as one unit of its own (fieldCheckUnit: what it reads and the errors it reports, which go before
  // the next report).
  struct FieldNamesShard
  {
    std::mutex mutex;
    std::unordered_map<const Decl*, std::vector<std::pair<const Decl*, uint32_t>>> map;
  };
  FieldNamesShard fieldNames[16];
  FieldNamesShard& fieldNamesShard(const Decl* unit) { return fieldNames[(reinterpret_cast<uintptr_t>(unit) >> 6) % std::size(fieldNames)]; }
  void noteFieldNames(const Decl* unit, std::vector<std::pair<const Decl*, uint32_t>> named)
  {
    FieldNamesShard& shard = fieldNamesShard(unit);
    std::lock_guard lock(shard.mutex);
    auto it = shard.map.find(unit);
    if (named.empty() ? it != shard.map.end() : it == shard.map.end() || it->second != named)
      fieldNamesChanged = true;
    if (named.empty())
    {
      if (it != shard.map.end())
        shard.map.erase(it);
    }
    else if (it != shard.map.end())
      it->second = std::move(named);
    else
      shard.map.emplace(unit, std::move(named));
  }
  Dependencies fieldCheckUnit;
  Dependencies conditionUnit; // (what checkDeclarationConditions reads and reports, as fieldCheckUnit)
  // What the last report read (GlobalScope::unusedFieldsStand): whether a unit's record changed since (a walk again that named
  // other fields, a declaration taken out with its record), how many fields it reported, whether the checks were on.
  std::atomic<bool> fieldNamesChanged{true};
  size_t fieldErrorsReported = 0;
  bool fieldChecksWereOn = false;
  // The bodies the checker's evaluator ran, and the constants' initializers it read, outside any unit while recording
  // (nothing records that it did): an edit of one is built from scratch.
  std::mutex ranOutsideMutex;
  std::unordered_set<const Node*> ranOutside; // (functions, variables and the copies of generic lambdas)
  // The constants whose initializers an enumeration's values read (readInitializer while enumeratorValues is set), and the
  // bodies they ran (ranForKept), with those enumerations: the values are kept for the GlobalScope's life (keptEnumerators, enumValueRange),
  // so an edit of one has the enumerations walked again (valuesFollowed), or is built from scratch.
  std::unordered_map<const Node*, std::unordered_set<const EnumDecl*>> readByEnumerations; // (under ranOutsideMutex)
  void noteReadByEnumerations(const Node* read); // (by those whose values are being computed on this thread; under ranOutsideMutex)
  // What else they read (GlobalScope::EnumeratorReads), by the enumeration: the classes measured (`Bytes = sizeof(Header)`) or
  // whose members were read or looked up, the declared types. Until 2026-12-24 nothing noted it: a compile server kept such a
  // value after an edit of Header, silently, in a switch, a template's argument, an array's bound.
  // (In shards by the enumeration: a class template's own, one for each instance, are computed on every thread.)
  struct alignas(64) EnumerationReadsShard
  {
    std::mutex mutex;
    std::unordered_map<const EnumDecl*, std::set<CollectedUse>> reads;
  };
  EnumerationReadsShard enumerationReads[64];
  EnumerationReadsShard& enumerationReadsOf(const EnumDecl* e)
  {
    return enumerationReads[(uint64_t(reinterpret_cast<uintptr_t>(e)) >> 4) * 0x9E3779B97F4A7C15ull >> 58];
  }
  // Whether a type or an expression of a declaration holds what its walk types or resolves (a decltype, a value's name, a call): whoever
  // asks for its value takes the walk's answer. And whether a class's bases, its alignment or a specialization's arguments do.
  static bool typedByAWalk(Node* n);
  static bool headerFromWalk(const ClassDecl* c);
  // What codegen's layouts read, by their classes (GlobalScope::LayoutRecord), in a compile server.
  std::mutex layoutRecordsMutex;
  std::unordered_map<const Ty*, std::unique_ptr<Dependencies>> layoutRecords;
  // The constants whose initializers a class's layout read (readInitializer under GlobalScope::LayoutReads), and the bodies it
  // ran (ranForKept): the layouts are kept, codegen's and the evaluator's, so an edit of one is built from scratch.
  std::unordered_set<const Node*> readByLayouts; // (under ranOutsideMutex)
  std::unordered_map<const Decl*, const Decl*> keptCopySources; // (under ranOutsideMutex) ranForKept's copies, each with its function (or null)
  std::unordered_set<const ParsedFile*> keptCopiesUnplaced; // (under ranOutsideMutex) the files of those whose functions were not found
  // The functions the evaluator ran from their own bodies while recording, where it makes no copy that would say so (an enum's
  // methods: constEnumMethod): an edit of one has what ran it found (GlobalScope::ranFromOwnBodies).
  std::unordered_set<const Decl*> ranOwnBodies; // (under ranOutsideMutex)
  std::unordered_set<const void*> membersReadOutside; // (under membersOutsideMutex) see membersOutsideSink
  std::unordered_set<const void*> enumsReadByLayouts; // (under membersOutsideMutex) see enumsLaidOutSink
  // The classes, enumerations and closures a compile server's edit took out of the program (GlobalScope::unindexClass: a class
  // and those declared in it; takeOut: those of replaced bodies; localTypesOfCopy: those of an instance's old copy), which the
  // names a walk of a kept file resolved to them still hold (NamedType::resolved): convertType takes none of them for a name that
  // finds nothing (wasTakenOut). Nor is an instance made of one checked (checkClassInstances).
  std::mutex takenOutMutex;
  std::unordered_set<const Decl*> takenOut; // (under takenOutMutex)
  size_t takenOutForgotten = 0;             // (under takenOutMutex) how many there were at the last forgetInstanceChecks
  // What a body made anew for its arguments declares as it is written: the closures' types that the walk of a template gives its
  // lambdas (a function template, a generic lambda, the body of a `for constexpr`), and the classes and enumerations of such a
  // loop's body (a closure's Ty, a class's or an enumeration's declaration; under writtenTypesMutex). The program makes none of
  // them, but those of the copies and the instances (madeAsWritten, below).
  std::shared_mutex writtenTypesMutex;
  std::unordered_set<const void*> writtenTypes;
  // What indexing counted (the index line's scopes and entries, which a build from scratch counts without it) of a declaration
  // that a compile server's edit takes out.
  struct IndexedIn
  {
    void add(Scope* scope, size_t uncounted)
    {
      ++this->scopes;
      size_t in = 0;
      for (uint32_t i = 0; i < scope->shardCount; ++i)
        for (auto& [symbol, list] : scope->shards[i].map)
          in += list.size();
      this->entries += in - std::min(in, uncounted);
      this->own.insert(scope);
    }

    // Each class or enumeration that a function's or a lambda's body in root declares: a scope of its own with the entries in it
    // (indexLocalType: a class's own name in its scope is no counted entry, nor is an enumerator).
    void addLocalTypes(Node* root)
    {
      forEachNode(root, [&](Node* n)
      {
        if (n->kind != NodeKind::DeclStmt)
          return;
        for (Decl* d : static_cast<DeclStmt*>(n)->decls)
          if ((d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl) && d->ownScope && d->ownScope->owner == d)
          {
            size_t uncounted = d->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(d)->name.empty();
            if (d->kind == NodeKind::EnumDecl)
              for (Decl* en : static_cast<EnumDecl*>(d)->enumerators)
                uncounted += en->kind == NodeKind::EnumeratorDecl;
            this->add(d->ownScope, uncounted);
          }
      });
    }

    size_t scopes = 0;
    size_t entries = 0;
    std::unordered_set<const Scope*> own; // (the scopes: out of the relations' list too)
  };
  // Notes those of root, a declaration taken out, and takes what indexing counted of it, indexed, out of the count.
  void takeOut(Node* root, const IndexedIn& indexed);
  bool wasTakenOut(const Decl* d)
  {
    std::lock_guard lock(takenOutMutex);
    return takenOut.count(d) != 0;
  }

  // ---- generic lambdas: where each was written, so that its body can be typed for every call ----
  // A lambda with template parameters (written, or invented for `auto` parameters) is a template
  // whose call operator is instantiated per call; its body is typed in the environment of the
  // enclosing function at the point the lambda appears: its locals, scope, this, instantiation.
  struct LambdaEnv
  {
    LambdaExpr* lambda = nullptr; // for one element of an expansion's pattern that has its own copy (takeElementCopy): that copy
    // The enclosing locals, template parameters included, and the frames of the classes a function's body declares around the
    // lambda (a member function's of one): a name in the body finds the class's members before the function's locals below a
    // frame, as the walk of the lambda has it. And whose code it is (LocalStack::writtenIn, code). Over them what its
    // captures declare, as its body sees them: the variables of the init-captures, the copies it holds.
    LocalStack locals = LocalStack::unknown();
    std::vector<Decl*> constCopies; // (Walker::constCopyCaptures there)
    Scope* scope = nullptr;
    const Ty* thisType = nullptr;
    Subst subst;                          // the enclosing instantiation's arguments
    PatternPlace place; // in a pack expansion's pattern: the element that the closure is made for
    const std::vector<Token>* tokens = nullptr;
    std::string_view text;
    const ParsedFile* file = nullptr; // where its errors are reported
    // (its file's as they are now: an edit of a function beside the lambda's gives the file others, and the walk that wrote this is not
    // done again)
    const std::vector<Token>& tokensNow() const { return file && file->tokens ? *file->tokens : *tokens; }
    std::string_view textNow() const { return file && file->tokens ? file->text : text; }
    int depth = 0;
    const Ty* type = nullptr; // the lambda's, a generic one's, and what the walk gave the locals it names (environmentAnswers)
    std::vector<const void*> answers;
    bool answersKnown = false;

    // As it is now: an edit through a compile server gives its file another text (the vector of its tokens stays).
    LambdaEnv now() const
    {
      LambdaEnv env = *this;
      if (env.file && env.file->tokens == env.tokens)
        env.text = env.file->text;
      return env;
    }
  };
  std::mutex lambdaEnvMutex;
  // The arguments that some code is walked under, for as long as the object lives. In a pack expansion's pattern what the lambdas around
  // the code declare is of the element that the closure is made for (ElementClosure), whoever asks for the code.
  struct ArgumentsOfCode
  {
    // The code of env's lambda for the arguments own of its call operator's own parameters: those of the code around it with them.
    ArgumentsOfCode(const LambdaEnv& env, const Subst& own) : place(env.place), args(with(env.subst, own)), closures(place) {}
    // The code of d, a class, a function, a copy of one or a variable with its initializer, for its arguments subst (codeSubst).
    ArgumentsOfCode(Impl& impl, const Decl* d, const Subst& subst) : place(impl.patternPlaceOf(d)), args(impl.codeSubst(d, subst)), closures(place) {}
    ArgumentsOfCode(const ArgumentsOfCode&) = delete;
    ArgumentsOfCode& operator=(const ArgumentsOfCode&) = delete;

    static Subst with(Subst around, const Subst& own)
    {
      for (const Subst::Pair& p : own.pairs)
        if (!around.find(p.param))
          around.pairs.push_back(p);
      return around;
    }

    PatternPlace place;
    Subst args;

  private:
    ElementClosures closures;
  };
  std::unordered_map<const Ty*, LambdaEnv> lambdaEnvs; // keyed by the lambda's type (one per enclosing instantiation)

  // ---- what the walk around a lambda tells of it, which others keep ----
  // The slots of its closure (closureSlots), which a template's instance measures (`if constexpr (sizeof(F) > 16)`) and the evaluator
  // lays out, and the types that the walk gave the locals a generic lambda names, for which its call operator's instances are typed
  // (LambdaEnv::answers). A function that is walked again as an edit elsewhere gave `auto level = made();` another type keeps its
  // nodes, and so its closures' types, but tells something else of them. So while a compile server records what is read, each answer
  // told is an object of its own, which the asking unit and a kept answer record as they record a member list they read
  // (USE_ClassMembers, whose reader looks at the kind of a Node), and at the walks' end what was told is compared with what they tell
  // now (toldStand). The code generator is told the slots of each closure it lays out, and keeps none: the answers that measured one with
  // its hooks (USE_MeasuredLayout) are forgotten once they are others. Until 2026-12-23 nothing was compared, SILENT:
  // `[level](auto k) { return pick(level); }` still called the pick for level's old type, and a template kept the size it had measured of
  // `[level] { return level; }` (specs kpp/server_generic_lambda_follows_the_type_of_a_local_it_names,
  // kpp/server_template_that_measured_a_lambda_follows_what_it_holds).
  struct ToldAnswer : Node
  {
    explicit ToldAnswer(std::vector<const void*>&& told) : Node{NodeKind::LambdaExpr, 0}, answer(std::move(told)) {}

    std::vector<const void*> answer;
  };
  struct ToldShard
  {
    std::mutex mutex;
    std::unordered_map<const Ty*, std::vector<std::unique_ptr<ToldAnswer>>> slots, environments; // by the lambda's type, the server's life long
    std::vector<std::unique_ptr<ToldAnswer>> forgotten; // what nothing holds any more, compared no more
  };
  ToldShard toldShards[64];
  ToldShard& toldShard(const Ty* lambdaTy) { return toldShards[(reinterpret_cast<uintptr_t>(lambdaTy) >> 4) % std::size(toldShards)]; }
  std::mutex lambdasWalkedMutex;
  std::vector<const Ty*> lambdasWalked; // (by a rewalk, by their types)
  void tellSlots(const Ty* lambdaTy, std::vector<const void*> answer);
  void tellEnvironment(const LambdaEnv& env);
  std::vector<const void*> environmentAnswers(const LocalStack& locals, LambdaExpr* l, bool& known);
  void toldStand(DecidedAnew& anew);
  // Each unit's record of what it read, on the machine's threads: the walks' and the declared types', the instances', the class
  // instances' and the scopes' relations, and those of the class instances' checks.
  void eachRecord(const std::function<void(Dependencies&)>& fn);
  // The static locals of copies that keep the types of the nodes copied, each with the variable it is (GlobalScope::sharedLocalOf).
  std::mutex sharedLocalsMutex;
  std::unordered_map<const VariableDecl*, VariableDecl*> sharedLocals;
  void noteSharedLocals(const InstanceCopier& copier);

  // ---- `for constexpr` in the code that constants run ----
  // The walk of a function or a lambda types a loop's body for one element after another on the same nodes, as the code
  // generator does before it emits each, unless the body has copies (copyElementBodies): between two walks they hold the last
  // element's types and the functions its calls chose. A constant, which runs whenever and on whatever thread it is asked for,
  // runs a copy of the function instead, whose loops have a body of nodes for each element, typed for it. Until 2026-12-24 it ran
  // the shared nodes: `for constexpr (typename X : types<i8, i32, i64>) sum += pick(X(1));` called pick(i64) three times, silently.
  // Whether s may hold a loop, in it or in a lambda or a class in it.
  static bool mayHaveForConstexpr(const Stmt* s)
  {
    return s && !(s->kind == NodeKind::BlockStmt && static_cast<const BlockStmt*>(s)->noForConstexpr);
  }
  // A lambda with a loop in its body, whose nodes hold the types of the last element walked: by its closure type, where it was
  // written, noted by the walk that made the type, and the nodes with a body for each element, made when a constant first needs
  // them (constLambdaNodes).
  struct ConstLambda
  {
    LambdaEnv around;
    bool ofCopy = false; // around is of a copy that keeps the closures of the nodes it was made of, which no walk types again
    LambdaExpr* nodes = nullptr;
  };
  std::shared_mutex constLambdasMutex;
  std::unordered_map<const Ty*, ConstLambda> constLambdas;
  // The copies that constants run, by the body they are of (an instance's, a generic lambda's call operator's): that body
  // itself where none of its loops needs one.
  std::shared_mutex constantsBodiesMutex;
  std::unordered_map<const Node*, Node*> constantsBodies;
  FunctionDecl* constantsBody(FunctionDecl* body);
  LambdaExpr* constantsCallOperator(LambdaExpr* body, const Ty* lambdaTy, const Subst& own);
  template<typename Make> Node* constantsCopyOf(Node* body, Stmt* statements, const Make& make);
  LambdaExpr* constLambdaNodes(LambdaExpr* l, const Ty* type);
  // The arguments of the template instance a lambda's closure type was made in (its type's `instance`), by that type: what
  // types a variable it captures by name and does not use in that instance (closureSlots), whose declaration is the
  // template's own.
  std::mutex lambdaInstanceSubstMutex;
  std::unordered_map<const Ty*, Subst> lambdaInstanceSubsts;
  std::optional<Subst> lambdaInstanceSubst(const Ty* lambdaTy)
  {
    std::lock_guard lock(lambdaInstanceSubstMutex);
    auto it = lambdaInstanceSubsts.find(types.unqualified(lambdaTy));
    return it == lambdaInstanceSubsts.end() ? std::nullopt : std::optional<Subst>(it->second);
  }
  // Where a lambda stands in the patterns of pack expansions, by its type, under the same mutex: the elements that its closure is
  // made for (LambdaEnv::place, of every lambda there).
  std::unordered_map<const Ty*, PatternPlace> lambdaPlaces;
  PatternPlace lambdaPlace(const Ty* lambdaTy)
  {
    std::lock_guard lock(lambdaInstanceSubstMutex);
    auto it = lambdaPlaces.find(types.unqualified(lambdaTy));
    return it == lambdaPlaces.end() ? PatternPlace{} : it->second;
  }
  // The variables that a lambda captures by copy, by the lambda's type, noted by the walk that makes the type where the
  // declaration alone does not tell: in a template's instance, and where the code around the lambda sees one as const.
  struct CapturedAs
  {
    // Which variable: its name (a structured binding's own), and how many tokens before the lambda its declaration (the binding's
    // object's) begins, the same of every copy of the code around them, a function emitted from a private copy naming that copy's
    // variables, and after an edit elsewhere in the file.
    uint32_t name;
    uint32_t before;
    const Ty* type; // the variable's own type, as which the closure holds it (capturedType); null: not told here (a pack)
    // Its copy is made from a const object: the variable is one, or a lambda around this one that is not mutable holds a copy of
    // it, which its body sees as const ([expr.prim.lambda.closure] 12).
    bool constant;
  };
  std::shared_mutex capturedAsMutex;
  std::unordered_map<const Ty*, std::vector<CapturedAs>> capturedAs;
  std::optional<CapturedAs> notedCapture(const Ty* lambdaTy, const Decl* d, uint32_t binding = UINT32_MAX)
  {
    const LambdaExpr* l = lambdaTy ? lambdaOf(types.unqualified(lambdaTy)) : nullptr;
    if (!l)
      return std::nullopt;
    uint32_t name = binding;
    if (name == UINT32_MAX && d->kind == NodeKind::ParamDecl)
      name = static_cast<const ParamDecl*>(d)->name;
    else if (name == UINT32_MAX && d->kind == NodeKind::VariableDecl && !static_cast<const VariableDecl*>(d)->name.empty())
      name = static_cast<const VariableDecl*>(d)->name.last().symbol;
    std::shared_lock lock(capturedAsMutex);
    if (auto it = capturedAs.find(types.unqualified(lambdaTy)); it != capturedAs.end())
      for (const CapturedAs& c : it->second)
        if (c.name == name && c.before == l->token - d->token)
          return c;
    return std::nullopt;
  }
  // A lambda written outside any function, with nothing in its brackets, that the interpreter made in a template's
  // instance (constClosure: a class template's static member's initializer): the instance's arguments, by its closure
  // type, which constPointerTo gives the address of its function (ConstTarget::args), so that the code generator emits
  // its call operator under them (emitOwnCallOperator).
  std::mutex closureInstanceMutex;
  std::unordered_map<const Ty*, std::vector<std::pair<Decl*, const Ty*>>> closureInstanceArgs;
  // GlobalScope::closureMaker's answers, by the closure type (noteClosureMaker), under the same mutex.
  std::unordered_map<const Ty*, GlobalScope::ClosureMaker> closureMakers;
  // The closure types that the interpreter gave closures made under other arguments than the types' own (constClosure: a
  // lambda in a pattern that is typed once for every element), under the same mutex: a closure of one does not tell which.
  std::unordered_set<const Ty*> closuresOfSeveral;

  // A closure type's call operator as a member function (closureCall, OverloadResolution.hpp): the
  // declaration, the one overload a member lookup of operator() gives, the closure type and its
  // signature. Made at first use, kept for the build; by the closure type and by the declaration.
  struct ClosureCall
  {
    FunctionDecl decl;
    NamePart name; // its name's one part, operator()
    std::vector<Entry> entries;
    const Ty* closure = nullptr;
    const Ty* signature = nullptr;
    // A parameter for each of the signature's, what the arguments of a call are given to (closureParameters): the lambda's, whose names
    // its declaration keeps, but for one that expands a pack of the code around the lambda.
    Span<Decl*> each;
  };
  std::mutex closureCallMutex;
  std::unordered_map<const Ty*, std::unique_ptr<ClosureCall>> closureCalls;
  std::unordered_map<const FunctionDecl*, ClosureCall*> closureCallsByDecl;

  static LambdaExpr* lambdaOf(const Ty* t)
  {
    if (!t || t->kind != TyKind::Lambda || !t->decl || t->decl->kind != NodeKind::ClassDecl)
      return nullptr;
    LambdaExpr* l = static_cast<ClassDecl*>(t->decl)->lambda;
    return l ? l->ofElement(t->value) : nullptr;
  }

  // A symbol's spelling for the KPP_DEBUG_CALLS trace; operators and unnamed parameters have none.
  std::string debugName(uint32_t symbol) const
  {
    return symbol == UINT32_MAX || symbol >= symbols.size() ? std::string("?") : std::string(symbols.name(symbol));
  }
  static bool isGenericLambda(const Ty* t)
  {
    LambdaExpr* l = lambdaOf(t);
    return l && !l->templateParams.empty();
  }
  // Whether a closure has the conversion to a pointer to its function: only a lambda without a lambda-capture has one,
  // nothing in its brackets, a capture-default neither ([expr.prim.lambda.closure] 8: `[=]` capturing nothing has none).
  static bool hasFunctionPointerConversion(const Ty* t)
  {
    LambdaExpr* l = lambdaOf(t);
    return l && l->captures.empty() && !l->defaultCapture;
  }

  // Returns the record and whether the caller just became its producer.
  Instantiation* claimClass(const Ty* classTy, bool& producer)
  {
    ++instRequests;
    InstShard& shard = instShards[(reinterpret_cast<uintptr_t>(classTy) >> 4) % instShardCount];
    std::lock_guard lock(shard.mutex);
    auto it = shard.classes.find(classTy);
    if (it != shard.classes.end())
    {
      producer = false;
      if (it->second->late && rewalking.load(std::memory_order_relaxed))
        askedLate({nullptr, it->second.get()});
      recordUse(USE_ClassInstance, it->second.get());
      return it->second.get();
    }
    auto inst = std::make_unique<Instantiation>();
    inst->state.store(1);
    inst->owner = std::this_thread::get_id();
    inst->late = afterResolve.load(std::memory_order_relaxed) && !rewalking.load(std::memory_order_relaxed); // (a rewalk is the resolve's)
    inst->classTy = classTy;
    inst->counted = true;
    Instantiation* result = inst.get();
    noteInstanceMade(result, USE_ClassInstance, &result->deps);
    if (rewalking.load(std::memory_order_relaxed))
    {
      std::lock_guard made(rewalkMadeMutex);
      rewalkClasses.push_back(result);
    }
    shard.classes.emplace(classTy, std::move(inst));
    producer = true;
    ++instClasses;
    recordUse(USE_ClassInstance, result);
    return result;
  }

  // f: a function template, or the closure of a generic lambda (then extra is the lambda's type,
  // which differs per enclosing instantiation).
  Instantiation* claimFunction(Decl* f, const Subst& subst, bool& producer, const void* extra = nullptr)
  {
    ++instRequests;
    std::string key(reinterpret_cast<const char*>(&f), sizeof(f));
    if (extra)
      key.append(reinterpret_cast<const char*>(&extra), sizeof(extra));
    // In parameter order whatever order the pairs were added in (as claimInstance's key): the same
    // instantiation reached by two paths was otherwise checked twice, by whichever paths ran.
    std::vector<std::pair<const void*, const void*>> pairs;
    pairs.reserve(subst.pairs.size());
    for (const Subst::Pair& pair : subst.pairs)
      pairs.push_back({pair.param, pair.type});
    std::sort(pairs.begin(), pairs.end());
    for (auto& [param, type] : pairs)
    {
      key.append(reinterpret_cast<const char*>(&param), sizeof(param));
      key.append(reinterpret_cast<const char*>(&type), sizeof(type));
    }
    InstShard& shard = instShards[(PointerKeyHash()(key) >> 58) % instShardCount]; // the top bits: the map inside buckets by the low ones
    std::lock_guard lock(shard.mutex);
    auto it = shard.functions.find(key);
    if (it != shard.functions.end())
    {
      producer = false;
      return it->second.get();
    }
    auto inst = std::make_unique<Instantiation>();
    inst->state.store(1);
    inst->owner = std::this_thread::get_id();
    Instantiation* result = inst.get();
    shard.functions.emplace(std::move(key), std::move(inst));
    producer = true;
    ++instFunctions;
    return result;
  }

  std::atomic<size_t> entries{0};
  uint32_t symStd, symValue;
  uint32_t opSymbols[size_t(P::Count)]; // "operator+" etc., so operators can be looked up by name.
  // The allocation and deallocation functions' names ("operator new", "operator delete[]"): a
  // new-expression and a delete-expression look up the class's own (Walker::chooseAllocation).
  uint32_t symOperatorNew, symOperatorDelete, symOperatorNewArray, symOperatorDeleteArray;
  uint32_t symSuper; // `super`, a class's first base (the parser's implicit member alias): reportUndeclared's
  uint32_t symThisType; // `This`, the class around the code (design.md 23c): lookupUnqualified's
  uint32_t symBegin, symEnd, symFirst, symSecond;
  uint32_t symTupleSize, symGet;
  // The numbers 0 to 63 spelled in a file of their own: the explicit template argument of the
  // get<i>(e) a tuple-like structured binding calls (Walker::tupleBindings), which no source spells.
  std::string indexText;
  std::vector<Token> indexTokens;
  ParsedFile indexFile;
  std::vector<std::pair<std::string, uint32_t>> whyAt; // --why-at: trace the expressions typed on these (file suffix, line)s
  struct BuiltinName
  {
    uint32_t symbol;
    const Ty* type;
  };
  std::vector<BuiltinName> builtinNames; // uint32_t, size_t... which come from headers outside the corpus.
  // kpp's number types' names (design.md 13), built in as C++'s int is: a lookup from kpp code finds no declaration
  // of one (lookupUnqualified), so the name is kpp's type there, and only a data member, member function or enumerator
  // may take one (Walker::checkNotNumberName).
  std::vector<uint32_t> kppNumberSymbols;
  uint32_t kppNumberSymbolMin = UINT32_MAX, kppNumberSymbolMax = 0;
  bool isKppNumberName(uint32_t symbol) const
  {
    return symbol >= kppNumberSymbolMin && symbol <= kppNumberSymbolMax &&
           std::find(kppNumberSymbols.begin(), kppNumberSymbols.end(), symbol) != kppNumberSymbols.end();
  }

  explicit Impl(SymbolTable& symbols) : symbols(symbols)
  {
    symStd = symbols.intern("std");
    symBegin = symbols.intern("begin");
    symEnd = symbols.intern("end");
    symFirst = symbols.intern("first");
    symSecond = symbols.intern("second");
    symValue = symbols.intern("value");
    symTupleSize = symbols.intern("TupleSize");
    symGet = symbols.intern("get");
    for (uint32_t i = 0; i < 64; ++i)
    {
      std::string n = std::to_string(i);
      Token t{};
      t.offset = uint32_t(indexText.size());
      t.length = uint32_t(n.size());
      t.kind = uint32_t(TokenKind::Number);
      indexTokens.push_back(t);
      indexText += n + " ";
    }
    indexFile.tokens = &indexTokens;
    indexFile.text = indexText;
    indexFile.path = "<structured binding index>";
    for (uint32_t i = 0; i < uint32_t(P::Count); ++i)
      opSymbols[i] = symbols.intern("operator" + std::string(punctuatorSpelling(P(i))));
    symOperatorNew = symbols.intern("operator new");
    symOperatorDelete = symbols.intern("operator delete");
    symOperatorNewArray = symbols.intern("operator new[]");
    symOperatorDeleteArray = symbols.intern("operator delete[]");
    symThisType = symbols.intern("This");
    symSuper = symbols.intern("super");
    auto add = [&](const char* name, const Ty* t) { builtinNames.push_back({symbols.intern(name), t}); };
    add("int8_t", types.intType(8));
    add("i8", types.intType(8));
    add("i16", types.intType(16));
    add("i32", types.intType(32));
    add("i64", types.intType(64));
    add("u8", types.intType(8, true));
    add("u16", types.intType(16, true));
    add("u32", types.intType(32, true));
    add("u64", types.intType(64, true));
    add("usize", types.sizeType());
    add("f32", types.floatType(32));
    add("f64", types.floatType(64));
    for (const char* name : {"i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "usize", "f32", "f64"})
    {
      uint32_t symbol = symbols.intern(name);
      kppNumberSymbols.push_back(symbol);
      kppNumberSymbolMin = std::min(kppNumberSymbolMin, symbol);
      kppNumberSymbolMax = std::max(kppNumberSymbolMax, symbol);
    }
    add("int16_t", types.intType(16));
    add("int32_t", types.intType(32));
    add("int64_t", types.intType(64));
    add("uint8_t", types.intType(8, true));
    add("uint16_t", types.intType(16, true));
    add("uint32_t", types.intType(32, true));
    add("uint64_t", types.intType(64, true));
    add("size_t", types.sizeType());
    add("__builtin_va_list", types.pointer(types.charType())); // clang's <stdarg.h> va_list: a char* on x64 Windows, as MSVC's
    add("ptrdiff_t", types.ptrdiffType());
    add("intptr_t", types.intType(64));
    add("uintptr_t", types.intType(64, true));
    add("intmax_t", types.intType(64)); // (std::Ratio's numbers, whose C++ type it is, are i64)
    add("uintmax_t", types.intType(64, true));
    add("__int64", types.intType(64));
    add("__int32", types.intType(32));
    add("__int16", types.intType(16));
    add("__int8", types.charType(8)); // MSVC's __int8 is char
    add("ssize_t", types.ptrdiffType());
    add("int_fast32_t", types.intType(32));
    add("uint_fast32_t", types.intType(32, true));
    add("nullptr_t", types.nullptrType());
    add("_Bool", types.boolType());
    add("wchar_t", types.wcharType()); // (GlobalScope::setLP64: the target's size)
    add("__m128", types.vectorType(types.floatType(32), 4));
    add("__m128d", types.vectorType(types.floatType(64), 2));
    add("__m128i", types.vectorType(types.intType(32), 4));
    add("__m256", types.vectorType(types.floatType(32), 8));
    add("__m256d", types.vectorType(types.floatType(64), 4));
    add("__m256i", types.vectorType(types.intType(32), 8));
    // MMX's register, clang's `long long __attribute__((vector_size(8)))`: a type to point at, for SSE's loads and stores
    // of half a register (`_mm_loadh_pi(v, (const __m64*)p)`, Unreal Engine's VectorLoadTwoPairsFloat), and the MMX
    // operations' (Codegen/SseBuiltins.cpp's mmx builds them on its 64 bits: SDL3's alpha blitters).
    add("__m64", types.vectorType(types.intType(64), 1));
  }

  const Ty* builtinByName(uint32_t symbol) const
  {
    for (const BuiltinName& b : builtinNames)
      if (b.symbol == symbol)
        return b.type;
    return nullptr;
  }

