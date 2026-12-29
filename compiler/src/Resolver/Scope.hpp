#pragma once
// Part of the resolver: a namespace's, class's or enumeration's scope, its names and its relations
// (GlobalScopeImpl.hpp includes it where Entry and Dependencies are declared).

inline std::atomic<uint32_t> nextScopeId{0};

struct Scope;

// While one is alive, each entry its thread adds to a scope is noted in `to`, the scope and the name: what a compile server's
// edit indexes, whose names alone are put in order again (GlobalScope::Impl::sortAdded).
struct NotedEntries
{
  explicit NotedEntries(std::vector<std::pair<Scope*, uint32_t>>* to) : before(now) { now = to; }
  ~NotedEntries() { now = before; }
  NotedEntries(const NotedEntries&) = delete;

  static inline thread_local std::vector<std::pair<Scope*, uint32_t>>* now = nullptr; // (null: none is noted)
  std::vector<std::pair<Scope*, uint32_t>>* before;
};

// An audience other than a file and the program (design.md 15): a code package, the files of its directory and of the
// directories under it; a library, its files (the program's are one); or a list of functions and classes, whose code it is
// in whichever files. Made by the resolver's index, one for each package of a file, each library and each list a file writes
// in one namespace, and never freed while the program is (a compile server keeps them as it keeps the program's scopes).
struct Audience
{
  // A function or a class a list names, or the one some code is of (codePlaceOf): the scope its outermost declaration is in, a
  // namespace's or that of a narrower audience's names there (Scope::privateTo, Scope::audience), and its names from there
  // down, `Inserter`, `update`. Every overload of a function has one, and so has a template with its specializations.
  struct Place
  {
    const Scope* home = nullptr;
    std::vector<NamePart> path;
  };

  bool library = false;
  const ParsedFile* listIn = nullptr; // a list's: the file it is written in (null: a package or a library), and its number
  uint16_t list = 0;                  //   there (ParsedFile::audienceLists, from 1)
  std::string name;                // a package's path from its root (`src/entity`), a library's name ("": the program's files)
                                   //   or a list as a message names it (`Inserter::update and Belt`)
  std::string root;                // a package's root directory: two roots of one name are two packages
  const Audience* wider = nullptr; // the package around a package, a top-level package's library; a library's none
  // Its names in each namespace (each at most one file declares a name there for: made by the index under its lock): the
  // namespace's scope, and the scope of the names, whose parent is the namespace's.
  std::vector<std::pair<Scope*, Scope*>> scopes;

  // A list's functions and classes, once finishIndex has looked its names up (resolveAudienceList); by name, the declarations
  // it found (every overload of a function) and whether it is one it has found; and whether it is at it.
  std::vector<Place> listed;
  std::vector<std::vector<Decl*>> named;
  std::vector<bool> found;
  // Why a name of a class's label's list, by its number, names no function and no class: errors of the class's walk, as those
  // of its other names, so that a class the program does not have (a false `when`'s, one in discarded code) has none.
  std::vector<std::pair<size_t, std::string>> wrong;
  bool lookingUp = false;

  // As an error names it: `package src/entity`, `library zlib`, `the program's files`, `Inserter::update and Belt`.
  std::string shown() const
  {
    if (listIn)
      return name;
    return library ? (name.empty() ? std::string("the program's files") : "library " + name) : "package " + name;
  }
  // Its names in the namespace s (null: none).
  Scope* scopeIn(const Scope* s) const
  {
    for (const auto& [ns, own] : scopes)
      if (ns == s)
        return own;
    return nullptr;
  }
  bool holds(const Audience* narrower) const
  {
    for (const Audience* a = narrower; a; a = a->wider)
      if (a == this)
        return true;
    return false;
  }
};

