// GlobalScope::Impl, phase 1, indexing: part of the class's body, included in it in GlobalScopeImpl.hpp,
// its definitions in Indexer.cpp (resolver.cpp split, 2026-11-05, moved without a change).
  // ---------------- phase 1: indexing ----------------

  static uint32_t simpleName(const QualifiedName& name);

  // Symbol under which a (possibly operator) function is indexed, or UINT32_MAX.
  // The symbol a function is known by: its own name, the last part of `Class<T>::name`.
  uint32_t functionSymbol(const QualifiedName& name) const;

  // The out-of-line member function definitions indexing deferred (deferredFunctions), attached to
  // their classes (outOfLineMembers; out-of-line in a namespace: indexed there). finishIndex runs it,
  // and a compile server's build that adds such definitions (step 4). ownerless: those whose name's qualifier names no
  // class, enum or namespace, each with the scope it is written in (reportNoOwner).
  std::unordered_map<const FunctionDecl*, Scope*> outOfLineScope; // the class each out-of-line definition was attached to
  // The scope in which a function of a namespace is defined outside it, where its name has template arguments, which are looked
  // up there and not in the namespace ([basic.lookup.unqual] 7): `template<> i32 space::leaf<front>(i32) {...}` is of the
  // file's front, not of space's (which it was, silently, until 2026-12-23).
  std::unordered_map<const FunctionDecl*, Scope*> nameWrittenIn;
  void attachOutOfLine(std::vector<FunctionDecl*>& attached, std::vector<std::pair<FunctionDecl*, Scope*>>& ownerless);
  // d, a definition outside its class or namespace, is code of scope: the classes and enums declared in it see its names.
  void attachLocalTypes(Decl* d, Scope* scope);
  // The out-of-line definition d of name, a member of nothing that context sees: an error, as in C++ ([dcl.meaning] 1).
  void reportNoOwner(const Decl* d, const QualifiedName& name, Scope* context);
  // The definition d, written in context, of a member of the namespace, class or enumeration `of` by its qualified name: an
  // error where context's namespace is not around `of` ([namespace.memdef] 2, [class.mfct.non-inline] 1).
  void checkDefinedAround(Decl* d, const QualifiedName& name, const Scope* context, const Scope* of);
  // The namespace that s is, or is in: of a file's or an audience's private names in a namespace that namespace.
  static const Scope* namespaceAround(const Scope* s);
  // Whether name, declared in scope s, is the global namespace's by its `::`, `void ::f() {...}`, and s is in another one.
  bool namesTheGlobal(const QualifiedName& name, const Scope* s) const { return name.global && name.parts.size() == 1 && namespaceAround(s) != &root; }
  // Whether explicit specialization f of a member of the class cls specializes a member template of cls
  // (FunctionDecl::ofMemberTemplate), not cls's own member for the instance that its qualifier names.
  bool specializesMemberTemplate(const FunctionDecl* f, const Decl* cls) const;
  // The members of the partial specialization that gives the instance which explicit specialization d of a member (`template<>
  // int Box<int*>::size()`, a function or a static data member) names, where the names alone found the template's own members cls.
  Scope* partialSpecializationMembers(Decl* d, const QualifiedName& name, Scope* cls);
  // The template parameters of an out-of-line member definition that stand for its classes' (`template <typename B> usize
  // A<B>::f()`'s B; `template <class T> template <class U> void Outer<T>::Inner<U>::f()`'s T and U, but not a member
  // template's own): the class scope each stands for, whose members hide it in the definition ([temp.local] 7;
  // lookupUnqualified). noteOutOfLineParams records those of definition d of a member of class scope cls, outermost first.
  std::unordered_map<const Decl*, Scope*> outOfLineParamClass;
  // The headers of functions and static data members defined outside their class templates that name a parameter otherwise
  // than the template does (`template<typename U> i32 Box<U>::size() const` for `template<typename T> struct Box`), each by
  // its first parameter, which an instance's copy of the function shares: in the definition only the header's names are the
  // parameters' (lookupUnqualified). And whether a member class is so defined.
  std::unordered_set<const Decl*> renamedHeaders;
  bool anyHeaderParams = false;
  static bool sameNames(Span<Decl*> header, Span<Decl*> params);
  void noteOutOfLineParams(const Decl* d, Scope* cls);

  // The name a declaration a false `when` dropped declares in its scope (design.md 19), or none.
  uint32_t absentName(const Decl* d);

  void indexDecls(Span<Decl*> decls, Scope* scope);

  void indexDecl(Decl* d, Scope* scope);

  // `class Cache* getCache();` (ParsedFile::elaboratedNames): where the lookup where it is written finds no class of the
  // name, the class it declares, in the namespace around the declaration ([basic.scope.pdecl] 7): a declaration only, so
  // an opaque class unless the program defines it. finishIndex, once every name is indexed.
  void declareElaborated(ParsedFile& file, ParsedFile::ElaboratedName& e);

  // Classes and enums declared in a function body get their scopes as nested ones do, but their
  // names stay out of the enclosing scope: the function's locals carry them (declareLocal). The
  // scope's parent is the function's, its class for a member function (finishIndex moves an
  // out-of-line member's ones under its class).
  // The aliases and typedefs of a function body in scope at token `at` (`using nl = Limits<T1>;`
  // before `nl::min()`): those declared before it in the blocks around it, in declaration order,
  // so that an inner one comes later and hides an outer one of its name.
  // What a block-scope `using Graphics::Architecture;` brings in: the declaration it names, unless
  // that is a function (whose overloads the using-declaration would take together).
  Decl* localUsingTarget(UsingNameDecl* u, Scope* scope, const LocalStack* locals);

  // `using Enum::True;` in a class or namespace: the enumerator it names, which the name means as
  // that enumerator's value (a constant, never an object); null for any other using-declaration.
  Decl* usingEnumerator(Decl* d, int depth);

  // Those visible at token `at` in the body of the lambda whose closure is context (the code
  // generator types a lambda's body from its closure): a body's declarations belong to the function
  // around the lambda, whose statements do not reach into it.
  void collectLambdaBodyAliases(Decl* context, uint32_t at, LocalStack& out);
  // What the token `at`, in the header or the body of the lambda l, sees of l's own head: the template parameters before it,
  // and in the body the init-captures and parameters, all of them where variables are asked for, else those that hide something
  // (pushNamesOf).
  static void pushLambdaNames(const LambdaExpr* l, uint32_t at, LocalStack& out, bool variables = false);

  // Those visible at token `at` in the body of a lambda in f's constructor initializers (`Built() : value([] { struct Box
  // {...}; Box box; ... }()) {}`): the declarations before it there, which the body of f does not hold. Nothing for an `at`
  // anywhere else (false). variables: the lambda's own too, its parameters among them.
  bool collectInitializerLambdaAliases(FunctionDecl* f, uint32_t at, LocalStack& out, uint32_t element = 0, bool variables = false);
  // The outermost lambda in constructor f's initializers that the token `at` is in, or null.
  static LambdaExpr* initializerLambdaAround(FunctionDecl* f, uint32_t at);

  // `using enum UndoActionDescription::Type;` in a block: the enumeration's enumerators, as locals
  // of the block (C++20's using-enum-declaration).
  void pushLocalUsingEnum(UsingNameDecl* u, Scope* scope, LocalStack& locals);

  // element: the mark of the `for constexpr` element's copy of a body the name is in (elementMarkAround), whose
  // declarations are the ones visible there, not the loop's own body's. A `using namespace Verse;` before it is one too, an
  // item that lookups try (LocalStack::usingDirective), as the walk has it: until 2026-12-02 code generation typed
  // `Vst::Ptr<i32, true>::made` after it without it, an instance's static member as one object shared by every instance,
  // silently (spec language/using_directive_in_a_body_names_a_class_template_qualifier).
  // variables: the variables a block or a statement's head declares before `at` too (pushEnclosingLocals). Without them, those
  // that hide what a block around them declares: `enum { Count = 9 }; if (large) { constexpr i32 Count = 7; ... }` has the
  // constant there. (Until 2026-12-24 a head's were not among them: `if (constexpr i32 Count = 7) { struct Own { i32 get() const {
  // return Count; } }; ... }` read the program's Count, silently.)
  // The variables of the `for constexpr`s around `at` are among them always: until 2026-12-24 `X x;` in `for constexpr (typename
  // X : types<i8, i32>)` was of the program's X where there is one, silently, and `sizeof(x)` an error where there is none.
  void collectVisibleLocalAliases(Stmt* s, uint32_t at, LocalStack& out, int depth = 0, uint32_t element = 0, bool variables = false);
  // The locals that a walk of d on its own sees, d a declaration in a function's body (a member of a class or an enumeration
  // declared there, at any depth: a member function's body, a data member's default initializer, an enumerator's value), as
  // the walk of that body saw them: each function around d, outermost first, with its parameters and what its body declares
  // before d (its variables, aliases, classes, enumerations, using-declarations and -directives), then a frame of each class
  // declared there around d, and of d itself when it is one (LocalStack::ClassFrame: the class's members come before those
  // locals). Nothing for a declaration outside every function's body. Until 2026-12-14 such a walk saw none of them (the evaluator's copy of a local class's
  // member function, of its data member's initializer or of a local enumerator's value, an instance's copy of a member function
  // of a function template's local class), and a name of the function's local enumeration, class or constant was the program's
  // of that name where there was one, silently.
  void pushEnclosingLocals(const Decl* d, LocalStack& out);
  // The enumerators of e before `until`, on out: in a function's body each hides a local of its name around e from its own
  // definition on ([basic.scope.pdecl] 3). Until 2026-12-23 the local was found first: with `constexpr i32 first = 70;` in the
  // block around, `enum { first = 1, second = first + 1 };` made second 71, silently (spec
  // language/enumerator_of_a_functions_enumeration_hides_a_local_around_it).
  static void pushEnumeratorsBefore(const EnumDecl* e, const Decl* until, LocalStack& out);
  // What the text of d, an alias or a member of a class or an enumeration, is looked up with beside the scope it stands in
  // (lexicalScopeOf): d's file and, in a class that a function's body declares, the template parameters around d and the
  // function's locals (pushEnclosingLocals). Until 2026-12-23 an alias had its file alone: `Own::stride` in an enumerator of a
  // function template's `struct Inner { typedef Dest Own; ... };` was no constant, Dest being the function's parameter.
  LocalStack namesAround(Decl* d);
  // The template parameters that an instance binds, on names, what stands around its code (namesAround): the code's own ones,
  // which hide what is around it. A parameter that names holds already stays in its place, where what a block, a class or a
  // lambda between it and the code declares hides it. Until 2026-12-25 each was put over all the names: in a constant the n of
  // `for constexpr (i64 n : {5, 6}) { struct Own { enum { n = 3 }; static constexpr i32 at() { return size(n); } }; ... }` was
  // the loop's variable in Own's function, silently (spec kpp/what_hides_the_variable_of_a_for_constexpr_hides_it_in_a_constant_too).
  static void pushInstanceParams(LocalStack& names, const Subst& instance);
  // What block-scope declaration d names for the statements after it, as the walk has it (Walker::declareLocal): an alias
  // or typedef, a local class or enumeration, the enumerators of a plain enumeration and of a `using enum`, the declaration a
  // using-declaration names (but a function's), a using-directive. Nothing for any other declaration: a variable is a local of
  // the walk or the evaluation itself. (Until 2026-12-24 a plain enumeration's were not: in a function template with `enum {
  // Count = 7 };`, a member function of a class beside it read the program's Count, silently, or was refused where there is none;
  // spec classes/local_class_names_the_enumerators_beside_it_in_a_template.)
  void pushVisibleLocalAlias(Decl* d, LocalStack& out);
  // The names of d, a variable or a parameter: all of them where variables are asked for, else those that hide what out has
  // under them of the blocks around it, for whoever asks for the types and constants of a body without its variables
  // (collectVisibleLocalAliases), which finds that otherwise.
  static void pushNamesOf(Decl* d, LocalStack& out, bool variables);
  // Whether one of those names hides one that around has.
  static bool hidesAName(Decl* d, const LocalStack& around);
  // The mark of the element's copy of a `for constexpr` body that d is in (Decl::elementMark of d or the declarations
  // around it, a member function of a class declared there too), 0 for none.
  static uint32_t elementMarkAround(const Decl* d);

  void indexLocalTypes(Stmt* s, Scope* scope, FunctionDecl* f, std::unordered_map<uint32_t, std::vector<ClassDecl*>>* forward = nullptr);
  // f->elementBodies: a copy of a `for constexpr` body for each of its elements, if it declares what each element has its
  // own of; its local classes and enums given scopes of their own under scope, and the arguments around the loop (around)
  // with the variable bound to their element, as the classes of an instance's body have that instance's.
  void copyElementBodies(ForConstexprStmt* f, const std::vector<const Ty*>& elements, const Subst* around, Scope* scope, FunctionDecl* function);
  static bool declaresOfEachElement(Stmt* body);
  // The mark of what the body for the element at index declares (Decl::elementMark), in a loop of the mark around (0, or that
  // of the element whose body the loop is in): its position in the loop and in those around, the same in every run.
  static uint32_t elementMarkOf(uint32_t around, size_t index);
  // f->elementBodies as other threads see them: all, or none yet. One that walks a member function of a class of the loop's
  // body looks for the class among the statements around it (collectVisibleLocalAliases) while their walk makes the bodies.
  static void setElementBodies(ForConstexprStmt* f, Span<Stmt*> bodies);
  static Span<Stmt*> elementBodiesOf(ForConstexprStmt* f);

  // Calls body with each lambda in n, an expression or a type (its arguments, its bound), not looking into the bodies of the
  // lambdas themselves (local types in a lambda's body are indexed with the body: GraphicsInterfaceDX11::logDeviceInfo's
  // createDriverDescription declares an unnamed union). Until 2026-12-24 not those in a `new`, a `delete`, a fold, a capture, a
  // lambda's default argument, a template argument or an operand of sizeof, noexcept or decltype: a class declared in the body
  // of one was the program's of its name, silently, or only declared where there is none.
  template<typename F>
  static void forEachLambda(Node* n, F&& body, int depth = 0)
  {
    if (!n || depth > 64)
      return;
    auto inner = [&](Node* e) { forEachLambda(e, body, depth + 1); };
    // (of a lambda, a function type, a requires-expression)
    auto parameters = [&](Span<Decl*> params)
    {
      for (Decl* p : params)
        if (p && p->kind == NodeKind::ParamDecl)
        {
          inner(static_cast<ParamDecl*>(p)->type);
          inner(static_cast<ParamDecl*>(p)->defaultValue);
        }
        else if (p && p->kind == NodeKind::TemplateParamDecl)
        {
          inner(static_cast<TemplateParamDecl*>(p)->valueType);
          inner(static_cast<TemplateParamDecl*>(p)->defaultArg);
        }
    };
    auto each = [&](Span<Expr*> list)
    {
      for (Expr* e : list)
        inner(e);
    };
    auto partsOf = [&](const QualifiedName& name)
    {
      inner(name.typeQualifier); // (`decltype([] { ... }())::value`)
      for (const NamePart& part : name.parts)
      {
        for (Node* a : part.templateArgs)
          inner(a);
        inner(part.convType);
      }
    };
    switch (n->kind)
    {
      case NodeKind::LambdaExpr:
      {
        auto* l = static_cast<LambdaExpr*>(n);
        body(l);
        for (const LambdaCapture& c : l->captures)
          inner(c.init);
        parameters(l->templateParams);
        parameters(l->params);
        inner(l->requiresClause);
        inner(l->returnType);
        inner(l->noexceptCondition);
        break;
      }
      case NodeKind::NameExpr: partsOf(static_cast<NameExpr*>(n)->name); break;
      case NodeKind::CallExpr: forEachLambda(static_cast<CallExpr*>(n)->callee, body, depth + 1); each(static_cast<CallExpr*>(n)->args); break;
      case NodeKind::MemberExpr:
        inner(static_cast<MemberExpr*>(n)->base);
        partsOf(static_cast<MemberExpr*>(n)->member);
        break;
      case NodeKind::IndexExpr: forEachLambda(static_cast<IndexExpr*>(n)->base, body, depth + 1); each(static_cast<IndexExpr*>(n)->args); break;
      case NodeKind::UnaryExpr: forEachLambda(static_cast<UnaryExpr*>(n)->operand, body, depth + 1); break;
      case NodeKind::BinaryExpr:
        forEachLambda(static_cast<BinaryExpr*>(n)->lhs, body, depth + 1);
        forEachLambda(static_cast<BinaryExpr*>(n)->rhs, body, depth + 1);
        break;
      case NodeKind::ConditionalExpr:
        forEachLambda(static_cast<ConditionalExpr*>(n)->cond, body, depth + 1);
        forEachLambda(static_cast<ConditionalExpr*>(n)->then, body, depth + 1);
        forEachLambda(static_cast<ConditionalExpr*>(n)->else_, body, depth + 1);
        break;
      case NodeKind::CastExpr: inner(static_cast<CastExpr*>(n)->type); inner(static_cast<CastExpr*>(n)->operand); break;
      case NodeKind::NamedCastExpr: inner(static_cast<NamedCastExpr*>(n)->type); inner(static_cast<NamedCastExpr*>(n)->operand); break;
      case NodeKind::FunctionalCastExpr: inner(static_cast<FunctionalCastExpr*>(n)->type); each(static_cast<FunctionalCastExpr*>(n)->args); break;
      case NodeKind::NewExpr:
        inner(static_cast<NewExpr*>(n)->type);
        each(static_cast<NewExpr*>(n)->placement);
        each(static_cast<NewExpr*>(n)->args);
        break;
      case NodeKind::DeleteExpr: inner(static_cast<DeleteExpr*>(n)->operand); break;
      case NodeKind::FoldExpr: inner(static_cast<FoldExpr*>(n)->lhs); inner(static_cast<FoldExpr*>(n)->rhs); break;
      case NodeKind::SizeofExpr: inner(static_cast<SizeofExpr*>(n)->type); inner(static_cast<SizeofExpr*>(n)->operand); break;
      case NodeKind::NoexceptExpr: inner(static_cast<NoexceptExpr*>(n)->operand); break;
      case NodeKind::TypeidExpr: inner(static_cast<TypeidExpr*>(n)->operand); break;
      case NodeKind::RequiresExpr:
        parameters(static_cast<RequiresExpr*>(n)->params);
        each(static_cast<RequiresExpr*>(n)->requirements);
        for (Span<Type*> types : {static_cast<RequiresExpr*>(n)->typeRequirements, static_cast<RequiresExpr*>(n)->resultConstraints})
          for (Type* t : types)
            inner(t);
        each(static_cast<RequiresExpr*>(n)->nested);
        break;
      case NodeKind::NamedType: partsOf(static_cast<NamedType*>(n)->name); break;
      case NodeKind::ArrayType:
        inner(static_cast<ArrayType*>(n)->element);
        inner(static_cast<ArrayType*>(n)->size);
        inner(static_cast<ArrayType*>(n)->asIndex);
        break;
      case NodeKind::FunctionType:
        inner(static_cast<FunctionType*>(n)->result);
        parameters(static_cast<FunctionType*>(n)->params);
        inner(static_cast<FunctionType*>(n)->asCall);
        inner(static_cast<FunctionType*>(n)->noexceptCondition);
        break;
      case NodeKind::MemberPointerType:
        inner(static_cast<MemberPointerType*>(n)->classType);
        inner(static_cast<MemberPointerType*>(n)->pointee);
        break;
      case NodeKind::AutoType: inner(static_cast<AutoType*>(n)->constraint); break;
      case NodeKind::PointerType: inner(static_cast<PointerType*>(n)->pointee); break;
      case NodeKind::LRefType: inner(static_cast<LRefType*>(n)->referenced); break;
      case NodeKind::RRefType: inner(static_cast<RRefType*>(n)->referenced); break;
      case NodeKind::ConstType: inner(static_cast<ConstType*>(n)->inner); break;
      case NodeKind::PackType: inner(static_cast<PackType*>(n)->pattern); break;
      case NodeKind::DecltypeType: inner(static_cast<DecltypeType*>(n)->expr); break;
      case NodeKind::BraceInitExpr: each(static_cast<BraceInitExpr*>(n)->args); break;
      case NodeKind::ParenExpr: forEachLambda(static_cast<ParenExpr*>(n)->inner, body, depth + 1); break;
      case NodeKind::ThrowExpr: forEachLambda(static_cast<ThrowExpr*>(n)->operand, body, depth + 1); break;
      default: break;
    }
  }

  // The scope of a class or enum defined in a function body, its members indexed in it.
  Scope* indexLocalType(Decl* d, Scope* scope);
  // The local classes and enumerations of the lambdas written outside any function in e (LambdaExpr::ownFunction). e an
  // instantiation's copy (of a class template's member default, a variable template's initializer) under instance: their
  // functions are that instantiation's own (ATTR_InstanceCopy), whose arguments their classes have (instanceSubstOf).
  void indexLambdaBodies(Node* e, Scope* scope, const Subst* instance = nullptr);
  // f's local classes and enumerations: its body's (indexLocalTypes), its constructor initializers' lambdas', which are
  // f's too, and those of the lambdas in its default arguments, each its own function's.
  void indexFunctionLocalTypes(FunctionDecl* f, Scope* scope);
  // The local classes and enumerations of l, a copy of a generic lambda for one instance of its call operator (LambdaExpr::
  // bodyFunction): that instance's own, told apart by its arguments' mark, which they see (instanceSubstOf). scope: the one
  // the lambda is written in.
  void indexLambdaInstance(LambdaExpr* l, Scope* scope, const Subst& args);

