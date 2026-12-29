// GlobalScope::Impl, phase 2, types (its declarations in TypeOfAst.hpp, part of GlobalScopeImpl.hpp): a translation unit
// of its own since 2026-11-05 (resolver.cpp split, stage 2), moved without a change.
#include "GlobalScopeImpl.hpp"

auto GlobalScope::Impl::elementOf(const Decl* d, const Ty* bound, const TypeContext& ctx) -> const Ty*
{
  if (!ctx.elementPacks || !bound || bound->kind != TyKind::Pack || ctx.elementIndex >= bound->args.size())
    return bound;
  for (const Decl* p : *ctx.elementPacks)
    if (p == d)
      return bound->args[ctx.elementIndex];
  return bound;
}

auto GlobalScope::Impl::parameterNamed(Decl* d, const TypeContext& ctx) -> const Ty*
{
  const Ty* bound = ctx.subst ? ctx.subst->find(d) : nullptr;
  const Ty* t = bound ? elementOf(d, bound, ctx) : types.param(d);
  return isPackParam(t) ? types.patternOf(t) : t;
}

auto GlobalScope::Impl::qualifierNamesParam(const NamedType* n, Span<Decl*> params) -> bool
{
  auto isParam = [&](uint32_t symbol) {
    return std::any_of(params.begin(), params.end(), [&](Decl* p) { return static_cast<TemplateParamDecl*>(p)->name == symbol; });
  };
  auto isParamName = [&](const QualifiedName& name) { return name.parts.size() == 1 && !name.global && !name.typeQualifier && isParam(name.parts[0].symbol); };
  const Span<NamePart>& parts = n->name.parts;
  if (parts.size() < 2 || n->name.typeQualifier)
    return false;
  bool names = !n->name.global && isParam(parts[0].symbol);
  for (size_t i = 0; i + 1 < parts.size() && !names; ++i)
    for (Node* a : parts[i].templateArgs)
      if (a && !names)
        forEachNode(a, [&](Node* x) {
          names = names || (x->kind == NodeKind::NamedType && isParamName(static_cast<NamedType*>(x)->name)) ||
                  (x->kind == NodeKind::NameExpr && isParamName(static_cast<NameExpr*>(x)->name));
        });
  return names;
}

auto GlobalScope::Impl::nameNotFormed(Node* n, Span<Decl*> params, const TypeContext& ctx, bool inArguments, int depth) -> NamedType*
{
  if (!n || depth > 32)
    return nullptr;
  NamedType* found = nullptr;
  const auto in = [&](Node* part, bool arguments)
  {
    if (!found)
      found = nameNotFormed(part, params, ctx, arguments, depth + 1);
  };
  // (packs of two lengths form no expansion at all: writtenForms)
  const auto eachElement = [&](Type* pattern)
  {
    forEachElement(pattern, ctx, [&](const TypeContext& element)
    {
      if (!found)
        found = nameNotFormed(pattern, params, element, inArguments, depth + 1);
    });
  };
  switch (n->kind)
  {
    case NodeKind::NamedType:
    {
      auto* named = static_cast<NamedType*>(n);
      if (inArguments && qualifierNamesParam(named, params) && !qualifiedNameForms(named, ctx, 1))
        return named;
      for (const NamePart& part : named->name.parts)
        for (Node* a : part.templateArgs)
          in(a, true);
      break;
    }
    case NodeKind::PointerType: in(static_cast<PointerType*>(n)->pointee, inArguments); break;
    case NodeKind::LRefType: in(static_cast<LRefType*>(n)->referenced, inArguments); break;
    case NodeKind::RRefType: in(static_cast<RRefType*>(n)->referenced, inArguments); break;
    case NodeKind::ConstType: in(static_cast<ConstType*>(n)->inner, inArguments); break;
    case NodeKind::ArrayType: in(static_cast<ArrayType*>(n)->element, inArguments); break;
    case NodeKind::FunctionType:
      in(static_cast<FunctionType*>(n)->result, inArguments);
      for (Decl* p : static_cast<FunctionType*>(n)->params)
        in(p, inArguments);
      break;
    case NodeKind::ParamDecl:
      if (static_cast<ParamDecl*>(n)->isPack)
        eachElement(static_cast<ParamDecl*>(n)->type);
      else
        in(static_cast<ParamDecl*>(n)->type, inArguments);
      break;
    case NodeKind::MemberPointerType:
      in(static_cast<MemberPointerType*>(n)->classType, inArguments);
      in(static_cast<MemberPointerType*>(n)->pointee, inArguments);
      break;
    case NodeKind::PackType: eachElement(static_cast<PackType*>(n)->pattern); break;
    default: break;
  }
  return found;
}

// Whether a written template argument is a constant, or may be one: an expression, a call or an index that the parser read as a
// type (templateArgument), or a qualified name, which it always reads so.
static bool mayBeConstant(const Node* a)
{
  if (!a)
    return false;
  switch (a->kind)
  {
    case NodeKind::NamedType:
    {
      auto* named = static_cast<const NamedType*>(a);
      return !named->typename_ && !named->elaborated && (named->name.parts.size() > 1 || named->name.typeQualifier);
    }
    case NodeKind::FunctionType: return static_cast<const FunctionType*>(a)->asCall != nullptr;
    case NodeKind::ArrayType: return static_cast<const ArrayType*>(a)->asIndex != nullptr;
    case NodeKind::PackType: return mayBeConstant(static_cast<const PackType*>(a)->pattern);
    default: return uint8_t(a->kind) > uint8_t(NodeKind::PackType);
  }
}

// The name of written argument a where it is one name without arguments (`N`, the `Ns` of `Ns...`), UINT32_MAX otherwise.
static uint32_t aloneNamed(const Node* a)
{
  if (a && a->kind == NodeKind::PackType)
    a = static_cast<const PackType*>(a)->pattern;
  if (!a || a->kind != NodeKind::NamedType)
    return UINT32_MAX;
  const QualifiedName& name = static_cast<const NamedType*>(a)->name;
  return name.parts.size() == 1 && !name.typeQualifier && !name.parts[0].hasTemplateArgs ? name.parts[0].symbol : UINT32_MAX;
}

// The name of written argument a where it is one name with arguments, `isBig<T>` (or what it expands, `isBig<Ts>...`), null otherwise.
static const QualifiedName* appliedAlone(const Node* a)
{
  if (a && a->kind == NodeKind::PackType)
    a = static_cast<const PackType*>(a)->pattern;
  if (!a || a->kind != NodeKind::NamedType)
    return nullptr;
  auto* named = static_cast<const NamedType*>(a);
  const QualifiedName& name = named->name;
  return !named->typename_ && !named->elaborated && name.parts.size() == 1 && !name.typeQualifier && name.parts[0].hasTemplateArgs ? &name : nullptr;
}

static bool isVariableTemplate(const Decl* d) { return d && d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef) && !d->templateParams.empty(); }

static bool isConstantParameter(const Decl* d)
{
  return d && d->kind == NodeKind::TemplateParamDecl && !static_cast<const TemplateParamDecl*>(d)->isType &&
         static_cast<const TemplateParamDecl*>(d)->innerParams.empty();
}

// Whether written argument a computes a constant: an expression that names something.
static bool computesConstant(Node* a)
{
  bool names = false;
  if (mayBeConstant(a))
    forEachNode(a, [&](Node* n) { names = names || n->kind == NodeKind::NamedType || n->kind == NodeKind::NameExpr || n->kind == NodeKind::SizeofExpr; });
  return names;
}

// Whether d is declared in the code of a template, or is a template (named without arguments: in its own code, itself), one that has
// a parameter which bound does not bind.
static bool ofTemplate(const Decl* d, const Subst* bound, bool withArguments = false)
{
  for (const Decl* p = withArguments ? d->parent : d; p; p = p->parent)
    if (std::any_of(p->templateParams.begin(), p->templateParams.end(), [&](Decl* param) { return !bound || !bound->find(param); }))
      return true;
  return false;
}

auto GlobalScope::Impl::decidedByArguments(Node* n, Scope* scope, const LocalStack* own, const Subst* bound) -> bool
{
  bool decided = false;
  forEachNode(n, [&](Node* x)
  {
    // (what the template's own walk leaves to its instances, whatever it names: `noexcept(f())`, `requires { f(); }`, a lambda's code)
    decided = decided || x->kind == NodeKind::ThisExpr || x->kind == NodeKind::NoexceptExpr || x->kind == NodeKind::RequiresExpr ||
              x->kind == NodeKind::LambdaExpr;
    if (decided || (x->kind != NodeKind::NamedType && x->kind != NodeKind::NameExpr))
      return;
    const QualifiedName& name = x->kind == NodeKind::NamedType ? static_cast<NamedType*>(x)->name : static_cast<NameExpr*>(x)->name;
    if (name.empty() || name.global || name.typeQualifier || name.parts[0].symbol == UINT32_MAX)
      return; // (`decltype(x)::K`: by the names in x)
    const NamePart& first = name.parts[0];
    const Lookup l = lookupUnqualified(first.symbol, scope, own, 0, name.parts.size() > 1);
    Decl* d = throughUsing(l.decl, 0);
    decided = !d ? !builtinByName(first.symbol) && !isTypeTraitName(first.symbol) && !isBoolTraitName(first.symbol) // (a dependent base's)
              : d->kind == NodeKind::TemplateParamDecl ? !bound || !bound->find(d) || bound->find(d)->isElement()
                                                       : l.found == Found::Local || declaredInFunction(d) || ofTemplate(d, bound, first.hasTemplateArgs);
  });
  return decided;
}

auto GlobalScope::Impl::constantMayNotFit(const Node* a, Scope* scope, const LocalStack* own, Decl* asked) -> Decl*
{
  if (!isConstantParameter(asked) || aloneNamed(a) == UINT32_MAX)
    return nullptr;
  const Node* named = a->kind == NodeKind::PackType ? static_cast<const PackType*>(a)->pattern : a;
  Decl* p = lookupQualified(static_cast<const NamedType*>(named)->name, scope, own, 0).decl;
  if (!isConstantParameter(p))
    return p && ((p->kind == NodeKind::VariableDecl && !(p->flags & DF_Typedef)) || p->kind == NodeKind::EnumeratorDecl) && ofTemplate(p, nullptr) ? p : nullptr;
  const Ty* from = constantParamType(p, nullptr, nullptr, 0);
  const Ty* to = constantParamType(asked, nullptr, nullptr, 0);
  return !from || !to || !from->isKnown() || types.unqualified(from) != types.unqualified(to) || types.isDependent(from) ? p : nullptr;
}

auto GlobalScope::Impl::variableMayNotFit(const Node* a, Scope* scope, const LocalStack* own, Decl* asked) -> bool
{
  const QualifiedName* name = isConstantParameter(asked) ? appliedAlone(a) : nullptr;
  if (!name)
    return false;
  const Lookup l = lookupQualified(*name, scope, own, 0);
  Decl* d = throughUsing(l.decl, 0);
  if (!isVariableTemplate(d))
    return false;
  const Ty* to = constantParamType(asked, nullptr, nullptr, 0);
  if (!to || !to->isKnown() || types.isDependent(to))
    return true;
  if (conceptOf(d))
    return !to->isArithmetic();
  const auto fits = [&](Decl* v)
  {
    const Type* written = static_cast<VariableDecl*>(v)->type;
    const Ty* of = (v->flags & DF_Constexpr) && written && !astMentionsAuto(written) ? declaredTypeOf(v, nullptr, 0) : nullptr;
    return of && of->isKnown() && types.unqualified(of) == types.unqualified(to);
  };
  // (each of its specializations is a variable of its own)
  const auto misfits = [&](const Entry& e) { return e.decl && e.decl->kind == NodeKind::VariableDecl && !fits(e.decl); };
  VariableDecl* const primary = l.overloads ? primaryVariableTemplate(l) : static_cast<VariableDecl*>(d);
  return !fits(d) || (l.overloads && std::any_of(l.overloads->begin(), l.overloads->end(), misfits)) || !primary || primary->requiresClause ||
         std::any_of(primary->templateParams.begin(), primary->templateParams.end(), [&](Decl* p) { return typeConstraintOf(static_cast<TemplateParamDecl*>(p), primary); });
}

auto GlobalScope::Impl::specializationsTell(Expr* e, const TypeContext& ctx, int depth) -> bool
{
  bool tell = false;
  forEachNode(e, [&](Node* n)
  {
    auto* const named = n->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(n) : nullptr;
    if (tell || !named || named->name.empty() || !named->name.last().hasTemplateArgs || !isVariableTemplate(named->resolved) || !namesOpen(n, ctx))
      return;
    const Lookup l = lookupQualified(named->name, ctx, depth);
    VariableDecl* const primary = l.overloads ? primaryVariableTemplate(l) : nullptr;
    const Ty* const own = primary ? declaredTypeOf(primary, nullptr, 0) : nullptr;
    tell = primary && std::any_of(l.overloads->begin(), l.overloads->end(), [&](const Entry& o)
    { return o.decl && o.decl != primary && o.decl->kind == NodeKind::VariableDecl && declaredTypeOf(o.decl, nullptr, 0) != own; });
  });
  return tell;
}

// Whether written template argument a is an expansion (`Ts...`).
static bool isExpansionNode(const Node* a) { return a && a->kind == NodeKind::PackType; }

auto GlobalScope::Impl::mayNotForm(uint8_t writes, const Subst* s) -> bool
{
  if (writes & WRITES_Forming)
    return true;
  if (!s || !(writes & (WRITES_Compound | WRITES_MemberOf)))
    return false;
  std::function<bool(const Ty*)> unusual = [&](const Ty* t)
  {
    if (!t || !t->isKnown())
      return false;
    if (t->kind == TyKind::Pack)
      return std::any_of(t->args.begin(), t->args.end(), unusual);
    return ((writes & WRITES_Compound) &&
            (t->kind == TyKind::Void || t->isReference() || t->kind == TyKind::Function || t->kind == TyKind::Array)) ||
           ((writes & WRITES_MemberOf) && !fitsRole(TypeRole::MemberClass, t));
  };
  return std::any_of(s->pairs.begin(), s->pairs.end(), [&](const Subst::Pair& p) { return unusual(p.type); });
}

auto GlobalScope::Impl::roleWrites(TypeRole of, const Type* part, Scope* scope, const LocalStack* own) -> uint8_t
{
  while (part && part->kind == NodeKind::ConstType)
    part = static_cast<const ConstType*>(part)->inner;
  const auto* named = part && part->kind == NodeKind::NamedType ? static_cast<const NamedType*>(part) : nullptr;
  if (!named || named->name.empty() || named->name.last().symbol == UINT32_MAX)
    return 0;
  const Decl* d = throughUsing(lookupQualified(named->name, scope, own, 0).decl, 0);
  if (d ? d->kind != NodeKind::TemplateParamDecl && !((d->kind == NodeKind::UsingAliasDecl || (d->flags & DF_Typedef)) && (named->name.last().hasTemplateArgs || ofTemplate(d, nullptr)))
        : !named->name.last().hasTemplateArgs || !isTypeTraitName(named->name.last().symbol))
    return 0;
  return of == TypeRole::MemberClass ? WRITES_MemberOf : WRITES_Compound;
}

auto GlobalScope::Impl::expandsSeveralPacks(Node* n, Scope* scope, const LocalStack* own) -> bool
{
  Node* pattern = n->kind == NodeKind::PackType ? static_cast<PackType*>(n)->pattern
                : n->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(n)->isPack ? static_cast<ParamDecl*>(n)->type : nullptr;
  if (!pattern)
    return false;
  const Decl* first = nullptr;
  bool several = false;
  auto look = [&](Node* x) {
    const QualifiedName* name = x->kind == NodeKind::NamedType ? &static_cast<NamedType*>(x)->name
                              : x->kind == NodeKind::NameExpr ? &static_cast<NameExpr*>(x)->name : nullptr;
    if (!name || name->empty())
      return;
    QualifiedName start = *name; // (`typename Ts::Own`)
    start.parts.count = 1;
    if (const Decl* d = lookupQualified(start, scope, own, 0).decl; d && d->kind == NodeKind::TemplateParamDecl && static_cast<const TemplateParamDecl*>(d)->isPack)
    {
      several = several || (first && d != first);
      first = d;
    }
  };
  forEachNodeExcept(pattern, look, [](Node* x) { return x->kind == NodeKind::PackType; });
  return several;
}

auto GlobalScope::Impl::typeWrites(Node* n, Span<Decl*> params, Scope* scope, const LocalStack* own, int depth) -> uint8_t
{
  uint8_t found = 0;
  auto look = [&](Node* x) {
    forEachPart(x, [&](TypeRole of, const Type* part) { found |= roleWrites(of, part, scope, own); });
    if (x->kind == NodeKind::DecltypeType) // (the names in its operand are judged, and are none of the type's own)
      found |= WRITES_Forming | (typeWrites(static_cast<DecltypeType*>(x)->expr, params, scope, own, depth) & WRITES_Judged);
    else if (Expr* size = x->kind == NodeKind::ArrayType ? static_cast<ArrayType*>(x)->size : nullptr; size && size->kind != NodeKind::LiteralExpr)
    {
      // (a bound that is computed, or a parameter that may be negative, is judged: `i32 (*p)[N - 4]`)
      Decl* p = size->kind == NodeKind::NameExpr ? lookupQualified(static_cast<NameExpr*>(size)->name, scope, own, 0).decl : nullptr;
      const Ty* of = isConstantParameter(p) ? constantParamType(p, nullptr, nullptr, 0) : nullptr;
      const bool never = of && of->kind == TyKind::Int && of->isUnsigned;
      found |= never ? WRITES_Forming : WRITES_Forming | WRITES_Judged;
    }
    else if (expandsSeveralPacks(x, scope, own))
      found |= WRITES_Forming | WRITES_Judged; // (`List<Both<Ts, Us>...>`: their elements may not be as many, [temp.variadic] 5)
    if (x->kind != NodeKind::NamedType && x->kind != NodeKind::NameExpr)
      return;
    const QualifiedName& name = x->kind == NodeKind::NamedType ? static_cast<NamedType*>(x)->name : static_cast<NameExpr*>(x)->name;
    if (x->kind == NodeKind::NamedType && qualifierNamesParam(static_cast<NamedType*>(x), params))
      found |= WRITES_Forming;
    for (size_t p = 0; p < name.parts.size(); ++p)
    {
      const NamePart& part = name.parts[p];
      if (!part.hasTemplateArgs)
        continue;
      if (std::any_of(part.templateArgs.begin(), part.templateArgs.end(), mayBeConstant))
        found |= WRITES_Forming;
      if (part.symbol == UINT32_MAX)
        continue;
      if (p + 1 == name.parts.size() && isTypeTraitName(part.symbol))
      {
        found |= WRITES_Trait;
        continue;
      }
      QualifiedName upTo = name;
      upTo.parts.count = uint32_t(p + 1);
      const Lookup l = lookupQualified(upTo, scope, own, 0);
      Decl* d = throughUsing(l.decl, 0);
      if (!d)
      {
        found |= upTo.qualified() ? WRITES_Judged : 0; // (`T::template With<N>`)
        continue;
      }
      Decl* primary = d == l.decl && l.overloads ? primaryFound(l) : nullptr;
      Decl* def = primary ? primary : d;
      if (constrainedTemplate(def))
        found |= WRITES_Forming | WRITES_Judged; // (`Four<T>` of a T that Four's constraints refuse, constraintsForm)
      for (size_t i = 0; i < part.templateArgs.size(); ++i)
        if (Decl* constant = constantMayNotFit(part.templateArgs[i], scope, own, parameterFor(def, i)))
          found |= std::find(params.begin(), params.end(), constant) != params.end() ? WRITES_Forming | WRITES_Judged // (constantForms)
                                                                                     : WRITES_Judged;                 // (by the class around)
        else if (computesConstant(part.templateArgs[i]))
          found |= WRITES_Judged;
        else if (variableMayNotFit(part.templateArgs[i], scope, own, parameterFor(def, i)))
          found |= WRITES_Forming | WRITES_Judged; // (`Num<isBig<T>>`)
      if (d->kind == NodeKind::TemplateParamDecl)
        found |= WRITES_Forming | WRITES_Judged; // (`Op<T>` of a template template parameter: an alias template may be its argument)
      else if (!d->templateParams.empty() && !static_cast<TemplateParamDecl*>(d->templateParams[d->templateParams.size() - 1])->isPack &&
               std::any_of(part.templateArgs.begin(), part.templateArgs.end(), [](const Node* a) { return a && a->kind == NodeKind::PackType; }))
        found |= WRITES_Forming | WRITES_Judged; // (`Row<Ts...>` of a Row that takes no pack: too many or too few of them, expansionsFit)
      else if (d->kind == NodeKind::UsingAliasDecl && !d->templateParams.empty())
        found |= writes(d, nullptr, depth + 1) & (WRITES_Trait | WRITES_AliasOfTrait) ? WRITES_AliasOfTrait : 0;
      const auto partial = [](const Entry& e) { return e.decl && (e.decl->flags & DF_Specialization) && !e.decl->templateParams.empty(); };
      if (primary && std::count_if(l.overloads->begin(), l.overloads->end(), partial) > 1)
        found |= WRITES_Judged; // (two of them may match alike)
      // (what the template itself writes for its arguments: an alias's type, a default argument)
      const size_t given = size_t(std::find_if(part.templateArgs.begin(), part.templateArgs.end(), isExpansionNode) - part.templateArgs.begin());
      const uint8_t of = templateWrites(def, d == l.decl ? l.overloads : nullptr, given, depth);
      if (def->kind == NodeKind::FunctionDecl)
        found |= of & WRITES_Judged;
      else if (of & (WRITES_Forming | WRITES_Judged))
        found |= WRITES_Forming | WRITES_Judged;
      else if (const uint8_t compound = of & (WRITES_Compound | WRITES_MemberOf))
      {
        // (an argument of another form may be what no compound type is made of, whatever the parameters are: `Pointer<T&>`)
        const bool alone = std::all_of(part.templateArgs.begin(), part.templateArgs.end(), [](const Node* a) { return aloneNamed(a) != UINT32_MAX; });
        found |= alone ? compound : compound | WRITES_Forming | WRITES_Judged;
      }
    }
  };
  if (n)
    forEachNodeExcept(n, look, [](Node* x) { return x->kind == NodeKind::DecltypeType; });
  return found;
}

auto GlobalScope::Impl::writes(Decl* d, Decl* of, int depth) -> uint8_t
{
  uint64_t mixed = uint64_t(reinterpret_cast<uintptr_t>(d)) * 0x9E3779B97F4A7C15ull;
  const size_t hash = size_t(mixed ^ (mixed >> 32));
  auto same = [d](const WrittenAnswer& a) { return a.decl == d; };
  if (const WrittenAnswer* kept = writtenShard.find(hash, same))
    return kept->writes;
  if (depth > 8)
    return WRITES_Forming | WRITES_AliasOfTrait; // (alias templates of alias templates: not followed further, so looked at each time)
  Decl* owner = of ? of : d;
  // (an enumerator's value names the parameters of the class template around it)
  Decl* const enumeration = d->kind == NodeKind::EnumeratorDecl ? d->parent : nullptr;
  const Span<Decl*> params = enumeration ? effectiveParams(enumeration) : owner->templateParams;
  Scope* const scope = enumeration && enumeration->ownScope ? enumeration->ownScope : lexicalScopeOf(owner);
  LocalStack own(owner);
  for (Decl* p : params)
    if (p->kind == NodeKind::TemplateParamDecl)
      own.push(static_cast<TemplateParamDecl*>(p)->name, p);
  uint8_t found = 0;
  const uint64_t cuts = lookupCuts;
  auto look = [&](Node* n) { found |= typeWrites(n, params, scope, &own, depth); };
  switch (d->kind)
  {
    case NodeKind::FunctionDecl:
    {
      auto* f = static_cast<FunctionDecl*>(d);
      look(f->returnType);
      look(f->trailingReturn);
      found |= roleWrites(TypeRole::Result, f->trailingReturn ? f->trailingReturn : f->returnType, scope, &own);
      for (Decl* p : f->params)
        if (p && p->kind == NodeKind::ParamDecl)
          look(static_cast<ParamDecl*>(p)->type);
      break;
    }
    case NodeKind::UsingAliasDecl:
      look(static_cast<UsingAliasDecl*>(d)->type);
      for (Decl* p : d->templateParams)
        look(static_cast<TemplateParamDecl*>(p)->defaultArg);
      break;
    case NodeKind::TemplateParamDecl:
    {
      auto* p = static_cast<TemplateParamDecl*>(d);
      look(p->defaultArg);
      look(p->valueType);
      found |= !p->isType && mayBeConstant(p->defaultArg) ? WRITES_Forming : 0;
      if (isConstantParameter(p) && p->defaultArg) // (`template<typename E, E N = 300>`, `template<i32 N, u8 M = N>`)
      {
        bool named = false;
        forEachNode(p->valueType, [&](Node* n) {
          const uint32_t name = aloneNamed(n);
          named = named || (name != UINT32_MAX && std::any_of(owner->templateParams.begin(), owner->templateParams.end(),
                                                              [&](Decl* o) { return static_cast<TemplateParamDecl*>(o)->name == name; }));
        });
        found |= named || computesConstant(p->defaultArg) || constantMayNotFit(p->defaultArg, scope, &own, p) ? WRITES_Judged : 0;
      }
      break;
    }
    case NodeKind::EnumeratorDecl: look(static_cast<EnumeratorDecl*>(d)->value); break;
    case NodeKind::ClassDecl:
      for (Node* a : static_cast<ClassDecl*>(d)->name.last().templateArgs)
        look(a);
      break;
    case NodeKind::VariableDecl:
      for (Node* a : static_cast<VariableDecl*>(d)->name.last().templateArgs)
        look(a);
      own.typeOf = LocalStack::typedBy(d, static_cast<VariableDecl*>(d)->type);
      found = uint8_t(found & ~WRITES_Judged) |
              (typeWrites(static_cast<VariableDecl*>(d)->type, params, scope, &own, depth) &
                       (WRITES_Forming | WRITES_Judged | WRITES_Compound | WRITES_MemberOf) ? WRITES_Judged : 0);
      break;
    default: break;
  }
  if (answersKept.load(std::memory_order_relaxed) && lookupCuts == cuts)
    writtenShard.keep(std::make_unique<WrittenAnswer>(WrittenAnswer{d, hash, found}), same);
  return found;
}

auto GlobalScope::Impl::templateWrites(Decl* d, const std::vector<Entry>* declarations, size_t given, int depth) -> uint8_t
{
  uint8_t found = d->kind == NodeKind::UsingAliasDecl ? writes(d, nullptr, depth + 1) : 0;
  if (d->kind == NodeKind::VariableDecl)
  {
    found |= writes(d, nullptr, depth + 1) & WRITES_Judged;
    if (declarations) // (its partial specializations have types of their own)
      for (const Entry& e : *declarations)
        found |= e.decl && e.decl->kind == NodeKind::VariableDecl ? writes(e.decl, nullptr, depth + 1) & WRITES_Judged : 0;
  }
  for (size_t i = 0; i < d->templateParams.size(); ++i)
  {
    auto* p = static_cast<TemplateParamDecl*>(d->templateParams[i]);
    if (p->isPack)
      continue;
    if (isConstantParameter(p)) // (its type, which may name a parameter before it)
      found |= writes(p, d, depth + 1);
    if (Decl* holder = i < given ? nullptr : templateDefaultHolder(d, i))
      found |= writes(holder->templateParams[i], holder, depth + 1);
  }
  return found;
}

auto GlobalScope::Impl::templateAt(const QualifiedName& name, uint32_t token, size_t part, const TypeContext& ctx, int depth,
                                   const std::vector<Entry>*& declarations) -> Decl*
{
  declarations = nullptr;
  if (!name.parts[part].hasTemplateArgs)
    return nullptr;
  QualifiedName upTo = name;
  upTo.parts.count = uint32_t(part + 1);
  const Lookup l = lookupQualified(upTo, ctx, depth);
  Decl* d = l.decl;
  if (d && d->kind == NodeKind::TemplateParamDecl)
  {
    const Ty* through = nullptr;
    const Ty* bound = part == 0 && ctx.subst ? ctx.subst->find(d) : nullptr;
    d = part == 0 ? (bound ? bound->decl : nullptr) : memberNamedAt(name, token, part, ctx, depth, through); // (`T::template With<U>`)
  }
  d = throughUsing(d, depth);
  if (Decl* primary = d && d == l.decl ? primaryFound(l) : nullptr)
  {
    declarations = d->kind == NodeKind::VariableDecl ? l.overloads : nullptr;
    d = primary;
  }
  const bool named = d && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::UsingAliasDecl ||
                           (d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef) && !conceptOf(d)));
  return named && !d->templateParams.empty() ? d : nullptr;
}

auto GlobalScope::Impl::typeForms(const Ty* t) -> bool { return t && t->isKnown() && !mentionsUnknown(t) && !namesMissingMember(t); }

auto GlobalScope::Impl::argumentsFormed(const std::vector<const Ty*>& args) -> TemplateUse::Arguments
{
  bool open = false;
  bool failed = false;
  const auto judge = [&](const Ty* a)
  {
    if (!typeForms(a))
      failed = true;
    else
      open = open || types.isDependent(a);
  };
  for (const Ty* a : args)
    if (a && a->kind == TyKind::Pack)
      std::for_each(a->args.begin(), a->args.end(), judge);
    else
      judge(a);
  return open ? TemplateUse::Arguments::Open : failed ? TemplateUse::Arguments::Failed : TemplateUse::Arguments::Known;
}

auto GlobalScope::Impl::boundTo(Span<Decl*> params, const std::vector<const Ty*>& args) -> Subst
{
  Subst s;
  for (size_t i = 0; i < params.size() && i <= args.size(); ++i)
  {
    const bool rest = i + 1 == params.size() && static_cast<TemplateParamDecl*>(params[i])->isPack;
    if (!rest && i == args.size())
      break;
    s.pairs.push_back({params[i], rest ? types.pack(Span<const Ty*>{const_cast<const Ty**>(args.data()) + i, uint32_t(args.size() - i)}) : args[i]});
  }
  return s;
}

auto GlobalScope::Impl::noteUse(TemplateUse* use, Decl* of, const Subst& bound, size_t written, const std::vector<const Ty*>& args) -> void
{
  if (!use)
    return;
  use->of = of;
  use->subst = bound;
  use->written = written;
  use->arguments = argumentsFormed(args);
}

auto GlobalScope::Impl::parametersOf(Decl* d, const TemplateParamDecl* before) -> LocalStack
{
  LocalStack own(d);
  if (d->kind != NodeKind::ClassDecl)
    pushEnclosingTemplateParams(d->parent, own);
  else
    for (size_t i = 0; i < enclosingParamCount(d); ++i)
    {
      Decl* p = effectiveParams(d)[i];
      own.push(static_cast<TemplateParamDecl*>(p)->name, p);
    }
  for (Decl* p : d->templateParams)
  {
    if (p == before)
      break;
    own.push(static_cast<TemplateParamDecl*>(p)->name, p);
  }
  return own;
}

auto GlobalScope::Impl::argumentsTemplate(NamedType* t, const Lookup& found, const Subst* subst, Span<Decl*>& params, size_t& first) -> Decl*
{
  // (an elaborated name with arguments is what is around an alias of its name, as convertType has it)
  Lookup l = found;
  if (t->elaborated && t->name.parts.size() == 1 && LocalStack::aliasOf(l.decl))
    l = lookupPastAlias(l.decl, t->name.parts[0].symbol, 0);
  if (!l.decl)
    return nullptr;
  Decl* def = l.decl->kind == NodeKind::ClassDecl && l.scope && l.scope->owner && l.scope->kind == ScopeKind::Class ? l.scope->owner : l.decl;
  if (def->kind == NodeKind::ClassDecl && l.overloads)
    if (Decl* primary = primaryOf(*l.overloads))
      def = primary; // the primary's parameters, not a partial specialisation's (`FallbackValueHolder<T, true>`)
  if (def->kind == NodeKind::VariableDecl && !(def->flags & DF_Typedef))
  {
    // A variable template's, its primary's (`constVar<300>`; also of a name the lookup found a partial specialisation of).
    // Not a concept's, which a type-constraint names with one argument fewer (`ConvertibleTo<int> auto x`).
    VariableDecl* primary = primaryVariableTemplate(l);
    if (!primary || conceptOf(primary))
      return nullptr;
    params = primary->templateParams;
    first = 0;
    return primary;
  }
  if (def->kind == NodeKind::TemplateParamDecl)
  {
    // (in the template itself as many as the parameter says, `template<typename> class C`; in an instance as many as its template takes)
    if (t->name.parts.size() != 1 || static_cast<TemplateParamDecl*>(def)->innerParams.empty())
      return nullptr;
    if (!subst)
    {
      params = static_cast<TemplateParamDecl*>(def)->innerParams;
      first = 0;
      return def;
    }
    const Ty* bound = subst->find(def);
    if (!bound || bound->kind != TyKind::Class || !bound->decl || (bound->decl->flags & DF_Specialization))
      return nullptr;
    if (bound->decl->kind == NodeKind::ClassDecl && (!bound->args.empty() || enclosingParamCount(bound->decl) != 0))
      return nullptr; // (a class template's member: convertType has no instance around it)
    def = bound->decl;
  }
  if (def->kind != NodeKind::ClassDecl && def->kind != NodeKind::UsingAliasDecl)
    return nullptr;
  params = def->kind == NodeKind::ClassDecl ? effectiveParams(def) : def->templateParams;
  first = def->kind == NodeKind::ClassDecl ? enclosingParamCount(def) : 0;
  return def;
}

auto GlobalScope::Impl::requiredArguments(Decl* def, Span<Decl*> params, size_t enclosing) -> size_t
{
  size_t required = 0;
  for (size_t i = enclosing; i < params.size(); ++i)
  {
    auto* p = static_cast<TemplateParamDecl*>(params[i]);
    if (!p->isPack && !p->defaultArg && !(def->kind == NodeKind::ClassDecl && templateDefaultHolder(def, i - enclosing)))
      required = i - enclosing + 1;
  }
  return required;
}

auto GlobalScope::Impl::writtenArguments(const NamePart& part, const TypeContext& ctx, int depth) -> std::optional<size_t>
{
  size_t count = 0;
  for (Node* a : part.templateArgs)
    if (!a || a->kind != NodeKind::PackType)
      ++count;
    else if (const Ty* all = ctx.subst ? templateArgument(a, nullptr, ctx, depth + 1) : nullptr;
             all && all->kind == TyKind::Pack && std::none_of(all->args.begin(), all->args.end(), standsForAny))
      count += all->args.size();
    else
      return std::nullopt;
  return count;
}

auto GlobalScope::Impl::expansionsFit(NamedType* named, size_t part, const TypeContext& ctx, int depth) -> bool
{
  const NamePart& last = named->name.parts[part];
  if (std::none_of(last.templateArgs.begin(), last.templateArgs.end(), [](const Node* a) { return a && a->kind == NodeKind::PackType; }))
    return true;
  QualifiedName upTo = named->name;
  upTo.parts.count = uint32_t(part + 1);
  Span<Decl*> params;
  size_t enclosing = 0;
  const Lookup found = lookupQualified(upTo, ctx.scope, ctx.locals, depth, ctx.subst, ctx.elementPacks, ctx.elementIndex);
  Decl* def = argumentsTemplate(named, found, ctx.subst, params, enclosing);
  if (!def || params.size() <= enclosing || static_cast<TemplateParamDecl*>(params[params.size() - 1])->isPack)
    return true;
  const bool applied = found.decl->kind == NodeKind::TemplateParamDecl && def != found.decl; // (it takes no more than it has parameters: appliedTemplate)
  const std::optional<size_t> given = writtenArguments(last, ctx, depth);
  return !given || (*given >= requiredArguments(def, params, enclosing) && (applied || *given <= params.size() - enclosing));
}

auto GlobalScope::Impl::constraintsForm(NamedType* named, size_t part, const TypeContext& ctx, int depth, FormingNote* note) -> Formed
{
  if (!named->name.parts[part].hasTemplateArgs)
    return Formed::Yes;
  NamedType upTo{};
  upTo.kind = NodeKind::NamedType;
  upTo.token = named->token;
  upTo.name = named->name;
  upTo.name.parts.count = uint32_t(part + 1);
  const Lookup l = lookupQualified(upTo.name, ctx.scope, ctx.locals, depth, ctx.subst, ctx.elementPacks, ctx.elementIndex);
  if (Decl* d = throughUsing(l.decl, depth); isVariableTemplate(d) && !conceptOf(d)) // (`Num<LIMITED<T>>`, [temp.names] 8)
  {
    VariableDecl* const primary = l.overloads ? primaryVariableTemplate(l) : static_cast<VariableDecl*>(d);
    const Subst classes = upTo.name.qualified() ? qualifierSubst(upTo.name, ctx, depth) : Subst();
    Subst chosen;
    std::string why;
    bool undecided = false;
    if (!primary || variableTemplateSource(primary, upTo.name.last(), ctx, depth + 1, false, chosen, &why, nullptr, classes.empty() ? ctx.subst : &classes, &undecided) ||
        why.empty())
      return Formed::Yes;
    if (note && undecided)
      note->undecided = named;
    else if (note)
      note->why = why;
    return undecided ? Formed::Undecided : Formed::No;
  }
  const std::optional<UnmetConstraint> unmet = unmetConstraint(&upTo, l, ctx, depth + 1);
  if (!unmet)
    return Formed::Yes;
  if (note && unmet->evaluated)
    note->why = unmetText(*unmet);
  else if (note)
    note->undecided = named;
  return unmet->evaluated ? Formed::No : Formed::Undecided;
}

auto GlobalScope::Impl::templateTaken(NamedType* named, size_t part, const TypeContext& ctx, int depth, FormingNote* note, Formed& all) -> void
{
  const std::vector<Entry>* declarations = nullptr;
  Decl* def = all != Formed::No ? templateAt(named->name, named->token, part, ctx, depth, declarations) : nullptr;
  if (!def)
    return;
  const Span<Node*>& written = named->name.parts[part].templateArgs;
  const size_t given = size_t(std::find_if(written.begin(), written.end(), isExpansionNode) - written.begin());
  // (A class template's member alias may be another one in a specialization, which the conversion finds.)
  const bool alias = def->kind == NodeKind::UsingAliasDecl;
  if (!(templateWrites(def, declarations, given) & (WRITES_Forming | WRITES_Judged | WRITES_Compound | WRITES_MemberOf)) &&
      !(alias && def->parent && def->parent->kind == NodeKind::ClassDecl))
    return;
  NamedType upTo{};
  upTo.kind = NodeKind::NamedType;
  upTo.token = named->token;
  upTo.name = named->name;
  upTo.name.parts.count = uint32_t(part + 1);
  const TemplateUse use = templateUse(&upTo, def, ctx, depth);
  if (use.of && use.arguments == TemplateUse::Arguments::Open)
    return; // (nothing tells yet)
  FormingNote why;
  Formed formed = usedForms(use, why.asked(note));
  // (what an undecided argument leaves unknown is undecided too)
  if (alias && formed == Formed::Yes && all == Formed::Yes && !typeForms(use.type))
    formed = Formed::No;
  if (formed >= all)
    return;
  all = formed;
  if (!note)
    return;
  *note = why;
  note->undecided = formed == Formed::Undecided ? named : nullptr; // (where the template is named: its own constant is in its file)
}

auto GlobalScope::Impl::toldOfUse(const TemplateUse& use, UseAsked asked, const std::function<void(UseTold&)>& compute) -> UseTold
{
  UseTold cut;
  cut.formed = Formed::Undecided;
  const bool exact = exactLayoutOnly;
  const size_t hash = declaredHash(use.of, use.subst, exact) + (use.written * 4 + size_t(asked)) * 0x9E3779B97F4A7C15ull;
  KeptShard<UseAnswer>& shard = useShards[(hash >> 52) % std::size(useShards)];
  const auto same = [&](const UseAnswer& a) { return a.same(use, asked, exact); };
  const bool keep = !(exact && constHooks()) && answersKept.load(std::memory_order_relaxed) && !declaredInFunction(use.of);
  if (const UseAnswer* hit = keep ? shard.find(hash, same) : nullptr)
  {
    replayUses(hit->uses);
    return cachedNestingFits(hit->needed) ? hit->told : cut;
  }
  for (const UseInProgress& u : usesInProgress)
    if (u.asked == asked && u.use->of == use.of && u.use->written == use.written && sameArguments(&u.use->subst, &use.subst))
    {
      cycleCutAt = std::min(cycleCutAt, u.level);
      return cut;
    }
  LayoutOfItsOwn layout;
  CollectUses collected;
  CachedEvaluation level;
  if (!level.ok)
    return cut;
  const uint64_t cuts = lookupCuts;
  const uint64_t cycles = valueCycles;
  UseTold told;
  usesInProgress.push_back({&use, asked, cachedLevels});
  compute(told);
  usesInProgress.pop_back();
  if (keep && !level.tripped() && !level.cutFromOutside() && lookupCuts == cuts && valueCycles == cycles && !(exact && layoutNeeded))
    shard.keep(std::make_unique<UseAnswer>(UseAnswer{use.of, use.subst, use.written, asked, exact, hash, told, collected.uses, level.needed()}), same);
  return told;
}

auto GlobalScope::Impl::usedForms(const TemplateUse& use, FormingNote* note, UnformedPart* part) -> Formed
{
  if (!use.of || use.arguments == TemplateUse::Arguments::Open)
    return Formed::Yes; // (nothing tells yet)
  const Span<Decl*> params = parametersOfUse(use);
  for (size_t i = 0; i < params.size() && i < use.written; ++i)
    if (argumentsFormed({use.subst.find(params[i])}) == TemplateUse::Arguments::Failed)
      return Formed::Yes; // (an argument that the name writes: told there)
  const bool throughBases = note && note->throughBases;
  UseTold told = toldOfUse(use, throughBases ? UseAsked::FormsThroughBases : UseAsked::Forms, [&](UseTold& t)
  {
    t.note.throughBases = throughBases;
    t.formed = computeUsedForms(use, t.note, t.part);
  });
  if (note && told.formed != Formed::Yes)
  {
    *note = std::move(told.note);
    note->throughBases = throughBases;
  }
  if (part)
    *part = std::move(told.part);
  return told.formed;
}

auto GlobalScope::Impl::computeUsedForms(const TemplateUse& use, FormingNote& note, UnformedPart& part) -> Formed
{
  const Span<Decl*> params = parametersOfUse(use);
  const size_t enclosing = use.of->kind == NodeKind::ClassDecl ? enclosingParamCount(use.of) : 0;
  Formed all = Formed::Yes;
  const auto namesBefore = [](Decl* code, const TemplateParamDecl* parameter)
  {
    Subst names;
    for (Decl* p : code->templateParams)
    {
      if (p == parameter)
        break;
      names.pairs.push_back({p, nullptr});
    }
    return names;
  };
  // Looks at one part, which names a parameter of code before `parameter`; value: whether what it is there forms.
  const auto look = [&](Decl* code, Node* written, TemplateParamDecl* parameter, const Subst& bound, const auto& value)
  {
    const Subst names = namesBefore(code, parameter);
    // (what none of them decides, the template's own walk and that of the class around it tell)
    if (all == Formed::No || !mentionsBound(written, names))
      return;
    LocalStack own = parametersOf(code, parameter);
    const TypeContext inside = contextOf(code, own, &bound);
    own.typeOf = LocalStack::typedBy(code, written);
    FormingNote why;
    why.asked(&note);
    Formed one = nameNotFormed(written, code->templateParams, inside) ? Formed::No
                 : isTypeNode(written)                                ? writtenForms(written, code, &names, inside, 0, &why)
                                                                      : expressionTypesForm(written, code, &names, inside, 0, &why);
    if (one == Formed::Yes)
      one = value(inside, why);
    if (one >= all)
      return;
    all = one;
    note = why;
    note.undecided = nullptr;
    part = UnformedPart{code, written, parameter, bound};
  };
  for (size_t i = enclosing; i < params.size() && all != Formed::No; ++i)
  {
    const bool given = i < use.written;
    Decl* holder = given ? use.of : templateDefaultHolder(use.of, i - enclosing);
    if (!holder)
      break; // (a pack at the end, or too few arguments: checkTemplateArgumentCount)
    auto* p = static_cast<TemplateParamDecl*>(holder->templateParams[i - enclosing]);
    const bool constant = isConstantParameter(p) && p->valueType && !p->isPack;
    if ((given && !constant) || !(writes(p, holder) & (WRITES_Forming | WRITES_Judged | WRITES_Compound | WRITES_MemberOf)))
      continue;
    Subst bound; // (the arguments of the parameters before it)
    for (size_t k = 0; k < i; ++k)
      if (const Ty* a = use.subst.find(params[k]))
        bound.pairs.push_back({k < enclosing || holder == use.of ? params[k] : holder->templateParams[k - enclosing], a});
    bound.addAround(&use.subst, params);
    if (constant) // (`template<typename T, typename T::Own N>`)
      look(holder, p->valueType, p, bound, [&](const TypeContext& inside, FormingNote&)
      { return typeForms(convertType(p->valueType, inside, 0)) ? Formed::Yes : Formed::No; });
    if (given)
      continue;
    // (`template<typename U, i32 M = 10 / N>` of a class template's N: the class's instance tells of the names in it, not of its value)
    if (constant && all == Formed::Yes && !mentionsBound(p->defaultArg, namesBefore(holder, p)) && mentionsBound(p->defaultArg, bound))
    {
      LocalStack own = parametersOf(holder, p);
      const TypeContext inside = contextOf(holder, own, &bound);
      const Ty* made = templateArgument(p->defaultArg, p, inside, 0, &bound);
      if ((!made || !made->isKnown()) && refusedName(holder, p->defaultArg, inside).empty())
      {
        all = Formed::Undecided;
        part = UnformedPart{holder, p->defaultArg, p, bound};
      }
    }
    look(holder, p->defaultArg, p, bound, [&](const TypeContext& inside, FormingNote& why) -> Formed
    {
      if (!constant) // (asked anew where the use has none: it may have been made while something it needs was)
        return typeForms(use.subst.find(params[i])) || typeForms(templateArgument(p->defaultArg, p, inside, 0, &bound)) ? Formed::Yes : Formed::No;
      // (made anew: the argument has its parameter's type already, which may not hold the value)
      const uint64_t cycles = valueCycles;
      constWhy().clear();
      const Ty* made = templateArgument(p->defaultArg, p, inside, 0, &bound);
      if (valueCycles != cycles && !(made && made->isKnown()))
        return Formed::No;
      const Formed formed = argumentForms(p->defaultArg, made, p, &bound, inside, 0, &why.why);
      const bool refused = formed != Formed::No && (!constantAccessible(p->defaultArg, made, holder, inside, 0, &why) ||
                                                    refusedUnder(p->defaultArg, inside));
      return refused ? Formed::No : formed;
    });
  }
  if (all == Formed::No || use.arguments != TemplateUse::Arguments::Known)
    return all;
  const bool alias = use.of->kind == NodeKind::UsingAliasDecl && (writes(use.of) & (WRITES_Forming | WRITES_Judged | WRITES_Compound | WRITES_MemberOf));
  const bool variable = !alias && use.source && use.source->type && (writes(use.source) & WRITES_Judged);
  Type* const own = alias ? static_cast<UsingAliasDecl*>(use.of)->type : variable ? use.source->type : nullptr;
  if (own)
    look(alias ? use.of : use.source, own, nullptr, alias ? use.subst : use.chosen, [&](const TypeContext& inside, FormingNote&)
    { return (alias && typeForms(use.type)) || typeForms(convertType(own, inside, 0)) ? Formed::Yes : Formed::No; });
  return all;
}

auto GlobalScope::Impl::templateUse(NamedType* t, Decl* def, const TypeContext& ctx, int depth) -> TemplateUse
{
  TemplateUse use;
  if (def->kind != NodeKind::VariableDecl)
  {
    use.part = &t->name.last();
    TypeContext asking = ctx;
    asking.templateUse = &use;
    use.type = convertType(t, asking, depth + 1);
    return use;
  }
  auto* v = static_cast<VariableDecl*>(def);
  const Subst classes = t->name.qualified() ? qualifierSubst(t->name, ctx, depth) : Subst();
  const Subst* around = classes.empty() ? ctx.subst : &classes;
  const std::optional<size_t> written = writtenArguments(t->name.last(), ctx, depth);
  use.source = variableTemplateSource(v, t->name.last(), ctx, depth, false, use.chosen, nullptr, &use.subst, around);
  if (!written || use.subst.empty())
    return use; // (an argument written is not known, or the template's constraints are not met)
  std::vector<const Ty*> args;
  for (const Subst::Pair& p : use.subst.pairs)
    args.push_back(p.type);
  use.of = v;
  use.written = std::min(*written, size_t(v->templateParams.size()));
  use.arguments = argumentsFormed(args);
  use.subst.addAround(around, v->templateParams);
  if (use.source)
    use.chosen.addAround(around, use.source->templateParams);
  return use;
}

auto GlobalScope::Impl::namesArguments(Node* value, const Subst& naming, const Decl* code) -> bool
{
  bool named = mentionsBound(value, naming);
  if (named || !code || code->kind != NodeKind::FunctionDecl)
    return named;
  forEachNode(value, [&](Node* n)
  {
    // (`sizeof(h)`: a type to the parser)
    const QualifiedName* name = n->kind == NodeKind::NameExpr ? &static_cast<NameExpr*>(n)->name
                              : n->kind == NodeKind::NamedType && static_cast<NamedType*>(n)->sizeofOperand ? &static_cast<NamedType*>(n)->name : nullptr;
    if (named || !name || !name->alone())
      return;
    for (const Decl* p : static_cast<const FunctionDecl*>(code)->params)
      if (const auto* param = p && p->kind == NodeKind::ParamDecl ? static_cast<const ParamDecl*>(p) : nullptr; param && param->name == name->parts[0].symbol)
        named = named || mentionsBound(param->type, naming);
  });
  return named;
}

auto GlobalScope::Impl::leavesPartsOut(Node* value) -> bool
{
  bool leaves = false;
  forEachNode(value, [&](Node* n)
  {
    const auto* b = n->kind == NodeKind::BinaryExpr ? static_cast<const BinaryExpr*>(n) : nullptr;
    leaves = leaves || n->kind == NodeKind::ConditionalExpr || (b && !b->isKeyword && (P(b->op) == P::AndAnd || P(b->op) == P::OrOr));
  });
  return leaves;
}

auto GlobalScope::Impl::readsNoConstant(Expr* e, const TypeContext& ctx, int depth) -> bool
{
  if (!e)
    return false;
  const Ty* t = e->ty ? types.unqualified(types.stripRef(e->ty)) : nullptr;
  const bool scalar = t && (t->isArithmetic() || t->kind == TyKind::Enum || t->kind == TyKind::Pointer || t->kind == TyKind::MemberPointer);
  switch (e->kind)
  {
    case NodeKind::ParenExpr: return readsNoConstant(static_cast<ParenExpr*>(e)->inner, ctx, depth);
    case NodeKind::ConditionalExpr: return readsNoConstant(static_cast<ConditionalExpr*>(e)->cond, ctx, depth);
    case NodeKind::CastExpr: return scalar && readsNoConstant(static_cast<CastExpr*>(e)->operand, ctx, depth);
    case NodeKind::NamedCastExpr: return scalar && readsNoConstant(static_cast<NamedCastExpr*>(e)->operand, ctx, depth);
    case NodeKind::FunctionalCastExpr:
    {
      const Span<Expr*> args = static_cast<FunctionalCastExpr*>(e)->args;
      return scalar && args.size() == 1 && readsNoConstant(args[0], ctx, depth);
    }
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<UnaryExpr*>(e);
      return !u->isKeyword && !u->postfix && (P(u->op) == P::Plus || P(u->op) == P::Minus || P(u->op) == P::Tilde || P(u->op) == P::Bang) &&
             readsNoConstant(u->operand, ctx, depth);
    }
    case NodeKind::BinaryExpr:
    {
      auto* b = static_cast<BinaryExpr*>(e);
      const bool both = !b->isKeyword && P(b->op) != P::AndAnd && P(b->op) != P::OrOr;
      return readsNoConstant(b->lhs, ctx, depth) || (both && readsNoConstant(b->rhs, ctx, depth));
    }
    case NodeKind::NameExpr:
    {
      Decl* d = static_cast<NameExpr*>(e)->resolved;
      if (!d || !scalar)
        return false;
      const QualifiedName& name = static_cast<NameExpr*>(e)->name;
      if (isVariableTemplate(d) && name.last().hasTemplateArgs) // (the specialization that its arguments pick)
      {
        const Lookup l = lookupQualified(name, ctx, depth);
        const Subst classes = name.qualified() ? qualifierSubst(name, ctx, depth) : Subst();
        VariableDecl* primary = l.overloads ? primaryVariableTemplate(l) : nullptr;
        Subst chosen;
        const Subst* around = classes.empty() ? ctx.subst : &classes;
        VariableDecl* source = primary ? variableTemplateSource(primary, name.last(), ctx, depth + 1, false, chosen, nullptr, nullptr, around) : nullptr;
        d = source ? source : d;
      }
      const Ty* declared = d->kind == NodeKind::ParamDecl || d->kind == NodeKind::VariableDecl ? declaredTypeOf(d, nullptr, 0) : nullptr;
      if (d->kind == NodeKind::ParamDecl)
        return declared && !declared->isReference();
      if (d->kind == NodeKind::VariableDecl && declared && declared->isReference()) // (what it refers to is read)
        return depth < 16 && readsNoConstant(static_cast<VariableDecl*>(d)->init, ctx, depth + 1);
      if (d->kind != NodeKind::VariableDecl || (d->flags & (DF_Constexpr | DF_Typedef)))
        return false;
      const bool field = d->parent && d->parent->kind == NodeKind::ClassDecl && !(d->flags & DF_Static);
      return field || !(types.stripRef(e->ty)->isConst || (d->flags & DF_Const) || (declared && (declared->isConst || declared->isReference())));
    }
    default: return false;
  }
}

auto GlobalScope::Impl::constantTaken(Node* value, NamedType* of, size_t part, size_t index, Decl* code, const Subst* naming, const TypeContext& ctx,
                                      int depth, FormingNote* note, Formed& all) -> void
{
  if (all == Formed::No || (naming && !namesArguments(value, *naming, code)))
    return;
  Formed one = constantForms(value, code, of, part, index, ctx, depth, note);
  if (one == Formed::Undecided && all == Formed::Yes && note)
    note->undecided = value;
  all = std::min(all, one);
}

auto GlobalScope::Impl::argumentTaken(NamedType* named, size_t part, size_t index, Decl* code, const Subst* naming, const TypeContext& ctx, int depth,
                                      FormingNote* note, Formed& all) -> void
{
  Node* a = named->name.parts[part].templateArgs[index];
  if (all != Formed::No)
    all = std::min(all, writtenForms(a, code, naming, ctx, depth, note));
  // (`Small<N>`, `Smalls<Ns...>`: a value that may be none of its parameter's type)
  auto namesConstant = [&] {
    if (aloneNamed(a) == UINT32_MAX)
      return false;
    const Node* name = a->kind == NodeKind::PackType ? static_cast<const PackType*>(a)->pattern : a;
    return isConstantParameter(lookupQualified(static_cast<const NamedType*>(name)->name, ctx, depth).decl);
  };
  // (`Small<isBig<T>>`: a variable template's)
  const QualifiedName* applied = all != Formed::No ? appliedAlone(a) : nullptr;
  const bool variable = applied && isVariableTemplate(throughUsing(lookupQualified(*applied, ctx, depth).decl, depth));
  if (a && a->kind == NodeKind::PackType && (mayBeConstant(a) || variable))
  {
    Type* pattern = static_cast<PackType*>(a)->pattern;
    if (!forEachElement(pattern, ctx, [&](const TypeContext& c) { constantTaken(pattern, named, part, index, code, naming, c, depth, note, all); }))
      all = Formed::No;
  }
  else if (mayBeConstant(a) || variable || namesConstant())
    constantTaken(a, named, part, index, code, naming, ctx, depth, note, all);
}

auto GlobalScope::Impl::writtenForms(Node* n, Decl* code, const Subst* naming, const TypeContext& ctx, int depth, FormingNote* note) -> Formed
{
  Formed all = Formed::Yes;
  if (!n)
    return all;
  auto in = [&](Node* x) {
    if (all != Formed::No)
      all = std::min(all, writtenForms(x, code, naming, ctx, depth, note));
  };
  const auto part = [&](TypeRole of, Type* t) {
    in(t);
    if (all != Formed::No && !roleForms(of, t, naming, ctx, depth, note))
      all = Formed::No;
  };
  const auto eachElement = [&](Type* pattern) {
    if (!isBarePack(pattern) && !forEachElement(pattern, ctx, [&](const TypeContext& c) {
          if (all != Formed::No)
            all = std::min(all, writtenForms(pattern, code, naming, c, depth, note));
        }))
      all = Formed::No; // (packs of two lengths)
  };
  switch (n->kind)
  {
    case NodeKind::NamedType:
    {
      auto* named = static_cast<NamedType*>(n);
      in(named->name.typeQualifier);
      for (size_t p = 0; p < named->name.parts.size(); ++p)
        for (size_t i = 0; i < named->name.parts[p].templateArgs.size(); ++i)
          argumentTaken(named, p, i, code, naming, ctx, depth, note, all);
      if (naming && !mentionsBound(named, *naming))
        return all;
      for (size_t p = 0; p < named->name.parts.size() && all != Formed::No; ++p)
        if (!expansionsFit(named, p, ctx, depth))
          return Formed::No;
      for (size_t p = 0; p < named->name.parts.size() && all != Formed::No; ++p)
        all = std::min(all, constraintsForm(named, p, ctx, depth, note));
      for (size_t p = 0; p < named->name.parts.size(); ++p)
        templateTaken(named, p, ctx, depth, note, all);
      if (all != Formed::No && code && !nameAccessible(named->name, named->token, code, naming, ctx, depth, note))
        return Formed::No;
      return all;
    }
    case NodeKind::DecltypeType:
    {
      Expr* e = static_cast<DecltypeType*>(n)->expr;
      if (!e || (naming && !mentionsBound(e, *naming)))
        return all;
      all = expressionTypesForm(e, code, naming, ctx, depth, note);
      // (one of a function's own signature is typed again with the parameters it names, its access checked: convertType)
      if (all == Formed::No || !code || ctx.function)
        return all;
      const Ty* type = nullptr;
      if (!expressionAccessible(e, code, ctx, note, &type))
        return Formed::No;
      if (!type && all == Formed::Yes)
      {
        if (note)
          note->undecided = n;
        return Formed::Undecided; // (too deep to follow)
      }
      // (`isMemberFunctionPointer<decltype(&T::parse)>` of a T without the member: the expression has no type. One that has none for
      // the sake of a constant that the compiler cannot compute, `VoidT<decltype(Num<T::value()>())>`, is not known to form.)
      return all == Formed::Yes && type && !type->isKnown() ? Formed::No : all;
    }
    case NodeKind::PointerType: part(TypeRole::Pointee, static_cast<PointerType*>(n)->pointee); return all;
    case NodeKind::LRefType: part(TypeRole::Referenced, static_cast<LRefType*>(n)->referenced); return all;
    case NodeKind::RRefType: part(TypeRole::Referenced, static_cast<RRefType*>(n)->referenced); return all;
    case NodeKind::ConstType: in(static_cast<ConstType*>(n)->inner); return all;
    case NodeKind::ArrayType:
      if (Expr* read = expressionReading(n, ctx)) // (`Num<TABLE[N]>`, `sizeof(x[N])`: a subscript, which may be 0)
        return expressionTypesForm(read, code, naming, ctx, depth, note);
      part(TypeRole::Element, static_cast<ArrayType*>(n)->element);
      if (Expr* size = static_cast<ArrayType*>(n)->size; size && size->kind != NodeKind::LiteralExpr)
        constantTaken(size, nullptr, 0, 0, code, naming, ctx, depth, note, all);
      return all;
    case NodeKind::FunctionType:
      if (Expr* read = expressionReading(n, ctx)) // (`Num<twice(TABLE[N])>`: a call)
        return expressionTypesForm(read, code, naming, ctx, depth, note);
      part(TypeRole::Result, static_cast<FunctionType*>(n)->result);
      for (Decl* p : static_cast<FunctionType*>(n)->params)
        if (auto* param = p && p->kind == NodeKind::ParamDecl ? static_cast<ParamDecl*>(p) : nullptr; param && param->isPack)
          eachElement(param->type); // (`i32 (*)(Small<sizeof(Ts)>...)`)
        else if (param)
          in(param->type);
      return all;
    case NodeKind::MemberPointerType:
      part(TypeRole::MemberClass, static_cast<MemberPointerType*>(n)->classType);
      part(TypeRole::Member, static_cast<MemberPointerType*>(n)->pointee);
      return all;
    case NodeKind::PackType: eachElement(static_cast<PackType*>(n)->pattern); return all;
    default: return all;
  }
}

auto GlobalScope::Impl::roleForms(TypeRole of, Type* t, const Subst* naming, const TypeContext& ctx, int depth, FormingNote* note) -> bool
{
  if (naming && !mentionsBound(t, *naming))
    return true; // (what the code around it tells)
  const std::string fault = roleFault(of, convertType(t, ctx, depth));
  if (note && !fault.empty())
    note->why = fault;
  return fault.empty();
}

auto GlobalScope::Impl::expressionTypesForm(Node* e, Decl* code, const Subst* naming, const TypeContext& ctx, int depth, FormingNote* note) -> Formed
{
  Formed all = Formed::Yes;
  auto expansion = [](Node* x) {
    auto* u = static_cast<UnaryExpr*>(x);
    return x->kind == NodeKind::FoldExpr || (x->kind == NodeKind::UnaryExpr && !u->isKeyword && u->postfix && P(u->op) == P::Ellipsis);
  };
  auto makesArray = [](Node* x) {
    const Type* made = x->kind == NodeKind::NewExpr ? static_cast<NewExpr*>(x)->type : nullptr;
    return made && made->kind == NodeKind::ArrayType;
  };
  std::function<void(Node*, const TypeContext&)> walk = [&](Node* root, const TypeContext& c) {
    auto ask = [&](Node* type, Node* at) {
      FormingNote why;
      Formed one = writtenForms(type, code, naming, c, depth, why.asked(note));
      if (note && one < all)
      {
        *note = why;
        note->undecided = why.undecided == type ? at : why.undecided;
      }
      all = std::min(all, one);
    };
    auto each = [&](Node* pattern) {
      if (pattern && all != Formed::No && !forEachElement(static_cast<Type*>(pattern), c, [&](const TypeContext& element) { walk(pattern, element); }))
        all = Formed::No; // (packs of two lengths)
    };
    forEachNodeExcept(root, [&](Node* x) {
      if (all == Formed::No)
        return;
      if (isTypeNode(x))
        ask(x, x);
      else if (makesArray(x))
      {
        // (how many `new i32[t.count]` makes is a value of the program, no constant: its type is the element's)
        auto* made = static_cast<NewExpr*>(x);
        auto* array = static_cast<ArrayType*>(made->type);
        ask(array->element, x);
        if (array->size)
          walk(array->size, c);
        for (Span<Expr*> values : {made->placement, made->args})
          for (Expr* value : values)
            walk(value, c);
      }
      else if (x->kind == NodeKind::FoldExpr)
      {
        each(static_cast<FoldExpr*>(x)->lhs);
        each(static_cast<FoldExpr*>(x)->rhs);
      }
      else if (expansion(x))
        each(static_cast<UnaryExpr*>(x)->operand);
      else if (const QualifiedName* name = x->kind == NodeKind::NameExpr ? &static_cast<NameExpr*>(x)->name : nullptr;
               name && (name->parts.size() > 1 || name->alone()))
      {
        // (whole with the arguments of a type or a variable, `InfoOf<T>()`, `countOf<T::count>`: which function's parameters
        // a function's are for, the call tells)
        const Decl* d = name->last().hasTemplateArgs
                          ? throughUsing(lookupQualified(*name, c, depth).decl, depth) : nullptr;
        NamedType written{};
        written.kind = NodeKind::NamedType;
        written.token = x->token;
        written.name = *name;
        if (!d || d->kind == NodeKind::FunctionDecl)
          --written.name.parts.count;
        if (!written.name.parts.empty())
          ask(&written, x);
      }
    }, [&](Node* x) { return isTypeNode(x) || expansion(x) || makesArray(x) || x->kind == NodeKind::LambdaExpr || x->kind == NodeKind::RequiresExpr; });
  };
  walk(e, ctx);
  return all;
}

auto GlobalScope::Impl::constantForms(Node* value, Decl* code, NamedType* of, size_t part, size_t index, const TypeContext& ctx, int depth,
                                      FormingNote* note) -> Formed
{
  auto typesForm = [&](Formed formed) {
    if (formed == Formed::No || isTypeNode(value)) // (a name read as a type: writtenForms looks at it as at one)
      return formed;
    std::string why = constWhy();
    formed = std::min(formed, expressionTypesForm(value, code, nullptr, ctx, depth, note));
    constWhy() = why;
    return formed == Formed::Yes && leavesPartsOut(value) && refusedUnder(value, ctx) ? Formed::No : formed;
  };
  constWhy().clear();
  // A variable template's value read while it is computed is no constant (valuesInProgress), so what reads it does not form.
  const uint64_t cycles = valueCycles;
  if (!of)
  {
    std::optional<int64_t> n = constEval(static_cast<Expr*>(value), ctx);
    if (!n && valueCycles != cycles)
      return Formed::No;
    // (one with a value need not form all the same: `u8 (*)[T().size]` of a T whose default constructor is deleted)
    Formed formed = n && *n <= 0 ? Formed::No : expressionForms(value, n ? nullptr : types.sizeType(), n.has_value(), ctx, depth);
    return formed != Formed::No && !constantAccessible(value, nullptr, code, ctx, depth, note) ? Formed::No : typesForm(formed);
  }
  // The parameter it is given to, and the arguments that parameter's type may name (`Check<T, &T::size>` of
  // `template<typename U, i32 (U::*)() const> struct Check`): those written before it, and an enclosing class's.
  QualifiedName name = of->name;
  name.parts.count = uint32_t(part + 1);
  Lookup l = lookupQualified(name, ctx, depth);
  Decl* primary = l.decl;
  if (primary && primary->kind == NodeKind::TemplateParamDecl)
  {
    const Ty* bound = ctx.subst ? ctx.subst->find(primary) : nullptr; // (a template template parameter's argument)
    primary = bound ? bound->decl : nullptr;
  }
  else if (primary && primary->kind == NodeKind::ClassDecl && l.overloads)
    if (Decl* p = primaryOf(*l.overloads))
      primary = p;
  if (Decl* p = primary && primary->kind == NodeKind::VariableDecl ? primaryVariableTemplate(l) : nullptr)
    primary = p;
  auto* param = static_cast<TemplateParamDecl*>(parameterFor(primary, index));
  if (param ? param->isType || !param->innerParams.empty() : uint8_t(value->kind) <= uint8_t(NodeKind::PackType))
    return Formed::Yes; // (given to a type's parameter: qualifiedNameForms tells)
  if (Expr* read = expressionReading(value, ctx)) // (`Num<TABLE[N]>`, `Num<twice(N || h.bad)>`)
    value = read;
  EarlierArguments earlier;
  NamedType outer{};
  if (Type* q = part > 0 && primary && enclosingParamCount(primary) > 0 ? writtenQualifier(name, of->token, outer) : nullptr)
    if (const Ty* t = convertType(q, ctx, depth); t && t->kind == TyKind::Class && !types.isDependent(t))
      for (const Subst::Pair& p : substFor(t).pairs)
        earlier.before.pairs.push_back(p);
  const Span<Node*>& written = of->name.parts[part].templateArgs;
  for (size_t k = 0; k < index; ++k)
    earlier.add(parameterFor(primary, k), templateArgument(written[k], parameterFor(primary, k), ctx, depth, earlier.get()));
  constWhy().clear();
  const Ty* made = templateArgument(value, param, ctx, depth, earlier.get());
  if (valueCycles != cycles && !(made && made->isKnown()))
    return Formed::No;
  if (value->kind == NodeKind::PackType) // (a pack by its name, `Smalls<Ns...>`)
  {
    const Ty* of = param && made && made->kind == TyKind::Pack ? constantParamType(param, earlier.get(), nullptr, depth) : nullptr;
    const auto narrows = [&](const Ty* e) { return !valueNarrowing(e, of).empty(); };
    return of && std::any_of(made->args.begin(), made->args.end(), narrows) ? Formed::No : Formed::Yes;
  }
  Formed formed = argumentForms(value, made, param, earlier.get(), ctx, depth);
  return formed != Formed::No && !constantAccessible(value, made, code, ctx, depth, note) ? Formed::No : typesForm(formed);
}

auto GlobalScope::Impl::argumentForms(Node* value, const Ty* made, Decl* param, const Subst* earlier, const TypeContext& ctx, int depth, std::string* mismatch) -> Formed
{
  bool known = made && made->isKnown();
  if (known && types.isDependent(made))
    return Formed::Yes; // (nothing tells yet)
  if (made && made->isRefused())
    return Formed::No;
  if (known && made->kind != TyKind::Value)
    return param ? Formed::No : Formed::Yes; // (a type, where a constant is asked for)
  std::string why = constWhy(); // (templateArgument's)
  if (known && made->isObjectValue() && value->kind == NodeKind::BraceInitExpr)
  {
    // `small<{300}>()` of an i8 member: the braces initialize the parameter, and a value that narrows there initializes nothing
    // ([temp.arg.nontype] 1, [dcl.init.list] 7). (Until 2026-12-31 it was the value cut to the member's type, silently.)
    Node* walked = nullptr;
    bool refused = false;
    std::string words;
    walkInSignature(value, ctx, walked, nullptr, true, nullptr, OperandOf::Constant, refused, &words, types.unqualified(made->inner));
    constWhy() = why;
    if (refused && mismatch)
      *mismatch = words.empty() ? "the braces do not initialize " + types.toString(made->inner, &symbols) : words;
    return refused ? Formed::No : Formed::Yes;
  }
  const Ty* target = param ? constantParamType(param, earlier, nullptr, depth) : nullptr;
  constWhy() = why;
  const Ty* to = target ? types.unqualified(types.stripRef(target)) : nullptr;
  if (to && (!to->isKnown() || types.isDependent(to) || mentionsUnknown(to) || to->kind == TyKind::Auto || isUndeducedClassTemplate(to)))
    target = to = nullptr;
  if (known)
  {
    if (!valueNarrowing(made, target).empty())
      return Formed::No;
    bool address = value->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(value)->isKeyword && P(static_cast<UnaryExpr*>(value)->op) == P::Amp;
    // (an address is no number: `Count<&global>` of a `template<i32 N>`)
    const bool number = to && !target->isReference() && (to->isArithmetic() || to->kind == TyKind::Enum);
    if (made->decl && to && (to->kind == TyKind::Pointer || to->kind == TyKind::MemberPointer || (to->kind == TyKind::Function && address) || number))
    {
      if (to->kind != TyKind::Function && pointerArgumentFits(types.unqualified(made->inner), to)) // (`&f` is no reference to f)
        return Formed::Yes;
      if (mismatch)
        *mismatch = types.toString(made->inner, &symbols) + " does not convert to " + types.toString(target, &symbols);
      return Formed::No;
    }
    if (made->decl || made->isObjectValue() || !to ||
        (value->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(value)->literalKind == TokenKind::Number && to->isArithmetic()))
      return Formed::Yes;
    // (a number, made of the parameter's type whatever its own is: a scoped enumerator for an integer, a 1 for an enumeration)
  }
  return expressionForms(value, target, known, ctx, depth, mismatch);
}

auto GlobalScope::Impl::expressionForms(Node* value, const Ty* target, bool known, const TypeContext& ctx, int depth, std::string* mismatch) -> Formed
{
  std::string why = constWhy();
  NameExpr named{};
  Expr* e = nullptr;
  switch (value->kind)
  {
    case NodeKind::NamedType:
      named.kind = NodeKind::NameExpr;
      named.token = value->token;
      named.name = static_cast<NamedType*>(value)->name;
      e = &named;
      break;
    case NodeKind::FunctionType: e = static_cast<FunctionType*>(value)->asCall; break;
    case NodeKind::ArrayType: e = static_cast<ArrayType*>(value)->asIndex; break;
    default: e = static_cast<Expr*>(value); break;
  }
  Node* walked = nullptr;
  bool refused = false; // (the evaluator may have a value all the same: `Num<T().size>` of a T whose default constructor is deleted)
  const Ty* t = walkInSignature(e, ctx, walked, nullptr, true, nullptr, OperandOf::Constant, refused);
  auto* const typed = static_cast<Expr*>(walked);
  constWhy() = why;
  if (refused)
    t = types.unknown();
  else if (known && (!t || !t->isKnown()))
    return Formed::Yes;
  if (!t)
    return Formed::Undecided; // (too deep to follow)
  if (!t->isKnown())
  {
    // The name of functions among which only a target's type chooses, one that is not known here, tells nothing either.
    Expr* operand = e->kind == NodeKind::UnaryExpr ? static_cast<UnaryExpr*>(e)->operand : e;
    bool functions = false;
    if (!target && operand && operand->kind == NodeKind::NameExpr)
    {
      const QualifiedName& name = static_cast<NameExpr*>(operand)->name;
      Lookup l = lookupQualified(name, ctx, depth);
      functions = l.decl && l.decl->kind == NodeKind::FunctionDecl && noFunctionOf(l, name, ctx, depth + 1, types.unknown()).empty();
    }
    // (nor does one that a type in it holds and the compiler cannot compute, whose reason stays: `Num<sizeof(Num<T::value()>())>`)
    if (functions || expressionTypesForm(e, nullptr, nullptr, ctx, depth, nullptr) == Formed::Undecided)
      return Formed::Undecided;
    constWhy() = why;
    return Formed::No;
  }
  if (types.isDependent(t))
    return Formed::Yes;
  if (target)
  {
    // A converted constant expression ([expr.const]): of the implicit conversions none from a floating value to an integer,
    // none from a pointer to bool and none between pointers but pointerArgumentFits'.
    const Ty* to = types.unqualified(types.stripRef(target));
    const Ty* from = types.unqualified(types.stripRef(t));
    auto pointer = [](const Ty* p) { return p->kind == TyKind::Pointer || p->kind == TyKind::MemberPointer; };
    bool converts;
    if (to->kind == TyKind::Function && e->kind == NodeKind::NameExpr) // (a reference to a function; the type of its name is a pointer's)
    {
      from = from->kind == TyKind::Pointer ? from->inner : from;
      converts = from == to || losesNoexcept(from, to);
    }
    else
    {
      from = types.decay(from);
      converts = conversionRank(argumentType(typed, t, types), target) < NotViable && (!pointer(from) || !pointer(to) || pointerArgumentFits(from, to)) &&
                 (from->kind != TyKind::Float || to->kind == TyKind::Float || to->kind == TyKind::Class) &&
                 (to != types.boolType() || (!pointer(from) && from->kind != TyKind::Nullptr));
    }
    // (a reference parameter's names a variable with static storage (objectArgumentOf): a value converts to none, a part of a variable not yet)
    const bool unnamed = !known && target->isReference() && to->kind != TyKind::Function;
    converts = converts && !unnamed;
    if (!converts && specializationsTell(typed, ctx, depth))
      return Formed::Yes; // (nothing tells yet)
    if (!converts && mismatch)
      *mismatch = types.toString(from, &symbols) + (unnamed ? " that names no whole variable with static storage" : "") + " does not convert to " +
                  types.toString(target, &symbols);
    if (!converts)
      return Formed::No;
  }
  return known ? Formed::Yes : readsNoConstant(typed, ctx, depth) ? Formed::No : Formed::Undecided;
}

auto GlobalScope::Impl::qualifiedNameForms(NamedType* n, const TypeContext& ctx, int depth) -> bool
{
  if (typeForms(convertType(n, ctx, depth)))
    return true; // (a dependent one too: nothing tells yet)
  if (n->typename_)
    return false;
  Lookup l = lookupQualified(n->name, ctx, depth);
  return l.found == Found::Dependent || (l.found != Found::No && (l.decl || l.overloads));
}

namespace
{
  // What a specialization's written argument names that must form once its parameters are deduced (namesForm), through every type
  // and template argument list it holds: the decltypes (`void_t<decltype(static_cast<T*>(nullptr)->size())>`) and the qualified
  // names of types (`void_t<typename T::type>`), which an alias template's arguments may hold and its type drop; those written
  // without `typename` (`void_t<T::type>`: kpp needs it nowhere), a type's or a constant's (`EnableIf<T::big>`); and the
  // expansions, whose patterns name theirs for each element.
  struct WrittenTypeNames
  {
    std::vector<Type*> forming;
    std::vector<NamedType*> unmarked;
    std::vector<Type*> expanded; // (patterns)

    void in(Node* n, int depth = 0)
    {
      if (!n || depth > 32)
        return;
      switch (n->kind)
      {
        case NodeKind::DecltypeType: forming.push_back(static_cast<DecltypeType*>(n)); return;
        case NodeKind::NamedType:
        {
          auto* named = static_cast<NamedType*>(n);
          if (named->name.parts.size() > 1 || named->name.typeQualifier)
          {
            if (named->typename_)
              forming.push_back(named);
            else
              unmarked.push_back(named);
          }
          for (const NamePart& part : named->name.parts)
            for (Node* a : part.templateArgs)
              in(a, depth + 1);
          return;
        }
        case NodeKind::PointerType: in(static_cast<PointerType*>(n)->pointee, depth + 1); return;
        case NodeKind::LRefType: in(static_cast<LRefType*>(n)->referenced, depth + 1); return;
        case NodeKind::RRefType: in(static_cast<RRefType*>(n)->referenced, depth + 1); return;
        case NodeKind::ConstType: in(static_cast<ConstType*>(n)->inner, depth + 1); return;
        case NodeKind::ArrayType: in(static_cast<ArrayType*>(n)->element, depth + 1); return;
        case NodeKind::FunctionType:
          in(static_cast<FunctionType*>(n)->result, depth + 1);
          for (Decl* p : static_cast<FunctionType*>(n)->params)
            in(p, depth + 1);
          return;
        case NodeKind::ParamDecl:
          if (static_cast<ParamDecl*>(n)->isPack)
            expanded.push_back(static_cast<ParamDecl*>(n)->type);
          else
            in(static_cast<ParamDecl*>(n)->type, depth + 1);
          return;
        case NodeKind::MemberPointerType:
          in(static_cast<MemberPointerType*>(n)->classType, depth + 1);
          in(static_cast<MemberPointerType*>(n)->pointee, depth + 1);
          return;
        case NodeKind::PackType: expanded.push_back(static_cast<PackType*>(n)->pattern); return;
        default: return;
      }
    }
  };
}

auto GlobalScope::Impl::namesForm(Node* n, Decl* c, const TypeContext& ctx, int depth) -> bool
{
  WrittenTypeNames names;
  names.in(n);
  for (Type* d : names.forming)
    if (const Ty* t = convertType(d, ctx, depth); !t || !t->isKnown() || types.isDependent(t) || mentionsUnknown(t) || namesMissingMember(t))
      return false;
  for (NamedType* u : names.unmarked)
    if (qualifierNamesParam(u, c->templateParams) && !qualifiedNameForms(u, ctx, depth))
      return false;
  // (Until 2026-12-26 an expansion's pattern with the whole pack for its element, which an empty pack has none of: `Kind<Row<Ts...>,
  // Row<typename Id<Ts>::Type...>>` did not match Kind<Row<>, Row<>>, silently.)
  for (Type* pattern : names.expanded)
  {
    bool form = true;
    if (!forEachElement(pattern, ctx, [&](const TypeContext& element) { form = form && namesForm(pattern, c, element, depth); }) || !form)
      return false;
  }
  return true;
}

auto GlobalScope::Impl::variableConstraintsHold(VariableDecl* v, const Subst& s) -> std::optional<bool>
{
  OrdinaryLayout ordinary; // (constraintsHold's)
  bool unknownYet = false;
  for (Decl* tp : v->templateParams)
    if (tp && tp->kind == NodeKind::TemplateParamDecl)
    {
      std::optional<bool> holds = typeConstraintHolds(static_cast<TemplateParamDecl*>(tp), v, s, 1);
      if (holds && !*holds)
        return false;
      unknownYet = unknownYet || !holds;
    }
  if (v->requiresClause)
  {
    std::optional<bool> holds = constraintValue(v->requiresClause, v, s);
    if (holds && !*holds)
      return false;
    unknownYet = unknownYet || !holds;
  }
  return unknownYet ? std::nullopt : std::optional<bool>(true);
}

auto GlobalScope::Impl::variableSpecialization(VariableDecl* primary, const std::vector<const Ty*>& args, const Subst* enclosing, Subst& out,
                                                std::vector<Decl*>& tied) -> VariableDecl*
{
  if (primary->name.empty())
    return primary;
  for (const Ty* a : args)
    if (!a || !a->isKnown() || types.isDependent(a))
      return primary;
  // Its specializations: the declarations of its name where it is, in a file with private names beyond them too
  // (forEachDeclarationAt; until 2026-12-01 the private names' alone there, none, and `width<f64>` was the template's 4
  // where `template<> constexpr i32 width<f64> = 8;` gives 8, silently).
  std::vector<Decl*> beside;
  forEachDeclarationOf(primary, primary->name.last().symbol, [&](Decl* d) { beside.push_back(d); });
  std::vector<Decl*> partials;
  std::vector<std::vector<const Ty*>> arguments; // (the arguments deduced for the parameters of each)
  for (Decl* d : beside)
  {
    if (!d || d == primary || d->kind != NodeKind::VariableDecl)
      continue;
    auto* v = static_cast<VariableDecl*>(d);
    if (v->name.empty() || !v->name.last().hasTemplateArgs)
      continue;
    if (v->templateParams.empty())
    {
      if (!specializedFor(v, primary, args, 0, enclosing))
        continue;
      out = {}; // (an explicit specialization is that instance: no partial one is asked)
      return v;
    }
    // As a class template's partial specializations ([temp.spec.partial] is of both). Until 2026-12-26 by a matching of its own:
    // `template<typename T> constexpr i32 v<T*> = 2;` of a `template<typename T, typename U = i32> constexpr i32 v = 1;` was
    // never taken, nor one with an expansion such as `v<Opt<Ts>...>`, silently.
    std::vector<const Ty*> deduced;
    if (!matchPatterns(v, primary, args, deduced, 0, enclosing))
      continue;
    // Its constrained template parameters' constraints and its requires clause, for the arguments deduced, as a class's
    // partial specialization's ([temp.spec.partial.match] 2, matchSpecialization): until 2026-11-10 never checked (the
    // requires clause was dropped), so `template<Integral T> constexpr int v<T> = 1;` matched a double, silently.
    Subst own = enclosing ? *enclosing : Subst{};
    for (size_t i = 0; i < deduced.size(); ++i)
      own.pairs.push_back({v->templateParams[i], deduced[i]});
    std::optional<bool> holds = variableConstraintsHold(v, own);
    if (!holds)
      reportCheckerError(v->file, v->token, "the constraints of a partial specialization of " + debugName(primary->name.last().symbol) +
                                                " cannot be evaluated for its arguments");
    if (!holds || !*holds)
      continue;
    partials.push_back(v);
    arguments.push_back(std::move(deduced));
  }
  if (partials.empty())
    return primary;
  const size_t best = mostSpecialized(partials, primary, 0, tied);
  if (tied.size() > 1)
    return nullptr;
  for (size_t i = 0; i < arguments[best].size(); ++i)
    out.pairs.push_back({partials[best]->templateParams[i], arguments[best][i]});
  return static_cast<VariableDecl*>(partials[best]);
}

auto GlobalScope::Impl::isTypeNode(Node* n) -> bool
{
  switch (n->kind)
  {
    case NodeKind::NamedType: case NodeKind::PointerType: case NodeKind::LRefType: case NodeKind::RRefType: case NodeKind::ConstType:
    case NodeKind::ArrayType: case NodeKind::FunctionType: case NodeKind::DecltypeType: case NodeKind::AutoType: case NodeKind::BuiltinType:
    case NodeKind::MemberPointerType: case NodeKind::PackType:
      return true;
    default: return false;
  }
}

auto GlobalScope::Impl::traitArgs(const NamePart& part, const TypeContext& ctx, int depth) -> std::vector<const Ty*>
{
  std::vector<const Ty*> args;
  bool instanceOf = part.symbol != UINT32_MAX && symbols.name(part.symbol) == "isInstanceOf";
  for (Node* a : part.templateArgs)
  {
    if (!isTypeNode(a))
      return {};
    if (instanceOf && args.size() == 1 && a->kind == NodeKind::NamedType && !static_cast<NamedType*>(a)->name.last().hasTemplateArgs)
    {
      // `isInstanceOf<T, std::Vector>`: a class template named without arguments is the template itself, its class
      // without arguments, as a template template parameter binds it (deduce). A template template parameter is
      // converted as any name, to what it is bound to.
      const QualifiedName& name = static_cast<NamedType*>(a)->name;
      if (const Ty* named = templateGiven(name, lookupQualified(name, ctx, depth + 1), ctx, depth); named && named->decl && named->decl->kind == NodeKind::ClassDecl)
      {
        args.push_back(named);
        continue;
      }
    }
    const Ty* t = partType(static_cast<Type*>(a), ctx, depth);
    if (t && t->kind == TyKind::Pack)
    {
      for (const Ty* element : t->args)
        args.push_back(element); // `Args...` bound to a pack: its elements
      continue;
    }
    if (!t || !t->isKnown() || types.isDependent(t))
      return {};
    args.push_back(t);
  }
  return args;
}

auto GlobalScope::Impl::enumUnderlyingType(const Ty* e, const TypeContext& ctx, int depth) -> const Ty*
{
  EnumeratorsFound found;
  if (sizeNotKnownYet(e, true))
    return types.unknown();
  if (const Ty* u = declaredUnderlying(types.unqualified(e), nullptr, &found); found.forThisAsker)
  {
    noteOwnSize(found.forThisAsker, types.unqualified(e), true, 0);
    return types.unknown();
  }
  else if (u && u->isKnown())
    return u; // (of an instance, and off Windows one as wide as its enumerators)
  Decl* def = e->decl;
  if (def && def->kind == NodeKind::EnumDecl && !def->ownScope)
  {
    Entry entry{def, nullptr};
    if (Scope* s = scopeOfEntry(entry, 0))
      def = s->owner;
  }
  if (!def || def->kind != NodeKind::EnumDecl || !static_cast<EnumDecl*>(def)->underlying)
    return types.intType();
  DeclContext dc;
  declContextFor(def, dc);
  TypeContext own{dc.scope, &dc.params, ctx.subst, def->file ? def->file->tokens : nullptr, def->file ? def->file->text : std::string_view()};
  return convertType(static_cast<EnumDecl*>(def)->underlying, own, depth + 1);
}

auto GlobalScope::Impl::isTypeTraitName(uint32_t symbol) -> bool
{
  std::string_view name = symbols.name(symbol);
  return name == "RemoveConst" || name == "RemoveCv" || name == "RemoveReference" || name == "RemoveExtent" || name == "RemoveAllExtents" ||
         name == "RemovePointer" ||
         name == "Decay" || name == "UnderlyingType" || name == "AddConst" || name == "AddPointer" || name == "AddLvalueReference" ||
         name == "AddRvalueReference" || name == "RemoveCvRef" ||
         name == "Conditional" || name == "EnableIf" || name == "VariantAlternative";
}

// (a trait is named with its arguments: asked first, before its name is compared with every trait's)
static bool writesArguments(const QualifiedName& name)
{
  return !name.empty() && name.last().hasTemplateArgs && name.last().symbol != UINT32_MAX;
}

auto GlobalScope::Impl::typeTraitPart(const QualifiedName& name, Scope* scope, const LocalStack* locals, int depth) -> const NamePart*
{
  return traitPart(name, writesArguments(name) && isTypeTraitName(name.last().symbol), scope, locals, depth);
}

auto GlobalScope::Impl::boolTraitPart(const QualifiedName& name, Scope* scope, const LocalStack* locals, int depth) -> const NamePart*
{
  return traitPart(name, writesArguments(name) && isBoolTraitName(name.last().symbol), scope, locals, depth);
}

auto GlobalScope::Impl::traitPart(const QualifiedName& name, bool isTrait, Scope* scope, const LocalStack* locals, int depth) -> const NamePart*
{
  if (!isTrait)
    return nullptr;
  if (!stdScope)
    return name.parts.size() == 1 ? &name.parts[0] : nullptr;
  if (name.parts.size() == 2 && name.parts[0].symbol == symStd)
    return &name.parts[1];
  if (name.parts.size() != 1)
    return nullptr;
  Lookup l = lookupUnqualified(name.parts[0].symbol, name.global ? &root : scope, locals, depth + 1);
  // (`using UnderlyingType = UnderlyingType<E>;` in a function: the alias it declares is no template of the name)
  return l.decl && !l.decl->templateParams.empty() && !(l.decl->file && l.decl->file->isLibrary) ? nullptr : &name.parts[0];
}

// A trait's constant argument (Conditional's and EnableIf's condition, VariantAlternative's index) that the parser read as a
// type and as an expression, not knowing what its names are: `bool(flag)` and `isWide(n)` (FunctionType::asCall),
// `table[2]` (ArrayType::asIndex). The expression, as templateArgument takes it for a constant parameter: until 2026-12-14
// the type, no constant, so `std::Conditional<bool(flag), A, B>` was no type (Blender's Eigen: ref_selector's
// `bool(traits<T>::Flags& NestByRefBit)`, Matrix's Nested).
static Node* constantReading(Node* arg)
{
  if (arg && arg->kind == NodeKind::FunctionType && static_cast<FunctionType*>(arg)->asCall)
    return static_cast<FunctionType*>(arg)->asCall;
  if (arg && arg->kind == NodeKind::ArrayType && static_cast<ArrayType*>(arg)->asIndex)
    return static_cast<ArrayType*>(arg)->asIndex;
  return arg;
}

auto GlobalScope::Impl::typeTrait(const NamePart& part, const TypeContext& ctx, int depth) -> const Ty*
{
  std::string_view name = symbols.name(part.symbol);
  if (!isTypeTraitName(part.symbol))
    return nullptr;
  if (name == "Conditional" || name == "EnableIf")
  {
    // Conditional<c, A, B> is A or B; EnableIf<c, T = void> is T when c holds (and no type at all
    // otherwise, which removes an overload the way std::enable_if does).
    if (part.templateArgs.empty())
      return types.unknown();
    const Ty* c = templateArgument(constantReading(part.templateArgs[0]), nullptr, ctx, depth);
    if (!c || c->kind != TyKind::Value)
      return types.unknown(); // dependent still: settled under the instantiation
    if (name == "Conditional")
    {
      if (part.templateArgs.size() != 3 || !isTypeNode(part.templateArgs[1]) || !isTypeNode(part.templateArgs[2]))
        return types.unknown();
      return partType(static_cast<Type*>(part.templateArgs[c->value ? 1 : 2]), ctx, depth + 1);
    }
    if (!c->value)
      return types.unknown();
    if (part.templateArgs.size() == 1)
      return types.voidType();
    return isTypeNode(part.templateArgs[1]) ? partType(static_cast<Type*>(part.templateArgs[1]), ctx, depth + 1) : types.unknown();
  }
  if (name == "VariantAlternative")
  {
    // VariantAlternative<I, U>: the type of the typed union U's I-th alternative (design.md 8.5), or of a
    // std::Variant<Ts...>, the I-th of Ts (docs/stdlib/variant.md), as std::variant_alternative_t<I, V> is of a variant.
    if (part.templateArgs.size() != 2 || !isTypeNode(part.templateArgs[1]))
      return types.unknown();
    const Ty* index = templateArgument(constantReading(part.templateArgs[0]), nullptr, ctx, depth);
    const Ty* u = partType(static_cast<Type*>(part.templateArgs[1]), ctx, depth + 1);
    if (!index || index->kind != TyKind::Value || !u || !u->isKnown() || types.isDependent(u))
      return types.unknown(); // dependent still: settled under the instantiation
    u = types.unqualified(types.stripRef(u));
    if (u->kind == TyKind::Class && u->decl && u->decl == variantDecl())
    {
      Span<const Ty*> of = u->args.size() == 1 && u->args[0] && u->args[0]->kind == TyKind::Pack ? u->args[0]->args : u->args;
      return index->value >= 0 && uint64_t(index->value) < of.size() ? of[size_t(index->value)] : types.unknown();
    }
    ClassDecl* def = u->kind == TyKind::Class ? classDefinition(u) : nullptr;
    if (!def || !def->isTypedUnion || index->value < 0 || uint64_t(index->value) >= def->alternatives.size())
      return types.unknown();
    Decl* alt = def->alternatives[size_t(index->value)];
    if (alt->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(alt)->voidAlternative)
      return types.voidType(); // (`{Stop, void}`: no value, its storage the union's __Void)
    Subst s = substFor(u);
    return declaredTypeOf(alt, s.empty() ? nullptr : &s, depth + 1);
  }
  if (part.templateArgs.size() != 1 || !isTypeNode(part.templateArgs[0]))
    return types.unknown();
  const Ty* t = partType(static_cast<Type*>(part.templateArgs[0]), ctx, depth + 1);
  if (!t || !t->isKnown())
    return t;
  // Of a dependent type, the trait applied once the type is known: substitute applies it (a pack's elements each), and a
  // deduction reads nothing through it, as through C++'s `typename std::remove_reference<T>::type` ([temp.deduct.type] 5.1).
  // Until 2026-11-30 the type itself, so a function template's parameter `std::RemoveReference<U>* hint`, typed under the
  // deduced arguments by substitution, was a `U*`: given an i32 lvalue, U is i32& and the parameter no pointer to i32, the
  // template no candidate, and `f(n, &n)` beside an `f(f64, const void*)` took that one, silently (501 for clang's 6), and
  // the parameter deduced U on its own (spec templates/type_trait_of_a_deduced_parameter).
  auto of = [&](const Ty* x) -> const Ty*
  {
    if (!x || !x->isKnown())
      return x;
    if (types.isDependent(x))
    {
      TypeContext unbound = ctx;
      unbound.subst = nullptr;
      if (!ctx.subst || !traitOfForm(part.symbol, x, convertType(static_cast<Type*>(part.templateArgs[0]), unbound, depth + 1), *ctx.subst))
        return types.dependentTrait(x, part.symbol);
    }
    const Ty* r = applyTypeTrait(part.symbol, x, ctx, depth);
    return r ? r : types.unknown();
  };
  // Of a pack (`std::Decay<VarTypes>...` with VarTypes bound): the trait of each element. (Until 2026-11-30 the pack as it
  // was: Unreal's TDelegate::CreateStatic, `TIdentity_T<R (*)(ParamTypes..., std::Decay<VarTypes>...)> InFunc` given an
  // FString lvalue for `VarTypes&&... Vars`, wanted a function taking an FString&.)
  if (t->kind == TyKind::Pack)
  {
    std::vector<const Ty*> elements;
    for (const Ty* e : t->args)
      elements.push_back(of(e));
    return types.pack(Span<const Ty*>{elements.data(), uint32_t(elements.size())});
  }
  return of(t);
}

auto GlobalScope::Impl::applyTypeTrait(uint32_t symbol, const Ty* t, const TypeContext& ctx, int depth) -> const Ty*
{
  std::string_view name = symbols.name(symbol);
  // (an array's qualifiers are its elements', [basic.type.qualifier] 3: `const u8[4]` is u8[4], as std::remove_cv_t has it;
  // until 2026-12-01 it stayed `const u8[4]`, silently, and RemoveConst took volatile off too)
  if (name == "RemoveConst")
    return arrayQualifiersOff(types.qualified(types.unqualified(t), false, t->isVolatile), true, false);
  if (name == "RemoveCv")
    return arrayQualifiersOff(types.unqualified(t), true, true);
  if (name == "RemoveReference")
    return types.stripRef(t);
  if (name == "RemoveCvRef")
    return arrayQualifiersOff(types.unqualified(types.stripRef(t)), true, true);
  if (name == "RemoveExtent")
    return t->kind == TyKind::Array ? t->inner : t;
  if (name == "RemoveAllExtents") // (std::remove_all_extents_t: every array's, `int[2][3]` is int)
  {
    for (int levels = 0; t->kind == TyKind::Array && levels < 64; ++levels)
      t = t->inner;
    return t;
  }
  if (name == "RemovePointer")
    return t->kind == TyKind::Pointer ? t->inner : t;
  if (name == "AddConst")
    return types.qualified(t, true, false);
  // (what no pointer or reference is made of is itself: void of a reference, a member function's type of both, [meta.trans.ref])
  if (name == "AddPointer")
    return fitsRole(TypeRole::Pointee, types.stripRef(t)) ? types.pointer(types.stripRef(t)) : t;
  if (name == "AddLvalueReference")
    return fitsRole(TypeRole::Referenced, t) ? types.lref(t) : t;
  if (name == "AddRvalueReference")
    return fitsRole(TypeRole::Referenced, t) ? types.rref(t) : t;
  if (name == "Decay")
    return fitsRole(TypeRole::Pointee, types.stripRef(t)) ? types.decay(t) : types.stripRef(t);
  if (name == "UnderlyingType")
    return t->kind == TyKind::Enum ? enumUnderlyingType(t, ctx, depth) : t;
  return nullptr;
}

auto GlobalScope::Impl::traitOfForm(uint32_t symbol, const Ty* x, const Ty* written, const Subst& s) -> bool
{
  if ((x->kind != TyKind::Class && x->kind != TyKind::Pointer) || symbols.name(symbol) == "UnderlyingType")
    return false;
  std::vector<Decl*> bound;
  for (const Subst::Pair& p : s.pairs)
    bound.push_back(p.param);
  return !types.isDependentBeside(written, Span<Decl*>{bound.data(), uint32_t(bound.size())});
}

auto GlobalScope::Impl::isArithmeticKind(const Ty* t) -> bool
{
  return t->kind == TyKind::Int || t->kind == TyKind::Char || t->kind == TyKind::Bool || t->kind == TyKind::Float || t->kind == TyKind::Enum;
}

auto GlobalScope::Impl::compositePointer(const Ty* a, const Ty* b) -> const Ty*
{
  if (a->kind == TyKind::MemberPointer && b->kind == a->kind)
  {
    if (!a->inner || !b->inner || a->args.empty() || b->args.empty())
      return nullptr;
    const Ty* member = losesNoexcept(a->inner, b->inner)   ? b->inner
                       : losesNoexcept(b->inner, a->inner) ? a->inner
                                                           : cvCombined(a->inner, b->inner);
    const Ty* ofA = types.unqualified(a->args[0]), *ofB = types.unqualified(b->args[0]);
    const Ty* of = ofA == ofB || derivesFrom(ofA, ofB) ? ofA : derivesFrom(ofB, ofA) ? ofB : nullptr;
    return member && of ? types.memberPointer(member, of) : nullptr;
  }
  if (a->kind != TyKind::Pointer || b->kind != TyKind::Pointer || !a->inner || !b->inner)
    return nullptr;
  // (until 2026-12-23 none of `f32 (*)[4]` and `const f32 (*)[4]`, nor of `i32**` and `const i32* const*`)
  if (const Ty* pointee = cvCombined(a->inner, b->inner))
    return types.pointer(pointee);
  const Ty* pa = types.unqualified(a->inner);
  const Ty* pb = types.unqualified(b->inner);
  const Ty* pointee = nullptr;
  if (pa == pb || pb->kind == TyKind::Void || losesNoexcept(pa, pb))
    pointee = pb;
  else if (pa->kind == TyKind::Void || losesNoexcept(pb, pa))
    pointee = pa;
  else if (pa->kind == TyKind::Class && pb->kind == TyKind::Class && !(pa->decl == pb->decl && (types.isDependent(pa) || types.isDependent(pb))))
    pointee = derivesFrom(pa, pb) ? pb : derivesFrom(pb, pa) ? pa : nullptr;
  if (!pointee)
    return nullptr;
  return types.pointer(types.qualified(pointee, a->inner->isConst || b->inner->isConst, a->inner->isVolatile || b->inner->isVolatile));
}

auto GlobalScope::Impl::cvCombined(const Ty* a, const Ty* b) -> const Ty*
{
  if (a == b)
    return a;
  if (!a || !b || a->kind != b->kind)
    return nullptr;
  if (a->kind == TyKind::Array)
  {
    if (types.arrayLike(a, b->inner) != b)
      return nullptr; // (of another bound)
    const Ty* element = cvCombined(a->inner, b->inner);
    return element ? types.arrayLike(a, element) : nullptr;
  }
  const Ty* ua = types.unqualified(a), *ub = types.unqualified(b);
  const Ty* made = ua;
  if (ua != ub)
  {
    const Ty* inner = a->kind == TyKind::Pointer ? cvCombined(a->inner, b->inner) : nullptr;
    if (!inner)
      return nullptr;
    made = types.qualified(types.pointer(inner), true, false);
  }
  return types.qualified(made, a->isConst || b->isConst, a->isVolatile || b->isVolatile);
}

auto GlobalScope::Impl::derivesFrom(const Ty* derived, const Ty* base, int depth) -> bool
{
  if (!derived || !base || depth > maxNestedLevels)
    return false;
  // A lambda's closure type is a class too, a base of a class that names it (`template<class F> struct Holder : F`): the
  // closure itself, or a class whose bases reach it.
  if (base->kind == TyKind::Lambda && derived->kind == TyKind::Lambda)
    return types.unqualified(derived) == types.unqualified(base);
  if (derived->kind != TyKind::Class || (base->kind != TyKind::Class && base->kind != TyKind::Lambda))
    return false;
  // The class itself; either's arguments unknown or dependent, the template. Another instance of the template is one of its
  // bases or none: `struct Rank<N> : Rank<N - 1>`, `class Icon<TBase> : public TBase` of an Icon. Until 2026-12-21 never one,
  // so that pick(Rank<2>()) called pick(Rank<0>) beside pick(Rank<1>), silently.
  if (derived->decl == base->decl && (!TypeTable::ofInstance(derived) || !TypeTable::ofInstance(base) || types.isDependent(derived) || types.isDependent(base) ||
                                      types.unqualified(derived) == types.unqualified(base)))
    return true;
  Decl* def = derived->decl;
  if (def && def->kind == NodeKind::ClassDecl && !def->ownScope)
  {
    Entry e{def, nullptr};
    Scope* s = scopeOfEntry(e, 0);
    def = s ? s->owner : def;
  }
  if (!def || def->kind != NodeKind::ClassDecl)
    return false;
  // The bases as the instantiation's arguments make them (`Const<Color> : Conditional<..., Value<T>, T>`
  // derives from Color, which the class template alone cannot tell).
  for (const Ty* bt : directBaseInstances(types.unqualified(derived), def->ownScope, 0)) // (a pack of bases: each element)
    if (bt && derivesFrom(bt, base, depth + 1))
      return true;
  return false;
}

auto GlobalScope::Impl::isExplicit(FunctionDecl* f, const Subst* subst) -> bool
{
  if ((f->flags & DF_Implicit) && implicitUsesOn())
    noteImplicitAsked(f->file, f->token); // (whatever the answer: --implicit-uses)
  // Explicit by default (but in the C++ a conversion reads): what converts says so, `implicit` or
  // `implicit(cond)` (kept as an explicit condition, below); a copy, a move and a default constructor are never
  // conversions (design.md "Explicit by default", rules 2 and 6). An `explicit(cond)` not yet written as
  // `implicit` keeps its condition beside its error (checkConversionMark): the game's FixedPointNumberTemplate's
  // `explicit(Explicit)` made every MapPosition(1, 2) "no constructor takes" (17,000 errors where one says why).
  if (explicitByDefaultOn() && !(f->flags & DF_Implicit) && !f->explicitCondition && (f->flags & (DF_Constructor | DF_Conversion)) && !neverConversion(f))
    return true;
  if (!(f->flags & DF_Explicit))
    return false;
  if (!f->explicitCondition)
    return true;
  const auto compute = [&]
  {
    DeclContext dc;
    declContextFor(f, dc);
    ParsedFile* file = f->file;
    TypeContext ctx{dc.scope, &dc.params, subst, file ? file->tokens : nullptr, file ? file->text : std::string_view()};
    std::optional<int64_t> v = constEval(f->explicitCondition, ctx, 0);
    return !v || *v != 0; // unknown: explicit, the safe side
  };
  return declaredInFunction(f) ? compute() : askedOnce({Question::Explicit, f, subst}, compute);
}

auto GlobalScope::Impl::isNoexcept(FunctionDecl* f, const Subst* subst) -> std::optional<bool>
{
  if (!(f->flags & DF_Noexcept))
    return defaultedWhereDeclared(f) ? defaultedNothrow(f, subst) : std::optional<bool>(false);
  if (!f->noexceptCondition)
    return true;
  DeclContext dc;
  declContextFor(f, dc);
  ParsedFile* file = f->file;
  TypeContext ctx{dc.scope, &dc.params, subst, file ? file->tokens : nullptr, file ? file->text : std::string_view()};
  ctx.function = f; // (its parameters, which `noexcept(noexcept(a = b))` names)
  pushFunctionParams(f, dc.params); // (and a pack among them that an expansion in the condition names)
  std::optional<int64_t> v = constEval(f->noexceptCondition, ctx, 0);
  if (!v)
    return std::nullopt;
  return *v != 0;
}

namespace
{
// The key of an answer that traitValue keeps: the trait's name and the addresses of the types it is asked of, on the stack where
// they fit (an answer is looked up far more often than it is computed).
struct TraitKey
{
  TraitKey(std::string_view name, const std::vector<const Ty*>& a)
  {
    const size_t types = a.size() * sizeof(const Ty*), size = name.size() + 1 + types;
    char* at = room;
    if (size > sizeof room)
    {
      longer.resize(size);
      at = longer.data();
    }
    memcpy(at, name.data(), name.size());
    at[name.size()] = '\0';
    if (types)
      memcpy(at + name.size() + 1, a.data(), types);
    text = std::string_view(at, size);
  }

  TraitKey(const TraitKey&) = delete;

  std::string_view text;
  std::string longer;
  char room[96];
};
}

auto GlobalScope::Impl::traitValue(std::string_view name, const std::vector<const Ty*>& a) -> std::optional<bool>
{
  const TraitKey key(name, a);
  TraitShard& shard = traitShards[(PointerKeyHash()(key.text) >> 58) % std::size(traitShards)];
  // (the code generator's hook told each value it takes: ConstHooks::trait; one that is kept goes into a cached answer's collection
  // around it too, USE_TakenValue)
  auto told = [&](std::optional<bool> answer, bool isKept)
  {
    if (isKept && usesCollector && recordingDependencies)
    {
      const TakenValue* taken = nullptr;
      {
        std::shared_lock lock(shard.mutex);
        if (auto it = shard.taken.find(key.text); it != shard.taken.end())
          taken = &it->second;
      }
      if (!taken)
      {
        std::unique_lock lock(shard.mutex);
        taken = &shard.taken.try_emplace(std::string(key.text), TakenValue{nullptr, {}, std::string(name), a}).first->second;
      }
      collectTaken(taken);
    }
    if (const ConstHooks* h = constHooks(); h && h->trait && answer)
      h->trait(name, a, *answer);
    return answer;
  };
  std::optional<bool> kept;
  {
    std::shared_lock lock(shard.mutex);
    if (auto it = shard.answers.find(key.text); it != shard.answers.end())
    {
      if (auto u = shard.uses.find(key.text); u != shard.uses.end())
        replayUses(u->second);
      if (!cachedNestingFits(it->second.needed))
        return std::nullopt;
      kept = it->second.value;
    }
  }
  if (kept)
    return told(kept, true);
  CollectUses collected;
  CachedEvaluation evaluation;
  if (!evaluation.ok)
    return std::nullopt;
  std::optional<bool> answer = traitValueUncached(name, a);
  if (evaluation.tripped())
    return std::nullopt; // (an answer an evaluation past a bound decided is none)
  const bool keeps = answer && !evaluation.cutFromOutside();
  if (keeps)
  {
    std::erase_if(collected.uses, [](const CollectedUse& u) { return u.first == USE_TakenValue; }); // (its own stands for those it took)
    std::unique_lock lock(shard.mutex);
    if (!collected.uses.empty())
      shard.uses.emplace(std::string(key.text), collected.uses);
    shard.answers.emplace(std::string(key.text), TraitShard::Answer{*answer, evaluation.needed()});
  }
  return told(answer, keeps);
}

auto GlobalScope::Impl::keptTraitValue(std::string_view name, const std::vector<const Ty*>& a) -> std::optional<bool>
{
  const TraitKey key(name, a);
  TraitShard& shard = traitShards[(PointerKeyHash()(key.text) >> 58) % std::size(traitShards)];
  std::shared_lock lock(shard.mutex);
  if (auto it = shard.answers.find(key.text); it != shard.answers.end())
    return it->second.value;
  return std::nullopt;
}

auto GlobalScope::Impl::traitValueUncached(std::string_view name, const std::vector<const Ty*>& a) -> std::optional<bool>
{
  auto one = [&]() { return a.size() == 1 ? a[0] : nullptr; };
  // std::is_copy_assignable and its kin check access as if from a context unrelated to the class ([meta.unary.prop] 9): a
  // private or protected operator= that the assignment chooses makes none. (assignableFromSelf, which the evaluator and
  // triviallyCopyable ask as well, looks at the access of a base's or member's only, which the class's implicit one
  // calls: until 2026-12-01 isCopyAssignable of a class with a private operator= was true, silently.)
  auto assignTrait = [&](bool move, TraitForm form) -> std::optional<bool>
  {
    const Ty* t = one();
    if (!t)
      return std::nullopt;
    if (const Ty* u = t->isKnown() && !types.isDependent(t) ? types.unqualified(types.stripRef(t)) : nullptr; u && u->kind == TyKind::Class)
      if (ClassDecl* def = classDefinition(u))
      {
        SpecialMembers s = specialMembersOf(def, u);
        FunctionDecl* chosen = move && !t->isReference() && s.moveAssign ? s.moveAssign : s.copyAssign;
        if (FunctionDecl* const other = otherAssignment(u, move && !t->isReference() ? GlobalScope::Given::Ending : GlobalScope::Given::ConstLvalue))
          chosen = other;
        if (chosen && (chosen->access == Access::Private || chosen->access == Access::Protected))
          return false;
      }
    return assignableFromSelf(t, move, form);
  };
  // (`T[0]`, the zero-length array clang takes, is none: clang's __is_array, which std::is_array is, says so)
  if (name == "isArray") return one() && one()->kind == TyKind::Array && !one()->isZeroBound();
  if (name == "isPointer") return one() && one()->kind == TyKind::Pointer;
  if (name == "isEnum") return one() && one()->kind == TyKind::Enum;
  if (name == "isExplicitType") // (design.md 33: `using X = explicit u16;`)
    return one() && one()->kind == TyKind::Enum && one()->decl && one()->decl->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(one()->decl)->isExplicitType;
  if (name == "isClass")
  {
    // (A union is none, [meta.unary.cat]; a `union enum` is a class of kpp's, a closure a class.)
    if (one() && one()->kind == TyKind::Lambda)
      return true;
    if (!one() || one()->kind != TyKind::Class)
      return false;
    ClassDecl* def = classDefinition(types.unqualified(one()));
    return !def || def->keyword != Kw::union_ || def->isTypedUnion;
  }
  // std::is_union_v: a class declared `union` (a `union enum` is a class of kpp's).
  if (name == "isUnion")
  {
    const Ty* t = one();
    if (!t || !t->isKnown() || types.isDependent(t))
      return std::nullopt;
    if (types.unqualified(t)->kind != TyKind::Class)
      return false;
    ClassDecl* def = classDefinition(types.unqualified(t));
    return def ? std::optional<bool>(def->keyword == Kw::union_ && !def->isTypedUnion) : std::nullopt;
  }
  if (name == "isTypedUnion") // a `union enum` (design.md 8.5)
  {
    const Ty* t = one() ? types.unqualified(one()) : nullptr;
    return t && t->kind == TyKind::Class && t->decl && t->decl->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(t->decl)->isTypedUnion;
  }
  if (name == "isStruct")
  {
    // A class declared `struct` (design.md 9, the struct rule: its members and bases public, no virtual function), kpp's
    // own: a generic save of its members by inspection asks it. No closure, no union, no typed union.
    const Ty* t = one() ? types.unqualified(types.stripRef(one())) : nullptr;
    if (!t || !t->isKnown() || types.isDependent(t))
      return std::nullopt;
    if (t->kind != TyKind::Class)
      return false;
    ClassDecl* def = classDefinition(t);
    if (!def)
      return std::nullopt;
    return def->keyword == Kw::struct_ && !def->isClosure && !def->isTypedUnion;
  }
  if (name == "isInstanceOf")
  {
    // `isInstanceOf<T, Template>` (kovarex 2026-11-19, a serialiser's one `if constexpr` chain over containers): T,
    // through const and a reference, is an instance of the class template, an instance of one of its partial or explicit
    // specializations counting as the primary's (as deduction of a template template parameter takes it). The primary
    // is found where the specialization is, in a file with private names beyond them too (lookupAt; until 2026-12-01
    // not there, and an explicit specialization's instance was no instance of its template, silently).
    if (a.size() != 2 || !a[0] || !a[1])
      return std::nullopt;
    const Ty* given = a[1];
    if (given->kind != TyKind::Class || !given->decl || !isTemplateItself(given) || types.isDependent(given))
      return std::nullopt; // (no class template: not a constant, an error where it is asked)
    const Ty* t = types.unqualified(types.stripRef(a[0]));
    if (!t->isKnown() || types.isDependent(t))
      return std::nullopt;
    if (t->kind != TyKind::Class || !t->decl || t->decl->kind != NodeKind::ClassDecl)
      return false;
    // (a class template's member: an instance of the one that the same instance around it has)
    const Ty* primary = primaryInstance(t, 1);
    for (size_t i = 0; i < given->args.size(); ++i)
      if (i >= primary->args.size() || !sameArgument(primary->args[i], given->args[i]))
        return false;
    Decl* of = t->decl;
    if ((of->flags & DF_Specialization) && !static_cast<ClassDecl*>(of)->name.empty())
    {
      Lookup l;
      if (lookupAtDeclaration(of, static_cast<ClassDecl*>(of)->name.last().symbol, l, 0) && l.overloads)
        if (Decl* primary = primaryOf(*l.overloads))
          of = primary;
    }
    else if (!TypeTable::ofInstance(t))
      return false; // (a class that is no instance)
    auto canonical = [&](Decl* d) -> Decl*
    {
      Lookup l;
      if (d->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(d)->name.empty() &&
          lookupAtDeclaration(d, static_cast<ClassDecl*>(d)->name.last().symbol, l, 0) && l.scope && l.scope->owner)
        return l.scope->owner;
      return d;
    };
    return canonical(of) == canonical(given->decl);
  }
  if (name == "isVoid") return one() && one()->kind == TyKind::Void;
  if (name == "isReference") return one() && one()->isReference();
  if (name == "isConst")
  {
    // (an array of const elements too, [basic.type.qualifier] 3, as isVolatile; until 2026-12-01 false)
    const Ty* t = one();
    while (t && t->kind == TyKind::Array && t->inner)
      t = t->inner;
    return t && t->isConst;
  }
  if (name == "isNullPointer") return one() && one() == types.nullptrType();
  if (name == "isIntegral") return one() && (one()->kind == TyKind::Int || one()->kind == TyKind::Char || one()->kind == TyKind::Bool);
  if (name == "isFloatingPoint") return one() && one()->kind == TyKind::Float;
  if (name == "isArithmetic") return one() && isArithmeticKind(one()) && one()->kind != TyKind::Enum;
  if (name == "isSigned")
    return one() && (one()->kind == TyKind::Float || ((one()->kind == TyKind::Int || one()->kind == TyKind::Char) && !one()->isUnsigned));
  if (name == "isUnsigned")
    return one() && ((one()->kind == TyKind::Int || one()->kind == TyKind::Char || one()->kind == TyKind::Bool) && (one()->isUnsigned || one()->kind == TyKind::Bool));
  if (name == "isFunction") return one() && one()->kind == TyKind::Function;
  if (name == "isTriviallyCopyable") return one() ? triviallyCopyable(one()) : std::nullopt;
  // An argument of type t as std::declval<T>() gives it: an object of a class or a closure that ends where t is no reference.
  auto declvalOf = [&](const Ty* t) { return t && isObjectType(types.unqualified(t)) && t->isKnown() && !types.isDependent(t) ? types.rref(t) : t; };
  if (name == "hasConstructor")
  {
    // hasConstructor<T, Args...> (kpp's, kovarex 2026-11-20, for the game's DeserialiserHelper: whether a struct has its own
    // loading constructor): a constructor class T declares (or inherits by `using`) takes Args, as isConstructible chooses
    // among them; not T's implicit ones, its member-wise or aggregate construction, nor a conversion operator of an
    // argument's class giving a T (isConstructible's all). False for a type that is no class.
    if (a.empty())
      return false;
    const Ty* t = types.unqualified(types.stripRef(a[0]));
    if (!t->isKnown() || types.isDependent(t))
      return std::nullopt;
    // A kpp enum's or an explicit type's own constructors (design.md 8.4, 33: `class SurfaceIndex : explicit u32` with
    // `SurfaceIndex(Deserialiser&)`; until 2026-11-23 false for every enum, so the game's DeserialiserHelper would load such
    // a type as its plain value, silently): one of them taking Args.
    if (t->kind == TyKind::Enum)
    {
      if (!enumWithConstructors(t))
        return false;
      for (size_t i = 1; i < a.size(); ++i)
        if (!a[i] || !a[i]->isKnown() || types.isDependent(a[i]))
          return std::nullopt;
      std::vector<const Ty*> args(a.begin() + 1, a.end());
      bool ambiguous = false;
      return chooseConstructor(t, args, nullptr, nullptr, false, &ambiguous) != nullptr || ambiguous;
    }
    if (t->kind != TyKind::Class)
      return false;
    ClassDecl* def = classDefinition(t);
    if (!def)
      return std::nullopt;
    for (size_t i = 1; i < a.size(); ++i)
      if (!a[i] || !a[i]->isKnown() || types.isDependent(a[i]))
        return std::nullopt;
    // Those it declares, deleted ones left out, and those that `using Vector2::Vector2;` inherits (`using BaseType::TFutureBase;`
    // through an alias too), each under its base's arguments, but a base's copy and move ones given the base alone
    // ([over.match.funcs] 8), and those that the base inherits by its own. Until 2026-12-23 not the last ones, nor those of a
    // base that the class's arguments make another one than the general template's: a class was then constructible from nothing
    // they take.
    std::vector<FunctionDecl*> ctors;
    for (Decl* m : membersRead(def))
      if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor) && !(m->flags & DF_Delete))
        ctors.push_back(static_cast<FunctionDecl*>(m));
    std::vector<const Ty*> bases;
    inheritedConstructorSources(def, t, bases, 0);
    std::vector<Subst> baseArgs;
    baseArgs.reserve(bases.size());
    std::vector<const Subst*> ctorArgs(bases.empty() ? 0 : ctors.size(), nullptr);
    for (const Ty* bt : bases)
      if (ClassDecl* base = classDefinition(bt))
      {
        const Subst& bs = baseArgs.emplace_back(substFor(bt));
        for (Decl* m : membersRead(base))
          if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor) && !(m->flags & DF_Delete))
            if (auto* f = static_cast<FunctionDecl*>(m); a.size() != 2 || f->params.empty() || selfParameter(f->params[0], base) == 0)
            {
              ctors.push_back(f);
              ctorArgs.push_back(&bs);
            }
      }
    const Subst s = substFor(t);
    std::vector<const Ty*> args(a.begin() + 1, a.end());
    bool ambiguous = false;
    return !ctors.empty() && (chooseAmong(ctors, args, s.empty() ? nullptr : &s, nullptr, ambiguous, nullptr, nullptr, nullptr, nullptr,
                                          bases.empty() ? nullptr : &ctorArgs) != nullptr ||
                              ambiguous);
  }
  if (name == "isConstructible")
  {
    // isConstructible<T, Args...>: `T t(declval<Args>()...);`, an argument that is no reference a value that ends.
    if (a.empty())
      return false;
    std::vector<const Ty*> asked(a);
    for (size_t i = 1; i < asked.size(); ++i)
      asked[i] = declvalOf(asked[i]);
    return traitValue("constructs", asked);
  }
  // (no traits of the language: the caches of constructible and of a copy-initialization, for any code)
  if (name == "constructs") return constructible(a[0], std::vector<const Ty*>(a.begin() + 1, a.end()));
  if (name == "initializes") return initializes(a[0], a[1], true);
  if (name == "closesParts") return closesPartsUncached(a[0]);
  if (name == "closesObject") return closesObjectUncached(a[0]);
  if (name == "closesConverted") return closesConvertedUncached(a[0]);
  if (name == "isFundamental")
    return one() && ((isArithmeticKind(one()) && one()->kind != TyKind::Enum) || one()->kind == TyKind::Void || one() == types.nullptrType());
  // The categories of [meta.unary.cat] and [meta.unary.comp] and volatile of [meta.unary.prop] (std::is_lvalue_reference_v,
  // is_rvalue_reference_v, is_object_v, is_scalar_v, is_volatile_v): a reference is neither volatile nor an object, an
  // array is volatile when its elements are.
  if (name == "isLvalueReference" || name == "isRvalueReference" || name == "isVolatile" || name == "isObject" || name == "isScalar")
  {
    const Ty* t = one();
    if (!t || !t->isKnown() || types.isDependent(t))
      return std::nullopt;
    if (name == "isLvalueReference")
      return t->kind == TyKind::LRef;
    if (name == "isRvalueReference")
      return t->kind == TyKind::RRef;
    if (t->isReference())
      return false;
    if (name == "isVolatile")
    {
      while (t->kind == TyKind::Array && t->inner)
        t = t->inner;
      return t->isVolatile;
    }
    const Ty* u = types.unqualified(t);
    if (name == "isObject")
      return u->kind != TyKind::Function && u->kind != TyKind::Void;
    return isArithmeticKind(u) || u->kind == TyKind::Pointer || u->kind == TyKind::MemberPointer || u == types.nullptrType();
  }
  // std::is_empty_v: a class with no data member, no virtual function and only empty bases (a closure that captures nothing).
  if (name == "isEmpty")
  {
    const Ty* t = one();
    if (!t || !t->isKnown() || types.isDependent(t))
      return std::nullopt;
    const Ty* u = types.unqualified(t);
    if (u->kind == TyKind::Lambda)
    {
      std::optional<std::vector<ClosureSlot>> slots = closureSlots(u);
      return slots ? std::optional<bool>(slots->empty()) : std::nullopt;
    }
    if (u->kind != TyKind::Class)
      return false;
    ClassDecl* def = classDefinition(u);
    if (!def)
      return std::nullopt;
    if (def->keyword == Kw::union_ || def->isTypedUnion)
      return false;
    return classDeclaredEmpty(u, 0);
  }
  if (name == "isDefaultConstructible")
    return one() ? traitValue("isConstructible", {one()}) : std::nullopt;
  // std::is_aggregate_v ([dcl.init.aggr] 1, C++20): an array, or a class that is one (aggregateClass); cv-qualifiers aside.
  if (name == "isAggregate")
  {
    const Ty* t = one();
    if (!t || !t->isKnown() || types.isDependent(t))
      return std::nullopt;
    const Ty* u = types.unqualified(t);
    if (u->kind == TyKind::Array)
      return true;
    return u->kind == TyKind::Class ? aggregateClass(u) : std::optional<bool>(false);
  }
  if (name == "isTriviallyDestructible")
  {
    const std::optional<bool> ends = one() ? destructible(one()) : std::nullopt;
    return !one() || (ends && !*ends) ? ends : triviallyDestructible(one());
  }
  if (name == "isDestructible") return one() ? destructible(one()) : std::nullopt;
  if (name == "isNothrowDestructible")
  {
    std::optional<bool> ends = one() ? destructible(one()) : std::nullopt;
    if (!ends || !*ends || one()->isReference())
      return ends;
    std::optional<bool> throws = destructorMayThrow(one());
    return throws ? std::optional<bool>(!*throws) : std::nullopt;
  }
  if (name == "hasVirtualDestructor")
  {
    const Ty* t = one();
    if (!t || !t->isKnown() || types.isDependent(t))
      return std::nullopt;
    if (types.unqualified(t)->kind != TyKind::Class)
      return false;
    return classDefinition(types.unqualified(t)) ? std::optional<bool>(hasVirtualDestructor(types.unqualified(t))) : std::nullopt;
  }
  if (name == "hasUniqueObjectRepresentations") return one() ? uniqueObjectRepresentations(one()) : std::nullopt;
  // std::is_trivially_constructible_v<T, Args...>: `T x(args...)` calls no function that is not trivial. Decided for no
  // arguments, for one of T's own class and for a scalar or a reference; a class made from anything else by a
  // constructor of its own is none, and what builds one member by member is not decided here.
  if (name == "isTriviallyConstructible")
  {
    if (a.empty())
      return std::nullopt;
    if (a.size() == 1)
      return traitValue("isTriviallyDefaultConstructible", a);
    std::optional<bool> constructs = traitValue("isConstructible", a);
    if (!constructs || !*constructs)
      return constructs;
    const Ty* to = types.unqualified(types.stripRef(a[0]));
    const Ty* from = types.unqualified(types.stripRef(a[1]));
    if (a[0]->isReference() || to->kind != TyKind::Class)
      return from->kind != TyKind::Class || from == to || isBaseClass(to, from); // (else a conversion function of from's class)
    if (a.size() == 2 && from == to)
    {
      bool move = a[1]->kind != TyKind::LRef && !types.stripRef(a[1])->isConst;
      return traitValue(move ? "isTriviallyMoveConstructible" : "isTriviallyCopyConstructible", {to});
    }
    if (!classDefinition(to))
      return std::nullopt;
    bool ambiguous = false;
    FunctionDecl* f = chooseConstructor(to, std::vector<const Ty*>(a.begin() + 1, a.end()), nullptr, nullptr, false, &ambiguous);
    return f && !ambiguous ? std::optional<bool>(false) : std::nullopt;
  }
  if (name == "destructorMayThrow") return one() ? destructorMayThrowUncached(one()) : std::nullopt; // (no trait of the language: destructorMayThrow's cache)
  // (These three define a variable, which is also destroyed: a destructor of its own is no trivial
  // construction, [meta.unary.prop] is_constructible.)
  auto endsTrivially = [&](std::optional<bool> constructs) -> std::optional<bool> {
    if (!constructs || !*constructs)
      return constructs;
    return triviallyDestructible(one());
  };
  if (name == "isTriviallyCopyConstructible") return one() ? endsTrivially(constructibleFromItself(one(), false, TraitForm::Trivially)) : std::nullopt;
  if (name == "isTriviallyCopyAssignable") return assignTrait(false, TraitForm::Trivially);
  if (name == "isTriviallyDefaultConstructible") return one() ? endsTrivially(triviallyDefaultConstructible(one())) : std::nullopt;
  // std::is_trivial_v ([class.prop] 2): trivially copyable, with a trivial default constructor. kpp keeps a class's implicit
  // one beside its other constructors (design.md 29), so a class with only others is trivial, where C++ has it not; a
  // reference member deletes it, so a class of one is not (C++20's eligible constructors, where clang's __is_trivial has
  // it trivial). A reference and void are none.
  if (name == "isTrivial")
  {
    if (!one() || one()->isReference())
      return one() ? std::optional<bool>(false) : std::nullopt;
    std::optional<bool> copyable = triviallyCopyable(one());
    if (!copyable || !*copyable)
      return copyable;
    return triviallyDefaultConstructible(one());
  }
  if (name == "isStandardLayout") return one() ? standardLayout(one()) : std::nullopt;
  // std::is_pod_v (deprecated in C++20 but there, [depr.meta.types]): trivial and standard layout. Unreal's TIsPODType asks
  // it as `__is_pod(T)`, which the converter writes as std::isPod.
  if (name == "isPod")
  {
    std::optional<bool> trivial = one() ? traitValue("isTrivial", {one()}) : std::nullopt;
    if (!trivial || !*trivial)
      return trivial;
    return standardLayout(one());
  }
  if (name == "isSame")
  {
    // (Two types whose unknown parts may be one or two, `Tag<N>` and `Tag<M>` of constants that the compiler could not evaluate:
    // no answer. Until 2026-12-23 they were the same type, silently.)
    if (a.size() == 2 && (mentionsUnknown(a[0]) || mentionsUnknown(a[1])) && mayBeSame(a[0], a[1]))
      return std::nullopt;
    return a.size() == 2 && a[0] == a[1];
  }
  if (name == "isBaseOf") return a.size() == 2 && derivesFrom(a[1], a[0]);
  if (name == "isConvertible")
  {
    // isConvertible<From, To>: an rvalue of From (an lvalue for a reference From, as declval
    // gives) converts to To implicitly, by the conversions overload resolution knows: standard
    // ones, derived to base, converting constructors and conversion operators.
    if (a.size() != 2)
      return false;
    const Ty* from = a[0];
    const Ty* to = a[1];
    if (!from->isKnown() || !to->isKnown() || types.isDependent(from) || types.isDependent(to))
      return std::nullopt;
    if (types.unqualified(types.stripRef(to))->kind == TyKind::Void)
      return types.unqualified(types.stripRef(from))->kind == TyKind::Void;
    if (types.unqualified(types.stripRef(from))->kind == TyKind::Void)
      return false;
    const Ty* given = declvalOf(from);
    if (to->kind == TyKind::LRef && !to->inner->isConst && !given->isReference())
      return false; // an rvalue binds no non-const lvalue reference
    return traitValue("initializes", {to, given});
  }
  // The traits that need a class's members, answered as C++'s intrinsics answer them; nullopt
  // where that cannot be decided here (unknown or dependent types, a class without definition).
  if (name == "isPolymorphic") return one() ? polymorphicClass(one()) : std::nullopt;
  if (name == "isAbstract") return one() ? abstractClass(one(), {}) : std::nullopt;
  if (name == "isFinal")
  {
    if (!one() || !one()->isKnown() || types.isDependent(one()))
      return std::nullopt;
    if (one()->kind != TyKind::Class)
      return false;
    ClassDecl* def = classDefinition(one());
    return def ? std::optional<bool>(def->isFinal) : std::nullopt;
  }
  if (name == "isMoveConstructible") return one() ? constructibleFromItself(one(), true, TraitForm::Plain) : std::nullopt;
  if (name == "isCopyConstructible") return one() ? constructibleFromItself(one(), false, TraitForm::Plain) : std::nullopt;
  if (name == "isNothrowMoveConstructible")
  {
    // As clang's and g++'s libraries answer it: the object made is destroyed too, so a destructor that may
    // throw makes no nothrow construction (until 2026-11-07 the constructor alone was asked).
    std::optional<bool> moves = one() ? constructibleFromItself(one(), true, TraitForm::Nothrow) : std::nullopt;
    if (!moves || !*moves || one()->isReference())
      return moves;
    std::optional<bool> throws = destructorMayThrow(one());
    return throws ? std::optional<bool>(!*throws) : std::nullopt;
  }
  if (name == "isNothrowCopyConstructible" || name == "isNothrowDefaultConstructible")
  {
    // As isNothrowMoveConstructible, the destructor asked too.
    std::optional<bool> builds;
    if (!one())
      builds = std::nullopt;
    else if (name == "isNothrowCopyConstructible")
      builds = constructibleFromItself(one(), false, TraitForm::Nothrow);
    else if (builds = defaultConstructible(one()); builds && *builds)
      builds = traitValue("nothrowDefaultConstruction", {one()});
    if (!builds || !*builds || one()->isReference())
      return builds;
    std::optional<bool> throws = destructorMayThrow(one());
    return throws ? std::optional<bool>(!*throws) : std::nullopt;
  }
  if (name == "nothrowDefaultConstruction") return one() ? nothrowDefaultConstructionUncached(one()) : std::nullopt; // (no trait of the language: its cache)
  if (name == "isNothrowCopyAssignable") return assignTrait(false, TraitForm::Nothrow);
  if (name == "isTriviallyMoveConstructible")
  {
    std::optional<bool> constructs = one() ? constructibleFromItself(one(), true, TraitForm::Trivially) : std::nullopt;
    return constructs && *constructs ? triviallyDestructible(one()) : constructs;
  }
  if (name == "isMoveAssignable") return assignTrait(true, TraitForm::Plain);
  if (name == "isCopyAssignable") return assignTrait(false, TraitForm::Plain);
  if (name == "isNothrowMoveAssignable") return assignTrait(true, TraitForm::Nothrow);
  if (name == "isTriviallyMoveAssignable") return assignTrait(true, TraitForm::Trivially);
  if (name == "assignedByOwn") return one() ? assignableFrom(types.unqualified(types.stripRef(one())), GlobalScope::givenAs(one()), TraitForm::ByOwn) : std::nullopt; // (as above)
  if (name == "isMemberPointer" || name == "isMemberFunctionPointer" || name == "isMemberObjectPointer")
  {
    if (!one() || !one()->isKnown() || types.isDependent(one()))
      return std::nullopt;
    const Ty* t = types.unqualified(one());
    if (t->kind != TyKind::MemberPointer)
      return false;
    bool function = t->inner && t->inner->kind == TyKind::Function;
    return name == "isMemberPointer" || function == (name == "isMemberFunctionPointer");
  }
  if (name == "isInvocable")
  {
    if (a.empty())
      return std::nullopt;
    std::vector<const Ty*> args(a.begin() + 1, a.end());
    return invocable(a[0], args, nullptr);
  }
  if (name == "isInvocableR")
  {
    // isInvocableR<R, F, Args...>: callable, and the result converts to R (anything to void).
    if (a.size() < 2)
      return std::nullopt;
    std::vector<const Ty*> args(a.begin() + 2, a.end());
    const Ty* result = nullptr;
    std::optional<bool> callable = invocable(a[1], args, &result);
    if (!callable || !*callable)
      return callable;
    if (types.unqualified(a[0])->kind == TyKind::Void)
      return true;
    if (!result || !result->isKnown() || types.isDependent(result))
      return std::nullopt;
    return types.isDependent(a[0]) || traitValue("initializes", {a[0], result}).value_or(true);
  }
  return std::nullopt;
}

auto GlobalScope::Impl::isBoolTraitName(uint32_t symbol) -> bool
{
  std::string_view n = symbols.name(symbol);
  return n == "isArray" || n == "isPointer" || n == "isEnum" || n == "isExplicitType" || n == "isClass" || n == "isStruct" || n == "hasConstructor" || n == "isInstanceOf" || n == "isTypedUnion" || n == "isVoid" || n == "isReference" || n == "isConst" ||
         n == "isNullPointer" || n == "isIntegral" || n == "isFloatingPoint" || n == "isArithmetic" || n == "isSigned" ||
         n == "isUnsigned" || n == "isFunction" || n == "isTriviallyCopyable" || n == "isSame" || n == "isBaseOf" || n == "isConvertible" ||
         n == "isConstructible" || n == "isFundamental" || n == "isTriviallyDestructible" || n == "isTriviallyCopyAssignable" ||
         n == "isTriviallyCopyConstructible" || n == "isTriviallyDefaultConstructible" || n == "isPolymorphic" || n == "isAbstract" ||
         n == "isFinal" || n == "isMoveConstructible" || n == "isCopyConstructible" || n == "isNothrowMoveConstructible" ||
         n == "isNothrowCopyConstructible" || n == "isNothrowDefaultConstructible" || n == "isNothrowCopyAssignable" ||
         n == "isTriviallyMoveConstructible" || n == "isMoveAssignable" || n == "isCopyAssignable" || n == "isNothrowMoveAssignable" ||
         n == "isTriviallyMoveAssignable" || n == "isMemberPointer" || n == "isMemberFunctionPointer" || n == "isMemberObjectPointer" ||
         n == "isInvocable" || n == "isInvocableR" || n == "isLvalueReference" || n == "isRvalueReference" || n == "isVolatile" ||
         n == "isObject" || n == "isScalar" || n == "isEmpty" || n == "isDefaultConstructible" || n == "isAggregate" ||
         n == "isTrivial" || n == "isStandardLayout" || n == "isPod" || n == "isUnion" || n == "isDestructible" ||
         n == "isNothrowDestructible" || n == "hasVirtualDestructor" || n == "hasUniqueObjectRepresentations" ||
         n == "isTriviallyConstructible";
}

auto GlobalScope::Impl::classDefinition(const Ty* t) -> ClassDecl*
{
  if (!t || t->kind != TyKind::Class || !t->decl)
    return nullptr;
  lookInto(t);
  Decl* def = t->decl;
  if (def->kind == NodeKind::ClassDecl && !def->ownScope)
  {
    Entry e{def, nullptr};
    Scope* s = scopeOfEntry(e, 0);
    def = s ? s->owner : def;
  }
  if (!def || def->kind != NodeKind::ClassDecl || !static_cast<ClassDecl*>(def)->isDefinition)
    return nullptr;
  return static_cast<ClassDecl*>(def);
}

auto GlobalScope::Impl::pastInstanceBases(const Ty* t, const Ty* base) -> bool
{
  return !t->args.empty() && base->kind == TyKind::Class && !base->args.empty() &&
         std::atomic_ref<uint16_t>(t->instanceBases).load(std::memory_order_relaxed) >= maxInstanceBases;
}

auto GlobalScope::Impl::directBases(const Ty* t, ClassDecl* def, std::vector<const Ty*>& out, std::vector<Access>* accesses) -> bool
{
  // `template<int N> struct G : G<N + 1> {}` has no end: each instance's base is a new instance. A number of its own, far below the
  // classes' 4096, so that it is an error as soon as the walk gets there, not after every class has walked to the limit.
  auto nestedInstance = [&](const Ty* base)
  {
    if (t->args.empty() || base->kind != TyKind::Class || base->args.empty())
      return true;
    if (pastInstanceBases(t, base))
    {
      ++endlessBases;
      std::string name = types.toString(t, &symbols);
      if (name.size() > 200)
        name = name.substr(0, 200) + "...";
      reportCheckerError(def->file, def->token,
                         base == t ? name + " derives from itself"
                                   : "instances of " + std::string(debugName(def->name.last().symbol)) + " are nested more than " +
                                         std::to_string(maxInstanceBases) + " deep through their bases, the last one " + name);
      return false;
    }
    const int depth = std::atomic_ref<uint16_t>(t->instanceBases).load(std::memory_order_relaxed) + 1;
    std::atomic_ref<uint16_t> known(base->instanceBases);
    uint16_t seen = known.load(std::memory_order_relaxed);
    while (seen < depth && !known.compare_exchange_weak(seen, uint16_t(depth), std::memory_order_relaxed))
    {
    }
    return true;
  };
  Subst s = substFor(t);
  if (def->bases.empty())
    return true;
  DeclContext dc;
  declContextFor(def, dc);
  TypeContext ctx{dc.scope, &dc.params, s.pairs.empty() ? nullptr : &s, def->file ? def->file->tokens : nullptr,
                  def->file ? def->file->text : std::string_view()};
  for (const ClassDecl::Base& b : def->bases)
  {
    const Ty* bt = convertType(b.type, ctx, 0);
    const Access access = publicBase(def, b) ? Access::Public : b.access == Access::Protected ? Access::Protected : Access::Private;
    // `struct overloaded : Ts...`: a base per element.
    if (b.isPack && bt && bt->kind == TyKind::Pack)
    {
      for (const Ty* element : bt->args)
      {
        if (!element || !element->isKnown() || types.isDependent(element) || !nestedInstance(element))
          return false;
        out.push_back(element);
        if (accesses)
          accesses->push_back(access);
      }
      continue;
    }
    if (b.isPack || !bt || !bt->isKnown() || types.isDependent(bt) || !nestedInstance(bt))
      return false;
    out.push_back(bt);
    if (accesses)
      accesses->push_back(access);
  }
  return true;
}

auto GlobalScope::Impl::fieldTypes(const Ty* t, ClassDecl* def, std::vector<const Ty*>& out) -> bool
{
  Subst s = substFor(t);
  for (Decl* m : membersRead(def))
  {
    if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef)) || absentMember(m, s))
      continue;
    const Ty* ft = declaredTypeOf(m, s.pairs.empty() ? nullptr : &s, 0);
    if (!ft || !ft->isKnown() || types.isDependent(ft))
      return false;
    out.push_back(ft);
  }
  // A typed union's alternatives live in an anonymous union, not among the members: they count
  // (an alternative holding a class with a destructor makes the union's copy and destruction
  // non-trivial, as std::variant's are).
  if (def->isTypedUnion)
    for (Decl* a : def->alternatives)
    {
      const Ty* at = declaredTypeOf(a, s.pairs.empty() ? nullptr : &s, 0);
      if (!at || !at->isKnown() || types.isDependent(at))
        return false;
      out.push_back(at);
    }
  return true;
}

auto GlobalScope::Impl::dataMembers(const Ty* t, ClassDecl* def, std::vector<DataMember>& out) -> bool
{
  Subst s = substFor(t);
  auto add = [&](const Ty* type, const Decl* member)
  {
    out.push_back({type, member});
    return type && type->isKnown() && !types.isDependent(type);
  };
  const Decl* storage = def->isTypedUnion && !def->alternatives.empty() ? def->alternatives[0]->parent : nullptr;
  for (Decl* m : membersRead(def))
  {
    if (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.empty() && static_cast<ClassDecl*>(m)->isDefinition && m != storage)
    {
      if (!add(types.classType(m, t->args), m))
        return false;
      continue;
    }
    if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef | DF_Friend)))
      continue;
    if (const std::optional<bool> holds = !m->when ? std::optional<bool>(true) : m->whenKnown >= 0 ? std::optional<bool>(m->whenKnown != 0) : whenMemberHolds(m, s);
        !holds || !*holds)
    {
      if (!holds)
        return false;
      continue; // (design.md 19: a false `when`'s member is not there)
    }
    if (!add(declaredTypeOf(m, s.pairs.empty() ? nullptr : &s, 0), m))
      return false;
  }
  if (def->isTypedUnion)
    for (Decl* a : def->alternatives)
      if (!add(declaredTypeOf(a, s.pairs.empty() ? nullptr : &s, 0), a))
        return false;
  return true;
}

auto GlobalScope::Impl::closureClass(const Ty* t) -> ClassDecl*
{
  const LambdaExpr* l = lambdaOf(t);
  return l ? static_cast<ClassDecl*>(l->closure) : nullptr;
}

auto GlobalScope::Impl::anonymousMember(Decl* m) -> ClassDecl*
{
  auto* c = m && m->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(m) : nullptr;
  return c && c->name.empty() && c->isDefinition ? c : nullptr;
}

auto GlobalScope::Impl::namedClass(Decl* c) -> Decl*
{
  while (c && c->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(c)->name.empty() && c->parent && c->parent->kind == NodeKind::ClassDecl)
    c = c->parent;
  return c;
}

auto GlobalScope::Impl::subobjectTypes(const Ty* t, ClassDecl* def, std::vector<const Ty*>& out, size_t* bases) -> bool
{
  std::vector<DataMember> members;
  if (!directBases(t, def, out) || !dataMembers(t, def, members))
    return false;
  if (bases)
    *bases = out.size();
  for (const DataMember& m : members)
    out.push_back(m.type);
  return true;
}

auto GlobalScope::Impl::overrideName(FunctionDecl* f) -> std::string
{
  if (f->flags & DF_Destructor)
    return "~";
  const NamePart& n = f->name.last();
  return n.special == 2 ? "operator#" + std::to_string(n.opToken) : n.special == 3 ? "conversion" : debugName(n.symbol);
}

auto GlobalScope::Impl::overrideKey(FunctionDecl* f, const Ty* cls) -> std::string
{
  std::string k = overrideName(f);
  if (f->flags & DF_Destructor)
    return k;
  const NamePart& n = f->name.last();
  Subst s = substFor(cls);
  const Ty* ft = declaredTypeOf(f, s.pairs.empty() ? nullptr : &s, 0);
  // (types by their whole names: until 2026-12-23 by the ones messages print, and `void visit(const b::Node&) override` overrode a base's
  // visit(const a::Node&); spec classes/virtual_functions_of_types_of_one_name_are_apart)
  k += "(";
  for (size_t i = 0; ft && ft->kind == TyKind::Function && i < ft->args.size(); ++i)
    k += (i ? ", " : "") + types.toString(ft->args[i], &symbols, true);
  k += ")";
  if (n.special == 3 && ft && ft->kind == TyKind::Function && ft->inner)
    k += types.toString(ft->inner, &symbols, true);
  if (f->flags & DF_Const)
    k += " const";
  if (f->flags & DF_Volatile)
    k += " volatile";
  return f->refQualifier == FunctionDecl::RefQualifier::None ? k : k + (f->refQualifier == FunctionDecl::RefQualifier::LValue ? " &" : " &&");
}

auto GlobalScope::Impl::polymorphicClass(const Ty* t, int depth) -> std::optional<bool>
{
  if (!t->isKnown() || types.isDependent(t) || depth > maxNestedLevels)
    return std::nullopt;
  if (t->kind != TyKind::Class)
    return false;
  ClassDecl* def = classDefinition(t);
  if (!def)
    return std::nullopt;
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::FunctionDecl && (saysVirtual(m) || (m->flags & DF_Pure)))
      return true;
  std::vector<const Ty*> bases;
  if (!directBases(t, def, bases))
    return std::nullopt;
  for (const Ty* b : bases)
  {
    std::optional<bool> p = polymorphicClass(b, depth + 1);
    if (!p || *p)
      return p;
  }
  return false;
}

auto GlobalScope::Impl::declaresPure(const Ty* t, int depth) -> std::optional<bool>
{
  if (!t->isKnown() || types.isDependent(t) || depth > maxNestedLevels)
    return std::nullopt;
  if (t->kind != TyKind::Class)
    return false;
  ClassDecl* def = classDefinition(t);
  if (!def)
    return std::nullopt;
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Pure) && !(m->flags & (DF_Static | DF_Constructor)) &&
        m->templateParams.empty())
      return true;
  std::vector<const Ty*> bases;
  if (!directBases(t, def, bases))
    return std::nullopt;
  for (const Ty* b : bases)
  {
    std::optional<bool> p = declaresPure(b, depth + 1);
    if (!p || *p)
      return p;
  }
  return false;
}

auto GlobalScope::Impl::pureNames(const Ty* t, std::unordered_set<std::string>& names, int depth) -> bool
{
  if (!t->isKnown() || types.isDependent(t) || depth > maxNestedLevels)
    return false;
  if (t->kind != TyKind::Class)
    return true;
  ClassDecl* def = classDefinition(t);
  if (!def)
    return false;
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Pure) && !(m->flags & (DF_Static | DF_Constructor)) &&
        m->templateParams.empty())
      names.insert(overrideName(static_cast<FunctionDecl*>(m)));
  std::vector<const Ty*> bases;
  if (!directBases(t, def, bases))
    return false;
  for (const Ty* b : bases)
    if (!pureNames(b, names, depth + 1))
      return false;
  return true;
}

auto GlobalScope::Impl::abstractClass(const Ty* t, std::unordered_set<std::string> overridden, int depth,
                                      const std::unordered_set<std::string>* names) -> std::optional<bool>
{
  if (!t->isKnown() || types.isDependent(t) || depth > maxNestedLevels)
    return std::nullopt;
  // A class without a pure virtual function in it or its bases is not abstract: the keys of their member functions
  // (overrideKey, each one's declared type) are made only for one with, and then only of the functions named as a pure
  // one (pureNames), as only those can override one. Each local of a class type asks it (Walker::checkAbstractObject),
  // and the keys were 1.8% of the CPU time of the game's debug build. The classes are read in the order below, so an
  // unknown one gives the same nullopt; where pureNames meets one, every key is made, as before.
  std::unordered_set<std::string> namesHere;
  if (depth == 0)
  {
    if (std::optional<bool> pure = declaresPure(t); !pure || !*pure)
      return pure;
    if (pureNames(t, namesHere))
      names = &namesHere;
  }
  if (t->kind != TyKind::Class)
    return false;
  ClassDecl* def = classDefinition(t);
  if (!def)
    return std::nullopt;
  std::vector<FunctionDecl*> pure;
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::FunctionDecl && !(m->flags & (DF_Static | DF_Constructor)) && m->templateParams.empty())
    {
      auto* f = static_cast<FunctionDecl*>(m);
      if (f->flags & DF_Pure)
        pure.push_back(f);
      else if (!names || names->count(overrideName(f)))
        overridden.insert(overrideKey(f, t));
    }
  for (FunctionDecl* f : pure)
    if (!overridden.count(overrideKey(f, t)))
      return true;
  overridden.insert("~"); // the class's destructor, declared or implicit, overrides a pure one of a base
  std::vector<const Ty*> bases;
  if (!directBases(t, def, bases))
    return std::nullopt;
  for (const Ty* b : bases)
  {
    std::optional<bool> a = abstractClass(b, overridden, depth + 1, names);
    if (!a || *a)
      return a;
  }
  return false;
}

auto GlobalScope::Impl::neverConversion(FunctionDecl* f) -> bool
{
  if (!(f->flags & DF_Constructor))
    return false;
  if (f->params.empty())
    return true; // a default constructor (`Box(int a = 0)` converts an int: not this; `T x = {};` is no conversion)
  if (!f->templateParams.empty())
    return false; // a constructor template is no copy or move constructor ([class.copy.ctor] 1): `Box(const Box<U>&)`
  size_t required = 0;
  for (Decl* p : f->params)
  {
    if (static_cast<ParamDecl*>(p)->isPack)
      return false;
    if (!static_cast<ParamDecl*>(p)->defaultValue)
      ++required;
  }
  Decl* owner = owningClassOf(f);
  if (required != 1 || !owner || owner->kind != NodeKind::ClassDecl)
    return false;
  // A copy or move constructor: its parameter a reference to the class itself (`Box(const Box<int>&)` in Box<T>
  // converts another instance).
  int self = selfParameter(f->params[0], static_cast<ClassDecl*>(owner));
  return self != 0 && self != 4;
}

auto GlobalScope::Impl::selfParameter(Decl* p, ClassDecl* def, const Ty* of, bool* undecided) -> int
{
  Type* t = static_cast<ParamDecl*>(p)->type;
  int kind = 4;
  if (t && t->kind == NodeKind::LRefType)
  {
    t = static_cast<LRefType*>(t)->referenced;
    kind = 2;
  }
  else if (t && t->kind == NodeKind::RRefType)
  {
    t = static_cast<RRefType*>(t)->referenced;
    kind = 3;
  }
  bool isConst = t && t->kind == NodeKind::ConstType;
  if (isConst)
    t = static_cast<ConstType*>(t)->inner;
  if (!t || t->kind != NodeKind::NamedType || static_cast<NamedType*>(t)->name.empty() || def->name.empty())
    return 0;
  // The class's own name without arguments is the class itself, in every instance; any other name is by the type it names:
  // `This`, an alias (`using Self = C;`), the name with arguments or a qualifier (`Color(const agui::Color&)`, a class of the
  // same name elsewhere, converts).
  if (const QualifiedName& n = static_cast<NamedType*>(t)->name; n.parts.size() > 1 || n.global || n.last().hasTemplateArgs || n.last().symbol != def->name.last().symbol)
  {
    of = of ? types.unqualified(types.stripRef(of)) : nullptr;
    const Ty* self = of ? of : selfType(def);
    const Ty* written = declaredTypeOf(p, nullptr, 0);
    if (written && of && TypeTable::ofInstance(of) && types.isDependent(written))
    {
      Subst args = substFor(of);
      written = declaredTypeOf(p, &args, 0);
    }
    if (undecided && (!written || !written->isKnown() || mentionsUnknown(written)))
      *undecided = true;
    if (!self || !written || !written->isKnown() || types.unqualified(types.stripRef(written)) != types.unqualified(self))
      return 0;
    kind = written->kind == TyKind::LRef ? 2 : written->kind == TyKind::RRef ? 3 : 4;
    isConst = types.stripRef(written)->isConst;
  }
  return !isConst ? kind : kind == 2 ? 1 : kind == 3 ? 5 : 4;
}

auto GlobalScope::Impl::specialMembersOf(ClassDecl* def, const Ty* of) -> SpecialMembers
{
  bool undecided = false;
  const Ty* const cls = of && of->kind == TyKind::Class ? types.unqualified(of) : nullptr;
  const bool exact = exactLayoutOnly;
  if (!cls || (exact && constHooks()) || !answersKept.load(std::memory_order_relaxed) || declaredInFunction(def))
    return computeSpecialMembers(def, of, undecided);
  uint64_t h = reinterpret_cast<uintptr_t>(cls) * 0x9E3779B97F4A7C15ull;
  h = (h ^ (reinterpret_cast<uintptr_t>(def) + uint64_t(exact))) * 0xC4CEB9FE1A85EC53ull;
  const size_t hash = size_t(h ^ (h >> 29));
  KeptShard<SpecialAnswer>& shard = specialShards[(hash >> 52) % std::size(specialShards)];
  const auto same = [&](const SpecialAnswer& a) { return a.of == cls && a.def == def && a.exact == exact; };
  if (const SpecialAnswer* hit = shard.find(hash, same))
  {
    replayUses(hit->uses);
    return cachedNestingFits(hit->needed) ? hit->members : computeSpecialMembers(def, of, undecided);
  }
  LayoutOfItsOwn layout;
  CollectUses collected;
  CachedEvaluation level;
  const uint64_t cuts = lookupCuts;
  const uint64_t cycles = valueCycles;
  const SpecialMembers members = computeSpecialMembers(def, of, undecided);
  if (level.ok && !undecided && !level.tripped() && !level.cutFromOutside() && lookupCuts == cuts && valueCycles == cycles && !(exact && layoutNeeded))
    shard.keep(std::make_unique<SpecialAnswer>(SpecialAnswer{def, cls, exact, hash, members, collected.uses, level.needed()}), same);
  return members;
}

auto GlobalScope::Impl::computeSpecialMembers(ClassDecl* def, const Ty* of, bool& undecided) -> SpecialMembers
{
  SpecialMembers s;
  Subst args = of && of->kind == TyKind::Class ? substFor(types.unqualified(of)) : Subst{};
  bool ignored = false;
  // (the last one written of each kind, unless an earlier one is the more constrained)
  auto take = [&](FunctionDecl*& slot, FunctionDecl* f, bool& tied)
  {
    if (slot && chosenByConstraints(slot, f, args))
      return;
    tied = slot && !chosenByConstraints(f, slot, args);
    slot = f;
  };
  for (Decl* m : membersRead(def))
  {
    // (a friend declaration, `friend Minimal& Minimal::operator=(const Name&);`, declares no member)
    if (m->kind != NodeKind::FunctionDecl || !m->templateParams.empty() || (m->flags & DF_Friend))
      continue;
    auto* f = static_cast<FunctionDecl*>(m);
    if (f->flags & DF_Destructor)
    {
      s.destructor = true;
      continue;
    }
    bool assignment = !(f->flags & DF_Constructor);
    if (f->params.empty() || (assignment && (f->name.empty() || f->name.last().special != 2 || f->name.last().opToken != uint32_t(P::Assign))))
      continue;
    // Its other parameters have default arguments, or are a pack of the class template's that this instance leaves empty.
    bool one = true;
    for (size_t i = 1; i < f->params.size() && one; ++i)
      if (auto* p = static_cast<ParamDecl*>(f->params[i]); !p->defaultValue)
      {
        const Ty* pack = p->isPack && !args.pairs.empty() ? declaredTypeOf(p, &args, 0) : nullptr;
        one = pack && pack->kind == TyKind::Pack && pack->args.empty();
        undecided = undecided || (pack && !pack->isKnown());
      }
    if (!one)
      continue;
    int k = selfParameter(f->params[0], def, of, &undecided);
    if (k == 0 || (k == 4 && !assignment))
      continue;
    const bool moves = k == 3 || k == 5;
    (assignment ? moves ? s.moveAssignDeclared : s.copyAssignDeclared : moves ? s.moveCtorDeclared : s.copyCtorDeclared) = true;
    s.copyCtorConstDeclared |= !assignment && k == 1;
    // (until 2026-11-22 the last one declared of each kind, whatever its constraint: TOptional<FText>'s deleted
    // `operator=(TOptional&&) requires (!isMoveConstructible<OptionalType>)`, so isMoveAssignable was false, silently)
    if (f->requiresClause && !args.pairs.empty())
    {
      const std::optional<bool> holds = constraintValue(f->requiresClause, f, args);
      undecided = undecided || !holds;
      if (holds && !*holds)
        continue;
    }
    if (k == 1 || k == 4)
    {
      take(assignment ? s.copyAssign : s.copyCtor, f, assignment ? ignored : s.copyTied);
      if (s.copyAssign == f)
        s.copyAssignByValue = k == 4;
    }
    else if (k == 2)
      take(assignment ? s.copyAssignNonConst : s.copyCtorNonConst, f, assignment ? ignored : s.copyNonConstTied);
    else if (k == 3)
      take(assignment ? s.moveAssign : s.moveCtor, f, assignment ? ignored : s.moveTied);
    else if (k == 5)
      take(assignment ? s.moveAssignConst : s.moveCtorConst, f, assignment ? ignored : s.moveConstTied);
  }
  if (!s.moveCtor)
  {
    s.moveCtor = s.moveCtorConst;
    s.moveTied = s.moveConstTied;
  }
  if (!s.moveAssign)
    s.moveAssign = s.moveAssignConst;
  return s;
}

auto GlobalScope::Impl::chosenByConstraints(FunctionDecl* f, FunctionDecl* g, const Subst& args) -> bool
{
  const Subst* s = args.pairs.empty() ? nullptr : &args;
  return (f->requiresClause || g->requiresClause) && equivalentParameters(f, g, s, s) && moreConstrained(f, g, s, s);
}

auto GlobalScope::Impl::eligibleDestructor(ClassDecl* def, const Ty* of) -> FunctionDecl*
{
  of = of ? types.unqualified(types.stripRef(of)) : nullptr;
  std::optional<Subst> known; // (made where a destructor has constraints alone: this is asked of every object that ends)
  auto args = [&]() -> const Subst&
  {
    if (!known)
      known = of && of->kind == TyKind::Class ? substFor(of) : Subst{};
    return *known;
  };
  FunctionDecl* chosen = nullptr;
  for (Decl* m : membersRead(def))
  {
    if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Destructor))
      continue;
    auto* f = static_cast<FunctionDecl*>(m);
    if (f->requiresClause && !args().pairs.empty())
      if (std::optional<bool> holds = constraintValue(f->requiresClause, f, args()); holds && !*holds)
        continue;
    if (!chosen || chosenByConstraints(f, chosen, args()))
      chosen = f;
  }
  return chosen;
}

auto GlobalScope::Impl::checkInstanceDestructor(const Ty* cls, ClassDecl* c) -> void
{
  std::vector<FunctionDecl*> written, eligible;
  for (Decl* m : membersRead(c))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Destructor) && !(m->flags & DF_Friend))
      written.push_back(static_cast<FunctionDecl*>(m));
  if (std::none_of(written.begin(), written.end(), [](FunctionDecl* f) { return f->requiresClause; }))
    return;
  const Subst args = substFor(cls);
  for (FunctionDecl* f : written)
  {
    const std::optional<bool> holds = f->requiresClause ? constraintValue(f->requiresClause, f, args) : true;
    if (!holds)
      return; // (what the clause itself says is wrong)
    if (*holds)
      eligible.push_back(f);
  }
  const std::string instance = types.toString(cls, &symbols);
  if (eligible.empty())
  {
    reportCheckerError(c->file, written.front()->token,
                       instance + " has no destructor: " + (written.size() == 1 ? "its requires clause does not hold" : "the requires clause of none holds") +
                         " ([class.dtor] 4)");
    return;
  }
  FunctionDecl* const chosen = eligibleDestructor(c, cls);
  for (FunctionDecl* f : eligible)
    if (f != chosen && !chosenByConstraints(chosen, f, args))
    {
      reportCheckerError(c->file, chosen->token, instance + " has two destructors, this one and that on " + placeFrom(c->file, f->file, f->token) +
                                                   ": the requires clauses of both hold, and neither is the more constrained ([class.dtor] 4)");
      return;
    }
}

auto GlobalScope::Impl::publicBaseOf(const Ty* derived, const Ty* base, int depth) -> std::optional<bool>
{
  derived = types.unqualified(types.stripRef(derived));
  base = types.unqualified(types.stripRef(base));
  if (derived == base)
    return true;
  if (derived->kind != TyKind::Class || depth > maxNestedLevels || types.isDependent(derived))
    return false;
  ClassDecl* def = classDefinition(derived);
  if (!def)
    return std::nullopt;
  DeclContext dc;
  declContextFor(def, dc);
  Subst s = substFor(derived);
  TypeContext ctx{dc.scope, &dc.params, s.pairs.empty() ? nullptr : &s, def->file ? def->file->tokens : nullptr,
                  def->file ? def->file->text : std::string_view()};
  bool undecided = false;
  for (const ClassDecl::Base& b : def->bases)
  {
    if (!publicBase(def, b))
      continue; // (another way to the base may be public)
    const Ty* bt = convertType(b.type, ctx, 0);
    std::vector<const Ty*> each;
    if (bt && bt->kind == TyKind::Pack)
      each.assign(bt->args.begin(), bt->args.end());
    else
      each.push_back(bt);
    for (const Ty* e : each)
    {
      if (!e || types.unqualified(e)->kind != TyKind::Class || (types.unqualified(e) != base && !isBaseClass(base, e)))
        continue;
      std::optional<bool> r = publicBaseOf(e, base, depth + 1);
      if (r && *r)
        return true;
      undecided = undecided || !r;
    }
  }
  return undecided ? std::nullopt : std::optional<bool>(false);
}

// Whether a declared special member is as the implicit one, by the class's parts: a defaulted one, but for whether it throws where
// it says so itself (`W& operator=(W&&) noexcept = default;`, [dcl.fct.def.default] 4).
static bool asImplicit(const FunctionDecl* f, bool throwing)
{
  return defaultedWhereDeclared(f) && !(throwing && (f->flags & DF_Noexcept));
}

auto GlobalScope::Impl::declaredSpecial(FunctionDecl* f, TraitForm form, const Ty* of) -> std::optional<bool>
{
  if (f->flags & DF_Delete)
    return false;
  if (asImplicit(f, form == TraitForm::Nothrow))
    return std::nullopt;
  if (form == TraitForm::Trivially)
    return false; // (a user-provided one, defaulted after its declaration too: FunctionDecl::defaultedOutOfLine)
  if (form == TraitForm::Nothrow)
  {
    // (as its noexcept condition says under the class's arguments: `noexcept(false)` is not; and its default arguments, which
    // the copy evaluates, [except.spec] 8)
    Subst s = of ? substFor(of) : Subst{};
    const Subst* sp = s.pairs.empty() ? nullptr : &s;
    std::optional<bool> nothrow = isNoexcept(f, sp);
    for (size_t i = 1; i < f->params.size(); ++i)
      if (auto* p = static_cast<ParamDecl*>(f->params[i]); nothrow && *nothrow && p->defaultValue)
        nothrow = defaultArgumentNothrow(p, sp);
    return nothrow;
  }
  return true;
}

auto GlobalScope::Impl::constructibleFromSelf(const Ty* t, bool move, TraitForm form, int depth, const Ty* from) -> std::optional<bool>
{
  return constructibleFrom(t, move ? GlobalScope::Given::Ending : GlobalScope::Given::ConstLvalue, form, depth, from);
}

auto GlobalScope::Impl::constructibleFromItself(const Ty* t, bool move, TraitForm form) -> std::optional<bool>
{
  using Given = GlobalScope::Given;
  const Ty* own = types.unqualified(t);
  if (!constHasConstructorTemplate(own) ||
      (!t->isVolatile && ownConstructorTakes(classDefinition(own), own, !move ? Given::ConstLvalue : t->isConst ? Given::ConstEnding : Given::Ending)))
    return constructibleFromSelf(t, move, form);
  // (a template of its class may take the object better than the copy or move constructor does)
  const Ty* given = move ? types.rref(t) : types.lref(types.qualified(t, true, t->isVolatile));
  const GlobalScope::ObjectFrom made = objectFrom(own, given, false);
  if (made.by == GlobalScope::ObjectFrom::By::Object)
    return constructibleFromSelf(t, move, form);
  const std::optional<bool> builds = makes(made, t, given, false, Reach::PublicOnly, 0);
  if (!builds || !*builds || form == TraitForm::Plain)
    return builds;
  const Subst args = argumentsOf(made.function, made.in ? made.in : own, {given});
  return form == TraitForm::Nothrow ? isNoexcept(made.function, args.empty() ? nullptr : &args) : std::optional<bool>(false);
}

auto GlobalScope::Impl::constructibleFrom(const Ty* t, GlobalScope::Given given, TraitForm form, int depth, const Ty* from, Reach reach)
  -> std::optional<bool>
{
  using By = GlobalScope::ObjectCopy::By;
  if (!t || !t->isKnown() || types.isDependent(t) || depth > maxNestedLevels)
    return std::nullopt;
  if (t->isReference())
    return t->kind != TyKind::RRef || given == GlobalScope::Given::Ending || given == GlobalScope::Given::ConstEnding; // (`int&&` binds no const int&)
  if (t->isVolatile && types.unqualified(t)->kind == TyKind::Class)
    return false; // (an implicit copy takes a const T&, which binds no volatile object)
  given = GlobalScope::partGiven(given, t->isConst);
  const Ty* u = types.unqualified(t);
  switch (u->kind)
  {
    case TyKind::Void: case TyKind::Function: case TyKind::Array: return false;
    case TyKind::Class: break;
    case TyKind::Lambda:
    {
      LambdaExpr* l = lambdaOf(u);
      if (!l)
        return std::nullopt;
      if (form != TraitForm::Plain)
      {
        // Trivially or without throwing: as each part it holds by value ([expr.prim.lambda.closure] 15,
        // its copy and move constructors are the implicit ones; a capture by reference holds a pointer).
        // (Until 2026-11-07 a capture made it unknown trivially, and a nothrow copy ignored what `[x]`
        // and `[=]` copy.)
        std::optional<std::vector<GlobalScope::ClosurePart>> parts = closureValueParts(u);
        if (!parts)
          return std::nullopt;
        const GlobalScope::ObjectCopy how = objectCopy(u, given);
        if (how.by == By::Refused)
          return false;
        for (const GlobalScope::ClosurePart& p : *parts)
          if (std::optional<bool> ok = constructibleFrom(p.type, how.parts, form, depth + 1, u); !ok || !*ok)
            return ok;
        return true;
      }
      if (const By by = objectCopy(u, given).by; by != By::Unknown)
        return by != By::Refused;
      // A closure copies (moves) its captures by value: an init-capture of a type that cannot be
      // copied (`[buffer = move(buffer)]` of a UniquePtr) makes it move-only, as C++'s deleted
      // implicit copy constructor does, and the library's Function then never copies it. (A capture
      // by copy of a named variable, `[x]`, copies it already where the lambda is written.)
      for (const LambdaCapture& cap : l->captures)
      {
        if (!cap.init || !cap.decl || cap.byRef)
          continue;
        // `[properties { move(properties) }]`: the variable has its one element's type (the
        // brace list itself is typed as a list), as `[properties = move(properties)]`.
        const Expr* init = cap.init;
        if (init->kind == NodeKind::BraceInitExpr && static_cast<const BraceInitExpr*>(init)->args.size() == 1)
          init = static_cast<const BraceInitExpr*>(init)->args[0];
        const Ty* ct = init->ty && init->ty->isKnown() && !types.isDependent(init->ty)
                         ? types.decay(types.unqualified(types.stripRef(init->ty))) : nullptr;
        if (!ct)
          continue; // (typed where the lambda's instance is: as before, copyable)
        if (std::optional<bool> ok = constructibleFrom(ct, given, form, depth + 1, u); ok && !*ok)
          return false;
      }
      return true;
    }
    case TyKind::Unknown: case TyKind::Param: case TyKind::DependentMember: case TyKind::Auto: case TyKind::Pack: return std::nullopt;
    default: return true; // scalars, pointers, enums
  }
  ClassDecl* def = classDefinition(u);
  if (!def)
    return std::nullopt;
  if (depth > 0)
    if (const std::optional<GlobalScope::ObjectFrom> made = partByTemplate(u, given, nullptr, nullptr, from, true))
    {
      if (made->by != GlobalScope::ObjectFrom::By::Constructor || form == TraitForm::Trivially)
        return false;
      const Subst own = argumentsOf(made->function, made->in ? made->in : u, {GlobalScope::givenType(u, given, types)});
      return form == TraitForm::Plain ? std::optional<bool>(true) : isNoexcept(made->function, own.empty() ? nullptr : &own);
    }
  if (depth == 0)
  {
    // An abstract class makes no object of its own; as a base (deeper) its constructors serve
    // its derived classes' all the same.
    std::optional<bool> isAbstract = abstractClass(u, {});
    if (!isAbstract || *isAbstract)
      return isAbstract ? std::optional<bool>(false) : std::nullopt;
    if (mayDestroy(u, reach) == std::optional<bool>(false))
      return false;
  }
  const GlobalScope::ObjectCopy how = objectCopy(u, given, nullptr, nullptr, from, true, depth); // (from outside: a member's too)
  if (how.by == By::Refused)
    return false;
  if (how.by == By::Unknown) // (what a closure among its parts holds: as is said of that one above)
  {
    if (def->isTypedUnion && def->inlineLimit)
      return std::nullopt; // (whether an alternative is on the heap, where a move takes its allocation, is the layout's to say)
    return form == TraitForm::Plain ? membersAllow(u, def, form, [&](const Ty* m, int d, bool) { return constructibleFrom(m, given, form, d, u); }, false, depth)
                                    : std::nullopt;
  }
  if (FunctionDecl* chosen = how.constructor)
  {
    // (A trait asks from outside the class, and a class's implicit one from a derived class:
    // private is out of reach of both, protected of the first, unless the class declares the class
    // whose implicit or defaulted one builds it its friend: Unreal's FArchiveState and FArchive.
    // Until 2026-12-01 a friend's too, and std::isConstructible of any archive false.)
    // (the class whose implicit one builds it: its friend, or a class of the audience of the constructor's label)
    if (chosen->access == Access::Private || (depth == 0 && chosen->access == Access::Protected))
      if (!(depth == 0 && reach != Reach::PublicOnly) && !(from && classReaches(chosen, def, u, from)))
        return false;
    if (!asImplicit(chosen, form == TraitForm::Nothrow))
      return declaredSpecial(chosen, form, u); // (objectCopy asked the parts of a defaulted one)
  }
  if (form == TraitForm::Plain)
    return true; // (objectCopy asked its parts)
  // A typed union that keeps an alternative on the heap (design.md 8.5, "inline(N)"): a copy of that one allocates, and a move
  // takes its allocation, whatever its class.
  if (def->isTypedUnion && def->inlineLimit)
  {
    std::vector<DataMember> members;
    if (!dataMembers(u, def, members))
      return std::nullopt;
    const Subst args = substFor(u);
    const size_t own = members.size() - def->alternatives.size();
    for (size_t i = 0; i < members.size(); ++i)
    {
      const std::optional<bool> boxed = i < own ? std::optional<bool>(false) : constBoxedAlternative(def, members[i].type, args.empty() ? nullptr : &args, depth);
      if (!boxed)
        return std::nullopt;
      if (*boxed && (form == TraitForm::Trivially || how.parts != GlobalScope::Given::Ending))
        return false;
      const Ty* m = members[i].type;
      while (m->kind == TyKind::Array)
        m = m->inner;
      if (!*boxed && !m->isReference())
        if (const std::optional<bool> ok = constructibleFrom(m, how.parts, form, depth + 1, u); !ok || !*ok)
          return ok;
    }
    return true;
  }
  // A union's implicit one copies its bytes, so a member that copies any other way deletes it
  // ([class.copy.ctor] 10).
  TraitForm parts = def->keyword == Kw::union_ && !def->isTypedUnion ? TraitForm::Trivially : form;
  return membersAllow(u, def, form, [&](const Ty* m, int d, bool) { return constructibleFrom(m, how.parts, parts, d, u); }, false, depth);
}

auto GlobalScope::Impl::objectParts(const Ty* t, std::vector<ObjectPart>& out) -> bool
{
  auto add = [&](const Ty* declared, const Decl* member)
  {
    if (declared->isReference())
      return; // (a reference is copied, never the object it refers to)
    const Ty* type = declared;
    bool constant = type->isConst;
    while (type->kind == TyKind::Array && type->inner)
    {
      type = type->inner;
      constant = constant || type->isConst;
    }
    out.push_back({types.unqualified(type), constant, member, declared});
  };
  if (t->kind == TyKind::Lambda)
  {
    std::optional<std::vector<GlobalScope::ClosurePart>> held = closureValueParts(t);
    if (!held)
      return false;
    for (const GlobalScope::ClosurePart& p : *held)
      add(p.type, nullptr);
    return true;
  }
  ClassDecl* def = classDefinition(t);
  std::vector<const Ty*> bases;
  std::vector<DataMember> members;
  if (!def || !directBases(t, def, bases) || !dataMembers(t, def, members))
    return false;
  for (const Ty* base : bases)
    add(base, nullptr);
  for (const DataMember& m : members)
    add(m.type, m.member);
  return true;
}

auto GlobalScope::Impl::implicitCopyTakesConst(const Ty* t, int depth) -> bool
{
  std::vector<ObjectPart> parts;
  if (depth > maxNestedLevels || !objectParts(t, parts))
    return true;
  for (const ObjectPart& p : parts)
  {
    ClassDecl* def = p.type->kind == TyKind::Class ? classDefinition(p.type) : nullptr;
    if (!def && p.type->kind != TyKind::Lambda)
      continue;
    const SpecialMembers own = def ? specialMembersOf(def, p.type) : SpecialMembers{};
    if (own.copyCtorConstDeclared)
      continue;
    if (own.copyCtorDeclared || !implicitCopyTakesConst(p.type, depth + 1))
      return false;
  }
  return true;
}

auto GlobalScope::Impl::partsCopy(const Ty* t, GlobalScope::Given given, std::string* why, std::vector<const Ty*>* classes, int depth, bool alternativesAlone)
  -> std::optional<bool>
{
  using By = GlobalScope::ObjectCopy::By;
  std::vector<ObjectPart> parts;
  if (!objectParts(t, parts))
    return std::nullopt;
  ClassDecl* def = t->kind == TyKind::Class ? classDefinition(t) : nullptr;
  // (a union's copy is one of its bytes: a member whose own is not deletes it, [class.copy.ctor] 10)
  const bool bytes = def && def->keyword == Kw::union_ && !def->isTypedUnion;
  bool known = true;
  for (const ObjectPart& p : parts)
  {
    if (alternativesAlone && std::find(def->alternatives.begin(), def->alternatives.end(), p.member) == def->alternatives.end())
      continue;
    std::string of;
    const GlobalScope::Given own = p.given(given);
    std::optional<bool> copied;
    if (const std::optional<GlobalScope::ObjectFrom> made = partByTemplate(p.type, own, why ? &of : nullptr, classes, t, def && !p.member))
      copied = made->by == GlobalScope::ObjectFrom::By::Constructor;
    else if (const By by = objectCopy(p.type, own, why ? &of : nullptr, classes, t, def && !p.member, depth + 1).by; by != By::Unknown)
      copied = by != By::Refused;
    if (bytes && copied && *copied)
    {
      copied = constructibleFrom(p.type, own, TraitForm::Trivially, depth + 1, t);
      of = "which copies or moves its objects otherwise than by their bytes, as a union does";
    }
    if (copied && !*copied && given == GlobalScope::Given::Ending && def && def->isTypedUnion && def->inlineLimit &&
        std::find(def->alternatives.begin(), def->alternatives.end(), p.member) != def->alternatives.end())
    {
      // An alternative kept on the heap: its allocation changes hands, whatever its class (design.md 8.5).
      const Subst args = substFor(t);
      if (const std::optional<bool> boxed = constBoxedAlternative(def, p.declared, args.empty() ? nullptr : &args, depth); !boxed || *boxed)
        copied = boxed;
    }
    known = known && copied;
    if (!copied || *copied)
      continue;
    if (why)
      *why = "its " + partText(p, def) + ", " + of;
    return false;
  }
  return known ? std::optional<bool>(true) : std::nullopt;
}

auto GlobalScope::Impl::partText(const ObjectPart& p, const ClassDecl* def) -> std::string
{
  if (const auto* held = p.member && p.member->kind == NodeKind::ClassDecl ? static_cast<const ClassDecl*>(p.member) : nullptr)
    return held->keyword == Kw::union_ ? "anonymous union" : "anonymous struct";
  const auto* member = p.member && p.member->kind == NodeKind::VariableDecl ? static_cast<const VariableDecl*>(p.member) : nullptr;
  std::string name = member && !member->name.empty() ? std::string(debugName(member->name.last().symbol)) : std::string();
  const bool alternative = def && def->isTypedUnion && std::find(def->alternatives.begin(), def->alternatives.end(), p.member) != def->alternatives.end();
  if (alternative && name.starts_with("__alt_")) // (its field's name)
    name.erase(0, 6);
  return std::string(!def ? "capture" : !p.member ? "base" : alternative ? "alternative" : "member") + (name.empty() ? "" : " " + name) +
         " of type " + (p.constant ? "const " : "") + types.toString(p.type, &symbols);
}

auto GlobalScope::Impl::referenceInUnion(const Decl* member, const Ty* t) -> std::string
{
  // (a typed union's alternatives are the members of an anonymous union in it; those of its own stand beside that)
  auto classAround = [](const Decl* d) { return d && d->parent && d->parent->kind == NodeKind::ClassDecl ? static_cast<const ClassDecl*>(d->parent) : nullptr; };
  const ClassDecl* const c = classAround(member);
  if (!c || c->keyword != Kw::union_ || c->isTypedUnion || member->kind != NodeKind::VariableDecl || (member->flags & (DF_Static | DF_Typedef | DF_Friend)) || !t ||
      !t->isReference())
    return {};
  const ClassDecl* const around = classAround(c);
  const bool alternative = around && around->isTypedUnion && !around->alternatives.empty() && around->alternatives[0]->parent == c;
  return "the " + partText(ObjectPart{t, false, member, t}, alternative ? around : c) + (alternative ? " of the typed union " + namePartText(around->name.last()) : "") +
         ": a union holds no reference ([class.union.general] 2), write a pointer";
}

auto GlobalScope::Impl::checkInstanceUnion(const Ty* cls, ClassDecl* c) -> void
{
  const Subst subst = substFor(cls);
  Decl* const named = namedClass(c); // (the class that an anonymous union is in, whose arguments it has)
  for (Decl* m : membersRead(c))
    if (m->kind == NodeKind::VariableDecl && !absentMember(m, subst) && referenceInUnion(m, declaredTypeOf(m, nullptr, 0)).empty()) // (one of every instance: said once)
      if (const std::string wrong = referenceInUnion(m, declaredTypeOf(m, subst.empty() ? nullptr : &subst, 0)); !wrong.empty())
        reportCheckerError(c->file, m->token, wrong + " (in " + types.toString(types.classType(named, cls->args), &symbols) + ")");
}

auto GlobalScope::Impl::checkInstanceConditions(const Ty* cls, ClassDecl* c) -> void
{
  const Subst subst = substFor(cls);
  for (Decl* m : membersRead(c))
    if (m->when && m->whenKnown < 0)
    {
      const Restore outerWhy(constWhy(), std::exchange(constWhy(), std::string()));
      if (whenMemberHolds(m, subst))
        continue;
      const QualifiedName* name = m->kind == NodeKind::VariableDecl ? &static_cast<VariableDecl*>(m)->name : nullptr;
      reportCheckerError(c->file, m->token, "the `when` condition of " + types.toString(cls, &symbols) + "'s member " +
                                              (name && !name->empty() ? std::string(symbols.name(name->last().symbol)) : std::string("?")) +
                                              " is no constant the compiler could evaluate (design.md 19)" + (constWhy().empty() ? "" : ": " + constWhy()));
    }
}

auto GlobalScope::Impl::classText(const Ty* t) -> std::string
{
  Decl* anonymous = t->kind == TyKind::Class ? anonymousMember(t->decl) : nullptr;
  return anonymous ? accessName(anonymous) : types.toString(t, &symbols);
}

auto GlobalScope::Impl::partReaches(const FunctionDecl* f, ClassDecl* def, const Ty* part, const Ty* from, bool isBase) -> bool
{
  return (f->access != Access::Private && (isBase || f->access != Access::Protected)) || (from && classReaches(f, def, part, from));
}

auto GlobalScope::Impl::classReaches(const FunctionDecl* f, ClassDecl* def, const Ty* part, const Ty* from) -> bool
{
  ClassDecl* const code = from->kind == TyKind::Class ? classDefinition(from) : closureClass(from);
  if (!code || !def->ownScope)
    return false;
  std::vector<Scope*> context;
  accessContext(code, context);
  FunctionDecl* const fn = functionAround(code);
  return openToOwnCode(Access::Private, def, part, context, from, fn) || grantingFriend(def, fn, context, part, from) || labelAudienceHolds(f, code);
}

auto GlobalScope::Impl::ownConstructorTakes(ClassDecl* def, const Ty* t, GlobalScope::Given given) -> bool
{
  using Given = GlobalScope::Given;
  if (!def || (given != Given::ConstLvalue && given != Given::Ending))
    return false;
  const SpecialMembers own = specialMembersOf(def, t);
  if (given == Given::ConstLvalue) // (a deleted one too)
    return own.copyCtor || (!own.copyCtorDeclared && implicitCopyTakesConst(t));
  if (own.moveCtor && own.moveCtor != own.moveCtorConst && !(own.moveCtor->flags & DF_Default))
    return true;
  // (the implicit one, or one `= default`, that is deleted, as a part cannot be moved, is no candidate, [class.copy.ctor] 10)
  const bool implicit = !own.copyCtorDeclared && !own.moveCtorDeclared && !own.copyAssignDeclared && !own.moveAssignDeclared && !own.destructor;
  return (implicit || (own.moveCtor && own.moveCtor != own.moveCtorConst)) && objectCopy(t, given).by == GlobalScope::ObjectCopy::By::Move;
}

auto GlobalScope::Impl::partByTemplate(const Ty* t, GlobalScope::Given given, std::string* why, std::vector<const Ty*>* classes, const Ty* from,
                                       bool isBase) -> std::optional<GlobalScope::ObjectFrom>
{
  using By = GlobalScope::ObjectFrom::By;
  ClassDecl* def = constHasConstructorTemplate(t) ? classDefinition(t) : nullptr;
  if (!def || ownConstructorTakes(def, t, given))
    return std::nullopt;
  GlobalScope::ObjectFrom made = objectFrom(t, GlobalScope::givenType(t, given, types), false);
  if (made.by == By::Object || made.by == By::Nothing)
    return std::nullopt;
  if (classes)
    classes->push_back(t);
  std::string refused;
  if (made.by == By::Ambiguous)
    refused = "which more than one of its constructors takes, none of them the best";
  else if (made.function->flags & DF_Delete)
    refused = "whose constructor template that takes it is deleted";
  else if (!partReaches(made.function, made.in ? classDefinition(made.in) : def, made.in ? made.in : t, from, isBase))
    refused = std::string("whose constructor template that takes it is ") + (made.function->access == Access::Private ? "private" : "protected");
  if (!refused.empty())
    made.by = By::Nothing;
  if (why)
    *why = refused;
  return made;
}

auto GlobalScope::Impl::objectCopy(const Ty* t, GlobalScope::Given given, std::string* why, std::vector<const Ty*>* classes, const Ty* from, bool isBase,
                                    int depth) -> GlobalScope::ObjectCopy
{
  using Given = GlobalScope::Given;
  using By = GlobalScope::ObjectCopy::By;
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!t || !t->isKnown() || types.isDependent(t) || depth > maxNestedLevels)
    return {};
  if (t->kind != TyKind::Class && t->kind != TyKind::Lambda)
    return {By::Copy, nullptr, given}; // (a number, a pointer: its value)
  ClassDecl* def = t->kind == TyKind::Class ? classDefinition(t) : nullptr;
  if (t->kind == TyKind::Class && !def)
    return {};
  if (classes && def)
    classes->push_back(t);
  const SpecialMembers own = def ? specialMembersOf(def, t) : SpecialMembers{}; // (a closure declares none)
  const bool ends = given == Given::Ending || given == Given::ConstEnding;
  const bool constant = given == Given::ConstLvalue || given == Given::ConstEnding;
  auto refused = [&](const std::string& text, bool none = false)
  {
    if (why)
      *why = text;
    GlobalScope::ObjectCopy how{By::Refused};
    how.none = none;
    return how;
  };
  // A part's constructor that the class whose implicit or defaulted one makes the part does not reach deletes that one.
  auto reached = [&](const FunctionDecl* f) { return depth == 0 || partReaches(f, def, t, from, isBase); };
  auto unreachable = [](const FunctionDecl* f) { return f->access == Access::Private ? "is private" : "is protected"; };
  if (ends)
  {
    // T(T&&), which takes no const object, before T(const T&&).
    for (const bool takesConst : {false, true})
    {
      if (constant && !takesConst)
        continue;
      FunctionDecl* move = takesConst ? own.moveCtorConst : own.moveCtor == own.moveCtorConst ? nullptr : own.moveCtor;
      if (move && (takesConst ? own.moveConstTied : own.moveTied))
        return refused("which has two move constructors, neither the better", true);
      if (move && ((move->flags & DF_Delete) || !reached(move)))
        return refused(std::string("whose move constructor ") + ((move->flags & DF_Delete) ? "is deleted" : unreachable(move)));
      if (move && !(move->flags & DF_Default))
        return {By::Constructor, move};
      if (takesConst || (!move && (own.copyCtorDeclared || own.moveCtorDeclared || own.copyAssignDeclared || own.moveAssignDeclared || own.destructor)))
        continue; // (`T(const T&&) = default;` is a deleted one, [dcl.fct.def.default] 2)
      // An implicit one, or one `= default`, that is deleted as a part's class has none that moves it is no candidate: the
      // object is copied, all of it ([over.match.funcs.general] 8).
      const std::optional<bool> moves = partsCopy(t, Given::Ending, nullptr, classes, depth);
      if (!moves)
        return {};
      if (*moves)
        return {By::Move, move, Given::Ending};
    }
  }
  FunctionDecl* copy = given == Given::Lvalue && own.copyCtorNonConst ? own.copyCtorNonConst : own.copyCtor;
  if (copy && (copy == own.copyCtorNonConst ? own.copyNonConstTied : own.copyTied))
    return refused("which has two copy constructors, neither the better", true);
  if (copy && ((copy->flags & DF_Delete) || !reached(copy)))
    return refused(std::string("whose copy constructor ") + ((copy->flags & DF_Delete) ? "is deleted" : unreachable(copy)));
  if (copy && !(copy->flags & DF_Default))
    return {By::Constructor, copy};
  const std::string takesNone = ends ? "takes no object that ends" : "takes no const object";
  if (!copy && own.copyCtorNonConst)
    return refused("whose copy constructor `" + std::string(debugName(def->name.last().symbol)) + "(" + types.toString(t, &symbols) + "&)` " + takesNone, true);
  // Declared, a copy constructor leaves the class no implicit one, whatever its requires clause, and a move constructor or
  // assignment deletes it ([class.copy.ctor] 6).
  if (!copy && own.copyCtorDeclared)
    return refused("none of whose copy constructors' constraints it satisfies", true);
  if (!copy && own.moveCtorDeclared)
    return refused("which has a move constructor but no copy constructor");
  if (!copy && own.moveAssignDeclared)
    return refused("which declares a move assignment but no copy constructor");
  const bool takesConst = copy ? copy == own.copyCtor : implicitCopyTakesConst(t, depth);
  std::string part;
  if (!takesConst && given != Given::Lvalue)
  {
    if (why)
      partsCopy(t, Given::ConstLvalue, &part, classes, depth);
    return refused("whose implicit copy constructor " + takesNone + (part.empty() ? "" : ": " + part), true);
  }
  const Given parts = takesConst ? Given::ConstLvalue : Given::Lvalue;
  const std::optional<bool> copies = partsCopy(t, parts, why ? &part : nullptr, classes, depth);
  if (!copies)
    return {};
  if (!*copies)
    return refused("whose implicit copy constructor is deleted: " + part);
  return {By::Copy, copy, parts};
}

auto GlobalScope::Impl::memberwiseBesideConstructors(const ClassDecl* def) -> bool
{
  return def && def->keyword == Kw::struct_ && !def->isTypedUnion && !def->isClosure;
}

auto GlobalScope::Impl::memberwiseTakes(const Ty* t, ClassDecl* def, const std::vector<const Ty*>& args) -> bool
{
  return memberwiseBesideConstructors(def) && aggregateTakes(t, def, args, true);
}

auto GlobalScope::Impl::declaresEqualityOrConversion(const Ty* t, ClassDecl* def, int depth) -> bool
{
  if (!def || depth > 64)
    return false;
  for (Decl* m : membersRead(def))
  {
    if (m->kind != NodeKind::FunctionDecl)
      continue;
    auto* f = static_cast<FunctionDecl*>(m);
    if (f->name.empty())
      continue;
    const NamePart& last = f->name.last();
    if (last.special == 2 && P(last.opToken) == P::EqEq)
      return true; // (its own, written, defaulted, deleted, a friend, or the one its defaulted <=> implies)
    if (last.special == 3 && (f->flags & DF_Implicit))
      return true; // `implicit operator i32()`: `a == b` is the conversion's, as before
  }
  std::vector<const Ty*> bases;
  if (directBases(t, def, bases))
    for (const Ty* b : bases)
    {
      const Ty* base = types.unqualified(types.stripRef(b));
      if (base->kind == TyKind::Class && declaresEqualityOrConversion(base, classDefinition(base), depth + 1))
        return true;
    }
  return false;
}

auto GlobalScope::Impl::declaredEquality(const Ty* t, int depth) -> FunctionDecl*
{
  t = types.unqualified(types.stripRef(t));
  ClassDecl* def = t->kind == TyKind::Class && depth <= maxNestedLevels ? classDefinition(t) : nullptr;
  if (!def)
    return nullptr;
  const Subst s = substFor(t);
  FunctionDecl* found = nullptr;
  for (Decl* m : membersRead(def))
  {
    auto* f = m->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(m) : nullptr;
    if (!f || f->name.empty() || f->name.last().special != 2 || P(f->name.last().opToken) != P::EqEq || f->params.empty())
      continue;
    const Ty* other = declaredTypeOf(f->params[f->params.size() - 1], s.pairs.empty() ? nullptr : &s, 0);
    if (other && types.unqualified(types.stripRef(other)) == t)
      return f;
    found = found ? found : f;
  }
  std::vector<const Ty*> bases;
  if (!found && directBases(t, def, bases))
    for (const Ty* b : bases)
      found = found ? found : declaredEquality(b, depth + 1);
  return found;
}

auto GlobalScope::Impl::comparesCopies(FunctionDecl* f, const Subst& classArgs) -> bool
{
  const Ty* fnTy = declaredTypeOf(f, classArgs.empty() ? nullptr : &classArgs, 0);
  return fnTy && fnTy->kind == TyKind::Function && fnTy->args.size() == 1 && fnTy->args[0]->isKnown() && !fnTy->args[0]->isReference();
}

auto GlobalScope::Impl::ordersPartially(FunctionDecl* f, const Subst& classArgs) -> bool
{
  if (!f)
    return true;
  const Decl* const partial = libraryDecl("partial_ordering", NodeKind::UsingAliasDecl);
  const Type* written = f->trailingReturn ? f->trailingReturn : f->returnType;
  Decl* in = f;
  for (int level = 0; partial && written && written->kind == NodeKind::NamedType && level < maxNestedLevels; ++level) // (through aliases)
  {
    const LocalStack code(in);
    Decl* const named = lookupTypeName(static_cast<const NamedType*>(written), lexicalScopeOf(in), &code, 0, classArgs.empty() ? nullptr : &classArgs).decl;
    if (named == partial)
      return true;
    if (named && named->kind == NodeKind::UsingAliasDecl)
      written = static_cast<UsingAliasDecl*>(named)->type;
    else if (named && named->kind == NodeKind::VariableDecl && (named->flags & DF_Typedef))
      written = static_cast<VariableDecl*>(named)->type;
    else
      return false;
    in = named;
  }
  return false;
}

auto GlobalScope::Impl::implicitEqualityOf(const Ty* t, int depth, const std::string& prefix) -> std::optional<std::string>
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!t || t->kind != TyKind::Class || !t->isKnown() || types.isDependent(t) || mentionsUnknown(t) || depth > 64)
    return std::nullopt;
  ClassDecl* def = classDefinition(t);
  if (!memberwiseBesideConstructors(def) || !def->file || def->file->isImported || (def->attributes & ATTR_Draft) ||
      declaresEqualityOrConversion(t, def, 0))
    return std::nullopt;
  // How a base or member of type m compares: "" by an == (a scalar's built-in one, a class's own or free one, a struct's
  // implicit one), else why the struct has none.
  auto compares = [&](const Ty* m, const std::string& name) -> std::optional<std::string>
  {
    m = types.unqualified(m);
    while (m->kind == TyKind::Array && m->inner)
      m = types.unqualified(m->inner);
    switch (m->kind)
    {
      case TyKind::Pointer: case TyKind::MemberPointer: case TyKind::Nullptr: case TyKind::Function:
        return "its " + name + " is a pointer";
      case TyKind::Class:
        break;
      case TyKind::Bool: case TyKind::Char: case TyKind::Int: case TyKind::Float: case TyKind::Enum: case TyKind::Vector:
        return std::string();
      default:
        return std::nullopt; // (not known yet: no implicit ==)
    }
    if (!m->isKnown() || types.isDependent(m) || mentionsUnknown(m))
      return std::nullopt;
    if (m->decl && (m->decl == libraryDecl("UniquePtr", NodeKind::ClassDecl) || m->decl == libraryDecl("SharedPtr", NodeKind::ClassDecl)))
      return "its " + name + " is an owning pointer";
    ClassDecl* mdef = classDefinition(m);
    if (!mdef)
      return std::nullopt;
    if (mdef->isTypedUnion)
      return std::string(); // (the alternative held, then its value: design.md 8.5)
    std::string shown = types.toString(m, &symbols);
    if (mdef->keyword == Kw::union_)
      return "its " + name + ", a " + shown + ", is a union";
    if (std::optional<std::string> inner = implicitEqualityOf(m, depth + 1, name))
      return *inner; // a struct of its own: its implicit ==, or why it has none
    if (FunctionDecl* f = declaredEquality(m))
    {
      const std::string closed = f->flags & DF_Delete ? std::string("a deleted") : closedPartOperator(f, m, t);
      return closed.empty() ? std::string() : "its " + name + ", a " + shown + ", has " + closed + " operator==";
    }
    const Ty* operand = types.lref(types.qualified(m, true, false));
    if (outer && outer->findFreeOperator(uint32_t(P::EqEq), operand, operand, mdef))
      return std::string();
    if (declaresEqualityOrConversion(m, mdef, 0))
      return std::string(); // (an inherited ==, or the conversion its `a == b` takes)
    return "its " + name + ", a " + shown + ", has no operator==";
  };
  std::vector<const Ty*> bases;
  if (!directBases(t, def, bases))
    return std::nullopt;
  for (const Ty* b : bases)
  {
    const Ty* base = types.unqualified(types.stripRef(b));
    std::optional<std::string> why = compares(base, (depth > 0 ? prefix + "'s base " : "base ") + types.toString(base, &symbols));
    if (!why || !why->empty())
      return why;
  }
  Subst s = substFor(t);
  const Subst* sp = s.pairs.empty() ? nullptr : &s;
  for (Decl* m : membersRead(def))
  {
    // An anonymous struct's or union's members are the class's own: none compares them (codegen's memberwiseEqual).
    if (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.empty() && static_cast<ClassDecl*>(m)->isDefinition)
    {
      std::string what = static_cast<ClassDecl*>(m)->keyword == Kw::union_ ? "union" : "struct";
      return depth > 0 ? "its " + prefix + " has an anonymous " + what : "it has an anonymous " + what;
    }
    if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef | DF_Friend)) || absentMember(m, s))
      continue;
    auto* v = static_cast<VariableDecl*>(m);
    if (v->name.empty())
      continue; // (an unnamed bit-field: padding)
    const Ty* mt = declaredTypeOf(m, sp, 0);
    if (!mt || !mt->isKnown() || types.isDependent(mt) || mentionsUnknown(mt))
      return std::nullopt;
    std::string name = (depth > 0 ? prefix + "'s member " : "member ") + std::string(symbols.name(v->name.last().symbol));
    if (mt->isReference())
      return "its " + name + " is a reference";
    std::optional<std::string> why = compares(mt, name);
    if (!why || !why->empty())
      return why;
  }
  return std::string();
}

auto GlobalScope::Impl::aggregateClass(const Ty* u) -> std::optional<bool>
{
  ClassDecl* def = u && u->kind == TyKind::Class && !u->isBraceList() ? classDefinition(u) : nullptr;
  if (!def)
    return std::nullopt;
  if (def->isTypedUnion || def->isClosure)
    return false;
  auto hidden = [&](Access access) { return access == Access::Private || access == Access::Protected || (access == Access::Default && def->keyword == Kw::class_); };
  const Subst s = substFor(u);
  for (Decl* m : membersRead(def))
  {
    if ((m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor)) ||
        (m->kind == NodeKind::UsingNameDecl && inheritsConstructors(static_cast<UsingNameDecl*>(m), def)))
      return false;
    bool data = (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef | DF_Friend))) ||
                (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.parts.empty() && static_cast<ClassDecl*>(m)->isDefinition);
    if (data && hidden(m->access) && !absentMember(m, s))
      return false;
  }
  for (const ClassDecl::Base& b : def->bases)
    if (b.isVirtual || hidden(b.access))
      return false;
  std::optional<bool> polymorphic = polymorphicClass(u);
  return polymorphic ? std::optional<bool>(!*polymorphic) : std::nullopt;
}

auto GlobalScope::Impl::aggregateTakes(const Ty* t, ClassDecl* def, const std::vector<const Ty*>& args, bool besideConstructors) -> bool
{
  const Subst s = substFor(t);
  for (Decl* m : membersRead(def))
    if (((m->flags & DF_Constructor) || (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)) && !absentMember(m, s))) &&
        ((m->flags & DF_Constructor) || m->access == Access::Private || m->access == Access::Protected))
      if (!(besideConstructors && (m->flags & DF_Constructor)))
        return false; // no aggregate: it declares a constructor (a deleted one too), or hides a member
  for (const ClassDecl::Base& b : def->bases)
    if (b.isVirtual || b.access == Access::Private || b.access == Access::Protected)
      return false;
  if (polymorphicClass(t).value_or(true))
    return false;
  std::vector<const Ty*> parts;
  if (!def->bases.empty())
    inheritedConstructorSources(def, t, parts, 0);
  if (!parts.empty())
    return false; // (`using First::First;`: a constructor inherited is one as well, [dcl.init.aggr] 1.1)
  if (!directBases(t, def, parts) || !fieldTypes(t, def, parts))
    return false;
  if (def->keyword == Kw::union_ && parts.size() > 1)
    parts.resize(1); // (a union's first member: the one a list initializes)
  if (args.size() > parts.size())
    return false;
  // (beside constructors, a value for every part: `Pair<OptimizedSignalID, int>(input)` was its first member built from
  // the deserialiser, the second never loaded, where DeserialiserHelper asks isConstructible; design.md 30)
  if (besideConstructors && args.size() != parts.size())
    return false;
  for (size_t i = 0; i < args.size(); ++i)
    if (!traitValue("initializes", {parts[i], args[i]}).value_or(false))
      return false;
  return true;
}

auto GlobalScope::Impl::assignableFromSelf(const Ty* t, bool move, TraitForm form, int depth, const Ty* from, bool isBase) -> std::optional<bool>
{
  return assignableFrom(t, move ? GlobalScope::Given::Ending : GlobalScope::Given::ConstLvalue, form, depth, from, isBase);
}

auto GlobalScope::Impl::assignableFrom(const Ty* t, GlobalScope::Given given, TraitForm form, int depth, const Ty* from, bool isBase) -> std::optional<bool>
{
  if (!t || !t->isKnown() || types.isDependent(t) || depth > maxNestedLevels)
    return std::nullopt;
  if (t->isReference())
  {
    t = types.stripRef(t); // `T& = T&`: a copy assignment of T
    given = GlobalScope::Given::ConstLvalue;
  }
  const Ty* const u = types.unqualified(t);
  ClassDecl* const def = u->kind == TyKind::Class && !t->isConst && !t->isVolatile ? classDefinition(u) : nullptr;
  ClassDecl* const whole = def && from ? classDefinition(from) : nullptr;
  const bool part = whole && !whole->isTypedUnion;
  // (a class with a part of such a class has an operator=(T&) alone itself, [class.copy.assign] 2, whatever else the part's takes)
  if (part && given == GlobalScope::Given::ConstLvalue && assignsNonConstAlone(u))
    return false;
  Subst args;
  FunctionDecl* const other = def ? otherAssignment(u, given, &args, !part) : nullptr;
  if (!other)
    return assignableByOwn(t, given, form, depth, from, isBase);
  if ((other->flags & DF_Delete) || (depth > 0 && !partReaches(other, def, u, from, isBase)))
    return false;
  return form == TraitForm::Nothrow ? isNoexcept(other, &args) : std::optional<bool>(form == TraitForm::Plain);
}

auto GlobalScope::Impl::assignableByOwn(const Ty* t, GlobalScope::Given given, TraitForm form, int depth, const Ty* from, bool isBase) -> std::optional<bool>
{
  if (!t || !t->isKnown() || types.isDependent(t) || depth > maxNestedLevels)
    return std::nullopt;
  if (t->isConst || (t->isVolatile && types.unqualified(t)->kind == TyKind::Class))
    return false; // (an implicit assignment is no volatile member)
  const Ty* u = types.unqualified(t);
  switch (u->kind)
  {
    case TyKind::Void: case TyKind::Function: case TyKind::Array: return false;
    case TyKind::Class: break;
    case TyKind::Lambda:
    {
      LambdaExpr* l = lambdaOf(u);
      if (!l)
        return std::nullopt;
      return l->captures.empty() && !l->defaultCapture; // a closure with captures has a deleted assignment
    }
    case TyKind::Unknown: case TyKind::Param: case TyKind::DependentMember: case TyKind::Auto: case TyKind::Pack: return std::nullopt;
    default: return true;
  }
  ClassDecl* def = classDefinition(u);
  if (!def)
    return std::nullopt;
  SpecialMembers s = specialMembersOf(def, u);
  bool move = given == GlobalScope::Given::Ending;
  FunctionDecl* chosen = s.assignmentFrom(given);
  if (chosen)
  {
    // (A base's or member's that is out of reach of the class whose implicit or defaulted one assigns it deletes that one,
    // [class.copy.assign] 7; until 2026-12-01 its access was never asked, and std::isCopyAssignable of a class holding a member
    // assigned privately true.)
    if (depth > 0 && !partReaches(chosen, def, u, from, isBase))
      return false;
    if ((chosen->flags & DF_Delete) || !defaultedWhereDeclared(chosen))
    {
      const std::optional<bool> own = declaredSpecial(chosen, form, u);
      // (`a = b` makes the object that an operator=(T) takes, which may throw too; the noexcept of the implicit assignment of a class
      // that holds one counts the operator= alone, [except.spec] 8)
      const bool makes = form == TraitForm::Nothrow && depth == 0 && own && *own && selfParameter(chosen->params[0], def, u) == 4;
      return makes ? constructibleFrom(u, given, TraitForm::Nothrow) : own;
    }
    move = move && chosen == s.moveAssign; // (a copy assignment, the only one declared, copies the parts)
  }
  else
  {
    if (s.copyAssignDeclared || s.moveAssignDeclared || s.moveCtorDeclared)
      return false; // a declared move operation deletes the implicit copy assignment
    move = move && !s.copyCtorDeclared && !s.destructor;
  }
  // (a move assignment that a part refuses is none, as below: the copy assignment takes the object that ends)
  if (def->isTypedUnion)
  {
    const std::optional<bool> moves = move ? typedUnionAssigned(u, def, true, TraitForm::Plain, depth) : std::optional<bool>(false);
    if (!moves || (*moves && form == TraitForm::Plain))
      return moves;
    return typedUnionAssigned(u, def, *moves, form, depth);
  }
  const GlobalScope::Given as = move                           ? GlobalScope::Given::Ending
                              : !chosen                        ? assignedPartsAs(u, given, depth)
                              : chosen == s.copyAssignNonConst ? GlobalScope::Given::Lvalue
                                                               : GlobalScope::Given::ConstLvalue;
  auto parts = [&](TraitForm asked)
  {
    return membersAllow(u, def, asked, [&](const Ty* m, int d, bool base) { return assignableFrom(m, as, asked, d, u, base); }, true, depth);
  };
  // A move assignment, implicit or defaulted, that C++ defines as deleted is no candidate ([over.match.funcs.general] 8): the copy
  // assignment takes the object that ends.
  if (const std::optional<bool> moves = move ? parts(TraitForm::Plain) : std::optional<bool>(true); !moves || !*moves)
    return moves ? assignableByOwn(t, GlobalScope::Given::ConstLvalue, form, depth, from, isBase) : std::nullopt;
  else if (move && form == TraitForm::Plain)
    return moves;
  // (a defaulted one that says itself whether it throws: where its parts are assigned at all)
  if (chosen && !asImplicit(chosen, form == TraitForm::Nothrow))
  {
    const std::optional<bool> assigns = move ? std::optional<bool>(true) : parts(TraitForm::Plain);
    return assigns && *assigns ? declaredSpecial(chosen, form, u) : assigns;
  }
  return parts(form);
}

auto GlobalScope::Impl::assignedObjectAs(const Ty* t, const Ty* given) -> GlobalScope::Given
{
  using Given = GlobalScope::Given;
  t = types.unqualified(types.stripRef(t));
  const Ty* const object = types.unqualified(types.stripRef(given));
  if (object == t || (object->kind == TyKind::Class && isBaseClass(t, object)))
    return GlobalScope::givenAs(given);
  ClassDecl* const def = object->kind == TyKind::Class && !given->isBraceList() ? classDefinition(t) : nullptr;
  const SpecialMembers own = def ? specialMembersOf(def, t) : SpecialMembers{};
  const Ty* reference = nullptr;
  if (!def || own.copyAssignDeclared || own.moveAssignDeclared || assignedFrom(t, given, reference).by != GlobalScope::ObjectFrom::By::Conversion)
    return Given::Ending; // (the one of its own that takes it is chosen beside its others)
  return reference->kind == TyKind::RRef ? Given::Ending : Given::ConstLvalue;
}

auto GlobalScope::Impl::assignedPartsAs(const Ty* t, GlobalScope::Given given, int depth) -> GlobalScope::Given
{
  using Given = GlobalScope::Given;
  t = types.unqualified(types.stripRef(t));
  ClassDecl* const def = given == Given::Lvalue && t->kind == TyKind::Class ? classDefinition(t) : nullptr;
  if (!def || def->isTypedUnion || def->keyword == Kw::union_ || traitValue("isCopyAssignable", {t}).value_or(true))
    return Given::ConstLvalue;
  return implicitAssignmentTakesConst(t, depth) ? Given::ConstLvalue : Given::Lvalue;
}

auto GlobalScope::Impl::implicitAssignmentTakesConst(const Ty* t, int depth) -> bool
{
  std::vector<ObjectPart> parts;
  if (ClassDecl* const def = classDefinition(t); depth > maxNestedLevels || !def || def->isTypedUnion || !objectParts(t, parts))
    return true;
  return std::all_of(parts.begin(), parts.end(), [&](const ObjectPart& p)
  {
    ClassDecl* const def = p.type->kind == TyKind::Class ? classDefinition(p.type) : nullptr;
    const SpecialMembers own = def ? specialMembersOf(def, p.type) : SpecialMembers{};
    return own.copyAssignDeclared ? own.copyAssign || !own.copyAssignNonConst : !def || implicitAssignmentTakesConst(p.type, depth + 1);
  });
}

auto GlobalScope::Impl::hasOtherAssignment(const Ty* t) -> bool
{
  if (!t || t->kind != TyKind::Class || !t->isKnown() || types.isDependent(t) || mentionsUnknown(t))
    return false;
  return constAnswer(declaresOtherAssignment, t, [&]() -> std::optional<bool>
  {
    ClassDecl* const def = classDefinition(t);
    if (!def || def->isTypedUnion)
      return false;
    auto assigns = [](const QualifiedName& name) { return !name.empty() && name.last().special == 2 && P(name.last().opToken) == P::Assign; };
    for (Decl* m : membersRead(def))
    {
      if (m->kind == NodeKind::UsingNameDecl && assigns(static_cast<UsingNameDecl*>(m)->name))
        return true;
      auto* const f = m->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(m) : nullptr;
      if (f && assigns(f->name) && f->params.size() == 1 && (!f->templateParams.empty() || !selfParameter(f->params[0], def, t)))
        return true;
    }
    return false;
  });
}

auto GlobalScope::Impl::ownAssignmentTakes(const Ty* t, GlobalScope::Given given) -> bool
{
  using Given = GlobalScope::Given;
  ClassDecl* const def = classDefinition(t);
  const SpecialMembers own = specialMembersOf(def, t);
  if (own.copyAssign && own.copyAssignByValue)
    return true; // (which takes any object)
  const bool takesConst = own.copyAssign || (!own.copyAssignDeclared && implicitAssignmentTakesConst(t));
  if (given == Given::ConstLvalue)
    return takesConst;
  if (given == Given::Lvalue)
    return own.copyAssignNonConst || (!own.copyAssignDeclared && !takesConst);
  if (given == Given::ConstEnding)
    return own.moveAssignConst;
  FunctionDecl* const move = own.moveAssign == own.moveAssignConst ? nullptr : own.moveAssign;
  if (move && !(move->flags & DF_Default))
    return true; // (a deleted one too)
  // (one that is implicit, or `= default`, and that C++ defines as deleted, as a part has none for it, is no candidate,
  // [over.match.funcs.general] 8)
  const bool implicit = !own.copyCtorDeclared && !own.moveCtorDeclared && !own.copyAssignDeclared && !own.moveAssignDeclared && !own.destructor;
  return (move || implicit) &&
         membersAllow(t, def, TraitForm::Plain, [&](const Ty* m, int d, bool base) { return assignableFrom(m, given, TraitForm::Plain, d, t, base); }, true, 0)
           .value_or(true);
}

auto GlobalScope::Impl::otherAssignment(const Ty* t, GlobalScope::Given given, Subst* args, bool conversions) -> FunctionDecl*
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!hasOtherAssignment(t) || ownAssignmentTakes(t, given))
    return nullptr;
  ClassDecl* const def = classDefinition(t);
  const std::vector<const Ty*> object{GlobalScope::givenType(t, given, types)};
  Subst subst;
  FunctionDecl* const f = constClassOperator(t, P::Assign, object, subst, 0, true, t, conversions);
  if (!f || (f->templateParams.empty() && f->params.size() == 1 && selfParameter(f->params[0], def, t)) || !callableAssignment(def, f) ||
      implicitAssignmentBeats(def, t, f, subst, object[0]))
    return nullptr;
  if (!args)
    return f;
  if (!f->templateParams.empty())
  {
    deduceCall(f, declaredTypeOf(f, subst.empty() ? nullptr : &subst, 0), object, subst);
    fillDefaultTemplateArgs(f, subst);
  }
  *args = std::move(subst);
  return f;
}

auto GlobalScope::Impl::assignsNonConstAlone(const Ty* t) -> bool
{
  t = types.unqualified(types.stripRef(t));
  ClassDecl* const def = t->kind == TyKind::Class ? classDefinition(t) : nullptr;
  if (!def)
    return false;
  const SpecialMembers own = specialMembersOf(def, t);
  return own.copyAssignNonConst && !own.copyAssign;
}

auto GlobalScope::Impl::assignsNoConst(const Ty* t, GlobalScope::Given given) -> bool
{
  using Given = GlobalScope::Given;
  t = types.unqualified(types.stripRef(t));
  if (given == Given::Lvalue || traitValue(given == Given::Ending ? "isMoveAssignable" : "isCopyAssignable", {t}).value_or(true))
    return false;
  return !assignableFrom(t, given, TraitForm::Plain).value_or(true) && assignableFrom(t, Given::Lvalue, TraitForm::Plain).value_or(false);
}

auto GlobalScope::Impl::partAssignedNoConst(const Ty* t, GlobalScope::Given given) -> std::string
{
  using Given = GlobalScope::Given;
  t = types.unqualified(types.stripRef(t));
  std::vector<ObjectPart> parts;
  if (traitValue(given == Given::Ending ? "isMoveAssignable" : "isCopyAssignable", {t}).value_or(true) || !objectParts(t, parts))
    return {};
  for (const ObjectPart& p : parts)
    if (!p.constant && p.type->kind == TyKind::Class && !assignableFrom(p.type, Given::ConstLvalue, TraitForm::Plain, 1, t, !p.member).value_or(true) &&
        assignableFrom(p.type, Given::Lvalue, TraitForm::Plain, 1, t, !p.member).value_or(false))
      return "its " + partText(p, classDefinition(t));
  return {};
}

auto GlobalScope::Impl::typedUnionAssigned(const Ty* u, ClassDecl* def, bool move, TraitForm form, int depth) -> std::optional<bool>
{
  std::vector<DataMember> members;
  if (!dataMembers(u, def, members))
    return std::nullopt;
  const Subst args = substFor(u);
  const size_t own = members.size() - def->alternatives.size();
  for (size_t i = 0; i < members.size(); ++i)
  {
    const Ty* const declared = members[i].type;
    if (i < own && (declared->isReference() || isConstObject(declared)))
      return false;
    const Ty* m = declared;
    while (m->kind == TyKind::Array)
      m = m->inner;
    if (i < own)
    {
      if (const std::optional<bool> assigned = assignableFromSelf(m, move, form, depth + 1, u); !assigned || !*assigned)
        return assigned;
      continue;
    }
    const std::optional<bool> boxed = constBoxedAlternative(def, declared, args.empty() ? nullptr : &args, depth);
    if (!boxed)
      return std::nullopt;
    if (*boxed && (form == TraitForm::Trivially || (form == TraitForm::Nothrow && !move)))
      return false; // (a copy allocates)
    if (form != TraitForm::ByOwn)
    {
      if (!*boxed || !move) // (a move takes the other's allocation, whatever its class)
        if (const std::optional<bool> built = constructibleFromSelf(m, move, form, depth + 1, u); !built || !*built)
          return built;
      if (form == TraitForm::Plain)
        continue;
      std::optional<bool> ends = form == TraitForm::Trivially ? triviallyDestructible(m, depth + 1) : destructorMayThrow(m);
      if (form == TraitForm::Nothrow && ends)
        ends = !*ends;
      if (!ends || !*ends)
        return ends;
    }
    if (*boxed)
      continue;
    const std::optional<bool> assigned = alternativeAssigned(m, move ? GlobalScope::Given::Ending : GlobalScope::Given::ConstLvalue, u, depth + 1);
    if (!assigned)
      return std::nullopt;
    if (*assigned)
      if (const std::optional<bool> as = assignableFromSelf(m, move, form, depth + 1, u); !as || !*as)
        return as;
  }
  return true;
}

auto GlobalScope::Impl::alternativeOf(const Ty* u, ClassDecl* def, const Ty* value) -> const Ty*
{
  value = types.typedUnionValueType(value);
  const Subst args = substFor(u);
  const Ty* found = nullptr;
  for (Decl* a : def->alternatives)
  {
    const Ty* type = a->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(a)->voidAlternative ? declaredTypeOf(a, args.empty() ? nullptr : &args, 0) : nullptr;
    if (!type || types.unqualified(type) != value)
      continue;
    if (found)
      return nullptr;
    found = type;
  }
  return found;
}

auto GlobalScope::Impl::alternativeAssigned(const Ty* alternative, GlobalScope::Given given, const Ty* u, int depth) -> std::optional<bool>
{
  if (!alternative)
    return std::nullopt;
  bool constant = false;
  for (; alternative->kind == TyKind::Array && alternative->inner; alternative = alternative->inner)
    constant = constant || alternative->isConst;
  return constant ? std::optional<bool>(false) : assignableFrom(alternative, given, TraitForm::Plain, depth, u);
}

auto GlobalScope::Impl::alternativeTakes(const Ty* alternative, const Ty* given, const BinaryExpr* assignment, const Ty* u) -> std::optional<bool>
{
  using Given = GlobalScope::Given;
  const Ty* const t = types.unqualified(alternative);
  ClassDecl* const def = t->kind == TyKind::Class ? classDefinition(t) : nullptr;
  if (!def || alternative->isConst)
    return alternativeAssigned(alternative, Given::Ending, u);
  if (const FunctionDecl* const chosen = assignment && assignment->call == OperatorCall::Function && assignment->calleeMember ? assignment->callee : nullptr)
  {
    // (its copy and move assignment may be `= default`, and one that C++ defines as deleted)
    const int self = chosen->params.empty() ? 0 : selfParameter(chosen->params[0], def, t);
    return !self ? std::optional<bool>(!(chosen->flags & DF_Delete))
                 : alternativeAssigned(alternative, self == 1 ? Given::ConstLvalue : self == 2 ? Given::Lvalue : self == 5 ? Given::ConstEnding : Given::Ending, u);
  }
  if (const SpecialMembers own = specialMembersOf(def, t); assignment && assignment->call == OperatorCall::Builtin && (own.copyAssignDeclared || own.moveAssignDeclared))
    return false;
  return alternativeAssigned(alternative, assignedObjectAs(t, given), u);
}

auto GlobalScope::Impl::membersAllow(const Ty* t, ClassDecl* def, TraitForm form, const std::function<std::optional<bool>(const Ty*, int, bool)>& each, bool assignment, int depth) -> std::optional<bool>
{
  if (form == TraitForm::Trivially)
  {
    for (const ClassDecl::Base& b : def->bases)
      if (b.isVirtual)
        return false;
    std::optional<bool> p = polymorphicClass(t);
    if (!p || *p)
      return p ? std::optional<bool>(false) : std::nullopt;
  }
  std::vector<const Ty*> parts;
  size_t baseCount = 0;
  if (!subobjectTypes(t, def, parts, &baseCount))
    return std::nullopt;
  for (size_t i = 0; i < parts.size(); ++i)
  {
    const Ty* m = parts[i];
    bool field = i >= baseCount;
    if (field && assignment && (m->isReference() || types.stripRef(m)->isConst))
      return false;
    if (field && m->isReference())
      continue; // constructing binds it
    while (m->kind == TyKind::Array)
      m = m->inner; // arrays as members are copied element by element
    std::optional<bool> r = each(m, depth + 1, !field);
    if (!r || !*r)
      return r;
  }
  return true;
}

auto GlobalScope::Impl::trivialSubject(const Ty* t) -> TrivialSubject
{
  const Ty* u = types.unqualified(t);
  while (u->kind == TyKind::Array)
    u = types.unqualified(u->inner);
  switch (u->kind)
  {
    case TyKind::Class: return {u, std::nullopt};
    case TyKind::Void: case TyKind::Function: return {nullptr, false};
    case TyKind::Lambda:
    {
      LambdaExpr* l = lambdaOf(u);
      return {nullptr, l && l->captures.empty() && !l->defaultCapture ? std::optional<bool>(true) : std::nullopt};
    }
    case TyKind::Unknown: case TyKind::Param: case TyKind::DependentMember: case TyKind::Auto: case TyKind::Pack:
      return {nullptr, std::nullopt};
    default: return {nullptr, true}; // scalars, pointers, enums, member pointers
  }
}

auto GlobalScope::Impl::triviallyDestructible(const Ty* t, int depth) -> std::optional<bool>
{
  if (!t || !t->isKnown() || types.isDependent(t) || depth > maxNestedLevels)
    return std::nullopt;
  if (t->isReference())
    return true;
  if (const Ty* u = types.unqualified(t); u->isUnboundedArray())
    return false; // `int[]`: no object of it to destroy, as the libraries answer (`int[0]` is one of no elements, as clang has it)
  if (const Ty* closure = closureWithCaptures(t))
  {
    // A closure: destroyed as the parts it holds by value are.
    std::optional<std::vector<GlobalScope::ClosurePart>> parts = closureValueParts(closure);
    if (!parts)
      return std::nullopt;
    for (const GlobalScope::ClosurePart& p : *parts)
      if (std::optional<bool> r = triviallyDestructible(p.type, depth + 1); !r || !*r)
        return r;
    return true;
  }
  TrivialSubject s = trivialSubject(t);
  if (!s.cls)
    return s.answer;
  ClassDecl* def = classDefinition(s.cls);
  if (!def)
    return std::nullopt;
  if (FunctionDecl* d = eligibleDestructor(def, s.cls); d && ((d->flags & DF_Delete) || !defaultedWhereDeclared(d) || (d->flags & (DF_Virtual | DF_Override))))
    return false;
  // (A destructor virtual only by kpp's rule, a polymorphic class's implicit one, design.md 23b, does nothing when its
  // parts do nothing, so it is trivial as C++'s non-virtual one is: one written virtual, the class's own or a base's, is
  // none, by the destructor's flags above and the base's own answer below.)
  if (std::optional<bool> boxed = boxesAnyAlternative(s.cls, def); !boxed || *boxed)
    return boxed ? std::optional<bool>(false) : std::nullopt; // (an `inline(N)` union frees its boxed alternative: design.md 8.5)
  std::vector<const Ty*> parts;
  if (!subobjectTypes(s.cls, def, parts))
    return std::nullopt;
  for (const Ty* part : parts)
  {
    if (const Ty* au = types.unqualified(part); au->kind == TyKind::Array && au->count == 0)
      continue; // a flexible array member: no elements of its own to destroy
    std::optional<bool> r = triviallyDestructible(part, depth + 1);
    if (!r || !*r)
      return r;
  }
  return true;
}

auto GlobalScope::Impl::holdsUnknown(const Ty* t) -> bool
{
  std::unordered_set<const Ty*> seen;
  std::function<bool(const Ty*, int)> holds = [&](const Ty* t, int depth) -> bool
  {
    while (t && !mentionsUnknown(t) && (t->isReference() || t->kind == TyKind::Pointer || t->kind == TyKind::Array))
      t = t->inner;
    if (!t || depth > maxNestedLevels || !seen.insert(t).second)
      return false;
    if (mentionsUnknown(t))
      return true;
    for (const Ty* a : t->args)
      if (holds(a, depth + 1))
        return true;
    auto heldPart = [&](const Ty* part)
    {
      const Ty* p = types.unqualified(part);
      return p->isReference() || p->kind == TyKind::Pointer ? mentionsUnknown(p) : holds(p, depth + 1);
    };
    // (A lambda's closure holds what it captures: until 2026-12-23 a std::Vector of lambdas that hold a class with a mistyped member
    // was two errors more, in the library's Vector.kpp: "the requires clause of truncate cannot be evaluated for T = __lambda_...".)
    if (closureWithCaptures(t))
    {
      const std::optional<std::vector<GlobalScope::ClosurePart>> held = closureValueParts(t);
      return !held || std::any_of(held->begin(), held->end(), [&](const GlobalScope::ClosurePart& part) { return heldPart(part.type); });
    }
    const Ty* c = types.unqualified(t);
    ClassDecl* def = c->kind == TyKind::Class && !types.isDependent(c) ? classDefinition(c) : nullptr;
    std::vector<const Ty*> parts;
    if (!def)
      return false;
    if (!directBases(c, def, parts) || !fieldTypes(c, def, parts))
      return true;
    return std::any_of(parts.begin(), parts.end(), heldPart);
  };
  return holds(t, 0);
}

auto GlobalScope::Impl::destructible(const Ty* t, const Ty* from, bool isBase, int depth, std::string* why) -> std::optional<bool>
{
  if (!t || !t->isKnown() || types.isDependent(t) || depth > maxNestedLevels)
    return std::nullopt;
  if (t->isReference())
    return true;
  if (types.unqualified(t)->isUnboundedArray())
    return false; // `int[]`: no object of it to destroy
  if (closureWithCaptures(t))
    return true; // (it holds what was built, which is destructible)
  TrivialSubject s = trivialSubject(t);
  if (!s.cls)
    return s.answer; // a scalar is, void and a function are not
  ClassDecl* def = classDefinition(s.cls);
  if (!def)
    return std::nullopt;
  if (FunctionDecl* d = eligibleDestructor(def, s.cls))
  {
    if ((d->flags & DF_Delete) || !partReaches(d, def, s.cls, from, isBase))
      return false;
    if (!defaultedWhereDeclared(d))
      return true; // (its own body, which the class's code destroys the parts in)
  }
  // An implicit or defaulted one is deleted where a base's or a member's is, or is not reached from the class ([class.dtor] 7).
  std::vector<ObjectPart> parts;
  if (!objectParts(s.cls, parts))
    return std::nullopt;
  for (const ObjectPart& p : parts)
  {
    if (const Ty* au = types.unqualified(p.declared); au->kind == TyKind::Array && au->count == 0)
      continue; // a flexible array member: no elements of its own to destroy
    std::string of;
    const std::optional<bool> r = destructible(p.type, s.cls, !p.member, depth + 1, why ? &of : nullptr);
    if (r && *r)
      continue;
    if (r && why)
    {
      ClassDecl* held = classDefinition(p.type);
      const FunctionDecl* own = held ? eligibleDestructor(held, p.type) : nullptr;
      const bool deleted = !own || (own->flags & DF_Delete) || partReaches(own, held, p.type, s.cls, !p.member);
      *why = "its " + partText(p, def) + " has a " + (deleted ? "deleted" : own->access == Access::Private ? "private" : "protected") + " destructor" +
             (of.empty() ? "" : ": " + of);
    }
    return r;
  }
  return true;
}

auto GlobalScope::Impl::uniqueObjectRepresentations(const Ty* t, int depth) -> std::optional<bool>
{
  if (!t || !t->isKnown() || types.isDependent(t) || depth > maxNestedLevels)
    return std::nullopt;
  if (t->isReference())
    return false;
  const Ty* u = types.unqualified(t);
  while (u->kind == TyKind::Array && u->inner)
    u = types.unqualified(u->inner);
  switch (u->kind)
  {
    case TyKind::Bool: case TyKind::Char: case TyKind::Int: case TyKind::Enum: case TyKind::Pointer:
      return true;
    case TyKind::MemberPointer: // (a member function's adjustment is an int beside an eight byte address on Windows: padding)
      return !u->inner || u->inner->kind != TyKind::Function || !msvcAbi || constSizeOf(u, 0) == std::optional<int64_t>(8) ? std::optional<bool>(true) : std::optional<bool>(false);
    case TyKind::Class: break;
    case TyKind::Lambda: case TyKind::Unknown: case TyKind::Param: case TyKind::DependentMember: case TyKind::Auto: case TyKind::Pack:
      return std::nullopt;
    default: return false; // a float (two zeros, many NaNs), a vector, nullptr_t, void, a function
  }
  ClassDecl* def = classDefinition(u);
  if (!def)
    return std::nullopt;
  std::optional<bool> copyable = triviallyCopyable(u);
  if (!copyable || !*copyable)
    return copyable;
  if (std::optional<bool> polymorphic = polymorphicClass(u); !polymorphic || *polymorphic)
    return polymorphic ? std::optional<bool>(false) : std::nullopt;
  if (def->isTypedUnion)
    return std::nullopt; // (its tag and the bytes of its smaller alternatives: not decided here)
  // Its bases and members fill it: the bits of each, a bit-field's own width, add up to the class's.
  std::optional<int64_t> whole = constSizeOf(u, 0);
  std::vector<const Ty*> bases;
  if (!whole || !directBases(u, def, bases))
    return std::nullopt;
  int64_t held = 0;
  for (const Ty* b : bases)
  {
    if (classDeclaredEmpty(types.unqualified(b), 0))
      continue;
    std::optional<bool> r = uniqueObjectRepresentations(b, depth + 1);
    std::optional<int64_t> size = r && *r ? constSizeOf(b, 0) : std::nullopt;
    if (!size)
      return r && !*r ? r : std::nullopt;
    held += *size * 8;
  }
  Subst sub = substFor(u);
  for (Decl* m : membersRead(def))
  {
    const Ty* mt = nullptr;
    Expr* width = nullptr;
    if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef | DF_Friend)) && !absentMember(m, sub))
    {
      mt = declaredTypeOf(m, sub.pairs.empty() ? nullptr : &sub, 0);
      width = static_cast<VariableDecl*>(m)->bitfield;
      if (width && static_cast<VariableDecl*>(m)->name.empty())
        continue; // (an unnamed bit-field is padding)
    }
    else if (ClassDecl* anonymous = m->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(m) : nullptr;
             anonymous && anonymous->name.empty() && anonymous->isDefinition)
      mt = types.classType(m, u->args);
    else
      continue;
    std::optional<bool> r = uniqueObjectRepresentations(mt, depth + 1);
    if (!r || !*r)
      return r;
    std::optional<int64_t> bits = constSizeOf(mt, 0);
    if (bits)
      bits = *bits * 8;
    if (width)
    {
      DeclContext dc;
      declContextFor(m, dc);
      bits = constEval(width, TypeContext{dc.scope, &dc.params, sub.pairs.empty() ? nullptr : &sub, m->file ? m->file->tokens : nullptr, m->file ? m->file->text : std::string_view()}, 0);
    }
    if (!bits)
      return std::nullopt;
    if (def->keyword == Kw::union_)
    {
      if (*bits != *whole * 8)
        return false; // (a member of a union as large as the union)
      held = *bits;
    }
    else
      held += *bits;
  }
  return held == *whole * 8;
}

auto GlobalScope::Impl::destructorMayThrow(const Ty* t) -> std::optional<bool>
{
  // (a class holding itself by value is an error of its own: the walk must only end)
  static thread_local int depth = 0;
  if (!t || !t->isKnown() || types.isDependent(t) || depth > maxNestedLevels)
    return std::nullopt;
  if (t->isReference())
    return false;
  const Ty* u = types.unqualified(t);
  while (u->kind == TyKind::Array)
    u = types.unqualified(u->inner);
  TrivialSubject s = trivialSubject(u);
  if (!s.cls)
  {
    if (s.answer)
      return false; // (a scalar, a pointer, a closure holding nothing)
    // A closure: as the parts it holds by value (a capture by reference holds a pointer).
    std::optional<std::vector<GlobalScope::ClosurePart>> parts = u->kind == TyKind::Lambda ? closureValueParts(u) : std::nullopt;
    if (!parts)
      return std::nullopt;
    bool any = false;
    for (const GlobalScope::ClosurePart& p : *parts)
    {
      ++depth;
      std::optional<bool> r = destructorMayThrow(p.type);
      --depth;
      if (!r)
        return std::nullopt;
      any = any || *r;
    }
    return any;
  }
  ++depth;
  std::optional<bool> answer = traitValue("destructorMayThrow", {resolveSpecialization(s.cls, 0)});
  --depth;
  return answer;
}

auto GlobalScope::Impl::destructorMayThrowUncached(const Ty* t) -> std::optional<bool>
{
  ClassDecl* def = classDefinition(t);
  if (!def)
    return std::nullopt;
  Subst subst = substFor(t);
  if (FunctionDecl* d = eligibleDestructor(def, t); d && (d->flags & DF_Noexcept))
  {
    std::optional<bool> declared = isNoexcept(d, subst.pairs.empty() ? nullptr : &subst);
    return declared ? std::optional<bool>(!*declared) : std::nullopt;
  }
  return destructorPartsMayThrow(t);
}

auto GlobalScope::Impl::destructorPartsMayThrow(const Ty* t) -> std::optional<bool>
{
  ClassDecl* def = classDefinition(t);
  std::vector<const Ty*> parts;
  if (!def || !directBases(t, def, parts))
    return std::nullopt;
  Subst subst = substFor(t);
  const Subst* sp = subst.pairs.empty() ? nullptr : &subst;
  for (Decl* m : membersRead(def))
  {
    // An anonymous struct's or union's: a part, as its members are the class's own.
    if (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.empty() && static_cast<ClassDecl*>(m)->isDefinition)
    {
      const Ty* anonymous = selfType(m);
      parts.push_back(anonymous && sp ? substitute(anonymous, *sp) : anonymous);
      continue;
    }
    if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef | DF_Friend)) || absentMember(m, subst))
      continue;
    parts.push_back(declaredTypeOf(m, sp, 0));
  }
  if (def->isTypedUnion)
    for (Decl* a : def->alternatives)
      parts.push_back(declaredTypeOf(a, sp, 0));
  bool unknown = false;
  for (const Ty* part : parts)
  {
    std::optional<bool> r = destructorMayThrow(part);
    if (r && *r)
      return true;
    unknown = unknown || !r;
  }
  return unknown ? std::nullopt : std::optional<bool>(false);
}

auto GlobalScope::Impl::hasVirtualDestructor(const Ty* t, int depth) -> bool
{
  ClassDecl* def = depth <= 64 ? classDefinition(t) : nullptr;
  std::vector<const Ty*> bases;
  if (!def)
    return false;
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Destructor) && (m->flags & (DF_Virtual | DF_Override)))
      return true;
  // kovarex's rule (design.md 23b): a class with a virtual function, its own or a base's, has a virtual
  // destructor, written or not; not one whose vtable an outside ABI fixes ([[foreign_vtable]], inherited).
  if (polymorphicClass(t) == std::optional<bool>(true) && !foreignVtableClass(t))
    return true;
  if (directBases(t, def, bases))
    for (const Ty* b : bases)
      if (hasVirtualDestructor(b, depth + 1))
        return true;
  return false;
}

auto GlobalScope::Impl::foreignVtableClass(const Ty* t, int depth) -> const Ty*
{
  if (!t || t->kind != TyKind::Class || depth > maxNestedLevels)
    return nullptr;
  ClassDecl* def = classDefinition(t);
  if (!def)
    return nullptr;
  if (def->attributes & ATTR_ForeignVtable)
    return t;
  std::vector<const Ty*> bases;
  if (directBases(t, def, bases))
    for (const Ty* b : bases)
      if (const Ty* marked = foreignVtableClass(b, depth + 1))
        return marked;
  return nullptr;
}

auto GlobalScope::Impl::destructorLoosens(const Ty* t) -> const Ty*
{
  ClassDecl* def = classDefinition(t);
  std::vector<const Ty*> bases;
  if (!def || def->bases.empty() || destructorMayThrow(t) != std::optional<bool>(true) || !directBases(t, def, bases))
    return nullptr;
  for (const Ty* b : bases)
    if (hasVirtualDestructor(b) && destructorMayThrow(b) == std::optional<bool>(false))
      return b;
  return nullptr;
}

auto GlobalScope::Impl::triviallyCopyable(const Ty* t) -> std::optional<bool>
{
  if (!t || !t->isKnown() || types.isDependent(t))
    return std::nullopt;
  if (t->isReference())
    return false;
  if (const Ty* closure = closureWithCaptures(t))
  {
    // A closure: copied, moved and destroyed as the parts it holds by value are (its assignment,
    // deleted, is no copy of its own).
    std::optional<std::vector<GlobalScope::ClosurePart>> parts = closureValueParts(closure);
    if (!parts)
      return std::nullopt;
    for (const GlobalScope::ClosurePart& p : *parts)
      if (std::optional<bool> r = triviallyCopyable(p.type); !r || !*r)
        return r;
    return true;
  }
  TrivialSubject s = trivialSubject(t);
  if (!s.cls)
    return s.answer;
  ClassDecl* def = classDefinition(s.cls);
  if (!def)
    return std::nullopt;
  // Its own members decide, whoever may call them: a private copy constructor, `C(C&)` and
  // `operator=(C&)` copy as a public one does; a deleted destructor is none of its own.
  if (FunctionDecl* d = eligibleDestructor(def, s.cls); d && ((!defaultedWhereDeclared(d) && !(d->flags & DF_Delete)) || (d->flags & (DF_Virtual | DF_Override))))
    return false;
  SpecialMembers own = specialMembersOf(def, s.cls);
  for (FunctionDecl* f : {own.copyCtor, own.copyCtorNonConst, own.moveCtor, own.copyAssign, own.copyAssignNonConst, own.moveAssign})
    if (f && !defaultedWhereDeclared(f) && !(f->flags & DF_Delete))
      return false;
  if (std::optional<bool> boxed = boxesAnyAlternative(s.cls, def); !boxed || *boxed)
    return boxed ? std::optional<bool>(false) : std::nullopt; // (a boxed alternative's copy allocates: design.md 8.5, "inline(N)")
  // Then its parts, whose copies it deleted or not (a union's member that copies otherwise).
  std::vector<const Ty*> parts;
  if (!subobjectTypes(s.cls, def, parts))
    return std::nullopt;
  for (const Ty* part : parts)
    if (!part->isReference())
      if (std::optional<bool> whole = triviallyCopyable(part); !whole || !*whole)
        return whole;
  // (Every operation deleted leaves the class trivially copyable to clang and g++, as to
  // their libraries; CWG 1734's "at least one" is theirs to take up.)
  for (int op = 0; op < 4; ++op)
  {
    bool move = op & 1, assign = op & 2;
    auto test = [&](TraitForm form)
    {
      // (its own ones are asked: a template's function that takes the object better is no special member)
      const GlobalScope::Given given = move ? GlobalScope::Given::Ending : GlobalScope::Given::ConstLvalue;
      return assign ? assignableByOwn(s.cls, given, form) : constructibleFrom(s.cls, given, form);
    };
    std::optional<bool> exists = test(TraitForm::Plain);
    if (!exists)
      return std::nullopt;
    if (!*exists)
      continue;
    std::optional<bool> trivial = test(TraitForm::Trivially);
    if (!trivial || !*trivial)
      return trivial;
  }
  return true;
}

auto GlobalScope::Impl::defaultConstructible(const Ty* t, int depth, const Ty* constructing, bool isBase, Reach reach) -> std::optional<bool>
{
  if (!t || !t->isKnown() || types.isDependent(t) || depth > maxNestedLevels)
    return std::nullopt;
  if (t->isReference())
    return false;
  const Ty* u = types.unqualified(t);
  if (u->isUnboundedArray())
    return false; // an array of no known bound: no object of it (`int[]`, as the libraries answer; `int[0]` is one, as clang has it)
  while (u->kind == TyKind::Array)
    u = types.unqualified(u->inner);
  if (u->kind == TyKind::Void || u->kind == TyKind::Function)
    return false;
  if (enumWithConstructors(u))
  {
    // A kpp enum's: one of its constructors takes none, or none is declared and its implicit default makes the zero value,
    // as a class's stays beside its other constructors (design.md 29; kovarex 2026-11-21, RailLayer). Not a deleted one.
    FunctionDecl* f = chooseConstructor(u, {}, nullptr, nullptr);
    return !f || !(f->flags & DF_Delete);
  }
  if (u->kind == TyKind::Lambda)
  {
    // [expr.prim.lambda.closure] 13: a defaulted default constructor without a lambda-capture, none
    // with one (until 2026-11-07 every closure was default constructible here).
    if (!lambdaOf(u))
      return std::nullopt;
    return !closureWithCaptures(u);
  }
  if (u->kind != TyKind::Class)
    return true;
  ClassDecl* def = classDefinition(u);
  if (!def)
    return std::nullopt;
  // (As a base, deeper, an abstract class's constructors serve its derived classes.)
  if (depth == 0)
  {
    if (std::optional<bool> isAbstract = abstractClass(u, {}); !isAbstract || *isAbstract)
      return isAbstract ? std::optional<bool>(false) : std::nullopt;
    if (mayDestroy(u, reach) == std::optional<bool>(false))
      return false;
  }
  // A default constructor the class declares decides; with none (other constructors or not), the implicit one,
  // which kpp keeps beside any other constructor (kovarex, 2026-11-17, design.md "The implicit default
  // constructor"): it is built when its parts are, below.
  Subst s = substFor(u);
  bool ruledOut = false;
  for (Decl* m : membersRead(def))
  {
    if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Constructor))
      continue;
    auto* f = static_cast<FunctionDecl*>(m);
    bool takesNone = true;
    for (Decl* p : f->params)
      takesNone = takesNone && (static_cast<ParamDecl*>(p)->defaultValue || static_cast<ParamDecl*>(p)->isPack);
    if (!takesNone)
      continue;
    if (constrainedAway(f, s))
    {
      ruledOut = true;
      continue;
    }
    ruledOut = false;
    if (f->flags & DF_Delete)
      return false;
    // (one the class keeps private, or protected from all but its derived classes' own parts, unless it declares the
    // constructing class its friend: until 2026-11-22 none for a friend too, "FTask has no default constructor")
    if (!(depth == 0 && reach != Reach::PublicOnly) && !partReaches(f, def, u, constructing, isBase))
      return false;
    if (!defaultedWhereDeclared(f))
      return true; // a user-provided default constructor (one defaulted after its declaration too: never deleted, C++ rejects it)
    break; // `= default`: as the implicit one, below
  }
  if (ruledOut)
    return false; // (`Box() requires (sizeof(T) > 4)` of a Box<i8>: until 2026-12-22 the implicit one stood in for it)
  // A typed union builds its first alternative, then its own members by their initializers, as a class's
  // (kpp/typed_union_data_members).
  if (def->isTypedUnion && !def->alternatives.empty())
    if (std::optional<bool> r = defaultConstructible(declaredTypeOf(def->alternatives[0], s.pairs.empty() ? nullptr : &s, 0), depth + 1, u); !r || !*r)
      return r;
  std::vector<const Ty*> bases;
  if (!def->isTypedUnion && !directBases(u, def, bases))
    return std::nullopt;
  for (const Ty* b : bases)
    if (std::optional<bool> r = defaultConstructible(b, depth + 1, u, true); !r || !*r)
      return r;
  for (Decl* m : membersRead(def))
  {
    // (an anonymous struct's own default constructor makes its members; of a union's members none is made)
    if (ClassDecl* held = anonymousMember(m); held && held->keyword != Kw::union_)
      if (std::optional<bool> r = defaultConstructible(types.classType(m, u->args), depth + 1, u); !r || !*r)
        return r;
    if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef)) || absentMember(m, s))
      continue;
    auto* v = static_cast<VariableDecl*>(m);
    if (v->init)
      continue; // initialised in the class
    const Ty* mt = declaredTypeOf(m, s.pairs.empty() ? nullptr : &s, 0);
    if (!mt || !mt->isKnown() || types.isDependent(mt))
      return std::nullopt;
    if (mt->isReference())
      return false;
    if (const Ty* au = types.unqualified(mt); au->kind == TyKind::Array && au->count == 0)
      continue; // a flexible array member (`std::atomic<State*> next_[];`, re2's DFA::State): no elements of its own to construct, as clang has it
    const Ty* mu = mt;
    while (mu->kind == TyKind::Array)
      mu = mu->inner;
    if (mu->isConst && mu->kind != TyKind::Class)
      return false; // a const scalar left uninitialised
    if (std::optional<bool> r = defaultConstructible(mt, depth + 1, u); !r || !*r)
      return r;
  }
  return true;
}

auto GlobalScope::Impl::constrainedAway(FunctionDecl* f, const Subst& classArgs) -> bool
{
  return f->requiresClause && f->templateParams.empty() && !constraintsHold(f, classArgs);
}

auto GlobalScope::Impl::triviallyDefaultConstructible(const Ty* t, int depth) -> std::optional<bool>
{
  if (!t || !t->isKnown() || types.isDependent(t) || depth > maxNestedLevels)
    return std::nullopt;
  if (t->isReference())
    return false;
  if (const Ty* u = types.unqualified(t); u->isUnboundedArray())
    return false; // `int[]`: no object of it, as the libraries answer (`int[0]` is one, as clang has it)
  if (closureWithCaptures(t))
    return false; // a closure of a lambda-capture has no default constructor
  if (FunctionDecl* f = enumWithConstructors(t) ? chooseConstructor(types.unqualified(t), {}, nullptr, nullptr) : nullptr; f && !defaultedWhereDeclared(f))
    return false; // a kpp enum whose default constructor makes its values (kovarex, 2026-11-11); without one, the zero (design.md 29)
  TrivialSubject s = trivialSubject(t);
  if (!s.cls)
    return s.answer;
  ClassDecl* def = classDefinition(s.cls);
  if (!def)
    return std::nullopt;
  const Subst args = substFor(s.cls);
  bool ruledOut = false;
  bool declared = false;
  for (Decl* m : membersRead(def))
  {
    if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)) && static_cast<VariableDecl*>(m)->init && !absentMember(m, args))
      return false; // `int count = 0;`: the implicit constructor runs it
    if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Constructor))
      continue;
    auto* f = static_cast<FunctionDecl*>(m);
    bool takesNone = true;
    for (Decl* p : f->params)
      takesNone = takesNone && static_cast<ParamDecl*>(p)->defaultValue;
    if (!takesNone)
      continue; // (other constructors leave the implicit default one, kovarex 2026-11-17)
    if (constrainedAway(f, args))
    {
      ruledOut = true;
      continue;
    }
    if ((f->flags & DF_Delete) || !defaultedWhereDeclared(f))
      return false;
    declared = true;
  }
  if (ruledOut && !declared)
    return false; // (no default constructor at all, defaultConstructible)
  for (const ClassDecl::Base& b : def->bases)
    if (b.isVirtual)
      return false;
  std::optional<bool> polymorphic = polymorphicClass(s.cls);
  if (!polymorphic || *polymorphic)
    return polymorphic ? std::optional<bool>(false) : std::nullopt;
  std::vector<const Ty*> parts;
  if (!subobjectTypes(s.cls, def, parts))
    return std::nullopt;
  for (const Ty* part : parts)
  {
    if (part->isReference())
      return false; // a reference member has no default
    if (const Ty* au = types.unqualified(part); au->kind == TyKind::Array && au->count == 0)
      continue; // a flexible array member: no elements of its own to construct
    std::optional<bool> r = triviallyDefaultConstructible(part, depth + 1);
    if (!r || !*r)
      return r;
  }
  return true;
}

auto GlobalScope::Impl::standardLayout(const Ty* t, int depth) -> std::optional<bool>
{
  if (!t || !t->isKnown() || types.isDependent(t) || depth > maxNestedLevels)
    return std::nullopt;
  if (t->isReference())
    return false;
  TrivialSubject s = trivialSubject(t); // (through arrays and cv-qualifiers)
  if (!s.cls)
    return s.answer; // a scalar, a pointer, an enumeration, a closure without captures; void and a function are none
  ClassDecl* def = classDefinition(s.cls);
  if (!def)
    return std::nullopt;
  // The data members class c declares itself, each with its access: an anonymous union or struct is one, of its type
  // (a typed union's tag and the anonymous union of its alternatives are its own).
  struct Member
  {
    Decl* decl;
    const Ty* type;
    Access access;
  };
  auto dataOf = [&](const Ty* cls, ClassDecl* c, std::vector<Member>& out)
  {
    Subst sub = substFor(cls);
    for (Decl* m : membersRead(c))
    {
      const Ty* mt = nullptr;
      if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef | DF_Friend)) && !absentMember(m, sub))
        mt = declaredTypeOf(m, sub.pairs.empty() ? nullptr : &sub, 0);
      else if (ClassDecl* anonymous = m->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(m) : nullptr;
               anonymous && anonymous->name.empty() && anonymous->isDefinition)
        mt = types.classType(m, cls->args); // (under the enclosing instance's arguments, as the layout has it)
      else
        continue;
      if (!mt || !mt->isKnown() || types.isDependent(mt))
        return false;
      Access access = m->access != Access::Default ? m->access : c->keyword == Kw::class_ ? Access::Private : Access::Public;
      out.push_back({m, mt, access});
    }
    return true;
  };
  // Every base subobject of cls, the bases' bases too (no base is virtual in kpp).
  auto basesOf = [&](const Ty* cls, ClassDecl* c, std::vector<const Ty*>& out)
  {
    std::vector<const Ty*> pending;
    if (!directBases(cls, c, pending))
      return false;
    while (!pending.empty())
    {
      const Ty* b = types.unqualified(pending.back());
      pending.pop_back();
      ClassDecl* bd = classDefinition(b);
      if (!bd || out.size() > 4096 || !directBases(b, bd, pending))
        return false;
      out.push_back(b);
    }
    return true;
  };
  // The data members of cls or of the one of its bases that declares them (3.6 holds for a standard-layout class).
  auto heldData = [&](const Ty* cls, std::vector<Member>& out)
  {
    ClassDecl* c = classDefinition(cls);
    std::vector<const Ty*> bases;
    if (!c || !dataOf(cls, c, out) || !basesOf(cls, c, bases))
      return false;
    for (const Ty* b : bases)
      if (out.empty() && !dataOf(b, classDefinition(b), out))
        return false;
    return true;
  };
  for (const ClassDecl::Base& b : def->bases)
    if (b.isVirtual)
      return false;
  std::optional<bool> polymorphic = polymorphicClass(s.cls);
  if (!polymorphic || *polymorphic)
    return polymorphic ? std::optional<bool>(false) : std::nullopt;
  // Its own data members: no reference, each of a standard-layout type, all under one access.
  std::vector<Member> own;
  if (!dataOf(s.cls, def, own))
    return std::nullopt;
  for (const Member& m : own)
  {
    if (m.type->isReference() || m.access != own[0].access)
      return false;
    if (std::optional<bool> r = standardLayout(m.type, depth + 1); !r || !*r)
      return r;
  }
  // Its bases: standard-layout classes, no two subobjects of one class, and the data members in one class of them all.
  std::vector<const Ty*> direct;
  std::vector<const Ty*> bases;
  if (!directBases(s.cls, def, direct) || !basesOf(s.cls, def, bases))
    return std::nullopt;
  for (const Ty* b : direct)
    if (std::optional<bool> r = standardLayout(b, depth + 1); !r || !*r)
      return r;
  size_t holders = own.empty() ? 0 : 1;
  for (size_t i = 0; i < bases.size(); ++i)
  {
    if (std::find(bases.begin() + i + 1, bases.end(), bases[i]) != bases.end())
      return false;
    std::vector<Member> data;
    if (!dataOf(bases[i], classDefinition(bases[i]), data))
      return std::nullopt;
    holders += data.empty() ? 0 : 1;
  }
  if (holders > 1)
    return false;
  // No base of a type in M(S): the type of its first data member, through arrays, then that type's first member's
  // type and so on (each member's type of a union, a member of no size, an empty one [[no_unique_address]] makes, too).
  auto inM = [&](const std::vector<Member>& members, size_t i, ClassDecl* of)
  {
    const Member& m = members[i];
    return i == 0 || of->keyword == Kw::union_ || ((m.decl->attributes & ATTR_NoUniqueAddress) && classDeclaredEmpty(m.type, 0));
  };
  std::vector<const Ty*> firsts;
  std::vector<const Ty*> pending;
  std::vector<Member> held;
  if (!heldData(s.cls, held))
    return std::nullopt;
  for (size_t i = 0; i < held.size(); ++i)
    if (inM(held, i, def))
      pending.push_back(held[i].type);
  while (!pending.empty())
  {
    const Ty* x = types.unqualified(pending.back());
    pending.pop_back();
    while (x->kind == TyKind::Array && x->inner)
      x = types.unqualified(x->inner);
    if (x->kind != TyKind::Class || std::find(firsts.begin(), firsts.end(), x) != firsts.end())
      continue;
    firsts.push_back(x);
    ClassDecl* xd = classDefinition(x);
    std::vector<Member> members;
    if (!xd || firsts.size() > 4096 || !heldData(x, members))
      return std::nullopt;
    for (size_t i = 0; i < members.size(); ++i)
      if (inM(members, i, xd))
        pending.push_back(members[i].type);
  }
  for (const Ty* b : bases)
    if (std::find(firsts.begin(), firsts.end(), b) != firsts.end())
      return false;
  return true;
}

auto GlobalScope::Impl::nothrowDefaultConstructionUncached(const Ty* t) -> std::optional<bool>
{
  if (!t || !t->isKnown() || types.isDependent(t))
    return std::nullopt;
  const Ty* u = types.unqualified(types.stripRef(t));
  while (u->kind == TyKind::Array)
    u = types.unqualified(u->inner);
  if (enumWithConstructors(u))
  {
    // A kpp enum's default constructor (kovarex, 2026-11-11): as its noexcept says.
    FunctionDecl* f = chooseConstructor(u, {}, nullptr, nullptr);
    return !f || defaultedWhereDeclared(f) || ((f->flags & DF_Noexcept) && !f->noexceptCondition); // (none declared or `= default`: the implicit zero, design.md 29)
  }
  if (u->kind != TyKind::Class)
    return true; // a scalar, a pointer, an enum, a closure without captures: nothing runs
  ClassDecl* def = classDefinition(u);
  if (!def)
    return std::nullopt;
  Subst s = substFor(u);
  const Subst* sp = s.pairs.empty() ? nullptr : &s;
  for (Decl* m : membersRead(def))
  {
    if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Constructor))
      continue;
    auto* f = static_cast<FunctionDecl*>(m);
    bool takesNone = true;
    for (Decl* p : f->params)
      takesNone = takesNone && (static_cast<ParamDecl*>(p)->defaultValue || static_cast<ParamDecl*>(p)->isPack);
    if (!takesNone)
      continue;
    if (defaultedWhereDeclared(f) && !(f->flags & DF_Noexcept))
      break; // `= default`: as the implicit one, below (one defaulted after its declaration: as that says, C++'s [except.spec] 7)
    // Declared: as its noexcept says, and its default arguments, evaluated by the call.
    std::optional<bool> nothrow = isNoexcept(f, sp);
    for (Decl* p : f->params)
      if (auto* param = static_cast<ParamDecl*>(p); nothrow && *nothrow && param->defaultValue)
        nothrow = defaultArgumentNothrow(param, sp);
    return nothrow;
  }
  // The implicit one builds the bases and the members ([except.spec] 8), a typed union its first
  // alternative, a union only a member with a default member initializer.
  std::vector<const Ty*> bases;
  if (def->isTypedUnion)
  {
    if (!def->alternatives.empty())
      bases.push_back(declaredTypeOf(def->alternatives[0], sp, 0));
  }
  else if (!directBases(u, def, bases))
    return std::nullopt;
  for (const Ty* b : bases)
    if (std::optional<bool> r = traitValue("nothrowDefaultConstruction", {b}); !r || !*r)
      return r;
  // (a typed union's own members too, below: kpp/typed_union_data_members)
  bool plainUnion = def->keyword == Kw::union_;
  std::optional<bool> answer = true;
  for (Decl* m : membersRead(def))
  {
    if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef | DF_Friend)) || absentMember(m, s))
      continue;
    auto* v = static_cast<VariableDecl*>(m);
    if (plainUnion && !v->init)
      continue;
    const Ty* mt = declaredTypeOf(m, sp, 0);
    std::optional<bool> r = v->init ? initializerNothrow(v->init, mt, sp) : traitValue("nothrowDefaultConstruction", {mt});
    if (r && !*r)
      return false; // (one part that may throw decides it, whatever the others)
    if (!r)
      answer = std::nullopt;
  }
  return answer;
}

auto GlobalScope::Impl::defaultArgumentNothrow(ParamDecl* p, const Subst* subst) -> std::optional<bool>
{
  // (a reference parameter's: the object that the argument names, or the temporary made of it)
  const Ty* t = declaredTypeOf(p, subst, 0);
  std::optional<bool> nothrow = initializerNothrow(p->defaultValue, t, subst);
  return nothrow || !t || !t->isReference() ? nothrow : initializerNothrow(p->defaultValue, types.unqualified(types.stripRef(t)), subst);
}

auto GlobalScope::Impl::initializerNothrow(Expr* e, const Ty* part, const Subst* subst) -> std::optional<bool>
{
  auto bare = [](Expr* x) {
    while (x && x->kind == NodeKind::ParenExpr)
      x = static_cast<ParenExpr*>(x)->inner;
    return x;
  };
  e = bare(e);
  if (!e || !part || !part->isKnown() || types.isDependent(part))
    return std::nullopt;
  auto known = [&](const Expr* x) -> const Ty* {
    return x && x->ty && x->ty->isKnown() && !types.isDependent(x->ty) ? types.unqualified(types.stripRef(x->ty)) : nullptr;
  };
  auto scalar = [&](const Expr* x) {
    const Ty* t = known(x);
    return t && t->kind != TyKind::Class && t->kind != TyKind::Lambda;
  };
  // The type that `T()`, `T(value)`, `(T)value` or a parameter of type T has in the instance. (Until 2026-12-23 none, the
  // expression's type being the template's T: isNothrowDefaultConstructible of an instance with `T re = T();`,
  // std::Complex<f32>, was no constant, and Vector::resize's `if constexpr` on it did not compile.)
  auto made = [&](const Expr* x) -> const Ty* {
    const Ty* t = x ? x->ty : nullptr;
    if (t && t->isKnown() && subst && types.isDependent(t))
      t = substitute(t, *subst);
    return t && t->isKnown() && !types.isDependent(t) ? types.unqualified(types.stripRef(t)) : nullptr;
  };
  auto scalarMade = [&](const Expr* x) {
    const Ty* t = made(x);
    return t && t->kind != TyKind::Class && t->kind != TyKind::Lambda;
  };
  // `T value{}`, `T value = {}`, `T value = T()`: value-initialized, as its default constructor builds it.
  const Ty* barePart = types.unqualified(types.stripRef(part));
  auto names = [&](Expr* callee) {
    Decl* d = callee && callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(callee)->resolved : nullptr;
    return d && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::UsingAliasDecl || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)) ||
                 (d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isType));
  };
  // What a functional cast is made from: `T{a, b}`'s braces, which the parser keeps as its one argument, or `T(a, b)`'s arguments.
  auto givenTo = [](Expr* x) -> Span<Expr*> {
    auto* cast = static_cast<FunctionalCastExpr*>(x);
    bool list = cast->braced && cast->args.size() == 1 && cast->args[0] && cast->args[0]->kind == NodeKind::BraceInitExpr;
    return list ? static_cast<BraceInitExpr*>(cast->args[0])->args : cast->args;
  };
  bool valueInit = (e->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(e)->args.size() == 0) ||
                   (e->kind == NodeKind::FunctionalCastExpr && givenTo(e).size() == 0 && made(e) == barePart) ||
                   (e->kind == NodeKind::CallExpr && static_cast<CallExpr*>(e)->args.size() == 0 && names(bare(static_cast<CallExpr*>(e)->callee)) && made(e) == barePart);
  if (valueInit && !part->isReference())
    return traitValue("nothrowDefaultConstruction", {part});
  // A reference bound to a variable.
  if (part->isReference() && e->kind == NodeKind::NameExpr && static_cast<NameExpr*>(e)->resolved &&
      (static_cast<NameExpr*>(e)->resolved->kind == NodeKind::VariableDecl || static_cast<NameExpr*>(e)->resolved->kind == NodeKind::ParamDecl))
    return true;
  const Ty* element = barePart;
  while (element->kind == TyKind::Array)
    element = types.unqualified(element->inner);
  if (part->isReference() || element->kind == TyKind::Lambda)
    return std::nullopt;
  if (element->kind == TyKind::Class)
    return classInitializerNothrow(e, barePart, subst);
  // A scalar part (or an array of them): built-in operations on scalars throw nothing, a call throws
  // unless its function is noexcept, a throw throws.
  auto builtinScalarName = [&](const QualifiedName& n) {
    if (n.parts.size() != 1 || n.parts[0].hasTemplateArgs)
      return false;
    for (const BuiltinName& b : builtinNames)
      if (b.symbol == n.parts[0].symbol)
        return true;
    return false;
  };
  std::optional<bool> answer = true;
  auto combine = [&](std::optional<bool> r) {
    if (r && !*r)
      answer = false;
    else if (!r && answer.value_or(false))
      answer = std::nullopt;
  };
  auto walk = [&](auto& self, Expr* x, bool top) -> void {
    x = bare(x);
    if (!x)
      return combine(std::nullopt);
    switch (x->kind)
    {
      case NodeKind::LiteralExpr: case NodeKind::SizeofExpr: case NodeKind::NoexceptExpr: return; // (an unevaluated operand)
      case NodeKind::NameExpr:
      {
        Decl* d = static_cast<NameExpr*>(x)->resolved;
        // A constant template parameter of the instance (`T value{Invalid}` of `template<typename T, T Invalid>`, OpenTTD's
        // PoolID): its argument, a constant of a scalar type there, which a built-in conversion makes the part's value.
        // (Until 2026-12-02 undecided, the name's type being the template's T: isNothrowDefaultConstructible of the
        // instance was no constant, and Vector::resize's `if constexpr` on it did not compile.)
        if (d && d->kind == NodeKind::TemplateParamDecl && !static_cast<TemplateParamDecl*>(d)->isType)
        {
          const Ty* argument = subst ? subst->find(d) : nullptr;
          const Ty* type = argument && argument->kind == TyKind::Value && argument->inner ? types.unqualified(types.stripRef(argument->inner)) : nullptr;
          if (!type || !type->isKnown() || types.isDependent(type) || type->kind == TyKind::Class || type->kind == TyKind::Lambda)
            return combine(std::nullopt);
          return;
        }
        if (!d || (d->kind != NodeKind::EnumeratorDecl && d->kind != NodeKind::VariableDecl && d->kind != NodeKind::ParamDecl) || !scalarMade(x))
          return combine(std::nullopt);
        return;
      }
      case NodeKind::UnaryExpr: case NodeKind::BinaryExpr:
      {
        bool unary = x->kind == NodeKind::UnaryExpr;
        OperatorCall call = unary ? static_cast<UnaryExpr*>(x)->call : static_cast<BinaryExpr*>(x)->call;
        if (call != OperatorCall::Builtin || !scalar(x))
          return combine(std::nullopt);
        if (unary)
          return self(self, static_cast<UnaryExpr*>(x)->operand, false);
        self(self, static_cast<BinaryExpr*>(x)->lhs, false);
        return self(self, static_cast<BinaryExpr*>(x)->rhs, false);
      }
      case NodeKind::ConditionalExpr:
      {
        auto* c = static_cast<ConditionalExpr*>(x);
        if (!scalar(x))
          return combine(std::nullopt);
        self(self, c->cond, false);
        if (c->then)
          self(self, c->then, false);
        return self(self, c->else_, false);
      }
      case NodeKind::CastExpr:
        if (!scalarMade(x))
          return combine(std::nullopt);
        return self(self, static_cast<CastExpr*>(x)->operand, false);
      case NodeKind::NamedCastExpr:
        if (!scalarMade(x) || static_cast<NamedCastExpr*>(x)->castKind == Kw::dynamic_cast_)
          return combine(std::nullopt);
        return self(self, static_cast<NamedCastExpr*>(x)->operand, false);
      case NodeKind::FunctionalCastExpr:
        if (!scalarMade(x) || givenTo(x).size() > 1)
          return combine(std::nullopt);
        for (Expr* a : givenTo(x))
          self(self, a, false);
        return;
      case NodeKind::BraceInitExpr:
        if (!top && !scalar(x))
          return combine(std::nullopt); // (`int a[3] = {1, 2, 3}`: the part's own list)
        for (Expr* a : static_cast<BraceInitExpr*>(x)->args)
          self(self, a, false);
        return;
      case NodeKind::ThrowExpr: return combine(false);
      case NodeKind::CallExpr:
      {
        auto* call = static_cast<CallExpr*>(x);
        Expr* callee = bare(call->callee);
        Decl* f = !callee ? nullptr
                  : callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(callee)->resolved
                  : callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(callee)->resolved : nullptr;
        // `u16(-1)`, `Index(3)`: a conversion to a scalar type, spelled as a call (a builtin
        // type's name declares nothing).
        if (callee && callee->kind == NodeKind::NameExpr && call->args.size() <= 1 && scalarMade(x) &&
            (names(callee) || (!f && builtinScalarName(static_cast<NameExpr*>(callee)->name))))
        {
          for (Expr* a : call->args)
            self(self, a, false);
          return;
        }
        if (!f || f->kind != NodeKind::FunctionDecl || (f->flags & DF_Constructor))
          return combine(std::nullopt);
        if (!(f->flags & DF_Noexcept))
          return combine(false); // potentially-throwing, whatever the overload ([except.spec] 6)
        // A noexcept function (its condition decided outside a template): its arguments, scalars
        // only, which convert to the parameters by built-in conversions, and a scalar result.
        std::optional<bool> nothrow = f->templateParams.empty() ? isNoexcept(static_cast<FunctionDecl*>(f), nullptr) : std::nullopt;
        combine(nothrow);
        if (!nothrow || !*nothrow)
          return;
        if (!scalar(x) || callee->kind != NodeKind::NameExpr || call->args.size() != static_cast<FunctionDecl*>(f)->params.size())
          return combine(std::nullopt);
        for (Expr* a : call->args)
          self(self, a, false);
        return;
      }
      default: return combine(std::nullopt);
    }
  };
  walk(walk, e, true);
  return answer;
}

auto GlobalScope::Impl::classInitializerNothrow(Expr* e, const Ty* part, const Subst* subst) -> std::optional<bool>
{
  if (part->kind == TyKind::Array)
  {
    // An array of classes from a list (`Quiet values[2] = { Quiet { 1.5 }, Quiet { 2.5 } }`): element by element.
    if (e->kind != NodeKind::BraceInitExpr || !static_cast<BraceInitExpr*>(e)->designators.empty())
      return std::nullopt;
    Span<Expr*> list = static_cast<BraceInitExpr*>(e)->args;
    size_t next = 0;
    std::optional<bool> answer = aggregateInitializerNothrow(part, list, next, 0, subst);
    return !answer || !*answer || next >= list.size() ? answer : std::nullopt; // (more values than elements: not decided here)
  }
  if (part->kind != TyKind::Class)
    return std::nullopt;
  ClassDecl* def = classDefinition(part);
  if (!def)
    return std::nullopt;
  const Ty* given = e->ty && e->ty->isKnown() && !types.isDependent(e->ty) ? types.unqualified(types.stripRef(e->ty)) : nullptr;
  // `T x = f()`, `T x = T::invalid()`: a call that returns the class by value is the object itself, built by the function
  // with no constructor run here ([dcl.init.general] 16.6.1), so it throws as the call does: a function that is not
  // noexcept makes it potentially-throwing ([except.spec] 6), a constexpr one too. (Until 2026-12-02 undecided, a copy
  // from the call's result looked for: OpenTTD's EngineRenew, `EngineID from = EngineID::Invalid();`, left
  // isNothrowDefaultConstructible of OldSaveLoadPool<OldEngineRenew>::Item no constant, and Vector::resize's
  // `if constexpr` on it did not compile.)
  if (e->kind == NodeKind::CallExpr && given == part)
  {
    auto* call = static_cast<CallExpr*>(e);
    Expr* callee = call->callee;
    while (callee && callee->kind == NodeKind::ParenExpr)
      callee = static_cast<ParenExpr*>(callee)->inner;
    Decl* d = !callee                                   ? nullptr
              : callee->kind == NodeKind::NameExpr   ? static_cast<NameExpr*>(callee)->resolved
              : callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(callee)->resolved
                                                     : nullptr;
    if (d && d->kind == NodeKind::FunctionDecl && !(d->flags & DF_Constructor))
    {
      auto* f = static_cast<FunctionDecl*>(d);
      Type* result = f->trailingReturn ? f->trailingReturn : f->returnType;
      if (!result || result->kind == NodeKind::LRefType || result->kind == NodeKind::RRefType || result->kind == NodeKind::DecltypeType ||
          (result->kind == NodeKind::AutoType && static_cast<AutoType*>(result)->isDecltypeAuto))
        return std::nullopt; // (a reference's object is copied: not decided here)
      if (!(f->flags & DF_Noexcept))
        return false;
      std::optional<bool> nothrow = f->templateParams.empty() ? isNoexcept(f, nullptr) : std::nullopt;
      if (!nothrow || !*nothrow)
        return nothrow;
      return call->args.empty() && f->params.empty() ? std::optional<bool>(true) : std::nullopt; // (its arguments: not decided here)
    }
  }
  // `T{a, b}`, `{a, b}`, `T(a, b)`: these arguments; `= a`: a copy-initialization from a.
  Span<Expr*> list;
  bool braced = false, copyInit = false;
  Expr* single = e;
  if (e->kind == NodeKind::BraceInitExpr)
  {
    if (!static_cast<BraceInitExpr*>(e)->designators.empty())
      return std::nullopt;
    list = static_cast<BraceInitExpr*>(e)->args;
    braced = true;
  }
  else if (e->kind == NodeKind::FunctionalCastExpr && given == part)
  {
    list = static_cast<FunctionalCastExpr*>(e)->args;
    // `T{a, b}`: the parser keeps the braces as the one argument, a BraceInitExpr (parser.cpp); its elements are the
    // arguments, a braced list (until 2026-11-25 that one argument, of no type, made it unknown: `Throwing t =
    // Throwing { 0.5 };` in a class left isNothrowDefaultConstructible of the class undecided, the game's
    // RotatedAnimation, whose `if constexpr` in Vector::resize did not compile).
    if (static_cast<FunctionalCastExpr*>(e)->braced && list.size() == 1 && list[0] && list[0]->kind == NodeKind::BraceInitExpr)
    {
      auto* brace = static_cast<BraceInitExpr*>(list[0]);
      if (!brace->designators.empty())
        return std::nullopt;
      list = brace->args;
      braced = true;
    }
  }
  else if (e->kind == NodeKind::CallExpr && given == part && static_cast<CallExpr*>(e)->callee &&
           static_cast<CallExpr*>(e)->callee->kind == NodeKind::NameExpr && static_cast<NameExpr*>(static_cast<CallExpr*>(e)->callee)->resolved &&
           static_cast<NameExpr*>(static_cast<CallExpr*>(e)->callee)->resolved->kind != NodeKind::FunctionDecl)
    list = static_cast<CallExpr*>(e)->args;
  else
  {
    list = Span<Expr*>{&single, 1};
    copyInit = true;
  }
  // A copy from a variable of the class (`Foo f = other;`, `Foo f{other}`): its copy constructor.
  if (list.size() == 1 && list[0] && list[0]->kind == NodeKind::NameExpr && list[0]->ty && list[0]->ty->isKnown() &&
      types.unqualified(types.stripRef(list[0]->ty)) == part)
  {
    Decl* d = static_cast<NameExpr*>(list[0])->resolved;
    if (!d || (d->kind != NodeKind::VariableDecl && d->kind != NodeKind::ParamDecl))
      return std::nullopt;
    return constructibleFromSelf(part, false, TraitForm::Nothrow);
  }
  std::vector<const Ty*> argTypes;
  for (Expr* a : list)
  {
    if (!a || !a->ty || !a->ty->isKnown() || types.isDependent(a->ty) || a->kind == NodeKind::BraceInitExpr)
      argTypes.push_back(nullptr);
    else
      argTypes.push_back(argumentType(a, a->ty, types));
  }
  bool unknownArgument = false;
  for (const Ty* a : argTypes)
    unknownArgument = unknownArgument || !a;
  bool anyConstructor = false;
  for (Decl* m : membersRead(def))
    anyConstructor = anyConstructor || (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor));
  if (!anyConstructor && braced)
  {
    // An aggregate: the list's elements initialize the members in order, a member whose braces are elided taking as
    // many as its own elements, the rest by their default member initializers or their default construction.
    size_t next = 0;
    std::optional<bool> answer = aggregateInitializerNothrow(part, list, next, 0, subst);
    return !answer || !*answer || next >= list.size() ? answer : std::nullopt; // (more values than members: not decided here)
  }
  if (unknownArgument)
    return std::nullopt;
  // By the constructor overload resolution chooses, its arguments scalars that convert to scalar
  // parameters (a class parameter built from one runs its own constructor).
  bool ambiguous = false;
  FunctionDecl* f = chooseConstructor(part, argTypes, nullptr, nullptr, copyInit, &ambiguous);
  if (!f || ambiguous)
    return std::nullopt;
  if (!(f->flags & DF_Noexcept) && !defaultedWhereDeclared(f))
    return false; // potentially-throwing
  if (!f->templateParams.empty() || defaultedWhereDeclared(f))
    return std::nullopt;
  Subst s = substFor(part);
  const Subst* sp = s.pairs.empty() ? nullptr : &s;
  std::optional<bool> answer = isNoexcept(f, sp);
  if (!answer || !*answer)
    return answer;
  for (size_t i = 0; i < f->params.size(); ++i)
  {
    auto* param = static_cast<ParamDecl*>(f->params[i]);
    const Ty* pt = declaredTypeOf(param, sp, 0);
    if (i >= list.size())
    {
      if (!param->defaultValue)
        return std::nullopt;
      std::optional<bool> r = defaultArgumentNothrow(param, sp);
      if (!r || !*r)
        return r;
      continue;
    }
    const Ty* bare = pt && pt->isKnown() && !types.isDependent(pt) ? types.unqualified(types.stripRef(pt)) : nullptr;
    if (!bare || bare->kind == TyKind::Lambda || param->isPack)
      return std::nullopt;
    // A parameter of class type: a reference bound to a named object of its class builds nothing; otherwise the
    // argument initializes the parameter (or a reference's temporary) as any initializer does: Optional's
    // `Optional(NullOpt)` from `std::nullopt` copies a NullOpt. (Until 2026-11-25 such a parameter made it unknown:
    // a member `= std::nullopt` left isNothrowDefaultConstructible of its class undecided, the game's TrackLayer.)
    Expr* arg = list[i];
    while (arg && arg->kind == NodeKind::ParenExpr)
      arg = static_cast<ParenExpr*>(arg)->inner;
    Decl* named = arg && arg->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(arg)->resolved : nullptr;
    bool bound = bare->kind == TyKind::Class && pt->isReference() && named &&
                 (named->kind == NodeKind::VariableDecl || named->kind == NodeKind::ParamDecl) && arg->ty && arg->ty->isKnown() &&
                 types.unqualified(types.stripRef(arg->ty)) == bare;
    std::optional<bool> r = bound ? std::optional<bool>(true) : initializerNothrow(list[i], pt->isReference() ? bare : pt, subst);
    if (!r || !*r)
      return r;
  }
  return list.size() <= f->params.size() ? answer : std::nullopt;
}

auto GlobalScope::Impl::aggregateInitializerNothrow(const Ty* part, Span<Expr*> list, size_t& next, int depth, const Subst* subst) -> std::optional<bool>
{
  part = part ? types.unqualified(types.stripRef(part)) : nullptr;
  if (!part || !part->isKnown() || types.isDependent(part) || depth > maxNestedLevels ||
      (depth == 0 && std::any_of(list.begin(), list.end(), [](Expr* v) { return constIsExpansion(v); }))) // (`{args...}`: not decided here)
    return std::nullopt;
  // An element: from the next value, or, its braces elided, from the values its own elements take, as the interpreter's
  // constElided counts them (until 2026-11-30 each member took one value: `std::Array<u32, 3> values = { 1u, 2u, 3u }`
  // left two over, isNothrowDefaultConstructible of its class undecided, and Vector::resize's `if constexpr` on it did
  // not compile, kovarex's report). With no value left, by its default member initializer, else as it is default
  // constructed (copy-initialized from an empty list, [dcl.init.aggr] 5).
  // (a value of the list in the instance it is written in, subst; a default member initializer in the aggregate's own,
  // own)
  auto element = [&](const Ty* et, Expr* defaultInitializer, const Subst* own) -> std::optional<bool> {
    if (!et)
      return std::nullopt;
    if (next >= list.size())
      return defaultInitializer ? initializerNothrow(defaultInitializer, et, own) : traitValue("nothrowDefaultConstruction", {et});
    Expr* value = list[next];
    if (!et->isReference() && bracesElided(et, value, value ? value->ty : nullptr, depth))
      return aggregateInitializerNothrow(et, list, next, depth + 1, subst);
    ++next;
    return initializerNothrow(value, et, subst);
  };
  std::optional<bool> answer = true;
  if (part->kind == TyKind::Array)
  {
    if (part->count == 0)
      return std::nullopt; // (of unknown bound: not decided here)
    for (uint32_t i = 0; i < part->count; ++i)
    {
      // The elements no value reaches are all alike: one answer for them.
      bool rest = next >= list.size();
      std::optional<bool> r = rest ? traitValue("nothrowDefaultConstruction", {part->inner}) : element(part->inner, nullptr, nullptr);
      if (r && !*r)
        return false; // (one element that may throw decides it, whatever the others)
      if (!r)
        answer = std::nullopt;
      if (rest)
        break;
    }
    return answer;
  }
  ClassDecl* def = classDefinition(part);
  std::vector<const Ty*> bases;
  if (!def || def->keyword == Kw::union_ || def->isTypedUnion || !directBases(part, def, bases) || !bases.empty())
    return std::nullopt; // (a base, a union: not decided here)
  Subst s = substFor(part);
  const Subst* sp = s.pairs.empty() ? nullptr : &s;
  for (Decl* m : membersRead(def))
  {
    // An anonymous struct or union member is an element of its own (constLayoutOf): one a value reaches is not decided
    // here; with none left it is left out, as the default construction leaves it (nothrowDefaultConstructionUncached).
    if (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.empty() && static_cast<ClassDecl*>(m)->isDefinition)
    {
      if (next < list.size())
        return std::nullopt;
      continue;
    }
    if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef | DF_Friend)) || absentMember(m, s))
      continue;
    auto* v = static_cast<VariableDecl*>(m);
    if (v->bitfield && v->name.empty())
      continue; // an unnamed bit field: no element ([dcl.init.aggr] 3.1)
    std::optional<bool> r = element(declaredTypeOf(m, sp, 0), v->init, sp);
    if (r && !*r)
      return false; // (one element that may throw decides it, whatever the others)
    if (!r)
      answer = std::nullopt;
  }
  return answer;
}

auto GlobalScope::Impl::mayCall(FunctionDecl* f, const Ty* of, Reach reach) -> bool
{
  if (f->flags & DF_Delete)
    return false;
  if (reach != Reach::PublicOnly)
    return true;
  const std::vector<Scope*> none;
  return accessOf(f, nullptr, none, classScopeOf(of), nullptr, of).allowed &&
         ((f->flags & (DF_Constructor | DF_Destructor)) || reachesMember(of, f, nullptr, none));
}

auto GlobalScope::Impl::mayConvertToBase(const Ty* derived, const Ty* base, Reach reach) -> std::optional<bool>
{
  if (reach != Reach::PublicOnly || types.unqualified(types.stripRef(derived)) == types.unqualified(types.stripRef(base)))
    return true;
  return publicBaseOf(derived, base, 0);
}

auto GlobalScope::Impl::mayDestroy(const Ty* t, Reach reach) -> std::optional<bool>
{
  if (reach == Reach::Kept)
    return true;
  t = types.unqualified(t);
  if (ClassDecl* def = reach == Reach::All && t->kind == TyKind::Class ? classDefinition(t) : nullptr)
    if (FunctionDecl* f = eligibleDestructor(def, t); f && (f->access == Access::Private || f->access == Access::Protected))
      return mayCall(f, t, reach);
  return traitValue("isDestructible", {t});
}

auto GlobalScope::Impl::initializes(const Ty* to, const Ty* given, bool copyInit, Reach reach, int depth) -> std::optional<bool>
{
  for (const Ty* t : {to, given})
    if (!t || !t->isKnown() || types.isDependent(t) || mentionsUnknown(t) || t->kind == TyKind::Pack)
      return std::nullopt;
  if (depth > maxNestedLevels)
    return std::nullopt;
  const Ty* t = types.unqualified(types.stripRef(to));
  const Ty* own = types.unqualified(types.stripRef(given));
  // (a reference to the class's own object is bound to it, or to nothing: the class is not looked into for it)
  const bool same = own == t && to->isReference();
  const bool ofClass = t->kind == TyKind::Class && !t->isBraceList() && !own->isBraceList() && !isText(t);
  ClassDecl* def = ofClass && !same ? classDefinition(t) : nullptr;
  if (def && !(def->attributes & ATTR_Draft))
  {
    // An object of the class itself or of one derived from it is what a reference refers to; for any other value it refers to
    // a new object, or to what a conversion function gives. (A typed union is made of a value of an alternative's type too:
    // below.)
    const bool related = own == t || isBaseClass(t, own);
    if (own == t && !given->isReference() && !to->isReference())
      return mayDestroy(t, reach); // (the object itself, [dcl.init.general] 16.6.1)
    if (to->isReference() ? !related && !def->isTypedUnion : related || !def->isTypedUnion)
      return makes(to->isReference() ? referenceFrom(to, given, !copyInit) : objectFrom(t, given, copyInit), to, given, copyInit, reach, depth);
  }
  if (t->kind == TyKind::Lambda && !to->isReference() && (own == t || constSameLambda(own, t)))
    return given->isReference() ? constructibleFrom(t, GlobalScope::givenAs(given), TraitForm::Plain) : std::optional<bool>(true);
  const bool converts = own->kind == TyKind::Class && !own->isBraceList() && t->kind != TyKind::Class && t->kind != TyKind::Lambda;
  if (converts && to->isReference())
  {
    const GlobalScope::ObjectFrom from = referenceFrom(to, given, !copyInit);
    if (from.by != GlobalScope::ObjectFrom::By::Nothing)
      return makes(from, to, given, copyInit, reach, depth);
  }
  else if (converts)
  {
    bool ambiguous = false;
    FunctionDecl* f = chooseConversion(conversionObject(given), t, GlobalScope::ConversionKind::ToType, !copyInit, nullptr, nullptr, false, &ambiguous);
    if (f || ambiguous)
      return f && mayCall(f, own, reach);
  }
  if (conversionRank(given, to) >= NotViable)
    return own->isBraceList() ? to->kind != TyKind::LRef || to->inner->isConst ? listFillsMembers(t, own, depth) : false
                              : !copyInit && !to->isReference() && t->kind == TyKind::Bool && own->kind == TyKind::Nullptr; // (`bool b(nullptr);`, [conv.bool] 1)
  if (ambiguousCopy(given, to))
    return false; // ([over.best.ics] 10: the ambiguous conversion sequence converts nothing)
  const bool pointers = own->kind == TyKind::Pointer && t->kind == TyKind::Pointer && own->inner && t->inner;
  const Ty* derived = pointers ? types.unqualified(own->inner) : own;
  const Ty* base = pointers ? types.unqualified(t->inner) : t;
  if (derived != base && derived->kind == TyKind::Class && base->kind == TyKind::Class && isBaseClass(base, derived))
    return mayConvertToBase(derived, base, reach);
  FunctionDecl* f = pointers ? nullptr : userConversionFunction(given, to);
  return !f || mayCall(f, (f->flags & DF_Constructor) ? t : own, reach);
}

auto GlobalScope::Impl::listFillsMembers(const Ty* t, const Ty* list, int depth) -> bool
{
  if (!list->inner || list->inner->kind != TyKind::Pack)
    return false;
  const std::vector<const Ty*> elements(list->inner->args.begin(), list->inner->args.end());
  const Ty* names = TypeTable::designatorsOf(list);
  if (t->kind == TyKind::Array && t->inner)
    return !names && (!t->count || elements.size() <= t->count) &&
           std::all_of(elements.begin(), elements.end(), [&](const Ty* e) { return initializes(t->inner, e, true, Reach::PublicOnly, depth + 1).value_or(false); });
  ClassDecl* def = t->kind == TyKind::Class && !t->isBraceList() ? classDefinition(t) : nullptr;
  if (!def || !memberwiseBesideConstructors(def))
    return false;
  if (!names)
    return memberwiseTakes(t, def, elements);
  const Subst s = substFor(t);
  for (size_t i = 0; i < elements.size(); ++i)
  {
    const DesignatedMember member = i < names->args.size() && names->args[i] ? designatedMember(def, s, uint32_t(names->args[i]->value)) : DesignatedMember{};
    const Ty* part = member.member ? declaredTypeOf(member.member, s.pairs.empty() ? nullptr : &s, 0) : nullptr;
    if (!part || !initializes(part, elements[i], true, Reach::PublicOnly, depth + 1).value_or(false))
      return false;
  }
  return true;
}

auto GlobalScope::Impl::makes(const GlobalScope::ObjectFrom& made, const Ty* to, const Ty* given, bool copyInit, Reach reach, int depth)
  -> std::optional<bool>
{
  using By = GlobalScope::ObjectFrom::By;
  const Ty* t = types.unqualified(types.stripRef(to));
  const Ty* own = types.unqualified(types.stripRef(given));
  if (made.by == By::Constructor)
    return makesBy(made.function, made.in, t, {given}, nullptr, reach, depth);
  if (made.by == By::Object)
  {
    // Its copy or move, by the object's part that is a t; an implicit constructor takes no volatile object.
    if (types.stripRef(given)->isVolatile)
      return false;
    const std::optional<bool> reached = mayConvertToBase(own, t, reach);
    return reached && *reached ? constructibleFrom(t, GlobalScope::givenAs(given), TraitForm::Plain, 0, nullptr, reach) : reached;
  }
  if (made.by != By::Conversion || depth > maxNestedLevels)
    return made.by == By::Conversion ? std::nullopt : std::optional<bool>(false);
  if (!mayCall(made.function, own, reach))
    return false;
  if (t->kind != TyKind::Class)
    return true; // (a reference to a number, to what the function refers to or to a temporary)
  const Ty* result = made.result;
  const Ty* gives = types.unqualified(types.stripRef(result));
  if (to->isReference() || (!result->isReference() && gives == t))
  {
    // What it gives is what the reference refers to, or the object made.
    const std::optional<bool> reached = mayConvertToBase(gives, t, reach);
    return reached && *reached && !result->isReference() ? mayDestroy(gives, reach) : reached;
  }
  return makes(conversionResultFrom(t, result, copyInit), t, result, false, reach, depth + 1);
}

auto GlobalScope::Impl::makesBy(FunctionDecl* f, const Ty* in, const Ty* t, const std::vector<const Ty*>& args, const ArgumentsByType* byType,
                                Reach reach, int depth) -> std::optional<bool>
{
  const Ty* of = in ? in : t;
  if (!mayCall(f, of, reach))
    return false;
  if (std::optional<bool> isAbstract = abstractClass(t, {}); !isAbstract || *isAbstract)
    return isAbstract ? std::optional<bool>(false) : std::nullopt;
  if (std::optional<bool> ends = mayDestroy(t, reach); !ends || !*ends)
    return ends;
  const Subst own = argumentsOf(f, of, args);
  const Ty* type = byType ? nullptr : declaredTypeOf(f, own.empty() ? nullptr : &own, 0);
  const size_t count = byType ? byType->params.size() : type && type->kind == TyKind::Function ? type->args.size() : 0;
  const Reach ofParams = reach == Reach::Kept ? Reach::All : reach;
  for (size_t i = 0; i < count; ++i)
  {
    const Ty* param = byType ? byType->params[i] : type->args[i];
    const int32_t at = !byType ? int32_t(i) : i < byType->argumentOf.size() ? byType->argumentOf[i] : -1;
    if (at < 0 || size_t(at) >= args.size() || !param || isText(param))
      continue; // (one left to its default; a Text takes any pieces, design.md 14)
    if (initializes(param, args[size_t(at)], true, ofParams, depth + 1) == std::optional<bool>(false))
      return false;
  }
  return true;
}

auto GlobalScope::Impl::argumentsOf(FunctionDecl* f, const Ty* of, const std::vector<const Ty*>& args) -> Subst
{
  Subst s = substFor(of);
  if (f->templateParams.empty())
    return s;
  if (const Ty* type = declaredTypeOf(f, s.empty() ? nullptr : &s, 0); type && type->kind == TyKind::Function)
    deduceCall(f, type, args, s);
  fillDefaultTemplateArgs(f, s);
  bindUndeducedPacksEmpty(f, s);
  return s;
}

auto GlobalScope::Impl::constructible(const Ty* t, const std::vector<const Ty*>& args, Reach reach, int depth) -> std::optional<bool>
{
  if (args.empty())
    return defaultConstructible(t, 0, nullptr, false, reach); // (`int&` is not: a reference refers to something)
  for (const Ty* a : args)
    if (!a || !a->isKnown() || types.isDependent(a) || a->kind == TyKind::Pack)
      return std::nullopt;
  if (!t->isKnown() || types.isDependent(t))
    return std::nullopt;
  if (t->isReference())
    return args.size() == 1 ? initializes(t, args[0], false, reach, depth) : false; // (`char (&)[4]` of a `char (&)[4]`)
  t = types.unqualified(t);
  const Ty* first = types.unqualified(types.stripRef(args[0]));
  switch (t->kind)
  {
    case TyKind::Void:
    case TyKind::Function: return false;
    case TyKind::Array:
    {
      // `isConstructible<int[3], int>`, C++20's parentheses ([dcl.init.general] 16.5): each argument copy-initializes
      // an element, as many as the bound at most, the rest value-initialized; an array of no known bound is none.
      if (t->count == 0 || args.size() > t->count)
        return false;
      for (const Ty* a : args)
        if (std::optional<bool> taken = initializes(t->inner, a, true, reach, depth + 1); !taken || !*taken)
          return taken;
      return args.size() == t->count || defaultConstructible(t->inner, 0, nullptr, false, reach).value_or(false);
    }
    case TyKind::Enum:
      // A kpp enum's or an explicit type's own constructor (`E(args)` that is no conversion of one number or enumeration
      // value, design.md 8.4): one of them taking the arguments.
      if (enumWithConstructors(t) && !(args.size() == 1 && (first->isArithmetic() || first->kind == TyKind::Enum)))
        return chooseConstructor(t, args, nullptr, nullptr) != nullptr;
      break;
    case TyKind::Class: return t->isBraceList() ? std::nullopt : classConstructible(t, args, reach, depth);
    default: break;
  }
  return args.size() == 1 ? initializes(t, args[0], false, reach, depth) : false;
}

auto GlobalScope::Impl::classConstructible(const Ty* t, const std::vector<const Ty*>& args, Reach reach, int depth) -> std::optional<bool>
{
  using By = GlobalScope::ObjectFrom::By;
  ClassDecl* def = classDefinition(t);
  if (!def)
    return false;
  const Ty* first = types.unqualified(types.stripRef(args[0]));
  if (args.size() == 1 && first == t)
    return initializes(t, args[0], false, reach, depth);
  if (def->isTypedUnion)
  {
    // A typed union (design.md 8.5) is built by a constructor of its own, from a value of exactly one alternative's type or
    // one converting to it by an operator, or from a tag and that alternative's arguments (any alternative's here: the tag's
    // value is no type's). A tag alone is not a value: a creator's constraint (`InputAction::AddPin(AddPinParameters::
    // Tag(n))`) fails at its call.
    if (FunctionDecl* f = chooseConstructor(t, args, nullptr, nullptr))
      return makesBy(f, nullptr, t, args, nullptr, reach, depth);
    const Subst s = substFor(t);
    auto valueOf = [&](Decl* alternative)
    {
      return alternative->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(alternative)->voidAlternative
               ? declaredTypeOf(alternative, s.empty() ? nullptr : &s, 0) : nullptr;
    };
    if (args.size() == 1)
    {
      if (const Ty* value = alternativeOf(t, def, args[0]))
        return traitValue("constructs", {value, args[0]});
      return first->kind == TyKind::Class && objectFrom(t, conversionObject(args[0]), false).by == By::Conversion;
    }
    if (!def->tagEnum || first->kind != TyKind::Enum || first->decl != def->tagEnum)
      return false;
    std::vector<const Ty*> rest(args);
    for (Decl* a : def->alternatives)
      if ((rest[0] = valueOf(a)) && traitValue("constructs", rest).value_or(false))
        return true;
    return false;
  }
  // The constructor chosen, as code generation chooses it, or the conversion function of the one object given; where none
  // takes the arguments a struct's member-wise construction, or an aggregate's (design.md 30).
  ArgumentsByType kept = std::exchange(lastArgumentsByType, {}); // (a walk's, which asks this before it reads them)
  GlobalScope::ObjectFrom from;
  {
    AllowArgumentsByType byType(true); // (what a construction takes by type too, design.md 32)
    chooseConstructor(t, args, nullptr, nullptr, false, nullptr, &from);
  }
  const ArgumentsByType byType = std::exchange(lastArgumentsByType, std::move(kept));
  if (from.by == By::Constructor)
    return makesBy(from.function, from.in, t, args, byType.chosen == from.function ? &byType : nullptr, reach, depth);
  if (from.by != By::Nothing)
    return makes(from, t, args[0], false, reach, depth);
  if (std::optional<bool> ends = mayDestroy(t, reach); !ends || !*ends)
    return ends;
  if (aggregateTakes(t, def, args) || memberwiseTakes(t, def, args))
    return true;
  // A struct's members by type (design.md 32): each value initializes the member that takes it.
  std::vector<const Ty*> members;
  const std::optional<std::vector<int32_t>> order = memberwiseByType(t, def, args, nullptr);
  if (!order || !fieldTypes(t, def, members))
    return false;
  for (size_t i = 0; i < order->size(); ++i)
    if (const int32_t given = (*order)[i]; given >= 0)
      if (std::optional<bool> taken = initializes(members[i], args[given], true, reach == Reach::Kept ? Reach::All : reach, depth + 1); !taken || !*taken)
        return taken;
  return true;
}

auto GlobalScope::Impl::userConversionFunction(const Ty* from, const Ty* to) -> FunctionDecl*
{
  if (!from || !to || !from->isKnown() || !to->isKnown() || types.isDependent(from) || types.isDependent(to) || conversionRank(from, to) != 4)
    return nullptr;
  const Ty* f = types.unqualified(types.stripRef(from));
  const Ty* t = types.unqualified(types.stripRef(to));
  if (t->kind == TyKind::Class && !t->isBraceList())
  {
    bool ambiguous = false;
    if (FunctionDecl* c = chooseConstructor(t, {from}, nullptr, nullptr, true, &ambiguous); c && !neverConversion(c))
      return c;
  }
  if (f->kind == TyKind::Class)
  {
    bool ambiguous = false;
    if (FunctionDecl* op = chooseConversion(conversionObject(from), to, GlobalScope::ConversionKind::ToType, false, nullptr, nullptr, false, &ambiguous))
      return op;
  }
  return nullptr;
}

auto GlobalScope::Impl::initializationRefused(const Ty* t, const Ty* given) -> bool
{
  if (!t || !given || !given->isKnown() || types.isDependent(given))
    return false;
  return traitValue("initializes", {t, given}) == std::optional<bool>(false) &&
         initializes(t, given, true, Reach::All) == std::optional<bool>(false);
}

auto GlobalScope::Impl::argumentsRefusedInCall(Span<const Ty*> params, const std::vector<const Ty*>& argTypes) -> bool
{
  for (size_t i = 0; i < argTypes.size() && i < params.size(); ++i)
  {
    const Ty* param = params[i];
    const Ty* given = argTypes[i];
    if (!param || param->kind == TyKind::Pack || param->isExpansion)
      return false; // (a pack that is not known: not lined up with the arguments)
    const Ty* t = types.unqualified(types.stripRef(param));
    if (!t || !given || (t->kind != TyKind::Class && t->kind != TyKind::Lambda) || (param->isReference() && types.unqualified(types.stripRef(given)) == t) ||
        types.stripRef(given)->isBraceList() || isText(t))
      continue;
    // (one that does not convert so is another's to say: arguments given by type, design.md 32)
    if (initializationRefused(param, given) && conversionRank(given, param) < NotViable)
      return true;
  }
  return false;
}

auto GlobalScope::Impl::invocable(const Ty* f, const std::vector<const Ty*>& args, const Ty** result) -> std::optional<bool>
{
  for (const Ty* a : args)
    if (!a || !a->isKnown() || types.isDependent(a))
      return std::nullopt;
  if (!f || !f->isKnown() || types.isDependent(f))
    return std::nullopt;
  const Ty* c = types.unqualified(types.stripRef(f));
  if (c->kind == TyKind::Pointer && c->inner && c->inner->kind == TyKind::Function)
    c = c->inner;
  auto passed = [&](const Ty* a) { return isObjectType(types.unqualified(a)) ? types.rref(a) : a; }; // (declval's: a value that ends)
  // Whether params take the arguments from the first-th on: as many as they are, or no fewer than required, where the
  // last ones have default arguments (a lambda's: until 2026-11-30 isInvocable<decltype([](i32 x, i32 by = 10) {...}),
  // i32> was false, where C++ has it true; spec templates/call_of_a_function_value_given_a_pack_in_a_signature).
  auto accepts = [&](Span<const Ty*> params, bool variadic, size_t first = 0, size_t required = SIZE_MAX) -> std::optional<bool>
  {
    size_t given = args.size() - first;
    if (given < std::min(required, size_t(params.size())) || (!variadic && given > params.size()))
      return false;
    for (size_t i = 0; i < params.size() && i < given; ++i)
    {
      if (!params[i] || !params[i]->isKnown() || types.isDependent(params[i]))
        return std::nullopt;
      if (std::optional<bool> taken = traitValue("initializes", {params[i], passed(args[first + i])}); !taken || !*taken)
        return taken;
    }
    return true;
  };
  if (c->kind == TyKind::Function)
  {
    if (result)
      *result = c->inner;
    return accepts(c->args, c->variadic);
  }
  if (c->kind == TyKind::Lambda)
  {
    LambdaExpr* l = lambdaOf(c);
    if (!l)
      return std::nullopt;
    // (its constraints: until 2026-12-23 not asked, `isInvocable<decltype([](Small auto x) {...}), i64>` true, silently)
    ClosureCall* constrainedCall = constrainedClosure(c);
    if (l->templateParams.empty())
    {
      if (result)
        *result = c->inner;
      const Span<Decl*> params = closureCall(c)->each;
      if (constrainedCall && !constraintsHold(&constrainedCall->decl, {}))
        return false;
      return accepts(c->args, false, 0, params.size() == c->args.size() ? requiredCount(params) : SIZE_MAX);
    }
    // A generic lambda: its `auto` parameters deduce from the arguments, each of them (`[](auto x, auto y = 3)` takes no one alone).
    Subst deduced;
    const Span<const Ty*> patterns = closureCall(c)->signature->args;
    const Span<Decl*> params = closureCall(c)->each;
    if (!deducesCall(l->templateParams, params, patterns, args, deduced))
      return false;
    for (Decl* p : l->templateParams)
      if (auto* tp = static_cast<TemplateParamDecl*>(p); !tp->isPack && !tp->defaultArg && !deduced.find(p))
        return false;
    const std::optional<Subst> own = closureTemplateArgs(c, deduced);
    const Ty* made = own ? parametersFor(&closureCall(c)->decl, l->templateParams, patterns, *own) : parametersUnder(l->templateParams, patterns, deduced);
    const bool formed = !mentionsUnknown(made); // (one that does not: said by constraintsHold)
    if (const std::optional<bool> taken = formed ? accepts(made->args, false, 0, requiredCount(params)) : true; !taken || !*taken)
      return taken;
    if (own && constrainedCall && !constraintsHold(&constrainedCall->decl, *own))
      return false;
    if (!own || !formed)
      return std::nullopt;
    // (its result: that of its call operator for these arguments, its body typed for them, as genericLambdaCall has it)
    if (result)
      if (const Ty* callTy = checkLambdaInstance(c, *own, nullptr, nullptr); callTy && callTy->kind == TyKind::Function)
        *result = callTy->inner;
    return true;
  }
  if (c->kind == TyKind::Class)
  {
    // A function object: the call operators its lookup finds ([class.member.lookup]), by overload resolution. A class's own
    // hide its bases' (beside those a using-declaration of operator() brings in, its bases'); a class with none has its
    // bases', which two bases with different ones make an ambiguous lookup, no call. Each is read under the arguments of the
    // instance that declares it, as a call through the bases has them (Walker::withUsingOverloads): until 2026-12-01 every
    // one was read under the class's own, so that a base template's call operator took any argument and gave an unknown
    // result (`template<typename T> struct Wrap : Base<T, f32>`: isInvocable<Wrap<bool>, Other> true, and isInvocableR
    // no constant, as Unreal's TFunction<bool(float)> constructor's requires clause for a TUniqueFunction<bool(float)>), and
    // every base's as well as the class's own were candidates.
    std::vector<std::pair<FunctionDecl*, const Ty*>> found; // (each with the instance that declares it)
    bool ambiguousLookup = false;
    auto callOperators = [&](auto& self, const Ty* cls, std::vector<std::pair<FunctionDecl*, const Ty*>>& out, int depth) -> bool
    {
      ClassDecl* def = depth < 32 ? classDefinition(cls) : nullptr;
      if (!def)
        return false;
      bool usingBases = false;
      for (Decl* m : membersRead(def))
        if (m->kind == NodeKind::FunctionDecl)
        {
          if (auto* fn = static_cast<FunctionDecl*>(m); !fn->name.empty() && fn->name.last().special == 2 && fn->name.last().opToken == uint32_t(P::LParen))
            out.push_back({fn, cls});
        }
        else if (m->kind == NodeKind::UsingNameDecl)
        {
          auto* u = static_cast<UsingNameDecl*>(m);
          usingBases = usingBases || (!u->isEnum && u->name.parts.size() >= 2 && u->name.last().special == 2 && u->name.last().opToken == uint32_t(P::LParen));
        }
      if (usingBases)
      {
        out.clear();
        const MemberFunctions set = memberFunctions(cls, opSymbols[uint32_t(P::LParen)]);
        for (size_t i = 0; i < set.functions.size(); ++i)
        {
          const int32_t instance = i < set.instances.entry.size() ? set.instances.entry[i] : -1;
          const ClosureCall* closure = closureCallOf(set.functions[i]);
          out.push_back({set.functions[i], closure ? closure->closure : declaringClass(cls, set.functions[i], instance >= 0 ? set.instances.classes[instance] : nullptr)});
        }
      }
      if (!out.empty())
        return true;
      std::vector<const Ty*> bases;
      if (!directBases(cls, def, bases))
        return false;
      for (const Ty* b : bases)
      {
        std::vector<std::pair<FunctionDecl*, const Ty*>> inBase;
        if (!self(self, types.unqualified(b), inBase, depth + 1))
          return false;
        if (!inBase.empty() && !out.empty() && inBase != out)
          ambiguousLookup = true; // (the same ones through two bases are one lookup)
        if (out.empty())
          out = std::move(inBase);
      }
      return true;
    };
    if (!callOperators(callOperators, c, found, 0))
      return std::nullopt;
    // Where no call operator takes the call, the function that a conversion of the object gives, as `object(1)` calls it
    // ([over.call.object] 2; until 2026-12-25 not asked: false of a class that converts to a function, silently).
    auto throughConversion = [&]() -> std::optional<bool>
    {
      bool ambiguous = false;
      FunctionDecl* conversion = nullptr;
      const Ty* through = surrogateFunction(f->kind == TyKind::LRef ? f : types.rref(types.stripRef(f)), args, ambiguous, &conversion);
      if (!through || ambiguous || !conversion || !accessOf(conversion, nullptr, {}, classScopeOf(c), nullptr).allowed || !reachesMember(c, conversion, nullptr, {}))
        return false;
      return invocable(through, args, result);
    };
    if (ambiguousLookup)
      return false;
    if (found.empty())
      return throughConversion();
    std::vector<FunctionDecl*> candidates;
    std::vector<Subst> classArgs; // (each under its own class's: two instances of one class template declare two functions)
    for (const auto& [fn, owner] : found)
    {
      candidates.push_back(fn);
      classArgs.push_back(owner && owner->kind == TyKind::Class ? substFor(owner) : Subst{});
    }
    std::vector<const Subst*> each;
    for (const Subst& own : classArgs)
      each.push_back(&own);
    // (called on declval<F>(), an rvalue unless F is an lvalue reference. Until 2026-12-22 the object's value category was not
    // known here, so that `operator()() &` beside `operator()() &&` was ambiguous and isInvocable false, silently)
    const Ty* callee = types.stripRef(f);
    bool ambiguous = false;
    size_t index = 0;
    FunctionDecl* chosen = chooseAmong(candidates, args, nullptr, f->kind == TyKind::LRef ? f : types.rref(callee), ambiguous, nullptr, nullptr, nullptr, nullptr,
                                       &each, &index);
    if (ambiguous)
      return false;
    if (!chosen)
      return throughConversion();
    if (const ClosureCall* closure = closureCallOf(chosen)) // (of a lambda's closure, a base)
      return invocable(f->kind == TyKind::LRef ? types.lref(types.qualified(closure->closure, callee->isConst, callee->isVolatile))
                                               : types.qualified(closure->closure, callee->isConst, callee->isVolatile), args, result);
    // One that does not take the object, const or of the other value category, is no candidate ([over.match.funcs] 4, 5):
    // until 2026-12-22 a class's only one was, silently, `isInvocable<const Counter>` of an operator() that is not const true.
    if (!takesObject(chosen, f->kind == TyKind::LRef ? f : types.rref(callee)))
      return throughConversion();
    // A private or protected one is no call from outside the class, where the trait asks ([meta.rel] 5), nor one of a base
    // that is not public: until 2026-12-01 isInvocable<Box, i32> of a private operator() was true. (A base's made public by
    // a using-declaration, in the class or a class between them, is public: accessOf and reachesMember say so.)
    if (!accessOf(chosen, nullptr, {}, classScopeOf(c), nullptr).allowed || !reachesMember(c, chosen, nullptr, {}))
      return false;
    // One whose parameter cannot be made of its argument: `operator()(NoCopy value)` given a `NoCopy&`.
    std::vector<const Ty*> given;
    for (const Ty* a : args)
      given.push_back(passed(a));
    const Subst own = argumentsOf(chosen, found[index].second, args);
    if (const Ty* type = declaredTypeOf(chosen, own.empty() ? nullptr : &own, 0);
        type && type->kind == TyKind::Function && argumentsRefusedInCall(type->args, given))
      return false;
    if (result)
    {
      const Ty* ft = settledFunctionType(chosen, index < classArgs.size() && !classArgs[index].empty() ? &classArgs[index] : nullptr);
      *result = ft && ft->kind == TyKind::Function ? ft->inner : nullptr;
    }
    return true;
  }
  if (c->kind == TyKind::MemberPointer && c->inner && !c->args.empty() && c->args[0])
  {
    // A pointer to a member takes the object first, as std::invoke does ([func.require] 1): one of the member's class or
    // of a class derived from it, what a ReferenceWrapper refers to, or what `*` of anything else gives (a pointer, a
    // SharedPtr, an iterator); then a member function's arguments (isInvocableR<bool, bool (W::*)(int), W&, int>), and
    // none for a data member, whose call gives the member. Until 2026-12-22 an object of any other class was none:
    // isInvocable<void (W::*)(), std::SharedPtr<W>> was false, silently, though std::invoke makes the call. A function
    // that is not const takes no const object, and one that is `&` or `&&` only an object of that kind, as the call through
    // the pointer has it (until 2026-12-23 not checked: `isInvocable<void (W::*)(), const W&>` was true, silently).
    bool ofFunction = c->inner->kind == TyKind::Function;
    if (args.empty() || (!ofFunction && args.size() != 1))
      return false;
    const Ty* cls = types.unqualified(c->args[0]);
    const Ty* object = args[0];
    auto bare = [&] { return types.unqualified(types.stripRef(object)); };
    auto holdsMember = [&] { return bare() == cls || (bare()->kind == TyKind::Class && isBaseClass(cls, bare())); };
    if (cls->kind != TyKind::Class)
      return bare()->kind == TyKind::Class || bare()->kind == TyKind::Unknown ? std::nullopt : std::optional<bool>(false);
    if (!holdsMember())
    {
      if ((bare()->kind == TyKind::Pointer || bare()->kind == TyKind::Array) && bare()->inner)
        object = types.lref(bare()->inner);
      else if (bare()->kind != TyKind::Class)
        return bare()->kind == TyKind::Unknown ? std::nullopt : std::optional<bool>(false);
      else if (isReferenceWrapper(bare()))
        object = types.lref(bare()->args[0]);
      else
      {
        std::optional<const Ty*> pointee = dereferencedObject(object);
        if (!pointee || !*pointee)
          return pointee ? std::optional<bool>(false) : std::nullopt;
        object = *pointee;
      }
      if (!object->isKnown() || types.isDependent(object))
        return std::nullopt;
      if (!holdsMember())
        return false;
    }
    if (bare() != cls) // (a base's member through a public base alone: `(hidden.*f)()` of a private base's is no call)
      if (std::optional<bool> reached = publicBaseOf(bare(), cls, 0); !reached || !*reached)
        return reached;
    if (ofFunction)
    {
      if (memberCallRefused(c->inner, types.stripRef(object), object->kind == TyKind::LRef))
        return false;
      if (result)
        *result = c->inner->inner;
      return accepts(c->inner->args, c->inner->variadic, 1);
    }
    if (result)
    {
      const Ty* holder = types.stripRef(object);
      const Ty* member = types.qualified(types.unqualified(c->inner), c->inner->isConst || holder->isConst, c->inner->isVolatile || holder->isVolatile);
      *result = object->kind == TyKind::LRef ? types.lref(member) : types.rref(member);
    }
    return true;
  }
  return false; // a pointer to data, a number, an enumeration: nothing to call
}

auto GlobalScope::Impl::memberCallRefused(const Ty* function, const Ty* object, bool lvalue) -> const char*
{
  const uint8_t qualifiers = function->memberQualifiers();
  const bool isConst = qualifiers & TypeTable::MemberConst, isVolatile = qualifiers & TypeTable::MemberVolatile;
  if (object->isConst && !isConst)
    return "is not const";
  if (object->isVolatile && !isVolatile)
    return "is not volatile";
  if ((qualifiers & TypeTable::MemberRValue) && lvalue)
    return "is declared && (for an rvalue object)";
  return (qualifiers & TypeTable::MemberLValue) && !lvalue && (!isConst || isVolatile) ? "is declared & (for an lvalue object)" : nullptr;
}

auto GlobalScope::Impl::dereferencedObject(const Ty* object) -> std::optional<const Ty*>
{
  const Ty* cls = types.unqualified(types.stripRef(object));
  ClassDecl* def = classDefinition(cls);
  if (!def)
    return std::nullopt;
  const Ty* given = object->isReference() ? object : types.rref(object);
  MemberFunctions members = constMembersNamed(cls, opSymbols[uint32_t(P::Star)], 0);
  bool ambiguous = false;
  FunctionDecl* star = chooseMember(members, {}, given, ambiguous);
  Subst args = members.shared;
  if (ambiguous || (star && !accessOf(star, nullptr, {}, classScopeOf(cls), nullptr).allowed))
    return nullptr;
  if (!star)
  {
    LocalStack own(def);
    args = Subst{};
    star = constFreeFunction(opSymbols[uint32_t(P::Star)], {given}, contextOf(def, own, nullptr), true, &args);
    if (star && !star->templateParams.empty())
    {
      deduceCall(star, declaredTypeOf(star, args.empty() ? nullptr : &args, 0), {given}, args);
      fillDefaultTemplateArgs(star, args);
    }
  }
  if (!star)
    return nullptr;
  const Ty* type = settledFunctionType(star, args.empty() ? nullptr : &args);
  if (!type || type->kind != TyKind::Function || !type->inner || !type->inner->isKnown() || types.isDependent(type->inner))
    return std::nullopt;
  return type->inner;
}

auto GlobalScope::Impl::traitObjectValue(const Ty* cls, int depth) -> std::optional<ConstValue>
{
  cls = cls ? types.unqualified(types.stripRef(cls)) : nullptr;
  if (!cls || cls->kind != TyKind::Class || !cls->decl || types.isDependent(cls) || depth > 64)
    return std::nullopt;
  const Lookup l = instanceMember(cls, symValue, depth);
  if (!l.decl || l.decl->kind != NodeKind::VariableDecl || !(l.decl->flags & DF_Static))
    return std::nullopt;
  auto* v = static_cast<VariableDecl*>(l.decl);
  Subst sub = memberSubst(cls, v, l.foundIn, depth + 1);
  VariableDecl* def = v->init ? v : variableDefinitionFor(v, &sub);
  if (!def->init)
    return std::nullopt;
  readInitializer(def); // (as constValueOfDecl)
  LocalStack own(v), ofDefinition(v);
  pushEnclosingTemplateParams(v, own);
  pushEnclosingTemplateParams(v, ofDefinition);
  if (def != v)
    nameDefinitionParameters(def, classParamsOf(v), sub, &ofDefinition);
  readInstanceInitializer(def, &sub);
  const Subst* bound = sub.pairs.empty() ? nullptr : &sub;
  const Ty* declared = v->type ? writtenType(v, own, contextOf(v, own, bound), depth + 1) : nullptr;
  return constAsDeclared(constInitValue(def->init, contextOf(v, ofDefinition, bound, def), depth + 1, declared), declared);
}

auto GlobalScope::Impl::parenthesizedXvalueMember(const Expr* e) -> bool
{
  if (!e || e->kind != NodeKind::ParenExpr)
    return false;
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<const ParenExpr*>(e)->inner;
  return isXvalueMember(e);
}

auto GlobalScope::Impl::declaredMemberType(const MemberExpr* m, const Ty* t, TypeTable& types) -> const Ty*
{
  if (!m || !t || !t->isKnown() || !m->objectQualifiers || t->isReference())
    return t;
  // (an array member's elements are what took them, as TypeTable::qualified gives an array's to its elements)
  auto without = [&](auto& self, const Ty* x) -> const Ty*
  {
    if (x->kind == TyKind::Array && x->inner)
      return types.arrayLike(x, self(self, x->inner));
    return types.qualified(types.unqualified(x), x->isConst && !(m->objectQualifiers & 1), x->isVolatile && !(m->objectQualifiers & 2));
  };
  return without(without, t);
}

auto GlobalScope::Impl::decltypeOfExpression(const Expr* e, const Ty* t, TypeTable& types) -> const Ty*
{
  if (namesTupleBinding(e) && t)
    return types.stripRef(t); // `decltype(auto) x = a;` of a tuple-like binding a: what get gives, no reference
  if (e && e->kind == NodeKind::NameofExpr && !static_cast<const NameofExpr*>(e)->operand && t)
    return types.stripRef(t); // `decltype(__func__)`: a variable's name, its declared type `const char[N]`
  if (e && t && e->kind == NodeKind::MemberExpr)
    return declaredMemberType(static_cast<const MemberExpr*>(e), t, types); // `decltype(auto) r = c.key;` of a const c: the member's type
  if (t && t->kind == TyKind::Pointer)
    if (const Ty* array = stringLiteralArray(e, t, types))
      return types.lref(array); // `decltype(auto) s = "abc";`: an lvalue of its array, const char(&)[4]
  if (e && e->kind == NodeKind::NameExpr && isTemplateObject(static_cast<const NameExpr*>(e)->resolved, t))
    return types.unqualified(t); // `return P;` of `template<Point P>`: Point, though P names a const object ([dcl.type.decltype] 1.2)
  if (!e || !t || !t->isKnown() || e->kind == NodeKind::NameExpr)
    return t;
  if (t->kind == TyKind::RRef && isLvalueExpression(e))
    return types.lref(t->inner); // (`(x.r)` of an `int&& r`: what a name says is an lvalue)
  if (!t->isReference() && parenthesizedXvalueMember(e))
    return types.rref(t); // `(move(h).v)`: an xvalue, T&& (Unreal's TTuple Get of an rvalue tuple)
  return t->isReference() || !isLvalueExpression(e) ? t : types.lref(t);
}

auto GlobalScope::Impl::namesTupleBinding(const Expr* e) -> bool
{
  Decl* d = e && e->kind == NodeKind::NameExpr ? static_cast<const NameExpr*>(e)->resolved : nullptr;
  return d && d->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(d)->tupleBinding;
}

auto GlobalScope::Impl::tupleSizeOf(const Ty* t, std::optional<int64_t>& size, int depth) -> bool
{
  Lookup l;
  if (!lookupInScope(stdlibScope(), symTupleSize, l, depth + 1, false) || !l.decl)
    return false;
  Decl* primary = nullptr;
  auto isPrimary = [](Decl* d) { return d && d->kind == NodeKind::ClassDecl && !(d->flags & DF_Specialization) && d->templateParams.size() == 1; };
  if (l.overloads)
  {
    for (const Entry& e : *l.overloads)
      if (isPrimary(e.decl))
        primary = e.decl;
  }
  else if (isPrimary(l.decl))
    primary = l.decl;
  if (!primary)
    return false;
  const Ty* args[1] = {t};
  const Ty* instance = resolveSpecialization(types.classType(primary, Span<const Ty*>{args, 1}), depth + 1);
  if (!instanceMember(instance, symValue, depth).decl)
    return false;
  if (std::optional<ConstValue> v = traitObjectValue(instance, depth + 1); v && v->kind == ConstValue::Kind::Int)
    size = v->i;
  return true;
}

auto GlobalScope::Impl::hasMemberGet(const Ty* t, int depth) -> bool
{
  const Lookup l = instanceMember(t, symGet, depth);
  if (!l.decl || l.decl->kind != NodeKind::FunctionDecl)
    return false;
  auto constantFirst = [](Decl* d)
  {
    return d && d->kind == NodeKind::FunctionDecl && !d->templateParams.empty() && d->templateParams[0]->kind == NodeKind::TemplateParamDecl &&
           !static_cast<TemplateParamDecl*>(d->templateParams[0])->isType;
  };
  if (!l.overloads)
    return constantFirst(l.decl);
  for (const Entry& e : *l.overloads)
    if (constantFirst(e.decl))
      return true;
  return false;
}

// `path:line` of a token, `path:line:column` with --diagnostic-columns (sourceLocation). The line breaks before the
// token counted: until 2026-12-07 the file's LineStarts was made for each call, every line of the file, and the notes of
// the uses a friend declaration allows asked for one at each such use (0.66% of kpp's CPU in the game's debug build).
static std::string placeOf(const ParsedFile* file, uint32_t token)
{
  if (!file || !file->tokens || file->tokens->empty())
    return file ? file->path : std::string("?");
  const Token& t = (*file->tokens)[std::min<size_t>(token, file->tokens->size() - 1)];
  size_t offset = std::min<size_t>(t.offset, file->text.size());
  std::string_view before(file->text.data(), offset);
  size_t lineStart = before.rfind('\n');
  lineStart = lineStart == std::string_view::npos ? 0 : lineStart + 1;
  return sourceLocation(file->path, size_t(1 + std::count(before.begin(), before.end(), '\n')), offset - lineStart + 1);
}

auto GlobalScope::Impl::locationOf(const ParsedFile* file, uint32_t token) -> std::string { return placeOf(file, token); }

auto GlobalScope::Impl::placeFrom(const ParsedFile* from, const ParsedFile* file, uint32_t token) -> std::string
{
  if (!file || file != from || !file->tokens || token >= file->tokens->size())
    return placeOf(file, token);
  // (In a compile server marked as the other form is: a kept message's place moves with its line. Until 2026-12-14 it was the
  // bare text, so a kept instance's error said the line its candidate had before lines were added above it, `(line 3)` where a
  // build from scratch said `(line 8)`: the edit fuzzer, seed 111.)
  size_t offset = std::min<size_t>((*file->tokens)[token].offset, file->text.size());
  return sourceLine(file->path, size_t(1 + std::count(file->text.begin(), file->text.begin() + offset, '\n')));
}

auto GlobalScope::Impl::spelledTokens(const ParsedFile* file, uint32_t first, uint32_t last) -> std::string
{
  if (!file || !file->tokens || first > last || last >= file->tokens->size())
    return {};
  const Token& a = (*file->tokens)[first];
  const Token& b = (*file->tokens)[last];
  size_t end = std::min<size_t>(size_t(b.offset) + b.length, file->text.size());
  return a.offset < end ? std::string(file->text.substr(a.offset, end - a.offset)) : std::string();
}

auto GlobalScope::Impl::declaratorEnd(const ParsedFile* file, uint32_t name, uint32_t* overrideToken) -> uint32_t
{
  if (overrideToken)
    *overrideToken = UINT32_MAX;
  if (!file || !file->tokens || name >= file->tokens->size())
    return name;
  const std::vector<Token>& tokens = *file->tokens;
  int depth = 0;
  uint32_t last = name;
  for (uint32_t i = name; i < tokens.size() && i < name + 4096; ++i)
  {
    const Token& t = tokens[i];
    if (t.is(P::LParen) || t.is(P::LBracket))
      ++depth;
    else if (t.is(P::RParen) || t.is(P::RBracket))
      --depth;
    else if (depth == 0 && i > name && (t.is(P::LBrace) || t.is(P::Semi) || t.is(P::Assign) || t.is(P::RBrace)))
      break;
    if (overrideToken && depth == 0 && t.getKind() == TokenKind::Identifier && file->text.substr(t.offset, t.length) == "override")
      *overrideToken = i;
    last = i;
  }
  return last;
}

std::string CheckerError::text() const { return placeOf(this->file, this->token) + ": error: " + this->message; }

bool CheckerError::missesName() const
{
  // (private to other code, design.md 15: until 2026-12-22 `void reset(State& state) { state.x = 0; }` of another file's
  // private State was two errors, the second "'x' of ? is no data member")
  const std::string_view said = std::string_view(this->message).substr(0, this->message.find(" (in "));
  auto holds = [&](std::string_view text) { return said.find(text) != std::string_view::npos; };
  return !this->follows && (this->alone || said.ends_with("' is not declared") || holds("' is private to ") || holds(" has no member '") ||
                            holds("' names no class, enumeration or namespace") || holds("' does not exist ") || holds(", not a type") ||
                            holds(", not a value") || holds("([temp.arg.type] 1)") || holds(", a constant parameter, is ") ||
                            holds(" names no function: ") || holds(", and nothing here gives the type that chooses ") ||
                            holds(" is ambiguous: both bases ") || holds(" is ambiguous: two bases ") || holds("' is ambiguous: the one declared at ") ||
                            said.starts_with("`this` in ") || holds(", and this call gives it none") || said.starts_with("there is no ") ||
                            said.starts_with("a function cannot return ") || said.starts_with("new makes no object of "));
}

auto GlobalScope::Impl::reportCheckerError(const ParsedFile* file, uint32_t token, const std::string& message, bool unused, bool follows) -> void
{
  reportCheckerError(CheckerError{file, token, message, unused, false, follows || message.find("<unknown>") != std::string::npos});
}

auto GlobalScope::Impl::initializerChecked() -> const InstanceRecord*
{
  const Walker* w = usesCollector ? nullptr : walkOnStack;
  while (w && w->probing)
    w = w->outerOnStack;
  return w ? w->initializerOf : nullptr;
}

auto GlobalScope::Impl::reportCheckerError(const CheckerError& error) -> void
{
  if (walksNoElement)
    return;
  const InstanceRecord* initializer = initializerChecked();
  std::lock_guard lock(checkerErrorsMutex);
  if (initializer)
  {
    instanceInitializerErrors[initializer].push_back(error);
    return;
  }
  // (one that a unit has reported needs no reporter without a unit, the code generator's evaluation of a constant whose kept answer has
  // it: an edit that corrects it takes it back with its units, and nothing ever took back what no unit reported. Until 2026-12-23 such
  // an error stayed until the next build from scratch; the same spec)
  if (checkedInstance && !reportingUnit)
    classInstanceErrors[checkedInstance].push_back(error);
  else if (std::vector<const void*>& units = checkerErrorSet[error];
           std::find(units.begin(), units.end(), reportingUnit) == units.end() && (reportingUnit || units.empty()))
    units.push_back(reportingUnit);
  if (usesCollector) // (a cached answer's computation: its later askers report it too, replayUses)
    collect({USE_ReportedError, &*reportedErrors.insert(error).first});
}

auto GlobalScope::Impl::checkerErrorBetween(const ParsedFile* file, uint32_t from, uint32_t to) -> bool
{
  std::lock_guard lock(checkerErrorsMutex);
  return errorBetween(file, from, to);
}

auto GlobalScope::Impl::errorBetween(const ParsedFile* file, uint32_t from, uint32_t to) -> bool
{
  return anyCheckerError([&](const CheckerError& e) { return e.file == file && e.token >= from && e.token <= to && !e.codegenSays; });
}

auto GlobalScope::Impl::errorsOfInstance(const FunctionDecl* f, const LambdaExpr* lambda) const -> ErrorLists
{
  ErrorLists lists;
  if (f)
    for (const auto* table : {&instanceNameErrors, &instanceAssertErrors})
      if (auto it = table->find(f); it != table->end())
        lists.push_back(&it->second);
  if (lambda)
    if (auto it = instanceLambdaErrors.find(lambda); it != instanceLambdaErrors.end())
      lists.push_back(&it->second);
  return lists;
}

auto GlobalScope::Impl::errorOn(const ParsedFile* file, Node* n, const ErrorLists& instances, const std::function<bool(const CheckerError&)>& counts) -> bool
{
  if (!n)
    return false;
  std::vector<std::pair<const ParsedFile*, Node*>> texts{{file, n}};
  std::unordered_set<const Decl*> seen;
  // What tells the value of a name: its declaration's initializer, a constexpr function's body, the types a class's size is made of. Until
  // 2026-12-24 a constant's value alone: with `struct Data { Mter meter; };`, Meter mistyped, and `constexpr i32 SIZE = i32(sizeof(Data));`
  // each `Box<SIZE>` was an error too, "the argument for N of Box is a constant the compiler could not evaluate", and so was each
  // static_assert that calls a function with a mistyped name (language/undeclared_type_gives_no_error_that_only_follows_from_it).
  auto follow = [&](const Decl* named)
  {
    if (!named || !seen.insert(named).second)
      return;
    const ParsedFile* in = named->file;
    auto text = [&](Node* part)
    {
      if (part)
        texts.push_back({in, part});
    };
    for (Decl* p : named->templateParams)
      text(static_cast<TemplateParamDecl*>(p)->defaultArg);
    switch (named->kind)
    {
      case NodeKind::VariableDecl:
        text(static_cast<const VariableDecl*>(named)->type);
        if ((named->flags & (DF_Constexpr | DF_Const)) || astMentionsAuto(static_cast<const VariableDecl*>(named)->type)) // (its type is its value's)
          text(static_cast<const VariableDecl*>(named)->init);
        break;
      case NodeKind::ParamDecl: text(static_cast<const ParamDecl*>(named)->type); break;
      case NodeKind::EnumeratorDecl: // (one without a value of its own has the one's before it and 1)
        if (named->parent && named->parent->kind == NodeKind::EnumDecl)
          for (Decl* e : static_cast<const EnumDecl*>(named->parent)->enumerators)
            text(static_cast<EnumeratorDecl*>(e)->value);
        break;
      case NodeKind::UsingAliasDecl: text(static_cast<const UsingAliasDecl*>(named)->type); break;
      case NodeKind::FunctionDecl:
        text(static_cast<const FunctionDecl*>(named)->returnType);
        if ((named->flags & DF_Constexpr) || astMentionsAuto(static_cast<const FunctionDecl*>(named)->returnType)) // (its type is its body's)
          text(static_cast<const FunctionDecl*>(named)->body);
        break;
      case NodeKind::ClassDecl:
      {
        std::vector<const ClassDecl*> classes{static_cast<const ClassDecl*>(named)};
        for (size_t i = 0; i < classes.size(); ++i)
        {
          for (const ClassDecl::Base& b : classes[i]->bases)
            text(b.type);
          text(classes[i]->alignment);
          for (Decl* m : classes[i]->members)
            if (m->kind == NodeKind::VariableDecl && !(m->flags & DF_Static))
            {
              text(static_cast<VariableDecl*>(m)->type);
              text(static_cast<VariableDecl*>(m)->bitfield);
              text(static_cast<VariableDecl*>(m)->alignment);
            }
            else if (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.empty())
              classes.push_back(static_cast<ClassDecl*>(m)); // (an anonymous union's members are its class's)
        }
        break;
      }
      default: break;
    }
  };
  // (all their places first, then one look at the errors: a program being converted has thousands of both)
  std::unordered_map<const ParsedFile*, std::vector<std::pair<uint32_t, uint32_t>>> places;
  for (size_t i = 0; i < texts.size() && i < 1000; ++i)
  {
    const auto [in, text] = texts[i];
    uint32_t first = text->token, last = text->token;
    forEachNode(text, [&](Node* part)
    {
      first = std::min(first, part->token);
      last = std::max(last, part->token);
      follow(part->kind == NodeKind::NameExpr     ? static_cast<NameExpr*>(part)->resolved
             : part->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(part)->resolved
             : part->kind == NodeKind::NamedType  ? static_cast<NamedType*>(part)->resolved
                                                  : nullptr);
    });
    places[in].push_back({first, last});
  }
  auto here = [&](const CheckerError& e)
  {
    auto of = places.find(e.file);
    return of != places.end() &&
           std::any_of(of->second.begin(), of->second.end(), [&](const auto& place) { return e.token >= place.first && e.token <= place.second; }) &&
           (!counts || counts(e));
  };
  return std::any_of(checkerErrorSet.begin(), checkerErrorSet.end(), [&](const auto& entry) { return here(entry.first); }) ||
         std::any_of(instances.begin(), instances.end(), [&](const auto* errors) { return std::any_of(errors->begin(), errors->end(), here); });
}

auto GlobalScope::Impl::reportCheckerWarning(const ParsedFile* file, uint32_t token, const std::string& message) -> void
{
  const InstanceRecord* initializer = initializerChecked();
  std::lock_guard lock(checkerErrorsMutex);
  if (initializer)
  {
    instanceInitializerWarnings[initializer].push_back(CheckerError{file, token, message});
    return;
  }
  std::vector<const void*>& units = checkerWarningSet[CheckerError{file, token, message}];
  if (std::find(units.begin(), units.end(), reportingUnit) == units.end())
    units.push_back(reportingUnit);
}

auto GlobalScope::Impl::forgetErrorsOf(const std::unordered_set<const void*>& units) -> void
{
  if (units.empty())
    return;
  std::lock_guard lock(checkerErrorsMutex);
  for (auto it = checkerWarningSet.begin(); it != checkerWarningSet.end();)
  {
    std::erase_if(it->second, [&](const void* u) { return u && units.count(u); });
    if (it->second.empty())
      it = checkerWarningSet.erase(it);
    else
      ++it;
  }
  for (auto it = checkerErrorSet.begin(); it != checkerErrorSet.end();)
  {
    std::erase_if(it->second, [&](const void* u) { return u && units.count(u); });
    if (it->second.empty())
      it = checkerErrorSet.erase(it);
    else
      ++it;
  }
  std::erase_if(layoutAsserts, [&](const LayoutAssert& a) { return a.unit && units.count(a.unit); });
  for (ConstRuns::Shard& shard : constRuns.shards)
  {
    std::lock_guard shardLock(shard.mutex);
    for (auto it = shard.plain.begin(); it != shard.plain.end();)
    {
      std::erase_if(it->second, [&](const void* u) { return u && units.count(u); });
      it = it->second.empty() ? shard.plain.erase(it) : std::next(it);
    }
  }
  constRuns.changed();
  constCountedStale = true;
}

auto GlobalScope::Impl::forgetUnitsOf(const Decl* d) -> void
{
  std::unordered_set<const void*> units;
  std::unique_ptr<Dependencies> walk; // (freed once its errors are forgotten: they name it; kept when the index of instances'
                                      // askers may hold it, InstanceAskers, no root then)
  {
    uintptr_t key = reinterpret_cast<uintptr_t>(d) + UNIT_Walk;
    DeclDependencyShard& shard = declDependencies[(key >> 6) % std::size(declDependencies)];
    std::lock_guard lock(shard.mutex);
    if (auto it = shard.map.find(key); it != shard.map.end())
    {
      walk = std::move(it->second);
      shard.map.erase(it);
      if (auto byFile = shard.byFile.find(d->file); byFile != shard.byFile.end())
        std::erase(byFile->second, key);
    }
  }
  if (walk)
  {
    std::lock_guard l(walk->mutex);
    walk->putBackRewrites(); // (a walk of the declaration again finds it as written: Walker::noteRewrite)
    units.insert(walk.get());
    walk->root = false;
  }
  if (Dependencies* type = d->typeDependencies.load(std::memory_order_acquire))
    units.insert(type);
  forgetErrorsOf(units);
  forgetElementErrors({d});
  {
    FieldNamesShard& shard = fieldNamesShard(d); // (what its walk named of the private fields: --unused-field-checks)
    std::lock_guard lock(shard.mutex);
    if (shard.map.erase(d))
      fieldNamesChanged = true;
  }
  if (walk && askers)
  {
    std::lock_guard lock(liveMutex);
    forgottenUnits.push_back(std::move(walk));
  }
}

auto GlobalScope::Impl::asksForCallsType(Node* condition, const std::unordered_set<Decl*>& inner, int depth) -> bool
{
  bool asks = false;
  auto ask = [&](Node* n) { asks = asks || (n && depth < 16 && asksForCallsType(n, inner, depth + 1)); };
  forEachNode(condition, [&](Node* n)
  {
    Decl* const d = n->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(n)->resolved : n->kind == NodeKind::NamedType ? static_cast<NamedType*>(n)->resolved : nullptr;
    if (asks || !d)
      return;
    if (d->kind == NodeKind::UsingAliasDecl) // `using Z = decltype(z);`
      ask(static_cast<UsingAliasDecl*>(d)->type);
    else if (!inner.count(d))
      return;
    else if (d->kind == NodeKind::TemplateParamDecl)
      asks = true;
    else if (d->kind == NodeKind::ParamDecl)
      ask(static_cast<ParamDecl*>(d)->type);
    else if (d->kind == NodeKind::VariableDecl) // (a constant's value, and what an `auto` is deduced from)
    {
      auto* v = static_cast<VariableDecl*>(d);
      ask(v->type);
      if ((v->flags & DF_Constexpr) || (v->type && (v->type->kind == NodeKind::ConstType || astMentionsAuto(v->type))))
        ask(v->init);
    }
  });
  return asks;
}

auto GlobalScope::Impl::lambdaNames(Node* n, std::unordered_set<Decl*>& inner, std::vector<Decl*>& used, bool& usesThis, std::unordered_map<Decl*, const Ty*>* useTypes, int depth,
                                     bool keptBranches, std::vector<GlobalScope::BindingUse>* bindingUses, bool everyElement) -> void
{
  if (!n || depth > 96)
    return;
  // A variable of a function (a parameter, a local of automatic storage): what a lambda captures. Not a type that a
  // `typedef` declares, which is a VariableDecl too (`typedef Pair<f64, i32> Edge;` and `Edge(length, i)` in the lambda).
  auto functionLocal = [](const Decl* d) {
    return d && (d->kind == NodeKind::ParamDecl ||
                 (d->kind == NodeKind::VariableDecl && !(d->flags & (DF_Static | DF_Typedef)) && d->parent && d->parent->kind == NodeKind::FunctionDecl));
  };
  auto visit = [&](Node* c) { lambdaNames(c, inner, used, usesThis, useTypes, depth + 1, keptBranches, bindingUses, everyElement); };
  // An expansion's pattern, a loop's body: code that is typed for one element after another, and names what any of them does.
  auto visitForElements = [&](Node* c) { lambdaNames(c, inner, used, usesThis, useTypes, depth + 1, keptBranches, bindingUses, true); };
  // Which of two an `if constexpr` or a `when` was decided to be, 1 true, 2 false, 3 one for an element and the other for another.
  // (what was decided last is the last element's. Until 2026-12-29 `[&] { for constexpr (typename T : types<f64, i8>) { if constexpr
  // (sizeof(T) > 2) use(a); } }` did not capture a, "used outside its function".)
  auto taken = [&](int8_t known, uint8_t seen) { return everyElement && seen ? seen : uint8_t(known ? 1 : 2); };
  // Whether the pattern of an expansion or a fold, or the body of a `for constexpr`, names nothing: it is instantiated for no element.
  // (Until 2026-12-29 `[=] { use((a + args)...); }` held a copy of a where args has none, an error where a cannot be copied.)
  auto forNone = [&](bool noElement, uint8_t hadElements) { return keptBranches && noElement && !(everyElement && hadElements); };
  auto visitExprs = [&](Span<Expr*> es) { for (Expr* e : es) visit(e); };
  // One that the body names, by symbol, of type where it does.
  auto named = [&](Decl* d, uint32_t symbol, const Ty* type)
  {
    if (inner.count(d))
      return;
    if (std::find(used.begin(), used.end(), d) == used.end())
    {
      used.push_back(d);
      if (useTypes)
        (*useTypes)[d] = type;
    }
    // A structured binding (its hidden object has no name of its own: every name of it is a binding's): which one, for a
    // capture of it alone.
    if (bindingUses && d->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(d)->structuredBindings.empty() && symbol != UINT32_MAX &&
        std::none_of(bindingUses->begin(), bindingUses->end(), [&](const GlobalScope::BindingUse& b) { return b.object == d && b.name == symbol; }))
      bindingUses->push_back({d, symbol, type});
  };
  // A variable declared in the body is no capture, nor are a tuple-like binding's hidden `auto&& a =
  // get<i>(e)`, which the bindings' names name (Walker::tupleBindings) and no statement lists.
  auto declared = [&](Decl* d)
  {
    inner.insert(d);
    if (d->kind == NodeKind::VariableDecl)
      for (Expr* b : static_cast<VariableDecl*>(d)->structuredBindings)
        if (Decl* own = b && b->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(b)->resolved : nullptr;
            own && own->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(own)->tupleBinding)
          inner.insert(own);
  };
  switch (n->kind)
  {
    case NodeKind::NameExpr:
    {
      Decl* d = static_cast<NameExpr*>(n)->resolved;
      if (!d)
        break;
      if (const QualifiedName& name = static_cast<NameExpr*>(n)->name; functionLocal(d))
        named(d, name.empty() ? UINT32_MAX : name.last().symbol, static_cast<NameExpr*>(n)->ty);
      else if ((d->kind == NodeKind::VariableDecl || d->kind == NodeKind::FunctionDecl) && owningClassOf(d) && !(d->flags & (DF_Static | DF_Typedef)))
        usesThis = true; // a member named without `this->`
      break;
    }
    case NodeKind::VariableDecl: // a condition that declares (`if (auto* p = f())`)
      declared(static_cast<Decl*>(n));
      visit(static_cast<VariableDecl*>(n)->init);
      break;
    case NodeKind::DeclStmt:
      for (Decl* d : static_cast<DeclStmt*>(n)->decls)
        if (d->kind == NodeKind::VariableDecl && !(keptBranches && d->whenKnown >= 0 && taken(d->whenKnown, d->whenSeen) == 2)) // (a `when` its instance decided false names nothing)
        {
          declared(d);
          visit(static_cast<VariableDecl*>(d)->init);
        }
      break;
    case NodeKind::ThisExpr: usesThis = true; break;
    case NodeKind::CallExpr: visit(static_cast<CallExpr*>(n)->callee); visitExprs(static_cast<CallExpr*>(n)->args); break;
    case NodeKind::IndexExpr: visit(static_cast<IndexExpr*>(n)->base); visitExprs(static_cast<IndexExpr*>(n)->args); break;
    case NodeKind::MemberExpr: visit(static_cast<MemberExpr*>(n)->base); visit(static_cast<MemberExpr*>(n)->dynamicMember); break;
    case NodeKind::UnaryExpr:
    {
      // (`&Holder::count`, a pointer to the member, names no object)
      auto* u = static_cast<UnaryExpr*>(n);
      if (expansionPattern(u) != u)
        visitForElements(forNone(u->ty && u->ty->kind == TyKind::Pack && u->ty->args.empty(), u->hadElements) ? nullptr : u->operand);
      else if (!(!u->isKeyword && P(u->op) == P::Amp && u->operand && u->operand->kind == NodeKind::NameExpr && u->ty && types.stripRef(u->ty)->kind == TyKind::MemberPointer))
        visit(u->operand);
      break;
    }
    case NodeKind::BinaryExpr: visit(static_cast<BinaryExpr*>(n)->lhs); visit(static_cast<BinaryExpr*>(n)->rhs); break;
    case NodeKind::ConditionalExpr:
      visit(static_cast<ConditionalExpr*>(n)->cond);
      visit(static_cast<ConditionalExpr*>(n)->then);
      visit(static_cast<ConditionalExpr*>(n)->else_);
      break;
    case NodeKind::CastExpr: visit(static_cast<CastExpr*>(n)->operand); break;
    case NodeKind::NamedCastExpr: visit(static_cast<NamedCastExpr*>(n)->operand); break;
    case NodeKind::FunctionalCastExpr: visitExprs(static_cast<FunctionalCastExpr*>(n)->args); break;
    case NodeKind::SizeofExpr: visit(static_cast<SizeofExpr*>(n)->operand); break;
    case NodeKind::NewExpr: visitExprs(static_cast<NewExpr*>(n)->placement); visitExprs(static_cast<NewExpr*>(n)->args); break;
    case NodeKind::DeleteExpr: visit(static_cast<DeleteExpr*>(n)->operand); break;
    case NodeKind::BraceInitExpr: visitExprs(static_cast<BraceInitExpr*>(n)->args); break;
    case NodeKind::ThrowExpr: visit(static_cast<ThrowExpr*>(n)->operand); break;
    case NodeKind::ParenExpr: visit(static_cast<ParenExpr*>(n)->inner); break;
    case NodeKind::FoldExpr: // (`(show(ts), ...)`)
    {
      auto* f = static_cast<FoldExpr*>(n);
      visitForElements(forNone(f->noElement == 1, f->hadElements) ? nullptr : f->lhs);
      visitForElements(forNone(f->noElement == 2, f->hadElements) ? nullptr : f->rhs);
      break;
    }
    case NodeKind::NameofExpr: visit(static_cast<NameofExpr*>(n)->operand); break;
    case NodeKind::NoexceptExpr: break; // (its operand is not evaluated)
    case NodeKind::LambdaExpr:
    {
      auto* l = static_cast<LambdaExpr*>(n);
      // (one of a pattern whose elements each have a copy of its code, takeElementCopy: its own is the last one's)
      if (const LambdaExpr::ElementCopy* copy = everyElement && l->elementCopies ? l->elementCopies->next.load(std::memory_order_acquire) : nullptr)
      {
        for (; copy; copy = copy->next.load(std::memory_order_acquire))
          visit(copy->lambda);
        break;
      }
      for (const LambdaCapture& c : l->captures)
      {
        visit(c.init);
        if (c.decl)
          inner.insert(c.decl);
      }
      inner.insert(l->templateParams.begin(), l->templateParams.end());
      for (Decl* p : l->params)
        inner.insert(p);
      visit(l->body);
      // (what it captures and its body does not name, a `[guard]` kept alive, is named by its capture; until 2026-12-23 a
      // lambda around it did not capture that)
      for (const LambdaCapture& c : l->captures)
        if (c.isThis)
          usesThis = true;
        else if (!c.decl && functionLocal(c.variable))
          named(c.variable, c.symbol, nullptr);
      break;
    }
    case NodeKind::BlockStmt: for (Stmt* s : static_cast<BlockStmt*>(n)->stmts) visit(s); break;
    case NodeKind::ExprStmt: visit(static_cast<ExprStmt*>(n)->expr); break;
    case NodeKind::IfStmt:
    {
      auto* i = static_cast<IfStmt*>(n);
      visit(i->init);
      if (i->ifConsteval)
      {
        visit(i->ifConsteval == 1 ? i->else_ : i->then); // `if consteval`: the program's branch alone
        break;
      }
      if (keptBranches && i->isConstexpr && i->constexprKnown >= 0 && !asksForCallsType(i->cond, inner))
      {
        // An instance's `if constexpr`: only the branch it keeps, as C++ captures what the
        // instantiated body uses (FluidBox::findOtherUndergroundEnd<BlueprintSurface>'s lambda
        // names `surface` only in the branch it discards, where nothing types it).
        const uint8_t branches = taken(i->constexprKnown, i->constexprSeen);
        visit(branches & 1 ? i->then : nullptr);
        visit(branches & 2 ? i->else_ : nullptr);
        break;
      }
      visit(i->cond);
      visit(i->then);
      visit(i->else_);
      break;
    }
    case NodeKind::ForStmt:
      visit(static_cast<ForStmt*>(n)->init);
      visit(static_cast<ForStmt*>(n)->cond);
      visit(static_cast<ForStmt*>(n)->step);
      visit(static_cast<ForStmt*>(n)->body);
      break;
    case NodeKind::RangeForStmt:
      visit(static_cast<RangeForStmt*>(n)->range);
      if (Decl* v = static_cast<RangeForStmt*>(n)->var)
        declared(v);
      visit(static_cast<RangeForStmt*>(n)->body);
      break;
    case NodeKind::ForConstexprStmt:
    {
      auto* f = static_cast<ForConstexprStmt*>(n);
      for (Stmt* each : f->elementBodies)
        visitForElements(each);
      if (f->elementBodies.empty())
        visitForElements(forNone(f->noElement, f->hadElements) ? nullptr : f->body);
      break;
    }
    case NodeKind::WhileStmt: visit(static_cast<WhileStmt*>(n)->cond); visit(static_cast<WhileStmt*>(n)->body); break;
    case NodeKind::DoStmt: visit(static_cast<DoStmt*>(n)->body); visit(static_cast<DoStmt*>(n)->cond); break;
    case NodeKind::SwitchStmt:
      visit(static_cast<SwitchStmt*>(n)->init);
      visit(static_cast<SwitchStmt*>(n)->cond);
      visit(static_cast<SwitchStmt*>(n)->body);
      break;
    case NodeKind::CaseStmt:
      visit(static_cast<CaseStmt*>(n)->value);
      visit(static_cast<CaseStmt*>(n)->rangeEnd);
      for (Expr* v : static_cast<CaseStmt*>(n)->moreValues)
        visit(v);
      break;
    case NodeKind::ReturnStmt: visit(static_cast<ReturnStmt*>(n)->value); break;
    case NodeKind::AssertStmt: visit(static_cast<AssertStmt*>(n)->cond); break;
    case NodeKind::AsmStmt: // (what its operands write and read)
      for (Span<AsmStmt::Operand> operands : {static_cast<AsmStmt*>(n)->outputs, static_cast<AsmStmt*>(n)->inputs})
        for (const AsmStmt::Operand& o : operands)
          visit(o.expr);
      break;
    case NodeKind::TryStmt:
    {
      auto* t = static_cast<TryStmt*>(n);
      visit(t->body);
      for (const TryStmt::Handler& h : t->handlers)
      {
        if (h.param)
          inner.insert(h.param);
        visit(h.body);
      }
      break;
    }
    default: break;
  }
}

auto GlobalScope::Impl::namesOfLambda(LambdaExpr* l, bool everyBranch) -> GlobalScope::LambdaNames
{
  GlobalScope::LambdaNames names;
  std::unordered_set<Decl*> inner(l->templateParams.begin(), l->templateParams.end());
  for (Decl* p : l->params)
    inner.insert(p);
  for (const LambdaCapture& cap : l->captures)
    if (cap.decl)
      inner.insert(cap.decl);
  lambdaNames(l->body, inner, names.used, names.usesThis, &names.useTypes, 0, !everyBranch, &names.bindingUses);
  return names;
}

auto GlobalScope::Impl::closureNames(LambdaExpr* l, const Ty* closure) -> GlobalScope::LambdaNames
{
  {
    std::lock_guard lock(closuresOfElementsMutex);
    if (auto it = closuresOfElements.find(types.unqualified(closure)); it != closuresOfElements.end())
      return it->second;
  }
  return namesOfLambda(l);
}

auto GlobalScope::Impl::lambdaCaptured(LambdaExpr* l, uint32_t symbol, const std::vector<Decl*>& used) -> Decl*
{
  auto localNamed = [](Decl* d, uint32_t s) {
    if (d && d->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(d)->name.empty())
      return static_cast<VariableDecl*>(d)->name.last().symbol == s;
    return d && d->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(d)->name == s;
  };
  auto bindsName = [](Decl* d, uint32_t s) {
    if (!d || d->kind != NodeKind::VariableDecl)
      return false;
    for (Node* b : static_cast<VariableDecl*>(d)->structuredBindings)
      if (b && b->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(b)->name.empty() && static_cast<NameExpr*>(b)->name.last().symbol == s)
        return true;
    return false;
  };
  for (Decl* u : used)
    if (localNamed(u, symbol) || bindsName(u, symbol))
      return u;
  for (const LambdaCapture& c : l->captures) // (one the body does not use, `[guard]` kept alive)
    if (c.symbol == symbol && !c.decl && !c.isThis)
      return c.variable;
  return nullptr;
}

auto GlobalScope::Impl::capturedType(Decl* d, Expr* init, const GlobalScope::LambdaNames& names, const LambdaExpr* l, const Ty* lambdaTy) -> const Ty*
{
  // (A type with a part that is not known is no answer while another may be had: `Sum sums[3]` of an instance's copy, whose
  // `using Sum = Kind::Sum;` leads to a constant of the instance's arguments, `sizeof(value) == 4`, is an array of an unknown
  // type where it is asked without them. Until 2026-12-24 it was taken: "codegen does not support sizeof <unknown> yet" in a
  // debug build with debug information, Blender's calculate_average_color, and `[sums] { return sums[0]; }` returned void.)
  auto plain = [&](const Ty* x) { return x && x->isKnown() && !types.isDependent(x) && !mentionsUnknown(x); };
  auto exact = [&](const Ty* x) { return plain(x) && !containsAuto(x); };
  const Ty* own = d->cachedType.load(std::memory_order_acquire); // (as an instance's walk typed its own copy of the local)
  if (!exact(own))
    own = declaredTypeOf(d, nullptr, 0);
  if (std::optional<CapturedAs> noted = lambdaTy ? notedCapture(lambdaTy, d) : std::nullopt; noted && noted->type)
    return noted->type;
  if (auto it = names.held.find(d); it != names.held.end())
    return it->second; // (as the element the closure is of has it)
  if (exact(own))
    return types.stripRef(own);
  if (init && plain(init->ty))
    return types.decay(types.stripRef(init->ty)); // `[x = expr]`: as auto deduces it
  auto named = names.useTypes.find(d);
  const Ty* use = named != names.useTypes.end() && plain(named->second) ? types.stripRef(named->second) : nullptr;
  if (use && !isConstObject(use))
    return use;
  if (use && d->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(d)->type &&
      static_cast<VariableDecl*>(d)->type->kind == NodeKind::AutoType && !(d->flags & DF_Constexpr))
    return types.unqualified(use); // (`auto` is never const itself)
  // A local of a template's instance whose type names the template's parameters: its type in that instance. (The body may
  // not use it there: `[owner]` named only in an `if constexpr` branch the instance discards.)
  const Ty* declared = nullptr;
  if (std::optional<Subst> s = lambdaTy ? lambdaInstanceSubst(lambdaTy) : std::nullopt)
    declared = declaredTypeOf(d, &*s, 0);
  if (!exact(declared))
    if (const Subst* s = l->closure ? instanceSubstOf(l->closure) : nullptr)
      declared = declaredTypeOf(d, s, 0);
  if (exact(declared) || use)
    return exact(declared) ? types.stripRef(declared) : use;
  // (a pointer to a class that the program only names, `struct Opaque* handle`)
  return own && own->isKnown() && !types.isDependent(own) && !containsAuto(own) ? types.stripRef(own) : nullptr;
}

auto GlobalScope::Impl::initializedPack(const VariableDecl* v, const Ty* initializer) -> const Ty*
{
  const Ty* pack = initializer ? types.unqualified(types.stripRef(initializer)) : nullptr;
  if (!pack || pack->kind != TyKind::Pack)
    return nullptr;
  const bool byRef = v->type && v->type->kind == NodeKind::LRefType;
  std::vector<const Ty*> elements;
  for (const Ty* element : pack->args)
    elements.push_back(byRef ? types.stripRef(element) : types.decay(element));
  return types.pack(Span<const Ty*>{elements.data(), uint32_t(elements.size())});
}

auto GlobalScope::Impl::capturedPack(Decl* d, const GlobalScope::LambdaNames& names, const LambdaExpr* l) -> const Ty*
{
  const Ty* pack = nullptr;
  if (d->kind == NodeKind::VariableDecl)
  {
    auto* v = static_cast<VariableDecl*>(d);
    auto noted = names.held.find(d);
    pack = noted != names.held.end() ? noted->second : initializedPack(v, v->init->ty);
    if (!pack)
      pack = initializedPack(v, declaredTypeOf(d, nullptr, 0));
  }
  else if (const Subst* s = l->closure ? instanceSubstOf(l->closure) : nullptr)
    pack = declaredTypeOf(d, s, 0);
  return pack && pack->kind == TyKind::Pack && !types.isDependent(pack) ? pack : nullptr;
}

auto GlobalScope::Impl::capturedBindingType(const VariableDecl* object, uint32_t name, const Ty* use, const Ty* lambdaTy) -> const Ty*
{
  if (std::optional<CapturedAs> noted = notedCapture(lambdaTy, object, name); noted && noted->type)
    return noted->type;
  auto plain = [&](const Ty* x) { return x && x->isKnown() && !types.isDependent(x) ? types.stripRef(x) : nullptr; };
  use = plain(use);
  if (use && !isConstObject(use))
    return use;
  const Ty* declared = nullptr;
  for (const Expr* b : object->structuredBindings)
    if (b && b->kind == NodeKind::NameExpr && !static_cast<const NameExpr*>(b)->name.empty() && static_cast<const NameExpr*>(b)->name.last().symbol == name)
      declared = plain(b->ty);
  if (!use && !declared) // (named in a branch alone that the walk of this code left out: what the object's class says)
    declared = plain(bindingType(object, name, object->cachedType.load(std::memory_order_acquire), nullptr));
  return declared && (!use || unqualifiedDeep(declared) == unqualifiedDeep(use)) ? declared : use;
}

auto GlobalScope::Impl::closureValueParts(const Ty* lambdaTy) -> std::optional<std::vector<GlobalScope::ClosurePart>>
{
  std::optional<std::vector<ClosureSlot>> slots = closureSlots(lambdaTy);
  if (!slots)
    return std::nullopt;
  std::vector<GlobalScope::ClosurePart> out;
  for (const ClosureSlot& s : *slots)
    if (!s.byRef)
      out.push_back({s.type, s.init});
  return out;
}

auto GlobalScope::Impl::closureSlots(const Ty* lambdaTy) -> std::optional<std::vector<ClosureSlot>>
{
  std::optional<std::vector<ClosureSlot>> slots = slotsOfClosure(lambdaTy);
  if (recordingDependencies && lambdaTy)
    if (const LambdaExpr* l = lambdaOf(types.unqualified(lambdaTy)); l && (l->defaultCapture || !l->captures.empty()))
      tellSlots(types.unqualified(lambdaTy), slotsTold(slots));
  return slots;
}

auto GlobalScope::Impl::slotsTold(const std::optional<std::vector<ClosureSlot>>& slots) -> std::vector<const void*>
{
  std::vector<const void*> told;
  if (slots)
  {
    told.push_back(reinterpret_cast<const void*>(uintptr_t(1))); // (known, as no list with nothing in it is)
    for (const ClosureSlot& s : *slots)
      told.push_back(s.byRef ? nullptr : s.type);
  }
  return told;
}

auto GlobalScope::Impl::slotsOfClosure(const Ty* lambdaTy) -> std::optional<std::vector<ClosureSlot>>
{
  LambdaExpr* l = lambdaTy ? lambdaOf(types.unqualified(lambdaTy)) : nullptr;
  if (!l)
    return std::nullopt;
  std::vector<ClosureSlot> out;
  if (l->captures.empty() && !l->defaultCapture)
    return out;
  // The slots and their types as the code generator's capture list makes them (Codegen/Lambdas.cpp,
  // captureList and captureType), which its layout of the closure checks against this.
  const GlobalScope::LambdaNames names = closureNames(l, lambdaTy);
  bool known = true;
  std::vector<std::pair<Decl*, uint32_t>> bindingsTaken;
  std::vector<Decl*> variablesTaken;
  auto bindingObject = [](Decl* d) { return d && d->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(d)->structuredBindings.empty(); };
  auto binding = [&](Decl* d, uint32_t name, bool byRef)
  {
    if (std::find(bindingsTaken.begin(), bindingsTaken.end(), std::make_pair(d, name)) != bindingsTaken.end())
      return;
    bindingsTaken.push_back({d, name});
    if (byRef)
    {
      out.push_back({nullptr, nullptr, true});
      return;
    }
    const Ty* use = nullptr;
    for (const GlobalScope::BindingUse& b : names.bindingUses)
      if (!use && b.object == d && b.name == name && b.type && b.type->isKnown())
        use = b.type;
    const Ty* held = capturedBindingType(static_cast<VariableDecl*>(d), name, use, lambdaTy);
    if (!held)
    {
      known = false;
      return;
    }
    out.push_back({held, nullptr, false});
  };
  // element: a capture of a parameter pack without `...` (`[&args] { ... }...`), the one element the closure is made for
  // (the lambda type's, TypeTable::lambda), as captureList holds it.
  auto variable = [&](Decl* d, Expr* init, bool byRef, bool element = false)
  {
    if (!d)
    {
      known = false;
      return;
    }
    if (!init && isParameterPack(d))
    {
      // A parameter pack of the function around, or one that a lambda around holds by an initializer (`[...w = v]`): a slot per element.
      const Ty* pack = capturedPack(d, names, l);
      const Ty* closure = types.unqualified(lambdaTy);
      if (!pack || (element && (closure->count == 0 || closure->count > pack->args.size())))
      {
        known = false;
        return;
      }
      if (element)
      {
        out.push_back({byRef ? nullptr : types.stripRef(pack->args[closure->count - 1]), nullptr, byRef});
        return;
      }
      for (const Ty* each : pack->args)
        out.push_back({byRef ? nullptr : types.stripRef(each), nullptr, byRef});
      return;
    }
    if (byRef)
    {
      out.push_back({nullptr, init, true});
      return;
    }
    const Ty* held = capturedType(d, init, names, l, lambdaTy);
    if (!held)
    {
      known = false;
      return;
    }
    out.push_back({held, init, false});
  };
  bool thisCaptured = false;
  for (const LambdaCapture& cap : l->captures)
  {
    if (cap.init)
    {
      if (!cap.decl)
        return std::nullopt;
      if (cap.isPack)
      {
        // `[...w = v * 2]`: a slot per element of the pack the pattern expands to.
        const Ty* pack = capturedPack(cap.decl, names, l);
        if (!pack)
          return std::nullopt;
        for (const Ty* element : pack->args)
          out.push_back({cap.byRef ? nullptr : types.decay(element), static_cast<UnaryExpr*>(cap.init)->operand, cap.byRef});
        continue;
      }
      variable(cap.decl, cap.init, cap.byRef);
      continue;
    }
    if (cap.isThis)
    {
      thisCaptured = true; // a pointer, the last slot
      continue;
    }
    Decl* d = lambdaCaptured(l, cap.symbol, names.used);
    if (bindingObject(d))
    {
      binding(d, cap.symbol, cap.byRef);
      continue;
    }
    if (std::find(variablesTaken.begin(), variablesTaken.end(), d) != variablesTaken.end())
      continue;
    variablesTaken.push_back(d);
    variable(d, nullptr, cap.byRef, !cap.expandsPack);
  }
  if (l->defaultCapture != 0)
  {
    for (Decl* d : names.used)
    {
      if (bindingObject(d))
      {
        for (const GlobalScope::BindingUse& b : names.bindingUses)
          if (b.object == d)
            binding(d, b.name, l->defaultCapture == 2);
        continue;
      }
      if (std::find(variablesTaken.begin(), variablesTaken.end(), d) != variablesTaken.end())
        continue;
      variablesTaken.push_back(d);
      // (in an expansion's pattern a pack named nowhere in an expansion of the lambda's own is the closure's element, captureList)
      if (types.unqualified(lambdaTy)->count > 0 && isParameterPack(d))
        if (PackNames written = packNamesIn(l, d); written.alone > 0 && written.all == written.alone)
        {
          variable(d, nullptr, l->defaultCapture == 2, true);
          continue;
        }
      variable(d, nullptr, l->defaultCapture == 2);
    }
    thisCaptured = thisCaptured || names.usesThis;
  }
  if (thisCaptured)
    out.push_back({nullptr, nullptr, true});
  if (!known)
    return std::nullopt;
  return out;
}

auto GlobalScope::Impl::closureWithCaptures(const Ty* t) -> const Ty*
{
  const Ty* u = t ? types.unqualified(t) : nullptr;
  while (u && u->kind == TyKind::Array)
    u = types.unqualified(u->inner);
  LambdaExpr* l = u ? lambdaOf(u) : nullptr;
  return l && (!l->captures.empty() || l->defaultCapture) ? u : nullptr;
}
