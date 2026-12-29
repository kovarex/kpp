// GlobalScope::Impl, phase 2, lookup: part of the class's body, included in it in GlobalScopeImpl.hpp,
// its definitions in Lookup.cpp (resolver.cpp split, 2026-11-05, moved without a change).
  // ---------------- phase 2: lookup ----------------

  // Declaration order across the program: the driver's file order (the library first), then the
  // position in the file.
  static bool declaredBefore(const Decl* a, const Decl* b);

  // A constant's declaration spelled token by token, when it reads no name but its own (literals,
  // keywords, punctuation: nothing in it means something else in another file), or nothing.
  static std::vector<std::string> constantSpelling(const Decl* d);

  // The global scope, every namespace's, and those of the private names that files, packages, libraries and lists of functions and
  // classes have, in no order that two runs share: the entries of these lead to every scope that a name of the program has.
  std::vector<Scope*> programScopes();
  // Some of a scope's names, those of its shards from `from` to before `to`: what a thread takes at once of a walk over scopes.
  struct NamePiece
  {
    Scope* scope;
    uint32_t from, to;
  };
  static std::vector<NamePiece> namePieces(const std::vector<Scope*>& scopes);
  // Goes over these scopes and those that their entries lead to, the enumerations' only if asked, each once, on up to `threads` threads:
  // ofName(found, scope, symbol, entries) with each name of a scope, ofScope(found, scope) once with the scope. What is found is
  // given in parts, one for each piece, in the order of `scopes`. Until 2026-12-29 the index's end went over all names six times on one
  // thread: with what it does at each, 0.23 s of the 4.7 s that a program of 4,600 files takes to build from scratch on 32 threads.
  template<typename Found, typename OfName, typename OfScope>
  std::vector<Found> walkScopes(const std::vector<Scope*>& scopes, unsigned threads, bool enumerations, const OfName& ofName, const OfScope& ofScope)
  {
    const uint32_t walk = ++scopeWalks;
    for (Scope* s : scopes)
      s->walked.store(walk, std::memory_order_relaxed);
    const std::vector<NamePiece> pieces = namePieces(scopes);
    std::vector<Found> out(pieces.size());
    parallelFor(pieces.size(), threads, [&](size_t i)
    {
      Found found;
      auto over = [&](const auto& self, const NamePiece& piece) -> void
      {
        for (uint32_t k = piece.from; k < piece.to; ++k)
          for (auto& [symbol, entries] : piece.scope->shards[k].map)
          {
            ofName(found, piece.scope, symbol, entries);
            for (const Entry& e : entries)
              if (e.scope && (enumerations || e.scope->kind != ScopeKind::Enum) && e.scope->walked.exchange(walk, std::memory_order_relaxed) != walk)
                self(self, {e.scope, 0, e.scope->shardCount});
          }
        if (piece.to == piece.scope->shardCount)
          ofScope(found, piece.scope);
      };
      over(over, pieces[i]);
      out[i] = std::move(found);
    });
    return out;
  }
  uint32_t scopeWalks = 0;

  // Puts what the parallel index phase appended in declaration order: the entries of each name
  // (so that pick() and overload ties do not depend on which thread got there first), and a scope's
  // using-directives, `using enum`s and out-of-line members. A second call changes nothing.
  static void putInOrder(std::vector<Entry>& entries);
  void sortRelations(Scope* scope);
  // What the entries of a name, in their order, say of the program: one variable's declarations, a C function's redeclarations, the C
  // functions and variables. (And the specialized templates, marked at once.) Taken into the tables by one thread, takeLinks.
  struct NameLinks
  {
    std::vector<std::pair<Decl*, VariableDecl*>> definitions;            // for variableDefinitions
    std::vector<std::pair<FunctionDecl*, FunctionDecl*>> redeclarations; // for externCRedeclarations
    std::vector<std::pair<uint32_t, FunctionDecl*>> cFunctions;          // for takeCNames
    std::vector<std::pair<uint32_t, VariableDecl*>> cVariables;
  };
  void linkName(NameLinks& links, Scope* scope, uint32_t symbol, const std::vector<Entry>& entries);
  void takeLinks(const NameLinks& links);
  // The C functions and variables that have several declarations, wherever these are: each name's in the order of the declarations.
  void takeCNames(const std::vector<const NameLinks*>& parts);
  // All of it for scopes that an edit indexed, on this thread.
  void sortEntries(const std::vector<Scope*>& scopes);
  // A variable of C linkage is one variable whatever namespaces declare it (C++ [dcl.link] 6), as a C function is one function:
  // each declaration of the name is linked to the definition that another namespace has (definitionOf), as linkName links those
  // of one namespace. Until 2026-12-23 a declaration without one in its own namespace was taken for a C library's variable, and
  // clang refused a module that had both: a release build, whose modules define what they read (Blender's bpy.cc and
  // space_sequencer.cc). A second definition is an error.
  void linkCVariables();
  // Whether the function e is the C function c, beside which it is declared without `extern "C"`: of its parameter types.
  bool redeclaresC(FunctionDecl* c, FunctionDecl* e);
  // The same for functions, once each one's type is known: a declaration that has no definition beside it is linked to the one
  // that another namespace has (definitionOf). Until 2026-12-29 it had none, so a call through it was a call into C code, which
  // does not throw: an exception left the calling function without running its destructors, silently. And whether the call's
  // module declared the function by the call or by the definition was a matter of which thread came first (Blender's
  // registration.kpp of Mantaflow, whose functions other files define in a namespace). A second definition is an error, said by
  // LLVM until then ("invalid redefinition of function") or by the link.
  void linkCFunctions();
  // Whether the names that an edit just indexed declare a C function again so. (Empties externCRedeclarations.)
  bool redeclaredC();
  // The same for what an edit's indexing added alone: the names it noted (NotedEntries), and the definitions outside their
  // classes that it attached. Every other name is as the last sort left it (an entry taken out leaves the others in order).
  void sortAdded(const std::vector<std::pair<Scope*, uint32_t>>& added, const std::vector<FunctionDecl*>& attached);

  // Entries that open a scope are preferred (definition over forward declaration, primary
  // template over specialisation).
  static Entry pick(const std::vector<Entry>& entries);

  // The private names (design.md 15) of the file a lookup from context is made for: the file locals' code is written in
  // (LocalStack::writtenIn), else that of the innermost file's view, class or enum around context. A namespace's own scope
  // is every file's: a lookup from it whose locals name no file sees no file's.
  Scope* privateScopeFor(Scope* context, const LocalStack* locals = nullptr);
  // That file (privateScopeFor's).
  const ParsedFile* privateFileFor(Scope* context, const LocalStack* locals = nullptr);
  // Whether name, written there, is one of kpp's number types (design.md 13), which no declaration replaces in kpp code: a lookup
  // finds none (lookupUnqualified), and builtinByName has its type.
  bool namesNumberType(const QualifiedName& name, Scope* context, const LocalStack* locals);

  // file's private names (design.md 15) that stand before the namespace s: its top-level ones where s is the global
  // scope (or the scoped library's namespace its top level is in), else those it declares in s's blocks (null: none).
  static Scope* filePrivateScopeIn(const ParsedFile* file, Scope* s);
  // file's view of the namespace s (ParsedFile::namespaceViews; of the global scope, or of its library's namespace, its
  // privateScope), made with its first block of it, or with the first declaration it defines in it from outside (by the
  // index, one file a thread). viewOf: null where it has none.
  static Scope* namespaceViewMade(ParsedFile& file, Scope* s);
  static Scope* viewOf(const ParsedFile& file, Scope* s);
  // d, defined outside the namespace or class s by a qualified name, is a declaration of s's: its parent is s's owner, and
  // its file has a view of a namespace (lexicalScopeOf).
  static void declaredIn(Decl* d, Scope* s);
  // That view as the scope of file's private names in the namespace s, which the first of them makes it: lookups consult it.
  Scope* namespacePrivateScopeMade(ParsedFile& file, Scope* s);
  // own (file's private names in a namespace) made an inline scope of file's private names in the namespace around,
  // where own's namespace is a named inline one of it (made again by finishIndex, for a namespace another file's block
  // made inline after).
  void linkInlinePrivate(ParsedFile& file, Scope* own);
  // At the index's end, for a conversion, whose source files' own names are private (markOwnNames): beside each of these what its
  // translation unit has more of the name in the namespace, as far as no lookup of kpp's joins them by itself (`struct stat` beside
  // a file's own `static int stat()`), and in ownFunctions what an argument finds.
  void joinOwnNames();
  // The functions that source files have for themselves in a namespace, by its scope and their name, the namespace's own first.
  std::map<std::pair<const Scope*, uint32_t>, std::vector<Entry>> ownFunctions;
  // Whether any file declares a private name in a namespace: the lookups consult a file's private names at a namespace
  // other than the global one only then (set by the index).
  std::atomic<bool> anyNamespacePrivate{false};

  // Another file than from's that declares symbol private (design.md 15), at the top level, or in the namespace s where
  // s is given, the first in file order, for the error of naming it (null: none). only: one whose declarations of the
  // symbol it is true for (the next two's as well).
  using EntriesTest = std::function<bool(const std::vector<Entry>&)>;
  const ParsedFile* filePrivateTo(uint32_t symbol, const ParsedFile* from, Scope* s = nullptr, const EntriesTest& only = {});

  // The audiences file is in between itself and the program (design.md 15): its package's, made with the packages around
  // it and its library's (by the index, one file a thread).
  const Audience* audienceOf(const ParsedFile& file);
  // The scope of a's names in the namespace s, made with the first of them (by the index).
  Scope* audienceScopeMade(const Audience* a, Scope* s);
  // own (a's names in a namespace) made an inline scope of a's names in the namespace around, where own's namespace is a
  // named inline one of it (linkInlinePrivate's, for an audience; again by finishIndex). A list's are listedNames'.
  void linkInlineAudience(const Audience* a, Scope* own);
  // The audience of a declaration's names that is a package's, a library's or a list's (Decl::audience), else null.
  const Audience* audienceOfDecl(const Decl* d);
  // Whether any file declares a name of a package or a library: the lookups consult those scopes only then (set by the index).
  std::atomic<bool> anyAudience{false};
  // The scopes of the names of the packages and the library file is in (file->audience's chain) in the namespace s, the
  // narrowest first, each given to each until one returns true (then true): the names a lookup from file finds at s after
  // its file's private ones and before s's own (design.md 15).
  template<class Each>
  bool eachAudienceScopeIn(const ParsedFile* file, const Scope* s, Each&& each)
  {
    if (!file || !s || !anyAudience.load(std::memory_order_relaxed))
      return false;
    for (const Audience* a = file->audience; a; a = a->wider)
      if (Scope* own = a->scopeIn(s))
        if (each(own))
          return true;
    return false;
  }
  // An audience's (other than one from is in) that declares symbol in the namespace s (the global scope, or a scoped
  // library's, at the top level), the first by its name, for the error of naming it (null: none).
  const Audience* audienceHiding(uint32_t symbol, const ParsedFile* from, Scope* s, const EntriesTest& only = {});
  // What symbol is private to where file's code does not see it, as an error names it: another file (its path), else a
  // package, a library or a list of functions and classes; in the namespace in, or (null) in those around scope, the
  // innermost first. Empty: nothing that is declared there (nothing only is true for).
  std::string hiddenBy(uint32_t symbol, const ParsedFile* file, Scope* scope, Scope* in, const EntriesTest& only = {});

  Scope* lexicalScopeOf(Decl* d);
  bool implicitSuperOutsideTemplates(const Decl* d);

  // The declarations of symbol where a declaration whose lexical scope is lexical has its others (its redeclarations, a
  // template's specializations): lexical's and, when lexical is a file's private names (lexicalScopeOf: a top-level
  // declaration's in a file with private names, design.md 15), the scope around them, where a declaration not private
  // itself is (homeScope). Until 2026-12-01 lexical's alone: in a file with a private helper a public template's
  // specializations and a function's other declarations were none, silently (`kind(2.0)` ran the template where
  // `template<> i32 kind<f64>(f64)` gives 102, `width<f64>` was the template's 4 where its specialization gives 8).
  template<class Each>
  void forEachDeclarationAt(Scope* lexical, uint32_t symbol, Each&& each)
  {
    for (Scope* s : {lexical, lexical && lexical->privateTo ? lexical->parent : nullptr})
      if (const std::vector<Entry>* entries = s ? s->find(symbol) : nullptr)
        for (const Entry& e : *entries)
          each(e.decl);
  }

  // lookupInScope in lexical, and where it finds nothing beyond a file's private names (forEachDeclarationAt).
  bool lookupAt(Scope* lexical, uint32_t symbol, Lookup& out, int depth, bool withUsing = true);

  // Where a package's, a library's or a list's declaration is (design.md 15): the scope of its audience's names in its
  // namespace, else null (a declaration of the program or of its file: its lexical scope says where).
  Scope* audienceHome(const Decl* d);
  // forEachDeclarationAt for the declarations of symbol where d has its others: d's audience's names first, where it is a
  // package's or a library's, then those beside its lexical scope.
  template<class Each>
  void forEachDeclarationOf(Decl* d, uint32_t symbol, Each&& each)
  {
    if (Scope* home = audienceHome(d))
      if (const std::vector<Entry>* entries = home->find(symbol))
        for (const Entry& e : *entries)
          each(e.decl);
    forEachDeclarationAt(lexicalScopeOf(d), symbol, each);
  }
  // A package's or a library's template's specializations (and deduction guides) in another file of its package, or of its
  // library, are its audience's as it is (design.md 15; those in its own file the parser gave its audience): moved there from
  // the namespace the index put them in, by finishIndex. One in a package under the template's is an error.
  void specializationsToTheirAudience();
  // lookupAt from d's lexical scope, and first in its audience's names where it is a package's or a library's.
  bool lookupAtDeclaration(Decl* d, uint32_t symbol, Lookup& out, int depth, bool withUsing = true);

  // Whether the specialization c is one of the class template primary: of its name, among the declarations primary's name
  // finds from c. The two may be written in two files, whose views of the namespace around them (lexicalScopeOf) differ
  // where one has private names (design.md 15). Until 2026-12-21 the views were compared, so that a specialization in a
  // file with any private name, or a private using-directive, and its template in another were none of each other, silently.
  bool specializes(ClassDecl* c, Decl* primary);

  // The scope around the class or enum d that argument-dependent lookup starts from (associatedNamespaces): the one it is
  // declared in (lexicalScopeOf), where a file's private names (design.md 15) stand for the global scope they hide unless d is
  // private to that file: another file's private operator is no candidate for d.
  Scope* operandScopeOf(Decl* d);

  // Takes from all the global functions that a function private to own's file (own: that file's private
  // scope, design.md 15) declares again, of its parameters: a file's private operator hides the global one
  // C++ would never declare in its translation unit (kpp/private_operators_of_two_files). The private
  // operators are the file's beside the global ones otherwise, as C++ overloads a source file's static
  // operator with those its headers declare.
  void hideGlobalsRedeclared(std::vector<Entry>& all, Scope* own);
  // Whether narrower, a function of one audience, hides wider, one of its name and a wider audience (design.md 15): it has
  // wider's parameters, a template wider's own template parameters and constraints too.
  bool hidesOfItsParameters(FunctionDecl* narrower, FunctionDecl* wider);
  // Whether g, declared beside d (forEachDeclarationOf), may be of the entity d declares, its definition or a specialization of
  // it: what a file's private function is, is in that file, and a package's or a library's in its files. (A list's: as before.)
  bool withinAudienceOf(const Decl* d, const Decl* g);

  // The candidates of a call whose ordinary lookup found the private functions of the file it is written in (l, found
  // in that file's private scope, design.md 15): those and the functions of the name in the scope the private scope
  // stands before (the global namespace, a scoped library's), less the ones a private function declares again with its
  // parameters (hideGlobalsRedeclared), as C++ overloads a source file's static function with the functions its
  // headers declare; kept for the run, as mergeOverloads' sets. l itself where it found anything but functions, or
  // that scope declares no other function of the name. A call the private function takes and a global one takes
  // better is the walk's error (Walker::reportPrivateTakenOver).
  // A package's or a library's functions likewise (design.md 15): those of the audiences wider than the one l found them
  // in, narrowest first, then the namespace's, each set less what a narrower one declares again. Those private to a list
  // among l's are beside them all: they hide none.
  // Beside them the functions that the using-directives there find (l.nominated), a namespace's own and those of the
  // audiences that the file is in, each of its audience's level.
  std::mutex privateBesideGlobalsMutex;
  std::map<std::vector<const void*>, std::unique_ptr<std::vector<Entry>>> privateBesideGlobalsSets;
  // Of each set made: each function's level (audienceLevel), and the file whose private function it is, or whose private
  // using-declaration names it.
  struct AudienceLevel
  {
    uint8_t of;
    const ParsedFile* file = nullptr;
  };
  // The level of the names of the scope s, a namespace's or a view of one: 0 a file's private ones, a package's below those of the
  // packages around it, its library's, then the program's; noLevel, a list's of functions and classes, is neither narrower
  // nor wider than another.
  static constexpr uint8_t noLevel = 255;
  static uint8_t audienceLevel(const Scope* s);
  std::unordered_map<const std::vector<Entry>*, std::vector<AudienceLevel>> privateBesideGlobalsLevels;
  Lookup privateBesideGlobals(const Lookup& l, uint32_t symbol, int depth);
  // Whether a call has more functions than those l found, by their audiences (privateBesideGlobals).
  static bool besideWider(const Lookup& l) { return l.found == Found::Global && l.foundIn && (l.foundIn->privateTo || l.foundIn->audience || l.nominated); }
  // The functions of the name symbol among which a type chooses where l found it (`i32 (*p)(i32) = helper;`), as a call's arguments
  // do: l's with those of the wider audiences, where they are of several; else null. (A use without such a type has l's alone.)
  const std::vector<Entry>* joinedAudiences(const Lookup& l, uint32_t symbol, int depth);
  // Lookup::nominated: lists of scopes, each once: of each nominated namespace that of the file's private names there, its
  // audiences' and its own, in that order.
  std::mutex nominatedViewsMutex;
  std::map<std::vector<Scope*>, uint32_t> nominatedViewNumbers;
  std::vector<const std::vector<Scope*>*> nominatedViews; // (of those, by number from 1)
  // The functions of a set privateBesideGlobals made (joined) of a narrower level than f's (one not in it: the widest's), whose
  // taking a call f takes better is the walk's error (Walker::reportPrivateTakenOver); none for another set, and no private
  // function of the file that declares f.
  std::vector<Entry> narrowerThan(const std::vector<Entry>* joined, const Decl* f);
  // functions, where they are of several audiences: such a set, or one of withNamespaceUsings' or mergeOverloads' with one's
  // functions in it; null otherwise. audienceLevels: the level of each of them, noLevel for one that is of no such set (what
  // the namespace declares beside those its using-declaration names).
  const std::vector<Entry>* ofSeveralAudiences(const std::vector<Entry>* functions);
  std::vector<AudienceLevel> audienceLevels(const std::vector<Entry>* functions);

  // The template parameter that a plain alias stands for by its name alone, through further aliases, as a lookup of the
  // parameter's name gives it (Found::Dependent); found nothing where it stands for something else.
  Lookup parameterOfAlias(Decl* alias, int depth);

  // Whether d is an alias of a namespace, `namespace Open = Open_v2;`: what it stands for is no type.
  static bool isNamespaceAlias(const Decl* d);
  // Resolves a type to the scope it denotes (class/enum/namespace scope), following aliases.
  Scope* scopeOfType(Type* type, Scope* context, const LocalStack* locals, int depth);

  Scope* scopeOfEntry(const Entry& e, int depth);

  void noteRelations(Scope* s);

  void ensureBases(Scope* cls, int depth);
  // Whether a base of the type `base`, as its class writes it (written, in the names of its base clause, baseClauseLocals) without an
  // instance's arguments, depends on the parameters of a template around the class: it names one, or has an argument that is computed of
  // one (`Num<N + 1>`), or it is a class that the code of a template declares, another class in each instance.
  bool isDependentBase(const Ty* base, Type* written, Scope* scope, const LocalStack& clause);
  // A class that is its own base (`struct A : B {}; struct B : A {};`, C++'s incomplete base) is an error at the class, and
  // that base goes, so that what follows bases reaches an end; of the classes the index reached, single-threaded, at
  // the index's end. A cycle through a plain class only: of templates alone, the instances made say so (directBases' limit).
  void breakBaseCycles(std::vector<Scope*> classes);

  void ensureUsing(Scope* ns, int depth);
  // Every namespace's using-directives, resolved before anything else looks a name up (finishIndex, single-threaded): each
  // directive's name through the directives found so far, in declaration order, and those that name nothing again until
  // nothing more is found (`using namespace outer; using namespace inner;` with outer::inner).
  void resolveUsingDirectives(const std::vector<Scope*>& scopes);
  // The namespaces that s's using-directives nominate (while resolveUsingDirectives runs, those found so far).
  const std::vector<Scope*>& nominatedBy(Scope* s, int depth);
  // The namespace that a using-directive's name names from context ([basic.lookup.udir] 1: only namespaces are considered, so
  // that a data member of the class around, a function or a variable of the name hides none), an alias's too: null, none.
  // two: what the first of its parts found that two namespaces have, twoAt being the part's index.
  Scope* namespaceNamed(const QualifiedName& name, Scope* context, const LocalStack* locals, int depth, Lookup* two = nullptr);

  void ensureUsingEnums(Scope* cls, int depth);

  // Whether a member is one of each object (a non-static data member or member function): reached
  // through two base subobjects, it is two members.
  static bool isInstanceMember(const Decl* d);
  // A class scope that several classes share: a class template's, or one nested in it (each instance's members are its own).
  static bool sharedByInstances(const Scope* s);

  // Looks a symbol up in one scope: its own entries (but for pastOwn), using-enums, bases, then (withTemplateParams) a class
  // template's parameters, which a member of a base hides ([temp.local] 9). scopesOnly: a name before a `::`, for which only what may
  // name a scope counts (mayNameScope), in the scope as in its bases and in the namespaces that it sees.
  // answers: what the bases that may be met again on the way down (Scope::mayBeItsOwnBase) have, each asked once.
  using BaseAnswers = std::unordered_map<const Scope*, std::pair<bool, Lookup>>;
  bool lookupInScope(Scope* s, uint32_t symbol, Lookup& out, int depth, bool withUsing = true, bool skipDependentBases = false,
                     bool withTemplateParams = true, bool pastOwn = false, bool scopesOnly = false, BaseAnswers* answers = nullptr);
  // r, what a further base of class scope cls has of the name symbol, beside out, what those before it have ([class.member.lookup]):
  // one member reached through two bases is one for a static member, a type or an enumerator (twiceIn where the instances of a class
  // template share it), as one that two using-declarations name (membersNamed) is; anything else two bases have is ambiguous.
  void withNextBase(Lookup& out, const Lookup& r, uint32_t symbol, Scope* cls, int depth);
  // l, or where it found one using-declaration of a class, the member that this names ([class.member.lookup] 3), unless what a
  // template's parameter names.
  Lookup membersNamed(const Lookup& l, int depth);
  // Whether f holds of a class scope that cls derives from, directly or not, as the scopes link them; dependent: through a base too
  // that a class's template parameters decide; past: bases that are not asked, nor what they derive from. Each that may be met again
  // on the way down is asked once. (Until 2026-12-28 whatever followed the scopes went every way through them: a program with
  // `template<i32 N> struct A : B<N - 1>, C<N - 1>`, a B and a C that derive from the other two and a specialization that ends them
  // never finished compiling.)
  template<typename F>
  bool anyBaseScope(Scope* cls, int depth, const F& f, bool dependent = true, std::initializer_list<const Scope*> past = {},
                    std::unordered_set<const Scope*>* met = nullptr)
  {
    if (depth > maxNestedLevels || cls->baseTypes.empty())
      return false;
    ensureBases(cls, depth);
    std::optional<std::unordered_set<const Scope*>> own;
    if (!met && cls->mayBeItsOwnBase())
      met = &own.emplace();
    for (size_t i = 0; i < cls->baseScopes.size(); ++i)
    {
      Scope* b = cls->baseScopes[i];
      if ((dependent || !cls->baseScopeDependent[i]) && std::find(past.begin(), past.end(), b) == past.end() &&
          (!met || !b->mayBeItsOwnBase() || met->insert(b).second) && (f(b) || anyBaseScope(b, depth + 1, f, dependent, past, met)))
        return true;
    }
    return false;
  }
  // An unqualified name in the class scope s around it: s's own and its bases' that do not depend on its parameters
  // ([temp.dep] 3), each base's as that instance has it (basesVaryByInstance), before any scope around s.
  // instance: the one whose member's explicit specialization the name is in (instanceOfMemberSpecialization), whose bases are
  // all known, as those of the classes around it are.
  // pastOwn: lookupInScope's.
  bool lookupInClassAround(Scope* s, uint32_t symbol, Lookup& out, int depth, bool withTemplateParams = true, const Ty* instance = nullptr,
                           bool scopesOnly = false, bool pastOwn = false);
  // The parameter that symbol names in the member class cls by its definition's header (Scope::headerParams): one of the class
  // template whose scope is `of`, or of any around cls (nullptr). nullptr: none.
  static Decl* parameterByHeader(const Scope* cls, uint32_t symbol, const Scope* of);
  // The function's or static data member's definition outside its class template that code is in, with a header of its own
  // (`template<typename U> i32 Box<U>::size() const {...}`), or nullptr.
  static const Decl* outsideDefinitionAround(const Decl* code);
  // Whether one of the classes s derives from (but through a base that depends on s's parameters) is an instance whose own
  // bases its arguments decide, `template<typename T> struct Padded : T` or `struct Via : Traits<T>`: the scopes, where a
  // class template has one for all of its instances, do not tell which class that is.
  bool basesVaryByInstance(Scope* s, int depth);
  // A member of class s, its bases' too: never the class template's parameters, which are no members (a qualified name,
  // `Wrapper<i8>::Value`, a member access, a derived class's lookup; [temp.local] 7, [class.member.lookup] 1).
  bool lookupMember(Scope* s, uint32_t symbol, Lookup& out, int depth, bool scopesOnly = false)
  {
    return lookupInScope(s, symbol, out, depth, true, false, false, false, scopesOnly);
  }

  // The name in namespace s's inline namespaces (Scope::inlineScopes, and theirs), added to out: what
  // out found (found) and they find are one lookup, the functions of the name one overload set
  // ([namespace.qual] 2). Whether anything was found.
  bool withInlineNamespaces(Scope* s, uint32_t symbol, Lookup& out, bool found, int depth, bool scopesOnly = false);
  // The name in the namespaces namespace s's using-directives nominate, for a namespace that declares none of it
  // ([namespace.qual] 2): each one's own, or where it has none, the namespaces its directives nominate, transitively,
  // all in one lookup (functions of the name one overload set, other names ambiguous). seen: the namespaces looked in,
  // each once. Whether anything was found.
  bool lookupThroughUsings(Scope* s, uint32_t symbol, Lookup& out, int depth, std::vector<Scope*>& seen, bool scopesOnly = false);
  // A name `using enum E;` brings into a class or namespace: one of E's enumerators, never another member of E.
  bool usingEnumFinds(Scope* e, uint32_t symbol, Lookup& out, int depth);

  // Whether a declaration can name a scope, as the part before `::` must: a namespace, a class,
  // an enumeration, an alias, a template parameter (C++ looks only at those there).
  static bool namesScope(const Decl* d);
  // So, or a using-declaration of such a one, or of what a template's parameter decides.
  bool mayNameScope(Decl* d);
  // Whether l, the lookup of a name before a `::`, found what names no scope, a variable, a function or an enumerator, alone or beside
  // what another base or namespace has: it hides nothing there, so the name is looked up again for scopes only.
  bool foundNoScope(const Lookup& l);

  // qualifierOnly: the name is followed by `::` (`thisThread::get_id()` with a local variable
  // thisThread in scope): variables and functions of the name are passed over.
  // A lookup the name of a false `when` declaration stopped (design.md 19): nothing found, and why.
  static Lookup absentStop(const Lookup& l);

  // namespaceOnly: what names no namespace is passed over (namespaceNamed).
  // In the type of an alias or a typedef (LocalStack::typeOf) its own name is not it, which C++ declares after its type
  // ([basic.scope.pdecl] 3), but what its class's bases, its namespace's using-directives or the scopes around have: `using
  // Option = Option<DataType>;` in a class deriving the template, `using Node = Node::Child;`, `typedef struct Pool<Titem>
  // Pool;` in a class nested in Pool. (And one that its class qualifies, `using Context = typename Decoder<T>::Context;` in
  // Decoder, is what the class's bases have: lookupWritten.) A variable's is its other declaration (`extern T queue;` and
  // `decltype(queue) queue;`), or that of a scope around (`decltype(count) count = 0;` in a namespace beside ::count).
  Lookup lookupUnqualified(uint32_t symbol, Scope* context, const LocalStack* locals, int depth, bool qualifierOnly = false,
                           bool namespaceOnly = false);
  // The type a NamedType names: an elaborated `struct stat s` passes over a variable or a function
  // of the name, as C++ does ([basic.lookup.elab]).
  Lookup lookupTypeName(const NamedType* t, Scope* context, const LocalStack* locals, int depth, const Subst* subst,
                        const std::vector<Decl*>* elementPacks = nullptr, uint32_t elementIndex = 0);
  // Whether type, as written, holds the node t: itself, or within it (a template's argument, a pointer's pointee, ...).
  static bool typeHolds(const Node* type, const Node* t, int depth);
  // Whether lookup l of the name t found a data member from within that member's own declared type (`OnUpdateFunc*
  // OnUpdateFunc`, `Box<Value> Value`), which names what is around its class instead (lookupTypeName).
  static bool ownMemberOfItsType(const Lookup& l, const NamedType* t);
  // The typed union whose tag or creator lookup l of the name t found from within the type of one of its alternatives, or null.
  static Decl* typedUnionAround(const Lookup& l, const NamedType* t);

  // The nearest namespace enclosing both a and b (the global one at worst).
  static Scope* enclosingBoth(Scope* a, Scope* b);

  // The entity a namespace's using-declaration names (`using Colors::Red;`), else d itself. dependent is set where one on the way names
  // a member of what a template's parameter names (`using Base::limit;` with `using Base = T;`), and that is no such entity.
  Decl* throughUsing(Decl* d, int depth, bool* dependent = nullptr);
  // What a using-declaration names, its name looked up where it is written: of functions the set a call there has, those a
  // namespace's using-declarations name (withNamespaceUsings) and those of wider audiences (privateBesideGlobals) in it.
  // Nothing while that lookup is under way, where the lookup finds the using-declaration again (`using BaseType::Base;`
  // inheriting a base's constructors through an alias, whose type names Base, which the using-declaration declares in the
  // class; two namespaces' `using`s of each other's name).
  Lookup usingTarget(const UsingNameDecl* u, int depth);
  // What u's name finds in `scope` (null: where u stands) among the names in sight at u, those of the function around its class
  // included, under the arguments of the instance whose body declares that class.
  Lookup namedByUsing(const UsingNameDecl* u, int depth, Scope* scope = nullptr);

  // One name found twice at one level (a namespace's own declaration and a using-directive's, or
  // two directives'): the same entity (also when one of them is a using-declaration of it, `using
  // Colors::Red;` beside `using namespace Colors;`, or both are names of one type), or functions (one overload set), or ambiguous.
  Lookup sameNameTogether(const Lookup& a0, const Lookup& b0, int depth);

  // The name of an alias or a typedef looked up where it is declared, past it: as in its own type.
  Lookup lookupPastAlias(Decl* alias, uint32_t symbol, int depth);

  // The classes, enumerations and lambdas associated with an argument of type t ([basic.lookup.argdep] 3), each once: its own,
  // the class that it is a member of, its bases, direct and indirect, and those associated with the types among its own
  // template arguments (a template among them: the class that it is a member of, and itself, into templates where that is asked:
  // it brings its namespace alone); those of the types of a function's parameters and result, and of a pointer to a member's
  // class and member. Not what is around the class around it or around a base, nor what these are given: `Table<Key>::Iter` has
  // nothing to do with Key. without gets the classes whose bases are not among them as their own base clauses ask (BaseQuestion):
  // what the call finds is noted (noteCall).
  void associatedTypes(const Ty* t, std::vector<const Ty*>& out, std::vector<const Ty*>* templates = nullptr, std::vector<const Ty*>* without = nullptr);
  void associatedTypes(const Ty* t, std::vector<const Ty*>& out, std::vector<const Ty*>* templates, std::vector<const Ty*>& visited, int depth,
                       std::vector<const Ty*>* without);
  // The namespaces argument-dependent lookup searches for an argument of type t: the innermost one around each class,
  // enumeration and lambda associated with it, the global one too (around a private class's names, and around an inline one,
  // the next). unnamed: the unnamed namespaces (not inline) among them, which kpp has in the namespace around each (Indexer),
  // for keepArgumentDependent.
  void associatedNamespaces(const Ty* t, std::vector<Scope*>& out, std::vector<const NamespaceDecl*>* unnamed = nullptr,
                            std::vector<const Ty*>* without = nullptr);
  void namespacesAround(const Ty* associated, std::vector<Scope*>& out, std::vector<const NamespaceDecl*>* unnamed); // (one's)
  // l, which argument-dependent lookup found in a namespace, without the functions of an unnamed namespace in it (not
  // inline) that is none of `unnamed`, the arguments' (associatedNamespaces): an unnamed namespace's names are the
  // namespace around it's by a using-directive ([namespace.unnamed] 1), which argument-dependent lookup does not
  // follow ([basic.lookup.argdep] 4), where kpp has them in that namespace's scope (Indexer). False when none is left.
  // Until 2026-12-02 they were candidates: `check(t)` in namespace outer::utils called the unnamed namespace's
  // check(Thing*) over utils::check(const Thing*) for a Thing* t, silently, and VerseCompiler's IsSubtype(Class,
  // Interface, Version) in SemanticTypeUtils::Join was ambiguous with the unnamed namespace's IsSubtype.
  bool keepArgumentDependent(Lookup& l, const std::vector<const NamespaceDecl*>& unnamed);
  std::mutex adlOverloadsMutex;
  std::map<std::pair<const void*, std::vector<const void*>>, std::unique_ptr<std::vector<Entry>>> adlOverloads;

  // The friend functions defined in a class (hidden friends: static members to the compiler, the
  // parser's DF_Static) named symbol, which no lookup finds but argument-dependent lookup through an
  // argument that the class is associated with (associatedTypes).
  // Kept per class definition and symbol; a compile server's build that changed the index makes
  // them again (forgetMergedOverloads).
  std::mutex hiddenFriendsMutex;
  std::map<std::pair<const Decl*, uint32_t>, std::unique_ptr<std::vector<Entry>>> hiddenFriendSets;
  std::vector<ClassDecl*> hiddenFriendsDecided; // the classes whose hiddenFriendState is set (forgetMergedOverloads)
  const std::vector<Entry>* hiddenFriendsOf(ClassDecl* def, uint32_t symbol);

  // The hidden friends named symbol that argument-dependent lookup finds through an argument of
  // type t, those of the classes associated with it, each set with its class's template arguments.
  struct HiddenFriends
  {
    const std::vector<Entry>* entries;
    const Ty* cls;
  };
  void hiddenFriends(const Ty* t, uint32_t symbol, std::vector<HiddenFriends>& out, std::vector<const Ty*>* without = nullptr);
  // The class instance declaring f, a hidden friend that a call with arguments of these types runs (GlobalScope::hiddenFriendClass).
  const Ty* hiddenFriendClass(FunctionDecl* f, const std::vector<const Ty*>& argTypes);

  // The class arguments an overload set's candidates differ in: the functions two instances of one class template bring
  // into one set (`using Base<i16>::width; using Base<i64>::width;`, `using Base<Ts>::size...;` over Base<i32> and
  // Base<f64>, the hidden friends of Compatible<i32>::mixin and Compatible<i64>::mixin), each its instance's, as C++ has
  // them: two functions (chooseAmong's candidateSubsts). The set's shared arguments bind the parameters the instances
  // bind differently to no type, so that a use that does not take these sees no function of either instance. Until
  // 2026-12-01 a set had one Subst, its first instance's: `width(i64(1))` was ranked and called as Base<i16>'s,
  // silently, and two instances' hidden friends were an error.
  struct InstanceArgs
  {
    std::vector<Subst> substs;                 // one per instance
    // per instance: the class it is, which a call of one of its functions records (CallExpr::calleeClass): the base a
    // using-declaration names (Base<f64>, whose own base may declare the function), the class declaring a hidden friend
    std::vector<const Ty*> classes;
    std::vector<int32_t> entry;                // per entry of the set: an index into substs, or -1 (the set's shared arguments)
    std::shared_ptr<std::vector<Entry>> owned; // the set, where it was made for these (several instances' hidden friends)
    bool empty() const { return substs.empty(); }
    // Whether two of the instances bind one parameter to two types (else one Subst serves them all).
    bool conflicting() const;
  };
  // The class arguments of each entry of a set that instances describes, for pickOverload: its instance's, then shared's
  // other pairs; null for an entry of the shared arguments. build gives null without instances. pickOverload leaves in
  // chosen and chosenClass the arguments and the class of the instance whose function it chose (null: the shared ones).
  struct EntrySubsts
  {
    std::vector<Subst> storage;
    std::vector<const Subst*> perEntry;
    std::vector<const Ty*> classes; // per entry: its instance's class
    const Subst* chosen = nullptr;
    const Ty* chosenClass = nullptr;
    EntrySubsts* build(const InstanceArgs* instances, const Subst* shared);
  };

  // The functions of a name that the member lookup in a class finds, those of its using-declarations among them, as the walk
  // has them (Walker::memberOf): shared, the class arguments that they share, and instances, those that they differ in
  // (instances.entry of each function; empty where they differ in none).
  struct MemberFunctions
  {
    std::vector<FunctionDecl*> functions;
    Subst shared;
    InstanceArgs instances;
    bool ambiguous = false; // two bases have the name and no using-declaration names one: the functions are the first one's
    // Leaves those that keep holds for.
    template<typename Keep>
    void filter(Keep&& keep)
    {
      size_t kept = 0;
      for (size_t i = 0; i < functions.size(); ++i)
        if (keep(functions[i]))
        {
          if (i < instances.entry.size())
            instances.entry[kept] = instances.entry[i];
          functions[kept++] = functions[i];
        }
      functions.resize(kept);
      if (kept < instances.entry.size())
        instances.entry.resize(kept);
    }
  };
  MemberFunctions memberFunctions(const Ty* t, uint32_t symbol);
  // Whether the member of the name that each of the classes has, but for those that have none, is one (Walker::oneMember).
  bool nameOneMember(const std::vector<const Ty*>& classes, uint32_t symbol);
  // The one of them that a call with arguments of these types on the object (null: none, or not known) runs, chooseAmong's, each
  // a candidate under its own class arguments: set.shared is then the chosen one's, and in (where given) the class that a
  // using-declaration names it in, null for one that the lookup finds without.
  FunctionDecl* chooseMember(MemberFunctions& set, const std::vector<const Ty*>& argTypes, const Ty* object, bool& ambiguous,
                             const Ty** in = nullptr, bool userDefined = true);
  // The classes that declare member among t and its bases, in the order of the bases: two where they are instances of one
  // class template (`struct Both : Base<i32>, Base<i64>`). An anonymous struct's or union's member is of the class around it.
  std::vector<const Ty*> declaringClasses(const Ty* t, const Decl* member);
  // The one of them that f, found through a using-declaration naming class in (null: found without one), is declared by.
  const Ty* declaringClass(const Ty* t, const FunctionDecl* f, const Ty* in);
  // Each function of the set that the member lookup in t found, with the class that declares it; none twice.
  std::vector<std::pair<const FunctionDecl*, const Ty*>> functionsWithClasses(const MemberFunctions& set, const Ty* t);
  // The one of them whose f an operator of an object of class t runs, f chosen for it already (GlobalScope::memberInstance).
  const Ty* memberInstance(const Ty* t, FunctionDecl* f, const std::vector<const Ty*>& argTypes, const Ty* object);
  // The one of them whose member its name in t is: the one that a using-declaration names (`using Base<i64>::value;`), else the
  // first. Of a function that using-declarations name in two of them (namedInstances) the one where its type is type, null without one.
  const Ty* memberInstance(const Ty* t, const Decl* member, const Ty* type = nullptr);
  // The ones of them that f's name in t is a function of, where there are two or more: one for `using Base<i64>::of;`, both for
  // `using Base<i32>::of; using Base<i64>::of;`, two functions of one declaration that a target tells apart as it does overloads.
  std::vector<const Ty*> namedInstances(const Ty* t, const FunctionDecl* f);
  // GlobalScope::usualDeallocation of the operator delete (or operator delete[]) that the lookup in t found.
  Deallocation usualDeallocation(const MemberFunctions& found, const Ty* t, bool overAligned);
  const Ty* alignValType(); // std::align_val_t (null without the library)

  // The hidden friends named symbol the arguments find (hiddenFriends) as one lookup, and in subst
  // their classes' template arguments; the classes of two found sets being instances of one template
  // (`Box<int> == Box<long>` with Box's friend operator==), whose parameters would take two
  // arguments, is said in conflict and nothing is found, unless instances is given: then each set's
  // friends are candidates with their class's arguments there (InstanceArgs), subst the ones they share.
  Lookup hiddenFriendLookup(uint32_t symbol, const std::vector<const Ty*>& argTypes, Subst& subst, std::string* conflict = nullptr,
                            InstanceArgs* instances = nullptr);

  // The functions of the name that argument-dependent lookup finds in ns, a namespace associated with an argument's type
  // (associatedNamespaces; unnamed: the arguments' unnamed ones), for file's code: its own private ones there first (design.md
  // 15), then its packages' and its library's, beside the namespace's, those that a using-declaration there names among them
  // and never those that a using-directive there nominates ([basic.lookup.argdep] 4). No declaration: none. privateOnly: as
  // addArgumentDependentCandidates'.
  Lookup associatedFunctions(uint32_t symbol, Scope* ns, const ParsedFile* file, const std::vector<const NamespaceDecl*>& unnamed,
                             const std::vector<Entry>** privateOnly = nullptr);

  // The functions that an unqualified lookup of the name finds from the code at scope past every class's members, as an
  // operator's is looked up ([over.match.oper] 3.2) and a range-for's begin: those that a using-declaration of the blocks
  // around the code names (locals), else those of the innermost namespace around it that has the name, its own, those of its
  // using-declarations and those that its using-directives and the blocks' nominate, each file's private ones beside them.
  // privateOnly: as addArgumentDependentCandidates'.
  Lookup functionsAround(uint32_t symbol, Scope* scope, const LocalStack* locals, const std::vector<Entry>** privateOnly = nullptr);

  // The free functions of an operator's name that are candidates for operands of these types in the code at scope (locals:
  // whose code it is, and what its blocks declare), but for the operands' classes' hidden friends (hiddenFriendLookup): what
  // argument-dependent lookup finds and what ordinary lookup finds, ranked together as C++ ranks them ([over.match.oper] 3), and
  // the private operators of the code's file, wherever in it the code is (design.md 15). The walk (operatorFunction), the
  // evaluator (constFreeCandidates) and codegen (GlobalScope::findFree) have them from here. Until 2026-12-24 each looked for
  // them on its own, from each class operand's scope and the code's outwards to the first namespace with an operator of that
  // name. So `out << node` of a Node* printed its address beside the operator<<(Out&, const Node*) of Node's namespace, and one that a
  // block's using-directive or using-declaration brings in was passed over, silently both; and an operator of a namespace around the
  // operand's, or behind a using-directive of it, was called where C++ takes the built-in one.
  struct FreeCandidates
  {
    std::vector<Entry> all;
    std::unordered_set<Decl*> seen;
    std::vector<const std::vector<Entry>*> sets; // (whose functions are in all already)
    void add(const Lookup& look); // look's functions, each once
  };
  FreeCandidates freeCandidates(uint32_t symbol, const std::vector<const Ty*>& argTypes, Scope* scope, const LocalStack* locals);
  // The functions of the name symbol that a call from file's code with arguments of these types finds, where `without` are the classes that
  // it did not look into the bases of (associatedTypes): the call is asked about again with these bases (noteQuestion).
  void noteCall(const std::vector<const Ty*>& without, uint32_t symbol, const ParsedFile* file, const std::vector<Entry>& found,
                const std::vector<const Ty*>& argTypes);

  // l, the lookup of an unqualified call's name in the code at scope (locals: whose code it is), with the functions of the
  // name that the namespaces associated with the argument types declare (associatedNamespaces) added, those the code sees
  // (design.md 15), and the friend functions their classes define (hiddenFriendLookup), whose classes' template arguments go
  // into friendArgs. instances: where the friends of two instances of one class template are among them, theirs
  // (InstanceArgs), l's set made for them. privateOnly: where it holds none, the file's private functions that a namespace's
  // were added beside, for the error of a call a global one takes better (Walker::reportPrivateTakenOver).
  void addArgumentDependentCandidates(Lookup& l, uint32_t symbol, const std::vector<const Ty*>& argTypes, Scope* scope, const LocalStack* locals,
                                      Subst& friendArgs, InstanceArgs& instances, const std::vector<Entry>** privateOnly);

  // The function that `begin(range)` or `end(range)` (symbol) calls in a range-for of the code at scope, over a class that
  // has not both as members, a pointer or an enumeration: one that argument-dependent lookup finds ([stmt.ranged] 1), else,
  // where none of those takes the range, one the code around the loop sees, which C++ does not look for. The walk, the
  // evaluator and codegen ask it here.
  // (Until 2026-12-22 it was looked for from the scope of the range's class, so that the loop called the private begin and
  // end of that class's file, silently: kpp/range_for_calls_the_private_begin_and_end_its_code_sees.)
  struct RangeFunction
  {
    FunctionDecl* function = nullptr;
    Subst classArgs;                  // a friend's: its class's instance's
    std::vector<FunctionDecl*> tied;  // those that take the range equally well, where none is better (function null)
    FunctionDecl* narrower = nullptr; // one of a narrower audience (design.md 15) that takes the range, which function takes better
  };
  RangeFunction rangeFunction(uint32_t symbol, const Ty* range, Scope* scope, const LocalStack* locals);
  // Where it finds none for file's code at scope: what one that takes the range is private to (hiddenBy), for the error.
  std::string rangeFunctionHiddenBy(uint32_t symbol, const Ty* range, const ParsedFile* file, Scope* scope);

  // An unqualified lookup's answer past the locals, the scope chain's (the classes around the name with their bases, the
  // namespaces and what their using-directives nominate, the file's private names), kept by what it depends on: the name,
  // the context and the file it is looked up for (privateFileFor), whose view of a namespace is that namespace here. One
  // name is looked up from one context again and again: in every instance's walk of a template's
  // body, in each type code generation asks for (Unreal's BlankProgram: 161 M lookups past the locals, 80,216 of them
  // different). Computed as if asked from the top (depth 0, a CachedEvaluation) and its reads replayed to each asker
  // (CollectUses), as the evaluator's cached answers are; one that tripped, that a cycle cut through a computation
  // around it (cutFromOutside) or that a lookup's guard cut short (lookupCuts) is not kept. Where the locals take part
  // (a member function of a local class past whose scope the search comes, a block's using-directive) the chain is
  // searched as before. Kept from the end of finishIndex; an index change forgets them all (forgetKeptAnswers).
  struct ChainKey
  {
    uint32_t symbol;
    bool qualifierOnly;
    bool namespaceOnly;
    Scope* context;
    const ParsedFile* file;
    bool operator==(const ChainKey&) const = default;
  };
  struct ChainKeyHash
  {
    size_t operator()(const ChainKey& k) const
    {
      uint64_t h = (uint64_t(k.symbol) << 2 | uint64_t(k.namespaceOnly) << 1 | uint64_t(k.qualifierOnly)) * 0x9E3779B97F4A7C15ull;
      h = (h ^ reinterpret_cast<uintptr_t>(k.context)) * 0xFF51AFD7ED558CCDull;
      h = (h ^ reinterpret_cast<uintptr_t>(k.file)) * 0xC4CEB9FE1A85EC53ull;
      return size_t(h ^ (h >> 29));
    }
  };
  struct ChainAnswer
  {
    ChainKey key;
    size_t hash;
    Lookup found;
    std::vector<CollectedUse> uses;
    Nesting needed;
  };
  // A shard of answers kept by their keys (keptChain's, the declared types under a substitution declaredTypeOf keeps), read
  // without a lock (a shared lock's counter, written by every reader, was 8% of the samples): open addressing, each slot
  // set once, a table replaced by a bigger one that holds the same answers, the old one kept for the readers still in it
  // until forgetKeptAnswers, which nothing runs beside.
  template<typename Answer>
  struct KeptShard
  {
    struct Table
    {
      explicit Table(size_t size) : mask(size - 1), slots(new std::atomic<const Answer*>[size])
      {
        for (size_t i = 0; i < size; ++i)
          slots[i].store(nullptr, std::memory_order_relaxed);
      }

      size_t mask;
      std::unique_ptr<std::atomic<const Answer*>[]> slots;
    };

    // The answer of the key that hash and same (the key's comparison) give, if one is kept.
    template<typename Same>
    const Answer* find(size_t hash, const Same& same) const
    {
      const Table* t = table.load(std::memory_order_acquire);
      if (!t)
        return nullptr;
      for (size_t i = hash & t->mask;; i = (i + 1) & t->mask)
      {
        const Answer* a = t->slots[i].load(std::memory_order_acquire);
        if (!a || (a->hash == hash && same(*a)))
          return a;
      }
    }

    // Keeps the answer, unless another thread kept the key first, and gives the one that is kept.
    template<typename Same>
    const Answer* keep(std::unique_ptr<Answer> answer, const Same& same)
    {
      std::lock_guard lock(mutex);
      if (const Answer* kept = find(answer->hash, same))
        return kept;
      const Answer* const made = answer.get();
      answers.push_back(std::move(answer));
      auto place = [](const Table& t, const Answer* a)
      {
        size_t i = a->hash & t.mask;
        while (t.slots[i].load(std::memory_order_relaxed))
          i = (i + 1) & t.mask;
        t.slots[i].store(a, std::memory_order_release);
      };
      const Table* t = table.load(std::memory_order_relaxed);
      if (t && answers.size() * 2 <= t->mask + 1)
      {
        place(*t, made);
        return made;
      }
      // (a bigger table, all of them in it, then published: a reader in the old one finds what it held)
      auto bigger = std::make_unique<Table>(t ? (t->mask + 1) * 2 : 256);
      for (const std::unique_ptr<Answer>& a : answers)
        place(*bigger, a.get());
      table.store(bigger.get(), std::memory_order_release);
      tables.push_back(std::move(bigger));
      return made;
    }

    // What the shard holds, which the caller frees (forgetDeclaredAnswers).
    struct Held
    {
      std::vector<std::unique_ptr<Table>> tables;
      std::vector<std::unique_ptr<Answer>> answers;
    };
    Held take()
    {
      std::lock_guard lock(mutex);
      table.store(nullptr, std::memory_order_relaxed);
      return {std::exchange(tables, {}), std::exchange(answers, {})};
    }
    void forget() { take(); }
    size_t size()
    {
      std::lock_guard lock(mutex);
      return answers.size();
    }

    std::mutex mutex; // (the writers')
    std::atomic<const Table*> table{nullptr};
    std::vector<std::unique_ptr<Table>> tables; // the current one last
    std::vector<std::unique_ptr<Answer>> answers;
  };
  KeptShard<ChainAnswer> chainShards[64];
  // Answers are kept from the end of finishIndex.
  std::atomic<bool> answersKept{false};
  Lookup keptChain(uint32_t symbol, Scope* context, const LocalStack* locals, bool qualifierOnly, bool namespaceOnly);
  // Every kept answer, the scope chains' and the declared types' (an index change).
  void forgetKeptAnswers();
  // The declared types kept under a substitution (DeclaredAnswer): an edit's walks or declared types forgotten.
  void forgetDeclaredAnswers();
  // What a compile server's build leaves of them, once it has answered its client.
  void releaseKeptAnswers();

  // Two lookups' function overloads as one set (kept for the run: a lookup's overloads outlive it);
  // `a` alone when either found something other than functions.
  std::mutex mergedOverloadsMutex;
  std::map<std::pair<const void*, const void*>, std::unique_ptr<std::vector<Entry>>> mergedOverloads;
  // A compile server's build that changed the index (step 4): the merged sets are made again from
  // the entries as they are now; the old ones stay allocated (a lookup result may still point at one).
  std::vector<std::unique_ptr<std::vector<Entry>>> retiredOverloads;
  void forgetMergedOverloads();
  Lookup mergeOverloads(const Lookup& a, const Lookup& b);

  // A class and a function of one name in one scope: a C header's struct and function, which C keeps
  // apart (a struct's name is its tag: `struct stat` and stat(), statvfs), and a nested class and a
  // member function (or data member) of one class, which C++ allows. Where a name is a value (a
  // call's callee, an identifier, the operand of &, a member access), it is the function, or the
  // variable or enumerator, as C++ hides the class there ([basic.scope.hiding]/2); as a type it stays
  // the class (pick: no `struct` needed). At namespace scope only the imported headers': two of the
  // program's declarations of one name are the global clash, and an imported and a program's one
  // too, so kpp's own names never meet this there.
  static void preferValue(Lookup& l);

  // `using lib::size;` in namespace wrap beside wrap's own size(int) (Filesystem's `using
  // __fs::file_size;`): the functions the namespace's using-declarations of the name stand for and
  // its own, as one overload set (kept for the run); l itself when none of its entries is such a
  // using-declaration, or when one of them is no function.
  // (partOfUsingOverloads: those made while a using-declaration among them was followed, without what that one names)
  std::mutex usingOverloadsMutex;
  std::map<const void*, std::unique_ptr<std::vector<Entry>>> usingOverloads;
  std::map<std::vector<const void*>, std::unique_ptr<std::vector<Entry>>> partOfUsingOverloads;
  Lookup withNamespaceUsings(const Lookup& l, int depth);
  // A lookup that a namespace's using-declaration answers (`using lib::Limit;`), as the lookup of what it names, through
  // another namespace's using-declaration too: a constant, a variable template, a concept, a type; functions as
  // withNamespaceUsings has them. Any other lookup as it is.
  Lookup throughNamespaceUsing(const Lookup& l, int depth);

  // The namespaces a body's using-directives nominate (LocalStack::usingDirective items), innermost first.
  bool lookupInLocalUsings(uint32_t symbol, const LocalStack& locals, Lookup& out, int depth);

  // Whether two template arguments are the same: the same type, or constants of the same value
  // (`IntegralConstant<bool, isSigned<T>>` folds to a bool true, the specialisation's written
  // `true` is typed by its parameter `T V`: the same argument).
  static bool sameArgument(const Ty* a, const Ty* b);
  // Whether two types are one, or are for some types and constants in the places where a part of one is not known.
  static bool mayBeSame(const Ty* a, const Ty* b, int depth = 0);
  // sameArgument of two arguments for a template's parameter param: an `auto` one's constants are the same only when their
  // types are too (`Name<Shape::Circle>` is no `Name<Color::Red>`, nor `Name<0>`).
  bool sameArgumentFor(const Decl* param, const Ty* a, const Ty* b);

  // Among a class template's entries, its primary template: the declaration that is no
  // specialisation, its definition when it has one. Null when the program declares none.
  static Decl* primaryOf(const std::vector<Entry>& entries);
  // The class or variable template among the declarations that l found, no specialization of it; null: none.
  static Decl* primaryFound(const Lookup& l);

  // The primary template's parameter that template argument i is for: its pack takes the rest.
  static Decl* parameterFor(Decl* primary, size_t i);

  // Whether t is a pack whole, `Ts...` (TypeTable::param).
  static bool isPackParam(const Ty* t);

  // Of a specialization c, a class template's or a variable template's (as in all of these): a partial one's patterns
  // (`<T, T, R...>`) as types, its own parameters standing for themselves. False when one does not convert.
  // valueDependent, when given, takes the positions of those that are or hold a value the parameters decide, unknown in the pattern
  // (`Kind<T, Num<i32(sizeof(T))>>`: no type holds it yet).
  // They are the same whatever is matched with them: made once (makePatterns) and kept, as a declared type is (DeclaredAnswer).
  bool specializationPatterns(Decl* c, Decl* primary, std::vector<const Ty*>& out, int depth, std::vector<size_t>* valueDependent = nullptr);
  bool makePatterns(Decl* c, Decl* primary, std::vector<const Ty*>& out, int depth, std::vector<size_t>& valueDependent);
  // Whether the type of a template's constant parameter names a parameter that earlier gives no argument for.
  bool ofOpenType(Decl* param, const Subst* earlier, int depth);
  struct PatternsAnswer
  {
    const Decl* c;
    const Decl* primary;
    bool exact; // a static_assert's (exactLayoutOnly)
    size_t hash;
    std::vector<const Ty*> patterns;
    std::vector<size_t> valueDependent;
    std::vector<CollectedUse> uses;
    Nesting needed;
  };
  KeptShard<PatternsAnswer> patternShards[16];

  // A specialisation written with fewer arguments than its primary has parameters
  // (`is_optional<Optional<T>>` of `template<typename T, typename Enable = void>`): the rest are
  // the primary's defaults, read with the arguments before them, as C++ completes it.
  // `enclosing`: a member template's enclosing class's arguments, which a default may name
  // (`template<typename U, typename W = T>` in Wrapper<T>). It stops at a default that gives no type or constant the
  // compiler could resolve or evaluate, its parameter then in `undecided` (the checker's error, checkSpecializationTie).
  void appendDefaultPatterns(Decl* primary, std::vector<const Ty*>& out, int depth, const Subst* enclosing = nullptr,
                             TemplateParamDecl** undecided = nullptr);

  // Deduces partial specialisation c's parameters from the arguments: `<T, T, R...>` against
  // <B, B, C> makes T = B and R = {C}, against <C, A, B> it does not match. A pack expansion
  // among the patterns (the last one, as C++ requires) takes the rest of the arguments. An
  // argument that is itself a pack expansion (the patterns of another specialisation, when
  // ordering them) matches only a pack expansion. False when c does not match.
  // (enclosing: a member template's enclosing instance's arguments, bound to its parameters before c's own are deduced)
  bool matchPatterns(Decl* c, Decl* primary, const std::vector<const Ty*>& args, std::vector<const Ty*>& deduced, int depth,
                     const Subst* enclosing = nullptr);

  // Whether explicit specialization c, `template<> struct S<i32>`, is the one for args, its own arguments completed by the
  // primary's defaults. enclosing: a member template's enclosing instance's arguments, which both may name.
  bool specializedFor(Decl* c, Decl* primary, const std::vector<const Ty*>& args, int depth, const Subst* enclosing);
  // The arguments that the specialization c of primary writes, and primary's defaults after them. enclosing: as specializedFor's.
  std::vector<const Ty*> specializedArguments(Decl* c, Decl* primary, int depth, const Subst* enclosing);

  // Whether partial specialisation a is at least as specialised as b: b's patterns match a's,
  // a's parameters standing for unique types (`<T, T, R...>` is, `<T, F, R...>` is not, either way). byPlace: set to whether
  // each of b's parameters stands for the one of a's at its place.
  bool atLeastAsSpecialized(Decl* a, Decl* b, Decl* primary, int depth, bool* byPlace = nullptr);

  // Of the partial specializations that match some arguments, in the order declared, the place of the one more specialized than
  // every other; where there is none (C++: ambiguous, [temp.spec.partial.match] 1), the first's, and in tied those that no other
  // is more specialized than, or all where these are not two.
  size_t mostSpecialized(const std::vector<Decl*>& matching, Decl* primary, int depth, std::vector<Decl*>& tied);

  // The parameters of partial specialisation c that no argument it writes deduces: each one only in a non-deduced context
  // (a value it decides, `F<BoolConstant<isInt<T>>>`; a qualified name, `F<typename T::Type>`) or in none. Such a
  // specialization never matches ([temp.spec.partial.match] 3 makes it ill-formed): the checker's error. Empty when every
  // parameter is deduced, or when the patterns do not convert (their own errors).
  std::vector<Decl*> undeducedParams(Decl* c, Decl* primary, int depth);

  bool argsDependent(const std::vector<const Ty*>& args);
  // Arguments of which one is no type or constant the checker could work out (an argument whose constant it could not
  // evaluate) and none is dependent: of a template with specializations, they name no class, never the primary's.
  bool argsUndecided(const std::vector<const Ty*>& args);

  // Among the entries a class template's name resolved to, the specialisation for `args`: a full
  // one whose arguments are exactly `args` (its own class, without arguments), or else the most
  // specialised partial one (`template<typename T> struct Describe<T*>`) whose patterns deduce
  // from them (its class with the deduced arguments of its own parameters). A pack among `args`
  // stands for its elements. Null when there is none or an argument is still dependent.
  // tied: when no matching partial specialization is more specialized than every other (C++:
  // ambiguous, [temp.spec.partial.match] 1), those no other is more specialized than; the first
  // declared of them is still the result, for the checker to report at the name (checkSpecializationTie); asked without
  // tied, it reports the tie itself, at the first of them.
  const Ty* matchSpecialization(const Lookup& l, const std::vector<const Ty*>& written, int depth, std::vector<Decl*>* tied = nullptr,
                                const Subst* enclosing = nullptr);
  // The partial specializations that tie, as an error names them: `S<T, int32> (a.kpp:3) and S<Box<T>, U> (a.kpp:4)`.
  std::string tiedSpecializationsText(const std::vector<Decl*>& tied, Decl* primary, int depth);

  // A name as written, found from context: what lookupWritten finds, a using-declaration of an
  // enumerator taken for that enumerator (usingEnumerator). elementPacks, elementIndex: the name is in
  // the pattern of a pack expansion typed for one element (TypeContext::elementPacks), its own template
  // arguments and qualifiers naming that element of the packs (`IsRef<Ts>::v`, `Ts::value`).
  Lookup lookupQualified(const QualifiedName& name, Scope* context, const LocalStack* locals, int depth, const Subst* subst = nullptr,
                         const std::vector<Decl*>* elementPacks = nullptr, uint32_t elementIndex = 0);

  // What a name finds whose qualifier is a type trait that the compiler computes, no declaration (typeTraitPart): its rest in
  // the class or the enumeration that the trait gives (`std::RemovePointer<T>::Row`, `std::Conditional<C, A, B>::make`).
  Lookup lookupThroughTrait(const QualifiedName& name, Scope* context, const LocalStack* locals, int depth, const Subst* subst,
                            const std::vector<Decl*>* elementPacks, uint32_t elementIndex);

  // A lookup in s, and in the global scope (`::helper`) or a namespace (`N::helper`) first in the private names the file
  // the lookup from context is made for declares there (design.md 15), which hide the others there.
  bool lookupInScopeOrPrivate(Scope* s, Scope* context, uint32_t symbol, Lookup& out, int depth, const LocalStack* locals = nullptr,
                              bool scopesOnly = false);

  // A class specialization whose template nothing in its namespace declares: an error (one in std is std::X). names: those that only
  // specializations have, with their scopes.
  void reportSpecializationsOfNothing(std::vector<std::pair<Scope*, uint32_t>> names);

  Lookup lookupWritten(const QualifiedName& name, Scope* context, const LocalStack* locals, int depth, const Subst* subst = nullptr,
                       const std::vector<Decl*>* elementPacks = nullptr, uint32_t elementIndex = 0);
  // Whether context is the code of the class whose scope cls is: its members', its nested classes', their lambdas'.
  static bool inCodeOf(Scope* context, const Scope* cls);
  // Whether part, the last of a name that l found in context's code, names the template d without its arguments: no type, but where
  // an initializer gives a class template's (TypePlace::Deduced). A class template's injected class name, found in its class or in a
  // class derived from one of its instances, is the instance there, as `This` is; in its own code the name written with its namespace is too
  // (`::Wrapper::Variant::First`, which the converter writes for a std::visit's alternatives, where C++ wants the arguments).
  static bool namesTemplateAlone(const Decl* d, const Lookup& l, const NamePart& part, Scope* context);

