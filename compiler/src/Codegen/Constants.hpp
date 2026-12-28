// struct Emitter's members: constants: the declarations, part of the struct's body, included in it
// in Codegen/Emitter.hpp; the definitions in Constants.cpp (codegen.cpp split, stage 2, 2026-11-05,
// moved without a change).
    // --- constants ---

    std::string_view spelling(uint32_t token) const;

    // A literal's own file (the parser's): a default argument, a default member initializer or an
    // instance's body is emitted while another file is the current one.
    ParsedFile* literalFile(const LiteralExpr* l) const { return l->file && l->file->tokens ? l->file : currentFile; }
    // (its line splices taken out: in buffer, for a literal that has one)
    std::string_view literalSpelling(const LiteralExpr* l, uint32_t token, std::string& buffer) const;

    // `(Name)` where Name is a type: a C-style cast the parser could not tell from a parenthesis.
    bool isParenthesizedTypeName(Expr* e);

    // The type of a constant template parameter's values (`int N`), int when not written. A placeholder's (`auto V`,
    // `const auto V`, `Integral auto V`) is the type of arg, read in context under args, as an instantiation takes it
    // (GlobalScope::templateArgumentIn); null when that is not known.
    const Ty* valueParamType(Decl* param, Node* arg, Decl* context, const TemplateArgs& args);

    // The arguments of a variable template's use (`canBuild<String, const char*>`), v's or of the instance holder's member v:
    // the written ones, read where the use is written (a function, or another variable template's
    // initializer), a trailing pack taking the rest; then the defaults, read in the template (GlobalScope::variableTemplateArgs).
    TemplateArgs variableTemplateArgs(NameExpr* n, VariableDecl* v, const Ty* holder, Node* at);

    // The code generator's constants (design.md, "Compile-time evaluation"): the checker's
    // evaluator (GlobalScope::evaluate) with this code generator's hooks: signed arithmetic wraps,
    // as the emitted code does, an enumeration is the integer type it is stored as here, and
    // sizeof and alignof are these layouts.
    ConstArith foldArith();

    // layoutFailed: set when a layout the evaluation needs fails (it has reported itself).
    ConstHooks foldHooks(Node* at, bool& layoutFailed);
    // The same for the data of a global or a static local (ConstHooks::data, where it needs no constant expression).
    ConstHooks dataHooks(Node* at, bool& layoutFailed);

    // The initializer being evaluated is one C++ requires to be a constant (a constexpr variable's, a static
    // const integral member's in its class): the evaluation's mode is Required there, a signed overflow failing
    // it with its reason as the checker's does, never wrapping as the emitted code's arithmetic would (until
    // 2026-11-07 `static constexpr i64 value = A * B;` of an instance printed the wrapped product).
    bool requiredConstant = false;

    // The byte offset of data member m in an object of class t as laid out (offsetof), m declared
    // in t or in one of its bases; nullopt when it is in neither.
    std::optional<uint64_t> memberOffset(const Ty* t, Decl* m, Node* at, int depth = 0);

    std::optional<int64_t> evalConst(Expr* e, int = 0);

    // An integer constant that C++ requires (requiredConstant): a case's value, an alignment, a bit field's width, a template
    // argument. Its failure's reason is notConstant's.
    std::optional<int64_t> requiredInteger(Expr* e);

    // The error for an expression that has to be a constant and is none, said at `at`: with the reason its evaluation gave
    // (requiredInteger, foldConst after clearConstantReason), or, with none, as a constant the compiler cannot evaluate yet.
    [[noreturn]] void notConstant(Node* at, const std::string& what);

    // Why a declared array's length (its own, or its elements') is no constant, for the end of its error: `: signed overflow
    // in int64 (multiplication)`; nothing where the evaluation gave no reason.
    std::string lengthReason(Type* declared);

    // A condition folded at compile time (if constexpr, static_assert, a member's `when`), a constant that C++ requires: any
    // scalar constant, a floating one included.
    std::optional<bool> evalCondition(Expr* e);

    // A folded value given type t (a declaration's): converted when t is an arithmetic or
    // enumeration type; kept for any other type, and for one not known here.
    std::optional<ConstValue> foldAs(std::optional<ConstValue> v, const Ty* t);
    // What the constant expression e gives an object of the scalar type t that it initializes, `Dir d = Side::Left;`: converted as
    // foldAs does, or by a conversion function that its enumeration declares for t (design.md 8.4).
    std::optional<ConstValue> foldInitializer(Expr* e, const Ty* t);

    // A constant expression written in the declaration being folded (constContext) or the function
    // being emitted, read from currentFile, under the current arguments. A number or character
    // literal, the commonest, needs no context.
    std::optional<ConstValue> foldConst(Expr* e);

    // The value of the enumerator e names: of a template's, as e reads it under this instance
    // (`Outer<4>::Plain::twice`, whose enumeration has no arguments of its own).
    int64_t enumeratorNamed(EnumeratorDecl* en, Expr* e);
    int64_t enumeratorValue(EnumeratorDecl* en, const Ty* type = nullptr); // type: the enumeration it is read as, an instance's
    // The value of the enumerator en of an instance's enumeration; none where it is no constant (GlobalScope::constantReason).
    std::optional<int64_t> instanceEnumerator(EnumeratorDecl* en, const Ty* instance);

    // A string literal's code units, its adjacent tokens joined (consteval.hpp); an error for one that cannot be read.
    StringLiteralUnits literalUnits(LiteralExpr* l);

    std::string stringConstant(LiteralExpr* l);

    // The code units of a string literal (adjacent ones joined) without its terminating zero, as
    // stringConstant makes them, and their size: chars, or UTF-16/32 units for L"..", u"..", U"..".
    size_t stringLiteralUnits(LiteralExpr* l, uint32_t& unitBytes);

    // The constant of a wide literal's code units, of 16 or 32 bits each, and its terminating zero.
    std::string wideStringConstant(const std::vector<uint32_t>& units, int bits);

    // A string literal is one object in the whole program, whichever module names it (as C++'s
    // literal pooling makes it, and as a constexpr pointer to one must be: a module that folds the
    // pointer's value and the module whose definition of the variable the linker keeps name the
    // same object). Its name comes from its contents, the same in every run whatever order the
    // functions are emitted in; isNew when the caller has to define it in the output being written
    // (the shared declarations, which every module carries, or the current module, unless the
    // shared ones define it: a module's own definition of one the shared declarations define later
    // is dropped when its declarations are finished, dropSharedLiterals).
    NameKeyMap<std::string> constantCache; // where + prefix + contents -> the name this emitter got
    std::pair<std::string, bool> constantName(const char* prefix, const std::string& contents);

    // A string literal's definition: one object in the program (the linker keeps one of the
    // modules' copies).
    static std::string literalDefinition(const std::string& name, const std::string& contents);

    // The IR name of a class's or closure's struct type: a hash of the type as printed, so that it
    // is the same in every run whatever order the types are laid out in (a short name: it is
    // written in every access), a suffix telling apart two types that print alike.
    std::string irTypeName(const char* prefix, const Ty* t);

    // A NUL-terminated string constant; returns its global name.
    std::string cStringConstant(std::string bytes);

    // f.parameterNames of a methods(T) descriptor (design.md 8.3): a constant array of the function's parameter names, "" for
    // an unnamed one, then a null pointer; returns its global name.
    std::string parameterNamesConstant(FunctionDecl* function);

    // The vtables of a class are defined in every module that stores them (linkonce_odr), with the
    // descriptors they point at.
    void useVtable(const StructInfo& info);
    // The function being emitted asked the current module for this table (a vtable, a descriptor): Shared::tableUsers.
    // Under the module's tablesLock.
    void noteTableUser(const std::string& table);
    std::unique_lock<std::mutex> tablesLock() { return std::unique_lock(sh.tablesMutexes[currentModule % std::size(sh.tablesMutexes)]); }

    // The TypeInfo that typeid gives for a type that has no descriptor (no class, or a class never defined): a constant of its
    // own, the type's name and the constant's address, the identity that TypeInfo compares. A class's descriptor begins with the
    // same two (descriptorFor). Defined in every module that asks (linkonce_odr, one in the program), under the type's name as
    // the IR has it, qualified (`a::Foo*`, a local class's with its number), so that no two types share one.
    std::string typeIdentity(const Ty* type);
    // The definition of `name`, the constant that a TypeInfo's name points to: the type's name as messages print it (`Foo*`) and,
    // after its end, the one the IR has where that is another, so that the names of two types are never of equal bytes. A linker
    // that folds constants of equal bytes (/OPT:ICF) folds neither them nor the two TypeInfos or descriptors that point to them.
    static std::string typeNameConstant(const std::string& name, const std::string& printed, const std::string& irName);

    // dynamic_cast<T*>(p) / dynamic_cast<T&>(x) from a polymorphic class: the whole object (found
    // with the offset in slot -2 of the vtable p's pointer leads to) has its class's descriptor in
    // slot -1, which is searched, bases and their bases, for T's: the result is the whole object
    // moved by the offset T's subobject has in it (a downcast, or a cross-cast to another base), or
    // null for a pointer when T is none of them. Upcasts and non-polymorphic operands fall back to
    // the static conversion (nullopt).
    std::optional<Value> dynamicCast(NamedCastExpr* c, Expr* e);

    // The offset of the class whose descriptor is %target within one whose descriptor is %d (both
    // { name, n, [n x { base descriptor, offset }] }), searching the bases and theirs in order, or -1.
    // With nullDescriptor (kpp_eh_offset's), a target may be a pointer handler's marker
    // { name, -2 or -1, the pointer's descriptor } (handlerTypeinfo): -2 takes nullptr, whose
    // descriptor that is, and whatever the search finds for the pointer's descriptor; -1 that
    // descriptor alone.
    static std::string baseSearchFunction(const std::string& name, const std::string& nullDescriptor = "");

    // @kpp.dyncast(object, its static class's descriptor, the target's) and what it calls.
    static std::string dynamicCastFunctions();

    // A floating-point constant in IR: the exact bits, rounded through float for 32-bit values.
    static std::string floatConstant(double value, uint8_t bits);

    // Line and column (1-based) of a token of the current file.
    std::pair<uint32_t, uint32_t> lineColumnOf(uint32_t token);
    // A line of the current file as an assert's or a check's call takes it (`i32` operand): in a build a compile server may
    // patch the lines of (Shared::patchableLines: unoptimized, for Windows, no importable modules), loaded from a constant of its
    // own in its file's line section (lineSlotSection), so that an edit that only moves the line changes that constant, which
    // the patch of the kept object rewrites, and not the function's code (kovarex, 2026-11-10: "lets try that"; until then the
    // line was the call's operand, and moving an assert compiled its module again: AtlasBuilder.kpp's; until 2026-11-11 with
    // --debug-info alone). Elsewhere the line itself.
    std::string lineOperand(uint32_t line);
    // The assert hook's call for a failure at `line` and `column` (`text`: a ptr operand). An invoke where objects are alive:
    // a hook may throw (a test runner's, a converted game's), and the frame's destructors run on the way out.
    void callAssertFailed(uint32_t line, uint32_t column, const std::string& text);
    // Control reaching the end of a function that returns a value (C++'s undefined behavior: an exhaustive switch over a
    // C++-style enum given a value no case names): the assert hook, with the line and column of the body's closing brace,
    // as a kpp enum's switch calls it on a value outside its cases (until 2026-11-10 the function gave zero, silently: D's
    // note). The function's zero return stays after the call, as after a throw (emitThrow): the optimizer never proves it
    // noreturn, and a hook that returns (a test's) gets the zero.
    void endReached(Stmt* body);
    // --sanitize undefined: a branch on `failed` (an i1) to a call of the assert hook with `at`'s place
    // and `what`; a hook that returns goes on with the result as computed (wrapped).
    void undefinedCheck(const std::string& failed, const std::string& what, Node* at);
    // Whether code at `at` gets --sanitize's checks: kpp's and the library's, not imported C's.
    bool checksUndefined(Node* at) const;
    bool checksOverflow(Node* at) const;
    // `value` (a float or double) converted to the integer type `to`: out of its range is undefined.
    void checkFloatToInteger(const std::string& value, const Ty* from, const Ty* to, Node* at);
    std::unordered_map<const ParsedFile*, std::string> lineSections; // a file's line section (lineOperand)

    // The source text from one token up to (not including) another.
    std::string sourceText(uint32_t fromToken, uint32_t toToken);

    // The function that the code being emitted is written in. A lambda's code is written in the function that the lambda is, in a
    // default argument the parameter's, whichever function emits it; in none (a global's initializer, a data member's default), null.
    FunctionDecl* functionWrittenIn() const;
    // Builds a CallerLocation {file, line, column, function} for the call whose default arguments are being emitted
    // (callerSiteAt), from its own file, in a fresh slot.
    std::string callerSiteLocation(const Ty* pt);
    // Around a default argument, written in `file`, of the call at `at`: `caller` in it, and in the defaults of the calls in it,
    // is that call's location, the outermost one's where that call is in a default argument itself. What it reports is of its
    // own file.
    struct DefaultArgumentScope
    {
      DefaultArgumentScope(Emitter& e, Node* at, ParsedFile* file)
        : siteAt(e.callerSiteAt), siteFile(e.callerSiteFile), siteIn(e.callerSiteIn), fileNow(e.currentFile)
      {
        if (!e.callerSiteAt)
        {
          e.callerSiteAt = at;
          e.callerSiteFile = e.currentFile;
          e.callerSiteIn = e.functionWrittenIn();
        }
        e.currentFile = file;
      }

      Restore<Node*> siteAt;
      Restore<ParsedFile*> siteFile;
      Restore<FunctionDecl*> siteIn;
      Restore<ParsedFile*> fileNow;
    };
    void noteTestCall(FunctionDecl* f, const TemplateArgs& args, Node* at);
    std::string holdTestCall(const FunctionDecl* f);
    void releaseTestCall(const std::string& held);
    void forgetTestCall(FunctionDecl* f);
    Node* checkedCallOf(const AssertStmt* a);
    bool isCheckedCall(Span<Expr*> callArgs, Node* at) const;
    void keepCheckedArguments(const std::vector<std::pair<const Ty*, std::string>>& list, size_t leading, Node* at);
    void showCheckedArguments(const std::string& cond, Node* at);

    // conditional(expr) on a function: false means the function and every call to it vanish.
    bool conditionHolds(FunctionDecl* f);

    // LLVM function attributes for [[noinline]] and [[forceinline]].
    static std::string attributeText(Decl* d);

    // A finished function definition: into the single body, or into the current module. ownItself:
    // one emitted once at its first use (a global's constructor, a lambda's function-pointer thunk),
    // which belongs to no user; otherwise it belongs to the function being emitted.
    void addDefinition(const std::string& name, const std::string& text, bool ownItself = false, bool counted = false);
    // The function whose emission is running (set by emitFunction at the outermost level): what its
    // emission adds (its definition, its lambdas' call operators) belongs to it.
    std::string owner;
    Instantiation emittingNow{}; // how that function is emitted (what rebuildLLVM emits again)
    std::string emittingName;    // its IR name (the owner while it is emitted)
    // The bodies its emission inlined so far, the constants' initializers it read, and the instances' copies it used.
    std::vector<const void*> inlinedNow;
    std::vector<std::pair<const ParsedFile*, uint32_t>> positionsNow; // the positions its code holds so far (lineColumnOf)
    std::vector<const Ty*> layoutsNow;           // the class layouts its emission used so far (noteLayout)
    struct OnDemand
    {
      std::string name; // the call operator emitCallOperatorOnDemand is emitting, or empty
      const Ty* closure = nullptr;
      const Ty* callType = nullptr;
      FunctionDecl* writer = nullptr;
    } onDemandNow;
    // A call emitted as the callee's body (inlinedBody; any other inlining of a body calls this
    // too): `written` is the definition the body is written in, an instance's template's. The
    // function being emitted then depends on that body (Shared::Definition::inlined). Or a
    // constant whose initializer a fold read (the evaluator's read hook: its definition), on which
    // the function depends as on a body it inlined.
    void noteInlined(const Decl* written)
    {
      noteHeld(written);
      noteAround(written);
    }
    void noteAround(const Decl* written)
    {
      if (GlobalScope::recordsDependencies())
        if (const Decl* around = functionAround(written))
          noteHeld(around);
    }
    // While this emitter works on a thread: what the evaluator runs and reads outside its folds is noted with the function it emits or the
    // constant data it makes (GlobalScope::CodeReads). Not the standard library's, which the constraints of most calls read.
    struct NotesReads : GlobalScope::CodeReads
    {
      explicit NotesReads(Emitter& e) : CodeReads(note, &e) {}
      static bool note(void* emitter, const Decl* read)
      {
        Emitter& e = *static_cast<Emitter*>(emitter);
        if ((e.owner.empty() && !e.globalRan && !e.notesKept) || (read && read->file && read->file->isLibrary))
          return false;
        if (read && read->kind == NodeKind::FunctionDecl && static_cast<const FunctionDecl*>(read)->instanceMark) // (as foldHooks' ran)
        {
          e.useCopy(read);
          e.noteAround(read);
        }
        else if (read)
          e.noteInlined(read);
        return true;
      }
    };
    // The code of the function being emitted uses a copy of a template instance's code (GlobalScope::copyUsed): what is wrong
    // in the copy counts, in a compile server's later builds while that function's definition stays.
    void useCopy(const void* copy)
    {
      if (copiesUsed.insert(copy).second)
        global.copyUsed(copy);
      noteHeld(copy);
    }
    std::unordered_set<const void*> copiesUsed; // those this emitter told the resolver of (each once: many calls inline one)
    void noteHeld(const void* what)
    {
      if (moduleCount > 1)
        inlinedNow.push_back(what);
      if (globalRan)
        globalRan->push_back(what);
      if (notesKept)
        notesKept->push_back(what);
    }
    // The initializer of v (a data member's default, a static member's) in the instance of its class for args, used here.
    Expr* instanceInitializer(VariableDecl* v, const TemplateArgs& args)
    {
      const void* checked = nullptr;
      Expr* init = global.instanceInitializer(v, args, &checked);
      if (checked)
        useCopy(checked);
      return init;
    }
    // What the emissions used that failed, which left no definition: each by the name of its function.
    std::vector<std::pair<std::string, std::vector<const void*>>> failedUses;
    // The function whose body declares written, a local class's member function, a local constant, an enumerator: null for any other,
    // and in an instance's copy, whose check again makes its classes new ones. Its walk decides what written is, and a compile server
    // names that function alone once the walk is done again. (Not for a class itself, which a trait's value names; a parameter's default
    // argument is what the function around its own decides.) Until 2026-12-23 nothing noted it: `defaulted<Local>()` kept the member
    // initializer `i32 n = level;` of the Local that another function declares, and a folded constant the value of `return level;`,
    // SILENT, when an edit elsewhere changed `constexpr i32 level = i32(sizeof(Amount));` (spec
    // kpp/server_code_that_holds_what_a_function_declares_follows_that_function_s_walk).
    static const Decl* functionAround(const Decl* written)
    {
      if (written->kind == NodeKind::ClassDecl)
        return nullptr;
      const Decl* around = nullptr;
      const Decl* p = written->parent;
      if (written->kind == NodeKind::ParamDecl && p)
        p = p->parent;
      for (; p && p->kind != NodeKind::NamespaceDecl; p = p->parent)
        if (p->kind == NodeKind::FunctionDecl)
          around = p;
      return around && !(around->attributes & ATTR_InstanceCopy) ? around : nullptr;
    }
    // A call that leaves parameter p out holds its default argument's code: it depends on it as on a body it inlined, by the
    // parameter as written, which the server gives where its function's walk read a change (BodyGraft.cpp, changedDefaults). (Until
    // 2026-12-23 nothing did, and `f()` of `i32 f(i32 n = sizeof(Item::Count))` passed the old size after an edit of Count's alias or of
    // what its type is made of, silently: spec kpp/server_default_argument_that_reads_a_changed_name_is_evaluated_again.)
    void noteDefault(const ParamDecl* p)
    {
      if (p->defaultValue->kind != NodeKind::LiteralExpr)
        noteInlined(p);
    }
    // While a global's initializer is evaluated (globalFor): the bodies it runs, the constants it
    // reads and the copies it uses (Shared::ConstantGlobal::ran), and the types whose layouts it measures (the evaluator's
    // layout and offset hooks, foldHooks: Shared::ConstantGlobal::layouts).
    std::vector<const void*>* globalRan = nullptr;
    std::vector<const Ty*>* globalLayouts = nullptr;
    // While variableTemplateObject folds an object's value: the key of the variable template's value the fold took last
    // (ConstHooks::variable, Shared::variableValues), the object's own (one it reads inside is taken before it).
    std::vector<const void*>* variableKeyTaken = nullptr;

    // A changed layout (rebuildLLVM): every answer this emitter remembers from layouts goes.
    void forgetLayoutAnswers();
    // Each build of a compile server's (rebuildLLVM): the answers this emitter took from the classes' declarations, which an
    // edit may change with or without a layout, go: the constructor a class and argument types pick (findConstructor), whether
    // a type holds a pointer to a data member (holdsDataMemberPointer) and whether a class has a base at an offset
    // (hasBaseAtOffset).
    void forgetDeclarationAnswers();

    // A class type whose layout (or an answer computed from it) the function being emitted uses
    // (Shared::Definition::layouts).
    void noteLayout(const Ty* classTy);

    // A module declaration that belongs to the function being emitted (Shared::OwnedEntry).
    void addOwnedEntry(const std::string& text);

    // A shared or runtime function's declaration from the header of its definition (declareFromHeader,
    // without its linkonce_odr: a declaration has no linkage), and its name.
    static std::string sharedDeclarationOf(const std::string& header, std::string* name = nullptr);

    // The runtime's functions that are written only once every level is emitted (finishExceptionRuntime,
    // finishAssertRuntime, finishStubRuntime), by the headers of their definitions: each definition
    // is written from its header here, and level 0's barrier declares them all from the same headers
    // (Shared::requestDeclarations), for a program piece that calls one.
    static constexpr const char* kppThrowHeader = "define linkonce_odr void @kpp_throw(ptr %object, ptr %typeinfo, ptr %dtor) noinline comdat {";
    static constexpr const char* kppEhRethrowHeader = "define linkonce_odr void @kpp_eh_rethrow(ptr %out) noinline comdat {";
    static constexpr const char* kppEhPushHeader = "define linkonce_odr void @kpp_eh_push(ptr %record, i32 %handler, i64 %offset) comdat {";
    static constexpr const char* kppEhBeginHeader = "define linkonce_odr void @kpp_eh_begin(ptr %out) comdat {";
    static constexpr const char* kppEhEndHeader = "define linkonce_odr void @kpp_eh_end(ptr %out) comdat {";
    static constexpr const char* kppEhFilterAnyHeader = "define linkonce_odr i32 @kpp.eh.filter.any(ptr %pointers, ptr %frame) comdat {";
    static constexpr const char* kppEhFilterNoexceptHeader = "define linkonce_odr i32 @kpp.eh.filter.noexcept(ptr %pointers, ptr %frame) comdat {";
    // (why: 1 nobody caught it, 2 it left a noexcept function; as off Windows' kpp_eh_terminate)
    static constexpr const char* kppEhUnhandledHeader = "define linkonce_odr void @kpp_eh_unhandled(ptr %object, ptr %typeinfo, i32 %why) noinline comdat {";
    // (off Windows: main.cpp's personality calls kpp_eh_terminate too)
    static constexpr const char* kppEhEnterHeader = "define linkonce_odr void @kpp_eh_enter(ptr %out, ptr %h, i32 %handler, ptr %target) comdat {";
    static constexpr const char* kppEhTerminateHeader = "define linkonce_odr void @kpp_eh_terminate(ptr %h, i32 %why) noinline comdat {";
    static constexpr const char* kppAssertFailedHeader =
      "define linkonce_odr void @kpp_assert_failed(ptr %file, i32 %line, i32 %column, ptr %expression) noinline comdat {";
    static constexpr const char* kppMissingHeader = "define linkonce_odr void @kpp_missing(ptr %what) noinline comdat {";
    // (Windows: failureDialog's)
    static constexpr const char* kppFailureDialogHeader = "define linkonce_odr void @kpp_failure_dialog(ptr %text) noinline comdat {";
    static constexpr const char* kppThreadAtExitHeader = "define linkonce_odr void @kpp_thread_atexit(ptr %dtor, ptr %object) comdat {";
    static constexpr const char* kppAtExitHeader = "define linkonce_odr void @kpp_atexit(ptr %dtor, ptr %object) comdat {";
    static constexpr const char* kppCurrentExceptionHeader = "define linkonce_odr void @kpp_current_exception(ptr %into) comdat {";
    // (noinline: the C runtime's personality reaches @kpp_eh_offset by a weak reference the optimizer
    // cannot see; inlined into every IR caller, LTO would drop the definition and that call go to null.)
    static std::string baseSearchHeader(const std::string& name) { return "define linkonce_odr i64 " + name + "(ptr %d, ptr %target) noinline comdat {"; }
    // The runtime's global that function bodies read (a `throw;` outside a handler), written after the
    // levels too: one line, in the shared declarations (homed in a debug build), declared at the barrier.
    static constexpr const char* kppEhCurrentLine = "@kpp.eh.current = linkonce_odr thread_local global ptr null, comdat";
    static std::vector<std::string> runtimeHeaders();

    // "declare RET NAME(TYPES)" from a "define RET NAME(TYPE %name, ...) attrs {" header.
    static std::string declareFromHeader(const std::string& text);

    // --stub-missing: a stub for a function used without a definition (ret and params from its
    // declaration), saying which function and where it is declared.
    std::string stubDefinition(const std::string& name, const std::string& ret, const std::string& params);

    // The runtime of --stub-missing's stubs: what was left out, on stderr, and abort.
    void finishStubRuntime();

    // Module k: the shared declarations, then declares for what it uses from other modules, then its bodies.
    // The shared declarations without those of functions this module defines: a `declare` next to
    // the `define` is a redefinition to LLVM (a call site whose definition was not found declares
    // the function as external).
    // The shared declarations as module k carries them, the type definitions first; without those when types is
    // false (moduleText writes those the module uses). An instance piece's (programNames: what its
    // program piece defines) keep the declarations of those.
    std::string declsFor(unsigned k, bool types = true, const NameViewKeySet* programNames = nullptr);
    // A line of the shared declarations that declsFor leaves out of module k: a `declare` of what k defines
    // (not its program piece's, programNames), or of a function used without a definition, whose stub
    // (--stub-missing) it appends to out instead.
    bool declarationLeftOut(unsigned k, std::string_view line, const NameViewKeySet* programNames, std::string& out);

    // The function a `declare` line declares, with its sigil (a view into line); empty when it names none.
    static std::string_view declaredFunction(std::string_view line);
    // The function or external variable (`@stdout = external global ptr`) a line of the shared declarations declares, with its
    // sigil; empty for any other line.
    static std::string_view declaredName(std::string_view line);
    // found(name) for each function a text has a `declare` line for, with its sigil, a view into text.
    template<typename F>
    static void forEachDeclared(std::string_view text, F&& found)
    {
      for (size_t pos = 0; pos < text.size();)
      {
        size_t end = text.find('\n', pos);
        if (end == std::string_view::npos)
          end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        if (line.rfind("declare ", 0) == 0)
          if (std::string_view name = declaredFunction(line); !name.empty())
            found(name);
        pos = end + 1;
      }
    }

    // The length of the LLVM type at the start of text: a bracketed aggregate (`[4 x i32]`, `{ i32,
    // ptr }`, `<{ ... }>`) to its matching close, else one word (`i32`, `ptr`, `%struct.<hash>`).
    static size_t typeLengthIn(std::string_view text);
    // A shared `@name = linkonce_odr [unnamed_addr] [thread_local] global|constant TYPE INIT, comdat
    // [, align N]` line as the external declaration of the same global; empty for any other line.
    static std::string externalDeclarationOf(std::string_view line, std::string_view& name);
    // The stable home of a global: FNV-1a of its name.
    static unsigned homeOf(std::string_view name, unsigned modules);

    // A type definition line of the shared declarations (`%struct.<hash> = type {...}`, `%closure...`).
    static bool isTypeLine(std::string_view line) { return !line.empty() && line[0] == '%' && line.find(" = type ") != std::string_view::npos; }

    // The name a line defines or declares (`@name = ...`, `$name = comdat any`, `declare ... @name(`,
    // `define ... @name(`), without its sigil; empty for any other line.
    static std::string_view definedBy(std::string_view line);
    // Each line of a module's declarations; a definition (a thunk's) whole, its body with it.
    template<typename F>
    static void forEachLine(std::string_view text, F&& f)
    {
      for (size_t pos = 0; pos < text.size();)
      {
        bool definition = text.substr(pos).starts_with("define ");
        size_t end = definition ? text.find("\n}", pos) : text.find('\n', pos);
        if (definition && end != std::string_view::npos)
          end += 2;
        if (end == std::string_view::npos)
          end = text.size();
        f(text.substr(pos, end - pos));
        pos = end + 1;
      }
    }
    // A (non-empty) line that defines a name private to its module: an internal or private global or function.
    static bool localLine(std::string_view line);

    // Calls found(name) for each class or closure type a text names (`%struct.<hash>`, `%closure.<hash>`).
    template<typename F>
    static void typeNamesIn(std::string_view text, F&& found)
    {
      for (size_t i = text.find('%'); i != std::string_view::npos; i = text.find('%', i + 1))
      {
        std::string_view rest = text.substr(i + 1);
        if (!rest.starts_with("struct.") && !rest.starts_with("closure."))
          continue;
        size_t end = i + 1;
        while (end < text.size() && (isalnum((unsigned char)text[end]) || text[end] == '.' || text[end] == '_'))
          ++end;
        found(text.substr(i, end - i));
        i = end - 1;
      }
    }

    // What every module's assembly reads, filled once before the modules are assembled on all
    // threads: the functions the shared declarations declare and those they name (a global's table
    // of function pointers), and the type definitions with the types each names.
    void prepareModuleTexts();
    // What prepareModuleTexts reads in a part of the shared declarations' lines (Codegen/Constants.cpp).
    struct ScannedDeclarations;
    void scanDeclarations(ScannedDeclarations& part);

    // The shared declarations of module k (declsFor's, without the type definitions) with the homed
    // globals and what they declare (functions, external variables) as module k has them: a global defined where k is
    // its home and declared where k names it, a declaration copied where k names it (its texts, as modulePieces found
    // them: named, by the globals' places among homedGlobals' entries, and declared, by the declared names' among
    // declUnitNames'; its homed globals' initializers; the lines every module keeps), else left out. In one pass over
    // Shared::declUnits.
    std::string homedDeclsFor(unsigned k, const NameViewKeySet* programNames, const std::vector<char>& named, std::vector<char> declared);
    // Shared::declUnits and the names' places (homeNameGlobals, homeNameDeclared, namedBySharedGlobals, namedBySharedDeclared)
    // from the shared declarations' parts, the homed globals and declUnitNames (prepareModuleTexts); a part's units.
    void homeDeclUnits(std::vector<ScannedDeclarations>& parts);
    void homeDeclUnitsOf(ScannedDeclarations& part);

    // A release build's (Shared::reachShared): which of the shared units the names reach, closed over the names the units
    // reached use in turn (a vtable its functions and strings, a function the globals it reads), by index.
    std::vector<char> reachedSharedUnits(std::vector<std::string_view> names);
    // text without the shared units not reached, every other line and definition as it was.
    std::string withReachedUnits(std::string_view text, const std::vector<char>& reached);
    // declsFor's shared declarations of module k (without the type definitions), the units not reached left out.
    std::string reachedDeclsFor(unsigned k, const NameViewKeySet* programNames, const std::vector<char>& reached);

    // A release build's placement (Shared::importableModules). ThinLTO imports short functions into
    // their callers' modules, and its cache keeps a module's back end only while every module it
    // imports from is unchanged: with functions spread by file and name, every module imported from
    // every other, and an edit of one function ran all 64 back ends again (docs/compile-speed.md,
    // "Release builds"). So each short function goes where its callers are: the modules whose
    // long functions call it, directly or through other short functions (what ThinLTO imports it
    // into). Called from one module, it is defined in that module; from several, in one of the
    // importable modules (first in the link), beside the others the same modules call; from none
    // (only through a vtable or a pointer), it stays where it was emitted. An edit of a long function
    // (or of a short one called from one module) then changes one module, whose back end alone runs
    // again; of a short one called from several, an importable module, and those that import from it
    // run again. By who calls them, and not by a hash of their names, as what an importable module's
    // functions call is then mostly in the module itself: it imports half the code, which its back end
    // optimizes and drops, and not every module imports from it.
    // (A linkonce_odr copy in each calling module, as C++ has its inline functions, does not help:
    // ThinLTO imports the copy the link keeps into every module with another.) A definition moves
    // with copies of what it names from its module's declarations (string literals, vtables, type
    // descriptors, thunks: linkonce_odr, one object whichever copy the link keeps; declarations),
    // and with the names only its module has (a static local and its guard, a private function)
    // when every definition naming them moves with it to the same place. Placed again from the
    // definitions as they are before every assembly, once folded: a server's build places as a build
    // from scratch does, an instance that folding left out nowhere, and a call of it as a call of the
    // one kept, whose module defines it (an alias, moduleText).
    static constexpr size_t shortLines = 300;
    void placeShortDefinitions(unsigned threads);

    // Module k's pieces (ModulePieces: its text is theirs). Reads only what is finished (the texts) and prepareModuleTexts'
    // lookups, so the modules are assembled on all threads at once. instancePiece: its instance piece
    // (Shared::splitPieces), without what its program piece holds, which it declares; errors gets a
    // name private to the program piece (a static local's) that it names; trace, what a piece takes by
    // name or key (Shared::PieceTrace).
    ModulePieces modulePieces(unsigned k, const std::string& prefix, bool instancePiece = false, std::string* errors = nullptr,
                              Shared::PieceTrace* trace = nullptr);

    // The default assert handler, unless the program defines `extern "C" kpp_assert_failed`.
    // The C runtime's stderr stream, loaded into %err (the lines that do it; the declaration it needs
    // joins the shared ones): the UCRT's __acrt_iob_func(2), glibc's `stderr`, FreeBSD's `__stderrp`.
    std::string stderrStream();

    // A windowed Windows program's report of what stops it is in an error dialog too (kovarex, 2026-12-06: "native
    // windows should make a native error dialog"; design.md 36): the line that calls kpp_failure_dialog on %dialog,
    // the report as UTF-8 text (failureDialogBuffer's, which failureDialogText's snprintf fills), the function
    // defined with the first; none off Windows. The dialog shows when the program is a windowed one (its PE header's
    // subsystem is the GUI one: --subsystem windows) and its standard error goes to no file or pipe, where nobody
    // reads the report: a program a script or a terminal started with its output kept (a CI run, the spec's runner)
    // has the report on stderr alone, and nothing waits for a click. The dialog's user32 is loaded only then, so a
    // console program never loads it. Its caption is the program's file name.
    std::string failureDialog();
    static constexpr int failureDialogSize = 4096;
    // The report's buffer, %dialog (in the entry block), and the snprintf of its text into it, format with
    // arguments (`ptr %file, i32 %line`); measured: %used too, the length written (at most the buffer's,
    // its end), where exceptionMessage appends the exception's message. "" off Windows.
    std::string failureDialogBuffer() const;
    std::string failureDialogText(const std::string& format, const std::string& arguments, bool measured = false);

    void finishAssertRuntime();
    // kpp_thread_atexit(dtor, object): dtor(object) when the calling thread ends, the last
    // registered first ([basic.stc.thread], [basic.start.term] 1): Windows' through a fiber-local
    // slot's callback (FlsAlloc), which runs on the exiting thread; glibc's __cxa_thread_atexit_impl,
    // FreeBSD's __cxa_thread_atexit.
    void finishThreadExitRuntime();
    // Registers the destruction of the thread_local object of type t at addr (and of the temporaries
    // its initializer extended, staticTemporaries, destroyed after it) for its thread's exit;
    // nothing for a type that needs none.
    void registerThreadExits(const std::string& addr, const Ty* t, Node* at);
    // kpp_atexit(dtor, object): dtor(object) when the program ends ([basic.start.term]), in the C
    // library's one order with atexit's functions: the __cxa_atexit of glibc and FreeBSD; on Windows,
    // which has only atexit, a list of (dtor, object) and one atexit of kpp_exit_one each, which
    // takes the list's head: atexit's order is the list's.
    void finishProgramExitRuntime();
    // Registers the destruction of the object of static storage of type t at addr, and of the
    // temporaries its initializer extended (staticTemporaries, destroyed after it), for the program's
    // end; nothing for a type that needs none. Where its construction completed, so that the
    // objects go in the reverse order ([basic.start.term] 3).
    void registerProgramExits(const std::string& addr, const Ty* t, Node* at);
    // Emits what registerThreadExits and registerProgramExits register, calls of function (dtor, object), the first to
    // destroy last; a temporary's of an operand that may not have run (Object::builtFlag) only if it did. Whether there is one.
    bool staticExits(const char* function, const std::string& addr, const Ty* t, Node* at);

