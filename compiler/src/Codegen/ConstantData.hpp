// struct Emitter's members: constant data and globals: the declarations, part of the struct's body,
// included in it in Codegen/Emitter.hpp; the definitions in ConstantData.cpp (codegen.cpp split,
// stage 2, 2026-11-05, moved without a change).
    // --- constant data (design.md, "Compile-time evaluation: one interpreter", step 4b) ---

    static bool zeroText(const std::string& s) { return s == "0" || s == "false" || s == "null" || s == "zeroinitializer" || s == "0x0000000000000000"; }

    // The data members of class c as the interpreter's Object parts list them (after the bases).
    static std::vector<Decl*> valueMembers(ClassDecl* c);

    // The members whose values the interpreter's Object parts are, after the bases, in declaration
    // order (GlobalScope::Impl::constLayoutOf): the data members and the anonymous struct and union
    // members, one part each (the anonymous class's object).
    static std::vector<Decl*> partMembers(ClassDecl* c);

    // The field of member m (a data member, or an anonymous member: info.anonymous) in t's layout.
    static bool partField(const StructInfo& info, Decl* m, uint32_t& index);

    // The offset of field index in info's layout: the fields before it, each at its alignment (an
    // empty base none), as LLVM lays the struct out.
    uint64_t fieldStart(StructInfo& info, uint32_t index, Node* at);

    // The LLVM constant value v of type t is (a global's initializer, ConstValue's contract in
    // consteval.hpp), or nothing when a part is none the IR can hold here: a polymorphic class, a
    // class with a reference member, a member pointer, a union member whose bytes the compiler does
    // not know (an address), a part of a kind its type cannot take. Then the global is built at
    // startup, as before.
    std::optional<std::string> constantText(const ConstValue& v, const Ty* t, Node* at, int depth = 0);

    std::optional<std::string> classConstant(const ConstValue& v, const Ty* t, Node* at, int depth);
    // A closure of the type t as constant data: what it holds, in its fields' order. Its call operator is the caller's to make.
    std::optional<std::string> closureConstant(const ConstValue& v, const Ty* t, Node* at);

    // The zero of type t as static storage holds it before any initialization: zeroinitializer, but -1 at each pointer
    // to a data member it holds (holdsDataMemberPointer), as C++'s zero-initialization makes it null.
    std::string zeroImage(const Ty* t, Node* at);

    // A union's value as its storage, the integers Layout.cpp gives it (`{ [2 x i32] }`): its active
    // member's bytes (constantBytes), little-endian, the rest zero; none active, its zero (its first member's).
    std::optional<std::string> unionConstant(const ConstValue& v, const Ty* t, StructInfo& info, Node* at, int depth);

    // Writes the bytes of value v of type t at offset into out, as codegen lays t out (static
    // storage: what is not written stays zero, -1 at a pointer to a data member): integers, enums,
    // floats, a null pointer or member pointer, arrays, classes without a vtable pointer (bit fields
    // in their units), a union's active member. False where a part's bytes are none the compiler
    // knows: an address, a reference, a vtable pointer.
    bool constantBytes(const ConstValue& v, const Ty* t, std::vector<uint8_t>& out, uint64_t offset, Node* at, int depth);

    // The bytes zero-initialization gives the pointers to data members that type t holds at offset (holdsDataMemberPointer):
    // all ones, -1, their null, where storeZero stores it; the rest is left as it is. Until 2026-12-01 a union holding one
    // (`union { Data d; i64 n; }`) was built at startup when initialized, and zero, the first member's offset, when not.
    bool nullMemberPointerBytes(const Ty* t, std::vector<uint8_t>& out, uint64_t offset, Node* at);

    // A Pointer value: into an array the evaluation made (a string literal's chars, a brace list's
    // elements), which becomes a constant (one object per contents in the program, as a string
    // literal is: constantName), and the element's address.
    std::optional<std::string> evaluatedArrayElement(const ConstValue& v, const Ty* pointerTy, Node* at, int depth);

    // An Address value: a function, or a global (a part of its value along the path).
    std::optional<std::string> addressConstant(const ConstTarget& target, Node* at);

    // The integer a pointer global's initializer casts to the pointer (`reinterpret_cast<T*>(254)`,
    // `(void*)(long long)-1`), as the cast converts it; nothing for any other initializer.
    std::optional<int64_t> integerAddress(Expr* value);

    // A class (or an array of them) with a mutable member: no constant memory for a const global.
    bool hasMutableMember(const Ty* t, Node* at, int depth = 0);

    // A global's initializer as constant data: the value the interpreter computes for it as type t,
    // lowered (constantText), or nothing (it is built at startup). evaluated: whether the
    // interpreter computed the value (nothing then means no LLVM constant expresses it yet).
    // layoutFailedOut: whether a layout the evaluation measured failed, which reported itself (foldHooks).
    std::optional<std::string> constantData(const Ty* t, Expr* value, VariableDecl* def, const TemplateArgs& args, Node* at, bool* evaluated = nullptr,
                                            bool* layoutFailedOut = nullptr);
    // What a reference of static storage initialized by value holds when that is an object of static
    // storage the interpreter can name: its address, as an LLVM constant.
    std::optional<std::string> referenceConstant(const Ty* t, Expr* value, VariableDecl* def, const TemplateArgs& args, Node* at);
    // The x of a cast to a reference that reads x's bytes as another type (`reinterpret_cast<T&>(x)`, `(T&)x` where that is
    // what it is: referenceCast), nothing for any other expression.
    Expr* reinterpretedObject(Expr* e);
    // Whether the reference of type t that def is, initialized with value, keeps a temporary of the type it refers to (as
    // staticReferenceTarget makes one: no object that value names, no base class's part, nothing an operator gives).
    bool keepsTemporary(const Ty* t, Expr* value, VariableDecl* def, Node* at);
    // Why constantData's evaluation gave no value (the interpreter's reason, maybe none): said by
    // the error for a constexpr variable that is no constant.
    std::string notConstantWhy;
    // constantText met an object with vtable pointers, which no constant of a shared text can name
    // (the vtables are their module's): its global is built first of all, see globalForOnce.
    bool constantHasVptr = false;

    std::map<std::pair<Decl*, const Ty*>, std::string> globalCache; // globalFor's answers this emitter had
    // How many globals of templates' instances, one inside the other, are being defined (globalForOnce, variableInstanceGlobal).
    static inline thread_local int nestedInstanceGlobals = 0;
    static constexpr int maxNestedInstanceGlobals = 1024;
    struct InstanceNesting
    {
      explicit InstanceNesting(bool counts) : counted(counts), tooDeep(counts && nestedInstanceGlobals >= maxNestedInstanceGlobals)
      {
        nestedInstanceGlobals += counted;
      }
      ~InstanceNesting() { nestedInstanceGlobals -= counted; }
      InstanceNesting(const InstanceNesting&) = delete;
      InstanceNesting& operator=(const InstanceNesting&) = delete;

      bool counted;
      bool tooDeep;
    };
    // A global's initializer evaluated before globalFor takes the shared lock (preEvaluateGlobal): the
    // values globalForOnce would compute, so that the evaluator, nearly all of a global's definition,
    // runs while the other emitters go on (it held the lock 6 of codegen's 9 s). Taken only for the
    // same initializer and type; unused, what the evaluation noted is taken back.
    struct PreEvaluated
    {
      Expr* value = nullptr; // the initializer
      const Ty* type = nullptr;
      bool folded = false; // foldConst's value, as globalForOnce takes it
      std::optional<ConstValue> scalar;
      bool evaluated = false; // the object's value (constantData)
      std::optional<ConstValue> data;
      // The data's constant text, made before the lock too where it is numbers alone (pureData): the
      // game's 65,536-entry tables (Tile::waterEffectTints, 8.7 MB of text each) were written under the
      // shared lock, every emitter's first uses of globals waiting).
      std::optional<std::string> text;
      std::string why; // the interpreter's reason when data is none
      bool used = false;
      // The errors the evaluation recorded (a layout it asked for failed: the evaluator's hook
      // catches the throw, the error stays): reported when globalForOnce takes a value, as if it
      // had evaluated it there, else dropped with the values.
      std::vector<std::string> errors;
      // One of namedPre's, evaluated before another global's lock: what its evaluation noted, kept here, not in the emitter's
      // lists, and added to them when globalForOnce takes the values, where its evaluation under the lock notes them.
      bool captured = false;
      std::vector<const void*> inlined, ran;
      std::vector<const Ty*> layouts, measured;
      std::vector<std::pair<const ParsedFile*, uint32_t>> positions;
    };
    PreEvaluated* preEvaluated = nullptr;
    // globalForOnce takes a pre-evaluated value: the evaluation's errors are its now.
    void takePreEvaluated(PreEvaluated& pre);

    // The values globalForOnce computes from v's initializer, computed as it does (its arguments,
    // class, file and declaration context), without the shared lock.
    void preEvaluateGlobal(VariableDecl* v, Node* at, const Ty* classTy, PreEvaluated& pre);
    // The globals built at startup that a global's value names (its data's addresses, which its constant's text names under
    // the shared lock: addressConstant, a definition of each not defined yet), evaluated before that lock, as each one's
    // definition there would evaluate it, and kept for it (namedPre): a definition under the lock evaluated their
    // initializers there, 42 of the 146 CPU-ms the game's startup globals ran under it. Only those built at startup
    // (Shared::startupKeys), whose initializers a build evaluates whatever names them, and only an evaluation that reported
    // nothing, so an evaluation that no definition takes changes nothing.
    void preEvaluateNamed(const ConstValue& data, Node* at);
    std::map<std::pair<Decl*, const Ty*>, PreEvaluated> namedPre;
    // Whether a constant of type t is numbers alone (an integer, a floating value, an enumeration,
    // a bool; an array or a class without virtual functions of them; no union): its text names no
    // global, function, vtable or string, and constantText makes it from the value and the layouts
    // alone, the same whether or not the shared lock is held.
    bool pureData(const Ty* t, Node* at, int depth = 0);

    // An emitter's claim on a global it defines (sh.evaluating: its initializer evaluated, then its definition made, without
    // the shared lock), given up once the global is defined (or failed).
    enum class GlobalClaimed
    {
      Mine,   // claimed now: this emitter defines it (or finds it defined, by a definition no claim covered)
      Waited, // another emitter's: defined or failed now, as any later use finds it
      Held    // being defined, by this emitter (a use inside its own definition) or by one that waits for this one: its name
    };
    GlobalClaimed claimGlobal(std::pair<Decl*, const Ty*> key);
    struct GlobalClaim
    {
      GlobalClaim(Shared& sh, std::pair<Decl*, const Ty*> key) : sh(sh), key(key) {}
      ~GlobalClaim()
      {
        {
          std::lock_guard claims(sh.claimsMutex);
          sh.evaluating.erase(key);
        }
        sh.claimsChanged.notify_all();
      }

      Shared& sh;
      std::pair<Decl*, const Ty*> key;
    };

    std::string globalFor(VariableDecl* v, Node* at, const Ty* classTy = nullptr);
    // A static member of a class template's instance (classTy) or of an explicit specialization named by the initializer of
    // a global whose startup function is being emitted (startupReads: emitGlobalConstructor's): noted, so that its startup
    // function runs first (ctorsText).
    std::vector<std::string>* startupReads = nullptr;
    void noteStartupRead(VariableDecl* v, const Ty* classTy, const std::string& name);

    // A thread_local global built per thread: its function, called before the use being emitted
    // (it returns at once once this thread has built it). Known for good once the global is defined
    // (globalFor asks after that): remembered by this emitter, as published answers are.
    NameKeyMap<std::string> threadLocalCache;
    void buildThreadLocal(const std::string& name);

    std::string globalForOnce(VariableDecl* v, Node* at, const Ty* classTy);

