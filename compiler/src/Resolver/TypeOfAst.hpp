// GlobalScope::Impl, phase 2, types: part of the class's body, included in it in GlobalScopeImpl.hpp,
// its definitions in TypeOfAst.cpp (resolver.cpp split, 2026-11-05, moved without a change).
  // ---------------- phase 2: types ----------------

  struct ConstPlace;
  struct ConstBinding // a parameter's or a local's value while a function runs at compile time
  {
    uint32_t symbol;
    ConstValue value;
    const Ty* type = nullptr; // what an assignment converts to
    bool writable = true;     // false for a const one, a reference to const, a copy for a reference
    // A reference bound to a place: the locals it is in (this function's or a caller's, which
    // outlive it), the binding and the part; value then unused.
    std::vector<ConstBinding>* aliasEnv = nullptr;
    size_t aliasIndex = 0;
    ConstPath aliasPath;
    uint8_t aliasBits = 0; // a structured binding of a bit field: its width, which a write through it fits to
    // The part is a mutable member's (ConstPlace::mutablePart), which the reference names as not const: written through it
    // though the object around it is const (`Part& part = fixed.changing;`).
    bool aliasMutable = false;
    // A function parameter pack (`Args&&... args`): value's parts are its elements, read only one
    // at a time, by a pack expansion (constExpand). packPlaces: where each element's argument is
    // (env null: nowhere the run holds), which a reference element refers to.
    bool pack = false;
    bool constCopies = false; // (a pack that a lambda holds copies of which is not mutable: LocalStack::Item)
    std::vector<ConstPlace> packPlaces;
    bool packElement = false; // one element of a pack, over the pack while a pattern runs (constExpand)
    // Its address was taken (`&x`): the serial an Address names it by (constStorage).
    uint64_t serial = 0;
    // An object the run made and destroys when the binding ends (constEndLocals): a local, a
    // by-value parameter, a temporary, a reference's that extends its life. Not a reference's that
    // copies an lvalue it cannot alias, nor `this`.
    bool owns = false;
    // A temporary that lives as long as the variable whose initializer makes it (constKeeps), which constKeepBound moves
    // among the variables.
    bool kept = false;
    // A temporary that is the array of an InitializerList (constInitializerList), which lives as long as the list does where
    // the list is a variable (constKeepListArrays).
    bool listArray = false;
    // The hidden object of `auto [a, b] = e;` (the declaration, whose name it has none of): what a
    // tuple-like binding's get<i>(object) names (Walker::tupleBindings).
    const Decl* hiddenOf = nullptr;
    // A reference parameter that holds its argument's value (a prvalue's, `max(1, 2)`: a temporary
    // of the caller's full expression): a reference result to it is that value, not one to a local
    // of the call.
    bool referenceToTemporary = false;
    // A reference to a temporary whose full expression has ended (constEndReferences): it refers to nothing.
    bool ended = false;
    // Its declaration (a local's VariableDecl, a parameter's ParamDecl): what an argument naming it
    // is typed by when a call's template arguments are deduced (constBindTemplate), over anything
    // of its name the scope declares.
    Decl* decl = nullptr;
    // The type that the run gives that declaration where its own does not tell it: a range-for's `auto` variable, a lambda's
    // parameter, a variable declared with an `auto`; of the names of a structured binding the object's. What names it is typed by
    // it (constNames).
    const Ty* deduced = nullptr;
    // Of a copy that `[n = e]` makes, which deduced has const where the lambda is not mutable: the variable's own type, `decltype(n)`.
    const Ty* ofVariable = nullptr;
  };
  // A class, alias or variable template where a written name names it with arguments: its parameters bound to what the name gives them
  // and to their defaults, those of the templates around it too.
  struct TemplateUse
  {
    // One of them is decided by a template's parameter still; one forms nothing, the others known; each is known.
    enum class Arguments : uint8_t { Open, Failed, Known };
    const NamePart* part = nullptr; // the part of the name asked about, which has the arguments: no other name that is converted with it
    Decl* of = nullptr;             // the template, of a class its definition; null: none, or its arguments cannot be told
    Subst subst;
    Arguments arguments = Arguments::Open;
    size_t written = 0;             // how many of its parameters the name gives the arguments, those around it counted; the others' are defaults
    const Ty* type = nullptr;       // what the name is, a class or an alias's type
    VariableDecl* source = nullptr; // of a variable template the declaration that they pick, its own parameters bound in chosen
    Subst chosen;
  };
  struct TypeContext
  {
    Scope* scope;
    const LocalStack* locals;
    const Subst* subst;
    const std::vector<Token>* tokens = nullptr; // For evaluating array bounds written as literals.
    std::string_view text;
    std::vector<ConstBinding>* env = nullptr; // The parameters and locals of a function running at compile time.
    const Ty* returnType = nullptr;          // That function's declared result type (`return {a, b};`).
    // That function's reference result wanted as a place (`result[i] = x` through operator[]).
    std::optional<ConstPlace>* returnPlace = nullptr;
    // That function's named return variable (NRVO, constNamedReturn): `return v;` of it is the result.
    const VariableDecl* namedReturn = nullptr;
    FunctionDecl* function = nullptr; // Whose parameters a trailing return type names (`-> decltype(callable())`).
    // The variable template whose initializer is evaluated under subst (`hasBegin<Vector<int>>`):
    // a requires-expression in it holds or not for these arguments, whatever its last typing left.
    Decl* variableTemplate = nullptr;
    // One element of a pack expansion typed (TemplateArgs::elementPacks): the packs whose mentions
    // here name the element at elementIndex, subst binding them whole. Only the pattern's own
    // nodes see it: a context made for a declaration they name starts without it.
    const std::vector<Decl*>* elementPacks = nullptr;
    uint32_t elementIndex = 0;
    // Where a function runs at compile time: the elements that the patterns around this code run for, the outermost first. A lambda in
    // a pattern typed there is those elements' closure (Walker::expansionTrail).
    const std::vector<uint32_t>* trail = nullptr;
    // The element is itself the expansion of another pack (`Row<Opt<Us>...>` given `Ts...` for its Us): what the pattern makes of
    // it is one too.
    bool openElement = false;
    // Set to the template that the name converted names at the part asked about (typeOfTypeDecl): Impl::templateUse's.
    TemplateUse* templateUse = nullptr;
    TemplateUse* useOf(const NamePart& part) const { return templateUse && templateUse->part == &part ? templateUse : nullptr; }
    // The arguments behind the name converted, made already: those of `T::template With<U>`, once T is known (memberApplied). The
    // name's last part holds none then.
    const std::vector<const Ty*>* given = nullptr;
    // What is converted is a part of a type, a type argument, a function's result or parameter (partType): a template's name without
    // its arguments is no type there. Elsewhere it may stand for one whose arguments an initializer gives, or for the template.
    bool ofPart = false;
    // What `this` is in the code of a walk that asks (Walker::ctx, its thisType). Null: what Impl::thisIn tells by the code.
    const Ty* thisType = nullptr;
    // What is converted is a type that arguments are matched with, a function's parameter or a partial specialization's argument, or what
    // an alias stands for there. An expression whose type a template's parameters decide has none yet and gives them nothing
    // ([temp.deduct.type] 5.2): it is a parameter without a declaration, types.param(nullptr), where the template's own walk has a
    // stand-in for it, T for the `h.count` of a `T& h`.
    bool matched = false;
  };

  // The context of d's own code (its signature, its initializer, its body) under subst: where d is (lexicalScopeOf), d itself
  // (locals.code) and the file it is written in (locals.writtenIn). definition: d's, for the code of that one, which a
  // member's defined out of its class has in d's scope and in a file of its own. locals: d's own names, to which those are
  // added that the functions around d declare before it. Until 2026-12-24 they were not: a constant that called a static member
  // function of a function's class took `sizeof(Local::Cell)` there of the program's class Local, silently.
  TypeContext contextOf(Decl* d, LocalStack& locals, const Subst* subst, const Decl* definition = nullptr)
  {
    const ParsedFile* file = (definition ? definition : d)->file;
    locals.writtenIn = file;
    locals.code = d;
    locals.codeKnown = true;
    putEnclosingLocals(d, locals);
    locals.typeOf = LocalStack::aliasOf(d);
    return TypeContext{lexicalScopeOf(d), &locals, subst, file ? file->tokens : nullptr, file ? file->text : std::string_view()};
  }

  // The type that v's declaration writes, in inside, the context of that declaration (contextOf), whose locals own are: v's name in
  // it is not v, which is declared after its type (`decltype(queue) queue;`, `Row<T, 2> Row;`).
  const Ty* writtenType(const VariableDecl* v, LocalStack& own, const TypeContext& inside, int depth)
  {
    const Restore named(own.typeOf, std::exchange(own.typeOf, LocalStack::typedBy(v, v->type)));
    return convertType(v->type, inside, depth);
  }

  // The context the values of e's enumerators are evaluated in: e's own code, where its enumerators name one another.
  TypeContext enumeratorsContext(EnumDecl* e, LocalStack& locals)
  {
    TypeContext ctx = contextOf(e, locals, nullptr);
    if (e->ownScope)
      ctx.scope = e->ownScope;
    return ctx;
  }

  // What ctx's names are looked up with: its locals, or where it has none those of code that is not known, of the file its scope
  // tells.
  LocalStack localsOf(const TypeContext& ctx) { return ctx.locals ? *ctx.locals : LocalStack::unknown(privateFileFor(ctx.scope)); }

  // What a mention of template parameter d names, subst binding it to bound: under ctx's pack
  // element (an expansion's pattern), the element of a pack it expands; bound otherwise.
  static const Ty* elementOf(const Decl* d, const Ty* bound, const TypeContext& ctx);
  // What template parameter d is where ctx's code names it: what ctx.subst binds it to, or its own type, a pack's an element of it:
  // an expansion around the name has the mark (Ty::isExpansion).
  const Ty* parameterNamed(Decl* d, const TypeContext& ctx);

  // Lookup.hpp's lookups of a name and of a type's name, written in ctx's code.
  Lookup lookupQualified(const QualifiedName& name, const TypeContext& ctx, int depth)
  {
    return lookupQualified(name, ctx.scope, ctx.locals, depth, ctx.subst, ctx.elementPacks, ctx.elementIndex);
  }
  Lookup lookupTypeName(const NamedType* t, const TypeContext& ctx, int depth)
  {
    return lookupTypeName(t, ctx.scope, ctx.locals, depth, ctx.subst, ctx.elementPacks, ctx.elementIndex);
  }

  // Whether a qualified name written as a type (`typename T::type`, or without `typename`, which kpp needs nowhere: `T::type`,
  // `T::big`) names something under ctx's substitution: with `typename` a type that forms; without, a type that forms or a
  // member that is no type (a constant, `EnableIf<T::big>`); one the substitution leaves dependent too (nothing tells yet).
  // A member its class does not have, or one of a type that is no class (`T::type` with T = double), names nothing: C++'s
  // substitution failure ([temp.deduct] 8).
  bool qualifiedNameForms(NamedType* n, const TypeContext& ctx, int depth);
  // Whether what n, an argument that partial specialization c writes, names forms in ctx, which has the arguments deduced: each
  // decltype, and each type or constant that one of c's parameters qualifies, for each element of an expansion.
  bool namesForm(Node* n, Decl* c, const TypeContext& ctx, int depth);
  // Whether qualified name n's qualifier names one of params by its spelling (`T::type`, `Outer<T>::Inner`, `Table<N>::type`):
  // a name whose meaning the arguments decide.
  static bool qualifierNamesParam(const NamedType* n, Span<Decl*> params);
  // The first qualified name that type n (or a parameter's) writes in a template argument list (inArguments: n is in one), with or
  // without `typename`, that one of params qualifies and that names nothing under ctx's arguments (qualifiedNameForms), though the
  // type may drop it: `VoidT<T::type>*` holds T::type, `typename AlwaysVoid<T::type>::type` and `EnableIf<T::big>::type` too,
  // `T::type*` none (the type itself names it, and namesMissingMember sees it). In an expansion's pattern it is each element's,
  // `VoidT<typename Ts::type...>*`. Null: each names something.
  NamedType* nameNotFormed(Node* n, Span<Decl*> params, const TypeContext& ctx, bool inArguments = false, int depth = 0);
  // Whether what type n writes forms under ctx, which binds every parameter, C++'s substitution failure if it does not
  // ([temp.deduct] 8), anywhere in it, also where the type drops it (`VoidT<Size<T::count>>`):
  // - a constant given to a template (`Helper<Data (*)(), &T::info>`, `Size<sizeof(T::field)>`, `Size<T::count>`) or an array's
  //   length (`char (*)[sizeof(T::field)]`): one that has no type (`&T::info` where T has no info), whose type does not
  //   convert to its parameter's (an `i32 (*)()` is no `Data (*)()`) or whose value its parameter cannot hold does not.
  //   Undecided: it has a type that converts and no value the compiler found, which tells nothing, so an error where the
  //   answer decides.
  // - an alias template's type under the arguments written for it (`InfoOf<T>*` with `using InfoOf = Helper<Data (*)(),
  //   &T::info>`), a variable template's, and the arguments that a name leaves to a template's defaults (`S<T>` with `typename U =
  //   typename T::Own`): one that does not form, or that writes such a constant or name, does not (usedForms).
  // - a member named through a class that a parameter decides (`typename T::Id`), or in such a constant or a decltype: one
  //   that code may not access does not. code: the declaration that writes n, a function template, a partial specialization
  //   or an alias template; null: the access of n's own names is checked otherwise.
  // - all of it in the types that a decltype's or a constant's expression writes too (expressionTypesForm).
  // naming: only what names one of its parameters; null: each.
  enum class Formed : uint8_t { No, Undecided, Yes };
  // Beside the answer: the constant that is undecided (constWhy: the reason), or why n does not form, where that is known
  // ("Secret::info is private"). unreached: only as it names a member through a base that is not accessible, which
  // throughBases, set by who asks, lets pass (chooseAmong).
  struct FormingNote
  {
    Node* undecided = nullptr;
    std::string why;
    bool unreached = false;
    bool throughBases = false;
    FormingNote* asked(const FormingNote* note) { throughBases = note && note->throughBases; return this; }
  };
  Formed writtenForms(Node* n, Decl* code, const Subst* naming, const TypeContext& ctx, int depth, FormingNote* note = nullptr);
  // Whether the type t may be that part of a compound type (`T*` of a T that is no reference).
  bool roleForms(TypeRole of, Type* t, const Subst* naming, const TypeContext& ctx, int depth, FormingNote* note);
  // The same of the types that expression e writes (`static_cast<InfoOf<T>*>(nullptr)`, `sizeof(InfoOf<T>)`, the qualifier of
  // `InfoOf<T>::value`), for each element where it expands a pack; a lambda and a requires-expression in it are none of its
  // parts ([temp.deduct] 9, [expr.prim.req] 5).
  Formed expressionTypesForm(Node* e, Decl* code, const Subst* naming, const TypeContext& ctx, int depth, FormingNote* note);
  // The same of argument index of part `part` of named's name, beside what is told of the arguments before it (all).
  void argumentTaken(NamedType* named, size_t part, size_t index, Decl* code, const Subst* naming, const TypeContext& ctx, int depth, FormingNote* note,
                     Formed& all);
  // The same of one constant: value, the argument index of part `part` of the name of; an array's length where of is null.
  void constantTaken(Node* value, NamedType* of, size_t part, size_t index, Decl* code, const Subst* naming, const TypeContext& ctx, int depth,
                     FormingNote* note, Formed& all);
  Formed constantForms(Node* value, Decl* code, NamedType* of, size_t part, size_t index, const TypeContext& ctx, int depth, FormingNote* note);
  // Whether value names a parameter that naming binds, or one of the function code whose type does (`Num<sizeof(h[1])>` beside a `T h`).
  bool namesArguments(Node* value, const Subst& naming, const Decl* code);
  // Whether the evaluator may give value's constant without a look at a part of it, which only a walk judges then: what stands beside
  // `&&`, `||` or `?` (`N > 0 || T::LIMIT > 4`).
  static bool leavesPartsOut(Node* value);
  // Whether e, which a walk has typed, reads a variable that no constant expression reads ([expr.const] 5.9), whatever its other parts
  // are: a parameter, a field, or a variable that is neither const nor constexpr. Such an e is no constant, where one that the
  // evaluator has no value for may be.
  bool readsNoConstant(Expr* e, const TypeContext& ctx, int depth);
  // The same of the template that the parts of named up to `part` name, for the arguments that they give it (usedForms).
  void templateTaken(NamedType* named, size_t part, const TypeContext& ctx, int depth, FormingNote* note, Formed& all);
  // What a template writes that does not form for the arguments of a use, its default argument, the type of its constant parameter, or its
  // type: written in code, whose parameters are bound in arguments, those before parameter (null: all of them).
  struct UnformedPart
  {
    Decl* code = nullptr;
    Node* written = nullptr;
    TemplateParamDecl* parameter = nullptr;
    Subst arguments;
  };
  // Whether what the template of a use writes in terms of its parameters forms for their arguments: the defaults that the name leaves to
  // it, the types of its constant parameters, and an alias's or a variable's type. (An argument that the name writes is told there.)
  Formed usedForms(const TemplateUse& use, FormingNote* note, UnformedPart* part = nullptr);
  Formed computeUsedForms(const TemplateUse& use, FormingNote& note, UnformedPart& part);
  // What is wrong in them, in words: the first name there whose template refuses its arguments (refusedInUse: "a template argument
  // narrows 300 to uint8, Small's N"), why one of them forms nothing (whyUnformed), or the constant in a default that the compiler could
  // not evaluate (whyUndecided): which type `Cell<i32>` is with it, nobody knows, and `Of<Cell<i32>>` would be the primary's.
  struct UseFault
  {
    std::string words;   // empty: nothing
    bool noType = false; // an alias template's own type forms none (Walker::formsNoneText has the words)
  };
  UseFault useFault(const TemplateUse& use);
  UseFault computeUseFault(const TemplateUse& use);
  std::string refusedInUse(const TemplateUse& use);
  std::string whyUnformed(const FormingNote& note, const UnformedPart& part);
  std::string whyUndecided(const UnformedPart& part);
  std::string noDefaultConstantText(const TemplateParamDecl* p, const std::string& why);
  std::string parameterText(const TemplateParamDecl* p);
  // The answers to both, kept for the use's arguments as a declared type is (declaredShards): a template whose defaults name another one
  // twice (`typename A = typename Step1<T>::Type, typename B = typename Step1<T>::Type`) would be asked twice as often for each step.
  struct UseTold
  {
    Formed formed = Formed::Yes;
    FormingNote note; // (undecided: none, the name that the asker has is)
    UnformedPart part;
    UseFault fault;
  };
  enum class UseAsked : uint8_t { Forms, FormsThroughBases, Fault };
  struct UseAnswer
  {
    bool same(const TemplateUse& use, UseAsked what, bool inAssert) const
    {
      return of == use.of && written == use.written && asked == what && exact == inAssert && sameArguments(&subst, &use.subst);
    }

    Decl* of;
    Subst subst;
    size_t written;
    UseAsked asked;
    bool exact; // a static_assert's (exactLayoutOnly)
    size_t hash;
    UseTold told;
    std::vector<CollectedUse> uses;
    Nesting needed;
  };
  KeptShard<UseAnswer> useShards[16];
  // What compute tells of the use, or what is kept of it. A question asked again in its own computation (a default that names its own
  // template with the same arguments), or nested too deep, is cut: undecided, without words.
  UseTold toldOfUse(const TemplateUse& use, UseAsked asked, const std::function<void(UseTold&)>& compute);
  struct UseInProgress
  {
    const TemplateUse* use;
    UseAsked asked;
    int level;
  };
  static thread_local std::vector<UseInProgress> usesInProgress;
  // The parameters of the template of a use, a class's with those of the classes around it.
  static Span<Decl*> parametersOfUse(const TemplateUse& use) { return use.of->kind == NodeKind::ClassDecl ? effectiveParams(use.of) : use.of->templateParams; }
  // How the name t uses template def, which argumentsTemplate or templateAt found it to name with the arguments of its last part.
  TemplateUse templateUse(NamedType* t, Decl* def, const TypeContext& ctx, int depth);
  // Sets use, where one is asked for, to the template of with these arguments, its parameters bound to them; the first written ones are
  // the name's.
  void noteUse(TemplateUse* use, Decl* of, const Subst& bound, size_t written, const std::vector<const Ty*>& args);
  TemplateUse::Arguments argumentsFormed(const std::vector<const Ty*>& args);
  // params bound to args, one each, a pack at the end to those that are left; as far as there are any.
  Subst boundTo(Span<Decl*> params, const std::vector<const Ty*>& args);
  // Whether t is a type or a constant that forms, one that a parameter decides too.
  bool typeForms(const Ty* t);
  // The names of the parameters that are in scope where template d writes the default or the type of its parameter `before`: those of the
  // templates around it, and its own before that one; null: all of them.
  LocalStack parametersOf(Decl* d, const TemplateParamDecl* before);
  // The template whose parameters the arguments of t's last part meet, found being what t names (an alias's own name in its
  // type is what is around the alias; a class template's parameters are its primary's, an enclosing class template's first,
  // first of them, which the name does not write; a variable template's its primary's; a template template parameter's are those
  // of the template that subst binds it to): null where t names no class, alias or variable template.
  Decl* argumentsTemplate(NamedType* t, const Lookup& found, const Subst* subst, Span<Decl*>& params, size_t& first);
  // How many arguments the class, alias or variable template def, whose parameters are params with those of the template around it
  // first, takes at least: the last of its own without a default, on any declaration of it.
  size_t requiredArguments(Decl* def, Span<Decl*> params, size_t enclosing);
  // How many template arguments part writes with the elements of its expansions; nullopt where ctx does not have them all.
  std::optional<size_t> writtenArguments(const NamePart& part, const TypeContext& ctx, int depth);
  // Whether the elements of the expansions among the arguments of named's part are as many as the template takes that it names
  // (`Row<Ts...>` of a Row of two parameters): the type does not form otherwise.
  bool expansionsFit(NamedType* named, size_t part, const TypeContext& ctx, int depth);
  // Whether the arguments of named's part satisfy the constraints of the class template or alias template that it names
  // (unmetConstraint): `Four<T>*` of a T that Four's requires clause refuses does not form.
  Formed constraintsForm(NamedType* named, size_t part, const TypeContext& ctx, int depth, FormingNote* note);
  // The class, alias or variable template that the parts of name up to `part`, which has template arguments, name under ctx, also as the
  // argument of a template template parameter (of a class or a variable the primary template); null for none. declarations: those of the
  // name, where the lookup has them.
  Decl* templateAt(const QualifiedName& name, uint32_t token, size_t part, const TypeContext& ctx, int depth, const std::vector<Entry>*& declarations);
  // The same of a constant written for a template's parameter param (null: not known here): made is what templateArgument
  // makes of it, earlier the arguments before it. mismatch: "int32()* does not convert to Data()*", where that is why not, or what
  // is wrong in a list in braces.
  Formed argumentForms(Node* value, const Ty* made, Decl* param, const Subst* earlier, const TypeContext& ctx, int depth, std::string* mismatch = nullptr);
  // The same of an expression whose value is to be converted to target (null: not known here); known: it has a value.
  Formed expressionForms(Node* value, const Ty* target, bool known, const TypeContext& ctx, int depth, std::string* mismatch = nullptr);
  // What the types that a declaration writes hold, kept per declaration until an index change (writes): one that may not form
  // though each parameter has its argument (writtenForms); a type trait's name; an alias template of one, itself or through
  // another (`Pres<A, U>*` with `using Pres = std::EnableIf<...>`), typed again under the deduced arguments as EnableIf
  // written in the signature is; a name whose template may refuse its arguments, which only an instance knows (`Four<T>`,
  // `Small<N>`, `Pick<T, U>` of several partial specializations: Walker::checkNamesIn), or that writes itself what may not form (`S<T>` with
  // `typename U = typename T::Own`); a compound type of what a template's argument is or an alias template makes of one (`T*`, `Same<T>&`), and
  // a member pointer whose class is that (`i32 T::*`), which form for most arguments and for some not (mayNotForm). Of a variable template,
  // this of its type.
  static constexpr uint8_t WRITES_Forming = 1, WRITES_Trait = 2, WRITES_AliasOfTrait = 4, WRITES_Judged = 8, WRITES_Compound = 16, WRITES_MemberOf = 32;
  // Whether a type that writes this may form none under s: whatever the arguments are, or because one of them is void, a reference, a function or
  // an array, of which not every compound type is made (fitsRole).
  static bool mayNotForm(uint8_t writes, const Subst* s);
  // What a type written as that part of a compound type adds to it.
  uint8_t roleWrites(TypeRole of, const Type* part, Scope* scope, const LocalStack* own);
  struct WrittenAnswer
  {
    const Decl* decl;
    size_t hash;
    uint8_t writes;
  };
  // Of a function template's result and parameters, an alias template's type and defaults, the arguments of a partial
  // specialization, the default and type of template parameter d of `of`, and an enumerator's value.
  uint8_t writes(Decl* d, Decl* of = nullptr, int depth = 0);
  // Of type n, where names are looked up from scope and own, params the parameters around it.
  uint8_t typeWrites(Node* n, Span<Decl*> params, Scope* scope, const LocalStack* own, int depth);
  // Whether n is an expansion, or the parameter pack of a function type, whose pattern names two packs or more: their elements may not be as
  // many ([temp.variadic] 5).
  bool expandsSeveralPacks(Node* n, Scope* scope, const LocalStack* own);
  // Of class, alias or variable template d where a name gives it `given` arguments: an alias's and a variable's type (declarations: of
  // whichever specialization), the defaults of the parameters left, and the types of the constant ones.
  uint8_t templateWrites(Decl* d, const std::vector<Entry>* declarations, size_t given, int depth = 0);
  // What written argument a names, by its name alone or expanded, where parameter asked of the template it is given to may not take
  // it in every instance of the code around it: a constant template parameter of another type (`Small<N>` of a `template<u8 N>` and
  // an i32 N), a constant or an enumerator that a template declares (`static constexpr i32 K = N * 100;`, `Small<K>`); else null.
  Decl* constantMayNotFit(const Node* a, Scope* scope, const LocalStack* own, Decl* asked);
  // Whether written argument a names a variable template with its arguments, alone or expanded, whose value parameter asked may not take
  // in every instance: one that is constrained, not constexpr or of another type than the parameter's, or with such a specialization
  // (`Num<isBig<T>>`).
  bool variableMayNotFit(const Node* a, Scope* scope, const LocalStack* own, Decl* asked);
  // Whether e names a variable template with arguments that ctx does not tell, one with a specialization of another type than its own:
  // what e is, each instance tells.
  bool specializationsTell(Expr* e, const TypeContext& ctx, int depth);
  // Whether the arguments of the templates around n decide what it is: it names a template's parameter, a local, or what a
  // template's code declares (names looked up from scope and own), or its value is worked out for each instance alone (`noexcept(f())`);
  // those of the templates whose parameters `bound` binds are known. Else it is one thing in all their instances, which is told in the
  // template's own walk (Walker::instancesTell).
  bool decidedByArguments(Node* n, Scope* scope, const LocalStack* own, const Subst* bound = nullptr);
  KeptShard<WrittenAnswer> writtenShard;

  // The specialisation of a variable template a use with these arguments (one per parameter of
  // the primary) takes its value from, as C++ chooses it: the matching partial and full
  // specialisations, the most specialised of them (its parameters bound in out); the primary
  // when none matches. Null when the matches are ambiguous, those that tie in tied (mostSpecialized).
  // (enclosing: a member template's enclosing class's arguments)
  VariableDecl* variableSpecialization(VariableDecl* primary, const std::vector<const Ty*>& args, const Subst* enclosing, Subst& out,
                                       std::vector<Decl*>& tied);
  // Whether variable template v's constrained template parameters' constraints and its requires clause hold
  // under s: nullopt when they cannot be evaluated yet.
  std::optional<bool> variableConstraintsHold(VariableDecl* v, const Subst& s);

  // --- builtin type traits ---

  static bool isTypeNode(Node* n);

  // The argument types of a trait, or empty when one is not a type or is still dependent.
  std::vector<const Ty*> traitArgs(const NamePart& part, const TypeContext& ctx, int depth);

  // The type an enumeration is declared with, read where the enumeration is declared, not where
  // UnderlyingType<E> is written (`enum class Enum : InternalType` with AlertType's `using
  // InternalType = uint8_t;`, met in DeserialiserHelper's loadEnum); int when it names none.
  const Ty* enumUnderlyingType(const Ty* e, const TypeContext& ctx, int depth);

  bool isTypeTraitName(uint32_t symbol);

  // The part of `name` that is a built-in trait with its arguments (`std::Conditional<...>`, or a bare
  // `Conditional<...>` that names no program's own template; without a standard library only bare), or null.
  const NamePart* typeTraitPart(const QualifiedName& name, Scope* scope, const LocalStack* locals, int depth);
  // The same for the bool-valued traits (`isSame<T, U>`, which the library does not declare: the compiler's).
  const NamePart* boolTraitPart(const QualifiedName& name, Scope* scope, const LocalStack* locals, int depth);
  const NamePart* traitPart(const QualifiedName& name, bool isTrait, Scope* scope, const LocalStack* locals, int depth);

  // RemoveConst<T> and the other type-valued traits; null when `part` is not one.
  const Ty* typeTrait(const NamePart& part, const TypeContext& ctx, int depth);
  // A one-argument type trait (RemoveReference, Decay, ...: symbol its name) applied to t, a known type no template
  // parameter decides; null when symbol names none.
  const Ty* applyTypeTrait(uint32_t symbol, const Ty* t, const TypeContext& ctx, int depth);
  // Whether that trait of the dependent type x is what x's form says, whatever its arguments are: a class template's
  // instance is no array, no reference and no pointer, and a pointer's pointee is what it is (`std::SharedPtr<State<R>>`'s
  // get() gives a `std::RemoveExtent<State<R>>*`, a State<R>*, whose members a template's code names). x is what the
  // substitution s makes of written: a parameter of written's that s does not bind is a function template's own, which is
  // not deduced through a trait ([temp.deduct.type] 5.1), so the trait of it waits.
  bool traitOfForm(uint32_t symbol, const Ty* x, const Ty* written, const Subst& s);

  static bool isArithmeticKind(const Ty* t);

  // C++'s composite pointer type of two pointers: to their pointee when that is one type up to
  // qualifiers (cvCombined), to void when one is void, to the base when one points to a class derived from the
  // other's; qualified as either pointee is. Of two pointers to members of one type up to qualifiers: to one of the
  // derived class. Null when the pointers have none.
  const Ty* compositePointer(const Ty* a, const Ty* b);

  // Two types alike but for the qualifiers of their pointees and their arrays' elements: the type with the qualifiers of
  // both at every level, const at each level above one where the two differ ([conv.qual] 3); null for any other two.
  const Ty* cvCombined(const Ty* a, const Ty* b);

  // Whether `derived` is `base` or has it among its bases (classes only).
  bool derivesFrom(const Ty* derived, const Ty* base, int depth = 0);

  // Whether a constructor or conversion operator is explicit here: `explicit`, or `explicit(cond)`
  // with cond true under the substitution (FixedPointNumberTemplate's `explicit(Explicit)`).
  bool isExplicit(FunctionDecl* f, const Subst* subst);

  // Whether a function is noexcept here: `noexcept`, or `noexcept(cond)` with cond true under the
  // substitution (`noexcept(false)` is not; FlatMap's `noexcept(isNothrowMoveConstructible<T>)` as T
  // is). nullopt: the condition is no constant here.
  std::optional<bool> isNoexcept(FunctionDecl* f, const Subst* subst);
  // The same of a function defaulted where its class declares it that has no noexcept of its own: as what it calls for the
  // class's parts is ([except.spec] 10, 11).
  std::optional<bool> defaultedNothrow(FunctionDecl* f, const Subst* subst);

  // Trait answers by (name, argument types): a trait of known types is a fact about them, asked
  // again and again (isTriviallyCopyable of a class walks its special members and bases each time,
  // about a fifth of the front end before this cache). Only definite answers are kept.
  struct TraitShard
  {
    std::shared_mutex mutex;
    struct Answer
    {
      bool value;
      Nesting needed; // how much deeper computing it nested (CachedEvaluation)
    };
    std::unordered_map<std::string, Answer, PointerKeyHash, std::equal_to<>> answers; // (looked up by a TraitKey's text)
    // What computing an answer read (a recording build's, when it read anything): replayed to each
    // asker it answers.
    std::unordered_map<std::string, std::vector<CollectedUse>, PointerKeyHash, std::equal_to<>> uses;
    std::unordered_map<std::string, TakenValue, PointerKeyHash, std::equal_to<>> taken; // (an answer as other answers' collections have it; never erased)
  };
  TraitShard traitShards[64];

  // isArray<T>, isSame<A, B>, ... ; nullopt when `name` is not a trait.
  std::optional<bool> traitValue(std::string_view name, const std::vector<const Ty*>& a);
  // The answer traitValue keeps for these arguments, computing none: nullopt when it keeps none (never computed, or forgotten
  // by an edit of what computing it read, forgetCachedAnswers).
  std::optional<bool> keptTraitValue(std::string_view name, const std::vector<const Ty*>& a);

  std::optional<bool> traitValueUncached(std::string_view name, const std::vector<const Ty*>& a);

  bool isBoolTraitName(uint32_t symbol);

  // --- what the class traits read: definitions, bases, members, special members ---

  // The definition of a class type (the declaration it names may be a forward one), or null.
  ClassDecl* classDefinition(const Ty* t);

  // What is asked about the bases of a class. In the class's own base clause they are not known yet, and a question that has the answer no
  // is answered so there, as in C++, where the class is not complete: it has no such member, it is not derived from that class. The
  // question is asked again once the bases are known (noteQuestion). A clause whose bases change an answer, or that needs the bases
  // themselves (All), depends on its own class, which is an error (clauseAsksItself). So no answer rests on who asked first.
  struct BaseQuestion
  {
    enum class Of : uint8_t
    {
      All,        // the bases themselves: the class's layout, the parts of an aggregate, a member's type
      Nothing,    // whether they come to an end, or are all known: the class's own check asks that again
      Associated, // the classes associated with an argument (associatedTypes); what a call did not find is noted as one of the next two
      Friend,     // whether one defines a friend function named symbol that takes the call
      Function,   // whether a namespace around one has such a function that the code of file `what` sees
      Member,     // whether one has a member named symbol
      Class,      // whether one is the class `what` (a Ty)
      Scoped,     // whether one has the scope `what`: is that class, or an instance of that class template or that specialization
      Instance,   // whether one is an instance of the class template `what` (a Decl), by a specialization too
      Fitting,    // whether one is what the pattern `what` (a Ty), `Box<T>` or `TT<T>` of a call's parameter, stands for
      Conversion  // whether one has a conversion function
    };
    bool operator==(const BaseQuestion&) const = default;

    Of of;
    uint32_t symbol;
    const void* what;
  };
  static constexpr BaseQuestion wholeBases{BaseQuestion::Of::All, 0, nullptr};
  static constexpr BaseQuestion whetherBasesEnd{BaseQuestion::Of::Nothing, 0, nullptr};
  static constexpr BaseQuestion associatedBases{BaseQuestion::Of::Associated, 0, nullptr};
  static constexpr BaseQuestion conversionsOfBases{BaseQuestion::Of::Conversion, 0, nullptr};
  static BaseQuestion memberOfBases(uint32_t symbol) { return {BaseQuestion::Of::Member, symbol, nullptr}; }

  // The direct bases of a class type, with its template arguments substituted, and the access of each, public, protected or
  // private; false when one is not known. leftOut: whether they are none only as its own base clause asks for them (BaseQuestion).
  bool directBases(const Ty* t, ClassDecl* def, std::vector<const Ty*>& out, std::vector<Access>* accesses = nullptr,
                   const BaseQuestion& question = wholeBases, bool* leftOut = nullptr);

  // The types of the non-static data members, with the class's template arguments substituted;
  // false when one is not known.
  bool fieldTypes(const Ty* t, ClassDecl* def, std::vector<const Ty*>& out);
  // The conditions of class instance cls's `when` members on its template's parameters (design.md 19): each a constant under its arguments,
  // or an error. (One that is none was said by its layout alone, and its traits counted the member.)
  void checkInstanceConditions(const Ty* cls, ClassDecl* c);
  // What an object of class t holds beside its bases: its data members, a `when` one where its condition holds, an anonymous
  // struct or union, of its own type, and a typed union's alternatives. False where one is not known here.
  struct DataMember
  {
    const Ty* type;
    const Decl* member;
  };
  bool dataMembers(const Ty* t, ClassDecl* def, std::vector<DataMember>& out);
  // The anonymous struct or union that a class's member m is, whose members are the class's own; null for another member.
  static ClassDecl* anonymousMember(Decl* m);
  // The class whose member a member of c is: c, or for an anonymous struct or union the class around it.
  static Decl* namedClass(Decl* c);
  // The class of closure type t, a local one of the code around its lambda ([expr.prim.lambda.closure] 2), whose private members it
  // may use as that code does; null for another type.
  static ClassDecl* closureClass(const Ty* t);
  // directBases' types (bases: how many), then dataMembers'.
  bool subobjectTypes(const Ty* t, ClassDecl* def, std::vector<const Ty*>& out, size_t* bases = nullptr);

  // What an override has to match: the name, the parameter types under the class's template
  // arguments, const. Every destructor overrides every other.
  std::string overrideKey(FunctionDecl* f, const Ty* cls);
  // The name an override key starts with (the whole of a destructor's, "~"): a function whose name is another never
  // has the key, so its own (each parameter's type as text) need not be made to tell.
  std::string overrideName(FunctionDecl* f);
  static bool keyNamed(const std::string& key, const std::string& name)
  {
    return key.size() >= name.size() && key.compare(0, name.size(), name) == 0 &&
           (key.size() == name.size() || key[name.size()] == '(');
  }

  // isPolymorphic: the class or a base declares a virtual function.
  std::optional<bool> polymorphicClass(const Ty* t, int depth = 0);

  // isAbstract: a pure virtual function of the class or a base that no class from the base down
  // to t overrides. `overridden` holds the keys the classes below (more derived) declare; names, the names of the
  // pure functions (pureNames): only functions so named have their keys made.
  std::optional<bool> abstractClass(const Ty* t, std::unordered_set<std::string> overridden, int depth = 0,
                                    const std::unordered_set<std::string>* names = nullptr);
  // Whether the class or a base declares a pure virtual function, which abstractClass looks for first: without one no
  // class is abstract, and none of its member functions' keys need be made.
  std::optional<bool> declaresPure(const Ty* t, int depth = 0);
  // The names (overrideName) of the pure virtual functions of the class and its bases; false when a class is not known.
  bool pureNames(const Ty* t, std::unordered_set<std::string>& names, int depth = 0);

  // The copy and move constructors and assignment operators a class declares (none of them is a
  // template), and whether it declares a destructor: what decides its implicit ones. A copy or move
  // constructor may have further parameters, each with a default argument ([class.copy.ctor] 1, 2).
  struct SpecialMembers
  {
    FunctionDecl* copyCtor = nullptr;         // C(const C&)
    FunctionDecl* copyCtorNonConst = nullptr; // C(C&)
    FunctionDecl* moveCtor = nullptr;         // C(C&&), or C(const C&&) where it is the only one
    FunctionDecl* moveCtorConst = nullptr;    // C(const C&&), which takes a const object too
    FunctionDecl* copyAssign = nullptr;       // operator=(const C&) or operator=(C)
    FunctionDecl* copyAssignNonConst = nullptr; // operator=(C&)
    FunctionDecl* moveAssign = nullptr;       // operator=(C&&), or operator=(const C&&) where it is the only one
    FunctionDecl* moveAssignConst = nullptr;  // operator=(const C&&), which takes a const object too
    bool copyAssignByValue = false; // copyAssign is operator=(C), whose parameter is an object of its own
    bool destructor = false;
    bool copyTied = false;         // the class has two C(const C&), neither the better: its copy is ambiguous
    bool copyNonConstTied = false; // and two C(C&)
    bool moveTied = false;         // and two C(C&&), or C(const C&&) where moveCtor is one
    bool moveConstTied = false;    // and two C(const C&&)
    // Whether the class declares one, whatever requires clauses its arguments satisfy: it has then no implicit one, nor the
    // others that a declared one suppresses or deletes ([class.copy.ctor] 6, 8, [class.copy.assign] 2, 4).
    bool copyCtorDeclared = false;
    bool copyCtorConstDeclared = false; // a C(const C&)
    bool moveCtorDeclared = false;
    bool copyAssignDeclared = false;
    bool moveAssignDeclared = false;

    // The operator= of these that takes an object of the class which presents itself as given; null where none does.
    FunctionDecl* assignmentFrom(GlobalScope::Given given) const
    {
      FunctionDecl* const own = given == GlobalScope::Given::Ending       ? moveAssign
                              : given == GlobalScope::Given::ConstEnding ? moveAssignConst
                              : given == GlobalScope::Given::Lvalue      ? copyAssignNonConst
                                                                         : nullptr;
      return own ? own : copyAssign;
    }
  };
  enum class TraitForm
  {
    Plain,
    Trivially,
    Nothrow,
    ByOwn // (an assignment's alone: by no other operator= than each class's own copy and move assignments, otherAssignment)
  };

  // Whether a parameter's type is the class itself: 1 `const C&`, 2 `C&`, 3 `C&&`, 4 `C`, 5 `const C&&`; 0 not. The class by
  // any name: its own, `This`, an alias. of: the instance of the class template def that it must be (`const End<i32>&` in
  // End<T> is End<i32>'s own, no other instance's); null: the template as it is written. undecided, where it is given: set where the
  // parameter's type is not known here.
  int selfParameter(Decl* p, ClassDecl* def, const Ty* of = nullptr, bool* undecided = nullptr);
  // A constructor that is never a conversion: a default one (callable with no argument), a copy or a move one.
  bool neverConversion(FunctionDecl* f);

  // of: the class type def defines, whose arguments decide its members' requires clauses: one they fail is none of its
  // special members (Unreal's TOptional<T> declares each assignment three times, constrained by T's traits), and of two
  // alike that they satisfy, the more constrained is ([over.match.best.general] 2.6).
  SpecialMembers specialMembersOf(ClassDecl* def, const Ty* of = nullptr);
  // undecided: set where a parameter's type or a requires clause that they depend on is not known here.
  SpecialMembers computeSpecialMembers(ClassDecl* def, const Ty* of, bool& undecided);
  // They are kept for a class as the declared types under its arguments are (declaredShards), and forgotten with those: each copy,
  // assignment and trait of a class asks them of every part of it, several times. Until 2026-12-28 each question looked through the
  // class's members and made the types of their parameters anew: once `a = b` asked which operator= takes each part as it is given
  // (otherAssignment), checking one of a class with 300 vectors took 4 ms.
  struct SpecialAnswer
  {
    const ClassDecl* def;
    const Ty* of;
    bool exact; // a static_assert's (exactLayoutOnly)
    size_t hash;
    SpecialMembers members;
    std::vector<CollectedUse> uses;
    Nesting needed;
  };
  KeptShard<SpecialAnswer> specialShards[64];
  // GlobalScope::objectCopy. from: the class whose implicit or defaulted constructor makes the t, a base (isBase) or a member
  // of it, and which reaches a constructor of t's class that is not public as a friend, or a protected one of its base
  // (depth 0: the access is the walk's to judge).
  GlobalScope::ObjectCopy objectCopy(const Ty* t, GlobalScope::Given given, std::string* why = nullptr, std::vector<const Ty*>* classes = nullptr,
                                     const Ty* from = nullptr, bool isBase = false, int depth = 0);
  // Whether each part of class or closure t (a base, a member, an alternative, a capture by value) that is given as partGiven
  // says makes its copy: what an implicit constructor, or one `= default`, does. Null where one is not known here.
  // (of a typed union with alternativesAlone: whether an alternative can be made of the other's, as its assignment does)
  std::optional<bool> partsCopy(const Ty* t, GlobalScope::Given given, std::string* why, std::vector<const Ty*>* classes, int depth, bool alternativesAlone = false);
  // What makes a part of class t, given so, where t has constructor templates: the part is direct-initialized ([class.copy.ctor]
  // 14), so that one of them may take it better than t's copy or move constructor. By::Constructor: that one; anything else: the
  // part cannot be made, why says so. Null: as objectCopy says, whose from, isBase, why and classes these are.
  std::optional<GlobalScope::ObjectFrom> partByTemplate(const Ty* t, GlobalScope::Given given, std::string* why, std::vector<const Ty*>* classes,
                                                        const Ty* from, bool isBase);
  // Whether the class's own copy or move constructor, declared or implicit, takes an object of t given so exactly: no
  // constructor template takes it better, and none is chosen where it takes it as well ([over.match.best] 2.5).
  bool ownConstructorTakes(ClassDecl* def, const Ty* t, GlobalScope::Given given);
  // Whether class from, whose implicit or defaulted function makes, assigns or ends a part of type part (isBase: its base), an
  // instance of class def, reaches the function f of that part's class.
  bool partReaches(const FunctionDecl* f, ClassDecl* def, const Ty* part, const Ty* from, bool isBase);
  // Whether the code of class or closure from may name f, which part's class, an instance of def, does not have public: as code of
  // that instance, of a friend of it or of its label's audience, a class nested in one and one that a function declares included.
  bool classReaches(const FunctionDecl* f, ClassDecl* def, const Ty* part, const Ty* from);
  // Whether the implicit copy constructor of class or closure t is T(const T&), as where each part's class has a copy
  // constructor that takes a const object, or else T(T&) ([class.copy.ctor] 7).
  bool implicitCopyTakesConst(const Ty* t, int depth = 0);
  // What an implicit constructor makes t of: arrays as their element, references left out. False where one is not known here.
  struct ObjectPart
  {
    GlobalScope::Given given(GlobalScope::Given whole) const { return GlobalScope::partGiven(whole, constant, member && (member->flags & DF_Mutable)); }

    const Ty* type;     // no reference, no array, unqualified
    bool constant;      // declared const
    const Decl* member; // null: a base or a capture
    const Ty* declared; // as it is declared
  };
  bool objectParts(const Ty* t, std::vector<ObjectPart>& out);
  // The part p of class def, a closure's of none, as an error names it: `member lock`, `base`, `alternative text`, `capture`.
  std::string partText(const ObjectPart& p, const ClassDecl* def);
  // Why member, of type t, is none of the union that declares it: it is a reference ([class.union.general] 2), as an alternative of
  // a typed union may not be either (design.md 8.5). Empty: it is one, or the class is no union.
  std::string referenceInUnion(const Decl* member, const Ty* t);
  // The same of the members of c, a union of a class template, in its instance cls.
  void checkInstanceUnion(const Ty* cls, ClassDecl* c);
  // Class t as a message names it, an anonymous struct or union with the class around it.
  std::string classText(const Ty* t);
  // Whether function f of a class, given a's arguments, is chosen over function g, which takes what it takes: f is the more
  // constrained ([over.match.best.general] 2.6).
  bool chosenByConstraints(FunctionDecl* f, FunctionDecl* g, const Subst& args);
  // The destructor of class def's type `of`: of those whose requires clauses its arguments satisfy the most constrained (a
  // prospective destructor is selected so, [class.dtor] 4), or null where it declares none. Until 2026-11-30 the traits took
  // any destructor written: TOptional<int32>'s `~TOptional() requires (!isTriviallyDestructible<T>)` made it not trivially
  // destructible, nor trivially copyable, silently (spec classes/constrained_special_members_of_a_class_template).
  FunctionDecl* eligibleDestructor(ClassDecl* def, const Ty* of);
  // An error for instance cls of class template c that has no such destructor, though c declares one, or two alike ([class.dtor] 4).
  void checkInstanceDestructor(const Ty* cls, ClassDecl* c);

  // Whether derived reaches base, a class it derives from, through bases it derives from publicly, so that converting a
  // derived object to it is accessible to all ([conv.ptr] 3, [class.access.base] 4), as std::is_convertible and
  // std::is_constructible ask; nullopt where a class on the way has no definition.
  std::optional<bool> publicBaseOf(const Ty* derived, const Ty* base, int depth = 0);
  // What the one who asks about a construction or a conversion may use. PublicOnly: what is public, as the traits ask from a
  // context unrelated to the types ([meta.rel] 5, [meta.unary.prop] 9). All: everything that is not deleted, for an expression
  // in a requirement or a decltype, the access of whose uses is asked apart (Walker::asksAccess). Kept: the same, and nothing of
  // the destructor of the object made, which such an expression does not end (`new T(x)`; a call that is a decltype's operand).
  enum class Reach : uint8_t { PublicOnly, All, Kept };
  struct ArgumentsByType;
  // Whether f, a constructor of class `of` or a conversion function of an object of it, may be called: f not deleted, and
  // within reach.
  bool mayCall(FunctionDecl* f, const Ty* of, Reach reach);
  // Whether an object of class derived, a reference or a pointer to one may be converted to its base (to itself: always).
  std::optional<bool> mayConvertToBase(const Ty* derived, const Ty* base, Reach reach);
  // Whether an object of type t may be destroyed.
  std::optional<bool> mayDestroy(const Ty* t, Reach reach);
  // Whether a value of type given, as an argument has it (argumentType's: a prvalue's no reference), initializes `to`, an object
  // or a reference: by `T t = given;` (copyInit), an argument, a return, or by `T t(given);`. So where a conversion takes it to
  // `to`, and what the conversion runs is within reach: the constructor chosen for it, whose parameters it initializes in
  // turn, the conversion function, the copy or move constructor, the way to a base, the destructor of the object made.
  // nullopt where that is not known.
  std::optional<bool> initializes(const Ty* to, const Ty* given, bool copyInit, Reach reach = Reach::PublicOnly, int depth = 0);
  // Whether a brace list of these elements (its type), which no constructor of t takes, fills the members of t, a struct that
  // declares constructors (design.md 30), or an array's elements so.
  bool listFillsMembers(const Ty* t, const Ty* list, int depth);
  // The same where what makes it is chosen (GlobalScope::objectFrom, referenceFrom).
  std::optional<bool> makes(const GlobalScope::ObjectFrom& made, const Ty* to, const Ty* given, bool copyInit, Reach reach, int depth);
  // And where that is constructor f of t (in: the base that t inherits it from) given these arguments; byType: which argument
  // each parameter takes (design.md 32).
  std::optional<bool> makesBy(FunctionDecl* f, const Ty* in, const Ty* t, const std::vector<const Ty*>& args, const ArgumentsByType* byType,
                              Reach reach, int depth);
  // Whether these arguments make a t (`T(args...)`, `T t(args...);`), each of a type as an argument has it: what
  // std::isConstructible asks, whose arguments' values end ([meta.unary.prop] 9).
  std::optional<bool> constructible(const Ty* t, const std::vector<const Ty*>& args, Reach reach = Reach::PublicOnly, int depth = 0);
  std::optional<bool> classConstructible(const Ty* t, const std::vector<const Ty*>& args, Reach reach, int depth);
  // The arguments of class `of` and those that its constructor f, a template, deduces from args.
  Subst argumentsOf(FunctionDecl* f, const Ty* of, const std::vector<const Ty*>& args);
  // The function a user-defined conversion of a value of type from to type to calls, where conversionRank ranks it one (4):
  // the converting constructor of to's class that takes from, else from's conversion operator to to; null for any other
  // conversion, or none known.
  FunctionDecl* userConversionFunction(const Ty* from, const Ty* to);

  // Whether class u is an aggregate ([dcl.init.aggr] 1, C++20): no constructor declared or inherited (`using Base::Base;`),
  // no private or protected data member, no virtual function of its own or of a base and no private or protected base (kpp
  // has no virtual one); nullopt where not known. A closure and a typed union are none, nor is a struct with constructors,
  // though it keeps its member-wise construction (design.md 30): C++'s answer, which converted code asks (std::isAggregate,
  // Unreal Engine's TIsImplicitlyConstructible's `!std::is_aggregate_v<T> || sizeof...(ArgTypes) == 0`), and the class a
  // list naming members initializes (listInitRank).
  std::optional<bool> aggregateClass(const Ty* u);
  // Whether aggregate t takes args in parentheses (`Pod(1, 2.5f)`, [dcl.init] 17.6.2.2), and
  // false for a class that is no aggregate.
  bool aggregateTakes(const Ty* t, ClassDecl* def, const std::vector<const Ty*>& args, bool besideConstructors = false);
  // Whether def keeps its member-wise construction beside the constructors it declares (design.md 30, kovarex
  // 2026-11-18): a struct (the keyword: a public value type, design.md "struct and class"), no typed union or closure.
  // Its values fill its bases and members in order, as an aggregate's do, where no constructor it declares takes them.
  static bool memberwiseBesideConstructors(const ClassDecl* def);
  // Whether struct t takes args member-wise beside its constructors (memberwiseBesideConstructors): as an
  // aggregate would, its constructors set aside.
  bool memberwiseTakes(const Ty* t, ClassDecl* def, const std::vector<const Ty*>& args);
  // A struct's implicit operator== (design.md 31, kovarex 2026-11-21): a struct (the keyword, memberwiseBesideConstructors)
  // that declares no operator== compares its bases and members in order, as a defaulted == would, unless one of them is a
  // pointer or a reference ("not with references or pointers"). nullopt: t is no such struct (a class, a typed union, a
  // closure, an imported C struct, one that declares or inherits an operator== or converts implicitly, whose `a == b`
  // stays the conversion's); "" it has one; else why its bases and members leave it out ("its member next is a pointer").
  std::optional<std::string> implicitEqualityOf(const Ty* t, int depth = 0, const std::string& prefix = {});
  bool hasImplicitEquality(const Ty* t)
  {
    std::optional<std::string> why = implicitEqualityOf(t);
    return why && why->empty();
  }
  // Whether the defaulted comparison f takes its objects by value: it compares two copies, no const objects (classArgs: its class's).
  bool comparesCopies(FunctionDecl* f, const Subst& classArgs);
  // Whether two parts that only == and < order may be unordered in the defaulted <=> f, `a < b` and `b < a` both false: where f is
  // declared to give std::partial_ordering ([class.spaceship] 2; kpp's orderings are one type, so its name alone tells). Null:
  // a typed union's order of its alternatives' values, which may be.
  bool ordersPartially(FunctionDecl* f, const Subst& classArgs);
  // Whether class def (or a base) declares an operator== (deleted ones too) or an implicit conversion operator.
  bool declaresEqualityOrConversion(const Ty* t, ClassDecl* def, int depth);
  // The operator== that class t declares, or else a base of it: the one that takes another object of its class, if there is one;
  // null for none.
  FunctionDecl* declaredEquality(const Ty* t, int depth = 0);

  // A user-declared special member chosen for the trait: deleted is false; a user-provided one
  // is not trivial, and nothrow as declared; a defaulted one is as the implicit one (nullopt:
  // decide by the bases and members).
  std::optional<bool> declaredSpecial(FunctionDecl* f, TraitForm form, const Ty* of);

  // isMoveConstructible (move) and isCopyConstructible, in their plain, trivial and nothrow
  // forms: whether T is built from an rvalue (from a const lvalue) of itself by the constructor
  // C++ chooses, the implicit or defaulted ones by the class's bases and members. from: the class
  // whose implicit or defaulted one builds t as a base or member (deeper than depth 0), which t's
  // private one serves where t's class declares it a friend. reach: of t's own, at depth 0 (initializes).
  std::optional<bool> constructibleFromSelf(const Ty* t, bool move, TraitForm form, int depth = 0, const Ty* from = nullptr);
  // The traits themselves, where a constructor template of t's class may take the object better than its copy or move constructor.
  std::optional<bool> constructibleFromItself(const Ty* t, bool move, TraitForm form);
  // The same of an object of t that presents itself as given (a const t: as a const object).
  std::optional<bool> constructibleFrom(const Ty* t, GlobalScope::Given given, TraitForm form, int depth = 0, const Ty* from = nullptr,
                                        Reach reach = Reach::PublicOnly);

  // isMoveAssignable (move) and isCopyAssignable, likewise.
  // isBase: t is a base of from, whose protected operator= serves it, that of a member's class does not.
  std::optional<bool> assignableFromSelf(const Ty* t, bool move, TraitForm form, int depth = 0, const Ty* from = nullptr, bool isBase = false);
  // The same from an object of t that presents itself as given.
  std::optional<bool> assignableFrom(const Ty* t, GlobalScope::Given given, TraitForm form, int depth = 0, const Ty* from = nullptr, bool isBase = false);
  // The same by t's copy and move assignments alone, declared or implicit, whatever other operator= takes the object better.
  std::optional<bool> assignableByOwn(const Ty* t, GlobalScope::Given given, TraitForm form, int depth = 0, const Ty* from = nullptr, bool isBase = false);
  // As GlobalScope::assignedObjectAs.
  GlobalScope::Given assignedObjectAs(const Ty* t, const Ty* given);
  // As GlobalScope::assignedPartsAs, of class t, an object of which presents itself as given.
  GlobalScope::Given assignedPartsAs(const Ty* t, GlobalScope::Given given, int depth = 0);
  // As GlobalScope::assignsNonConstAlone.
  bool assignsNonConstAlone(const Ty* t);
  // Whether an object of class t that presents itself as given is assigned to no other since t's assignment, its own or the implicit
  // one, takes a non-const object alone ([class.copy.assign] 2).
  bool assignsNoConst(const Ty* t, GlobalScope::Given given);
  // As GlobalScope::otherAssignment. args: gets the arguments the function is called with, its class's and those deduced.
  // conversions: whether a conversion function of the object's may make what the function takes, as in `a = b`; the implicit assignment
  // of a class finds that of a base or a member without them.
  FunctionDecl* otherAssignment(const Ty* t, GlobalScope::Given given, Subst* args = nullptr, bool conversions = true);
  // Whether class t declares an operator= that is none of its copy and move assignments, or a using-declaration brings one in.
  bool hasOtherAssignment(const Ty* t);
  // Whether a copy or move assignment of class t, declared or implicit, takes an object of t that presents itself as given as well as
  // a function made of a template can, which is then not chosen ([over.match.best.general] 2.4).
  bool ownAssignmentTakes(const Ty* t, GlobalScope::Given given);
  // Whether the implicit copy assignment of class t is operator=(const T&), as where each part's class has a copy assignment that
  // takes a const object, or else operator=(T&) ([class.copy.assign] 2).
  bool implicitAssignmentTakesConst(const Ty* t, int depth = 0);
  // The base or member of class t that is assigned from a non-const object alone, as a message names it ("its member part of type
  // Part"), where t is not assigned from one that presents itself as given; empty where there is none.
  std::string partAssignedNoConst(const Ty* t, GlobalScope::Given given);
  // The same of typed union u by its move assignment (move) or its copy assignment alone (design.md 8.5): its own members are
  // assigned, and so is the alternative that both hold (alternativeAssigned); another is destroyed and the other's is built.
  std::optional<bool> typedUnionAssigned(const Ty* u, ClassDecl* def, bool move, TraitForm form, int depth);
  // Whether an alternative that typed union u holds takes an object of its type which presents itself as given by its class's
  // operator=: one that has none to call (it is const, the operator= is deleted or out of u's reach) is destroyed and built anew.
  std::optional<bool> alternativeAssigned(const Ty* alternative, GlobalScope::Given given, const Ty* u, int depth = 1);
  // As GlobalScope::alternativeTakes.
  std::optional<bool> alternativeTakes(const Ty* alternative, const Ty* given, const BinaryExpr* assignment, const Ty* u);
  // As GlobalScope::alternativeBuiltInPlace.
  bool alternativeBuiltInPlace(const Ty* t, const Ty* given, bool direct);
  // The type of typed union u's alternative that a value of the type sets (design.md 8.5, `u = x`): that of exactly one, else null.
  const Ty* alternativeOf(const Ty* u, ClassDecl* def, const Ty* value);

  // The implicit (or defaulted) special member of a class exists, is trivial or nothrow, when
  // every base and member's does; an assignment also needs no reference or const member, and a
  // trivial one no virtual function or base. each: asked of a part's type, the depth it is at, and whether the part is a base.
  std::optional<bool> membersAllow(const Ty* t, ClassDecl* def, TraitForm form, const std::function<std::optional<bool>(const Ty*, int, bool)>& each, bool assignment, int depth);

  // The class an object of type t is made of for the triviality traits (arrays by element), or
  // the answer itself for a type that is no class: nullopt result means "not decided here".
  struct TrivialSubject
  {
    const Ty* cls = nullptr;
    std::optional<bool> answer;
  };
  TrivialSubject trivialSubject(const Ty* t);

  // GlobalScope::lambdaNames.
  // Whether condition, an `if constexpr`'s in a lambda's body, asks for the type of a parameter of a generic lambda there, that lambda's
  // or one's in it: a call decides it then, whatever the rest of it says ([stmt.if] 2), and the closure holds what both branches name, as
  // [expr.prim.lambda.capture] 7 has it of `B && sizeof(a) > 4`. inner: what the lambdas declare (lambdaNames).
  static bool asksForCallsType(Node* condition, const std::unordered_set<Decl*>& inner, int depth = 0);
  void lambdaNames(Node* n, std::unordered_set<Decl*>& inner, std::vector<Decl*>& used, bool& usesThis,
                   std::unordered_map<Decl*, const Ty*>* useTypes = nullptr, int depth = 0, bool keptBranches = false,
                   std::vector<GlobalScope::BindingUse>* bindingUses = nullptr, bool everyElement = false);
  // GlobalScope::closureNames, GlobalScope::namesOfLambda.
  GlobalScope::LambdaNames closureNames(LambdaExpr* l, const Ty* closure);
  GlobalScope::LambdaNames namesOfLambda(LambdaExpr* l, bool everyBranch = false);
  // The closures of lambdas that a function's walk types once for each of several elements (a `for constexpr`'s, a pack's), by
  // their types: what each was made from (the Walker's LambdaExpr).
  std::mutex closuresOfElementsMutex;
  std::unordered_map<const Ty*, GlobalScope::LambdaNames> closuresOfElements;
  // The variable `[symbol]` of lambda l captures: of those its body names (used, lambdaNames), else the one the walk of
  // the lambda found for the capture (LambdaCapture::variable); null if none.
  Decl* lambdaCaptured(LambdaExpr* l, uint32_t symbol, const std::vector<Decl*>& used);
  // GlobalScope::capturedType, GlobalScope::capturedBindingType.
  const Ty* capturedType(Decl* d, Expr* init, const GlobalScope::LambdaNames& names, const LambdaExpr* l, const Ty* lambdaTy);
  // The elements' types of the parameter pack d that lambda l holds: a function's, or one of an init-capture (`[...w = v]`), l's own or
  // a lambda's around it. Null where they are not known.
  const Ty* capturedPack(Decl* d, const GlobalScope::LambdaNames& names, const LambdaExpr* l);
  // The types that v's elements have, a pack of an init-capture, where its initializer's expansion is of the type given: an `auto`'s
  // of each, or of what each refers to. Null where that is no pack.
  const Ty* initializedPack(const VariableDecl* v, const Ty* initializer);
  const Ty* capturedBindingType(const VariableDecl* object, uint32_t name, const Ty* use, const Ty* lambdaTy);
  // GlobalScope::closureValueParts.
  std::optional<std::vector<GlobalScope::ClosurePart>> closureValueParts(const Ty* lambdaTy);
  // A closure's slots, its fields as the code generator lays them out in its order (Codegen/Lambdas.cpp, captureList):
  // the explicit captures, then the default ones in the order its body names them, a pack's elements in the pack's place,
  // `this` last. Each is by value, of its type (with an init-capture's initializer), or by reference, a pointer (type
  // null). Null where one of them is not known here. closureValueParts is those by value; constClosureLayout their layout.
  struct ClosureSlot
  {
    const Ty* type;
    Expr* init;
    bool byRef;
  };
  // slotsOfClosure as whoever asks keeps it: noted as told (toldStand).
  std::optional<std::vector<ClosureSlot>> closureSlots(const Ty* lambdaTy);
  std::optional<std::vector<ClosureSlot>> slotsOfClosure(const Ty* lambdaTy);
  static std::vector<const void*> slotsTold(const std::optional<std::vector<ClosureSlot>>& slots);
  // The closure type t is, or holds as elements of an array, when its lambda has a lambda-capture
  // (`[=]` with nothing to take counts, [expr.prim.lambda.closure] 13: no default constructor, a
  // deleted copy assignment); null otherwise.
  const Ty* closureWithCaptures(const Ty* t);

  // isTriviallyDestructible: no user-provided, deleted or written virtual destructor, and every base and member trivially
  // destructible; one virtual only by kpp's rule (a polymorphic class's implicit one, hasVirtualDestructor) is trivial.
  std::optional<bool> triviallyDestructible(const Ty* t, int depth = 0);
  // Whether t is made of a type the checker does not know (mentionsUnknown), or an object of it, or of what it points to or is
  // an instance for, holds one by value: a base or a data member at any depth. A question about such a type that has no answer
  // (is it trivially destructible?) follows from the error where that type is named.
  bool holdsUnknown(const Ty* t);

  // A destructor's exception specification ([except.spec] 8): what a noexcept-specifier says, defaulted or
  // not; with none, implicit or written, it may throw when a base's or a member's may (a union's members
  // count: destructorPartsMayThrow). Unknown: a closure holding something by value among them, which only
  // the code generator lays out, or a condition that is no constant. Every class answers once (traitValue).
  std::optional<bool> destructorMayThrow(const Ty* t);
  std::optional<bool> destructorMayThrowUncached(const Ty* t);
  std::optional<bool> destructorPartsMayThrow(const Ty* t);
  // t's destructor is virtual: declared so, a base's, or by kovarex's rule (design.md 23b, Q5) a class's with a
  // virtual function, its own or a base's, unless an outside ABI fixes its vtable (foreignVtableClass).
  bool hasVirtualDestructor(const Ty* t, int depth = 0);
  // The class among t and its bases marked [[foreign_vtable]], whose vtable an outside ABI fixes (a COM
  // interface, design.md 23b): t has no destructor in its vtable and cannot be deleted; null for none.
  const Ty* foreignVtableClass(const Ty* t, int depth = 0);
  // The direct base whose noexcept virtual destructor t's, which may throw, overrides ([except.spec] 4); null
  // when there is none or it is not known.
  const Ty* destructorLoosens(const Ty* t);
  static std::string destructorLoosensText(const std::string& of, const std::string& base)
  {
    return "the destructor of " + of + " may throw and overrides the noexcept destructor of " + base;
  }

  // isTriviallyCopyable: trivially destructible, and every copy and move constructor and
  // assignment the class has is trivial, at least one of them existing.
  std::optional<bool> triviallyCopyable(const Ty* t);

  // isTriviallyDefaultConstructible: a default constructor that is neither user-provided nor
  // deleted, no virtual function or base, no default member initializer, and every base and member
  // trivially default constructible.
  // Whether T() builds a T (std::is_default_constructible): a scalar or a pointer does; a reference
  // does not; a class by its declared default constructor (not a deleted one), none if it declares
  // others, else by the implicit one, which needs every base and member default-constructible (or
  // initialised in the class), no reference or const scalar left uninitialised, and for a typed
  // union its first alternative (design.md 8.5: default construction builds that one).
  // constructing: the class whose implicit (or defaulted) constructor builds t, as a base (isBase) or a member, which reaches
  // t's private default constructor when t's class declares it its friend (Unreal's LowLevelTasks::FTask : FTaskBase).
  // reach: of t's own constructor and destructor, at depth 0.
  std::optional<bool> defaultConstructible(const Ty* t, int depth = 0, const Ty* constructing = nullptr, bool isBase = false,
                                           Reach reach = Reach::PublicOnly);
  // Whether f, no template, is no member of a class with these arguments: its requires clause does not hold for them.
  bool constrainedAway(FunctionDecl* f, const Subst& classArgs);

  std::optional<bool> triviallyDefaultConstructible(const Ty* t, int depth = 0);

  // isStandardLayout ([class.prop] 3): a scalar, a closure without captures, or a class with no virtual function or
  // virtual base whose data members (an anonymous union or struct one of its type) are no references and of
  // standard-layout types under one access, whose bases are standard-layout classes no two of one type, whose data
  // members and its bases' are declared in one of them, and with no base of the type of its first data member, or of
  // the first that member holds (M(S)); an array of such, cv-qualifiers aside. nullopt where that is not decided here
  // (a closure with captures, a class without definition, a type not known).
  std::optional<bool> standardLayout(const Ty* t, int depth = 0);

  // isDestructible ([meta.unary.prop]): a reference, a scalar, or a class whose destructor code outside it may call, neither
  // deleted nor private or protected, an implicit one with every base's and member's; an array of such with a bound.
  // from: of a part, the class whose implicit destructor destroys it, which may call a protected one of its base (isBase) and
  // that of a class whose friend it is. why: set to the part that deletes it, "its member lock of type Lock has a private
  // destructor", and to nothing where its own is the reason.
  std::optional<bool> destructible(const Ty* t, const Ty* from = nullptr, bool isBase = false, int depth = 0, std::string* why = nullptr);

  // hasUniqueObjectRepresentations ([meta.unary.prop]): trivially copyable, and two objects have the same value only with the
  // same bytes: an integer, a character, a bool, an enumeration, a pointer; a class whose bases and members are such
  // and leave no padding (a union, each of whose members is as large as it is); an array of such. No float.
  std::optional<bool> uniqueObjectRepresentations(const Ty* t, int depth = 0);

  // Whether T(), for a t defaultConstructible says is built, throws nothing ([except.spec] 8, the
  // destruction aside): a class by its declared default constructor's noexcept and its default
  // arguments, else by the implicit one's parts, the bases and members it builds and the default
  // member initializers (nothrowDefaultConstruction caches it per type). nullopt where an
  // initializer is more than initializerNothrow decides.
  std::optional<bool> nothrowDefaultConstructionUncached(const Ty* t);
  // Whether initializing a part of type `part` from e throws nothing: false when e calls a function
  // that is not noexcept or throws, true when it reads only constants and variables of scalar
  // types through built-in operators, or value-initializes the part (`{}`, `T()`); nullopt otherwise.
  // subst: the arguments of the class template instance e is written in, whose constant parameters e may name (`T
  // value{Invalid}`).
  std::optional<bool> initializerNothrow(Expr* e, const Ty* part, const Subst* subst = nullptr);
  // Whether evaluating the parameter's default argument for a call never throws, subst: the class's arguments.
  std::optional<bool> defaultArgumentNothrow(ParamDecl* p, const Subst* subst);
  // initializerNothrow of a class part (or an array of classes): an aggregate's list member by
  // member (aggregateInitializerNothrow), else the constructor overload resolution chooses, noexcept
  // with scalar arguments to scalar parameters.
  std::optional<bool> classInitializerNothrow(Expr* e, const Ty* part, const Subst* subst = nullptr);
  // Whether the elements of an aggregate part (an array, or a class without constructors, bases or
  // virtual functions) built from list's values from next on throw nothing: each element from the
  // next value, or from as many as its own elements take when its braces are elided ([dcl.init.aggr]
  // 16: `std::Array<u32, 3> values = { 1u, 2u, 3u }`, the braces of its items), an element no value
  // reaches by its default member initializer, else as it is default constructed. next ends past the
  // values taken, which the caller holds against the list's size.
  std::optional<bool> aggregateInitializerNothrow(const Ty* part, Span<Expr*> list, size_t& next, int depth, const Subst* subst = nullptr);

  // Whether `T t = x;`, x's type given, is refused: an element's of a list, an argument's (initializes). False where that is
  // not known. This and the next refuse nothing for its access, which is asked of each use apart.
  bool initializationRefused(const Ty* t, const Ty* given);
  // A call of a function with these parameters, one per argument as the call's instance has them, and arguments of these
  // types (an lvalue's an lvalue reference) initializes one it takes as an object of a class, or as a reference to a new
  // one, by what C++ refuses there, a constructor or conversion function that is deleted.
  bool argumentsRefusedInCall(Span<const Ty*> params, const std::vector<const Ty*>& argTypes);
  // isInvocable: whether a value of type f can be called with arguments of these types (each a
  // reference type for an lvalue, as in C++'s declval). result, when given, is the call's type
  // where it is known; asked for a generic lambda's, its body is typed for the arguments.
  std::optional<bool> invocable(const Ty* f, const std::vector<const Ty*>& args, const Ty** result);
  // What `*` of a class's object gives (object: its type, a reference type for an lvalue): the result of the member or free
  // operator* it chooses; null where there is none, nullopt where its type is not known.
  std::optional<const Ty*> dereferencedObject(const Ty* object);
  // Why the member function that a pointer to one refers to (function: its type, with its qualifiers) is not called on this
  // object (its type without a reference; lvalue: an lvalue), as a message says it, null where it is ([expr.mptr.oper] 5, 6).
  static const char* memberCallRefused(const Ty* function, const Ty* object, bool lvalue);

  // The static constexpr `value` of class cls, its own or a base's, read for the instance its arguments make, a base's with
  // that base's arguments (`HasSize<double> : Constant<bool, false>`: V is false).
  std::optional<ConstValue> traitObjectValue(const Ty* cls, int depth);

  // Whether e names a tuple-like structured binding (its hidden `auto&&` variable, Walker::tupleBindings).
  static bool namesTupleBinding(const Expr* e);

  // Whether e is a parenthesized member access that is an xvalue (`(move(h).v)`, `(f().v)`: isXvalueMember), which
  // decltype gives as T&& ([dcl.type.decltype] 1.5); unparenthesized, it is the member's declared type.
  static bool parenthesizedXvalueMember(const Expr* e);

  // decltype of the member access m, which the walk typed t ([dcl.type.decltype] 1.3): the member's declared type, t
  // without the qualifiers its object added (MemberExpr::objectQualifiers).
  static const Ty* declaredMemberType(const MemberExpr* m, const Ty* t, TypeTable& types);

  // decltype(e) of e, which a walk typed t ([dcl.type.decltype] 1): a name's or a member access's declared type, else by
  // its value category, T& of an lvalue and T&& of an xvalue (`decltype(auto) r = (x);` is a reference). The walk's
  // decltype(auto) takes it, and the code generator's type of such a local in a template's instance (typeOfDeclIn).
  static const Ty* decltypeOfExpression(const Expr* e, const Ty* t, TypeTable& types);

  // `auto [a, b] = e;` of class type t: whether the library's TupleSize<t> (std::tuple_size) has
  // a member named value, which makes the binding tuple-like (design.md 4, structured bindings);
  // size gets that value, nothing when it is no constant.
  bool tupleSizeOf(const Ty* t, std::optional<int64_t>& size, int depth);

  // Whether class t has a member function template get whose first template parameter is a
  // constant (`template<int I> auto& get()`): its tuple-like bindings call e.get<i>(), as C++'s do.
  bool hasMemberGet(const Ty* t, int depth);

  // `path:line` of a token, `path:line:column` with --diagnostic-columns (sourceLocation).
  static std::string locationOf(const ParsedFile* file, uint32_t token);
  // Where token is, cited in an error reported in file from: `line N` in from itself (sourceLine), else as locationOf.
  static std::string placeFrom(const ParsedFile* from, const ParsedFile* file, uint32_t token);
  // The source text from token first to token last as written, for a fix's "write `NEW`, not `OLD`" (the
  // editor's quick fix replaces OLD where it starts, at the location's column); empty when out of range.
  static std::string spelledTokens(const ParsedFile* file, uint32_t first, uint32_t last);
  // A function declaration whose name is at token name: the last token of its declarator, before the body,
  // `;`, `= 0` or `= default` (`g() const`, `f() noexcept`), and the token `override` among them if any.
  static uint32_t declaratorEnd(const ParsedFile* file, uint32_t name, uint32_t* overrideToken = nullptr);

  void reportCheckerError(const ParsedFile* file, uint32_t token, const std::string& message, bool unused = false, bool follows = false);

  void reportCheckerError(const CheckerError& error);
  // Whether an error is reported at a token of file from `from` to `to`.
  bool checkerErrorBetween(const ParsedFile* file, uint32_t from, uint32_t to);
  // Whether one of the errors reported for the program, a unit's or a class instance's, is such a one (under checkerErrorsMutex).
  template<typename Is>
  bool anyCheckerError(const Is& is) const
  {
    for (const auto& [error, units] : checkerErrorSet)
      if (is(error))
        return true;
    for (const auto& [instance, errors] : classInstanceErrors)
      if (std::any_of(errors.begin(), errors.end(), is))
        return true;
    return false;
  }
  // The same for a caller that holds checkerErrorsMutex, and whether one is in the text of n, of file, or of what tells its value: a
  // constant that it names (`width + 1`), a constexpr function, the types of a class's members (`sizeof(Data)`), at any depth.
  // instances: errors of instances to look at too. counts: whether an error there counts (null: each does).
  bool errorBetween(const ParsedFile* file, uint32_t from, uint32_t to);
  bool errorOn(const ParsedFile* file, Node* n, const ErrorLists& instances = {}, const std::function<bool(const CheckerError&)>& counts = nullptr);
  // The errors of the checks of the copy f of a function's body for an instance, and of the copy of a generic lambda for a call
  // (either null: none; under checkerErrorsMutex).
  ErrorLists errorsOfInstance(const FunctionDecl* f, const LambdaExpr* lambda = nullptr) const;
  // The record of the check of an instance's initializer (checkInitializer) whose walk this thread is in, whose errors and
  // warnings are the instance's, however they are reported; null in any other, and in a cached answer's computation, which reports
  // to each of its askers.
  static const InstanceRecord* initializerChecked();
  // A warning of the checker's (no error: code is generated), kept by its unit as an error is.
  void reportCheckerWarning(const ParsedFile* file, uint32_t token, const std::string& message);

  // The errors the units given reported (and the layout asserts they met), taken back: the units
  // are walked or checked again and report what they still find. An error another unit reported
  // too stays.
  void forgetErrorsOf(const std::unordered_set<const void*>& units);

  // A declaration removed from a kept build (a compile server's, step 4: unindexFunction,
  // unindexMember): its walk's recorded reads go, and the errors its walk and its declared type
  // reported with them. Its walk is never run again to take them back, as a changed body's is, so a
  // removed function's error stayed in every later build until the server ended (E, 2026-11-04).
  void forgetUnitsOf(const Decl* d);
  // Forgets what typing a declaration taken out read: a changed name in its type is no one's declared type now.
  void forgetTyping(const Decl* d);
  // The scope whose names a declaration that an edit takes out or puts in is among: its container's, or, for one private to its
  // file (design.md 15), its file's private scope there. scopeToIndexIn makes that one with the file's first private name, as the
  // index does.
  Scope* scopeOfEntry(const Decl* d);
  Scope* scopeToIndexIn(Decl* d);
  // Takes d's entry of that name out of the scope it is in.
  void takeOutEntry(const Decl* d, uint32_t symbol);
  // What root declares of types, itself, those in it and those in the bodies of its functions and lambdas, is gone with it: nothing can name one
  // now (takenOut), their scopes and the entries in them are none of the index's, and their relations no one's.
  void takeOutTypes(Node* root);
  // Takes a class or an enumeration that an edit takes out whole out of the index: its entry, its scope's entries and those of the types
  // in it, what its walks and its members' read (GlobalScope::unindexClass, unindexEnum).
  void unindexType(Decl* d, uint32_t symbol);

