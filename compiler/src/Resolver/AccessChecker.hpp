// GlobalScope::Impl, access checking (design.md, "struct and class"): part of the class's body, included in it in GlobalScopeImpl.hpp,
// its definitions in AccessChecker.cpp (resolver.cpp split, 2026-11-05, moved without a change).
  // ---------------- access checking, warnings only (design.md, "struct and class") ----------------

  bool accessWarnings = false; // kpp --access-warnings: checkAccessIn after every walked function and variable
  bool accessErrors = false;   // design.md "struct and class": a denied use is an error (the default; not a conversion's)
  bool structRuleErrors = false; // kpp --struct-rule: its breaks are errors (the parser's, a struct deriving from a polymorphic class)
  std::mutex accessMutex;
  // A use of a private or protected member that its code may not name, by its warning (`path:line:
  // warning: ...`), each once: a template's instances share the uses of their template.
  struct AccessViolation
  {
    std::string group; // where the use is: tests, stdlib or game
    bool isProtected = false;
    const char* kind = "";
  };
  std::map<std::string, AccessViolation> accessViolations;
  std::set<std::string> accessFriendUses;      // the uses a friend declaration allows, `path:line: note: ...`, each once
  std::unordered_set<Decl*> accessFriendsUsed; // the friend declarations that allowed one
  // The uses the audience of a class's label allows (`private(package):`, design.md 15), `path:line: note: ...`, each once.
  std::set<std::string> accessAudienceUses;

  // The classes whose private members the code of d may name: the class d is a member of and the
  // classes around it, also through the function d is local to (a local class's members, like a
  // lambda's body, belong to their function), each by its scope.
  void accessContext(Decl* d, std::vector<Scope*>& out);
  // The function that declaration d, a local class or one of its functions, stands in; null where it stands in none. Its rights
  // are the local class's too ([class.local] 1).
  static FunctionDecl* functionAround(const Decl* d);

  static bool sameNamePart(const NamePart& a, const NamePart& b);

  // The friend declaration of class owner that lets the code of fn, or of the classes whose scopes context holds, name owner's
  // private members ([class.friend]): one that names the function or the class that this code is of, or one around it. Null if none
  // does. ownerType is the instance of owner whose member is named, and self the one that the code is of, where they are known.
  Decl* grantingFriend(Decl* owner, FunctionDecl* fn, const std::vector<Scope*>& context, const Ty* ownerType = nullptr,
                       const Ty* self = nullptr);
  // The innermost of the function and the classes that code is of: a class may be one of the function's.
  static Decl* innermostCode(FunctionDecl* fn, const std::vector<Scope*>& context);
  // A friend declaration of class owner that has the name of such a function or class and names another: an error tells of it.
  Decl* friendOfName(Decl* owner, FunctionDecl* fn, const std::vector<Scope*>& context);
  // Whether m, a friend declaration of class owner, names a class or an enumeration that code, whose place is place, is of:
  // the one that its name finds from owner, not another of that name. One that a parameter of owner's template names (`friend
  // Owner;`) or whose name such a parameter decides is what ownerType's arguments make it; of a class template's instances one
  // that names an instance (`friend class List<Belt>;`) lets in that one alone.
  bool friendClassHolds(ClassDecl* m, Decl* owner, const Ty* ownerType, const Decl* code, const CodePlace& place, const Ty* self);
  // Whether m, a friend declaration of class owner, declares a function that code is of: the function of that name in the namespace
  // around owner, or the member or the namespace's function that a qualified name finds, with m's parameters (friendTakesAs).
  bool friendFunctionHolds(FunctionDecl* m, Decl* owner, const Ty* ownerType, const Decl* code, const Ty* self);
  // The function that m names: its class, where it is a member of one, and the places that it may have (codePlaceOf), in that class
  // or in its namespace and the narrower audiences there.
  struct FriendFunction
  {
    std::vector<Audience::Place> places;
    const Ty* of = nullptr;
  };
  FriendFunction friendFunction(FunctionDecl* m, Decl* owner, const Subst& s);
  // Whether m declares f, a function of its name in its place, a member of class of where that is not null: by its parameters, its
  // template arguments and the type that a conversion function gives. Of an instance (f its copy) whether m declares that one.
  bool friendTakesAs(FunctionDecl* m, FunctionDecl* f, const Ty* of, Decl* owner, const Subst& s);
  // The function of class of that m declares; null where the class has none.
  FunctionDecl* friendMember(FunctionDecl* m, const Ty* of, Decl* owner, const Subst& s);
  // Whether the arguments of owner's template decide what friend declaration m of owner names, `friend class T::Inner;`.
  bool friendNameDepends(Decl* m, Decl* owner);
  // What friend declaration m of class c names, against its access: c's code names it ([class.friend] 9), so it is no private class
  // of another, nor its private function. instance: the instance of c's template of which this asks what its arguments decide.
  // report: says what is refused, at a token of the file.
  using AccessReport = std::function<void(uint32_t token, const std::string& message)>;
  void checkFriendName(Decl* m, ClassDecl* c, const Ty* instance, const AccessReport& report);
  // The instance of class template cls whose code the code of function fn in class self is: self itself or one around it, or that
  // of a function around the code (a friend function that the class defines, an instance's local class). Null where not known.
  const Ty* instanceAround(const Decl* cls, const Ty* self, const FunctionDecl* fn);
  // Whether cls, a class of the place of named (codePlaceOf), is another than it: another specialization of its template, or one of
  // such a specialization (`template<> class Box<f64>` and the instances of Box). type: named's instance, where one is named.
  bool anotherClass(Decl* named, const Ty* type, const Decl* cls);
  // Whether that code is of another instance of the class template that named is one of: neither is the other's own code.
  bool anotherInstance(const Ty* named, const Ty* self, const FunctionDecl* fn);
  // The arguments that f, an instance's copy, was made with: null for any other function.
  const Subst* argumentsOfCopy(const FunctionDecl* f);
  // Those recorded for d (recordInstanceSubst): a function's copy, or a class, an enumeration or a constant that the copy of a `for
  // constexpr` body for one element declares (copyElementBodies). Null for none.
  const Subst* recordedArguments(const Decl* d);
  // The arguments that ownerType, an instance of class owner, gives its template's parameters: none where it is no instance of it.
  Subst friendSubst(Decl* owner, const Ty* ownerType);
  // The name of friend declaration m as its lookup takes it: a suite's helper is named through `Suite` and the suite's name (design.md
  // 8.7), `friend class SuitePump::PumpAccessor;`, where that finds nothing else. parts keeps the names of one made so.
  QualifiedName friendName(const Decl* m, const QualifiedName& name, Decl* owner, std::vector<NamePart>& parts);
  // What the names of friend declaration m of class owner are looked up with under s; params takes the template parameters.
  TypeContext friendContext(Decl* m, Decl* owner, const Subst& s, LocalStack& params);
  // The type that written, in friend declaration m of class owner, names under s, looked up from in, then from owner (from owner
  // alone where in is null), or the argument that it gives template parameter param.
  const Ty* friendConverted(Decl* m, Node* written, Decl* param, Decl* owner, const Subst& s, Scope* in = nullptr);
  // The class or the enumeration that written names so: null where it is not known.
  const Ty* friendType(Decl* m, Type* written, Decl* owner, const Subst& s);
  // The namespace that d is in, the global scope for none.
  Scope* innermostNamespace(Decl* d);
  // s, or the scope that it is a part of where it keeps the names of a narrower audience, a file's private ones.
  template<class S>
  static S* ordinaryScope(S* s) { return s && (s->privateTo || s->audience) && s->parent ? s->parent : s; }
  // Whether a and b are one declaration: an instance's copy of it is, and a compile server's of a file parsed again.
  static bool sameDeclaration(const Decl* a, const Decl* b)
  {
    return a == b || (a && b && a->token == b->token && a->file && b->file && (a->file == b->file || a->file->path == b->file->path));
  }

  std::string namePartText(const NamePart& p) const;
  // A member's name as code writes it, by its symbol (an operator's is its token's).
  std::string memberText(uint32_t symbol) const;

  // A declaration's name for an access warning, with the classes around it (`Surface::Chunk::tiles`).
  std::string accessName(Decl* d);

  // Where a use is, for the counts: the game's tests (and UnitTest++), the standard library, or the game.
  static const char* accessGroup(const ParsedFile* file);

  // Whether the code of fn (null: code outside functions) in the classes whose scopes context holds
  // may name used, C++ [class.access]: used is no private or protected member, or the code is in its
  // class (or one around the code), in a class derived from it (protected), or a friend of its class
  // or, for a protected member, of the class naming names it through (`stock->driver` with a
  // RollingStock* names Vehicle's driver as RollingStock's, [class.access.base] 5); self: the class
  // template instance the code is in, whose bases its arguments choose. member is set when the
  // answer took the friends (allowed then by grantedBy, else denied), for a warning's message.
  // from: the declaration the code is of (fn where not given), for a member under a label with an audience,
  // `private(package):` (design.md 15), which allows the code of that audience (byAudience).
  struct AccessDecision
  {
    bool allowed = true;
    Decl* member = nullptr; // what used is a member as (an enumerator: its enum)
    Decl* owner = nullptr;  // its class
    bool isProtected = false;
    Decl* grantedBy = nullptr; // the friend declaration that allows it
    bool byAudience = false;   // allowed by the audience of member's label
  };
  // object: of a data member or a function that is not static, the class of the object it is named on, which a protected one needs
  // to be the code's class or one deriving from it ([class.protected]: a Circle's code reads the `count` of a Circle, not of any
  // Shape); null of any other member.
  // What the lookup in naming finds is what makes used a member there: a using-declaration, the nearest to it, where a class
  // between has one (`private: using Base::count;` closes a public member, `public: using Base::count;` opens a protected one).
  AccessDecision accessOf(Decl* used, FunctionDecl* fn, const std::vector<Scope*>& context, Scope* naming, const Ty* self,
                          const Ty* namingType = nullptr, const Decl* from = nullptr, const Ty* object = nullptr);
  // Whether what has access `access` in class owner (of: its instance, where known) is open to the code itself, no friend's:
  // the code of owner, of that instance where the code's (self, fn) is known, and for what is protected there of a class
  // deriving from it (object: accessOf's).
  bool openToOwnCode(Access access, Decl* owner, const Ty* of, const std::vector<Scope*>& context, const Ty* self, const FunctionDecl* fn,
                     const Ty* object = nullptr);
  // accessOf's decision by the audience of a label and by friend declarations, for declared, a member of class owner or a
  // using-declaration of it.
  AccessDecision grantedAccess(Decl* declared, Decl* owner, FunctionDecl* fn, const std::vector<Scope*>& context, Scope* naming, const Ty* self,
                               const Ty* namingType, const Decl* from);
  // Whether a base or a using-declaration that is not public is, or may be, among those of class cls and the classes it derives
  // from: only then does a member's access depend on the class naming it and not on its own alone. (An edit of either is a build
  // from scratch in a compile server: read without recording it.)
  bool closesMembers(Scope* cls, int depth = 0);
  // Whether used, named in class scope naming, is a class named by its own name there: in its own scope or in that of a class
  // deriving from it (`Derived::Base`, the injected class name), a public member of the class itself, however it was declared.
  bool ownNameIn(const Decl* used, Scope* naming);
  static bool publicBase(const ClassDecl* c, const ClassDecl::Base& b)
  {
    return b.access == Access::Public || (b.access == Access::Default && c->keyword != Kw::class_); // (a class's are private unless written public)
  }

  // Whether the code of the declaration code is in the audience a class's label gives member beside its class
  // (Decl::labelAudience, design.md 15): `private(file):` its file's, `private(package):` its package's and those of the
  // packages under it, `private(library):` its library's (the program's files, for the program's),
  // `private(Belt::drop, Crane):` that of those functions and classes. False for a member without one.
  bool labelAudienceHolds(const Decl* member, const Decl* code);
  // That audience as an error names it: the file's path, `package src/entity`, `library zlib`, `the program's files`,
  // `Belt::drop and Crane`.
  std::string labelAudienceShown(const Decl* member);

  // A use of the declaration used at node at, in the code of d (fn: the function it is in, if any)
  // whose context classes are context: what accessOf denies (`Account::balance is private, named in
  // the function thief`), or a member of a base that is not accessible there (reachesMember), else empty; a warning of the
  // report too unless access errors are on, a note when a friend declaration allows it.
  std::string checkAccessUse(Decl* used, Node* at, Decl* d, FunctionDecl* fn, const std::vector<Scope*>& context, Scope* naming, const Ty* self = nullptr,
                             const Ty* namingType = nullptr, const Ty* object = nullptr);

  // The object that a call gives, for a member called on it: of a T& an lvalue, of a T or a T&& an rvalue.
  const Ty* objectGiven(const Ty* result);

  // The object `a->b` names b of, for the access checks: a pointer's pointee, or what a class's
  // operator-> gives, followed (`handle->forceID` with a Handle<Character> names Character's);
  // null when not known (an operator-> returning auto). object: a, an lvalue T& or an rvalue T&&.
  const Ty* arrowObject(const Ty* object, int depth = 0);

  // The classes a walk's qualified names name members through, by node ([class.access.base] 5: the naming class, Derived of
  // `Derived::count()` with count a base's, `T` of `&T::count` with T a local alias or a template's parameter), which the
  // walk alone knows, having the locals and the arguments the qualifier names (Walker::noteNamingClass). Of a name whose
  // access may depend on it, none kept for another.
  // And the members beside the one that the node itself names whose access counts as well, each with the class it is named
  // through (null where that decides nothing): those that the names before the last one name (`Hidden` of
  // `Shut::Hidden::count`), every function that a using-declaration names, and the data member that a structured binding stands for.
  // An enumerator that is named in its enumeration (`Kind::First`, also through an alias of a private one) is no member of a
  // class there: the names before it alone decide.
  // And what a node's conversions use without naming it, where that is not open to all code (usedUnnamed).
  struct NamingClasses
  {
    struct Part
    {
      Decl* member;
      const Ty* through;
      const Ty* object = nullptr; // (the class of the object it is a member of, where the node names none: a structured binding's)
    };
    // A function that is called, a constructor, a destructor, a conversion function or an operator, with the class of the object it
    // is called on or makes, where that is a base's part of the object the base's class (base); without a function, a base that an
    // object, a pointer or a member pointer of a derived class (object) is converted to, or (undestroyed) an object that is
    // destroyed though its class's destructor is deleted.
    struct Unnamed
    {
      FunctionDecl* function = nullptr;
      const Ty* object = nullptr;
      const Ty* base = nullptr;
      bool undestroyed = false;
      bool operator==(const Unnamed&) const = default;
    };
    std::unordered_map<const Node*, const Ty*> classes;
    std::unordered_map<const Node*, std::vector<Part>> others;
    std::unordered_map<const Node*, std::vector<Unnamed>> unnamed;
    std::unordered_set<const Node*> ofEnumeration;
  };
  // Adds to out what the conversion of a value of type given (an lvalue's a reference to it) to type to uses and not all code has
  // access to ([class.access] 4 to 6, [class.access.base] 4, [conv.ptr] 3, [conv.mem] 2): a base that is not public, the copy or
  // move constructor for an object, the converting constructor and the conversion function for one of another class, what the
  // parameter of the one and the result of the other convert by, and the destructor of each object that one of them makes.
  // direct: of `T x(v)` and a cast, which take explicit functions too.
  void usedUnnamed(const Ty* given, const Ty* to, bool direct, std::vector<NamingClasses::Unnamed>& out, int depth = 0);
  // Adds function f, called on an object of class object or making one (its base's part: base), where not all code may call it.
  void addUnnamed(FunctionDecl* f, const Ty* object, std::vector<NamingClasses::Unnamed>& out, const Ty* base = nullptr);
  // Adds the destructor of an object of type t (an array's elements'), where not all code may call it or it is deleted; object: the
  // object whose base's part it destroys.
  void addDestroyed(const Ty* t, std::vector<NamingClasses::Unnamed>& out, const Ty* object = nullptr);
  // Adds the base of class derived whose class is base, where it is one, and not public. Whether it is a base at all.
  bool addUnnamedBase(const Ty* derived, const Ty* base, std::vector<NamingClasses::Unnamed>& out);
  // Whether a constructor of class t (its definition: def), one that it inherits too, may be closed to some code. closesObject,
  // which is kept, answers first where most classes close none.
  bool closesConstruction(const Ty* t, ClassDecl* def, int depth = 0);
  // Whether a conversion function of class t, a base's too, may be closed to some code.
  bool closesConversion(const Ty* t, int depth = 0);
  // Whether a conversion function of class t, a base's too, may be closed to some code or give what is (closesUses).
  bool closesConverted(const Ty* t) { return traitValue("closesConverted", {t}) == std::optional<bool>(true); }
  bool closesConvertedUncached(const Ty* t, int depth = 0);
  // Whether a constructor, a conversion function or the destructor of class t may be closed to some code.
  bool closesObject(const Ty* t) { return traitValue("closesObject", {t}) == std::optional<bool>(true); }
  bool closesObjectUncached(const Ty* t);
  // Whether a copy of an object of type t, its end or a conversion of it may be closed to some code, or that of a pointer to one to a base.
  bool closesUses(const Ty* t);
  // Whether that is so of an argument of one of the types given, or of the parameter that takes it: what is written may be another
  // type than what is given (`take<Shut>(3)`). Not asked where that one takes it as it is, nor of what C's `...` takes where the call is
  // not evaluated (Walker::unevaluated).
  bool closesArguments(Span<const Ty*> parameters, const std::vector<const Ty*>& given, bool unevaluated);
  // Whether an object or a reference of type to, made of a value of type given (an lvalue's a reference to it), is bound to it or is
  // that value itself ([dcl.init] 17.6.1): no function and no base of its class is used.
  bool takenAsItIs(const Ty* given, const Ty* to);
  // Whether the destructor of class t is closed to some code, or deleted.
  bool closesEnd(const Ty* t) { return traitValue("isDestructible", {t}) == std::optional<bool>(false); }
  // Whether a constructor or the destructor of a base or member of class t, or of one of an aggregate among them, may be closed to
  // some code or missing: a list that makes a t makes and ends each of them in its own code's name. So may a reference be unbound.
  bool closesParts(const Ty* t) { return traitValue("closesParts", {t}) == std::optional<bool>(true); }
  bool closesPartsUncached(const Ty* t);

  // What a node names, for the access checks (usedAt): a name's, a member's or a type name's declaration, and for a member the
  // class it is named through: its object's, a pointer's pointee, what an operator-> gives (under the arguments of the instance
  // whose walk named it, where the object's type is dependent); a qualified name's the class of its qualifier.
  struct NamedAt
  {
    Decl* used = nullptr;
    Scope* naming = nullptr;
    const Ty* type = nullptr;   // that class's type, an instance's with its arguments (null where not known)
    const Ty* object = nullptr; // the class of the object, for a member of one (`o.x`, `o == p`; `o.Base::x` too): ObjectOfName
  };
  // An operator's node names the function the walk chose for it (`a = b`, `a < b`, `-a` of a class's operator), recorded
  // on the node, named through its object's class when a member.
  NamedAt usedAt(Node* n, const NamingClasses& through, const Ty* self = nullptr);
  // The object of what a node names (NamedAt::object), while a tree is walked from its root down: that of a data member or a
  // function which is not static alone, and where the name has none, for `&Base::count` one of the class it is qualified with,
  // for `Base::update()` the code's own (`this`).
  struct ObjectOfName
  {
    const Ty* own = nullptr;         // the class of the code's `this`; null where it has none
    const Node* addressed = nullptr; // the operand of the last & that takes the address of a name

    void visit(const Node* n);
    // member: what at.used names, through a using-declaration what that one names.
    void complete(const Node* n, const Decl* member, NamedAt& at) const;
  };
  // The class of the object that `this` is in the code of d, a function or a data member's initializer (self: as the instance the
  // code is of has it); null where there is none.
  const Ty* thisClassIn(Decl* d, const Ty* self);
  // Calls named(n, at) for each declaration that a node n of the walked tree top names (usedAt, NamingClasses::others), which
  // says whether to go on with n, and unnamed(n, u) for each use that n's conversions make of one without naming it
  // (NamingClasses::unnamed). through: that walk's. alone: of the code top is of. Not looked into: what is in apart, a local class,
  // whose members are checked as its own, the types of a requires-expression's parameters, of which its value tells (one that the code
  // may not name leaves it unmet), and the branch of an if constexpr that the walk did not take, as in C++ ([stmt.if] 2:
  // an instance's discarded statement is not instantiated). ofInstance: top is an instance's code, whose requires clauses and type
  // constraints are not looked into either: what one names is put in where a call asks whether it holds, and leaves it unsatisfied
  // ([temp.inst] 17).
  template<class Named, class UsedUnnamed>
  void forEachUse(Node* top, const NamingClasses& through, const Ty* self, ObjectOfName alone, std::unordered_set<const Node*> apart, const Named& named,
                  const UsedUnnamed& unnamed, bool ofInstance = false);
  // Whether the code of fn in the classes of context may use everything that a typed requirement or a decltype's operand (n: a
  // private copy, typed by a probe that asked for it, Walker::asksAccess) names, and what it uses without naming it, a base that
  // it converts to, a constructor, a conversion function, a destructor: what the same expression in that code's body is checked
  // for (checkAccessIn). C++ checks access in a requires-expression where it is written ([expr.prim.req.general] 5, [temp.deduct]
  // 8): a requirement naming a private member from elsewhere is an invalid expression, and the requires-expression false
  // (LuaBinder<T>'s `requires() { &T::luaIndex; }` with LuaDebugAdapter's luaIndex private; `std::isAssignable<FCbFieldView,
  // const FCbObjectView&>`, FCbObjectView's FCbFieldView a protected base).
  // from: the declaration whose code it is, where fn is null (a class's own, whose file an audience asks for); why: set to
  // what is denied, "Secret::info is private".
  bool namesOnlyAccessible(Node* n, FunctionDecl* fn, const std::vector<Scope*>& context, const Ty* self, const NamingClasses& through,
                           const Decl* from = nullptr, std::string* why = nullptr);
  // Whether code (writtenForms), under ctx's arguments, may access what the names in expression e name, e typed anew; the
  // members that the parts of written name n name through a class that naming's parameters decide (null: any class), its last
  // part's too unless that names functions; and constant value of a template's or an array's, made its value if known. note:
  // why not. type: of a decltype's operand e, its type (null: too deep to follow, unknown: e has none).
  bool expressionAccessible(Expr* e, Decl* code, const TypeContext& ctx, FormingNote* note, const Ty** type = nullptr);
  bool nameAccessible(const QualifiedName& name, uint32_t token, Decl* code, const Subst* naming, const TypeContext& ctx, int depth, FormingNote* note);
  bool constantAccessible(Node* value, const Ty* made, Decl* code, const TypeContext& ctx, int depth, FormingNote* note);
  // Whether that code may name used through class namingType (naming, its scope), a member of it or of a base of it that is
  // accessible there (accessOf, reachedThere); true for a name through no class. why: as namesOnlyAccessible's. unreached:
  // whether only a base between them is not accessible.
  bool mayName(Decl* used, FunctionDecl* fn, const std::vector<Scope*>& context, Scope* naming, const Ty* self, const Ty* namingType, const Decl* from,
               std::string* why, bool* unreached = nullptr, const Ty* object = nullptr);
  // The same of what a conversion uses without naming it.
  bool mayUse(const NamingClasses::Unnamed& u, FunctionDecl* fn, const std::vector<Scope*>& context, const Ty* self, const Decl* from, std::string* why);
  // Whether the bases on the way to used, a member of class namingType (naming, its scope) or of a base of it, are accessible from
  // that code, and so is that class from the object's, of which it is a base where the name says it (`d.Base::count`).
  bool reachedThere(Decl* used, FunctionDecl* fn, const std::vector<Scope*>& context, Scope* naming, const Ty* self, const Ty* namingType, const Ty* object);
  // The declaration that part `part` of a written name names as a member of the class its qualifier gives under ctx (through:
  // that class); null where the qualifier is no class (a namespace, an enumeration) or has no such member.
  Decl* memberNamedAt(const QualifiedName& name, uint32_t token, size_t part, const TypeContext& ctx, int depth, const Ty*& through);
  // The member named symbol of class cls, or of one of its bases; null for none.
  Decl* memberNamedIn(const Ty* cls, uint32_t symbol, int depth);
  // The class whose code ctx's is, under its arguments, for the protected members of a base that they choose; null for none.
  const Ty* selfUnder(const TypeContext& ctx);
  // `this` in ctx's code: a walk's own (ctx.thisType), else that of the member function whose declaration or body the code is
  // (thisOf); in a class's other declarations its object (`using Container = decltype(this.tasks);`); null where there is none.
  const Ty* thisIn(const TypeContext& ctx);

  // The symbol a using-declaration names member by: its name's (a type's and an enumerator's too), an operator's by
  // functionSymbol (its name part has none); none (UINT32_MAX) for a constructor, which `using Base::Base;` inherits with
  // the base's access.
  uint32_t usingSymbol(Decl* member) const;
  // The using-declarations of a member named symbol (usingSymbol) that the class naming it has, or on each way from it to
  // owner, the member's class, the first class with one, with the class declaring each: `class C : public M` naming B's
  // operator[], M's `public: using B::operator[];`. The bases' own accesses on the way are not followed.
  // enumeration: of an enumerator, its enumeration's scope, whose enumerators a `using enum` makes members of its class as
  // well ([enum.udecl] 2): one in owner too, and one in a class that has nothing to do with owner (null for none).
  void usingsOnPath(Scope* naming, Scope* owner, uint32_t symbol, std::vector<std::pair<UsingNameDecl*, Scope*>>& out, const Scope* enumeration = nullptr);
  // Whether class cls, or a base of it, has the enumerators of enumeration by a `using enum`.
  bool usesEnumeration(Scope* cls, const Scope* enumeration, int depth = 0);
  // Whether member, named through an object of class object, is reached through bases accessible from the code of fn in the
  // classes of context ([class.access.base] 5, 6): a member of the object's class itself, or of a base on an accessible
  // path (baseAccessibleAt), or one a class on such a path makes its own public member by a using-declaration (`class C :
  // public M`, M's `public: using B::get;`; C's own as well). Not known: reached.
  // instance: accessOf's object.
  bool reachesMember(const Ty* object, Decl* member, FunctionDecl* fn, const std::vector<Scope*>& context, const Ty* self = nullptr,
                     const Ty* instance = nullptr);
  // How f, an operator or a conversion function of an object of class part, is closed to the code of class cls, whose defaulted
  // comparison calls it on a base or a member of that class: "a private", "a protected", "an inaccessible"; empty where it is open.
  std::string closedPartOperator(FunctionDecl* f, const Ty* part, const Ty* cls);
  // How an access error names the code that d is, with the class around it: `Belt::update`, `the function main`, `a static_assert`.
  std::string codeName(Decl* d);
  // Whether base, a base class of derived, is accessible from the code of fn in the classes of context ([class.access.base]
  // 4): on one of the ways to it each class is a base of the one before that this code may name, a public one, or in the code
  // of the class deriving from it and of that class's friends, a protected one in the code of the classes deriving from that
  // class too (of a member named through the base, on an object of class instance, where that is of such a class: accessOf's
  // object). Not known (an instance not made, a class without a definition): accessible.
  bool baseAccessibleAt(const Ty* derived, const Ty* base, FunctionDecl* fn, const std::vector<Scope*>& context, const Ty* self = nullptr,
                        const Ty* instance = nullptr);
  // Class t itself, or the bases of it (followed through its bases) whose class cls is: more than one where they are instances of
  // one class template.
  std::vector<const Ty*> basesOfClass(const Ty* t, const Decl* cls);
  // The first of them; null when there is none.
  const Ty* baseOfClass(const Ty* t, const Decl* cls);

  // After the walk of d, a function or a variable: every name, member and type name in it (in a
  // function also its signature, member initializers and the lambdas and local classes of its
  // body) checked against the access of what it names, through the walk's own naming classes. root: the walked copy of a
  // part of d to check in its place, as d's code (a class template instance's copy of a static member's initializer,
  // GlobalScope::instanceInitializer; a generic lambda's for a call). apart: the parts of it left out. report: says what is
  // refused where that is an instance's (Walker::checkInstanceAccess), none: the walk's unit's.
  void checkAccessIn(Decl* d, const NamingClasses& through, const Ty* self = nullptr, Node* root = nullptr,
                     const std::vector<const Node*>& apart = {}, const AccessReport& report = {});

  // A type or a constant that a declaration in a class template's class (or in an enumeration of one, or of an enumeration
  // template) writes and that may name another class's member once an
  // instance gives the parameters their arguments (`typename T::Hidden n;`, `enum { One = T::count };`, a base, an array's
  // length, a static_assert's condition), or that a data member is an object of (`Box<T> held;`), or in which a template may
  // refuse those arguments (`Small<N>`; in the declarations of friends and member templates too).
  struct WrittenPart
  {
    Decl* code;   // the declaration it is in, whose access it is named with
    Node* node;   // null: code's own name, a friend declaration's, which they decide (checkFriendName), or a specialization's (judged)
    Scope* scope; // where its names are looked up from
    bool names;   // may name another class's member
    bool held;    // a data member's type
    bool judged;  // writes a name whose template may refuse the arguments that an instance gives it (WRITES_Judged)
    bool pack;    // the pattern of a pack of parameters or bases (`Held<Ts>... held`), each element's
    bool walked = false; // names a member of a class or of an object that they decide, which may have none of the name
    TypePlace place = TypePlace{TypePlace::Any}; // what a type written there may name
    uint8_t compound = 0; // the types it writes in roles that what they decide may not have (WRITES_Compound, WRITES_MemberOf)
  };
  std::vector<WrittenPart> writtenThroughArguments(Decl* c);
  static TypePlace typePlaceOf(const VariableDecl* v); // the place of v's written type
  // The names in those parts of c under the arguments of its instance cls: C++ makes a class's declarations with it ([temp.inst] 3).
  void checkInstanceNames(const Ty* cls, Decl* c, const std::vector<WrittenPart>& parts);
  // An instance as messages name it: a class template's own enumeration through its class (`Meter<uint8>::Kind`).
  std::string instanceText(const Ty* t);
  // What is wrong with the first name in written, a part of code's under ctx, whose template refuses its arguments, or that a class
  // does not have; empty: none.
  std::string refusedName(Decl* code, Node* written, const TypeContext& ctx);
  // What those parts of c name in its instance cls, against its access: C++ makes the declarations with the instance, a function's
  // body, a default argument and an initializer where they are used (Walker::checkInstanceAccess, checkInitializer). The classes
  // they name a member of, and those that its data members are objects of, are looked into with it (TypeTable::lookInto).
  void checkInstanceDeclarations(const Ty* cls, Decl* c, const std::vector<WrittenPart>& parts);
  // Whether t names one of decls, itself or in its arguments.
  static bool madeOf(const Ty* t, const std::unordered_set<const Decl*>& decls, int depth = 0);
  // Whether t names one of the types that nothing in the program makes, itself or in its arguments (Impl::writtenTypes).
  bool madeAsWritten(const Ty* t, int depth = 0);
  // Whether t is made of a closure, or of a class or an enumeration that a function declares.
  static bool madeOfLocal(const Ty* t, int depth = 0);
  // The instances in an order that no thread decides, and the error of one that looks into the next, that into the one after,
  // without an end (GlobalScope::checkInstanceStaticAsserts).
  std::vector<const Ty*> shortestNamesFirst(const std::vector<const Ty*>& instances);
  void reportWithoutEnd(const Ty* instance, const std::string& howDeep);

  // The struct rule, counted over the program's class definitions: a struct is a public value type,
  // so a private or protected member, a base that is not public or a virtual function makes it one
  // that would have to be a class.
  struct StructCounts
  {
    std::map<std::string, std::array<size_t, 6>> byGroup; // structs, classes, with a private member, a private base, a virtual function, polymorphic by a base only
    size_t friends = 0;                                    // friend declarations
  };

  // record: false for the struct rule's question, which no data member's edit changes (an edit that
  // adds or removes a virtual function is a build from scratch): its reads, outside any unit, would
  // make every layout edit of the class one.
  static bool declaresVirtual(ClassDecl* c, bool record = true);

  // The base of c (a direct one) that declares a virtual function or has a base that does, or null.
  ClassDecl* polymorphicBaseOf(ClassDecl* c, bool record = true);

  void structRule(Span<Decl*> decls, std::vector<std::string>& out, StructCounts& counts);

  // A static_assert under ctx (an instance's arguments, when it is in a template): an error when
  // its condition is false, or is no constant the checker can evaluate (never a silent pass).
  // instance: which instance, for the message. One that needs a class's size or alignment waits
  // for the code generator's layout (layoutAsserts). inFunction: the template instance's function
  // body it is in, whose use decides whether it counts (instanceAssertErrors).
  void checkStaticAssert(StaticAssertDecl* s, const TypeContext& ctx, const std::string& instance, const FunctionDecl* inFunction = nullptr);
  // The enumerators of e, an unscoped enumeration with a fixed underlying type in the class template instance cls, their
  // values the instance's (`enum Index : u8 { At = V }` of Table<300>): an error where one is no value of that type
  // ([dcl.enum] 5), as Walker::checkEnumeratorFits has it of an enumeration outside a class template.
  void checkInstanceEnumerators(EnumDecl* e, const Ty* cls, const std::string& instance);
  // The using-declarations of members in c, a class template's class, in its instance cls (`using T::value;`, `using
  // Base<T>::value;`): an error where the class the qualifier names under cls's arguments has no such member
  // (Walker::checkUsingDeclaredMember).
  void checkInstanceUsingDeclarations(const Ty* cls, ClassDecl* c);
  // Whether the enumerator after one of value before (as type u holds it) with no value written, before plus one, is
  // past u's greatest value; shown: that value.
  static bool enumeratorPastType(const Ty* u, int64_t before, std::string& shown);
  // Whether the integer constant v is a value of type u (an unsigned 64-bit v's bits are its value); shown: v.
  bool constantFitsType(const ConstValue& v, const Ty* u, std::string& shown);

  // A constexpr variable's initializer is evaluated as C++ requires ([dcl.constexpr] 10): one that is
  // no constant, or that the interpreter cannot evaluate yet, is an error, never a variable
  // initialized at run time. One whose value needs the code generator's layouts (a sizeof the
  // checker's own layouts do not know exactly) is the code generator's to evaluate.
  // inFunction: the template instance's function it is in, whose errors count once it is emitted.
  void checkConstexprVariable(VariableDecl* v, const Ty* t, const TypeContext& ctx, const FunctionDecl* inFunction, const ParsedFile* in);

  // The value of a declaration used as a constant: a const/constexpr variable with an initializer
  // (converted to its declared type), an enumerator, a kpp enum's count, or a non-type template
  // parameter under the substitution. classSubst: the arguments of the class template
  // instantiation a static member was named through (`Bits<uint64_t>::count`).
  std::optional<int64_t> constOfDecl(Decl* d, const TypeContext& ctx, int depth, const Subst* classSubst = nullptr);

  // A variable's type as written, or, for a class template written without its arguments
  // (`constexpr Array names = {...}`, CTAD), the type the walk deduced for it, unless that depends
  // on an instance's arguments; `auto` from a brace list, the InitializerList of its elements' type
  // as walked, the copy of the initializer evaluated (constInitializerOf's, an instance's) where given.
  const Ty* constDeducedType(VariableDecl* v, const Ty* written, Expr* walked = nullptr);

  // The enumerators' values found so far by the enum evaluations running on this thread
  // (constValueOfDecl), innermost first.
  struct EnumeratorValues
  {
    const EnumDecl* e;
    const Ty* type;
    mutable std::vector<std::pair<const Decl*, ConstValue>> values;
    const EnumeratorValues* outer;
    int level; // (cachedLevels as they began: what asks for the range or the size meanwhile is kept by nothing inside, cycleCutAt)
    mutable const EnumeratorDecl* at = nullptr; // the one whose written value is being found
  };
  static thread_local const EnumeratorValues* enumeratorValues;
  static thread_local int matchesUnderWay; // the matches of a specialization that this thread is making (matchSpecialization)
  static thread_local uint64_t matchesCut; // how often one of them was asked for again meanwhile, which has the primary template there
  // What an evaluation of this thread asked of the size (or the underlying type) of an enumeration without a fixed type while it found
  // the values of that enumeration's own enumerators, which decide the size: C++ has no complete type there ([dcl.enum] 6) and refuses
  // the question. It has no answer, nothing that it led to is kept, and the enumeration's walk reports it (asksForItsOwnSize). Until
  // 2026-12-29 the answer was an i32's size, silently: `enum Kind { Bytes = i32(sizeof(Kind)), Big = 0x1'0000'0000 };` had 4 in Bytes
  // and 8 bytes (spec language/size_of_an_enumeration_that_its_own_enumerators_ask_for_is_error).
  struct OwnSizeAsked
  {
    const EnumeratorDecl* by = nullptr; // the enumerator whose value asked last
    const Ty* of = nullptr;             // of this enumeration, for its underlying type
    bool underlying = false;
    uint32_t times = 0;
    bool decides = false; // whether nothing but the size was left to tell if a specialization is taken (matchPatterns)
  };
  static thread_local OwnSizeAsked ownSizeAsked;
  bool sizeNotKnownYet(const Ty* t, bool underlying = false) { return enumeratorValues && noteOwnSizeAsked(t, underlying); }
  bool noteOwnSizeAsked(const Ty* t, bool underlying);
  void noteOwnSize(const EnumeratorDecl* by, const Ty* of, bool underlying, int level); // (level: cycleCutAt's)
  std::string ownSizeText(); // (what it is that ownSizeAsked holds)
  // The integer type that an enumeration is laid out as: null where its values, which decide it, are not known (constWhy).
  const Ty* enumLaidOutAs(const Ty* t);
  // The last enumerator of e whose value can lead to a question about e: it holds more than numbers, operators and the names of e's own
  // enumerators. Its value is found after all those before it.
  static EnumeratorDecl* lastThatReachesOut(const EnumDecl* e);
  // The enumerator of e (in the instance of its template that `of` gives) whose value asks for the size of e, and what to say of it:
  // null where none does.
  const EnumeratorDecl* asksForItsOwnSize(EnumDecl* e, const TypeContext& ctx, const Subst* of, std::string& said);
  // asksForItsOwnSize of e, an enumeration of the class template's instance cls, reported.
  void checkInstanceEnumeration(EnumDecl* e, const Ty* cls);
  // The values of an enumeration's enumerators (not an instance's), all of them, by its type: computed
  // once by constValueOfDecl when one is first asked for, and kept as enumValueRange's answers are (for
  // this GlobalScope's life, a thread's own copy of what it asked: no lock again). Each was computed again
  // from the first enumerator whenever one was asked: Windows' SDK headers write each message id from the
  // one before (`D3D11_MESSAGE_ID_X = (D3D11_MESSAGE_ID_W + 1)`), and the debug type of D3D11_MESSAGE
  // asking for the thousands of D3D11_MESSAGE_ID took codegen 0.5 s on one thread at its end.
  using EnumeratorTable = std::unordered_map<const Decl*, ConstValue>;
  std::mutex enumeratorTablesMutex;
  std::unordered_map<const Ty*, std::shared_ptr<const EnumeratorTable>> enumeratorTables;
  std::shared_ptr<const EnumeratorTable> keptEnumerators(const Ty* enumType);
  // The values that the last walk of an enumeration found for the enumerators it writes (EnumDecl's walk; not a template's, nor the plain
  // literals; none for a value that is no constant), which a compile server compares once the walk is done again, a local one's among what the
  // enumeration is made of (GlobalScope::decisionsOf, decisionsStand).
  std::mutex ownEnumeratorsMutex;
  std::unordered_map<const Decl*, std::optional<int64_t>> ownEnumerators;
  std::vector<std::pair<const Decl*, std::optional<int64_t>>> ownValues(const EnumDecl* e);
  // Whether a compile server's edit follows what e's values read to them (GlobalScope::invalidateReaders): e's own walk evaluates them, as
  // numbers of a type that is written or i32. Not a template's, which each instance has its own of, nor a local one's, which the walk of the
  // function around it decides, nor a plain `enum`'s, whose type and range are made of its values.
  static bool valuesFollowed(const EnumDecl* e);
  void addOwnValues(std::vector<std::pair<const Decl*, std::vector<const void*>>>& locals);

  std::optional<ConstValue> constValueOfDecl(Decl* d, const TypeContext& ctx, int depth, const Subst* classSubst = nullptr);

  // Compile-time sizeof/alignof for constEval — mirrors the codegen's sizeOf/alignOf but returns
  // nullopt instead of throwing when a type can't be sized (the codegen may still handle it later).
  // Set while a static_assert is checked: a class's size or alignment is then left to the code
  // generator, whose layout is the exact one (bit fields, empty bases), and layoutNeeded says so.
  static thread_local bool exactLayoutOnly;
  static thread_local bool layoutNeeded;
  // Set while the pattern of an expansion is walked for a pack without elements, for the names that this leaves in its nodes alone
  // (Walker::typeOfExpansion): C++ instantiates nothing of it ([temp.variadic] 7), so it is no error whatever is wrong there for no
  // element, a constant made of the pack, a choice between overloads, and no function's, member's or lambda's instance is made.
  static thread_local bool walksNoElement;
  // The layout flags hold for a static_assert's own condition only: a walk or a typing nested in
  // its evaluation (an instance asked for on the way, a call's argument typed) sizes classes as
  // always, and what it computes is kept.
  struct OrdinaryLayout
  {
    OrdinaryLayout()
    {
      exactLayoutOnly = false;
      layoutNeeded = false;
      constHooks() = nullptr;
    }
    ~OrdinaryLayout()
    {
      exactLayoutOnly = exact;
      layoutNeeded = needed;
      constHooks() = hooks;
    }

    bool exact = exactLayoutOnly, needed = layoutNeeded;
    const ConstHooks* hooks = constHooks(); // and the code generator's hooks are not its
  };

  // Around a kept answer's computation: whether it needed a class's layout (layoutNeeded) by itself, whatever was computed
  // before it. While a static_assert is checked such an answer is not kept, and the others are kept as answers of
  // their own (inStaticAssert in their key): memberConstant, declaredTypeOf, directBaseInstances, variableInstanceValue.
  // None is with the code generator's hooks (constHooks), which lend it a layout.
  struct LayoutOfItsOwn
  {
    LayoutOfItsOwn() : outer(layoutNeeded) { layoutNeeded = false; }
    ~LayoutOfItsOwn() { layoutNeeded = outer || layoutNeeded; }
    LayoutOfItsOwn(const LayoutOfItsOwn&) = delete;
    LayoutOfItsOwn& operator=(const LayoutOfItsOwn&) = delete;

    bool outer;
  };
  static constexpr char inStaticAssert = 0;

  // An alignas(N) written in class cls (on it, or on one of its data members), N under the class's
  // arguments; 1 when there is none or N is 0 (no effect), nothing when N is no constant. A typed union's
  // inline(N) limit too (limit: 0 is no limit's value either, nothing).
  // (in: the scope its names are looked up in, a member's alignas its class's; none: the class's, its own alignas's)
  std::optional<int64_t> constDeclaredAlign(ClassDecl* cls, Expr* alignment, const Subst* sp, int depth, bool limit = false, Scope* in = nullptr);
  // Whether the alternative (a storage member of typed union u, of type altTy) is kept on the heap:
  // u is `inline(N)` and altTy is larger than N bytes (design.md 8.5, "inline(N)"); none when not known.
  std::optional<bool> constBoxedAlternative(ClassDecl* u, const Ty* altTy, const Subst* sp, int depth);
  // The typed union whose alternative's storage member m is, or null.
  static ClassDecl* typedUnionOfAlternative(Decl* m);
  // Whether typed union def (of type cls) keeps any alternative on the heap: then it is neither
  // trivially copyable nor trivially destructible.
  std::optional<bool> boxesAnyAlternative(const Ty* cls, ClassDecl* def);

  std::optional<int64_t> constSizeOf(const Ty* t, int depth);
  // Whether t is an array, or an array of arrays, whose length is not written (`T[]`) or no constant the compiler could
  // evaluate (`i32 cells[slots<T>()]`): it has no size ([expr.sizeof] 1), where `T[0]` has 0.
  bool arrayWithoutLength(const Ty* t);
  // A class's or a closure's layout as the code generator makes it (Codegen/Layout.cpp: buildStruct, alignPadding and
  // fieldsSize; Codegen/Lambdas.cpp: a closure's fields its captures), for sizeof, alignof and offsetof in a constant
  // the front end evaluates without the code generator (a template argument, an array's length, an if constexpr, a
  // requires clause): its vtable pointer, its polymorphic bases first (MSVC's order) and then the others, an empty base
  // without a byte of its own, bit fields in their storage units (MSVC's rules on Windows, SysV's elsewhere), #pragma
  // pack and [[packed]], alignas, [[no_unique_address]] members of empty classes, `when` members, MSVC's push back
  // after a vtable pointer of its own. (Until 2026-11-30 a model of its own without the first four and closures:
  // `Holder<sizeof(Virtual)>` had 4 bytes for the program's 16, silently.) The code generator checks each class and
  // closure whose layout a constant took against its own (frontLayoutsTaken).
  struct ByteLayout
  {
    int64_t size = 1;
    int64_t align = 1;
    int64_t llvmAlign = 1;     // the natural alignment of its LLVM struct type (structFor's llvmAlign)
    int64_t requiredAlign = 1; // MSVC's required alignment, which #pragma pack keeps (__declspec(align), an SSE vector)
    bool polymorphic = false;
    bool empty = false;        // no data, no vtable pointer, every base empty: no byte of its own as a base
    bool overAligned = false;  // aligned to more than its LLVM struct type is
    bool flexible = false;     // a flexible array member last
    std::vector<const Ty*> held;                          // its fields' types (bases, data members): holdsClass's
    std::vector<std::pair<const Decl*, int64_t>> members; // each data member's offset (not a bit field's)
    std::vector<std::pair<const Ty*, int64_t>> bases;     // each base's offset
    std::vector<std::pair<const Ty*, int64_t>> anonymous; // each anonymous struct's or union's offset (its members' own)
  };
  // A type's size and alignments as a field of a layout sees them (codegen's sizeOf, alignOf, llvmAlignOf,
  // requiredAlignment, overAlignedType), and its layout where it is a class or a closure.
  struct FieldBytes
  {
    int64_t size = 0;
    int64_t align = 1;
    int64_t llvmAlign = 1;
    int64_t requiredAlign = 1;
    bool overAligned = false;
    std::shared_ptr<const ByteLayout> layout; // (a class's or a closure's, arrays stripped)
  };
  // (kept for the evaluation, or the outermost sizeof, alignof or offsetof outside one: constLayouts)
  std::shared_ptr<const ByteLayout> byteLayoutOf(const Ty* t, int depth);
  std::optional<FieldBytes> fieldBytes(const Ty* t, int depth);
  std::optional<ByteLayout> classByteLayout(const Ty* t, int depth);
  // Whether an object of type t, as an imported C header writes it, stores C's long double where that is no double
  // (cLongDoubleWider): itself, in an array, or through a typedef or an alias, which scope and locals find where the walk has
  // not.
  bool storesCLongDouble(const Type* t, Scope* scope, const LocalStack* locals, int depth);
  Decl* cLongDoubleMember(ClassDecl* c); // (GlobalScope::cLongDoubleMember)
  std::optional<ByteLayout> closureByteLayout(const Ty* t, int depth);
  // Whether a field of type t (arrays stripped) is of class wanted or holds one in its fields, down (codegen's holdsClass).
  bool layoutHoldsClass(const Ty* t, const Ty* wanted, int depth);
  // Whether the layout of t (one a class's layout measured: GlobalScope::layoutHoldsAny) is that of a class of the declarations
  // given or holds one in its fields, down, and true where that cannot be told (a layout that fails, one too deep).
  bool layoutHoldsAny(const Ty* t, const std::unordered_set<const void*>& classes, int depth);
  // The class a class type names, its definition's (codegen's canonicalClass, its arguments as they are).
  const Ty* layoutClassKey(const Ty* t);
  // A class or closure whose size and alignment (or a data member's offset in it) a constant took from the front end's
  // layout (constSizeOf, constAlignOf, constFieldOffset without the code generator's hooks), for the code generator to
  // check against its own: GlobalScope::takeFrontLayouts.
  void noteFrontLayout(const Ty* t, int64_t size, int64_t align);
  void noteFrontOffset(const Ty* t, const Decl* m, int64_t offset);
  // While the outermost sizeof, alignof or offsetof outside an evaluation runs, the layouts it computes are kept
  // (constLayouts), and dropped with it: a compile server's next build may put another type at the same address.
  struct ByteLayoutScope
  {
    ByteLayoutScope() { ++depth(); }
    ~ByteLayoutScope()
    {
      if (--depth() == 0 && constEvaluating() == 0)
        byteLayouts().clear();
    }
    ByteLayoutScope(const ByteLayoutScope&) = delete;
    ByteLayoutScope& operator=(const ByteLayoutScope&) = delete;

    static int& depth()
    {
      static thread_local int d = 0;
      return d;
    }
  };
  // GlobalScope::hasBaseAtOffset, and the declaration-based facts it rests on (structFor's: a class
  // with a virtual function of its own or a polymorphic base is polymorphic; one with no data member,
  // not polymorphic, and only empty bases is empty).
  bool classHasBaseAtOffset(const Ty* cls, int depth);
  bool classStartsWithBase(const Ty* cls, const Ty* base, int depth);
  bool classDeclaredPolymorphic(const Ty* cls, int depth);
  bool classDeclaredEmpty(const Ty* cls, int depth);
  std::vector<const Ty*> classBasesOf(const Ty* cls, ClassDecl*& def, int depth);

  std::optional<int64_t> constAlignOf(const Ty* t, int depth);
  // Whether the code generator's size or alignment of t lays out a class or a closure (a reference's referent's, an
  // array's element's, a member function pointer's class's): what an evaluation with its hooks collects (measuredLayout).
  bool measuresLayout(const Ty* t);

  // `static_cast<size_t>(value)` with value an enumerator or a constant parameter (a template
  // argument `bits.test<static_cast<size_t>(value)>()`), `(uint8_t)x`: the operand's value
  // converted to the written type.
  // The byte offset of data member m in an object of class t, in a base of it included: the code
  // generator's layout when it lends it (exact), else, where only that one decides (a
  // static_assert), none yet (layoutNeeded), else the ordinary one sizeof computes with.
  std::optional<int64_t> constFieldOffset(const Ty* t, Decl* m, int depth);

  // `&((T*)nullptr)->a.b[2]`, what the parser reads offsetof(T, a.b[2]) as: the member's offset in
  // a T, a number; nullopt for any other operand of `&`.
  std::optional<int64_t> constMemberOffset(Expr* e, const TypeContext& ctx, int depth);

  // A cast's value: a static_cast's, a const_cast's (form Static), a C cast's (form C) or a reinterpret_cast's (form
  // Reinterpret). One that reads a scalar's bytes as another type is no constant (constWhy says so).
  enum class CastForm : uint8_t { Static, C, Reinterpret };
  std::optional<ConstValue> constCastValue(Type* type, Expr* operand, const TypeContext& ctx, int depth, CastForm form = CastForm::Static);
  std::optional<ConstValue> constCastValue(const Ty* t, Expr* operand, const TypeContext& ctx, int depth, CastForm form);
  // The name that operand, a name or the address of one, is where it is cast to a pointer or a reference to a function, or to a pointer to
  // a member function, null for any other cast: a name of functions is the one of that type then ([over.over] 1). address: whether an `&`
  // stands before it.
  static NameExpr* castFunctionName(const Ty* t, Expr* operand, bool& address);

  // Whether this thread's stack has room for more nested evaluation (a megabyte kept spare). Every
  // thread of the front end has the same large stack (host::compilerStack), so the bounds below
  // come first; running out of it anyway is a trip of its own (evaluationTrip), never an answer.
  static bool stackRoomLeft();

  // Evaluations nest: a name's value can need another constant's, a template recursion (`N +
  // Sum<N - 1>::value`, `1 + IndexInTemplateList<T, R...>::value` in a base's argument) once per
  // level, and a call another call. Each name's evaluation starts its expressions' depth afresh; how
  // many names and calls nest is bounded: 1024 and 512 ([implimits]' nested template instantiations
  // and constexpr calls, clang's defaults). Counted as if nothing were cached: a cached answer
  // (CachedEvaluation) keeps how much deeper its computation nested, and an asker it answers nests
  // that much deeper (cachedNestingFits). So what another thread happened to compute first changes
  // no answer (a template recursion 1100 deep compiled or not by the order of the walks, its errors
  // changed with -j; thread C's trial, an error whose instance changed with --jobs). Past a bound, or
  // past the stack's end, the evaluation trips (evaluationTrips, a count that only grows): no answer,
  // and nothing computed while it tripped is cached.
  // A cached computation is computed as if asked from the top (its depth 0), whoever asks it from how
  // deep: a partial specialisation's match asked by a type nested 20 deep picked the primary template
  // (resolveSpecialization's own depth bound), and one cached by a deep asker stayed for every asker.
  // Cached computations nested in one another are counted as names are (levels, 4096), which bounds a
  // recursion through them that no name evaluation is part of.
  static constexpr int maxNestedNames = 1024, maxNestedCalls = 512, maxNestedLevels = 4096;
  static constexpr int maxArrowChain = 256; // operator-> returning a class with an operator-> (clang's -foperator-arrow-depth)
  static constexpr int maxInstanceBases = 1024; // class template instances each other's bases (clang's -ftemplate-depth)
  // Whether base, a direct base of the instance t, is an instance past that many: an error that directBases says, counted in
  // endlessBases (which only grows), as a class with too many bases is (checkOwnBase). Nothing looks into it (checkFinalBases), and
  // the checks of instances end with it (checkClassInstances).
  static bool pastInstanceBases(const Ty* t, const Ty* base);
  static thread_local uint64_t endlessBases;
  static thread_local int nameEvaluations, cachedLevels;
  static thread_local int deepestNames, deepestCalls, deepestLevels; // the most nested so far in the innermost CachedEvaluation
  static thread_local uint64_t evaluationTrips;
  // The trips before the outermost CachedEvaluation, and how many one may have: past them nothing more is computed inside it.
  // Nothing that tripped is kept, so a recursion without an end that names itself twice (`template<i32 N, typename A =
  // typename Both<N - 1>::Type, typename B = typename Both<N - 1>::Type> struct Both;`) tried each of its 2^levels ways.
  static thread_local uint64_t outermostTrips;
  static constexpr uint64_t maxTrips = 256;
  static void evaluationTrip(const char* why);
  static bool enterName(); // ++nameEvaluations; false (a trip) past the bound or the stack
  static bool enterCall(); // ++constCalls(); likewise
  struct NameEvaluation
  {
    NameEvaluation() : ok(enterName()) {}
    ~NameEvaluation() { --nameEvaluations; }

    bool ok;
  };
  struct EvaluationCall
  {
    EvaluationCall() : ok(enterCall()) {}
    ~EvaluationCall() { --constCalls(); }

    bool ok;
  };
  // What is computed once and kept for whoever asks next (a cached answer; the walk of a function's, a class's or a
  // lambda's instance, or of a constant's initializer, which evaluates the constants written in it): its own budget of
  // steps and values and its own const globals' values (constGlobalValues), as if nothing had been evaluated before it.
  // An evaluation that is the first to need it takes as many steps as the next one, so what stops at its budget does not
  // depend on what was evaluated before, or by which thread.
  struct OwnBudget
  {
    OwnBudget() : steps(constSteps()), made(constValuesMade()), globalReads(globalValueReads)
    {
      constSteps() = 0;
      constValuesMade() = 0;
      if (!constGlobalValues().empty()) // (an empty map is no allocation: most computations evaluate no global)
      {
        globals.emplace();
        std::swap(*globals, constGlobalValues());
      }
    }
    ~OwnBudget()
    {
      constSteps() = steps;
      constValuesMade() = made;
      globalValueReads = globalReads; // (its globals are its own: keptCalls)
      if (globals)
        std::swap(*globals, constGlobalValues());
      else
        constGlobalValues().clear();
    }
    OwnBudget(const OwnBudget&) = delete;
    OwnBudget& operator=(const OwnBudget&) = delete;

    uint64_t steps;
    uint64_t made;
    uint64_t globalReads;
    std::optional<std::map<std::pair<Decl*, std::vector<const Ty*>>, ConstValue>> globals; // the asker's, none when it had none
  };
  // Around a walk that is kept for whoever asks next (a function's, a class's or a lambda's instance, a constant's initializer), whoever
  // asks first: an evaluation, whose budget is its own; a static_assert, which leaves a class's size to the code generator; the walk of
  // an expansion's pattern with its packs whole, whose classes are not the program's (TypeTable::patternWhole); or a check of the
  // compiler's own, which looks into none (TypeTable::checkAlone).
  struct KeptWalk
  {
    OwnBudget budget;
    OrdinaryLayout ordinary;
    Restore<bool> whole{TypeTable::patternWhole(), std::exchange(TypeTable::patternWhole(), false)};
    Restore<bool> none{walksNoElement, std::exchange(walksNoElement, false)};
    Restore<bool> check{TypeTable::checkAlone(), std::exchange(TypeTable::checkAlone(), false)};
  };
  // A cached answer's computation (memberConstant, byteLayoutOf, resolveSpecialization,
  // traitValue, declaredTypeOf, variableTemplateValue, an alias template's type): how much deeper it nested (needed),
  // whether it tripped (then it is not cached), whether a recursion inside it was cut through a computation around it
  // (cutFromOutside: then it is not cached either), and its own budget (OwnBudget): an answer,
  // and what it needed, are the same whoever asked first.
  struct CachedEvaluation
  {
    CachedEvaluation()
      : names(nameEvaluations), calls(constCalls()), levels(cachedLevels), outerNames(deepestNames), outerCalls(deepestCalls), outerLevels(deepestLevels),
        outerCut(cycleCutAt), outerLookupCut(lookupCutAt), trips(evaluationTrips)
    {
      cycleCutAt = INT_MAX;
      lookupCutAt = INT_MAX;
      deepestNames = names;
      deepestCalls = calls;
      deepestLevels = ++cachedLevels;
      cutsAt(cachedLevels).evaluation = ++evaluationsBegun;
      if (cachedLevels == 1)
        outermostTrips = evaluationTrips;
      ok = cachedLevels <= maxNestedLevels && evaluationTrips - outermostTrips < maxTrips;
      if (!ok)
        evaluationTrip(levelsTooDeep());
    }
    ~CachedEvaluation()
    {
      cutsAt(cachedLevels).evaluation = 0;
      if (--cachedLevels == 0 && anyUnderWay)
        forgetUnderWay();
      cycleCutAt = std::min(outerCut, cycleCutAt);
      lookupCutAt = std::min(outerLookupCut, lookupCutAt);
      deepestNames = std::max(outerNames, deepestNames);
      deepestCalls = std::max(outerCalls, deepestCalls);
      deepestLevels = std::max(outerLevels, deepestLevels);
    }
    CachedEvaluation(const CachedEvaluation&) = delete;

    Nesting needed() const { return {deepestNames - names, deepestCalls - calls, deepestLevels - levels}; }
    bool tripped() const { return evaluationTrips != trips; }
    // A recursion inside it cut through a computation outside it (a declaration's type, a variable template's value or a
    // requirement in progress around it, or the bound of signature nesting reached from outside): its answer holds for
    // the way this asker came, not for every asker, and kept it would answer by which came first.
    bool cutFromOutside() const { return cycleCutAt <= levels; }
    // The same of what it looks up, where a lookup's guard cut it short (cutLookup). One that began inside it gives every asker the
    // same: `using Type = typename Count<N - 1>::Type;` meets itself wherever a name goes through it. Until 2026-12-30 nothing that
    // asked such a name was kept but the bases of a class.
    bool lookupCutFromOutside() const { return lookupCutAt <= levels; }

    bool ok; // false: past the bound of levels (a trip); compute nothing
    int names;
    int calls;
    int levels;
    int outerNames;
    int outerCalls;
    int outerLevels;
    int outerCut;
    int outerLookupCut;
    uint64_t trips;
    OwnBudget budget;
    CachedEvaluation& operator=(const CachedEvaluation&) = delete;
  };
  // A cached answer whose computation nested `needed` deeper, asked here: false (a trip) when that
  // is past a bound, as computing it here would have been.
  static bool cachedNestingFits(Nesting needed);
  // A Nesting in 32 bits, for a cache kept in a declaration (Decl::typeNeeded): names in 11 bits,
  // calls in 10, levels in 11; none when it does not fit (an answer that needed more levels is not
  // kept, and computed anew is counted as it is).
  static std::optional<uint32_t> packNesting(Nesting n)
  {
    if (n.names < 0 || n.names >= 2048 || n.calls < 0 || n.calls >= 1024 || n.levels < 0 || n.levels >= 2048)
      return std::nullopt;
    return uint32_t(n.names) | uint32_t(n.calls) << 11 | uint32_t(n.levels) << 21;
  }
  static Nesting unpackNesting(uint32_t p) { return {int(p & 2047), int(p >> 11 & 1023), int(p >> 21)}; }
  static const char* levelsTooDeep();
  // Declared types under a substitution (a class template's member alias given its instance's
  // arguments) are not kept in their declaration; within one outermost such computation each one
  // is computed once (`using A2 = P<A1, A1>;` in a class template computed A1 twice per level: time
  // doubling with each alias), and an asker it answers nests as much deeper as it did and reads what it read (a cached
  // answer's computation inside the outermost one, a DeclaredAnswer's, collects them: one made after the entry hears of
  // them only so).
  struct SubstTypeMemo
  {
    struct Entry
    {
      const Ty* type;
      Nesting needed;
      std::vector<CollectedUse> uses;
      bool layout; // it needed a class's layout (layoutNeeded), as each asker it answers does
    };
    std::optional<std::map<std::vector<const void*>, Entry>> types; // made at the first entry (most computations keep none)
    int rootLevel = 0; // the outermost computation's level
    // Kept from this many levels below it: a hit answers as computing it again would (its nesting
    // included), so which are kept changes no answer; shallow ones are rarely asked again (the game:
    // 1.8 million nested computations, a tenth of them asked twice) and cost a key and an entry each.
    static constexpr int fromLevel = 4;
  };
  static thread_local SubstTypeMemo* substTypeMemo; // the outermost computation's, none outside one
  // Declarations whose types this thread is computing, each with its substitution (null for none) and its computation's
  // level; and the lowest level a cycle was cut at inside the current computation.
  struct TypeInProgress
  {
    Decl* decl;
    const Subst* subst;
    int level;
  };
  static thread_local std::vector<TypeInProgress> typesInProgress;
  static thread_local int cycleCutAt;
  // What cuts were made at each level, by a count of this thread's (cutClock): the last one through the evaluation of that level itself,
  // which goes on as long as it does, and the last one through anything else that began there, which may end before it.
  struct CutsAt
  {
    uint64_t evaluation; // the CachedEvaluation of that level that goes on, by a number that no other has (0: none does)
    uint64_t own;
    uint64_t other;
  };
  static constinit thread_local CutsAt cutLevels[maxNestedLevels + 2];
  static constinit thread_local uint64_t cutClock;
  static constinit thread_local uint64_t evaluationsBegun;
  static constinit thread_local bool anyUnderWay; // (AnswersUnderWay)
  static CutsAt& cutsAt(int level) { return cutLevels[std::min(level, maxNestedLevels + 1)]; }
  // What is computed is cut short by something that began at that level, 0 where nobody around it is to keep what it computed.
  static void cutAnswers(int level)
  {
    cycleCutAt = std::min(cycleCutAt, level);
    cutsAt(level).other = ++cutClock;
  }
  // What began at that level, for the same arguments, is asked for again: a cycle, cut there. The base clauses that this thread has begun
  // to read since are on the way round (goRound). (What is cut for another reason, a bound met or a lookup's guard, which
  // knows a declaration alone, not its arguments, tells no cycle.)
  void cutCycle(int level)
  {
    cutAnswers(level);
    goRound(level);
  }
  // The same of what the evaluation of that level computes itself.
  void cutEvaluation(int level)
  {
    cycleCutAt = std::min(cycleCutAt, level);
    cutsAt(level).own = ++cutClock;
    goRound(level);
  }
  // A lookup's guard cuts it short (lookupCuts): what it asks for began at that level, 0 where another thread decides that it is cut.
  static void cutLookup(int level)
  {
    ++lookupCuts;
    lookupCutAt = std::min(lookupCutAt, level);
  }

  // A static member's value for a class instance's arguments, kept: a template recursion asks for
  // the same ones over and over. Only values that were found; while a static_assert is checked, under a key of its own,
  // and not one that needed a class's layout (the code generator's, see exactLayoutOnly).
  struct MemberConstant
  {
    ConstValue value;
    std::vector<CollectedUse> uses; // what computing it read: an asker it answers read it too
    Nesting needed;
  };
  // Such answers by their key (the declaration, then each parameter and its argument), in shards by the key's hash, each
  // read under a shared lock. An answer stays where it is until forgetCachedAnswers drops it, which no resolve runs beside,
  // so its reads are replayed to an asker after the lock is let go; until 2026-12-08 one mutex per cache was held while
  // they were: with a compile server's dependency record, the 4 threads resolving Unreal's BlankProgram (31 s; 14 s
  // without the record) spent 39 s waiting for variableTemplateValues' mutex.
  struct ConstantCache
  {
    struct Shard
    {
      std::shared_mutex mutex;
      std::map<std::vector<const void*>, MemberConstant> answers;
      std::map<std::vector<const void*>, TakenValue> taken; // (never erased: taken)
    };
    Shard shards[64];

    Shard& shardOf(const std::vector<const void*>& key)
    {
      uint64_t h = 0;
      for (const void* p : key)
        h = (h ^ (reinterpret_cast<uintptr_t>(p) >> 4)) * 0x9E3779B97F4A7C15ull;
      return shards[(h >> 58) % std::size(shards)];
    }
    // The answer kept for key (none: not kept).
    const MemberConstant* find(const std::vector<const void*>& key)
    {
      Shard& shard = shardOf(key);
      std::shared_lock lock(shard.mutex);
      auto it = shard.answers.find(key);
      return it == shard.answers.end() ? nullptr : &it->second;
    }
    void keep(std::vector<const void*> key, const ConstValue& value, const std::vector<CollectedUse>& uses, Nesting needed)
    {
      MemberConstant answer{value, uses, needed};
      Shard& shard = shardOf(key);
      std::unique_lock lock(shard.mutex);
      shard.answers.emplace(std::move(key), std::move(answer));
    }
    // key's value as other answers' collections have it: a variable template's, then each parameter and its argument.
    const TakenValue* taken(const std::vector<const void*>& key)
    {
      Shard& shard = shardOf(key);
      {
        std::shared_lock lock(shard.mutex);
        if (auto it = shard.taken.find(key); it != shard.taken.end())
          return &it->second;
      }
      TakenValue value;
      value.source = static_cast<VariableDecl*>(const_cast<void*>(key[0]));
      for (size_t i = 1; i + 1 < key.size(); i += 2)
        value.args.push_back({static_cast<Decl*>(const_cast<void*>(key[i])), static_cast<const Ty*>(key[i + 1])});
      std::unique_lock lock(shard.mutex);
      return &shard.taken.try_emplace(key, std::move(value)).first->second;
    }
  };
  ConstantCache memberConstants;
  std::optional<ConstValue> memberConstant(Decl* d, const TypeContext& ctx, const Subst& classSubst);
  // The value of d, which ctx's code names alone: an enumerator or a static member of a class template under the class's
  // arguments that ctx binds, kept as one named through its class is (memberConstant); any other declaration's as
  // constValueOfDecl has it.
  std::optional<ConstValue> constantNamedAlone(Decl* d, const TypeContext& ctx, int depth);
  // A variable template's value for the arguments it is given, kept as a static member's is (memberConstant), by the
  // specialization they pick and its arguments: Unreal's TModels_V<CInsertable<FArchive&>, T> is asked by the constraint
  // of an operator<< candidate of every insertion of a T, and its own insertion has that candidate.
  ConstantCache variableTemplateValues;
  // A constant function's result for the arguments it is given (constRun), kept: the code that calls it asks again each
  // time it is walked (the checker's walk of a for constexpr's element, code generation's retyping of it, its folds), and
  // LuaBinder's `constexpr i32 kind = luaKind(f.name)` ran six times for each function of each bound class. Kept are the
  // calls that see nothing of their caller but what the key holds: run on no object, every parameter by value, every
  // argument given (a default can be the caller's location), no argument holding one of the evaluation's own objects; a
  // pointer into an array (a string's chars) is keyed by the elements it points into and by which of the arguments share
  // that array. Kept are the runs whose result holds no pointer into an array and none of the evaluation's own objects,
  // that compared no two pointers into arrays (one array the caller's, which the key does not name), read no
  // constCallPlaceRan they had not written and left no reason (constWhy) behind, and that neither tripped nor cut a
  // recursion through a computation outside them; that took nothing of the evaluation around them either: no variable of
  // static storage, const global's value or class layout it keeps (its first read runs the initializer's steps or lays the
  // class out, the next ones take what it kept), no failed statement's place, no memory left allocated (the evaluation's end
  // finds it), and no variable template's value told to the code generator (a hit tells none). The
  // run is the caller's, with its budgets and its nesting; an asker the answer is kept for takes the steps and values it
  // took and nests as much deeper, or runs the call itself where that passes a bound (which then fails or trips there as
  // the run did), and reads what it read (CollectUses) and is left the constCallPlaceRan it left. The key has which of the
  // code generator's hooks are lent (a debug record's, a fold's) and its arithmetic's mode (folding, a required constant),
  // whose layouts and arithmetic are not the checker's, and whether a static_assert or a constexpr variable is checked
  // (exactLayoutOnly: a class's layout left to the code generator); a run that needed such a layout (layoutNeeded) is not
  // kept.
  struct KeptCall
  {
    ConstValue value;
    std::vector<CollectedUse> uses;
    Nesting needed;
    uint64_t steps = 0;
    uint64_t values = 0;
    int8_t placeRan = -1; // the constCallPlaceRan the run left, -1 where it wrote none
  };
  // Kept calls by their key (keptCallKey), in shards by its hash, as ConstantCache's.
  struct CallCache
  {
    struct Hash
    {
      size_t operator()(const std::vector<uint64_t>& key) const
      {
        uint64_t h = 0x9E3779B97F4A7C15ull;
        for (uint64_t w : key)
        {
          h = (h ^ w) * 0xBF58476D1CE4E5B9ull;
          h ^= h >> 31;
        }
        return size_t(h);
      }
    };
    struct Shard
    {
      std::shared_mutex mutex;
      std::unordered_map<std::vector<uint64_t>, KeptCall, Hash> answers;
    };
    Shard shards[64];

    Shard& shardOf(const std::vector<uint64_t>& key) { return shards[(uint64_t(Hash()(key)) >> 58) % std::size(shards)]; }
    // The answer kept for key (none: not kept).
    const KeptCall* find(const std::vector<uint64_t>& key)
    {
      Shard& shard = shardOf(key);
      std::shared_lock lock(shard.mutex);
      auto it = shard.answers.find(key);
      return it == shard.answers.end() ? nullptr : &it->second;
    }
    void keep(std::vector<uint64_t> key, KeptCall answer)
    {
      Shard& shard = shardOf(key);
      std::unique_lock lock(shard.mutex);
      shard.answers.emplace(std::move(key), std::move(answer));
    }
  };
  CallCache keptCalls;
  // The key of a call of f that constRun may keep, false for one it never keeps (above).
  bool keptCallKey(FunctionDecl* f, const std::vector<ConstValue>& args, const TypeContext& fctx, const std::vector<uint8_t>* categories,
                   std::vector<uint64_t>& key);
  bool keptCallKeyOf(const ConstValue& v, std::vector<uint64_t>& key, std::vector<const void*>& arrays, int depth);
  // An answer kept for a call, taken here: its steps, values and nesting counted; false, nothing counted, where they
  // pass a bound (the call is run instead).
  bool keptCallFits(const KeptCall& kept);
  // Whether a call's result may be kept: no pointer into an array, none of the evaluation's own objects.
  static bool keptCallResult(const ConstValue& v, int depth);
  // This thread's comparisons of two pointers into arrays (constPointerArith), writes of constCallPlaceRan, and reads of
  // one it found (constCallPlace's): a run that compared or read is not kept, one that wrote leaves its asker what it left.
  static thread_local uint64_t pointerComparisons;
  static thread_local uint64_t placeRanWrites;
  static thread_local uint64_t placeRanReads;
  // And its places of variables of static storage the evaluation holds (constStaticTargetPlace: a global or a static
  // local, whose first place reads its initializer), its reads of the const globals' values and of the layouts the
  // evaluation keeps (constGlobalValues, a cached computation's own not counted: CachedEvaluation; byteLayouts), the
  // variable template values it told the code generator of (ConstHooks::variable) and its failed statements
  // (constFailedAt): a run that took any is not kept.
  static thread_local uint64_t staticPlaces;
  static thread_local uint64_t globalValueReads;
  static thread_local uint64_t layoutReads;
  static thread_local uint64_t variablesTold;
  static thread_local uint64_t failedStatements;
  // The variable template values this thread is computing, each with its computation's level. One asked again while it is
  // computed has no value there, as clang and g++ have it (a variable read in its own initializer is no constant; Unreal's
  // operator<<(FArchive&, T&), constrained by !TModels_V<CInsertable<FArchive&>, T>, is a candidate of the insertion that
  // value checks, and is none there), and what is computed through that cut is kept by none (cycleCutAt).
  struct ValueInProgress
  {
    const std::vector<const void*>* key;
    int level;
  };
  static thread_local std::vector<ValueInProgress> valuesInProgress;
  static thread_local uint64_t valueCycles; // (how many times one was asked again so)

