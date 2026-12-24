// struct Emitter's members: function definitions and startup globals: the declarations, part of the
// struct's body, included in it in Codegen/Emitter.hpp; the definitions in FunctionDefinitions.cpp
// (codegen.cpp split, stage 2, 2026-11-05, moved without a change).
    // --- function definitions ---

    // Whether emitting f re-types its nodes in place, once per element of a pack expansion (f or
    // its class has a parameter pack) or of a `for constexpr` (design.md 8.2), in its body or, for an
    // instantiation's copy, in a lambda's there (whose nodes are f's): such a function is emitted from
    // a private copy.
    bool retypedPerElement(FunctionDecl* f);
    std::unordered_map<const Stmt*, bool> forConstexprIn; // this emitter's answers of containsForConstexpr, by function body
    // Whether n (a statement or an expression) has a `for constexpr`, or (intoLambdas) a lambda in it has one.
    static bool containsForConstexpr(Node* n, bool intoLambdas = true, int depth = 0);
    // The parameters of f its code only reads: scalars taken by value whose every use takes the value, never a place
    // (written, bound to a reference, its address taken), as far as the walk knows; none in a function emitted per element.
    std::unordered_set<const Decl*> onlyReadParameters(FunctionDecl* f);

    // (spelledOverride: its debug name, Instantiation::spelled)
    void emitFunction(FunctionDecl* original, const TemplateArgs& args, const Ty* classTy, const std::string& nameOverride = "",
                      const std::string& spelledOverride = "");

    // A static_assert the checker left to the layouts (`static_assert(sizeof(Pair) == 16)`): its
    // condition under the instance's arguments, with sizes and alignments as laid out. A false one is
    // the checker's error ("static assertion failed"); a layout that fails reports itself.
    void checkLayoutAssert(const GlobalScope::LayoutStaticAssert& a);

    // Out-of-line member definitions (`void Text::split(...) {}`, `Flow::~Flow() = default;`, those
    // of class templates too) take `static`, `virtual` and `= default` from their declarations, and
    // the declarations `= default` from them, before any function is emitted: emitters on several
    // threads read these flags.
    void settleDefinitionFlags(Span<Decl*> decls);

    // The program's globals that C++ builds at startup whether anything reads them or not: a static
    // member whose initializer registers something (`bool FontBank::loaderRegistered =
    // PrototypeLoader::registerPlainLoader(...)`, read by nobody: the game's prototype loaders were
    // never registered). Variables of namespaces and static data members of classes that are no
    // templates, with an initializer that is no literal, or of a class type without one; for an
    // out-of-line definition, the declaration in the class (the one uses name).
    void collectStartupGlobals(Span<Decl*> decls, std::vector<VariableDecl*>& out);

    void considerStartupGlobal(VariableDecl* v, std::vector<VariableDecl*>& out);
    // Whether d is the explicit specialization of a variable template (`template <> i32 counter<i64> = 5;`).
    static bool specializesVariableTemplate(const Decl* d);
    // An error where the initializer of v, one, is no constant: a variable template built at startup is not supported yet,
    // which where the code names one variableTemplateObject says. Until 2026-12-22 one that nothing named was never built,
    // silently.
    void requireConstantSpecialization(VariableDecl* v);

    // The static data members of class instance cls, and of the classes nested in it, that an explicit instantiation builds
    // at startup (`template struct Registry<int>;`, as C++ instantiates every member): those with an initializer that is no
    // literal, or of a class type that needs constructing.
    void collectInstanceStartupGlobals(const Ty* cls, std::vector<std::pair<VariableDecl*, const Ty*>>& out);
    // One of them, v (`template i32 Registry<i32>::loaded;` asks for it alone); not one the program specializes for the
    // instance, which is a global of its own, built where it is written: that is what specialized asks for.
    void considerInstanceStartupGlobal(VariableDecl* v, const Ty* cls, std::vector<std::pair<VariableDecl*, const Ty*>>& out, bool specialized = false);

    // A global collectStartupGlobals found (or a static data member of the class instance classTy
    // collectInstanceStartupGlobals did): defined, and its startup function registered, as if a
    // function had read it. Its errors are its own (globalFor reports them).
    // Where the startup function of the global being defined runs, when not where it is defined (globalForOnce: an explicit
    // instantiation's static member's, Shared::instanceStartupPlaces; one built first of all).
    std::optional<Shared::Startup> startupAt;
    void emitStartupGlobal(VariableDecl* v, const Ty* classTy = nullptr);

    void collectFunctions(Span<Decl*> decls, std::vector<FunctionDecl*>& out);

    // Whether the build emits f as one of the program's own functions (collectFunctions reaches it):
    // a definition outside templates and outside function bodies (a local class's functions are
    // emitted where they are used).
    bool isProgramFunction(FunctionDecl* f);
