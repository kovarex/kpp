// GlobalScope::Impl, templates: class arguments, substitutions, declared types, deduction: part of the class's body,
// included in it in GlobalScopeImpl.hpp, its definitions in Instantiation.cpp (resolver.cpp split, 2026-11-05, moved without
// a change; docs/design.md, "Compilation model").
  static Decl* enclosingClassDecl(Scope* s);

  // How many enumerators an enumeration has (recorded: a read of its list, enumeratorsRead).
  static size_t enumeratorCount(Decl* e, bool recorded = true);

  // Type of a class or enum declaration as written inside it: template parameters stay dependent.
  // The template parameters a class is instantiated with: its own, or, for a class nested in a
  // class template (`Holder<T>::Node`), the enclosing template's, or, for a class template nested
  // in one (`Heap<V, Tag>::IteratorBase<Value>`), the enclosing template's and then its own.
  static Span<Decl*> effectiveParams(Decl* cls);
  // The declaration of class template def whose own template parameter i has a default argument: def, or another
  // declaration of the template in its scope (`template<class T, class U = int> struct Def;` before its definition: the
  // defaults of a template's declarations add up, [temp.param] 12), whose default is written in terms of its own
  // parameters (their names may be others). Null for none.
  Decl* templateDefaultHolder(Decl* def, size_t i);

  // How many of a class's effectiveParams are an enclosing template's, ahead of its own: those of
  // `Heap<V, Tag>` for its member template IteratorBase<Value>; 0 for any class that is not a
  // template declared in a class template.
  static size_t enclosingParamCount(Decl* cls);
  // How many of the arguments of a class's instance are the enclosing template's: enclosingParamCount of the class whose
  // parameters effectiveParams gives (`Outer<Ts...>::Inner<Us...>::Leaf` has Inner's). An instance has an argument for
  // each of those, a pack's one (a Pack), then its own as a class template's instance has them (a pack's spliced), so
  // that Outer<i8, i16>::Inner<i32, i64> is Inner<[i8, i16], i32, i64> however it is named.
  static size_t enclosingArgCount(Decl* cls);
  // Whether an instance of d, a class or an enumeration, has one argument for each of its parameters, a pack of them a Pack,
  // where another's has the elements of its pack among the others: that of a template with a pack before its last parameter
  // (`template<u32... Is, typename... Ts> struct Base<Seq<Is...>, Ts...>`: spliced, no one could tell where one pack ends), and
  // a partial specialization's, as its match makes them. A member class's or enumeration's arguments are its class's, in the
  // form that the class has them. substFor reads both.
  static bool argumentPerParameter(Decl* d);
  // The class around t, a class or an enumeration declared in a class: the instance of it that t's arguments name.
  const Ty* enclosingInstance(const Ty* t, int depth);
  // The template arguments that the class type t is written with, a pack's elements among them: `Pick<Key>`'s Key, where the
  // class is an explicit or a partial specialization too; none of a class that is no template, `Table<Key>::Iter`.
  std::vector<const Ty*> ownArguments(const Ty* t, int depth);
  // t, or where it is an explicit or a partial specialization's instance the primary template's with the arguments that its
  // specialization stands for.
  const Ty* primaryInstance(const Ty* t, int depth);

  // The template parameters of the class that declares d, its member (effectiveParams): none of a namespace's declaration or a
  // lambda's call operator, whose code is the pattern's.
  static Span<Decl*> classParamsOf(const Decl* d);
  // The parameters of the class templates around the class or alias template d.
  static Span<Decl*> parametersAround(Decl* d);
  // ctx's arguments as a class around the code and its members have them: inside a pattern typed or run for one element of an
  // expansion, ctx.subst binds each pack that the expansion expands to that element (Subst::Pair::pack). The class
  // and its members are declared outside of the pattern, so they have them whole, as their own expansions expand them
  // ([temp.variadic] 5). own: the class's parameters (effectiveParams, its enclosing templates' among them), where ctx.subst may
  // also hold others' that are the element's (the code's that names a member); every pack without it. storage holds the
  // substitution made, where one is.
  static const Subst* withPacksWhole(const TypeContext& ctx, Subst& storage, const Span<Decl*>* own = nullptr);
  // ctx as an expansion written there has it, a pack among a function's parameters too: every pack whole.
  static TypeContext expansionContext(const TypeContext& ctx, Subst& storage);

  // The type of an enum declaration. One declared in a class template is a type of each instance
  // (`Flag<A>::Enum` is not `Flag<B>::Enum`), so it carries the enclosing template's arguments as
  // `subst` binds them (its parameters where it binds none: the enum as the template writes it).
  const Ty* enumTypeIn(Decl* e, const Subst* subst);

  // The type that d, an enumerator named through the arguments `named`, has where ctx's code is a value of its own enumeration
  // ([dcl.enum] 5): the fixed underlying type, else the type of the value written for d or for the enumerator before it, a wider
  // one where that cannot hold d. So `Both = First | 2` is the built-in `|` of two numbers, whatever operators the program
  // declares for the enumeration. Null elsewhere: there d has the enumeration's type (declaredTypeOf).
  const Ty* typeAmongItsOwn(Decl* d, const TypeContext& ctx, const Subst* named, int depth);

  // A typed union's tag type (`Property::Tag`) for the union type `of`: with that instance's
  // arguments when the union is declared in a class template.
  const Ty* tagTypeOf(ClassDecl* u, const Ty* of);

  const Ty* selfType(Decl* d);
  // `this` in a member function called on an object of type objectType: a pointer to it, in an
  // enumeration's method the value (a reference to it).
  const Ty* thisTypeOf(const Ty* objectType);
  // `this` in member function f of the class or enumeration whose `this` is object, from the end of its parameters on (its trailing
  // return type, its noexcept condition, its requires clause, its body, [expr.prim.this] 3): const and volatile as f is; null in a
  // static function and in a friend.
  const Ty* thisOf(const FunctionDecl* f, const Ty* object);

  // Maps the template parameters of `cls` to the arguments of an instantiation type. The code that asks reads a declaration of
  // the instance, so its declarations are checked from then on (TypeTable::lookInto); argumentsOf answers the same for code that
  // reads only what the type itself is written with.
  Subst substFor(const Ty* classTy);
  Subst argumentsOf(const Ty* classTy); // the same, and classTy is not looked into

  // What an explicit instantiation instantiates (GlobalScope::explicitInstantiationsOf), its names looked up in ctx, its
  // static data member as its walk resolved it; cls null where it names no instance of a class template.
  ExplicitInstantiation instantiatedBy(ExplicitInstantiationDecl* d, const TypeContext& ctx);

  // The member type named symbol of class type t, with t's arguments (or those of the base it is
  // declared in); null when t has none. A base that is a template parameter (`template<class T>
  // struct Const : T` over a Map) is searched as the class it is for t: its scope has no such base.
  // The name alone of a member template is no type (types.refused()), the template itself with orTemplate.
  // One that two bases have is none either (ofTwoBases).
  const Ty* memberTypeOf(const Ty* t, uint32_t symbol, int depth, bool orTemplate = false);
  // The type that l, the lookup of the member symbol of class type t, found (memberTypeOf's second half): null or not known where it
  // is no type.
  const Ty* typeFoundIn(const Ty* t, uint32_t symbol, const Lookup& l, int depth, bool orTemplate = false);
  // Whether l, the lookup of a member of class type t by the name part, found two: two bases have one each (Lookup::ambiguousIn), or
  // both are instances of the class template that declares it (twiceIn). [class.member.lookup] 6: the name is ambiguous. Names of one
  // type, in all the bases that have the name, are one (3). bare: written without a qualifier in t's code (basesOfBareNames).
  bool ofTwoBases(const Ty* t, const NamePart& part, const Lookup& l, int depth, bool bare = false);
  // Whether l, the lookup of the name part, found two entities: two bases' members (ofTwoBases) of the class of, or, where the name has
  // no qualifier (of null), of a class around the code of ctx; or what two namespaces that using-directives name declare.
  bool namesTwo(const Lookup& l, const NamePart& part, const Ty* of, const TypeContext& ctx, int depth);

  // Whether l, a lookup of a name without arguments, found the injected class name of a class template or of a specialization
  // of one ([class.pre] 2), which names an instance: the one the class it was looked up in is or derives from.
  static bool foundInjectedClass(const Lookup& l);
  // That instance where the name was looked up in class type of (`MapParams<i32, f64>::Common` with `struct MapParams :
  // Common<K, Policy<D>>`: Common<i32, Policy<f64>>), a dependent one under of's parameters. Null for another name, and where
  // of's bases reach no such class or two.
  const Ty* injectedClassIn(const Ty* of, const Lookup& l, int depth);

  // The type part names looked up in class type t: t itself by its own name, a member type of t or of a base, a base by its
  // name (`p->~Vector<int>()` where only the class of the object knows a Vector); only types are found. Its template
  // arguments are the naming code's (writtenIn). Null when t has none.
  const Ty* typeNamedInClass(const Ty* t, const NamePart& part, const TypeContext& writtenIn, int depth);
  // The type a name in a destructor call names where the call is, null when nothing there declares one.
  const Ty* typeNamedAtDestructor(NamedType* name, const TypeContext& ctx, int depth);
  // The type the qualifier of a member access's name names, `A::B` of `object.A::B::member` and of `object.A::B::~B()`:
  // looked up in the class of the object, then where the access is ([basic.lookup.qual.general] 6). Null when neither has it.
  const Ty* memberQualifier(NamedType* qualifier, const Ty* object, const TypeContext& ctx, int depth);

  // The instantiation of the base class whose scope is `in` that class type t (scope cls)
  // derives from (`Prototype<ItemID>` for ItemPrototype and Prototype's scope), t itself when in
  // is cls; null when in is no base of it. unqualified: through the bases an unqualified name's
  // lookup in cls searches, none that depends on cls's template parameters.
  const Ty* instantiationOfBase(const Ty* t, Scope* cls, Scope* in, int depth, bool unqualified = false);
  // The bases of class type t (scope cls) that a name written bare in its code is looked for in: those that do not depend on the
  // parameters of its template ([temp.dep] 3; ensureBases' baseScopeDependent), whatever a dependent one is in t.
  std::vector<const Ty*> basesOfBareNames(const Ty* t, Scope* cls, int depth, const BaseQuestion& question);

  // l, the lookup of symbol in the scope of class type t (t's arguments known), made right for
  // t's bases as its arguments pick them: a member found in a base class template's primary
  // scope (the static lookup's bases) is the member of the specialisation t's base is, when it is
  // one (`template<int N> struct G : E<N>` with `template<> struct E<0>`: G<0>'s `type` is
  // E<0>'s); a member the static lookup did not find is looked for in t's base instances
  // (`template<int N> struct M : M<N - 1>`, whose own scope has no base, and M<0> a
  // specialisation: M<1>'s `type` is M<0>'s); one that it found in a base may be another base's too, which
  // it does not know (`template<typename T> struct P : A, T`). Unchanged otherwise. scopesOnly: lookupInScope's.
  void lookupThroughBaseInstances(const Ty* t, uint32_t symbol, Lookup& l, int depth, bool scopesOnly = false);
  // Takes the ambiguity from l where a base names by a using-declaration, which the lookup without t's arguments did not follow, the very
  // member that the other base has (ofTwoBases): `using X::LIMIT;` in the one and `using Z::LIMIT;` in the other, with Z for X.
  void settleTwoBases(const Ty* t, uint32_t symbol, Lookup& l, int depth, bool scopesOnly);
  // The member symbol of class type t, its own or a base's, as t's bases are (lookupThroughBaseInstances): nothing found where t
  // is no class or has none.
  Lookup instanceMember(const Ty* t, uint32_t symbol, int depth, bool scopesOnly = false);
  // Whether a class template on the way from class scope cls to its base `in`, neither of them itself, has a specialisation:
  // for some arguments that is the base instead, with members that hide in's, or without in for a base.
  bool replaceableBefore(Scope* cls, Scope* in, int depth);
  // Whether a specialisation can stand in class d's place: it has one, or is nested in a class template that has.
  static bool replaceableBySpecialisation(const Decl* d);
  // Whether t, an instance of class scope cls, reaches its base `in` through the very classes that the static lookup went
  // through: a member found there is t's. A specialisation that stands in the place of one of them may hide it, and derive
  // from `in` all the same: `template<typename T> struct Traits<const T> : Traits<T>` with `template<typename N> struct
  // Traits<Turned<N>> : Traits<N>`, where Traits<const Turned<Block>> reaches the primary as Traits<Block>. Until 2026-12-23
  // that was asked alone, so every member of Traits<const Turned<Block>> was Traits<Block>'s, silently (Eigen's blas_traits
  // of a const transposed block; spec templates/member_hidden_by_a_partial_specialization_between_two_instances).
  bool reachedAsFound(const Ty* t, Scope* cls, Scope* in, int depth);
  // The lookup of symbol in t's base instances (lookupThroughBaseInstances applied to each): the
  // first that has it, ambiguousWith set when another has another member of the name; false when
  // none does.
  bool lookupInBaseInstances(const Ty* t, Scope* cls, uint32_t symbol, Lookup& out, int depth, bool scopesOnly = false);

  // Every instance of the class template primary, or of one of its specializations, that class type t (scope cls) is
  // or derives from, directly or not, each once: Holder<2, int>, Holder<1, double> and Holder<0, String> of a tuple
  // built from such bases, the first an instance of `template<typename T> struct Holder<2, T>` maybe.
  void instantiationsOfBase(const Ty* t, Scope* cls, Decl* primary, int depth, std::vector<const Ty*>& out);

  // The class whose own non-static data members `auto [a, b] = e` binds for class type t: t, or
  // the one base (direct or not) that declares them when t declares none, as C++ has it (Vector2D's
  // x and y in its base Vector2<double, Vector2D>); null when no class or several do.
  const Ty* bindingMembersClass(const Ty* t, int depth = 0);
  // Whether what t's members and bases are may depend on arguments: it has some of its own, or the body of a function's
  // instance declares it, whose arguments it then has (substFor).
  bool madeWithArguments(const Ty* t);

  // Whether member m of that class is one that a name binds. (An unnamed bit field is no member: `unsigned : 0;` before `double y;`
  // gave y's binding the type unsigned, and codegen read y's double through it.)
  static bool bindsMember(const Decl* m)
  {
    return m && m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)) && !static_cast<const VariableDecl*>(m)->name.empty();
  }

  // The data members of class type t that names bind, its bases' too. several: more than one class declares some, anonymous: an
  // anonymous struct or union is among them, which C++ binds in no way. None where t or a base of it has no definition.
  struct BoundMembers
  {
    size_t count = 0;
    bool several = false;
    bool anonymous = false;
  };
  std::optional<BoundMembers> boundMembers(const Ty* t, int depth = 0);

  // The type of the name symbol of `auto [a, b] = e;` (v), whose hidden object is of type object (a reference to it, or one of its
  // own): the data member's, or the array element's, that it stands for, const where the object is. Null when symbol is no
  // binding of v, unknown when the object has no such member. (A tuple-like binding names a variable of its own: tupleBindings.)
  const Ty* bindingType(const VariableDecl* v, uint32_t symbol, const Ty* object, const Subst* subst);

  // The type of the variable, parameter or enumerator d that a sizeof operand's name (sizeofOperandDecl) names in ctx's code
  // under subst: its declared one (of an `auto` one what a walk deduced, that of ctx's locals or the one of d's own nodes), of an
  // enumerator in its own enumeration's values the one it has there, or, of a structured binding, whose declaration is that of
  // the whole object, the binding's.
  const Ty* sizeofOperandType(Decl* d, const NamedType* named, const Subst* subst, const TypeContext& ctx, int depth);

  // A direct base of a class type: its type, and which of the bases that the class's base clause writes gives it (Scope::baseTypes,
  // ClassDecl::bases), a pack's one for each element (`struct Overload : Ts...` with Ts = (F, G) has the bases F and G).
  struct ClassBase
  {
    const Ty* type;
    uint32_t written;
  };
  struct ClassBases
  {
    std::vector<ClassBase> list; // in order
    bool known = true;           // false: nested too deep to say
    bool kept = true;            // false: another asker may be given others (writtenBases)
    bool leftOut = false;        // none, as they are asked for in the class's own base clause (BaseQuestion)
  };
  // The direct bases of class type t, whose class's scope is cls, under t's arguments. Every reader of them asks here, or for their
  // types alone, directBaseInstances: a base that would make a class its own (closesBaseCycle) is none of them, of those without
  // an end (BASES_Endless) only the first one is, and a class with too many (BASES_Many) has none, so whatever follows bases
  // reaches an end. (Until 2026-12-28 a dozen readers worked them out by themselves, and `struct Own : Wrap<Own>` with
  // `template<typename T> struct Wrap : T` had them go round until the machine had no memory left.)
  ClassBases classBases(const Ty* t, Scope* cls, int depth, const BaseQuestion& question = wholeBases);
  std::vector<const Ty*> directBaseInstances(const Ty* t, Scope* cls, int depth, const BaseQuestion& question = wholeBases);
  const Ty* classOfBase(const ClassBase& b); // null for a closure's type and for one that is not known
  // Those that the base clause gives, one that makes the class its own included (baseInstances of each written base): computed once
  // per (t, cls) as a cached answer is (CachedEvaluation: as if asked from the top, what it read replayed to each asker), for a
  // static_assert and for the code generator as for anybody else (OrdinaryLayout). What a base clause may ask about its own class:
  // BaseQuestion.
  // Not kept: one that tripped or was cut from outside, as one of its lookups may be (lookupCutAt); and before the
  // index is complete, or in a function, that of a type which depends on a template's parameters or has a part that is not known. A
  // base that is not known is kept as such: in a chain of instances, each of which names two members of the one before in its base
  // clause, each would compute the one before twice as often (`struct Level : Mix<typename Level<N - 1>::First, typename Level<N -
  // 1>::Second>` whose Level<0> has no First). Deduction against a class template's pattern walks the argument's bases for every
  // candidate (instantiationsOfBase): converting each base anew was four fifths of the front end's samples converting Unreal's Core
  // (2026-11-30). A template's own walk asks for the bases of its classes at each member that it names: until 2026-12-29 they were
  // converted anew each time, those of one class 1,188 times in a program of Eigen's.
  ClassBases writtenBases(const Ty* t, Scope* cls, int depth, const BaseQuestion& question = wholeBases);
  // A question about a class that was answered with no without its bases.
  struct NotedQuestion
  {
    bool operator==(const NotedQuestion&) const = default;

    BaseQuestion question;
    // (of a call, Friend's and Function's: the functions that it finds without them, or the classes whose friends they are; and the types
    // of its arguments)
    std::vector<const void*> found;
    std::vector<const Ty*> argTypes;
  };
  // The class types whose base clauses this thread is reading, each with its computation's level (TypeInProgress).
  struct BasesInProgress
  {
    const Ty* type;
    Scope* cls;
    int level;
    BaseQuestion::Of asked;                        // what the clause is read for
    uint32_t unit;                                 // RecordInto::depth: what is asked deeper is part of what is kept, a function's instance
    bool leftOut = false;                          // whoever asked goes on without the bases (goOnWithout)
    std::vector<NotedQuestion> questions{};        // about the class, asked in the clause
    const std::vector<ClassBase>* given = nullptr; // the bases, while these are asked again
  };
  static thread_local std::vector<BasesInProgress> basesInProgress;
  bool readingBasesOf(const Ty* t); // whether this thread is, t's own not being known yet
  // Whether the scopes link class type t, whose scope is cls, to its base `in` by way of a class whose clause this thread is reading: that
  // has no bases there, whatever the scopes link it to, so the bases as types tell.
  bool linkedInClause(const Ty* t, Scope* cls, Scope* in);
  // The clause whose reading is basesInProgress[i] is asked for in there: a question about its class is answered with no and noted, where
  // no further clause is on the way (Associated and Nothing: also where some are). Else either whoever asked for one of those goes on
  // without it, or each of the clauses depends on its own class.
  void askedInItself(size_t i, const BaseQuestion& question, ClassBases& out);
  // What began at that level is asked for again: the clauses begun since, if there are any, are on the way round. Whoever asked for the
  // bases of one of them is given none, its question being noted, if it is one that can be answered so; else each depends on its own class.
  // Of several clauses that is argument-dependent lookup's or Nothing's, as the answer of the others would tell by who asked first.
  void goRound(int level);
  bool goOnWithout(size_t first, bool alone);
  static bool canGoWithout(const BasesInProgress& b, bool inItself); // (inItself: the clause that leads to b's is its own class's)
  static size_t begunSince(const std::vector<BasesInProgress>& reading, int level);
  // Whether a clause of t decides anything: not that of a template's own class, or of one with a part that is not known.
  bool decidesBases(const Ty* t);
  // The question of t, answered with no, is asked again with t's bases: at the end of the clause that this thread reads, or, where the
  // answer is part of what is kept beyond it (a function's instance, or one that needs the clause itself), once every walk is done.
  void noteQuestion(const Ty* t, const BaseQuestion& question, std::vector<const void*> found = {}, std::vector<const Ty*> argTypes = {});
  bool answersInClause(size_t i); // the first, for the one whose clause's reading is basesInProgress[i]
  bool answersHold(const std::vector<ClassBase>& bases); // those of basesInProgress.back(), whose bases these are
  bool allDecided(const std::vector<ClassBase>& bases);  // (one that is not known rests on such an answer: `Num<Own::value>`)
  bool basesHave(const std::vector<ClassBase>& bases, const NotedQuestion& noted);
  void leaveQuestion(const Ty* t, const NotedQuestion& noted);
  void askQuestionsLeft();
  std::atomic<bool> anyQuestionLeft{false}; // (it stays: a compile server builds the next edit from scratch)
  std::mutex questionsLeftMutex;
  std::unordered_map<const Ty*, std::vector<NotedQuestion>> questionsLeft;
  // The class types whose own base clauses depend on them (`struct Own : Num<(HasValue<Own> ? 2 : 1)>` of a Num that has a value): an
  // error, said here, and a base that is not known for whoever asks (classBases).
  void clauseAsksItself(const Ty* t, const Scope* cls);
  // Whether the scopes link cls, a class outside templates, to a class that is none of its bases: `struct Own : Pick<HasTag<Own>,
  // Small, Tagged>::Type` was linked to Tagged, as Own had no bases while they were looked for (ensureBases), and a lookup in Own,
  // which goes by the scopes and asks for no base clause, finds the Tag that picks Small.
  bool linkedToOthers(const Scope* cls, const std::vector<ClassBase>& bases);
  bool asksItselfInClause(const Ty* t);
  std::atomic<bool> anyAsksItself{false};
  // Whether t's bases, and theirs, come to an end. Kept in the type until an edit (basesEndKept: the types that have it), where all
  // of theirs are (ClassBases::kept).
  enum BasesEnd : uint8_t
  {
    BASES_NotKnown = 0, // the index is not complete
    BASES_End = 1,
    BASES_Cycle = 2,   // a class on the way is its own base
    BASES_Endless = 3, // each instance has another for its base, more than maxInstanceBases of them (nestedInstance's error)
    BASES_Many = 4     // more than maxBasesOfOne in all, theirs included (checkOwnBase's error)
  };
  static constexpr size_t maxBasesOfOne = 16384;
  BasesEnd basesEnd(const Ty* t);
  static BasesEnd basesEndKnown(const Ty* t); // as kept
  std::mutex basesEndMutex;
  std::vector<const Ty*> basesEndKept;
  // Whether base, a direct base of t as its base clause has it, closes a cycle: t is a base of base in turn, directly or not. Of the
  // classes of a cycle that is said of one alone, the one that comes first (cycleStartsBefore), so that the others keep their
  // bases, and it is said whoever asks and on whichever thread.
  bool closesBaseCycle(const Ty* t, const Ty* base);
  // The order of a cycle's classes: a class of the program before an instance of a template, then as they are declared, then two
  // instances of one template by their names. The error is at the first one (checkOwnBase).
  bool cycleStartsBefore(const Ty* a, const Ty* b);
  // The classes from `from` down the bases to one that has `to` for a base, `from` the first of them, the shortest way there is
  // through classes that do not come before `from`; empty where there is none. whole: through each class whose bases end too, for
  // what that reads, which an edit may change (checkOwnBase).
  std::vector<const Ty*> wayThroughBases(const Ty* from, const Ty* to, bool whole);
  // The classes a base written as b names under ctx: itself, or each element of the pack a base like `Ts...` expands to.
  std::vector<const Ty*> baseInstances(Type* b, const TypeContext& ctx, int depth);
  struct DirectBases
  {
    std::vector<ClassBase> bases;
    std::vector<CollectedUse> uses;
    Nesting needed;
    const Scope* cls;
  };
  struct DirectBasesShard
  {
    std::shared_mutex mutex;
    std::map<std::pair<const Ty*, const Scope*>, DirectBases> answers; // (the type has the first one for itself: Ty::Derived::bases)
  };
  DirectBasesShard directBasesShards[64];

  // A constant argument has its parameter's type, read with the arguments before it (`template<
  // class T, T V>`: V's type is the first argument), so that `Constant<bool, true>` and
  // `Constant<bool, isSigned<T>>` with a signed T are one class whichever way the constant was
  // computed (a literal is typed by the parameter's type unbound, a trait as bool). The arguments
  // from a pack's position on are its elements (`IntSeq<u8, 1, 2>` of `template<class T, T... I>`).
  void normalizeValueArgs(Span<Decl*> params, std::vector<const Ty*>& args, int depth);
  // The same of a function template's or variable template's arguments bound in s, a pack's
  // elements each: `f<u8, 1>()` of `template<class T, T V>` has V a u8.
  void normalizeValueSubst(Span<Decl*> params, Subst& s, int depth);
  // Value a converted to type of, where of is known: a float's value by its bits in of's width, an
  // integer's as of's (a bool's 0 or 1); a function's address, or an argument of no value, as it is.
  const Ty* valueArgumentAs(const Ty* a, const Ty* of);
  // The type of the constant parameter params[at], as it is written there (the parameters of a class template around a member
  // template come first), read with args, the arguments before it, bound and by their names (normalizeValueArgs'); of a
  // function template's or variable template's with the arguments s binds (normalizeValueSubst's). Either may be unknown or
  // still name a parameter.
  const Ty* valueParamType(Span<Decl*> params, size_t at, Span<const Ty* const> args, int depth);
  const Ty* valueParamTypeIn(Span<Decl*> params, size_t at, const Subst& s, int depth);
  // The type of the constant parameter p, the parameters that it may name in names and their arguments in s: of a template that
  // a class of a function has, or of a lambda, as the function has it, with its own names and the instance's arguments.
  const Ty* typeOfConstantParam(TemplateParamDecl* p, LocalStack& names, const Subst* s, int depth);
  // A value argument is a converted constant expression of its parameter's type ([temp.arg.nontype] 2), which allows no
  // narrowing conversion ([expr.const] 10): what converting value a to of narrows ("300 to uint8": an integer of has no
  // value for, a bool's other than 0 and 1, a floating value for an integral type), or nothing.
  std::string valueNarrowing(const Ty* a, const Ty* of);
  // Whether t is an enumeration whose enumerators are numbers without a cast (`enum { WIDTH = 300 }`, `enum Kind : u8 { ... }`).
  static bool isUnscopedEnum(const Ty* t);
  // The first value s binds for params that its parameter's type cannot hold, as valueNarrowing says it, its parameter's
  // index in at; or nothing.
  std::string valueSubstNarrowing(Span<Decl*> params, const Subst& s, int depth, size_t& at);

  // Whether class type t (scope cls) is, or derives from, the class instance `base` exactly,
  // through any of its bases as their arguments make them. leftOut: set where a class on the way has none yet (ClassBases).
  bool derivesFromInstance(const Ty* t, Scope* cls, const Ty* base, int depth, bool* leftOut = nullptr);

  // The substitution a member found in scope foundIn sees through class type t: that of the
  // base instantiation the member is declared in (`ItemPrototype::IDType` with `using IDType =
  // IDTypeParameter;` in the base Prototype<ItemID>), else t's own.
  Subst memberSubst(const Ty* t, Scope* foundIn, int depth);
  // memberSubst of member, a data member or an enumerator that its name in class t is: of two base instantiations that declare
  // it, that of the one which a using-declaration names (memberInstance).
  Subst memberSubst(const Ty* t, Decl* member, Scope* foundIn, int depth);

  // A name written unqualified inside a class, or a class nested in it, and found in the scope of
  // one of the class's base classes (`const_iterator(*this)` in a member of ParticleSurface :
  // InfiniteRectangle<ParticleChunk*>, the iterator a nested class of the base template): that
  // base's substitution, so the name has its arguments; empty when the name was found elsewhere or
  // the base is no template. named: the name, where it is a type's, which the base may have no part in (sameWithoutBase).
  Subst baseSubstForUnqualified(const Lookup& l, const TypeContext& ctx, int depth, const NamePart* named = nullptr);
  // Whether the class that part names, found in a base as that one's own name, is the same without the base: a class that is no
  // instance, or a class template of the program, a namespace's or a function's, written with arguments. While a base clause is read
  // (basesInProgress): where the name finds it around the class that has the base, too.
  bool sameWithoutBase(const Lookup& l, const NamePart& part, const TypeContext& ctx, int depth);

  // The instance of class scope `in` that a class around `scope` derives from: the innermost class
  // around it whose bases reach `in`, as an unqualified name's lookup goes out through the classes
  // around the code (`Internal::find(b)` in a class nested in Binned : Common<Binned, 3> is
  // Common<Binned, 3>'s), through no base that depends on its template's parameters (but in the code of
  // an explicit specialization's member, whose class is the instance: specializedMemberAround), and the one a
  // class's using-declaration of the name (symbol) names. Null when `in` is a class around ctx's scope
  // itself or none derives from it; own: the substitution of the code's instance, which the classes'
  // own types take.
  const Ty* baseInstanceAround(Scope* in, const TypeContext& ctx, const Subst* own, uint32_t symbol, int depth);
  // cls's using-declaration of symbol (`using typename TBase<T>::Nested;`), if it has one.
  UsingNameDecl* usingDeclarationOf(Scope* cls, uint32_t symbol);
  // The class u's qualifier names (`TBase<T>`) in cls's instance self (`TBase<f64>` in TDerived<f64>).
  const Ty* usingQualifierOf(UsingNameDecl* u, const Ty* self, Scope* cls, int depth);
  // Of name, whose lookup l found a member that a class has by a using-declaration (`Derived<T>::Value` with `using
  // Base<T>::Value;`): that member in the class the using-declaration's qualifier names, under the arguments of the instance
  // that name's qualifier names, or that the code is in for a bare one, a specialization's where they pick one. named: that
  // class's type, null where the arguments here name none; the lookup is empty where it declares no such member.
  Lookup usingDeclaredMember(const QualifiedName& name, const Lookup& l, const TypeContext& ctx, int depth, const Ty*& named);
  // The declaration that the using-declaration found for name names, through those that name it in turn (`using Base::index;` of a
  // Base with `using Root<T>::index;`), under the arguments of the classes that they name; the last one that something here says.
  Decl* namedThroughUsing(const QualifiedName& name, const Lookup& l, const TypeContext& ctx);
  // The class whose member a name written alone in ctx's code is, found in the scope in: in's class, or its instance among the bases of
  // the innermost class around the code that derives from it, under ctx's arguments with their packs whole. Null where none does.
  const Ty* memberClassAround(Scope* in, const TypeContext& ctx, int depth);
  // l, name's lookup, with the using-declarations it found replaced by what they name: a class's or a namespace's functions
  // (kept in functions), a class's one variable. As it is where it found none, or where they name something else.
  Lookup namedThroughUsings(const QualifiedName& name, const Lookup& l, const TypeContext& ctx, int depth, std::vector<Entry>& functions);
  // The class that name's qualifier is under the arguments here (`Both` of `Both::of`). Null for a bare name, and where they tell none.
  const Ty* classNamedThrough(const QualifiedName& name, const TypeContext& ctx, int depth);
  // The instances of its class template that f is named in by name, through the class that its qualifier is (Lookup's namedInstances):
  // two where using-declarations there name it in both, `&Both::of`.
  std::vector<const Ty*> namedInstances(const FunctionDecl* f, const QualifiedName& name, const TypeContext& ctx, int depth);

  // For `Vector<int>::iterator`: the substitution of the instantiation the qualifier names
  // (its innermost part with template arguments), or of the base the member was found in
  // (foundIn); empty when there is none. qualifierOut: the qualifier's type, when it was converted.
  Subst qualifierSubst(const QualifiedName& name, const TypeContext& ctx, int depth, Scope* foundIn = nullptr, const Ty** qualifierOut = nullptr);

  // A constant template parameter's type under the arguments of the parameters before it (EarlierArguments' get), which
  // it may name (`template<typename R, R (Obj::*m)()>` given `<double, &Obj::weight>`), as C++ substitutes them into it;
  // names: those parameters by name, when not earlier's own. Null for a parameter that is no constant's.
  const Ty* constantParamType(Decl* param, const Subst* earlier, const LocalStack* names, int depth);
  // The same as its template writes it, whose own parameters stand for themselves (the `T` of `template<typename T, T I>`), those of
  // the templates around it for what out has for them; without const, a pack's the type of one element (a Pack where a pack around
  // gives each element its own). Null for what is no constant's parameter.
  const Ty* ownConstantType(Decl* param, const Subst& out, int depth);

  // Whether a pointer or member pointer constant of type from is an argument for a parameter of type to: of that type, or by
  // a qualification conversion or the loss of noexcept, the only conversions a converted constant expression has between
  // pointers ([expr.const]): none to a base's pointer, to void* or to a derived class's member pointer.
  bool pointerArgumentFits(const Ty* from, const Ty* to);
  // A written template argument: a type, or a constant expression for a non-type parameter
  // (a Value type of the parameter's declared type), or unknown.
  // A name of functions, l what it finds, given as a constant template argument, for a parameter `float (*func)(float, float)`: the
  // function value (TypeTable::functionValue) of the function that the parameter's type chooses (constFunctionOf), a template's
  // instance with its arguments; for an auto parameter the one that the name alone gives. Unknown when none fits or the parameter
  // takes no function. address: the name is written with an `&`, as a function that is called on an object has to be. earlier: the
  // arguments of the template's parameters before it, which the parameter's type may name (`u16 (*GetCallback)(const Tspec*)`);
  // names: those parameters by name, when not earlier's own.
  const Ty* functionArgument(const Lookup& l, const QualifiedName& written, bool address, Decl* param, const TypeContext& ctx, int depth, const Subst* earlier,
                             const LocalStack* names);
  // The argument that an address or a pointer to a member that a constant holds is, of type `of`: a whole variable's, a member's or a
  // function's; unknown for any other, which no argument holds.
  const Ty* addressArgument(const ConstTarget& t, const Ty* of);
  const Ty* staticMemberInstance(const Lookup& l, const QualifiedName& written, const TypeContext& ctx, int depth);

  // Whether each element of the pattern, expanded, is made an argument as one written alone for param is, which says what an
  // address, a function's name or `One<Ts>::value` means.
  static bool expandsArguments(const Type* pattern, const TemplateParamDecl* param);
  const Ty* templateArgument(Node* arg, Decl* param, const TypeContext& ctx, int depth, const Subst* earlier = nullptr);
  const Ty* templateArgumentNow(Node* arg, Decl* param, const TypeContext& ctx, int depth, const Subst* earlier);
  // What the template arguments that a name writes are, told once while one question about the name is answered. Its walk asks for an
  // argument again for the name's lookup, for the class that it gives and for each check of its arguments, and of a qualified name the
  // lookup, the qualifier's class and the member's arguments each ask for those of the qualifier: a name nested d deep, as
  // `typename A<typename B<typename C<T>::Type>::Type>::Type` is, had its innermost argument made 3^d times.
  // One is made where such a question begins (convertType, templateArgument, Walker::resolveTypeName and resolveName, the checks of what a
  // class template's declarations write) and answers until it ends, for the code and the arguments that it is made for alone (fits): in a
  // declaration that the name leads to another question begins.
  struct ArgumentsTold
  {
    struct Entry
    {
      const Node* argument;
      const Decl* param; // the parameter that it is asked for
      uint64_t earlier; // the arguments before it, where the parameter's own type may name their parameters (declaredHash)
      const void* tokens; // and what else of the context an answer goes by
      const Decl* function;
      const Ty* thisType;
      const Decl* variableTemplate;
      uint8_t flags;
      bool layout; // it needed a class's layout (layoutNeeded), as each asker that it answers does
      bool unexplained; // constWhy was empty before and is so after it
      int depth; // of the asker: a bound may have cut an answer short that is not known (INT_MIN: it is known)
      const Ty* type;
      const ParsedFile* unevaluated; // and constUnevaluated's place, where it set one
      uint32_t unevaluatedToken; // (UINT32_MAX: it set none)

      // Whether it answers an asker at that depth: one that is not known only where computing it again would find no more, and give no
      // reason that the asker has none of.
      bool answers(int asker) const { return asker >= this->depth && (this->depth == INT_MIN || this->unexplained || !constWhy().empty()); }
    };

    explicit ArgumentsTold(const TypeContext& ctx);
    ~ArgumentsTold() { argumentsTold = outer; }
    ArgumentsTold(const ArgumentsTold&) = delete;
    ArgumentsTold& operator=(const ArgumentsTold&) = delete;

    // Whether one can answer for ctx at all.
    static bool answers(const TypeContext& ctx) { return !ctx.given && !computingChain; }
    // Whether one is missing: a question that begins here makes one.
    static bool wanted(const TypeContext& ctx) { return answers(ctx) && !(argumentsTold && argumentsTold->fits(ctx)); }
    // Whether this one does: the same code with the same names around it, under the same arguments, and this thread as it was, so that
    // what was read for an answer is noted for its asker already.
    bool fits(const TypeContext& ctx) const;
    // The one that does now, null: none.
    static ArgumentsTold* of(const TypeContext& ctx)
    {
      return argumentsTold && answers(ctx) && argumentsTold->fits(ctx) ? argumentsTold : nullptr;
    }
    Entry* find(const Entry& asked);
    void keep(const Entry& made);
    // arg was walked: what its names are is told anew.
    void forget(const Node* arg);

    Scope* scope;
    const LocalStack* locals;
    size_t names; // that locals holds
    const Decl* code;
    const Scope* befriending;
    const Scope* enumeratorValuesOf;
    const Decl* typeOf;
    const Subst* subst;
    size_t bound; // the parameters that subst binds
    const std::vector<ConstBinding>* env; // of a running function
    size_t bindings; // that env holds
    const std::vector<Decl*>* elementPacks;
    uint32_t elementIndex;
    int levels;
    const void* reporting;
    const Ty* described;
    const void* unit;
    uint64_t unitNumbered;
    const void* collector;
    uint64_t collectionNumbered;
    const ElementClosure* closures;
    const std::vector<Token>* fallback;
    const ConstHooks* hooks;
    const EnumeratorValues* enumerators;
    size_t enumeratorsKnown; // the values that enumerators has
    const void* measuring;
    int layouts;                  // layoutsUnderWay
    const EnumDecl* enumerations; // enumeratorsUnderWay
    bool whole, alone, throughBases, byType, exact;
    ArgumentsTold* outer;
    size_t count = 0; // of the answers so far: the last ones are in entries
    Entry entries[32];
  };
  static thread_local ArgumentsTold* argumentsTold; // the innermost, null outside every one
  // Whether a part of name has template arguments, and whether one of its qualifiers does: then converting name asks for them more than
  // once.
  static bool writesTemplateArguments(const QualifiedName& name);
  static bool qualifiedByArguments(const QualifiedName& name);
  // The argument of a constant parameter of a reference type, `sobel` for `template<const Filter &F>`: the object itself
  // ([temp.arg.nontype] 3), held by its declaration as a function is (TypeTable::functionValue), whatever its value. Null for
  // a parameter passed on; unknown for what is no object of static storage. Until 2026-12-23 a copy of a constant's value, whose
  // address was another in the template than outside (silently), and no argument for a variable, or a constant with a
  // floating member (OpenImageIO's `slope_gradient<SRCTYPE, sobel>`).
  const Ty* objectArgumentOf(Node* arg, const Ty* reference, const TypeContext& ctx, int depth);
  // `"abc"_x` (CallExpr::literalForms): `operator""_x<"abc">()` where the operators a lookup of the name from scope finds
  // include a string literal operator template, else `operator""_x("abc", 3)`, shown by the counts.
  void chooseLiteralForm(CallExpr* c, Scope* scope, const LocalStack* locals, int depth);
  // `ParamTypeHelper<T, PassByValue>` with PassByValue no constant the checker could evaluate: the template's primary with
  // the arguments written there, standing for whichever of its classes they pick, which is not known (in a dependent
  // member, for the code generator's error to name; never looked into). Null when the arguments decide the class.
  const Ty* undecidedClass(const Lookup& l, const NamePart& part, const TypeContext& ctx, int depth);
  // An alias template bound to a template template parameter (a class type whose declaration is the alias, its arguments
  // those of the class templates the alias is declared in) applied to written arguments: the alias's type with them. use: set
  // to the alias and what its parameters are bound to.
  const Ty* applyAliasTemplate(const Ty* bound, const std::vector<const Ty*>& written, int depth, TemplateUse* use = nullptr);
  // A template as a template template argument, of a name found as l: its class (or the alias) with the arguments of the class
  // templates around it alone, those of the instance that the name names it in (`Take<Outer<i64>::Inner>`).
  const Ty* templateNamed(const QualifiedName& name, const Lookup& l, const TypeContext& ctx, int depth);
  // The arguments of the classes around d, a member template that the name finds: those of the class that its qualifier names, of the base
  // that has it, or of the code's own class.
  Subst classArgumentsNamed(const QualifiedName& name, const Lookup& l, Decl* d, const TypeContext& ctx, int depth);
  // The template that a name written without arguments, found as l, is where a template is asked for: that of a class or alias
  // template (templateNamed), also one that a using-declaration brings in (`using lib::Box;`, and `using Host<T>::Box;` of a class,
  // whose member the class that names it has under its arguments). Null where it names none. Until 2026-12-27 the class of a
  // using-declaration's template, with the template's own parameters: `Take<Box>` was refused as "Box<U>, no template".
  const Ty* templateGiven(const QualifiedName& name, const Lookup& l, const TypeContext& ctx, int depth);
  // The class that l found, its definition where it has one, or the alias.
  static Decl* definitionFound(const Lookup& l);
  // The class or alias template d itself, own the arguments of the class templates around it.
  const Ty* templateUnder(Decl* d, const Subst* own);
  // Whether t, a class, is such a template and no instance of one.
  bool isTemplateItself(const Ty* t);
  // The class that class template of, bound to a template template parameter, makes of the arguments the parameter is applied to,
  // a pack's elements each: its defaults for the parameters they leave ([temp.arg.template] 3), and no more of them than it has
  // parameters (`S<V, A>` with S a Store<T>, which C++ refuses, is Store<V>). Unknown where one is missing: no type forms. use: set to
  // the template and what its parameters are bound to.
  const Ty* appliedTemplate(const Ty* of, std::vector<const Ty*> args, int depth, TemplateUse* use = nullptr);
  // The arguments that the template template parameter p is applied to, with the default arguments of its own list for those they
  // leave ([temp.param] 14: `C<i8>` of `template<typename T, typename U = i32> class C` is C<i8, i32>, whatever the template
  // bound to C has for its second parameter). around: what the parameters of p's template are bound to, null in itself.
  void appendOwnDefaults(TemplateParamDecl* p, std::vector<const Ty*>& args, const Subst* around, int depth);
  // `Container<T>` with Container a template template parameter, param: the class that the template ctx binds it to makes of the
  // arguments written in part, the parameter applied to them where ctx binds none.
  const Ty* appliedParameter(Decl* param, const NamePart& part, const TypeContext& ctx, int depth);
  // `TT<args>` with TT bound to a template that parameters around decide still, another template template parameter or a member of one's
  // class (`T::template With`): that one with the arguments. Null for a binding of another kind.
  const Ty* appliedOpen(const Ty* bound, const std::vector<const Ty*>& args);
  // A class object's value as a template argument (TypeTable::objectValue) and back: its parts
  // integers (bool, char, integer, enumeration) and objects of such parts; null (nullopt) for any
  // other part (a floating value, a pointer, a reference), which no argument holds yet.
  const Ty* objectArgument(const ConstValue& v, int depth = 0);
  std::optional<ConstValue> argumentObject(const Ty* t, int depth = 0);

  uint32_t functionSymbol_ = UINT32_MAX;
  uint32_t functionSymbolId();
  uint32_t functionImplSymbol_ = UINT32_MAX;
  uint32_t initializerListSymbol_ = UINT32_MAX;
  uint32_t functionImplSymbolId();
  // The library's `Function` (stdlib/core/Function.kpp's `template<typename Signature> struct
  // Function;`, a name for FunctionImpl<R, Args...>) and its FunctionImpl: whether d is that one.
  bool isLibraryFunction(const Decl* d, bool impl);
  uint32_t referenceWrapperSymbol_ = UINT32_MAX;
  bool isReferenceWrapper(const Ty* t); // whether t is an instance of the library's ReferenceWrapper
  // `Function<T>` written with T a parameter (`template<class T> struct is_std_function<Function<T>>`)
  // and T now a signature: the FunctionImpl<R, Args...> it means, as `Function<void()>` written is.
  const Ty* functionOfSignature(const Ty* signature);

  Decl* initializerListDecl();
  // The class a brace list's type names for the walk and the code generator (braceListType, TypeTable::braceList): the
  // library's InitializerList, and in a program without the standard library (--no-std) a stand-in of that name, which
  // nothing declares and no code names, so that a list ranks its overloads there as well (the evaluator makes no value
  // of a list there: it could not destroy the stand-in's object). Until 2026-12-14 such a list had no type, and a call
  // given one among overloads called the first.
  Decl* braceListDecl();
  ClassDecl* braceListStandIn_ = nullptr; // (made once, under draftStorageMutex)
  bool isInitializerList(const Ty* t);
  // The library's Text (design.md 14): a parameter of the type takes a call's remaining arguments.
  uint32_t textSymbol_ = UINT32_MAX;
  Decl* textDecl();
  bool isText(const Ty* t);
  // The standard library's compiler intrinsics (stdlib/core/Text.kpp), declared without a body:
  // 1 `kppEnumeratorName(E value)`, the name of the enumerator value is (null for a value that is
  // none); 2 `kppEnumTypeName<E>()`, the enumeration's name (design.md 14: an enum's appendTo).
  int intrinsicOf(const FunctionDecl* f);
  // The library's move, both forwards and asConst (GlobalScope::callIntrinsicOf): its top-level function
  // templates of those names with one type parameter and one reference parameter, returning a reference,
  // found in the root scope once (never by a call's name: a namespace's own move is its function).
  CallIntrinsic callIntrinsicOf(const FunctionDecl* f);
  std::once_flag callIntrinsicsOnce;
  std::vector<std::pair<const FunctionDecl*, CallIntrinsic>> callIntrinsics;
  // An intrinsic's value at compile time: args the call's, subst binding E.
  std::optional<ConstValue> constIntrinsic(int which, FunctionDecl* f, const std::vector<ConstValue>& args, const Subst* subst, int depth);

  // The closures of lambdas that capture a Text, or such a closure (Walker's lambda walk): valid,
  // as a Text is, during the call that made them only.
  std::mutex textClosuresMutex;
  std::unordered_set<const Decl*> textClosures;
  void markTextClosure(const Decl* closure);
  bool isTextClosure(const Ty* t);
  // Whether t is, refers to or holds a Text or a closure capturing one (design.md 14): a pointer to
  // one, an array of them, a class template instance with one among its arguments.
  bool holdsText(const Ty* t, int depth = 0);
  // Whether f's last parameter is written as Text (`Text text`, `const Text& text`): the cheap test
  // before its type is looked at.
  bool namesTextLast(FunctionDecl* f);
  // The position of a function type's Text parameter, its last; SIZE_MAX when it has none.
  size_t textParameterOf(const Ty* ft);
  // A function or class the library declares at the top level (Text.kpp's), or null.
  Decl* libraryDecl(std::string_view name, NodeKind kind);
  // Whether t is the library's std::nothrow_t (const, or a reference to it): what a new-expression's placement gives the
  // non-throwing allocation functions, `new (std::nothrow) T`.
  bool isNothrowTag(const Ty* t);
  const Ty* textType();

  // How one argument packed into a Text (design.md 14) appends itself, by its type: the library's
  // function the Text calls for it (Text.kpp) and the type it is instantiated for (none for C
  // text), or why the argument can be no piece, an error naming the type. An argument whose type
  // is not known yet (a template's own walk) has neither: its instance decides.
  TextPieceKind textPieceOf(const Expr* e, const Ty* given);
  uint32_t enumFromStrSymbol_ = UINT32_MAX;
  Decl* enumFromStrDecl();
  // The standard library's Optional (its class template), for `a?->b` of a value (design.md 23a); null
  // without the standard library.
  uint32_t optionalSymbol_ = UINT32_MAX;
  uint32_t variantSymbol_ = UINT32_MAX;
  Decl* optionalDecl();
  Decl* variantDecl();
  uint32_t strongOrderingSymbol_ = UINT32_MAX;
  Decl* strongOrderingDecl();
  // What `a <=> b` yields: the library's strong_ordering, or int without the library.
  const Ty* orderingType();
  uint32_t typeInfoSymbol_ = UINT32_MAX;
  Decl* typeInfoDecl();
  bool isFunctionImpl(const Ty* t);
  // Whether a callable of type `a` takes the arguments of FunctionImpl<R, Args...> `impl`: a
  // lambda or function (pointer) by its parameters; anything else is not checked.
  bool callableWith(const Ty* a, const Ty* impl, int depth);

  // `ScopedSetter guard(x, true)`: a class template named without arguments is typed as its own
  // parameters (what typeOfTypeDecl gives for the primary); the arguments come from a constructor.
  bool isUndeducedClassTemplate(const Ty* t);
  // Whether the type written as `written`, typed as such a class template, asks for its arguments to be deduced (CTAD):
  // the template's name alone does; the class's own name inside it (its injected class name, `This`), which is the
  // current instance, and a name with arguments written (`Vec2<T>`) do not ([temp.local] 1, [dcl.type.class.deduct] 1).
  // The second form takes the name's lookup and its last part as written.
  bool deducesClassArgs(Type* written, Scope* scope, const LocalStack* locals, const Subst* subst, int depth);
  static bool deducesClassArgs(const Lookup& l, const NamePart& last);
  // Whether a function's parameters can take this many arguments (defaults, a pack and C's `...` counted).
  static bool takesArgumentCount(const FunctionDecl* f, size_t count);
  static bool takesArgumentCount(Span<Decl*> params, bool variadic, size_t count);
  // How many arguments a call gives at least: one for each parameter up to the last that has no default, a pack's none. Behind a
  // default stand those of an expanded pack: `[](i32 n = 1, Ts... rest)` for a Ts of one type takes two ([over.match.viable] 2.3).
  static size_t requiredCount(Span<Decl*> params);
  // Whether C's `...` takes the arguments from `first` on: a list is given to none ([over.ics.list] 11).
  static bool ellipsisTakes(const std::vector<const Ty*>& argTypes, size_t first);

  // A candidate of class template argument deduction that takes the arguments: a guide, a constructor as the guide that
  // it stands for ([over.match.class.deduct] 1), or, f null, the copy of an object of a class that derives from an instance of
  // the template, with its type under the arguments deduced, the class it gives and each argument's conversion.
  struct DeductionCandidate
  {
    FunctionDecl* f = nullptr;
    const Ty* type = nullptr;
    const Ty* result = nullptr;
    std::vector<int> ranks;
    bool guide = false;
    std::string undecided{}; // the constant in its type that leaves open whether it is one (undecidedConstant), an error where it is taken
  };
  // Whether a is a better candidate for these arguments than b ([over.match.best] 2): by their conversions, then the more
  // specialized template, then the one whose constraints subsume the other's, then a guide before the copy and that before a
  // constructor, and a constructor that is no template before one that is.
  bool betterCandidate(const DeductionCandidate& a, const DeductionCandidate& b, const std::vector<const Ty*>& argTypes);
  // The class of the candidate that is better than each other one; null for two that are alike and give different classes, as
  // C++ has it (tied, where given, then says which).
  const Ty* bestCandidate(const std::vector<DeductionCandidate>& candidates, const std::vector<const Ty*>& argTypes, std::string* tied);
  // Fills c's ranks; false where an argument does not convert.
  bool candidateTakes(DeductionCandidate& c, const std::vector<const Ty*>& argTypes);
  // Adds the candidates among the class's deduction guides (finishIndex made each guide a function returning the class):
  // `Overload{f, g}` with `template<typename... Ts> Overload(Ts...) -> Overload<Ts...>;` is Overload<F, G>. An explicit guide
  // is none for copy-initialisation (`Overload o = {f, g};`). lists: only those that take an InitializerList.
  // outer: a member class template's enclosing instance's arguments (a member guide of Parser<Gen>'s When), or null.
  void deduceFromGuides(ClassDecl* cls, const std::vector<const Ty*>& argTypes, bool copyInit, bool lists, const Subst* outer,
                        std::vector<DeductionCandidate>& out);
  // Whether the constraints of class template cls (its parameters' and its requires clause) hold for
  // the arguments d gives; true where they cannot be told (dependent arguments).
  bool classConstraintsHold(ClassDecl* cls, const Subst& d);

  // How the initializer is written that a class template's arguments are deduced from: `Box b(x)`, `Box b{x}`, `Box(x)`, `new Box(x)`;
  // `Box b = {x}`; `Box b = x`.
  enum class ClassInit : uint8_t
  {
    Direct,
    CopyList,
    Copy
  };
  // The class's arguments deduced from a constructor or a deduction guide taking these argument types, the best of them
  // (bestCandidate), or from an aggregate's members, or null. list: the type of the braces that the arguments are the elements of,
  // which a constructor or guide that takes an InitializerList is given whole, before the others.
  const Ty* deduceClassArgs(const Ty* primary, const std::vector<const Ty*>& argTypes, ClassInit init = ClassInit::Direct, const Ty* list = nullptr,
                            std::string* tied = nullptr);

  // What the elements of a list deduce of the arguments of a class template without constructors, into d, as C++20 does for an
  // aggregate: its bases, then its data members take the elements in order, or the members that the list names (`{.b = 1}`), a base
  // that is a pack (`struct Overload : Ts...`) all the remaining ones, one base each. A last member that is an array with a
  // parameter bound (`T items[N]`) takes all the remaining elements, N their count, as std::array's deduction guide has it:
  // `Array a = {x, y, z}`, `Pair{name, &Record::field}`, `Overload{f, g}`. members: the type that each element initializes. False
  // where they deduce nothing.
  bool deduceAggregateArgs(ClassDecl* cls, const std::vector<const Ty*>& argTypes, const Ty* list, Subst& d, std::vector<const Ty*>& members);

  // The canonical type a resolved name denotes when used as a type. writtenIn: the context of the code that names it, where
  // ctx is not, which lastPart's written arguments are converted in (a qualified name's member, converted under the
  // qualifier's arguments: `Box<i32>::With<T>` in Box<i8>'s member is With<i8> of Box<i32>).
  const Ty* typeOfTypeDecl(Decl* d, const Lookup& l, const NamePart& lastPart, const TypeContext& ctx, int depth,
                           const TypeContext* writtenIn = nullptr);

  // `of::part` of a type that a template's parameters decide: the member of whichever class it becomes (substitute), of a member template
  // the one with the arguments written in part, the naming code's (ctx). Until 2026-12-27 `typename T::template With<U>` was T itself,
  // and `typename Traits<T>::template With<U>` the member of the primary, whatever specialization the arguments picked, silently.
  const Ty* openMember(const Ty* of, const NamePart& part, const TypeContext& ctx, int depth);
  // The argument a of a template that is not known yet, so that its parameter does not say what a is: a type, a constant of its own
  // type, a class template's or an alias template's bare name the template. Unknown where that depends on the parameter (a function's
  // name, a class template's own name in its code): the type that has it is made anew once the arguments around are known.
  const Ty* openArgument(Node* a, const TypeContext& ctx, int depth);

  // Whether the name that the type t is made of (`table` of `table[2]`) is no type's: a constant's, a variable's, a function's.
  bool namesNoType(Type* t, const TypeContext& ctx);

  // A template argument the parser read as a function type and as a call (FunctionType::asCall) whose type reading names
  // what is no type (`Holder<std::size(values)>`): the call is all it can be.
  bool onlyCallReading(FunctionType* f, const TypeContext& ctx);

  // The expression that the type node n is where a name in it is no type, for the parser read its tokens both ways: a template argument
  // `table[2]` or `twice(N)`, the operand of `sizeof(x[N])` (ArrayType::asIndex, FunctionType::asCall). Null where it is the type: whoever
  // judges a written type (its bounds, what its parts are) asks this first, for a subscript is no bound.
  Expr* expressionReading(Node* n, const TypeContext& ctx);

  // The member template of the class in, or of a base's, applied to args; null where it has none.
  const Ty* memberApplied(const Ty* in, uint32_t symbol, const std::vector<const Ty*>& args, int depth);
  // The member template of the class in, or of a base's, itself (`Take<T::template With>`); null where it has none.
  const Ty* memberTemplateIn(const Ty* in, uint32_t symbol, int depth);
  // That of whichever class of becomes, while a template's parameters decide it, else of the one its arguments pick.
  const Ty* memberTemplateOf(const Ty* of, uint32_t symbol, int depth);
  // The member that open names in the class in, open an openMember whose arguments are args now; null where the class has none.
  const Ty* memberNamedBy(const Ty* open, const Ty* in, const std::vector<const Ty*>& args, int depth);
  // open's member in the type of (openMember), with args.
  const Ty* openMemberIn(const Ty* open, const Ty* of, const std::vector<const Ty*>& args);
  // The type that open is, its class of and its arguments args now: the member of the class, and where that names another class's member,
  // that one; null while a template's parameters decide the class, or where it has no such member.
  const Ty* settledMember(const Ty* open, const Ty* of, const std::vector<const Ty*>& args, int depth);
  // Whether a specialization may be what the class t, whose arguments a template's parameters decide still, becomes: any member that is
  // named through it is one of whichever class the arguments pick. Not the template's own, in its own code.
  bool specializationMayStandFor(const Ty* t, int depth);
  // Whether the member symbol of the type of, whose arguments a template's parameters decide still, is one or another as they turn out: a
  // specialization may stand for its class, or for a class that it derives from or that its using-declaration names the member in (`typename
  // Derived<T>::template With<U>` with `struct Derived : Traits<T>`), or one of those is what a parameter is.
  bool memberVaries(const Ty* of, uint32_t symbol, int depth);
  // The type `of::part`, written in ctx's code, of a type converted already: the member of the class it is, an openMember while a template's
  // parameters decide that, unknown for a type without such a member.
  const Ty* memberStep(const Ty* of, const NamePart& part, const TypeContext& ctx, int depth);
  // The first count parts of the name n as a type of ctx's code: the qualifier of what follows them.
  const Ty* namePrefixType(const NamedType* n, size_t count, const TypeContext& ctx, int depth);
  // open, an openArgument, under s: a type, a constant, or the template itself where the class that s makes of a member's qualifier has a
  // template of the name.
  const Ty* typeOrTemplateUnder(const Ty* open, const Subst& s, int depth);

  // AST type -> canonical type.
  const Ty* convertType(Type* t, const TypeContext& ctx, int depth);
  const Ty* convertTypeNow(Type* t, const TypeContext& ctx, int depth);
  // The same of a part of a written type (a pointee, an element, a parameter), of a type argument, of a function's result or parameter
  // (TypeContext::ofPart): `Box` for a class template Box is none there, types.refused(), and so is the name of a constant or a function.
  const Ty* partType(Type* t, const TypeContext& ctx, int depth);
  // Whether the type t may have that role: true where a template's parameters decide it.
  static bool fitsRole(TypeRole role, const Ty* t);
  // Calls each(role, part) for each part of n that is a type, where n is a compound type written.
  template<typename Each>
  static void forEachPart(Node* n, Each each)
  {
    switch (n->kind)
    {
      case NodeKind::PointerType: each(TypeRole::Pointee, static_cast<PointerType*>(n)->pointee); break;
      case NodeKind::LRefType: each(TypeRole::Referenced, static_cast<LRefType*>(n)->referenced); break;
      case NodeKind::RRefType: each(TypeRole::Referenced, static_cast<RRefType*>(n)->referenced); break;
      case NodeKind::ArrayType: each(TypeRole::Element, static_cast<ArrayType*>(n)->element); break;
      case NodeKind::FunctionType: each(TypeRole::Result, static_cast<FunctionType*>(n)->result); break;
      case NodeKind::MemberPointerType:
        each(TypeRole::MemberClass, static_cast<MemberPointerType*>(n)->classType);
        each(TypeRole::Member, static_cast<MemberPointerType*>(n)->pointee);
        break;
      default: break;
    }
  }
  // Why t has not that role, `there is no pointer to a reference, int32&`: nothing where it may have it or where the arguments of a template
  // tell.
  std::string roleFault(TypeRole role, const Ty* t) const;
  // t in that role, types.refused() where it may not have it: `T*` for a T that is a reference is no type ([temp.deduct.general] 11). Each
  // type of a pack by itself.
  const Ty* inRole(TypeRole role, const Ty* t);
  // Whether d is a variable, a constant, a function or an enumerator: what a name of it stands for is no type.
  static bool namesValue(const Decl* d);
  // What a sizeof operand's name is (NamedType::sizeofOperand: `sizeof(t)`, the name under `sizeof(t[0])`'s subscripts),
  // a variable or a parameter where it names one: what the walk of the code naming it found, or where that walk has not
  // run yet, what the same lookup finds in ctx, the parameters of ctx's function among the locals (its signature names
  // them: a trailing return type, a later parameter's type). So a declaration another file's code asks the type of before
  // its own walk (a call's instance of a function template, a global's or a member's array bound) has the type it has
  // after it. of: the arguments that a member's type is taken under where they are not ctx's own: those of the class that the
  // name's qualifier names it in (`sizeof(Held<T>::value)`), or a class's using-declaration; or ctx's with the packs of the class
  // around the code whole (withPacksWhole).
  Decl* sizeofOperandDecl(NamedType* n, const TypeContext& ctx, int depth, Subst* of = nullptr);

  // Context in which a declaration's own type is written: its lexical scope plus the template
  // parameters of the declaration and of its enclosing templates.
  struct DeclContext
  {
    LocalStack params = LocalStack::unknown();
    Scope* scope;
  };
  // (at: a token of d's code whose names are asked for, so that what the functions around it, d too when it is one, declare
  // before it is in sight as well)
  void declContextFor(Decl* d, DeclContext& out, uint32_t at = UINT32_MAX);
  // Of d, a class or an enumeration with a scope: out, the context that it is declared in (declContextFor), made the one inside
  // it, for what it declares itself (an enumerator's value sees the function's locals first: pushEnclosingLocals).
  static void enterOwnScope(const Decl* d, DeclContext& out)
  {
    out.scope = d->ownScope;
    if (d->kind == NodeKind::ClassDecl && declaredInFunction(d))
      out.params.enter(d);
  }
  // The class (or the kpp enum) whose member f, defined outside it, is: what f's parameters and body are in. Null for a
  // function defined in its class and for a namespace's.
  Scope* classAroundCode(FunctionDecl* f);
  // The class (or the kpp enum) whose static member v, defined outside it, is (`i32 Belt::length = 5;`): what its initializer is
  // in. Null for any other variable.
  Scope* classAroundInitializer(VariableDecl* v);

  // Declared type of a declaration, seen through an optional substitution (for members of
  // template instantiations). Non-dependent results are cached on the declaration, and one under a substitution in
  // declaredShards (DeclaredAnswer).
  const Ty* declaredTypeOf(Decl* d, const Subst* subst, int depth);
  // d's type where code under subst names it: the declared one, but of a function's or a lambda's pack of parameters an element's,
  // the one that the expansion around the name binds the packs in its type to.
  const Ty* typeOfNamed(Decl* d, const Subst* subst, int depth);
  // The type that the walk of a function's body deduced for its local d, for whoever types a part of that body anew: of a
  // structured binding the object's. types.unknown() where it has none.
  const Ty* walkedTypeOf(Decl* d);
  // A declaration's type under a substitution (a class template's member given its instance's arguments: a member
  // function's signature, a member alias, a data member's type), kept by the declaration and the substitution, as a scope
  // chain's answer is (keptChain): computed as if asked from the top (a CachedEvaluation, as each one is), its names looked
  // up for the declaration's own file, and its reads replayed to each asker (CollectUses). Every walk of an instance asks
  // for the types of the members it uses, every overload resolution for the candidates' signatures, and code generation
  // for each function it names, again and again: Unreal's BlankProgram asked for 25 M of them in its resolve, 785 k
  // different. Kept as the declaration's own type is: known, without auto or unknown parts, computed without a trip, a
  // cycle cut from outside or a lookup's guard (lookupCuts). Not a declaration in a function (a local's type, a local
  // class's member), which its function's walk may still change. A static_assert's (exactLayoutOnly) are its own, none that
  // needed a class's layout among them, and none is kept or used with the code generator's hooks. Kept from the end of
  // finishIndex; forgotten with the scope chains' answers (forgetKeptAnswers) and where an edit forgets walks or declared
  // types.
  struct DeclaredAnswer
  {
    bool same(const Decl* d, const Subst& s, bool inAssert) const
    {
      return decl == d && exact == inAssert && subst.failed == s.failed && subst.ofSpecialization == s.ofSpecialization && subst.pairs == s.pairs;
    }

    const Decl* decl;
    Subst subst;
    bool exact; // a static_assert's (exactLayoutOnly)
    size_t hash;
    const Ty* type;
    std::vector<CollectedUse> uses;
    Nesting needed;
  };
  static size_t declaredHash(const Decl* d, const Subst& s, bool exact);
  // The default of a class or alias template's parameter p under the arguments before it (ctx's substitution), kept as a
  // declared type is: `template<typename T, typename A = typename Step1<T>::Type, typename B = typename Step1<T>::Type>
  // struct Step2`, whose Step1 has two such defaults of its own, computed them twice as often for each step before.
  // `holder`: the declaration that writes the default.
  const Ty* defaultArgument(TemplateParamDecl* p, const Decl* holder, const TypeContext& ctx, int depth);
  // Whether two substitutions give the same arguments to the same parameters (null and empty alike: none), as
  // DeclaredAnswer::same compares them: a declaration's type computed under one is computed under the other.
  static bool sameArguments(const Subst* a, const Subst* b);
  static bool declaredInFunction(const Decl* d);
  // Those of the arguments s that d, declared in a class, can name: not those of a function template or of another class template
  // whose code names d (storage holds what is left).
  static const Subst* argumentsAround(const Decl* d, const Subst* s, Subst& storage);
  // Whether name names d, a variable, an enumerator or a static member that a function declares, by the names it writes: `count`,
  // `Step::One` of the function's Step. (Not `Tag::value` with a class of a function given for Tag: each instance's own.)
  bool namesFunctionsOwn(const QualifiedName& name, const Decl* d) const;
  // Whether no template is around d: no class template, partial or explicit specialization, function or instance's copy
  // encloses it, and d is no copy itself. What its declaration writes then names no template parameter, so its declared type
  // is one under any instance's arguments (typeOfTypeDecl's aliases and typedefs, lookupWritten's aliases as qualifiers).
  static bool outsideTemplates(const Decl* d);
  KeptShard<DeclaredAnswer> declaredShards[64];

  // t with C's calling convention on each function type in it (through pointers, references and
  // arrays; nested: in a function type's parameters and result too) that takes or returns a class
  // by value (TypeTable::function's cConvention): an imported C header's declaration's type, and an
  // extern "C" function's own (nested false: its parameters are spelled in kpp). Thread B,
  // 2026-11-05 (design.md, "Targets and hosts").
  const Ty* withCConvention(const Ty* t, bool nested, int depth = 0);

  // The substitution each instantiation's copy of a function is typed under, as its walk recorded
  // it: a class declared in that body (its members, its bases) sees the instance's arguments.
  // Sharded by the copy's address: every instance walk records one, on every thread (one map
  // under one lock was a fifth of the parallel front end's waiting).
  struct InstanceArguments
  {
    Subst subst;
    std::unique_ptr<const PatternPlace> place; // of a lambda's copy in a pack expansion's pattern: null for any other
  };
  struct InstanceSubstShard
  {
    std::mutex mutex;
    std::unordered_map<const Decl*, InstanceArguments> records;
  };
  InstanceSubstShard instanceSubstShards[64];
  InstanceSubstShard& instanceSubstShard(const Decl* copy);
  void recordInstanceSubst(const Decl* copy, const Subst& s, const PatternPlace& place = {});
  // The substitution of the instance copy whose body declares the class d is (or is in), or null.
  // Only classes: the copy's own parameters and locals keep their written types, which the code
  // generator substitutes itself (packs included).
  const Subst* instanceSubstOf(const Decl* d);
  // Where the code of d, a class that a lambda declares, or what is in one, is in the patterns of pack expansions: the lambda's place, as
  // its copy's record has it.
  PatternPlace patternPlaceOf(const Decl* d);
  // subst with the pairs of the instance d is declared in added. Those subst binds stay, but for a pack of which d's code has one
  // element, the closure's of an expansion's pattern: that element, with the pack it is of.
  Subst withInstanceSubst(const Decl* d, const Subst* subst);
  // The substitution a walk of the code of d (a function, a copy of one, a variable with its initializer) is under for its
  // arguments subst (GlobalScope::typeFunctionFor), and records for a copy: subst, with the element's arguments added in a class
  // of one element's copy of a `for constexpr` body (`L::size()` of such a class: called with no arguments of its own), and with
  // the packs of which a class of a lambda in an expansion's pattern has one element.
  Subst codeSubst(const Decl* d, Subst subst);
  // What args, code generation's for a node in the code of context, bind there: codeSubst's, but whole the packs of which args says itself
  // which element the node names (TemplateArgs::elementPacks), in an expansion in that code another one than the class around it has.
  Subst argumentsIn(const Decl* context, const TemplateArgs& args);

  // The class template t's arguments for variable v from its initializer, as the walk deduces them
  // (CTAD: a constructor or deduction guide, else an aggregate's members); null when its values'
  // types are not known here.
  const Ty* deducedFromInitializer(const Ty* t, VariableDecl* v, const TypeContext& ctx);
  // The type of list for the deduction of a class's arguments (braceListType) given its elements' (Walker::argTypesOf), among which the name
  // of several functions is a function set.
  const Ty* listGiven(const BraceInitExpr* list, std::vector<const Ty*> elements);

  // (ofPattern: d is declared by a lambda in the pattern of the expansion whose element subst binds, boundToElement)
  const Ty* computeDeclaredType(Decl* d, const Subst* subst, int depth, bool ofPattern = false);
  // The type of f's result as f declares it, read in ctx, f's own context.
  const Ty* declaredResult(FunctionDecl* f, const TypeContext& ctx, int depth);
  // Whether the type of f's result, unless it is a trailing one, forms under s. Only it is typed: a parameter's type may look
  // into a class that a candidate ruled out by its result does not (standsBeforeParameters).
  bool resultForms(FunctionDecl* f, const Subst& s);
  // Whether the type that the variable or parameter d writes names nothing that is declared: `bool`, a number (namesNumberType),
  // `const u8*`.
  bool namesNothingAround(const Decl* d);
  // `auto operator<=>(...)` as written: its return type a plain `auto` (no constraint, not decltype(auto)).
  static bool autoThreeWay(const FunctionDecl* f);
  // A class's defaulted `auto operator<=>` (a member or friend defaulted in it, or a member defaulted after it), whose type
  // returns the ordering (computeDeclaredType): no body deduces it.
  static bool defaultedAutoThreeWay(const FunctionDecl* f);

  bool containsAuto(const Ty* t) const;

  // Whether an unknown type or a draft (an unresolved name's placeholder class) is anywhere in t
  // (`Map<?, int>`: an argument a declaration's context could not resolve). drafts false: an unknown type alone.
  static bool mentionsUnknown(const Ty* t, bool drafts = true);

  // Whether a type that does not form (TypeTable::refused) is anywhere in t, `Take<typename T::Own>` for a T whose Own is a constant:
  // then t does not form either, where another unknown part says that nothing tells.
  static bool mentionsRefused(const Ty* t, int depth = 0);
  // Whether t is made of a type to be deduced, wherever it stands (containsAuto: what t points to or refers to alone).
  static bool mentionsAuto(const Ty* t, int depth = 0);
  // Whether t is made of a type that nothing tells yet (TypeContext::matched).
  static bool mentionsUntold(const Ty* t, int depth = 0);
  // Whether t says all that a declaration writes for it: neither what a part of it is unknown, `Num<sizeof(T)>`, nor the type of an
  // expression that the template's parameters decide, `decltype(v.count)`, which are told by their words (writtenDifference).
  static bool tellsAll(const Ty* t) { return !mentionsUnknown(t) && !mentionsUntold(t); }
  // The type t as a pattern that arguments are matched with: what an expression of its template's parameters decides in it is unknown, as
  // a value that they compute is, and typed again once they are known.
  const Ty* asPattern(const Ty* t);
  // Whether n names a template parameter that ctx binds to nothing, or a parameter or variable of a type that one decides.
  bool namesOpen(Node* n, const TypeContext& ctx);

  // Replaces the Auto placeholder in `pattern` with the type deduced from an initializer.
  // `auto names = {"pipe", "pipe-to-ground"}`: the InitializerList<T> a brace list copy-initializing
  // an `auto` variable makes, T each element's decayed type, the same for all (null when they
  // differ, or one is not known, or a list is nested).
  const Ty* initializerListOfElements(const BraceInitExpr* list);

  // initExpr: the initializer whose type init is, when there is one, for its value category: an
  // `auto&&` is a forwarding reference, an lvalue reference for an lvalue (`auto&& value =
  // this->state;` an AIState&, as C++ deduces it), an rvalue reference for an rvalue.
  const Ty* deduceAuto(const Ty* pattern, const Ty* init, const Expr* initExpr = nullptr);

  // Variable v's type deduced from its initializer's type init (initExpr), as deduceAuto does, but
  // for a structured binding's hidden object ([dcl.struct.bind] 1): an array initializer with no
  // ref-qualifier makes it an array of the same type, its elements copied (`auto [a, b, c] = arr;`;
  // cv from the declaration, `const auto [a, b] = arr;`), where an `auto` variable's decays to a
  // pointer.
  const Ty* deduceVariable(const VariableDecl* v, const Ty* pattern, const Ty* init, const Expr* initExpr = nullptr);

  // The type a function returning `auto`, `auto&`, `const auto*`... deduces from a return
  // statement's expression type (an lvalue's an lvalue reference, the walk's): the written shape
  // around the deduced type.
  const Ty* deducedShape(const Ty* pattern, const Ty* deduced);

  // Whether a written type is `auto`, or `auto` under qualifiers, references or pointers.
  static bool astMentionsAuto(const Type* t);

  // Whether a written type has a `decltype(expr)` anywhere in it (`Future<decltype(callable())>`).
  static bool astMentionsDecltype(Node* n, int depth = 0);

  // Whether expression or type n names a template parameter that s binds (by its name, in a name,
  // a template argument or a type written in it); true for a node it cannot look into.
  bool mentionsBound(Node* n, const Subst& s, int depth = 0);

  // Whether a part of e depends on a template parameter, as the walk of the template's own code typed it: `twice(h.x)` of a `T h`,
  // an i32 whatever T is.
  bool dependentPart(Expr* e) const;

  // Whether expression n has a lambda in it (true for a node it cannot look into).
  static bool hasLambda(Node* n, int depth = 0);
  // Whether e, what a `decltype` in code has, holds a lambda and is typed for the arguments s by the walk of that code: the copy
  // of a function's body that s's instance has.
  bool lambdasTypedFor(Expr* e, const Subst& s);

  // Whether a pack expansion's pattern is the pack alone (`Args...`).
  static bool isBarePack(const Type* pattern);

  // The function's parameter pack that the name n is (`values`), as the walk bound it or else among locals and the parameters of the
  // function whose code asks; and whether an expression names one of which ctx binds one element (`f(values)`, `sizeof(values)`; not one
  // that an expansion inside the expression expands, `f(values...)`, `sizeof...(values)`).
  static Decl* parameterPackNamed(const Node* n, const LocalStack* locals);
  bool namesElement(Expr* e, const TypeContext& ctx);

  // Whether an expression that a walk typed names a data member that each instance of its class has or has not
  // (`decltype(big)` of a `when (N > 3) i64 big;`, design.md 19): what it says is each instance's own, though it names no
  // parameter of a template.
  static bool namesInstanceMember(Expr* e);

  // A function parameter pack's pattern (`const Box<Ts>&... boxes`) under ctx's substitution: a Pack of it typed once per
  // element of the packs it names; null when they are not bound to packs, its pattern is a bare pack, or an element is
  // not known.
  const Ty* expandedPattern(ParamDecl* pd, const TypeContext& ctx, int depth);
  // The packs of the templates around it that pattern names and ctx has no arguments for.
  void openPacksNamedIn(Node* pattern, const TypeContext& ctx, std::vector<Decl*>& out);
  // The first element of pack, of any where that is null, that t names (TypeTable::element); null: none.
  static const Ty* elementIn(const Ty* t, const Decl* pack = nullptr, int depth = 0);
  // The expansion of a pattern whose declaration says that it is a pack's (ParamDecl::isPack, ClassDecl::Base::isPack), as a list
  // would write it: `const Box<Ts>&...`.
  static PackType expansionOf(Type* pattern, uint32_t token);

  // The arguments of s with its packs whole, as an ElementClosure and code generation take them.
  static std::vector<std::pair<Decl*, const Ty*>> argumentsOf(const Subst& s);
  // The arguments s of d's code as code generation has them: the packs whole, and where s binds an element of them, which one.
  TemplateArgs templateArgs(const Subst& s, const Decl* d);
  // Whether s holds the arguments of the instance that c's lambda is in: c's packs, whole or an element of each.
  static bool sameInstance(const ElementClosure& c, const Subst& s);
  // Whether d is declared in the lambda l, by its tokens: a parameter, a capture's variable, a declaration of its body.
  static bool declaredIn(const LambdaExpr* l, const Decl* d);
  // What a declaration in a lambda of an expansion's pattern (elementClosures) is typed and evaluated under: subst with each
  // pack bound to the element the lambda's closure is one for.
  static bool boundToElement(const Decl* d, const Subst* subst, Subst& out);
  // What contextOfLocal makes for its context.
  struct LocalContext
  {
    Subst element;                    // (boundToElement's)
    std::optional<LocalStack> locals; // (whereDeclared's)
  };
  // ctx for the type or the initializer of d, a declaration of a function's body named where ctx is: ctx itself, or, for one
  // in such a lambda, the element's and not that of an expansion in the lambda's body which names d; for one around the
  // pattern that ctx's code is in, that place's (LocalStack::substOf). Its names are those in sight where it is declared
  // (whereDeclared).
  TypeContext contextOfLocal(const Decl* d, const TypeContext& ctx, LocalContext& room);
  // Gives ctx, whose locals d, a declaration of a function's body, is among, the locals (kept in room) and the scope that d's
  // text (its type, a constant's initializer) names things in, where a block or a class declares one of its names between d
  // and the code that names d, or where d is an alias whose type names d's own name, which it declares after it.
  void whereDeclared(const Decl* d, TypeContext& ctx, std::optional<LocalStack>& room);
  // The substitution of that alone.
  static const Subst* substOf(const Decl* d, const TypeContext& ctx) { return ctx.locals ? ctx.locals->substOf(d, ctx.subst) : ctx.subst; }
  // The same for any declaration named there, one of a class or a namespace too, which is around every pattern (withPacksWhole).
  static const Subst* substOf(const Decl* d, const TypeContext& ctx, Subst& storage);

  // The template parameter that the name symbol finds in scope, with locals around, where s has one of the name: s also holds the
  // arguments of the code that names an alias or a class's member (an alias template's, qualifierSubst's, a base's) or calls a
  // function, whose parameters nothing written in the alias, the member or the function can name, nor what is written there the
  // class's. Null where the name finds no parameter, or where scope is not known.
  const Decl* parameterCalled(uint32_t symbol, const Subst& s, Scope* scope, const LocalStack* locals, int depth);

  // The parameter packs that s binds to packs and the pattern n names (by name, in its names and
  // template arguments, in types and expressions written in it), each once.
  // locals: where n is written, whose function parameter packs it may name (`decltype(*ps)...` of `Ps*... ps`): the
  // template packs their types are. scope (and locals): where n is written, which of the parameters of a name it names
  // (parameterCalled); without it, all of them that s binds.
  void packsOfParameter(Decl* parameter, const Subst& s, std::vector<Decl*>& out, int depth, const LocalStack* locals, Scope* scope);
  void packsNamedIn(Node* n, const Subst& s, std::vector<Decl*>& out, int depth = 0, const LocalStack* locals = nullptr,
                    Scope* scope = nullptr);

  // An expansion's pattern where ctx binds the packs it names: each, with the context of every element in turn (true); once,
  // with ctx and its packs whole, where ctx binds none of them, and a bare pack's (false: TypeTable::expansion of what the pattern
  // is there is the expansion); nullopt for packs of different lengths, which expand to nothing.
  std::optional<bool> forEachElement(Node* pattern, const TypeContext& ctx, const std::function<void(const TypeContext&)>& each);

  // Whether t stands for any number of types or constants in a list of them (Ty::isExpansion).
  static bool standsForAny(const Ty* t) { return t && t->isExpansion; }
  // Whether count arguments are as many as a template with these parameters has, defaults included.
  static bool countFits(Span<Decl*> params, size_t count);
  // The arguments of the class template def once an expansion among them has its elements (`Fixed<T, extra...>` with an extra
  // of 3): the defaults of the parameters that they leave. enclosing: how many are the template's around it. False where they
  // are too many or too few, and the type does not form.
  bool completeArguments(Decl* def, size_t enclosing, std::vector<const Ty*>& args, int depth);

  // Whether a written type names something its generic conversion cannot keep for the
  // substitution to fill in later: a decltype, a built-in type trait (`RemoveReference<T>`), a
  // template argument computed from the parameters (`Conditional<(sizeof(A) < sizeof(B)), B,
  // A>::Type`, `Frac<gcd(N, M)>`), or an alias template defined with one (`Wider<A, B>`). A signature written so is converted again
  // with a call's deduced arguments. scope and locals: where t is written.
  bool astNeedsArguments(Node* n, Scope* scope, const LocalStack* locals, int depth = 0);
  // Whether a template argument written as a name, which the parser takes for a type, is a value of template arguments:
  // a bool trait of them (`std::isIntegral<T>`), a variable template's (`isWide<T>`) or a class template's static member
  // (`IsInt<T>::value`).
  bool namesComputedValue(const QualifiedName& name, Scope* scope, const LocalStack* locals, int depth);
  // Whether the template that name's parts up to `part` name takes a value (a non-type parameter) at its argument `index`.
  bool valueParameterAt(const QualifiedName& name, size_t part, size_t index, Scope* scope, const LocalStack* locals, int depth);

  // Does `t` mention one of the given template parameters?
  static bool dependsOn(const Ty* t, Span<Decl*> params);

  // A list of arguments (a class's, an applied template template parameter's, a function type's parameters) against an instance's:
  // one by one, a pack at the end taking the rest as a pack (`TList<Ts...>` given TList<int, float>: Ts = int, float), another
  // expansion there an element from each argument left (`TList<Ts&...>` given TList<int&, float&>: the same; deduceExpansion).
  // One before the last argument leaves the whole list undeduced ([temp.deduct.type] 9), but for a list that holds an argument for
  // each parameter of of, the class or enumeration whose arguments they are (argumentPerParameter). cls: the template that they are
  // the arguments of, also where the pattern is a template template parameter's.
  void deduceClassArgs(Decl* of, Span<const Ty*> patterns, Span<const Ty*> args, Subst& out, int depth, Decl* cls = nullptr);
  // The type of a constant: a value's, or the one of another template's constant parameter, as partial ordering has them, where a
  // placeholder is a type of its own ([temp.func.order] 3). Null where none is told.
  const Ty* typeOfConstant(const Ty* t, int depth);
  const Ty* withoutPlaceholder(const Ty* t);
  // Whether the constant parameter p, whose type is of (ownConstantType), takes a constant of type given: one of its very type
  // ([temp.deduct.type] 20: `template<i32 I> f(One<I>)` takes no One<'a'> of a `template<auto V> struct One`). The parameters of p's
  // template that of names are deduced from given (13), into out: T of `template<typename T, T I> f(One<I>)`.
  bool deducesConstant(Decl* p, const Ty* of, const Ty* given, Subst& out, int depth);
  // The same of all that the pack p takes: `Ts... Is` deduces an element of Ts from each.
  bool deducesConstants(Decl* p, const Ty* of, Span<const Ty*> constants, Subst& out, int depth);
  // The pack p at the end of a list deduced as rest, all that is left of it, else out.failed. cls: the template whose arguments they
  // are, from the one at first on.
  void deduceRest(Decl* p, Span<const Ty*> rest, Subst& out, int depth, Decl* cls = nullptr, size_t first = 0);
  // The constant parameter param deduced as an array's bound: a constant of param's type, which is to be an integer type that holds
  // it. One that names other parameters, `T N`, or a placeholder is the type that another place gives, else usize (14). element: the
  // element of the pack param that the bound names (TypeTable::element).
  void deduceBound(Decl* param, int64_t count, Subst& out, int depth, const Ty* element = nullptr);
  // The library's indices, i32 constants where C++'s are of size_t (std::IndexSequence, std::InPlaceIndex, docs/stdlib/tuple.md):
  // argument t at index of class template cls as a constant of the integer type of the constant parameter p, `usize... I` as C++
  // writes it; t itself where it is no index, or none that this type holds.
  const Ty* libraryIndexAs(Decl* p, Decl* cls, size_t index, const Ty* t, const Subst& out, int depth);
  // The packs that a pack expansion's pattern names, and those that the types of its constants name.
  std::vector<Decl*> packsDeducedIn(const Ty* pattern, const Subst& out, int depth);
  // The arguments of class type t as an instance of the template that pattern names, a class template (`Opt<T>`) or a template
  // template parameter (`TT<T>`: the arguments of t's own template, where the parameter takes that one); none where it is none.
  std::optional<std::vector<const Ty*>> argumentsFor(const Ty* pattern, const Ty* t, int depth);
  // Such a pattern from class type a: from its own arguments, or, for a call's parameter that these do not make the type of, from
  // the one base, direct or not, that the pattern makes ([temp.deduct.call] 4.3: of two of them, one deriving from the other, it is
  // that one).
  void deduceInstance(const Ty* pattern, const Ty* a, Subst& out, int depth);
  // The bases of class type t that fits holds for, instances that the pattern may stand for, each once: in each branch the first, whose
  // own bases are not asked.
  void nearestBases(const Ty* t, const Ty* pattern, int depth, const std::function<bool(const Ty*)>& fits, std::vector<const Ty*>& out);
  // The elements of the packs that expansion's pattern names, one from each of args, and what these give its other parameters,
  // alike; out.failed where one of args is not what the pattern makes.
  void deduceExpansion(const Ty* expansion, Span<const Ty*> args, Subst& out, int depth);

  // Deduction from a template argument (a specialisation's pattern, an argument of a class
  // template's instance): a parameter takes the argument as it is, a reference type included
  // (`Row<H, T...>` given Row<double&> binds H = double&, Wrapped<T> given Wrapped<int&> T =
  // int&), where a function parameter's T takes the type referred to.
  void deduceArgument(const Ty* pattern, const Ty* arg, Subst& out, int depth);

  // Whether arg has pattern's form: false where deduction fails before any argument is put into the pattern, which
  // would name (and so check) an instance the program does not (`Opt<T>&` given a T*). exact: a template argument's
  // pattern; else a call's.
  bool patternFits(const Ty* pattern, const Ty* arg, bool exact, int depth = 0);

  // Structural template argument deduction: binds parameters of `pattern` from `arg`.
  // An array's qualifiers are its elements' ([basic.type.qualifier] 3): what a pattern's const (or
  // volatile) takes off its argument comes off the elements, so `const T&` against a const char[2]
  // lvalue (a string literal) makes T char[2], as C++ deduces.
  const Ty* arrayQualifiersOff(const Ty* a, bool isConst, bool isVolatile);

  // out.failed where no deduction makes arg of pattern.
  void deduce(const Ty* pattern, const Ty* arg, Subst& out, int depth = 0);
  // The one of the two where pattern stands alone, a conversion function's type or a function's: what a constant's type is left to
  // is the pattern itself, and beside.
  void deduceAlone(const Ty* pattern, const Ty* arg, Subst& out, int depth, bool argument = false, const Subst* beside = nullptr);
  // The two of a part of a pattern, whose parameters another part of it may have deduced.
  void deducePart(const Ty* pattern, const Ty* arg, Subst& out, int depth);
  void deduceArgumentPart(const Ty* pattern, const Ty* arg, Subst& out, int depth);
  // One place of a pattern deduces type for param. What param had before the pattern (an explicit argument, another parameter of the
  // call's deduction) stays; what another place of the pattern deduced must be the same ([temp.deduct.type] 2), else out.failed:
  // `Two<T, const T>` takes no Two<const i32, const i32>, though it is what the first T, const i32, makes of the pattern.
  void bind(Subst& out, Decl* param, const Ty* type);
  // The same for pattern, a parameter's own type or one element of a pack (TypeTable::element), whose others other patterns deduce: the
  // pack has them as they are until then (openElement). And whether what pattern names was there before.
  void bindNamed(Subst& out, const Ty* pattern, const Ty* type);
  static bool namedGiven(const Subst& out, const Ty* pattern);
  // What two deductions tell of a pack's elements together, each element from the one that has it: null where they differ. given: had is
  // of explicit arguments, which may be the first elements alone.
  const Ty* joinedElements(Decl* pack, const Ty* had, const Ty* more, bool given);
  // Whether t is an element of pack that nothing has told yet, and the first such one of its argument (null: none).
  static bool isElementOf(const Decl* pack, const Ty* t) { return t && t->isElement() && t->decl == pack; }
  static const Ty* openElement(const Decl* pack, const Ty* elements);
  // The same for a pack's elements. Of a pack that explicit arguments gave its first elements the pattern gives the others
  // ([temp.arg.explicit] 9): `count<i32>(row)` of `count(Row<Ts...>)` given a Row<i32, i64>.
  void bindPack(Subst& out, Decl* pack, const Ty* elements);
  // Whether a and b, both deduced for param, are one argument, or may be (one that only an instance decides).
  bool sameDeduction(const Decl* param, const Ty* a, const Ty* b);
  // What the pattern of an expansion is given for its element at index: the first count pairs of out, of packs their element there.
  Subst givenForElement(const Subst& out, size_t count, const std::vector<Decl*>& packs, size_t index);

  // The template parameter a parameter pack's type is, under references (`const Args&...` -> Args).
  static Decl* packParamOf(const Ty* t);

  // The template parameter packs of which a pattern names an element (`auto C::*...`: C and the invented one), not those that an
  // expansion among its arguments expands itself.
  static void packParamsIn(const Ty* t, std::vector<Decl*>& out, int depth = 0);
  // The type of a function with parameters of the types patterns, which name own, a function's, a constructor's or a closure's
  // template parameters, under the arguments s: a pack of parameters, whose pattern stands there (`Opt<Ts>... all`), is one for each
  // of its elements.
  const Ty* parametersUnder(Span<Decl*> own, Span<const Ty*> patterns, const Subst& s, bool variadic = false);
  // The same for f's parameters in a call that gives it the arguments s. A pattern that has an unknown part, which an expression or a value
  // of f's parameters decides (asPattern), is what f declares for these arguments.
  const Ty* parametersFor(FunctionDecl* f, Span<Decl*> own, Span<const Ty*> patterns, const Subst& s, bool variadic = false);
  // The types of the parameters that a function or a lambda declares, as ctx has them, into out: a pack whose elements ctx gives is one
  // for each. Returns whether one is a pack still.
  bool parameterTypes(Span<Decl*> params, const TypeContext& ctx, int depth, std::vector<const Ty*>& out);
  // Whether a pack has a known number of elements: not one with an expansion among them, such as the class's own `Ts...` in the
  // class template's own code, which stands for all of its elements.
  static bool countedPack(const Ty* pack);

  // Deduces f's template parameters from the argument types of a call, including a trailing
  // parameter pack, which binds to the remaining arguments.
  // The declared type of candidate with its template parameters renamed to those of f: a
  // declaration and its separate definition each have their own, and signatures must compare equal.
  // The template parameters deduction left unbound take their defaults (`typename = EnableIf<...>`);
  // a default that is no type (EnableIf of a false condition) makes the candidate drop out.
  // note: a constant that such a type writes and that the compiler cannot evaluate (Formed::Undecided), which leaves open
  // whether it forms (true is returned), or why one does not form.
  bool fillDefaultTemplateArgs(FunctionDecl* f, Subst& s, FormingNote* note = nullptr);
  // Whether one of f's parameters deduces its pack, a call's to deduce: one that none does (`f(Row<Ts..., i32>)`, the return type
  // alone) is empty where none is written ([temp.arg.explicit] 4).
  bool packDeducible(FunctionDecl* f, Decl* pack);

  // `template<> const char* Button<RecipeID>::tooltip() {...}`: an explicit specialisation of a
  // member of a class template, the body that one instantiation's member has (not a definition
  // of the template's member).
  static bool isMemberSpecialization(const FunctionDecl* f);

  // The class instantiation an explicit member specialisation is written for (`Button<RecipeID>`
  // with its defaults), or null.
  const Ty* specializedClassOf(FunctionDecl* f) { return specializedClassOf(f, f->name); }
  // The explicit specialization of a class template's member for one instance, a function (isMemberSpecialization) or a static
  // data member, that code is or is declared in (a lambda, a local class), null where there is none; and that instance
  // (`Format<f64>` of `template<> u64 Format<f64>::at(i64)`).
  static const Decl* specializedMemberAround(const Decl* code);
  const Ty* instanceOfMemberSpecialization(const Decl* d);
  const Ty* specializedClassOf(Decl* d, const QualifiedName& name);

  // The definition of static data member v for the instance of its class with arguments s: the
  // explicit specialisation written for that instance (`template<> const uint32_t
  // ElectricNetworkStatistics::smoothingTicks = 0;`), or the template's definition (v itself when
  // it has none out of the class).
  VariableDecl* variableDefinitionFor(VariableDecl* v, const Subst* s);
  // def, a static data member's definition outside its class template, declares the template's parameters (classParams, those of the
  // classes around it) anew: `template<typename U> const U Table<U>::count = 5;`. They take the class's arguments, in args, and
  // their names stand in locals. Nothing to do for another definition (an explicit specialization's, which has no parameters).
  void nameDefinitionParameters(const VariableDecl* def, Span<Decl*> classParams, Subst& args, LocalStack* locals = nullptr);

  // `int Flag<true>::counter = 100;`, `int Flag<true>::value() {...}`: the scope of the full
  // specialisation the qualifier names, whose own members these define (C++ writes them without
  // `template<>`); null when the qualifier names the template or no full specialisation.
  // locals: the definition's own template parameters (`template<bool B> int Flag<B>::value()`
  // names the template).
  Scope* fullSpecializationScope(const QualifiedName& qualifier, Scope* context, const LocalStack* locals, const ParsedFile* file, uint32_t token);

  // `template<typename T> int Holder<T, true>::load(int x) {...}`: the scope of the partial
  // specialisation the qualifier names, its arguments written as the specialisation's pattern
  // with the definition's own parameters in place of the specialisation's; null when it names
  // the primary template or no partial specialisation. l: the lookup of the qualifier. Of several with that pattern, the
  // one whose constraint the definition's header writes (`template<typename T> requires Small<T> int Box<T>::size()`,
  // writtenConstraint); none does: null, and tied says so.
  Scope* partialSpecializationScope(const QualifiedName& qualifier, const Lookup& l, Scope* context, const Decl* definition, bool* tied = nullptr);

  // The scope of the class whose members a definition out of its class defines, where the qualifier names a specialisation,
  // full or partial (the two above), or a class nested in one (`template<typename Real> Query<Real, Box<Real>>::Result::
  // Result(Real e) {...}`: the Result of that specialisation, never the primary template's); null for another qualifier.
  // definition: the declaration the qualifier is written in, null for none; tied: partialSpecializationScope's.
  Scope* specializationScope(const QualifiedName& qualifier, const Lookup& l, Scope* context, const LocalStack* locals, const Decl* definition,
                             const ParsedFile* file, uint32_t token, bool* tied = nullptr);

  // The error for a definition d, whose name is name, that partialSpecializationScope found tied.
  void reportTiedSpecializations(const Decl* d, const QualifiedName& name);

  // The same of an instance's copy f of a definition out of its class: specializationMembers holds the definition alone.
  // Null for another function. l: the lookup of f's qualifier; params: f's template parameters.
  Scope* copiedSpecializationScope(FunctionDecl* f, const QualifiedName& qualifier, const Lookup& l, const LocalStack& params);

  // Whether explicit member specialisation f is written for class instantiation classTy (the
  // same arguments for the class template's parameters).
  bool memberSpecializationIsFor(FunctionDecl* f, const Ty* classTy);

  // `template<> ForceID parse<ForceID>(lua_State*, int32_t, const char*)`: an explicit
  // specialisation of a function template. It is no candidate of overload resolution (C++
  // chooses among the templates), only the body a call of its template runs with its arguments.
  static bool isFunctionSpecialization(const FunctionDecl* f);
  // A function that is no template, nor an explicit specialization, which is its template's instance and no function of a name's set
  // by itself ([temp.expl.spec]).
  static bool isPlainFunction(const Decl* d);
  // A function that is called on an object of its class, or on a value of its enumeration.
  static bool calledOnObject(const Decl* d);
  // The functions and the function templates that a name's lookup found, each declaration once, an explicit specialization none of them.
  std::vector<FunctionDecl*> functionsNamed(const Lookup& l);
  // The first of them where they all declare one function (sameFunction), else null.
  FunctionDecl* onlyFunction(const std::vector<FunctionDecl*>& functions);
  // The template arguments written for function template f, in ctx, bound to its parameters in s, which holds its class's: a pack takes
  // the rest of them. False where f does not take them ([temp.arg.explicit] 3): more than it has parameters, one of another kind, or a
  // constant that its parameter's type does not hold (refused is set); and where one is not known.
  bool bindWritten(FunctionDecl* f, const NamePart& written, const TypeContext& ctx, int depth, Subst& s, bool* refused = nullptr);

  // An argument of the call whose function is being chosen that names several functions, or a function template whose arguments are not
  // all written, alone or under `&`: which function it is, is the chosen parameter's to say ([over.over] 1). Its type meanwhile is
  // TypeTable::functionSet, its place among the call's (functionSets), and this what the choice asks of it: whether it converts to a
  // parameter's type, and how well (conversionRank), and what a template's parameter deduces from it (deducePart).
  struct FunctionSet
  {
    Expr* argument = nullptr; // as it is written: the name, the `&` before it and the parentheses around either; an expansion's pattern
    NameExpr* name = nullptr;
    bool address = false;     // whether an `&` stands before the name
    std::vector<FunctionDecl*> functions; // that the name finds (functionsNamed)
    const std::vector<Entry>* joined = nullptr; // with those of wider audiences, among which a target chooses (joinedAudiences)
    TypeContext ctx;          // what is around it
    std::shared_ptr<const Subst> element; // of an expansion's pattern, for one element: the arguments that ctx has
    // Of a name whose written template arguments, with the defaults, give one specialization whole, which it then is where nothing
    // chooses ([temp.arg.explicit] 4), and of one whose only function has wider audiences' beside it: its type as an argument, a
    // pointer's under `&`.
    const Ty* own = nullptr;
  };
  static thread_local const std::vector<FunctionSet>* functionSets; // of the call whose function this thread is choosing (Walker::WalkedArgs)
  // The one that t, an argument's type, stands for; null of any other type.
  static const FunctionSet* functionSetOf(const Ty* t);
  // The function of set that has target's type, which is a pointer to a function, a function's or a pointer to a member's type, or a
  // reference to one, as the argument gives it: a pointer to it under `&`, else the function's type. Null where none has it, or several do.
  const Ty* functionFor(const FunctionSet& set, const Ty* target, int depth);
  // How well set converts to param, a conversionRank.
  int functionSetRank(const FunctionSet& set, const Ty* arg, const Ty* param, int depth, bool userDefined);
  // What the parameter's type pattern deduces from set ([temp.deduct.call] 6, [temp.deduct.type] 5.6): the function that it can be, where
  // only one type of the set's functions fits it; nothing else, which is no failure: another argument gives its parameters, or none.
  void deduceFromSet(const FunctionSet& set, const Ty* pattern, Subst& out, int depth);

  // Whether two member functions are called on the same objects: `int Box::out() &` and `int Box::out() &&` are two functions,
  // as with const and volatile.
  static bool sameObjects(const FunctionDecl* a, const FunctionDecl* b)
  {
    return a->refQualifier == b->refQualifier && (a->flags & (DF_Const | DF_Volatile)) == (b->flags & (DF_Const | DF_Volatile));
  }
  // Either of them.
  static bool isExplicitSpecialization(const FunctionDecl* f) { return isMemberSpecialization(f) || isFunctionSpecialization(f); }
  // Whether def has the template parameters that a definition of declaration, a function of class cls or a free one, has: as many of its
  // own, after the class's where it stands outside the class. (`static i32 make();` and `template <typename T> static i32 make();` are two
  // functions of one type.)
  static bool headerFits(const FunctionDecl* def, const FunctionDecl* declaration, Decl* cls)
  {
    const size_t around = cls && def->parent != cls ? effectiveParams(cls).size() : 0;
    return isExplicitSpecialization(def) || def->templateParams.size() == around + declaration->templateParams.size();
  }
  // Whether param, a template's parameter that the code of context has an argument for, is a name in that code: not where an
  // explicit specialization around it stands for the template, whose parameters it does not have (`T` in the body of
  // `template<> i32 size<i32>() {...}` is what the program declares, never the i32 that a call of size<i32> gives).
  static bool namedIn(const Decl* param, const Decl* context);

  // The explicit specialisation of function template f written for these arguments of f's
  // parameters (`parse<ForceID>`, or deduced from its parameter types as in `template<> const
  // char* kind(bool)`) whose signature is f's with them; null when there is none. args: with those of its class's
  // instance, for a member template. The one with a body before one that is only declared (or deleted): f's own body is none
  // of theirs either way.
  FunctionDecl* functionSpecializationFor(FunctionDecl* f, const Subst& args);
  // Every one written for f, whatever its arguments.
  std::vector<FunctionDecl*> functionSpecializationsOf(FunctionDecl* f);
  // The specialisations of f's name in its scope or class, those of its overloads among them.
  std::vector<FunctionDecl*> specializationCandidates(FunctionDecl* f);
  // The member that spec, an explicit specialization of one (`template<> i32 Box<i32>::size()`, or of a member template), stands
  // for in the class that its name gives; null where the class declares none, and where a part of spec's type is not known, told
  // where the type is (untold is then false).
  FunctionDecl* specializedMember(FunctionDecl* spec, bool& untold);
  // Whether the class or the enumeration that f, a function defined outside it, is of declares it, by its type and its constraint
  // (true where f is of none).
  bool declaredInItsClass(FunctionDecl* f);
  // The explicit specialization that a call of f with these arguments runs in f's place, null where there is none: f's own, a
  // function template's, or for the class template's instance that classSubst (else subst) tells, f its member.
  FunctionDecl* specializationRun(FunctionDecl* f, const Subst& subst, const Subst* classSubst);
  // Whether that call is one of a deleted function ([dcl.fct.def.delete]): f, unless a specialization for the arguments is
  // none, or that specialization alone.
  bool deletedFor(FunctionDecl* f, const Subst& args);
  // Whether an explicit template argument is of its parameter's kind: a type for a type parameter, a constant for a
  // constant one, a template with the parameters it asks for (templateFits, more) for a template template parameter. One
  // not known yet, or dependent on the enclosing template in a way that does not tell, fits.
  bool argumentKindFits(const Ty* t, const TemplateParamDecl* p, bool* more = nullptr);
  // Whether template d may stand for a template template parameter whose own list of parameters is asked ([temp.arg.template]
  // 3): each parameter of d is of the kind that the list has at its place, what the list has a pack for is any number of
  // them, a pack of d's takes whatever the list has left of its kind, and what the list has none for has a default
  // argument. A list of more parameters than d's is taken too, more then set (design.md 3: appliedTemplate drops the
  // arguments too many): what chooses among several prefers one that asks for what d has, and a pattern matches no other.
  bool templateFits(Span<Decl*> asked, Decl* d, bool* more = nullptr);
  bool templateParameterFits(TemplateParamDecl* asked, TemplateParamDecl* own, bool* more);
  // Whether the type of spec, an explicit specialisation, is function template f's for the arguments that spec writes, those
  // deduced from its type and the defaults of the others ([temp.deduct.decl]), which are args, when given: those of the
  // instance of f's class that spec names among them (`template<> template<> int Box<int>::put<float>(float)`).
  // found: those arguments, by their parameters, where it is.
  bool specializationMatches(FunctionDecl* f, FunctionDecl* spec, const Subst* args, Subst* found = nullptr);
  // Whether d, a declaration outside the class of scope cls that qualifier names, is of one instance of that class template
  // alone: none of d's own template parameters is in the qualifier's arguments (`Outer<f64>::`, not `Outer<T>::`).
  bool ofOneInstance(const Decl* d, const QualifiedName& qualifier, const Scope* cls);
  // Whether explicit specialisation spec, whose type is f's, is another template's, more specialized than f ([temp.deduct.decl]
  // 2, [temp.func.order]): `template<> int size(int*)` specializes `size(T*)`, not `size(T)`.
  bool specializesAnother(FunctionDecl* f, FunctionDecl* spec);
  // The declarations beside function f that have its name: its class's members, or its scope's.
  template<class Each>
  void forEachOverloadOf(FunctionDecl* f, Each&& each)
  {
    const uint32_t symbol = functionSymbol(f->name);
    Decl* cls = owningClassOf(f);
    if (!cls)
      return forEachDeclarationOf(f, symbol, each);
    const uint32_t special = DF_Constructor | DF_Conversion;
    if (cls->kind == NodeKind::ClassDecl)
      for (Decl* m : static_cast<ClassDecl*>(cls)->members)
        if (m && m->kind == NodeKind::FunctionDecl && (m->flags & special) == (f->flags & special) &&
            ((f->flags & special) || functionSymbol(static_cast<FunctionDecl*>(m)->name) == symbol))
          each(m);
  }
  // The other function templates of f's name declared beside f, a function template.
  std::vector<FunctionDecl*> templatesBeside(FunctionDecl* f);
  // Whether some arguments make a and b, types in terms of the same template parameters, one type. bound: what the parameters
  // stand for in the types compared before. (Yes where it cannot tell: a part that only an instance decides, a qualifier or a
  // reference that an argument may bring.)
  bool mayCoincide(const Ty* a, const Ty* b, Subst& bound, int depth = 0);
  bool mayCoincide(Span<const Ty*> a, Span<const Ty*> b, Subst& bound, int depth);
  // Whether types a and b, or lists of them, differ whatever each template parameter in them stands for (`const Row<T>&` beside
  // `const Item<U>&`, two arguments beside three): told without binding any, as most of a set of overloads differ. False where it
  // cannot tell.
  bool differAnyway(const Ty* a, const Ty* b, int depth);
  bool differAnyway(Span<const Ty*> a, Span<const Ty*> b, int depth);
  // Whether function templates f and g of one name, whose types differ, may have instances of the same arguments and the same
  // types of parameters: `f(T, i32)` and `f(i32, T)`, `f(T, T)` and `f(T, typename Id<T>::Type)`, two that differ in their
  // results alone. (Two of one type choose by their constraints, for the same arguments always the same one.)
  bool signaturesMayCoincide(FunctionDecl* f, FunctionDecl* g);
  // GlobalScope::signatureMark.
  uint64_t signatureMark(FunctionDecl* f);
  // The function template an explicit specialisation (`template<> Hash hashName<Case::Ignore>(i32)`) of an unqualified
  // name specializes, among its scope's templates of the name; null when none does (`template<>` beside no template).
  FunctionDecl* specializedTemplateOf(FunctionDecl* spec);

  const Ty* typeAs(FunctionDecl* candidate, FunctionDecl* f);

  // f's declared type as typeAs gives a definition's, for comparing the two: settled too, so that a member of a
  // dependent instance (`Vector<VertexT*>::iterator`) is resolved alike on both sides.
  const Ty* matchedType(FunctionDecl* f);
  // A template's type t with each name of a member type that it writes entered where the parameters do not decide it
  // (`typename PlainDiagonal<M>::type`), and those that what it names writes: the one form of two that are compared.
  const Ty* settledType(const Ty* t);

  // The types patterns, of the parameters of a function template or a generic lambda whose template parameters are own, as the arguments
  // of a call deduce those that given does not have: with given put in where one names a member template of a class that given decides
  // ([temp.arg.explicit] 3, [temp.deduct.general] 2): `typename T::template With<U>*` of `take<Host>(with)` is Host's With<U>*, which
  // gives U. made holds the types where one of them is another.
  Span<const Ty*> patternsUnder(const Subst& given, Span<Decl*> own, Span<const Ty*> patterns, std::vector<const Ty*>& made);
  // Whether t names, where a deduction looks at it, a member template of a class that given decides.
  bool namesMemberOfGiven(const Ty* t, const Subst& given, int depth = 0);
  // The template arguments that the arguments of a call deduce for f, of type fnTy: of a call whose function is chosen (deducesCall
  // decides whether f takes them).
  void deduceCall(FunctionDecl* f, const Ty* fnTy, const std::vector<const Ty*>& argTypes, Subst& out);
  // Why arguments deduce no template arguments, for a message.
  struct DeductionFailure
  {
    std::string why;       // `T deduced as int32 from argument 1 and as float64 from argument 2`
    bool conflict = false; // (it is of that kind)
  };
  // Whether these arguments deduce the template arguments of a function, a constructor or a generic lambda, its parameters params of
  // types patterns, in terms of own, the template parameters to deduce: each argument has its parameter's form, two of them deduce the
  // same for one template parameter, and a pack of parameters has an element for each argument that it takes. What it deduces goes to
  // out, whose pairs are the arguments that need no deduction, to which an argument converts (the class's, explicit ones). True where
  // it is not told yet, as arguments of a template's own walk.
  bool deducesCall(Span<Decl*> own, Span<Decl*> params, Span<const Ty*> patterns, const std::vector<const Ty*>& argTypes, Subst& out,
                   DeductionFailure* failure = nullptr);
  bool deducesCall(FunctionDecl* f, const Ty* fnTy, const std::vector<const Ty*>& argTypes, Subst& out, DeductionFailure* failure = nullptr);
  // The arguments of f's template parameters with which its type is t, beside what out has: explicit ones and its class's. They are
  // deduced from the types as they are ([temp.deduct.funcaddr], [temp.deduct.decl]), where a call's argument deduces no reference:
  // `i64 (*)(const Item&)` makes a `template<typename T> i64 of(T)` the of<const Item&>. false where none make them one type.
  bool deduceFromType(FunctionDecl* f, const Ty* t, Subst& out, int depth);
  // The same of the type `result(params)` in terms of the template parameters own, where a pack of parameters is its pattern's type.
  // ofFunction: a function template's, whose `T&&` is the T of an lvalue reference ([temp.deduct.type] 10); a lambda's is not.
  bool deduceSignature(Span<Decl*> own, const Ty* result, Span<const Ty*> params, const Ty* t, bool ofFunction, Subst& out, int depth);

  // The deduction of deducesCall: each parameter deduces by itself ([temp.deduct.call] 1), from what was given before the call, and
  // where two deduce another argument for one template parameter, deduction fails ([temp.deduct.type] 2): `f(1, 2.5)` of `f(T, T)`,
  // `all(Row<i32, i64>(), 1, 2)` of `all(Row<Ts...>, Ts...)`.
  bool deduceParams(Span<Decl*> own, Span<Decl*> params, Span<const Ty*> patterns, const std::vector<const Ty*>& argTypes, Subst& out,
                    DeductionFailure* failure = nullptr);
  // What one argument deduced by itself, one, whose first pairs are given's, into out, what all of them did. The pair of one, of a
  // parameter among own, for which out has another argument; null where they agree.
  const Subst::Pair* mergeDeduction(Span<Decl*> own, const Subst& given, const Subst& one, Subst& out);
  // `argument 1 (Two<const int32, const int32>) deduces no Two<T, const T>`.
  std::string noDeductionText(const Ty* pattern, const Ty* arg, size_t at);
  // Whether a function parameter pack's declared pattern names packs of the class templates around its function alone
  // (`AllocatorArgs&&... a` in a member template of `TSPtrG<T, AllowNull, A, AllocatorArgs...>`), which an instance's
  // function type has expanded with the class's elements, none for an empty pack; not one of the function's own.
  bool expandsEnclosingPack(ParamDecl* pd);
  // The packs that a function parameter pack's pattern expands, as its function declares it: none where that is not known (a lambda's).
  std::vector<Decl*> packsExpandedBy(ParamDecl* pd);
  // How many parameters a function parameter pack is in its function's type under the arguments of the class around it: one for each element of
  // the class's pack that it expands ([temp.variadic] 5). Nothing where it is a pack still, of the function's own elements.
  std::optional<size_t> parametersOfPack(ParamDecl* pd, const Subst* around);

  // Applies a substitution to a canonical type.
  // An instantiation of a primary class template whose arguments pick a specialisation: that
  // specialisation's type; otherwise the type as given.
  // resolveSpecialization's and typeOfTypeDecl's answers for known arguments, in shards by the instance asked about, each
  // read under a shared lock and replayed to its asker after the lock is let go, as memberConstants' are (AccessChecker.hpp).
  struct Specialization
  {
    const Ty* type;
    std::vector<CollectedUse> uses; // what matching it read (a constant argument's bodies run, ...)
    Nesting needed;                 // how much deeper matching it nested (CachedEvaluation)
  };
  struct SpecializationShard
  {
    std::shared_mutex mutex;
    std::unordered_map<const Ty*, Specialization> answers;
  };
  SpecializationShard specializationShards[64];
  SpecializationShard& specializationShardOf(const Ty* t)
  {
    return specializationShards[(std::hash<const void*>()(t) >> 4) % std::size(specializationShards)];
  }
  // The answer cached for t (none: not cached), and one kept.
  const Specialization* cachedSpecialization(const Ty* t);
  void cacheSpecialization(const Ty* t, const Ty* type, const std::vector<CollectedUse>& uses, Nesting needed);

  // instance: a classTy without arguments is the template's instance for none, `Tup<Ts...>` with Ts empty, for which
  // `template<> struct Tup<>` is; else it is the template itself, as a template template argument is one. (Until
  // 2026-12-22 the template itself always: `Size<Tup<Ts...>>` did not match Size<Tup<>>, silently.)
  const Ty* resolveSpecialization(const Ty* classTy, int depth, bool instance = false);

  // The primary template's arguments of a specialisation's instance: `Owner<T, Del<T>>` with T =
  // int is Owner<int, Del<int>>, `Tuple<>` of a pack's none at all. An argument that a value decides, `Traits<T,
  // EnableIf<isObject<T>>>`, is converted from what the specialization writes, under t's arguments. None when t is no instance of
  // a specialisation of `primary`.
  std::optional<std::vector<const Ty*>> primaryArgumentsOf(const Ty* t, Decl* primary, int depth);
  // The partial specialization whose own type t is, written with the primary template's name and the specialization's
  // pattern in its own parameters (`TViewImpl<M_, Mode_, Dense>` in an out-of-line member of `template<typename M_, u32
  // Mode_> class TViewImpl<M_, Mode_, Dense>`, [temp.dep.type] 1): that specialization's selfType; null otherwise.
  const Ty* partialSpecializationSelf(const Ty* t, int depth);

  // A parameter whose type became a pack (`Args...` -> int, String), also under a reference or a
  // pointer (`Args&&...` -> int&&, String&&): appends one type per element and returns true.
  bool spliceIfPack(const Ty* sub, std::vector<const Ty*>& out);

  const Ty* substitute(const Ty* t, const Subst& s, int depth = 0);
  // Of an expansion among arguments (Ty::isExpansion): the pack of what its pattern makes of each element, an expansion still
  // where its packs are not bound.
  // orTemplate: each as typeOrTemplateUnder has it.
  const Ty* substituteExpansion(const Ty* t, const Subst& s, int depth, bool orTemplate = false);
  // What s gives for one element of a pack (TypeTable::element): null where it does not tell.
  const Ty* elementUnder(const Ty* element, const Subst& s);
  // A function's parameter of type t, as the function's type has it: an array is a pointer to its element, a function a pointer
  // to it ([dcl.fct] 5), also where a template's argument makes it one (`walk<void(i32)>(3, nullptr)` of `Fn callback`); of a
  // pack, each element.
  const Ty* parameterType(const Ty* t);

