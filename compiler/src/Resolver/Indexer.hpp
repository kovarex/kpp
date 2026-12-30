// GlobalScope::Impl, phase 1, indexing: part of the class's body, included in it in GlobalScopeImpl.hpp,
// its definitions in Indexer.cpp (resolver.cpp split, 2026-11-05, moved without a change).
  // ---------------- phase 1: indexing ----------------

  static uint32_t simpleName(const QualifiedName& name);

  // Symbol under which a (possibly operator) function is indexed, or UINT32_MAX.
  // The symbol a function is known by: its own name, the last part of `Class<T>::name`.
  uint32_t functionSymbol(const QualifiedName& name) const;

  // The out-of-line member function definitions indexing deferred (deferredFunctions), attached to
  // their classes (outOfLineMembers; out-of-line in a namespace: indexed there). finishIndex runs it,
  // and a compile server's build that adds such definitions (step 4). ownerless: those whose name's qualifier names no
  // class, enum or namespace, each with the scope it is written in (reportNoOwner).
  std::unordered_map<const FunctionDecl*, Scope*> outOfLineScope; // the class each out-of-line definition was attached to
  // By what the definitions with names before their own were placed (`i32 Short::size() const { ... }`, `struct Short::Inner { ... };`,
  // `i32 Short::made = 3;`), by the scope that each belongs to (null: none was found). The index places a definition once: an edit of a
  // name or an alias read here is built from scratch (GlobalScope::invalidateReaders). recentPlaceReads: those of the definitions that
  // the edit under way put in, which found its names already (GlobalScope::beginEdit).
  std::unordered_map<const Scope*, Dependencies> placeReads, recentPlaceReads;
  // Records what the lookups of one such definition's place read, until it is found (in): which declaration of that scope it is of is asked
  // by the declarations' types (GlobalScope::matchesStand).
  struct PlacedBy : RecordReads
  {
    explicit PlacedBy(Impl& impl) : RecordReads(&impl.recentPlaceReads[nullptr]), reads(impl.recentPlaceReads) {}
    static void in(std::optional<PlacedBy>& place, const Scope* scope)
    {
      if (recordingDependencies)
        place->target = &place->reads[scope];
      place.reset();
    }

    std::unordered_map<const Scope*, Dependencies>& reads;
  };
  // The scope in which a function of a namespace is defined outside it, where its name has template arguments, which are looked
  // up there and not in the namespace ([basic.lookup.unqual] 7): `template<> i32 space::leaf<front>(i32) {...}` is of the
  // file's front, not of space's (which it was, silently, until 2026-12-23).
  std::unordered_map<const FunctionDecl*, Scope*> nameWrittenIn;
  void attachOutOfLine(std::vector<FunctionDecl*>& attached, std::vector<std::pair<FunctionDecl*, Scope*>>& ownerless);
  // The out-of-line definition d of name, a member of nothing that context sees: an error, as in C++ ([dcl.meaning] 1).
  void reportNoOwner(const Decl* d, const QualifiedName& name, Scope* context);
  // Whether a name before a `::` in name, a definition's outside its class or namespace that is written in context, is of two of them, which
  // two using-directives or two bases have (Lookup::twoAt), so that the definition is of neither. l: what the qualifier's lookup found.
  bool qualifiedByTwo(const Lookup& l, const QualifiedName& name, Scope* context, const LocalStack& locals);
  // The error of such a name, the definition's or the friend function's d; false where there is none.
  bool reportTwoQualifiers(const Decl* d, const QualifiedName& name, Scope* context, const LocalStack& locals);
  // The definition d, written in context, of a member of the namespace, class or enumeration `of` by its qualified name: an
  // error where context's namespace is not around `of` ([namespace.memdef] 2, [class.mfct.non-inline] 1).
  void checkDefinedAround(Decl* d, const QualifiedName& name, const Scope* context, const Scope* of);
  // The namespace that s is, or is in: of a file's or an audience's private names in a namespace that namespace.
  static const Scope* namespaceAround(const Scope* s);
  // Whether name, declared in scope s, is the global namespace's by its `::`, `void ::f() {...}`, and s is in another one.
  bool namesTheGlobal(const QualifiedName& name, const Scope* s) const { return name.global && name.parts.size() == 1 && namespaceAround(s) != &root; }
  // Whether explicit specialization f of a member of the class cls specializes a member template of cls
  // (FunctionDecl::ofMemberTemplate), not cls's own member for the instance that its qualifier names.
  bool specializesMemberTemplate(const FunctionDecl* f, const Decl* cls) const;
  // The members of the partial specialization that gives the instance which explicit specialization d of a member (`template<>
  // int Box<int*>::size()`, a function or a static data member) names, where the names alone found the template's own members cls.
  Scope* partialSpecializationMembers(Decl* d, const QualifiedName& name, Scope* cls);
  // The template parameters of an out-of-line member definition that stand for its classes' (`template <typename B> usize
  // A<B>::f()`'s B; `template <class T> template <class U> void Outer<T>::Inner<U>::f()`'s T and U, but not a member
  // template's own): the class scope each stands for, whose members hide it in the definition ([temp.local] 7;
  // lookupUnqualified). noteOutOfLineParams records those of definition d of a member of class scope cls, outermost first.
  std::unordered_map<const Decl*, Scope*> outOfLineParamClass;
  // The headers of functions and static data members defined outside their class templates that name a parameter otherwise
  // than the template does (`template<typename U> i32 Box<U>::size() const` for `template<typename T> struct Box`), each by
  // its first parameter, which an instance's copy of the function shares: in the definition only the header's names are the
  // parameters' (lookupUnqualified). And whether a member class is so defined.
  std::unordered_set<const Decl*> renamedHeaders;
  bool anyHeaderParams = false;
  static bool sameNames(Span<Decl*> header, Span<Decl*> params);
  void noteOutOfLineParams(const Decl* d, Scope* cls);

  // The name a declaration a false `when` dropped declares in its scope (design.md 19), or none.
  uint32_t absentName(const Decl* d);

  void indexDecls(Span<Decl*> decls, Scope* scope);

  void indexDecl(Decl* d, Scope* scope);

  // `class Cache* getCache();` (ParsedFile::elaboratedNames): where the lookup where it is written finds no class of the
  // name, the class it declares, in the namespace around the declaration ([basic.scope.pdecl] 7): a declaration only, so
  // an opaque class unless the program defines it. finishIndex, once every name is indexed.
  void declareElaborated(ParsedFile& file, ParsedFile::ElaboratedName& e);

  // Classes and enums declared in a function body get their scopes as nested ones do, but their
  // names stay out of the enclosing scope: the function's locals carry them (declareLocal). The
  // scope's parent is the function's, its class for a member function (finishIndex moves an
  // out-of-line member's ones under its class).
  // The aliases and typedefs of a function body in scope at token `at` (`using nl = Limits<T1>;`
  // before `nl::min()`): those declared before it in the blocks around it, in declaration order,
  // so that an inner one comes later and hides an outer one of its name.
  // What a block-scope `using Graphics::Architecture;` brings in: the declaration it names, unless
  // that is a function (whose overloads the using-declaration would take together).
  Decl* localUsingTarget(UsingNameDecl* u, Scope* scope, const LocalStack* locals);

  // `using Enum::True;` in a class or namespace: the enumerator it names, which the name means as
  // that enumerator's value (a constant, never an object); null for any other using-declaration.
  Decl* usingEnumerator(Decl* d, int depth);

  // Those visible at token `at` in the body of the lambda whose closure is context (the code
  // generator types a lambda's body from its closure): a body's declarations belong to the function
  // around the lambda, whose statements do not reach into it.
  void collectLambdaBodyAliases(Decl* context, uint32_t at, LocalStack& out);

  // The lambda in root whose body token `at` is in, the outermost one; null for none. root is what a statement holds itself (a
  // condition, a case's value, a declaration with its type, its bounds and its bases), or a constructor's initializer: a lambda
  // may stand wherever it holds an expression. Not one in the body of a function that root declares, nor one whose declarations
  // belong to a function of its own (LambdaExpr::ownFunction): the parents of what is declared there lead to that function.
  static LambdaExpr* lambdaAround(Node* root, uint32_t at);
  // The one in f's constructor initializers.
  static LambdaExpr* initializerLambda(const FunctionDecl* f, uint32_t at);

  // Those visible at token `at` in the body of a lambda in f's constructor initializers (`Built() : value([] { struct Box
  // {...}; Box box; ... }()) {}`): the declarations before it there, which the body of f does not hold. Nothing for an `at`
  // anywhere else (false). variables: the lambda's own too, its parameters among them.
  bool collectInitializerLambdaAliases(FunctionDecl* f, uint32_t at, LocalStack& out, uint32_t element = 0, bool variables = false);

  // What the body of the lambda l sees of its own head: its template parameters, and its init-captures and parameters, all
  // of them where variables are asked for, else those that hide something (pushNamesOf).
  static void pushLambdaNames(LambdaExpr* l, LocalStack& out, bool variables);
  // Those of the names that no function has which stands for l's call operator (FunctionDecl::lambda): its template parameters
  // before the token `at`, and its init-captures.
  static void pushLambdaHead(const LambdaExpr* l, uint32_t at, LocalStack& out);

  // `using enum UndoActionDescription::Type;` in a block: the enumeration's enumerators, as locals
  // of the block (C++20's using-enum-declaration).
  void pushLocalUsingEnum(UsingNameDecl* u, Scope* scope, LocalStack& locals);

  // element: the mark of the `for constexpr` element's copy of a body the name is in (elementMarkAround), whose
  // declarations are the ones visible there, not the loop's own body's. A `using namespace Verse;` before it is one too, an
  // item that lookups try (LocalStack::usingDirective), as the walk has it: until 2026-12-02 code generation typed
  // `Vst::Ptr<i32, true>::made` after it without it, an instance's static member as one object shared by every instance,
  // silently (spec language/using_directive_in_a_body_names_a_class_template_qualifier).
  // variables: the variables declared before `at` too, by a block, a condition, a loop, a handler or a lambda
  // (pushEnclosingLocals). Without them, those that hide what a block around them declares: `enum { Count = 9 }; if (large) {
  // constexpr i32 Count = 7; ... }` has the constant there. (Until 2026-12-24 a head's were not among them: `if (constexpr i32
  // Count = 7) { struct Own { i32 get() const { return Count; } }; ... }` read the program's Count, silently.)
  void collectVisibleLocalAliases(Stmt* s, uint32_t at, LocalStack& out, int depth = 0, uint32_t element = 0, bool variables = false);
  // The locals that a walk of d on its own sees, d a declaration in a function's body (a member of a class or an enumeration
  // declared there, at any depth: a member function's body, a data member's default initializer, an enumerator's value), as
  // the walk of that body saw them: each function around d, outermost first, with its parameters and what its body declares
  // before d (its variables, aliases, classes, enumerations, using-declarations and -directives), then a frame of each class
  // declared there around d, and of d itself when it is one (LocalStack::ClassFrame: the class's members come before those
  // locals), but for its base clause, which its members are not in the scope of (inside false). Nothing for a declaration
  // outside every function's body. Until 2026-12-14 such a walk saw none of them (the evaluator's copy of a local class's
  // member function, of its data member's initializer or of a local enumerator's value, an instance's copy of a member function
  // of a function template's local class), and a name of the function's local enumeration, class or constant was the program's
  // of that name where there was one, silently.
  // An enumeration's scope, too, comes before them for the code of its member functions; a value of one of its enumerators sees
  // the enumerators before it (pushEnumeratorsBefore).
  void pushEnclosingLocals(const Decl* d, LocalStack& out, bool inside = true, const LambdaExpr* of = nullptr);
  // The enumerators of e before `until`, on out: in a function's body each hides a local of its name around e from its own
  // definition on ([basic.scope.pdecl] 3). Until 2026-12-23 the local was found first: with `constexpr i32 first = 70;` in the
  // block around, `enum { first = 1, second = first + 1 };` made second 71, silently (spec
  // language/enumerator_of_a_functions_enumeration_hides_a_local_around_it).
  static void pushEnumeratorsBefore(const EnumDecl* e, const Decl* until, LocalStack& out);
  // What the text of d, an alias or a member of a class or an enumeration, is looked up with beside the scope it stands in
  // (lexicalScopeOf): d's file and, in a class that a function's body declares, the template parameters around d and the
  // function's locals (pushEnclosingLocals). Until 2026-12-23 an alias had its file alone: `Own::stride` in an enumerator of a
  // function template's `struct Inner { typedef Dest Own; ... };` was no constant, Dest being the function's parameter.
  // of: the lambda whose closure d is, where it is one of several of that closure (an element's copy: LambdaExpr::elementCopies).
  LocalStack namesAround(Decl* d, const LambdaExpr* of = nullptr);
  // The function's locals around what names holds, d's own code's (contextOf): what a constant evaluates and no walk hands its
  // locals to. Nothing where they are there (namesAround).
  void putEnclosingLocals(const Decl* d, LocalStack& names);
  // The template parameters that an instance binds, on names, what stands around its code (namesAround): the code's own ones,
  // which hide what is around it. A parameter that names holds already stays in its place, where what a block, a class or a
  // lambda between it and the code declares hides it. Until 2026-12-28 each was put over all the names: in a constant the n of
  // `for constexpr (i64 n : {5, 6}) { struct Own { enum { n = 3 }; static constexpr i32 at() { return size(n); } }; ... }` was
  // the loop's variable in Own's function, silently (spec kpp/what_hides_the_variable_of_a_for_constexpr_hides_it_in_a_constant_too).
  static void pushInstanceParams(LocalStack& names, const Subst& instance);
  // What block-scope declaration d names for the statements after it, as the walk has it (Walker::declareLocal): an alias
  // or typedef, a local class or enumeration, the enumerators of a plain enumeration and of a `using enum`, the declaration a
  // using-declaration names (but a function's), a using-directive. Nothing for any other declaration: a variable is a local of
  // the walk or the evaluation itself. (Until 2026-12-24 a plain enumeration's were not: in a function template with `enum {
  // Count = 7 };`, a member function of a class beside it read the program's Count, silently, or was refused where there is none;
  // spec classes/local_class_names_the_enumerators_beside_it_in_a_template.)
  void pushVisibleLocalAlias(Decl* d, LocalStack& out);
  // The names of d, a variable or a parameter: all of them where variables are asked for, else those that hide what out has
  // under them of the blocks around it, for whoever asks for the types and constants of a body without its variables
  // (collectVisibleLocalAliases), which finds that otherwise.
  static void pushNamesOf(Decl* d, LocalStack& out, bool variables);
  // Whether one of those names hides one that around has.
  static bool hidesAName(Decl* d, const LocalStack& around);
  // The mark of the element's copy of a `for constexpr` body that d is in (Decl::elementMark of d or the declarations
  // around it, a member function of a class declared there too), 0 for none.
  static uint32_t elementMarkAround(const Decl* d);
  // The mark of what the body for the element at index declares (Decl::elementMark), in a loop of the mark around (0, or that
  // of the element whose body the loop is in): its position in the loop and in those around, the same in every run.
  static uint32_t elementMarkOf(uint32_t around, size_t index);
  // The one of f's bodies that a declaration of that mark is in, itself or in a loop inside; null where none is. The marks tell
  // it, not the bodies' text: each name of each body asks, and a loop over a hundred members has a hundred of them.
  static Stmt* elementBodyOf(const ForConstexprStmt* f, uint32_t element);

  // The classes and enumerations declared in root, a part of the function f's body (or all of it, one of its constructor
  // initializers or default arguments), at any depth: in a block, in a lambda wherever an expression, a type or a template
  // argument holds one, in a member function or a member's initializer of a class declared there. scope: f's own. f null: root is
  // a copy of an expression or a type, and scope the one that it is walked in. made: takes the scopes that they get.
  void indexLocalTypes(Node* root, Scope* scope, FunctionDecl* f, std::vector<Scope*>* made = nullptr);
  // f->elementBodies: a copy of a `for constexpr` body for each of its elements, if it declares what each element has its
  // own of; its local classes and enums given scopes of their own under scope, and the arguments around the loop (around)
  // with the variable bound to their element, as the classes of an instance's body have that instance's.
  void copyElementBodies(ForConstexprStmt* f, const std::vector<const Ty*>& elements, const Subst* around, Scope* scope, FunctionDecl* function);
  static bool declaresOfEachElement(Stmt* body);

  // The scope of a class or enum defined in a function body, its members indexed in it.
  Scope* indexLocalType(Decl* d, Scope* scope);
  // The same of copy, an expression or a type that copier copied, for a walk in scope: what the bodies of its lambdas declare is
  // the copy's own. instance: the arguments it is a copy for (a class template's member default, a variable template's
  // initializer, a requirement), null for none: the functions of its lambdas written outside any function (LambdaExpr::
  // ownFunction) are that instantiation's (ATTR_InstanceCopy), whose arguments their classes have (instanceSubstOf). Before the
  // walk: a class with no scope is a mere declaration to it, and its definition the program's class of the name. f: copy itself,
  // where it is one of a function, for one instantiation of it: what its signature and its body declare.
  void indexCopy(const InstanceCopier& copier, Node* copy, Scope* scope, const Subst* instance, FunctionDecl* f = nullptr);
  // The lambdas of a copy that what a declaration writes is typed on (walkInSignature), beside those written: signatureLambdas.
  void noteSignatureLambdas(Node* written, Node* copy);
  // Each lambda of such a copy with the closure of the lambda written. `using Less = decltype([](Item a, Item b) { ... });` that another
  // file's walk asks for before its own is walked, or a class template's instance: its closure is a type of the program, whose call operator
  // code generation emits from the copy, which a compile server's edit has to follow as it does an instance's (remapKeptFile).
  struct SignatureLambda
  {
    LambdaExpr* copy;
    const Decl* written;
  };
  std::mutex signatureLambdasMutex;
  std::vector<SignatureLambda> signatureLambdas;
  // Each lambda of a function in copy, an expression or a type copied without that function, gets a function that stands for its
  // call operator (LambdaExpr::instanceFunction), which what its code declares belongs to. in: that of the lambda whose parameters
  // copy is of.
  void ownLambdaFunctions(Node* copy, Decl* in = nullptr);
  // What the index does for l, a copy of the lambda copied, for one instance of a generic lambda's call operator or to be typed
  // again (GlobalScope::privateLambdaInstance), whose code declares a class, an enumeration or a constant that a lambda in it may
  // read: a function of its own stands for the call operator (LambdaExpr::instanceFunction), as an instance's copy does for a
  // function template's. What the copy declares belongs to it: its classes are the instance's, of its arguments (instanceSubstOf)
  // and with its mark in their names, and those that names in it find. A copy that declares none stays the declaration's that the
  // lambda is written in. Until 2026-12-24 such a class had no scope: `[](auto x) { struct Local { i32 v = 9; }; return Local().v; }`
  // read the program's Local, silently.
  // place: where l's code is in the patterns of pack expansions. mark: the copy's in its classes' names, where instance is not all that
  // tells it from the lambda's other copies (0: it is).
  void indexLambdaCopy(LambdaExpr* l, const LambdaExpr* copied, const InstanceCopier& copier, Scope* scope, const Subst& instance, const PatternPlace& place,
                       uint32_t mark = 0);
  // l, a lambda in the pattern of an expansion or a fold, about to be walked in scope for the element whose closure type has the
  // mark, element binding the packs to it: where it is generic or holds a generic lambda, or its code declares a class or an
  // enumeration, l gets its copy for that element, made the first time, and the answer is that copy; null for any other lambda.
  // place: l's there.
  LambdaExpr* takeElementCopy(LambdaExpr* l, int64_t mark, const Subst& element, Scope* scope, PatternPlace place);
  // f's local classes and enumerations: its body's, its constructor initializers' and its default arguments', whose lambdas'
  // functions are declared in f (indexLocalTypes).
  void indexFunctionLocalTypes(FunctionDecl* f, Scope* scope);