// Whether d is a specialization of a class template. In a name's list of declarations they come after all others, so that a lookup has
// the template itself without a look at each of them (GlobalScope::Impl::pick, primaryOf). Until 2026-12-29 the list was in the order of
// the declarations: Eigen's traits have more than a hundred specializations, most of them before the template, and going through such
// lists was 4 % of the processor time of Blender's clean debug build.
inline bool isClassSpecialization(const Decl* d) { return d && d->kind == NodeKind::ClassDecl && (d->flags & DF_Specialization); }

inline void addEntry(std::vector<Entry>& entries, const Entry& e)
{
  const bool atEnd = entries.empty() || isClassSpecialization(e.decl) || !isClassSpecialization(entries.back().decl);
  entries.insert(atEnd ? entries.end() : std::partition_point(entries.begin(), entries.end(), [](const Entry& other) { return !isClassSpecialization(other.decl); }), e);
}

struct Scope
{
  // Symbol table, sharded for the heavily shared namespace scopes.
  struct Shard
  {
    std::mutex mutex;
    std::unordered_map<uint32_t, std::vector<Entry>> map;
  };
  Decl* findAbsent(uint32_t symbol) const
  {
    if (absent.empty())
      return nullptr;
    auto it = absent.find(symbol);
    return it == absent.end() ? nullptr : it->second;
  }

  Scope(ScopeKind kind, Scope* parent, Decl* owner, uint32_t shardCount)
    : kind(kind), parent(parent), owner(owner), shards(new Shard[shardCount]), shardCount(shardCount)
  {
  }

  Shard& shardFor(uint32_t symbol) { return shards[symbol % shardCount]; }

  void add(uint32_t symbol, Decl* decl, Scope* scope)
  {
    Shard& shard = shardFor(symbol);
    std::lock_guard lock(shard.mutex);
    addEntry(shard.map[symbol], {decl, scope});
    if (NotedEntries::now)
      NotedEntries::now->push_back({this, symbol});
  }

  // Read-only lookup for phase 2.
  const std::vector<Entry>* find(uint32_t symbol)
  {
    Shard& shard = shardFor(symbol);
    auto it = shard.map.find(symbol);
    const std::vector<Entry>* found = it == shard.map.end() ? nullptr : &it->second;
    if (!recordingDependencies || (!recordingInto && !usesCollector))
      return found;
    // A class's lookup is recorded with the class; one that finds a using-declaration (its target is
    // looked up elsewhere, and cached) by the name alone too, as every other scope's. (With the class
    // as well: an edit of a member is read only through its class and the classes derived from it,
    // and a using-declaration in a class names a base's member.)
    bool coarse = kind != ScopeKind::Class;
    bool viaUsing = false;
    if (found && !coarse)
      for (const Entry& e : *found)
        viaUsing = viaUsing || (e.decl && e.decl->kind == NodeKind::UsingNameDecl);
    if (coarse || viaUsing)
      recordName(symbol);
    if (!coarse)
      recordMember(id, symbol);
    return found;
  }

  // Finds an existing child namespace or creates it (merging all NamespaceDecls of that name), owned by what
  // makeOwner(scope) gives, called only where it creates it: a NamespaceDecl whose own scope it is (a nested
  // namespace definition's namespaces before its last name are owned by ones made for them, indexDecl).
  template<class MakeOwner>
  Scope* getOrCreateNamespaceWith(uint32_t symbol, MakeOwner&& makeOwner)
  {
    Shard& shard = shardFor(symbol);
    std::lock_guard lock(shard.mutex);
    std::vector<Entry>& entries = shard.map[symbol];
    for (const Entry& e : entries)
      if (e.scope && e.scope->kind == ScopeKind::Namespace)
        return e.scope;
    Scope* ns = new Scope(ScopeKind::Namespace, this, nullptr, 64);
    ns->name = symbol;
    ns->owner = makeOwner(ns);
    addEntry(entries, {ns->owner, ns});
    if (NotedEntries::now)
      NotedEntries::now->push_back({this, symbol});
    return ns;
  }

