// struct Emitter's members: names and IR types: the declarations, part of the struct's body,
// included in it in Codegen/Emitter.hpp; the definitions in EmitterNames.cpp (codegen.cpp split,
// stage 2, 2026-11-05, moved without a change).
    // --- names and types ---

    // GlobalScope::qualifiedName, computed once per declaration: what the IR's names are made of.
    const std::string& qualifiedName(Decl* d);
    // GlobalScope::writtenName: what a message shows, and a text of the program's.
    std::string writtenName(Decl* d) { return global.writtenName(d); }
    // A variable as a message names it: a static member by its class as types print it (`Table<Bag>::count`).
    std::string shownVariable(VariableDecl* v, const Ty* classTy);

    std::string sym(uint32_t s) const { return s == UINT32_MAX ? "?" : std::string(symbols.name(s)); }
    // A type as IR names print it: every class and enum with its full path (and a local class with
    // where it is declared), so that two types never give one name (DebugInfoRenderer::LineInfo
    // and DebugVisualizationRenderer::LineInfo as template arguments made one RbTree<...>::newNode
    // for both). Messages print types short (types.toString).
    std::string irString(const Ty* t) const
    {
      if (debuggerNamesNow) // (a debug name made: FunctionBody::spelledName)
      {
        DebuggerSpelling::Scope scope(&debuggerNames);
        return types.toString(t, &symbols, true);
      }
      return types.toString(t, &symbols, true);
    }

    // The variable whose initializer is being emitted (a global's or static member's in its
    // startup function, a default member initializer in a constructor), or null: names written
    // in it are typed from its declaration (the class's member aliases are in scope there), not
    // from the function that happens to be emitted (none, for a startup function).
    Decl* initializerOf = nullptr;
    // The `m.initializer` whose member's default member initializer is being emitted alone, with no
    // object (design.md 8.3), and that member: `this` in it is an error. Null otherwise.
    Node* initializerAloneAt = nullptr;
    Decl* initializerAloneOf = nullptr;
    // The closure of the lambda whose body is being emitted, the function that stands for the generic lambda's instance that it
    // is or is in (contextOfLambda), or null: names written in the body are typed from it (the lambda's template parameters, the
    // aliases and classes its body declares), not from the function that happens to emit it (a generic lambda's is the one
    // calling it).
    Decl* lambdaContext = nullptr;
    Decl* contextOfLambda(LambdaExpr* l)
    {
      Decl* instance = l->instanceFunction;
      if (!instance)
        return l->closure;
      // (one in a loop's body there: the function that stands for the instance is of none of the loop's elements)
      return instance->elementMark == l->closure->elementMark ? instance : global.contextOfCopy(l, instance);
    }
    Decl* typingContext() const { return initializerOf ? initializerOf : lambdaContext ? lambdaContext : static_cast<Decl*>(currentFunction); }

    // A variable's or an enumeration's name in the IR: its path with a specialisation's arguments (withSpecialisationArgs), or, for an
    // enumeration that a function declares and for a member of such a one or of a local class, that type as types print it, its
    // function and its number in it: two functions' `enum class Mode` are two enumerations.
    std::string symbolName(Decl* d);
    // The name of a function's constant that code outside the function reads (globalAddress): `first::at@6c1f0e2a_0`.
    std::string localName(const VariableDecl* v);

    // A class declared in a function body, or a member of one: the main pass does not reach its
    // member functions (they are emitted when used), and its name alone is not unique.
    static bool declaredInFunction(const Decl* d);
    std::string newTemp() { return "%t" + std::to_string(temp++); }
    std::string newLabel(const char* hint) { return std::string(hint) + std::to_string(label++); }

    static bool isClass(const Ty* t) { return t && t->kind == TyKind::Class; }

    const Ty* declType(Decl* d) { return currentArgs ? global.typeOfDeclIn(d, *currentArgs) : global.typeOfDecl(d); }

    const Ty* classKey(const Ty* t) { return types.unqualified(types.stripRef(t)); }
    // The IR type of a pointer to a data member, the member's offset in its class: an i32 in MSVC's
    // ABI (4 bytes, as MSVC and clang for Windows have it), an i64 in Itanium's (the resolver's
    // constSizeOf says the same: GlobalScope::setMsvcAbi). Null is -1 in both.
    std::string memberOffsetType() const { return sh.target.msvc() ? "i32" : "i64"; }

    std::string llType(const Ty* t, Node* at = nullptr);

    const Ty* enumUnderlying(const Ty* t);
    const Ty* enumUnderlying(Decl* d); // (one that is no instance's)

    // Zeroes an object of type t at addr (value initialization): a struct or an array by zeroBytes,
    // anything else with a store. The instruction selector splits `store [1048576 x i8] zeroinitializer`
    // into a node per element and crashed on a member `char buffer[1 << 20]` (BufferedReadStream).
    void storeZero(const Ty* t, const std::string& addr, Node* at);
    // Zeroes size bytes at addr: a memset, or in an unoptimized build up to 32 bytes with stores of integers, as
    // LLVM's -O0 instruction selector makes a call of every memset, however small.
    void zeroBytes(const std::string& addr, uint64_t size);

    // A pointer to a data member (not to a member function), whose null is -1, not zero bytes.
    bool isDataMemberPointer(const Ty* t);
    // Whether an object of type t holds a pointer to a data member that its zero-initialization makes null: itself, an
    // element, a base's or a member's, a union's first member's. Then its zero is no zero bytes.
    bool holdsDataMemberPointer(const Ty* t, Node* at);
    std::unordered_map<const Ty*, bool> dataMemberPointerHolders; // this emitter's answers
    // The parts of class t that its zero-initialization makes: its fields' types in its layout's order (nullptr for an
    // empty base's), or a union's first member's type alone.
    std::vector<const Ty*> zeroedParts(const Ty* t, Node* at);
    // Stores -1 into each pointer to a data member in the object of type t at addr, whose other bytes are zero.
    void storeNullMemberPointers(const Ty* t, const std::string& addr, Node* at);

    // Copies the bytes of an object of type t from src to dst: a struct or an array with a memcpy of
    // its size, anything else with a load and a store. A struct loaded as one value crashed the
    // instruction selector as storeZero's did (minizip's `*zi = ziinit;`, a struct holding a 64 KB
    // buffer). src and dst are the same object or apart (`*p = *p`), as memcpy allows. The size is a number,
    // not the constant expression `getelementptr (T, ptr null, i32 1)`: LLVM's -O0 instruction selector copies
    // up to 32 bytes with moves where it is one, and calls memcpy for any other.
    void copyBytes(const std::string& dst, const std::string& src, const Ty* t, Node* at);

