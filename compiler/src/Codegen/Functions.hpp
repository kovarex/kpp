// struct Emitter's members: functions' names and signatures: the declarations, part of the struct's
// body, included in it in Codegen/Emitter.hpp; the definitions in Functions.cpp (codegen.cpp split,
// stage 2, 2026-11-05, moved without a change).
    // --- functions ---

    // IR name of a function (for an instantiation: with the class and template arguments),
    // computed once per function, class and arguments.
    struct NameKey
    {
      FunctionDecl* f;
      const Ty* classTy;
      std::vector<std::pair<Decl*, const Ty*>> args;
      bool operator==(const NameKey&) const = default;
    };
    struct NameKeyHash
    {
      size_t operator()(const NameKey& k) const
      {
        size_t h = std::hash<const void*>()(k.f) * 31 + std::hash<const void*>()(k.classTy);
        for (auto& [d, t] : k.args)
          h = (h * 1000003) ^ (std::hash<const void*>()(d) * 31 + std::hash<const void*>()(t));
        return h;
      }
    };
    // Its values stay where they are: usedFunctions' keys are views of them. Its keys' declarations stay allocated
    // while the session lives (nothing of a kept build is freed), so no address is reused under a cached name.
    // An instance's is worked out again by each edit's build that asks for it (checked: the Shared::debugGeneration of the last
    // time), as an edit can give its member another parameter type (`take(const Held<typename Pick<HIDES<T>>::Type>& held)`); one that
    // changed is kept aside. Until 2026-12-23 an emitter that had the name from an earlier build went on with it, and the program had the
    // function under both names (--verify-incremental: "what it wrote differs"; spec
    // kpp/server_member_of_an_instance_given_another_parameter_type_is_named_anew).
    struct FunctionName
    {
      std::string name;
      uint32_t checked = 0;
    };
    using FunctionNames = std::unordered_map<NameKey, FunctionName, NameKeyHash>;
    FunctionNames functionNames;
    std::vector<FunctionNames::node_type> retiredNames;

    const std::string& functionName(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy);

    // q, the qualified name of a member d, with the arguments written for the full specialisation
    // owning d (`template<> struct Limits<int>`) before the member's own name, so that the members
    // of two specialisations of one template differ (`Flag<true>::value`, `Flag<false>::value`),
    // and for each specialisation around d's class after its name (`Box<f32>::Inner::get`).
    // Unchanged for a member of any other class.
    std::string withSpecialisationArgs(std::string q, Decl* d);
    // The arguments of a specialisation in brackets, as its members' names spell them (`<int32, 3>`, `<(Kind)0>`): each as an
    // instantiation takes it, and the specialisation's number after them when one is not taken so (`<x>/spec6c1f0e2a_7`).
    std::string specialisationArgs(ClassDecl* spec);

    std::string computeFunctionName(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy);
    // GlobalScope::signatureMark as the names of function template f's instances have it after their arguments (`lists<int32>#8c5e1f03(...)`),
    // empty for none: worked out once in a build, as an edit may add another template of f's name.
    const std::string& signatureMark(FunctionDecl* f);
    std::unordered_map<FunctionDecl*, std::string> signatureMarks;
    uint32_t signatureMarksOf = 0; // (the Shared::debugGeneration they are of)

    // A member function's const, volatile, & and &&, as a name ends in them (` const &&`): nothing for a static one.
    static std::string qualifiersOf(const FunctionDecl* f);

    // The function as an error's `(in ...)` names it (currentContext): written as errors write types
    // (types.toString: `Item^`, `const Vector<int32>&`), its class with the instance's arguments, a
    // function template's arguments, its parameters and a const method's `const`, so that two
    // instances or overloads stay two texts (the checker's errors are a set). computeFunctionName's
    // structure, with the program's own spelling instead of the IR's.
    std::string displayFunctionName(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy);

    struct Signature
    {
      std::string returnType;
      std::vector<std::string> paramTypes;
      std::vector<const Ty*> paramTys; // null for this/sret
      bool hasThis = false, hasSret = false, variadic = false;
      const char* resultExtension = ""; // " signext" or " zeroext" for a narrow result (narrowExtension)
      // A definition's parameter attributes, one text per paramTypes entry or none at all (objectParameterAttributes:
      // the result slot and a class argument's copy of a kpp function), which its header and every declaration of it
      // (declarationText, the declare lines its header gives) carry alike.
      std::vector<std::string> attributes;
      const std::string& attributesOf(size_t i) const
      {
        static const std::string none;
        return i < attributes.size() ? attributes[i] : none;
      }
    };

    // A lambda's call operator's signature, as emitLambda writes its header and a caller declares it
    // (callClosure): the closure, the result's slot when it returns in memory, then the call type's
    // parameters; an unknown result is a pointer, as emitLambda emits its body.
    Signature lambdaSignatureOf(const Ty* callTy, Node* at);

    // `declare RET NAME(TYPES)`, as declareFromHeader reads it from the header of the definition.
    static std::string declarationText(const Signature& s, const std::string& name);
    // s's attributes (Signature::attributes) of a kpp function's definition of result type ret: the result slot's
    // and each class argument copy's (objectParameterAttributes).
    void withObjectAttributes(Signature& s, const Ty* ret, Node* at);
    // A C function's symbol on the target: its name, or the one macOS's headers give it (stat$INODE64 on
    // x86-64, fopen$DARWIN_EXTSN).
    std::string cSymbol(const std::string& name);

    // Whether the declarations of requests are recorded (Shared::requestDeclarations): a debug
    // build's modules, until level 0's barrier.
    bool recordingRequests() const { return !sh.barrierTaken && sh.moduleCount > 1 && sh.importableModules == 0; }

    void recordRequestDeclaration(const std::string& name, std::string declaration);

    // Runs f, a computation for a request's declaration, not part of what is being emitted: when it
    // fails (Unsupported), what fail() recorded is taken back (the error, the erroring mark of the
    // function being emitted, the last failure), and false is returned. The definition then fails
    // the same way where it is emitted, and reports it there.
    template<typename F>
    bool withoutFailing(F&& f)
    {
      const ErrorsSoFar before = errorsSoFar();
      bool shownBefore = lastFailureShown, askedBefore = lastFailureAsked;
      std::string failureBefore = lastFailure;
      try
      {
        f();
        return true;
      }
      catch (Unsupported&)
      {
        takeErrorsBack(before);
        lastFailure = std::move(failureBefore);
        lastFailureShown = shownBefore;
        lastFailureAsked = askedBefore;
        return false;
      }
    }

