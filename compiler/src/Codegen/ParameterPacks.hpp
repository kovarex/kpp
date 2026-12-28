// struct Emitter's members: parameter packs: the declarations, part of the struct's body, included
// in it in Codegen/Emitter.hpp; the definitions in ParameterPacks.cpp (codegen.cpp split, stage 2,
// 2026-11-05, moved without a change).
    // --- parameter packs ---

    // The pack parameter an expression refers to (the first one found), or null.
    Decl* packIn(Node* n, int depth = 0);
    // Every pack parameter an expression refers to, in order, each once: `a * 10 + b` of `A... a`
    // and `B... b` expands both together, element i of each.
    void packsIn(Node* n, std::vector<Decl*>& out, int depth = 0);

    // The template parameter packs a pack parameter's declared type names, in order: `Args&&... args`
    // names Args; `auto PrototypeT::*... members` names PrototypeT and the pack invented for the
    // `auto`. An expansion binds each of them to its i-th element together.
    std::vector<Decl*> templatePacksOf(Decl* param);
    // The function parameter packs, and init-captures', that an init-capture pack's pattern names outside an expansion in it.
    std::vector<Decl*> parameterPacksNamedIn(Node* pattern);

    static void collectPacks(const Ty* t, std::vector<Decl*>& packs, int depth);

    // The element types each pack named by param's type is bound to in the instantiation being
    // emitted, all of `count` elements; unsupported when one is not bound to such a pack.
    std::vector<const Ty*> boundPacks(const std::vector<Decl*>& packs, size_t count, Node* at);

    // Runs body(i) for each element of the pack that `pattern` expands over, with the pack
    // parameter bound to that element and the function body re-typed for it.
    // Runs body on an expression, or, for a pack expansion `args...` of exactly one element, on its
    // pattern with that element bound (a scalar member initialised with `forward<Args>(args)...`).
    template<typename F>
    void withSingleElement(Expr* e, Node* at, F&& body)
    {
      if (!isPackExpansion(e))
      {
        body(e);
        return;
      }
      Expr* pattern = static_cast<UnaryExpr*>(e)->operand;
      if (packElementCount(pattern, at) != 1)
        unsupported(at, "a pack of " + std::to_string(packElementCount(pattern, at)) + " elements where one value is expected");
      forEachPackElement(pattern, at, [&](size_t) { body(pattern); });
    }

    // How many values arguments stand for once their pack expansions are expanded.
    size_t expandedCount(Span<Expr*> args, Node* at);

    // Retypes the body being emitted for args (a pack bound to one element, or the instance's own
    // arguments again): the function's copy (currentFunction), or what is retyped instead of it (retyped).
    // path: a `for constexpr`'s or a pack expansion's statement path (statementPath, elementPath), the rest of a
    // function's body left as it is typed.
    void retypeForElement(const TemplateArgs& args, bool packElement = false, const std::vector<Stmt*>* path = nullptr);
    // Whether that is the function's body, whose statements a path names.
    bool retypesFunction() const { return !retyped.lambda && !retyped.outsideFunction && currentFunction && currentFunction->body; }

    // While it lives, the code emitted is an initializer's or a default argument's: no part of the function that uses it (a
    // constructor, one that makes an object or leaves out an argument; none for a global built at startup), nor typed for an
    // element of an expansion that the use is written in. What it types again per element is a copy of its own
    // (nodesOfInitializer, parametersOfDefault). Until 2026-12-22 an expansion in `i32 total = (0 + ... + pick(Ts(1)));`, a data
    // member of Row<Ts...>, retyped the function that made a Row, whose calls were then unresolved or another function's, and
    // called one element's pick for all of them, silently.
    struct OwnNodes
    {
      explicit OwnNodes(Emitter& e)
        : retyped(e.retyped), element(e.elementInEffect), path(e.elementPathInEffect), typing(e.elementTyping), retypes(e.wholeRetypes)
      {
        e.retyped = {};
        e.retyped.outsideFunction = true;
        e.elementInEffect = nullptr;
        e.elementPathInEffect = nullptr;
        e.elementTyping = {};
      }

      Restore<Retyped> retyped;
      Restore<const TemplateArgs*> element;
      Restore<const std::vector<Stmt*>*> path;
      Restore<ElementTyping> typing;
      Restore<uint64_t> retypes; // (the function that uses it was not retyped)
    };
    // Whether emitting code (an initializer, a default argument, a lambda's body) under args types it again per element: it
    // expands a pack that args bind, or has a `for constexpr`.
    bool retypedPerElement(Node* code, const TemplateArgs& args);
    // What init is emitted from, v's initializer for args as every thread reads it, while an OwnNodes lives: a copy of its own
    // where it is typed again per element, else init.
    Expr* nodesOfInitializer(VariableDecl* v, Expr* init, const TemplateArgs& args);
    // The parameters of f, the function called or its instance for args and classTy, whose default argument i is emitted: those
    // of a copy of its own where that is typed again per element, else f's.
    Span<Decl*> parametersOfDefault(FunctionDecl* f, size_t i, const TemplateArgs& args, const Ty* classTy);
    // The same of l, the lambda of type t (a generic one's instance's copy), whose closure was made for args.
    Span<Decl*> parametersOfDefault(LambdaExpr* l, const Ty* t, size_t i, const TemplateArgs& args);

    // While it lives, the code emitted is a default argument of one of params, under the arguments of the function called: it
    // names them in unevaluated operands alone ([dcl.fct.default] 9), a pack too, `(0 + ... + i32(sizeof(values)))`, whose
    // elements have their types here, and no place.
    struct UnevaluatedPacks
    {
      UnevaluatedPacks(Emitter& e, Span<Decl*> params) : e(e)
      {
        for (Decl* d : params)
          if (d && d->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(d)->isPack)
            if (const Ty* pack = e.declType(d); pack && pack->kind == TyKind::Pack)
            {
              auto found = e.packLocals.find(d); // (a call of the function in its own body, which has them)
              outer.push_back({d, found != e.packLocals.end() ? std::optional(std::move(found->second)) : std::nullopt});
              std::vector<Local>& elements = e.packLocals[d];
              elements.clear();
              for (const Ty* element : pack->args)
                elements.push_back({std::string(), element, false});
            }
      }
      ~UnevaluatedPacks()
      {
        for (auto& [d, elements] : outer)
          if (elements)
            e.packLocals[d] = std::move(*elements);
          else
            e.packLocals.erase(d);
      }
      UnevaluatedPacks(const UnevaluatedPacks&) = delete;
      UnevaluatedPacks& operator=(const UnevaluatedPacks&) = delete;

      Emitter& e;
      std::vector<std::pair<Decl*, std::optional<std::vector<Local>>>> outer;
    };

    // The statements a pack expansion's elements retype instead of the whole function (retypeForElement's path): from
    // the body down to the statement being emitted (requestingStatement), which holds the pattern, walked whole, and
    // beside them the declarations; an expansion of n elements retyped the function n + 1 times, as a `for constexpr`
    // did until 2026-11-17. Inside another expansion's pattern, that one's path (elementPathInEffect), so that this
    // one's retyping back leaves nothing typed for an element that the outer one's does not type back. Empty, the
    // whole function as before, where the statement is none of the function's body (a constructor's initializers, a
    // lambda's body, a generic lambda's private copy).
    std::vector<Stmt*> elementPath()
    {
      if (elementPathInEffect)
        return *elementPathInEffect;
      std::vector<Stmt*> path;
      if (retypesFunction() && requestingStatement && !statementPath(currentFunction->body, static_cast<Stmt*>(requestingStatement), path))
        path.clear();
      return path;
    }

    // Runs body on each value arguments stand for: an expression as it is, a pack expansion's
    // pattern once per element, the element bound.
    template<typename F>
    void forEachExpanded(Span<Expr*> args, Node* at, F&& body)
    {
      for (Expr* a : args)
        if (isPackExpansion(a))
        {
          Expr* pattern = static_cast<UnaryExpr*>(a)->operand;
          forEachPackElement(pattern, at, [&](size_t) { body(pattern); });
        }
        else
          body(a);
    }

    size_t packElementCount(Expr* pattern, Node* at);

    // What the instantiation binds a template parameter pack to (typePackIn found it bound).
    const Ty* boundPack(Decl* pack);

    // The arguments in effect around an expansion for element i of the packs that it expands.
    static TemplateArgs argsOfElement(const TemplateArgs& around, const std::vector<Decl*>& packs, size_t i, const Node* pattern)
    {
      TemplateArgs args = around;
      if (around.elementPattern)
        args.patternsAround.push_back({around.elementPattern, around.elementPacks, around.elementIndex});
      args.elementPacks = packs;
      args.elementIndex = uint32_t(i);
      args.elementPattern = pattern;
      return args;
    }

    // (reversed: the last element first, for a fold of assignments, whose right operands are evaluated first)
    template<typename F>
    void forEachPackElement(Expr* pattern, Node* at, F&& body, bool reversed = false)
    {
      Decl* param = packIn(pattern);
      if (!param && currentArgs)
        if (Decl* pack = typePackIn(pattern))
        {
          // `values[I]...` over a template parameter pack (`int... I` of the index-sequence idiom):
          // the pattern once per element, with I bound to that element.
          forEachTypePackElement(pack, body, pattern, reversed);
          return;
        }
      if (!param)
        unsupported(at, "a pack expansion that does not name a parameter pack");
      // Every parameter pack the pattern names expands with it, element i of each together
      // (`(a * 10 + b) + ...`): of one length, as C++ requires ([temp.variadic] 7).
      std::vector<Decl*> params;
      packsIn(pattern, params);
      std::vector<Decl*> packs;
      for (Decl* p : params)
        for (Decl* tp : templatePacksOf(p))
          if (std::find(packs.begin(), packs.end(), tp) == packs.end())
            packs.push_back(tp);
      if (packs.empty() || !currentArgs)
        unsupported(at, "a pack expansion outside an instantiation");
      size_t count = packLocals[param].size();
      for (Decl* p : params)
        if (packLocals[p].size() != count)
          unsupported(at, "a pack expansion over parameter packs of different lengths");
      boundPacks(packs, count, at); // (each as long as the parameter pack)
      // A template parameter pack the pattern names beside them (`args * Is`, the index-sequence idiom):
      // element i of it too. Until 2026-11-09 "a template parameter whose value is not known here".
      addNamedPacks(pattern, packs, count);
      TemplateArgs original = *currentArgs;
      // Inside another expansion's pattern (`sumAll(args, args...)...`): its element's bindings and
      // typing again when this one is done, for the rest of that pattern.
      const TemplateArgs* outer = elementInEffect;
      std::vector<std::pair<Decl*, Local>> outerLocals;
      for (Decl* p : params)
        if (auto l = locals.find(p); l != locals.end())
          outerLocals.push_back({p, l->second});
      std::vector<Stmt*> path = elementPath();
      const std::vector<Stmt*>* outerPath = elementPathInEffect;
      uint64_t wholeBefore = wholeRetypes;
      for (size_t n = 0; n < count; ++n)
      {
        size_t i = reversed ? count - 1 - n : n;
        // The pattern's mentions of the packs name element i; the rest of the body keeps them whole,
        // and so does an expansion inside the pattern (elementPattern).
        TemplateArgs elementArgs = argsOfElement(original, packs, i, pattern);
        ElementRewrites rewrites;
        Restore rewritesRestore(elementRewrites);
        elementRewrites = &rewrites;
        retypeForElement(elementArgs, true, &path);
        elementInEffect = &elementArgs;
        elementPathInEffect = &path;
        for (Decl* p : params)
          locals[p] = packLocals[p][i];
        {
          // The element's arguments in effect: a constant in the pattern (`g(args * sizeof(Args))...`) is the element's. Until
          // 2026-12-22 only where the pattern names another pack beside: `sizeof(Args)` of the packs whole was an error, and
          // in the pattern of an expansion that has its arguments in effect (`f<Is>(args, g(sizeof(Args))...)...`) that one's
          // element's, silently.
          ArgsScope scope(*this, &elementArgs);
          Restore typingRestore(elementTyping);
          elementTyping = {&elementArgs, true, &path};
          body(i);
        }
        elementInEffect = outer;
        elementPathInEffect = outerPath;
      }
      for (Decl* p : params)
        locals.erase(p);
      for (auto& [p, l] : outerLocals)
        locals[p] = l;
      if (wholeRetypes != wholeBefore)
        path.clear(); // (the pattern retyped the whole function, a lambda's expansion in it: all of it back)
      if (outer)
        retypeForElement(*outer, true, &path);
      else
        retypeForElement(original, false, &path);
    }

    // Runs body with element k of the packs args name bound, as forEachPackElement's pass k: the
    // function retyped for that element, a parameter pack's mentions naming its element k. For a
    // pack expansion whose pattern is no expression: `Leaf<A>(a)...` initializing the base of
    // element k. Arguments that name no pack run as they are.
    template<typename F>
    void withPackElement(Span<Expr*> args, size_t k, Node* at, F&& body)
    {
      std::vector<Decl*> params;
      for (Expr* a : args)
        packsIn(a, params);
      Decl* typePack = nullptr;
      for (Expr* a : args)
        if (!typePack && params.empty() && currentArgs)
          typePack = typePackIn(a);
      if (params.empty() && !typePack)
      {
        body();
        return;
      }
      if (!currentArgs)
        unsupported(at, "a pack expansion outside an instantiation");
      TemplateArgs original = *currentArgs;
      TemplateArgs elementArgs = argsOfElement(original, {}, k, args[0]);
      if (typePack)
      {
        // `Leaf<A>(A())...`: the type pack's element k, its arguments in effect (forEachTypePackElement).
        elementArgs.elementPacks = {typePack};
        {
          ElementRewrites rewrites;
          Restore rewritesRestore(elementRewrites);
          elementRewrites = &rewrites;
          retypeForElement(elementArgs, true);
          ArgsScope scope(*this, &elementArgs);
          Restore typingRestore(elementTyping);
          elementTyping = {&elementArgs, true, nullptr};
          body();
        }
        retypeForElement(original);
        return;
      }
      std::vector<Decl*> packs;
      for (Decl* p : params)
        for (Decl* tp : templatePacksOf(p))
          if (std::find(packs.begin(), packs.end(), tp) == packs.end())
            packs.push_back(tp);
      if (packs.empty())
        unsupported(at, "a pack expansion outside an instantiation");
      for (Decl* p : params)
        if (k >= packLocals[p].size())
          unsupported(at, "a pack expansion over parameter packs of different lengths");
      boundPacks(packs, packLocals[params[0]].size(), at); // (each as long as the parameter pack)
      for (Expr* a : args)
        addNamedPacks(a, packs, packLocals[params[0]].size());
      elementArgs.elementPacks = packs;
      {
        ElementRewrites rewrites;
        Restore rewritesRestore(elementRewrites);
        elementRewrites = &rewrites;
        retypeForElement(elementArgs, true);
        for (Decl* p : params)
          locals[p] = packLocals[p][k];
        ArgsScope scope(*this, &elementArgs); // (as forEachPackElement's)
        Restore typingRestore(elementTyping);
        elementTyping = {&elementArgs, true, nullptr};
        body();
      }
      for (Decl* p : params)
        locals.erase(p);
      retypeForElement(original);
    }

    // A template type pack that a pattern names in a type (`(func(Args()), ...)`,
    // `(... || isSame<T, Args>)`, `sizeof(Args)`) and the instantiation binds to a pack, or null.
    Decl* typePackIn(Node* n, int depth = 0);
    // Every such pack the pattern names, in order, each once; never one an expansion inside it expands.
    void typePacksIn(Node* n, std::vector<Decl*>& out, int depth = 0);
    // Adds to packs those the pattern names beside them that are bound to `count` elements (one of another
    // length is no part of this expansion: C++ requires one length, [temp.variadic] 7). Whether it added any.
    bool addNamedPacks(Node* pattern, std::vector<Decl*>& packs, size_t count);

    // Runs body once per element of the type pack `pack` (typePackIn), the function re-typed with
    // the pack bound to that element (a private copy: retypedPerElement), and the element's
    // arguments in effect; with a pattern, so are the other packs it names (`Is * Js`).
    template<class F>
    void forEachTypePackElement(Decl* pack, F&& body, Node* pattern, bool reversed = false)
    {
      TemplateArgs original = *currentArgs;
      const Ty* bound = nullptr;
      for (auto& [d, t] : original.pairs)
        if (d == pack)
          bound = t;
      // A parameter pack that the pattern names and the code here does not hold whole, a lambda that captured one element of it: what
      // it holds is no element of this expansion. (Until 2026-12-25 it was taken for each, SILENT.)
      std::vector<std::pair<Decl*, Local>> elsewhere;
      for (Decl* p : parameterPacksNamedIn(pattern))
        if (auto l = locals.find(p); l != locals.end())
        {
          elsewhere.push_back({p, std::move(l->second)});
          locals.erase(l);
        }
      std::vector<Stmt*> path = elementPath();
      uint64_t wholeBefore = wholeRetypes;
      for (size_t n = 0; bound && n < bound->args.size(); ++n)
      {
        size_t i = reversed ? bound->args.size() - 1 - n : n;
        // The pattern's mentions of the pack name element i; the parameters, the class instance
        // and its members keep the whole pack (`lists` an `Array<Entry, sizeof...(Ts)>&`).
        TemplateArgs elementArgs = argsOfElement(original, {pack}, i, pattern);
        addNamedPacks(pattern, elementArgs.elementPacks, bound->args.size());
        ElementRewrites rewrites;
        Restore rewritesRestore(elementRewrites);
        elementRewrites = &rewrites;
        retypeForElement(elementArgs, true, &path);
        ArgsScope scope(*this, &elementArgs);
        Restore pathRestore(elementPathInEffect);
        elementPathInEffect = &path;
        Restore typingRestore(elementTyping);
        elementTyping = {&elementArgs, true, &path};
        body(i);
      }
      for (auto& [p, l] : elsewhere)
        locals[p] = std::move(l);
      if (wholeRetypes != wholeBefore)
        path.clear(); // (as forEachPackElement's)
      retypeForElement(original, false, &path);
    }

    bool isPackExpansion(Expr* e);

