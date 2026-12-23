// struct Emitter's members: parameter packs; their declarations in ParameterPacks.hpp, part of the
// struct's body in Codegen/Emitter.hpp. A translation unit of its own since 2026-11-05 (codegen.cpp
// split, stage 2), moved without a change.
#include "Emitter.hpp"

auto codegen::Emitter::retypeForElement(const TemplateArgs& args, bool packElement, const std::vector<Stmt*>* path) -> void
{
  args.patternTyped = args.elementPacks.empty();
  if (retyped.lambda)
    global.retypeLambdaFor(retyped.lambdaTy, retyped.lambda, args, packElement, elementRewrites);
  else if (retyped.initializer)
    global.retypeInitializerFor(retyped.variable, retyped.initializer, args, packElement, elementRewrites);
  else if (retyped.called)
    global.retypeFor(retyped.called, args, currentClassTy, packElement, nullptr, elementRewrites);
  else if (retyped.outsideFunction || !currentFunction)
    unsupported(args.elementPattern ? const_cast<Node*>(args.elementPattern) : requestingStatement,
                "code outside a function's body that is typed for each element of an expansion");
  else
    global.retypeFor(currentFunction, args, currentClassTy, packElement, path && !path->empty() ? path : nullptr, elementRewrites);
  if (!retypesFunction() || !path || path->empty())
    ++wholeRetypes;
  if (!args.patternTyped) // (its nodes would have another element's types)
    unsupported(const_cast<Node*>(args.elementPattern), "the pattern of an expansion that the walk for its element does not meet");
}

auto codegen::Emitter::retypedPerElement(Node* code, const TemplateArgs& args) -> bool
{
  if (!code)
    return false;
  if (std::any_of(args.pairs.begin(), args.pairs.end(), [](const auto& p) { return p.second && p.second->kind == TyKind::Pack; }))
  {
    bool expands = false;
    forEachNode(code, [&](Node* n)
    {
      if (n->kind == NodeKind::UnaryExpr)
        expands = expands || isPackExpansion(static_cast<UnaryExpr*>(n));
      else if (n->kind == NodeKind::LambdaExpr)
        for (const LambdaCapture& c : static_cast<LambdaExpr*>(n)->captures)
          expands = expands || c.isPack || c.expandsPack;
      else
        expands = expands || n->kind == NodeKind::FoldExpr || n->kind == NodeKind::PackElementExpr;
    });
    if (expands)
      return true;
  }
  return containsForConstexpr(code);
}

auto codegen::Emitter::nodesOfInitializer(VariableDecl* v, Expr* init, const TemplateArgs& args) -> Expr*
{
  if (!retypedPerElement(init, args))
    return init;
  retyped.variable = v;
  return retyped.initializer = global.privateInitializer(v, init, args);
}

auto codegen::Emitter::parametersOfDefault(FunctionDecl* f, size_t i, const TemplateArgs& args, const Ty* classTy) -> Span<Decl*>
{
  if (!retypedPerElement(static_cast<ParamDecl*>(f->params[i])->defaultValue, args))
    return f->params;
  retyped.called = global.privateDefaultArguments(f, args, classTy);
  return retyped.called->params;
}

auto codegen::Emitter::parametersOfDefault(LambdaExpr* l, const Ty* t, size_t i, const TemplateArgs& args) -> Span<Decl*>
{
  const bool perElement = retypedPerElement(static_cast<ParamDecl*>(l->params[i])->defaultValue, args);
  // (one in an expansion's pattern, or in a `for constexpr`, has the types of its element, l those of the element typed last;
  // until 2026-12-24 one in a `for constexpr` had l's: `[](i32 n = pick(X(1))) { return n; }()` called the last type's pick for
  // each, silently)
  if (!perElement && ((t->count == 0 && !l->inForConstexpr) || !l->templateParams.empty()))
    return l->params;
  LambdaExpr* own = global.privateLambdaInstance(t, l, args, false);
  if (!own)
    unsupported(l, "a lambda whose environment is not known");
  if (perElement)
  {
    retyped.lambda = own;
    retyped.lambdaTy = t;
  }
  return own->params;
}

