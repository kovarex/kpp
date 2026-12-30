// The driver: a compile server's incremental builds: bodies and functions grafted into the kept
// build (steps 3b and 4); the declarations, in namespace driver (Driver.hpp includes this), the
// definitions in BodyGraft.cpp (main.cpp split, stage 2, 2026-11-05, moved without a change).
  // ---- A request whose files changed only inside function bodies (docs/compile-speed.md, "What an edit builds again") ----


  // A token's identity for comparing two versions of a file: its kind, and its symbol or spelling.
  bool sameToken(const Token& a, std::string_view ta, const Token& b, std::string_view tb);


  // The bodies of the functions decls declare (members of namespaces, classes and enums included), a constructor's with its
  // member initializers. False when one cannot be told apart (a body that is no `{...}`).
  bool collectBodies(Span<Decl*> decls, const std::vector<Token>& tokens, bool inTemplate, std::vector<Body>& out);


  // One changed file of the kept build, checked to have changed inside eligible function bodies
  // only: its new text and tokens, and which bodies changed (indexes into the paired body lists).
  struct ChangedFile
  {
    size_t index = 0;
    std::string text;
    LexResult lexed;              // the new text's, as the lexer gave them
    std::vector<Token> tokens;    // as the parser left them (filtered, `>>` split)
    std::unique_ptr<ParsedFile> parsed;
    std::vector<Body> oldBodies, newBodies;
    std::vector<size_t> changed;
    std::vector<std::pair<BinaryExpr*, Decl*>> casts; // the `(HANDLE) -1` put in (castsPutIn, by graftBodies)
  };


  // Whether a file's parse errors are all inside function bodies (bodies, sorted by their opening
  // brace), each of which the parser ended at its closing brace: the parser recovers inside a block
  // up to its end, so the declarations around such a body are what the tokens around it say, as in
  // a file without the error. A body that does not parse (a line half typed) is grafted with what
  // the parser recovered: its errors are the build's (no code is generated), the rest of the file
  // stays the kept tree.
  bool errorsInBodies(const ParsedFile& parsed, const std::vector<Body>& bodies);


  bool bodiesOnly(Build& kept, size_t i, std::string text, ChangedFile& out, std::string& why);


  // Where each of a file's old tokens is in its new tokens (UINT32_MAX: gone), by a diff of the two
  // token streams (Myers', on the stretch between the common prefix and suffix). False when the
  // versions differ too much for a diff worth keeping.
  bool tokenMap(const std::vector<Token>& a, std::string_view ta, const std::vector<Token>& b, std::string_view tb, std::vector<uint32_t>& map);


  // A function a file declares outside any body, with the declaration it is a member of (null at
  // the file's top level) and whether a template encloses it.
  struct DeclaredFunction
  {
    FunctionDecl* f;
    Decl* container;
    bool templated;
  };


  // A class's data member (step 4's layout edits), with its class and whether a template encloses it; or a variable of a
  // namespace (its top level: no container), which collectFunctions collects too.
  struct DeclaredMember
  {
    VariableDecl* v;
    Decl* container;
    bool templated;
  };


  void collectFunctions(Span<Decl*> decls, Decl* container, bool inTemplate, std::vector<DeclaredFunction>& out,
                        std::vector<Decl*>& containers, std::vector<DeclaredMember>* members = nullptr);


  // An alias, a static_assert or a `;` alone a file declares in a namespace (its top level: no container) or a class, with
  // whether a template encloses it. Not `super`, which the parser declares.
  struct DeclaredAside
  {
    Decl* d;
    Decl* container;
    bool templated;
  };


  void collectAside(Span<Decl*> decls, Decl* container, bool inTemplate, std::vector<DeclaredAside>& out);


  // Whether one can come or go with what reads its name found (an alias's), or with nothing but its own walk (a static_assert,
  // a `;`): of a namespace or a class that is no template's, under no `when`; an alias that is no template's, for the whole
  // program and not deprecated; a static_assert with no lambda in it (a lambda is numbered in its file).
  bool plainAside(const DeclaredAside& d);


  // Points every node of a kept file at its new tokens: its declarations' nodes, and the copies
  // instances made of them (they index the file's tokens too); skip: nodes dropped with the old
  // version, staleSources: the declarations whose instances are copied anew (their old copies
  // are dropped). False, with why, when a node's token has no place in the new version or an
  // anonymous class's name is another number there.
  bool remapKeptFile(Build& kept, ParsedFile& file, const std::vector<uint32_t>& map, const std::unordered_set<Node*>& skip,
                     const std::unordered_set<const Decl*>& staleSources, const ParsedFile& fresh, std::string& why);


  // Moves the new bodies into the kept declarations. The file takes its new tokens and text: every
  // node it keeps is pointed at the new tokens (through a diff of the two versions), and each
  // changed function takes its new body from the new parse, whose arena the kept build keeps. The
  // declaration objects, which the rest of the program points at, stay. False (the kept build is
  // then unusable) when a kept node's token has no place in the new version.
  bool graftBodies(Build& kept, ChangedFile& c, std::string& why);


  // ---- Functions added, removed or changed (docs/compile-speed.md, "What an edit builds again") ----

  // A file whose changes are whole functions (added, removed, or changed and so both): which, and
  // where each added one goes among the kept declarations.
  struct FunctionChange
  {
    size_t index = 0;
    std::string text;
    LexResult lexed;
    std::vector<Token> tokens;
    std::unique_ptr<ParsedFile> parsed;
    std::vector<uint32_t> map;                          // the kept tokens' places in the new ones
    std::vector<std::pair<FunctionDecl*, Decl*>> removed; // kept functions, with the kept declaration they are members of
    std::vector<std::pair<FunctionDecl*, Decl*>> added; // new functions, with the kept declaration they belong to
    // Functions whose definition alone changed (the kept one, the new parse's), which keep their declaration and take the new one's.
    std::vector<std::pair<Body, Body>> bodies;
    std::vector<std::pair<VariableDecl*, ClassDecl*>> removedMembers; // kept data members, with their kept class
    std::vector<std::pair<VariableDecl*, ClassDecl*>> addedMembers;   // new data members, with the kept class they go into
    std::vector<std::pair<VariableDecl*, Decl*>> removedVariables; // kept variables of namespaces, with their kept namespace (null: the top level)
    std::vector<std::pair<VariableDecl*, Decl*>> addedVariables;   // new variables of namespaces, with the kept namespace they go into
    std::vector<std::pair<ClassDecl*, Decl*>> removedClasses; // kept classes taken out whole, with the kept namespace they are in (null: the file's top level)
    std::vector<std::pair<ClassDecl*, Decl*>> addedClasses;   // new classes put in whole, with the kept namespace they go into
    std::vector<std::pair<EnumDecl*, Decl*>> removedEnums; // kept enumerations and explicit types taken out whole, with their kept namespace or class (null: the top level)
    std::vector<std::pair<EnumDecl*, Decl*>> addedEnums;   // new ones put in whole, with the kept namespace or class they go into
    // An enumeration whose enumerators changed (plainEnum), kept: its first `kept` enumerators are as they were, the ones after
    // them taken out, and the new parse's after them put in.
    struct EnumEdit
    {
      EnumDecl* enumeration;
      size_t kept;
      std::vector<EnumeratorDecl*> removed; // the kept enumeration's
      std::vector<EnumeratorDecl*> added;   // the new parse's
    };
    std::vector<EnumEdit> enumEdits;
    // Aliases, static_asserts and a `;` alone, taken out and put in, each with its kept namespace or class (null: the top level).
    std::vector<std::pair<Decl*, Decl*>> removedAside, addedAside;
    // Blocks of namespaces (a suite's too) taken out and put in, an outer one before those in it, each with the block it is in, a kept
    // one or one put in (null: the top level). What they declare is among the declarations taken out and put in.
    std::vector<std::pair<NamespaceDecl*, Decl*>> removedNamespaces, addedNamespaces;
    // The names of the classes, enumerations and aliases put in, each with the kept namespace or class it is in (null: the top level)
    // and what the log says where something else there has it: looked at once every file's edit is known, as another file's may take
    // out what had it (namesPutInStand).
    struct AddedName
    {
      Decl* container;
      uint32_t name;
      const char* elsewhere;
    };
    std::vector<AddedName> addedNames;
    // Where the edit put in, moved or took out an access label (`private:`), the classes it keeps, with the new parse's: a member's
    // access is its label's. The kept members that have another one now (graftFunctions), with their class.
    std::vector<std::pair<ClassDecl*, ClassDecl*>> classes;
    std::vector<std::pair<Decl*, ClassDecl*>> accessChanged;
    std::vector<std::pair<BinaryExpr*, Decl*>> casts; // the `(HANDLE) -1` put in (castsPutIn, by graftFunctions)
  };


  // A class a file defines in a namespace (its top level, a namespace's, a suite's), or in a class, at any depth, by a declaration of its own
  // (not `struct { ... } inner;`), with the declaration it is in (null at the top level) and whether a template holds it. A class comes before
  // those in it.
  struct DeclaredClass
  {
    ClassDecl* c;
    Decl* container;
    bool templated;
  };


  void collectClasses(Span<Decl*> decls, Decl* container, bool inTemplate, const std::vector<Token>& tokens, std::vector<DeclaredClass>& out);


  // Whether a class can come or go whole with what reads its name found (its name's readers, the declared types that read it,
  // the instances made for it): one written `class X ... { ... };` in a namespace (a fixture test's, parseTest) or in a class whose
  // members come and go one by one, no template, union, typed union or explicit type, not private to its file. What it declares comes
  // and goes with it: its data and static members, its functions and function templates, defined in it (no out-of-line definition to
  // attach), its friends, and its nested types, each a class or an enumeration that can (wholeEnum). None of them deprecated, none an
  // anonymous class, a class template or a `using enum`. Not one written with a qualified name, `class First::Resolver { ... };`,
  // another class's nested class: the index makes its name the last part and its parent First (GlobalScope::finishIndex), so a kept
  // one is told by its parent, not its container.
  bool plainClass(const DeclaredClass& d, const std::vector<Token>& tokens);


  // An enumeration or an explicit type (`using Checked = explicit bool;`: EnumDecl::isExplicitType) that a file defines in a namespace
  // or in a class, at any depth, with the declaration it is in (null at the top level) and whether a template holds it.
  struct DeclaredEnum
  {
    EnumDecl* e;
    Decl* container;
    bool templated;
  };


  void collectEnums(Span<Decl*> decls, Decl* container, bool inTemplate, std::vector<DeclaredEnum>& out);


  // Whether an enumeration or an explicit type can come or go whole, as a class can (plainClass): an enum class of a namespace or of a
  // class whose members come and go one by one, with a name of its own, no template's, not private to its file or under a `when`, and
  // each of its functions defined in it, none a friend. The members the parser declares in it (str(), values, checkValid() ...) come and
  // go with it.
  bool wholeEnum(const DeclaredEnum& d, const std::vector<Token>& tokens);


  // The diff's insertions and deletions (tokenMap's) slid along the equal tokens around them to where declarations begin and
  // end: tokenMap's common prefix takes a test added before another for the other's first token (both start `class` or
  // `void`), which then had no contiguous place, so that the other was taken out and added again with the one added.
  // starts: per token of each version, whether a declaration of its namespaces or classes starts there (its attributes
  // included) or one ends just before it (its `;` included).
  void alignToDeclarations(const std::vector<Token>& a, std::string_view ta, const std::vector<Token>& b, std::string_view tb,
                           const std::vector<bool>& boundsA, const std::vector<bool>& boundsB, std::vector<uint32_t>& map);


  // One past a data member's last token, its `;` included (the parser ends the declaration before it).
  uint32_t memberEnd(const VariableDecl* v, const std::vector<Token>& tokens);


  // Whether a data member can come, go or change with what reads it found (its name's readers, its
  // class's member list's, its declared type's): one of a plain class's (no template, no union, no
  // typed union, no lambda's closure), not static (a global), no alias or friend. (A declaration of
  // several declarators comes or goes whole: functionsOnly pairs them a declaration at a time.)
  bool plainDataMember(const DeclaredMember& d);


  // Whether a static data member can come or go with what reads its name found: one of a plain class (as plainDataMember's), no
  // thread_local one, one to its declaration (same: the declarators of the edit's list at its first token). No class's layout holds it;
  // --debug-info's class type lists it. A constant is data where code names it; what is built at startup is built named or not. One with a
  // definition outside its class (`i32 Table::made = 7;`) is attached to it by a whole index alone.
  bool plainStaticMember(const DeclaredMember& d, const std::vector<Token>& tokens, const std::vector<const DeclaredMember*>& same);


  // Whether a variable of a namespace (its top level too) can come or go with what reads its name found: one that no template
  // declares, private to its file or not, no thread_local or `extern` one, one to its declaration (as plainStaticMember's). Constant
  // data codegen defines where code that is emitted names it; one built at startup it builds, named or not (Build::addedGlobals).
  bool plainVariable(const DeclaredMember& d, const std::vector<Token>& tokens, const std::vector<const DeclaredMember*>& same);


  // Whether a function can come or go without anything but its name's readers seeing it: no
  // template, no virtual or special member (layouts, vtables and traits read those without a
  // lookup), no friend. What its body gives, a deduced return type, a constant (a constexpr one) or a class
  // declared in it, only what named the function has. allowed: the flags among those that it may have (plainOverride's).
  bool plainFunction(const DeclaredFunction& d, uint32_t allowed = 0);

  // Whether a function template can come or go as a plain function does: one of a namespace (its top level too) or of a class whose
  // members come and go one by one, defined where it is declared, with a name of its own (no explicit specialization or out-of-line definition),
  // and plain otherwise (its template header counts as its declaration's, so an edit of it takes it out and adds it). What
  // reads it names it: a call's overload set, which an added template may take, and what asked for an instance of one taken
  // out, whose instances go with it (GlobalScope::recheckInstancesOf's removed; codegen's definitions of them, rebuildLLVM).
  bool plainFunctionTemplate(const DeclaredFunction& d);

  // Whether a function is an override, or a virtual function its class introduces, that can come or go as a plain function
  // does, but for its class's tables, which its class's layout made again makes anew (incrementalBuild): a member function
  // of a plain class said `override` or `virtual` (or both), neither pure nor final nor a destructor, and plain otherwise, or
  // such a function's definition outside its class (one taken out: it has its declaration's `virtual`). What it overrides is
  // checked once grafted (GlobalScope::overriddenFunctions; one it introduces overrides nothing: virtualIntroduced).
  bool plainOverride(const DeclaredFunction& d);


  bool functionsOnly(Build& kept, size_t i, std::string text, FunctionChange& out, std::string& why);


  // The list of a declaration's members (or the file's top level) with the removed functions taken
  // out and the added ones put in, in the order a parse of the new text gives: of their tokens, and a
  // class's (cls) members the parser makes after its own last (madeAfterMembers).
  Span<Decl*> withFunctions(Span<Decl*> list, const std::unordered_set<const Decl*>& removed, const std::vector<Decl*>& added,
                            Arena& arena, const ClassDecl* cls = nullptr);


  // Takes the removed functions out of the kept file and its index, points what it keeps at the
  // new tokens, and grafts the added functions in, which indexGrafted indexes once every file's are.
  // False (the kept build is then unusable) when that needs what only a whole index gives.
  bool graftFunctions(Build& kept, FunctionChange& c, std::string& why);


  // Indexes what the edits of every file put in, attached as finishIndex attaches it: the types before the functions, whichever file
  // has them (a function template's `template<Kind K>` is a constant or a constrained type by what Kind names). False as graftFunctions.
  bool indexGrafted(Build& kept, std::deque<FunctionChange>& edits, std::string& why);


  // The kept build again with the files' new texts, when they changed inside eligible function
  // bodies only: those bodies parsed and checked again and nothing else, then the reports and
  // codegen as a build from scratch runs them. False when the request is no such build: it is built
  // from scratch then (keptChanged: the kept build was changed on the way, and is dropped; textBroken: only the errors of a
  // file's new text, a brace never closed, kept it from being followed, and the kept build is as it was).
  // headersSame: the C import's headers are as the kept build read them (lastImportStamps). now: the request's build, whose files are
  // read (those of its textsKept are the kept build's, not compared again) and, where a file joined the program or left it, named
  // (Build::lambdaTags, packages). keptAt: each of the program's files' place in the kept build's list, size_t(-1) for one that joined;
  // once the kept build is changed, their places in it as it is then, with the ones that joined.
  bool incrementalBuild(Build& kept, Build& now, std::vector<size_t>& keptAt, double collectTime, bool headersSame, bool& keptChanged,
                        bool& textBroken);
