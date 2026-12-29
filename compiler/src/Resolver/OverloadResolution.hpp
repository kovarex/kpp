// GlobalScope::Impl, overload resolution: part of the class's body, included in it in GlobalScopeImpl.hpp, its
// definitions in OverloadResolution.cpp (resolver.cpp split, 2026-11-05, moved without a change; docs/design.md,
// "Compilation model").
  // ---------------- overload resolution ----------------

  // Is class `base` a (transitive) base of class `derived`? By scope, and for an instantiation also
  // by its arguments: a base they choose (`Const<Color> : Conditional<c, Value<T>, T>`) is not
  // linked to the class template's scope.
  bool isBaseClass(const Ty* base, const Ty* derived);
  // A class, or a lambda's closure type, a class too (a base of one: `template<class F> struct Holder : F`).
  static bool classOrClosure(const Ty* t) { return t->kind == TyKind::Class || t->kind == TyKind::Lambda; }

  // Whether a base of class t (directly or deeper) declares a virtual function whose override key
  // (overrideKey) is key: what a member function marked `override` must override (C++
  // [class.virtual]). Null when a base is not known.
  std::optional<bool> overridesVirtual(const Ty* t, const std::string& key, int depth = 0);
  // Whether member function f is virtual in class t: by its own words (saysVirtual), or, where `override(condition)` is all that
  // it says, by overriding a virtual function there.
  bool virtualIn(FunctionDecl* f, const Ty* t);
  // Every virtual function of a base of class t (directly or deeper) whose override key is key, into out, each base's member
  // list read as it is (no unit's read: a compile server's edit asks, outside any walk); false when a base is not known.
  bool collectOverridden(const Ty* t, const std::string& key, std::vector<FunctionDecl*>& out, int depth = 0);

  // The function said `final` in a base of class t (directly or deeper) that a member with this override key
  // (overrideKey) would override, with in base the base declaring it; null for none. Such an override is
  // ill-formed ([class.virtual] 4).
  FunctionDecl* finalOverridden(const Ty* t, const std::string& key, const Ty** base = nullptr, int depth = 0);
  // The error for member f overriding closed, base's final function (finalOverridden), reported in file; instance
  // names a class template's instance f is a member of.
  std::string finalOverrideMessage(FunctionDecl* f, FunctionDecl* closed, const Ty* base, const ParsedFile* file, const std::string& instance = {});
  // The virtual functions of t's bases that a member with this override key (overrideKey) overrides, each with the base
  // declaring it: on each path up the bases the nearest one of that key (C++ [class.virtual] 2). A base not known is left out.
  void overriddenFunctions(const Ty* t, const std::string& key, std::vector<std::pair<FunctionDecl*, const Ty*>>& out, int depth = 0);
  // The error for member f of class self (key: its overrideKey) returning other than what a function it overrides returns:
  // the same type, or a pointer or reference of the same kind to that one's class or a class derived from it, cv-qualified as
  // that one or less ([class.virtual] 8); empty when it does. Reported in file; instance names a class template's instance f
  // is a member of.
  std::string overrideResultError(FunctionDecl* f, const Ty* self, const std::string& key, const ParsedFile* file, const std::string& instance = {});
  // Says what is refused in a class, at a token of its file.
  using ClassReport = std::function<void(uint32_t token, const std::string& message)>;
  // No class derives from one said `final`, nor from one whose destructor is (its own, written or not, would override
  // that): an error at each such base of class t, def its definition.
  void checkFinalBases(const Ty* t, ClassDecl* def, const ClassReport& report);
  // An error where the condition of f's `override(condition)` is no constant in class t, or says otherwise than overrides, which
  // tells whether f overrides a virtual function there; instance names a class template's instance.
  void checkOverrideCondition(FunctionDecl* f, const Ty* t, bool overrides, const ClassReport& report, const std::string& instance = {});
  // No class is its own base, through a class template's instance either (`struct Own : Wrap<Own>` with `template<typename T>
  // struct Wrap : T`): an error at the class of the cycle that comes first (closesBaseCycle), def the definition of that class t.
  // So is one that has more than maxBasesOfOne bases, theirs included.
  void checkOwnBase(const Ty* t, ClassDecl* def, const ClassReport& report);
  // What the bases of class t, def its definition, make wrong in it: itself for one (checkOwnBase), a final one
  // (checkFinalBases), a member that overrides a final function, one that returns other than the function it overrides
  // (overrideResultError), one that says `override` and overrides none or overrides and does not say so (design.md 23b). For a
  // class that is or is in a template's instance: a class template's (GlobalScope::checkClassInstances), one that an instance's
  // code declares (the instance's walk); the walk checks any other class's members itself (Walker::checkOverride).
  void checkInstanceBases(const Ty* t, ClassDecl* def, const ClassReport& report);

  // Whether a class's bases, as its scope and its bases' scopes link them (once, without
  // arguments), leave one out: a base its arguments decide, a specialization among them, or one outside the program.
  // in, also: two bases that are not asked, nor what they derive from: those that a name was found in, which another base, one left
  // out, may have too, or a specialization in the place of one on the way to them.
  bool hasUnlinkedBase(Scope* cls, int depth = 0, const Scope* in = nullptr, const Scope* also = nullptr);

  // Is `base` a (transitive) base class scope of `derived`?
  bool isBaseScope(Scope* base, Scope* derived, int depth = 0);

  Scope* classScopeOf(const Ty* t);

  static constexpr int NotViable = 1000;

  // The type of function d's name: t, its declared type under subst, noexcept as d is there and
  // with a member function's qualifiers (declaredTypeOf's signature has neither: calls, overrides and
  // redeclarations compare that).
  const Ty* namedFunctionType(Decl* d, const Ty* t, const Subst* subst);
  // Whether a parameter of the function type ft depends on a template's parameters. The candidates of a call or an operator, and a
  // call's arguments, are judged by this, never by types.isDependent(ft): the type of a function whose body gives its result
  // (`auto pick(f64 x) { ... }`) is `auto(f64)`, a dependent one, until a walk has reached that body. Until 2026-12-24 such an
  // operator was no candidate, and such a call was not checked, by which file was walked first: `Mode::Low < Mode::High` beside
  // `auto operator<=>(Mode, Mode)` was the built-in `<` in some builds, SILENT, and a call that an `auto` function and another one
  // take equally well called the first (specs language/operator_with_a_deduced_result_is_a_candidate_in_every_build and
  // language/call_with_a_deduced_result_is_checked_in_every_build).
  bool dependentParameters(const Ty* ft) const;

  // A noexcept virtual function of t's bases that f, a member of self, overrides; null when none is. key: f's
  // overrideKey, made once a base function of f's name is found (empty until then: most have none).
  FunctionDecl* overriddenNoexcept(const Ty* t, FunctionDecl* f, const Ty* self, std::string& key, int depth);

  // Whether function type from is function type to with noexcept on it: the one conversion between
  // function types (a pointer, a member pointer, a reference; [conv.fctptr]), never the other way.
  bool losesNoexcept(const Ty* from, const Ty* to);

  // Whether closure type closure's call operator has function type fn's parameter and result types (a parameter's
  // top-level const aside, as a function type drops it), the type of the pointer its conversion gives
  // ([expr.prim.lambda.closure] 8), noexcept and the calling convention aside. True where a type is not known yet.
  bool sameFunctionSignature(const Ty* closure, const Ty* fn);
  // The type of the generic lambda closure's call operator whose pointer the conversion to a pointer to fn gives
  // ([expr.prim.lambda.closure] 9), and own, its template arguments: deduced from fn's parameter types as they are, a
  // reference kept ([temp.deduct.conv]), its constraints satisfied, its parameters and result those of fn. Null where there is
  // none, nullopt where a type is not known yet.
  std::optional<const Ty*> closureForPointer(const Ty* closure, const Ty* fn, Subst& own);
  // The template arguments of the generic lambda closure in its parameters' order, given those deduced: a parameter that has
  // none its default argument, a pack no elements. Nullopt where one is missing or not known.
  std::optional<Subst> closureTemplateArgs(const Ty* closure, const Subst& deduced);
  // The pointer to its function that a closure converts to, noexcept as its call operator is under s: only of a lambda that
  // is not generic and has no lambda-capture ([expr.prim.lambda.closure] 8); null otherwise.
  const Ty* closureFunctionPointer(const Ty* closure, const Subst* s);
  // Whether the requires clause of a lambda that is not generic does not hold for the arguments of the template around it: the
  // closure is not called then and converts to no pointer. (A generic one's is asked with its own arguments: closureForPointer.)
  bool closureRuledOut(const Ty* closure);

  // Rank of list-initializing an object of type p from a brace list's elements (C++'s
  // [over.ics.list]): a scalar from its one element (from none: value-initialized); a class from
  // one element of its own type (or of a derived one), else by a constructor taking the elements
  // (an InitializerList one taking each of them), else as an aggregate whose bases and data
  // members take them in order, a user-defined conversion. 2 when the elements or the class are
  // not known; an aggregate that brace elision may fill is not followed and taken as viable. A
  // list nested in another's elements is not judged: the conversions under it would run out of
  // conversionRank's depth and read as not viable (`{"x", {"input_scale", 1}}` for a
  // Vector<NoiseFunctionParameter>).
  // The base classes (as instances, under p's arguments) whose constructors class def of type p
  // inherits with `using Vector2::Vector2;`, and those they inherit in turn.
  void inheritedConstructorSources(ClassDecl* def, const Ty* p, std::vector<const Ty*>& out, int depth, int level = 0);
  // Adds the base (an instance, under p's arguments) whose constructors class def of type p inherits by its using-declaration u
  // (inheritsConstructors: `using Base::Base;`, `using BaseType::TFutureBase;` through an alias), each element's of a pack
  // expansion (`using Base<Types>::Base...;`); false, with none added, where one is no known class.
  bool inheritedConstructorBases(ClassDecl* def, const Ty* p, UsingNameDecl* u, int depth, std::vector<const Ty*>& out);
  // The base of class p that a using-declaration of it names and that brings it the constructors of declaring (chooseConstructor's
  // inheritedFrom): that one, or a base that inherits them from it in turn; null if none (GlobalScope::inheritingBase).
  const Ty* inheritingBase(const Ty* p, const Ty* declaring);
  // A kpp enum that declares constructors (kovarex, 2026-11-11: `Direction() { this = None; }`): its definition; null for
  // any other type, and for an enum declaring none (GlobalScope::enumWithConstructors).
  EnumDecl* enumWithConstructors(const Ty* t);
  // The definition of the enumeration t where it is one that can have members, a kpp enum or an explicit type; else null.
  EnumDecl* enumWithMembers(const Ty* t);
  FunctionDecl* enumConversion(const Ty* from, const Ty* to, bool direct);
  // The one rule for which constructor a construction runs (design.md 24; GlobalScope::chooseConstructor). Of one object, null
  // where the implicit copy or move constructor takes it better, or a conversion function of its class: from, when given,
  // says which (GlobalScope::objectFrom).
  // reference: the object made is a temporary for this reference to bind, so of the conversion functions only those are asked that
  // give an rvalue it binds (explicitToo: explicit ones too).
  FunctionDecl* chooseConstructor(const Ty* classType, const std::vector<const Ty*>& argTypes, const std::vector<bool>* nullConstants,
                                  const Ty** inheritedFrom, bool implicitOnly = false, bool* ambiguous = nullptr,
                                  GlobalScope::ObjectFrom* from = nullptr, const Ty* reference = nullptr, bool explicitToo = false);
  GlobalScope::ObjectFrom objectFrom(const Ty* t, const Ty* given, bool copyInit);
  GlobalScope::ObjectFrom conversionResultFrom(const Ty* t, const Ty* result, bool copyInit);
  GlobalScope::ObjectFrom referenceFrom(const Ty* reference, const Ty* given, bool direct);
  GlobalScope::BindingFault bindingFault(const Ty* reference, const Ty* given, bool direct);
  bool elementIsOwnerRead(const Ty* element, const Ty* variable);
  GlobalScope::BindingFault castFault(const Ty* reference, const Ty* given, const Expr* cast);
  // Whether the reference, of a type that names no parameter, binds a temporary: an rvalue one, and an lvalue one to const alone.
  bool bindsTemporary(const Ty* reference);
  bool castNamesBytes(const Ty* reference, const Ty* given);
  // Whether the bytes that such a cast names can be meant: not those of an object which the cast looks like it converts, one smaller than
  // the scalar that the reference refers to, a bool's of what is none, and a class's that has a constructor for it not marked implicit.
  bool castReadsObject(const Ty* reference, const Ty* given);
  std::string bindingFaultText(GlobalScope::BindingFault fault, std::string_view what, const Ty* reference, const Ty* given);
  std::string castFaultText(GlobalScope::BindingFault fault, const Expr* cast, const Ty* reference, const Ty* given);
  std::string castNeeded(const Ty* given, const Ty* to, bool direct);
  std::string enumOperatorRefused(P op, const Ty* left, const Ty* right);
  const Ty* implicitConversionOfExplicitType(const Ty* t);
  // castNeeded's answer for the closure of a lambda given to a scalar type, both without their references and const.
  std::string closureCastNeeded(const Ty* closure, const Ty* to);
  // castNeeded's words for a pointer to a member, from, and what it is given to, both without their references and const.
  std::string memberPointerCastNeeded(const Ty* from, const Ty* to);
  // What the conversion function that makes an object of class t of one of type given gives, or null where none makes it.
  const Ty* conversionResult(const Ty* t, const Ty* given);
  GlobalScope::ObjectFrom assignedFrom(const Ty* t, const Ty* given, const Ty*& reference);
  // [over.match.list] 1.1: the InitializerList constructor a list-initialization runs (GlobalScope::chooseListConstructor).
  FunctionDecl* chooseListConstructor(const Ty* classType, const Ty* list, const Ty** inheritedFrom = nullptr, bool* ambiguous = nullptr,
                                      const Ty** element = nullptr);
  // [dcl.init.list] 2: whether constructor f, of a class whose arguments s gives, is an InitializerList constructor: its first
  // parameter an InitializerList<E> or a reference to one, and each other one defaulted or a pack of its class template's
  // that this instance leaves empty (the instance C++ makes declares no parameter for it: uLang's `TArrayG(std::
  // initializer_list<InElementType>, RawAllocatorArgsType&&...)` of a TArray); a pack of a constructor template's own is
  // none, as clang and g++ have it.
  bool isListConstructor(FunctionDecl* f, const Subst& s);
  // A class with a conversion operator, its own or a base's: any, also one that no use of an object finds (conversionsFound).
  bool hasConversionOperator(const Ty* k, int level = 0);
  // Whether a value of type `from` copy-initialises class `to` by an ambiguous conversion ([over.match.copy] 1.1,
  // [over.best.ics] 10): two of its converting constructors, or one and a conversion function of the value's class, take the
  // value equally well. A value of the class or a class derived from it, one that does not convert and a typed union's are
  // not asked: false. nullConstants: as chooseConstructor's (the literal 0 a null pointer for a pointer).
  bool ambiguousCopy(const Ty* from, const Ty* to, const std::vector<bool>* nullConstants = nullptr);
  // A conversion function that can give what a conversion asks for, with what C++ compares two of them by.
  struct ConversionFunction
  {
    FunctionDecl* f;
    const Ty* in;           // the class that declares it
    Subst args;             // that class's arguments, and those deduced for its own parameters
    const Ty* result;       // as declared, a reference kept
    const Ty* to = nullptr; // the type asked for, no reference
    int rank = NotViable;   // its result's conversion to the type asked for
    int addedQualifiers = 0; // const and volatile it adds to the object's (fewer is better: a subset of the other's)
    bool rvalueBinding = false; // its implicit object parameter an rvalue reference that binds the object

    bool refQualified() const { return FunctionDecl::RefQualifier(this->f->refQualifier) != FunctionDecl::RefQualifier::None; }
    bool isTemplate() const { return !this->f->templateParams.empty(); }
    // (one declaration in two instances of a class template is two functions)
    bool same(const ConversionFunction& other) const { return this->f == other.f && this->in == other.in; }
  };
  // The conversion functions that a use of an object of class cls finds, its own and those it inherits, its own class's first:
  // none that a derived class's to the same type hides ([class.conv.fct] 5: `i32&` and `i32` are two types; a template's, one of
  // the same form alone), and none that its own requires clause rules out ([over.match.viable] 3), which hides a base's all the
  // same. The result of a template is as it is declared, of its own parameters; null: not known here.
  std::vector<ConversionFunction> conversionsFound(const Ty* cls);
  // The same, each with what candidate makes of it (a template's parameters deduced, its result): false where it is none.
  // ofOneName: they are what one name finds (`object.operator T()`), a class's own hides all of its bases'.
  template<typename Candidate>
  std::vector<ConversionFunction> conversionsFound(const Ty* cls, Candidate&& candidate, bool ofOneName = false);
  bool isExplicit(const ConversionFunction& function) { return this->isExplicit(function.f, function.args.empty() ? nullptr : &function.args); }
  // Whether member function f is called on an object given as `from`: a const object calls const ones only, a volatile one
  // volatile ones, an lvalue (T&) none declared `&&`, an rvalue (T&&) none declared `&` that is not const (a plain T: not known).
  bool calledOn(const FunctionDecl* f, const Ty* from);
  // The types that a contextual implicit conversion could make of an object of class `from` ([conv] 5: `delete object` a pointer,
  // ToPointer; a switch's condition an integer or an enumeration, ToIntegral): what its conversion functions, and those it
  // inherits, that are not explicit give, whatever object each of them is called on. The conversion is to the one there is.
  std::vector<const Ty*> contextualTypes(const Ty* from, ConversionKind kind);
  // Those of class `from`, its own and those it inherits, that a conversion to `to` may run (chooseConversion's parameters).
  std::vector<ConversionFunction> conversionFunctions(const Ty* from, const Ty* to, ConversionKind kind, bool explicitCast, bool contextualBool);
  // What makes the object where it is this one (GlobalScope::objectFrom).
  GlobalScope::ObjectFrom objectOf(const ConversionFunction& function);
  // Whether of two functions that an object is as good for a gives class t itself and b one derived from it: a constructor given
  // a's object is then the better, though two functions make them ([over.ics.rank] 3.3 has them alike; clang and g++ take a).
  bool nearerConversion(const ConversionFunction& a, const ConversionFunction& b, const Ty* t);
  // The conversion function of an object of another class by which class t's copy or move constructor takes it in a
  // direct-initialization, `T t(object)`: each of the two takes what the best function for its parameter gives ([dcl.init.ref]
  // 5: `const T&` what a function refers to before a temporary). Null where there is none, or two alike (ambiguous, with the
  // functions between which it is).
  const ConversionFunction* conversionToCopy(const Ty* t, ClassDecl* def, const Ty* object, std::vector<ConversionFunction>& functions, bool& ambiguous);
  // Whether a is better than b, which is as good by all that comes before ([over.match.best.general] 2.5, 2.6): the more
  // specialized of two templates, then the more constrained of two functions of one class.
  bool moreConstrainedConversion(const ConversionFunction& a, const ConversionFunction& b);
  // The one of them that is better than every other; null where two are equally good (ambiguous) or there is none. named: they are
  // what one name finds, of which two bases' are equally good whatever the object.
  const ConversionFunction* bestConversion(const std::vector<ConversionFunction>& functions, bool& ambiguous, bool named = false);
  // Which of two types converts better to the type `to` where both conversions have the rank of a conversion ([over.ics.rank]
  // 3.2.1, 4): what is no pointer to a bool, a pointer that needs no qualification conversion besides, a `Middle*` to a
  // `Base*` or a `void*` before a `Derived*`. -1: a, 1: b, 0: neither.
  int compareSources(const Ty* a, const Ty* b, const Ty* to);
  // The one rule for which conversion operator a conversion runs (design.md 24; GlobalScope::chooseConversion).
  // contextualBool: a conversion to bool may use an explicit operator bool (a condition); false for a
  // copy-initialization, an argument (C++ [class.conv.fct] 2).
  // ambiguous, when given: two operators were equally good (null returned).
  FunctionDecl* chooseConversion(const Ty* from, const Ty* to, ConversionKind kind, bool explicitCast, const Ty** foundIn, Subst* opArgs,
                                 bool contextualBool = true, bool* ambiguous = nullptr);

  // How brace list `list` (TypeTable::braceList) converts to p, a parameter's type without its reference ([over.ics.list]):
  // a conversion rank, NotViable, or 2 where that is not known.
  int listInitRank(const Ty* list, const Ty* p, int depth);
  // The types of a construction's arguments as an error writes them, a list's in braces: `int32, {double, .b = int32}`.
  std::string listedArguments(Span<Expr*> args, const std::vector<const Ty*>& argTypes);
  // The type of the one element of `list` that a parameter of type `reference` refers to itself ([dcl.init.list] 3.9): of the type
  // it refers to or of a class derived from it, so that the list converts as that element does. Null: it makes a temporary.
  const Ty* boundListElement(const Ty* list, const Ty* reference);
  // A list naming members (`{.uri = path, .detached = true}`, names its TypeTable::designatorsOf), [over.ics.list] 2: only
  // an aggregate class takes it (aggregateClass: no class with constructors, nor a struct with them, though `S{.x = 1}` is
  // its member-wise construction, design.md 30), by a user-defined conversion (4): each value converting to the member its
  // designator names, or to the one after the last named (as code generation places a value naming none), no member twice,
  // and none left out a reference without an initializer. Until 2026-12-01 the values were matched with the members in
  // order: Unreal Engine's Core's `FProcess Process{{.Uri = path, .Arguments = args, .bDetached = true, .bInheritHandles =
  // true}, ProcessId}` found no constructor taking its FProcessStartInfo, whose third member is no bool.
  int designatedListRank(const std::vector<const Ty*>& elems, const Ty* names, const Ty* p, int depth);

  // Whether constructor f (of a class whose arguments s binds) takes these arguments: their count,
  // its template's deduction, and each converts to its parameter (one not known is taken as
  // converting).
  bool constructorTakes(FunctionDecl* f, const std::vector<const Ty*>& argTypes, const Subst& s, int depth);
  // Binds each of f's own template parameter packs s does not have to an empty pack, as C++ deduces one the arguments
  // leave ([temp.arg.explicit] 4).
  void bindUndeducedPacksEmpty(FunctionDecl* f, Subst& s);

  // Rank of converting an argument of type `arg` to a parameter of type `param`: 0 exact, 1 exact with a qualifier more (a
  // pointer's, or that of the type a reference is to) or a noexcept less, 2 promotion, 3 standard conversion, 4 user-defined, 5
  // the same for a `const T&`, NotViable. A reference that no object of the argument's own type binds has the rank of the
  // conversion to the value it is bound to ([over.ics.ref] 2).
  // userDefined false: standard conversions only, as a converting constructor's argument takes
  // ([over.best.ics] 4): no user-defined conversion is explored (thread C's explicit-by-default trial:
  // MapPosition from X considered TilePosition(const Optional<MapPosition>&), whose argument tried
  // Optional's converting constructor, whose requires clause asked isConstructible<MapPosition, X>
  // again, a recursion only the stack's end stopped, its error different at each run).
  int conversionRank(const Ty* arg, const Ty* param, int depth = 0, bool userDefined = true);
  // Whether to rank that conversion makes instances: it asks a class for its constructors or its conversion functions, each with
  // constraints and parameters of its own, a function for the type that its body gives, or an instance that nothing has looked
  // into yet for its bases.
  bool mayInstantiate(const Ty* arg, const Ty* param);
  // Whether that conversion of an argument of f's is asked last, once f's constraints are known to hold and its type to form for
  // the arguments, as one that makes instances is: a function that these rule out is no candidate, whatever its conversions would
  // find ([temp.deduct] 5, 7, [over.match.viable] 2, 3). declared: the parameter's type before deduction; one that names none of
  // f's template parameters takes its argument before f's type is formed, unless the call writes template arguments (written):
  // f's type is formed with those first ([temp.deduct] 2).
  bool convertsLast(const FunctionDecl* f, const Ty* declared, const Ty* arg, const Ty* param, bool written);
  // How an argument's conversions to a parameter of each of two candidates compare ([over.ics.rank]), of the ranks that
  // conversionRank gives them, or 6 for one that C's `...` or a Text takes: -1 the one to paramA is the better, 1 the one to
  // paramB, 0 neither. A parameter's type is null where it is not known, and its rank alone tells then. null: the argument is a
  // null pointer constant. plainObject: a parameter is the implicit object parameter of a member function without a
  // ref-qualifier, which binds an object that ends as it does any other (3.2.3). Calls (chooseAmong), an object called by a
  // pointer that it converts to (surrogateFunction) and class template argument deduction (betterCandidate) rank by it.
  int conversionOrder(const Ty* arg, const Ty* paramA, int rankA, const Ty* paramB, int rankB, bool null = false,
                      bool plainObject = false);
  // The same of two standard conversions (ranks 0 to 3), by the rules of [over.ics.rank] 3.2 in their order: the identity before
  // any other, the better rank, of one rank the rules of 4 (a pointer to bool, an enumeration's underlying type, the nearer
  // base), an rvalue reference to what ends before an lvalue reference, and last the fewer qualifiers.
  int compareStandardConversions(const Ty* arg, const Ty* paramA, int rankA, const Ty* paramB, int rankB, bool null = false,
                                 bool plainObject = false);
  // The same of a brace list and two parameters neither of which is a class or a reference to one: by the conversion of the
  // worst of its elements ([over.ics.list] 6), then, of two arrays of one element type, the shorter ([over.ics.rank] 3.1).
  int listTargetsOrder(const Ty* list, const Ty* paramA, const Ty* paramB);
  // The same of two user-defined ones (ranks 4 and 5): two by one function compare by the standard conversions of what it gives,
  // and are alike by two functions, or where they make a value for the one parameter and bind a reference for the other
  // ([over.ics.rank] 3.3).
  int compareUserDefined(const Ty* arg, const Ty* paramA, const Ty* paramB);
  // How an operator's candidate takes an operand: the rank of its conversion (conversionRank's) and the parameter that it is to,
  // for a member's object the implicit one ([over.match.funcs] 4), for a built-in operator's operand the type it takes;
  // plainObject: the object of a member without a ref-qualifier, as conversionOrder has it.
  struct OperandConversion
  {
    int rank;
    const Ty* param;
    bool plainObject = false;
  };
  // (one per operand, as they are written)
  using OperandConversions = std::vector<OperandConversion>;
  // How two candidates take an operand compare: -1 a is the better, 1 b, 0 neither.
  int compareOperand(const Ty* operand, const OperandConversion& a, const OperandConversion& b)
  {
    return conversionOrder(operand, a.param, a.rank, b.param, b.rank, false, a.plainObject || b.plainObject);
  }

  // Whether an object of type t is const: t's own const, an array's its elements' ([basic.type.qualifier]
  // 3: `const int (&)[3]` is a reference to const, a brace list or a temporary binds it).
  static bool isConstObject(const Ty* t);
  // Whether an object of type t is volatile: t's own volatile, an array's its elements'.
  static bool isVolatileObject(const Ty* t);
  // t without its const and volatile, an array's elements' included (`const int[3]` is an int[3]).
  const Ty* unqualifiedDeep(const Ty* t);

  // The type a class operand of a built-in operator converts to (`area < smallBlueprintAreaSize`
  // with a Const<float>): the result of its one non-explicit conversion operator to a non-class
  // type, its own or inherited (under its arguments); null when it has none or several. A template's may give any other type
  // too: null beside one (builtinOperands ranks them), unless templates is false.
  const Ty* scalarConversionOf(const Ty* cls, bool templates = true);
  // Adds `const T*` for each `T*` among them and, where volatileToo, `const volatile T*` for each `const T*`: a built-in operator's
  // candidates are of these too ([over.built]), and a class that gives the one by one conversion function and the other by another,
  // a template's, is taken as neither. (clang's candidates: the volatile ones where an operand is of no class.)
  void addQualifiedPointers(std::vector<const Ty*>& pointers, bool volatileToo);
  // GlobalScope::takesObject says what it does.
  bool takesObject(const FunctionDecl* f, const Ty* object) const;
  // GlobalScope::subscriptPointerOf says what it does; for `*object` where dereferenced.
  const Ty* subscriptPointerOf(const Ty* object, bool* ambiguousOut, bool dereferenced = false);
  // A class object as chooseConversion takes it, from the type an argument presents to overload
  // resolution (argumentType's: an lvalue T&, an xvalue T&&, a prvalue T): an lvalue as T&, an
  // rvalue as T&&, which a ref-qualified conversion operator tells apart.
  const Ty* conversionObject(const Ty* arg) { return !arg || arg->isReference() || !arg->isKnown() ? arg : types.rref(arg); }
  // Whether a built-in operator op ([over.built]) takes operands of these types (no class: a class
  // operand is what it converts to; r null for a unary operator): arithmetic types and unscoped
  // enumerations for the arithmetic operators, integral ones for %, the bitwise and the shift
  // operators, a pointer and an integer for + and -, two of one enumeration (a scoped one too) or
  // two pointers for a comparison, what converts to bool for ! && and ||. A scoped enumeration has
  // no built-in `|` (Factorio's `status | EntityStatus::Working`, the member operator| alone).
  bool builtinOperatorTakes(P op, const Ty* l, const Ty* r);
  // GlobalScope::builtinOperands says what it does.
  bool builtinOperands(P op, const Ty* l, const Ty* r, const Ty** lc, const Ty** rc, bool* ambiguousOut);
  // A comparison (op) of a class with a pointer, an array or, for == and !=, nullptr (l and r in either order): the
  // built-in candidates that take the pointer are those of pointer types, `bool operator==(T*, T*)` and the relational
  // ones ([over.built] 16, 19), as it converts to no promoted arithmetic type, enumeration or pointer to member, so the
  // class takes part through its conversion operators to pointers alone, whatever else it converts to (uLang's TSPtrG:
  // `operator ObjectType*() const` beside `operator bool()`). out: the T* worth ranking, each pointer such an operator
  // gives, the other operand's own and their composite pointer types; empty where the class converts to no pointer,
  // or where an operator to a pointer to member or nullptr_t, a template's too, makes candidates not taken here. False
  // when the operands are not a class and a pointer.
  bool pointerComparisonCandidates(P op, const Ty* l, const Ty* r, std::vector<const Ty*>& out);
  // A free operator function f (subst: its class's arguments, for a friend of an instance) against
  // the built-in operator on the class operands' conversions to scalars, as C++ ranks the two
  // ([over.match.oper]; the class has no member operator): operand by operand, the one that takes
  // it without a user-defined conversion is the better there. 1: f is chosen, 0: the built-in is,
  // -1: neither is better (`-n` with Num's operator double beside `operator-(const Other&)` and
  // Other's constructor from a Num), an ambiguous call.
  int freeOperatorAgainstBuiltin(FunctionDecl* f, const Subst* subst, P op, const std::vector<const Ty*>& operands);
  // A class's member operator f (subst: the class's arguments) on lhs and rhs against the built-in
  // operator on the operands' conversions, ranked as above: the member takes its object as it is,
  // the built-in through the class's conversion operator, so the member is the better on the left;
  // the built-in is on the right where the member takes it by a user-defined conversion and it is
  // no class (`n < 2.0` with Num's operator<(Num), `implicit Num(double)` and `operator double()`,
  // which clang rejects as ambiguous). 1: f is chosen, -1: an ambiguous call. Arithmetic,
  // comparison, bitwise, shift and logical operators only (a built-in assignment converts no left
  // operand, [over.match.oper] 4). On a SIMD vector too (`float32x4 < __m128`, which clang rejects:
  // classes/member_operator_against_builtin_vector_is_ambiguous), which Factorio's SSE.hpp answers
  // with exact free operators, converted for every platform.
  int memberOperatorAgainstBuiltin(FunctionDecl* f, const Subst* subst, P op, const Ty* lhs, const Ty* rhs);

  // Whether t names a member of a class no longer dependent that has none such (a substitution failure).
  bool namesMissingMember(const Ty* t, int depth = 0);
  // Whether t names a member of a class (`typename X<...>::type`), anywhere in it.
  bool namesDependentMember(const Ty* t, int depth = 0);
  // The first qualified name that function template f's result and parameter types write in a template argument list,
  // with a qualifier that names one of f's template parameters (`VoidT<T::type>*`, `typename AlwaysVoid<typename
  // T::type>::type`), that names nothing under the deduced arguments s (qualifiedNameForms), though the type it is written
  // in drops it ([temp.deduct] 8, CWG 1558): f is then no candidate. Null when each names something. resultAlone: as
  // signatureForms'.
  NamedType* writtenNameNotFormed(FunctionDecl* f, const Subst& s, bool resultAlone = false);
  // Whether what function template f's result and parameter types write and that names one of its template parameters forms
  // (writtenForms) under the deduced arguments s: where it does not, f is no candidate. resultAlone: of its result alone, unless
  // that is a trailing one.
  Formed signatureForms(FunctionDecl* f, const Subst& s, FormingNote* note = nullptr, bool resultAlone = false);
  Formed signatureFormsNow(FunctionDecl* f, const Subst& s, FormingNote* note, bool resultAlone);
  // Whether f, a function template declared as declared, stands under the deduced arguments s by what comes before the types of
  // its parameters: its constraints, then its result ([temp.deduct] 5, 7: a type is formed in the order it is written, up to what
  // does not form). Asked before a parameter whose type is a class's member, `const typename Value<C>::Key&`, for which that
  // class is looked into: none where no parameter has such a type. throughBases: as chooseAmong's membersThroughBases.
  std::optional<bool> standsBeforeParameters(FunctionDecl* f, const Ty* declared, const Subst& s, bool throughBases);
  // Whether the type of f, a template that a call or a conversion may take, or a constructor or guide that deduces its class's
  // arguments, forms under the arguments s, all of them known ([temp.deduct] 7, 8): where it does not, f is no candidate.
  // declared: f's type before them.
  Formed typeForms(FunctionDecl* f, const Ty* declared, const Subst& s, FormingNote* note = nullptr);
  // The error of a constant of f's type or of a default template argument, undecided under s (constWhy: the reason).
  std::string undecidedConstant(FunctionDecl* f, const Subst& s);
  // Whether a conversion operator of class a, or of one of its bases (under a's arguments: `Const<float> : Value<float>` with
  // Value's `operator const T&()`), gives what converts to param by a standard conversion: one that an object given so calls
  // (a: an lvalue's a T&, an rvalue's a T&&, a T of either), an explicit one with allowExplicit alone. An ambiguous conversion
  // is one too.
  bool convertsByOperator(const Ty* a, const Ty* param, int depth, int baseDepth = 0, bool allowExplicit = false);
  // Whether a non-explicit constructor of class p that one argument is enough for takes arg by a standard conversion, its own
  // or one a `using Base::Base;` inherits (not the base's copy or move constructor): a user-defined conversion.
  bool convertsByConstructor(const Ty* arg, const Ty* p, int depth);
  bool convertsByConstructorNow(const Ty* arg, const Ty* p, int depth);


  // Whether data member m of a class template, a `when` member on its parameters (design.md 19), exists in the
  // instance whose arguments subst binds: its condition folded there, in the class's scope, as the layout folds it
  // (codegen's whenMemberHolds). Nothing when the condition is no constant here.
  std::optional<bool> whenMemberHolds(Decl* m, const Subst& subst, int depth = 0);
  // Whether that instance is without data member m, whose condition does not hold there: then nothing of the class counts it, its
  // construction, comparison, traits, bindings and reflection no more than its layout. (One whose condition is no constant counts as there:
  // checkInstanceConditions says it.)
  bool absentMember(Decl* m, const Subst& subst);
  // Whether a constructor's initializer is that of such a member, and so not there either (the instance's absentMemberInit).
  bool absentInstanceInit(ClassDecl* cls, const FunctionDecl::CtorInit& init, const Subst& subst);
  // The data member that a designator names in class c, of arguments s (`{.x = 1}`): one of c's own, or of an anonymous
  // struct or union of c's, at any depth, whose members' names are c's ([class.union.anon] 1). One whose `when` condition
  // does not hold is none (design.md 19).
  DesignatedMember designatedMember(ClassDecl* c, const Subst& s, uint32_t symbol, int depth = 0);

  // Of the data members a class template declares with m's name, m a `when` one decided per instance (design.md 19:
  // `when (isTriviallyCopyable<T>) T copy; when (!isTriviallyCopyable<T>) short copy;`), the one that exists in the
  // instance whose arguments subst binds (holding 1), or how many do (holding 0 or 2 and more: an error where it is
  // named). Null with undecided when a condition is no constant here.
  Decl* whenMemberOf(Decl* m, const Subst& subst, int& holding, bool& undecided, int depth = 0);

  // The named return variable's candidate in a function's body (NRVO, kovarex 2026-11-04;
  // GlobalScope::namedReturnVariable): the one automatic local every `return` of the body names
  // (nested lambdas' and local classes' returns aside), declared by a declaration statement or a
  // range-for, and not static, thread_local, extern, a structured binding, absent by its `when` or
  // declared alignas (the caller's result has its class's alignment alone); null with why
  // otherwise. Whether its type is the result's class (and it is not volatile) is the caller's to
  // compare, under the arguments it runs with: an instance's template arguments for codegen
  // (GlobalScope::namedReturnVariable's args), an evaluation's for the interpreter (a template's
  // body under its arguments).
  static VariableDecl* namedReturnCandidate(const Stmt* body, std::string* why);

  // The named return variable of the function whose body runs under ctx (the interpreter's call),
  // result its declared result: the candidate (namedReturnCandidate, kept per body during the
  // outermost evaluation: constNamedReturns), when its type under ctx's arguments is that class and
  // it is not volatile; else null.
  const VariableDecl* constNamedReturn(const Stmt* body, const Ty* result, const TypeContext& ctx, int depth);

  // The function type or the pointer to one that a conversion function of object gives and that takes args, as the call `object(args)`
  // calls it ([over.call.object] 2); chosen: set to that conversion function.
  // (only: set to the type that the one such conversion gives, where the object has no other and its function does not take the
  // arguments, for the error that says why)
  const Ty* surrogateFunction(const Ty* object, const std::vector<const Ty*>& args, bool& ambiguous, FunctionDecl** chosen = nullptr, const Ty** only = nullptr);

  // A function that an operator on one operand or two may call ([over.match.oper] 3): a member of the first operand's class, or a
  // free one, a friend among them; classArgs: the arguments of its class (null: none). A comparison's rewritten candidates (3.4)
  // are the `==` for `a != b`, the `<=>` for `a < b`, and each with the operands turned round, `b == a`.
  struct OperatorCandidate
  {
    FunctionDecl* function = nullptr;
    const Subst* classArgs = nullptr;
    bool member = false;
    bool rewritten = false;
    bool reversed = false;
  };

  struct Candidate
  {
    FunctionDecl* f;
    std::vector<int> ranks;
    int thisRank; // 0 exact constness, 1 const method on a non-const object, NotViable if const object/non-const method
    int refRank = 0; // an rvalue object: 1 for a member qualified &&, 2 for one qualified &, 0 for one that is neither ([over.ics.rank] 3.2.3)
    std::vector<const Ty*> params; // per rank: the parameter's type (null for a variadic tail)
    bool emptyText = false; // its Text parameter takes no pieces (design.md 14)
    bool zeroAsPointer = false; // it takes a literal 0 as a pointer, which kpp's own sources never do (design.md, "The core language")
    // A conversion function beside constructors (chooseConstructor): its one parameter is its implicit object parameter, and of two
    // the better result decides before their being templates does ([over.match.best] 2.2), then moreConstrainedConversion.
    const ConversionFunction* conversion = nullptr;
    // The argument that is the object of a function without a ref-qualifier, which binds one that ends as it does any other
    // ([over.ics.rank] 3.2.3): of a member among an operator's candidates (chooseOperator), of a conversion function.
    size_t plainObject = SIZE_MAX;
    int resultRank = 0;
    const Subst* subst = nullptr; // the class arguments it is typed with (chooseAmong's candidateSubsts)
    size_t index = 0;             // its place among the candidates
    Node* undecided = nullptr;    // a constant in its type that the compiler cannot evaluate (Formed::Undecided), which
    std::string undecidedWhy;     // leaves open whether it is a candidate: an error where it would be chosen (undecidedConstant)
  };

  // The template parameters of d and of the templates around it, as locals of a context in d.
  static void pushEnclosingTemplateParams(Decl* d, LocalStack& own);
  // The parameters of the templates around the member class cls by the names that its definition outside them has
  // (Scope::headerParams): for its base clause, which is looked up outside the class.
  static void pushHeaderNames(const Scope* cls, LocalStack& own);
  // The locals of a class's base clause, whose names are looked up from around the class (its scope's parent): the parameters
  // of its template and of those around it, what a function around it declares (`using Mine = Shape<T>; struct Kept : Mine`), and
  // its file (LocalStack::writtenIn), which that scope, the namespace's, does not tell.
  LocalStack baseClauseLocals(const Scope* cls);
  static bool holdsTemplateParams(const LocalStack& locals);

  // A function's parameters, which its trailing requires clause names (`int g(auto x) requires
  // Small<decltype(x)>`, [dcl.decl] 4): in scope in a constraint, typed by the deduced arguments.
  static void pushFunctionParams(Decl* d, LocalStack& own);
  // The names that a constraint of d may use beside those of its scopes: the parameters of its template and of those around it,
  // what a function around it declares (a member function's of a class of the function, a lambda's call operator's, as the walk
  // of the lambda had them: LambdaEnv) and, parameters, d's own (pushFunctionParams: a requires clause's).
  LocalStack constraintLocals(Decl* d, bool parameters);
  // Whether a template parameter in sight around f, of what a function's or a lambda's code declares, has no value in s nor in
  // the instance that f is of: that of a generic lambda or the variable of a `for constexpr` in the code as written. A
  // constraint of f that cannot be told there is asked again in each instance's or element's copy.
  bool unboundAround(FunctionDecl* f, const Subst& s);
  // The names in sight where d is declared, its template's own parameters not among them: a lambda's call operator's are those
  // around the lambda (LambdaEnv), another declaration's namesAround's.
  LocalStack namesOutside(Decl* d);

  // The value of a requires clause under the deduced arguments: `!`, `&&`, `||` and parentheses
  // over its parts, each a requires-expression (its requirements probed for the arguments), a
  // concept (its definition for them), a boolean trait (`isIntegral<T>`), or any other constant
  // expression: a boolean variable template (`hasBegin<C>`), a comparison of deduced constants
  // (`N1 * D2 <= N2 * D1`). nullopt when it cannot be told (an argument still dependent, an
  // expression the constant evaluation does not know). f is the function (or the concept) whose
  // template parameters s binds. around: where a nested requirement stands, whose names are the ones in sight there: the
  // parameters of the requires-expression (`requires(T t) { requires sizeof(t) > 1; }`), unevaluated operands as C++ allows, and
  // what the function or the lambda around it declares; null for a constraint of f itself (constraintLocals). failed, when
  // given, is set where a part does not form for the arguments (`isSame<decltype(T::value), int>` of a T without value),
  // which is false, not satisfied ([temp.constr.atomic] 3): so is a `!` over such a part, which is one atomic constraint
  // with it, not the negation of its value.
  std::optional<bool> constraintValue(Expr* e, Decl* f, const Subst& s, int depth = 0, const TypeContext* around = nullptr, bool* failed = nullptr);
  // Whether s gives each template parameter of d and of the templates around it an argument that is known.
  bool argumentsKnown(const Decl* d, const Subst& s);
  // Whether argument a is not known yet; one that does not form is told (TypeTable::refused).
  bool undecidedArgument(const Ty* a);
  // Whether n names a parameter that s gives an argument which does not form: what n is part of does not form either.
  bool namesRefused(Node* n, const Subst& s);
  // Whether n writes what the arguments of the code around it may leave without a meaning: a member of what they decide (`T::Own`,
  // `Traits<T>::size`, `decltype(v)::Own`, `this.size`), an alias template's instance, whose type may be one, or an expression that
  // nothing evaluates (`sizeof(h[1])`) or that a constant's value may leave out (leavesPartsOut), which only a walk of it says to be none.
  bool mayMeanNothing(Node* n, const TypeContext& ctx);
  // Whether n holds such an expression that nothing evaluates.
  static bool holdsOperand(Node* n);
  // Whether what is written, an expression, a type or a template argument, is wrong for the arguments that ctx binds, all of them known, as
  // it names what a type does not have: `sizeof(Take<typename T::Own>)` of a T without an Own. Walked as typeOfSignatureExpression does.
  bool refusedUnder(Node* written, const TypeContext& ctx);
  // Whether an atomic constraint, or the default argument of a concept, written in code's code forms for those arguments: its types and
  // constants (writtenForms), its names, which must be ones that code may use and that the arguments have.
  bool formsUnder(Node* written, Decl* code, const TypeContext& ctx, int depth);

  // The primary of the variable template a lookup found (its declaration without written
  // arguments), or null when the name is no variable template.
  static VariableDecl* primaryVariableTemplate(const Lookup& l);

  // The specialisation of variable template v the arguments part writes pick, read under ctx
  // (variableSpecialization), and its arguments: a trailing pack takes the rest, defaults fill the
  // end. Null while an argument is unknown, or dependent unless dependent is allowed (typing a
  // template's own body), or when two specialisations match equally well. Null too when the primary
  // is picked and its constraints do not hold for known arguments ([temp.names] 8): unsatisfied, when
  // given, then says so. primaryArgs, when given, gets v's own parameters bound (the defaults
  // filled), which name the instance whichever declaration gives its value. enclosing: the arguments of the class instance
  // that a member variable template is of, which its parameters' types, defaults and constraints may name. undecided is set where
  // it is not told whether the constraints hold (unsatisfied says so too).
  VariableDecl* variableTemplateSource(VariableDecl* v, const NamePart& part, const TypeContext& ctx, int depth, bool dependent, Subst& out,
                                       std::string* unsatisfied = nullptr, Subst* primaryArgs = nullptr, const Subst* enclosing = nullptr,
                                       bool* undecided = nullptr);
  // The same for v's parameters bound already (variableTemplateSource's primaryArgs, an Address of the
  // instance's: constDesignated): the specialisation they pick, or v, and its arguments in out.
  // Null while one is unknown or dependent. (enclosing: as variableTemplateSource's)
  VariableDecl* variableInstanceSource(VariableDecl* v, const Subst& bound, const Subst* enclosing, Subst& out);

  // The value of variable template v for the arguments part writes, read under ctx: the
  // initializer of the specialisation they pick, evaluated with them bound. nullopt while an
  // argument is dependent or unknown, or two specialisations match equally well.
  // (enclosing: a member variable template's class instance, `Wrapper<1>::val<2>`, whose arguments its classes' parameters take)
  std::optional<ConstValue> variableTemplateValue(VariableDecl* v, const NamePart& part, const TypeContext& ctx, int depth, const Subst* enclosing = nullptr);
  // The value of an instance, source the declaration that gives it (variableTemplateSource's, variableInstanceSource's)
  // and sourceSubst its arguments, a class instance's around it beside: computed once for them. nullopt for one that is
  // neither constexpr nor const, but for its object's definition (initial): the value it starts with.
  std::optional<ConstValue> variableInstanceValue(VariableDecl* source, Subst sourceSubst, bool initial = false);

  // The type of `two_v<int>`: the declared type of the specialisation the arguments pick, with them
  // bound (`T` is int); null when they pick none (unsatisfied: as variableTemplateSource's). enclosing: the arguments of the
  // class instance that a qualifier names (`Bits<u64>::same<7>`), in place of those ctx gives the same class.
  const Ty* variableTemplateType(VariableDecl* v, const NamePart& part, const TypeContext& ctx, std::string* unsatisfied = nullptr,
                                 const Subst* enclosing = nullptr);

  // The concept d declares (`template<class T> concept C = ...;`, a variable template with no
  // type), or null.
  static VariableDecl* conceptOf(Decl* d);

  // Whether the concept holds for the arguments that its name writes (`has_str<T>` under ctx, in the code of `code`): its
  // definition evaluated for them; nullopt when that cannot be told (an argument still
  // dependent, a pack).
  std::optional<bool> conceptValue(VariableDecl* concept_, const QualifiedName& name, uint32_t token, Decl* code, const TypeContext& ctx, int depth);
  // The arguments that a concept's name writes, for its parameters after those that given has already, an expansion's elements one by one;
  // one that does not form for known arguments is types.refused(). False where one is not known yet.
  bool conceptGiven(VariableDecl* concept_, const QualifiedName& name, uint32_t token, Decl* code, const TypeContext& ctx, int depth,
                    std::vector<const Ty*>& given);
  // The value of a concept as of a variable template's instance, its parameters bound in s (variableInstanceValue): whether
  // it holds for them, false too where an atomic constraint does not form ([temp.constr.atomic] 3). Until 2026-12-22 its
  // expression was evaluated as an initializer's, so that `lib::HasValue<i16>` of `concept HasValue = T::value;` was no
  // constant, where `HasValue<i16>` in lib is false.
  std::optional<ConstValue> conceptInstanceValue(VariableDecl* concept_, const Subst& s);

  // The concept's definition evaluated for the arguments given (a trailing pack parameter takes
  // the rest); nullopt when that cannot be told. conceptArguments: its parameters bound to them.
  std::optional<bool> conceptHolds(VariableDecl* concept_, const std::vector<const Ty*>& given, int depth);
  std::optional<Subst> conceptArguments(VariableDecl* concept_, const std::vector<const Ty*>& given, int depth);

  // The concept a constrained template parameter of owner names (`template<SmallInt T>`,
  // `template<SameAs<U> T>`, a constant one's placeholder `template<SmallInt auto V>`), or null (an
  // unconstrained one, or the type of a constant parameter: `template<Mode::Type M>`).
  VariableDecl* typeConstraintOf(const TemplateParamDecl* p, Decl* owner);
  // The concept's name as written there (the placeholder's for a constant parameter), or null.
  static NamedType* constraintWritten(const TemplateParamDecl* p);
  // What that name names, or null.
  Decl* constraintNamed(const TemplateParamDecl* p, Decl* owner);
  // Whether it is told what p is, a type or a constant: not where what stands before its name is not declared, an error of its own
  // (`template<Nowhere N>`, a type parameter for want of better).
  bool kindTold(const TemplateParamDecl* p);

  // Whether p's type-constraint holds for its argument under s ([temp.param] 4: `C<T, X...>` for
  // `template<C<X...> T>`; for a constrained pack, each element's): true for an unconstrained p,
  // nullopt when it cannot be told (an argument not known yet).
  std::optional<bool> typeConstraintHolds(TemplateParamDecl* p, Decl* owner, const Subst& s, int depth);

  // Whether d, a class template or an alias template, has constraints: a constrained parameter or a requires clause.
  bool constrainedTemplate(Decl* d);
  // A constraint of such a template that the arguments written for it do not satisfy, or one that cannot be evaluated for them
  // though each is known (evaluated): on its parameter param, whose argument is given, or of its requires clause (param null).
  // named: the template and its arguments, for the message (unmetText).
  struct UnmetConstraint
  {
    std::string named;
    std::string name;
    const TemplateParamDecl* param = nullptr;
    const Ty* given = nullptr;
    VariableDecl* concept_ = nullptr;
    bool evaluated = true;
  };
  // The arguments that name t gives the parameters of def, the class or alias template it names, under ctx (params: def's, after those
  // of the templates around it), those left to the defaults too. False where one of them is not known.
  bool argumentsNamed(NamedType* t, Decl* def, Span<Decl*> params, const TypeContext& ctx, int depth, Subst& arguments);
  // The template with them, for a message.
  std::string nameWithArguments(Decl* def, Span<Decl*> params, const Subst& arguments);
  // The first one of the template that t names under ctx, l being what t names: the name does not form then ([temp.names] 8).
  std::optional<UnmetConstraint> unmetConstraint(NamedType* t, const Lookup& l, const TypeContext& ctx, int depth);
  std::string unmetText(const UnmetConstraint& unmet);

  // Whether f has associated constraints: a requires clause or a constrained template parameter.
  bool constrained(const FunctionDecl* f);

  // Whether every requirement of `requires (params) { ... }` in owner (a concept, a variable
  // template, a constrained function) is well-typed under s, probed on a scratch walker; nullopt
  // while one still depends on a parameter. around: constraintValue's.
  std::optional<bool> requirementsHold(RequiresExpr* r, Decl* owner, const Subst& s, const TypeContext* around = nullptr);
  // Whether what a requirement writes, a type or an expression, forms where ctx is ([temp.deduct] 8): `typename Small<N>` of a
  // `template<u8 N> struct Small` does not for an N of 300. One answer for a constraint's and for a body's requires-expression.
  Formed requirementForms(Node* written, const TypeContext& ctx);
  // The value of a requires-expression that is evaluated in ctx: the one its walk recorded, else (RequiresExpr::value) that of
  // a copy typed there; nullopt while it depends on a parameter or on what ctx does not know.
  std::optional<bool> requirementsMet(RequiresExpr* r, const TypeContext& ctx);
  // A compound requirement's type-constraint (`{ e } -> C<X>`) for the expression's type: C<type, X>
  // ([expr.prim.req.compound] 1.3.2), the written arguments read around it, in owner's code, under s. nullopt
  // when it cannot be told yet (an argument not known); false for a constraint naming no concept.
  std::optional<bool> resultConstraintHolds(Type* constraint, const Ty* type, Decl* owner, const Subst& s, const TypeContext& around);
  // r's nested requirements and compound requirements' result constraints (requirementsHold and the
  // walk's typing of a requires-expression check the rest): resultTypes the type of each requirement
  // (decltype((e)); null where not known), around what is in sight in r. Until 2026-12-29 they were asked with the names of owner's
  // own declaration: `using Cell = i8; return requires { requires sizeof(Cell) == 1; };` asked of the program's Cell, silently.
  std::optional<bool> requirementsExtraHold(RequiresExpr* r, const std::vector<const Ty*>& resultTypes, Decl* owner, const Subst& s, const TypeContext& around);

  // An expression in a function's signature (`decltype(callable())` in its trailing return type)
  // typed under ctx's substitution, with the function's parameters in scope: a copy of it is
  // walked, so that the template's own nodes keep their generic types. Null when it cannot be.
  // Under ctx's elementPacks, typed for that element of them, as the code generator retypes a pack
  // expansion's pattern (constExpand's). objectType: the object `this` is there, if any.
  // substituting: typed under a substitution deduction made, where what does not form is a substitution failure (Walker::formedOnly).
  // through: set to the classes the typed copy's names name members through and to what it uses unnamed, for their access
  // (Walker::asksAccess, namesOnlyAccessible). operandOf: what e is the operand of, whose parts must all have types
  // (Walker::checkUnevaluated); the type of a decltype's operand that is a name alone is Walker::declaredTypeOfName's.
  const Ty* typeOfSignatureExpression(Expr* e, const TypeContext& ctx, Expr** typed = nullptr, const Ty* objectType = nullptr, bool substituting = false,
                                      NamingClasses* through = nullptr, OperandOf operandOf = OperandOf::None);
  // The walk of the two above: written, an expression or a type, copied and walked under ctx; copy is the copy (null where nested too
  // deep), refused whether it does not form. words: set to what is wrong in it, where the first error says it. initializes: the
  // class of the object that written, a list, makes, whose parts say what narrows in it.
  const Ty* walkInSignature(Node* written, const TypeContext& ctx, Node*& copy, const Ty* objectType, bool substituting, NamingClasses* through,
                            OperandOf operandOf, bool& refused, std::string* words = nullptr, const Ty* initializes = nullptr);
  // How many typeOfSignatureExpression calls this thread is inside of (more than 8: no type), and the level (cachedLevels)
  // the outermost of them was entered at: that bound reached, a cached computation inside the outermost keeps nothing it
  // computed (cycleCutAt). A variable template's value and which specialization a class's arguments pick count their own from
  // 0, as they do the other nestings (CachedEvaluation): kept, they are the same for every asker.
  struct SignatureNesting
  {
    int depth = 0;
    int baseLevel = 0;
  };
  static SignatureNesting& signatureNesting();
  // Around a kept answer's computation: its own count.
  struct SignaturesOfItsOwn
  {
    SignaturesOfItsOwn() : outer(signatureNesting()) { signatureNesting() = {}; }
    ~SignaturesOfItsOwn() { signatureNesting() = outer; }
    SignaturesOfItsOwn(const SignaturesOfItsOwn&) = delete;
    SignaturesOfItsOwn& operator=(const SignaturesOfItsOwn&) = delete;

    SignatureNesting outer;
  };

  // The first name in a requires clause that names nothing (`requires (noSuchTrait<T>)`), or "".
  std::string undeclaredNameIn(Expr* e, Decl* f, const LocalStack& own, int depth = 0);

  // Whether f's requires clause holds for the deduced arguments (no clause holds). One that
  // names something not declared (`requires (noSuchTrait<T>)`) is a compile error, and does not
  // hold. One that cannot be told otherwise holds for now: while an argument is still dependent,
  // and (until static constexpr members of class template instances evaluate, which the
  // library's Duration constraints need) for known arguments too.
  bool requiresHolds(FunctionDecl* f, const Subst& deduced);
  // f as a message about its constraints names it: "a lambda" for a closure's call operator.
  std::string constrainedName(const FunctionDecl* f) const;
  // f as a message names it with the instance that it is a member of: `Local<int64>::of`.
  std::string instanceName(FunctionDecl* f, const Subst& classArgs);

  // Whether f's associated constraints hold for the deduced arguments: its template parameters'
  // type-constraints (typeConstraintHolds), then its requires clause (requiresHolds). Until
  // 2026-11-05 a type-constraint was parsed and never checked: `template<SmallInt T> int g(T)`
  // took g(2.5).
  bool constraintsHold(FunctionDecl* f, const Subst& deduced);
  bool constraintsHoldFor(FunctionDecl* f, const Subst& deduced); // (deduced with the arguments around a lambda, constraintsHold)
  bool constraintsHoldNow(FunctionDecl* f, const Subst& deduced);

  // What every call and every copy asks anew of the same function, class and types, each a yes or a no: whether a function's
  // constraints hold for its arguments (constraintsHoldFor), whether its `implicit(condition)` leaves it explicit under them
  // (isExplicit), whether a constructor of a class converts a type (convertsByConstructor), and whether two of them do alike
  // (ambiguousCopy); whether what a function's signature writes forms for them (signatureForms); and of a name with a specialized
  // template's arguments, whether one specialization at most takes them (Walker::checkSpecializationTie). The answer is the same
  // wherever it is asked ([temp.constr.atomic] 3: a program in which a constraint holds at one place and not at another is
  // ill-formed), so it is kept as a declared type is (DeclaredAnswer), by the question and what it is asked of: the calls of
  // std::Function's constructors alone asked for each of its requirements several times a call.
  enum class Question : uint8_t { ConstraintsHold, Explicit, ConvertsByConstructor, AmbiguousCopy, SignatureForms, OneSpecialization };
  struct Asked
  {
    Question question;
    const void* of;              // the function, the type converted, or the template
    const Subst* subst;          // its arguments; null: none
    const Ty* to = nullptr;      // the class that it is converted to, or the template's instance
    int number = 0;              // how deep the conversion is asked, or whether a null pointer constant is copied
  };
  struct AskedAnswer
  {
    bool same(const Asked& a) const
    {
      return of == a.of && question == a.question && to == a.to && number == a.number && sameArguments(&subst, a.subst);
    }

    Question question;
    const void* of;
    Subst subst;
    const Ty* to;
    int number;
    size_t hash;
    bool holds;
    std::vector<CollectedUse> uses;
    Nesting needed;
  };
  KeptShard<AskedAnswer> askedShards[64];
  static size_t askedHash(const Asked& asked);
  // Computations of such answers that this thread is inside of: past maxAsked the bound of signature nesting (signatureNesting) ends a
  // recursion that asks each time for the next instance (`requires (sizeof(next(&t)) > 0)`), and none of what it cut is kept.
  static int& askedNesting();
  static constexpr int maxAsked = 16;
  // compute's answer, or the one kept. (Not kept: with the code generator's hooks or in a static assertion, which measure a class
  // otherwise; while an enumeration's values are computed, whose range is not known yet; before the declarations are collected; in the
  // walk of an instance's initializer, whose errors are its own, initializerChecked; and what was cut short.)
  template<typename Compute>
  bool askedOnce(const Asked& asked, const Compute& compute)
  {
    if (exactLayoutOnly || constHooks() || enumeratorValues || !answersKept.load(std::memory_order_relaxed))
      return compute();
    const size_t hash = askedHash(asked);
    KeptShard<AskedAnswer>& shard = askedShards[(hash >> 52) % std::size(askedShards)];
    const auto same = [&](const AskedAnswer& a) { return a.same(asked); };
    if (const AskedAnswer* hit = shard.find(hash, same); hit && cachedNestingFits(hit->needed))
    {
      replayUses(hit->uses);
      return hit->holds;
    }
    if (!usesCollector && initializerChecked())
      return compute();
    if (askedNesting() >= maxAsked)
    {
      cycleCutAt = std::min(cycleCutAt, 0);
      return compute();
    }
    const Restore nesting(askedNesting(), askedNesting()++);
    SignaturesOfItsOwn signatures;
    CollectUses collected;
    CachedEvaluation level;
    const uint64_t cuts = lookupCuts;
    const uint64_t cycles = valueCycles;
    const bool holds = compute();
    if (level.ok && !level.tripped() && !level.cutFromOutside() && lookupCuts == cuts && valueCycles == cycles)
      shard.keep(std::make_unique<AskedAnswer>(AskedAnswer{asked.question, asked.of, asked.subst ? *asked.subst : Subst{}, asked.to,
                                                           asked.number, hash, holds, collected.uses, level.needed()}), same);
    return holds;
  }
  // The call operator of a closure type whose lambda has constraints (`[](Small auto x)`, a requires clause) or is a template whose
  // signature writes a template's arguments (`[]<i32 N>(Row<N>) -> Small<N> {...}`), which may not form; null for any other.
  ClosureCall* constrainedClosure(const Ty* closure);
  // Whether the types that such a lambda's signature writes form for s, its arguments with those around it, as a function template's
  // do (signatureForms).
  Formed closureForms(ClosureCall& call, const Subst& s, FormingNote* note = nullptr);
  bool closureTakes(ClosureCall& call, const Subst& s); // (its constraints hold too)
  // The type of a generic lambda's call operator for the arguments s of its own parameters, as the lambda writes it: `auto` for a result
  // that its body decides.
  const Ty* closureSignature(ClosureCall& call, const Subst& s);
  // Why such a lambda does not take the arguments that its own parameters are given in own (closureTakes): for an error's text.
  std::string closureRejection(ClosureCall& call, const Subst& own);

  // An array bound computed in f's signature as written (its result or a parameter's type: `char (*)[B]`, `-> int32
  // (&)[!!(TModels_V<C, Args...>) * 2 - 1]`, Unreal's Refines) that is zero or negative under the deduced arguments, as
  // the constant it is: forming that array is a substitution failure ([temp.deduct.general] 11.2), so f is no candidate.
  // A bound that is a literal (kpp's zero-length arrays) or that does not evaluate yet is none. resultAlone: as signatureForms'.
  std::optional<int64_t> nonPositiveArrayBound(FunctionDecl* f, const Subst& deduced, bool resultAlone = false);

  // Whether each argument has the form of its parameter (patternFits) where that names one of own, the parameters
  // deduction binds: what fails a deduction (deducesCall) before the deduced arguments are put into the function's type. given: the
  // arguments that are no deduction (the class's, explicit ones), which an argument converts to.
  bool argumentFormsFit(Span<Decl*> own, Span<Decl*> params, Span<const Ty*> patterns, const std::vector<const Ty*>& argTypes, const Subst& given,
                        DeductionFailure* failure);

  // A constraint in normal form ([temp.constr.normal]): atomic constraints under && and ||. An
  // atom is an expression with its parameter mapping, the arguments its owner's template
  // parameters stand for there; a concept-id is replaced by its concept's definition under the
  // arguments it names, so that the atoms a concept defines are one and the same wherever it is
  // named, and two atoms are identical only when they are the same expression with the same
  // mapping ([temp.constr.atomic] 2): `requires integral<T>` written in two templates are two atoms.
  struct ConstraintAtom
  {
    const Node* e = nullptr;
    std::vector<const Ty*> mapping;
  };
  struct ConstraintTerm
  {
    uint8_t kind = 0; // 0 an atom, 1 a conjunction, 2 a disjunction
    int left = -1, right = -1, atom = -1;
  };
  struct NormalConstraint
  {
    std::vector<ConstraintAtom> atoms;
    std::vector<ConstraintTerm> terms;
  };

  // e normalized into n under s (its owner's template parameters bound to what they stand for):
  // the index of its term, or -1 when it cannot be (too deep, a concept-id whose arguments do not
  // form).
  int normalizeConstraint(NormalConstraint& n, const Node* e, Decl* owner, const Subst& s, int depth);

  // f's associated constraints normalized under s ([temp.constr.decl] 3: its template parameters'
  // type-constraints, then its requires clause, conjoined): the root term, -1 for none (true), -2
  // when they cannot be normalized.
  int associatedConstraints(NormalConstraint& n, Decl* f, const Subst& s);

  // Whether a's associated constraints subsume b's ([temp.constr.order]), their template parameters
  // taken position by position (a partial specialisation's constrained parameters, as two
  // functions' are in moreConstrained): true when neither has any; false when they cannot be
  // normalized or their parameter counts differ.
  bool constraintsSubsume(Decl* a, Decl* b);

  // The clauses of term t (-1: none, true): its disjunctive normal form (disjunction), or its
  // conjunctive one: each clause a list of atom indices; false when they grow past a bound.
  static bool constraintClauses(const NormalConstraint& n, int t, bool disjunction, std::vector<std::vector<int>>& out);

  // Whether constraint p (root pt in pn) subsumes q (root qt in qn) ([temp.constr.order] 1): each
  // disjunctive clause of p's has an atom identical to one of each conjunctive clause of q's. No
  // constraint (-1) is subsumed by every one and subsumes only another none.
  bool subsumes(const NormalConstraint& pn, int pt, const NormalConstraint& qn, int qt);

  // Whether a is more constrained than b ([temp.func.order] 6.2.2, [over.match.best] 2.6; ofA, ofB: the arguments of the class
  // of each, as below): their template parameters taken position by position, a's associated constraints subsume b's and not
  // the other way. false when either's cannot be normalized, or their template parameter counts differ.
  bool moreConstrained(FunctionDecl* a, FunctionDecl* b, const Subst* ofA, const Subst* ofB);
  int orderByConstraints(FunctionDecl* a, FunctionDecl* b, const Subst* ofA, const Subst* ofB); // (-1: a is, 1: b, 0: neither)
  // b's template parameters as a's, which are as many: each the one at its place.
  Subst sameByPlaces(const FunctionDecl* a, const FunctionDecl* b);

  // Whether two templates' parameters are equivalent, each with the one at its place ([temp.over.link] 6): of one kind, a pack
  // or not, constants of one type, templates that have equivalent parameters. ofA, ofB: the arguments of the class of each.
  // Constraints order two templates only where they are.
  bool equivalentHeads(Span<Decl*> a, Span<Decl*> b, const Subst* ofA, const Subst* ofB);

  // Whether a and b take the same parameter types, b's template parameters, equivalent to a's, taken as a's position by
  // position (the condition under which constraints order two functions).
  bool equivalentParameters(FunctionDecl* a, FunctionDecl* b, const Subst* ofA, const Subst* ofB);

  // Of functions that have a target's type of `parameters` parameters, each with the arguments of its class's instance and its own
  // in subst, the one that the target chooses ([over.over] 4): none whose constraints do not hold, a template's instance only
  // where no plain function is left, and of two the more specialized template's or the more constrained. The declarations of one
  // function are one: `resolved`, where it is one of them. matching.size() where none is left, or (`several`) more than one.
  struct FunctionOfTarget
  {
    FunctionDecl* function;
    Subst subst;
  };
  size_t chooseForTarget(const std::vector<FunctionOfTarget>& matching, size_t parameters, const Decl* resolved, bool& several);

  // The parameter type of f that a call's argument i binds, for partial ordering: a trailing
  // pack's pattern for each argument it takes (fromPack set); null when there is none, or f has
  // a pack before its last parameter (not ordered here).
  const Ty* orderingParam(FunctionDecl* f, const Ty* ft, size_t i, bool& fromPack);

  // Whether an argument of a, or of a type in it, that is the expansion of a pack (`Row<Ts...>`, `Row<Opt<Ts>...>`) stands where p
  // has an argument that is none: partial ordering deduces nothing there ([temp.deduct.type] 9), so that `Row<T, Ts...>` is
  // more specialized than `Row<Ts...>`. The same of two lists of arguments.
  bool expansionForOne(const Ty* p, const Ty* a, int depth = 0);
  bool expansionForOne(Span<const Ty*> ps, Span<const Ty*> as, int depth = 0);

  // One step of partial ordering: whether parameter type p of one template deduces from the
  // other's type a at the same argument, within s, the deduction for the whole call so far.
  // References and top-level qualifiers are removed and a's template parameters stand in as
  // unique types (typeForOrdering). A pack's pattern deduces each argument afresh (its packs bind per
  // element); a type from a pack deduces only a pack's pattern. What p has in a non-deduced context,
  // a value that its parameters compute or a member named through them, does not take part
  // (sameWhereDeduced), but each parameter that it names must be deduced elsewhere (namesOnlyDeduced).
  bool orderingDeduces(const Ty* p, bool pFromPack, const Ty* a, bool aFromPack, Subst& s);
  // Whether made, what p is with its parameters deduced from a, is a in every part of p that deduces ([temp.deduct.type] 5).
  bool sameWhereDeduced(const Ty* p, const Ty* made, const Ty* a, int depth = 0);
  // Whether s has every template parameter of f that n, a type in f's declaration, names ([temp.deduct.partial] 12), but for a
  // pack, which may be empty.
  bool namesOnlyDeduced(const FunctionDecl* f, Node* n, const Subst& s);
  // t, which n writes in template f's declaration, with f's class's arguments as `of` has them, as partial ordering deduces from
  // it: each value that f's parameters compute a type of its own (withComputedNamed).
  const Ty* typeForOrdering(FunctionDecl* f, const Ty* t, Node* n, const Subst* of);

  // Whether type x is more cv-qualified than y.
  static bool moreQualified(const Ty* x, const Ty* y);
  // Whether an object of type from is const or volatile and one of type to is not (an array's elements): what refers to the second
  // binds none of the first.
  static bool dropsQualifiers(const Ty* from, const Ty* to);

  // Of two types of which each deduces the other, both references: an lvalue reference is the more specialized, then the more
  // cv-qualified one ([temp.deduct.partial] 9). ofA, ofB: whether a, b is at least as specialized as the other.
  static void orderReferences(const Ty* a, const Ty* b, bool& ofA, bool& ofB);

  // C++'s partial ordering of function templates ([temp.deduct.partial], [temp.func.order]):
  // whether a is more specialised than b for a call with `count` arguments. a is at least as
  // specialised as b when b's parameter types deduce from a's (orderingDeduces), and more when
  // not the other way round. Two references that deduce both ways prefer the lvalue reference
  // (`reverse(T&)` over `reverse(T&&)`), then the more qualified one (`begin(const C&)` over
  // `begin(C&)`); equal otherwise, a template with no trailing pack beats one whose pack takes
  // no argument (`emplace(it, key)` over `emplace(it, key, values...)`).
  bool moreSpecialized(FunctionDecl* a, FunctionDecl* b, size_t count, const Subst* ofA, const Subst* ofB);
  // A parameter as partial ordering compares it.
  struct OrderingParam
  {
    const Ty* type = nullptr;
    bool fromPack = false;   // of a trailing pack
    Node* written = nullptr; // its type as the declaration has it, null for the object of a member
  };
  // The parameter of f, whose type is ft, that a call's argument i binds (orderingParam), its type null where there is none.
  OrderingParam orderingParameter(FunctionDecl* f, const Ty* ft, size_t i);
  // The step of moreSpecialized over all the parameters of two templates: whether a is at least as specialised as b, and b as a.
  // ofA, ofB: their classes' arguments.
  std::pair<bool, bool> atLeastAsSpecialized(FunctionDecl* a, const Subst* ofA, const std::vector<OrderingParam>& paramsOfA, FunctionDecl* b,
                                             const Subst* ofB, const std::vector<OrderingParam>& paramsOfB);

  // Whether t names one of params, a template's parameters, that deduction binds (not one the first
  // `given` pairs of s, the class's and the explicit arguments, already bound; not under `T::x`).
  bool namesDeducedParam(const Ty* t, Span<Decl*> params, const Subst& s, size_t given, int depth = 0);

  // A parameter whose type is an instantiation pattern of a class template that deduction reads
  // (`const GameOptional<B>&`, `Vector<T>*`) accepts as argument the instantiation deduced, no other of the
  // template, or a class derived from it, nothing converted to it ([temp.deduct.call] 4). written: the declared
  // parameter type, substituted: with the deduced arguments, arg: the argument's type.
  bool deducedClassFits(const Ty* written, const Ty* substituted, const Ty* arg, FunctionDecl* f, const Subst& s, size_t given);

  // Picks the best candidate by C++'s rule (better in one argument, not worse in any); on a tie
  // the non-template, then the first one. Null when no candidate is viable. bindExplicit, when
  // given, binds the call's explicit template arguments for a candidate (false: the list does not
  // fit it); a template candidate then has to have every parameter bound or deduced
  // (`T load(Args&&...)` is no candidate for `load(x)`, whose T nothing gives).
  // nullConstants: per argument, whether it is the literal 0, which converts to any pointer (C++'s
  // null pointer constant; design.md, "The core language").
  // bitFieldPromotions: per argument, the type a bit-field argument promotes to by its width
  // ([conv.prom] 5: an `unsigned u3 : 3` to int), or null: its conversion to that type, by value or
  // to a const reference, is a promotion, as C++ ranks it (f(int) over f(i64) for s.u3).
  // ambiguousCallsAreErrors: a call that two functions take equally well is a checker error, as in
  // C++ (expressions/ambiguous_call_is_error). Two declarations of one C function with two types are
  // an error of their own (checkCFunctionTypes).
  static constexpr bool ambiguousCallsAreErrors = true;

  // The scope a function belongs to: its class's, or the namespace its name names.
  Scope* homeScope(FunctionDecl* f);

  static bool isCFunction(const FunctionDecl* f) { return (f->flags & DF_ExternC) || (f->file && f->file->isImported); }

  // Every C function (cFunctions) declared with the type of its first declaration: its result,
  // its parameters (their own const aside) and whether it is variadic. A declaration whose type is
  // not known yet is not compared.
  void checkCFunctionTypes();
  // The type that checkCFunctionTypes compares of f, a C function's declaration, null while it is not known; and whether those of two
  // declarations are one (true where one is not known).
  const Ty* cFunctionType(FunctionDecl* f);
  bool oneCType(FunctionDecl* a, FunctionDecl* b);

  // Whether two candidates are one function declared twice: a declaration and its definition, a
  // member declared in its class and defined outside it, a function declared in two places of its
  // namespace (of one name, scope, type and qualifiers), or a C function of one name and type, which
  // a header and the library both declare. anyScope: wherever each is declared (a file's private function
  // and the global one it declares again, hideGlobalsRedeclared).
  bool sameFunction(FunctionDecl* a, FunctionDecl* b, bool anyScope = false);

  // Whether the definition def is declaration's, whose type is def's (typeAs, matchedType) in class cls, or in a namespace
  // (null): not where another declaration has that type too and it is that one def writes. kpp's types leave out a constant
  // that depends on a template parameter (`typename OnlyIf<N == 1, i32>::Type`), and a constraint is no part of them, so
  // declarations that differ in those are told apart by what they write, a template's parameters by their position (C++'s
  // equivalent declarations, [temp.over.link] 5 to 7). Until 2026-12-22 the first of the type was taken, silently: `i32 pick()
  // requires Small<T>;` and `i32 pick() requires (!Small<T>);`, defined outside their class, both ran the first definition.
  bool definesDeclaration(FunctionDecl* def, FunctionDecl* declaration, Decl* cls);
  // What f writes where its type (type, of a member of class cls or a free function) does not say it: its own template
  // parameters' constraints and types, its requires clause, and the result and parameters that depend on a constant kpp does
  // not know. qualified: with the namespaces and classes its names are qualified by.
  std::string writtenDifference(const FunctionDecl* f, Decl* cls, const Ty* type, bool qualified);
  // The constraint of a template's header alone: those of its parameters from first on (params has the ones around them before
  // them) and its requires clause.
  std::string writtenConstraint(Span<Decl*> params, size_t first, const Expr* clause, bool qualified);
  // t, the type that n writes in template d's declaration with d's parameters as s has them, with a type of its own in the place of
  // each value that they compute, `Num<i32(sizeof(T))>`'s, and of each type that an expression of them has, `Same<decltype(T::at(1))>`'s,
  // which t does not know: partial ordering's unique one ([temp.func.order] 3), a member of parameter `of`. Two that are written in
  // the same words, of the same types, are one ([temp.over.link] 5).
  const Ty* withComputedNamed(const Ty* t, Node* n, Decl* d, const Subst& s, Decl* of);
  // What the name q in d's code names, for two texts that are compared by it (withComputedNamed, writtenAlike): null where a template's
  // parameter decides it, `T::count`, whose parts say it.
  const Decl* namedInText(const QualifiedName& q, Decl* d, const LocalStack& names);
  // What n, a type, a name or a literal written in such a text, stands for in ctx where that is told, whatever its words are: a type
  // (`X` in a class made for Host and `Host`) or the constant of a literal (`3`, as the `N` of a class made for 3 is); null for any
  // other.
  const Ty* toldInText(Node* n, const TypeContext& ctx);
  // Whether two functions whose parameters have the same types say the same besides, as they are written, each with its class's
  // arguments: their constraints, and the parameters whose types an expression or a value of their template parameters decides, which
  // the types do not tell (asPattern). A class's own function hides the one that a using-declaration brings in only where they do
  // ([namespace.udecl] 14), and a friend declaration of a function template declares only the one that does, its result (results)
  // compared as its parameters are.
  bool writtenAlike(FunctionDecl* a, const Subst* ofA, FunctionDecl* b, const Subst* ofB, bool results = false);

  // The definition that d says again, an earlier one of its name and scope ([basic.def.odr] 1), null where it says none: the
  // same specialization of a class, a variable or a function template, or the same function, d being a member defined outside its
  // class. (Two classes, variables or functions of one scope's own are topLevelClashes' and Walker::checkDefinedOnce's, two
  // definitions of a static data member finishIndex's.) Found for all the specializations of a name, or all the members of a
  // class, the first time one of them asks, and kept: a name may have thousands of specializations.
  const Decl* definedBefore(Decl* d);
  using Repeats = std::unordered_map<const Decl*, const Decl*>; // (each later one with the first)
  void repeatedSpecializations(const std::vector<Entry>& entries, Repeats& out);
  void repeatedMembers(Scope* cls, Repeats& out);
  // definitions: functions of one name, those defined in class cls's scope (null: in a namespace's) and outside it; templates:
  // the function templates of the name, which the explicit specializations among them are of.
  void repeatedFunctions(std::vector<FunctionDecl*>& definitions, const std::vector<FunctionDecl*>& templates, Decl* cls, Repeats& out);
  bool definesAgain(FunctionDecl* a, FunctionDecl* b, Decl* cls); // (two members of cls, both defined outside it or one of them)
  std::mutex repeatsMutex;
  std::map<std::array<const void*, 3>, std::unique_ptr<Repeats>> repeatsOf; // (forgetMergedOverloads)

  // A closure type's call operator as a member function ([expr.prim.lambda.closure] 4), so that a
  // member lookup finds it and overload resolution ranks it beside any other candidate (`using
  // Ts::operator()...;` in a class derived from closures, the overload-set idiom): a declaration
  // only, in no class's members, its parameters and template parameters the lambda's, const unless
  // the lambda is mutable, its type the closure type's signature (declaredTypeOf; a generic
  // lambda's result unknown, deduced per call). One per closure type; null for any other type.
  ClosureCall* closureCall(const Ty* lambdaTy);
  // The closure call operator f is (closureCall), or null: a call of it calls the lambda
  // (genericLambdaCall, codegen's callClosure), never a function of that name.
  ClosureCall* closureCallOf(const FunctionDecl* f);
  // The parameters of a closure's call operator, one for each of its type's: the lambda's own, but for `Ts... xs` of the pack of a template
  // around it, which is as many as that pack has elements, none of them a pack ([temp.inst]: the instance declares that many).
  Span<Decl*> closureParameters(const Ty* lambdaTy, LambdaExpr* l);
  // What the arguments of a call of f are given to: f's parameters, or those of the closure whose call operator it is.
  Span<Decl*> calledParams(const FunctionDecl* f);
  // How many of the types of a closure's call operator, slots in all, each parameter of l is, its lambda or the copy of it whose code has the
  // arguments s: one, or the elements of its pack (`[](Ts... xs, auto... rest)`). Empty where that is not known.
  std::vector<size_t> parameterCounts(const LambdaExpr* l, size_t slots, const Subst* s);
  static bool maybeClosureCall(const Decl* d)
  {
    return d && d->kind == NodeKind::FunctionDecl && d->parent && d->parent->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(d->parent)->isClosure &&
           !static_cast<const FunctionDecl*>(d)->body;
  }

  // Arguments matched by type (design.md 32). Where no candidate takes a call's arguments by position, a plain function
  // (no template of its own, no pack, C ellipsis or Text) may take them by type: its parameters without a default the
  // first arguments in order, and each argument after them the one defaulted parameter of its exact type (cv and
  // references aside), else the one it converts to. argumentOf: for each parameter, the argument it takes, -1 for its
  // default; nullopt where f takes none so, with why the reason a reader needs ("its parameter mode is given twice
  // ..."), empty where none is worth saying (a count, an argument not known). ft: f's type, under its class's arguments.
  std::optional<std::vector<int32_t>> argumentsByType(FunctionDecl* f, const Ty* ft, const std::vector<const Ty*>& argTypes, std::string* why);
  // A struct's member-wise construction (design.md 30) by type: its members as a function's parameters, those before the
  // first with a default member initializer required, in order; the others take an argument of their type or keep
  // their initializer (value-initialized without one). Not with a base, a bit-field or an unnamed member.
  std::optional<std::vector<int32_t>> memberwiseByType(const Ty* t, ClassDecl* def, const std::vector<const Ty*>& argTypes, std::string* why);
  // Whether a struct's member-wise construction by position (design.md 30), ranked as the constructor of its members'
  // own types it stands for, takes argTypes better than chosen and each constructor tied with it (a declared one wins a
  // tie: one of the members' signature replaces it, a deleted one turns it off), where C++ would refuse the
  // construction: chosen deleted, or the choice ambiguous. s: the class's arguments.
  bool memberwiseOutranks(const Ty* t, ClassDecl* def, const std::vector<const Ty*>& argTypes, FunctionDecl* chosen, const std::vector<FunctionDecl*>& tied,
                          const Subst& s);
  // argumentsByType's and memberwiseByType's match: params[0, required) take the first arguments in order, each other
  // argument the one of the rest it fits (exactly, else by a conversion). part: "parameter" or "member", for why.
  std::optional<std::vector<int32_t>> matchByType(const std::vector<const Ty*>& params, size_t required, const std::function<std::string(size_t)>& named,
                                                  const std::vector<const Ty*>& argTypes, std::string* why, const char* part);
  // A call that a walk chooses a function for: its node, the tokens of the file that it is written in, and the arguments that it is
  // walked under. No node: another question.
  struct WrittenCall
  {
    const Node* node;
    const std::vector<Token>* tokens;
    const Subst* under;
  };
  static thread_local WrittenCall writtenCall;
  // Whether chooseAmong may take a candidate by type (the walk sets it around a call it rewrites, and isConstructible
  // around its question; never codegen or the interpreter, which see the rewritten call), and which call it chooses for.
  // chooseAmong clears both for what it asks inside (a conversion's constructors), so only the call itself is matched so.
  static thread_local bool argumentsByTypeAllowed;
  struct AllowArgumentsByType
  {
    bool saved;
    WrittenCall savedCall;
    explicit AllowArgumentsByType(bool allow, const WrittenCall& call = {})
      : saved(std::exchange(argumentsByTypeAllowed, allow)), savedCall(std::exchange(writtenCall, call))
    {
    }
    ~AllowArgumentsByType()
    {
      argumentsByTypeAllowed = saved;
      writtenCall = savedCall;
    }
  };
  // Whether call stands in the declaration of function f, for a template's of the very arguments that it is declared for there (given: its
  // class's and those that the call deduces; null: none). f is no candidate of it then, as C++ has not declared f yet at that place:
  // `template<typename T> requires (rank(T()) > 2) i32 rank(T)` asks the other functions of the name. Of other arguments the template is
  // one, as a function needs no declaration before its use: `-> decltype(x + sum(rest...))`.
  static bool inOwnDeclaration(const WrittenCall& call, const FunctionDecl* f, const Subst* given);
  // Whether C++ finds f, in whose declaration call stands, for the arguments of these types: by argument-dependent lookup, or in the noexcept
  // condition of a member function, where its class is complete. Elsewhere the other functions of the name come first, and f is asked only
  // where none of them takes the arguments: `template<typename T> requires (rank((T*)nullptr) == 2) i32 rank(T)` beside `i32 rank(T*)`.
  bool foundInOwnDeclaration(const WrittenCall& call, FunctionDecl* f, const std::vector<const Ty*>& argTypes);
  // Whether f's declaration asks for f of ever other arguments (`requires (rank(Box<T>()) > 0) i32 rank(T)`): an error, said here once, as
  // a C++ compiler's bound of nested instantiations is. Inside such a question f is no candidate then.
  bool asksItselfWithoutEnd(const FunctionDecl* f);
  static constexpr size_t maxAsksItself = 12; // (nothing past the bounds of nested signatures is kept: each level more takes several times as long)
  std::unordered_set<const FunctionDecl*> endlessDeclarations; // (under checkerErrorsMutex; anyAsksItself: whether there is one)
  // What this thread is finding out about a function for the arguments given (the first `count` of arguments, to which its defaults are
  // added): its default template arguments, whether its constraints hold, whether it is a candidate of a call. Asked for the same again on the
  // way there (through a class template, a variable, a concept), it is no candidate (again), and the cycle is cut there: a constraint whose
  // satisfaction depends on itself is ill-formed ([temp.constr.atomic] 3).
  enum class Judging : uint8_t { Defaults, Constraints, Candidate };
  struct FunctionInProgress
  {
    Judging what;
    const FunctionDecl* function;
    const Subst* arguments;
    size_t count;
    int level;
    bool asked; // by a call in its own declaration
  };
  static thread_local std::vector<FunctionInProgress> functionsInProgress;
  struct JudgeFunction
  {
    JudgeFunction(Impl& impl, Judging what, const FunctionDecl* f, const Subst& arguments, bool asked = false);
    ~JudgeFunction() { functionsInProgress.pop_back(); }
    JudgeFunction(const JudgeFunction&) = delete;
    JudgeFunction& operator=(const JudgeFunction&) = delete;

    bool again;
  };
  // Whether chooseAmong takes, where no other candidate takes the arguments, one whose type names a member through a base
  // that is not accessible (`C::Id first(const C&)` of a C whose base with Id is private): C++ has no function to call there,
  // and plain code may name such a member as long as kpp does not check that (design.md, "Access control"). Not in a
  // requirement or a signature, which it does not satisfy.
  static thread_local bool membersThroughBases;
  struct MembersThroughBases
  {
    bool saved;
    explicit MembersThroughBases(bool allow) : saved(membersThroughBases) { membersThroughBases = allow; }
    ~MembersThroughBases() { membersThroughBases = saved; }
  };
  // chooseAmong's last choice by type (chosen, its type and argumentOf), or, choosing none, why: the walk's to rewrite
  // the call (Walker::arrangeByType) or to say why not.
  struct ArgumentsByType
  {
    FunctionDecl* chosen = nullptr; // (null for a member-wise construction: memberwise)
    bool memberwise = false;
    std::vector<const Ty*> params; // the parameters' (or members') types
    std::vector<int32_t> argumentOf;
    std::string why;
  };
  static thread_local ArgumentsByType lastArgumentsByType;
  // chooseAmong's choice by type among candidates no one of which takes the arguments by position: the one that takes
  // them so (lastArgumentsByType), none, or ambiguous where several do.
  FunctionDecl* chooseByType(const std::vector<FunctionDecl*>& candidates, const std::vector<const Ty*>& argTypes, const Subst* classSubst,
                             const Ty* objectTy, bool& ambiguous, const std::function<bool(FunctionDecl*, Subst&)>* bindExplicit,
                             const std::vector<const Subst*>* candidateSubsts, size_t* chosenIndex);

  // Why f is no candidate for a call with these arguments (classSubst: its class's), as chooseAmong leaves it out: their
  // count, "it takes 2 arguments"; for a plain function an argument its parameter does not take, "argument 1 (int32)
  // does not convert to char*"; for a function template that deduces every parameter and takes each argument, its
  // constraints ([temp.constr.constr]) or its signature not forming under the deduced arguments ([temp.deduct] 8),
  // "with T = int32, its constraints are not satisfied", "with T = int32, its result type does not form". Empty for
  // any other reason, or one not known (a pack, a Text or C ellipsis, an argument whose type is not known or a brace
  // list). written: the class's arguments with the explicit ones after them, where the call has some.
  std::string candidateRejection(FunctionDecl* f, const std::vector<const Ty*>& argTypes, const Subst* classSubst, const Subst* written = nullptr);
  // The template parameters of f with their arguments of s, `T = int32, N = 3`; nothing where one is not known.
  std::optional<std::string> argumentsText(const FunctionDecl* f, const Subst& s) const;
  // Why f takes no call with the arguments s, a default one of which does not form (note: fillDefaultTemplateArgs).
  std::string defaultRejection(const FunctionDecl* f, const Subst& s, const FormingNote& note) const;
  // Why the function template f is no function with the arguments s, all of its parameters' ([temp.deduct.general] 5, 8): "with T = void,
  // its type does not form, as there is no reference to void"; empty where it is one.
  std::string signatureRejection(FunctionDecl* f, const Subst& s);
  // Whether the function template f is a function with the arguments s, all of its parameters'.
  bool signatureStands(FunctionDecl* f, const Subst& s);
  // `T::Own` of T's arguments s that a type of f's writes and that names nothing: "T::Own in its type names nothing"; else empty.
  std::string unformedName(FunctionDecl* f, const Subst& s);
  // Why the function template f is no function with the template arguments that `name` writes in ctx, the others and the further elements
  // of its pack those that a target of the function type want gives ([temp.arg.explicit] 9), else the defaults: want is null where the
  // name has no target, types.unknown() where nothing tells it. Empty where f is one, where it does not take the arguments, where no
  // instance has want's type, and where nothing tells yet.
  std::string noFunctionWith(FunctionDecl* f, const QualifiedName& name, const TypeContext& ctx, int depth, const Ty* want);
  // Why none of the function templates that `name` names, looked up in ctx (l), is a function with the template arguments it writes, for
  // the target want: what noFunctionWith says of each, and where it stands. Empty where one may be.
  std::string noFunctionOf(const Lookup& l, const QualifiedName& name, const TypeContext& ctx, int depth, const Ty* want);
  // How many arguments a function of these parameters takes, least and most, where each of its parameter packs has the
  // elements its class's arguments give (`static bool Post(StringID err_message, Targs... args)` of CommandHelper<...,
  // StationID>, `Box(Ts... ts)` of Box<i32, i32>): ft, its type under them, has a parameter per element and is no variadic
  // one. False where it has no pack, where a pack is still one (a function template's own, which the call deduces) and for
  // the C ellipsis (the caller's to say).
  bool classPackArity(Span<Decl*> params, const Ty* ft, size_t& least, size_t& most);
  // candidateSubsts, when given, has one entry per candidate: the class arguments that candidate is typed with, where it
  // is not classSubst (null: classSubst). Two candidates of one declaration with other arguments are two functions, as
  // C++ has the members two instances of one class template bring (`using Base<Ts>::size...;` over Base<i32> and
  // Base<f64>, the hidden friends of Compatible<i32>::mixin and Compatible<i64>::mixin): ranked each with its own, the
  // call ambiguous when they tie. chosenIndex gets the index of the candidate chosen. afterDeduction, when given, is asked
  // of a function template, by its index, once the arguments have deduced its parameters: false leaves it out. beside, when
  // given, adds candidates that no declaration among them gives, or removes some, before they are compared. userDefined
  // false: no argument converts by a constructor or a conversion function ([over.best.ics] 4). operators, when given, says how
  // each candidate takes the arguments, an operator's operands (chooseOperator); tiedIndices gets the places of the tied ones.
  FunctionDecl* chooseAmong(const std::vector<FunctionDecl*>& candidates, const std::vector<const Ty*>& argTypes, const Subst* classSubst, const Ty* objectTy, bool& ambiguous, const std::function<bool(FunctionDecl*, Subst&)>* bindExplicit = nullptr, const std::vector<bool>* nullConstants = nullptr, std::vector<FunctionDecl*>* tiedOut = nullptr, const std::vector<const Ty*>* bitFieldPromotions = nullptr, const std::vector<const Subst*>* candidateSubsts = nullptr, size_t* chosenIndex = nullptr, const std::function<bool(size_t, Subst&)>* afterDeduction = nullptr, const std::function<void(std::vector<Candidate>&)>* beside = nullptr, bool userDefined = true, const std::vector<OperatorCandidate>* operators = nullptr, std::vector<size_t>* tiedIndices = nullptr);
  // Which of an operator's candidates that take every operand equally well is called ([over.match.best] 2.5 to 2.9): -1 a, 1 b,
  // 0 neither. A function before a template's, of two templates the more specialised or more constrained one, a member's
  // object its first parameter and a reversed one's parameters turned round ([temp.func.order] 3, 6), the operator as it is
  // written before one that a comparison is rewritten with, and that one before it with the operands turned round.
  int orderOperators(const Candidate& a, const Candidate& b, const std::vector<OperatorCandidate>& operators, size_t arity);
  // The one of candidates that operator op on operands calls, by its place among them: each operand an argument, a member's first
  // one its object ([over.match.oper] 3), ranked as the candidates of any call are (chooseAmong). SIZE_MAX where none takes them,
  // and where the operands are of no class, one of an enumeration, and the built-in operator is called (besideBuiltin). tied:
  // where none is better than each of the others, those that no other is better than, the one given back among them;
  // builtinTied: the built-in operator is one of them.
  size_t chooseOperator(const std::vector<OperatorCandidate>& candidates, P op, const std::vector<const Ty*>& operands, std::vector<size_t>& tied,
                        bool& builtinTied);

  // The object lhs bound to member operator f's implicit object parameter: a reference to lhs's class (or kpp enum), which declares
  // f or brings it in by a using-declaration, or to a base of it that does (a conversion), as const and volatile as f is.
  OperandConversion objectConversion(FunctionDecl* f, const Ty* lhs);
  // How class def's implicit copy or move assignment compares with f, the operator= def declares that lookup chose for the
  // right operand rhs, a list's type too (self: the left operand's class; subst: the arguments f is read under), as overload
  // resolution ranks the two ([class.copy.assign] 1, 2, 4; [over.match.best]): 1 the implicit one is called, taking rhs as it
  // is where f needs a conversion, or as well as f, a template; 0 neither is better, two user-defined conversions (`cell = {1,
  // 2}` where a Cell and f's parameter are both made of two numbers); -1 f, or no implicit one takes rhs. The checker's choice
  // (Walker::operatorFunction) and codegen's (GlobalScope::implicitAssignmentBeats) alike.
  int compareImplicitAssignment(ClassDecl* def, const Ty* self, FunctionDecl* f, const Subst& subst, const Ty* rhs);
  bool implicitAssignmentBeats(ClassDecl* def, const Ty* self, FunctionDecl* f, const Subst& subst, const Ty* rhs)
  {
    return compareImplicitAssignment(def, self, f, subst, rhs) == 1;
  }
  // Whether f, an operator= member lookup found for class def, is one `a = b` of a def calls: def's own, or a base's that a
  // using-declaration in def brings in (BoolConfigItem's `using StorageConfigItem<bool>::operator=;`). Any other base's is
  // hidden by def's implicit assignment.
  static bool callableAssignment(ClassDecl* def, FunctionDecl* f);
  // Whether free operator free (freeSubst: its class's arguments, a friend's) is called on lhs and rhs rather than member
  // operator member (compareFreeWithMember). rhs null: a unary operator.
  bool freeOperatorBeatsMember(FunctionDecl* free, const Subst& freeSubst, FunctionDecl* member, const Subst& memberSubst, const Ty* lhs,
                               const Ty* rhs);
  // How free operator free and member operator member compare on lhs and rhs, as chooseOperator ranks the two: 1 the free one
  // is called, -1 the member, 0 neither (ambiguous), 2 where neither takes them.
  int compareFreeWithMember(FunctionDecl* free, const Subst& freeSubst, FunctionDecl* member, const Subst& memberSubst, const Ty* lhs,
                            const Ty* rhs);

  // How the best of the built-in operators op ([over.built]) takes operands of no class, an enumeration among them
  // (besideBuiltin): an unscoped enumeration promoted for the arithmetic, bitwise and shift operators, two of one enumeration
  // exact for a comparison (`bool operator==(T, T)`), each converted to bool for ! && and ||. Empty where none takes them (a
  // scoped enumeration's arithmetic, ++ and --, a compound assignment to an enumeration, an operand converted to no promoted
  // arithmetic type); nullopt where they are not told here (a pointer operand, an explicit type's own operators).
  std::optional<OperandConversions> builtinEnumOperator(P op, const std::vector<const Ty*>& operands);
  // What a candidate for an operator on such operands is beside the built-in one, whose conversions builtin has ([over.match.oper] 3):
  // - None at all where it takes no enumeration operand as its type, by value or by reference, but through conversions alone (3.2:
  //   to a class, `operator==(const Key&, const Key&)` beside a Key built from a number); where the built-in operators are not
  //   told, only one that takes each enumeration operand so is a candidate.
  // - Better or worse by the operands' conversions: `a + b` of two Color calls `operator+(Color, i32)`, its Color exact where
  //   the built-in `+` promotes both. Alike in them, the built-in operator goes before a template's specialization
  //   (`operator==(E, E)`, [over.match.best] 2.4) and before a function that a comparison is rewritten with (2.8).
  // - In its place, whatever else is a candidate: a function, no template, of the built-in operator's own parameter types, a
  //   relation's operator<=> among them, as clang has it (3.3.4; g++ keeps the built-in `<` beside `operator<=>(Plain, Plain)`),
  //   and an operator of the enumeration's own (design.md 8.4) that takes the operands as they are written.
  // - Any other is ambiguous with it: `operator==(const Color&, const Color&)`, one better for one operand and worse for the other.
  enum class BesideBuiltin { NoCandidate, Worse, Alike, Better, InItsPlace };
  BesideBuiltin besideBuiltin(const Candidate& c, const OperatorCandidate& as, const std::optional<OperandConversions>& builtin,
                              const std::vector<const Ty*>& operands);