auto codegen::Emitter::packIn(Node* n, int depth) -> Decl*
{
  std::vector<Decl*> all;
  packsIn(n, all, depth);
  return all.empty() ? nullptr : all[0];
}

auto codegen::Emitter::packsIn(Node* n, std::vector<Decl*>& out, int depth) -> void
{
  if (!n || depth > maxExpressionNesting)
    return;
  auto inArguments = [&](const QualifiedName& name)
  {
    packsIn(name.typeQualifier, out, depth + 1);
    for (const NamePart& part : name.parts)
      for (Node* a : part.templateArgs)
        packsIn(a, out, depth + 1);
  };
  switch (n->kind)
  {
    case NodeKind::NameExpr:
    {
      Decl* d = static_cast<NameExpr*>(n)->resolved;
      if (d && packLocals.count(d) && std::find(out.begin(), out.end(), d) == out.end())
        out.push_back(d);
      // (`(size<decltype(args)>() + ...)`: until 2026-12-23 a type that names a pack counted for none)
      inArguments(static_cast<NameExpr*>(n)->name);
      return;
    }
    case NodeKind::ParenExpr: packsIn(static_cast<ParenExpr*>(n)->inner, out, depth + 1); return;
    case NodeKind::UnaryExpr:
      // (not the packs of an expansion inside the pattern, `h(a, b...)...`, which expands them itself)
      if (depth > 0 && isPackExpansion(static_cast<UnaryExpr*>(n)))
        return;
      packsIn(static_cast<UnaryExpr*>(n)->operand, out, depth + 1);
      return;
    case NodeKind::CastExpr:
      packsIn(static_cast<CastExpr*>(n)->operand, out, depth + 1);
      packsIn(static_cast<CastExpr*>(n)->type, out, depth + 1);
      return;
    case NodeKind::NamedCastExpr:
      packsIn(static_cast<NamedCastExpr*>(n)->operand, out, depth + 1);
      packsIn(static_cast<NamedCastExpr*>(n)->type, out, depth + 1);
      return;
    case NodeKind::MemberExpr:
      packsIn(static_cast<MemberExpr*>(n)->base, out, depth + 1);
      inArguments(static_cast<MemberExpr*>(n)->member);
      return;
    case NodeKind::BinaryExpr:
      packsIn(static_cast<BinaryExpr*>(n)->lhs, out, depth + 1);
      packsIn(static_cast<BinaryExpr*>(n)->rhs, out, depth + 1);
      return;
    case NodeKind::CallExpr:
    {
      auto* c = static_cast<CallExpr*>(n);
      packsIn(c->callee, out, depth + 1);
      for (Expr* a : c->args)
        packsIn(a, out, depth + 1);
      return;
    }
    case NodeKind::IndexExpr:
    {
      auto* i = static_cast<IndexExpr*>(n);
      packsIn(i->base, out, depth + 1);
      for (Expr* a : i->args)
        packsIn(a, out, depth + 1);
      return;
    }
    case NodeKind::FunctionalCastExpr:
      for (Expr* a : static_cast<FunctionalCastExpr*>(n)->args)
        packsIn(a, out, depth + 1);
      packsIn(static_cast<FunctionalCastExpr*>(n)->type, out, depth + 1);
      return;
    case NodeKind::BraceInitExpr: // (`Box{args}`)
      for (Expr* a : static_cast<BraceInitExpr*>(n)->args)
        packsIn(a, out, depth + 1);
      return;
    case NodeKind::ConditionalExpr:
      packsIn(static_cast<ConditionalExpr*>(n)->cond, out, depth + 1);
      packsIn(static_cast<ConditionalExpr*>(n)->then, out, depth + 1);
      packsIn(static_cast<ConditionalExpr*>(n)->else_, out, depth + 1);
      return;
    case NodeKind::LambdaExpr:
      // A capture of a parameter pack without `...` (`[&args] { ... }...`): the lambda is a part of the pattern, a
      // closure per element, each holding its own (captureList). Until 2026-12-02 "a pack expansion that does not name
      // a parameter pack" (Unreal's TStaticArray, `TStaticArray{PerElement, [&Args] { ... }...}`).
      for (const LambdaCapture& cap : static_cast<LambdaExpr*>(n)->captures)
        if (Decl* d = capturedElementPack(static_cast<LambdaExpr*>(n), cap); d && std::find(out.begin(), out.end(), d) == out.end())
          out.push_back(d);
      // (and the packs its body names outside an expansion there: `([&] { use(args); }(), ...)`)
      forEachPatternName(static_cast<LambdaExpr*>(n), [&](Node* name)
      {
        Decl* d = name->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(name)->resolved : static_cast<NamedType*>(name)->resolved;
        if (d && packLocals.count(d) && std::find(out.begin(), out.end(), d) == out.end())
          out.push_back(d);
      });
      return;
    case NodeKind::SizeofExpr:
    {
      // `sizeof(a)` of one element (`(0 + ... + (sizeof(a) == 4 ? 1 : 0))`; not sizeof..., which
      // counts the pack): its operand, or the name the parser read as a type.
      auto* s = static_cast<SizeofExpr*>(n);
      if (s->isPack)
        return;
      packsIn(s->operand, out, depth + 1);
      packsIn(s->type, out, depth + 1);
      return;
    }
    // Those that any other expression names in what it holds, as Walker::packParamIn finds them: `(delete args, ...)`,
    // `(noexcept(use(args)) && ...)`. Until 2026-12-22 none, "a fold expression that expands no parameter pack".
    default:
      forEachPatternName(n, [&](Node* name)
      {
        Decl* d = name->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(name)->resolved : static_cast<NamedType*>(name)->resolved;
        if (d && packLocals.count(d) && std::find(out.begin(), out.end(), d) == out.end())
          out.push_back(d);
      });
      return;
  }
}

