// GlobalScope::Impl, phase 2, walking: the Walker, which types and checks bodies: part of the class's body, included in it in GlobalScopeImpl.hpp,
// its definitions in Walker.cpp (resolver.cpp split, 2026-11-05, moved without a change).
  // ---------------- phase 2: walking ----------------

  struct Walker
  {
    Impl& impl;
    TypeTable& types;
    ResolveStats& stats;
    const SymbolTable& symbols;
    const std::vector<Token>& tokens;
    std::string_view text;
    LocalStack locals;
    Scope* scope;            // Current lexical/semantic scope.
    const Ty* thisType = nullptr;
    const Subst* activeSubst = nullptr; // Set while checking a template body for an instantiation.
    int instantiationDepth = 0;
    // A function or member body instantiated through a chain of more than this many instantiations, each asked for by
    // the previous one's body, is not checked, and its call has no type (design.md 3, "Instantiation depth"; codegen's
    // Emitter::maxInstantiationDepth, the same 64, reports such a chain). Until 2026-12-01 16, below codegen's: element 15
    // of a Tuple, `std::get<15>(t)`, is a chain of 17 get instances (each `Rest::get<I - 1>()`), so OpenTTD's
    // `PostFromNet(..., std::get<Tcb>(_callback_tuple), ...)` had no type for Tcb 15 and up of its 28 callbacks, and
    // codegen refused it, "a call to CommandHelper::PostFromNet whose template arguments could not be deduced".
    static constexpr int maxInstantiationDepth = 64;
    const ParsedFile* file = nullptr; // The file the tokens belong to (for --why sites).
    const ParsedFile* probedFile = nullptr; // A requires-expression's probe, which has no file: the code's, for required `this.`'s error.
    Expr* current = nullptr;          // The expression being typed (for --why sites).
    // --char-sign-warnings: comparisons of a plain char by size with a constant of 0 to 127 (`c >= '0'`), said at the end
    // of their full expression unless a && or || pairs one below with one above of the same char (`c >= '0' && c <= '9'`,
    // whose result is the same either way): the comparison and the char.
    std::vector<std::pair<BinaryExpr*, Expr*>> charCompares;
    // Of an instance's walk: where it was first asked for (the asking walk's expression), for the
    // messages about it.
    const ParsedFile* requestFile = nullptr;
    uint32_t requestToken = UINT32_MAX;
    // Of an instance's walk: the request made from code that is no instance's (a function the program
    // wrote, a file's walk) that it comes from in the end, through the instances that asked for one
    // another: `this->context.emplace(this)` for UniquePointer<T>::construct's `new T(...)` (kpp --lsp:
    // the references of a constructor an instance runs, InstanceRecord::rootFile).
    const ParsedFile* rootFile = nullptr;
    uint32_t rootToken = UINT32_MAX;
    FunctionDecl* bodyOf = nullptr;   // The function whose body is being walked.
    FunctionDecl* probedBody = nullptr; // A requirement's probe's: the function its requires-expression is in, for access
    // The classes whose bases memberOfInstantiatedBases is looking through, the innermost first.
    struct SearchedClass
    {
      const Ty* type;
      const SearchedClass* outer;
    };
    const SearchedClass* searchedClasses = nullptr;
    Expr* const* walkedArgs = nullptr; // see WalkedArgs
    std::vector<const Ty*> walkedArgTypes;
    const Ty* deducedLocal = nullptr;  // the type that walkDecl just deduced for a variable, an `auto` one's, for walkLocalDecl
    Decl* declaredBeforeInit = nullptr; // a local walkDecl declares after its type, before its initializer (walkLocalDecl)
    Type* initTypeWalked = nullptr;     // `T x(args)`: the type its initializer, the parser's `T(args)`, shares, walked as the declaration's
    const Type* boundsSaid = nullptr;   // the array type of the variable declared here, whose bounds checkArrayBounds says
    const Type* runtimeBound = nullptr; // that of `new T[n]`, whose first bound is no constant
    const Expr* unmade = nullptr;       // the call of a function that is a decltype's operand: it makes no object ([dcl.type.decltype] 2)
    // What a decltype's operand e is that may be such a call: e, or what its parentheses or its last comma give.
    static const Expr* madeLast(const Expr* e);
    // Whether the call c names the type of the object that it makes, `Belt(1)`, and no function.
    static bool makesItsType(const CallExpr* c);
    size_t blockLocals = 0;            // where the innermost block's locals start (checkDeclaredOnce's message)
    std::vector<size_t> blockStarts;   // where each enclosing block's locals start, the innermost last (whenUse)
    // Where the locals of the scope a declaration is in start, which it may not declare again (checkDeclaredOnce): the
    // innermost block's, a case group's, or what a function, lambda, handler, if, for, while or switch declares before its
    // body, the scope of the body's outermost block too ([basic.scope.block] 2). SIZE_MAX: none known (a walk that starts
    // inside a body, the locals around it given), nothing checked until a block begins one.
    size_t scopeLocals = SIZE_MAX;
    const Stmt* scopeBody = nullptr;   // the body whose outermost block is in the scope begun at scopeLocals
    const char* scopeOwner = nullptr;  // what declares the names that scope begins with, for a message ("the function's parameters")
    // A scope of names that begins where it is made, at a function's parameters or an if's parentheses, and ends with it
    // (blockLocals SIZE_MAX until its body's block begins).
    struct NamesScope
    {
      NamesScope(Walker& w, const char* owner)
        : walker(w), at(w.locals.mark()), outer(w.scopeLocals), outerBlock(w.blockLocals), outerBody(w.scopeBody), owner(owner),
          outerOwner(w.scopeOwner)
      {
        w.scopeLocals = at;
        w.blockLocals = SIZE_MAX;
        w.scopeBody = nullptr;
        w.scopeOwner = owner;
      }
      ~NamesScope()
      {
        walker.scopeLocals = outer;
        walker.blockLocals = outerBlock;
        walker.scopeBody = outerBody;
        walker.scopeOwner = outerOwner;
      }
      // Walks s, the body: its outermost block is in this scope. An implicit else (design.md 7.4) is the statements after
      // the if as written, in the scope of the block around it.
      void body(Stmt* s)
      {
        bool implicitElse = s && s->kind == NodeKind::BlockStmt && static_cast<BlockStmt*>(s)->implicitElse;
        walker.scopeLocals = implicitElse ? outer : at;
        walker.blockLocals = implicitElse ? outerBlock : SIZE_MAX;
        walker.scopeOwner = implicitElse ? outerOwner : owner;
        walker.scopeBody = s;
        walker.walkStmt(s);
        walker.scopeLocals = at;
        walker.blockLocals = SIZE_MAX;
        walker.scopeOwner = owner;
        walker.scopeBody = nullptr;
      }
      Walker& walker;
      size_t at, outer, outerBlock;
      const Stmt* outerBody;
      const char *owner, *outerOwner;
    };
    int undecidedBranches = 0;         // inside an instance's `if constexpr` branch this walk could not decide
    // Under --no-implicit-fallthrough, of the switches checkCaseEnds saw: their labels (any other is nested in a
    // statement) and each `fallthrough;` ending a group with another after it (any other is misplaced).
    std::unordered_set<const Stmt*> switchLabels, placedFallthroughs;
    int cSwitchBodies = 0; // inside a switch of C or C++ text (SwitchStmt::cRules): C++'s labels, no rule of kpp's
    // The code generator's re-typing of an instance's copy with a type pack bound to one element
    // (a fold over the pack, GlobalScope::retypeFor): its static_asserts were checked with the
    // whole pack, and a fold over the pack cannot be evaluated against one element.
    bool retypingElements = false;
    // Of an expression typed apart from the function it is written in (Impl::typeOfSignatureExpression): the locals around it
    // are not all known, nor how the code there sees them (Impl::capturedAs).
    bool apart = false;
    // Of that re-typing for one element of a parameter pack (to emit its expansion's pattern): an
    // if constexpr keeps the branch the instance took with the whole pack, which one element
    // would decide anew (`isConstructible<T, Input&, Args&&...>`, false for each element alone).
    // Not for a `for constexpr` element, whose body's if constexpr depends on it.
    bool keepConstexprBranches = false;
    // Of that re-typing for one element of a `for constexpr` (GlobalScope::retypeFor's path): the statements from the
    // function's body down to the loop, the loop last. Only they, the loop whole and the declarations they hold are
    // walked, what else is in the function keeping its typing: an element's re-typing costs the loop's body, not the
    // function around it (kovarex, 2026-11-17: 400 alternatives beside a 2,000-case switch, 0.47 s of codegen).
    const std::vector<Stmt*>* retypePath = nullptr;
    // The function that such a re-typing types again in place, for an expansion or a loop in its body or its member initializers:
    // what its declaration writes names no element and is typed already, so of its parameters the names alone are taken
    // (takeParams). The type of a parameter pack is a pattern of its own, walked for each of the pack's elements: with it an
    // expansion of n elements walked it n * n times. Null in any other walk.
    const FunctionDecl* typedAgain = nullptr;
    // While a `for constexpr`'s body that every element's walk types in place is walked for one of them: what is rewritten
    // of it (noteRewrite), put back after it. Of that re-typing: the code generator's, which puts back once it has emitted
    // the element.
    Rewrites* elementRewrites = nullptr;
    // Of that re-typing for one element of an expansion: the pattern the code generator emits for it, and those around that
    // one (TemplateArgs::elementPattern, patternsAround). Each is typed for its element (ElementScope); what is around them
    // keeps its packs whole, as the walk of the instance typed it. Null otherwise, and in the pattern emitted, which holds
    // no other.
    const TemplateArgs* elementArgs = nullptr;
    // In a pattern typed so: the packs whose mentions name one element, activeSubst binding them whole. Null outside, and in an
    // expansion or a fold inside it, which takes its packs whole.
    const std::vector<Decl*>* elementPacks = nullptr;
    uint32_t elementIndex = 0;
    // The lambdas of patterns whose call operators the code generator is emitting, the innermost first.
    const ElementClosure* elementClosure = nullptr;
    // While an expansion's pattern is typed for one of its elements (typeOfExpansion), for which activeSubst binds the packs
    // (Subst::Pair::pack): those that the innermost such expansion expands (forEachElement).
    const std::vector<Decl*>* expandedPacks = nullptr;
    // The elements the patterns around the walk are typed for, the outermost first: typeOfExpansion's, and the code
    // generator's element (elementIndex) where its pattern is typed once. A lambda there is a closure of its own for
    // each ([temp.variadic] 5), its type told apart by them (TypeTable::lambda's element, the instance's hash): the same
    // type in the instance's walk and in the code generator's for that element, so that the closure it builds is the
    // one a call deduced (`sumOf([&args] { ... }...)`, Unreal's TStaticArray).
    std::vector<uint32_t> expansionTrail;
    struct TrailScope
    {
      TrailScope(Walker& w, bool on, uint32_t element) : walker(w), add(on)
      {
        if (add)
          walker.expansionTrail.push_back(element);
      }
      ~TrailScope()
      {
        if (add)
          walker.expansionTrail.pop_back();
      }
      Walker& walker;
      bool add;
    };
    // How many of the locals stand around the innermost pattern of a `...` that the walk is in (an expansion, a fold, `sizeof...`, a pack
    // of parameters, bases or member initializers, a `for constexpr`'s list): a parameter pack among them may be named there, no other
    // ([temp.variadic] 5). None outside every pattern.
    size_t expandable = 0;
    struct PatternScope
    {
      PatternScope(Walker& w, bool on) : outer(w.expandable)
      {
        if (on)
          w.expandable = w.locals.items.size();
      }
      Restore<size_t> outer;
    };
    // Whether d, a parameter pack among names (the locals, or those with more declared in them), may be named here.
    bool isExpandable(const Decl* d, const LocalStack& names) const;
    // Errors at the names of parameter packs that written has outside the pattern of every `...` (forEachUnexpandedName), where names holds
    // a pack from first on: said where they are written, in a template that nothing instantiates too.
    void checkPacksExpanded(Node* written, const LocalStack& names, size_t first);
    // An error at n, an expansion, a fold, a `sizeof...` or a pack of parameters, that expands nothing: its pattern names no parameter pack
    // but those that a `...` in it expands. And at a fold with a pattern on both sides ([expr.prim.fold] 3). Asked once the pattern is
    // walked: a name in it that nothing declares has an error of its own.
    void checkPattern(Node* n, const LocalStack& names);
    // The same of the `...` of a declaration, which expands parts together: a class's base, a member initializer, a using-declaration.
    void checkPattern(const std::vector<Node*>& parts, uint32_t token, const char* what, const LocalStack& names);
    bool namesPack(Node* pattern, const LocalStack& names) const;
    // Return statements inside lambdas / auto functions record their type here.
    std::vector<const Ty*> returnFrames;
    // How many frames returnFrames had when the function whose body is walked began, its return type declared (no `auto`
    // to deduce): its returns give no type that frame waits for, so a `for constexpr` in it walks no element's body to
    // find one. SIZE_MAX outside such a body. (A lambda's body pushes a frame of its own: deducing again.)
    size_t declaredReturnFrames = SIZE_MAX;
    // The instance whose code this walks: what its code returns is said from the first `return` on, for the calls that the rest of
    // the code makes of the same instance ([dcl.spec.auto.general]: "the return type deduced from that statement can be used in the
    // rest of the function").
    struct OwnResult
    {
      const Ty** said = nullptr;                      // InstanceRecord::deducedReturn; null where no call asks there
      const Node* code = nullptr;                     // its copy of the function or of the lambda
      std::vector<const Ty*>* params = nullptr;       // a lambda's, whose call operator's type is said
      size_t frames = SIZE_MAX;                       // returnFrames' size in that code itself
    };
    OwnResult ownResult;
    void sayOwnResult(const Ty* returned);
    std::string resultName(bool ofLambda) const;
    void checkGivesResult(const ReturnStmt* s, const Ty* given, const Ty* result, bool ofLambda, bool deduced);
    // Walks code, an instance's copy of a function. result: the type that an `auto` result has by what the code returns, null
    // until the first `return` and where none gives it one (InstanceRecord::deducedReturn).
    void walkInstance(FunctionDecl* code, const Ty*& result);
    // The lambdas whose bodies are being walked, the innermost last: returnFrames' size once the frame of each was pushed,
    // and the return type written for it (`[]() -> Number { ... }`), null where it is deduced. A return in its body
    // copy-initialises that type, checked as a function's result is.
    struct LambdaReturn
    {
      size_t frames = 0;
      const Ty* declared = nullptr;
      const Ty* written = nullptr; // as written, with its `auto` (`-> const auto&`); null where none is
      size_t locals = 0;           // the mark of its own locals, its parameters the first (after its captures)
    };
    std::vector<LambdaReturn> lambdaReturns;
    // Set on the scratch walkers that probe a requires-expression's requirements: an explicit
    // conversion of a class to a type that is no class (`bool(instance)`) is typed only when
    // the class has an operator for it, since a requirement holds exactly when it is valid.
    bool probing = false;
    // Beside probing or substituting: whoever asks is to be told what the expression uses too, for its access (namingClasses,
    // Impl::namesOnlyAccessible). The walk then makes the checks of constructions, conversions and arguments that the same
    // expression has in a function's body, which note what it uses without naming it; their errors are counted with the others.
    bool asksAccess = false;
    // A list of arguments of the walk's own being packed or arranged (an operator's two operands, a typed union's creator's
    // arguments after its tag), which no node holds: its rewrite is not noted (noteRewrite).
    const Span<Expr*>* localArguments = nullptr;
    // An expression statement's expression, whose value nothing uses: a `?->` there gives nothing (design.md 23a).
    const Expr* unusedValue = nullptr;
    // Reporting the names a requires-expression's requirements did not find (reportUndeclared): a class's member it has
    // not is a requirement not met there, no error.
    bool replayingRequirements = false;
    // Walking a parameter's default argument: an immediate (consteval) call in it is evaluated at each call that
    // uses it, where `caller` has a site (C++'s [expr.const] 16: not where it is written).
    bool inDefaultArgument = false;
    // A probe's errors that C++ makes ill-formed (reportCheck, reportHere: a member function that is not const called on a
    // const object, a const object assigned or bound to a non-const reference, ...), counted, not reported: a requirement
    // whose walk adds one is not met, as C++'s overload resolution finds no candidate for it (until 2026-11-18 the
    // requirement was met, `requires { value.f(); }` true for a const value).
    uint32_t probeErrors = 0;
    bool inSpecializationPattern = false; // a class's or a variable's specialization's arguments, which no instance walks again
    // A probe's names that nothing declares, kept for the walker that made it (a requires-expression in a template's own
    // walk or in a function that is no template), which reports them: in a requirement that depends on nothing they are
    // an error as anywhere, never a requirement false (C++'s two phases; until 2026-11-10 silently false, or true for a
    // type requirement). Null: none kept.
    struct UndeclaredSeen
    {
      QualifiedName name;
      uint32_t token;
      bool dependentCall;
    };
    std::vector<UndeclaredSeen>* undeclaredSink = nullptr;
    // A file's walk (GlobalScope::resolveFile): a template's functions are walked as tasks of their own (Impl::DeclWalk), whose
    // counts go into this walk's `stats` once all are done. No other walk queues any: its `stats` ends with it.
    bool queuesBodies = false;

    // While probing or substituting, whether C++ forms an expression of operands of these types (ExpressionForms.cpp); in a
    // body the checker's and the code generator's errors say what it does not. True, or not refused, where a type is not known.
    // Explicit: the C-style cast `(T)e` and its functional form `T(e)` ([expr.cast] 4).
    enum class ProbedCast : uint8_t { Static, Reinterpret, Const, Dynamic, Explicit };
    // from: the operand's type with its value category (argumentType's). at: the expression that makes the object
    // (constructionRefused).
    bool castForms(ProbedCast form, Expr* operand, const Ty* from, const Ty* to, const Node* at = nullptr);
    bool castRefused(ProbedCast form, Expr* operand, const Ty* from, const Ty* to, const Node* at = nullptr);
    // `T(args)`, or `new T(args)` (at is the NewExpr), no list: T() of a reference, T(a, b) of a scalar, a class none of whose
    // constructors takes them.
    bool constructionRefused(const Ty* t, Span<Expr*> args, const Node* at = nullptr);
    // `delete e` of an e of this type: no pointer to an object, nor a class that converts to one, or an object whose
    // destructor is deleted. (Of access the checks of what an expression uses tell: notesAccess.)
    bool deletionRefused(const Ty* operand);
    // A condition, an operand of `!`, `&&` and `||`, of no class (whose conversion checkClassToScalar judges): a value that no
    // direct-initialization makes a bool of.
    bool conditionRefused(const Ty* t);
    // `x = {v}`, x an object of type object, a reference to it as lhs has it: a scalar's `x = T{v}`, a class's operator= given
    // the list ([expr.ass] 9).
    bool listAssignmentRefused(const Ty* object, const Ty* lhs, BraceInitExpr* list, uint32_t token);
    // `x.~T()` of an object that has no destructor to call here: void, an array, a function, a class whose destructor is deleted
    // ([expr.prim.id.dtor], [class.dtor]).
    bool destructionRefused(const Ty* object);
    // `throw e` of a value no exception object is made of: void, an abstract class, one that e does not copy or move ([except.throw] 3, 5).
    bool throwRefused(Expr* operand, const Ty* t);
    // `x.*p`, `x->*p` of an x that is no object of p's class or of one derived from it ([expr.mptr.oper] 2-5).
    bool memberPointerRefused(BinaryExpr* b, const Ty* pointer);
    // Whether t has a destructor that is not deleted.
    bool reachesDestructor(const Ty* t);
    // Whether what is from (what a pointer points to, or a reference refers to) as a to drops a const or a volatile, at any
    // of the levels of pointers both have ([expr.const.cast] 8).
    bool losesQualifiers(const Ty* from, const Ty* to);
    // Set on the walker that types a declaration's expression under a substitution (a decltype in a
    // signature, as deduction types it again): what does not form there is a substitution failure.
    bool substituting = false;
    // The expression is a class's or an alias template's, not a function's (walkInSignature).
    bool classCode = false;
    // t, or no type when one of the operands given was typed as none, while probing or substituting:
    // an expression whose operand does not form does not form ([temp.deduct] 8: `decltype(T::value, 1)`,
    // `sizeof(T::value)`, `(void)t.size()` for an int). Until 2026-11-10 the comma, the casts, sizeof,
    // noexcept and the operators kept their own type, so a template stayed a candidate and a requirement
    // held where C++ has a substitution failure. A body's walk keeps an operand's error to the operand.
    const Ty* formedOnly(const Ty* t, const Expr* a, const Expr* b = nullptr, const Expr* c = nullptr);
    // Code generation says what it cannot make, and makes nothing of what is not evaluated, the operand of decltype, noexcept, sizeof or
    // typeid: a part of it that is no expression, `h[1]` in `sizeof(twice(h[1]))` of an h without an operator[], is said here where
    // nothing else is said of it, and so is what no constant names whatever its value needs (constant): a field without an object. In a
    // probe it counts as an error. Whether there is none.
    bool checkUnevaluated(Expr* operand, bool constant = false);
    // The first part of e that has no type while each of its own parts has one; null where there is none, or where one of its own is
    // not told yet (the variable of a `for constexpr` in a lambda, and what that one decides: waitsForParameter). Of an expansion, in
    // an instance, what its walk left of the first element that has one (typeOfExpansion).
    Expr* untypedPart(Expr* e);
    // Whether n names something that code under unboundParameter() declares and whose type that one decides, or has a part of such a
    // type: `n` of `auto n = pick(v);` in a generic lambda `[](auto v) { ... }`, a call of a lambda written there, a member of a class
    // declared there. An instance walks that code once without an argument for the parameter, and then for each call's (for each
    // element of a `for constexpr`): that walk tells what n is.
    bool waitsForParameter(Node* n) const;
    // Why e has none: "int32 has no member 'x'".
    std::string untypedText(const Expr* e) const;
    // The first name in e of a field whose class has no object there: `Counter::count` outside Counter's own functions. Only the operand
    // of a sizeof, a decltype or another expression that is not evaluated names one so, and `&` ([expr.prim.id.general] 3).
    const NameExpr* fieldAlone(Expr* e);
    // Whether sizeof (alignof, with alignment) of a t, or of an expression of that type, is ill-formed ([expr.sizeof] 1,
    // [expr.alignof] 1): of a class that the program only declares, of void, of a function, of arrays of those, and sizeof
    // of an array without a length. Not of a t that the parameters of an enclosing template decide.
    bool hasNoSize(const Ty* t, bool alignment);
    // The type of no kind that one of a call's arguments, or an element of its braces, was typed as while probing or
    // substituting; null for none. The name of several functions, or a member function's not called, has none until the call
    // chooses by it, and is left to that. (Until 2026-12-22 `requires { use(t.nothere); }` held for every type.)
    const Ty* unformedArgument(Span<Expr*> args);
    // Whether a cast to `to` chooses one of the functions that an expression names (namesFunctionsWithoutTarget; [over.over] 1).
    bool castChooses(Expr* functions, const Ty* to);
    // Whether one of a fold's operators, over elements of these types and its initial value, does not form while probing or
    // substituting: each as the binary operator of two such operands ([temp.variadic] 10).
    bool foldRefused(FoldExpr* f, const Ty* elements, bool right, const Ty* initType);
    // t where it is no known type, or the first such of a pack's elements; null for none.
    static const Ty* unformedType(const Ty* t);

    int forConstexprDepth = 0; // for constexpr bodies this walk is inside (typed with the variable unbound)
    int plainElementWalks = 0; // bound to one element of a for constexpr in a function that is no template: no instance to wait for
    int elementWalks = 0;      // bound to an element of a for constexpr (any): what it decides adds to IfStmt::constexprSeen, Decl::whenSeen
    int inPlaceWalks = 0;      // of those, in a loop whose elements share one body of nodes

    // The elements of a for constexpr list under the current substitution: the types of
    // `types<A, B>`, the constants of `{1, 2}`, the descriptors of `alternatives(U)` and of
    // `members(T)`. False when one cannot be told yet.
    bool forConstexprElements(ForConstexprStmt* f, std::vector<const Ty*>& out);
    void walkForConstexprList(ForConstexprStmt* f);
    // The walk of a copy that constants run (Impl::constantsBody, constLambdaNodes; a retype besides, whose local types are kept):
    // a `for constexpr` gets a body of nodes for each element, and what the nodes copied share with the copy is not walked.
    bool elementCopies = false;
    void walkForConstants() { retypingElements = localTypesKept = elementCopies = true; }
    void walkElementCopies(ForConstexprStmt* f);
    void noteConstLambda(LambdaExpr* l, const Ty* lambdaTy);
    bool reflectionElements(Node* list, std::vector<const Ty*>& out, bool& dependent);
    const Ty* reflectedType(Expr* subject);
    const Ty* typeOfReflectionIndex(IndexExpr* i);
    const Ty* typeOfReflectionSize(MemberExpr* m);

    // Per lambda / auto function this walk entered: whether it returns `decltype(auto)`, so that
    // its returns record their expression's decltype (`f(x)` returning int& stays int&).
    std::vector<bool> decltypeReturns;
    // The variables the lambdas this walk is in capture by copy without being `mutable`: const in
    // their bodies (a const local item over each), which a write's error names.
    std::vector<Decl*> constCopyCaptures;
    // The type of the local whose item is at i, a reference's referent, null where it is not told here (an `auto` not deduced):
    // as the code here sees it, const where it is the copy of a lambda that is not mutable; own: as the variable itself is.
    const Ty* localTypeAt(size_t i, bool own);
    // Pushes over that local the copy a lambda holds of it, as the lambda's body sees it ([expr.prim.lambda.closure] 12): of the
    // variable's own type, const unless isMutable; a parameter pack's elements alike. False: its type is not told here.
    bool pushCopy(size_t i, bool isMutable, uint32_t lambda);
    // The type of pack, one that a lambda around holds by an initializer (`[...held = args]`), as its own declaration's walk has it.
    const Ty* ownPackType(const Decl* pack) const;
    // How the code here gives that local to a lambda that captures it by copy (Impl::capturedAs), where that is to be noted.
    std::optional<CapturedAs> capturedAt(size_t i, const LambdaExpr* l);
    // The packs that a pattern names of those that the lambdas around it hold by an initializer (`[...held = args]`), each with
    // the types of its elements.
    std::vector<std::pair<Decl*, const Ty*>> capturedPacksIn(Node* pattern);
    // Pushes over each of those its element i, which the pattern typed for that element names.
    void pushCapturedElements(const std::vector<std::pair<Decl*, const Ty*>>& packs, size_t i);

    // The type `decltype(e)` names, for a `decltype(auto)` return, given e's type t: a variable
    // or member named without parentheses has its declared type, any other lvalue is a reference
    // to its type, a call or cast keeps the reference its type has.
    const Ty* decltypeOf(Expr* e, const Ty* t);
    // The type of the name e as decltype takes it, given t, its type as an expression: that of the variable itself, as it is
    // declared, where e names a copy of it that a lambda around holds, const in one that is not mutable
    // ([dcl.type.decltype] 1.3, [expr.prim.id.unqual] 3). t for anything else.
    const Ty* declaredTypeOfName(const Expr* e, const Ty* t);

    // A typed union (`union enum`, design.md 8.5), given its class type; null for anything else.
    static ClassDecl* typedUnionOf(const Ty* t);

    // `types<A, B, C>`: the compile-time list of types of design.md 8.1 (a builtin name).
    bool isTypesList(const NamedType* n) const;

    // `members(T)` (design.md 8.3), `alternatives(U)` (8.5): the type reflected on, or null when
    // the node is no such list.
    Expr* reflectionSubject(Node* list) const;
    // Walks an operand that may name a type: `members(T)`'s, `alignas(T)`'s.
    const Ty* walkNamingType(Expr* operand);
    // A `u[]`'s switch (design.md 8.5): the member u[] is read by in its body, and the one error naming the alternatives
    // its statement is not valid for (failures: each element's errors).
    std::string memberOfEveryAlternative(Stmt* body);
    void reportEveryAlternative(ForConstexprStmt* f, const std::vector<const Ty*>& elements, const std::vector<std::vector<std::string>>& failures);

    // The enumerator of union u's tag that an index written as a bare name names, when the name
    // means nothing where it is written (`p[Integer]` outside the union: design.md 8.5).
    EnumeratorDecl* alternativeNamed(ClassDecl* u, Expr* index);

    // The typed union whose alternative a descriptor names (`for constexpr (auto a :
    // alternatives(U))`), with the alternative's index; null for a member descriptor.
    static ClassDecl* alternativeOf(const Ty* descriptor, size_t& index);

    TokenScope tokenScope; // this walker's file is where literals are read from, lookups included
    Walker* outerOnStack = nullptr; // the walk this one is nested in on its thread (walkOnStack)
    // code: whose code it walks, with the locals around it (LocalStack::writtenIn, code); its own `file` is where it reports,
    // null for a walk whose errors are no one's.
    Walker(Impl& impl, ResolveStats& stats, LocalStack code, const std::vector<Token>& tokens, std::string_view text);
    ~Walker() { walkOnStack = outerOnStack; }

    // The code walked is d's from here to the end of the block, unless a function's body around d is: that function's.
    struct CodeOf
    {
      CodeOf(Walker& w, const Decl* d) : locals(w.locals), outer(w.locals.code), typeOf(w.locals.typeOf), known(w.locals.codeKnown)
      {
        if (const Decl* alias = LocalStack::aliasOf(d))
          this->locals.typeOf = alias;
        if (w.bodyOf)
          return;
        this->locals.code = d;
        this->locals.codeKnown = true;
      }
      ~CodeOf()
      {
        this->locals.code = this->outer;
        this->locals.typeOf = this->typeOf;
        this->locals.codeKnown = this->known;
      }
      CodeOf(const CodeOf&) = delete;
      CodeOf& operator=(const CodeOf&) = delete;

      LocalStack& locals;
      const Decl* outer;
      const Decl* typeOf;
      bool known;
    };

    std::string_view spelling(uint32_t token) const;
    // A literal's spelling, from the file it was parsed from (the walk may be another file's).
    std::string_view spelling(const LiteralExpr* l) const;

    // --- statistics helpers ---

    void countUnresolved(const QualifiedName& name, uint32_t token);

    // A name nothing declares: an error at the name. In a template, as C++'s two phases have it
    // ([temp.res]): in its own walk when the name does not depend on its parameters, and a call
    // whose argument does (argument-dependent lookup with the instance's types), or a name a base
    // that is a parameter may declare, in each instance whose function the program emits.
    // dependentCall: the name is called with an argument whose type depends on a parameter (or is
    // not known).
    const NameExpr* undeclaredLater = nullptr; // a subscript's lone index name, judged by the subscript (a typed union's tag)
    // A scoped library's names are written NAME::name (design.md 16): no using-directive or
    // namespace alias brings them in.
    void checkNotLibrary(const QualifiedName& name, uint32_t token);
    void checkNotLibrary(const Type* type, uint32_t token);
    void reportLibraryBroughtIn(const Scope* library, uint32_t token);
    // The namespace that `using namespace N;` names here, null where there is none, which is an error, as a library is.
    Scope* namespaceOfDirective(const UsingDirectiveDecl* u);

    void reportUndeclared(const QualifiedName& name, uint32_t token, const NameExpr* at = nullptr, bool dependentCall = false);
    // The type that name's qualifier names, asked for name's last part, which name's lookup did not find: "Fast has no member
    // 'LIMIT'", or what else keeps the name from it. False, nothing said, where that type is not known here.
    bool reportMissingInQualifier(const QualifiedName& name, uint32_t token);
    // The same of a name that the lookup did not find, wherever in it the part that is missing stands: in a probe counted (probeErrors).
    // False where nothing here tells, or where it is a namespace that lacks it.
    bool reportMissingMember(const QualifiedName& name, uint32_t token);
    // The declaration of name, `name` or `::name`, whose `when` is false here (design.md 19), null for none.
    Decl* absentNamed(const QualifiedName& name);
    // A name's parts, without their template arguments ("outer::Cell").
    std::string partsText(const QualifiedName& name) const;
    // The constants that a specialization's arguments write (`template<> struct Spec<held>`, a function's, a variable's): one
    // that the compiler cannot evaluate is an error (true), for which of the template's uses it is for is not known. (Not in a
    // class template's body, whose instances decide them.)
    bool checkSpecializationConstants(Decl* d, const QualifiedName& name);
    // The arguments that a class's or a variable's specialization is for, given to the template that it is of as a use gives them
    // (`template<> struct Small<300>`, `template<typename T> struct Pair<T, 3>`): the specialization is for no use of the template
    // where that takes none of them.
    void checkSpecializationArguments(Decl* d);

    // The function's copy by whose use what is wrong in the code walked counts; none where it counts by something else: plain
    // code's, a generic lambda's for a call, an initializer's check's.
    FunctionDecl* countedBy() const;

    // An error in an instance's body: counts once its function is emitted (an `if constexpr` branch
    // the walk could not decide may be the discarded one, and a member of a class template's
    // instance that nothing calls is never instantiated in C++: Array<const char, N>::fill).
    // because, codegenSays, alone: CheckerError's.
    void reportInInstance(uint32_t token, std::string message, Node* because = nullptr, bool codegenSays = false, bool alone = false);
    bool saysInInstance() const; // (whether it says anything here)
    // Where an instance's copy a constant evaluation of the checker runs for this walk counts (ranInChecker), as an error
    // reported here would (reportInInstance): plain code's (plain, counting), with what an instance's walk's errors belong to
    // (in: its function, a generic lambda's copy for a call, its parameter for a default argument), or nowhere (neither: an
    // `if constexpr` branch the walk could not decide). A probe asks for the walk it probes for, and an instance's walk with
    // nothing of its own yet (a class's members' types, an initializer typed for its value) for the one that asked for it.
    struct ConstAsker
    {
      const void* in = nullptr;
      bool plain = false;
    };
    ConstAsker constAsker() const;
    void checkTestStatementName(const AssertStmt* a);
    // `check(a == b)`, `require(a < b)` in a test: the runner's __kppEqual (Less...) compares, so a comparison of no
    // operator fails in its body, at the runner's text (`<tests>.kpp`). Its error is the check's, at its operator.
    void checkTestComparison(const AssertStmt* a);
    // The class branch's error for a comparison of a class operand that no operator takes: none to call, or only the
    // built-in one comparing a pointer with a number ([expr.eq] 2, [expr.rel] 2). Set where the walk reports it.
    std::string missingComparison;
    void checkTestDeclaration(FunctionDecl* f);

    // A warning at token: in an instance's body one that counts once its function is emitted
    // (Impl::instanceWarnings), none in an `if constexpr` branch the walk could not decide.
    void reportWarning(uint32_t token, const std::string& message);
    // A warning when next, the statement after s in a block, is indented as if it were in the body of the if, else,
    // for or while that s ends with, a single statement without braces (clang's -Wmisleading-indentation): next starts
    // its line at the body's indentation, deeper than the line of the body's keyword. A tab counts to the next multiple
    // of 8 columns; a line whose indentation mixes tabs and spaces is left alone.
    void checkMisleadingIndentation(Stmt* s, Stmt* next);
    // A function returning a value whose end control can reach is an error, as C#'s and Java's is ("not all code paths
    // return a value"; C++ leaves it undefined, and it returned garbage): every path ends in a return, a throw, a call of
    // a [[noreturn]] function, an endless loop, or a switch with a default (or one naming every enumerator of its enum)
    // whose cases all end. A [[noreturn]] function may neither return nor reach its end. Judged where the body is walked
    // as written, and in a template's instances, where its `if constexpr` are decided; not a body with a goto, a label or
    // asm. deduced: an `auto` function's result as its returns deduced it (null: none returned a value).
    void checkFunctionEnd(FunctionDecl* f, bool autoReturn, const Ty* deduced);
    struct EndFlow
    {
      bool undecided = false; // an `if constexpr` a template's own walk has not decided decides it
    };
    // Whether control never leaves s at its end (statementEnds), whether a `break` in s leaves the loop or switch s is
    // in (statementBreaks: not one of a loop or switch inside s), and whether g never returns (its [[noreturn]], or its
    // declaration's).
    bool statementEnds(Stmt* s, EndFlow& flow);
    bool statementBreaks(Stmt* s);
    bool declaredNoReturn(FunctionDecl* g);

    // A built-in assignment (`=`, `+=` and the others on a scalar), increment or decrement of a const
    // object is an error, as in C++ ([expr.ass]/1, [expr.pre.incr]: the operand is a modifiable
    // lvalue): through a `const T&`, a const local or member, a const getter's result. Not in a
    // template's own walk (its instances say). what: "assignment to", "increment of", "decrement of".
    // operand: the expression written to, which names a lambda's capture by copy in the message.
    void checkConstModification(uint32_t token, const Ty* object, const char* what, const Expr* operand = nullptr);

    // A checker error at token: in a template's instance once its function is emitted, never in the
    // template's own walk (its instances say), nowhere while probing or in imported C. because, codegenSays, alone: CheckerError's.
    void reportCheck(uint32_t token, const std::string& message, Node* because = nullptr, bool codegenSays = false, bool alone = false);
    // Such an error where this walk asks whether an expression is valid, a probe's or a substitution's: the answer, counted in
    // probeErrors, its text kept for who asked for one (usedError). Nothing in a template's own walk, whose arguments decide.
    void countRefusal(const std::string& message);
    // A reference of type declared bound to an object that it does not bind (GlobalScope::bindingFault): an error naming what is
    // bound (what: `r`, `the result of get`). given: the initializer as an argument presents it (argumentType), an lvalue's a T&,
    // a brace list's own type; direct: of `T& r(x)`, `T& r{x}`, a constructor's initializer. (An object whose class converts it by
    // a function that only a direct initialization takes, or to no such number, is checkExplicitCopy's and checkClassToScalar's.)
    // Whether it is one.
    bool checkReferenceBound(uint32_t token, std::string_view what, const Ty* declared, const Ty* given, bool direct);
    // The same of the value that init, written for a variable, a member or a parameter of type declared, gives it, initTy its type:
    // `= x`, `(x)` as the parser has it (written: the type written before it), `{x}`.
    bool checkReferenceInitialized(std::string_view what, const Ty* declared, Expr* init, const Ty* initTy, const Type* written, bool braced);
    // A number, an enumeration, a pointer or a pointer to a member that initializes a variable, a member, a parameter or a result of
    // the type to, or is assigned to one, and becomes that type only by a cast (GlobalScope::castNeeded): an error at token. given: its
    // type, as argumentType's; source: its expression, whose own errors are left to them, a literal 0 for a pointer (noteZeroNull)
    // and a name of functions none of which is the pointer's; direct: `T x(v)`, `T x{v}`, `new T(v)`, a constructor's `x(v)`; constant:
    // where a constant is wanted, whose conversion code generation does not see. Whether it is one: that of an instance's code is
    // code generation's to say, which names who asked for the instance.
    bool checkConverts(const Ty* given, const Ty* to, uint32_t token, const Expr* source, bool direct, bool constant = false, bool ends = true);
    // The same of the one value that args, of a construction `T x(v)`, `new T(v)`, `: x(v)`, gives an object of type to; cast: a
    // variable's parentheses, which are a cast where one of the two is an explicit type (castsExplicitType).
    void checkConvertsDirectly(const Span<Expr*>& args, const Ty* to, bool cast = false);
    // The same of the constant that a declaration, a label or a condition of the build asks for, of type to ([expr.const] 10): an
    // enumerator's value, an array's bound, a bit field's width, an alignment, a case label, a static_assert's and an `if
    // constexpr`'s condition. True when it reported.
    bool checkConstantConverts(Expr* constant, const Ty* to, bool walked = true); // (walked: by this walk, whose types its parts have)
    // An alignas's value: a number, or the name of a type, whose alignment is meant.
    void checkAlignment(Expr* alignment);
    // The condition of a statement, of ?: or of an assert, walked: it is made a bool as `bool b(condition)` is ([conv.general] 4),
    // so one of an enum class is an error. One that declares a variable is that variable's. Whether it is one.
    bool checkCondition(Node* condition);
    // The condition of a function's noexcept(...) or implicit(...) (word), walked: a constant that converts to bool ([except.spec] 2,
    // [dcl.fct.spec] 4), or an error.
    void walkDeclaredCondition(Expr* condition, const char* word);
    // The default argument of a template's constant parameter, checked as an argument written in its place is (`template<i32 N = &x>`).
    void checkDefaultConstant(TemplateParamDecl* p);
    // Whether the cast by the type's name converts a value of type given to type to where one of the two is an explicit type (design.md
    // 33): between numbers, `Index(3)` and `i32(index)`, and an explicit bool of a pointer, whether it is one, as bool is made of it.
    bool castsExplicitType(const Ty* given, const Ty* to);
    // A static_cast, reinterpret_cast or dynamic_cast (c, its operand of type from, to type to)
    // that casts away const: to a reference or a pointer to a non-const object from a const one
    // (a pointer's or array's elements), which only const_cast may ([expr.static.cast] 1).
    void checkDynamicCastOfClosure(NamedCastExpr* c, const Ty* from, const Ty* to);
    void checkCastConst(NamedCastExpr* c, const Ty* from, const Ty* to);
    // A built-in assignment's left operand, an increment's or a decrement's operand (of type
    // type): an lvalue, else an error naming what (`f() = 5`, `x++ = 5`, `f()++`); a class's
    // operator function is the class's to judge.
    void checkAssignable(uint32_t token, const char* what, const Expr* operand, const Ty* type);
    // A return's value (its type t) giving the function's or lambda's result, declared as written (null: deduced; with
    // its `auto`; isDecltype: a `decltype(auto)`), a reference or a pointer to a temporary, a local or a by-value parameter, which end when the
    // function returns (ReturnedReferences.cpp): an error. `const Box& box() { return this.entity->makeBox(); }`.
    void checkDanglingReturn(Expr* value, const Ty* t, const Ty* declared, bool isDecltype);
    struct ReturnedReferences;

    // Whether f, a member function, lacks a const or a volatile its object (objectTy) has: no
    // candidate in C++, whose implicit object parameter `C&` such an object does not bind
    // ([over.match.funcs]/4-5). A static member, a constructor or a destructor takes any object.
    void checkDestroyedType(const NamePart& destructor, const Ty* object, uint32_t token); // `p->~decltype(x)()`: x's type is the object's
    bool dropsObjectQualifier(FunctionDecl* f, const Ty* objectTy);

    void checkConstObjectCall(FunctionDecl* f, const Ty* objectTy, uint32_t token);
    // `object.~T()`, `object.Base::~Base()`: the name after the `~` names the type of the object, or the base its qualifier
    // names, which the code generator destroys; another type, or no type, is an error.
    void checkDestructorName(const MemberExpr* m, const Ty* object);
    // A call on a const or volatile object (objectTy) whose overloads (pickOverload's arguments) took
    // none: the one an unqualified object would have taken, a member function without the qualifier, is the error
    // checkConstObjectCall reports (`items.push_back(1)` in a const member function, push_back's
    // two overloads both non-const), where the call was left unresolved, codegen's error. True when
    // a non-const object's call would take one (the error is that one's).
    bool checkConstObjectOverloads(Decl* primary, const std::vector<Entry>* overloads, const std::vector<const Ty*>& argTypes, const Subst* classSubst,
                                   const Ty* objectTy, const NamePart* namePart, Span<Expr*> callArgs, uint32_t token);
    // A member call none of whose overloads took the arguments, left unresolved (codegen could only
    // say it does not support it): "no overload of String::find takes (const char[7], int32, int32)",
    // when the object's and the arguments' types are all known and none is dependent, and every
    // candidate is a plain function (a template's deduction pickOverload does not make, codegen may).
    // The name of a function called in such a message: `take`, `operator()`.
    std::string calledText(const NamePart& name) const;
    // The types of a call's arguments in it: `int32, String`.
    std::string typesText(const std::vector<const Ty*>& argTypes) const;
    // The type of a call's argument as a message says it: a name of several functions as it is written.
    std::string argumentText(const Ty* a) const;
    // The functions that a call of name may have meant, for its message: a template's explicit specialization is none of its own,
    // and one with template arguments written means templates alone.
    static std::vector<FunctionDecl*> candidatesNamed(Decl* primary, const std::vector<Entry>* overloads, const NamePart& name);
    // The class's arguments and those written in the call of f, which deduction leaves as they are; none where f does not take them,
    // why saying the reason (takesWritten).
    std::optional<Subst> givenArguments(FunctionDecl* f, const NamePart& name, const Subst* classSubst, std::string* why = nullptr);
    // "no make takes (int32): why"; objectTy: a member's object, whose class names the function (null for a function's call).
    void reportNoneTakes(const NamePart& name, const Ty* objectTy, const std::vector<const Ty*>& argTypes, const std::string& why, uint32_t token);
    // Whether such a call, of candidates and of object's class where object is given, is for the copies of this code to judge (an
    // instance's walk of the body of a `for constexpr` or of a generic lambda as written): the object's type depends on what they
    // bind, or a candidate is a member of a class that the code declares, whose signature may name it.
    bool judgedInCopies(const std::vector<FunctionDecl*>& candidates, const Ty* object) const;
    // A call no candidate takes because each is a function template whose deduction conflicts, one parameter deduced as
    // two types by two arguments (`refConv(1, 2.0)` for `template<class T> int refConv(const T&, T)`): the checker's
    // error, where it was codegen's "a call that did not resolve". Only where it is sure; false where nothing is said.
    bool reportDeductionConflict(Decl* primary, const std::vector<Entry>* overloads, const std::vector<const Ty*>& argTypes, const NamePart& name,
                                 const Subst* classSubst, const Ty* objectTy, uint32_t token);
    // A call no candidate takes, a function template among them, each for a reason Impl::candidateRejection knows: a
    // template that deduces its parameters from the arguments and is then left out for its constraints or for its
    // signature, which does not form with them, a plain function for an argument it does not take. "no make takes
    // (int32): with T = int32, its result type does not form (line 1)", where it was codegen's "a call that did not
    // resolve", or an error about what took the call's result ("a call to std::println with 2 arguments").
    void reportTemplatesRejected(Decl* primary, const std::vector<Entry>* overloads, const std::vector<const Ty*>& argTypes, Span<Expr*> callArgs,
                                 const NamePart& name, const Subst* classSubst, const Ty* objectTy, uint32_t token);
    void reportNoMatchingMember(Decl* primary, const std::vector<Entry>* overloads, const Ty* objectTy, uint32_t symbol,
                                const std::vector<const Ty*>& argTypes, Span<Expr*> callArgs, const Subst* subst, const Ty* category,
                                const NamePart* last, uint32_t token);
    // The calls a call's walk stands for where an argument is typed as a whole pack (a fold's pattern): one per element.
    enum class ElementCalls { None, Unknown, Each };
    ElementCalls elementCalls(Span<Expr*> callArgs, std::vector<std::vector<const Ty*>>& calls);
    // The same for a function's call, by the name written (C++'s "no matching function for call"): `k(&c)` with
    // k(int*) and k(double*) is "no overload of k takes (char*)", where it was codegen's "a call that did not
    // resolve". Not where an argument is a brace list or names functions without a target (an overload set, a
    // template), whose conversions the ranking may not see as codegen does, nor where one expands a pack (`f(ts...)`).
    // An argument typed as a whole pack (a fold's pattern, a `for constexpr` body over a pack's types, walked with
    // every element at once): each element's call chosen alone (classSubst, objectTy: pickOverload's), the error the
    // first element's that no overload takes, "no overload of show takes (C)", where it was codegen's.
    void reportNoMatchingFunction(Decl* primary, const std::vector<Entry>* overloads, const QualifiedName& name, const std::vector<const Ty*>& argTypes,
                                  Span<Expr*> callArgs, const Subst* classSubst, const Ty* objectTy, uint32_t token);

    // A function defined twice (two bodies of one function: `int f(int)` and `int f(int)`, or
    // `f(long)` beside `f(int)`, one function in kpp, design.md "Types") is an error at the later
    // definition, as in C++ ([basic.def.odr]); the code generator would emit both. Not templates
    // (their specialisations and instances have bodies of their own) nor a `conditional(...)` one
    // (alternatives of which one exists).
    void checkDefinedOnce(FunctionDecl* f);
    // A specialization, or a member defined outside its class, that says again what an earlier one says (Impl::definedBefore) is an
    // error, as in C++, where only the first of them, or the last, would ever be used.
    void checkSaidOnce(Decl* d);
    // A name a scope declares twice is an error, as in C++ ([basic.scope.scope] 4, [basic.scope.block] 2; design.md, "The
    // core language"): d declares symbol at token, in the scope begun at scopeLocals, which holds a block's locals (a case
    // group's), and for a body's outermost block what is declared for it: the parameters of its function, lambda or
    // handler, a lambda's captures, what an if, for, while or switch declares in its parentheses. Not two declarations of
    // one entity (`extern` declarations of one variable, aliases of one type), nor a class or enumeration beside a
    // variable, an enumerator or a function, which hides it as in C++; a `when` declaration only where its condition holds
    // (design.md 19). A nested block declares a name again, hiding the outer one. binding: d is a structured binding's
    // object, which an earlier binding of the declaration names too (`auto [a, a] = pair;`), not d declared again (a
    // variable is declared before its initializer and again after it).
    void checkDeclaredOnce(Decl* d, uint32_t symbol, uint32_t token, bool binding = false);
    // A using-declaration that names nothing (`using std::tan;` of a library without tan, `using ::price;` of a name private
    // to other code) and a `using enum` of what is no enumeration are errors where they are written, as in C++ (l: the
    // declaration's lookup).
    void checkUsingNamesSomething(const UsingNameDecl* u, const Lookup& l);
    // `using enum Base<T>::Kind;` in a template's own walk: an error (true) where the enum depends on the template's
    // parameters and is no class's around the declaration (l: the declaration's lookup).
    bool checkUsingEnumOfDependentType(const UsingNameDecl* u, const Lookup& l);
    // A class's `using Base::name;` of a name the class its qualifier names has no member of is an error, as in C++; a class
    // template's are judged in each instance (Impl::checkInstanceUsingDeclarations). namesBaseMember: one such, not of the
    // base's constructors, nor an operator's.
    void checkUsingDeclaredMember(const UsingNameDecl* u);
    static bool namesBaseMember(const UsingNameDecl* u);
    // An explicit specialisation (`template<> Hash hashName<Case::Ignore>(i32 name) {...}`) that no function template of
    // its scope's name has the type of is an error, as in C++ ("no function template matches", [temp.expl.spec]).
    void checkSpecializesTemplate(FunctionDecl* f);
    // A requires-clause constrains a function template or what a class template holds, no other function ([dcl.decl] 4): an error,
    // since a function declared once has no arguments that it could be chosen by.
    void checkConstrainsTemplate(FunctionDecl* f);
    // A ref-qualified member function called on an object its implicit object parameter does not
    // bind ([over.match.funcs] 4): `f() &&` on an lvalue, a non-const `f() &` on an rvalue, is an
    // error at the call, as in C++. objectTy: the object with its value category (T& or T&&).
    void checkRefQualifiedCall(FunctionDecl* f, const Ty* objectTy, uint32_t token);
    // Overloads of one name and parameter list of which some have a ref qualifier and some none
    // are an error ([over.load] 2.3), reported at the later declaration.
    void checkRefQualifierMix(FunctionDecl* f);

    // An object's array bound (a variable's, a data member's) that is no constant, or is negative,
    // is an error at the bound, as in C++ ([dcl.array] 1), never an array of no elements. Checked
    // where its template parameters are known (not in a template's own walk: in its instances);
    // `int a[] = {1, 2}` has its bound from the list, `new T[n]` a run-time one.
    void checkArrayBounds(VariableDecl* v);
    // The same of an array type written anywhere else: a pointer's or a reference's (`i32 (*p)[n]`), an alias's, a template's argument,
    // a cast's, all but the first of `new T[2][n]`.
    void checkWrittenBound(ArrayType* a, bool walked = true);
    // Whether this is the walk of a template's code whose instances tell what constant is, written for constant parameter p after
    // the arguments `earlier` (null: the bound of an array): what no parameter decides is told once, in the template's own walk,
    // and what those of a class around decide with its instance.
    bool instancesTell(Node* constant, TemplateParamDecl* p = nullptr, const Subst* earlier = nullptr);

    // An expression statement that discards a call's result where the function, or the class or
    // enumeration it returns, is [[nodiscard]]: a warning, as C++ compilers give (a cast to void
    // says it is meant).
    void checkDiscarded(Expr* e);

    // A call of a [[deprecated]] function: a warning naming it, with the reason it was given.
    void noteDeprecatedCall(FunctionDecl* f, Node* at);

    // An array of unknown bound whose values elide an element's braces: the bound the declaration's
    // type counted, typing the values as a signature's (elementsFromValues), must be the one the
    // walked values' types give (`In a[] = {x, y, z, w}` of locals, which a signature cannot type):
    // an error otherwise, never a wrong bound.
    void checkElidedBound(VariableDecl* v, const Ty* declared);

    // Whether a class the walk is in has a base no scope stands for until it is instantiated (a
    // template parameter, `class Wrapper : public T`), which may declare any name.
    bool inClassWithParameterBase();

    enum class Why : uint8_t { None, Name, Base, Member, Overload, Deduction, AutoReturn, Unsupported, Operator, Auto };

    const Ty* unknown(Why why);

    // Records the type of an expression node and counts it.
    // A name of an `auto`-returning function (not a template, nor a member of one) has the type its
    // body deduces, deduced now if its own file's walk has not done it yet: otherwise the name was
    // `auto(...)` or the deduced type depending on which thread walked which file first.
    const Ty* settledCalleeType(Expr* e, const Ty* t);

    const Ty* record(Expr* e, const Ty* t);

    // --why-at FILE:LINE,...: every expression typed on those lines, with its type (innermost first).
    void traceAt(Expr* e, const Ty* t);

    TypeContext ctx() const;
    // A name written in the walked code, looked up as this walk types it: under activeSubst, and in a pack
    // expansion's pattern typed for one element (elementPacks) naming that element.
    Lookup lookupHere(const QualifiedName& name)
    {
      return impl.lookupQualified(name, scope, &locals, 0, activeSubst, elementPacks, elementIndex);
    }

    // --- template instantiation: check bodies once per (template, arguments) ---

    static bool argsConcrete(TypeTable& types, const Ty* t);

    // Whether d is a type: a class, an enum, an alias, an imported typedef, a type parameter.
    static bool declaresType(const Decl* d);

    // Runs `body` as a sub-check with the given substitution, scope and this-type, in the
    // context of the template's own file. Expression statistics are merged into ours.
    template<typename F>
    void subCheck(Decl* templ, const Subst& subst, Scope* bodyScope, const Ty* bodyThis, F&& body, const void* owner = nullptr)
    {
      ParsedFile* file = templ->file;
      if (!file || !file->tokens)
        return;
      Impl::KeptWalk kept;
      const Impl::ArgumentsOfCode of(impl, templ, subst);
      ResolveStats local;
      // The places it records are the template's file's tokens (a statistic's "first at" names them):
      // that file's, not the requester's.
      local.file = file;
      local.collectWhy = stats.collectWhy;
      Walker sub(impl, local, LocalStack(templ), *file->tokens, file->text);
      sub.file = file;
      sub.scope = bodyScope;
      sub.thisType = bodyThis;
      walkUnder(sub, of);
      sub.activeSubst = &of.args; // (an instance for no arguments, a plain function's own copy, is one too)
      sub.instantiationDepth = instantiationDepth + 1;
      if (current && this->file)
      {
        sub.requestFile = this->file;
        sub.requestToken = current->token;
      }
      sub.rootFile = activeSubst ? rootFile : current ? this->file : nullptr;
      sub.rootToken = activeSubst ? rootToken : current ? current->token : UINT32_MAX;
      // (a member function of a class a function's body declares, a lambda's: what the templates around it and that body name.
      // Until 2026-12-24 without the templates' parameters: "'T' is not declared" in such a class's `auto size() const { return
      // i32(sizeof(T)); }`)
      if (declaredInFunction(templ))
        impl.pushEnclosingTemplateParams(templ->parent, sub.locals);
      for (Decl* p : templ->templateParams)
        sub.locals.push(static_cast<TemplateParamDecl*>(p)->name, p);
      impl.pushEnclosingLocals(templ, sub.locals);
      body(sub);
      local.instExprsTyped += local.exprsTyped;
      local.instExprsDependent += local.exprsDependent;
      local.instExprsUnknown += local.exprsUnknown;
      impl.addInstanceStats(local, owner); // counted once, whoever asked (Impl::instanceStatsTotal)
    }

    // Types the instantiation of member f for the class's arguments, in a copy of f's nodes kept
    // as that instantiation's body (unless it exists already: an `auto` member asked for its
    // return type first).
    // claimed: the record a use claimed already (demandMember), typed here.
    void checkMemberBody(Walker& sub, FunctionDecl* f, const Subst& classSubst, Impl::InstanceRecord* claimed = nullptr);
    // The substitution a member's instance record is keyed with: its class's, and an out-of-line
    // definition's own template parameter list mapped to it positionally.
    static Subst memberInstanceSubst(FunctionDecl* f, Decl* cls, const Subst& classSubst);

    // Makes one instantiation of a class template, once: its class-level checks and the member
    // bodies checked with the class (checkedWithClass); every member for an explicit
    // instantiation definition (allMembers, [temp.explicit] 10).
    void instantiateClass(const Ty* classTy, bool allMembers = false);
    // The members of a class template instance checked when the instance is made, used or not: its
    // virtual member functions and destructor (the vtable), its member specializations; every one
    // for allMembers. The others are checked where they are used (demandMember), as C++
    // instantiates a member function's definition only where it is used ([temp.inst] 11).
    static bool checkedWithClass(Impl& impl, Decl* m, const Ty* classTy, bool allMembers);
    void checkClassMembers(Walker& sub, const Ty* classTy, const Subst& subst, bool allMembers);
    // A non-template member function (or a friend defined in the class) of a class template instance
    // used here, classSubst its class's arguments: its body checked once, by the record its class's
    // check would make (claimInstance under the declaring instance's `this`, checkMemberBody).
    void demandMember(FunctionDecl* f, const Subst* classSubst);
    // What a check of the class instance classTy, or of a member of it, takes of this walk, which asks for it.
    Impl::ClassInstanceTask taskOfClass(const Ty* classTy) const;

    // Checks a function template body for one set of deduced arguments, once. Returns the
    // deduced return type when the function returns `auto` (waiting for another producer).
    // record: the instance's record, when one was claimed or found (complete unless this thread
    // is walking it).
    const Ty* instantiateFunction(FunctionDecl* f, const Subst& subst, bool needReturn, const Subst* classSubst = nullptr, const Ty* objectType = nullptr, Impl::InstanceRecord** record = nullptr);

    // Checks the function instance inst describes (claimed by this walk, or a queued one this walk
    // took over) on this thread, and publishes its body and deduced return.
    const Ty* runFunctionInstance(Impl::InstanceRecord* inst, const Impl::FunctionInstanceTask& t);

    // --- names ---

    // A name two entities answer equally (a namespace's class and a using-directive's): an error,
    // as in C++, where the first was taken silently.
    void reportAmbiguity(const Lookup& l, const QualifiedName& name, uint32_t token);

    // So, or a part of the name before the last one that two entities answer (Lookup::twoAt).
    void reportAmbiguousName(const Lookup& l, const QualifiedName& name, uint32_t token);

    // A member two bases of a class have ([class.member.lookup] 6): an error where it is used, and no valid expression or type
    // in a requirement or a substitution (countRefusal). of: the class, whose name is an error in a template's own walk too; null
    // where a template's parameters decide it, which each instance says.
    void reportBaseAmbiguity(const Lookup& l, uint32_t symbol, uint32_t token, const Ty* of);
    // So, of the bases named one and other.
    void reportTwoBases(uint32_t symbol, uint32_t token, const std::string& one, const std::string& other, const Ty* of);
    // So, where the lookup of name found the members of two bases, but for names of one type ([class.member.lookup] 3,
    // Impl::ofTwoBases).
    void reportOfTwoBases(const Lookup& l, const QualifiedName& name, uint32_t token);
    std::string baseText(const Ty* base); // a base in such a message, as code writes it
    // The bases of class of that have a member of the name: the nearest ones that are more than one, or the one that has it.
    std::vector<const Ty*> basesThatHave(const Ty* of, uint32_t symbol);
    void reportInjectedAmbiguity(const Lookup& l, uint32_t symbol, uint32_t token);
    // A member of a class template's scope that two bases reach as two of its instances (Lookup::twiceIn): an error.
    bool reportTwoInstances(const Lookup& l, const QualifiedName* name, uint32_t symbol, uint32_t token, const Ty* self);
    bool reportTwiceReached(const Lookup& l, const QualifiedName& name, uint32_t token);
    const Ty* twiceInType(const Lookup& l, const QualifiedName* name, uint32_t token);
    // The class that name's qualifier names here: null for one that is no class, or that is not known.
    const Ty* qualifierClass(const QualifiedName& name, uint32_t token);
    // The class that name, which two of its bases have (Lookup::ambiguousIn), was looked up in: its qualifier's, or the one around
    // the code. Null where a template's parameters decide it.
    const Ty* classOfTwoBases(const Lookup& l, const QualifiedName& name, uint32_t token);
    const Ty* classAroundCode();
    const Ty* ofThisInstance(const Ty* self);

    void resolveTypeName(NamedType* t, const TypePlace& place);
    // An error where the name t of a type, which l found, names none in place: a variable (`a * b;`, `a b;`, a parameter
    // `Box box(four)` at namespace scope, design.md 22), a function, an enumerator, a concept, a namespace, or a template without
    // its arguments (`Box* p`), written so or made so by an instance's arguments (`typename T::Own* p` of a T whose Own is a
    // constant). In a probe the name does not form. Until 2026-12-27 a type's own name alone was judged, and not in a template's
    // argument, a lambda's parameter or a requirement: `typename T::Own` of such a T was taken, silently.
    void checkNamesType(NamedType* t, const Lookup& l, const TypePlace& place);

    // `UniquePtr<Thing, CountingDeleter>` with a one-parameter UniquePtr: more template arguments
    // than the class (or alias) template has parameters, and no pack to take the rest, is a
    // compile error, as in C++ (the extra argument was dropped silently).
    void checkTemplateArgumentCount(NamedType* t, const Lookup& found);

    // `Small<300>` of `template<u8 N>`: a value argument its parameter's type cannot hold (Impl::valueNarrowing), written
    // or, in an instance, substituted (`Small<n>` with n 300), an error as C++'s narrowing in a converted constant
    // expression is; a class template's or an alias template's (a function template's: bindExplicitArgs' narrowing).
    void checkValueArgumentsFit(NamedType* t, const Lookup& found);
    // The message of such an argument of the parameter p of owner (a template's name, or empty).
    std::string valueNarrowingMessage(const std::string& narrows, const TemplateParamDecl* p, const std::string& owner);
    // The same of one whose type does not convert to p's (Impl::argumentForms' mismatch).
    std::string valueMismatchMessage(const std::string& mismatch, const TemplateParamDecl* p, const std::string& owner);

    // `Box<5>` of `template<typename T>`, `Pick<i32>` of `template<bool B>`: a written argument of the other kind than its
    // parameter, a value for a type parameter ([temp.arg.type] 1), a type for a constant one ([temp.arg.nontype] 2), an
    // error where it is written, as C++'s (until 2026-12-14 the class was made of it: `Box<5>::size` was Box's 4).
    bool checkArgumentKinds(NamedType* t, const Lookup& found); // (whether it reported one)
    // What a written template argument is, as C++ reads it ([temp.arg] 2: one that reads as a type and as an expression is
    // the type where the type forms): a type, a value, neither (a template without its arguments, a namespace), or not known here
    // (a name that depends on a parameter or that nothing declares, an expansion). named: the name that is no type, also the one in a
    // function type or an array type, which leaves it a call, a cast or an index.
    enum class ArgumentKind : uint8_t { Unsure, Type, Value, Neither };
    struct ValueName { Decl* decl = nullptr; uint32_t symbol = UINT32_MAX; };
    ArgumentKind writtenArgumentKind(Node* arg, ValueName& named);
    ArgumentKind typeReadingKind(Type* t, ValueName& named);
    ArgumentKind nameKind(const NamedType* t, ValueName& named);
    // The same of a name that l found.
    ArgumentKind foundKind(const Lookup& l, const QualifiedName& name, ValueName& named);
    // What a declaration whose name is no type is, in a message: `a variable`. neither: it is no value either.
    static const char* valueWhat(Decl* d, bool neither = false);
    // The name e, which l found, written where a value is wanted: whether it was refused, as it names a type, a template without its
    // arguments or a namespace (`T::Own + 1` of a T whose Own is a type).
    bool refuseNameOfNoValue(const NameExpr* e, const Lookup& l);
    // Whether e is an argument of a call of a name that nothing declares, `__is_union(T)` of another compiler's trait: the error is
    // that name's alone.
    bool givenToUndeclared(const NameExpr* e);
    // The same of the member that m names, `object.Own`.
    bool refuseMemberOfNoValue(const MemberExpr* m);
    bool refuseNoValue(ArgumentKind kind, Decl* named, uint32_t symbol, uint32_t token);
    // What is wrong with the kind of a written template argument, for a type parameter or a constant one: `, a type parameter, is
    // 'flag', a variable ([temp.arg.type] 1): C++ refuses it`; empty where nothing is, or where it is not known yet.
    std::string wrongKindText(Node* written, bool isType);
    // The same of the arguments of a builtin trait (`std::isSame<limit, i32>`), which are types but for a condition, an index and
    // isInstanceOf's template.
    void checkTraitArgumentKinds(const NamePart& trait);

    // `InfiniteRectangle<double>` with `template<ConvertibleToBool T> class InfiniteRectangle`: a class template's or an alias
    // template's constraints checked for the arguments written, as C++ checks them where the specialization is named
    // ([temp.names] 8); one that they do not satisfy is a compile error (Impl::unmetConstraint).
    void checkTemplateConstraints(NamedType* t, const Lookup& l);
    // An error of a name's written arguments: in a template's own walk too, which tells what none of its parameters decides
    // (`One<N>` of a `template<typename T> struct One`, `Small<300>`), its instances the rest.
    void reportName(uint32_t token, const std::string& message, Node* because = nullptr);
    // One that names alone decide, which a template's own walk and an instance's say alike.
    void reportNameItself(uint32_t token, const std::string& message);
    // All of these of the name t of a class, alias or variable template, which l found. Whether one told that what the template makes
    // of the arguments does not form.
    bool checkTemplateArguments(NamedType* t, const Lookup& l);
    // What the template named by t writes, under t's arguments: an alias's type ([temp.alias] 2), a variable's, the types of its
    // constant parameters, the default arguments that t leaves to it. What is wrong in them, or that one of them forms nothing (`S<T>`
    // with `typename U = typename T::Own` of a T without an Own), is told where t is written.
    bool checkTemplateUsed(NamedType* t, const Lookup& l);
    // The names in root, a type or a constant that a declaration writes, that template arguments decide: of a class template's
    // declarations for an instance (Impl::checkInstanceNames), and of a template that a name uses.
    void checkNamesIn(Node* root);
    // The same of a name in an expression, which l found: a variable template's (`typeVar<i32, i32>`), and a class's or an
    // alias's that a call makes an object of (`Small<300>()`, `Four<i64>()`). (Until 2026-12-24 a call's were not checked:
    // Small<300>() was a Small<44>, silently, where the type's name in `Small<300>{}` was an error.)
    void checkNamedArguments(const NameExpr* e, const Lookup& l);

    // `S<Box<int>, int>` with `S<T, int>` and `S<Box<T>, U>` both matching and neither more
    // specialized: ambiguous, a compile error as C++ has it ([temp.spec.partial.match] 1); the first
    // declared was taken.
    bool checkSpecializationTie(NamedType* t, const Lookup& l); // (whether it told one, or arguments that pick none)
    // `template<class T> struct F<BoolConstant<isInt<T>>>`: a partial specialization one of whose parameters no argument
    // it writes deduces never matches ([temp.spec.partial.match] 3: ill-formed), a compile error where it is declared. Until
    // 2026-12-21 it was accepted, and F<BoolConstant<true>> took the primary, silently.
    void checkSpecializationDeducible(ClassDecl* c);
    // The same of a variable template's partial specialization (`template<class T> constexpr i32 v<BoolConstant<isInt<T>>>`),
    // whose instances took the primary's value, silently.
    void checkVariableSpecializationDeducible(VariableDecl* v);
    void reportUndeduced(Decl* d, uint32_t symbol, const std::vector<Decl*>& undeduced);
    // Whether a partial specialization named so writes the expansion of a pack before its last argument (`struct Last<Ts..., T>`),
    // which C++ does not allow ([temp.spec.partial.general] 9.4), and which is reported.
    bool expandsBeforeLast(const NamePart& name);
    // Each part of a name's qualifier that names a class template's specialization (`S<const int,
    // int*>::v()`, `S<A, B>::Inner::f`): its arguments' count, kinds and values and its partial
    // specializations' tie, as a type name's are checked. A call's callee reached none: it was taken
    // silently, the first declared.
    void checkQualifierTies(const QualifiedName& name, uint32_t token);
    // `CallTraits<Owner>::Param` whose alias is `typename ParamHelper<T, ByValue>::Param` with ByValue no constant the
    // checker could evaluate: which of ParamHelper's classes has the member is not known (convertType's dependent member of
    // the primary), an error where the name is written, naming the argument (the alias's own walk, in the class template,
    // has no T; the code generator says the same where it needs such a type).
    void checkUndecidedMember(NamedType* t, const Lookup& l);
    // Says that alias, which name names, forms no type for the arguments known: `using Big = decltype(This::big);` of an instance that does
    // not have the `when` member big, `using Type = typename Select<T>::Type;` where Item's Select has no Type.
    void reportFormsNone(const QualifiedName& name, uint32_t token, const Decl* alias);
    std::string formsNoneText(const QualifiedName& name, uint32_t token, const Decl* alias);

    // Converts a type written in the current context.
    const Ty* typeOf(Type* t) { return impl.convertType(t, ctx(), 0); }

    // Type of a name expression from the declaration it resolved to.
    // The hidden object of `auto [a, b] = e;` (v) as this walk deduced it; null when not known.
    const Ty* hiddenObjectType(VariableDecl* v, uint32_t name = UINT32_MAX); // (name: as that binding of it sees it)

    // A type deduced for v, const when v is constexpr (not a reference), as the declaration's own walk and declaredTypeOf
    // make it.
    const Ty* constexprConst(const VariableDecl* v, const Ty* t)
    {
      return t && (v->flags & DF_Constexpr) && t->isKnown() && !t->isReference() ? types.qualified(t, true, false) : t;
    }

    // `auto [a, b] = pair;`: the type of the binding named `symbol`, the matching data member (or
    // array element) of the hidden object the declaration names; null when symbol is no binding.
    // (A tuple-like binding names a variable of its own: tupleBindings.) object: the hidden object's type, null: as this
    // walk sees it here.
    const Ty* bindingType(VariableDecl* v, uint32_t symbol, const Ty* object = nullptr);

    // The class whose arguments an expression's initializer gives (`Box(x)`, `new Box{x, y}`; list: the braces' type), or null with
    // an error at token, where nothing deduces them or two candidates do alike.
    const Ty* deducedClass(const Ty* t, const std::vector<const Ty*>& argTypes, const Ty* list, uint32_t token);
    // The error of a deduction that gives no arguments of the class template t: tied, the candidates that it is ambiguous between.
    void reportClassNotDeduced(const Ty* t, const std::vector<const Ty*>& argTypes, const std::string& tied, uint32_t token);
    std::string classTemplateName(const Ty* t) const; // (Box, not Box<T>)
    // (enclosing: the arguments of the class instance a qualifier names, for its member variable template)
    const Ty* typeOfResolvedName(const Lookup& l, const NamePart& lastPart, Expr* e, const Subst* enclosing = nullptr);
    // The result type of a lambda of that body, whose walk gave its returned values no type: void where it returns none.
    const Ty* resultWithoutType(Stmt* body);

    // The type of a template parameter named as a value or a type: what activeSubst binds it to,
    // a constant parameter's value as its type, and in the pattern of one element's expansion
    // (elementPacks) that element (`values[I]...` over `int... I`, `func(Args())...`).
    // (name: as the code writes d, `From<i64>` of a template template parameter)
    const Ty* dependentNameType(Decl* d, const QualifiedName& name);

    // Whether the template arguments written in name's parts form ([temp.deduct] 8), walked before, while probing or
    // substituting: a type each, or a constant.
    bool argumentsForm(const QualifiedName& name);
    const Ty* resolveName(NameExpr* e);
    // Notes that node n names d through class cls. In an expansion's pattern each element's walk names one of its own through its
    // own class: each of them counts.
    void nameThrough(Node* n, Decl* d, const Ty* cls);
    // The class n's name, which l found, names its member through, kept in namingClasses for the member's access
    // where that may depend on it (Impl::NamingClasses), and what the names before the last one name.
    void noteNamingClass(Node* n, const QualifiedName& name, const Lookup& l);
    void noteNamesBefore(Node* n, const QualifiedName& name);
    // The same of a member access on an object of type object, whose qualifier (`o.Base::x`) is looked up in the object's class first.
    void noteMemberQualifier(MemberExpr* m, const Ty* object);
    // What a using-declaration names, which l found: each function of an overloaded name.
    void noteUsingNames(UsingNameDecl* u, const Lookup& l);
    // The class that a name alone, which l found, names its member through, where its access may depend on it: of the classes
    // around the code the innermost that is the member's or derives from it.
    const Ty* classNamedAlone(const Lookup& l);
    // Notes what the conversion at node `at` of a value of type given to type to uses without naming it, for its access
    // (Impl::usedUnnamed; direct: its). ofBases: a base too, which a C-style cast of a pointer or a reference takes from any code.
    // ends: the end of the object it makes too, which of an object that a declaration or a new-expression makes is not this
    // conversion's to say.
    void noteConversion(const Node* at, const Ty* given, const Ty* to, bool direct, bool ofBases = true, bool ends = true);
    void noteUnnamed(const Node* at, const std::vector<Impl::NamingClasses::Unnamed>& used);
    // The same of the destructor of an object of type t, an array's elements', that node `at` makes or ends (object: the object
    // whose base's part it is).
    void noteDestroyed(const Node* at, const Ty* t, const Ty* object = nullptr);
    // The same of the bases and members of its class that f destroys: a destructor each one, a constructor those made before one
    // that throws ([class.base.init] 12).
    void noteDestroyedParts(FunctionDecl* f);
    // The same of a list, at node `at`, that makes an aggregate c ([dcl.init.aggr] 5, 8): the default constructor of each part that
    // it leaves out, and the destructor of each part, as if its code made and ended them one by one. The list gives the first
    // `given` parts, and those that named holds.
    void noteAggregate(const Node* at, const Ty* c, size_t given, const std::vector<const Decl*>& named = {}, int depth = 0);
    // Whether args, in braces or in parentheses, make an aggregate c part by part, not as a copy of another ([dcl.init.list] 3.1).
    bool makesByParts(const Ty* c, const Span<Expr*>& args, bool braced);
    // The same of the object of class type t that expression e makes, a call's result, a cast's or an operator's.
    void noteMade(const Expr* e, const Ty* t);
    // The same of a cast of operand to type to: static_cast's, dynamic_cast's, or one in C's notation or by the type's name (Kw::Count).
    void noteCast(const Expr* operand, const Ty* to, Kw kind);
    // The same of a function that node `at` calls on an object of class object (base: on the part of it that is this base's).
    void noteCalled(const Node* at, FunctionDecl* f, const Ty* object, const Ty* base = nullptr);
    // The same of the default constructor that node `at` calls for an object of type t, the elements' of an array.
    void noteDefaultConstructor(const Node* at, const Ty* t, const Ty* base = nullptr);
    // The same of the conversion of e, a value of class type, to the type its place takes of some kind: what a switch takes, an
    // array's length (ToIntegral), a delete-expression (ToPointer).
    void noteConvertedTo(const Expr* e, GlobalScope::ConversionKind kind);
    // The same of what the operator, the subscript, the cast or the conditional e, just typed, converts its operands to, and of the
    // comparison that a rewritten one calls.
    void noteOperands(const Expr* e);
    // Whether target, the left operand of an assignment, is an alternative of a typed union (`u[Move] = x`): where another one is held
    // it is made from the value, not assigned (design.md 8.5).
    bool setsAlternative(Expr* target);
    // The same of the variables that the closure of type closure copies.
    void noteCaptures(const LambdaExpr* l, const Ty* closure);
    // The same of the constructor that initializer init of constructor f, which names a base or f's own class (named), makes that part
    // by, and of what its arguments convert by.
    void noteBaseConstructor(const FunctionDecl::CtorInit& init, Decl* named, const FunctionDecl* f);
    // That of each base of an expansion, `Bs(args)...`, in an instance.
    void noteBaseConstructors(const FunctionDecl::CtorInit& init, Decl* named, const FunctionDecl* f);
    // The same of the operators that a range-for calls on its iterators, a begin of type begin and an end of type end: !=, ++, *.
    void noteIterators(const RangeForStmt* f, const Ty* begin, const Ty* end);
    // The members of an object of class object that the names of v bind, `auto [a, b] = object;`, each as `object.member` in this code
    // ([dcl.struct.bind] 5).
    void noteBoundMembers(const VariableDecl* v, const Ty* object);
    // The same of a call's arguments, converted to the types of the parameters, and copied where a C variadic function's `...` takes them.
    void noteArguments(const Span<const Ty*>& params, const Span<Expr*>& args, bool variadic = false);
    // The same of the placement arguments of n, which the operator new of type fnTy takes.
    void notePlacement(const NewExpr* n, const Ty* fnTy);
    // The same for the parameters of function template f, of type fnTy, whose types its arguments s make.
    void noteDeducedArguments(const FunctionDecl* f, const Ty* fnTy, const Subst& s, const Span<Expr*>& args);
    // The same of the arguments that constructor chosen takes for an object of class c: one of c's own, or one that it inherits from
    // class inheritedFrom, or a template.
    void noteConstructorArguments(const Ty* c, FunctionDecl* chosen, const Ty* inheritedFrom, const Span<Expr*>& args);
    // Whether this walk's uses are checked for their access, by it or by the one who asked for them.
    bool notesAccess() const
    {
      return asksAccess || (impl.accessErrors && !probing && !substituting && !retypingElements && file && !file->isImported);
    }
    // Whether the checks of a construction, a conversion or an argument have nobody to tell: code of no file or of a C header's,
    // which no one asks about. leavesChecks: they are left out in a probe that is not asked for the access, too.
    bool checksNothing() const { return !asksAccess && (!file || file->isImported); }
    bool leavesChecks() const { return checksNothing() || (probing && !asksAccess); }
    // Whether an argument's braces must name their type here (design.md "Explicit by default", rule 1): in code, not in what a
    // requirement or a signature asks, which is whether the list initializes the parameter.
    bool namesBraces() const { return explicitByDefaultOn() && !probing && !substituting && !checksNothing() && file->tokens; }
    // While one lives, the walk is a probe that nobody asks: what it walks is said and noted elsewhere.
    struct Quiet
    {
      explicit Quiet(Walker& w) : probing(w.probing), errors(w.probeErrors), asks(w.asksAccess)
      {
        w.probing = true;
        w.asksAccess = false;
      }
      Restore<bool> probing;
      Restore<uint32_t> errors;
      Restore<bool> asks;
    };
    // Checks the access of what root names, a part of the declaration d that no function's check comes to: d's code is a class (its
    // bases), an alias, an enumeration, ... outside every function or in a class declared in one. apart: what is not looked into.
    void checkDeclaredAccess(Decl* d, Node* root, std::vector<const Node*> apart = {});
    // The access of what the function f just walked names. own: f is what is instantiated, no function of a class in its body.
    void checkFunctionAccess(FunctionDecl* f, bool own);
    // The access of what an instance's copy names, a function's or a generic lambda's for a call (copy, its parameters params), as
    // the code of the declaration code. What is refused is that instance's (reportInInstance): it counts where the program uses the
    // instance, in a default argument where a call takes that, as C++ instantiates a body and each default argument.
    void checkInstanceAccess(Decl* code, Node* copy, Span<Decl*> params, const Ty* self, std::vector<const Node*> apart = {});
    Impl::NamingClasses namingClasses;
    // The fold whose step is typed, by an expression made for that alone: what the step uses without naming is noted at the fold.
    const Node* notedAt = nullptr;
    // The type of a data member a name finds without an object (`v`, `Base::b`, l's) in a member
    // function, `this->v`: t made const where `this` points at const (a const member function's,
    // also in a lambda in it), as memberOf makes a const object's members; a mutable, static or
    // reference member's t as it is.
    const Ty* memberThroughThis(const Lookup& l, const Ty* t, const Expr* named);
    // `a?->b` of a value of type value (design.md 23a): Optional<value>, or null when the result stays value
    // (a pointer, a class with operator-> and a bool conversion, a bool, void, or not known yet).
    const Ty* safeNavigationOptional(const Ty* value, const Expr* at);

    // --this-warnings (design.md 23c): an unqualified name that finds a data member or a member function
    // of a class, which required `this.` writes `this.x` (a static one `This::x`). One beside a name of its
    // spelling around the class says so: a bare name will be that one.
    // called: the name is a call's, not a value (a value of a set with a static function is the static's: `This::f`).
    void noteImplicitMember(const Node* n, const QualifiedName& qualified, const Lookup& l, bool called);
    // --this-warnings: a bare name that C++ looks up where its class declares the member of that name only further down
    // (QualifiedName::laterMembers) and that kpp, whose classes have no such order, would find: the fix is the name with
    // the scope of what C++ finds, l. Whether the name is such a one (its note made, or none needed).
    bool noteNameAroundClass(const Node* n, const QualifiedName& qualified, const Lookup& l);
    std::string bareMemberQualifier(const Decl* d, const Lookup& l, bool& isStatic, bool called = true);
    // A bare name no scope around reaches that is a member of a base a class template's instance derives from through its
    // parameters: the bare member rule's message, with its fix; empty for none.
    std::string memberThroughBaseInstances(uint32_t symbol);
    // Required `this.` (design.md 23c, under --this-reference, kpp code only): a bare name is a local, a parameter or a
    // global, never a member. One that the lookup finds as a data member, a member function or a static member of a
    // class around the code is looked up again outside every class around it: what that finds is the name (Q10, no
    // error), and nothing is the error "x is a data member: write `this.x`, not `x`" (a static's `This::x`). Types,
    // enumerators and nested classes stay bare. l as it was when the rule does not apply.
    Lookup bareMemberRule(const Node* n, const QualifiedName& qualified, const Lookup& l, bool called);
    // --this-reference-warnings (design.md 23d): what e does with `this` that changes once it is a reference,
    // noted before e's operands are walked; a `this` no parent claimed is its address (noteThisAddress).
    void noteThisUse(Expr* e);
    // (returns the condition to walk: under --this-reference a null test of `this` the pointer's, once its error is said)
    Node* noteThisCondition(Node* cond);
    void noteThisAddress(Expr* thisExpr);
    void noteThisReference(uint32_t token, const std::string& message);
    // --plain-enum-warnings: a plain enum declared in kpp code, and the uses of its enumerators e makes, noted
    // once e's operands are walked (their names resolved): `kind` the use's (bits, integer, index, size).
    const Ty* walkExprDispatch(Expr* e);
    void notePlainEnumDecl(EnumDecl* e);
    void notePlainEnumUses(Expr* e);
    void notePlainEnumUse(const Expr* operand, const char* kind);
    // --char-sign-warnings (charSignWarningsOn): the places where a plain char's value of 128 to 255 gives another result
    // signed, as kpp's char is, than unsigned, as a build with -funsigned-char has it: noted once e's operands are typed.
    // charSignOf: the plain char whose value e carries in an integer wider than 8 bits, through what keeps its low bits
    // (`c`, `c - '0'`, `x ? c : d`; not `c & 0x7F`), else null; a literal of 0 to 127 carries none.
    // noteFloatAsChar: e's floating value converted to a plain char, which has 128 to 255 only where it is unsigned.
    // (charSignsSaid: the option is on and this is the program's code: no library's, no test runner's, no probe)
    bool charSignsSaid() const;
    void noteCharSignUses(Expr* e);
    void noteCharSignConversion(Expr* e, const Ty* target);
    void noteFloatAsChar(Expr* e);
    void noteCharSign(const Expr* origin, const std::string& how);
    Expr* charSignOf(Expr* e, int depth = 0);
    Expr* charSignCastOperand(Expr* e);
    bool charSignBare(Expr* e);
    bool plainChar(const Ty* t);
    bool plainCharTyped(const Expr* e);
    std::optional<int64_t> charSignLiteral(Expr* e);
    void flushCharCompares();
    void noteDefaultCaptureOfThis(LambdaExpr* l);
    // What the closure of lambda l, just walked for one element of a `for constexpr` or a pack, is made from: the names its body
    // uses and the types they have for that element (Impl::closuresOfElements).
    GlobalScope::LambdaNames namesForElement(LambdaExpr* l);
    // --this-reference (design.md 23d): what e writes that `this` the object makes an error (`this->x` of a
    // class with no operator->, `*this` with no operator*, a null test), reported once in the code's own
    // walk; e is then made what the fix writes (`this.x`, `this`, the pointer's null test), so that its walk
    // goes on over every operand and says nothing more of it.
    void objectThisError(Expr* e);
    // --this-reference: `this` the object where C++'s pointer was meant, e converted to `to`, a pointer type (or, with
    // `always`, where nothing but the address can be meant: C's `...`): the error "write `&this`, not `this`", once,
    // in the code's own walk. True when e is that `this`.
    bool objectThisWherePointer(const Expr* e, const Ty* to, bool always = false);
    std::unordered_set<const Expr*> thisUsesNoted; // the `this` nodes a parent has spoken for
    std::unordered_set<const Node*> thisRuleNoted; // the bare names required `this.` reported (bareMemberRule)
    // A declaration in kpp code named `This`, the keyword for the class around the code: an error (design.md 23c).
    void checkNotThis(uint32_t symbol, uint32_t token);
    void checkSuperNamesItsBase(const UsingAliasDecl* super);
    void checkNotNumberName(uint32_t symbol, uint32_t token, const Decl* member);
    // The name of a scoped enum the scopes around declare with an enumerator spelled symbol, for "write
    // Direction::North"; empty when there is none.
    std::string scopedEnumeratorNamed(uint32_t symbol);
    // "NAME is a helper of suite S, seen only by its tests: ..." when a suite in the scopes around declares the name
    // (design.md 8.7): the suite named, or with UINT32_MAX any; empty when none does. An error's message only.
    std::string suiteHelperNamed(uint32_t symbol, uint32_t suite);
    // Why an unqualified name is none here, and what else it may be. An error's message only.
    std::string undeclaredMessage(const QualifiedName& name);
    // The camel case spelling of a snake_case or lower case name that the scope declares (`to_string`: toString,
    // `string_view`: StringView), or empty. An error's message only.
    std::string camelCaseNamed(Scope* in, std::string_view spelled);
    // Inside a parameter's, a data member's or a function's leading return type, where `this` is no
    // value and a name needs no `this.` (design.md 23c).
    int declaredTypes = 0;
    // Inside a class's base clause, where `This` is that class and a member of the class around it is named by that
    // class's own name (design.md 23c).
    bool inBaseClause = false;
    // How the class cls reaches the class scope target, itself or a base's: 0 not at all, 1 through bases
    // that do not depend on a template parameter, 2 only through one that does.
    int reachThroughBases(Scope* cls, Scope* target, int depth);

    // `L::operator()` of a lambda's closure type L (`decltype(&T::operator())` with T a lambda's type, Unreal's
    // TCallableInfo): the call operator, the one member a closure has (impl.closureCall), of the type a member function's
    // name has, `R(A...) const` (not const for a mutable lambda); a generic lambda's, a template, names no one function.
    // Until 2026-11-30 the name had no type, so a trait's partial specializations of member function pointers saw none,
    // silently. Null when the name is no closure's call operator.
    const Ty* closureCallNamed(NameExpr* e);

    // --- member access through the object's type ---

    struct MemberResult
    {
      const Ty* type = nullptr;
      Decl* decl = nullptr;
      const std::vector<Entry>* overloads = nullptr;
      std::shared_ptr<std::vector<Entry>> merged; // what overloads points to when built here (a using-declaration's set joined)
      Subst subst;
      // The class arguments of merged's entries where two instances of one class template bring them (InstanceArgs);
      // pickOverload takes them as EntrySubsts::build makes them of subst.
      std::shared_ptr<InstanceArgs> instances;
      // The class that the lookup found decl in, a member that is no function: the object's class or the base of it, the
      // instance that a using-declaration names (`using Base<i64>::value;` beside a base Base<i32>).
      const Ty* in = nullptr;
      Why why = Why::None;
    };

    // The functions that memberOf found.
    static MemberFunctions functionsOf(const MemberResult& found);

    // `Accumulator::kind` (`&T::kind` in an instance) with kind a member of a base that an
    // instantiation's arguments choose (`class BehaviorTemplate : public Parent`, Parent =
    // Behavior): the class template's scope links no such base, so the name is looked up as a
    // member of the qualifier's type, through its instantiated bases: found, which holds what the Lookup's overloads point to.
    Lookup memberOfQualifierInstance(NameExpr* e, MemberResult& found);

    // pickOverload among the functions that memberOf found (r), each under the class arguments of its instance: r.subst is
    // then the chosen one's.
    FunctionDecl* pickMember(MemberResult& r, const std::vector<const Ty*>& argTypes, const Ty* objectTy, bool& ambiguous,
                             std::vector<FunctionDecl*>* tied = nullptr);

    // The object whose member m, `a->b`, names, a being of type t: follows operator-> on class types (depth: past the first one).
    const Ty* objectForArrow(const Ty* t, const MemberExpr* m, int depth = 0);
    // The object of an operator function as overload resolution takes it, a class's with its value category: an lvalue T&,
    // anything else T&& ([over.match.funcs] 4: `Ops()(0)` calls `operator()(int) &&`). A plain T says nothing of it.
    const Ty* objectOperand(const Expr* e, const Ty* t);
    // The conversion function that `object.operator T()` calls (type: T), one of the object's class or of a base to exactly that
    // type, chosen by the object (as objectOperand has it) as any member function is; functionType: its type. The call records
    // which instance's function it is, and a template's arguments. Null where there is none; an error where two bases have one, or
    // the object is const or no lvalue and the function takes none such.
    FunctionDecl* namedConversion(CallExpr* call, const Ty* object, const Ty* type, uint32_t token, const Ty*& functionType);

    // Looks a member up in the class of `objectTy` (after stripping references and const).
    // The instantiation a member found in scope `in` belongs to, seen through an object of type t
    // whose class scope is cls: t itself, or the base (as written in cls, under t's substitution)
    // on the way to `in`. `v.x` with x declared in Vector2<T, V> and v a Vec: Vector2<double, Vec>.
    const Ty* instantiationOfBase(const Ty* t, Scope* cls, Scope* in, int depth);

    // `symbol` in the bases of the instantiation t (class scope cls) as its arguments make them.
    std::optional<MemberResult> memberOfInstantiatedBases(const Ty* t, Scope* cls, uint32_t symbol, uint32_t token);

    // `using Vector2::save;` beside the class's own save overloads (l found in a class scope; t the
    // class as the object or `this` has it, cls its scope): both sets as candidates, own first,
    // with the arguments of the base instances the using-declarations reach in baseArgs; null when
    // l has no such mix. Where two of those instances are of one class template, binding its parameters to other types
    // (`using Base<i16>::width; using Base<i64>::width;`), each entry's in instances (InstanceArgs), and the
    // parameters they differ in bound to no type in baseArgs.
    std::shared_ptr<std::vector<Entry>> withUsingOverloads(const Lookup& l, const Ty* t, Scope* cls, Subst& baseArgs, InstanceArgs* instances = nullptr);

    // The class that the qualifier of a class's using-declaration u, in the scope in, is for the members that it names, where a
    // class template's arguments decide which these are: usingQualifierIn's in owner, else the one written without any class's
    // arguments, an instance (`using Base<i64>::width;`, `using Long::width;` with `using Long = Base<i64>;`) or a class that
    // has the member of one (`using Middle::width;` with `struct Middle : Base<i64>`). Null where no arguments do; target is
    // then what u names.
    const Ty* usingClassIn(const UsingNameDecl* u, const Ty* owner, Scope* in, Lookup& target);

    // The class a using-declaration `using Q::name;` of a class template names Q as in owner, the instance whose class
    // declares it: Q under owner's arguments where they decide it (an alias `using Super = Handler<Mode>;`, a template-id
    // `Handler<Mode>`), an explicit or partial specialization they choose too; null where Q depends on none of them
    // (a lookup without them finds the same class) or is no known class.
    const Ty* usingQualifierIn(const UsingNameDecl* u, const Ty* owner);
    // `using Base<Ts>::size...;` in owner, an instance with Ts bound: the qualifier once per element of the packs it names
    // (Base<i32> and Base<f64> for Ts = i32, f64), appended to out; false (out as it was) where u is no such expansion or
    // an element is no known class. (usingQualifierIn read the qualifier with the pack whole, as one class: Base<i32, f64>,
    // the first instance's arguments, until 2026-12-01.)
    bool usingPackQualifiersIn(const UsingNameDecl* u, const Ty* owner, std::vector<const Ty*>& out);

    MemberResult memberOf(const Ty* objectTy, uint32_t symbol, const QualifiedName* name, uint32_t token, bool countMissing = true);
    // memberOf in class t for a name that the code does not write, an operator's or the begin and the end of a range, which it asks for at
    // the token `at`: a member that two bases have is said there. One that a false `when` leaves out is none, and what uses it says so.
    MemberResult memberAsked(const Ty* t, uint32_t symbol, uint32_t at);
    uint32_t askedAt = 0; // (memberAsked's `at`, while it looks)
    // memberOf in class t for no code that names the member, which says what is wrong with the lookup: nothing for no known class.
    static MemberResult memberNamed(Impl& impl, const Ty* t, uint32_t symbol, bool* ambiguous = nullptr);
    // Whether a and b, the members of one name that memberOf found in the classes aClass and bClass, are one: one static member, constant or
    // type, or one set of static functions, which a class that has both for bases has once ([class.member.lookup] 3 and 9).
    static bool oneMember(Impl& impl, const MemberResult& a, const Ty* aClass, const MemberResult& b, const Ty* bClass);
    // The class whose member m names in an object of class object: its qualifier's (`p->Base::size()`), else object.
    const Ty* namedClass(MemberExpr* m, const Ty* object);

    // True if the class or one of its bases has a base type that could not be resolved.
    bool hasUnknownBase(const Ty* t, int depth = 0);

    const Ty* typeOfMember(MemberExpr* m);
    // The type of what r found in object, as m names it: a data member of a const object is const (of a volatile one
    // volatile), which m->objectQualifiers notes.
    const Ty* typeInObject(MemberExpr* m, const MemberResult& r, const Ty* object);

    // --- calls ---

    // Whether target is cls or one of its bases, directly or not.
    bool reachesClassScope(Scope* cls, Scope* target, int depth);
    // Whether target is the class of `this` or one of its bases: as the scopes link them, or, for a base the
    // template's arguments give (`template<typename P> class Top : public P`), as the instance walked has it.
    bool thisReachesClassScope(Scope* target);

    // Picks a function among overloads by argument count and conversion ranking.
    // An ambiguous call (tied: one of each function no other beats), a checker error when the
    // types are concrete (a template's own walk decides nothing; its instances do), C++'s
    // `call is ambiguous`; behind Impl::ambiguousCallsAreErrors. In a requirement's probe or a substitution: true, the call
    // no valid expression (counted in probeErrors), and none is called.
    // classes: those that the functions are looked up in (tiedCandidates).
    bool reportAmbiguousCall(uint32_t token, const NamePart& name, const std::vector<const Ty*>& argTypes, const std::vector<FunctionDecl*>& tied, const Subst* classSubst,
                             const std::vector<const Ty*>& classes = {});
    // Each of an ambiguity's functions as its error names it, its type and its place: under classSubst, and one that is tied
    // with itself, a member of two instances of its class which are bases of classes, under each instance's arguments. None
    // where the type of one is not known.
    std::vector<std::string> tiedCandidates(const std::vector<FunctionDecl*>& tied, const Subst* classSubst, const std::vector<const Ty*>& classes);
    // Whether a call's tie is one an argument of unknown type made (unknown types decide no overload), outside a template's
    // generic walk and a probe: no callee the code generator could trust, whose error is the argument's where one was said.
    bool tiedByUnknownArgument(const std::vector<const Ty*>& argTypes, const std::vector<FunctionDecl*>& tied);
    // An overloaded operator's (a class's own, a free one, a subscript) that two of its functions take equally well
    // (tied, as pickOverload gives them): as a named call's, an error when the operands are concrete, C++'s
    // ambiguous operator. Until 2026-11-30 the first one declared was called, silently: `std::cerr << size` of a
    // usize, with StderrStream's operator<< for i32, i64 and u32, printed its low 32 bits as an i32
    // (expressions/free_operator_overloads_tied_by_integer_conversions_is_ambiguous).
    // builtin: the built-in operator is one of them (an enumeration's operator, calledEnumOperator). In a requirement's
    // probe or a substitution: counted in probeErrors, the expression no valid one.
    void reportAmbiguousOperator(uint32_t token, P op, const std::vector<const Ty*>& operands, const std::vector<FunctionDecl*>& tied, const Subst* classSubst,
                                 bool builtin = false);
    // A tie operatorFunction found among the operators that take the operands (two or more of a class's own, or of the
    // free ones, that take them equally well; or a class's member and a free one, neither better), kept instead of said
    // while overloadedOperator ranks a comparison's rewritten candidates beside them ([over.match.oper] 3.4): said only of
    // the candidate the comparison calls (sayOperatorTie). `id == n`, with Id's operator==(const Id&) and operator==(const
    // usize&) tied on n's conversions, calls Number's operator== reversed, which takes both as they are, and nothing is
    // ambiguous; until 2026-12-03 the tie was said first, OpenTTD's 17 `PoolID == WindowNumber`
    // (classes/reversed_equality_beats_operators_tied_by_conversions).
    struct OperatorTie
    {
      bool found = false;
      bool memberAndFree = false;
      uint32_t token = 0;
      P op = P::Count;
      std::vector<const Ty*> operands;
      std::vector<FunctionDecl*> tied;
      Subst classSubst;
      bool hasClassSubst = false;
      // The class's own operator that takes the operands but not its object, which is const: no candidate in C++. A
      // comparison (keepsNotConst) tries its other candidates first, `const end; it != end` the reversed `end == it` among
      // them, and says it only where none takes the operands.
      bool keepsNotConst = false;
      FunctionDecl* notConst = nullptr;
      Subst notConstSubst;
    };
    void sayOperatorTie(const OperatorTie& tie);
    // The operator function C++ calls for an enumeration's operator (enumOperator, enumUnaryOperator), of f and the
    // operators tied with it, beside the built-in operator: null for the built-in one. Its definition says more.
    FunctionDecl* calledEnumOperator(FunctionDecl* f, const OperatorTie& tie, P op, const std::vector<const Ty*>& operands, uint32_t token,
                                     const Subst& subst, Subst& args);
    // A call that own, a function private to the file it is written in (design.md 15), takes and global takes better.
    void reportPrivateTakenOver(uint32_t token, const NamePart& name, const std::vector<const Ty*>& argTypes, FunctionDecl* own, FunctionDecl* global,
                                const Subst* classSubst);

    // A new-expression's allocation function (C++ [expr.new] 9-12, 24): the class's own operator new
    // for (size, the placement arguments...) when the class has one and the expression is not
    // `::new`, else the global one (chooseGlobalAllocation), recorded on n with the operator delete that
    // gives the memory back when the initialization throws (chooseClassDeallocation, else
    // chooseGlobalDeallocation). t is the class allocated. An operator new that takes no such arguments
    // is an error, as in C++.
    // array: `new T[n]`, of the class's operator new[] and operator delete[]; t: its innermost elements'.
    void chooseAllocation(NewExpr* n, const Ty* t, bool array);

    // The global operator new (array: new[]) for (size, the placement arguments...) when the program
    // declares its own allocation functions (GlobalScope::programAllocationFunctions), recorded on n;
    // a placement at an address no global one takes stays the library's. Otherwise nothing: new
    // allocates with malloc. Returns the types that it takes after the size (at an address: the address's).
    std::vector<const Ty*> chooseGlobalAllocation(NewExpr* n, const Ty* t, bool array);

    // The operator delete that gives the memory of n back is looked up in the class first, whichever operator new
    // allocates ([expr.new] 26-28): whether class t or a base declares one, for all but `::new`. Recorded on n: the usual
    // one, or a placement form's, whose parameters after the first are of the types placed, its operator new's
    // after the size. None of them such a one: nothing gives the memory back.
    bool chooseClassDeallocation(NewExpr* n, const Ty* t, bool array, const std::vector<const Ty*>& placed);

    // A placement form's global operator delete, whose parameters after the first are of the types placed, the operator
    // new's after the size; none when there is no such one (the memory is then not given back, as in C++).
    void chooseGlobalDeallocation(NewExpr* n, bool array, const std::vector<const Ty*>& placed);

    // The type of `new T[]{a, b}` and `new T[](a, b)`: an array of as many T as the values give ([expr.new] 17), counted as
    // a variable's are.
    const Ty* countedArray(const NewExpr* n, const Ty* array);

    // The operator delete (array: operator delete[]) that a delete-expression of a class t object calls, of those that the
    // lookup finds.
    Deallocation usualDeallocation(const Ty* t, uint32_t token, bool array);
    // Whether t is aligned to more than a new-expression's default 16 bytes (new-extended, [basic.align] 3), so that its
    // allocation and deallocation functions take its alignment
    bool newExtended(const Ty* t);
    // Whether f may throw, an allocation or deallocation function that a new or a delete of an object of class t chose for
    // arguments of these types: a class template's member under the arguments of the instance that declares it.
    bool allocationThrows(FunctionDecl* f, const Ty* t, const std::vector<const Ty*>& argTypes, std::string& unsupported);

    // instances (EntrySubsts::build of the set's InstanceArgs): each entry of overloads with its own class arguments,
    // chooseAmong's candidateSubsts, and there the arguments and the class of the instance whose function was chosen.
    FunctionDecl* pickOverload(Decl* primary, const std::vector<Entry>* overloads, const std::vector<const Ty*>& argTypes, const Subst* classSubst, const Ty* objectTy, bool& ambiguous, const NamePart* namePart = nullptr, Span<Expr*> callArgs = {}, std::vector<FunctionDecl*>* tied = nullptr, EntrySubsts* instances = nullptr);

    // Argument types of a call; a pack expansion `args...` contributes one type per element.
    // Lvalues present themselves as lvalue references (argumentType).
    // The parameter pack an expansion pattern expands (the first pack parameter named in it, or init-capture's pack), or null.
    Decl* packParamIn(Node* n, int depth = 0);
    // The pack of its elements' types, under subst: an init-capture's as the walk of its lambda typed it, whole also in a
    // pattern where its name is an element's.
    const Ty* packType(Decl* pack, const Subst* subst);
    // Calls walk for each of the count elements of the packs given, which activeSubst binds whole and to that element then.
    // around: the substitution of the code around the pattern, in a pattern itself where it binds packs to an element.
    void forEachElement(const std::vector<Decl*>& packs, size_t count, const Subst* around, const std::function<void()>& walk);
    // While a pattern is walked for one element: the locals pushed so far are around it, in code under subst.
    struct AroundPattern
    {
      AroundPattern(Walker& w, const Subst* subst) : walker(w), pushed(subst != nullptr)
      {
        if (pushed)
          w.locals.patterns.push_back({w.locals.mark(), std::make_shared<const Subst>(*subst)});
      }
      ~AroundPattern()
      {
        if (pushed)
          walker.locals.patterns.pop_back();
      }
      AroundPattern(const AroundPattern&) = delete;
      AroundPattern& operator=(const AroundPattern&) = delete;
      Walker& walker;
      bool pushed;
    };
    // The type of the declaration d where the walk names it: of a function's parameter pack, whose name stands for an element of it,
    // that element's.
    const Ty* declaredHere(Decl* d)
    {
      Subst around;
      const Ty* t = impl.typeOfNamed(d, activeSubst && activeSubst->ofElement() ? Impl::substOf(d, ctx(), around) : locals.substOf(d, activeSubst), 0);
      // (activeSubst may bind the packs in its type whole: those of a lambda that an expansion's pattern holds, and those of the
      // pattern that the code generator types for one element)
      const bool ofPack = d && d->kind == NodeKind::ParamDecl && t && t->kind == TyKind::Pack && !expansionTrail.empty();
      return ofPack && expansionTrail.back() < t->args.size() ? t->args[expansionTrail.back()] : t;
    }
    // The arguments that a lambda walked here is an instance's closure for, the packs whole in a pack expansion's pattern (storage
    // holds them there), and the mark that tells its type from the template's other instances' and from the pattern's other
    // elements' (0 outside a template's instance).
    const Subst* closureArguments(Subst& storage) const;
    int64_t closureMark(const LambdaExpr* l) const;
    // Whether param is a parameter of a function's declaration, and arguments has the parameter of the definition in its place too.
    bool boundForDefinition(const Decl* param, const Subst& arguments) const;
    // The mark of the innermost lambda being walked, 0 in none: one of the same mark in it is in no expansion's pattern of its own.
    int64_t elementMark = 0;
    // Walks the pattern of an expansion in a type (`Tuple<View<Ts>...>`), in an instance for each element of its packs.
    void walkExpansionPattern(Node* pattern, const TypePlace& place = TypePlace{TypePlace::Any});
    // The type t, that part of a compound type written in place, and an error where it may not be one: `T*` in the instance of a template
    // whose T is a reference, `Ref*` of `using Ref = i32&;`.
    void checkRole(TypeRole role, const Type* t);
    // Whether a pattern names a pack to expand, a function's (`args`) or a template's (`sizeof(Ts)`), in this instance.
    bool namesExpandedPack(Expr* pattern);
    // The parameter pack a lambda's capture names without `...` (`[&args]`, `[args]`): one element of it, the lambda a part
    // of an expansion's pattern; null for any other capture (`[&args...]` every element, an init-capture, `this`).
    Decl* capturedElementPack(const LambdaCapture& cap);
    // The element that the code generator types an expansion's or a fold's pattern for: the pattern it emits or one around that
    // (elementArgs), each its own. None (packs null) for any other pattern.
    struct PatternElement
    {
      const std::vector<Decl*>* packs = nullptr;
      uint32_t index = 0;
      explicit operator bool() const { return packs; }
    };
    PatternElement elementOf(const Node* pattern) const;
    // While such a pattern is walked: the packs it expands name that element, one that a lambda around it holds by an
    // initializer too, and a lambda in it is that element's closure (expansionTrail), as typeOfExpansion types the pattern for
    // each element. Any other pattern: nothing.
    struct ElementScope;
    // Whether e, an expansion or a fold met in the walk for one element beside the pattern emitted, keeps the types that the walk
    // of the instance gave it: walked for all its elements again for each element of that pattern, n of them would cost n * n.
    bool keepsTypes(Expr* e) const;
    // The types of a fold's pattern for each element (right: the pattern is on the left, `(args + ... + init)`), null where it
    // cannot be typed so (outside an instance), and the fold's type from them and from its initial value's: null where the
    // walk's rule for operands of a class decides.
    const Ty* foldElements(FoldExpr* f, bool right);
    const Ty* foldType(FoldExpr* f, const Ty* elements, bool right, const Ty* initType);
    // While a lambda in a pattern that the code generator types for one element is walked: its packs bound to that element,
    // as forEachElement's walk of the instance binds them, so that what the lambda declares is of the element's types too;
    // an expansion in it takes them whole. own: the lambda's call operator is being emitted (elementClosure), whose element
    // stays its own while an expansion in its body is typed for another. No lambda: a requires-expression, whose requirements
    // are walked on a walker of their own.
    struct ElementBinding
    {
      ElementBinding(Walker& w, const LambdaExpr* lambda, const ElementClosure* own);
      ~ElementBinding();
      ElementBinding(const ElementBinding&) = delete;
      ElementBinding& operator=(const ElementBinding&) = delete;
      Walker& walker;
      AroundPattern around;
      Subst bound;
      const Subst* subst;
      const std::vector<Decl*>* packs;
      bool branches;
      std::optional<ElementClosure> closure; // (of the element walked)
    };
    // While the pattern of an expansion in such a lambda is typed for the one element: its packs whole again, of which
    // elementIndex says the element.
    struct ElementPacksWhole
    {
      explicit ElementPacksWhole(Walker& w);
      ~ElementPacksWhole() { walker.activeSubst = subst; }
      Walker& walker;
      Subst again;
      const Subst* subst;
    };

    struct ElementScope
    {
      ElementScope(Walker& w, Node* pattern);
      ~ElementScope();
      ElementScope(const ElementScope&) = delete;
      ElementScope& operator=(const ElementScope&) = delete;
      Walker& walker;
      const TemplateArgs* args;
      const std::vector<Decl*>* packs;
      uint32_t index;
      size_t locals;
      std::optional<AroundPattern> around;
      std::optional<ElementPacksWhole> whole;
      std::optional<TrailScope> trail;
    };

    // `f(forward<Args>(args)...)` under an instantiation with an empty Args: no argument at all.
    bool isEmptyExpansion(Expr* a);

    // The types of the arguments args gives, an expansion of a known pack (`a...`) one per element and an empty one none.
    // from, when given, gets the argument each came from (an expansion for each of its elements), and null for an
    // expansion whose pack is not known yet, whose elements are not known either.
    std::vector<const Ty*> argTypesOf(const Span<Expr*>& args, std::vector<Expr*>* from = nullptr);
    // What each element of the argument a, a pack's expansion `(x)...`, is made by: x.
    Expr* packPattern(Expr* a);

    // The argument list of the call being typed and the types this walk gave its expressions, which
    // argTypesOf uses for it instead of the types on the AST nodes: the AST is shared, and another
    // thread checking another instantiation of the same body may have rewritten them meanwhile.
    // An argument that names several functions, or a function template, has a function set's type there (Impl::FunctionSet),
    // which all that chooses the call's function asks; the chosen one's parameter then says which function the name is
    // (bindFunctionNames).
    struct WalkedArgs
    {
      Walker& w;
      Expr* const* savedArgs;
      std::vector<const Ty*> savedTypes;
      const std::vector<FunctionSet>* savedSets;
      std::vector<FunctionSet> sets;

      WalkedArgs(Walker& w, const Span<Expr*>& args, std::vector<const Ty*>&& given);
      // (of a construction's arguments, whose types are the ones on the nodes)
      WalkedArgs(Walker& w, const Span<Expr*>& args);
      ~WalkedArgs();
      WalkedArgs(const WalkedArgs&) = delete;
      WalkedArgs& operator=(const WalkedArgs&) = delete;
    };

    // The explicit template arguments of a call (`count<int, int, int>()`): one per parameter;
    // a trailing pack takes the rest, and is empty when the list leaves it nothing and there is
    // no call argument to deduce it from. A pack expansion in the list (`load<V, Z, Args...>`)
    // gives one argument per element of the pack, none for an empty one. Returns how many
    // arguments the list names: an expansion still dependent counts as none, since it may name
    // none. owner: the function the parameters are of, whose classes' arguments s binds; null for a lambda's, where s binds
    // those of the instance that the lambda is written in.
    // A value argument its parameter's type cannot hold (`f<256>()` of `template<u8 N>`) is an error, its message
    // checkValueArgumentsFit's; where narrowing is given, it is returned there instead (pickOverload: no candidate).
    struct Narrowing
    {
      uint32_t token = 0;
      std::string message;
    };
    size_t bindExplicitArgs(Span<Decl*> templateParams, const NamePart& namePart, Span<Expr*> args, Subst& s, bool emptyPackWithoutArgs = true,
                            Decl* owner = nullptr, Narrowing* narrowing = nullptr);
    size_t bindExplicitArgs(FunctionDecl* f, const NamePart& namePart, Span<Expr*> args, Subst& s, bool emptyPackWithoutArgs = true,
                            Narrowing* narrowing = nullptr);

    // An explicit template argument of a call (`forward<Args>(args)`): under an instantiation that
    // binds the pack Args to one element, a non-pack parameter of the callee gets that element,
    // not a pack of one. An expansion (`typeIndex<T, Tail...>`) stays the pack it expands. earlier: the arguments before
    // it, by their parameters, which a constant parameter's type may name (Impl::functionArgument).
    const Ty* explicitArgument(Node* written, Decl* param, const Subst* earlier = nullptr);
    // Whether that argument t is one for the parameter p: a constant whose type converts to p's, mismatch saying why not; and
    // in a substitution (probing, substituting) one that forms at all, each element's of an expansion.
    bool explicitArgumentForms(Node* written, const Ty* t, TemplateParamDecl* p, const Subst* earlier, std::string& mismatch);

    // Records on the call the arguments that s gives the parameters of the function template or generic lambda it calls, up to
    // the first it gives none, for the code generator and the evaluator (CallExpr::templateArgs): a list made aside, since
    // instantiations checked on other threads type the same call.
    void recordTemplateArgs(CallExpr* call, const Span<Decl*>& params, const Subst& s);

    // Return type of calling `f` with the given arguments, deducing its template parameters. An
    // operator expression has no argument list: its operand types (operands) are deduced from.
    const Ty* returnTypeOfCall(FunctionDecl* f, const Subst* classSubst, const Span<Expr*>& args, const NamePart* namePart, CallExpr* call = nullptr, const std::vector<const Ty*>* operands = nullptr);
    // Whether `T(args)`, or `T t(args);`, with arguments of these types (argTypesOf's), is no construction
    // (Impl::constructible). False where that is not known. at: the expression that makes the object (`new T(args)` too).
    // It refuses nothing for its access, which is asked of each use apart (asksAccess).
    bool constructionRefused(const Ty* t, const std::vector<const Ty*>& argTypes, const Node* at = nullptr);
    // While probing or substituting: whether `T{elements}` (a list naming no members) is no valid expression, by the rules a
    // function's body has for it, the checker's and the code generator's, which are C++'s list-initialization
    // ([dcl.init.list] 3) with kpp's constructions (design.md 29, 30): a scalar takes one element that converts to it
    // without narrowing (an enumeration with a fixed underlying type an integer too, 3.8); a class with constructors the
    // InitializerList constructor that takes the list or else the constructor chosen for the elements, neither ambiguous,
    // deleted or narrowing an element to its parameter, a struct the member-wise construction where none takes them; an
    // aggregate its bases and members in order from the elements, brace elision as C++'s ([dcl.init.aggr] 4.2, 16: an
    // element that does not convert to a member that is an aggregate or an array begins that member's own elements), no
    // element narrowed, none left over, and no reference member left without a value. False where it builds or where the
    // rules are not told here (an element of unknown type, a class with an unknown member, an element its class's
    // conversion function makes). at: the expression that makes the object (constructionRefused).
    bool listInitializationRefused(const Ty* t, Span<Expr*> elements, int depth = 0, const Node* at = nullptr);
    // An element of a list as a value: its type, the expression that it comes from (argTypesOf's), and which element of a pack
    // it is made of: its place in an expansion, or the step of a fold or an expansion whose pattern holds the list.
    struct ListedValue
    {
      Expr* from;
      const Ty* type;
      size_t element = SIZE_MAX;
      bool expanded = false; // in a list that an expansion makes: from's own type is that of the element walked last
    };
    // The same of one element of a list, for the part that it initializes.
    bool elementRefused(const ListedValue& value, const Ty* part, int depth);
    // The same of a list as it is written, one that names members too (`{.x = 1}`: a name of no member, a member or two of one
    // union named twice, a value that its member does not take).
    bool braceListRefused(const Ty* t, BraceInitExpr* list, int depth = 0, const Node* at = nullptr);
    // Whether a constructor of class `of` takes one value only where it is given directly (`T{x}`, never `= {x}`: isExplicit).
    bool takesDirectlyAlone(FunctionDecl* constructor, const Ty* of);
    // Whether an object, of type given, narrows to the number part after the conversion function that converts it, one that is
    // not constexpr giving no constant; direct: a direct initialization, which takes an explicit one too.
    bool convertedNarrows(Expr* e, const Ty* given, const Ty* part, bool direct, std::string& why);
    // Whether an element of a list narrows to part, itself or what converts it.
    bool elementNarrows(const ListedValue& value, const Ty* part);

    // The elements of a list as values.
    struct ListedValues
    {
      std::vector<const Ty*> types;
      std::vector<Expr*> from;
      size_t step = SIZE_MAX; // the element of the packs that they name without an expansion
      bool expanded = false;

      ListedValue at(size_t i) const;
    };
    // For each expansion of a list walked, `{{Ns, 1}...}`, the type of the list that each element makes (braceListType's).
    std::vector<std::pair<const Expr*, std::vector<const Ty*>>> expandedLists;
    // An element (its index) and the part of an object that it initializes: an element of an array or of an InitializerList
    // (ofArray), a base, a member or a constructor's parameter; elided: a part of one of the list's own parts, whose braces are
    // left out.
    struct ListedPart
    {
      size_t element;
      const Ty* part;
      bool ofArray;
      bool elided;
    };
    // An aggregate that a list makes, its first `given` parts from the elements, or an element of an array that it has none for.
    struct ListedWhole
    {
      const Ty* type;
      size_t given;
    };
    // The elements of a list handed to the parts of an aggregate or an array in order, as code generation and the interpreter
    // hand them: each to one part, or, where it is no list and makes no object of a part that is an aggregate or an array, to
    // the first of that one's own parts (brace elision, [dcl.init.aggr] 13 to 15).
    struct ListedElements;
    // The values of the elements, a pack's expansion by each of its own. With a pack named without its expansion among them, as in
    // `(take(Box{args, 1}), ...)`, the list has other values in every step of the fold: one entry for each.
    // step: that element alone of the packs that a fold's pattern names, else each.
    std::vector<ListedValues> listedValues(Span<Expr*> elements, size_t step = SIZE_MAX);
    // The same of the list, of type list, that element step of an expansion makes; none where its elements' types are not known.
    static std::vector<ListedValues> expandedValues(Span<Expr*> elements, const Ty* list, size_t step);
    // What each of the elements initializes, where `{elements}` makes a t: a part of an array or an aggregate (ListedElements), an
    // element of the InitializerList that a constructor of t takes, a parameter of the constructor that they choose, or, where
    // none takes them, a base or member of a struct beside its constructors (design.md 30). The elements whose part is not known
    // here are left out, and all where they make a copy of one. braced false: the arguments `(elements)`, which no
    // InitializerList constructor takes as its list. made: what the list makes besides of parts.
    std::vector<ListedPart> listedParts(const Ty* t, Span<Expr*> elements, const ListedValues& values, bool braced = true,
                                        std::vector<ListedWhole>* made = nullptr);
    // The parameters of constructor f, of class `of`, that the values are for; the bases and members of struct t that they are for
    // beside its constructors, one each (design.md 30), or none.
    std::vector<ListedPart> constructorParts(FunctionDecl* f, const Ty* of, const ListedValues& values);
    std::vector<ListedPart> memberParts(ClassDecl* def, const Ty* t, const ListedValues& values);

    // The arguments of the callee's type that a call of f deduces from: classSubst, or else the enclosing instantiation's
    // (activeSubst), but never f's own parameters (outer holds those it keeps then).
    const Subst* argumentsToDeduceFrom(FunctionDecl* f, const Subst* classSubst, Subst& outer);

    // An error of the code being walked: in an instance, said with the instance; in a template's
    // own walk, left to its instances.
    void reportHere(uint32_t token, const std::string& message);

    // Whether d is the only function of its name there (overloads: the entries found with it)
    // and no template.
    bool onlyPlainCandidate(Decl* d, const std::vector<Entry>* overloads);
    // Template arguments written for a name of functions, or of a variable, none of which is a template: an error ([temp.names]).
    bool argumentsForNoTemplate(const NamePart& name, Decl* d, const std::vector<Entry>* overloads, uint32_t token);
    bool leftToInstances(Decl* d, const std::vector<Entry>* overloads, const std::vector<const Ty*>& argTypes);

    // Whether a type is known to its last part: no template parameter's, nothing unknown inside.
    bool told(const Ty* t);
    // Whether the type a of a call's argument decides: one that is told, or the functions of a name.
    bool toldArgument(const Ty* a);
    // Whether this is a template's own walk, or one under arguments that are its parameters still.
    bool undecided() const;

    // Whether this is a template's own walk (or one under arguments that are its parameters still), and several functions are
    // called: choiceVaries is asked there alone.
    bool mayVary(const std::vector<Entry>* overloads) const;
    // Whether such a walk, whose call of these functions has the type `result`, cannot tell which one its instances
    // call, though the call's arguments are the same in each: by a template argument written that depends on the template's
    // (`outside<Builder::size>()`), or by a candidate of a class template with a constraint, a template parameter with a default
    // argument, or a parameter whose type its arguments make. (A result that is not told is asked for in each instance.)
    // written: the name called; classSubst: the arguments of the class whose functions they are, as the call names it.
    bool choiceVaries(const Ty* result, Decl* d, const std::vector<Entry>* overloads, const NamePart* written, const Subst* classSubst);
    // Such a call: its callee named and typed by none of them.
    const Ty* leftUnchosen(CallExpr* c, Expr* callee, Decl*& resolved);

    // Whether e, walked (under parentheses and a `&`), names a function template without template
    // arguments, or several functions: with no target type to choose one by, C++ has no expression
    // there ([over.over]), so a requirement on it is not satisfied (`requires() { &T::f; }` with
    // T's f a member template it inherits: LuaBinder's luaDebugChildren). Nor is a non-static
    // member function an object's member names without calling it (`requires(T t) { t.f; }`).
    bool namesFunctionsWithoutTarget(Expr* e);
    // The same of an operand that is given no type to choose by (a comma's, sizeof's, decltype's), in a requirement or a
    // substitution: no valid expression ([over.over] 1), as checkFunctionNamesBound has it in a body.
    bool functionsWithoutTarget(Expr* e) { return (probing || substituting) && e && namesFunctionsWithoutTarget(e); }

    // The names of several functions, or of a function template without its template arguments, that the walk met outside a
    // call (`&f`, `f`): such a name is one function where a target type chooses it ([over.over] 1: a variable's, a
    // parameter's, a cast's, a return value's, a template parameter's), which binds it (bindTemplateAddress);
    // the walk types it as its first function meanwhile. One that nothing binds by the end of its statement or declaration
    // is an error (checkFunctionNamesBound): `auto p = &f;`, `decltype(&f)`, `&f == p`, a deduced return type,
    // `std::Function<R(A)> h = &f;` (a constructor template's parameter deduces nothing from it). A template argument is
    // its template parameter's (walkTemplateArgument), which the template's own checks choose by.
    struct FunctionNameUse
    {
      NameExpr* name = nullptr;
      bool bound = false;
      const Ty* wanted = nullptr; // a target's function type none of them has, or several
      bool several = false;
      bool ofTemplate = false; // written in a template's code, as its own walk or an instance's walk of a template in it met it
      std::shared_ptr<const Subst> element; // in an expansion's pattern: the arguments of the element that it is about
    };
    std::vector<FunctionNameUse> functionNameUses;
    bool walkingTemplateArgument = false;
    void noteFunctionNameUse(NameExpr* n);
    // The error of a function's name n written with template arguments that no template of the name takes ([temp.arg.explicit] 3),
    // as too many or of another kind; whether it is one.
    bool checkTakenArguments(NameExpr* n);
    // Why none of the function templates named so that take the template arguments which use's name writes is a function with them
    // (Impl::noFunctionWith); empty where one is, or where nothing tells.
    std::string noneIsFunction(const FunctionNameUse& use, const std::vector<FunctionDecl*>& named);
    void bindFunctionNameUse(NameExpr* n);
    // Whether a is such a name, alone or under `&`, that nothing has bound so far: what is wrong with it is told of the name, not of
    // what its first function's type converts to.
    bool unboundFunctionName(const Expr* a) const;
    void bindFunctionNameUsesFrom(size_t from); // (all met since: nameof's operand names them, and needs no function)
    void checkFunctionNamesBound(size_t from);
    // The error of a name of functions that are called on an object of their class, or on a value of their enumeration, alone where a
    // value is wanted (`p = Reader::read;`): none is one ([expr.prim.id.general] 3), and `&Reader::read` is a pointer to a member. Of a
    // name that a static function has too the target chooses. Whether it is one.
    bool refuseNameWithoutObject(NameExpr* e);
    // The same of a call by such a name where the code has no object of its class or of one derived from it (`Reader::read(1)` outside
    // the class, in a static function or in another class's): the chosen function has nothing to be called on ([over.call.func] 3),
    // also where nothing is run (`sizeof(Reader::read(1))`, a requirement). Whether it is one.
    bool refuseCallWithoutObject(const CallExpr* c, const NameExpr* n, const FunctionDecl* f);
    void walkTemplateArgument(Node* arg);
    // A user operator's parameters are targets for its operands ([over.over] 1), as a call's are its arguments'.
    void bindOperatorOperands(FunctionDecl* callee, bool member, Expr* lhs, Expr* rhs);

    // The functions that n names, as Impl::functionsNamed gives them; joined takes those of several audiences among which a target
    // chooses (Impl::joinedAudiences).
    std::vector<FunctionDecl*> functionsFound(NameExpr* n, const std::vector<Entry>** joined = nullptr);
    // Whether one of them is two functions by the name n, those of two bases (Impl::namedInstances): n then names several, however few
    // declarations they have.
    bool namesInstances(const NameExpr* n, const std::vector<FunctionDecl*>& functions);

    // Whether the argument a of a call is the name of several functions, alone or under `&` (`Expression::computeConstant` with an
    // overload for one constant and one for a Vector of them), or of a function template whose arguments are not all written: out is then
    // what the choice of the call's function asks of it. A name of one function, or of one template's instance, is an argument as any other.
    bool functionSetArgument(Expr* a, FunctionSet& out);

    // Whether several function templates of l, the lookup of the name n written with template arguments, take the arguments: the
    // type of what is initialized chooses among their instances ([over.over]), as for a name without arguments. Without one the
    // name is the specialization that the arguments give in full (identifiedBy), or none.
    bool namesSeveralTemplates(const NameExpr* n, const std::vector<FunctionDecl*>& functions);

    // Whether f takes the template arguments written for it, with the call's arguments args: no more of them than it has
    // parameters, each of its parameter's kind, and each constant one its parameter's type can hold (narrowed says which cannot).
    // s takes them.
    // more: set where a template template parameter of f asks for more parameters than the template written has (templateFits).
    // why: what is wrong with their number or with one's kind.
    bool takesWritten(FunctionDecl* f, const NamePart& written, Span<Expr*> args, Subst& s, Narrowing& narrowed, bool* more = nullptr,
                      std::string* why = nullptr);
    // The same of the template parameters params, owner's or, where that is null, a lambda's.
    bool takesWritten(Span<Decl*> params, Decl* owner, const NamePart& written, Span<Expr*> args, Subst& s, Narrowing& narrowed, bool* more = nullptr,
                      std::string* why = nullptr);
    // What a template argument given for the parameter p is, being of another kind than p takes: "a type parameter, is a value
    // ([temp.arg.type] 1)".
    std::string otherKindText(const Ty* given, const TemplateParamDecl* p) const;
    // Those of functions that are templates and take them, each function once.
    std::vector<FunctionDecl*> templatesTaking(const std::vector<FunctionDecl*>& functions, const NamePart& written);
    // The one of them whose template arguments are all given, those not written by their defaults: the function template
    // specialization that a template-id names where no target chooses ([temp.arg.explicit] 4), `apply(a, b, pmax<Packet>)`
    // beside a `template<i32 Rule, typename P> P pmax(const P&, const P&)`. Null for none, and for several.
    FunctionDecl* identifiedBy(const std::vector<FunctionDecl*>& functions, const NamePart& written);

    // a, the name of several functions or of a function template, alone or under `&`, where a target is initialized: a pointer or a
    // reference to a function, or a pointer to a member function. The name is the function of that type (Impl::constFunctionOf), a
    // template's instance whose arguments are the written ones and those that the type gives, and is typed as it (which the code
    // generator takes the address of). An object of a class that a constructor makes of the function: that constructor's parameter.
    // Returns the type that a has then; null where no function is chosen for it.
    const Ty* bindTemplateAddress(Expr* a, const Ty* target);

    // The functions' names among what initializes an object of type target, bound to the function pointer types they
    // initialize (bindTemplateAddress): through brace lists, a pointer's own, an InitializerList's elements, an array's and an
    // aggregate's parts (listedParts), its members by their names, a constructor's parameters
    // (`InitializerList<OperationTestCase<...>>{{"abs", constructExpression<Abs>, ...}}`).
    // Returns the type of e then, where it is a function's name and one is chosen for it, else null.
    const Ty* bindTemplateAddresses(Expr* e, const Ty* target, int depth = 0);
    // The same for the values that initialize targets, one each, null where nothing says it: from has the expression of each, an
    // expansion for each of its elements (argTypesOf).
    void bindEachAddress(const std::vector<Expr*>& from, const std::vector<const Ty*>& targets, int depth);
    // The same for each element of the expansion u, whose pattern names a function (`&Traits<Ts>::get...`): the function that the
    // element's own target chooses among those that the pattern names for that element. The elements share the pattern's nodes, so
    // u's type, a pack's, says which each is.
    void bindExpandedAddresses(UnaryExpr* u, const std::vector<const Ty*>& targets, int depth);
    // The same for v's initializer in the instance subst: init, its copy there.
    void bindInitializerAddresses(VariableDecl* v, Expr* init, const Subst& subst);
    // The same of the elements of a list that makes a t, an array or an aggregate: each for the part that it initializes
    // (listedParts), one of a member whose braces are left out too.
    void bindListedAddresses(const Ty* t, Span<Expr*> elements, int depth = 0);

    // Records the type of a function's name that was bound to a target, or of its address: that of e, which names it (`pick`,
    // `(pick)`, `(&pick)`), and of what the parentheses hold.
    void recordNamed(Expr* e, const Ty* type);
    // The type of a, where it is an argument of the call or construction whose functions are being bound (WalkedArgs): the checks that
    // follow read the function chosen for a name there.
    void tellArgument(const Expr* a, const Ty* type);
    // The same of an argument whose parameter chooses no function (a `const void*`): a name whose template arguments give one function in
    // full is that one, and any other name stays without a type.
    void tellOwnFunction(const Expr* a);

    // Whether `&n`, where n names d, is a pointer to a member of an object: d a member function or a data member that is not
    // static, and n a qualified name of it; and of which class: that of d, the instance n names where it is a class template's.
    static bool namesMemberOfObject(const NameExpr* n, const Decl* d);
    const Ty* memberPointerClass(NameExpr* n, Decl* d);

    // The functions' names among args, those of a call whose function's parameters are params (a pack's its elements), bound to
    // the types that they initialize (bindTemplateAddresses).
    void bindFunctionNames(Span<const Ty*> params, const Span<Expr*>& args);

    // The same for a call of f (fnTy: its type under classSubst): a template's parameters under the template arguments written
    // (namePart's) and those that the call's arguments deduce, as returnTypeOfCall deduces them.
    void bindFunctionNamesOfCall(FunctionDecl* f, const Subst* classSubst, const NamePart& namePart, const Span<Expr*>& args, const Ty* fnTy);

    // An object of a class, of type from as an argument has it (argumentType), where a number, an enumeration or a pointer is
    // wanted: a value of type to, or what a reference of type to binds. One of its class's conversion functions converts it, the
    // best as C++ ranks them (chooseConversion, design.md 24), of which the object has to be one that the function takes: a const
    // one is given to const functions alone, `operator i32() &` takes no temporary. An error at token where none does or two do
    // alike. direct: where an explicit function does too, one that gives the type itself: in a cast, a condition, `T x(object)`
    // ([over.match.conv] 1.1). source: its expression. Whether it is an error: a requirement's probe and a substitution count it,
    // and the expression does not form.
    bool checkClassToScalar(const Ty* from, const Ty* to, uint32_t token, const Expr* source, bool direct);
    // A construction of class t from args (a call of the class or of a type parameter, a functional cast, a cast,
    // `new T(args)`, a variable's direct initialization) that no constructor takes, or takes ambiguously: an error, by
    // the rule codegen and the interpreter follow (chooseConstructor; design.md 24). In a template's instance too, as
    // its instance's error; not from a class with a conversion operator (which may make the T the copy constructor
    // takes): codegen still reports those.
    // at: the node it is written as; initialized: what a member initializer making it names (checkBracedConstruction).
    void checkConstruction(const Ty* t, Span<Expr*> args, const Node* at, Decl* initialized = nullptr);
    // The constructor of a class template's instance that a construction chose: checked in that instance (demandMember); a
    // constructor template's instance for the arguments' types (instantiateFunction).
    void demandConstructor(const Ty* c, FunctionDecl* chosen, const std::vector<const Ty*>& argTypes);
    bool declaresConstructorTemplate(ClassDecl* def);
    // A default construction of class t, and what constructor f leaves to them (the members and bases its initializers do
    // not name): their default constructors demanded where a class template's instance declares one.
    void demandDefaultConstruction(const Ty* t);
    void demandDefaultConstructed(FunctionDecl* f, const std::vector<Decl*>& namedMembers,
                                  const std::vector<std::pair<const FunctionDecl::CtorInit*, Decl*>>& namedBases);
    // The class a base's initializer names (`: Leaf<B>(b)`), as code generation finds the base it initializes.
    const Ty* initializedBase(const FunctionDecl::CtorInit& init, Decl* named, uint32_t token);
    // The classes that the elements of a pack of initializers name, `Held<Ts>(value)...`: a Pack, or what stands for one.
    const Ty* initializedBases(const FunctionDecl::CtorInit& init, uint32_t token);
    // Errors at a constructor that initializes a member or a base twice, two members of one anonymous union, or anything beside the
    // constructor of its class that makes the object ([class.base.init] 5, 6, 9). before: the members that its initializers up to this
    // one name; named: what they name but for members.
    void checkMemberInitializedOnce(Decl* member, const std::vector<Decl*>& before, uint32_t token);
    void checkBasesInitializedOnce(FunctionDecl* f, const std::vector<std::pair<const FunctionDecl::CtorInit*, Decl*>>& named);
    void reportInitializer(uint32_t token, const std::string& text);
    // Whether a and b are one class, which has two names: a forward declaration's and the definition's, an instance's by either.
    bool sameClass(const Ty* a, const Ty* b);
    // `static_cast<Number>(1)`, `(Number)2`: a cast to a class is its construction from the operand (checkConstruction); in
    // a requirement it is formed only where the class is constructible from it (false: the requirement is unmet).
    // Of a reference to a class from a value of no class, `static_cast<const Text&>(5)`: the temporary that a constructor marked
    // implicit makes ([dcl.init.ref] 5.4.1); a C-style cast of an lvalue reads its bytes where none does ([expr.cast] 4).
    bool castConstructs(const Ty* t, Expr* operand, const Node* at, bool cStyle = false);
    // `T(args)` and `T{args}` with t, the reference type that T names: `T(x)` is the cast `(T)x` and `T{x}` what a variable of the
    // type is bound to ([expr.type.conv] 2), so each names one object. False in a requirement where it does not.
    bool castByNameFormed(const Expr* cast, const Ty* t, Span<Expr*> args, bool braced);
    // A call of one plain function that takes its arguments neither by position nor by type, where why it does not by type
    // is known (impl.lastArgumentsByType.why: "its parameter mode is given twice by type ..."), design.md 32.
    void reportNotByType(const std::string& called, const std::vector<const Ty*>& argTypes, uint32_t token);
    // Whether f, no template, is ruled out by its own requires clause under its class's arguments, `i32 of() const requires
    // (sizeof(T) < 8)` of a Local<i64>: nothing calls or names it, also where it is the only function of its name
    // ([over.match.viable] 3, [expr.prim.id.general] 5). An error then, `how` what the code does with it.
    bool reportRuledOut(FunctionDecl* f, const Subst* classArgs, uint32_t token, const char* how);
    // A list's elements for class t (token: the list's, UINT32_MAX for the first element's): an aggregate's members take them,
    // and a class with constructors one of those (checkListConstruction).
    void checkAggregateElements(const Ty* t, Span<Expr*> elements, int depth = 0, uint32_t token = UINT32_MAX, bool ofBase = false);
    void checkListedParts(const std::vector<ListedPart>& parts, const ListedValues& values, int depth);
    // Whether a literal 0 for a pointer in the list being checked is let pass: the list is an element of an array or of an
    // InitializerList, or a constructor's argument, as in a C library's tables of tables (`{{0}, {0, 0, &book}}`).
    bool zerosUnsaid = false;
    void checkListLength(ClassDecl* def, const Ty* c, const std::vector<ListedPart>& given, const ListedValues& values, uint32_t token);
    // A braced list for a class: checkAggregateElements by position, checkDesignatedElements for one naming members.
    void checkAggregateList(const Ty* t, BraceInitExpr* list, int depth = 0);
    // An empty list for a t (`Guard guard{};`), at node `at`: an aggregate's parts from empty lists of their own ([dcl.init.aggr]
    // 5.2), a class's default constructor.
    void checkEmptyList(const Ty* t, const Node* at, int depth = 0);
    // A list's construction of class c by a constructor ([over.match.list]): an InitializerList constructor that takes the
    // elements, else the constructor that takes them as its arguments, two taking them equally well an error, as in
    // parentheses (checkConstruction); a list among the elements is checked against the parameter that takes it.
    // ofBase: the list of a constructor's initializer for a base, whose constructor noteBaseConstructor notes.
    void checkListConstruction(const Ty* c, Span<Expr*> elements, int depth, uint32_t token, bool ofBase = false);
    // Whether a reference of type t binds the one element of its list (`const Shape& shape{circle};`), an object of the class
    // or of one derived from it, so that no object is constructed ([dcl.init.list] 3.9).
    bool bindsElement(const Ty* t, Span<Expr*> elements);
    // The type a returned value of type t initializes the function's result with: a local by its name an object that ends
    // ([class.copy.elision] 3), any other as an argument's.
    const Ty* returnedType(Expr* value, const Ty* t);
    // The InitializerList constructor of class c that a brace list of these elements chooses, as code generation and the
    // interpreter choose it (chooseListConstructor, [over.match.list] 1.1); null if none takes it. list: the list's type
    // (braceListType); element: the chosen one's element type; inheritedFrom, ambiguous: as chooseListConstructor's.
    FunctionDecl* listConstructorFor(const Ty* c, Span<Expr*> elements, uint32_t token, const Ty** list = nullptr, const Ty** element = nullptr,
                                     const Ty** inheritedFrom = nullptr, bool* ambiguous = nullptr);
    // The arguments of a construction of class c by chosen, one of its own constructors: each copy-initialises its
    // parameter (checkCopyAmbiguity), a list among them constructs the parameter's class (checkListConstruction). Of one that c
    // inherits from class inheritedFrom, and of a template, what the arguments convert by is noted (noteConstructorArguments).
    void checkArgumentCopies(const Ty* c, ClassDecl* def, FunctionDecl* chosen, const Ty* inheritedFrom, Span<Expr*> args,
                             const std::vector<const Ty*>& argTypes, int depth = 0);
    // The arguments' types as an error names them, a list's as its elements' in braces (`{int32, .y = float}`).
    void checkDesignatedElements(const Ty* t, BraceInitExpr* list, int depth);
    // `new T`, `new T()`, `new (p) T()`, `new T[n]`: T's default constructor, one class t does not have an error, in
    // an instance too (as that instance's), where codegen said it "does not support" it, and inside the noexcept
    // operator, which answered 1 (K's spec language/noexcept_operator_of_a_construction_without_a_constructor_is_error).
    void checkDefaultConstruction(const Ty* t, const Node* at);
    // Why class t has no default constructor ([class.default.ctor]): a deleted one, or an implicit or defaulted one
    // that a part deletes (other constructors leave the implicit one in kpp, kovarex 2026-11-17) (a reference or const scalar
    // member without an initializer, a member or base without one). Empty where it has one or that is not known
    // (its access is not judged: `new T()` in T's own members takes a private one).
    std::string missingDefaultConstructor(const Ty* t);
    // The default constructor that `T()`, or `T{}` of a class that is no aggregate, calls: checkDefaultConstruction of one that some
    // code may not call or that is missing.
    void checkDefaultConstructor(const Ty* t, const Node* at);
    // C++20's parentheses for an array ([dcl.init.general] 16.5: `int a[3](1, 2)`, a member's `values(4, 5)`,
    // `new int[3](8, 9)`): each value copy-initializes an element, narrowing allowed and no braces elided, as
    // many values as elements at most, and the rest value-initialized. An error for what does not fit.
    void checkParenthesizedArray(Span<Expr*> args, const Ty* array, uint32_t token);

    // What a call calls, as the checks of its arguments read it: the parameters declared (none of a function's type alone, a
    // pointer's), the function's type, whether the call decides its parameters' types (a function template's), and whether it is
    // a function's value (a closure, a pointer to a function, an object by its operator()): the braces of its arguments need
    // name no type.
    struct Called
    {
      Span<Decl*> params;
      const Ty* type = nullptr;
      bool deduced = false;
      bool value = false;
    };
    static Called called(FunctionDecl* f, const Ty* fnTy) { return f ? Called{f->params, fnTy, !f->templateParams.empty()} : Called{}; }
    // The type of a call of a single plain function whose arguments the checker found no conversion for: the function's
    // result, the arguments' errors their own (the checks beside it, or codegen's as it converts them), so that a call
    // around it picks by it. Unknown, it took an overload of another type (`std::println(take(t))` in an instance: "passing
    // int32 where a pointer is expected"). Null in a probe or a substitution, where such a call is no well-formed one.
    const Ty* singleCandidateResult(FunctionDecl* f, const Subst* subst, const Span<Expr*>& args, const NamePart* namePart, CallExpr* call);
    // The arguments of a call of f, its one candidate, for its reference parameters (checkReferenceBindings), f named by
    // callee if given (`sink(d)` of a class's operator()).
    void checkReferenceArguments(FunctionDecl* f, const Ty* fnTy, const Span<Expr*>& args, const std::string& callee = {});
    // How many arguments a call gives against what its callee takes, callee its name in the message: params (their
    // default arguments and a pack counted), or, null, the type fnTy's (through a pointer to a function); variadic, C's
    // `...`; a last Text parameter (fnTy's) takes any number. Too many (C++'s "too many arguments to function call") or too
    // few is an error. For the single plain
    // candidate pickOverload did not take, through a pointer, a closure: until 2026-11-10 an extra argument was dropped
    // there, silently (thread C's find). True when it reported one.
    bool checkArgumentCount(const Span<Decl*>* params, const Ty* fnTy, bool variadic, const Span<Expr*>& args, uint32_t token, const std::string& callee);
    // A call's arguments for its reference parameters (paramTypes: the parameters' types, params:
    // their declarations, empty through a pointer to a function), callee its name in the message. Each
    // non-const lvalue reference must be given an lvalue of its type or of a class derived from it
    // ([dcl.init.ref] 5), never a value a temporary would hold (an int for a `double&`, "abc" for a
    // `String&`, `{1, 2}`), which the function would change in the argument's stead; an rvalue
    // reference never an lvalue of its type or of a class derived from it (5.4.4: move() says the
    // object may be moved from, the object itself never does). Either is an error.
    void checkReferenceBindings(const std::string& callee, Span<Decl*> params, Span<const Ty*> paramTypes, const Span<Expr*>& args);

    // Copy-initialisation of a class from a value of another type takes no explicit constructor
    // ([over.match.copy]): with `explicit Strict(int)`, `Strict s = 5;`, an argument 5 for a Strict
    // or const Strict& parameter, `return 5;` and `s = 5;` are errors, where `Strict s(5)` and
    // `Strict(5)` take it. Reported where the class takes the value by no implicit conversion (another
    // constructor, a conversion operator of the value's class) and its constructor for it is explicit.
    // And where nothing converts the value at all, no constructor a direct-initialization takes and no conversion
    // operator: "a Bar does not convert to const Foo&: ...", "an int32 does not convert to Foo: ...", where it was
    // codegen's error about something else, or for an aggregate its first member's initialization (`Foo f = 7;` was
    // Foo{7}). source: the value's expression where there is one (the literal 0 is a null pointer for a constructor's).
    void checkExplicitCopy(const Ty* from, const Ty* to, uint32_t token, const Expr* source = nullptr);
    // A value copy-initialising `to`, of a class it converts to: two of its converting constructors taking the value equally
    // well are an error ([over.match.copy], [over.best.ics] 10); from a class with a conversion operator not checked.
    void checkCopyAmbiguity(const Ty* from, const Ty* to, uint32_t token, const Expr* source);
    // An object given as `from`, of a class derived from c, initializes a c (copyInit: copy-initializes it): two of c's constructors
    // that take it equally well, its copy and move constructors among them, are an error, as in C++ ([over.match.best] 2).
    void checkBaseMadeFrom(const Ty* from, const Ty* c, bool copyInit, uint32_t token);
    // A class object copied or moved from a volatile one of its class: an error unless a constructor the class
    // declares takes one (the implicit ones take none, [class.copy.ctor] 7).
    void checkCopiedFromVolatile(const Ty* from, const Ty* to, uint32_t token);
    // `s = t;` of a volatile class object, or from one, by the implicit assignment operator (not volatile, and
    // taking no volatile object: [class.copy.assign]). l: the left operand's type, without its reference.
    void checkImplicitAssignmentVolatile(const Ty* l, const Ty* rhs, uint32_t token);
    // `Strict s = {5};`, `return {5};`: copy-list-initialisation whose chosen constructor is explicit
    // ([over.match.list]).
    void checkExplicitListCopy(BraceInitExpr* b, const Ty* to, int depth = 0);
    // The explicit constructor that list b, its elements typed, takes for an object of type to; null for none.
    FunctionDecl* explicitListConstructor(const Ty* to, BraceInitExpr* b);
    // A variable's initializer init (v's, or a copy of a class template's default member initializer an instance uses) checked
    // against the type it initializes, declared (initTy: init's type, as the walk gave it): walkDecl's checks of it.
    void checkInitialization(VariableDecl* v, Expr* init, const Ty* initTy, const Ty* declared);
    // The name of a variable in an error about what it is bound to; structured bindings have none.
    std::string_view boundName(const VariableDecl* v) const;
    // `switch (flag)` on a class: it converts implicitly to an integer or an enum ([stmt.switch] 2, the conversion
    // codegen's chooseConversion takes; explicit by default, a marked one, design.md "Explicit by default",
    // rule 4). A typed union switches on its tag.
    void checkSwitchOnClass(SwitchStmt* w);
    // The type whose values a switch compares: its condition's, or its declared variable's; a class's is the one integer or
    // enum it converts to ([stmt.switch] 2), a typed union's itself (its tag is switched on). Null: not known.
    const Ty* switchedOn(SwitchStmt* w);
    // The pointer that `delete object` deletes, object of class type operand (null: not known here): what its one conversion
    // function to a pointer gives, contextually ([expr.delete] 1). None or several: an error, true in refused.
    const Ty* deletedPointerOf(DeleteExpr* d, const Ty* operand, bool& refused);
    // "S converts to i32 and u8, and C++ takes the one type there is": why a contextual conversion of cls is ambiguous.
    std::string severalConversions(const Ty* cls, GlobalScope::ConversionKind kind);
    // Explicit by default, a list of two or more values copy-initializing a class no constructor takes, its
    // InitializerList constructor's for want of an element's conversion: each such conversion's error
    // (checkExplicitCopy), as C++'s `std::vector<Strict> v = {5, 6};` for an explicit Strict(int).
    void checkUnmarkedListElements(BraceInitExpr* b, const Ty* to);
    // Whether converting e (of type from) to type to in a brace initialization narrows it
    // ([dcl.init.list] 7): a floating value to an integer; a floating one to a floating type of
    // fewer bits, or an integer to a floating type, unless e is a constant the target holds (and,
    // for an integer, gives back); an integer to an integer type that cannot hold all its type's
    // values (a bit-field's: those of its width) unless e is a constant that fits; a pointer to
    // bool. why: what the message says. A value that the evaluator cannot tell is no constant; where the
    // walk may not ask for it, or a template's own parameters may decide it, one that surely is none.
    // notConstant: e's value is surely none (a conversion function's result that is not constexpr).
    // element: e is a pack's pattern, and its value for that element meant.
    bool narrows(Expr* e, const Ty* from, const Ty* to, std::string& why, bool notConstant = false, size_t element = SIZE_MAX);
    // The same of an element of a list.
    bool narrowsElement(const ListedValue& value, const Ty* part, std::string& why);
    // An enumerator of an enumeration with a fixed underlying type (written, or an enum class's int), its value just
    // walked: its value must be one of that type ([dcl.enum] 5, as clang has it). A written value is a converted
    // constant expression of the type, so one that narrows to it is an error; one with no value written is the one
    // before plus one, an error past the type's greatest value. count: what the enumerators before left (EnumCount).
    struct EnumCount
    {
      bool first = true;  // no enumerator before: one with no value written is 0
      bool known = true;  // before is the value of the one before (not: it was no constant this walk could tell, or refused)
      int64_t before = 0; // that value as the type holds it (an unsigned 64-bit one's bits)
    };
    void checkEnumeratorFits(EnumDecl* e, EnumeratorDecl* en, EnumCount& count);
    // Whether v, a variable that code names by name, surely holds no constant: a data member, one neither const nor constexpr or
    // volatile, structured bindings, an element that a range-for goes over, a const one or a reference initialized with a value
    // that is surely none.
    bool holdsNoConstant(VariableDecl* v, const QualifiedName& name, int depth);
    // Whether e's value, which the evaluator does not know, is surely no constant: it reads a parameter, such a variable or an
    // element of an array that is not constexpr, or calls a function that is not constexpr or gives one such a value.
    bool surelyNotConstant(const Expr* e, int depth = 0);
    // The elements of a brace list initializing an object of type to, each checked for narrowing
    // against what it initializes: a scalar's one element, an array's or an aggregate's elements in
    // order (a nested list the same way), an InitializerList's elements, the chosen constructor's
    // parameters (listedParts); an error for each that narrows (a template's instance's too: `T{d}` with T int).
    // direct: the list initializes the object of type to directly (`i32 x{s}`, `new i32{s}`): a scalar's one element may be
    // converted by an explicit conversion function, which a list's own elements, copies, may not.
    // named: `T{v}`, a cast by the type's name, which makes an explicit type of a number, and a number of it (design.md 33).
    void checkListNarrowing(Span<Expr*> elements, const Ty* to, int depth = 0, bool direct = false, bool named = false);
    void checkListNarrowing(Span<Expr*> elements, const std::vector<ListedValues>& lists, const Ty* to, int depth, bool direct,
                            bool named);
    // Whether a list for an object of type to is checked here: the type is known, and errors are told or counted.
    bool asksNarrowing(const Ty* to, int depth) const;
    // One element for the part target that it initializes.
    void checkElementNarrowing(const ListedValue& value, const Ty* target, int depth, bool direct = false, bool named = false);
    // Each argument of a call of to for its parameter, checked as the copy-initialization that it is (checkExplicitCopy).
    void checkExplicitArguments(const Called& to, const Span<Expr*>& args);
    void checkExplicitArguments(FunctionDecl* f, const Ty* fnTy, const Span<Expr*>& args) { checkExplicitArguments(called(f, fnTy), args); }
    // A list given for a parameter of type to, its values converted and narrowed as those of a variable's list are.
    void checkListArgument(BraceInitExpr* list, const Ty* to);
    // What the call c of a function's value (a closure, a pointer to a function, an object's conversion to one) passes to it, its
    // one candidate, callee its name in the messages: the functions' names among the arguments bound to their parameters' types
    // (bindFunctionNames: `add(true, &Renderer::draw)` with a lambda add), and checked as a call of a named function is.
    void checkValueArguments(const std::string& callee, Called to, CallExpr* c);
    // Explicit by default (design.md "Explicit by default"), its errors. A constructor's or conversion
    // operator's plain `explicit` ("remove `explicit`") and `explicit(cond)` ("write `implicit(...)`, not
    // `explicit(cond)`", the condition turned round), at the word.
    void checkConversionMark(FunctionDecl* f);
    // A kpp enum's constructor (kovarex, 2026-11-11): one taking a single number or enumeration value, which would never
    // run (`E(x)` of one is the enum's conversion), and one with member initializers (an enum has no members) are errors.
    void checkEnumConstructor(FunctionDecl* f);
    // A function argument's outermost braces that name no type, of a call of to: `draw({1, 0, 0})`,
    // "write `Color{1, 0, 0}`, not `{1, 0, 0}`", whatever they reach (a constructor, an aggregate, a container,
    // `{}`); not for an InitializerList parameter, nor one a template parameter would be deduced from (no C++
    // either). refused: gathers the arguments reported.
    // delegated: f is a constructor that the walked one delegates to (`: Range({}, last)`), whose parameters' types a fix may
    // write as its class template does (spelledInItsTemplate).
    void checkBracedArguments(const Called& to, const Span<Expr*>& args, std::vector<const Expr*>* refused = nullptr, bool delegated = false);
    // The lists and the objects with a conversion function given for function template f's parameters whose types name its own
    // template parameters, which checkBracedArguments and checkExplicitArguments leave: under s, the call's arguments deduced and
    // the defaults filled in (`std::exchange(handle, {})`, U = T: "write `Handle{}`, not `{}`"; `fill<i32>({1.5})`;
    // `both<bool>(object, 1)`).
    void checkDeducedArguments(FunctionDecl* f, const Subst& s, const Span<Expr*>& args);
    // A construction's arguments of class t, as checkBracedArguments, by the constructor they choose. initialized: what
    // the member initializer constructing it names, if one does: a data member (`: list({})`), a base, or the class
    // itself when the constructor delegates.
    void checkBracedConstruction(const Ty* t, const Span<Expr*>& args, Decl* initialized = nullptr);
    // The error of braced list b given for a parameter of type to (p: as declared, or null for an implicit
    // constructor's), naming the fix: `T{...}`, `nullptr` or the value for a pointer. own: the parameter or data member
    // that the walked constructor gives b to in its own instance, whose type a fix may write as the class template does.
    void refuseBracedArgument(BraceInitExpr* b, const Ty* to, ParamDecl* p, Decl* own = nullptr);
    // Whether braced list b, a function argument for a parameter of type to, must name its type: any but an
    // InitializerList or array parameter's and a container's list (rule 1), and not the checker's own text lists.
    bool bracedArgumentNamesNoType(BraceInitExpr* b, const Ty* to);
    // Whether braced list b builds class t through t's InitializerList constructor marked `implicit` (a container's list).
    bool bracesBuildAContainer(BraceInitExpr* b, const Ty* t);
    // The type a fix names for parameter p of type to (`Color` of `const Color& c`): as written, when it names
    // no template parameter and no member of a class unqualified (the call may be outside it); else a class of
    // no template arguments by its namespaces and classes; else empty (a printed type is not always kpp:
    // `int32`).
    std::string spelledParameterType(ParamDecl* p, const Ty* to);
    // GCC's and clang's `__PRETTY_FUNCTION__` in n's function (NameofExpr::pretty) for the instance this walk types: clang's
    // text, its signature as the declaration writes it (`static int Box<int, 3>::count(const T &) const [T = int, N = 3]`;
    // PrettyFunction.cpp). Empty, with why set, where kpp does not write clang's text yet (a local class's member, a generic
    // lambda, ...): an error there, never a text of its own.
    std::string prettyFunctionText(const NameofExpr* n, std::string& why);
    // In an instance of a class template, walking a constructor written in the class, the type of d (a parameter of
    // another of its constructors, or a data member, written in the class) as the template writes it, when that is a
    // dependent type that names to here (`Tenum`, `std::Span<SortFunction * const>`): a fix that every instance agrees on,
    // where the type's own spelling differs by instance. Only for d of the same instance (refuseBracedArgument's own): the
    // same words in another instance's call (`Range<Weekday>({}, x)` inside Range<Tenum>) name Weekday in one instance
    // only. Else empty.
    std::string spelledInItsTemplate(Decl* d, const Ty* to);
    // In an instance of a class template: a class or an enumeration that the template declares, by the name that finds it from
    // here (`Entry` for Space<M>::Shard::Entry), the same in every instance. Empty for any other type.
    std::string spelledInTheTemplateWalked(const Ty* t);
    // A type as kpp code writes it (`Pair<BlueprintRecordID, f32>`, `geo::Point*`, `Timer<Calendar>::Trigger`), or
    // empty where it cannot (a closure's, a class local to another function); and the namespaces and
    // classes before a name declared in d (`CircuitNetworkHelper::`), none where they cannot be written. declarator is what
    // stands behind the type's name so far, `*` of `i32*` or ` (*)(f32)` of `i32 (*)(f32)`.
    std::string kppSpelling(const Ty* t, int depth = 0, const std::string& declarator = {});
    // An enumeration's value as a template argument is written: its first enumerator of that value, `eAlpha::Premultiplied`
    // (until 2026-12-22 the number, `ColorSceneLinear4f<1>`, which no enumeration's parameter takes).
    std::string kppEnumeratorSpelling(const Ty* type, int64_t value, int depth);
    // Class or enumeration d of an instance with these arguments (as a Ty's, effectiveParams'), as kpp code writes it:
    // a member of a class template's instance after that instance (`game::Timer<i32>::Box<f64>`, the enclosing
    // instance's arguments first), a specialization by its template and the arguments that this has (`Order<void>`,
    // `Vec<i32, 2>` of a partial `Vec<T, 2>`).
    std::string kppDeclSpelling(Decl* d, const std::vector<const Ty*>& args, int depth);
    // Whether class or enumeration d has no name, or is a member of a class that has none: `struct { i32 a; } place;`, whose
    // name is the parser's (`__anon6c1f0e2a_3`, Parser::anonymousName), which no kpp code writes.
    bool withoutName(Decl* d);
    std::optional<std::string> scopePath(Decl* d);
    // An explicit check's error: as reportHere while converting, otherwise in template code too, a
    // template's own walk reporting it at once (the check's types are not dependent: every instance would say
    // the same), an instance's walk as that instance's.
    void reportExplicitError(uint32_t token, const std::string& message);

    // `NamedFunction(move(parameters), create, Expression::computeConstant)`: the functions' names among args, those of the
    // WalkedArgs that is there, bound to the parameters of the constructor of type t that they choose (implicitOnly: that
    // converts an argument), or to the parts of an aggregate.
    void bindFunctionNamesToConstructor(const Ty* t, const Span<Expr*>& args, bool implicitOnly = false);

    // The same of a construction that is no call, `EditForceGui gui(0, &EditorAction::SetForceFriend, ...)`, `new EditForceGui(...)`.
    void bindFunctionNamesOfConstruction(const Ty* t, const Span<Expr*>& args);
    // The function's name operand of a cast to t bound to the function of t's type ([over.over] 1); of a cast to a class, to the parameter
    // of the constructor that makes the object, an explicit one too ([expr.static.cast] 4).
    void bindCastOperand(Expr* operand, const Ty* t);

    // `(ImU32)(255)`: a parenthesised name of a type before a parenthesised operand, which the
    // parser reads as a call (it cannot tell types from functions). C++ reads a cast. The name
    // inside, or null when it names no type.
    NameExpr* parenthesisedTypeCallee(Expr* e);
    // The name of a type an expression is, as the parser read it (`u32` of `(u32)`), or null.
    NameExpr* parenthesisedTypeName(Expr* inner);
    // `(f)(x)`, `(&f)(x)`: a callee that is the name of functions under parentheses, alone or under `&`. C++ calls the
    // functions the name finds, as `f(x)` but without argument-dependent lookup ([over.call.func] 3, [basic.lookup.argdep]
    // 1). The name, or null for any other callee (`(p)(x)` of a variable, `(*f)(x)`, `(&Class::member)(x)`).
    NameExpr* parenthesisedFunctionCallee(Expr* callee);
    // `(T)(U)(x)`, `(T)(U)(V)(x)`: casts one after another through parenthesised names of types, which the parser read
    // as calls of calls, `((T)(U))(x)`. The first cast's parenthesised name (`(T)`), or null when e is no such chain;
    // names, when given, gets the next ones' names (U, then V).
    ParenExpr* castChain(Expr* e, std::vector<Expr*>* names);

    // `(T)(x).m`, `(T)(x)[i]`, `(T)(x)(y)`, `(T)(x)++`: C++ casts the whole postfix expression, the
    // parser read the cast as a call the postfix applies to; said, not compiled as the other one. So
    // are casts one after another before one, `(T)(U)(x).m`.
    void checkPostfixAfterParenthesisedType(Expr* base, uint32_t token);

    // Whether this walk owns the nodes it types, so that it may rewrite them: an instance's copy, a
    // function that is no template, a global's initializer. A template's own nodes are shared
    // with the walks copying them for its instances (and with probes), which rewrite their own.
    bool ownsNodes() const;

    // Before a field of a node is rewritten (a Text's pieces packed into one argument, a call's arguments arranged by type, a
    // cast's operands, an Optional's held value): in a compile server's build, a node of a parsed file, which the server keeps
    // for its next build (no instance's copy, which a later check copies anew), has the field as it was noted in the unit
    // being walked, which puts it back before it is walked again (Dependencies::putBackRewrites). Its next walk decides
    // anew: found as the last walk left it, `show(5)` packed for show(Text) kept calling it after show(i32) was added. A
    // build in its own process records no unit and notes nothing; nor does a rewrite of a list of the walk's own.
    // In any build, a node that is walked again for the next element of a `for constexpr` has it put back before
    // (elementRewrites).
    template<typename T>
    void noteRewrite(T& field)
    {
      static_assert(std::is_trivially_copyable_v<T> && sizeof(T) <= sizeof(Rewrites::Rewrite::was));
      if (static_cast<const void*>(&field) == localArguments)
        return;
      if (elementRewrites)
        elementRewrites->note(&field, sizeof(T));
      else if (reportingUnit && (!activeSubst || plainElementWalks > 0))
        static_cast<Dependencies*>(const_cast<void*>(reportingUnit))->noteRewrite(&field, sizeof(T));
    }
    // (`2[a]`'s operands swapped: the base, the first index and which of them is evaluated first)
    void noteSwap(IndexExpr* i)
    {
      noteRewrite(i->base);
      noteRewrite(i->args[0]);
      noteRewrite(i->indexFirst);
    }

    // A lambda whose body names a Text (or a closure capturing one) of the function around it: its
    // closure holds the Text, so it is valid during the call only (holdsText).
    void markTextCapture(LambdaExpr* l, size_t mark);

    // A Text's lifetime rule broken (design.md 14): reported where the program asks for it, the
    // request's site for an instance of the library's code (`later = [=] { ... }` making a Function
    // that allocates the closure).
    void reportTextError(uint32_t token, const std::string& message);
    // A closure capturing a Text given where another type is wanted (a Function, a class's
    // parameter): it would be kept as that type, past the call (design.md 14). As its own type it
    // goes on (a template's parameter, a local), the rule following it.
    void checkClosureTo(const Expr* value, const Ty* to, uint32_t token);
    // One lambda's closure given where another's is wanted (`decltype(l1) f = l2;`, `take(l2)` for take(decltype(l1)),
    // a `const decltype(l1)&` bound to l2): no conversion, each lambda's closure being a type of its own
    // ([expr.prim.lambda.closure] 1), an error. value may be a list of one (`decltype(l1) f{l2};`).
    void checkClosureConversion(const Expr* value, const Ty* to, uint32_t token);
    // The type of `f = value`, `f = {}`, with f a closure (its operand's type l): its copy assignment, which a lambda with a
    // lambda-capture deletes ([expr.prim.lambda.closure] 15) and which takes what converts to a closure of the same lambda.
    const Ty* closureAssigned(const BinaryExpr* b, const Ty* l);
    // An aggregate's list (`Holder h{l2};`): each element as its member's initialization (checkClosureConversion), for a
    // class of no base, no constructor and a list of no designator.
    void checkAggregateClosures(const BraceInitExpr* b, const Ty* to);
    static std::string textStored(const std::string& as);
    // The Text parameters of f: the last one, without a default, not from C; f's result holds none.
    void checkTextSignature(FunctionDecl* f);
    // A member function marked override must override a virtual function of a base (C++
    // [class.virtual]): an error where it overrides none, in a class or a class template's instance.
    void checkOverride(FunctionDecl* f);
    // A local, parameter or lambda capture nothing in f uses, and a local only ever assigned: errors (kovarex,
    // 2026-11-11; on by default since 2026-11-16).
    void checkUnusedNames(FunctionDecl* f);
    // --unused-field-checks: which private data members of the classes around unit (its own class, the classes that
    // enclose that one, a member function's local class's) code names, by name, wherever (a member's access, a type's
    // or a template argument's spelling, an initializer's argument): the unit's record (Impl::noteFieldNames), which
    // GlobalScope::reportUnusedFields reads after the build's walks. unit: a function walked as written, a data member
    // whose default initializer is code.
    void recordFieldNames(Decl* unit, Node* code);
    // The checks that follow f's paths (kovarex, 2026-11-11; FlowChecks.cpp): a local of a scalar type read where nothing
    // can have been assigned to it yet (kpp zeroes it, and the zero is the rule), an integer division by a constant 0 and
    // a constant index outside a built-in array, where they run. Each an error.
    void checkFlow(FunctionDecl* f);
    struct FlowChecks;
    // Whether member function f overrides a virtual function of a base without saying so (`override`).
    bool overridesBaseVirtual(FunctionDecl* f);
    // `a != b` is only ever `!(a == b)` (kovarex, 2026-11-09): a declared operator!= that returns bool is an error
    // at its declaration, a member or a free function, written, defaulted or a template, used or not.
    void checkNotEqualOperator(FunctionDecl* f);
    // A file's private operator (design.md 15) whose operands a library template's instance takes without it, which it
    // does not see (kovarex, 2026-12-05): by a global or member operator, a struct's implicit ==, a typed union's
    // comparison, an enumeration's, an explicit type's or a conversion's built-in operator. The instance calls that one
    // and the file's own code this one: an error at its declaration. A template is one unless an operand is a type
    // private to its file.
    void checkPrivateOperatorBypassed(FunctionDecl* f);
    // A variable whose type is an abstract class (or an array of one): an error, as in C++.
    void checkAbstractObject(VariableDecl* v, const Ty* declared);
    // Whether an expression makes an object of an abstract class (or an array of them): `new Plain()`, `Plain()`, `Plain{}`.
    // An error, as in C++, reported here; while probing or substituting, the caller makes the expression not well formed.
    bool abstractMadeHere(const Ty* t, uint32_t token);
    // A variable holding a Text: a parameter's local copy only, never a data member or a global.
    void checkTextVariable(VariableDecl* v, const Ty* declared);

    // A call of f whose last parameter is a Text (design.md 14): the arguments from its position on
    // become one brace list typed Text (BraceInitExpr::text), which code generation and the
    // interpreter build the Text from; each must have an appendTo, an error naming its type
    // otherwise. A call given one Text there passes it on as it is.
    void packText(Span<Expr*>& args, FunctionDecl* f, uint32_t token);
    // The same for a call through a lambda or a function pointer whose type takes a Text.
    void packTextThrough(Span<Expr*>& args, const Ty* callee, uint32_t token);
    void packTextAt(Span<Expr*>& args, size_t k, uint32_t token);

    // A call of a consteval function, or of a consteval constructor converting an argument (C++20's
    // immediate invocation): a constant where it is written, evaluated here; an error naming the
    // function otherwise. Inside a consteval function's own body it is evaluated with the call of
    // that function (its parameters are constants there).
    FunctionDecl* initializersOf = nullptr; // the constructor whose member initializers are walked
    FunctionDecl* initializedBy = nullptr;  // the same, through their checks: an instance's errors there are its own
    const Expr* memberPointed = nullptr;    // the name an `&` is given, `&Holder::count`: the class's member, no part of `this`
    const Expr* nameofOperand = nullptr;    // what the nameof around it names, no value
    const CallExpr* argumentsOf = nullptr;  // the call whose arguments it walks
    const Expr* typeTaken = nullptr;        // an operand that may name a type (walkNamingType)
    // The check of the initializer of a template instance's variable (Impl::checkInitializer), by its record: what it reports is
    // the instance's (Impl::instanceInitializerErrors), counting where code generation or a constant that counts uses it.
    const InstanceRecord* initializerOf = nullptr;
    // A class template instance's own declarations (Impl::checkInstanceUsingDeclarations, once per instance, outside any
    // walk): their errors are the instance's, reported as found (reportInInstance).
    bool instanceDeclarations = false;
    // The names that a template writes, checked for a name that uses it (Impl::useFault): what is wrong in the first of them,
    // which that name's own walk tells.
    std::string* usedError = nullptr;
    // A walk of a copy that keeps the closures, the classes and the enumerations of the nodes copied (InstanceCopier::keepClosures),
    // as code generation's walk of its own copy for one element does: what a class declares in turn is walked where it is written;
    // and, in the check of an initializer (initializerOf), in a copy of each (checkKeptType), whose errors are the check's. The
    // environment of a generic lambda, in which its call operator is typed for each call, stays that of the walk of the nodes
    // copied, where there was one: a private copy is typed again in place.
    bool localTypesKept = false;
    // In the walk of such a copy: the variables copied, by the copy's. They take the types that this walk finds (typeVariable) where it
    // comes before that of the nodes copied (a function that a constant above it calls). And those types.
    const InstanceCopier::Variables* originalVariables = nullptr;
    TypesGiven typesGiven;
    // A generic lambda's call operator for one call's arguments (runLambdaInstance): the copy of its body, whose errors are
    // that instance's, counting once code generation emits it (reportInInstance; GlobalScope::lambdaInstance).
    LambdaExpr* lambdaCopy = nullptr;
    // A template instance's own parameter whose default argument is walked (walkParam, from walkDecl): the argument's errors,
    // counting where a call of the instance uses it (reportInInstance; GlobalScope::copyUsed), as C++ instantiates a
    // default argument there alone, not with its function.
    const ParamDecl* defaultArgumentOf = nullptr;
    std::unordered_set<const Ty*> implicitDefaults; // the classes whose implicit default constructor's members were demanded
    bool insideConsteval() const;
    // Whether an immediate evaluation fails here (why: the evaluator's reason); not when it needs a
    // class layout, which is code generation's to know: not decided here.
    bool immediateFails(const std::function<std::optional<ConstValue>()>& evaluate, std::string& why);
    void checkImmediate(FunctionDecl* f, uint32_t token, const std::function<std::optional<ConstValue>()>& evaluate);
    // An argument converted to its class parameter by a consteval constructor (`format("{}", x)`
    // with format's `FormatString(const char*)`, design.md 14): that conversion is an immediate
    // invocation.
    void checkImmediateConversion(Expr* arg, const Ty* param);
    std::optional<ConstValue> constructFromStaticArray(Expr* arg, const std::function<std::optional<ConstValue>(const ConstValue&, const std::vector<std::optional<ConstPlace>>*)>& construct,
                                                       bool& isStatic);

    // The piece count a call gives its Text parameter at k (a pack expansion its elements); SIZE_MAX
    // when it is not known here (the Text passed through, a pack's element in a pattern).
    size_t pieceCount(Span<Expr*> args, size_t k);

    // design.md 14: a parameter whose class has `consteval void checkPieces(ContainerSize pieces)
    // const`, right before a Text parameter (format's FormatString), is checked against the pieces
    // at every call: checkPieces runs on the argument's constant value with the call's piece count,
    // and a failure (a throw) is a compile error at the call. An argument that is no constant here
    // (a FormatString parameter passed on) is not checked: its own call was.
    void checkTextPieces(FunctionDecl* f, const Ty* ft, Span<Expr*> args);
    uint32_t checkPiecesSymbol = UINT32_MAX;

    // The constructor of cls a call with these arguments runs when one of cls's takes a Text, else null.
    FunctionDecl* textConstructor(const Ty* cls, Span<Expr*> args);
    // A brace list's elements constructing a t whose constructor taking them ends in a Text: packed as
    // a call's arguments are (`Problem p{4, "bad ", point};`, `return {4, "bad ", point};`, design.md 14).
    void packListText(Span<Expr*>& elements, const Ty* t, uint32_t token);
    // Arguments matched by type (design.md 32): the call's arguments in the parameter order of the function chooseAmong
    // took by type (impl.lastArgumentsByType), a DefaultArgumentExpr for each parameter before the last given that none
    // takes; codegen and the interpreter then see a call by position. False where this walk may not rewrite its nodes
    // (a template's own walk, a probe), the call then left as written.
    bool arrangeByType(Span<Expr*>& args, uint32_t token);
    // A construction of t from args (`T(...)`, `T{...}`, a variable's, a member initializer's, `new`) that a constructor
    // of t takes by type only: arranged so (arrangeByType). Asked only of a class with a constructor taking a default.
    void arrangeConstructionByType(const Ty* t, Span<Expr*>& args, uint32_t token);
    // A pack expansion's pattern that names its parameter pack once and does nothing else (`args`, `forward<A>(args)`,
    // `move(args)`, `static_cast<A&&>(args)`): its elements may be evaluated apart (arrangeByType).
    bool simplePackPattern(Expr* pattern);

    const Ty* typeOfCall(CallExpr* c);

    // `x.appendTo(out)` on a built-in type or an enumeration (design.md 14: the member of every
    // type): an enumeration's own appendTo method if it has one, else the standard library's
    // `void appendTo(T value, String& out)` for the type, which the program does not write.
    bool isBuiltinAppendTo(const Ty* t, uint32_t symbol);
    // The call written as the library function's (`appendTo(x, out)`), so that code generation and
    // the interpreter see a plain call; typed as such. A walk that does not own the nodes (a
    // template's own) types it without rewriting: its instances rewrite their copies.
    const Ty* builtinMemberCall(CallExpr* c, MemberExpr* m, const Ty* base, const Ty* builtin);

    const Ty* typeOfCallUnpacked(CallExpr* c);

    // Whether each of given, a call's arguments, whose expressions are from, converts to its parameter: what a probe of a call of a
    // function's value or of a lambda asks. One of a type that is not known here does.
    bool argumentsConvert(Span<const Ty*> params, const std::vector<const Ty*>& given, const std::vector<Expr*>& from);

    // A call to a generic lambda: its template parameters are deduced from the arguments, its
    // body typed for them once per set of arguments (in the environment it was written in), and
    // the call has the result type found there. The deduced arguments are recorded on the call
    // for the code generator, as for function templates. Written arguments (`f.operator()<T>(x)`)
    // come first, the parameters deduce the rest.
    const Ty* genericLambdaCall(const Ty* t, CallExpr* c, const NamePart* written, const std::string& callee);
    // Whether the constraints of a lambda's call operator hold for own, its template parameters' arguments: `f(i64(1))` of
    // `[](Small auto x) {...}` is no call ([over.match.viable] 3), an error of c that says why ("no f takes (int64): with T =
    // int64, its constraints are not satisfied (line 2)").
    bool closureConstraintsHold(const Ty* closure, const Subst& own, const std::vector<const Ty*>& argTypes, CallExpr* c);
    // That error of the call c, for any reason; nothing without a call and in a substitution.
    void reportNotTakenByLambda(const Ty* closure, const std::vector<const Ty*>& argTypes, const std::string& why, const CallExpr* c);
    // The value a call calls as a message names it: a variable's name (`pointer(d)`, `sink(d)`), empty for one without.
    std::string calledName(const CallExpr* c) const;

    // Result of calling a value of type t: function pointers, lambdas, functors (written: the
    // template arguments of an explicit `operator()<...>`).
    const Ty* callResultOfValue(const Ty* t, CallExpr* c, const NamePart* written = nullptr);

    // --- operators ---

    const Ty* promote(const Ty* t);
    bool reversedSubscript(Expr* e, const Ty* t); // an operand e of type t before a pointer's `[`
    // What a built-in subscript is given for its index e of type t ([over.built] 14): that type, or for an object what its
    // conversion function to std::ptrdiff_t gives, to which no second conversion is applied ([over.match.oper] 9: `list[s]`
    // of an s that gives a double is refused as `list[1.5]` is). Null where none converts it, or (ambiguous) several do.
    const Ty* subscriptIndexOf(Expr* e, const Ty* t, bool* ambiguous = nullptr);
    // Whether a built-in subscript takes an index of the type subscriptIndexOf gives: an integral type or an unscoped
    // enumeration.
    bool subscriptIndexType(const Ty* t);
    // Whether a built-in subscript takes the pointer, one to an object, and an error where it does not.
    bool checkSubscripted(const Ty* pointer, uint32_t token);
    // The same of the index e of type t, of an array (which an enum class's value indexes too, design.md 8.4) or a pointer,
    // with an error where it is not taken.
    bool checkSubscriptIndex(Expr* e, const Ty* t, bool ofArray, uint32_t token);
    // An arithmetic operand e's type t, a bit-field's promoted by its width (Impl::bitFieldPromotion:
    // `u3 - 2` with an `unsigned u3 : 3` is an int); promote and arithmetic then do the rest.
    const Ty* operandType(Expr* e, const Ty* t);

    const Ty* arithmetic(const Ty* a, const Ty* b);

    // Overloaded operator lookup: member of the left operand's class, then free functions in
    // the class's namespace and the current scope chain.
    // The function `lhs op rhs` (or `op lhs`) calls: the class's member operator, or a free one
    // from the namespaces of both operand classes or the current scope, ranked together as C++
    // does ([over.match.oper]): the member, unless a free one takes the operands strictly better.
    // For a member, subst is the substitution of its class and isMember is set. tie: where a tie among the operators
    // that take the operands is kept instead of said (OperatorTie), for a comparison whose rewritten candidates are
    // ranked beside them.
    FunctionDecl* operatorFunction(P op, const Ty* lhs, const Ty* rhs, uint32_t token, size_t arity, Subst& subst, bool& isMember, const Ty* object = nullptr,
                                   OperatorTie* tie = nullptr);

    // Whether `lhs <=> rhs` is a defaulted operator<=>, which gives the class `==` as well; that operator<=> in *function
    // (and whether a member in *member) when it is.
    bool threeWayDefaulted(const Ty* lhs, const Ty* rhs, uint32_t token, FunctionDecl** function = nullptr, bool* member = nullptr);

    // The `==` a defaulted operator<=> declares implicitly takes the class itself, so `alertType ==
    // AlertType::ALERTS_COUNT` converts the enumerator to an AlertType (whatever `<=>` the class
    // also has for it): whether lhs's class has it and rhs converts to the class. In *function, the
    // operator<=> it is implied by (whose access it has, [class.compare.default] 4), null for a
    // struct's implicit == (design.md 31).
    bool implicitEquality(const Ty* lhs, const Ty* rhs, uint32_t token, FunctionDecl** function = nullptr, bool* member = nullptr);

    // Why C++ defines the defaulted operator op, == or <=>, that compares two objects of class cls (its own `= default`, or the ==
    // that a defaulted operator<=> implies) as deleted ([class.compare.default] 2, [class.eq] 2), or nothing: a reference
    // member, or a base or member whose type has no usable `==` (no operator== of its own or a free one, no defaulted
    // one that C++ keeps, no built-in == on a conversion: a union, a class that declares no ==), or an operator that is not open
    // to cls. (A base or member without a <=> is code generation's error.) Of a typed union, whose operators compare the
    // alternatives' values, why one of those may not be called. level 0 is the
    // compared class; above it, prefix names the member whose class is compared by its own defaulted ==.
    std::string deletedComparison(P op, const Ty* cls, uint32_t token, int level = 0, const std::string& prefix = {});

    // What a defaulted comparison of two objects of class cls (def) compares, in its order: the bases and the members, or the
    // values of a typed union's alternatives. False where a part's type is not known here.
    struct ComparedPart
    {
      const Ty* type = nullptr;
      const Decl* declared = nullptr; // the member, the alternative's tag (null: a base)
    };
    bool comparedParts(const Ty* cls, ClassDecl* def, std::vector<ComparedPart>& parts);
    // The class whose operator function f is, chosen for operands of these types (second null: a unary one): a member's the
    // object's, first's, or a base of that one, a hidden friend's an operand's. Of two instances of one class template the one
    // whose function the operands choose. Null for any other function.
    const Ty* operatorClass(FunctionDecl* f, bool member, const Ty* first, const Ty* second);

    // What compares such a part, of type t (an array's elements), by the operator by, == or <=> (or <): the built-in operator of
    // a scalar, an operator function (under subst; implied: the == that its defaulted <=>, function, implies), the values of a
    // typed union's alternatives or the parts of a struct with its implicit == (ByParts), == and then < where there is no <=>
    // (Separately), the built-in operator on what t converts to (Converted, to converted), or nothing.
    struct PartComparison
    {
      enum class By { BuiltIn, Function, Alternatives, Parts, Separately, Converted, Nothing } by = By::BuiltIn;
      const Ty* type = nullptr; // t or its element, without cv-qualifiers
      FunctionDecl* function = nullptr;
      Subst subst;
      bool member = false;
      bool implied = false;
      const Ty* converted = nullptr;
    };
    PartComparison partComparison(P by, const Ty* t, uint32_t token);

    // Whether the defaulted comparison op, == or <=>, of two objects of class cls may throw: as what compares its parts may
    // ([except.spec] 11).
    bool comparisonThrows(P op, const Ty* cls, uint32_t token, std::string& unsupported, int level = 0);

    // Whether `lhs op rhs`, a comparison, is a rewritten candidate over operator f, which the lookup
    // found: `(lhs <=> rhs) op 0` or the reversed `0 op (rhs <=> lhs)` for a relational operator,
    // `!(lhs == rhs)` or `!(rhs == lhs)` for `!=`, `rhs == lhs` for `==`. One wins where it takes
    // the operands strictly better than f ([over.match.best] 2.1), or as well where f is a template's
    // specialization and it is not (2.4, before the non-rewritten candidate's tie-breaker, 2.8). op ==
    // (or <=>): f is the forward operator== (operator<=>) itself, a rewritten candidate of `!=` (of a
    // relation) where no operator!= (operator<) is declared, and the reversed one is ranked against it
    // (2.9: on a tie the forward one). The winner's tie among operators taking the operands is said, and its arguments
    // (a member's class's, a template's) kept in chosenArgs.
    bool rewrittenBeats(P op, FunctionDecl* f, const Subst& subst, bool member, const Ty* lhs, const Ty* rhs, uint32_t token,
                        Subst* chosenArgs = nullptr);

    // The type of `lhs op rhs` (or `op lhs`) through an operator function, or for what every class
    // has; null when there is none (counted as unknown here only when countFailure). lhsOperand:
    // the left operand as an argument (an lvalue a reference), for a template's deduction.
    FunctionDecl* operatorChosen = nullptr; // overloadedOperator's operator function, null for none
    bool operatorIsMember = false;
    // overloadedOperator's decision (design.md 24): Function (operatorChosen), Rewritten, Builtin, or
    // Undecided when it found nothing.
    OperatorCall operatorCall = OperatorCall::Undecided;
    // A comparison overloadedOperator rewrote (operatorCall Rewritten): the operator== or operator<=> it calls through,
    // whose access C++ checks ([over.match.oper] 3.4, [class.access] 4; for the == a defaulted <=> implies, that <=>, whose
    // access it has), whether a member, and whether it takes the operands reversed (`3 == id` as `id == 3`). Null for a
    // struct's implicit == (design.md 31). Not recorded on the node (codegen chooses it again): noteOperands reads it.
    FunctionDecl* rewrittenChosen = nullptr;
    bool rewrittenMember = false;
    bool rewrittenReversed = false;
    // rhsValue: a binary operator's right operand, where there is one (an assignment's value, checkExplicitCopy's source).
    const Ty* overloadedOperator(P op, const Ty* lhs, const Ty* rhs, uint32_t token, size_t arity, bool countFailure = true, const Ty* lhsOperand = nullptr,
                                 const Expr* rhsValue = nullptr);

    static bool isAssignmentOp(P op);
    // Why C++ defines the implicit assignment of cls as deleted ([class.copy.assign] 2, 4, 7), or
    // nothing: a const or reference non-static data member (an array of const elements too), a base
    // or member whose class's assignment is deleted, or one that declares a move constructor or a
    // move assignment and so has a deleted copy assignment (cls itself too: the walk found no
    // operator= of its own to take the operand). move: an assignment from an rvalue, which a class
    // whose move assignment is declared or implicit moves by, and copies by where that one is
    // implicit or defaulted and C++ defines it as deleted. level 0 is the assigned class; above it,
    // prefix names the base or member in the reason (`its member f's member c is const`).
    // defaulted: cls's own operator= the walk calls is defaulted, and what it assigns is checked.
    // from: the class whose implicit assignment assigns cls as a part of its objects, a base (isBase) or a member. unmade, where
    // it is given: what an assignment that is not deleted does and C++ refuses, worded to follow "which": a part's own operator=
    // takes its value by copy, and the class around the part may not make that copy or end it.
    struct AssignedWhole
    {
      const Ty* type;
      std::optional<GlobalScope::Given> parts{}; // how an lvalue of it gives them (Impl::assignedPartsAs), once one is asked about
    };
    std::string deletedAssignment(const Ty* cls, bool move, int level, const std::string& prefix, bool defaulted = false, AssignedWhole* from = nullptr,
                                  bool isBase = false, std::string* unmade = nullptr);
    // Whether class cls's implicit assignment, or its defaulted operator= f, assigns an object that presents itself as given as C++
    // has it; says at token why not, but in a probe.
    bool checkAssignmentOf(const Ty* cls, GlobalScope::Given given, FunctionDecl* f, uint32_t token);
    // The error of an object that is const, or that ends, given to an assignment of cls that takes a non-const object alone
    // (Impl::assignsNoConst).
    void reportAssignsNoConst(const Ty* cls, GlobalScope::Given given, uint32_t token);
    // `a = {5, 6}`, `a = {}`, `a += {5}` (b) of an object of a class (left: a's type): the operator function that overload
    // resolution chooses for the list, given what the list copy-list-initializes ([expr.ass] 10, [over.ics.list]), or the
    // class's implicit assignment from a temporary made as `T tmp = {5, 6};` would. The list is checked as that function's
    // argument is, the assignment as any other (const, deleted). Where what takes `{b}` is a reference to b's class it refers
    // to b itself ([dcl.init.list] 3.9): the node becomes `a = b`, by the function chosen for the list. The type of the
    // result, call, callee and member as typeOfBinaryOperator's. Null where the walk leaves the list untyped: nothing takes
    // it, an element of unknown type, a typed union, a dependent class, a probe.
    const Ty* listAssignment(BinaryExpr* b, const Ty* left, OperatorCall& call, FunctionDecl*& callee, bool& member);
    // `Base::operator=(other)`, `a.operator=(b)` (c), an assignment operator called by its name, of the class target that the
    // name is qualified with or the object has: whether target's implicit copy or move assignment takes the operand, as `a = b`
    // chooses (operatorFunction): where target declares no operator= (its bases' are hidden: callableAssignment), none it
    // declares takes the operand, or the implicit one takes it better (Impl::implicitAssignmentBeats). Until 2026-12-22 what
    // target declares was the only candidate: `Base::operator=(other)` of a Base<T> whose copy assignment is implicit called
    // its `template<class U> Base& operator=(const Base<U>&)`, silently.
    bool callsImplicitAssignment(const Ty* target, CallExpr* c);
    // That call on an object of type object, checked as `a = b` by the implicit assignment is: const, volatile, deleted.
    void checkCalledAssignment(const Ty* target, const Ty* object, CallExpr* c);
    // Why C++ defines cls's defaulted operator= f (`S& operator=(const S&) = default;`, the one an
    // assignment calls) as deleted, as it would the implicit one ([class.copy.assign] 7), or nothing.
    // A defaulted move assignment defined as deleted leaves the rvalue to the copy assignment.
    std::string deletedDefaultedAssignment(const Ty* cls, FunctionDecl* f, std::string* unmade = nullptr);
    // A requirement's probe of `a = b` that no operator function takes (l: a's type without its reference; lhsOperand:
    // a as an argument, a reference when an lvalue, or null): whether C++ allows it. A scalar must be a modifiable
    // lvalue. A class assigns by its implicit copy or move assignment ([class.copy.assign]): none for a const object,
    // none when it declares a copy or move assignment of its own (none of which took b), and only for a b that
    // converts to the class implicitly and when C++ does not define it as deleted (deletedAssignment). True while
    // either type is not known.
    bool probedAssignment(const Ty* l, const Ty* lhsOperand, const Ty* rhs);
    // Whether the implicit copy and move assignment of class cls take `given`, an object of another class, by two conversions
    // of which neither is the better (GlobalScope::assignedFrom).
    bool ambiguousAssignment(const Ty* cls, const Ty* given);
    // A requirement's probe of `u[X] = x` and of `u = x` of a value of X's type, X (alternative) of a class and x an argument of
    // the type given, or of a braced list's: whether the alternative is set (design.md 8.5). x comes first, so a value of X's
    // class is moved, and where u holds another alternative X is built of x, whatever operator= takes it where X is held.
    bool probedAlternative(const Ty* alternative, const Ty* given, uint32_t token);
    // A requirement's probe of `a = b` of a scalar a (target): whether b (value, of type given) converts to a's type
    // ([expr.ass] 3), as an argument would: `requires(int*& p, int i) { p = i; }` is not met, nor `n = e` of a class e
    // without a conversion function to n's type. A literal (`p = 0`, a null pointer constant), a braced list, a class
    // not defined or with a base not known, and a function pointer target of no class or enumeration (an overload set's
    // address) are not decided here: true.
    bool probedScalarConversion(const Expr* value, const Ty* given, const Ty* target);

    // C++'s built-in candidates for an operator no function defines: a class operand takes part
    // through its conversion operator to a non-class type (`area < smallBlueprintAreaSize` with a
    // Const<float>). The operand's converted type, or null when it has no such conversion; an
    // operand that is no class stays as it is.
    const Ty* builtinOperand(const Ty* t);
    // The same of the operand e, whose object the conversion function has to take (checkClassToScalar): null, and refused, where
    // it does not, `object + 1` of an `operator i32() &&`, or two functions convert it alike.
    const Ty* builtinOperandOf(const Expr* e, const Ty* t, uint32_t token, bool& refused);
    // Where a class operand converts to several scalar types (builtinOperand none): the types the
    // best built-in candidate takes the operands as (GlobalScope::builtinOperands; re null for a unary
    // operator), the operands' value categories from their expressions; nulls when no candidate is
    // best, an error where C++'s operator is ambiguous (said: whether it was reported).
    std::pair<const Ty*, const Ty*> builtinOperandsOf(P op, Expr* le, const Ty* l, Expr* re, const Ty* r, uint32_t token, bool* said = nullptr);
    // Explicit by default: a conversion operator of class t (or of a base) to a scalar that has no mark, which a built-in
    // operator does not take (toFunction: to a pointer or reference to a function, which a call of a t does not take);
    // scalar: what it gives, as declared. Null when there is none, or while converting.
    FunctionDecl* unmarkedScalarConversion(const Ty* t, const Ty*& scalar, bool toFunction = false);
    // The built-in operator op (as written: `+`, `[]`) on a class operand side that converts only through such an
    // operator: the rule's error naming it, true; false when side has none.
    bool reportUnmarkedOperand(const Ty* side, const std::string& op, uint32_t token);
    // A comparison b of a class operand that no operator takes (lc, rc: the scalars the built-in one would take, null
    // when there are none): the error `no operator== between A and B`, reported (an instance of the test runner's
    // comparisons leaves it to its check, checkTestComparison) and kept in missingComparison.
    void reportMissingComparison(BinaryExpr* b, const Ty* l, const Ty* r, const Ty* lc, const Ty* rc);
    // Another operator of a class operand that no operator function takes, nor the built-in one by a conversion, `a + b`,
    // `a += b`: the error `no operator+ between A and B`; for a String's or a WString's `+=` the `<<` that appends the same.
    void reportMissingOperator(BinaryExpr* b, const Ty* l, const Ty* r);
    // A comparison's error, message, at token: reported, but in the test runner's text kept for its check alone
    // (missingComparison, checkTestComparison), whose line the error is to name.
    void reportComparisonError(uint32_t token, const std::string& message);
    // lc, rc: scalars one of which is a pointer and the other a number or an enumeration, which no built-in
    // comparison takes; le or re a number literal is a null pointer constant (`p == 0`) and compares.
    bool pointerAgainstNumber(const Ty* lc, Expr* le, const Ty* rc, Expr* re);

    // A user-defined operator on an enumeration operand (`Flags operator|(Flags, Flags)`) beats the
    // built-in one, which a scoped enum does not even have. A free non-template function whose
    // parameters take the enum operands as they are (not through a conversion to some class), or a kpp
    // enum's own member operator (`Dir operator+(const Dir&) const`, design.md 8.4): member says which.
    const Ty* enumOperator(P op, const Ty* lhs, const Ty* rhs, uint32_t token, FunctionDecl** chosen = nullptr, bool* member = nullptr);
    // A comparison (`==`, `!=`, `<`, `>`, `<=`, `>=`, `<=>`) of operands of no class, an enumeration among them: the operator C++
    // calls, of the ones that take the operands as written, C++20's rewritten ones (a relation's operator<=>s) and reversed ones,
    // and the built-in operator, ranked together ([over.match.oper] 3.4); `a != b` is `!(a == b)` with the choice `a == b` makes
    // (Impl::chooseEnumComparison has the rule). Null for the built-in operator (or after an ambiguity, said); else the
    // comparison's type, with call Function (the written operator's function, taking the operands as written) or Rewritten (`a !=
    // b`, a relation through an operator<=>, or the operands reversed: rewrittenChosen, rewrittenMember, rewrittenReversed),
    // callee and member the operator called.
    const Ty* enumComparison(P op, const Ty* lhs, const Ty* rhs, uint32_t token, OperatorCall& call, FunctionDecl*& callee, bool& member);
    // The type of a reversed `a <=> b`, `0 <=> (b <=> a)`, whose operator<=> gives type: that type where it is a class (an
    // ordering), the library's strong_ordering where it is a number, as the built-in `0 <=> n` gives ([expr.spaceship]; until
    // 2026-12-13 the number's type, of the order negated and cut to a byte:
    // classes/three_way_operator_giving_a_number_rewrites_relations).
    const Ty* turnedOrderType(const Ty* type);
    // The same for a unary operator on an enumeration operand (`!flags`, `~flags`, `-p`, `++d`;
    // postfix `d++` the `operator++(E&, int)`), which C++ calls where it is declared and kpp took
    // as the built-in operator (language/enum_operand_calls_user_defined_operator).
    const Ty* enumUnaryOperator(P op, bool postfix, const Ty* operand, uint32_t token, FunctionDecl** chosen = nullptr, bool* member = nullptr);

    // Two rules of design.md 14 on text. A string literal plus or minus an integer is C++'s pointer
    // arithmetic, never text: an error (`&"abc"[1]` writes the pointer). A `<<` chain into a String
    // mixed with `&`, `|` or `^` without parentheses binds as `(out << a) & b`: an error. A pointer plus
    // a pointer (a string literal among them) is no arithmetic in C++ either: an error, naming the text
    // a char pointer's was meant to be. True when its error makes the operation no value at all.
    static Expr* unparenthesized(Expr* e);
    bool checkTextOperators(BinaryExpr* b, P op, const Ty* l, const Ty* r);
    // C text: a string literal, an array of chars or a char pointer (design.md 14), not dependent.
    bool isCText(const Ty* t);

    // The type of `lhs op rhs`, and what the operator calls recorded on b (design.md 24).
    const Ty* typeOfBinary(BinaryExpr* b);

    // Records on an operator's node what it calls: call as the class branch decided it, else the
    // built-in operator when both operands are known and not dependent (a template's own walk leaves
    // its dependent operators undecided). A probe of shared nodes records nothing on them.
    template<class E>
    void recordOperatorCall(E* e, const Ty* t, Expr* lhs, Expr* rhs, OperatorCall call, FunctionDecl* callee, bool member)
    {
      if (probesSharedNodes())
        return;
      if (call == OperatorCall::Undecided && t && t->isKnown() && !types.isDependent(t))
      {
        auto plain = [&](Expr* x) { return !x || (x->ty && x->ty->isKnown() && !types.isDependent(x->ty)); };
        if (plain(lhs) && plain(rhs))
          call = OperatorCall::Builtin;
      }
      e->call = call;
      // (a rewritten comparison's operator== or operator<=> where the walk gives it: an enumeration's, Walker::enumComparison)
      bool recorded = call == OperatorCall::Function || call == OperatorCall::Rewritten;
      e->callee = recorded ? callee : nullptr;
      e->calleeMember = recorded && member;
    }

    // Records the operator[] a subscript, or the operator() a call of an object, chose (IndexExpr::callee,
    // CallExpr::callOperator), as recordOperatorCall records an operator's function. Null: none chosen (ambiguous, or left to
    // the instances).
    void recordObjectOperator(FunctionDecl*& slot, FunctionDecl* f)
    {
      if (!probesSharedNodes())
        slot = f;
    }

    const Ty* typeOfBinaryOperator(BinaryExpr* b, OperatorCall& call, FunctionDecl*& callee, bool& member);

    // `o.*p`, `q->*p` of a pointer to a member: the member, an lvalue. A member function's only as a call's callee.
    const Ty* memberPointerAccess(BinaryExpr* b, const Ty* left, const Ty* pointer);

    // `forward<Args>(args)...` under an instantiation: the pattern typed once per element with the
    // packs bound to that element, as C++ instantiates an expansion; its type the pack of the
    // results (Args = (int, String&): (int&&, String&)). Null when the pattern names no pack
    // parameter bound to a pack here.
    const Ty* typeOfExpansion(UnaryExpr* u);
    // Runs walk for each element of the expansion that repeats pattern, the packs that it expands bound to that element, as the code
    // generator binds them (typePacksIn); returns how many there are, or nothing where they are not known, as in a template's own
    // walk. resolveNames: of no element the names in pattern are resolved all the same, for the code generator, which finds the pack
    // through them.
    std::optional<size_t> forEachElementOf(Expr* pattern, const std::function<void(size_t)>& walk, bool resolveNames = false);

    // The type of `op operand`, and what the operator calls recorded on u (design.md 24).
    const Ty* typeOfUnary(UnaryExpr* u);

    const Ty* typeOfUnaryOperator(UnaryExpr* u, OperatorCall& call, FunctionDecl*& callee, bool& member);

    // Why C++ has no built-in operator op for operands of the types l and r (r null: a unary operator; ++ and -- prefix or
    // postfix alike), in an error's words, or empty where it has one ([over.built], [expr.unary.op] to [expr.ass]): `-p`
    // of a pointer, `f % 2` and `f << 1` of a floating f, `nullptr < nullptr`, `b <=> 1` of a bool b, `p += 1.5`. Empty
    // too where an operand is of a kind it does not rule on: a class, an enumeration or an explicit type (kpp's own
    // rules, design.md 8 and 33), a vector, a dependent or unknown type. le and re, the operands: a literal 0,
    // and a C header's constant of one (X11's None), is a null pointer constant. `=` only as a requirement's probe asks
    // it: of a scalar target from a null pointer, a pointer to member or a pointer to function, which conversionRank does
    // not decide (probedScalarConversion).
    std::string builtinOperatorRefused(P op, const Ty* l, const Ty* r, Expr* le, Expr* re);
    // The same of an operand that is a lambda's closure: it is one of `==` and `!=` beside a pointer to function that it converts to.
    std::string closureOperandRefused(P op, const Ty* l, const Ty* r);
    // The rule by which C++'s static_cast does not convert the operand, of the type from, to the type to, in an error's words, or
    // empty where it does ([expr.static.cast]): `static_cast<i32*>(n)` of an integer, `static_cast<i64>(p)` of a pointer, a
    // pointer to a class to one to an unrelated class, a pointer to a function to a void*, `static_cast<f64>(nullptr)`,
    // each reinterpret_cast's or no cast's. Rules on scalars (numbers, enumerations, std::nullptr_t, pointers and pointers
    // to members; an array or a function as its pointer); empty for a reference, a class, a vector, a closure, a dependent
    // or unknown type, and where classes are not both defined or a base is not known. operand: a literal 0, and a C
    // header's constant of one, is a null pointer constant. A cast that casts away const is checkCastConst's.
    std::string staticCastRefused(Expr* operand, const Ty* from, const Ty* to);
    // The same of a reinterpret_cast and of a const_cast, both types known and to no reference: `reinterpret_cast<i32>(p)`, whose
    // four bytes hold no address, `reinterpret_cast<Text>(label)`, `const_cast<u32*>(p)` of an `i32* p`.
    std::string reinterpretCastRefused(const Ty* from, const Ty* to);
    std::string constCastRefused(const Ty* from, const Ty* to);
    // Why a cast of any kind to a type that is no reference does not convert the operand, in an error's words, or empty: one in
    // parentheses or by the type's name takes between scalars what one of the three takes ([expr.cast] 4), so not `i32(p)`.
    std::string valueCastRefused(const Expr* cast, Expr* operand, const Ty* from, const Ty* to);
    // Whether it converts it: false while probing or substituting where it does not, else its error is reported.
    bool valueCastFormed(const Expr* cast, Expr* operand, const Ty* from, const Ty* to);
    // Why a cast (cast: any kind of one, from the type from) to the reference type to names no object, in an error's words, or
    // empty (GlobalScope::castFault): `static_cast<Text&>(move(text))`, `(i32&)value()`.
    std::string referenceCastRefused(const Expr* cast, const Expr* operand, const Ty* from, const Ty* to);
    // Whether such a cast names an object, and one to a class makes one (castConstructs): false while probing or substituting
    // where it does not, else its error is reported.
    bool castFormed(const Expr* cast, Expr* operand, const Ty* from, const Ty* to);
    // Whether two pointers (or arrays or functions, as the pointers they decay to) have a composite pointer type ([expr.type]
    // 4): to similar types, one to void and the other to an object, to a class and a class derived from it (classes not
    // both defined, or with a base not known, are not decided here: true), or to functions of one type but for noexcept.
    bool compositePointerFormed(const Ty* a, const Ty* b);
    // The same of two pointers to members ([expr.type] 4.8): of one member type, of one class or one derived from the other.
    bool compositeMemberPointerFormed(const Ty* a, const Ty* b);
    // Why the conditional `c ? x : y`, of branches of the types a and b (ae and be), has no type in C++, in an error's words,
    // or empty where it has one ([expr.cond] 2, 7): rules on scalars, void (beside a class too) and enumerations (an enum
    // class and an explicit type meet only their own type, design.md 33), empty for a class, a closure, a vector, a
    // dependent or unknown type, two pointers to members, and in a C header. ae and be: a literal 0, and a C header's
    // constant of one, is a null pointer constant.
    std::string conditionalRefused(const Ty* a, const Ty* b, Expr* ae, Expr* be);
    // The type of `c ? x : y` (x of xt, y of yt) of two operands of one type, or of a class and one derived from it, with the
    // conditional's value category ([expr.cond] 4-7): `T&` for two lvalues and `T&&` for two objects that end, one of which it
    // is, T for any other two, a value of its own that the operand taken initializes. Of a class and one derived from it T is
    // the base (`negate ? unary : expression`), the derived one converting to it, never the base by a converting constructor.
    // Of operands that differ in const it is the const one's, which also names an object that ends (`c ? std::move(name) :
    // CONSTANT` is a `const String&`). Null for any other pair.
    const Ty* conditionalOfOneType(Expr* x, const Ty* xt, Expr* y, const Ty* yt);
    // The type of `c ? converted : beside` (of the types ct and bt) where converted's class has a conversion function that gives
    // what a reference to beside binds, `first ? text : wrapper` with `implicit operator Text&()`: a reference to beside's
    // type, for the conditional is what one of them refers to ([expr.cond] 4.1, 4.2). Null where it converts by value or not.
    const Ty* conditionalByConversion(Expr* converted, const Ty* ct, Expr* beside, const Ty* bt);
    // Whether what a conditional of an operand of the type t is can be decided here: a known type, not a dependent one.
    bool conditionalDecidedFor(const Ty* t);
    // The type of a conditional of the operands a and b, of the types at and bt, one a class's at least and neither converting
    // to the other's, that the built-in candidates have for the scalars the classes' conversion functions give ([expr.cond] 6,
    // [over.built] 26, 27): an i32 for two classes with an `operator i32()`, a `const i32*` for one with an `operator const
    // i32*() const` beside an i32*. Null where they have none, or two alike.
    const Ty* conditionalOfScalars(Expr* a, const Ty* at, Expr* b, const Ty* bt);
    // The type of a conditional whose branches have no common type, in a requirement's probe, which it fails, or a
    // substitution: an unknown one.
    const Ty* conditionalUnformed(ConditionalExpr* c);
    // Whether e is a literal 0, a null pointer constant ([conv.ptr] 1), or a C header's constant whose value is a literal
    // 0, as the import makes a constant of such a macro, for C++ reads the macro's literal where it is written: X11's
    // `#define None 0L` (`context != None`), OpenXR's XR_NULL_HANDLE, which is `0` outside C++.
    bool nullPointerConstant(Expr* e);
    // Whether operand, of type t, is a value and names no object, so that it has no address for & to take.
    bool addressOfValue(Expr* operand, const Ty* t);
    // Whether e is a name that a function and a variable claim, two top-level entities of one name (the program's error,
    // GlobalScope::topLevelClashes): the walk took one of them, so an operator's error on it would only follow from that
    // error (tests/clashes: `total + measure` in b.kpp, whose `int measure` is a.kpp's `int measure()` too).
    bool claimedTwice(Expr* e);

    // --- literals ---

    const Ty* typeOfLiteral(LiteralExpr* l);

    // --- element type for range-for ---

    // The iterator type of the free begin(range) a range-for over the class t calls (Impl::rangeFunction); null if none.
    const Ty* freeBeginType(const Ty* t, Expr* rangeExpr);
    // The free function `symbol(range)` it calls, begin or end, or null; tied: where several take it equally well, reported.
    FunctionDecl* freeRangeFunction(const Ty* range, uint32_t symbol, uint32_t token, bool& tied);
    // Records on f the begin and end a range-for over class range calls (design.md 24); an error where it has none.
    void recordRangeFunctions(RangeForStmt* f, const Ty* range);
    // The array of const elements that `for (T x : {a, b})` runs over: of the one type that all of them have, a pack's expansion
    // its elements'; else an error. Null where one is not known here, and for an empty list.
    const Ty* listedRange(BraceInitExpr* list);

    // A data member declared as an array without a length (`int items[];`: a flexible array
    // member), as e names it (`s->items`, `items` in a member function), or a lone name in sizeof's
    // type names it; else null. (`extern int table[];` takes its length from its definition.)
    VariableDecl* unboundedArray(Node* e);

    // The variable declared const (a local, a parameter by value, a global or a static) whose
    // object, or a member or element of it, a placement new's place visibly names: `&limit`,
    // `&limit.x`, `&table[i]`, `table` (an array); else null. Through a pointer (`p->x`, `*p`, a
    // cast, const_cast included) nothing is visible (design.md 21).
    Decl* constObjectPlaced(Expr* place);

    // That f, not noexcept, overrides no noexcept function (an error).
    void checkOverrideNoexcept(FunctionDecl* f);
    void checkCaseEnds(Stmt* body, bool kppRules);
    // A value two labels of a switch share, or one label lists twice (`case A, B, A:`), is an error, as in C++
    // ([stmt.switch] 2): never two cases of one value. So is a value the switched type has not, whose case is never taken,
    // and a range that holds none. Of the body's own labels.
    void checkCaseValues(SwitchStmt* w);
    // A label of another enum in a switch on an enum class, a kpp enum or a typed union's tag is an error (C++'s scoped enums).
    void checkCaseTypes(SwitchStmt* w);
    // A switch's body under --no-implicit-fallthrough: each group of statements after a label a scope of its own
    // (design.md "No implicit fallthrough", rule 4); else as any block.
    void walkSwitchBody(Stmt* body);
    // `fallthrough;`, a label: an error under --no-implicit-fallthrough where checkCaseEnds did not place it.
    void checkPlacedInSwitch(Stmt* s);
    void checkDestructorNoexcept(ClassDecl* c);
    void checkDestructorRedeclared(FunctionDecl* f);
    // Whether e can throw, for the noexcept operator ([expr.unary.noexcept]): a call of a function
    // not noexcept (its noexcept condition evaluated under the walk's substitution), a throw, a new
    // that allocates; scalar arithmetic, names, literals and the operators of scalars cannot. What it
    // does not decide yet (an overloaded operator, a constructor, a call through a pointer) is named
    // in unsupported, an error, never a guess.
    bool canThrow(Expr* e, std::string& unsupported);
    // What an expression calls without naming it ([except.spec] 6), for canThrow.
    bool functionThrows(FunctionDecl* f, const Subst* subst, std::string& unsupported);
    // The arguments that a call of f gives it, which overload resolution chose for argTypes: those of its class, and its own
    // as the call deduces them.
    Subst chosenArguments(FunctionDecl* f, const Subst& ofClass, const std::vector<const Ty*>& argTypes);
    // A call of an object, an index or an operator: f, the member or free function that it calls, under subst.
    bool chosenThrows(FunctionDecl* f, const Subst& subst, Span<Expr*> args, std::string& unsupported);
    bool destroyingThrows(const Ty* t, std::string& unsupported);
    bool constructingThrows(const Ty* t, const std::vector<const Ty*>& argTypes, std::string& unsupported, int depth = 0, bool explicitCast = false);
    // The conversion function by which an argument of another class becomes the class u, and the type it gives; null where a
    // constructor of u takes the argument.
    FunctionDecl* conversionToClass(const Ty* argType, const Ty* u, bool explicitCast, const Ty*& result, Subst& opArgs, std::string& unsupported);
    bool defaultMembersThrow(const Ty* t, size_t given, std::string& unsupported, int depth);
    // The conversion of an argument to a parameter's type. (element: from is a pack expansion's pattern, for this one of
    // its elements)
    bool convertingThrows(Expr* from, const Ty* to, bool explicitCast, std::string& unsupported, const Ty* element = nullptr);
    // Whether a cast of operand to the reference type `to` may throw: it makes a temporary only where it `converts` operand, an object
    // of another class or none; else it names operand itself, whose evaluation is asked about in either case.
    bool referenceCastThrows(Expr* operand, const Ty* to, bool converts, std::string& unsupported);
    // The same of the type an argument presents (argTypesOf's: an lvalue's an lvalue reference, a prvalue's its own).
    bool givenThrows(const Ty* given, const Ty* to, bool explicitCast, std::string& unsupported, int depth);
    // The default argument of f's parameter p, which a call of f under subst evaluates.
    bool defaultArgumentThrows(FunctionDecl* f, ParamDecl* p, const Subst* subst, std::string& unsupported);
    // The conversions of a constructor's arguments to its parameters, and the default arguments of those left out.
    bool parametersThrow(FunctionDecl* f, const Subst* subst, const std::vector<const Ty*>& argTypes, std::string& unsupported, int depth);
    // A function type's parameter types, a pack's elements one each.
    std::vector<const Ty*> parameterTypes(const Ty* signature);
    // `T(args)`, `T{args}` for made, T: the object's construction and, a temporary, its destruction; a reference's binding.
    bool constructionThrows(const Ty* made, Span<Expr*> args, std::string& unsupported);
    bool callArgumentsThrow(FunctionDecl* f, const Ty* signature, const Subst* subst, Span<Expr*> args, std::string& unsupported);

    // kpp requires nullptr (kovarex, 2026-11-04; design.md, "The core language"): e, the literal 0 of kpp's own sources (in
    // parentheses or not) or a C header's constant of one (`Z_NULL`), made a pointer or member pointer of type target without
    // a cast, is an error at its place.
    void noteZeroNull(Expr* e, const Ty* target);
    // Which of a call's or a construction's args are the literal 0, for chooseAmong's and chooseConstructor's nullConstants;
    // with `named` those that are a C header's constant of one too. Empty where none is, or where args are not count types' (a
    // pack's expansion among them).
    std::vector<bool> nullConstantsOf(Span<Expr*> args, size_t count, bool named);
    // The constructor of c that args, of argTypes, choose, and which of them are null pointers there (nulls): a literal 0, and
    // a C header's constant of one where no constructor takes it as the integer it is.
    FunctionDecl* constructorTaking(const Ty* c, Span<Expr*> args, const std::vector<const Ty*>& argTypes, std::vector<bool>& nulls, const Ty** inheritedFrom,
                                    bool* ambiguous);
    // noteZeroNull for each of those that the constructor chosen for class c (inheritedFrom: its base's, or null) takes for
    // a pointer.
    void noteConstructorZeroNulls(const Ty* c, FunctionDecl* chosen, const Ty* inheritedFrom, Span<Expr*> args, const std::vector<bool>& nulls);

    // rangeExpr: the range written, for a free begin(range).
    const Ty* elementTypeOf(const Ty* range, Expr* rangeExpr);

    // --- generic walking ---

    // place: what a type written there may name (checkNamesType).
    void walkNode(Node* n, const TypePlace& place = TypePlace{TypePlace::Any});
    void walkType(Type* t, const TypePlace& place = TypePlace());

    void walkParam(ParamDecl* p, bool instanceDefault = false);
    // The names of parameters that are typed already, for the code after them.
    void takeParams(Span<Decl*> params);
    void checkNameInParentheses(const ParamDecl* p);

    void pushTemplateParams(Span<Decl*> params);
    // The type for the arguments at hand of what a requires-expression writes as a type requirement or a parameter's type, which this
    // walker, its probe, has walked since it had errorsBefore; null where it does not form.
    const Ty* requiredType(Type* walked, uint32_t errorsBefore);
    // A type-constraint (`template <C T>`, `C auto`, `{ e } -> C<X>`) names a concept ([temp.param] 2, [dcl.spec.auto.general]
    // 2, [expr.prim.req.compound] 1.3): t, which the walk resolved, naming something else (a variable template, a function;
    // a class in a compound requirement) is an error, as clang's "expected concept name". Until 2026-12-01 such a parameter
    // took every argument and such a requirement was false, silently. parameter: a template parameter's, where a type's
    // name is a constant parameter of that type (`template <Mode M>`).
    void reportConstraintNotConcept(const ParsedFile* in, NamedType* t, bool parameter);

    // Scope in which the body of a (possibly out-of-line) member d, named name, is resolved: an out-of-line member of a
    // specialisation, full or partial, is in the specialisation's (specializationMembers).
    Scope* semanticScopeFor(const Decl* d, const QualifiedName& name);

    // A probe under arguments walks nodes that another walk has typed (an expansion's pattern, for its packs whole): nothing it
    // finds is cached on them. (A requirement's has a copy of its own, as an instance's walk has.)
    bool probesSharedNodes() const { return probing && activeSubst && !asksAccess; }

    // Where the code of l, a lambda that the walk is at, is in the patterns of pack expansions.
    PatternPlace patternPlaceOf(const LambdaExpr* l) const;

    // A template's own walk: a template parameter in scope that this walk binds to nothing.
    // Whether a function's signature is typed by its walk: a decltype or a deduced auto in its
    // return type or a parameter's.
    static bool signatureFromWalk(FunctionDecl* f);

    bool inGenericTemplate() const { return unboundParameter(); }
    // The first of them: a parameter of the template whose own walk this is; in an instance, that of a generic lambda or of a local
    // class's member template there, or the variable of a `for constexpr` whose body is walked before its elements.
    const Decl* unboundParameter() const;

    // Whether d is in an instance of a function template that an explicit specialisation replaces
    // for these arguments (`template<> SpriteDrawOrder* DrawOrderProvider::allocate()`): that body
    // is not the one the program runs.
    bool replacedBySpecialization(Decl* d);

    // The instance this walk types, for messages: `T = int32, N = 3`; empty outside templates.
    std::string instanceDescription() const;

    const Ty* computeThisType();

    void walkDecls(Span<Decl*> decls);

    void walkDecl(Decl* d);
    void walkDeclUnchecked(Decl* d);
    void walkExplicitInstantiation(ExplicitInstantiationDecl* d);

    // Declarations inside function bodies: add their names to the local stack.
    void declareLocal(Decl* d);

    // `auto [a, b] = e;` of a class E whose TupleSize<E> (the library's std::tuple_size) has a
    // member value binds tuple-like (design.md 4, structured bindings): binding i names a hidden
    // `auto&& a = get<i>(object)`, or `object.get<i>()` when E has a member template get whose
    // first parameter is a constant, the object passed as an lvalue. The binding's own name node
    // in v's list records that variable (resolved), for declareLocal and the code generator. Any
    // other object (an array, a class without TupleSize<E>::value) binds member by member
    // (bindingType).
    void tupleBindings(VariableDecl* v, const Ty* object);
    // The error of `auto [a, b] = e;` whose names are not as many as the elements of the array, or the data members of the
    // class, that e is (object, no reference), or of an e that no names bind ([dcl.struct.bind] 3, 5).
    void checkBindingCount(const VariableDecl* v, const Ty* object);

    // A `when` declaration's condition as written (design.md 19), for a message: its tokens from the first
    // to the `)` that closes `when (`.
    std::string conditionText(const Decl* d);

    // Where the walk is, for a message about what exists: "here", or which instance.
    std::string whenWhere();

    // A use of a local a `when` declares (design.md 19), found by lookup as found (its block's last
    // declaration of the name), checked in the configuration and instance being built: the declaration
    // the use names, or null after an error, or where this walk cannot tell (undecided: a template's own
    // walk, a condition on its parameters, of several declarations). The candidates are the declarations
    // of the name in found's block, a plain one existing always. The use names the one that exists here;
    // none existing is an error here, as a `when` that does not exist still hides an outer name (never a
    // fallback to it); two existing are the clash, reported where the later is declared. A use inside a
    // discarded branch is not walked, as any discarded code.
    Decl* whenUse(uint32_t symbol, uint32_t token, Decl* found, bool& undecided);

    // A lookup that found a local a `when` declares (design.md 19): its declaration made the one the use
    // names (whenUse); false after an error, or where this walk cannot tell which. Or one that found a class template's
    // `when` data member: whenMemberLookup.
    bool whenLookup(Lookup& l, NameExpr* n);
    // Whether the type that the first part of a qualified name names, where that is a local a `when` declares, exists here
    // (`More::VALUE`); false after the error that it does not.
    bool whenQualifier(const QualifiedName& name, uint32_t token);

    // An unqualified use, in a member of a class template's instance, of a name that `when` data members of the class
    // declare (design.md 19): the instance's own, whose condition holds under its arguments, as memberOf takes it for
    // `object.name`; none or two is an error there. As before where this walk does not bind the class's arguments or
    // the name was found in a base.
    bool whenMemberLookup(Lookup& l, NameExpr* n);

    // The error of a use of `when` members of one name of which holding exist where it says (none, or several).
    void reportWhenMember(uint32_t symbol, uint32_t token, const std::string& where, int holding, bool several);

    // A condition made of config constants and literals (names in the `config` namespace, already
    // resolved: a walked condition): the same in every instance of a template, so its own walk decides it
    // as a function that is no template does (design.md 7.4 and 19).
    bool configCondition(Node* n, int depth = 0);

    // In a generic lambda, the variables around it that the branch of `if constexpr (condition)` names which this instance leaves out,
    // given to the names there where the condition asks for what a call gives too (asksForCallsType): the closure holds them (lambdaNames),
    // and no walk of this code resolves them. (The template's own may have, or not yet, which decided what the closure held.)
    void nameVariablesLeftOut(Node* condition, Stmt* branch);
    // What the walk of e, an expansion, a fold or a `for constexpr`, found: some elements, or none (hadElements).
    template<typename Expansion>
    void noteElements(Expansion* e, bool some)
    {
      if (!probesSharedNodes() && !retypingElements)
        e->hadElements = uint8_t((elementWalks ? e->hadElements : 0) | (some ? 1 : 0));
    }

    // `when (condition)` on a local (design.md 19): decided as if constexpr's condition is, in an
    // instance and in a function that is no template; false, the variable does not exist: nothing of
    // it is checked or instantiated, as a discarded branch (walkLocalDecl declares it absent). A
    // template's own walk decides a condition of config constants and literals so too, and checks any
    // other as an undecided branch. True when there is no condition.
    bool whenHolds(Decl* d);

    void walkWhenCondition(Decl* d);
    void checkDeclarationCondition(const ParsedFile::DeclarationCondition& c);
    void walkLocalDecl(Decl* d);
    void checkKeptType(Decl* d);
    void noteUnderlying(EnumDecl* e);
    void typeVariable(VariableDecl* v, const Ty* t);
    const Ty* writtenWithoutArguments(Type* written);

    void walkStmt(Stmt* s);
    void walkStmtUnchecked(Stmt* s);

    void walkExprs(Span<Expr*> exprs);

    // Resolves names in and computes the type of an expression.
    const Ty* walkExpr(Expr* e);
  };

  // The call operator of a generic lambda for one set of its own template arguments: a copy of
  // the lambda's parameters and body (InstanceCopier::lambdaInstance) typed in the environment the
  // lambda was written in, once per (lambda type, arguments) and kept; body gets the copy.
  // Returns the operator's function type (parameters and result), or null when the environment
  // is unknown, the result has no type, or the lambda is asked for while it is being typed.
  const Ty* checkLambdaInstance(const Ty* lambdaTy, const Subst& own, LambdaEnv* environment, ResolveStats* statsInto, LambdaExpr** body = nullptr)
  {
    LambdaEnv found;
    LambdaEnv& env = environment ? *environment : found;
    if (walksNoElement)
      return nullptr;
    {
      std::lock_guard lock(lambdaEnvMutex);
      auto it = lambdaEnvs.find(lambdaTy);
      if (it == lambdaEnvs.end())
        return nullptr;
      env = it->second.now();
    }
    LambdaExpr* original = env.lambda;
    if (!original || !env.tokens || env.depth > 16)
      return nullptr;
    bool producer;
    InstanceRecord* inst = claimInstance(original->closure, own, lambdaTy, producer);
    std::optional<RecordInto> into; // what typing the instance reads is its own
    if (producer)
      into.emplace(&inst->deps);
    if (!producer)
    {
      if (inst->state.load(std::memory_order_acquire) != 2)
      {
        if (!waitForInstance(inst))
          return inst->deducedReturn; // the lambda calling itself: known from its first `return` on (Walker::OwnResult)
        ++instWaits;
      }
      if (body)
        *body = inst->lambda;
      return inst->deducedReturn; // for a lambda: the call operator's type for these arguments
    }
    if (recordingDependencies)
    {
      // How to check it again (recheckInstancesOf): its closure type and own arguments.
      inst->recheck = std::make_unique<InstanceRecord::Recheck>();
      inst->recheck->lambdaTy = lambdaTy;
      inst->recheck->subst = own;
    }
    return runLambdaInstance(inst, env, own, statsInto, body);
  }

  // The type of a lambda's call operator, null where a part of it is not known.
  const Ty* callOperatorType(const Ty* result, std::vector<const Ty*>& params)
  {
    bool known = result->isKnown() && !types.isDependent(result);
    for (const Ty* pt : params)
      known = known && pt && pt->isKnown();
    return known ? types.function(result, Span<const Ty*>{params.data(), uint32_t(params.size())}, false) : nullptr;
  }

  // The arguments that code generation emits the code of env's lambda under.
  static TemplateArgs codeArguments(const LambdaEnv& env, const Subst& own)
  {
    TemplateArgs args;
    args.pairs = argumentsOf(ArgumentsOfCode::with(env.subst, own));
    env.place.bindElement(args);
    return args;
  }

  // w walks some code under these arguments (none: as a template's own walk has it, where lambda types keep their identity): in a pack
  // expansion's pattern with what the walk of that pattern has for the element (Walker::forEachElement).
  static void walkUnder(Walker& w, const ArgumentsOfCode& of)
  {
    w.activeSubst = of.args.empty() ? nullptr : &of.args;
    w.expansionTrail = of.place.trail;
    if (!of.place.empty())
      w.elementMark = w.closureMark(nullptr); // (the code is the element's alone, and so are the lambdas in it)
  }

  // A generic lambda's call operator for the arguments own: its body copied and walked into inst.
  const Ty* runLambdaInstance(InstanceRecord* inst, const LambdaEnv& env, const Subst& own, ResolveStats* statsInto, LambdaExpr** body = nullptr)
  {
    LambdaExpr* original = env.lambda;
    tellEnvironment(env);
    KeptWalk kept;
    const ArgumentsOfCode of(env, own);
    InstanceCopier copier(instanceArena());
    LambdaExpr* l = copier.lambdaInstance(original);
    indexLambdaCopy(l, original, copier, env.scope, of.args, env.place);
    inst->lambda = l;
    ++instBodies;
    inst->counted |= 1;
    ResolveStats local;
    if (statsInto)
    {
      local.file = env.file ? env.file : statsInto->file; // the lambda's file's tokens are what it records
      local.collectWhy = statsInto->collectWhy;
    }
    Walker sub(*this, local, env.locals, env.tokensNow(), env.textNow());
    sub.file = env.file;
    sub.scope = env.scope;
    sub.thisType = env.thisType;
    walkUnder(sub, of);
    sub.lambdaCopy = l; // (its errors l's: until 2026-12-01 none was reported, `[](auto x) { Number n = x; }(1)` ran silently)
    sub.instantiationDepth = env.depth + 1;
    sub.constCopyCaptures = env.constCopies;
    std::vector<const Ty*> params;
    const Ty* result = nullptr;
    inst->deducedReturn = nullptr; // (of a lambda that is typed again)
    sub.ownResult = {&inst->deducedReturn, l, &params};
    const Ty* deduced = walkCallOperator(sub, l, copier, of.args, params, result);
    if (Decl* code = const_cast<Decl*>(sub.locals.code); code && (accessWarnings || accessErrors)) // (the code it is written in)
    {
      Decl* cls = enclosingClassDecl(sub.scope);
      sub.checkInstanceAccess(code, l, l->params, cls && cls->kind == NodeKind::ClassDecl ? sub.ofThisInstance(selfType(cls)) : nullptr);
    }
    if (!result)
      result = deduced ? types.decay(deduced) : sub.resultWithoutType(l->body);
    else if (containsAuto(result))
      result = deduced ? deducedShape(result, deduced) : sub.resultWithoutType(l->body); // `-> decltype(auto)`, `-> auto&`, as the walk of a lambda that is not generic has it
    local.instExprsTyped += local.exprsTyped;
    local.instExprsDependent += local.exprsDependent;
    local.instExprsUnknown += local.exprsUnknown;
    addInstanceStats(local, inst); // counted once, whoever asked (instanceStatsTotal)
    const Ty* callTy = callOperatorType(result, params);
    inst->deducedReturn = callTy;
    markBuilt(inst->state);
    if (body)
      *body = l;
    return callTy;
  }

  // The variables of l's init-captures are its own for sub, a walk of l in env: the environment is of the walk that made the
  // closure last, which may have been of another copy of the function around.
  static void nameOwnCaptures(Walker& sub, const LambdaExpr* l, const LambdaEnv& env)
  {
    for (size_t i = 0; i < std::min(l->captures.size(), env.lambda->captures.size()); ++i)
      if (Decl *own = l->captures[i].decl, *noted = env.lambda->captures[i].decl; own != noted)
      {
        for (LocalStack::Item& item : sub.locals.items)
          if (item.decl == noted)
            item.decl = own;
        std::replace(sub.constCopyCaptures.begin(), sub.constCopyCaptures.end(), noted, own);
      }
  }

  // Walks l, a generic lambda's call operator for the arguments args, a copy that copier made, in sub, a walk in the environment the
  // lambda was written in: its parameters' types and its written result (null: none), and the type its returns deduce.
  const Ty* walkCallOperator(Walker& sub, LambdaExpr* l, const InstanceCopier& copier, const Subst& args, std::vector<const Ty*>& params, const Ty*& result)
  {
    size_t ownLocals = sub.locals.mark();
    sub.pushTemplateParams(l->templateParams);
    // (Called in the walk of a function template as written, `[](auto) { struct Local { T c; }; ... }(1)`, its classes depend on what is
    // unbound there: until 2026-12-25 `std::Vector<Local>` was an instance of T's own, whose `requires (isTriviallyDestructible<T>)`
    // "cannot be evaluated for T = Local".)
    if (!sub.inGenericTemplate())
      copier.leavePattern();
    for (Decl* p : l->params)
    {
      sub.walkParam(static_cast<ParamDecl*>(p), true); // (its default argument's errors count where a call takes it)
      const Ty* pt = declaredTypeOf(p, &args, 0);
      if (!(static_cast<ParamDecl*>(p)->isPack && spliceIfPack(pt, params)))
        params.push_back(pt);
    }
    sub.walkType(l->returnType, TypePlace{TypePlace::Type, "a function's result is a type", TypeRole::Result});
    if (l->returnType)
      result = sub.typeOf(l->returnType);
    sub.returnFrames.push_back(nullptr);
    sub.lambdaReturns.push_back({sub.returnFrames.size(), result && !containsAuto(result) ? result : nullptr, result, ownLocals});
    sub.decltypeReturns.push_back(l->returnType && l->returnType->kind == NodeKind::AutoType && static_cast<AutoType*>(l->returnType)->isDecltypeAuto);
    if (sub.ownResult.code == l)
    {
      sub.ownResult.frames = sub.returnFrames.size();
      if (sub.lambdaReturns.back().declared)
        sub.sayOwnResult(result);
    }
    sub.walkStmt(l->body);
    const Ty* deduced = sub.returnFrames.back();
    sub.returnFrames.pop_back();
    sub.lambdaReturns.pop_back();
    sub.decltypeReturns.pop_back();
    return deduced;
  }

  // Types l, a copy of a lambda's parameters and body, or of its parameters alone (GlobalScope::privateLambdaInstance),
  // for args in the environment the lambda was written in, as runLambdaInstance types a generic one's instance's
  // own copy; element: again, for one element of a pack bound (its elementPacks and index, the
  // `if constexpr` branches the whole instance took kept when keepBranches), as typeFunctionFor
  // retypes a function's copy (GlobalScope::retypeLambdaFor; rewrites alike).
  void typeLambdaCopy(LambdaExpr* l, const LambdaEnv& env, const Subst& args, const TemplateArgs* element, bool keepBranches, Rewrites* rewrites = nullptr)
  {
    ResolveStats scratch;
    Walker sub(*this, scratch, env.locals, env.tokensNow(), env.textNow());
    if (!l->templateParams.empty()) // (else the walk of the function or initializer around it has checked it)
      sub.file = env.file;
    sub.scope = env.scope;
    sub.thisType = env.thisType;
    const ArgumentsOfCode of(env, args);
    walkUnder(sub, of);
    sub.instantiationDepth = env.depth + 1;
    sub.localTypesKept = true; // (l is a private copy)
    if (element)
    {
      sub.retypingElements = true;
      sub.keepConstexprBranches = keepBranches;
      sub.elementRewrites = rewrites;
      if (element->elementPattern) // (else what the lambda is made for alone, which the environment says)
        sub.elementArgs = element;
    }
    sub.constCopyCaptures = env.constCopies;
    nameOwnCaptures(sub, l, env);
    sub.pushTemplateParams(l->templateParams);
    if (element && l->body) // (Walker::typedAgain)
      sub.takeParams(l->params);
    else
    {
      for (Decl* p : l->params)
        sub.walkParam(static_cast<ParamDecl*>(p));
      sub.walkType(l->returnType, TypePlace{TypePlace::Type, "a function's result is a type", TypeRole::Result});
    }
    sub.returnFrames.push_back(nullptr);
    sub.walkStmt(l->body);
    sub.returnFrames.pop_back();
  }

  // The environment the lambda of type lambdaTy was written in (its enclosing walk's), or false when none is known
  // (Walker's walk of a lambda says for which one is).
  bool lambdaEnvOf(const Ty* lambdaTy, LambdaEnv& out)
  {
    std::lock_guard lock(lambdaEnvMutex);
    auto it = lambdaEnvs.find(lambdaTy);
    if (it == lambdaEnvs.end() || !it->second.tokens)
      return false;
    out = it->second.now();
    return true;
  }

  // The deduced return type of an auto-returning function template for one instantiation,
  // checking its body now if no call has yet.
  const Ty* deducedReturnOf(FunctionDecl* f, const Subst& subst)
  {
    if (!f->file || !f->file->tokens)
      return nullptr;
    ResolveStats scratch;
    Walker w(*this, scratch, LocalStack(f), *f->file->tokens, f->file->text);
    for (Decl* p = f; p; p = p->parent)
      for (Decl* tp : p->templateParams)
        w.locals.push(static_cast<TemplateParamDecl*>(tp)->name, tp);
    w.scope = lexicalScopeOf(f);
    if (f->name.parts.size() > 1)
      w.scope = w.semanticScopeFor(f, f->name);
    return w.instantiateFunction(f, subst, true);
  }

  // f's type under subst, with the result that its body gives where it is declared with `auto`: through the function's one instance,
  // whoever asks first, as a call's result is (returnTypeOfCall). For what reads the result, or names it in a message: declaredTypeOf
  // has `auto(...)` until a walk has reached the body, and the result's type from then on (dependentParameters).
  const Ty* settledFunctionType(FunctionDecl* f, const Subst* subst, int depth = 0)
  {
    const Ty* t = declaredTypeOf(f, subst, depth);
    if (!t || t->kind != TyKind::Function || !containsAuto(t->inner))
      return t;
    const Ty* r = deducedReturnOf(f, subst ? *subst : Subst{});
    return r && r->isKnown() && !containsAuto(r) ? types.functionLike(t, r, t->args) : t;
  }

  // d's type under subst as its name has it, a function's settled one with its const, `&` and noexcept (namedFunctionType): what `&d`
  // points to, and what a pointer's or a parameter's type chooses among the functions of a name by. Until 2026-12-24 such a function
  // had no type to be chosen by while its body was not walked: `i64 (*p)(i32) = &give;` of an `auto give(i32)` beside a give(f64)
  // was "`give` names several functions", by which file was walked first (spec
  // language/function_with_a_deduced_result_is_chosen_by_a_pointer_s_type_in_every_build).
  const Ty* namedType(Decl* d, const Subst* subst, int depth = 0)
  {
    const Ty* t = d->kind == NodeKind::FunctionDecl ? settledFunctionType(static_cast<FunctionDecl*>(d), subst, depth) : declaredTypeOf(d, subst, depth);
    return namedFunctionType(d, t, subst);
  }

  // What is computed while it lives, for a thread's last answers below to keep: how much deeper it nested
  // (cachedNestingFits), and whether every asker is given it (CachedEvaluation's conditions), at no step of its budget.
  struct AnswerNesting
  {
    AnswerNesting()
      : names(nameEvaluations), calls(constCalls()), levels(cachedLevels), outerNames(deepestNames), outerCalls(deepestCalls), outerLevels(deepestLevels),
        outerCut(cycleCutAt), trips(evaluationTrips), steps(constSteps())
    {
      deepestNames = names;
      deepestCalls = calls;
      deepestLevels = levels;
      cycleCutAt = INT_MAX;
    }
    ~AnswerNesting()
    {
      cycleCutAt = std::min(outerCut, cycleCutAt);
      deepestNames = std::max(outerNames, deepestNames);
      deepestCalls = std::max(outerCalls, deepestCalls);
      deepestLevels = std::max(outerLevels, deepestLevels);
    }
    AnswerNesting(const AnswerNesting&) = delete;
    AnswerNesting& operator=(const AnswerNesting&) = delete;

    Nesting needed() const { return {deepestNames - names, deepestCalls - calls, deepestLevels - levels}; }
    bool keepable() const { return evaluationTrips == trips && constSteps() == steps && cycleCutAt > levels; }

    int names, calls, levels, outerNames, outerCalls, outerLevels, outerCut;
    uint64_t trips, steps;
  };

  // A thread's last answers of constInstanceBody (direct-mapped), by the function and its arguments as given, and the types
  // of the body's parameters and result, which each run of it converts to (constRunCall): a run calls the same functions
  // over and over, and the instances' table is asked through a walk of its own. They hold for one generation of that table,
  // as claimInstance's do; none where what an answer reads is recorded.
  struct KnownInstanceBody
  {
    static constexpr size_t mostPairs = 4, mostParams = 6;
    struct Signature
    {
      const FunctionDecl* of = nullptr; // the declaration whose result's type returns is; none: the types are not known
      const Ty* returns = nullptr;
      const Ty* params[mostParams] = {};
      Nesting needed;
    };
    uint64_t generation = 0;
    const FunctionDecl* def = nullptr;
    size_t given = 0;
    Subst::Pair pairs[mostPairs] = {};
    FunctionDecl* body = nullptr;
    Nesting needed; // (of finding body)
    Signature signature;

    bool answers(const FunctionDecl* f, const Subst* subst) const
    {
      if (def != f || given != (subst ? subst->pairs.size() : 0) || generation != instanceGeneration.load(std::memory_order_acquire))
        return false;
      return !given || std::equal(pairs, pairs + given, subst->pairs.begin());
    }
  };
  // This thread's entry for def with subst, whatever it holds now; null: such an answer is not kept.
  static KnownInstanceBody* instanceBodyEntry(const FunctionDecl* def, const Subst* subst)
  {
    const size_t given = subst ? subst->pairs.size() : 0;
    if (recordingDependencies || given > KnownInstanceBody::mostPairs)
      return nullptr;
    constexpr int bits = 9;
    static thread_local std::unique_ptr<KnownInstanceBody[]> last;
    if (!last)
      last = std::make_unique<KnownInstanceBody[]>(size_t(1) << bits);
    uint64_t hash = uint64_t(reinterpret_cast<uintptr_t>(def)) * 0x9E3779B97F4A7C15ull;
    for (size_t i = 0; i < given; ++i)
      hash = (hash ^ hash >> 32 ^ uint64_t(reinterpret_cast<uintptr_t>(subst->pairs[i].type))) * 0x9E3779B97F4A7C15ull;
    return &last[hash >> (64 - bits)];
  }
  static KnownInstanceBody* knownInstanceBody(const FunctionDecl* def, const Subst* subst)
  {
    KnownInstanceBody* entry = instanceBodyEntry(def, subst);
    return entry && entry->answers(def, subst) ? entry : nullptr;
  }
  static void keepInstanceBody(const FunctionDecl* def, const Subst* subst, FunctionDecl* body, Nesting needed)
  {
    KnownInstanceBody* entry = instanceBodyEntry(def, subst);
    if (!entry)
      return;
    *entry = KnownInstanceBody();
    entry->generation = instanceGeneration.load(std::memory_order_acquire);
    entry->def = def;
    entry->given = subst ? subst->pairs.size() : 0;
    for (size_t i = 0; i < entry->given; ++i)
      entry->pairs[i] = subst->pairs[i];
    entry->body = body;
    entry->needed = needed;
  }

  // The body a constant evaluation runs for def (a function's definition) under subst: the copy
  // its instance's walk typed, made now or waited for, through the record the checker's instance
  // checks use, never def's own nodes, which its file's walk may not have reached yet (kpp's order
  // independence: a constant above the function, or in a file walked first) or may be writing on
  // another thread meanwhile. For a template's function (its own, or its class's) the instance's;
  // there a call with a type-dependent argument names what the instance's types choose (C++
  // [temp.dep.candidate]). For a plain function the one walk of it with no arguments, which an
  // `auto` function's return deduced before its file's walk shares. def itself when an argument is
  // not known, or this thread is walking the copy (a call in its own body): there the explicit
  // specialization for the arguments where one is that copy's, as it is written. Null where the
  // specialization for them has no body (only declared, or deleted): never the template's own.
  FunctionDecl* constInstanceBody(FunctionDecl* def, const Subst* subst)
  {
    if (!constDefinition(def) || !def->file || !def->file->tokens)
      return def;
    if (KnownInstanceBody* last = knownInstanceBody(def, subst); last && cachedNestingFits(last->needed))
    {
      ++instRequests;
      return last->body;
    }
    AnswerNesting nesting;
    Decl* cls = owningClassOf(def);
    Span<Decl*> classParams = cls ? effectiveParams(cls) : Span<Decl*>{};
    if (!subst && (!def->templateParams.empty() || !classParams.empty()))
      return def;
    Subst classSubst, own;
    for (Decl* p : classParams)
    {
      const Ty* t = subst->find(p);
      if (!t)
        return def;
      classSubst.pairs.push_back({p, t});
    }
    // An out-of-line member's own copy of its class's parameter list takes the class's arguments
    // in order, as the class's check has it (checkMemberBody).
    bool outOfLine = cls && def->parent != cls && def->templateParams.size() == cls->templateParams.size();
    for (size_t i = 0; i < def->templateParams.size(); ++i)
    {
      const Ty* t = outOfLine ? classSubst.find(cls->templateParams[i]) : subst->find(def->templateParams[i]);
      if (!t)
        return def;
      own.pairs.push_back({def->templateParams[i], t});
    }
    // (in a class that an instance's body declares, the instance's arguments besides, as the class's check has them: until
    // 2026-12-24 `requires { Num<total>::value; }` was false there, of a constant `total` of that body that T decides)
    if (instanceSubstOf(def))
      classSubst = withInstanceSubst(def, &classSubst);
    ResolveStats scratch;
    Walker w(*this, scratch, LocalStack(def), *def->file->tokens, def->file->text);
    for (Decl* p = def; p; p = p->parent)
      for (Decl* tp : p->templateParams)
        w.locals.push(static_cast<TemplateParamDecl*>(tp)->name, tp);
    w.scope = lexicalScopeOf(def);
    if (def->name.parts.size() > 1)
      w.scope = w.semanticScopeFor(def, def->name);
    InstanceRecord* record = nullptr;
    w.instantiateFunction(def, own, true, classSubst.empty() ? nullptr : &classSubst, nullptr, &record);
    if (!record || record->state.load(std::memory_order_acquire) != 2 || !record->body)
    {
      FunctionDecl* specialization = specializationRun(def, own, classSubst.empty() ? nullptr : &classSubst);
      return !specialization ? def : specialization->body ? specialization : nullptr;
    }
    if (nesting.keepable())
      keepInstanceBody(def, subst, record->body, nesting.needed());
    return record->body;
  }

  // The initializer a constant evaluation reads for v (a namespace-scope or static constant's
  // definition, a trait's static value, a data member's default) under subst (the arguments of the
  // class template it is a member of, or none): a copy of it as a walk of its own typed it, made now
  // or waited for, through the kind of record GlobalScope::instanceInitializer keeps for variable
  // templates; never v's own nodes, which its file's walk may not have reached yet or may be writing
  // on another thread (a constant of another file read the overload set's first function, an array's
  // bound 100 or 4 by the order the files were walked in). v->init itself when an argument is not
  // known, or this thread is typing the copy.
  Expr* constInitializerOf(VariableDecl* v, const Subst* subst)
  {
    if (!v->init)
      return nullptr;
    Scope* scope = lexicalScopeOf(v);
    if (v->name.parts.size() > 1)
    {
      ResolveStats scratch;
      if (v->file && v->file->tokens)
        scope = Walker(*this, scratch, LocalStack(v), *v->file->tokens, v->file->text).semanticScopeFor(v, v->name);
    }
    return constWalkedCopy(v, v->init, v->file, scope, v, subst);
  }

  // The copy of v's initializer in the instance of its template (or its class's) that subst makes, typed for record, which this
  // thread claimed for them: the one that constants and code generation (GlobalScope::instanceInitializer) both read, whichever
  // asks first.
  void typeInitializerCopy(VariableDecl* v, const Subst& args, InstanceRecord* record);
  // Its check there, once, as walkDecl checks a plain class's (Walker::checkInitialization), by a walk of a copy of its own of
  // source: v's initializer, or where that holds a lambda the typed copy, whose closures the check's keeps
  // (InstanceCopier::keepClosures). The record, which has the errors (instanceInitializerErrors); null where there is nothing to
  // check: an argument not known, a typedef's, an extern's.
  InstanceRecord* checkInitializer(VariableDecl* v, const Subst& args, Expr* source);
  // Checks the initializers that constant evaluations read (InitializerRead) and nothing has checked yet, on all threads, once the
  // walks and the emission are done: whether there were any, whose own evaluations may have read others.
  bool checkReadInitializers();
  // Checks one: the record that has the check, and what its errors belong to, the same record (checkInitializer) or, a default
  // argument's, the parameter of the declaration's copy (instanceDefaultErrors); null for none.
  std::pair<const InstanceRecord*, const void*> checkReadInitializer(const InitializerRead& read);
  // f's instance for args, as code generation asks for it: a copy typed once, by whoever asks first (GlobalScope::instanceBody).
  InstanceRecord* functionInstance(FunctionDecl* f, const TemplateArgs& args, const Ty* objectType);
  // Sets up w, a walk of the declarations in class template c's class (or in an enumeration of an instance), for the arguments
  // subst of an instance of it.
  void setUpDeclarationsWalk(Walker& w, Decl* c, const Subst& subst);
  // That walker at one part of c's declarations: its scope and the parameters around it. The mark of its locals before.
  size_t enterWrittenPart(Walker& w, const Ty* cls, Decl* c, const WrittenPart& part);
  // w set up for v's initializer in that instance: in v's scope, its template parameters and the loop variables of subst named,
  // `this` the instance's.
  void setUpInitializerWalk(Walker& w, VariableDecl* v, const ArgumentsOfCode& of);
  // w, made for it, types init, a copy of v's initializer that copier made (null: typed before), in that instance.
  void walkInitializerCopy(Walker& w, VariableDecl* v, const ArgumentsOfCode& of, Expr* init, const InstanceCopier* copier);

  // The default argument that a constant evaluation reads for p, a parameter of f as the call names f, where the definition's copy that
  // runs holds none of its own (it is written on a declaration apart from the body, or by another declaration of f: inheritedDefault),
  // under subst (the arguments of f's class and its own, or none): a copy of it as constInitializerOf has a constant's. Until 2026-12-23
  // it was the declaration's own node, which its file's walk may not have reached yet: in a compile server's build it named what the
  // walk before the edit had found, `i32 p = Data().a` the member of a Data that is no more, and the constant that calls f was none,
  // in that build and the ones after it (spec kpp/server_default_argument_written_apart_from_the_body_is_the_edit_s).
  Expr* constDefaultOf(FunctionDecl* f, ParamDecl* p, const Subst* subst)
  {
    return constWalkedCopy(p, p->defaultValue, f->file, lexicalScopeOf(p), f, subst);
  }

  // e (an expression of key's: a constant's initializer, an enumerator's value, a parameter's default argument) as constInitializerOf
  // has it: a copy typed by a walk of its own in scope, with the template parameters of paramsOf and
  // its parents, under subst; the record of key keeps it.
  Expr* constWalkedCopy(const Decl* key, Expr* e, const ParsedFile* file, Scope* scope, Decl* paramsOf, const Subst* subst)
  {
    if (!e || !file || !file->tokens)
      return e;
    Subst s;
    if (subst)
      for (const Subst::Pair& p : subst->pairs)
      {
        if (!p.type || !p.type->isKnown() || types.isDependent(p.type) || mentionsUnknown(p.type))
          return e;
        s.pairs.push_back(p);
      }
    bool producer;
    InstanceRecord* record = claimInstance(key, s, nullptr, producer);
    if (!producer)
    {
      if (!waitForInstance(record))
        return e; // (its own expression, while this thread types the copy)
      if (!record->forItsAsker)
        return record->init ? record->init : e;
      record = nullptr;
    }
    std::optional<RecordInto> into;
    if (record)
    {
      record->constant = true;
      into.emplace(&record->deps); // what typing the copy reads is its own
    }
    // Whoever asks first, a static_assert too: the copy is everyone's. (One typed as a static_assert measures, which leaves a class's size
    // to the code generator, had `u8 bytes[sizeof(Data)]` of the constant's lambda "an array without a length": spec
    // language/static_assert_on_a_constant_that_measures_a_class_in_its_lambda; and the code generator's own layouts, which it lends its
    // evaluations, are in no record: spec kpp/server_constant_that_measures_a_class_in_its_lambda_follows_an_edit.)
    KeptWalk kept;
    // (Its own count of nested signatures too: an enumerator that is named before it is declared, `F2 = F1 + F1, F1 = F0 + F0`, is typed
    // inside one. In a chain of seventeen the last was typed too deep: it had no type for anyone, and until 2026-12-29 such a chain was
    // "an evaluation of more than a million steps".)
    std::optional<SignaturesOfItsOwn> signatures;
    if (record && key->kind == NodeKind::EnumeratorDecl)
      signatures.emplace();
    if (key->kind == NodeKind::VariableDecl && !s.empty())
    {
      typeInitializerCopy(static_cast<VariableDecl*>(paramsOf), s, record);
      return record->init;
    }
    InstanceCopier copier(instanceArena());
    // With no arguments, the copy is the plain walk's expression: its lambdas are the types that
    // walk gives them (as a function's no-argument instance's are, runFunctionInstance), so that a
    // namespace-scope `auto` variable initialized by a lambda has its own closure type wherever it
    // is asked for (computeDeclaredType).
    copier.keepClosures = s.empty();
    // (in a class that an instance's body declares, the instance's arguments besides, as the walk of that body has them:
    // `struct S { T at = T(4); };`, until 2026-12-23 no constant)
    Subst around;
    if (instanceSubstOf(key))
      around = withInstanceSubst(key, &s);
    const Subst* active = around.empty() ? s.empty() ? nullptr : &s : &around;
    Expr* copy = copier.expression(e);
    noteSharedLocals(copier);
    if (record)
      record->init = copy;
    ResolveStats scratch;
    Walker w(*this, scratch, LocalStack(key), *file->tokens, file->text);
    for (Decl* p = paramsOf; p; p = p->parent)
      for (Decl* tp : p->templateParams)
        w.locals.push(static_cast<TemplateParamDecl*>(tp)->name, tp);
    pushEnclosingLocals(key, w.locals); // (a data member's of a class a function's body declares, an enumerator's there)
    w.localTypesKept = copier.keepClosures;
    w.originalVariables = &copier.originals;
    if (key->kind == NodeKind::EnumeratorDecl)
    {
      pushEnumeratorsBefore(static_cast<const EnumDecl*>(key->parent), key, w.locals);
      w.locals.enumeratorValuesOf = scope; // (`This` in a value: the class around, design.md 23c)
    }
    w.scope = scope;
    if (active)
      w.activeSubst = active;
    w.thisType = thisIn(TypeContext{w.scope, &w.locals, w.activeSubst});
    indexCopy(copier, copy, scope, active ? active : &s); // (the classes its lambdas declare: the copy's, as a function instance's are)
    const auto* parameter = key->kind == NodeKind::ParamDecl ? static_cast<const ParamDecl*>(key) : nullptr;
    if (parameter)
    {
      w.thisType = nullptr; // (a default argument has no object: walkParam)
      w.inDefaultArgument = true;
    }
    // An enumerator's value may be asked for by the match that its value names, which has the primary template there (matchSpecialization):
    // `enum Kind { Big = 0x1'0000'0000, B = Pick<Row<i32, 8>>::VALUE };` by the size in `struct Pick<Row<T, i32(sizeof(Kind))>>`, a size
    // that is not known either while B's value is found (sizeNotKnownYet). The copy says so for that asker alone. Until 2026-12-29 it was
    // everyone's, and which value B had depended on who asked first.
    std::optional<CachedEvaluation> evaluation;
    if (key->kind == NodeKind::EnumeratorDecl)
      evaluation.emplace();
    const uint64_t cut = matchesCut;
    const uint32_t asked = ownSizeAsked.times;
    w.walkExpr(copy);
    if (parameter && parameter->type)
      w.bindTemplateAddresses(copy, w.typeOf(parameter->type));
    if (!record)
      return copy;
    if (evaluation && (matchesCut != cut || ownSizeAsked.times != asked) && evaluation->cutFromOutside())
    {
      record->init = nullptr;
      record->forItsAsker = true;
    }
    else
      noteTypesGiven(record, std::move(w.typesGiven));
    markBuilt(record->state);
    return copy;
  }

