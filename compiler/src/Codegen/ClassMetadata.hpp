// struct Emitter's members: constructors, destructors, member initialisation and copies: the
// declarations, part of the struct's body, included in it in Codegen/Emitter.hpp; the definitions
// in ClassMetadata.cpp (codegen.cpp split, stage 2, 2026-11-05, moved without a change).
    // --- class metadata: constructors, destructors ---

    // The constructor overload resolution picks for a class and argument types, chosen once.
    struct ConstructorKey
    {
      const Ty* classTy;
      std::vector<const Ty*> argTypes;
      std::vector<bool> nulls;
      bool implicitOnly = false;
      bool operator==(const ConstructorKey&) const = default;
    };
    struct ConstructorKeyHash
    {
      size_t operator()(const ConstructorKey& k) const
      {
        size_t h = std::hash<const void*>()(k.classTy);
        for (const Ty* a : k.argTypes)
          h = (h * 1000003) ^ std::hash<const void*>()(a);
        return h ^ std::hash<std::vector<bool>>()(k.nulls) ^ (k.implicitOnly ? 0x9e3779b9u : 0u);
      }
    };
    struct ChosenConstructor
    {
      FunctionDecl* f = nullptr;
      bool ambiguous = false;
    };
    std::unordered_map<ConstructorKey, ChosenConstructor, ConstructorKeyHash> constructors;

    // The constructor for these arguments: their types, and which are the literal 0 (a null pointer
    // constant, which reaches `FromText(const char*)` as the checker ranks it).
    // implicitOnly: for a copy-initialization, which takes no explicit constructor (chooseConstructor).
    // ambiguous, when given: whether another one takes them as well.
    FunctionDecl* constructorFor(const Ty* classTy, Span<Expr*> args, Node* at, bool implicitOnly = false, bool* ambiguous = nullptr);

    // nulls: per argument, whether it is the literal 0; empty when none is.
    FunctionDecl* findConstructor(const Ty* classTy, const std::vector<const Ty*>& argTypes, Node* at, const std::vector<bool>& nulls = {},
                                  bool implicitOnly = false, bool* ambiguous = nullptr);

    // What makes a t of one object of a class that presents itself as given (GlobalScope::objectFrom), chosen once.
    struct ObjectFromKey
    {
      const Ty* t;
      const Ty* given;
      bool copyInit;
      bool operator==(const ObjectFromKey&) const = default;
    };
    struct ObjectFromKeyHash
    {
      size_t operator()(const ObjectFromKey& k) const
      {
        return (std::hash<const void*>()(k.t) * 1000003) ^ std::hash<const void*>()(k.given) ^ (k.copyInit ? 0x9e3779b9u : 0u);
      }
    };
    std::unordered_map<ObjectFromKey, GlobalScope::ObjectFrom, ObjectFromKeyHash> objectsFrom;
    const GlobalScope::ObjectFrom& objectFromOf(const Ty* t, const Ty* given, bool copyInit, Node* at);

    // Whether a converting constructor, t's own or one that it inherits, makes a t of a value that presents itself as given
    // where a reference or a parameter is bound to it (a copy-initialization).
    bool madeByConstructor(const Ty* t, const Ty* given, Node* at);

    // What a reference of type t, to a class, is bound to for one object of another class (GlobalScope::referenceFrom), chosen once.
    std::unordered_map<ObjectFromKey, GlobalScope::ObjectFrom, ObjectFromKeyHash> referencesFrom;
    const GlobalScope::ObjectFrom& referenceFromOf(const Ty* t, const Ty* given, bool direct, Node* at);

    std::vector<const Ty*> argTypesOf(Span<Expr*> args);

    bool isInitializerListType(const Ty* t);
    // Whether an object of type t, once initialized, may refer to temporaries that live as long as it (extendingParts): it is an
    // InitializerList, or holds one or a reference, an element of an array, a base or member of a class, an alternative of a typed
    // union or a closure's captured value; or a closure has an init-capture by reference.
    bool bindsTemporaries(const Ty* t, Node* at);
    std::unordered_map<const Ty*, bool> bindingCache; // its answers of classes
    std::unordered_set<const Ty*> bindingPending;     // the classes whose answers are being computed
    bool bindingGuessed = false;                      // one of them was reached again inside its own answer (a boxed alternative)
    // Whether the default construction of an object of type t, done inline, may make such temporaries: a default member initializer
    // of it does, not one of a class with constructors of its own.
    bool defaultBindsTemporaries(const Ty* t, Node* at);

    // `{a, b, c}` for an InitializerList<E> parameter: the elements in a temporary array, the list
    // object (a pointer and a count) pointing at them; both live to the end of the statement.
    // object: the address of the InitializerList that the braces initialize. A variable's (`InitializerList<int> v = {1, 2}`,
    // `auto names = {"a", "b"}`) or a part of one (extendingParts) keeps the array as long as the variable lives, as C++
    // extends it: in the function's frame for a local, in static storage for a global or a static local. A temporary's
    // (`f(InitializerList<T>{a, b})`, `f(Lists{{a}, {b}})`) is the statement's as well.
    std::string initializerListTemporary(const Ty* listTy, BraceInitExpr* b, Node* at, const std::string& object = "");

    // A call's arguments packed for its Text parameter (design.md 14, BraceInitExpr::text): the
    // pieces in a temporary array, each the address of its argument (a temporary of the statement
    // for one that is no lvalue, bound as a const reference binds it) and the library's function
    // that appends it (resolver: textPieceOf); the Text a pointer to them and their count.
    std::string textTemporary(BraceInitExpr* b, Node* at);

    // Braces that make a temporary array for a reference to an array (a function argument, a
    // reference variable, a range-for's range, an aggregate's reference member) or a pointer
    // parameter (its first element's address): a list given the array type (`{1, 2, 3}`), or one
    // naming it (`Three{1, 2, 3}` with `using Three = const int[3]`). Nowhere else is a temporary
    // array made: elsewhere `Three{...}` is an error (what would keep it alive is not written yet).
    bool isArrayBraces(Expr* e);
    // Such a temporary: the list's elements, those it leaves out value-initialized ([dcl.init.list]
    // 3.10), destroyed with the statement's temporaries unless the caller keeps it longer; built
    // into `into` instead when given (an object of static storage, staticTemporary), which nothing
    // here destroys.
    std::string arrayTemporary(Expr* braces, const Ty* array, Node* at, const std::string& into = std::string());

    // The parts of an object built inline (no constructor function of their own: an implicit
    // constructor's bases and members, a memberwise copy's, a braced aggregate's, a closure's
    // captures, an array's elements), each destroyed if a later part's construction throws
    // ([except.ctor] 3): unwind-only cleanups that go with the statement's temporaries (so that
    // unwinding destroys them before a new-expression frees the memory), dropped when this ends,
    // the object whole (its owner destroys it then). Until 2026-11-05 only a written constructor's
    // body had them: `class Implicit { M a{3}; M b{fail(1)}; }` left a undestroyed.
    struct InlineParts
    {
      // arrayElements: an array's elements from a brace list, which sit before the temporaries their
      // initializers make, in statementTemps: an exception destroys those temporaries first and the
      // elements built so far after them, as clang and g++ do (`T a[2] = {c ? make(1) : make(2),
      // make(3)}` throwing in make(3); until 2026-11-08 the first element before the condition's
      // temporaries, thread J's expression generator). A class's members are each destroyed in the
      // reverse order of construction among the temporaries, as clang and g++ have them.
      InlineParts(Emitter& emitter, Node* where, bool arrayElements = false)
        : e(emitter), at(where), start(arrayElements ? emitter.statementTemps.size() : SIZE_MAX) {}
      InlineParts(const InlineParts&) = delete;
      void built(const std::string& addr, const Ty* t);
      // An array's elements built in a loop: the first *countSlot of them (an i64 the loop keeps).
      void builtCounted(const std::string& addr, const Ty* arrayTy, const std::string& countSlot);
      ~InlineParts();

      Emitter& e;
      Node* at;
      size_t start;
      std::vector<std::string> parts;
      void add(const Object& o);
    };

    // Default-constructs every element of an array of objects at addr: one after the other for a
    // few, in a loop for more (an array of a thousand would otherwise be a thousand copies). With empty, each element is
    // what empty braces make (constructEmpty).
    void constructArray(const std::string& addr, const Ty* t, Node* at, bool empty = false);

    // A destructor written by the user; `~T() = default` is the compiler's memberwise one. Of class t (c's definition), whose
    // arguments decide which of its constrained destructors it has (memberHolds).
    FunctionDecl* findDestructor(ClassDecl* c, const Ty* t, Node* at);
    // Whether f, a constructor, destructor or operator= of a class whose arguments args are, is one that class has: its
    // requires clause holds for them. A constrained special member is eligible only so ([special] 6), and a prospective
    // destructor is selected only so ([class.dtor] 4): TOptional's `TOptional(const TOptional&) requires
    // (std::isTriviallyCopyConstructible<T>) = default` beside the one written for the other types.
    bool memberHolds(FunctionDecl* f, const TemplateArgs& args);

    // Constructors written by the user (`= default` ones are the compiler's memberwise ones).
    bool hasUserConstructors(ClassDecl* c);
    // Whether a list alone in parentheses is the one argument of a constructor of class t (`new Pick({1, 4})`, `: pick({3,
    // 4})`, as `Pick p({1, 4});`): for a class with constructors, its own or inherited, of which C++'s direct-initialization
    // chooses one. An aggregate's list is its own, as C++'s copy constructor takes it (`: count({ 0, 0 })` of a std::Array,
    // the game's, in a struct nested in a class template, where rule 1 is not checked).
    bool parenthesizedListIsAnArgument(const Ty* t, Node* at);
    // A struct keeps its member-wise construction beside the constructors it declares (design.md 30): the keyword
    // struct, no typed union or closure (as GlobalScope::Impl::memberwiseBesideConstructors).
    static bool memberwiseBesideConstructors(ClassDecl* c);
    // Whether constructors build t from args: those c declares, unless none takes them and c is a struct, whose
    // members take them in order then (design.md 30), as an aggregate's do.
    bool constructorsTake(ClassDecl* c, const Ty* t, Span<Expr*> args, Node* at, bool copyInit = false);

    // Default construction does something: user constructors, a vtable pointer, default member
    // initializers, or a base/member class that needs constructing (a zeroed global is not enough).
    bool needsConstruction(const Ty* t, Node* at, int depth = 0);

    bool needsDestruction(const Ty* t, Node* at);
    std::unordered_map<const Ty*, bool> destructionCache; // this emitter's final answers (its copy of sh.finalDestruction's)
    std::unordered_set<const Ty*> destructionPending;     // the classes whose answers this emitter is computing
    bool destructionGuessed = false;                      // one of them was reached again inside its own answer

    // Destroys the object at addr: user destructor if any (it destroys members itself), else
    // members and bases that need it, in reverse order.
    void destroy(const std::string& addr, const Ty* t, Node* at, bool dynamic = false);

    // Whether destroying an object of type t may throw: its destructor is declared `noexcept(false)`
    // (or noexcept with a condition that is false), or has no specifier and a member's or base's
    // destruction may throw (C++ [except.spec]/8: such a destructor is noexcept unless one of
    // theirs is potentially-throwing). The game has eleven that throw by design (ChartedChunksEventHelper,
    // RollingStock::CarriageGuard, ForceManager, MapSerialiser, ...); every other destructor call
    // stays a plain call.
    std::unordered_map<const Ty*, bool> throwingDestructionCache;
    bool destructionMayThrow(const Ty* t, Node* at, int depth = 0);

    // A destructor's call (dtor: the function, object: its address). One that may throw is invoked:
    // its exception unwinds through what was built before the object (the caller keeps that out of
    // the lists: popScope). While an exception is already unwinding (in a cleanup pad) its exception
    // ends the program, C++'s std::terminate ([except.terminate]): the call goes through
    // @kpp_destroy_unwinding, which invokes it with abort as the unwind (a cleanup funclet of SEH's
    // personality can hold no invoke itself).
    void callDestructor(const std::string& dtor, const std::string& object, bool mayThrow);

    // How many calls destroying an object of class type t spells out inline (destroy without a
    // helper), at most 1000; a part more than 16 deep counts 1000. A count is kept with the depth
    // it is asked at (as memberwiseCalls' are): the type's at that depth, whatever was asked before.
    struct TypeAtDepth
    {
      const Ty* t;
      int depth;
      bool operator==(const TypeAtDepth&) const = default;
    };
    struct TypeAtDepthHash
    {
      size_t operator()(const TypeAtDepth& k) const { return std::hash<const void*>()(k.t) * 31 + size_t(k.depth); }
    };
    std::unordered_map<TypeAtDepth, size_t, TypeAtDepthHash> destructionCallCounts;
    size_t destructionCalls(const Ty* t, Node* at, int depth = 0);
    // How many calls a member-wise copy, move or assignment of t spells out where it is written, at most 1000: none for
    // bytes, one for a part copied by a function (a copy constructor written for it, a typed union's helper), the sum of
    // a member-wise part's own, an array's per element. Above 8 the class is copied through its helper (copyHelper).
    // copiedInline when a part copied member by member is polymorphic: its copy stores its vtable pointer, and a vtable
    // is defined in the modules whose functions name it, while a helper is a shared function, written in its home module.
    // copiedAtItsPlace when a constructor that may copy or move a part, however deep, takes what is the place's that copies
    // (takesItsPlace).
    // Each count keeps the class layouts computing it read (noteLayout), noted again wherever it is asked: whether a
    // function copies t through the helper depends on them, and a compile server's emitter keeps its counts from build
    // to build, so a function emitted by a warm emitter notes what one emitted from scratch notes (the server emits a
    // function again when a layout it noted changes, and drops a layout no function notes).
    static constexpr size_t copiedInline = size_t(-1), copiedAtItsPlace = size_t(-2);
    static bool mayHaveHelper(size_t calls) { return calls != copiedInline && calls != copiedAtItsPlace; }
    static bool throughHelper(size_t calls) { return calls > 8 && mayHaveHelper(calls); }
    // Whether f, a constructor that may be called with an object of its class alone, takes something of the place of the call:
    // default arguments (a literal, the line of `CallerLocation here = caller`), or the note of a test function's call
    // (noteTestCall).
    static bool takesItsPlace(const FunctionDecl* f);
    struct MemberwiseCount
    {
      size_t calls = 0;
      std::vector<const Ty*> layouts;
    };
    std::unordered_map<TypeAtDepth, MemberwiseCount, TypeAtDepthHash> memberwiseCallCounts;
    std::vector<const Ty*>* memberwiseLayouts = nullptr; // a count being computed: the layouts it reads (noteLayout)
    size_t memberwiseCalls(const Ty* t, Node* at, int depth = 0);
    // What makes an object of a class, a typed union or a closure from another one of its type that presents itself as given
    // (GlobalScope::objectCopy; an array: an element of it), kept with the classes it is made of, whose layouts are noted, as
    // those counts' are.
    using Given = GlobalScope::Given;
    struct ObjectCopyAnswer
    {
      GlobalScope::ObjectCopy how;
      std::string why;                       // where it is Refused
      std::optional<bool> templateTakesPart; // that function's answer, once asked
      std::vector<const Ty*> layouts;
    };
    std::unordered_map<const Ty*, std::array<std::unique_ptr<ObjectCopyAnswer>, 4>> objectCopies;
    const ObjectCopyAnswer& objectCopyOf(const Ty* t, Given given, Node* at);
    // The same, an error where nothing makes it: "copying Text^, whose copy constructor is deleted (move it instead)".
    GlobalScope::ObjectCopy requireObjectCopy(const Ty* t, Given given, Node* at);
    // How the object that e names, or makes, presents itself; temporary: its value is a temporary of the statement, so that it
    // ends. A prvalue's value that is none (a local that a call's result is) goes on living, and is copied.
    Given givenBy(Expr* e, bool temporary = false);

    void destroyMembers(const std::string& addr, const Ty* t, Node* at);

    // Default construction: zero, then default member initializers, then class members' and
    // bases' constructors.
    void defaultConstruct(const std::string& addr, const Ty* t, Node* at);
    // What empty braces make at addr, an object of class t: `T x{};`, or a part of an aggregate that no value is for. It is
    // default construction but for an aggregate whose default member initializers make temporaries that its references are
    // bound to. That one is initialized member by member ([dcl.init.list] 3.4), so that the temporaries live as long as the
    // object does; those of `T x;` would end with the constructor (emptyBracesBind).
    void constructEmpty(const std::string& addr, const Ty* t, Node* at);
    bool emptyBracesBind(const Ty* t, Node* at);
    // A kpp enum's constructors (kovarex, 2026-11-11: `Direction() { this = None; }`), which make its values as a class's
    // make its objects (GlobalScope::enumWithConstructors): whether a value of t made from args is made by one, t an enum
    // declaring them and args no conversion (one number or enumeration value: `Dir(2)`, `Dir{other}`). No args: its
    // default one.
    bool enumConstructs(const Ty* t, Span<Expr*> args);
    // Whether `T x{value}` makes t from value as a cast would ([dcl.init.list] 3.8 since C++17): t an enumeration with a
    // fixed underlying type (written, or an enum class's int) that is no explicit type, value a number or of an unscoped
    // enumeration.
    bool valueMakesEnum(const Ty* t, Expr* value);
    // The value of the kpp enum t at addr, made by the constructor args choose (none: its default one); an error when none
    // takes them.
    void constructEnum(const std::string& addr, const Ty* t, Span<Expr*> args, Node* at);
    // constructEnum's value as an operand (`Dir()`, `Dir(1, 2)`, `return {};`).
    Value constructedEnum(const Ty* t, Span<Expr*> args, Node* at);

    // The class a constructor initializer of class t names (`super(v)` with `using super = ...`,
    // `Chain<Tail...>(tail...)`): its name converted as a type in the class under the class's
    // arguments (args: under those instead); null for a member's name or one that names no class there.
    const Ty* initializerClass(const Ty* t, const FunctionDecl::CtorInit& init, Node* at, const TemplateArgs* args = nullptr);

    // Whether a constructor initializer written with template arguments names another class than
    // cls: `Chain<Tail...>(tail...)` in Chain<Head, Tail...> (its base, an instance of the same
    // template), `Holder<1, T>(b)` beside a base Holder<0, H>.
    bool initializerNamesOther(const Ty* t, const FunctionDecl::CtorInit& init, const Ty* cls, Node* at);

    // The function whose constructor initializers are being emitted: an inlined one (initializerOf)
    // or the function being emitted; null in a default member initializer.
    FunctionDecl* constructorWritten();
    // Whether that function is a member (a constructor) of class cls.
    bool fromOwnConstructor(const Ty* cls, Node* at);
    // The template arguments a constructor initializer of class cls is typed with: the constructor's
    // own when it is the one being emitted (an out-of-class definition's parameters among them),
    // else the class's.
    TemplateArgs initializerArgs(const Ty* cls, Node* at);

    // The constructor initializer that names base `baseTy` of class t by its type (through an
    // alias, `using super = Conditional<...>; Const(const T& v) : super(v) {}`, or one of several
    // instances of a template); null if none does.
    const FunctionDecl::CtorInit* initializerNamingBase(const Ty* t, const Ty* baseTy, Span<FunctionDecl::CtorInit> inits, Node* at);

    // The class that each element of a pack expansion of constructor initializers names, `Leaf<A>(a)...`: one for each element of the
    // packs in its name, null for an element that names none.
    std::vector<const Ty*> initializerElements(const Ty* t, const FunctionDecl::CtorInit& init, Node* at);

    // The pack expansion of constructor initializers (`Leaf<A>(a)...`, `Ts(ts)...`, [temp.variadic] 5)
    // whose element names base `baseTy` of class t, and that element (element): the initializer's
    // name converted with the class's packs bound to each element in turn. Null if none does.
    const FunctionDecl::CtorInit* packInitializerOf(const Ty* t, const Ty* baseTy, Span<FunctionDecl::CtorInit> inits, size_t& element, Node* at);
    // Refuses init, one with `...` of a constructor of t, whose name and arguments name packs of different lengths ([temp.variadic] 8).
    void checkInitializerPacks(const Ty* t, const FunctionDecl::CtorInit& init, Node* at);

    // Runs emit with the default member initializer of v, a member of the class t whose object is
    // at addr: the initializer as typed for t's instantiation, with `this` the object, t the class
    // of the moment and its arguments the current ones. A base's `Hook* next = this;` refers to the
    // base subobject, also when a derived class's implicit constructor is emitted into a caller.
    template<typename F>
    void withMemberInitializer(const std::string& addr, const Ty* t, VariableDecl* v, F&& emit)
    {
      const Ty* cls = canonicalClass(t, v);
      TemplateArgs classArgs = global.classArgsOf(cls);
      Expr* init = instanceInitializer(v, classArgs);
      const CodeArguments argsHere(global, v, classArgs);
      // The function being emitted holds the initializer's code, as it holds an inlined callee's body: once what the
      // initializer's walk decided changes (a call it makes bound to an overload added since, a function it calls taken out or
      // made private), the server gives the member as a changed global, and rebuildLLVM emits the function again
      // (Shared::Definition::inlined). Until 2026-12-12 nothing did: `Holder h;` in main went on calling pick(i64) for
      // `int v = pick(1);` once pick(int) was added, SILENT, where a build from scratch calls pick(int), and a constructor made
      // by the compiler called a function made private by its old name, which nothing defined then
      // (kpp/server_default_member_initializer_calls_what_it_names_after_an_edit).
      noteInlined(v);
      // `this` in the initializer is the object at addr, read through a slot as a function's own is. The
      // slot is made and filled where the initializer names this (thisPointer): most name none
      // (`T* p = nullptr;`), and each had an alloca and a store of its own, 75,773 slots the game's code only
      // wrote and 109,782 stores into them, 1.7% of its instructions (2026-11-23; spec
      // classes/default_member_initializer_naming_this_gets_its_own_object).
      Local object{std::string(), nullptr, false};
      object.pendingThis = addr;
      object.pendingInlining = inlining.size();
      struct Restore
      {
        ~Restore()
        {
          if (self)
            e.locals[nullptr] = *self;
          else
            e.locals.erase(nullptr);
          e.currentClassTy = classTy;
          e.currentArgs = args;
          e.currentFile = file;
          e.initializerOf = initializer;
        }

        Emitter& e;
        std::optional<Local> self;
        const Ty* classTy;
        const TemplateArgs* args;
        ParsedFile* file;
        Decl* initializer;
      } restore{*this, locals.count(nullptr) ? std::optional<Local>(locals[nullptr]) : std::nullopt, currentClassTy, currentArgs, currentFile, initializerOf};
      locals[nullptr] = object;
      currentClassTy = cls;
      currentArgs = argsHere.args;
      currentFile = v->file;
      initializerOf = v;
      OwnNodes own(*this);
      emit(nodesOfInitializer(v, init, *argsHere.args));
    }

    // `m.initializer` (design.md 8.3): the default value of field, a data member of the class the descriptor bt
    // names, made alone in a temporary of its own: its default member initializer as typed for that class (an
    // error where it names this: there is no object), else its default construction, as the class would make it.
    Value memberInitializerAlone(const Ty* bt, VariableDecl* field, Expr* at);

    // A reference member (of type refTy) bound to what source names: the field holds its address, of
    // its base subobject for a reference to a base (EntityAndIndex's `UpdatableEntity& entity` from an
    // InfinityContainer, whose UpdatableEntity comes after its LogisticContainer). ofAggregate: source is an element of an
    // aggregate's braces or the default member initializer of a member that they leave out, whose temporary lives as long as the
    // aggregate, a variable or part of one (extendingParts), or else as the statement; not a constructor's initializer or a default
    // member initializer that one uses, which bind no temporary ([class.base.init] 8). direct: `r(x)`, `r{x}`.
    void bindReferenceMember(const std::string& fieldAddr, const Ty* refTy, Expr* source, Node* at, bool ofAggregate, bool direct);

    // Points the vtable pointer of the object at addr at its class's vtable: once its bases are
    // built (their constructors pointed it at theirs), and after its bytes were copied from an
    // object that may be of a class derived from it.
    void storeVptrs(const std::string& addr, const StructInfo& info);

    // The vtable pointers of the object at addr, loaded before an assignment copies its bytes and
    // stored back after it: an object keeps its own class's vtables (it may be of a class derived
    // from the one assigned).
    std::vector<std::string> loadVptrs(const std::string& addr, const StructInfo& info);
    void restoreVptrs(const std::vector<std::string>& saved);

    // Where the vtable pointers of the object at addr are, in the order of its class's vtables.
    std::vector<std::string> vptrAddresses(const std::string& addr, const StructInfo& info);

    // Initialises bases and members of the object at addr from constructor initializers (or
    // default member initializers / default construction when absent).
    // built: a constructor's own initialization: each base and member that needs destruction is
    // destroyed if an exception leaves the constructor after it was built (a later member's
    // initializer or the body throwing), as C++ does.
    // zeroed: what nothing initializes in it, its bases' and members' own parts too, is zero already.
    // inherited: the constructor of a base that makes the object, which inits names (constructInherited).
    struct InheritedConstructor;
    void initializeMembers(const std::string& addr, const Ty* t, Span<FunctionDecl::CtorInit> inits, Node* at, bool built = false,
                           bool zeroed = false, const InheritedConstructor* inherited = nullptr);

    // A constructor that a class inherits (`using Base::Base;`), of the base in, chosen for an object made of args, whose types
    // are argTypes. ambiguous: another one takes them as well.
    struct InheritedConstructor
    {
      FunctionDecl* function = nullptr;
      const Ty* in = nullptr;
      Span<Expr*> args;
      std::vector<const Ty*> argTypes;
      bool ambiguous = false;
      const std::function<void()>* before = nullptr; // (makes the bases before that one, once the arguments are evaluated)
    };
    // The constructor that class t inherits which overload resolution chooses among its own and the inherited ones
    // (chooseConstructor); nullopt where it chooses one of its own, or none.
    std::optional<InheritedConstructor> inheritedConstructor(const Ty* t, Span<Expr*> args, Node* at, bool copyInit);
    // Makes the object of class t at addr by it ([class.inhctor.init] 1): its parameters first, then the object's parts in their
    // order, that base by it and every other part as a defaulted default constructor does. What the arguments made ends with the
    // statement, as any call's.
    void constructInherited(const std::string& addr, const Ty* t, const InheritedConstructor& chosen, Node* at);
    // Arguments' types as an error names them: `int32, const String&`.
    std::string typesText(const std::vector<const Ty*>& list);

    // Whether an object of type t that nothing initializes is its zero and nothing else: no constructor written for it, no
    // default member initializer, no vtable pointer, of it and of its parts.
    bool zeroMakes(const Ty* t, Node* at, int depth = 0);

    // Whether the class t is default-constructed part by part, by no constructor written for it.
    bool memberwiseDefault(const Ty* t, Node* at);

    // Whether something that runs before the members of the class with this layout are reached may write one of them: a
    // base's constructor, an initializer that names `this`.
    bool writtenBeforeTheirTurn(const StructInfo& info, Span<FunctionDecl::CtorInit> inits, Node* at);

    // Zeroes the members of the object at addr that nothing initializes, those of its bases and members of a class that is
    // default-constructed part by part as well (but not of the base that a constructor t inherits makes: baseInitializer).
    // Whether there are any; with write false it only tells.
    bool zeroUninitialized(const std::string& addr, const Ty* t, Span<FunctionDecl::CtorInit> inits, Node* at, bool write = true);

    // A constructor initializer's object of class type t (a base's, a member's, the whole object's where the constructor
    // delegates): `m(a, b)` gives a constructor its arguments; `m{a, b}` is a list, as `T m{a, b};` has it ([dcl.init.list]
    // 3: an InitializerList constructor first, and `m{{3, 4}}`'s lone list one element, a constructor's argument);
    // `m{.x = 1}` (designated) is the list it names.
    void constructFromInitializer(const std::string& addr, const Ty* t, const FunctionDecl::CtorInit& init, Node* at);

    // Fails unless each constructor initializer of a constructor of class t (layout info) names one
    // of its direct bases or data members.
    void checkInitializersNamed(const Ty* t, const StructInfo& info, Span<FunctionDecl::CtorInit> inits, Node* at);

    // Whether a constructor initializer names a data member of class c or of an anonymous struct or union in it; with
    // an instance of c, one that the instance has (its `when` members, design.md 19).
    bool namesMemberOf(ClassDecl* c, Span<FunctionDecl::CtorInit> inits, const Ty* instance, Node* at);

    // An anonymous struct or union member of a class being constructed, at addr, of type t (c its
    // declaration). A struct: its members as the class's own (initializeMembers). A union: zeroed
    // (members are zero-initialised in kpp), then the member a constructor initializer names, or
    // else the one with a default member initializer, is initialised: C++ initialises one member. zeroed: as
    // initializeMembers's.
    void initializeAnonymous(const std::string& addr, const Ty* t, ClassDecl* c, Span<FunctionDecl::CtorInit> inits, Node* at, bool zeroed = false);

    // The type of member m of union t (every member at the union's start, field 0 standing for none
    // of them): a data member's, or an anonymous struct's with the union's arguments. (A struct's bit field too, whose field is
    // the unit that holds it.)
    const Ty* unionMemberType(const Ty* t, Decl* m, Node* at);

    // Whether every element of the brace list converts to the element type of the InitializerList
    // constructor ctor of class t: only then is ctor the one, otherwise the other constructors take
    // the elements (C++'s two phases: `Vector<int*> v{set.begin(), set.end()}` is the range). An
    // element of unknown type, or a list itself, counts as converting.
    bool listConvertsTo(FunctionDecl* ctor, BraceInitExpr* list, const Ty* t, Node* at);

    // The constructor of class t that takes an InitializerList (the rest defaulted), or null.
    FunctionDecl* initializerListConstructor(ClassDecl* c, const Ty* t, Node* at);

    // [over.match.list] 1.1: builds the object of class t at addr by the InitializerList constructor brace list `list` (the
    // one of args) chooses, the list its one argument (GlobalScope::chooseListConstructor: `Vector<int> v = {1, 2, 3}`,
    // `Array<i32> a{5}` of a class with a pack of its own after its list, `Pair d{5, 6}` by a `template<class O>
    // Pair(InitializerList<O>)`, one inherited by `using Base::Base;`); false when none takes the list.
    bool listConstructorInto(const std::string& addr, const Ty* t, BraceInitExpr* list, Span<Expr*> args, Node* at);


    // Constructs an object of class type t at addr from constructor arguments.
    // (class, argument) of the one-argument constructions under way: a constructor whose parameter
    // needs the same conversion again would otherwise recurse until the stack runs out.
    std::vector<std::pair<const Ty*, Expr*>> constructing;
    struct ConstructingScope
    {
      ConstructingScope(std::vector<std::pair<const Ty*, Expr*>>& list, const Ty* t, Expr* arg) : list(list) { list.push_back({t, arg}); }
      ~ConstructingScope() { list.pop_back(); }

      std::vector<std::pair<const Ty*, Expr*>>& list;
    };

    // `T(x)` of class type t into addr: the constructors take the arguments; and, as
    // direct-initialization lets the copy or move constructor take what an explicit conversion
    // operator gives (C++'s rule for a constructor's first parameter), `Constant(parsed)` with
    // Parsed's `explicit operator const Constant&()` and `AchievementId(id)` with `explicit operator
    // AchievementId()` when no constructor takes the object itself.
    void directInitialize(const std::string& addr, const Ty* t, Span<Expr*> args, bool braced, Node* at, bool listElements);

    // listElements: args are a brace list's elements (the list taken apart once already).
    // copyInit: the construction is a copy-initialization's (`T x = v;`, an argument, a return), whose
    // constructor is no explicit one; the arguments' own constructions are not.
    void constructInto(const std::string& addr, const Ty* t, Span<Expr*> args, Node* at, bool listElements = false, bool copyInit = false);
    [[noreturn]] void refuseConstruction(ClassDecl* c, Span<Expr*> args, Node* at); // no constructor of c takes them

    // `auto [a, b] = pair;`: e names a binding of the hidden local v; out gets the address of the
    // matching data member (or array element). False when e is not one of v's bindings (the
    // nameless name of v itself, which a tuple-like binding's get<i>(v) passes, included).
    bool bindingAddress(VariableDecl* v, Node* e, std::string& out);
    // The bit-field a structured binding e names (`a` of `auto [a, b] = s;` over a bit-field), or
    // null: the member bindingAddress finds, without emitting anything. A reference given one binds
    // a temporary, as one given the field does (bindsBitField).
    const BitfieldInfo* bindingBitfield(Expr* e);
    // The data member of owner's class that binding number index names: C++'s numbering
    // ([dcl.struct.bind] 5), the named non-static data members in declaration order (an unnamed bit
    // field is no member), as this layout has them; null when there are fewer. Bit fields sharing a
    // storage unit are one field of the layout (StructInfo::fieldDecls), each its own binding here.
    Decl* bindingMember(const Ty* owner, size_t index, Node* at);

    // A vector the checker could not type (an SSE operation clang's intrin.h has as a macro,
    // _mm_shuffle_ps: the walker leaves its name to codegen, which builds it by name) made into an
    // object of class cls at addr, by cls's constructor from that vector (float32x4's from __m128)
    // as a typed vector is: the value stands in as a local of its own type. copyInit: `T x = v`, a
    // parameter, a return value, an assignment's operand, where an explicit constructor is no way.
    // Until 2026-11-05 the vector was stored into the class's first field, which skipped the
    // constructor: a silent wrong value where it does more than store.
    void constructFromVector(const std::string& addr, const Ty* cls, Value v, bool copyInit, Node* at);

    // The local e names that `return e;` takes as an rvalue first, C++'s implicit move
    // ([class.copy.elision] 3): a (possibly parenthesized) name of an automatic object of class type
    // or of an rvalue reference to one, declared in the function (not a lambda's capture), not
    // volatile; null otherwise. Its class in cls, const where the object is.
    Decl* implicitlyMovableLocal(Expr* e, const Ty*& cls);

    // The class of that local when it is not the function's result class (whose own `return obj;`
    // is a move: returnedLocalObject); null otherwise.
    const Ty* localObjectOfOtherClass(Expr* e);
    // Whether `return obj;` with obj such a local, of class local, makes the result from it as an
    // rvalue: the first overload resolution, the rvalue's ([class.copy.elision] 3), finds a
    // constructor of the result's class, its implicit copy or move constructor where local derives from it (a slice).
    bool returnTakesRvalue(const Ty* local, Node* at);

    Decl* returnedLocalObject(Expr* e);

    // Named return elision, guaranteed (design.md 23, kovarex 2026-11-04): the variable every return of
    // the function returns, by the resolver's rule (GlobalScope::namedReturnVariable, given the body,
    // the result type and the template arguments codegen emits it under: an instance's typed copy, a
    // lambda's operator), is built in the caller's result (sretAddr) instead of a slot of its own, so
    // that no return copies or moves it and its class needs neither constructor. Not when the result
    // comes back in registers (no sretAddr: a class copied as bits, with no constructor to skip). A
    // variable of another type than the result's would be the rule's error: never built there, a
    // compile error.
    VariableDecl* builtInResult(VariableDecl* v, Node* at);

    // Whether e (a return's value) names the function's namedReturn.
    bool returnsNamedReturn(Expr* e);

    // A bit field's value: the storage unit shifted and masked (sign-extended for signed types).
    Value loadBitfield(const std::string& unitAddr, const BitfieldInfo& bits, const Ty* memberTy, Node* at);

    // The address of the integer that holds a bit field, unitAddr being its storage unit's (BitfieldInfo::offset).
    std::string bitfieldAddress(const std::string& unitAddr, const BitfieldInfo& bits);

    // Writes a bit field v, already of the member's type: the other bits of the storage unit stay
    // as they are.
    void storeBitfield(Value v, const std::string& unitAddr, const BitfieldInfo& bits, Node* at);

    // The bit fields that share first's storage unit, in declaration order (first among them).
    std::vector<Decl*> unitMembers(const StructInfo& info, ClassDecl* c, Decl* first);

    // The members an aggregate's values go to after its bases, in order: the layout's fields, each
    // named bit field of a storage unit on its own (the unit's first bit field stands for the unit
    // among the fields, StructInfo::fieldDecls); an unnamed bit field is no member and takes no value
    // ([class.bit] 2: `{1, 2.5f}` for `int a : 3; int : 2; float f;` is a and f, where 2.5f went
    // into the unnamed bits until 2026-11-06).
    std::vector<Decl*> aggregateMembers(const StructInfo& info, ClassDecl* c);

    // Member d of the aggregate of class t at addr initialized: from value (a brace list's value, a
    // pack's element), a reference member bound to it; or, with none, value-initialized as from `{}`
    // (its default member initializer, its default constructor; a bit field's unit zeroed once:
    // zeroedUnits). Each part made goes to parts. The brace list's and the pack's paths of
    // constructInto.
    void initializeAggregateMember(const std::string& addr, const Ty* t, const StructInfo& info, Decl* d, Expr* value,
                                   std::set<size_t>& zeroedUnits, InlineParts& parts, Node* at);

    // The type a value for member d of the aggregate t goes to: a bit field's declared type (a
    // scalar: one value), a reference member's reference type, a union member's, a field's.
    const Ty* aggregateMemberType(const Ty* t, const StructInfo& info, Decl* d, Node* at);

    // Whether value initializes an element of type et as it is ([dcl.init.aggr] 16: "if the
    // assignment-expression can initialize an element, the element is initialized"): a list, a value
    // for a scalar, a reference or a class with constructors, a string literal or an array for an
    // array, a value of the element's own class, of a class derived from it or converting to it.
    // Otherwise the element is a subaggregate whose braces are elided: its own elements take the
    // values in turn (a number for an aggregate member: `Out o{1, 2}` over `In in; int c;`).
    bool initializesWhole(const Ty* et, Expr* value, Node* at);

    // How many of values, from start, the aggregate or array t takes with its braces elided: one
    // for each of its elements (an array's; a class's bases, then its aggregateMembers; a union's
    // first member alone), or as many as an element takes itself when the value there does not
    // initialize it whole; fewer when the values run out.
    size_t elidedValues(const Ty* t, Span<Expr*> values, size_t start, Node* at, int depth = 0);

    // An element of type et at addr (a member, a base, an array's element) initialized from the
    // values its braces were elided from: an array's elements (initializeArrayElements), an
    // aggregate class's parts (constructInto, as from a list of the values).
    void initializeFromElided(const std::string& addr, const Ty* et, Span<Expr*> values, Node* at);

    // The elements of the array of type t at addr (already zeroed) from values, each from the next
    // value, or from as many as it takes when that does not initialize it whole (its braces elided:
    // `In arr[2] = {1, 2, 3, 4}` is {{1, 2}, {3, 4}}, D, 2026-11-06: it was {1, 0}, {2, 0} with 3
    // and 4 dropped); the elements left out value-initialized, as from `{}`; each element built
    // destroyed if a later one's initializer throws ([except.ctor] 3). More values than the array
    // takes is an error, as in C++ (they were dropped).
    void initializeArrayElements(const std::string& addr, const Ty* t, Span<Expr*> values, Node* at);

    // The array member of type t at addr from its constructor initializer: `cells{m...}`, and `cells(4, 5)` (C++20: each value
    // one element, the checker refused another), the rest value-initialized, and all of them for `cells{}`, `cells()` and an
    // expansion over an empty pack; `text{"abc"}`, an array of characters whole.
    void initializeArrayMember(const std::string& addr, const Ty* t, const FunctionDecl::CtorInit& init, Node* at);

    // The aggregate or array of type t at addr (already zeroed) from values with pack expansions among them (`{7,
    // rest...}`, `{make(Is)...}` for a `std::Array<u32, sizeof...(Is)>`): the values the expansions give, in order, each
    // for the next part, a part's braces elided around those that do not initialize it whole ([dcl.init.aggr] 16: a
    // std::Array's values are its member array's); the parts left over value-initialized, as from `{}`. More values than
    // parts is an error. The values come one at a time, each typed for its own element alone (forEachPackElement), so that
    // the parts being filled are kept instead of the values each takes being counted first, as elidedValues does. (Until
    // 2026-12-22 a part's braces around a pack's elements, and an expansion beside other values, were not generated.)
    void initializeFromExpansion(const std::string& addr, const Ty* t, Span<Expr*> values, Node* at);

    // The parts of an aggregate or an array that values whose braces are elided initialize, in order: an array's elements, a
    // class's bases and then its members, of a union the first one alone.
    struct ElidedParts
    {
      const Ty* t = nullptr;
      const StructInfo* info = nullptr; // (a class's layout, and its members)
      std::vector<Decl*> members;
    };
    ElidedParts elidedParts(const Ty* t, Node* at);
    static size_t elidedPartCount(const ElidedParts& of);
    const Ty* elidedPartType(const ElidedParts& of, size_t i, Node* at);

    // How many elements of type `element` the values initialize, those of pack expansions among them: each takes one value, or
    // as many as its parts do with its braces elided.
    size_t elementsFrom(const Ty* element, Span<Expr*> values, Node* at);

    // The zero of a storage unit of bit fields, at addr.
    void zeroBitfieldUnit(const std::string& addr, const Ty* unit, Node* at);

    // A bit field initialised: from value (an aggregate's element, a constructor initializer's
    // argument; `: flag()` is explicit with none, a zero), else from its default member
    // initializer (`bool known : 1 = true;`). It shares its storage unit with its neighbours: the
    // unit is zeroed once, at its first member (zeroed), and each value stored into its own bits.
    void initializeBitfield(const std::string& addr, const Ty* t, const StructInfo& info, VariableDecl* v, const BitfieldInfo& bits, bool explicitInit, Expr* value, std::set<size_t>& zeroed, Node* at);

    // The address of the object a variable or parameter declaration names (what lvalue gives a
    // name expression): a local, a field of this, or a global.
    std::string addressOfDecl(Decl* d, Node* e);

    // The object a data member of the object at `object` (of class classTy) is: its field, or for a
    // reference member the object the field refers to (its address is what the field holds), also
    // when a template argument makes the member a reference (Holder<int&>'s `A value`). bits, when
    // given, gets the member's bit-field place in the layout that holds it (fieldAddress).
    std::string memberObject(const Ty* classTy, Decl* d, const std::string& object, Node* e, const BitfieldInfo** bits = nullptr);

    // Whether an expression is an xvalue: an rvalue reference to an object that may be moved from
    // (`move(x)`); a named rvalue reference is an lvalue.
    static bool isXvalue(Expr* e) { return e && e->ty && ((e->ty->kind == TyKind::RRef && !isLvalueExpression(e)) || isXvalueMember(e)); }
    // An xvalue a move may take: not a const one (`move(constObject)`), which a `T&&` does not bind,
    // so the copy constructor or copy assignment takes it and the source keeps its value.
    static bool movable(Expr* e)
    {
      if (isXvalueMember(e))
        return !e->ty->isConst; // (`make().b`: its type the member's, not an rvalue reference)
      return isXvalue(e) && e->ty->inner && !e->ty->inner->isConst;
    }
    // Whether class c (of type t) has an implicit copy or move constructor taking the argument of
    // type given (an object of t; an lvalue's a reference) as well as a constructor template whose
    // parameter is pt (a reference to t) or better: the tie goes to the implicit one, no template
    // ([over.match.best]). The implicit move constructor is declared when c declares no copy
    // constructor, copy or move assignment and no destructor; the implicit copy constructor when c
    // declares none ([class.copy.ctor] 6 and 8).
    bool implicitCopyOrMoveTakes(ClassDecl* c, const Ty* t, const Ty* pt, const Ty* given, Node* at);

    // Runs f, a constructor of class t that takes a reference to a t (args: its template arguments, the class's among them), for
    // the object at dst with the one at src, any further parameters given their default arguments (`T(const T& other, i32
    // depth = 0)`).
    void callCopyOrMove(FunctionDecl* f, const TemplateArgs& args, const std::string& dst, const std::string& src, const Ty* t, Node* at);

    // Whether source, an object of class t or of a class derived from t (`W c = a;`, `take(a)`, `return this.held;`, `[a]`,
    // `for (W w : ws)`), initializes a t by a constructor template, which overload resolution among the constructors takes over
    // the copy and move constructors (constructFrom) in every initialization from such an object ([dcl.init] 17.6.2): a
    // non-const lvalue of t that it takes as t& (a forwarding `template<typename T> W(T&&)`), bound better than by the copy
    // constructor's const t& ([over.ics.rank] 3.2.6); an xvalue of t that it takes as t&& where t has no move constructor, or a
    // const one, which it takes as const t&& and no move constructor takes; an object of a derived class, which
    // chooseConstructor gives it where it binds the object better than the copy and move constructors (as itself: T&& as D&),
    // not where it takes a reference to t as they do. constructInto then runs that constructor, as it does for `W c(a)`.
    // copyInit: only a constructor that converts (one marked implicit) is a candidate.
    bool constructorTakesObject(const Ty* t, Expr* source, Node* at, bool copyInit);
    // The same for an object that presents itself as given (an element of a loop, a variable a lambda captures): the template
    // that takes it, with its template arguments, null for none.
    FunctionDecl* constructorTakingObject(const Ty* t, const Ty* given, Node* at, bool copyInit, TemplateArgs& args, bool* ambiguous = nullptr);

    // Builds an object of class cls at dst from the object of type objectTy at addr, an lvalue (one that objectTy says is an
    // rvalue reference's, an xvalue), as `T x(object);` would (copyInit: `T x = object;`): a copy (a move), or by the
    // constructor that takes it better (constructorTakesObject).
    void constructFromPlace(const std::string& dst, const Ty* cls, const std::string& addr, const Ty* objectTy, Node* at, bool copyInit);

    // Makes the object of class, typed union or closure t at dst from the one at src, which presents itself as given: by the
    // constructor of t that overload resolution chooses, its own or an implicit one (GlobalScope::objectCopy), base by base and
    // member by member; an error where none does. A constructor template that takes the object better is looked for before
    // (constructorTakesObject).
    void constructFrom(const std::string& dst, const std::string& src, const Ty* t, Given given, Node* at);

    // The same by a constructor template that converts too, where that takes the object better: copy-initialization, a parameter's.
    void constructFromGiven(const std::string& dst, const std::string& src, const Ty* t, Given given, Node* at);

    // The same of an object that ends: a temporary.
    void moveConstruct(const std::string& dst, const std::string& src, const Ty* t, Node* at);

    // The same of a local of t that is returned or thrown, by its name (implicitlyMovableLocal): as an object that ends or,
    // where overload resolution finds no constructor for that, as the lvalue it is ([class.copy.elision] 3).
    void constructFromLocal(const std::string& dst, Expr* local, const Ty* t, Node* at);

    // Makes the object of class t at addr from v, the value of e, an object of t (or, converted to t already, of a class derived
    // from it): a temporary is moved there, any other is copied or moved as e gives it.
    void constructFromValue(const std::string& addr, Value v, Expr* e, const Ty* t, Node* at);

    // Makes the object of class t at addr of e, an object of a class, by what takes it best of t's constructors, its copy and
    // move constructors among them, and the conversion functions of e's class (objectFromOf). False, nothing made, where none
    // of them takes e: a struct is made by its members then (design.md 30).
    bool constructFromObject(const std::string& addr, const Ty* t, Expr* e, Node* at, bool copyInit);
    // The same by from, chosen.
    void constructBy(const std::string& addr, const Ty* t, Expr* e, const GlobalScope::ObjectFrom& from, Node* at, bool copyInit);
    // The conversion function chosen for the object e, which gives an object of a class derived from the one that is made of it:
    // `static_cast<Derived>(e)` stands for that object (constructFromConversion), and this function makes it.
    struct ConversionChoice
    {
      const Expr* e = nullptr;
      GlobalScope::ObjectFrom from;
    };
    ConversionChoice conversionChoice;

    // Makes the object of class t at addr by from, a conversion function of the class of e: one giving a t builds it there, else
    // it is made of what the function's result refers to, as its type says, whatever the function is called on.
    void constructFromConversion(const std::string& addr, const Ty* t, Expr* e, const GlobalScope::ObjectFrom& from, bool copyInit, Node* at);

    // Calls use with an expression that names the object of type objectTy at addr, an lvalue or (ends) one that ends.
    void withObjectAt(const std::string& addr, const Ty* objectTy, bool ends, Node* at, const std::function<void(Expr*)>& use);

    // Whether class c (of type t) declares a move assignment (assignment) or a move constructor
    // (`= default` and `= delete` ones included): what deletes C++'s implicit copy members.
    bool declaresMoveMember(ClassDecl* c, const Ty* t, bool assignment, Node* at);

    // Constructs the object at dst from the one at src base by base and member by member (bitwise when nothing needs
    // destruction), each given to its own constructor as given says (GlobalScope::partGiven).
    void memberwiseConstruct(const std::string& dst, const std::string& src, const Ty* t, Node* at, Given given);

    // Makes the object of type t at dst from the one at src, which presents itself as given, as a part of a whole: a base, a
    // member, an array's element, a closure's capture, a typed union's alternative. Constructs it (a direct-initialization: a
    // constructor template that takes it better runs), or assigns to it (assign: moves where given is Given::Ending). Each part
    // is a full-expression: what the default arguments of its constructor made is destroyed before the next part
    // ([class.temporary] 5).
    void transferPart(const std::string& dst, const std::string& src, const Ty* t, Node* at, Given given, bool assign = false);

    // Whether a constructor template takes the object of type t (an array: an element of it), or a part of it, however deep,
    // better than the copy and move constructors (constructorTakesObject), so that its bytes copied are no copy of it. And
    // whether one takes a part of t, whose parts present themselves as given.
    bool templateTakes(const Ty* t, Given given, Node* at);
    bool templateTakesPart(const Ty* t, Given given, Node* at);

    // Copies or moves the array of type t at src into the one at dst, constructing (assign: assigning)
    // element by element, each through its own copy or move: a member `T items[N]` of a class whose
    // copy or move is memberwise (the library's Array<Vector<T>, N> returned by value; bitwise, the
    // vectors were freed twice). One after the other for a few, in a loop for more; an array of what
    // needs no destruction and copies (assigns) bitwise is copied bitwise (a `Counted cs[2]` whose
    // copy constructor counts is copied by it).
    void transferArray(const std::string& dst, const std::string& src, const Ty* t, Node* at, Given given, bool assign);

    // The object of class t at dst assigned the one at src, which presents itself as given: by t's own operator= that takes it so,
    // where one does, else by the implicit (or defaulted) one, base by base and member by member.
    void assignObject(const std::string& dst, const std::string& src, const Ty* t, Node* at, Given given);
    // The same by the operator= that overload resolution chooses, as for `a = b` of the two objects (GlobalScope::otherAssignment).
    void assignByOther(const std::string& dst, const std::string& src, const Ty* t, Node* at, Given given);

    // Whether class t declares an operator= of its own (`using Base::operator=;` included): one that
    // does not has implicit ones (memberwise), which hide its bases'.
    // Whether class t declares an operator= of its own, or brings a base's in by a using-declaration;
    // usingOnly: only the latter.
    bool declaresAssignment(const Ty* t, Node* at, bool usingOnly = false);

    // Whether assigning an object of class t from an rvalue (move) or a const lvalue resolves to a deleted
    // operator=: its own deleted one, the implicit copy assignment a declared move member deletes, or an
    // implicit (or defaulted) one whose base or member cannot be assigned so ([class.copy.assign] 7). An
    // implicit or defaulted move assignment C++ defines as deleted is no candidate ([over.match.funcs] 8):
    // the copy assignment takes the rvalue. (Reference and const members, which delete both, are the
    // checker's errors: Walker::deletedAssignment decides the same rules for them.)
    bool assignmentDeleted(const Ty* t, bool move, Node* at, int depth = 0);

    // Whether a base or member (an array's element) of class t cannot be assigned from an rvalue (move) or
    // a const lvalue (assignmentDeleted): what defines t's implicit move (copy) assignment as deleted.
    bool partAssignmentDeleted(const Ty* t, bool move, Node* at, int depth = 0);

    // Assigns the object at src to the one at dst base by base and member by member, each part presenting itself as given to its own
    // assignment.
    void memberwiseAssign(const std::string& dst, const std::string& src, const Ty* t, Node* at, Given given);

    // Initialises the object/scalar at addr of type t from an initializer expression,
    // constructing in place where the expression is a temporary.
    // Whether the conditional c is a value of class t (`c ? T(1) : make(2)`, `c ? make() : lvalue`, `c ? std::move(a) : b`,
    // `c ? "none" : name` of a String): the branch taken initializes in place the object that c initializes ([expr.cond] 7).
    // Not two lvalues or two objects that end, one of which c is, nor a value of another class, which is converted.
    bool conditionalValueOf(ConditionalExpr* c, const Ty* t, Node* at);
    // e as a built-in comma, in parentheses or not (`(x, T(4))`), as binary() evaluates it: its left
    // operand, then its right one, which is the result. Null for anything else, among them a comma
    // that calls a class's or an enumeration's comma operator.
    BinaryExpr* builtinComma(Expr* e);

    // context Copy: `T x = init;`, an argument, a return, a reference's temporary: a converting
    // constructor that makes t of init's value is no explicit one (direct-initialization's are), nor is
    // a class's conversion to a scalar t; Direct: `T x{init}`, whose conversion to bool takes an
    // explicit operator bool (ConversionContext).
    void initializeFrom(const std::string& addr, const Ty* t, Expr* init, Node* at, ConversionContext context = ConversionContext::Unknown);
    // The context of an initialization by its form: direct (`T x{v}`, a member initializer) or a copy (`T x = v;`,
    // `T x = {v};`, a default member initializer with `=`).
    static ConversionContext initializationContext(bool direct) { return direct ? ConversionContext::Direct : ConversionContext::Copy; }

    // t with the template parameters of the instantiation being emitted replaced by their
    // arguments, for an expression the type checker typed with a parameter left in.
    const Ty* withCurrentArgs(const Ty* t, int depth = 0);
    // t when it is an enumeration of a class template's instance (`S<long long>::Dir`), as the code
    // emitted now binds its arguments, unqualified; otherwise null. Its methods are that instance's.
    const Ty* enumInstance(const Ty* t);

    // Whether a temporary of class t may move to the object it initialises bitwise, as if it had been
    // built there (C++17 builds a prvalue in its object; kpp may build it in a slot of its own first):
    // no user-provided copy or move constructor in the class, its bases or its members. A class with
    // one may keep its own address somewhere: IDConnector hands `this` to its resolver, and its move
    // constructor gives the resolver the new address (a bitwise move left the resolver writing to the
    // dead temporary: assignPrototypeIDs then deleted garbage).
    std::unordered_map<const Ty*, bool> bitwiseRelocation; // this emitter's answers
    bool relocatesBitwise(const Ty* t, Node* at, int depth = 0);
    // Whether e, no lvalue and of no reference type, is what an operator function gives by value: `-b`, `b + c`, `b[i]`, a fold's last step.
    static bool isOperatorResult(const Expr* e);

    // Whether objects of type t are assigned bitwise: no copy or move assignment of its own (written,
    // not defaulted) in the class, its bases or its members (GenericTargetable's `operator=` keeps
    // the object's own targeters).
    std::unordered_map<const Ty*, bool> bitwiseAssignment;
    bool assignsBitwise(const Ty* t, Node* at, int depth = 0);

    // Whether class t has a move or copy constructor that is not deleted (an implicit one counts).
    bool movableByConstructor(const Ty* t, Node* at) { return objectCopyOf(t, Given::Ending, at).how.by != GlobalScope::ObjectCopy::By::Refused; }

    // A temporary that is used to initialise an object is moved there and no longer destroyed:
    // bitwise when its class allows it (relocatesBitwise), else by its move (or copy) constructor,
    // and the temporary destroyed then (a class that can be neither moved nor copied: bitwise, as
    // C++17 builds such a prvalue in its object).
    void moveTemporary(const std::string& dst, Value src, const Ty* t, Node* at);

    std::string newObjectSlot(const Ty* t, Node* at);