auto codegen::Emitter::templatePacksOf(Decl* param) -> std::vector<Decl*>
{
  std::vector<Decl*> packs;
  if (param && param->kind == NodeKind::VariableDecl)
  {
    // An init-capture pack (`[...w = v * 2]`): the template packs of the parameter packs its
    // pattern expands, which an element of it is typed by (the walk types w's element from v's).
    Expr* init = static_cast<VariableDecl*>(param)->init;
    if (init && init->kind == NodeKind::UnaryExpr)
      for (Decl* p : parameterPacksNamedIn(static_cast<UnaryExpr*>(init)->operand))
        for (Decl* tp : templatePacksOf(p))
          if (std::find(packs.begin(), packs.end(), tp) == packs.end())
            packs.push_back(tp);
    return packs;
  }
  collectPacks(global.typeOfDecl(param), packs, 0);
  // A pattern whose declared type names no pack, a decltype its template's parameters decide (`ToString<Decay<Ps>>... in`
  // with `template<class T> using ToString = decltype(bind(declval<T>()))`): the packs its written type names, which the
  // walk expands (packsNamedIn). Until 2026-11-30 none, "a pack expansion outside an instantiation" (Unreal's
  // FPaths::CombineImpl).
  if (packs.empty() && currentArgs && param && param->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(param)->isPack)
    packs = global.packsNamedIn(static_cast<ParamDecl*>(param)->type, *currentArgs);
  return packs;
}

auto codegen::Emitter::parameterPacksNamedIn(Node* pattern) -> std::vector<Decl*>
{
  std::vector<Decl*> out;
  if (pattern)
    forEachPatternName(pattern, [&](Node* n)
    {
      Decl* d = n->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(n)->resolved : static_cast<NamedType*>(n)->resolved;
      if (isParameterPack(d) && std::find(out.begin(), out.end(), d) == out.end())
        out.push_back(d);
    });
  return out;
}

