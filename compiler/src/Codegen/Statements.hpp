// struct Emitter's members: local variables and statements: the declarations, part of the struct's
// body, included in it in Codegen/Emitter.hpp; the definitions in Statements.cpp (codegen.cpp
// split, stage 2, 2026-11-05, moved without a change).
    // A static local: `static T x` or `thread_local T x` in a function body (staticLocal).
    static bool isStaticLocal(const VariableDecl* v);

    // A parameter, or a variable of a function body that lives in its frame (not static, extern or
    // thread_local), which only its function's own code reaches.
    static bool isAutomaticLocal(const Decl* d);

    // The error for a parameter or automatic local of another function than the one emitted (a
    // member function of a local class, or a lambda, naming one it cannot reach): `value, a local of
    // counted, is used outside its function...`; notConstant when it is const, but its value no
    // constant (a constant of it is constant data, which every function reads alike).
    [[noreturn]] void refuseOutsideItsFunction(Decl* d, Node* at, bool notConstant = false);

    // What the bodies nested in a body name (its lambdas', its local classes' member functions':
    // code that other emissions than the body's may write), and the variables declared in the body
    // itself, outside those.
    struct NestedNames
    {
      std::unordered_set<const Decl*> named;
      std::unordered_set<const Decl*> direct;
    };
    std::unordered_map<const Node*, NestedNames> nestedNamesByBody; // (emitFunction clears it: nodes go between builds)
    const NestedNames& nestedNamesOf(Node* body);

    // The function a static local is written in, when the variable is named after that function alone:
    // a function no template makes or holds, the variable declared in its own body (not in a lambda's,
    // whose operator names it). Null for any other. A copy of such a function is the function (the
    // checker types an `auto` one's body in a copy, whose lambdas its callers get: `auto g = make();`).
    FunctionDecl* plainWriter(VariableDecl* v);

    // A local's type: its declaration's, or for `auto` its initializer's.
    const Ty* localType(VariableDecl* v);

    // A static local's storage, named after the function it belongs to (an IR name, `@"..."`) and
    // numbered in that function (VariableDecl::number): the same name in every run, wherever the function is written.
    std::string staticLocalName(const std::string& function, VariableDecl* v);

    // The definition of a static local that code other emissions write names too (staticLocal's
    // shared): linkonce_odr in a comdat of its own, every module naming it carrying this text, and the
    // link keeping one object.
    std::string sharedStaticText(const std::string& name, VariableDecl* v, const Ty* t, uint64_t alignment);

    // A shared static local's definition in this module, belonging to the function being emitted (its
    // own static, or a copy of another's it names): once per function and module, and a build of one
    // module has it once.
    void addSharedStatic(const std::string& name, const std::string& text);

    // A static local named by code its function's emission does not write (a lambda's call operator,
    // which a generic lambda's first caller emits; a local class's member function): the storage its
    // function defines shared (staticLocal), with a copy of the definition in this module. Before the
    // function is emitted, a plain function's (plainWriter) has the name and the definition that
    // function will give it; another's is not known yet.
    std::string staticLocalElsewhere(VariableDecl* v, Node* at);

    // A const static local's initializer as a constant of type t, lowered as globalForOnce lowers a
    // global's (a scalar folded, a string literal, an object or array the interpreter computes), or
    // nothing (it is built on the first pass).
    std::optional<std::string> staticConstant(VariableDecl* v, const Ty* t);

    // `static T x = ...;` inside a function: a global of the program (in the module of the function),
    // constructed on the first pass through the declaration, never destroyed. Not thread-safe yet.
    // `thread_local T x;` (static or not): one per thread, the guard too, so each thread builds its
    // own on its first pass (destroyed at no thread's exit yet). One that code in a lambda or a local
    // class of the body names is shared: that code's operator or member function may be emitted
    // elsewhere (a generic lambda's by its first caller, before or after the function, in another
    // module or piece), which names it too (staticLocalElsewhere); the guard stays the function's.
    void staticLocal(VariableDecl* v, const Ty* t);

    // Variable v of class or array type t initialised from init at slot, a temporary that a reference member
    // binds in its brace lists kept as long as v ([class.temporary] 6: `Holder h{T(1)}`, `= {...}`,
    // nested, `= Holder{...}`: extendedElementsOf): a local's destroyed when v's scope ends, after v;
    // one of a variable of static storage (staticName: v's global) an object of static storage of its
    // own (staticTemporary).
    // An array's initialization takes arrayContext (its caller's: a local's `T a[2]{...}` is direct).
    void initializeExtending(const std::string& slot, const Ty* t, VariableDecl* v, Expr* init, const std::string& staticName, bool threadLocal,
                             ConversionContext arrayContext = ConversionContext::Unknown);
    // The elements of init's brace lists whose temporaries a reference member binds and that live as
    // long as the object of class cls init initializes ([class.temporary] 6): its own list's
    // (`Holder h{T(1)}`, `= {...}`), or those of a list naming cls, an aggregate (`Holder h =
    // Holder{T(1)}`, `auto h = Holder{...}`, a reference's `const Holder& r = Holder{T(1)}`: the
    // prvalue initializes the object itself, [dcl.init.general] 17.6.1); a nested list and its
    // elements too (`Holder h{{1, 2}}`: the list a reference member binds), never those of a list
    // inside an element (a call's argument `f(Holder{T(2)})`, whose temporary dies with the
    // statement); those of both branches of a `?:` that makes the object. Empty for any other initializer.
    std::vector<const Expr*> extendedElementsOf(Expr* init, const Ty* cls, Node* at);
    // The temporary object that init, a reference's initializer or a range-for's range, makes or names a part of
    // (`Lists{...}`, `Lists{...}.names`), where it holds InitializerLists, whose arrays then live as long as it does
    // (extendingObject); null for any other.
    const Expr* boundObjectWithLists(Expr* init, Node* at);
    // A variable's object at slot, of a class or an array, by its default construction, as initializeExtending: an
    // InitializerList that a default member initializer makes keeps its array.
    void defaultConstructVariable(const std::string& slot, const Ty* t, Node* at, const std::string& staticName, bool threadLocal);
    // While an object is initialised from a list whose elements' temporaries live as long as it
    // (extendedElementsOf): those elements (extendingElements), and how such a temporary of static
    // storage is named (staticName's ".temp<n>", n from count on, thread_local for one per thread:
    // staticTemporary); what was there before back at the end. keepInScope moves the temporaries a
    // local's initializer made that live as long as it from the statement's to the scope's, where
    // they are destroyed after whatever is pushed there next (the object itself). object: the address of the object where
    // InitializerLists are among its parts (holdsList, extendingParts), else empty.
    struct ExtendingScope
    {
      ExtendingScope(Emitter& e, const std::vector<const Expr*>& elements, const std::string& staticName, bool threadLocal, uint32_t count,
                     const std::string& object = std::string());
      ~ExtendingScope();
      void keepInScope();

      Emitter& e;
      const std::vector<const Expr*>* outerElements;
      std::vector<std::string> outerExtended;
      std::string outerStatic;
      bool outerThreadLocal;
      uint32_t outerCount;
      std::set<std::string> outerParts;
      const Expr* outerObject;
    };
    // part is a part of the object at whole: of what a variable's initializer builds, where that is one (extendingParts).
    void partOf(const std::string& part, const std::string& whole)
    {
      if (!extendingParts.empty() && extendingParts.count(whole))
        extendingParts.insert(part);
    }
    // The temporary of static storage at addr that a static's or thread_local's initializer built: destroyed after the
    // variable (staticTemporaries), or by an exception that leaves the initializer, which the next pass runs anew.
    void keepStaticTemporary(const std::string& addr, const Ty* type, Node* at);
    // An object of static storage for a temporary that a reference of static storage keeps
    // (extendingStatic's name and a number), zero-initialised, never destroyed.
    std::string staticTemporary(const Ty* type, Node* at);
    // The address a reference of static storage (a global, a static member, a static local; name
    // its global) is bound to, the initialization emitted, as a local's reference binds: a base's
    // part, a conversion operator's lvalue, or a temporary of static storage of its own, which
    // lives as long as the reference ([class.temporary] 6) and is never destroyed.
    std::string staticReferenceTarget(VariableDecl* v, const std::string& name, const Ty* t, Expr* init, Node* at, bool perThread);
    // The one value a reference's `(expr)` or `{expr}` initializer binds, as `= expr` does; refTy is
    // the reference's type (a reference to an array keeps `{9}`, its array's first element).
    Expr* referenceInitializer(VariableDecl* v, Expr* init, const Ty* refTy);
    // The temporary of class type a reference bound to a subobject of it keeps alive
    // ([class.temporary] 6): what `make().inner`, `make().items[1]` and
    // `static_cast<const T&>(make().t)` designate a part of, through `.`, a built-in subscript of an
    // array and a cast to a reference; null for an initializer that is no such part.
    Expr* temporaryOfSubobject(Expr* init);
    // The operand of a cast to a reference that makes a temporary of it (ReferenceCast::Constructs), else null.
    Expr* castIntoTemporary(Expr* e);
    // The object that init designates, or a part of it (part) through those; no temporary where it is an lvalue.
    Expr* designatedObject(Expr* init, bool& part);
    // The temporaries that a reference bound to init keeps alive: temporaryOfSubobject's, and where a conditional gives the object,
    // those of its operands, of which one is made (`first ? make().inner : other().inner`).
    std::vector<const Expr*> temporariesOfSubobject(Expr* init);
    void temporariesOfSubobject(Expr* init, std::vector<const Expr*>& objects);
    // The operand of e where e is a cast to a reference (`static_cast<const T&>(x)`, a const_cast, `(const T&)x`); else null.
    static Expr* referenceCastOperand(Expr* e);
    // Whether the cast to a reference names its operand's object, as it is or as its base part; no conversion of it.
    bool castNamesOperand(Expr* cast, Expr* operand);

    // `auto [a, b] = e;` binding tuple-like: after the object, the hidden variables `auto&& a =
    // get<0>(e)` and so on that the bindings' names name (the resolver's tupleBindings).
    void declareTupleBindings(VariableDecl* v);
    // --debug-info: a structured binding of a class's member or an array's element, which is no
    // local of its own (its uses read the hidden object's member): a variable at that member's
    // offset in the hidden object, as clang describes one. Not a bit-field's or a reference member's.
    void debugAggregateBindings(VariableDecl* v);

    // given: the variable's initializer where the code has none written (a range-for's variable: declareLoopVariable).
    void declareLocal(VariableDecl* v, Expr* given = nullptr);

    // --debug-info: the instructions from here on are at the line `at` starts on (debugLines makes
    // the marker their location): a statement's, a loop's step or condition emitted after its body.
    // Not in a body inlined into its caller: those instructions are the call's. With variables
    // (Shared::fullDebugInfo) the marker names the lexical block too, `  ;@LINE:BLOCK`.
    void debugLine(Node* at);

    // The same at the line of a token, a block's closing brace.
    void debugLineAt(uint32_t token);

    // --debug-info with variables: a block statement's lexical block (not the function's body, whose
    // variables are the function's own, as clang's), which the variables declared in it belong to; the
    // previous block again when it ends (debugLine names it at the next statement).
    uint32_t openDebugBlock(Node* at);

    void statement(Stmt* s);
    // A run-time if and the plain ifs of its `else if` chain, without a recursion per link.
    void ifChain(IfStmt* first);
    // The branch an if constexpr takes, when its condition is decided (the resolver's, or evaluated here); none
    // for a run-time if, or a condition that is no constant expression.
    std::optional<bool> constexprTaken(IfStmt* i);
    // The end of a loop's body, back to condLabel. A variable its condition declared (declares)
    // ends here each time; one with a destructor also at falseLabel, the way out when the condition
    // is false, which goes on to endLabel. The scope of such a variable closes here.
    void endIteration(bool declares, size_t outside, const std::string& condLabel, const std::string& falseLabel, const std::string& endLabel);

    // Finds a zero-argument member function by name (searching bases), with the class it lives in,
    // for an object of classTy (a const one: its const overload).
    FunctionDecl* findMember(const Ty* classTy, const std::string& name, Node* at, const Ty** foundIn);

    // A range whose begin()/end() return iterator objects: `it != end`, `*it` and `++it` go through
    // the iterator class's operators or the free ones that take it. Both iterators live in the loop's scope (already open).
    void iteratorLoop(RangeForStmt* f, Value begin, Value end);

    // A range-for's variable v, each iteration's: `T v = *__begin;` ([stmt.ranged] 1), __begin being the iterator of type
    // iteratorTy at iterator (a pointer's slot, or an object of a class). A temporary that v refers to lives in the
    // iteration's scope, already open; the initializer's others are destroyed before the body.
    void declareLoopVariable(VariableDecl* v, const std::string& iterator, const Ty* iteratorTy, Node* at);
    // The function that `*__begin` or `++__begin` of a range-for calls for an iterator of a class ([stmt.ranged] 1), an
    // lvalue: the class's own operator or a base's, or a free one ([over.match.oper] 3), a hidden friend among them. in is
    // the class of a member, or the one that a friend is written in; args are the call's template arguments, the class's
    // first.
    struct IteratorOperator
    {
      FunctionDecl* function = nullptr;
      const Ty* in = nullptr;
      TemplateArgs args;
      bool isMember = false;
    };
    IteratorOperator iteratorOperator(P op, const Ty* iterator, Node* at);
    // The call of it for the iterator at that place.
    Value callIteratorOperator(P op, const std::string& iterator, const Ty* iteratorTy, Node* at);
    // The type of `*__begin`: a pointer's pointee as an lvalue, else the result of the operator* that it calls.
    const Ty* elementTypeOf(const Ty* iterator, Node* at);
    // Whether an element of elementTy is an lvalue of the loop variable's own type vt, which a reference refers to and a
    // value copies, by no constructor that takes it better (constructorTakesObject); or an owner that vt reads
    // (elementIsOwnerRead).
    bool elementIsOfVariable(const Ty* elementTy, const Ty* vt, Node* at);
    // Whether a loop variable of type vt, a non-const lvalue reference, binds an object that an element of elementTy names:
    // the element, its base's part, or the lvalue that a conversion function of it gives.
    bool variableRefersToElement(const Ty* elementTy, const Ty* vt, Node* at);

