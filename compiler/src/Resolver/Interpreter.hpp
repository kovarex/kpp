// GlobalScope::Impl, the compile-time evaluator (design.md, "Compile-time evaluation: one interpreter"): part of the class's
// body, included in it in GlobalScopeImpl.hpp, its definitions in Interpreter.cpp (resolver.cpp split, 2026-11-05, moved
// without a change; docs/design.md, "Compilation model").
  // ---- compile-time evaluation (design.md, "Compile-time evaluation: one interpreter") ----
  // Step 1: expressions with C++'s types (consteval.hpp computes them, for the code generator's
  // folding too), and function bodies of returns, if, if constexpr and locals initialized once.
  // A name's evaluation starts its calls' depth afresh (NameEvaluation); calls nest at most 512
  // deep, an evaluation takes at most a million steps (a build description 32 million: ConstBudget),
  // and the stack left bounds both.

  // Why the last evaluation that failed stopped (a signed overflow, a division by zero): the first
  // reason since whoever reports it cleared it (checkStaticAssert).
  static std::string& constWhy();

  // The code generator's hooks while it has a constant evaluated (GlobalScope::evaluate), else
  // null: the checker's own evaluations are Required, with its own layouts.
  static const ConstHooks*& constHooks();
  // The layouts that this thread notes (GlobalScope::MeasuredLayouts), null: none.
  static const void* measuring();
  static bool readOutside(const Decl* read);

  // Set while what is evaluated is a constant that C++ requires, whoever asks for it: the initializer of a constexpr variable
  // or of a static const integral member in its class, a variable template's value, an enumerator's value, an array's bound, a
  // width, a template argument, a condition. A signed overflow fails it with its reason then, where the code generator's folds
  // of run-time code (ConstMode::Fold) wrap as the code it emits does. Until 2026-12-22 such a constant had the arithmetic of
  // whoever asked first: `Product<4000000000000000000, 3>::value + 1` and `squared<999999999999>` were of the wrapped
  // product, silently, and `i32 cells[N * N > 0 ? 2 : 3];` of the class template's instance took it for its bound.
  static thread_local bool constRequired;

  // Whether what is evaluated is the data of a global that needs no constant expression (ConstHooks::data), and no value that is
  // kept for whoever asks (CachedEvaluation).
  static bool constStaticData();

  // The evaluator runs a function's body (def: the definition it is written in): what the current
  // unit computes depends on that body now (USE_RanBody), as does the code generator's text when it
  // asked (its hooks' ran: an incremental build emits that text again after an edit of the body).
  // A cached answer's bodies are replayed through here for each asker it answers.
  void ranBody(const FunctionDecl* def);
  // So the body of a generic lambda's instance: its copy (checkLambdaInstance), which the check of that instance decides.
  void ranLambda(const LambdaExpr* copy);
  // The evaluator reads the initializer of a namespace's or a class's constant (def: its definition, constValueOfDecl): what
  // the current unit computes depends on that initializer now, as on a body it runs (USE_RanBody, keyed by the variable), and so
  // does the code generator's text (its hooks' read), so that a compile server's edit of the initializer (BodyGraft) finds them.
  // Replayed as ranBody is.
  void readInitializer(const VariableDecl* def);
  // So for the written value of an enumerator of a class template's instance (its copy typed for the instance: constWalkedCopy, whose
  // record a compile server checks again when it read a change, and gives by the enumerator).
  void readEnumerator(const Decl* enumerator);
  // The evaluator ran or read d, which a function's body may declare: into a cached answer's collection, by that function (the outermost
  // one, ownFunction for a lambda outside any: LambdaExpr::ownFunction), whose walk decides what d is (USE_DeclaredIn).
  static void readUnder(const Decl* d, const Decl* ownFunction = nullptr);
  // The evaluator uses a copy of a template instance's code that is no function's: what is wrong in it counts where the
  // evaluation does, as in an instance's function that it runs (ranInChecker, the code generator's hooks' used). Replayed as
  // measuredLayout is (USE_UsedCopy).
  void useCopy(const void* copy);
  // The evaluator reads the initializer of def, a template's variable or a class template's member, under subst: a data member's
  // default, a static member's value, a variable template's. That instance's (InitializerRead) is used, and what is wrong in it is
  // found by a check at the end (checkReadInitializers).
  void readInstanceInitializer(VariableDecl* def, const Subst* subst);
  void readInstanceInitializer(Decl* of, size_t parameter, const Subst& subst);
  // The evaluator evaluates the default argument of p for a call: used where p is a template instance's copy's, whose walk found
  // what is wrong in it (instanceDefaultErrors).
  void ranDefault(const ParamDecl* p);
  // The same for the i-th parameter of f, a declaration whose definition stands elsewhere, called under subst.
  void ranDeclaredDefault(FunctionDecl* f, size_t i, const Subst* subst);
  // A body the evaluator ran for what a compile server keeps as it was computed (ranBody: a class's layout under
  // GlobalScope::LayoutReads, an enumeration's values under enumeratorValues; under ranOutsideMutex), as it is noted
  // (readByLayouts, readByEnumerations): an instance's copy by the function it copies, found beside it (its parent's declarations,
  // at its place), which is the body an edit changes: the copy is made anew, and one kept does not move with its function's
  // lines (remapKeptFile). None for one not found beside its function, which is noted by its file (keptCopiesUnplaced).
  const Node* ranForKept(const FunctionDecl* def);
  // The function that an instance's copy copies, found beside it so: null where it is not.
  static const FunctionDecl* copiedFrom(const FunctionDecl* copy);

  // The evaluator took t's layout (its size, its alignment, a member's offset: constSizeOf, constAlignOf, constFieldOffset):
  // into a cached answer's collection (USE_MeasuredLayout), and replayed through here for each asker it answers, so that the
  // code generator, whose hooks lay out each type a constant measures (a class's layout can ask for its vtable's functions,
  // and --debug-info defines the classes laid out), lays it out whichever asker computed the answer first. Until 2026-12-08
  // a compile server's codegen in full (a member added to Unreal Engine's FOutputDevice) took the size a static_assert's
  // member constant kept from the server's last build, where the build from scratch measured
  // TValueOrError<...>::FEmptyType for it, so its debug definition was missing (--verify-incremental: "what it wrote differs").
  void measuredLayout(const Ty* t);
  // The collection's part of it alone (where the hooks have laid t out already).
  static void collectMeasured(const Ty* t);

  // The cached answers whose collected reads meet a change (the evaluator's, the trait answers,
  // the specialisation cache): forgotten, computed again by whoever asks next (every unit that read
  // one had them replayed, and is found by its own record).
  void forgetCachedAnswers(const std::function<bool(const CollectedUse&)>& changed);
  // Those whose computation ran or read one of these instances (their records), which are taken out or copied anew: another
  // asker is not to be told of the old copy, by which nothing wrong counts any more.
  void forgetAnswersOf(const std::unordered_set<const void*>& instances);
  void forgetComputedAnswers(const std::function<bool(const CollectedUse&)>& changed); // (both)

  // A cached answer's collected reads replayed (replayCollected), its body runs through ranBody, its constants' initializers
  // read through readInitializer, the values it took through tookValue, the instances it left through lookInto.
  void replayUses(const std::vector<CollectedUse>& uses);
  // The instance t is looked into for whoever asks (TypeTable::lookInto). Where that leaves it, a cached answer that is being computed
  // tells its later askers. Until 2026-12-28 it did not: a static_assert that fails, in a class that a requires clause looks into, was
  // not reported for the call that asks the clause where an expansion's pattern without elements had asked it first, SILENT (spec
  // templates/a_class_that_a_check_leaves_is_looked_into_for_the_next_that_asks_is_error).
  void lookInto(const Ty* t)
  {
    if (types.lookInto(t) && usesCollector && !collectedAlready({USE_LeftInstance, t}))
      collect({USE_LeftInstance, t});
  }
  // A value that a cached answer's computation took (USE_TakenValue), for an asker it answers: into a collection around it, and told to
  // the code generator's hooks (ConstHooks::variable, trait). Until 2026-12-23 only the asker that computed the answer told them, and the
  // code of a later one kept the value after an edit, SILENT: `i32(Has<Item>::Kind::First)`, with `First = Hides<T> ? 8 : 4`, in the
  // second function that takes it (spec kpp/server_value_that_a_kept_constant_took_follows_an_edit).
  void tookValue(const TakenValue& taken);

  ConstArith constArith();

  // The underlying type an enumeration type was declared with (`enum class Tag : uint8_t`), null
  // for one declared without, unknown when the written one cannot be converted. Each answer kept
  // is kept for this GlobalScope's life: none is ever removed, so a thread keeps its own copy of
  // what it has asked (threadCopy) and takes no lock again for it.
  std::shared_mutex underlyingMutex;
  std::unordered_map<const Ty*, const Ty*> underlyingTypes;
  Dependencies underlyingReads; // what the written ones read, all together: an edit of one is built from scratch (invalidateReaders)
  // What the values of an enumeration without a fixed type tell of it beside its underlying type. notKnown: the null is no int, a value
  // is not known (yet), that of `unknown` where it is no constant, `why`. forThisAsker: the first enumerator whose value holds for this
  // question alone, as it asks for what asks for it (cycleCutAt): the answer is made of it and is not kept.
  struct EnumeratorsFound
  {
    bool notKnown = false;
    const EnumeratorDecl* unknown = nullptr;
    std::string why;
    const EnumeratorDecl* forThisAsker = nullptr;
  };
  // local: of a function's instance, for an enumeration in its body; in: where the written type is read, the walk's own context for an
  // enumeration that a body it walks declares
  const Ty* declaredUnderlying(const Ty* t, const Subst* local = nullptr, EnumeratorsFound* found = nullptr, const TypeContext* in = nullptr);
  // ConstArith::enumRange: the range of values of an enumeration declared without an underlying
  // type, from its enumerators' values; nullopt for one declared with, an instance's (a class
  // template's member enum), or one whose enumerators are being evaluated or do not evaluate.
  // Kept as declaredUnderlying's answers are.
  std::mutex enumRangeMutex;
  std::unordered_map<const Ty*, std::optional<std::pair<int64_t, int64_t>>> enumRanges;
  std::optional<std::pair<int64_t, int64_t>> enumValueRange(const Ty* t);
  // This GlobalScope among those of the process, for the threads' copies of its caches: an id, never
  // its address, which a later one may be given. A compile server's edit that takes back a kept answer (an
  // enumeration's values: GlobalScope::forgetEnumerators) gives it a new one, and each thread's copy is made again.
  static uint64_t nextCacheOwner()
  {
    static std::atomic<uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
  }
  std::atomic<uint64_t> cacheOwner{nextCacheOwner()};

  // depth: nesting of the evaluation, calls included (`ratioGcd(b, a % b)` recursing a few times
  // inside a static member's initializer inside a requires clause).
  std::optional<int64_t> constEval(Expr* e, const TypeContext& ctx, int depth = 0);

  // v where an integral constant is asked for (a bound, a width, an enumerator's value): an object is what its class converts to
  // ([expr.const] 10).
  std::optional<ConstValue> constIntegral(std::optional<ConstValue> v, int depth = 0);

  // C++'s [conv.prom] 5 (kovarex 2026-11-05: as the standard, where MSVC keeps the declared type):
  // the type an operand e of type t promotes to when it designates a bit-field of an integer type of
  // 32 bits or more: int when int holds every value of the field's width, unsigned int when only
  // that does (32 bits of an unsigned type); null for any other operand, a field wider than 32 bits
  // and a narrower type's, an enumeration's or a bool's field (those promote as their types do).
  // The width is evaluated where the field is declared, a class template's with its instance's
  // arguments (subst: those of the code asking, when e names no object). Walker::operandType and the
  // interpreter's operators ask it; codegen's Emitter::bitfieldOperand applies the same rule to its
  // layouts' widths.
  const Ty* bitFieldPromotion(Expr* e, const Ty* t, const Subst* subst = nullptr, int depth = 0);
  // The width of the bit-field e designates, evaluated so, or nothing where e designates none.
  std::optional<int64_t> bitFieldWidth(Expr* e, const Subst* subst = nullptr, int depth = 0);
  // Whether the lvalue e is a bit-field: it designates one, or is a conditional with one for an operand ([expr.cond] 5).
  bool isBitField(Expr* e, const Subst* subst, int depth);
  // The bit-field e designates, or null: a member or a member's name, through parentheses, an
  // assignment to it, a prefix ++ or -- of it, or a built-in comma's right operand (clang's
  // Expr::getSourceBitField).
  static VariableDecl* designatedBitField(Expr* e);
  // The expression e designates through those (parentheses, an assignment, a prefix ++ or --, a
  // comma's right operand), or null where another operator stands; a structured binding's name too.
  static Expr* designatedName(Expr* e);
  // An operand's value as a built-in operator takes it: a bit-field's converted to the type it
  // promotes to (bitFieldPromotion), as the walk typed the operator and codegen computes it.
  std::optional<ConstValue> constOperandValue(Expr* e, std::optional<ConstValue> v, const TypeContext& ctx, int depth);

  // A condition (static_assert, if constexpr, a requires clause): any scalar constant, a floating
  // one included.
  std::optional<bool> constCondition(Expr* e, const TypeContext& ctx, int depth = 0);

  // A value converted to type t as a cast converts it (consteval.hpp): to an arithmetic or
  // enumeration type; a null pointer constant stays one for a pointer; nothing else is a constant
  // (a class, a type the checker does not know).
  std::optional<ConstValue> constConverted(std::optional<ConstValue> v, const Ty* t);

  // A value as a pointer of type t: the null pointer constant stays one; a pointer, or an array
  // (decayed: its first element), of t's element type, ignoring const (a cast between unrelated
  // types would read an element as what it is not).
  std::optional<ConstValue> constPointerTo(const ConstValue& v, const Ty* t);

  // A pointer, an array's first element or a nonzero integer cast to a pointer of type t that it does not convert to: a value in
  // a global's data alone (ConstValue's Cast), nothing elsewhere.
  std::optional<ConstValue> constCastPointer(const ConstValue& v, const Ty* t);
  std::optional<ConstValue> constMemberPointerTo(const ConstValue& v, const Ty* t);

  // A value given the type it was declared with (a variable's, a parameter's, a function's
  // result): converted to an arithmetic or enumeration type; kept for a type the checker leaves
  // open (auto, a dependent type); no constant for an object (step 1 has none) or a pointer other
  // than the null one.
  std::optional<ConstValue> constAsDeclared(std::optional<ConstValue> v, const Ty* t);

  // A scalar's initializer: `= value`, `{value}`, `{}` (zero).
  // declared: the type initialized, when known (`{}` of a kpp enum with constructors is no zero: enumWithConstructors).
  std::optional<ConstValue> constInitValue(Expr* init, const TypeContext& ctx, int depth, const Ty* declared = nullptr);

  // The class type of an object a member is named through (`layers.size()`, `p->value`): the
  // walk's type when it holds for every instance, else the expression typed under ctx; null when
  // it is no class type the checker knows.
  const Ty* constObjectType(Expr* object, const TypeContext& ctx, bool arrow);

  // `a.tag` of a descriptor of alternatives(U) in a for constexpr body (design.md 8.5): its U::Tag enumerator's
  // value, a constant expression (a case label, an if constexpr, a constexpr variable); none for another member.
  std::optional<ConstValue> constDescriptorTag(MemberExpr* m, const TypeContext& ctx, int depth);
  std::optional<ConstValue> constDescriptorHasInitializer(MemberExpr* m, const TypeContext& ctx);
  // `m.name` of a descriptor of members(T), alternatives(U) or methods(T) (design.md 8.3): its name as a string literal is,
  // a constant (`if constexpr (std::StringView(f.name).startsWith("luaRead"))`).
  std::optional<ConstValue> constDescriptorName(MemberExpr* m, const TypeContext& ctx);
  // `f.isNoDiscard` of a descriptor of methods(T) (design.md 8.3): whether the function is [[nodiscard]], a bool.
  std::optional<ConstValue> constDescriptorIsNoDiscard(MemberExpr* m, const TypeContext& ctx);
  // The type of the descriptor an expression names: a for constexpr's variable bound in ctx is that element's (the loop
  // body is shared by the elements), else the expression's type.
  const Ty* descriptorTypeOf(Expr* base, const TypeContext& ctx);
  // `e.value` of a descriptor of enumerators(E) (design.md 8.3): the enumerator's value, a constant of E.
  std::optional<ConstValue> constDescriptorValue(MemberExpr* m, const TypeContext& ctx, int depth);
  std::optional<ConstValue> constReflectionSize(MemberExpr* m, const TypeContext& ctx, int depth);
  // Which list a reflection names: members(T), ownMembers(T), alternatives(U), methods(T) or enumerators(E) (design.md 8.3, 8.5).
  enum class ReflectionList : uint8_t { Members, Alternatives, Methods, OwnMembers, Enumerators };
  static std::optional<ReflectionList> reflectionListNamed(std::string_view name);
  bool reflectedElementsOf(const Ty* cls, ReflectionList list, std::vector<const Ty*>& out, int depth);
  bool reflectionListType(Node* list, const TypeContext& ctx, const Ty*& cls, ReflectionList& which, int depth);
  // methods(T)'s descriptor of f, a member function of cls: a Member type of f whose inner type is the pointer to it.
  const Ty* methodDescriptor(FunctionDecl* f, const Ty* cls, const Subst* s);
  // enumerators(E)'s descriptors: one per value, the first enumerator of it, in declaration order (design.md 8.3).
  bool enumeratorDescriptorsOf(const Ty* enumType, std::vector<const Ty*>& out, int depth);

  // Bounds of one evaluation: the steps it takes and the calls nested in it.
  static uint64_t& constSteps();
  static int& constCalls();
  static int& constActive();
  // What one evaluation may take, in steps (an expression or a statement run) and in values made (constMayMake):
  // a million and four million, as a constant expression (clang's -fconstexpr-steps is about a million too).
  // What a step is, a String's append costs a hundred or two of (its helpers' calls), never a byte each.
  static uint64_t& constStepBudget();
  static uint64_t& constValueBudget();
  // Why an evaluation stopped at its budget: "an evaluation of more than a million steps" (what: "steps"
  // or "values", the budget's number in words).
  static std::string constBudgetWhy(uint64_t budget, const char* what);
  // A build description's budget (runBuild): build() and describe() are one evaluation that may take 32
  // million steps and make 32 million values, the description's total, never reset at each statement of
  // theirs (until 2026-11-08 a statement of build() or describe() run at their top level started a new
  // count of a million: a build that called one function of 2,000 exclude() lines stopped, the same lines
  // written in build() itself did not; factorio-in-kpp's cLibraries took 956,516 of its million, about 3,000
  // per exclude line). At the interpreter's 0.9 million steps a second, a build file of factorio-in-kpp's
  // size (2 million steps) has sixteen times its room, and a loop that never ends stops within a minute.
  struct ConstBudget
  {
    ConstBudget(uint64_t steps, uint64_t values) : steps(constStepBudget()), values(constValueBudget())
    {
      constStepBudget() = steps;
      constValueBudget() = values;
      if (constActive()++ == 0)
      {
        constSteps() = 0;
        constValuesMade() = 0;
      }
    }
    ~ConstBudget()
    {
      --constActive();
      constStepBudget() = steps;
      constValueBudget() = values;
    }

    uint64_t steps, values;
  };

  // An expression's value at compile time under ctx, typed as C++ types it, or nullopt when it is
  // no constant the checker can evaluate.
  std::optional<ConstValue> constValue(Expr* e, const TypeContext& ctx, int depth = 0);

  // One evaluation, run by evaluate, whichever entry starts it (constValue, constInitialize): the
  // outermost one's own objects, memory and temporaries begin and end with it, memory it leaves
  // allocated is an error, and a result that points at one of its objects is no constant. One
  // nested in it is part of it.
  static int& constEvaluating();
  // The const globals' values an evaluation read (constValueOfDecl), by the definition and its
  // class's arguments: each initializer runs once per outermost evaluation, as C++ runs it once,
  // not at every read (a loop reading a table built by a function call rebuilt it per element: one
  // of the game's globals took 1.6 s so). Begin and end with the evaluation, as its memory does.
  static std::map<std::pair<Decl*, std::vector<const Ty*>>, ConstValue>& constGlobalValues();
  // The named return variables' candidates of the bodies an evaluation ran (constNamedReturn), by
  // body: cleared with the evaluation, as a compile server's next build may put another body at the
  // same address.
  static std::unordered_map<const Stmt*, VariableDecl*>& constNamedReturns();
  // The lambdas that made an evaluation's closures, where a closure's type names another one (lambdaOf): a constant's copy keeps the
  // types that the file's walk gives its lambdas (constWalkedCopy). Cleared with the evaluation, as those.
  static std::unordered_map<const Ty*, LambdaExpr*>& constClosureMakers();
  // The class and closure layouts an evaluation computed (byteLayoutOf), by type: a class nested in others' layouts
  // was computed again for each sizeof and alignof of each class around it, three to four times the work with each
  // level of nesting (spec templates/size_of_classes_nested_through_their_sizes_is_computed_once). Begin and end with
  // the evaluation, as a compile server's next build may put another type at the same address; outside one, with the
  // outermost sizeof, alignof or offsetof (ByteLayoutScope). Each with the unit and the collection that its computation's reads
  // are in (0: none): another one, a walk that the evaluation asked for, computes it for itself.
  struct KeptByteLayout
  {
    std::shared_ptr<const ByteLayout> layout;
    uint64_t unit = 0;
    uint64_t collection = 0;
  };
  static std::unordered_map<const Ty*, KeptByteLayout>& byteLayouts();
  template<class Evaluate>
  std::optional<ConstValue> constOutermost(Evaluate&& evaluate, int depth)
  {
    if (constEvaluating() > 0)
      return evaluate();
    struct Level
    {
      Level() { ++constEvaluating(); }
      ~Level() { --constEvaluating(); }
    } level;
    constStorage().clear();
    constHeap().clear();
    constAllocations().clear();
    constStatics().clear();
    constGlobalValues().clear();
    constNamedReturns().clear();
    constClosureMakers().clear();
    constAutomaticNamed() = false;
    constMadeApart() = false;
    byteLayouts().clear();
    constFailedAt() = ConstWhere{};
    std::optional<ConstValue> v;
    {
      ConstFrame heap(&constHeap());
      {
        ConstTemps temps(false);
        v = evaluate();
        if (v && constHasListArray(temps.list))
          v = constReleaseListArrays(*v, temps.list, depth);
        if (!constEndTemps(temps, depth, v.has_value()))
          v.reset();
      }
      for (const ConstAllocation& a : constAllocations())
        if (v && !a.isFreed)
        {
          if (constWhy().empty())
            constWhy() = "memory allocated at " + constWhereText(a.allocated) + " is never freed";
          v.reset();
        }
    }
    constHeap().clear();
    constAllocations().clear();
    constStatics().clear();
    constGlobalValues().clear();
    byteLayouts().clear();
    if (const Decl* local = v && constAutomaticNamed() ? constHeldAutomatic(*v) : nullptr)
    {
      if (constWhy().empty())
        constWhy() = "a pointer to " + std::string(symbols.name(static_cast<const VariableDecl*>(local)->name.last().symbol)) + " in the result, a " +
                     (local->flags & DF_ThreadLocal ? "thread_local" : "local") + " variable, whose address is no constant";
      return std::nullopt;
    }
    if (v)
      if (const ConstStorage* escaped = constHeldStorage(*v))
      {
        if (constWhy().empty())
          constWhy() = "a pointer to " + constStorageName(*escaped) + " in the result, whose lifetime ends with the evaluation";
        return std::nullopt;
      }
    if (v && v->isObject())
      v->target = nullptr; // (an object of the evaluation it was)
    return v ? std::optional<ConstValue>(constCopied(*v)) : v;
  }

  std::optional<ConstValue> constValueIn(Expr* e, const TypeContext& ctx, int depth);

  // A template parameter pack s binds that n names (`Ts` in `isFundamental<RemoveReference<Ts>>`,
  // `Ns` in `Ns * 2`), or null. A function parameter pack's name, where no walk has bound it, is looked up in locals. scope (and locals):
  // where n is written, which of the parameters of a name it names (parameterCalled); without it, the first that s binds.
  Decl* packNamedIn(Node* n, const Subst& s, int depth = 0, const LocalStack* locals = nullptr, Scope* scope = nullptr);
  // Required `this.` (design.md 23c, Q10) of a bare name lookup found as l, from scope: l unless the name carries the mark
  // (QualifiedName::requiresThis) and l is a data member, a member function or a static member of a class around the code;
  // then what the name finds outside every class around it, or l with *onlyMember set to the member when that is nothing
  // (the walk's error). The walk and the evaluator both read it. subst: the arguments of the instance that the code is in, which tell
  // what a using-declaration names in it (`using T::item;`).
  Lookup bareNameOutside(const QualifiedName& name, const Lookup& l, Scope* scope, const LocalStack* locals, const Subst* subst,
                         Decl** onlyMember = nullptr);
  // What a bare name of C++ (--this-pointer) means where a class around it declares its member of that name only further down
  // (QualifiedName::laterMembers), which lookup found as l from scope: what the class's bases and the scopes around it have.
  Lookup withoutLaterMembers(const QualifiedName& name, Lookup l, Scope* scope, const LocalStack* locals);

  struct ConstObject; // (both after ConstPlace)
  struct ConstOperand;
  // `(isFundamental<RemoveReference<Ts>> && ...)`, `(Ns + ... + 0)`, `(0 + ... + args)`: the pattern,
  // the side that names a pack ctx binds (the two binary folds parse alike), evaluated once per
  // element with the pack bound to it, and the operator run on the values in the order of the
  // expression C++ writes the fold out as, a class's or an enumeration's own operator too; the
  // built-in `&&` and `||` stop at the operand that decides. result: what and where it is that the fold gives (`(log << ... << x)`,
  // `(x, ...)`, `(x = ... = 5)`).
  std::optional<ConstValue> constFold(FoldExpr* f, const TypeContext& ctx, int depth, ConstOperand* result = nullptr);
  std::optional<ConstValue> constFoldOfAssignments(FoldExpr* f, const TypeContext& ctx, int depth, ConstOperand* result = nullptr);

  std::optional<ConstValue> constName(NameExpr* n, const TypeContext& ctx);

  // A qualified name of a class's member that the class's using-declaration names (`MatrixBase<D>::Size` with MatrixBase's
  // `using Base::Size;`, `Derived<T>::Value` with `using Base<T>::Value;`): whether it is one whose classes the arguments
  // here name, and then in out the member of the class the using-declaration's qualifier names under the arguments of the
  // instance the name's qualifier names, a specialization's where they pick one, or none where that class declares none.
  // Read so by every constant of the name, an expression's (constName) and a template argument's (templateArgument).
  bool constOfUsingDeclaredMember(const QualifiedName& name, const Lookup& l, const TypeContext& ctx, int depth, std::optional<ConstValue>& out);

  // `args...`, `forward<Args>(args)...`: a pack expansion (the parser's postfix `...`).
  static bool constIsExpansion(const Expr* e);

  // How many arguments a call writes, its pack expansions left out, and whether it has some, which give any number.
  struct ConstGiven
  {
    size_t count = 0;
    bool more = false;
  };
  static ConstGiven constGivenBy(Span<Expr*> args);

  // Whether function f takes so many: a parameter without one has a default, its declaration's or its definition's, and a parameter
  // pack, wherever it stands, takes any number.
  bool constTakes(FunctionDecl* f, const ConstGiven& given);

  // The names a pattern mentions (its NameExprs' single symbols), for the function parameter packs
  // it expands.
  static void constNamesIn(Node* n, std::vector<uint32_t>& out, int depth = 0);

  // The packs a pack expansion's pattern names (`forward<Args>(args)...`): the template parameter packs ctx binds, with the
  // types each is bound to, and the function parameter packs, bindings of the run; and how many elements each has. nullopt
  // when it names no pack, or packs of different lengths.
  struct ConstPacks
  {
    size_t count = 0;
    std::vector<std::pair<Decl*, const Ty*>> types;
    std::vector<size_t> values;
  };
  std::optional<ConstPacks> constPacksIn(Node* pattern, const TypeContext& ctx);
  // Element k of the pack that env binds at pack, as the pattern names it: a binding over the pack's.
  ConstBinding constPackElement(std::vector<ConstBinding>& env, size_t pack, size_t k);
  // Makes elementCtx, a copy of ctx, one for element k of packs: with substitution, ctx's with the template parameter packs bound
  // to that element, and with the parameter packs' elements over the run's bindings, which the caller takes off again. The type
  // of the first of those elements; null where packs has none.
  const Ty* constBindElement(const ConstPacks& packs, size_t k, const TypeContext& ctx, Subst& substitution, TypeContext& elementCtx);
  // The values a pack expansion's pattern gives (a fold's operands too): the pattern once per element, each template
  // parameter pack it names bound to that element's type and each function parameter pack to that element's value. each: is
  // given an element's value as it is evaluated (its place and category last in places and categories), and says whether to
  // go on to the next. parameters: the types of what the elements initialize (constArguments), the first one's at firstParameter.
  // first: the element begun with. given: the expansion's type, whose elements say which function each element is where the
  // pattern names one (bindExpandedAddresses).
  std::optional<std::vector<ConstValue>> constExpand(Expr* pattern, const TypeContext& ctx, int depth, std::vector<std::optional<ConstPlace>>* places = nullptr, std::vector<uint8_t>* categories = nullptr, std::vector<const Ty*>* elementTypes = nullptr, bool backwards = false, const std::function<bool(const ConstValue&)>* each = nullptr,
                                                     const std::vector<const Ty*>* parameters = nullptr,
                                                     size_t firstParameter = 0, size_t first = 0, const Ty* given = nullptr);
  // The value of pattern for element k of the packs that it names, if any, asked from outside an evaluation.
  std::optional<ConstValue> constElement(Expr* pattern, const TypeContext& ctx, size_t k);
  // Whether e names a pack ctx binds: a template parameter pack of its substitution or a parameter pack of the run
  // (a lambda's body has no substitution of its own for the packs it captured).
  bool constNamesPack(Expr* e, const TypeContext& ctx);
  // Whether a pattern chooses a function by its arguments' types (a call, a functional cast, a brace list; an operator, where
  // an element is of a class or an enumeration: operators) or holds what a walk decided of them (a conditional's type, a
  // requires-expression, the noexcept operator, a lambda's body), which its node holds for one element alone: constExpand types
  // it for each (constPatternFor).
  static bool constChoosesPerElement(Expr* pattern, bool operators);
  // Whether a template argument the caller has in effect (param: its parameter) stays for a call of f: only one f or
  // what encloses f declares (`alt(rest...)` from `handOn<Ts...>`: handOn's Ts is no pack of alt's body, and counted
  // as one the expansion had two lengths).
  static bool constCallerArgumentStays(const Decl* param, const FunctionDecl* f);
  // The names in sight of what a constant runs, for typing a part of it anew: ctx's, and over them the parameters and the locals of the
  // run (ctx.env), each with the type that the code sees it with. (What a lambda captured, by the names themselves too:
  // typeOfSignatureExpression.)
  LocalStack constNames(const TypeContext& ctx);
  // pattern typed for element k of elementPacks (ctx.subst binding them whole), with runLocals in scope, as the code
  // generator retypes it: a copy, the template's nodes untouched. Null, with a reason in constWhy, where it has no type.
  Expr* constPatternFor(Expr* pattern, const TypeContext& ctx, const LocalStack& runLocals, const std::vector<Decl*>& elementPacks, uint32_t k);

  // The types of what the arguments of a call initialize, one for each argument, a pack's elements too, where the function is known
  // before they are evaluated. Null where one is not known; none where nothing tells when a parameter is made (constOrderTells).
  using ConstParameters = std::vector<const Ty*>;
  // The values of an argument list, pack expansions expanded; false when one is no constant.
  // places (when given) gets, for each value, the place of an argument written alone. parameters: each argument's parameter is made
  // before the next argument is evaluated, as the program makes it: `take(move(text), text.size())`.
  bool constArguments(Span<Expr*> args, const TypeContext& ctx, int depth, std::vector<ConstValue>& values, std::vector<std::optional<ConstPlace>>* places = nullptr, std::vector<uint8_t>* categories = nullptr, std::vector<const Ty*>* elementTypes = nullptr,
                      const ConstParameters* parameters = nullptr);
  // Makes the parameter of type `type` that an argument initializes, where that runs code: the argument is then the prvalue that was
  // made, or where the temporary is that a reference refers to. False: no constant.
  bool constMakeParameter(const Ty* type, ConstValue& value, std::optional<ConstPlace>& place, uint8_t& category, const TypeContext& ctx, int depth);
  // What a list makes that is given for a parameter of type `type`: a class's object or an array, its parts made in the order of the
  // list's elements, with where it is that a reference refers to. None for a parameter of another type.
  std::optional<std::optional<ConstValue>> constListParameter(const Ty* type, BraceInitExpr* list, const TypeContext& ctx, int depth, ConstOperand& operand);
  // Whether an argument after the first may tell if the parameters before it are made: one that is no literal.
  static bool constOrderTells(Span<Expr*> args);
  // The types of f's parameters under the template arguments s, and those of the function f that the call c calls, `bound` being
  // the arguments of its class.
  ConstParameters constParameterTypes(FunctionDecl* f, const Subst& s, int depth);
  ConstParameters constParametersOf(const CallExpr* c, FunctionDecl* f, const Subst& bound, int depth);
  // An operand's type as overload resolution sees it before it is evaluated, a list's too (constGivenType); null where it is not told.
  const Ty* constOperandGivenType(Expr* e);
  // The operator function that the walk chose for the operands of b, args the arguments of its class and those that the operands
  // deduce; a rewritten comparison's operator== or operator<=> too, where it is written (none that is defaulted). Null where there
  // is none, or the operands' types do not tell.
  FunctionDecl* constOperatorCallee(const BinaryExpr* b, Subst& args, int depth);
  // The type of its parameter that the left or the right operand of b initializes; null for the object of a member.
  const Ty* constOperatorParameter(const BinaryExpr* b, bool right, int depth);
  // The constructor that several arguments written for an object of type t choose, before they are evaluated, with the types the
  // choice was made with. Null where none is known so (constConstruct chooses it by the values); parameters: what they initialize,
  // the elements of a constructor's InitializerList too. braced: `t{...}`.
  struct ConstChosen
  {
    FunctionDecl* constructor = nullptr;
    const Ty* inheritedFrom = nullptr;
    std::vector<const Ty*> types;
    ConstParameters parameters;
    bool members = false; // no constructor: the arguments initialize the members of a struct, one after another (design.md 30)
  };
  ConstChosen constChosenFor(const Ty* t, Span<Expr*> args, bool braced, int depth);
  // Whether the object at `at` was written since v was read from it.
  bool constChangedSince(const ConstPlace& at, const ConstValue& v);

  // A function template's own parameters bound for a call (constCall's, constMemberCall's): the
  // written arguments (given), then what the arguments' types deduce, a pack the arguments from its
  // position on, a default for one neither written nor deduced. False when one stays unbound.
  // categories: the arguments' value categories (constArguments'), which deduce a class object an
  // expansion gives as an lvalue where it is one (`forward<Args>(args)...` of an lvalue: Args a reference).
  bool constBindTemplate(FunctionDecl* f, const std::vector<const Ty*>& given, CallExpr* c, const std::vector<ConstValue>& values, const TypeContext& ctx, int depth, Subst& bound, LocalStack& params,
                         const std::vector<uint8_t>* categories = nullptr, const std::vector<const Ty*>* elementTypes = nullptr);

  // e as a walk under the arguments of ctx types it, where it depends on them and stands in code that is walked once for all
  // the instances of its template (a variable template's initializer, a concept, a requires clause, a template argument, an
  // array's bound): a copy, whose calls and operators name the functions these arguments choose. Null where it has no type
  // under them; e itself where it depends on none.
  Expr* constOfInstance(Expr* e, const TypeContext& ctx);
  // e as a walk in ctx types it now: a copy, null where it has no type there.
  Expr* constTyped(Expr* e, const TypeContext& ctx);
  // What an expression that is typed on its own is the operand of, or a constant (a template argument, a condition), whose value may leave
  // out a part of it, or a constraint, which is an error where it is no constant. A decltype makes no object of its last call's result
  // ([dcl.type.decltype] 2); neither it nor a sizeof evaluates the operand.
  enum class OperandOf : uint8_t { None, Decltype, Sizeof, Constant, Constraint };
  // The type of e, which is not evaluated, or holds what is not (of), as a walk in ctx makes it now; typed the walked copy. Null where e
  // is no expression under ctx's arguments: constWhy says why, unless it has said something before.
  const Ty* typeUnder(Expr* e, const TypeContext& ctx, OperandOf of, Node** typed = nullptr);
  // e where a walk has typed it, else a copy typed as a walk types it (e itself where that finds no type).
  Expr* constWalked(Expr* e, const TypeContext& ctx);
  // An operator's node on an operand of a class or an enumeration, where no walk decided what it calls (OperatorCall) typed
  // now. Null where it has no type.
  UnaryExpr* constDecidedOperator(UnaryExpr* e, const TypeContext& ctx);
  BinaryExpr* constDecidedOperator(BinaryExpr* e, const TypeContext& ctx);

  // A call at compile time: a type's name converting a value (`size_t(5)`, `Tag(0)`) or making an
  // object (`Point(1, 2)`), or a function run with its arguments bound (constRun).
  // returnPlace (a reference result asked for as a place, constPlaceOf): of a named function's call or a value's
  // (constCallsValue), its result the place the function returns (`return add(uses, name);` of a Deque element).
  std::optional<ConstValue> constCall(CallExpr* c, const TypeContext& ctx, int depth, std::optional<ConstPlace>* returnPlace = nullptr);

  // `layers.size()`: a member function called on an object, run with the arguments of the
  // object's class instance bound. Step 1 has no objects: a body that reads a data member makes
  // no constant (constValueOfDecl), so only what the type decides is computed (Array::size).
  std::optional<ConstValue> constMemberCall(CallExpr* c, const TypeContext& ctx, int depth, std::optional<ConstPlace>* returnPlace = nullptr);
  // The object a member function is called on, `base.f()`, `base->f()` (arrow; through: the pointer that a class's operator->
  // gave) or `(base.*f)()`: its place where the evaluation holds it (a local, a constant, a temporary), so that what the
  // function changes in it stays, else its value (none: not known). False: no constant. Evaluates base once.
  bool constCalledOn(Expr* base, bool arrow, const std::optional<ConstValue>& through, const TypeContext& ctx, int depth, std::optional<struct ConstPlace>& place,
                     std::optional<ConstValue>& held);

  // Function f's body run at compile time, its parameters bound to the arguments' values (and the
  // missing ones to their defaults) converted to the parameters' types; what it returns converted
  // to f's declared result type. A function returning void gives a value of type void.
  // ---- step 3: objects, arrays and pointers into them (design.md, "Compile-time evaluation") ----

  // ---- step 3, second part: class operators, conversions, virtual calls, references ----

  // The path from an object of class from to its base subobject of class to (`OptionalMapPosition`
  // given where a `MapPosition` is wanted: slicing), or nullopt when to is no base of from.
  std::optional<ConstPath> constBasePath(const Ty* from, const Ty* to, int depth);
  // The same of an object's class have and a class or a closure, which a class may derive from, want; nullopt for other types.
  std::optional<ConstPath> constPartPath(const Ty* have, const Ty* want, int depth);
  // `Right::x` of an object: the path to the part of the qualifier's class, moving objectType to
  // it (the empty path, objectType as it is, for no such qualifier: a base there twice needs it).
  // (throughObject: `object.Right::x`, whose class names Right before the code around does: memberQualifier)
  ConstPath constQualifierPath(const Ty*& objectType, const QualifiedName& name, const TypeContext& ctx, int depth, bool throughObject = false);

  // The candidates a class offers for a member function or operator named symbol, its own or a
  // base's, and the arguments of the class they are found in for an object of type t.
  // templates: member function templates too (their own parameters the caller's to bind).
  MemberFunctions constMembersNamed(const Ty* t, uint32_t symbol, int depth, bool templates = false);

  // The free functions named symbol that an operator on operands of these types finds: visible from ctx's scope and the
  // arguments' classes' namespaces, and friends, the hidden ones among them.
  std::vector<Entry> constFreeCandidates(uint32_t symbol, const std::vector<const Ty*>& argTypes, const TypeContext& ctx, const Lookup& friends);
  // Whether a function of the operator is declared that an operand of type t, a class or an enumeration, finds: a member, or
  // one of constFreeCandidates.
  bool constOperatorDeclared(P op, const Ty* t, const TypeContext& ctx, int depth);
  // A free function named symbol (a free operator) visible from ctx's scope and the arguments'
  // classes' namespaces, the arguments choosing among them (GlobalScope::findFree's search).
  // templates: function templates too, their arguments deduced. classArgs: where the arguments' classes have hidden
  // friends of an instance of a class template, those ranked too, and the instance's arguments for the one chosen
  // (empty for any other); without it no function is chosen there.
  FunctionDecl* constFreeFunction(uint32_t symbol, const std::vector<const Ty*>& argTypes, const TypeContext& ctx, bool templates = false, Subst* classArgs = nullptr);

  // Set when constCallPlace runs a function (constArguments: a call whose result was no place is
  // not run again for its value).
  static thread_local bool constCallPlaceRan;
  static void setCallPlaceRan(bool ran)
  {
    constCallPlaceRan = ran;
    ++placeRanWrites; // (keptCalls)
  }

  // `caller` at compile time (a `CallerLocation here = caller` default, or `caller.line()` in one, which Unreal's
  // `__builtin_LINE()` defaults convert to): the location of the call whose default argument it is, the outermost one
  // through the defaults of calls in it, as codegen has it. constCall and constMemberCall note their call
  // (constSiteCall); a default argument's evaluation, when none runs yet, notes that call and the function whose
  // default it is (constDefaultRun); a statement (a body's) runs none.
  struct ConstDefaultRun
  {
    const Decl* function;
    CallExpr* call;
    const TypeContext* ctx;
    const FunctionDecl* in; // the function the call is written in (constBodyOf)
  };
  // The function whose body the evaluation is in: a run's (constRun, a constructor's), or the one the walk checks
  // (Walker::immediateFails, a static assertion's); none in a lambda's body run (where it is written is no run's).
  static thread_local const FunctionDecl* constBodyOf;
  // A run of a function's or a constructor's body: the body, the declaration called, the arguments it runs under (its class's
  // among them) and a constructor's class; the innermost on this thread (constRunOf) and the ones around it. By them a closure
  // is known by the function that made it (noteClosureMaker).
  struct ConstRunOf
  {
    ConstRunOf(const FunctionDecl* body, FunctionDecl* called, const Subst* arguments, const Ty* classType)
      : body(body), called(called), arguments(arguments), classType(classType)
    {
      constRunOf = this;
    }
    ~ConstRunOf() { constRunOf = outer; }

    const FunctionDecl* body;
    FunctionDecl* called;
    const Subst* arguments;
    const Ty* classType;
    const ConstRunOf* outer = constRunOf;
  };
  static thread_local const ConstRunOf* constRunOf;
  // The walk this thread is in, the innermost (the Walker's constructor and destructor; null outside any): an instance's copy a
  // constant evaluation of the checker runs is that walk's to count (ranInChecker, Walker::constAsker).
  struct Walker;
  static thread_local Walker* walkOnStack;
  // An instance's copy (a function's, a generic lambda's for a call) that a constant evaluation of the checker runs (no code
  // generator's hooks: ranBody): its errors count where an error of the walk that asked would (constRanPlain, constRanIn), as
  // C++ instantiates a function a constant expression calls ([temp.inst] 8), until 2026-12-01 nowhere:
  // `static_assert(narrowed<i32>(5) == 5);` built silently, the instance's `i8 s{y};` unreported.
  void ranInChecker(const void* copy);
  // Whether this thread noted what lately with each of the lists asked (ranOutside, readByEnumerations, readByLayouts), which only
  // grow; if not, it is taken as noted: the caller does.
  bool notedOutside(const Node* what, bool outside, bool layout);
  static thread_local CallExpr* constSiteCall;
  static thread_local const TypeContext* constSiteCtx;
  static thread_local const ConstDefaultRun* constDefaultRun;
  // The CallerLocation of the default run's call; none where that call is of another function (a construction's
  // default, whose call is no CallExpr noted) or outside any function, never another call's location.
  std::optional<ConstValue> constCallerLocation(CallerExpr* e);

  // Set right before constRun runs a member function named with its class (`A::f()`,
  // `super::update()`, `object.A::f()`): that function, no virtual call ([class.virtual] 16), which
  // constRun reads and clears first.
  static bool& constQualifiedCall();

  // A member function returning a reference, run on the object at self for the place its result
  // designates (`result[i]` through operator[], `front()`): `this` refers to self, so that the place
  // is in the caller's object (a write through it reaches the object); nullopt for a result that
  // is no part of it.
  // ran: set to the call's value when its result is no place the run holds.
  // callType: the call's type as the walk gave it, which says what a `decltype(auto)` result is.
  std::optional<ConstPlace> constCallPlace(FunctionDecl* f, const Subst& subst, const std::vector<ConstValue>& args, const ConstPlace& self, int depth, const std::vector<std::optional<ConstPlace>>* places = nullptr, const std::vector<uint8_t>* categories = nullptr, std::optional<ConstValue>* ran = nullptr, const Ty* callType = nullptr);

  // The member function of an object's class named symbol that a call with these arguments runs
  // for a place: one taking that many arguments, the non-const one where the object may be written.
  // Of several that take that many arguments: the one the walk chose (preferred), else the one the
  // arguments' types choose (argTypes, each known), else one of a pair that differs only in being
  // const; never one picked by the count alone (`config(StringView, i32)` beside
  // `config(StringView, bool)`).
  FunctionDecl* constPlaceMember(const Ty* t, uint32_t symbol, const ConstGiven& args, bool writable, Subst& subst, int depth, Decl* preferred = nullptr,
                                 const std::vector<const Ty*>* argTypes = nullptr);

  // A call the evaluator cannot run, the reason kept (why): the function has no body it sees (a C
  // function: `printf`, `puts`; one declared and defined nowhere in the program).
  std::optional<ConstValue> constNoBody(FunctionDecl* f);
  // A call of an SSE operation (an _mm_ name), which the code generator builds by its name: no constant, the reason kept.
  std::optional<ConstValue> constSseOperation(std::string_view name);
  // Whether a function's body is one the evaluator runs: a block, or a function-try-block's try.
  static bool constRunnableBody(const Stmt* body) { return body && (body->kind == NodeKind::BlockStmt || body->kind == NodeKind::TryStmt); }

  // The declaration whose body a call of f runs: f, or its definition, a member's outside the class (`Rectangle::Rectangle(int
  // x, ...)` after the class) and a free function's after a declaration of it; null when none has a body the evaluator sees
  // (a C function, a declaration defined in no kpp source). Of a function that explicit specializations alone define, one of
  // them: that there is one. Which one a call runs its arguments tell (constInstanceBody).
  FunctionDecl* constDefinition(FunctionDecl* f);
  // The names of the template parameters that f's definition def writes after its declaration, which may be others than the
  // declaration's (`template<typename W> constexpr W Box<W>::get() const { return W(sizeof(W)); }` of a Box<V>): added to
  // the context def's body runs in, bound to the arguments of the declaration's (locals and arguments hold them).
  void constNameDefinitionParameters(FunctionDecl* f, FunctionDecl* def, TypeContext& fctx, std::optional<LocalStack>& locals, Subst& arguments);
  // The names that the body of an explicit specialization sees, run for a call of its template: those around it, none of the
  // template's own (its parameters, whose names may be a type's of the program there).
  void constNamesOfSpecialization(FunctionDecl* spec, TypeContext& fctx, std::optional<LocalStack>& locals);

  // A function chosen for an object (or for none): run with these arguments, `this` the object.
  std::optional<ConstValue> constCallOn(FunctionDecl* f, const Subst& subst, const std::vector<ConstValue>& args, std::optional<ConstValue>* self, int depth, const ConstPlace* selfPlace = nullptr, const std::vector<std::optional<ConstPlace>>* places = nullptr, const std::vector<uint8_t>* categories = nullptr, std::optional<ConstPlace>* returnPlace = nullptr);

  // Whether an object of class t has a virtual function, its own or a base's.
  bool constPolymorphic(const Ty* t, int depth = 0);
  // Whether the object e names is of e's class itself, whose virtual functions its type alone tells, and no base's part of another
  // class's object: a variable, a data member or an array's element that is no reference, or a prvalue.
  bool constWholeObject(Expr* e, const TypeContext& ctx);
  // The value of an object that holds nothing, an empty class's or a lambda's without captures, whatever made it: a copy of it and a
  // call on it read nothing, so it need be no constant itself ([expr.const] 5.9, 5.13). None for any other class.
  std::optional<ConstValue> constStateless(const Ty* t, int depth);
  // The object that e names, unset with its type: one of a class or a closure that the run holds no value of (`tool(4)` of `Tool
  // tool;`), whose functions run as long as they read nothing of it.
  std::optional<ConstValue> constUnread(Expr* e, const TypeContext& ctx, const std::optional<ConstPlace>& place);
  // Whether a call of f, a member of its class under subst, is a virtual call: f is virtual there (virtualIn).
  bool constCallsVirtual(FunctionDecl* f, const Subst* subst);
  // Whether f runs on an object whose own class is not known, a base's part (ConstValue::basePart) or none at all: what f's class
  // alone decides (`numbers.size()` of a run-time Array), so no virtual function, the reason kept (constWhy).
  bool constRunsOnUnknown(FunctionDecl* f, const Subst* subst);
  // Where the object e names stands, held by the run or a variable of static storage's: e evaluated again, where that has no side
  // effect.
  std::optional<ConstPlace> constObjectPlace(Expr* e, const TypeContext& ctx, int depth);
  // Where the object v is the value of stands, told by v (ConstValue::target), while it lives.
  std::optional<ConstPlace> constReferredPlace(const ConstValue& v, int depth);
  // `static_cast<Thing&>(base)`: the object of the reference's class that the object at base is a part of; none where it is
  // no part of one.
  std::optional<ConstPlace> constDerivedPlace(const ConstPlace& base, const Ty* reference, int depth);

  // Whether a value is true in a condition (`if (count)`, `!*this`): an object's conversion to bool
  // (or to an arithmetic type), explicit or not, its own or a base's.
  std::optional<bool> constTruth(const ConstObject& o, int depth);
  // The same of v, an operator's result.
  std::optional<bool> constTruth(const ConstValue& v, int depth);
  // The condition e, also outside of any evaluation.
  std::optional<bool> constTruthOf(Expr* e, const TypeContext& ctx, int depth);
  // The condition of the conditional c, evaluated once. held: what it gave as the conversion to bool left it, which the
  // HeldExprs of `a ?: b` and `a?->b` name: there an object is where it is, a prvalue a temporary of the full expression.
  std::optional<bool> constConditionOf(ConditionalExpr* c, const TypeContext& ctx, int depth, ConstObject& held);
  // Where e's value v is that a conversion function converts next (`i32(wrapper())`, `if (wrapper())`) when e is a prvalue of
  // a class whose destructor runs code: a temporary, destroyed with the full expression. None: no such temporary.
  std::optional<ConstPlace> constTemporary(Expr* e, const std::optional<ConstValue>& v);
  // The value of a reference to what `operand` evaluated to (`static_cast<T&&>(make())`): of one that keeps pointers to its own
  // parts, where it stands to the full expression's end, which a copy's pointers still name.
  ConstValue constNamedValue(Expr* operand, const ConstValue& v);
  // The object o of a class converted to the scalar type t (`i32 x = result;`, an argument, a return, a condition), or, for no
  // t, to the integer or enumeration that a switch on it takes: by the conversion function that overload resolution chooses for
  // it (GlobalScope::Impl::conversionFunctions), as code generation calls it, run on the object where it is, so that what it
  // changes there stays changed, and its result converted to t. explicitCast: in a direct-initialization, `u8(token)`,
  // `i32 x{token}`, which takes an explicit one too; contextualBool: in a condition, which takes an explicit one to bool.
  // asReturned: its result as it is, of the function's own type.
  std::optional<ConstValue> constScalarFrom(const ConstObject& o, const Ty* t, int depth, bool explicitCast = false, bool contextualBool = false,
                                            bool asReturned = false);
  // What an object of a class gives a converted constant expression of the scalar type t ([expr.const] 10): the result of its conversion
  // function, of that function's type, so that whoever converts it to t sees whether it narrows.
  std::optional<ConstValue> constConversionOf(const ConstValue& object, const Ty* t, int depth, bool direct = false);
  // Whether e may give an object of a class: the walk typed it so, or, in code that is typed for each instance, not at all.
  bool constMayBeObject(Expr* e);
  // What e gives, evaluated once: an object of a class as constGivenObject gives it, else e's value alone.
  std::optional<ConstObject> constGiven(Expr* e, const TypeContext& ctx, int depth);
  // The object v that e gave, evaluated already: what overload resolution sees it as, and where it is.
  ConstObject constObjectGiven(Expr* e, const ConstValue& v, const TypeContext& ctx, int depth);
  // The operand v of an operator, as o says it was given, for a conversion function to take; e: its expression, where it has one.
  ConstObject constOperandObject(const ConstValue& v, const ConstOperand* o, Expr* e = nullptr);
  // The scalar types that the built-in operator op converts its operands of the types l and r to, as code generation takes them:
  // the one that an operand's class converts to, else the best built-in candidate's. None where no built-in operator takes them,
  // and for the == that a struct or a defaulted <=> implies.
  std::pair<const Ty*, const Ty*> constBuiltinTypes(P op, const Ty* l, const Ty* r, int depth);
  // An explicit conversion's value (`u8(token)`, `(u8)token`, `static_cast<u8>(token)`, `UnderlyingType<E>(value)`): a class
  // object's to a scalar type by its conversion function, else constConverted's; what e makes otherwise is a temporary of the
  // full expression.
  std::optional<ConstValue> constCastOf(Expr* e, const Ty* t, const TypeContext& ctx, int depth);
  // The same of what `T(...)` is written with: an expression; none, a zero; an expansion, `T(args...)`, the one element's value or,
  // where it has none, the zero. (Until 2026-12-22 an expansion was no constant.)
  std::optional<ConstValue> constCastOf(Span<Expr*> args, const Ty* t, const TypeContext& ctx, int depth);
  // The value of the scalar type t that init, an expression or a list of one, initializes from an object of a class (direct:
  // `i32 x(token);`, `i32 x{token};`). The outer nullopt: init is of no class, and nothing was evaluated.
  std::optional<std::optional<ConstValue>> constScalarInit(const Ty* t, Expr* init, bool direct, const TypeContext& ctx, int depth);
  // The pointer that an object of a class, the operand of the built-in `*` or of the built-in subscript, converts to.
  std::optional<ConstValue> constPointerOf(const ConstObject& o, bool subscript, int depth);
  // The value of e as an index (`list[scoped]`): an object's by its conversion to an integer, as subscriptIndex converts it.
  std::optional<ConstValue> constIndexValue(Expr* e, const TypeContext& ctx, int depth);

  // Whether the operator of a class is `= default` (`operator<=>`, `operator==`).
  static bool constDefaulted(FunctionDecl* f) { return f && (f->flags & DF_Default) && !f->body; }

  // The free operator that takes the operands better than member, the operator found for a class that inherits it (args: a
  // friend's class arguments), null where none does: the member is called.
  FunctionDecl* constFreeBeatingInherited(P op, FunctionDecl* member, const Subst& memberSubst, const std::vector<const Ty*>& operandTypes, const TypeContext& ctx,
                                          Subst& args);

  // The free operator called on a class operand whose class has no operator that takes it (member null), or inherits member, the
  // operator found for it: what running it on operands (at: what and where they are) gives, nullopt within for no
  // constant. nullopt: the member is called. The operators whose member is found alone, `-d`, `*d`, `++d`, `d += 1`; the
  // binary ones are ranked in constBinaryValues. result: as constCallOperator's.
  std::optional<std::optional<ConstValue>> constFreeOverInherited(P op, FunctionDecl* member, const Subst& memberSubst, const std::vector<const Ty*>& operandTypes,
                                                                  const std::vector<ConstValue>& operands, const std::vector<ConstOperand>& at,
                                                                  const TypeContext& ctx, int depth, ConstOperand* result = nullptr);
  // The function of u's operator (`*`, `-`, `+`, `~`, `!`) for v, an object of a class, run on it where it is (operand): what
  // it gives, nullopt within for no constant. nullopt: there is none. result: as constCallOperator's.
  std::optional<std::optional<ConstValue>> constUnaryOperator(UnaryExpr* u, P op, const ConstValue& v, const ConstOperand& operand, const TypeContext& ctx,
                                                              int depth, ConstOperand* result = nullptr);

  // Whether node, an operator's, may call a free operator function: the walk chose one, or decided nothing.
  template<class E>
  static bool constMayCallFree(const E* node) { return node->call == OperatorCall::Undecided || (node->call == OperatorCall::Function && !node->calleeMember); }

  // An operator a class declares for op, or `= default` (a defaulted `<=>` implies `==`). templates:
  // operator templates too (Less<void>'s operator()), their own parameters the caller's to bind.
  // object: the object as overload resolution takes it (constObjectOf), for `&` beside `&&`; null: t, its category not known.
  // userDefined: whether an argument may convert by a constructor or a conversion function (chooseAmong).
  FunctionDecl* constClassOperator(const Ty* t, P op, const std::vector<const Ty*>& argTypes, Subst& subst, int depth, bool templates = false, const Ty* object = nullptr,
                                   bool userDefined = true);
  // The object e of a class's operator function: an lvalue T& (const as it was typed or where it is reached), anything else T&&.
  const Ty* constObjectOf(Expr* e, const ConstValue& v, const std::optional<struct ConstPlace>& place = std::nullopt);

  // The operands a and b as defaulted comparison f takes them, two objects of its class (subst: that one's arguments): of an
  // object of a class that inherits f the base's part alone, and of another value the object it converts to. False where one
  // is none. Until 2026-12-22 the whole objects were compared: two of a class derived from f's, equal by f, whose own
  // members differ were unequal in a constant, silently.
  bool constComparedAs(FunctionDecl* f, const Subst& subst, struct ConstObject& a, struct ConstObject& b, int depth);

  // `l == r` of two objects of one class, two const ones unless changeable, compared member by member (a defaulted `==`, the
  // one a defaulted `<=>` implies, a struct's implicit one): bases, then members, up to the first that differs.
  std::optional<bool> constMemberwiseEqual(const struct ConstObject& l, const struct ConstObject& r, bool changeable, const TypeContext& ctx, int depth);

  // `l <=> r` of them by the defaulted `<=>` by (of a class with the arguments classArgs): the first part that differs decides, as
  // -1, 0 or 1, or 2 where it is unordered (a NaN).
  std::optional<int> constMemberwiseOrder(const struct ConstObject& l, const struct ConstObject& r, FunctionDecl* by, const Subst& classArgs, const TypeContext& ctx, int depth);

  // `x == y` and `x <=> y` of two parts of type t of objects of class of, two const ones unless changeable, by what
  // GlobalScope::partComparison chooses.
  std::optional<bool> constPartsEqual(const struct ConstObject& x, const struct ConstObject& y, const Ty* t, ClassDecl* of, bool changeable, const TypeContext& ctx, int depth);
  std::optional<int> constPartsOrder(const struct ConstObject& x, const struct ConstObject& y, const Ty* t, ClassDecl* of, bool changeable, FunctionDecl* by, const Subst& classArgs,
                                     const TypeContext& ctx, int depth);
  // `x op y` of two such parts, where c has it that a written function compares them (under its class's arguments args) or the
  // built-in operator what they convert to: its value, of == and < a bool, of <=> the order that it gives.
  std::optional<ConstValue> constPartsCompared(P op, const struct ConstObject& x, const struct ConstObject& y, const GlobalScope::PartComparison& c, Subst args,
                                               const TypeContext& ctx, int depth);
  // Part i, of type t, of an object that is compared.
  struct ConstObject constComparedPart(const struct ConstObject& o, size_t i, const Ty* t);
  // Calls each(x, y, t, changeable) for the bases and members of l and r, two objects of the class that layout is of, and stops
  // where it gives false. False: they are no two such objects.
  template<class Each>
  bool constForComparedParts(const struct ConstObject& l, const struct ConstObject& r, bool changeable, int depth, const Each& each);
  // The order of two scalars, as `<=>` gives it: -1, 0 or 1, and 2 (unordered) where one is a NaN.
  std::optional<int> constScalarOrder(const ConstValue& l, const ConstValue& r);

  // An operator applied to values at least one of which is an object or a pointer: pointer
  // arithmetic; a class's member operator, a free one, or what C++20 rewrites (`a != b` as `!(a
  // == b)`, `b == a` reversed, `<` and the others by a defaulted `<=>`, `==` by memberwise
  // comparison where `=` default).
  // What a call of f gives, with its class's arguments and its own in subst: the result as declared, or as f's body deduces
  // it (`decltype(auto) operator*()`); null where it is not known.
  const Ty* constResultType(FunctionDecl* f, const Subst& subst);
  // f's result type as it is written, a conversion function's (`operator i8() const`) the one its name gives; null: none.
  const Ty* constWrittenResult(FunctionDecl* f, const TypeContext& ctx, int depth);
  // An operator function called (constCallOn), and in result what its call is: a value (`T operator+(T, T)`), or an lvalue or
  // an xvalue and where the reference it returns refers to, which is not always the left operand (`T& operator+=(T& a, T b)`);
  // no place where the run holds none.
  std::optional<ConstValue> constCallOperator(FunctionDecl* f, const Subst& subst, const std::vector<ConstValue>& args, std::optional<ConstValue>* self, int depth,
                                              const struct ConstPlace* selfPlace, const std::vector<std::optional<ConstPlace>>* places,
                                              const std::vector<uint8_t>* categories, ConstOperand* result);

  // A chain of binary operators (`1 + 1 + ... + 0`, `out << a << b`), evaluated down the left
  // operands in a loop, not nested once per term. An operator returning a reference (String's
  // `<<`) refers to an object: the next operator runs on that object, never on a copy, and place
  // (when asked for) is where the last one's result refers to.
  std::optional<ConstValue> constBinaryChain(BinaryExpr* e, const TypeContext& ctx, int depth, std::optional<ConstPlace>* place = nullptr);

  // node: the expression evaluated, whose operator function the checker recorded (design.md 24), or null. One without
  // operands is a fold's step, on operands that no walk saw as one expression.
  std::optional<ConstValue> constBinaryValues(P op, const ConstValue& l, const ConstValue& r, const TypeContext& ctx, int depth, const ConstOperand* lo = nullptr, const ConstOperand* ro = nullptr, ConstOperand* result = nullptr, const BinaryExpr* node = nullptr);

  // The path from an object of class t to its part of the class f is a member of, the instance whose arguments subst binds (of
  // several bases of one template, that one: `struct Rank<N> : Rank<N - 1>`), empty where t is that class; nullopt when t has none.
  std::optional<ConstPath> constSelfPart(FunctionDecl* f, const Subst* subst, const Ty* t);
  // The object a pointer points at: where the run holds it, or a variable of static storage (or a part of one); nullopt for another.
  std::optional<ConstPlace> constPointeePlace(const ConstValue& p, int depth);
  // The function a virtual call of f on the object at `at` runs in its place ([class.virtual] 2): the override in the most derived of
  // the classes the object's part of f's class lies in, with that class's arguments and its part of the object; nullopt when that is
  // f itself. (A function of f's name and parameters in a class beside those overrides another base's.) unknown: set where the run
  // holds that object as a base's part of one it does not know (constRunsOnUnknown), so that no function may run.
  struct ConstOverride;
  std::optional<ConstOverride> constOverride(FunctionDecl* f, const Subst* subst, const ConstPlace& at, int depth, bool& unknown);
  // The object a virtual call on the object at place runs on: the most-derived object that one is
  // a base part of (`const A* a = &b; a->f()` is b's), the place with its trailing base steps left
  // out, short of an object a destructor runs on (a base's destructor's calls are its own class's,
  // [class.cdtor] 4). constDyingPlaces: the places of the destructors running now. followed: false where a step leads through a
  // value no layout describes, the place as it is.
  ConstPlace constDynamicPlace(const ConstPlace& place, int depth, bool* followed = nullptr);

  // `dynamic_cast<T*>(p)` ([expr.dynamic.cast]): the complete object p points at (its
  // most-derived one, constDynamicPlace) when it is a T, else its part of class T when T is a base
  // of it, else the null pointer; `dynamic_cast<void*>(p)` the complete object. A reference's is
  // its place (constPlaceOf), and no constant where the pointer's would be null (C++ throws
  // bad_cast). A pointer to no object of the run is cast as a static_cast is (constCastValue).
  std::optional<ConstValue> constDynamicCast(NamedCastExpr* c, const TypeContext& ctx, int depth);

  // The part of the complete object at whole (a dynamic_cast's target) of class want: whole itself,
  // or its base part; nullopt when the object has none.
  std::optional<ConstPlace> constDynamicPart(ConstPlace whole, const Ty* want, int depth);
  static std::vector<ConstPlace>& constDyingPlaces();
  // The base of t that cls declares (t itself, path empty), the path to it in t's parts appended.
  const Ty* constBaseDeclaring(const Ty* t, const Decl* cls, ConstPath& path, int depth);


  // The binding a member function or constructor runs with as `this`: the object it works on.
  static constexpr uint32_t constThisSymbol = 0xFFFFFFFEu;
  // The binding of a structured binding declaration's hidden object (`auto [a, b] = e;`), which
  // its names refer into (constBindNames); ConstBinding::hiddenOf says whose.
  static constexpr uint32_t constHiddenSymbol = 0xFFFFFFFCu;

  // Values made by one evaluation (objects' parts, arrays' elements): bounded like its steps.
  static uint64_t& constValuesMade();
  bool constMayMake(size_t n);

  // The parts of a class's objects as the interpreter holds them: its bases, then its non-static
  // data members in declaration order (a bit field one of its own), with their types under the
  // class's arguments.
  struct ConstClassLayout
  {
    ClassDecl* decl = nullptr;
    Subst subst;
    std::vector<const Ty*> bases;
    std::vector<VariableDecl*> fields;
    std::vector<const Ty*> fieldTypes;
    std::vector<uint8_t> fieldBits; // a bit field's width, 0 for a whole member
    std::vector<FunctionDecl*> constructors;
    bool ok = false;
    bool declaresVirtual = false; // a member function of the class itself is virtual (constPolymorphic)
    bool readsItself = false;     // a default member initializer names `this` (ConstParts)
    // A member is an anonymous struct or union: its field is null, its type that class's, its
    // members reached through it (constFieldPath). No aggregate initialization goes through one.
    bool anonymous = false;
    std::vector<CollectedUse> uses; // what computing it read (a recording build's): replayed to each asker
    Nesting needed;                 // how much deeper computing it nested (CachedEvaluation)
  };

  // A field no initializer of an aggregate names: an unnamed bit field (`int : 0;`), padding.
  static bool constUnnamedField(const ConstClassLayout& layout, size_t i) { return !layout.fields[i] || layout.fields[i]->name.empty(); }

  // `using Vector2::Vector2;`: a class with a base's constructors (no aggregate, C++20).
  static bool constInheritsConstructors(const ConstClassLayout& layout);

  // An integer stored in a bit field of the given width: its low bits, read back sign-extended for
  // a signed field type (an enumeration's by its underlying type), as the generated code reads it.
  ConstValue constFitBits(ConstValue v, const Ty* fieldType, unsigned bits);

  // The parts of an object of a class with this layout, each bit field's part fitted to its width.
  void constFitBitFields(const ConstClassLayout& layout, std::vector<ConstValue>& parts);
  // Each class's layout made once (constLayoutOf), by its type: 64 shards by address, each read under a shared lock (the code
  // generator's threads ask for the same layouts at once, and queued on one mutex).
  struct ConstLayoutShard
  {
    std::shared_mutex mutex;
    std::unordered_map<const Ty*, std::shared_ptr<ConstClassLayout>> layouts;
  };
  ConstLayoutShard constLayouts[64];
  ConstLayoutShard& constLayoutShardOf(const Ty* t)
  {
    return constLayouts[(uint64_t(reinterpret_cast<uintptr_t>(t)) >> 4) * 0x9E3779B97F4A7C15ull >> 58];
  }
  // A thread's last answers of constLayoutOf, in front of the shards, whose lock the evaluator took at every step into an
  // object. A layout the shards hold is its type's until forgetCachedAnswers, which nothing runs beside: that, and another
  // resolver (whose types may have these addresses), makes a new number.
  struct KnownConstLayout
  {
    uint64_t number = 0;
    const Ty* type = nullptr;
    const ConstClassLayout* layout = nullptr;
  };
  static inline std::atomic<uint64_t> constLayoutNumbers{0};
  uint64_t constLayoutsNumber = ++constLayoutNumbers;
  std::mutex constLayoutsMutex; // (uncachedConstLayouts)
  // Layouts computed through a cut from outside (CachedEvaluation::cutFromOutside): their asker's, kept alive, kept by no type.
  std::vector<std::shared_ptr<ConstClassLayout>> uncachedConstLayouts;
  const ConstClassLayout* constLayoutOf(const Ty* t, int depth);

  // An answer of the evaluator's about a class that it asks at each copy, assignment or read of a variable (constCopyRunsCode,
  // constHasConstructorTemplate, constAssignRunsCode, constHoldsMutable), kept by the class as constLayoutOf's layouts are: with
  // what computing it read, which each asker is given, until an edit changes that (forgetCachedAnswers).
  struct ConstAnswer
  {
    bool value;
    Nesting needed; // how much deeper computing it nested (CachedEvaluation)
    std::vector<CollectedUse> uses;
  };
  struct ConstAnswerShard
  {
    std::shared_mutex mutex;
    std::unordered_map<const Ty*, ConstAnswer> answers;
  };
  struct ConstAnswers
  {
    ConstAnswerShard shards[16];
  };
  ConstAnswers copyRunsCode, hasConstructorTemplate, assignRunsCode, declaresOtherAssignment, holdsMutable;
  // A thread's last ones in front of the shards (KnownConstLayout).
  struct KnownConstAnswer
  {
    uint64_t number = 0;
    const ConstAnswers* of = nullptr;
    const Ty* type = nullptr;
    const ConstAnswer* answer = nullptr;
  };
  // The answer of `of` about t, computed where it is not kept. True, and not kept, where compute does not know it or an
  // evaluation's bounds stop it: the constructor or the operator is looked for then.
  bool constAnswer(ConstAnswers& of, const Ty* t, const std::function<std::optional<bool>()>& compute);

  // The parts to follow from an object of class t to its data member field (through the bases it
  // is declared in), or nullopt.
  std::optional<ConstPath> constFieldPath(const Ty* t, Decl* field, int depth);
  // The path from an object of class t to the data member a pointer to member names, in its part of the class the pointer names it of.
  std::optional<ConstPath> constFieldPath(const Ty* t, const ConstTarget& member);
  // constFieldPath to the field that its name in an object of class t is: where two bases of t have one, instances of its class
  // template, the one that a using-declaration names (memberInstance); t is then that instance and through ends with the path to it.
  std::optional<ConstPath> constNamedField(const Ty*& t, Decl* field, ConstPath& through);

  // The value at path inside v, or nullopt when a part on the way is no object or is unset.
  std::optional<ConstValue> constPart(const ConstValue& v, const ConstPath& path);
  // The part of the object v at index, an object of its own where that is a base's (ConstValue::basePart).
  ConstValue constPartAt(const ConstValue& v, size_t index);
  // The base's part of v at path as a new object: `Shape shape = square;` (slicing).
  std::optional<ConstValue> constSliced(const ConstValue& v, const ConstPath& path);

  // v with the part at path replaced by part: new parts along the path, the rest shared. Parts no
  // other value shares (the binding's own) are written in place: an element written into a long
  // array costs no copy of the array.
  static bool constSetPart(ConstValue& v, const ConstPath& path, size_t from, const ConstValue& part);

  // The type an argument of this value has, for choosing a constructor or an operator.
  const Ty* constTypeOfValue(const ConstValue& v);

  // A string literal's bytes (adjacent ones joined, escapes decoded), read from the file it is in
  // (or `in`); false when its tokens are not at hand.
  bool literalBytes(LiteralExpr* l, const ParsedFile* in, std::string& bytes);

  // A string literal (adjacent ones joined) as an array of its chars and a terminating zero.
  std::optional<ConstValue> constString(LiteralExpr* l, const TypeContext& ctx);
  // The text's array of chars with the null, as a string literal of it is one.
  std::optional<ConstValue> constChars(std::string_view text);

  // An object of type t, initialized empty: value-initialization (zero: scalars zero, `T{}`, an
  // aggregate's missing elements) or default-initialization (a scalar unset, `T x;`), a class's
  // members from their default member initializers either way, and its default constructor
  // run when it has a user-provided one. target: where the object lives (a local's binding), the
  // constructor run there, its `this` that place (constRunConstructor). defaulted: t's `= default` constructor is what makes
  // it, chosen already, so its members alone are made.
  std::optional<ConstValue> constEmpty(const Ty* t, bool zero, int depth, const ConstPlace* target = nullptr, bool defaulted = false);

  // A field's value where no initializer of the object's names it: its default member
  // initializer, under the class's arguments, else empty.
  std::optional<ConstValue> constFieldDefault(const ConstClassLayout& layout, size_t i, bool zero, int depth);
  // Whether field i of layout is a typed union's tag or its alternatives' storage, the anonymous union that they are the members
  // of; not a data member of its own.
  static bool constHoldsAlternative(const ConstClassLayout& layout, size_t i);
  // Of a typed union made without a value, its tag (field i) or its alternatives' storage: it holds the first one,
  // default-constructed (design.md 8.5).
  std::optional<ConstValue> constFirstAlternative(const ConstClassLayout& layout, size_t i, bool zero, int depth);
  // What the initializer of f, a data member of layout's class, names without a scope: the class's template parameters, and of
  // a class that a function's body declares what the function declares around it, its template parameters too.
  LocalStack constFieldNames(const ConstClassLayout& layout, VariableDecl* f);
  // The same with `this` the object being made at self, whose parts made before it a default
  // member initializer reads (`int b = a + 1;`); one not made yet is unset, no constant.
  std::optional<ConstValue> constFieldDefaultOn(const ConstClassLayout& layout, size_t i, bool zero, const ConstPlace& self, int depth);
  // A class object without a constructor to run made where it is, part by part, `this` while it is:
  // what constEmpty does when a default member initializer reads a member before it. The base number `made` is what `make`
  // gives where it stands.
  std::optional<ConstValue> constEmptyInPlace(const Ty* t, const ConstClassLayout& layout, bool zero, int depth, const ConstPlace* target, size_t made = SIZE_MAX,
                                              const std::function<std::optional<ConstValue>(const ConstPlace&)>* make = nullptr);
  // What a part of type t that no initializer names holds after its turn: where its default-initialization (made) does nothing,
  // what something before its turn wrote into it (held, `Early() : ready(this.setUp()) {}`), as at run time
  // (codegen::Emitter::zeroUninitialized).
  ConstValue constKeepWritten(const Ty* t, const ConstValue& made, const ConstValue* held, int depth);
  // Whether default-initializing an object of type t does nothing: a scalar, a class without a default constructor written for
  // it and without a default member initializer whose parts are all such, an array of one of them.
  bool constLeftAlone(const Ty* t, int depth);
  // Whether a default constructor of the class is written for it (one that `= default` makes is not).
  static bool constWritesDefaultConstructor(const ConstClassLayout& layout);
  // The value that stands at place; null where there is none yet.
  static const ConstValue* constHeldAt(const ConstPlace& place);

  // The value an initializer gives an object of type t: a brace list (an aggregate's elements, a
  // constructor's arguments), an expression converted to t (a converting constructor for a
  // class, the array of a string literal for a char array, a scalar's conversions).
  struct ConstBound;
  // Whether copying an object of class t (or an array of them) runs code: a copy or move constructor
  // that is not trivial (a user-provided one, a member's or a base's), or a constructor template that takes the object
  // better. Otherwise a copy is the value.
  bool constCopyRunsCode(const Ty* t);
  // Whether class t declares a constructor template, which may take an object of t better than its copy and move constructors.
  bool constHasConstructorTemplate(const Ty* t);

  // Whether an object of type t may hold a mutable or volatile member: of its own, a base's, a member's, an element's, a captured
  // copy's, or of an object that a reference member refers to, whose value its part holds.
  bool constHoldsMutable(const Ty* t);
  // The value v that a variable was initialized with as a constant expression reads it: the program may have written a mutable
  // member of a const object since, and reads a volatile one where it runs, so its part is ConstValue::changeable ([expr.const]
  // 5.9). None where the initializer copied such a part of another object, which the program does when it gets there; a
  // reference (reference) names that object.
  std::optional<ConstValue> asRead(std::optional<ConstValue> v, bool reference, int depth);
  ConstValue constAsRead(const ConstValue& v, int depth);
  // A part of an object's value: changes, its type where it is a mutable or volatile member; refers, whether it is the value of
  // an object that a reference member or a capture by reference refers to.
  struct ConstPartOf
  {
    const Ty* changes = nullptr;
    bool refers = false;
  };
  std::vector<ConstPartOf> constPartsOf(const Ty* t, size_t count, int depth);
  // The first changeable part of v, if any, but for the objects that it refers to.
  const ConstValue* constChangeablePart(const ConstValue& v, int depth = 0);
  // The value that a variable's data is written from: none where it holds such a part.
  std::optional<ConstValue> withoutChangeable(std::optional<ConstValue> value);
  // The reason why an evaluation has no value that would use ("read", "copy") such a part, or a volatile object, of type type.
  static void refuseChangeable(const char* use, const Ty* type);

  // The class of an object's value, or its closure type; null for any other value (an array, a brace list, a number).
  const Ty* constObjectClass(const ConstValue& v);
  // e's type as overload resolution sees it (argumentType), where the walk typed it for each instance of the code alike; else null.
  const Ty* constGivenType(Expr* e);
  // The type by which overload resolution sees o: as written, else by its value category and by whether it is const where it
  // is. Where that is not known, the type of a const object, and beside it the other one's (else null).
  std::pair<const Ty*, const Ty*> constGivenTypes(const ConstObject& o);
  // What makes an object of class t of o, or what a reference t to a class is bound to for it (GlobalScope::objectFrom,
  // referenceFrom), and in o.type the type it is chosen by. nullopt where that type is not known and another would choose another.
  std::optional<GlobalScope::ObjectFrom> constObjectFrom(const Ty* t, ConstObject& o, bool copyInit);
  // An object of class t (or a closure of type t) made of o as the program makes it: the prvalue itself, else by the constructor
  // chosen, the copy and the move constructor among them, given o where it is, or by its conversion function. copyInit: a
  // copy-initialization's (GlobalScope::objectFrom). target: where the object lives. The outer nullopt: nothing takes o; the
  // inner one: no constant.
  std::optional<std::optional<ConstValue>> constMakeFrom(const Ty* t, const ConstObject& o, bool copyInit, int depth, const ConstPlace* target = nullptr);
  // The same by what was chosen.
  std::optional<ConstValue> constMadeBy(const Ty* t, const ConstObject& o, const GlobalScope::ObjectFrom& from, bool copyInit, int depth, const ConstPlace* target);
  // A copy of o, an object of class t or of one derived from it, or what its move gives: by what objectCopy chooses for its part
  // of class t, a derived prvalue being a temporary of the full expression.
  std::optional<ConstValue> constCopyObject(const Ty* t, const ConstObject& o, int depth, const ConstPlace* target = nullptr);
  // What the constructor `from` names makes of o, one of t's own or one it inherits.
  std::optional<ConstValue> constRunTaking(const Ty* t, const ConstObject& o, const GlobalScope::ObjectFrom& from, int depth, const ConstPlace* target = nullptr);
  // An object of class t made by a constructor of its base `in`, which t inherits by its using-declaration (`using Base::Base;`),
  // from `in` itself or from a base that inherits it in turn ([class.inhctor.init] 1): make gives that base's part, at the place
  // given; the other bases, and the members of t and of the classes between, come from their defaults. The second: ctor makes it.
  std::optional<ConstValue> constInherited(const Ty* t, const Ty* in, int depth, const ConstPlace* target,
                                           const std::function<std::optional<ConstValue>(const ConstClassLayout&, const ConstPlace*)>& make);
  std::optional<ConstValue> constRunInherited(FunctionDecl* ctor, const Ty* in, const Ty* t, const std::vector<ConstValue>& args, const std::vector<const Ty*>& argTypes, int depth,
                                              const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories, const ConstPlace* target = nullptr);
  // What the conversion function `from` names gives for o, run on it where it is: a prvalue is a temporary of the full expression.
  std::optional<ConstObject> constRunConversion(const ConstObject& o, const GlobalScope::ObjectFrom& from, int depth);
  // What a reference is bound to for o, an object of a class that is neither the type referred to nor derived from it
  // (constObjectFrom); direct: of a cast or a direct-initialization. nullopt: nothing converts it.
  std::optional<ConstBound> constBoundFrom(const Ty* reference, const ConstObject& o, bool direct, int depth);
  // The same, or a temporary typed union of which o is an alternative.
  ConstBound constBoundOrMade(const Ty* reference, const ConstObject& o, bool direct, int depth);
  // Whether an object of have is converted to be one of want: a class, and another one, neither derived from the other, or a type
  // that is none.
  bool constOtherClass(const Ty* have, const Ty* want);
  // The value of the temporary that a reference to a scalar is bound to, given the scalar at `at` of another type or a bit-field:
  // that value converted, null where it is none a constant has or the reference binds no temporary. nullopt: the reference
  // refers to the object itself.
  std::optional<std::optional<ConstValue>> constScalarFor(const ConstPlace& at, const Ty* reference, int depth);
  // What a reference given x is bound to where x is an object of another class (other): x evaluated once. None: no constant.
  std::optional<ConstBound> constBoundOf(Expr* x, const Ty* reference, bool direct, const TypeContext& ctx, int depth, bool& other);
  // The same for x, evaluated, whose object is at `at`. nullopt: no object of another class.
  std::optional<ConstBound> constBoundAt(const ConstPlace& at, Expr* x, const Ty* reference, bool direct, int depth);

  // An expression's value category for the copy of a class object it initialises: 0 a prvalue (the
  // object itself), 1 an lvalue (copied), 2 an xvalue (moved). source: what `move(x)`, a
  // `forward<T>(x)` of an rvalue or `static_cast<T&&>(x)` names, else e itself.
  uint8_t constCategory(Expr* e, Expr*& source);
  // A string literal, `__func__` (NameofExpr), or one of two: an array of static storage that no variable is, an lvalue.
  static bool constIsText(const Expr* e);
  // The class of the conditional c where it is a value of its own (Walker::conditionalOfOneType), an object that the branch
  // taken initializes; null where it is one of its operands, and of any other type.
  const Ty* constConditionalValue(ConditionalExpr* c);
  // Whether the operand x of the conditional c, a glvalue, is an object of another class, whose conversion function gives what c
  // refers to (Walker::conditionalByConversion).
  bool constOperandConverts(const Expr* x, const ConditionalExpr* c);
  // v, the value of the operand that the conditional c picks: of a class derived from the conditional's, its base part, as the
  // conditional's place is (`first ? base : derived`).
  std::optional<ConstValue> constConditionalPart(std::optional<ConstValue> v, const ConditionalExpr* c, int depth);
  // What the operand x of a conditional of the type `type`, one that converts (constOperandConverts), gives it to refer to. None:
  // no constant, and x or the conversion function may have run.
  std::optional<ConstPlace> constOperandPlace(Expr* x, const Ty* type, const TypeContext& ctx, int depth);
  // Whether e is a call, an operator function's included (`*it`, `list[i]`, `a + b`), that gives a reference: constPlaceOf
  // runs it once, for the object it refers to.
  bool constCallsForReference(Expr* e);
  // e where it is a cast to a reference to an object that a call makes or refers to, as it is or as its base part
  // (`static_cast<const Text&>(make())`), or that a conversion function gives (`static_cast<const Text&>(wrapper)`); else null.
  Expr* constCastOfCall(Expr* e);
  // Which of the library's move, forward and asConst a call of one argument calls (callIntrinsicOf): its
  // callee's declaration, as the walk chose it; by name only in a template's own nodes, whose call each
  // instance resolves (the walk leaves the callee unrecorded there) and the evaluator evaluates under a
  // substitution.
  CallIntrinsic constIntrinsicCall(CallExpr* c);

  // An object of type t, a class, a closure or an array, copied or moved from value v, whose place (if any) is at, given as `given`:
  // by what objectCopy chooses for it, t's own copy or move constructor run with the source's place (a move empties its source),
  // an implicit or defaulted one part by part (constCopyPart).
  std::optional<ConstValue> constCopyGiven(const Ty* t, const ConstValue& v, const std::optional<ConstPlace>& at, GlobalScope::Given given, int depth, const ConstPlace* target = nullptr);
  // A part of type t of the object made by an implicit copy or move constructor, direct-initialized with the same part of the
  // other, v, given as `given` ([class.copy.ctor] 14): a constructor template of t may take it better than its copy constructor.
  std::optional<ConstValue> constCopyPart(const Ty* t, const ConstValue& v, const std::optional<ConstPlace>& at, GlobalScope::Given given, int depth);
  // The alternatives' storage of a copy of v, a typed union t: the one that v holds, copied or moved as its class says; the
  // others hold nothing.
  std::optional<ConstValue> constCopyAlternatives(const Ty* t, const ConstValue& v, const std::optional<ConstPlace>& at, GlobalScope::Given given, int depth);
  // A closure's copy, or its move: each part it holds by value given to its own constructor as given (partGiven), its
  // references as they are.
  std::optional<ConstValue> constCopyClosure(const Ty* t, const ConstValue& v, const std::optional<ConstPlace>& at, GlobalScope::Given given, int depth);

  // Whether assigning an object of type t (an array: its elements) runs code: an operator= of its
  // own or of a part's. Else the assignment writes the value.
  bool constAssignRunsCode(const Ty* t);

  // How x, an object, presents itself to what copies, moves or assigns it: by its category, and const as its type says, where that
  // is known, else as the place that it is at.
  GlobalScope::Given constGivenAs(const ConstObject& x);

  // The object of type t at place assigned x, an object of t: t's own operator= run on it there, an implicit
  // or defaulted one member by member, each part assigned as its own type assigns
  // ([class.copy.assign]: a String member's operator= copies its characters, never its pointer).
  bool constAssignObject(const ConstPlace& place, const Ty* t, const ConstObject& x, int depth);
  // `text = wrapper;` through the implicit assignment of class t, o being of another class (GlobalScope::assignedFrom), or through
  // the defaulted one that the class declares and overload resolution chose, own (its class's arguments: subst): whether it
  // assigned. None: nothing converts o.
  std::optional<bool> constAssignConverted(const ConstPlace& place, const Ty* t, const ConstObject& o, FunctionDecl* own, const Subst& subst, int depth);

  // `Base::operator=(other)`, `a.operator=(b)` (c), an assignment operator called by its name, where the walk chose the class's
  // implicit copy or move assignment (Walker::callsImplicitAssignment) or a defaulted one: whether c is such a call, typed by a
  // walk of its own where none has typed it yet (c is then that copy), and its value, the object's part of that class assigned.
  bool constCallsAssignment(CallExpr*& c, const TypeContext& ctx);
  std::optional<ConstValue> constCalledAssignment(CallExpr* c, const TypeContext& ctx, int depth);
  // The object of class t that o is, or that is its base of that class, presenting itself as o does. None where it has none.
  std::optional<ConstObject> constBaseObject(const ConstObject& o, const Ty* t, int depth);

  // What init, a glvalue or any other expression, gives, evaluated once: an object with its value category, its type and where it
  // is, so that what is made of it is given it there; any other value has no category. nullopt: no constant; ran: init, or a part
  // of it, ran for that, and is not to run again.
  std::optional<ConstObject> constGivenObject(Expr* init, const TypeContext& ctx, int depth, bool& ran);
  // An object of type t, a class, a closure or an array, initialised from expression init, a glvalue of an object: copied, moved
  // (`move(x)`) or converted, by what makes a t of it (constMakeFrom), given it where it is. The outer nullopt: init is no such
  // object, or copying t runs no code. evaluated: set to init's value when it was evaluated and nothing makes a t of it, which the
  // caller then takes rather than evaluating init again (`C c = *it++;` advanced it twice). An xvalue whose place is not known is
  // no constant: its move would leave the object it names as it was. copyInit: a copy-initialization (constMakeFrom). returned:
  // init is the local that `return init;` names, taken for an object that ends or, where overload resolution finds nothing that
  // makes a t of that, for the lvalue it is ([class.copy.elision] 3).
  std::optional<std::optional<ConstValue>> constCopyInit(Expr* init, const Ty* t, const TypeContext& ctx, int depth, bool copyInit, bool returned = false,
                                                         std::optional<ConstValue>* evaluated = nullptr, const ConstPlace* target = nullptr);

  // Whether v is an object of class u itself (cv-qualification and references aside).
  bool constIsObjectOf(const ConstValue& v, const Ty* u);

  // `T(args)`, a functional cast or a call of the class's name (`T b(a)` too, which the parser
  // writes as `T b = T(a)`): the object the constructor the arguments choose makes (constConstruct), each given where it is.
  std::optional<ConstValue> constConstructFrom(const Ty* t, Span<Expr*> args, const TypeContext& ctx, int depth, const ConstPlace* target = nullptr);
  // The type a functional cast names: its written type, or for a class template written without
  // its arguments (`Pair{1, 2}`) the instance the walk deduced.
  const Ty* constCastType(FunctionalCastExpr* f, const TypeContext& ctx, int depth);
  // `T(args)`, `T{args}`, `T()` of a class type t (a FunctionalCastExpr, also `T x(args)`'s): the
  // object made (none when it is no constant), or nullopt when t is no class. target: where it
  // lives, its constructor run there (constRunConstructor).
  std::optional<std::optional<ConstValue>> constClassCast(FunctionalCastExpr* f, const Ty* t, const TypeContext& ctx, int depth,
                                                          const ConstPlace* target = nullptr);

  // copyList: a list that init is copy-initializes t (`T t = {a};`, not `T t{a};`), so that of one object of t or of a class
  // derived from it only what converts takes it.
  std::optional<ConstValue> constInitialize(const Ty* t, Expr* init, const TypeContext& ctx, int depth, const ConstPlace* target = nullptr, bool copyList = false);

  std::optional<ConstValue> constInitializeIn(const Ty* t, Expr* init, const TypeContext& ctx, int depth, const ConstPlace* target, bool copyList);

  // `char name[8] = "pipe";`, `char text[] = "1.57";`: the literal's characters and its terminating
  // zero, the rest of the array zero ([dcl.init.string]); a literal longer than the array is no
  // constant. Nullopt when t is no char array or init no string literal.
  std::optional<ConstValue> constCharArrayFromLiteral(const Ty* t, Expr* init, const TypeContext& ctx, int depth);

  // `{1, 2, 3}` for an array: its elements in order, the rest value-initialized; brace elision
  // lets an element that is itself an array or aggregate take several values.
  // into: the place of the object being initialized (a local's), each element written there once made, so that the
  // next one reads it (`int arr[3] = {b, arr[0] + 1, b}`, [dcl.init.aggr] 7).
  std::optional<ConstValue> constArrayInit(const Ty* t, Span<Expr*> values, const TypeContext& ctx, int depth, const ConstPlace* into = nullptr);

  // The object of type t (an array or an aggregate class) that values from next on initialize,
  // as many as it takes (brace elision), next moved past them.
  std::optional<ConstValue> constElided(const Ty* t, Span<Expr*> values, size_t& next, const TypeContext& ctx, int depth, const ConstPlace* into = nullptr);

  // The same from given values, those of a list with pack expansions in it (`{make(Is)...}`), whose rule for elided braces is
  // bracesElidedAround.
  std::optional<ConstValue> constElidedFrom(const Ty* t, const std::vector<ConstValue>& given, size_t& next, int depth,
                                            const std::vector<std::optional<ConstPlace>>* places = nullptr);

  // An array of unknown bound of these values: as many elements as they initialize, a part's elided braces among them.
  std::optional<ConstValue> constArrayOf(const Ty* element, const std::vector<ConstValue>& given, int depth,
                                         const std::vector<std::optional<ConstPlace>>* places);

  // The types of an object's parts: its bases', then its members'.
  static std::vector<const Ty*> constPartTypes(const ConstClassLayout& layout);

  // The object of type t, an array or an aggregate, of parts that `element` makes in order, each from the values it takes, with
  // `left` the number of values still there: none, and a member's is its default (constElided and constElidedFrom).
  std::optional<ConstValue> constObjectOfParts(const Ty* t, int depth, const ConstPlace* into, const std::function<size_t()>& left,
                                               const std::function<std::optional<ConstValue>(const Ty*)>& element);

  // Whether a part of the aggregate u takes several of elements, a list's values, its braces elided.
  bool constElidesPart(const Ty* u, const std::vector<ConstValue>& elements, int depth);

  // An aggregate (C++20): a class without user-declared constructors, virtual functions or
  // virtual bases (its bases aggregates too, as far as the interpreter needs). One with an anonymous
  // struct or union member only when anonymousMembers (the interpreter initializes none through one;
  // brace elision counts it as a member).
  bool constIsAggregate(const Ty* t, int depth, bool anonymousMembers = false);
  // Whether t is a struct whose members take values beside its constructors (design.md 30).
  bool constMemberwiseStruct(const Ty* t, int depth);
  // Whether a list alone in parentheses is the one argument of a constructor of class t, as code generation has it
  // (parenthesizedListIsAnArgument): for a class with constructors, its own or inherited; an aggregate's is its own list.
  bool constParenthesizedListIsAnArgument(const Ty* t, int depth);

  // Whether value (of type vt; null when not known) is the first of the values of the elements of
  // an element of type et, et's braces elided ([dcl.init.aggr] 16), rather than et's own value: et
  // an array (the value no string literal and no array) or an aggregate class (the value of no class
  // that is et's, derived from it or converting to it), and the value no list. A value of a type not
  // known is et's own. Codegen's initializesWhole follows the same rule.
  bool bracesElided(const Ty* et, Expr* value, const Ty* vt, int depth);
  // The same for a constant (bracesElidedAround), and for a value of type vt that is or is not a string literal (vt: an
  // lvalue's a T&, an rvalue's a T&&, a T of either: which conversion function an object runs).
  bool bracesElidedAround(const Ty* et, const ConstValue& value, int depth);
  bool bracesElided(const Ty* et, bool literal, const Ty* vt, int depth);

  // A value of a list: its expression, or the pattern of the expansion that it is an element of, with the element's type.
  struct ElementValue
  {
    Expr* value = nullptr;
    const Ty* type = nullptr; // (null: as typeOf has the value's)
  };

  // How many of values, from start, an element of type et takes: one, or with its braces elided one
  // for each of its own elements in turn (an array's; an aggregate's bases, then its named members,
  // a union's first alone), fewer when the values run out. typeOf gives a value's type.
  size_t valuesForElement(const Ty* et, const std::vector<ElementValue>& values, size_t start,
                          const std::function<const Ty*(Expr*)>& typeOf, int depth = 0);

  // The bound of an array of element type et of unknown bound that values initialize: an element
  // for each run of values an element takes ([dcl.init.aggr] 10 and 16): `double a[] = {1, 2}` two,
  // `In a[] = {1, 2, 3, 4}` two of `struct In { int a; int b; }`. A pack expansion among them
  // (`int a[] = {0, v..., 100}`) is a value for each of the pack's elements under subst, of the types that typeOf gives the
  // expansion (a Pack's); the bound is unknown without them (0).
  size_t elementsFromValues(const Ty* et, Span<Expr*> values, const std::function<const Ty*(Expr*)>& typeOf, const Subst* subst = nullptr,
                            const LocalStack* locals = nullptr, Scope* scope = nullptr);
  // The type of array, of unknown bound, with the bound that values give it, each value's type as the walk gave it (a local's,
  // walked before its type is asked for), else as a signature's expression has it (a global's).
  const Ty* arrayOfValues(const Ty* array, Span<Expr*> values, const TypeContext& ctx);

  // `T{...}` and `T x = {...}` for a class: an aggregate's members in order (designators
  // naming them), or the arguments of the constructor they choose.
  std::optional<ConstValue> constBraceInit(const Ty* t, BraceInitExpr* b, const TypeContext& ctx, int depth, const ConstPlace* target = nullptr);
  // An aggregate's list that names members, `{.x = 1, .z = 3}`: each member its designator names, the rest from their
  // defaults, a union's none. An anonymous struct or union of the class is initialized from the list of the values whose
  // names are its members' ([dcl.init.aggr] 4.1).
  std::optional<ConstValue> constDesignated(const Ty* t, BraceInitExpr* b, const TypeContext& ctx, int depth, const ConstPlace* into = nullptr);

  // A value given type t where an initialization converts implicitly: an object of t as it is; to
  // a class, by a constructor marked implicit taking the value; else the scalar conversions.
  std::optional<ConstValue> constConvertTo(std::optional<ConstValue> v, const Ty* t, int depth);

  // `T(args)`: the object the constructor the arguments choose makes (only one marked implicit
  // when the construction is an implicit conversion); one object given alone is copied, moved or converted as constMakeFrom
  // says; an aggregate takes the arguments as its members (C++20).
  // written: the argument expressions, when the construction has them: where the values' types leave
  // two constructors equally good (`Pair(A&&, B&&)` and `Pair(const A&, B&&)` for a string literal
  // and an enumerator), the types the walk gave them, value categories included, decide.
  // A typed union (design.md 8.5) made from a value of exactly one alternative's type, or from a
  // constant tag and that alternative's arguments: the tag, and that alternative alive in the
  // storage (the others not). Nullopt for anything else.
  // An object of another class that is no alternative's converts to t by its conversion function (constMakeFrom).
  std::optional<ConstValue> constTypedUnion(const Ty* t, const ConstClassLayout& layout, const std::vector<ConstValue>& args, bool implicitOnly, int depth,
                                            const Span<Expr*>* written, const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories);
  // Where an object of a typed union keeps its tag and its alternatives, among its parts.
  struct ConstUnion
  {
    ClassDecl* decl = nullptr;
    const Ty* type = nullptr;
    const Ty* tagType = nullptr;
    const Ty* storageType = nullptr; // the anonymous union of the alternatives
    const ConstClassLayout* storage = nullptr;
    size_t tagAt = 0;
    size_t storageAt = 0;

    // The part of the anonymous union that alternative `which` is; SIZE_MAX for none.
    size_t partOf(size_t which) const;
    const Ty* alternative(size_t which) const;
  };
  std::optional<ConstUnion> constUnion(const Ty* t, int depth); // nullopt for a type that is no typed union
  static ConstPlace constAlternativePlace(const ConstUnion& u, const ConstPlace& object, size_t which);

  // The alternative of u that a value of this type is of, and in found how many have it.
  size_t constAlternativeFor(const ConstUnion& u, const Ty* value, size_t& found);

  // The typed union at object holds alternative `which` from now on, made of value v; without v none, as while one is replaced.
  bool constHoldAlternative(const ConstUnion& u, const ConstPlace& object, size_t which, const std::optional<ConstValue>& v);

  // What the typed union at object holds is destroyed where it is, and it holds none.
  bool constEndAlternative(const ConstUnion& u, const ConstPlace& object, int depth);

  // Alternative `which` built of x in the typed union at object, in place of what it holds, as code generation does it
  // (Emitter::setAlternative): in the place itself, or, where that can throw and the class's move cannot, from an object made
  // before anything goes. ends: that object ends at once, as a copy of an object of the alternative's class does, not with the
  // full expression.
  bool constReplaceAlternative(const ConstUnion& u, const ConstPlace& object, size_t which, const ConstObject& x, bool ends, int depth);

  // Alternative `which` of the typed union at object set to x: assigned where the union holds it and its class is assigned
  // (GlobalScope::alternativeAssigned), else replaced.
  bool constSetAlternative(const ConstUnion& u, const ConstPlace& object, size_t which, const ConstObject& x, int depth);

  // The IndexExpr of `u[X]`, or `(u[X])`, of a typed union u; null for another expression.
  IndexExpr* alternativeNamed(Expr* target);

  // The place of the alternative that `u[X] = x`, named being `u[X]`, assigns x to; where x took the place of what u held
  // (constReplaceAlternative), replaced is set.
  std::optional<ConstPlace> constAssignedAlternative(IndexExpr* named, const ConstObject& x, const BinaryExpr* assignment, const TypeContext& ctx, int depth, bool& replaced);

  // `a = b` of two typed unions, by its implicit assignment (Emitter::assignTypedUnion): the data members of its own, then the
  // alternative.
  bool constAssignUnion(const ConstUnion& u, const ConstPlace& place, const ConstObject& x, int depth);

  // A typed union's value read as codegen reads it: the tag it holds (an integer of its Tag type: `u == U::A`, `switch
  // (u)`), and the alternative of tag `which` (`u[U::A]`), which it must hold ("the typed union holds another
  // alternative", constWhy). Nullopt for a value of no typed union.
  std::optional<ConstValue> constUnionTag(const ConstValue& v, int depth);
  std::optional<ConstValue> constUnionAlternative(const ConstValue& v, int64_t which, int depth);
  // The tag that index names in `u[index]`: a value of the union's Tag type, or a descriptor of alternatives(U).
  std::optional<ConstValue> constAlternativeNamed(Expr* index, const TypeContext& ctx, int depth);

  // categories: the arguments' value categories (constArguments'), where no written argument says them:
  // a class object's decides the constructor as written types do (an lvalue copied, never moved).
  // chosen: the constructor that the arguments chose before they were evaluated (constChosenFor).
  std::optional<ConstValue> constConstruct(const Ty* t, const std::vector<ConstValue>& args, bool implicitOnly, int depth, const Span<Expr*>* written = nullptr, const ConstPlace* target = nullptr,
                                           const std::vector<std::optional<ConstPlace>>* places = nullptr, const std::vector<uint8_t>* categories = nullptr, const ConstChosen* chosen = nullptr);

  // ---- step 4: brace lists, InitializerList, range-for (design.md, "Compile-time evaluation") ----

  // A brace list's value before it meets the type it initializes (an argument, `f({1, 2})`; an
  // element of another list, `{{A, B}, 7}`): an object of the brace list type overload resolution
  // sees (TypeTable::braceList of its first typed element's type), its parts the elements; `{}` an
  // object of no type. A designated list is no value without its type.
  static bool constIsBraceList(const ConstValue& v) { return v.isObject() && (!v.type || v.type->isBraceList()); }
  // Whether a parameter of type `reference` given a list of this one element refers to the element itself ([dcl.init.list] 3.9):
  // a value of the type it refers to, or an object of a class derived from it.
  bool constListBinds(const ConstValue& element, const Ty* reference, int depth);

  // places, categories: the elements' places and value categories, as constArguments gives them.
  std::optional<ConstValue> constBraceList(BraceInitExpr* b, const TypeContext& ctx, int depth, std::vector<std::optional<ConstPlace>>* places = nullptr,
                                           std::vector<uint8_t>* categories = nullptr, const ConstParameters* parameters = nullptr);

  // The elements of a brace list: constArguments', each class object marked with its value category and where it is
  // (ConstValue::elementCategory), as the type the list meets later needs them.
  bool constElements(Span<Expr*> args, const TypeContext& ctx, int depth, std::vector<ConstValue>& elements, std::vector<std::optional<ConstPlace>>* places = nullptr,
                     std::vector<uint8_t>* categories = nullptr, const ConstParameters* parameters = nullptr);

  // Marks v, a class object, as an element of value category `category` that is at `at` (constElements); written: the element, where
  // an expression of its own gives it.
  void constMarkElement(ConstValue& v, const std::optional<ConstPlace>& at, uint8_t category, Expr* written = nullptr);

  // An element of a brace list, or the elements of a list among them, where another evaluated after it changed the object it
  // names: a copy of the object as it was. The elements are converted once all of them are evaluated, in C++ each before the
  // next (`{s, T(std::move(s))}`: s before it is moved from, [dcl.init.list] 4). Whether v is another now.
  bool constAsEvaluated(ConstValue& v, int depth);

  // The object of type t, a part of its own of an aggregate or an array, that element v of a brace list makes, converted to t
  // and by its value category: one of class t itself is copied by t's copy constructor, moved, or the temporary it is; one of
  // another class is converted where it is, a prvalue as a temporary of the full expression, destroyed when that ends.
  std::optional<ConstValue> constOwnPart(const ConstValue& v, const Ty* t, int depth);

  // A brace list value given the type it initializes: an InitializerList of its elements, an
  // array's elements, a class's InitializerList constructor (C++'s list-initialization tries
  // those first) or else the constructor the elements choose (an aggregate's members), a scalar's
  // one element or zero. places, categories: the elements' (constBraceList's); copyList: the list copy-initializes the object
  // (an argument, a part of another list), so that one object of t or of a class derived from it takes implicit constructors alone.
  std::optional<ConstValue> constFromBraceList(const ConstValue& list, const Ty* t, int depth, const Span<Expr*>* written = nullptr,
                                               const std::vector<std::optional<ConstPlace>>* places = nullptr,
                                               const std::vector<uint8_t>* categories = nullptr, const ConstPlace* target = nullptr, bool copyList = false,
                                               const ConstChosen* chosen = nullptr);

  // An SSE vector's value made of these values (`__m128{x, y, z, w}`, `return {x};`, design.md "Compile-time
  // evaluation"): an Object of the vector type whose parts are its lanes, each value converted to the lane's
  // type and the rest zero, as the code generator's vectorFromList builds one at run time; one value that is a
  // vector of the type is that vector. More values than lanes, or a lane of no scalar, is no constant.
  std::optional<ConstValue> constVectorFrom(const Ty* u, const std::vector<ConstValue>& values, int depth);

  // An InitializerList<E> of these elements: a constant array of them converted to E (what the
  // brace list makes) and the list's two fields, a pointer to its first element and the count
  // (InitializerList.kpp keeps them first); an empty list's pointer is null. Elements whose destruction runs code are objects
  // of the run: their array is a temporary of the full expression ([dcl.init.list] 6), the pointer its first element's address.
  std::optional<ConstValue> constInitializerList(const Ty* u, const std::vector<ConstValue>& elements, int depth);

  // Whether the parts of v, an object of type t, are what its initializer gives them, with the arrays of the lists it writes
  // there: an array's elements, an aggregate's members, a closure's captures, a typed union's alternative; not what a
  // constructor made of its arguments.
  bool constHasPartsAsGiven(const ConstValue& v, const Ty* t, int depth);

  // The arrays (constInitializerList's) of the InitializerLists in what a variable's initializer made, env's binding at `at`: a
  // list itself, or one that is a part of it (constHasPartsAsGiven) or of a list's elements. They live as long as the variable
  // and are destroyed after it, as a temporary a reference binds is: moved from the full expression's temporaries to env,
  // before the variable, whose binding's number there is returned.
  size_t constKeepListArrays(std::vector<ConstBinding>& env, size_t at, int depth);

  // The temporaries made since the full expression held `since` of them that live as long as the variable at env[at]
  // (ConstBinding::kept), kept as those arrays are; the variable's index then. bound: a place, which follows the one it is in.
  size_t constKeepBound(std::vector<ConstBinding>& env, size_t at, size_t since, struct ConstPlace* bound = nullptr);

  // Of the temporaries made since then, none lives as long as the variable: a conversion made what does out of them.
  static void constKeepNone(size_t since);
  static size_t constTempCount() { return constTempList() ? constTempList()->size() : 0; }

  // Whether what is evaluated next makes an object that lives as long as the variable being declared ([class.temporary] 6): the
  // variable's own, a part of it, or a temporary that the variable, or a reference in such an object, is bound to. The function
  // that evaluates the expression takes the answer (constTakeKeeps) and gives it on for the parts that are such objects in turn
  // (constKeeping), so that what else it evaluates, a call's arguments or a condition, is never told.
  static bool& constKeeps();
  static bool constTakeKeeps() { return std::exchange(constKeeps(), false); }

  template<class Evaluate>
  static auto constKeeping(bool keeps, Evaluate&& evaluate)
  {
    Restore back(constKeeps());
    constKeeps() = keeps;
    return evaluate();
  }

  // Whether e is a prvalue of the class t: the object that it initializes.
  bool constIsPrvalueOf(Expr* e, const Ty* t);

  // Where the objects whose address the evaluation took are, of env's bindings from `from` on, once they moved there.
  void constFoundIn(std::vector<ConstBinding>& env, size_t from);

  // The value of what outlives the evaluation, or the full expression that reads it (a constexpr InitializerList's): v with
  // pointers to arrays of its own where it holds such arrays of temps, which are no longer destroyed.
  ConstValue constReleaseListArrays(const ConstValue& v, std::vector<ConstBinding>& temps, int depth);
  static bool constHasListArray(const std::vector<ConstBinding>& bindings)
  {
    return std::any_of(bindings.begin(), bindings.end(), [](const ConstBinding& b) { return b.listArray; });
  }

  // `Flags f = {A, B};`: the object of class u the InitializerList constructor the list chooses (chooseListConstructor,
  // [over.match.list] 1.1) makes of the elements (written: as written, where given, by which the walk typed them), nullopt
  // inside for no constant; nothing when none takes the list, whose elements then choose a constructor (1.2).
  std::optional<std::optional<ConstValue>> constByInitializerList(const Ty* u, const std::vector<ConstValue>& elements, int depth,
                                                                  const ConstPlace* target = nullptr, const Span<Expr*>* written = nullptr);

  // ---- step 4: addresses of declarations and member pointers ----

  // Whether a variable lives as long as the program (a global, a static member, a static local),
  // so that its address is a constant; a reference variable's address is what it refers to's. A
  // global declared `extern` is one too, wherever it is defined (Lua's `&luaO_nilobject_` after
  // lobject.h's `extern const TValue luaO_nilobject_;`, a constant in C).
  static bool constStaticStorage(Decl* d);
  // Whether d is a local variable of a function, none of static storage: a constant expression in the function names it and
  // takes its address, `static_assert(std::size(names) == 3);`, but reads nothing of it ([expr.const] 5.9), and its address is
  // no constant's value (constHeldAutomatic: the one that v holds). Nor is that of a thread_local variable, of which each
  // thread has its own.
  static bool constAutomatic(const Decl* d);
  static const Decl* constHeldAutomatic(const ConstValue& v, int depth = 0);
  static bool& constAutomaticNamed(); // (either of them, by the outermost evaluation: constDesignated)

  // The class template instance a member is named through: the qualifier's (`Table<int>::rows`), else
  // the context's instance of the member's class; null for no member, a class that is no template,
  // or no instance in sight.
  const Ty* constInstanceOf(Decl* d, const QualifiedName& name, const TypeContext& ctx, int depth);

  // The type of the part of an object of type t that path leads to.
  const Ty* constPartType(const Ty* t, const ConstPath& path, size_t count, int depth);

  // The declaration's type of what an Address names, its arguments applied.
  const Ty* constTargetType(const ConstTarget& t, int depth);
  // Whether an Address names a function that is noexcept under its arguments (constTargetType's type has no noexcept).
  bool constFunctionIsNoexcept(const ConstTarget& t);
  // Whether an Address names a variable template's object: its primary and the primary's arguments (constDesignated).
  static bool constVariableTemplate(const ConstTarget& t);
  // The class object given as a template argument that t names (`&name` of `template<Text name>`), that argument; null for
  // any other.
  static const Ty* constArgumentNamed(const ConstTarget& t) { return !t.decl && !t.storage && t.owner && t.owner->isObjectValue() ? t.owner : nullptr; }
  // Whether t names an object that no run holds: a variable, or such an argument. Until 2026-12-23 an argument's was a copy the
  // evaluation held, so that a pointer into it was no constant (`constexpr const char* text = name.text;`).
  static bool constNamesVariable(const ConstTarget& t) { return !t.storage && t.decl ? t.decl->kind == NodeKind::VariableDecl : constArgumentNamed(t) != nullptr; }
  // The declaration that gives that object's type and value (a specialization its arguments pick, or the primary) and, in s,
  // that one's arguments, a class template instance's around it beside; null while none is known.
  VariableDecl* constVariableInstance(const ConstTarget& t, Subst& s);

  // What an lvalue of static storage designates (`origin`, `table[1]`, `box.leftTop`, `*where`,
  // `where->y`): the target and the type of the object there.
  struct ConstDesignated
  {
    ConstTarget target;
    const Ty* type = nullptr;
  };
  std::optional<ConstDesignated> constDesignated(Expr* x, const TypeContext& ctx, int depth);

  // A function as a value (`&twice`, `thrice` where a pointer is wanted): its address; a member
  // function that is not static named through its class (`&Calc::mul`) is a pointer to member.
  // want: the function type a pointer to it is wanted of, when known: a function template named with some of its
  // arguments (or none) takes the others deduced from want, as the walk's bindTemplateAddress does, and is
  // that type's instance or none ([temp.deduct.funcaddr], [over.over]). An instance is held by its template and all of its
  // arguments, whatever explicit specialization gives it its body. No constant for a function that the name's written arguments do not
  // fit (one that is no template has none). in: the instance of its class whose f it is, where the asker knows it. Else, of a name that
  // is the function of two bases (namedInstances), the one of want's type, and none where both are (several) or nothing is wanted.
  std::optional<ConstValue> constFunctionAddress(FunctionDecl* f, const QualifiedName& name, const TypeContext& ctx, int depth, const Ty* want = nullptr,
                                                 bool* several = nullptr, const Ty* in = nullptr);
  // The type of a function that the walk gave n: the one that a parameter or another target wants, which gives a template's arguments. Null
  // where it is not known.
  const Ty* recordedFunctionType(const NameExpr* n);

  // Which function a name of functions gives where a function pointer, a reference to a function or a pointer to a member function is
  // made of it, of a variable, a constant template argument ([over.over]): functions what the name finds (functionsNamed), address whether an `&` is written
  // before it. want: the function type that is wanted, of a member function that is called on an object where toMember: of the functions
  // and the templates' instances that have it the one that chooseForTarget takes. Without a want the only function of the name whose
  // constraints hold: a function, or a template's instance that the written arguments and the defaults give whole. Nothing
  // where there is none, or (several) more than one. resolved: the one of a function's declarations to give, where it is one of them.
  // joined: the name's functions of several audiences (joinedAudiences), among which want chooses; one that a narrower audience's
  // function of the type stands beside is one of several, as a call's is (narrowerThan).
  std::optional<ConstValue> constFunctionOf(const std::vector<FunctionDecl*>& functions, const QualifiedName& name, const Decl* resolved, const TypeContext& ctx, int depth, const Ty* want,
                                            bool toMember, bool address, bool& several, const std::vector<Entry>* joined = nullptr);

  // n, a name of functions, where a pointer or a reference to a function or a pointer to a member function is initialized, want
  // its type (of a reference, the function's): the one of that type (constFunctionOf); nullopt (no constant) when several are,
  // nothing when none is, or n names no function (the caller goes on).
  std::optional<std::optional<ConstValue>> constOverloadOfType(NameExpr* n, const Ty* want, const TypeContext& ctx, int depth, bool address);

  // `&x`: the address of what x designates (a variable of static storage, a part of one), of a
  // function, or a pointer to a member (`&Point::y`); nullopt for the address of a local of the run.
  // want: the type of the pointer to a function or to a member function that it initializes, as constOverloadOfType's.
  std::optional<ConstValue> constAddressOf(Expr* operand, const TypeContext& ctx, int depth, const Ty* want = nullptr);
  // The type and the operand of a C cast, a static_cast or a const_cast, which designates its operand's object where the
  // type is a reference; nulls of any other expression.
  static std::pair<Type*, Expr*> constReferenceCast(Expr* e);
  // What the operator[] of object's class refers to for this index (`box[1]` of a constexpr std::Array), where that is static
  // storage too.
  std::optional<ConstDesignated> constElementOfStatic(const ConstDesignated& object, const ConstValue& index, const Ty* indexType, int depth);
  // What the variable `reference`, a reference to `type`, refers to, where its initializer designates a variable of static
  // storage or a part of one.
  std::optional<ConstDesignated> constReferredTo(const ConstTarget& reference, const Ty* type, const TypeContext& ctx, int depth);
  // a as a reference to `to` refers to it: itself, or its part of a base class; nullopt where such a reference converts it.
  std::optional<ConstDesignated> constDesignatedAs(ConstDesignated a, const Ty* to, int depth);
  // Whether e is a part (`.m`, `[i]`) of what a call's lvalue reference result refers to, nothing beside the call with a side effect.
  bool constPartOfCall(Expr* e);
  // The place among the statics of the variable of static storage (or the part of one) x designates, of the type the
  // function's reference result refers to.
  std::optional<ConstPlace> constStaticReferent(Expr* x, const TypeContext& ctx, int depth);
  // Whether v is the address of the first element of an array of `array`'s type: what an expression naming that array
  // reads as where a value is wanted.
  bool constIsArrayDecayed(const ConstValue& v, const Ty* array, int depth);
  // The array whose first element's address v is, where it is (null where v is none's of `array`'s type).
  std::optional<ConstPlace> constArrayPlace(const ConstValue& v, const Ty* array, int depth);
  // Whether a reference of this type binds a bit-field (a temporary of its value): no non-const lvalue reference does, which is no constant.
  bool constBindsBitField(const Ty* reference);
  // The binding of a reference of the type declared to an array or a class object where it is.
  ConstBinding constAlias(uint32_t symbol, const ConstPlace& at, const Ty* declared);

  // An Address moved by n elements along the array it points into (`second - 1`); nullopt outside
  // the array, one past its end allowed.
  std::optional<ConstValue> constAddressMove(const ConstValue& p, int64_t n, int depth);

  // Whether an Address names an object (not one past an array's end).
  bool constAddressDereferenceable(const ConstValue& p, int depth);

  // The value an Address points at: the variable's constant value (a constexpr or const one; any
  // other is no constant at compile time), the part its path leads to.
  std::optional<ConstValue> constReadTarget(const ConstValue& p, int depth);

  // `==` and `!=` of addresses (the same declaration and part, or not), their order within one
  // array, `p + n` and `p - n`, and an address given where a pointer is compared with null.
  std::optional<ConstValue> constAddressArith(P op, const ConstValue& l, const ConstValue& r, int depth);

  // A lambda called where it is written (`constexpr Shape shape = []() -> Shape { ... }();`): its
  // body run as a function's, in the context it is written in. One that captures, or a generic
  // one, is no constant yet.
  std::optional<ConstValue> constCallLambda(LambdaExpr* l, CallExpr* c, const TypeContext& ctx, int depth, std::optional<ConstPlace>* returnPlace = nullptr);
  // What a lambda captures, in its closure's order: the captures written (`[a, &b, x = e, this]`),
  // then for `[=]` or `[&]` each variable of the functions around that the body names, and `this`
  // where the body uses it.
  struct ConstCapture
  {
    uint32_t symbol;
    bool byRef;
    bool isThis;
    Expr* init; // an init-capture's
    Decl* decl; // an init-capture's variable
    bool isPack = false; // `[...xs = e]`
    // A parameter pack that an expansion around the lambda expands: the one element that the closure is made for, as its slot holds
    // it (closureSlots).
    bool element = false;
  };
  bool constClosureCaptures(LambdaExpr* l, const Ty* closure, std::vector<ConstCapture>& out);
  // A capture of a parameter pack of the run (`[args...]`, `[&args...]`): a part of Pack type with its elements, a
  // copy of each or each one's address; nullopt when c names none.
  std::optional<ConstValue> constCapturedPack(const ConstCapture& c, const TypeContext& ctx, int depth);
  // The copy that a closure holds of v, the object at at: made by its class's constructor, each element of an array too.
  std::optional<ConstValue> constCapturedCopy(const ConstValue& v, const ConstPlace& at, int depth);
  // A lambda as a value (`auto twice = [k](int v) { return v * k; };`): its closure, of type type,
  // whose parts are the captures (a copy, or for one by reference and `this` the place's address).
  std::optional<ConstValue> constClosure(LambdaExpr* l, const Ty* type, const TypeContext& ctx, int depth);
  // Keeps the function whose run makes l's closure, of type closure, for a constant that holds the lambda's function
  // (closureMakers): l has nothing in its brackets and is written in an instance of a template.
  void noteClosureMaker(const LambdaExpr* l, const Ty* closure);
  // The arguments of the template's instance that a closure of this type is made in, by which its lambda's body names the
  // template's parameters: none outside a template, and where the type does not tell (closuresOfSeveral).
  std::optional<Subst> closureArguments(const Ty* closure);
  // The packs of s that the patterns of place expand, bound to the elements that it is of (Subst::Pair::pack).
  static void constBindElements(const PatternPlace& place, Subst& s);
  // A closure called: the lambda's body run where it is written, its captures bound by name (a copy
  // read only, one by reference referring to its object), its parameters to the arguments.
  // at: where the closure is (a local), whose captures by copy the body changes there.
  // through: the function type of the pointer that c calls it by (constCallThrough), which chose a generic lambda's instance.
  std::optional<ConstValue> constCallClosure(LambdaExpr* l, const ConstValue& closure, CallExpr* c, const TypeContext& ctx, int depth, const ConstPlace* at = nullptr,
                                             std::optional<ConstPlace>* returnPlace = nullptr, const Ty* through = nullptr);
  // For lambda l, which no walk has typed: the lambda of closure type type in the typed copy of its function that a constant
  // runs, which keeps its closures (constInstanceBody, InstanceCopier::keepClosures): the one that made a closure of that type.
  // Null for none.
  LambdaExpr* constTypedCopyOf(LambdaExpr* l, const Ty* type);

  // A function pointer's call (`f(v)` with f a parameter holding `&twice`, `ops[0](5)`): the
  // function it points at, run with the arguments.
  std::optional<ConstValue> constCallThrough(const ConstValue& fn, CallExpr* c, const TypeContext& ctx, int depth, std::optional<ConstPlace>* returnPlace = nullptr);

  // `object.*member`, `pointer->*member` of a pointer to a data member: that member of the object.
  std::optional<ConstValue> constMemberPointerRead(BinaryExpr* b, const TypeContext& ctx, int depth);

  // The value of a range's begin or end (symbol; `for (auto v : flags)`): its member function run on the object, or the free
  // function that takes it (rangeFunction). object: the range's type, const where the range is; at: its place, where the
  // function runs (its result may point into it). An iterator of a class that the function gives a reference to is the
  // loop's own, `auto __begin = range.begin();`: made of the one it refers to, by the constructor that takes it.
  std::optional<ConstValue> constRangeEnd(const ConstValue& range, const Ty* object, uint32_t symbol, const ConstPlace& at, const TypeContext& ctx, int depth);

  // Constructor ctor of class t run at compile time: the bases and members its initializers name
  // from them (a delegating one makes the whole object), the others from their defaults, then
  // its body with `this` the object.
  // own: a constructor template's arguments (with the class's), when ctor is one.
  // declared: the declaration in the class when ctor is its definition after the class (its
  // default arguments, its scope).
  // target: the place the object is made in (a local's binding), written with the members before
  // the body runs on it there, so that what the body points at the object (a List's sentinel at
  // itself) points at the object where it lives, never at a binding of the constructor's own.
  // categories: the arguments' value categories (constArguments'), where the caller knows them: as a
  // function's, a parameter binds by them (constBindParameter).
  std::optional<ConstValue> constRunConstructor(FunctionDecl* ctor, const Ty* t, const std::vector<ConstValue>& args, int depth, const Subst* own = nullptr, FunctionDecl* declared = nullptr, const std::vector<std::optional<ConstPlace>>* places = nullptr, const ConstPlace* target = nullptr,
                                                const std::vector<uint8_t>* categories = nullptr);
  // The constructor of t that overload resolution chose for arguments of argTypes: constRunConstructor's, a constructor template's
  // parameters deduced from them, its other ones their defaults.
  std::optional<ConstValue> constRunChosen(FunctionDecl* ctor, const Ty* t, const ConstClassLayout& layout, const std::vector<ConstValue>& args, const std::vector<const Ty*>& argTypes, bool implicitOnly,
                                           int depth, const std::vector<std::optional<ConstPlace>>* places, const ConstPlace* target, const std::vector<uint8_t>* categories);
  // A value of the kpp enum t made by the constructor its arguments choose (none: its default one; kovarex, 2026-11-11):
  // the body run with `this` the value, as a method's, unset until the body assigns it. No constant for one whose
  // constructors take none of these.
  std::optional<ConstValue> constEnumConstruct(const Ty* t, const std::vector<ConstValue>& args, int depth);

  // A constructor's body (its statements, constantsBody's) run with `this` the object its initializers made: the object as the
  // body leaves it; with target, written there first and run on it there, else in env[made], where they made it.
  std::optional<ConstValue> constRunBody(FunctionDecl* ctor, Stmt* body, const Ty* t, const ConstValue& object, TypeContext& fctx, std::vector<ConstBinding>& env, int depth,
                                         const ConstPlace* target = nullptr, size_t made = SIZE_MAX);

  // The `this` binding of the member function being run, or null.
  static ConstBinding* constThis(const TypeContext& ctx);

  // alias made to refer to the place at: as const where the reference is one to const or the place is reached through
  // something const, but for a mutable member's part.
  static void constAliasTo(ConstBinding& alias, const ConstPlace& at, bool constant);

  // Where an assignment stores and a reference refers to: a local (or parameter) of a function
  // being run, or a part of one (`point.x`, `items[i]`, `this->count`, a member named alone in a
  // member function); a reference's place is what it refers to.
  struct ConstPlace
  {
    ConstBinding& binding() const { return (*env)[index]; }
    // (a mutable member, or a part of one, is written through a const path too: `++this.hits` in a const member
    // function, [dcl.stc] 10; until 2026-11-10 no constant, thread A's battery)
    bool writable() const { return mutablePart || (!readOnly && binding().writable); }
    // Whether it is a const object, or one named as const: no `T&&` binds it.
    bool isConstant() const { return !writable() || (type && type->isConst && !mutablePart); }
    // Whether a reference bound to it binds a temporary of its value ([dcl.init.ref] 5), which no later write to it reaches.
    bool givesValue() const { return bits || bitField; }

    std::vector<ConstBinding>* env = nullptr; // by index: the locals may grow meanwhile
    size_t index = 0;
    ConstPath path;
    const Ty* type = nullptr; // the part's type, which a stored value is converted to
    bool readOnly = false;    // reached through something const (a reference to const)
    bool mutablePart = false; // a mutable member's (or within one), which a const path does not make read-only
    uint8_t bits = 0;         // a bit field's width, which a stored value is fitted to
    bool bitField = false;    // named by a conditional with a bit-field for an operand, a bit-field lvalue whichever it picks
    bool changed = false;     // an operand's, which one after it changed: the value given with it is what it was
  };

  struct ConstOverride // (constOverride)
  {
    FunctionDecl* function;
    Subst subst;
    ConstPlace place;
  };

  // An operand of a binary operator: where its object is (an lvalue's place, a prvalue's
  // temporary) and its value category, for a class's operator to run on it there.
  struct ConstOperand
  {
    std::optional<ConstPlace> place;
    uint8_t category = 1;
  };

  // An object that another is made of (constMakeFrom), or that a reference to another class is bound to for.
  struct ConstObject
  {
    ConstValue value;
    // Its value category (constCategory's) and where it is; none where that is not known. An object of no known category is taken
    // for a prvalue where a constructor or a conversion function is chosen for it.
    std::optional<uint8_t> category;
    std::optional<ConstPlace> at;
    const Ty* type = nullptr; // as overload resolution sees the expression that gives it (constGivenType), where that is known
  };

  // What the conditions that are held (ParenExpr::holds) gave, each while the conditional it is the condition of evaluates its
  // operands (this thread's).
  static std::unordered_map<const ParenExpr*, ConstObject>& constHeldOperands();
  struct HeldConstant // (a recursive call's own, the caller's back after it)
  {
    HeldConstant(const Expr* cond, const ConstObject& operand);
    ~HeldConstant();
    HeldConstant(const HeldConstant&) = delete;
    HeldConstant& operator=(const HeldConstant&) = delete;

    const ParenExpr* holder = nullptr;
    std::optional<ConstObject> saved;
  };

  // What a reference is bound to for an object of another class (constBoundFrom): the object at `place`, which the conversion
  // function refers to, or a temporary, whose part of the reference's class is at `place` where it is of a class derived from
  // that, else its value in `made`. Neither: no constant.
  struct ConstBound
  {
    std::optional<ConstPlace> place;
    std::optional<ConstValue> made;
    bool temporary = false;
  };
  // A free operator function template's arguments, for an enumeration's operator the checker chose
  // (Walker::overloadedOperator), as the operands' types deduce them there: false
  // where they do not; none for a function.
  bool constEnumOperatorArgs(FunctionDecl* f, const std::vector<const Ty*>& operandTypes, Subst& out);
  // An operand's type as overload resolution sees it (argumentType): an lvalue as `T&`, `const T&`
  // where it is reached as const, so that `a << b` of an lvalue b takes `const Acc&` over `Acc&&`.
  const Ty* constOperandType(const ConstValue& v, const ConstOperand* o);

  // e's: of its value v; of a placed one (constPlacedOperand), whose call has run, what that gave, never looked for again.
  ConstOperand constOperandOf(Expr* e, const ConstValue& v, const TypeContext& ctx, int depth, bool placed = false,
                              const std::optional<ConstPlace>& place = std::nullopt);
  // An operand evaluated once: its value, and with it what and where it is. nullopt: no constant.
  std::optional<ConstValue> constOperand(Expr* e, const TypeContext& ctx, int depth, ConstOperand& operand);
  // A number or an enumeration's value given to an operator function or a method, evaluated once: with it what and where it is,
  // as an argument's (constArguments). nullopt: no constant.
  std::optional<ConstValue> constScalarOperand(Expr* e, const TypeContext& ctx, int depth, ConstOperand& operand);
  // Whether an operator that calls a function takes e so: of no class, or of a type that is not known here.
  bool constIsScalarOperand(const Expr* e);
  // A value of an enumeration converted to t by a conversion function of its own (enumConversion, design.md 8.4): what that function
  // gives, nothing inside where it is no constant. None where the enumeration declares none that converts here, whose value then
  // converts as its number does. direct: the code asks for the type, so one that is not marked implicit converts too, and in every
  // place for an `enum class`, which converts in no other way. cast: a cast, which gives an explicit type's own number.
  std::optional<std::optional<ConstValue>> constEnumConversion(const ConstValue& v, const Ty* t, bool direct, int depth, bool cast = false);
  // A kpp enum's method (or member operator) f run on the value self with args (thread B, 2026-11-12: they were no
  // constant): its body with `this` that value, as constEnumConstruct runs a constructor's. self is then the value
  // `this` was left with (what a method that is not const changed, for its caller to write where it was called on).
  // Its result, or a void value.
  // object: where that value stands. A method that is not const runs on it there, on a prvalue as a temporary of the full
  // expression, and on no lvalue whose place is not known. places, categories: the arguments'; result: as constCallOperator's.
  std::optional<ConstValue> constEnumMethod(FunctionDecl* f, ConstValue& self, const std::vector<ConstValue>& args, int depth, const ConstOperand* object = nullptr,
                                            const std::vector<std::optional<ConstPlace>>* places = nullptr, const std::vector<uint8_t>* categories = nullptr,
                                            ConstOperand* result = nullptr);
  // Whether the member function f, run on the object of an operand that is an lvalue or an xvalue and whose place is not
  // known, may change a copy of it: no constant (constWhy says it).
  bool constChangesCopy(const FunctionDecl* f, uint8_t category, const std::optional<ConstPlace>& place);

  // A place with the references on the way followed to what they refer to.
  static ConstPlace constResolve(ConstPlace p);

  // The place of the local or parameter an expression names (`count`, `(count)`), or nullopt.
  // The evaluation's own objects whose address it took (`&x`), by serial: where each is while it
  // lives. A run's locals are a frame, listed while it runs (ConstFrame), so that an Address into
  // one that ended is known as such, never read as what took its place.
  struct ConstStorage
  {
    std::vector<ConstBinding>* env = nullptr;
    size_t index = 0;
    uint32_t symbol = 0;
    const Ty* type = nullptr; // the whole object's
  };
  static std::unordered_map<uint64_t, ConstStorage>& constStorage();
  static std::vector<const void*>& constFrames();
  struct ConstFrame
  {
    explicit ConstFrame(const std::vector<ConstBinding>* env) { constFrames().push_back(env); }
    ~ConstFrame() { constFrames().pop_back(); }
  };

  // The file of the function running, for where the evaluation allocates and frees.
  static const ParsedFile*& constRunningFile();
  struct ConstRunning
  {
    explicit ConstRunning(const ParsedFile* file)
    {
      if (file)
        constRunningFile() = file;
    }
    ~ConstRunning() { constRunningFile() = outer; }

    const ParsedFile* outer = constRunningFile();
  };
  struct ConstWhere
  {
    const ParsedFile* file = nullptr;
    uint32_t token = 0;
  };
  ConstWhere constHere(const Expr* e) { return ConstWhere{constRunningFile(), e->token}; }
  // The innermost statement of the outermost evaluation that failed (runBuild's "build.kpp:12").
  static ConstWhere& constFailedAt();
  // The innermost expression of this thread's last evaluation that has no value (its file null: one outside the bodies the
  // evaluation ran), and the source from its first token to the end of its statement or line.
  static ConstWhere& constUnevaluated();
  static std::string constExpressionText(const ConstWhere& w);
  // "Build.kpp:12": the file's name and the line.
  static std::string constWhereText(const ConstWhere& w);

  // Memory the outermost evaluation allocated (C++20's transient allocation): one binding per
  // allocation, which nothing destroys on its own (an Address names it by serial, as a local's),
  // and where it was allocated and freed. All of it is freed before the evaluation ends.
  struct ConstAllocation
  {
    ConstWhere allocated, freed;
    bool array = false; // by new[]
    bool isFreed = false;
    // By malloc, calloc or realloc: bytes, untyped until a cast or a placement new gives them a
    // type (k objects of T, uninitialized; zero for calloc's).
    bool raw = false;
    bool zero = false;
    int64_t bytes = 0;
  };
  static std::vector<ConstBinding>& constHeap();
  static std::vector<ConstAllocation>& constAllocations();

  // The variables of static storage duration the outermost evaluation refers to where it holds no object (constStaticPlace):
  // a binding of each one's value, which no write reaches (constWrite), beside the variable, whose address an Address of
  // a place in the binding is (constStorageTarget). Begin and end with the evaluation, as its memory does.
  struct ConstStatics
  {
    std::vector<ConstBinding> bindings;
    std::vector<ConstTarget> variables;                    // bindings[i]'s
    std::unordered_map<const Decl*, std::vector<size_t>> of; // a declaration's bindings, one per instance of its class

    void clear()
    {
      bindings.clear();
      variables.clear();
      of.clear();
    }
  };
  static ConstStatics& constStatics();
  // An lvalue of static storage duration the run holds no place of (`FIRST`, `TABLE[1]`, `DERIVED.id`, `*where`), as a
  // place among the statics: what a reference bound to it refers to and a member function called on it runs on, so that
  // `&r` and `&this` are its address (`addr(FIRST) == &FIRST`), as in C++; they held a copy of its value, whose address
  // was the evaluation's (no constant). Nullopt for anything else (a bit field, a thread_local, a reference variable).
  std::optional<ConstPlace> constStaticPlace(Expr* x, const TypeContext& ctx, int depth);
  // The place among the statics of an Address of a variable of static storage duration, or of a part of one, whose type
  // is type (an element an iterator into a static array points at, constRangeFor); nullopt for anything else.
  std::optional<ConstPlace> constStaticTargetPlace(const ConstTarget& target, const Ty* type, int depth);

  // An Address of the object at place (a binding of a running frame, a part of it): the serial
  // its binding is named by from now on; of a static's (constStatics), the variable's address.
  ConstTarget constStorageTarget(const ConstPlace& place);
  static uint64_t constNewSerial();

  // An object that its constructor made where the evaluation had no place for it (`take(Node())`, `return Node();`). A pointer
  // to it, or to a part of it, taken meanwhile (`Node() : self(&this) {}`) names the storage it was made in, whose number the
  // value keeps (ConstValue::i): C++ makes the object at once where it is wanted ([dcl.init] 17.6.1), so where it is given its
  // place (constSettle), the pointers in it name that. A copy of it is another object: its pointers stay as they are
  // (constCopied), those of an object that has ended, no constant.
  static bool& constMadeApart(); // (whether the evaluation made such an object)
  static void constMadeIn(ConstValue& object, const ConstBinding& where);
  static bool constUnsettled(const ConstValue& v, int depth = 0); // (whether v is such an object, or holds one)
  static ConstValue constSettled(const ConstValue& v, const ConstTarget& at);
  static void constSettle(ConstBinding& b);
  static ConstValue constCopied(const ConstValue& v);

  std::string constStorageName(const ConstStorage& s);

  // The object an Address of storage names, while it lives; else nullopt, why naming it ("a read
  // of x, whose lifetime ended").
  static const ConstStorage* constStorageOf(uint64_t serial); // where the object so named stands, or stood last; null where nothing says
  const ConstStorage* constLiveStorage(const ConstTarget& t, const char* use);

  // The place an Address of storage points at (p of a pointer type, its pointee the place's type).
  std::optional<ConstPlace> constStoragePlace(const ConstValue& p, const char* use, int depth);

  // The first storage a value points at, in itself or its parts; null for none.
  const ConstStorage* constHeldStorage(const ConstValue& v, int depth = 0);

  // `malloc(n)`, `calloc(k, n)`, `realloc(p, n)`, `free(p)` at compile time: bytes from the
  // evaluation's own memory (which it must free before it ends, as new's), typed by the first cast
  // to T* (constTypeAllocation); free of what malloc did not allocate, twice, or of a pointer into
  // a block is an error, as delete's are.
  std::optional<ConstValue> constCAllocation(std::string_view name, const std::vector<ConstValue>& args, CallExpr* c, int depth);

  // Memory malloc allocated, untyped, given type t by the first cast to t* (or placement new of a
  // t into it): as many objects of t as fit, uninitialized (zero for calloc's); the pointer to the
  // first of them. Nullopt when p is no such memory (already typed: no new type for it).
  // retype: also bytes already typed (as chars), at their start, when no element was written yet.
  std::optional<ConstValue> constTypeAllocation(const ConstValue& p, const Ty* t, int depth, bool retype = false);

  // An object of t in malloc's bytes, as C++20 creates one there implicitly (an object of an
  // implicit-lifetime type: a scalar, an array, a class that is no union and has no virtual
  // function), run by no constructor: each scalar part unset, or zero for calloc's, so that a
  // member is written, addressed or made by placement new (`new (&node->value) T(...)` in a List
  // node); a class of another kind is one unset value, none of its members a constant.
  std::optional<ConstValue> constRawObject(const Ty* t, bool zero, int depth);

  // The type of the object an Address points at (its target's part, whatever the pointer's own
  // type says: `void*`), or null.
  const Ty* constPointedType(const ConstValue& p, int depth);

  // A scalar's value read as another scalar type of the same size (the bits kept: `memcpy` of a
  // uint32_t into a float), or nullopt.
  std::optional<ConstValue> constBitCast(const ConstValue& v, const Ty* to, int depth);

  // `memcpy(to, from, n)` and `memmove` of the evaluation's own objects, by their types: the whole
  // object when n is its size and both are of one type (its value copied), a scalar into another of
  // its size (its bits), or n bytes of elements of one type along two arrays (copied as if through
  // a buffer). Anything else is no constant: the evaluator has no bytes, only typed values.
  std::optional<ConstValue> constMemcpy(const ConstValue& to, const ConstValue& from, const ConstValue& count, int depth);
  // n numbers standing one after another in one array, copied into another at once (a String's characters): an element at a
  // time, each is a walk from its object to it. False, having done nothing, where they are not that.
  bool constCopyNumbers(const ConstValue& to, const ConstValue& from, size_t n, int depth);
  // The array that a place (one constResolve gave) is an element of; null when it is none.
  const ConstValue* constArrayAround(const ConstPlace& p);

  // `memcmp(a, b, n)` of chars (or other bytes) through any pointer the evaluation holds (a string
  // literal's, its own arrays', a constant's): the first difference's sign, as unsigned bytes.
  // Elements of a wider type are compared by no bytes the evaluator has: no constant.
  std::optional<ConstValue> constMemcmp(const ConstValue& a, const ConstValue& b, const ConstValue& count, int depth);
  // `memchr(p, c, n)` through any pointer the evaluation holds, as memcmp's: a pointer to the first
  // of the n bytes from p equal to (unsigned char)c (of p's element type), else a null pointer
  // (String::find). Elements wider than a byte: no constant.
  std::optional<ConstValue> constMemchr(const ConstValue& p, const ConstValue& byte, const ConstValue& count, int depth);
  // `strcmp(a, b)` as memcmp's, up to the terminating zero (Optional's enum from its name).
  std::optional<ConstValue> constStrcmp(const ConstValue& a, const ConstValue& b, int depth);
  // The pointer memcmp, memchr and strcmp read through: p's, an array given as it is pointing at its
  // first element; none for anything else.
  std::optional<ConstValue> constBytePointer(const ConstValue& p);
  // The byte i bytes on from p (constBytePointer's), as an unsigned byte; none where the evaluator
  // reads no element there or the element is wider than a byte (why: the function, for constWhy).
  std::optional<int> constByteAt(const ConstValue& p, int64_t i, const char* why, int depth);

  // `memset(to, c, n)` of the evaluation's own objects: n bytes of chars, or zero over whole objects
  // or elements (each value-initialized to zero). Anything else is no constant.
  std::optional<ConstValue> constMemset(const ConstValue& to, const ConstValue& byte, const ConstValue& count, int depth);

  // Whether the object at a resolved place may have its address taken: one the run made (a local,
  // a parameter, a temporary), the object a function runs on, or one in memory the evaluation
  // allocated. Not a copy the run holds of something else's (a reference it could not bind).
  static bool constAddressable(const ConstPlace& p);

  // The Text the arguments from `from` on make for a Text parameter (design.md 14), as code
  // generation builds it: each piece the address of its argument (a temporary of the full
  // expression for one that has no place) and the library's function appending it, the Text a
  // pointer to the pieces and their count. Nullopt for an argument that is no piece.
  std::optional<ConstValue> constTextOf(const std::vector<ConstValue>& values, const std::vector<std::optional<ConstPlace>>* places, size_t from, int depth);

  // The temporaries of the full expression being evaluated (constTemps), or null outside any.
  static std::vector<ConstBinding>*& constTempList();

  // The temporaries of one full expression (a statement's, a condition's, the outermost
  // evaluation's): objects the run made that no variable holds (a prvalue a reference parameter
  // binds, the object a member function runs on, a value discarded), destroyed when it ends
  // (constEndTemps), the last made first.
  struct ConstTemps
  {
    // ofRun: of a full expression that a function runs, not of the initializer of a variable of static storage.
    explicit ConstTemps(bool ofRun = true)
    {
      constTempList() = &list;
      constTempsOfRun() = ofRun;
    }

    ~ConstTemps()
    {
      constTempList() = outer;
      constTempsOfRun() = outerOfRun;
    }

    std::vector<ConstBinding> list;
    ConstFrame frame{&list};
    std::vector<ConstBinding>* outer = constTempList();
    bool outerOfRun = constTempsOfRun();
  };

  // Whether the full expression being evaluated is one that a function runs: a reference member that a default member
  // initializer binds to a temporary (`const Text& text = Text(1);`) refers to it. In the initializer of a variable of static
  // storage it keeps a copy, as the variable's value outlives the evaluation (constReferenceTo).
  static bool& constTempsOfRun();

  // The object of type t whose parts a list, or default member initializers, make one after the other. Each is written where
  // the object is, the rest unset, so that what makes the next one reads it ([dcl.init.aggr] 7: `P p{a, p.x * 2}`, and `i32
  // twice = this.count * 2;`; an unset one read is no constant, as C++ has it) or changes it (`P p{a, ++p.x}`). into: the
  // object's place. Without one the object has a place here where a default member initializer reads it, else none.
  class ConstParts
  {
  public:
    ConstParts(Impl& impl, const Ty* t, std::vector<const Ty*> partTypes, const ConstPlace* into, bool readsItself);

    // The next part's value.
    void add(const ConstValue& value);
    // Member i's from its default member initializer, else empty.
    std::optional<ConstValue> byDefault(const ConstClassLayout& layout, size_t i, int depth);
    size_t size() const { return this->parts.size(); }
    // The object, once every part is made.
    std::optional<ConstValue> object(const ConstClassLayout* layout);

  private:
    Impl& impl;
    const Ty* t;
    std::vector<const Ty*> partTypes;
    std::vector<ConstValue> parts;
    std::vector<ConstBinding> own;
    ConstFrame frame{&own};
    std::optional<ConstPlace> place;
  };

  // What a throw in a constant evaluation throws, and where, as the reason it is no constant:
  // `it throws RuntimeError("a negative value") (Html.kpp:12)`, the message read through the
  // object's what(); a string literal's text; `it rethrows` for `throw;`.
  std::string constThrown(ThrowExpr* t, const TypeContext& ctx, int depth);

  // A temporary of class t holding v, destroyed when the full expression ends: its place, or
  // nullopt where no full expression is being evaluated. kept: one that lives as long as the variable being declared (constKeeps).
  std::optional<ConstPlace> constMaterialize(const ConstValue& v, const Ty* t, bool kept = false);

  // A temporary that a reference is declared for (`const String& name = make().name;`), moved among env's objects, which
  // it ends with: the place `at` in it, there.
  ConstPlace constKeepTemporary(const ConstPlace& at, std::vector<ConstBinding>& env);

  // The class that a closure whose result type is not written returns by value, which its return statements copy or move
  // into; null for any other result.
  const Ty* constDeducedClassResult(const Ty* closure);

  // Whether destroying an object of type t runs code (a destructor of its own, a member's, a base's).
  bool constDestroyRunsCode(const Ty* t);

  // The object of type t whose value is v destroyed as the program destroys it: its destructor's
  // body run on it, then its members and its bases, the last first; an array's elements, the last
  // first. false: that is no constant (a destructor the evaluator cannot run). at: where the object
  // is (a local's binding, a heap block): its destructor runs on it there, so that the object's
  // pointers at itself (a List's sentinel, made in place) compare equal to its own addresses.
  bool constDestroy(const Ty* t, const ConstValue& v, int depth, const ConstPlace* at = nullptr);

  // The bindings env holds past mark ended, the last first: each object the run owns there
  // destroyed (run: false for a run that failed, which destroys nothing). false: a destructor is no
  // constant.
  bool constEndLocals(std::vector<ConstBinding>& env, size_t mark, int depth, bool run = true);

  bool constEndTemps(ConstTemps& temps, int depth, bool run = true) { return constEndLocals(temps.list, 0, depth, run); }
  // The references declared since env[from] to one of temps, which have ended with their full expression
  // (`const i32& r = Holder(5).ref();`): a use of one is no constant.
  void constEndReferences(std::vector<ConstBinding>& env, size_t from, const ConstTemps& temps);

  // The object `new T...` makes, of type t, from the new-expression's initializer: `T` default-
  // initialized, `T()` value-initialized, `T(a, b)` and `T{a, b}` from them.
  std::optional<ConstValue> constNewObject(NewExpr* n, const Ty* t, const TypeContext& ctx, int depth);

  // `new T(args)`, `new T[n]{...}`: an object, or n of them, in memory the evaluation allocates
  // (C++20's transient allocation: freed before it ends); a pointer to it, to the first of the n.
  // `new (p) T(args)`: the object made where p points.
  std::optional<ConstValue> constNew(NewExpr* n, const TypeContext& ctx, int depth);

  // `delete p`, `delete[] p` of memory `new` allocated: the object (each element, the last first)
  // destroyed, the memory freed. Null: nothing. Anything else is an error, as in C++20.
  std::optional<ConstValue> constDelete(DeleteExpr* d, const TypeContext& ctx, int depth);

  // build.kpp's description (GlobalScope::runBuild, design.md 12): a Project default-constructed,
  // its member configuration (when it has one: projectlib's has none, its build() describes every
  // configuration) the enumerator of that name, build(project) run on it, then describe(project),
  // whose String's characters are the answer; both destroyed after, so memory left allocated is an
  // error as in any constant. Nullopt with error, "Build.kpp:12: why", when that is no constant.
  std::optional<std::string> runBuild(std::string_view configuration, std::string& error, unsigned threads);

  std::optional<ConstPlace> constLocal(Expr* e, const TypeContext& ctx);

  // Whether e names, alone, an object of the running function itself: a local or a by-value
  // parameter, not a reference (what `return e;` moves).
  bool constOwnLocal(Expr* e, const TypeContext& ctx);
  // Whether e names an rvalue reference local or parameter (`C&& r`, possibly parenthesized): `return r;` moves from it.
  bool constRvalueReferenceLocal(Expr* e, const TypeContext& ctx);

  std::optional<ConstPlace> constThisPlace(const TypeContext& ctx);

  // The data member a member access or a name alone in a member function names: the walk's
  // binding, or, in a body no walk has typed yet (a constexpr member function of a class declared
  // further down, BoundingBox::isZeroSize called from a file walked first), the non-static data
  // member of that name in the class of the object the evaluation holds.
  Decl* constFieldNamed(Decl* resolved, const QualifiedName& name, const Ty* objectType);

  // calls: through member functions' reference results too (`result[i]` by an Array's operator[],
  // `front()`), which runs them: only where the expression is not evaluated for its value as well.
  // Whether expression e, a pointer, may point at an object of the evaluation (an Address of
  // storage): its type is a pointer and the run has locals. Only those are evaluated for a place.
  bool constPointsIntoStorage(Expr* e);

  // Whether evaluating e changes nothing (names, members, indexes, arithmetic, casts): what a place
  // is looked for by evaluating, and then evaluated again where it is no place, may be only that.
  bool constPure(Expr* e, int depth = 0);
  // The same of e converted to a scalar, a condition or an index: an object's conversion function runs code.
  bool constPureScalar(Expr* e);
  // Whether converting x, or an operator on it, may run code: it is an object, or of a type that is not known here.
  bool constMayRunCode(const Expr* x);

  // `it->member` of an iterator object (value v of expression e): its class's operator-> run on it
  // where it is (an lvalue's place, else a temporary), the pointer it gives; nullopt for no object.
  // e null: v is a value no expression names, what an operator-> gave: object is what it is there (objectGiven), then what
  // this operator-> gives, null where that is not known.
  std::optional<ConstValue> constArrowOf(Expr* e, const ConstValue& v, const TypeContext& ctx, int depth, std::optional<ConstPlace> place, const Ty*& object);

  // `o->f()`, `o->x` of an object of class type (expression e, its value v): operator-> run on it,
  // then on each class object one gives, down to the pointer whose object the member is of
  // ([over.ref] 1: `(o.operator->())->f()`); v when it is a pointer already; nullopt when no
  // pointer comes.
  std::optional<ConstValue> constArrowPointer(Expr* e, std::optional<ConstValue> v, const TypeContext& ctx, int depth, const std::optional<ConstPlace>& place = std::nullopt);

  // `hasher(key)`, `this->compare(a, b)`: an object of a class called, its operator() run on it where
  // it is (an lvalue's place, else a temporary), with the arguments where they are.
  std::optional<ConstValue> constCallObject(Expr* object, CallExpr* c, const TypeContext& ctx, int depth, std::optional<ConstPlace>* returnPlace = nullptr);
  // The same for a variable or parameter whose value is no constant (`make<f()>()` of an `F f`): its operator() runs without
  // it, as `a.size()` does, and gives a constant where it reads nothing of the object ([expr.const] 5).
  std::optional<ConstValue> constCallUnknownObject(Expr* object, CallExpr* c, const TypeContext& ctx, int depth, std::optional<ConstPlace>* returnPlace);
  // The same for an object already evaluated (`D()(held)`, UniquePtr's deleter): run where it is,
  // else as a temporary of the full expression.
  std::optional<ConstValue> constCallObjectValue(const ConstValue& object, std::optional<ConstPlace> place, CallExpr* c, const TypeContext& ctx, int depth,
                                                 std::optional<ConstPlace>* returnPlace = nullptr);
  // Whether c calls a value, a closure, an object or a function's address, and not a function that its callee names.
  bool constCallsValue(CallExpr* c, const TypeContext& ctx);
  // What callee, the expression a call is made on, gives: a function's address, or an object and in place where it is, when
  // the run holds it (its operator() runs there). A call in it that gives the object by reference runs once.
  std::optional<ConstValue> constCallee(Expr* callee, const TypeContext& ctx, int depth, std::optional<ConstPlace>& place);

  // ran: where e is a call it runs (calls) whose reference result is no place the run holds (a
  // reference into a global constant), that call's value, so that the caller takes it rather than
  // running the call again.
  std::optional<ConstPlace> constPlaceOf(Expr* e, const TypeContext& ctx, int depth, bool calls = false, std::optional<ConstValue>* ran = nullptr);

  // The place of the object e, which a member of it or a cast to a reference names: where e refers, or, of one that e makes
  // (`make().text`, `static_cast<const Line&>(make())`), as a temporary of the full expression. calls, ran: constPlaceOf's.
  std::optional<ConstPlace> constPlaceOfObject(Expr* e, const TypeContext& ctx, int depth, bool calls, std::optional<ConstValue>* ran);

  // An operand of class type that is an lvalue or an xvalue and more than named (`v[i]`, `v.front()`, `get(v)`, `*it++`,
  // `(a = b)`, `handle->self()`), for a function that takes it by reference: evaluated once, for the place it designates, the
  // operand's value read there (place: set), so that `this != &other` in String's operator= compares and what an operator
  // changes is the object; a reference result the run holds no place of gives the value the call computed. The outer
  // nullopt: e is no such operand (the caller evaluates it as before); the inner: no constant (the call ran, and is never
  // run again).
  std::optional<std::optional<ConstValue>> constPlacedOperand(Expr* e, const TypeContext& ctx, int depth, std::optional<ConstPlace>& place);
  // Whether e names an object and runs nothing: a name, `this`, a member of such, what such a pointer points at, an array's
  // element at an index that is one or a literal.
  bool constOnlyNames(Expr* e, int depth = 0);

  // The value at a place, unset included.
  std::optional<ConstValue> constPartOrUnset(const ConstPlace& place);

  // Whether p (resolved) is in memory the evaluation freed, the reason kept (a reference into a
  // Vector's block that a push_back reallocated: what it refers to is gone).
  static bool constFreedPlace(const ConstPlace& p, const char* use);

  // The value at a place, nullopt while unset.
  std::optional<ConstValue> constRead(const ConstPlace& place);

  // A value stored at a place (its parts on the way copied).
  bool constWrite(const ConstPlace& place, const ConstValue& v);
  // The same for the object that is made there, not a copy of v.
  bool constMakeAt(const ConstPlace& place, const ConstValue& v);

  // The width of field (a bit field's, else 0) in an object of class t, its bases searched.
  uint8_t constBitsOf(const Ty* t, Decl* field, int depth = 0);

  // The element a pointer into an array points at (nullopt one past the end).
  static std::optional<ConstValue> constDeref(const ConstValue& p);

  // `p + n`, `p - n`, `p - q`, `p == q`, `p < q` with p and q pointers into one array (one past its
  // end included), `p == nullptr` (never: a pointer into an array is not null).
  std::optional<ConstValue> constPointerArith(P op, const ConstValue& l, const ConstValue& r);

  // `strlen(text)` on a pointer into a char array (a string literal's): the chars before the
  // first zero. The interpreter's one function of the C library so far: the library's
  // StringView(const char*) counts with it.
  std::optional<ConstValue> constStrlen(const ConstValue& p);

  // `point.x`, `this->count`, `items[i].size`: the data member of an object the evaluation holds
  // (a local, `this`, a constant's value, a temporary).
  std::optional<ConstValue> constMemberRead(MemberExpr* m, const TypeContext& ctx, int depth);
  // A reference member's part is the address of what it refers to (`View(const int& r) : ref(r)`:
  // r's place, a global's address), so that reading or writing it later reaches that object as it
  // is then, where a copy of its value was kept (a silent wrong answer). constReferenceTo makes it
  // from what the initializer names or the object it makes (nullopt for a number and for what is
  // converted, kept as a copy; a call that ran gives its value), constRefersTo tells it from such a
  // copy, and constThroughReference takes a member's place to the referred object's (nullopt for a
  // global's, read by constMemberRead).
  // direct: of a constructor's initializer.
  std::optional<std::optional<ConstValue>> constReferenceTo(Expr* x, const Ty* reference, bool direct, const TypeContext& ctx, int depth);
  // What a reference given x names: x, or the one element of the list x where it is an object of the type referred to or of one
  // derived from it ([dcl.init.list] 3.9); null for any other list, which makes a temporary.
  Expr* constNamedBy(Expr* x, const Ty* reference, int depth);
  // What `T(x)` and `T{x}` name with T a reference type (castByName, listByName): x, where the list makes no temporary; else null.
  Expr* constNamedOperand(Expr* e, int depth);
  // The value of the temporary that the list `{x}` makes for a reference of type `type` (constNamedBy gave the list itself).
  std::optional<ConstValue> constListedFor(const Ty* type, Expr* list, bool direct, const TypeContext& ctx, int depth);
  // The one element of the list x where it is an object of a class, else null.
  Expr* constListedObject(Expr* x);
  // The reference (the address, as constReferenceTo's) to the object at `at`, or to its base's part; nullopt where that is
  // no object of the type referred to, which a temporary made of it is then.
  std::optional<ConstValue> constReferTo(const ConstPlace& at, const Ty* reference, int depth);
  // What a member of type t (a base, an element) given x holds: a reference to what x names, or an object made of it, at target
  // where the caller knows its place.
  std::optional<ConstValue> constMemberFrom(const Ty* t, Expr* x, const TypeContext& ctx, int depth, bool copyList, const ConstPlace* target = nullptr);
  bool constRefersTo(const ConstValue& part, const Ty* declared);
  std::optional<ConstPlace> constThroughReference(const ConstPlace& member, int depth, bool calls = false);
  // Whether x designates what a variable of static storage duration holds (a global, a static
  // member, a part of one), which no evaluation writes: a reference to it may keep its value, where
  // one to an object of the evaluation must keep its place. x without side effects (constPure).
  bool constDesignatesConstant(Expr* x, const TypeContext& ctx, int depth);

  // `items[i]` of an array the evaluation holds, `text[i]` through a pointer into one, `names[i]`
  // of a class by its operator[]: the element, its index checked.
  std::optional<ConstValue> constIndex(IndexExpr* x, const TypeContext& ctx, int depth);
  // Whether x is the built-in subscript of the pointer that its operand of a class converts to (GlobalScope::subscriptPointerOf):
  // `scoped[2]` of a class without an operator[], and `2[scoped]`, the walk's swap (indexFirst) leaving the class as the base (its
  // operator[] is a candidate only where it is the left operand, [over.match.oper] 3.1).
  bool constSubscriptConverts(IndexExpr* x, int depth);

  // A member operator of a class (`names[i]`: operator[]) run on an object the evaluation holds, where it is (place, when
  // known); objectType: the type of the expression that gives it (constObjectOf), by which the overload is chosen.
  std::optional<ConstValue> constOperatorCall(const ConstValue& object, const ConstOperand& operand, uint32_t name, Span<Expr*> args, const TypeContext& ctx, int depth,
                                              const Ty* objectType);

  // self: the object a member function runs on (`this`), the object it leaves after.
  // places: the arguments' places, for reference parameters (a reference parameter given none
  // gets a copy it may not write).
  std::optional<ConstValue> constRun(FunctionDecl* f, const std::vector<ConstValue>& args, TypeContext fctx, int depth, std::optional<ConstValue>* self = nullptr, const std::vector<std::optional<ConstPlace>>* places = nullptr, const std::vector<uint8_t>* categories = nullptr, const ConstPlace* selfPlace = nullptr, std::optional<ConstPlace>* returnPlace = nullptr);
  // Its run of the function's body (an answer keptCalls holds is its result).
  std::optional<ConstValue> constRunCall(FunctionDecl* f, const std::vector<ConstValue>& args, TypeContext fctx, std::optional<ConstValue>* self, const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories, const ConstPlace* selfPlace, std::optional<ConstPlace>* returnPlace);

  // Parameter p (not a pack) of a function or a constructor being run, of type `type`, bound in env
  // to argument i (its default when the call gives none), as constRun and constRunConstructor bind
  // them alike: a reference refers to the argument where it is (its base part), else to a temporary
  // of the caller's full expression (a prvalue the callee may move from, an object a conversion
  // makes), destroyed when that ends; a by-value one is copied by its class's copy constructor
  // (moved from an xvalue), and is the callee's to destroy once the evaluator knows it made it.
  // places, categories: the arguments' (constArguments'), either null where the caller has none.
  // p null: the parameter of a function that does not run yet (constMakeParameter).
  // false: no constant.
  // What constArguments gives for a DefaultArgumentExpr (design.md 32): no value, the parameter's default argument, which
  // constBindParameter evaluates as one left out at the end.
  ConstValue defaultArgumentMark() { return ConstValue::unset(types.unknown()); }
  bool isDefaultArgumentMark(const ConstValue& v) { return v.isUnset() && v.type == types.unknown(); }
  // Whether the copy of a function's definition that runs, whose parameter p is, holds a default argument for it that its walk typed:
  // not one that another declaration of the function gives.
  static bool holdsDefault(const ParamDecl* p) { return p->defaultValue && !p->inheritedDefault; }
  // Else the one that f, the function as the call names it, has for its parameter i (constDefaultOf), null where the call gives an
  // argument: the one at `at`.
  Expr* constDefaultLeftOut(FunctionDecl* f, size_t i, size_t at, const std::vector<ConstValue>& args, const Subst* subst);
  // The body of an enumeration's method or constructor that a constant evaluation runs, noted as run: the copy its walk typed
  // (constInstanceBody), for the arguments of a class template's instance around it.
  FunctionDecl* ranEnumBody(FunctionDecl* def, const Subst& instance);
  // A parameter's type as the function takes it: an array parameter is a pointer to its element.
  const Ty* constParameterType(ParamDecl* p, const TypeContext& fctx, int depth);
  bool constBindParameter(ParamDecl* p, const Ty* type, size_t i, const std::vector<ConstValue>& args, Expr* defaultValue, const TypeContext& fctx, int depth,
                          const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories, std::vector<ConstBinding>& env);
  // Binds a function's parameter pack to the arguments from taken on, which are then as many more as the pack has elements: all that are
  // left where it is the last parameter.
  bool constBindPackOf(ParamDecl* p, bool last, size_t& taken, const std::vector<ConstValue>& args, const TypeContext& fctx, int depth,
                       const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories, std::vector<ConstBinding>& env);
  // Binds a parameter pack to count arguments from the ith on, each to its element's type (packTy's): an object taken by value as
  // a parameter of its own is, copied or moved, and the callee's to destroy.
  bool constBindPack(ParamDecl* p, const Ty* packTy, size_t i, size_t count, const std::vector<ConstValue>& args, const TypeContext& fctx, int depth,
                     const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories, std::vector<ConstBinding>& env);
  // Binds a lambda's parameter, as a function's is where it is a reference or an object taken by value.
  bool constBindLambdaParameter(ParamDecl* p, const Ty* type, size_t i, const std::vector<ConstValue>& args, const std::vector<std::optional<ConstPlace>>& places,
                                const std::vector<uint8_t>& categories, const TypeContext& fctx, int depth, std::vector<ConstBinding>& env);
  // Whether a value of type t is an object that a constructor makes and a destructor ends: a class's, or a closure's (its
  // captures by copy).
  static bool isObjectType(const Ty* t);
  // Whether a and b are the closure types of one lambda (of two walks of the function it is written in).
  bool constSameLambda(const Ty* a, const Ty* b);

  // A parameter's or a local's binding: its declared type (the value's own for auto), and whether
  // it refers to the caller's object (a reference other than to const), which step 2 cannot
  // write through.
  ConstBinding constBinding(uint32_t symbol, const ConstValue& v, const Ty* declared);

  // `total += i`, `a = b`: the value stored in a local of the function being run, converted to its
  // type, which is the expression's value. A global, an object's member or what a reference
  // parameter refers to is no local of the run: no constant. where: the left operand's place, which
  // the expression designates (`const int& r = (a = 3);`), when it was assigned.
  std::optional<ConstValue> constAssign(BinaryExpr* b, const TypeContext& ctx, int depth, std::optional<ConstPlace>* where = nullptr);

  // `++i`, `count--`: the local stepped by one in its type; the new value, or the old one for the
  // postfix forms. An object of a class: its operator++ or operator-- run on it where it is. where:
  // the operand's place, which a prefix one designates (`const int& r = ++a;`).
  std::optional<ConstValue> constIncrement(UnaryExpr* u, bool increment, const TypeContext& ctx, int depth, std::optional<ConstPlace>* where = nullptr);
  // A unary operator on an enumeration operand that calls an operator function (`!flags`, `++d`):
  // that call's result (none when it is no constant), or nullopt for the built-in operator. result: as constCallOperator's.
  std::optional<std::optional<ConstValue>> constEnumUnary(UnaryExpr* u, P op, const TypeContext& ctx, int depth, ConstOperand* result = nullptr);
  // An operator on enumeration values that no walk decided (OperatorCall::Undecided): a template argument's in a
  // declaration, `Value<-S>` of `template<Sign S> Value<-S> negate(const Value<S>&)`, whose walk saw S's type depend on
  // the template. The operator function that the checker chooses for the values' types (Walker::undecidedOperator), a
  // comparison's rewritten and reversed ones among them, run on them as codegen runs it: its call's result (none when it is
  // no constant, or where C++ calls the operator ambiguous), or nullopt for the built-in operator.
  std::optional<std::optional<ConstValue>> constUndecidedEnumOperator(P op, const std::vector<ConstValue>& operands, const TypeContext& ctx, int depth);
  // A rewritten comparison's value from result, what its operator== or operator<=> gave ([over.match.oper] 9): `a == b` of a
  // reversed operator== its truth, `a != b` the opposite, a relation `result @ 0` (reversed: `0 @ result`), `a <=> b` of a
  // reversed operator<=> the order turned (`0 <=> result`).
  std::optional<ConstValue> constRewrittenComparison(P op, const ConstValue& result, bool reversed, const TypeContext& ctx, int depth);
  // A comparison through the function that takes its operands turned around (`a == b` as `b == a`): they are evaluated in the order
  // of its parameters, the first one's made before the other operand is evaluated. None where the function is not told.
  std::optional<std::optional<ConstValue>> constTurnedComparison(BinaryExpr* b, P op, const TypeContext& ctx, int depth);
  // A rewritten comparison of l and r, the operands of node, through f, which the walk chose for them (constOperatorCallee).
  std::optional<ConstValue> constRewrittenThrough(const BinaryExpr* node, P op, FunctionDecl* f, const Subst& args, const ConstValue& l, const ConstValue& r,
                                                  const ConstOperand* lo, const ConstOperand* ro, const TypeContext& ctx, int depth);

  static bool isAssignmentOperator(P op);

  enum class ConstFlow : uint8_t { Next, Returned, Break, Continue, Failed };

  // The answer of a run asked for its reference result as a place: none where it did not return, a value of type void where
  // the place was found, else the value of the constant the reference refers to (result, of type returns).
  std::optional<ConstValue> constReturnedPlace(ConstFlow flow, const std::optional<ConstPlace>& place, const std::optional<ConstValue>& result, const Ty* returns, int depth);

  // A case or default label of the switch body s that is not one of its statements, but inside
  // one (a label in a nested block, Duff's device): the runner finds labels among the body's own
  // statements only.
  static bool hasNestedLabel(Stmt* s, int depth = 0);

  // `for (auto v : range)` run at compile time: the body once per element, v declared as a local of
  // it would be (by value a copy, by reference the element). The range is an array (its elements
  // are places: `for (int& v : items)` writes them, and each is read as the body reaches it), a
  // brace list, or an object whose begin() and end() point into one array (InitializerList, Array,
  // StringView); such an object changed by the body makes no constant, since what its pointers
  // read is the array as it was.
  static constexpr uint32_t constRangeSymbol = 0xFFFFFFFDu;
  // The loop's iterator (`__begin`), and an element that its variable is declared with.
  static constexpr uint32_t constIteratorSymbol = 0xFFFFFFFBu;
  static constexpr uint32_t constElementSymbol = 0xFFFFFFFAu;
  // An expression naming a binding of the run that has no name in the program, as those: an lvalue of type t.
  struct ConstNamed
  {
    ConstNamed(uint32_t symbol, const Ty* t, uint32_t token);
    ConstNamed(const ConstNamed&) = delete;

    NamePart part;
    VariableDecl variable{};
    NameExpr name{};
  };
  // Whether a range-for's variable declared as `declared` refers to, or copies, an element that is an lvalue of its own
  // type (elementTy, what `*__begin` gives), which the loops do themselves; any other is declared (constDeclareAlone).
  bool constElementIsOfVariable(const Ty* elementTy, const Ty* declared);
  // The loops' own binding of a range-for's variable v, of the written type declared, to an element (of the type element, an
  // lvalue's a reference): what names v while the loop runs is typed by its declaration.
  void constNameElement(VariableDecl* v, const Ty* declared, const Ty* element, ConstBinding& variable);
  // v declared, a full expression of its own: its temporaries end with it, but the ones that it refers to. init: a range-for's
  // element (`for-range-declaration = *it;`, [stmt.ranged] 1), or null for v's own initializer.
  ConstFlow constDeclareAlone(VariableDecl* v, Expr* init, const TypeContext& ctx, std::vector<ConstBinding>& env, int depth);
  // The type that the range-for's variable v, or the object that its structured binding names, has for an element of the type element
  // where declared, its written type, has an `auto`. Null where it has none, or the element does not tell.
  const Ty* constElementSeen(VariableDecl* v, const Ty* declared, const Ty* element);
  // A range-for over a range whose begin() and end() are iterator objects (a Deque's, a Map's): the
  // iterator and the end held as locals of the loop, `it != end`, `*it` and `++it` run by the
  // iterator's class on them where they are; the variable refers to what `*it` refers to (or is a
  // copy of it).
  ConstFlow constRangeForIterators(RangeForStmt* r, const TypeContext& ctx, std::vector<ConstBinding>& env, std::optional<ConstValue>& result, int depth, const ConstValue& begin, const ConstValue& end, const Ty* declared, uint32_t name);

  ConstFlow constRangeFor(RangeForStmt* r, const TypeContext& ctx, std::vector<ConstBinding>& env, std::optional<ConstValue>& result, int depth);
  ConstFlow constForConstexpr(ForConstexprStmt* f, const TypeContext& ctx, std::vector<ConstBinding>& env, std::optional<ConstValue>& result, int depth);
  bool constForConstexprElements(ForConstexprStmt* f, const TypeContext& ctx, std::vector<const Ty*>& out, int depth);
  // Its elements, each with the body typed for it. False, with the reason, where they are not known here.
  bool constForConstexprBodies(ForConstexprStmt* f, const TypeContext& ctx, std::vector<std::pair<const Ty*, Stmt*>>& out, int depth);
  // A local's declaration run: its binding pushed on env (a reference's to the place it refers to),
  // a structured binding's hidden object and names (constBindNames). given: what initializes it in place of its
  // initializer (a range-for's element).
  ConstFlow constDeclare(VariableDecl* v, const TypeContext& ctx, std::vector<ConstBinding>& env, int depth, Expr* given = nullptr);
  // A reference declared of another type than its initializer's, no base of it (`const f64& x = count;`, `const Name& n =
  // text;`, [dcl.init.ref] 5): its binding, to what a conversion function of the initializer's class refers to, else to a
  // temporary converted from it, which lives as long. direct: `const Name& n(text);` (constBoundFrom). None: no such reference.
  std::optional<ConstFlow> constDeclareConverted(uint32_t symbol, const Ty* type, Expr* init, bool direct, const TypeContext& ctx, std::vector<ConstBinding>& env, int depth);
  // The reference named symbol, bound to what bound says, declared in env.
  ConstFlow constDeclareBound(uint32_t symbol, const Ty* type, const ConstBound& bound, std::vector<ConstBinding>& env);
  // `return value;` of a function returning a reference, which bound says what is bound to: no constant where that ends with it.
  ConstFlow constReturnBound(const ConstBound& bound, Expr* value, const TypeContext& ctx, std::optional<ConstValue>& result);
  // The names of `auto [a, b] = e;` once its hidden object is bound at env[hidden]: each refers to
  // its part (an element, a data member of the class holding them), a tuple-like one is
  // `auto&& a = get<i>(e)` declared (Walker::tupleBindings). The binding at hidden becomes the
  // hidden object (constHiddenSymbol, hiddenOf v). False when that is no constant.
  // seen: the object's type as the code sees it, null where that is not known.
  bool constBindNames(VariableDecl* v, std::vector<ConstBinding>& env, size_t hidden, const Ty* seen, const TypeContext& ctx, int depth);

  // One statement of a body run at compile time (design.md, "Compile-time evaluation", steps 1 to
  // 4): blocks, returns, if and if constexpr, locals, assignments and ++/-- of them as expression
  // statements, for, while, do and range-for loops with break and continue, switch with
  // fallthrough and default, static_assert (checked where it is written) and assert. Anything else
  // (goto, try, a static local) makes the call no constant.
  ConstFlow constStatement(Stmt* s, const TypeContext& ctx, std::vector<ConstBinding>& env, std::optional<ConstValue>& result, int depth);

  ConstFlow constStatementIn(Stmt* s, const TypeContext& ctx, std::vector<ConstBinding>& env, std::optional<ConstValue>& result, int depth);

  // The variables and parameters of a run, env's as this begins, whose names a block's declarations hide: they go without them
  // until the block ends, for a name is looked for among them first (constName, constLocal). Until 2026-12-24 the variable was
  // found, silently: `const i32 Count = 9; if (large) { enum { Count = 7 }; sum += Count; }` added 9 at compile time and 7 at
  // run time (spec language/constants_and_enumerators_of_blocks_hide_each_other).
  struct ConstHidden
  {
    explicit ConstHidden(std::vector<ConstBinding>& env) : env(env), until(env.size()) {}
    ~ConstHidden() { show(); }
    ConstHidden(const ConstHidden&) = delete;
    ConstHidden& operator=(const ConstHidden&) = delete;

    void hide(uint32_t symbol);
    void show();

    std::vector<ConstBinding>& env;
    const size_t until;
    std::vector<std::pair<size_t, uint32_t>> named; // the hidden ones' places in env, and their names
  };
  static constexpr uint32_t constOutOfSightSymbol = 0xFFFFFFFBu;

  // The names a statement of a block declares for the statements after it, as the walk has them (pushVisibleLocalAlias): a
  // local class, enumeration or alias, the enumerators of a `using enum Kind;`, the declaration a `using sp::Level;` names,
  // a `using namespace Verse;`. names starts as base's locals the first time, and inner (base with them) reads them.
  // Each of them that has the name of a variable or parameter of the run hides that one: hidden.
  // Whether d, which a statement of a function declares, exists where the constant ctx runs it: false where a `when` declares it whose
  // condition is false (design.md 19), nothing where that cannot be told.
  std::optional<bool> constExists(const Decl* d, const TypeContext& ctx, int depth);
  void constDeclaredNames(Stmt* s, const TypeContext& base, std::optional<LocalStack>& names, TypeContext& inner, ConstHidden& hidden);

  // The variables that s declares, a declaration statement, a range-for's variable or null, where one's name hides a name that
  // inner has of the blocks around: the types written behind it, and a lambda called where it is written, look for their names
  // there and not among the run's variables (`enum { Count = 9 };`, and in a block `constexpr i32 Count = 7; Fixed<Count>`).
  // Asked for behind the declaration, whose own type may have the hidden name (`const Kind Kind = Kind::B;`). names starts as
  // inner's the first time, and inner reads them.
  void constVariableNames(Node* s, std::optional<LocalStack>& names, TypeContext& inner);

  // The context of a for constexpr's body in one round: around with the loop's variable, a template parameter, bound to the
  // element, as the code generator binds it. It hides a variable of env, the run's, that has its name.
  struct ConstLoopElement
  {
    ConstLoopElement(Impl& impl, const ForConstexprStmt* f, const Ty* element, const TypeContext& around, std::vector<ConstBinding>& env);
    ConstLoopElement(const ConstLoopElement&) = delete;

    Subst bound;
    LocalStack locals;
    TypeContext ctx;
    ConstHidden hidden;
  };
  // A statement of a switch's body. One of a for constexpr that writes cases is there once for each element of the loop
  // (design.md 8.2: the cases, and a `break` there, are the switch's).
  struct ConstSwitchPart
  {
    Stmt* s = nullptr;
    ForConstexprStmt* loop = nullptr;
    const Ty* element = nullptr;
    size_t round = 0; // (of the loop: two elements may be of one type)
  };
  bool constSwitchParts(BlockStmt* body, bool implicitBreaks, const TypeContext& ctx, std::vector<ConstBinding>& env,
                        std::vector<ConstSwitchPart>& out, int depth);