auto codegen::Emitter::isParameterPack(Decl* d) -> bool
{
  if (d && d->kind == NodeKind::VariableDecl) // (a lambda's init-capture's, `[...w = v]`)
    if (Expr* init = static_cast<VariableDecl*>(d)->init; init && init->kind == NodeKind::UnaryExpr)
      return isPackExpansion(static_cast<UnaryExpr*>(init));
  return d && d->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(d)->isPack;
}

auto codegen::Emitter::collectPacks(const Ty* t, std::vector<Decl*>& packs, int depth) -> void
{
  if (!t || depth > 16 || t->kind == TyKind::Expansion) // (`Box<Us>...` inside the type: its own packs)
    return;
  if (t->kind == TyKind::Param && !t->count && t->decl && t->decl->kind == NodeKind::TemplateParamDecl &&
      static_cast<TemplateParamDecl*>(t->decl)->isPack)
  {
    if (std::find(packs.begin(), packs.end(), t->decl) == packs.end())
      packs.push_back(t->decl);
    return;
  }
  collectPacks(t->inner, packs, depth + 1);
  for (const Ty* a : t->args)
    collectPacks(a, packs, depth + 1);
}

auto codegen::Emitter::boundPacks(const std::vector<Decl*>& packs, size_t count, Node* at) -> std::vector<const Ty*>
{
  std::vector<const Ty*> bound;
  for (Decl* tp : packs)
  {
    const Ty* packTy = nullptr;
    if (currentArgs)
      for (auto& [d, t] : currentArgs->pairs)
        if (d == tp)
          packTy = t;
    if (!packTy || packTy->kind != TyKind::Pack || packTy->args.size() != count)
      unsupported(at, "a pack whose elements are unknown");
    bound.push_back(packTy);
  }
  return bound;
}

auto codegen::Emitter::expandedCount(Span<Expr*> args, Node* at) -> size_t
{
  size_t n = 0;
  for (Expr* a : args)
    n += isPackExpansion(a) ? packElementCount(static_cast<UnaryExpr*>(a)->operand, at) : 1;
  return n;
}

auto codegen::Emitter::packElementCount(Expr* pattern, Node* at) -> size_t
{
  Decl* param = packIn(pattern);
  if (!param)
    if (Decl* pack = currentArgs ? typePackIn(pattern) : nullptr)
      return boundPack(pack)->args.size(); // `values[I]...` over `int... I`
  if (!param)
    unsupported(at, "a pack expansion that does not name a parameter pack");
  return packLocals[param].size();
}

auto codegen::Emitter::boundPack(Decl* pack) -> const Ty*
{
  for (auto& [d, t] : currentArgs->pairs)
    if (d == pack)
      return t;
  return nullptr;
}

auto codegen::Emitter::argumentInEffect(Decl* param) -> const Ty*
{
  const Ty* t = currentArgs ? boundPack(param) : nullptr;
  if (!t || t->kind != TyKind::Pack)
    return t;
  const std::vector<Decl*>& packs = currentArgs->elementPacks;
  const bool expanded = std::find(packs.begin(), packs.end(), param) != packs.end();
  return expanded && currentArgs->elementIndex < t->args.size() ? t->args[currentArgs->elementIndex] : nullptr;
}

auto codegen::Emitter::typePackIn(Node* n, int depth) -> Decl*
{
  std::vector<Decl*> all;
  typePacksIn(n, all, depth);
  return all.empty() ? nullptr : all[0];
}

auto codegen::Emitter::addNamedPacks(Node* pattern, std::vector<Decl*>& packs, size_t count) -> bool
{
  std::vector<Decl*> named;
  typePacksIn(pattern, named);
  bool added = false;
  for (Decl* d : named)
    if (std::find(packs.begin(), packs.end(), d) == packs.end())
      if (const Ty* bound = boundPack(d); bound && bound->args.size() == count)
      {
        packs.push_back(d);
        added = true;
      }
  return added;
}

