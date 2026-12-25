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

    // The static locals that the bodies nested in a body name (its lambdas', its local classes' member
    // functions': code that other emissions than the body's may write), each as the one variable it is
    // (GlobalScope::sharedLocalOf), and the variables declared in the body itself, outside those.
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

    // Variable v of class, closure or array type t initialised from init at slot, the temporaries that references in it are bound to
    // kept as long as v ([class.temporary] 6: `Holder h{T(1)}`, `Outer o{{T(1)}, 4}`, `auto f = [h = Holder{T(1)}] {...}`): a
    // local's destroyed when v's scope ends, after v; one of a variable of static storage (staticName: v's global) an object of
    // static storage of its own (staticTemporary).
    // context: as v is written, `T x{...}` direct, `T x = ...` a copy-initialization (initializationContext).
    void initializeExtending(const std::string& slot, const Ty* t, VariableDecl* v, Expr* init, const std::string& staticName, bool threadLocal,
                             ConversionContext context);
    // A variable's object at slot, of a class or an array, by its default construction, as initializeExtending: an
    // InitializerList that a default member initializer makes keeps its array.
    void defaultConstructVariable(const std::string& slot, const Ty* t, Node* at, const std::string& staticName, bool threadLocal);
    // While a variable's initializer is emitted: object, the variable's address, starts the objects that live as long as it
    // (extendingParts), none for a reference, whose binding starts them (referenceTarget's kept); staticName names the variable
    // where it is of static storage. What was there before is back at the end. keepInScope moves the temporaries so kept from the
    // statement's to the scope's, where they are destroyed after whatever is pushed there next (the variable itself), the last made
    // first.
    struct ExtendingScope
    {
      explicit ExtendingScope(Emitter& e, const std::string& object = std::string(), const std::string& staticName = std::string(), bool threadLocal = false);
      ~ExtendingScope();
      ExtendingScope(const ExtendingScope&) = delete;
      ExtendingScope& operator=(const ExtendingScope&) = delete;
      void keepInScope();

      Emitter& e;
      std::set<std::string> outerParts;
      std::vector<const Expr*> outerObjects;
      std::vector<std::string> outerTemporaries;
      std::string outerStatic;
      bool outerThreadLocal;
      uint32_t outerCount;
      bool outerInConstructor;
    };
    // The place of a temporary of type t that a reference is bound to: a slot of the function, of static storage where it is kept
    // as long as a variable of static storage (extendingStatic). kept: it lives as long as the variable being initialized, and so
    // does what the references in it are bound to (extendingParts).
    std::string temporarySlot(const Ty* t, bool kept, Node* at);
    // That temporary is whole: destroyed with the statement, or, kept, after the variable.
    void ownTemporary(const std::string& slot, const Ty* t, bool kept, Node* at);
    // part is a part of the object at whole: it lives as long as the variable where the object does (extendingParts).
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
    // The address that a reference of static storage (a global, a static member, a static local; name its global) is bound to, the
    // initialization emitted, as a local's is bound (referenceTarget): a temporary is of static storage, destroyed at the exit.
    std::string staticReferenceTarget(VariableDecl* v, const std::string& name, const Ty* t, Expr* init, Node* at, bool perThread);
    // Whether v, a reference whose initializer is written and which init is bound to (referenceInitializer), is
    // direct-initialized: `T& r{x}`, `T& r(x)`.
    static bool initializesDirectly(const VariableDecl* v, const Expr* written, const Expr* init);
    // The one value a reference's `(expr)` or `{expr}` initializer binds, as `= expr` does; refTy is the reference's type (one
    // to a class or an array keeps a list that makes a temporary, boundListElement).
    Expr* referenceInitializer(VariableDecl* v, Expr* init, const Ty* refTy);
    // The same of the initializer without its type, `(expr)`'s expr, `{expr}`.
    Expr* boundInitializer(Expr* init, const Ty* refTy, Node* at);
    // Initializes the variable v, of the type t (no reference), at addr from init, v's own initializer or the one that an instance has
    // for it: `= x` and `= {x}` copy-initialize it, `{x}` and `(x)` initialize it directly.
    void initializeVariable(const std::string& addr, const Ty* t, const VariableDecl* v, Expr* init, Node* at);
    // What a reference of type refTy is bound to where init is a list of one element: that element, an object of the class it
    // refers to or of one derived from it, an array of its type, the value where it refers to neither ([dcl.init.list] 3.9);
    // else init, a list that makes a temporary (3.10) or no list at all.
    Expr* boundListElement(Expr* init, const Ty* refTy, Node* at);
    // Fails where a reference of type refTy is not to be bound to what init gives, or a cast to the reference type to name it
    // (GlobalScope::bindingFault, castFault; the checker says so first where it knows both types). what: the reference, for the error.
    void requireBinding(const Ty* refTy, Expr* init, bool direct, const std::string& what, Node* at, const Expr* cast = nullptr);
    // What a reference of type refTy that init initializes is bound to ([dcl.init.ref] 5): its address, the initialization emitted;
    // the object that init names or its base's part, what a conversion function of its class refers to, or a temporary, which init
    // makes (`make()`, `make().name`), a list initializes or a constructor converts. direct: `T& r(x)`, `T& r{x}`, a constructor's
    // initializer. kept: the reference lives as long as the variable being initialized (it is that variable or a part of an object
    // that does, extendingParts), and so does the temporary ([class.temporary] 6). whose: what the reference is, for an error
    // ("variable", "member").
    std::string referenceTarget(const Ty* refTy, Expr* init, bool direct, bool kept, Node* at, const char* whose);
    // The expressions that make the temporary which a reference bound to init is bound to, or to a part of: init itself, or what it
    // names a part of through `.member`, a subscript of an array, `.*`, a cast to a reference, a comma, the operands of a
    // conditional that names one of them ([class.temporary] 6); and those casts, which may make a temporary themselves.
    std::vector<const Expr*> boundObjects(Expr* init);
    // e, one of extendingObjects that makes an object: emitted into a temporary that is kept (temporarySlot); none for another.
    std::optional<Value> extendedTemporary(Expr* e);
    // The address of what e names, for a reference bound to it: kept, a temporary that it names a part of lives as long.
    std::string boundPlace(Expr* e, bool kept);
    // The operand of e where e is a cast to a reference (`static_cast<const T&>(x)`, `(const T&)x`, castByName's); else null.
    static Expr* referenceCastOperand(Expr* e);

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
    // (GlobalScope::elementIsOwnerRead).
    bool elementIsOfVariable(const Ty* elementTy, const Ty* vt, Node* at);
    // Whether a loop variable of type vt, a non-const lvalue reference, binds an object that an element of elementTy names:
    // the element, its base's part, or the lvalue that a conversion function of it gives.
    bool variableRefersToElement(const Ty* elementTy, const Ty* vt, Node* at);

