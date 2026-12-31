// struct Emitter's members: instantiation requests, the functions a call uses, inlining and calls:
// the declarations, part of the struct's body, included in it in Codegen/Emitter.hpp; the
// definitions in Calls.cpp (codegen.cpp split, stage 2, 2026-11-05, moved without a change).
    // An instantiation requested through a longer chain of instantiations is an error: a template
    // that instantiates itself with ever larger arguments would otherwise never stop, its names
    // growing with every step. The whole Factorio source needs 12. See docs/design.md.
    static constexpr unsigned maxInstantiationDepth = 64;

    // The instantiations this emitter asked for while the current level was emitted, each with
    // its first requester by name: the driver takes the first over all emitters as the
    // instantiation's requester (which the diagnostics name, and whose depth it inherits), the same
    // in every run, where the first to ask depends on timing. Every request counts, cached or not.
    NameKeyMap<Request> levelRequests;
    void noteRequest(const std::string& name);
    // In an edit's build (Shared::rebuilding): what the function being emitted asked for so far; and what each function whose emission
    // failed had asked for, by its name, as its text would have named it: which failed instances the program reaches (unreachedOnDemand).
    // The next build asks about it, as about what a dropped text named: once the function is corrected, nothing may name it.
    std::vector<std::string> requestsNow;
    std::vector<std::pair<std::string, std::string>> failedRequests;
    void noteFailedRequests(const std::string& by, std::initializer_list<const std::string*> texts = {});
    std::vector<std::pair<std::string, const Ty*>> failedLayouts; // the class layouts that each function whose emission failed had used
    bool lastUseInstantiates = false; // the last useFunctionOnce asked for an instantiation

    // Asks for the instantiation `name`: true for the first request, which queues it.
    bool claimInstantiation(const std::string& name);

    // In an edit's build (Shared::rebuilding), the instantiations asked for whose names were taken, mostly by a definition that
    // the build keeps. One that is another function's now, an overload that the arguments took before the edit (`textOf(const T&)
    // requires (Shown<T>)` and `textOf(const T&)` differ in no part of their names), is made again from the one asked for
    // (rebuildModules).
    std::vector<Instantiation> askedTaken;
    void noteTaken(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, const std::string& name, std::string spelled = {});

    // An instantiation whose chain of requests is longer than the limit is an error, reported
    // instead of emitting it (with its requester as the level settled it, the same in every run).
    void reportTooDeep(const Instantiation& item);

    // The declaration of a function queued now and defined at a later level, as emitFunction will
    // write its header (the same signatureOf, under the same arguments and class, emitFunction's
    // state set for it and restored), for a debug build's program pieces (Shared::requestDeclarations).
    // Only until level 0's barrier: what level 0 names is all a program piece declares. Nothing is
    // recorded when the signature fails here; the definition reports that, and the check at the end
    // finds a name without a declaration.
    void noteRequestDeclaration(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, const std::string& name);

    // (spelled: Instantiation::spelled)
    void queueInstantiation(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, const std::string& name, std::string spelled = {});

    // Makes a function usable from the current function: declares external ones, queues
    // instantiations. Returns its IR name.
    struct UsedFunction
    {
      std::unique_ptr<const std::string> other; // the name, when it is not the key's text (the key's, as it mostly is, is not kept twice)
      const FunctionDecl* asked = nullptr;      // the function it was last asked for
      bool instantiation = false;               // asked for as an instantiation: each use is a request (noteRequest)
      std::string_view name(std::string_view key) const { return this->other ? std::string_view(*this->other) : key; }
    };
    // What useFunction answered this emitter (its shared part done), keyed by a view of functionNames' value: never erased
    // while this emitter lives.
    NameViewKeyMap<UsedFunction> usedFunctions;
    // Why f under args (and classTy) is no instantiation a symbol can name: one of its own template
    // parameters, or of the class template it is a member of, is unbound or bound to a type not known
    // or still dependent (`@Bindable::debugChildren<?>(int32)`, undefined at the link). Empty when it is one.
    std::string notAnInstance(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy);
    // Whether t, or a type or an argument inside it, is not known.
    static bool holdsUnknown(const Ty* t, int depth = 0);
    // Which argument of t's class, or of a class inside t, that is: "the argument for N of Num is a constant the compiler
    // could not evaluate". Empty where every one is known.
    std::string unknownArgument(const Ty* t, int depth = 0);

    std::string useFunction(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, Node* at = nullptr);
    // The class of f, a static member function that a use names without an object (`Local::next()`, `&Local::next`), where a copy of
    // the code of a function or a lambda declares that class: args become the copy's, with f's own that they hold, as a call through
    // an object has them. Null for any other function.
    const Ty* classOfCode(FunctionDecl* f, TemplateArgs& args);
    // Whether useFunction is asked for the function a call names (callFunction), not for its address: on Windows a setjmp
    // of one parameter is called with its caller's frame, which no call through its address would pass (takesCallersFrame).
    bool callingDirectly = false;

    // A C function whose call returns twice (setjmp, ...): of a name clang's builtins mark so (returnsTwice), or declared
    // with GCC's returns_twice attribute (FunctionDecl::returnsTwice, MinGW-w64's __intrinsic_setjmpex).
    bool cReturnsTwice(const FunctionDecl* f);
    // On Windows a C function of one parameter that returns twice, a setjmp (MSVC's _setjmp and _setjmpex, MinGW-w64's
    // setjmp, which the import declares so): its call passes its caller's frame as a hidden second argument, as clang's
    // EmitMSVCRTSetJmp does (callersFrame), which longjmp unwinds to (design.md 5, "setjmp").
    bool takesCallersFrame(const FunctionDecl* f);
    // The frame of the function being emitted, as MSVC's setjmp takes it on x64: llvm.frameaddress(0).
    std::string callersFrame();

    // Whether a kpp body defines f, which of its declarations the use found aside (not an imported C
    // header's body): an `extern "C"` function that one defines is kpp's own, not C's (its long double
    // is kpp's, and it may throw kpp's exceptions).
    bool definedInKpp(FunctionDecl* f, const TemplateArgs& args);

    // What C's long double is on a target where it is no double, for the errors of its uses.
    std::string cLongDoubleHere();

    // Whether a call of f can throw to its caller. Not a C function's (it throws no kpp exception), and
    // not a direct call of a function whose definition is `noexcept` (no condition): its own body ends
    // the program where an exception would leave it ([except.spec] 5: emittingNoexcept, as the function
    // is emitted), so its caller writes a plain call, with no unwind edge, no nop before it and no
    // cleanup pad for it: 9,736 of the game's 327,504 invokes, and 4,917 of its 160,630 cleanup pads
    // (2026-11-23; a third of the invokes called a function that cannot throw, most of them not declared
    // noexcept). Through a pointer or a vtable (indirect) the function reached is not known: it may
    // throw. Spec language/call_of_a_noexcept_function_among_calls_that_throw.
    bool callMayThrow(FunctionDecl* f, const TemplateArgs& args, bool indirect);


    // The arguments of f's instantiation as its definition def names them: a definition separate
    // from the declaration has its own parameter declarations (`template<typename Policy>
    // ScrollBar<Policy>::ScrollBar(...)` names the class's parameters first, then the member's own).
    TemplateArgs definitionArguments(FunctionDecl* f, FunctionDecl* def, const TemplateArgs& args);

    std::string useFunctionOnce(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, Node* at);

    static size_t enumeratorCount(Decl* e);

    // The library's enum intrinsics (resolver: intrinsicOf, design.md 14's enum appendTo): the
    // name of the enumerator a value is, through a switch emitted once per enumeration (null for a
    // value that is none), and the enumeration's name.
    Value enumIntrinsic(int which, CallExpr* c);
    // The function of enumeration e (its declaration en) that enumIntrinsic's name of an enumerator calls, `kpp.enumName.E`:
    // its IR name, written into the shared text by the first use that claims it (a compile server's build writes it again for
    // an enumeration whose enumerators an edit changed: rebuildLLVM's changedEnums).
    std::string enumNameFunction(EnumDecl* en, const Ty* e, Node* at);
    std::string enumNameFunctionName(EnumDecl* en, const Ty* e); // (its IR name alone)

    // The generated `const char* str() const` of a kpp enum: a switch over the enumerators.
    void emitEnumStr(FunctionDecl* f, const std::string& name, const Ty* classTy);
    // One of those written for enumeration e (Shared::enumFunctions).
    void noteEnumFunction(const Ty* e, const std::string& name);

    // Whether f is a friend function defined in a class (a hidden friend, a static member to the compiler) of a class
    // template, or in one of a class around it.
    bool friendOfTemplate(FunctionDecl* f);
    // The class such a function is called through: the instance among the arguments' classes whose function it is (its
    // arguments are the function's); null for any other function.
    const Ty* friendClass(FunctionDecl* f, const std::vector<const Ty*>& argTypes, Node* at);
    // The class instance the walk chose a call's callee in, among the functions of several instances of one class template
    // (CallExpr::calleeClass: `o.width(2.5)` of `using Base<Ts>::width...;` is Base<f64>'s), as a qualifier the call is
    // made through; null where it chose none, and the object, the qualifier or the arguments give the instance.
    const Ty* calleeInstance(CallExpr* c, Node* at);

    // Template arguments for calling f on an object of classTy, with the call's deduced arguments.
    TemplateArgs calleeArgs(FunctionDecl* f, const Ty* classTy, CallExpr* call, Node* at);

    // Emits a call. thisArg/sret may be empty. For class returns the result is the sret address.
    // `kpp_atomic_add32(p, v)` and friends (stdlib/core/Thread.kpp): atomic instructions, not calls.
    std::optional<Value> atomicBuiltin(FunctionDecl* f, Span<Expr*> callArgs, Node* at);

    // The library's `move` and `forward` called with their one argument: identity casts, a reference
    // in and the same reference out, so the call is the argument's address as the parameter would
    // receive it (the same conversions and temporaries) without the call (docs/compile-speed.md,
    // "Inlining trivial functions"). Null for any other call.
    std::optional<Value> inlinedIdentity(FunctionDecl* f, const TemplateArgs& args, Span<Expr*> callArgs, Node* at);

    std::unordered_map<FunctionDecl*, FunctionDecl*> trivialDefinitions; // a function's typed definition -> it, when trivial (or null)
    std::unordered_set<FunctionDecl*> inlining;                            // the definitions being emitted in a caller now

    // Whether a value of type t is a scalar, a pointer or a reference: what a trivial function
    // takes and gives (a class by value needs a copy and a destruction; a class result a slot).
    bool inlineScalar(const Ty* t);

    // Whether e may stand in a trivial function's body: its parameters, `this` and fields reached
    // from them, constants and enumerators, combined by built-in operators on scalars and pointers,
    // built-in subscripts and casts. No call, no overloaded operator, nothing that makes a temporary
    // to destroy or can throw; a parameter is only read.
    bool trivialExpression(Expr* e, FunctionDecl* def, int depth = 0);

    // Whether the lvalue x may be a parameter itself: in parentheses, cast to a reference (`(i32&)n = 5`), or one of a
    // conditional's two.
    bool namesParameter(Expr* x);

    // The typed definition of the call's callee when it is trivial: one statement, `return E;` or
    // `E;`, with E a trivialExpression, the parameters and the result scalars, pointers or
    // references. Decided once per definition (it depends on the definition alone). Null otherwise.
    // written: set to the definition the body is written in (an instance's template's).
    FunctionDecl* trivialDefinition(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, FunctionDecl** written = nullptr);

    // The typed definition of a constructor call's callee when it is trivial: its body empty, its
    // parameters scalars, pointers or references, and each of its member initializers giving a
    // data member of the class at most one value, a trivialExpression; the class's data members
    // scalars or pointers, each that it does not initialize with a trivial default member
    // initializer or none, and no base, virtual function or union (NamedBool's, ID's). Decided
    // once per definition. Null otherwise.
    // written: as trivialDefinition's.
    FunctionDecl* trivialConstructor(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, Node* at, FunctionDecl** written = nullptr);

    // A slot of this function for what an inlined call binds (inlineCall): one for each inlining
    // depth, binding and type, shared by every call inlined at that depth.
    std::string inlineSlot(const std::string& key, const std::string& type);

    // Runs emit as the body of a call of def, the typed definition of a trivial callee whose
    // signature is s: the arguments as the call passes them, in order, bound to the definition's
    // parameters by their values (Local::inlineValue, no slot: a parameter is only read), `this`
    // likewise, and emit run under the callee's arguments, class and file (an error in it is the
    // callee's line). The bindings and the state are restored however emit ends. written: the
    // definition the body is written in (an instance's template's), which the function being
    // emitted depends on from here. bound, if given, gets the values bound.
    template<typename F>
    void inlineCall(FunctionDecl* def, const FunctionDecl* written, const TemplateArgs& args, const Ty* classTy, const Signature& s,
                    const std::string& thisArg, Span<Expr*> callArgs, Node* at, F&& emit, std::vector<std::string>* bound = nullptr)
    {
      // A callee whose result is returned in memory is never inlined (inlinedBody and
      // trivialDefinition refuse one before here): its named return variable (design.md 23) is
      // built in the caller's destination, which these bindings of parameters do not make.
      if (s.hasSret)
        unsupported(at, "an inlined call whose result is returned in memory");
      noteInlined(written);
      // Its instance's errors count, as an emitted function's do: until 2026-12-01 an instance inlined at each call was never
      // emitted, so `: small{y}` narrowing in Small<i32>'s constructor built silently. A static member of a class declared in a
      // template's function too, which has no arguments of its own: until 2026-12-24 what is wrong in a one-line one was not said.
      if (def != written || GlobalScope::declaredInCopy(def))
        useCopy(def);
      size_t first = s.hasThis ? 1 : 0;
      std::vector<std::string> texts;
      for (size_t i = 0; i < callArgs.size(); ++i)
        texts.push_back(argumentText(s.paramTys[first + i], callArgs[i], at));
      struct Restore
      {
        ~Restore()
        {
          e.inlining.erase(def);
          for (auto it = saved.rbegin(); it != saved.rend(); ++it)
            if (it->second)
              e.locals[it->first] = *it->second;
            else
              e.locals.erase(it->first);
          e.currentClassTy = classTy;
          e.initializerOf = initializerOf;
          e.lambdaContext = lambdaContext;
          e.currentFile = file;
          e.checkerChecked = checked;
        }

        Emitter& e;
        FunctionDecl* def;
        const Ty* classTy;
        Decl* initializerOf;
        Decl* lambdaContext;
        ParsedFile* file;
        const FunctionDecl* checked;
        std::vector<std::pair<Decl*, std::optional<Local>>> saved;
      } restore{*this, def, currentClassTy, initializerOf, lambdaContext, currentFile, checkerChecked, {}};
      auto bind = [&](Decl* d, Local local) {
        auto it = locals.find(d);
        restore.saved.push_back({d, it == locals.end() ? std::nullopt : std::optional<Local>(it->second)});
        locals[d] = local;
      };
      // Each bound to its value: a read takes it as it is, where a slot would take a store, and a load at each read. A
      // volatile parameter keeps its slot, whose every read is a load.
      size_t depth = inlining.size();
      auto byValue = [&](const std::string& value, const std::string& key, const std::string& type, const Ty* pt, bool isRef)
      {
        Local local{"", pt, isRef};
        local.inlineValue = value;
        local.inlineKey = key;
        local.inlineType = type;
        if (bound)
          bound->push_back(value);
        return local;
      };
      if (s.hasThis)
        bind(nullptr, byValue(thisArg, std::to_string(depth) + ".this", "ptr", nullptr, false));
      for (size_t i = 0; i < callArgs.size(); ++i)
      {
        const Ty* pt = s.paramTys[first + i];
        bool isRef = pt->isReference();
        std::string type = isRef ? std::string("ptr") : llType(pt, at);
        size_t space = texts[i].find(' ');
        std::string key = std::to_string(depth) + "." + std::to_string(i);
        if (isRef || !types.stripRef(pt)->isVolatile)
        {
          bind(def->params[i], byValue(texts[i].substr(space + 1), key, type, pt, isRef));
          continue;
        }
        std::string slot = inlineSlot(key, type);
        append(fn, "  store ", type, " ", texts[i].substr(space + 1), ", ptr ", slot, "\n");
        bind(def->params[i], Local{slot, pt, isRef});
      }
      inlining.insert(def);
      ArgsScope argsScope(*this, &args);
      currentClassTy = classTy;
      initializerOf = def;
      lambdaContext = nullptr;
      currentFile = def->file;
      checkerChecked = def; // (its own errors, which the checker said, are not said again)
      emit();
    }

    // A call of a trivial function (trivialDefinition) emitted as its body (inlineCall), its result
    // as the callee's return statement makes it (docs/compile-speed.md, "Inlining trivial functions"). Null for any other
    // call.
    std::optional<Value> inlinedBody(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, const std::string& thisArg, const std::string& sret, Span<Expr*> callArgs, Node* at);

    // A call of a trivial constructor (trivialConstructor) emitted as its member initializers on the
    // object at thisArg (inlineCall), as the constructor initializes them before its empty body
    // (docs/compile-speed.md, "Inlining trivial functions"). Null for any other call.
    std::optional<Value> inlinedConstructor(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, const std::string& thisArg, const std::string& sret, Span<Expr*> callArgs, Node* at);

    // leading: arguments already emitted, typed ("i64 16"), before callArgs (a class's operator new
    // takes the size before the placement arguments); emitted: when given, receives the typed text of
    // each argument of callArgs (what a placement operator delete is called with again).
    Value callFunction(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, const std::string& thisArg, const std::string& sret, Span<Expr*> callArgs, Node* at,
                       const std::string& indirect = "", const std::vector<std::string>& leading = {}, std::vector<std::string>* emitted = nullptr);

    // A member declared `= default`: the memberwise constructor, destructor, assignment or
    // comparison the compiler writes for it, on the object at thisArg.
    Value defaultedCall(FunctionDecl* f, const Ty* classTy, const std::string& thisArg, Span<Expr*> args, Node* at);

    // The memberwise body of a member declared `= default`, on the object at thisArg (and the one
    // at src: the other operand of a copy, move, assignment or comparison).
    Value defaultedOperation(FunctionDecl* f, const Ty* t, const std::string& thisArg, const std::string& src, Node* at);

    // a == b for the objects at those addresses, base by base and member by member, up to the first that differs. changeable: they
    // are the copies of a defaulted comparison that takes its objects by value, no const objects.
    Value memberwiseEqual(const std::string& a, const std::string& b, const Ty* t, bool changeable, Node* at);
    // Whether the == of two parts of type t of an object of class of only loads and compares: no function called, no loop.
    bool comparedInPlace(const Ty* t, ClassDecl* of, bool changeable, Node* at);
    // Of two objects of class t at a and b what c's defaulted comparison compares: of one that t inherits the base's parts alone.
    std::pair<std::string, std::string> comparedObjects(const GlobalScope::PartComparison& c, const std::string& a, const std::string& b, const Ty* t, Node* at);
    // The named bit fields of the storage unit whose first field is `first` (it alone stands for
    // the unit in StructInfo::fieldDecls; unitMembers), in declaration order, with their places and
    // declared types: what a defaulted comparison compares there one by one, as C++ compares
    // members (an unnamed field's bits and the unit's padding are none of them).
    struct UnitField
    {
      Decl* field;
      const BitfieldInfo* bits;
      const Ty* type;
    };
    std::vector<UnitField> bitfieldsOfUnit(const Ty* t, Decl* first, Node* at);

    // a == b of two parts (bases, members, elements, values of an alternative) of objects of class of at those addresses, two const
    // ones unless changeable, by what GlobalScope::partComparison chooses.
    Value partsEqual(const std::string& a, const std::string& b, const Ty* t, ClassDecl* of, bool changeable, Node* at);

    // a == b of two arrays at those addresses, element by element (the first that differs decides).
    Value arraysEqual(const std::string& a, const std::string& b, const Ty* t, ClassDecl* of, bool changeable, Node* at);

    // `x OP y` of the parts at a and b, emitted as that expression would be: c's function called, or the built-in operator on
    // what they convert to (a Direction's to its Enum).
    Value comparedAt(P op, const std::string& a, const std::string& b, const Ty* t, const GlobalScope::PartComparison& c, bool changeable, Node* at);
    // The same of objects of two types, ta at a and tb at b, each named as an lvalue of its type, a const one with asConst; by
    // chosen (a member) where it is not null, else by the operator that is found here (a range-for's `__begin != __end`, iteratorLoop).
    Value comparedAt(P op, const std::string& a, const Ty* ta, const std::string& b, const Ty* tb, bool asConst, Node* at, FunctionDecl* chosen = nullptr,
                     bool member = false);

    // A brace list as a value of a type that is no class (`x = {}`, `return {};`, an argument `{}`):
    // empty, the type's zero (value initialization); one value, that value converted; an SSE vector's,
    // its lanes (vectorFromList).
    Value braceScalar(BraceInitExpr* list, const Ty* t, Node* at);

    // An SSE vector made of a brace list's values (`__m128 v = {x};`, `__m128{x, y, z, w}`, `return {x};`):
    // its lanes in order, each value converted to the lane's type, the rest zero, as clang's vector
    // literal and MSVC's union give; one value that is a vector, or a class converting to one, is that
    // vector (a copy). More values than lanes are an error (the checker's first).
    Value vectorFromList(Span<Expr*> values, const Ty* t, Node* at);

    // Whether e is the literal 0, a null pointer constant.
    static bool nullPointerConstant(Expr* e);

    // One call argument as "<type> <operand>", converted to the parameter type (null: variadic).
    std::string argumentText(const Ty* pt, Expr* arg, Node* at);

    // For a call written by hand with an object's address (a struct's member comparison, `<=>`, a range for's end): a
    // copy of the object at addr when parameter type pt takes a class by value, which the callee owns and destroys; addr
    // itself for a reference. The object itself was passed until 2026-11-27, and a callee that changed or destroyed its
    // parameter changed or destroyed the caller's object.
    // given: how the object presents itself (the operands of a defaulted operator are const).
    std::string argumentCopy(const Ty* pt, const std::string& addr, Node* at, Given given = Given::ConstLvalue);
    // The call about to be emitted takes these arguments (argumentText's texts): the parameter objects argumentText built
    // for them (argumentObjects) are the callee's from here, no longer destroyed by an exception in the caller. Every
    // call of a kpp function whose arguments argumentText made calls it right before its call instruction.
    void handOverArguments(const std::vector<std::string>& texts);
    // A throw-expression among a call's arguments (`f(Owned(1), ok ? 0 : throw 7)`) destroys the statement's temporaries
    // itself before it throws (emitThrow's destroyTemps): the parameter objects built so far are among them then, as
    // the call they were built for never happens.
    void argumentsNeverPassed();

    // What a local reference to a scalar binds to: the value itself, or, for a const or rvalue
    // reference given a value of another type, a temporary of the referenced type holding the
    // converted value, as C++ binds it and as argumentText binds a parameter (`const double& d =
    // count;`, a `const B* const&` given a `C*`): the value's own storage holds another
    // representation, and a double read through an int's address is 4 bytes of garbage.
    // Whether e is a bit-field lvalue (`data.progress` with `uint8_t progress : 4`, a structured binding of one, a conditional
    // with one for an operand, [expr.cond] 5), to which a reference binds a temporary holding its value.
    bool bindsBitField(Expr* e);
    // The expression an operand e designates, through parentheses, an assignment, a prefix ++ or -- and a comma's right
    // operand (built-in ones), as GlobalScope's designatedName finds it: e itself where no such operator stands.
    static Expr* designated(Expr* e);
    // The member expression (or member's name) whose bit-field an operand e designates so; null for any other operand.
    static Expr* bitFieldDesignator(Expr* e);
    // The name those operators designate when it is no member's (a structured binding's, which
    // bindingBitfield maps to its field), or null.
    static Expr* bindingDesignator(Expr* e);


    // What a reference of type refTy, to no class, is bound to for value ([dcl.init.ref] 5): the object that value names or a
    // conversion function of its class refers to, or a temporary of the value converted.
    // direct: of `r{object}`, `r(object)` or a cast, a direct-initialization, which takes an explicit conversion function to the
    // referenced type as well ([over.match.ref] 1.1, [dcl.init.list] 3.10). kept: as referenceTarget's.
    std::string scalarReferenceTarget(const Ty* refTy, Expr* value, Node* at, bool direct, bool kept);
    // The one element of a brace list, an object of a class; null for any other list or expression.
    Expr* listedObject(Expr* init);
    // Whether a reference to `referenced`, no class, refers to the object that e names, not to a temporary converted from it.
    bool refersToOperand(const Ty* referenced, Expr* e);

    // A temporary of class type cls built from a non-class value through a converting constructor: what a reference parameter binds
    // to, alive until the end of the full expression, or, kept, as long as the variable being initialized (temporarySlot).
    std::string convertedTemporary(const Ty* cls, Expr* arg, Node* at, bool kept = false);
    // The address of what the cast of operand to a reference to another type names, as a reference declared of it (`T& r(operand);`,
    // [expr.static.cast] 4) is bound to it; none for a cast to a base or a derived class, and for one that reinterprets. A temporary
    // lives as long as the reference that the cast's result is bound to where the cast is one of extendingObjects.
    std::optional<std::string> castToReference(Expr* cast, Expr* operand);
    // The same of a C-style cast, `(const T&)x` or `T(x)` with T naming a reference type (castByName), which may read the operand's
    // bytes as another type; and the value of what it names, always.
    std::optional<std::string> namedByCast(Expr* cast, Expr* operand);
    Value valueByCast(Expr* cast, Expr* operand);
    // The address of the bytes that such a cast reads: e's own, of a text those of its characters. (Until 2026-12-29 the place
    // that held the characters' address, silently: `(const Header&)"abcd"`.)
    std::string bytesOf(Expr* e);
    // The address of what `T{x}` names, T a reference type (listByName).
    std::string namedByList(Expr* cast, Expr* list);
    // Whether the cast of operand, an object of no class, to the reference type `to` makes a temporary of the class referred to.
    bool castConstructs(const Ty* to, Expr* operand, Node* at);
    // The address that a reference of type t binds for e, an object of a class that is neither the type referred to nor derived
    // from it (GlobalScope::referenceFrom), or, for a type that is no class, a brace list of such an object: of what a conversion
    // function refers to, or of a temporary that one gives or a converting constructor makes, or of its part that is t's class.
    // direct: of a cast or a direct-initialization. whole: the object bound, isTemporary where it is one: of the statement's, or,
    // kept, one that lives as long as the variable being initialized (temporarySlot). None where nothing converts e.
    std::optional<std::string> boundByConversion(const Ty* t, Expr* e, bool direct, Node* at, Value* whole = nullptr, bool kept = false);