auto codegen::Emitter::typePacksIn(Node* n, std::vector<Decl*>& out, int depth) -> void
{
  if (!n || depth > maxExpressionNesting || !currentArgs)
    return;
  // The template parameter pack of a name's first part (no declaration in its scope may hide a template parameter's name,
  // [temp.local] 6).
  auto packCalled = [&](const QualifiedName& name) -> Decl*
  {
    if (!name.parts.empty() && !name.global && !name.typeQualifier)
      for (auto& [p, a] : currentArgs->pairs)
        if (p && p->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(p)->isPack &&
            static_cast<TemplateParamDecl*>(p)->name == name.parts[0].symbol && a && a->kind == TyKind::Pack)
          return p;
    return nullptr;
  };
  auto inName = [&](const QualifiedName& name)
  {
    // (`Ts::value`, `typename Ts::Type`, `Ts::get()`: the pack is the class the member is named through)
    if (name.parts.size() > 1)
      if (Decl* d = packCalled(name); d && std::find(out.begin(), out.end(), d) == out.end())
        out.push_back(d);
    typePacksIn(name.typeQualifier, out, depth + 1); // (`decltype(Ts())::size`)
    for (const NamePart& part : name.parts)
      for (Node* a : part.templateArgs)
        typePacksIn(a, out, depth + 1);
  };
  auto named = [&](Decl* d)
  {
    if (d && d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isPack)
      for (auto& [p, a] : currentArgs->pairs)
        if (p == d && a && a->kind == TyKind::Pack)
        {
          if (std::find(out.begin(), out.end(), d) == out.end())
            out.push_back(d);
          return true;
        }
    return false;
  };
  // A function's parameter pack that the pattern names for its elements' types alone (`Code<decltype(values)>::value...`,
  // `Num<sizeof(values)>::value...`): the template packs of its type. (One named as a value packsIn finds, which is asked
  // first.) Until 2026-12-22 none, "a pack expansion that does not name a parameter pack".
  auto parameter = [&](Decl* d)
  {
    if (!isParameterPack(d))
      return false;
    for (Decl* pack : templatePacksOf(d))
      named(pack);
    return true;
  };
  auto visit = [&](Node* x) { typePacksIn(x, out, depth + 1); };
  switch (n->kind)
  {
    case NodeKind::NamedType:
    {
      auto* t = static_cast<NamedType*>(n);
      Decl* d = t->resolved;
      // (in a requirement, which is walked as a copy: `requires { requires sizeof(Ts) == 4; }`)
      if (!d && t->name.parts.size() == 1)
        d = packCalled(t->name);
      if (!named(d) && !parameter(d))
        inName(t->name);
      return;
    }
    case NodeKind::PointerType: visit(static_cast<PointerType*>(n)->pointee); return;
    case NodeKind::LRefType: visit(static_cast<LRefType*>(n)->referenced); return;
    case NodeKind::RRefType: visit(static_cast<RRefType*>(n)->referenced); return;
    case NodeKind::ConstType: visit(static_cast<ConstType*>(n)->inner); return;
    case NodeKind::NameExpr:
    {
      // (`Args()` parsed as a call of the name Args)
      auto* x = static_cast<NameExpr*>(n);
      Decl* d = x->resolved;
      // A name no walk resolved, of a template argument's call or index reading (asCall, asIndex: `get<twice(Is)>`):
      // the template parameter pack of its name, as the resolver's packNamedIn finds it.
      if (!d && x->name.parts.size() == 1)
        d = packCalled(x->name);
      if (!named(d) && !parameter(d))
        inName(x->name);
      return;
    }
    case NodeKind::ParenExpr: visit(static_cast<ParenExpr*>(n)->inner); return;
    case NodeKind::UnaryExpr:
      if (!isPackExpansion(static_cast<UnaryExpr*>(n))) // (an expansion inside the pattern expands its own packs, whole)
        visit(static_cast<UnaryExpr*>(n)->operand);
      return;
    case NodeKind::MemberExpr:
      // (`this->Leaf<A>::value` of a pack of bases: the member's qualifier names the pack too)
      visit(static_cast<MemberExpr*>(n)->base);
      inName(static_cast<MemberExpr*>(n)->member);
      return;
    case NodeKind::IndexExpr:
      visit(static_cast<IndexExpr*>(n)->base);
      for (Expr* a : static_cast<IndexExpr*>(n)->args)
        visit(a);
      return;
    case NodeKind::CastExpr:
      visit(static_cast<CastExpr*>(n)->type);
      visit(static_cast<CastExpr*>(n)->operand);
      return;
    case NodeKind::NamedCastExpr:
      visit(static_cast<NamedCastExpr*>(n)->type);
      visit(static_cast<NamedCastExpr*>(n)->operand);
      return;
    case NodeKind::BinaryExpr:
      visit(static_cast<BinaryExpr*>(n)->lhs);
      visit(static_cast<BinaryExpr*>(n)->rhs);
      return;
    case NodeKind::ConditionalExpr:
      visit(static_cast<ConditionalExpr*>(n)->cond);
      visit(static_cast<ConditionalExpr*>(n)->then);
      visit(static_cast<ConditionalExpr*>(n)->else_);
      return;
    case NodeKind::SizeofExpr:
      if (auto* s = static_cast<SizeofExpr*>(n); !s->isPack) // (`sizeof...(Args)` counts the pack, it expands nothing)
      {
        visit(s->type);
        visit(s->operand);
      }
      return;
    case NodeKind::FunctionalCastExpr:
      visit(static_cast<FunctionalCastExpr*>(n)->type);
      for (Expr* a : static_cast<FunctionalCastExpr*>(n)->args)
        visit(a);
      return;
    case NodeKind::BraceInitExpr:
      for (Expr* a : static_cast<BraceInitExpr*>(n)->args)
        visit(a);
      return;
    case NodeKind::CallExpr:
      visit(static_cast<CallExpr*>(n)->callee);
      for (Expr* a : static_cast<CallExpr*>(n)->args)
        visit(a);
      return;
    // A template argument the parser read as a type, for a constant parameter a call or an index (templateArgument's
    // asCall and asIndex): `args.get<twice(Is)>()...`, `args.get<sizes[Is]>()...` name Is too. Until 2026-11-30 the
    // pattern was emitted with Is whole, its argument no value: "emitting the function template get without its
    // argument I" (Unreal's TVariant VisitApplyEncoded, `GetValueAsIndexedType<DecodeIndex(EncodedIndex, VariantIndices,
    // VariantSizes)>()...`).
    case NodeKind::FunctionType:
    {
      auto* f = static_cast<FunctionType*>(n);
      visit(f->asCall);
      visit(f->result);
      visit(f->noexceptCondition);
      for (Decl* p : f->params)
        if (p && p->kind == NodeKind::ParamDecl && !static_cast<ParamDecl*>(p)->isPack) // (a pack of parameters expands its own)
          visit(static_cast<ParamDecl*>(p)->type);
      return;
    }
    case NodeKind::ArrayType:
      visit(static_cast<ArrayType*>(n)->asIndex);
      visit(static_cast<ArrayType*>(n)->element);
      visit(static_cast<ArrayType*>(n)->size);
      return;
    case NodeKind::LiteralExpr: case NodeKind::ThisExpr: case NodeKind::BuiltinType: case NodeKind::AutoType: return;
    // A lambda (a closure per element: `([&] { count += sizeof(Ts); }(), ...)`), and whatever else names one in what it holds
    // (GlobalScope::Impl::packsNamedIn).
    default:
      forEachPatternName(n, visit);
      return;
  }
}

auto codegen::Emitter::isPackExpansion(Expr* e) -> bool
{
  return e && e->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(e)->isKeyword &&
         P(static_cast<UnaryExpr*>(e)->op) == P::Ellipsis && static_cast<UnaryExpr*>(e)->postfix;
}
