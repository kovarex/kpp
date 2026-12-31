// struct Emitter's members: debug information (--debug-info): metadata ids, files, types,
// variables, the classes' composites and the line tables: the declarations, part of the struct's
// body, included in it in Codegen/Emitter.hpp; the definitions in DebugInfo.cpp (codegen.cpp split,
// stage 2, 2026-11-05, moved without a change).
    // --debug-info: a metadata id in a function's text. Each function numbers its own from 0 (its
    // DISubprogram), always ten digits wide, and module assembly (renumberDebugIds) makes them the
    // module's, in place: the text does not depend on where the function lands.
    static std::string debugId(uint32_t local);

    std::unordered_map<const ParsedFile*, std::string> debugFiles; // a file's DIFile, its absolute path
    std::unordered_map<const ParsedFile*, std::string> programPaths; // a file's path as the program's text holds it

    // The path an assertion's message and a CallerLocation give for a file: --file-prefix-map's
    // (programPath), the debug info keeping the path itself (debugFileOf).
    const std::string& programPathOf(const ParsedFile* file);

    const std::string& debugFileOf(const ParsedFile* file);

    // A metadata string's text: `\` and `"` and control characters as \XX.
    static std::string metadataString(std::string_view s);

    // --debug-info: the placeholder that names a type's metadata in a definition's text (`!T` and the
    // key's 16 hex digits, as wide as module assembly's id and its padding: appendDebugTypes).
    static std::string debugTypePlaceholder(uint64_t key);

    // --debug-info with variables: the `identifier:` of the type whose IR spelling this is, quoted: the 16 hex
    // digits of the spelling's hash, which is debugType's key. An identifier is what one module's declaration of
    // a class finds another module's definition by (CodeView's unique name), and nothing shows it: a debugger
    // names a type by its name. Until 2026-11-25 it was the spelling itself, the type's whole name a second time
    // in every declaration.
    static std::string debugTypeIdentifier(const std::string& spelling);

    // --debug-info with variables: the placeholder of type t's metadata, made the first time any
    // emitter names the type (Shared::debugTypeShards). Its key is its IR spelling's hash (irString tells
    // every type apart: a class's path, its template's arguments, where a local class is declared).
    const std::string& debugType(const Ty* t);

    // --debug-info with variables: a node shared like a type's (its placeholder, Shared::debugTypeShards),
    // made once a build by its spelling (make gives its text, node 0 the node), each module that names
    // it holding it once (appendDebugTypes).
    std::string debugSharedNode(const std::string& spelling, const std::function<std::string()>& make);
    // file's DIFile: with variables a shared node, which every definition, block, variable and global of
    // the file names (until 2026-11-07 each definition wrote the file twice in its DISubprogram and once
    // more as a node of its own: 74 MB of the game's 662 MB of debug metadata); otherwise the node itself,
    // written where it is named (debugFileOf).
    const std::string& debugFileNode(const ParsedFile* file);
    // The object pointer type of class cls's member functions (`this`, DIFlagArtificial |
    // DIFlagObjectPointer), shared: one node for every function of cls (until 2026-11-07 one per
    // member function declaration and definition, 529,000 nodes and 75 MB of the game's debug metadata).
    const std::string& debugObjectPointer(const Ty* cls);
    // What this emitter asked for in the build's generation of Shared::debugTypeShards (debugGeneration): each
    // type's placeholder by its type, each object pointer's by its class, each file node's by its file (the texts
    // are Shared::debugTypesAsked's and its kin's, which one emitter's first ask makes for all).
    // Asked again, the answer is here, without the spelling, its hash or the shared lock that every
    // emitter's other work takes too: debugType alone was asked millions of times in the game's debug
    // build (each variable, and each member function's class, result and parameters in homeDebugClasses).
    // The answers are the same either way: a placeholder depends on the spelling alone, and each is made
    // once a generation, by whichever emitter asks first.
    FlatMap<const Ty*, const std::string*> debugTypesAsked, debugObjectPointersAsked;
    FlatMap<const ParsedFile*, const std::string*> debugFilesAsked;
    uint32_t debugAskedGeneration = UINT32_MAX;
    void debugAskedThisGeneration();
    // Frees the answers above once a build is done: a kept session's next build is a new generation, whose first ask clears
    // them unread, so the session would keep them for nothing until then.
    void forgetDebugAsks();

    // A type's name in the debug information (and so in the .natvis, which takes the classes' from
    // CodegenResult::debugClasses): kpp's (TypeTable::toString, qualified) with closing angle
    // brackets kept apart, `RbNode<Pair<String, int32> >`, as MSVC's PDBs write them. Visual Studio's
    // expression evaluator reads `>>` as a shift, so it could not name, cast to or match a natvis
    // rule to a type whose name ends two template argument lists at once.
    static std::string debuggerTypeName(std::string name);

    // A class's name there: debuggerTypeName of its qualified name, or `Item^` for the library's
    // UniquePtr<Item> with its default deleter (design.md 20), as the program writes it and errors
    // print it (TypeTable::toString's unqualified form). Visual Studio's Watch and Locals show it as
    // the type. A class declared in a class template has each class's arguments after it,
    // `IntrusiveListImplementation<T, Tag, true, false>::List`, as C++ names it.
    std::string debuggerClassName(const Ty* t) const;

    // The debugger's spelling of types (DebuggerSpelling, TypeTable.hpp) that debug names take, debuggerClassName's and the
    // functions' (FunctionBody::spelledName): an empty pack among a class's arguments as nothing, a specialisation's instance
    // with the arguments that made it, found again from what the specialisation writes (`ThreadArguments<First, Rest...>`
    // with First = Loader* and Rest empty is `ThreadArguments<Loader*>`), once per type.
    struct DebuggerNames final : DebuggerSpelling
    {
      explicit DebuggerNames(Emitter& e) : e(e) {}
      std::string specialisationArguments(const Ty* t) const override;
      std::string specialisationWritten(const Decl* spec) const override;
      Emitter& e;
      mutable std::unordered_map<const Ty*, std::string> shown;
      mutable std::unordered_map<const Decl*, std::string> written;
    };
    DebuggerNames debuggerNames{*this};
    // While a debug name is made of the IR name's parts (computeFunctionName's, a closure's), irString spells types so;
    // nothing else is made then, no IR name, no key.
    bool debuggerNamesNow = false;
    // A function's name in the debugger's spelling: its IR name made again so.
    std::string debuggerFunctionName(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy);
    // Whether a name kpp's spelling gives (an IR name) may be another in the debugger's: it has a specialisation's mark, a function
    // template's (signatureMark) or an empty pack (`, >`; a function template's `<, ` or `, , `).
    static bool debuggerSpellingDiffers(std::string_view name)
    {
      for (std::string_view mark : {"/spec", ">#", ", >", "<, ", ", , "})
        if (name.find(mark) != std::string_view::npos)
          return true;
      return false;
    }

    // Type t's metadata: node 0 the type, the nodes it needs after it, other types by placeholder.
    // Basic types as CodeView names them (its simple types have no names of their own: int32 is
    // `int`), each of kpp's integers a typedef of its name too (int32, uint8: an S_UDT, so that a
    // natvis rule's $T1 parses). A class or enum is named as kpp's IR names it (game::Entity,
    // Vector<int32>), the whole spelling, its closing brackets apart (debuggerTypeName), and
    // identified by it.
    std::string debugTypeText(const Ty* t, const std::string& spelling);

    // --debug-info with variables (Shared::fullDebugInfo): a local or parameter (arg: its number from
    // 1) held at address (its alloca, or the pointer a parameter passed by address is), whose value is
    // of type t (a reference's own: its slot holds the pointer), in the current block. Not one of a
    // body inlined into its caller (its instructions are the call's).
    void debugVariable(std::string name, Node* at, const std::string& address, const Ty* t, uint32_t arg = 0, bool artificial = false, bool defined = false,
                       bool indirect = false);

    // --debug-info with variables: the attachment of global `name`'s definition line (`, !dbg ` and a
    // placeholder, `!G` and the hash of its IR name), its metadata made here into Shared::debugGlobals:
    // a DIGlobalVariableExpression of a DIGlobalVariable named as the IR names it (game::counter,
    // Vector<int32>::empty: a static member's storage is Class::member, where the debugger reads its
    // value; its class's closing brackets apart, debuggerTypeName), at its definition's line, of
    // type t. Module assembly gives it to the module whose text defines the global
    // (appendDebugTypes), its home in a debug build; a declaration has none
    // (externalDeclarationOf).
    std::string debugGlobal(const std::string& name, VariableDecl* def, const Ty* t);

    // A variable's or parameter's name for the debugger, or "" for one without (a structured binding's).
    std::string debugName(Decl* d);

    // Class ct's layout as codegen made it, or null for one never laid out (a class the program only
    // points to): the debugger gets its declaration alone.
    const StructInfo* laidOutClass(const Ty* ct);

    // --debug-info with variables: the composite node `self` of class ct as laid out (info), its
    // members' nodes appended to nodes with ids from next on: its vtable pointer (a class with its
    // own, at offset 0), its bases, its data members at their offsets (a bit field at its bits, an
    // anonymous struct's or union's in an unnamed member of that class's own composite, made here:
    // LLVM's CodeView writer lists them as the enclosing class's, as MSVC's PDBs do). Named (its
    // spelling, which identifies it) or, for an anonymous member's class, not.
    void debugComposite(const Ty* ct, const StructInfo& info, uint32_t self, const std::string* spelling, std::string& nodes, uint32_t& next, int depth = 0);
    // A member function's declaration in its class's debug information (CodeView's LF_ONEMETHOD),
    // the placeholder of a node shared like a type's: the function's definition names it
    // (`declaration:`; definition: asked for by one, which gives it code, Shared::DebugTypeText::
    // hasCode), and the class's composite lists it when a watch expression can call the function
    // (`shape.area()`), as with clang's: one with code (debugMethodWithCode), and a virtual or a static
    // one always.
    // A virtual one is introduced at its slot in the class's primary vtable (slotOf: every virtual
    // function of a class has one there), which the debugger calls through the object's vtable pointer.
    // Empty for a member it does not describe: a template, a constructor, a destructor, an operator, a
    // friend, one of unknown type. index: its place among c's members (its key with the class).
    std::string debugMethod(const Ty* cls, ClassDecl* c, FunctionDecl* m, size_t index, const TemplateArgs& args, bool definition = false);
    std::string debugMethodText(const Ty* cls, ClassDecl* c, FunctionDecl* m, size_t index, const TemplateArgs& args, bool definition);
    // The placeholder of the declaration of the member at `index` of the class spelled classSpelling
    // (irString), when a definition of the program made one (hasCode); else empty. Read once the
    // emission is done (homeDebugClasses).
    std::string debugMethodWithCode(const std::string& classSpelling, size_t index);
    // A static constexpr data member's value as its member node's extraData (`, extraData: i8 16`;
    // CodeView's S_CONSTANT Class::NAME, which a watch and a natvis rule read: `flags & FILTER_WHITELIST`),
    // for an integer, character or enumeration whose initializer the evaluator folds without running
    // a function; empty otherwise. The constants whose initializers the value read are added to read.
    std::string staticConstant(VariableDecl* v, const Ty* t, const TemplateArgs& args, std::vector<const Decl*>& read);

    // --debug-info with variables, once the emission is done (prepareModuleTexts; a build of one
    // module before it assembles its text): every class a definition or a type named (each one
    // Shared::debugTypeShards has: a debug build's program pieces are assembled, and their texts freed,
    // before this), and the classes their definitions name, each defined (debugComposite) for its
    // home module alone (Shared::debugHomes, the key's remainder by the module count: where it lands
    // does not depend on who named it first); every other module declares it. Level by level (the
    // classes named, then the ones their definitions name), each level's on every emitter at once
    // (Shared::onEmitters). A compile server's build makes the definitions of the classes it named
    // itself (their types are its own) and keeps the others'.
    void homeDebugClasses();
    // The classes laid out (Shared::structs) whose definition has a member function debugValue, with
    // their debugger names, sorted by name: Shared::debugValueClasses and the build's result. Every build.
    // False: with KPP_CHECK_BARRIER, where those kept from the build before are not what this one would find.
    bool findDebugValueClasses();
    // work(emitter, i) for each i below count, in chunks of so many on every emitter at once (Shared::onEmitters; on this one when
    // there is one chunk): each item is written by its own work alone. The first failed chunk's exception is thrown here.
    void onEmittersInChunks(size_t count, const std::function<void(Emitter&, size_t)>& work, size_t chunk = 256);

    // The definition with line information: every instruction gets the line of the statement whose
    // marker (`  ;@LINE`, from statement()) precedes it, those before the first the declaration's
    // line; then the function's DISubprogram and DILocations (one per line). A switch's case lines
    // belong to the instruction they end with (`  ]`). With variables (Shared::fullDebugInfo) a marker
    // names its lexical block too (`  ;@LINE:BLOCK`, a location per line and block), and after the
    // allocas a #dbg_declare gives each variable its address. Ids: 0 the DISubprogram; with blocks or
    // variables 1 unused (the file's node is shared then: debugFileNode), then the blocks
    // (DILexicalBlock), then the variables (DILocalVariable, their types by placeholder); then the locations.
    const std::string& debugLines(std::string header, size_t declLine);

    // A class's generated destructor (destructorThunk's helper) in the debug information: named as the destructor the
    // class does not declare (`game::Crate::~Crate()`), a function of no class at the class's line, where every
    // instruction of code is then located. Returns its metadata (ids: 0 the DISubprogram, 1 the location, 2 the file),
    // or nothing for a type that is no class written in the program, whose code is left as it is.
    std::string generatedDestructorDebug(const Ty* t, std::string& code);
    // That class's line now, or 0.
    size_t generatedDestructorLine(const Ty* t, ClassDecl** written = nullptr);