  ScopeKind kind;
  Scope* parent;
  Decl* owner; // Null for the global namespace; one of possibly several NamespaceDecls otherwise.
  uint32_t name = UINT32_MAX;
  const ParsedFile* privateTo = nullptr; // a file's private names (design.md 15): that file
  const Audience* audience = nullptr;    // a package's or a library's names in a namespace (design.md 15): that audience
  bool library = false; // a scoped library's names, the namespace of its name (design.md 16)
  uint32_t id = nextScopeId.fetch_add(1, std::memory_order_relaxed); // what a lookup in it is recorded with (memberName)
  std::unique_ptr<Shard[]> shards;
  uint32_t shardCount;
  std::atomic<uint32_t> walked{0}; // The number of the last walk over scopes that came here (GlobalScope::Impl::walkScopes).

  // Lazily resolved relations (phase 2).
  // A member class's that is defined outside its class template: its definition's own header, whose names stand for the
  // parameters of the templates around it (effectiveParams), each by its place (`template<typename S> struct Map<S>::Iterator`
  // for `template<typename T> struct Map`: parameterByHeader). Empty where the header names them as the templates do.
  Span<Decl*> headerParams;
  std::vector<Type*> baseTypes;          // From the class definition.
  std::vector<Scope*> baseScopes;        // Resolved base class scopes.
  // Of each of baseScopes: whether its base depends on the class's (or an enclosing class's) template
  // parameters (`D<T> : B<T>`), which an unqualified name never searches ([temp.dep] 3, design.md 23c).
  std::vector<uint8_t> baseScopeDependent;
  std::atomic<int> baseState{0};         // 0 untouched, 1 resolving, 2 done
  // Whether a base or a using-declaration of the class, or of one it derives from, is not public (GlobalScope::Impl::closesMembers):
  // 0 not asked yet, 1 none is, 2 one is or may be.
  std::atomic<uint8_t> closedMembers{0};
  // What the scopes say of the class's bases, and theirs (GlobalScope::Impl::breakBaseCycles, before any other thread reads it): that
  // each is known, whatever an instance's arguments are, so that they come to an end; that no scope is met again on the way down
  // (a class template's one scope stands for all of its instances, and may be among its own bases: `template<i32 N> struct Row :
  // Column<N - 1>` with a Column that derives from Row).
  bool basesLinked = false;
  bool basesAcyclic = false;
  bool mayBeItsOwnBase() const { return !basesAcyclic && !baseTypes.empty(); }
  std::atomic<std::thread::id> baseResolver; // who resolves them
  int baseLevel = 0;                         // and that thread's level as it began (GlobalScope::Impl::cachedLevels), which only it asks for
  // Whether baseScopes were found while the class itself was asked about, which has none there (GlobalScope::Impl::ensureBases): they may
  // be others than its base clause gives (linkedToOthers).
  bool linkedWhileAsked = false;
  std::vector<UsingDirectiveDecl*> usingDirectives;
  std::vector<Scope*> usingScopes;
  // A namespace's named inline namespaces ([namespace.def] 7): their names are its names too, for
  // qualified and unqualified lookup alike (lookupInScope; filled by the index under shards[0]'s mutex).
  std::vector<Scope*> inlineScopes;
  std::atomic<int> usingState{0};
  std::vector<UsingNameDecl*> usingEnums; // `using enum E;` inside a class or namespace.
  std::vector<Scope*> usingEnumScopes;
  std::atomic<int> usingEnumState{0};
  Span<Decl*> templateParams; // Of the owning class template.
  std::vector<FunctionDecl*> outOfLineMembers; // `void Foo<T>::f() {}` definitions, attached by finishIndex.
  // The names the false `when` declarations of this scope declare (design.md 19), which the parser
  // dropped: a lookup stops at one (Lookup::absent), never reaching an outer scope's or a base's name
  // of that spelling. Filled by the index (a namespace's under deferredMutex), read after it.
  std::unordered_map<uint32_t, Decl*> absent;
  Dependencies relationDeps; // what resolving the bases and using-directives read
};
