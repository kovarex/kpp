// GlobalScope::Impl, templates: class arguments, substitutions, declared types, deduction (its declarations in Instantiation.hpp, part of
// GlobalScopeImpl.hpp): a translation unit of its own since 2026-11-05 (resolver.cpp split, stage 2), moved without a change.
#include "GlobalScopeImpl.hpp"

auto GlobalScope::Impl::enclosingClassDecl(Scope* s) -> Decl*
{
  for (; s; s = s->parent)
    if (s->kind == ScopeKind::Class || s->kind == ScopeKind::Enum)
      return s->owner;
  return nullptr;
}

auto GlobalScope::Impl::enumeratorCount(Decl* e, bool recorded) -> size_t
{
  size_t n = 0;
  for (Decl* d : recorded ? enumeratorsRead(static_cast<EnumDecl*>(e)) : static_cast<EnumDecl*>(e)->enumerators)
    n += d->kind == NodeKind::EnumeratorDecl;
  return n;
}

auto GlobalScope::Impl::effectiveParams(Decl* cls) -> Span<Decl*> { return instanceParamsOf(cls); }

auto GlobalScope::Impl::templateDefaultHolder(Decl* def, size_t i) -> Decl*
{
  if (!def || i >= def->templateParams.size())
    return nullptr;
  if (static_cast<TemplateParamDecl*>(def->templateParams[i])->defaultArg)
    return def;
  if (def->kind != NodeKind::ClassDecl || static_cast<ClassDecl*>(def)->name.parts.size() != 1)
    return nullptr;
  Decl* holder = nullptr;
  forEachDeclarationOf(def, static_cast<ClassDecl*>(def)->name.last().symbol, [&](Decl* d)
  {
    if (!holder && d && d != def && d->kind == NodeKind::ClassDecl && !(d->flags & DF_Specialization) &&
        d->templateParams.size() == def->templateParams.size() && static_cast<TemplateParamDecl*>(d->templateParams[i])->defaultArg)
      holder = d;
  });
  return holder;
}

auto GlobalScope::Impl::enclosingParamCount(Decl* cls) -> size_t
{
  if (!cls || cls->kind != NodeKind::ClassDecl || static_cast<ClassDecl*>(cls)->instanceParams.empty())
    return 0;
  return static_cast<ClassDecl*>(cls)->instanceParams.size() - cls->templateParams.size();
}

auto GlobalScope::Impl::enclosingArgCount(Decl* cls) -> size_t
{
  for (Decl* d = cls; d; d = d->parent)
  {
    if (d->kind != NodeKind::ClassDecl && d->kind != NodeKind::EnumDecl)
      break;
    if (d->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(d)->instanceParams.empty())
      return enclosingParamCount(d);
    if (!d->templateParams.empty())
      return 0;
  }
  return 0;
}

auto GlobalScope::Impl::classParamsOf(const Decl* d) -> Span<Decl*>
{
  Decl* cls = d && d->parent && d->parent->kind == NodeKind::ClassDecl ? d->parent : nullptr;
  return cls && !static_cast<ClassDecl*>(cls)->isClosure ? effectiveParams(cls) : Span<Decl*>{};
}

auto GlobalScope::Impl::withPacksWhole(const TypeContext& ctx, Subst& storage, const Span<Decl*>* own) -> const Subst*
{
  auto element = [&](const Subst::Pair& q) { return q.pack && (!own || std::find(own->begin(), own->end(), q.param) != own->end()); };
  if (!ctx.subst || std::none_of(ctx.subst->pairs.begin(), ctx.subst->pairs.end(), element))
    return ctx.subst;
  storage = *ctx.subst;
  for (Subst::Pair& q : storage.pairs)
    if (element(q))
      q = {q.param, q.pack};
  return &storage;
}

auto GlobalScope::Impl::expansionContext(const TypeContext& ctx, Subst& storage) -> TypeContext
{
  TypeContext whole = ctx;
  whole.subst = withPacksWhole(ctx, storage);
  whole.elementPacks = nullptr;
  whole.openElement = false;
  return whole;
}

auto GlobalScope::Impl::argumentPerParameter(Decl* d) -> bool
{
  Span<Decl*> params = effectiveParams(d);
  for (size_t i = std::min(enclosingArgCount(d), params.size()); i + 1 < params.size(); ++i)
    if (params[i]->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(params[i])->isPack)
      return true;
  for (Decl* c = params.empty() ? nullptr : d; c && (c->kind == NodeKind::ClassDecl || c->kind == NodeKind::EnumDecl); c = c->parent)
    if (!c->templateParams.empty()) // (the one whose parameters they are)
      return c->kind == NodeKind::ClassDecl && (c->flags & DF_Specialization);
  return false;
}

auto GlobalScope::Impl::enclosingInstance(const Ty* t, int depth) -> const Ty*
{
  Decl* around = t->decl->parent;
  if (t->args.empty())
    return types.classType(around, {});
  const Subst arguments = argumentsOf(t);
  return substitute(selfType(around), arguments, depth);
}

auto GlobalScope::Impl::primaryInstance(const Ty* t, int depth) -> const Ty*
{
  auto* c = t->kind == TyKind::Class && t->decl && t->decl->kind == NodeKind::ClassDecl && (t->decl->flags & DF_Specialization) ? static_cast<ClassDecl*>(t->decl) : nullptr;
  if (!c || c->name.empty())
    return t;
  Lookup l;
  if (lookupAtDeclaration(c, c->name.last().symbol, l, 0) && l.overloads) // (beyond a file's private names too)
    if (Decl* primary = primaryOf(*l.overloads); primary && primary != c)
      if (std::optional<std::vector<const Ty*>> args = primaryArgumentsOf(t, primary, depth))
        return types.classType(primary, Span<const Ty*>{args->data(), uint32_t(args->size())});
  return t;
}

auto GlobalScope::Impl::ownArguments(const Ty* t, int depth) -> std::vector<const Ty*>
{
  std::vector<const Ty*> out;
  t = primaryInstance(t, depth);
  if (t->decl->templateParams.empty())
    return out;
  for (size_t i = enclosingArgCount(t->decl); i < t->args.size(); ++i)
    if (!spliceIfPack(t->args[i], out))
      out.push_back(t->args[i]);
  return out;
}

auto GlobalScope::Impl::isTemplateItself(const Ty* t) -> bool
{
  return t->kind == TyKind::Class && t->decl && !t->decl->templateParams.empty() && t->args.size() == enclosingParamCount(t->decl);
}

auto GlobalScope::Impl::enumTypeIn(Decl* e, const Subst* subst) -> const Ty*
{
  Span<Decl*> params = effectiveParams(e);
  if (params.empty())
    return types.enumType(e);
  std::vector<const Ty*> args;
  const size_t first = argumentPerParameter(e) ? params.size() : enclosingArgCount(e);
  for (size_t i = 0; i < params.size(); ++i)
  {
    const Ty* a = subst ? subst->find(params[i]) : nullptr;
    if (a && a->kind == TyKind::Pack && i >= first)
      args.insert(args.end(), a->args.begin(), a->args.end()); // a pack's elements, as a class's arguments
    else
      args.push_back(a ? a : types.param(params[i]));
  }
  return types.enumType(e, Span<const Ty*>{args.data(), uint32_t(args.size())});
}

// Until 2026-12-22 an enumerator had its enumeration's type there too: with `constexpr Bits operator|(Bits a, i32 b)` anywhere in
// the program, `enum Bits { First = 1, Both = First | 2 };` took it, silently, as `size(First)` took a size(Bits) and
// `sizeof(First)` the enumeration's size, and in an enum class `Two = size(One)` found no function that takes one. And each
// `1 << First` asked every operator<< of the program for the enumeration, whose own values its answers wait for: "this constant
// in the type of operator<< cannot be evaluated", 4 errors of Unreal's BlankProgram.
auto GlobalScope::Impl::typeAmongItsOwn(Decl* d, const TypeContext& ctx, const Subst* named, int depth) -> const Ty*
{
  if (!ctx.locals || !ctx.locals->enumeratorValuesOf || !d || d->kind != NodeKind::EnumeratorDecl || !d->parent ||
      d->parent->kind != NodeKind::EnumDecl || d->parent->ownScope != ctx.locals->enumeratorValuesOf)
    return nullptr;
  auto* e = static_cast<EnumDecl*>(d->parent);
  if (!e->file || !e->file->tokens)
    return nullptr; // (an imported one: its values are numbers)
  // (another instance's, `enum { value = N * Factorial<N - 1>::value };`: its enumeration is complete)
  Subst whole;
  const Span<Decl*> params = effectiveParams(e);
  const Ty* enumeration = enumTypeIn(e, named);
  if (enumeration != enumTypeIn(e, withPacksWhole(ctx, whole, &params)))
    return nullptr;
  if (e->underlying)
    return declaredUnderlying(enumeration, named);
  if (e->isClass)
    return types.intType(32);
  EnumeratorDecl* written = nullptr; // the one whose value d's is, or counts on from
  int64_t after = 0;                 // how far
  for (Decl* m : enumeratorsRead(e))
  {
    if (m->kind != NodeKind::EnumeratorDecl)
      continue;
    ++after;
    if (static_cast<EnumeratorDecl*>(m)->value)
    {
      written = static_cast<EnumeratorDecl*>(m);
      after = 0;
    }
    if (m == d)
      break;
  }
  if (!written)
    return types.intType(32);
  // The value as a walk of its own typed it, kept (constWalkedCopy). Of one not before the code that names it, `X = K, K = 3`,
  // a copy for this question alone: the thread that types K's kept one may be waiting for that of X, which this one types.
  LocalStack own(e);
  own.enumeratorValuesOf = e->ownScope;
  TypeContext at = enumeratorsContext(e, own);
  pushEnumeratorsBefore(e, written, own);
  at.subst = named;
  const Decl* code = ctx.locals->code;
  const bool later = code && code->kind == NodeKind::EnumeratorDecl && code->parent == e && written->token >= code->token;
  Expr* value = nullptr;
  const Ty* typed = nullptr;
  if (later)
    typed = typeOfSignatureExpression(written->value, at, &value);
  else if (value = constWalkedCopy(written, written->value, e->file, at.scope, e, named); value != written->value)
    typed = value->ty;
  const Ty* type = typed ? types.unqualified(types.stripRef(typed)) : nullptr;
  if (type && type->kind == TyKind::Enum) // (`Last = Other::Blue`: that enumeration's underlying type, int where it tells none)
  {
    EnumeratorsFound found;
    const Ty* underlying = declaredUnderlying(type, nullptr, &found);
    type = underlying ? underlying : found.notKnown ? nullptr : types.intType(32);
  }
  if (!type || !type->isKnown())
    return types.unknown(); // (a cycle, `X = K, K = X`, or arguments that are not known)
  if (after == 0 || !value || !(type->kind == TyKind::Int || type->kind == TyKind::Char || type->kind == TyKind::Bool) || type->bits >= 64)
    return type;
  // Past what the written one's type holds: the next wider. (Its value asks for the names in it, whose types ask for the values
  // they count on from: each once while the outermost question is answered.)
  struct Asked
  {
    std::map<std::pair<const Decl*, const Ty*>, const Ty*> types;
    int levels = 0;
  };
  static thread_local Asked asked;
  struct Level
  {
    Level() { ++asked.levels; }
    ~Level()
    {
      if (--asked.levels == 0)
        asked.types.clear();
    }
  } level;
  if (auto known = asked.types.find({d, enumeration}); known != asked.types.end())
    return known->second;
  std::string saved = constWhy(), shown;
  std::optional<ConstValue> v = constValue(value, at, depth + 1);
  constWhy() = saved;
  if (v && v->kind == ConstValue::Kind::Int && !constantFitsType(ConstValue::integer(v->i + after, types.intType(64)), type, shown))
    type = types.intType(type->bits < 16 ? 16 : type->bits < 32 ? 32 : 64, type->isUnsigned || type->kind == TyKind::Bool);
  asked.types[{d, enumeration}] = type;
  return type;
}

auto GlobalScope::Impl::tagTypeOf(ClassDecl* u, const Ty* of) -> const Ty*
{
  Subst s = of ? substFor(types.unqualified(types.stripRef(of))) : Subst{};
  return enumTypeIn(u->tagEnum, s.empty() ? nullptr : &s);
}

auto GlobalScope::Impl::selfType(Decl* d) -> const Ty*
{
  if (d->kind == NodeKind::EnumDecl)
    return enumTypeIn(d, nullptr);
  std::vector<const Ty*> args;
  for (Decl* p : effectiveParams(d))
    args.push_back(types.param(p));
  return types.classType(d, Span<const Ty*>{args.data(), uint32_t(args.size())});
}

auto GlobalScope::Impl::thisTypeOf(const Ty* objectType) -> const Ty*
{
  const Ty* t = types.unqualified(types.stripRef(objectType));
  return t->kind == TyKind::Enum ? types.lref(t) : types.pointer(t);
}

auto GlobalScope::Impl::thisOf(const FunctionDecl* f, const Ty* object) -> const Ty*
{
  if (!object || (f->flags & (DF_Static | DF_Friend)))
    return nullptr;
  if (!(f->flags & (DF_Const | DF_Volatile)))
    return object;
  const Ty* self = types.qualified(object->inner, object->inner->isConst || (f->flags & DF_Const), object->inner->isVolatile || (f->flags & DF_Volatile));
  return object->kind == TyKind::LRef ? types.lref(self) : types.pointer(self); // (`const Kind& this` in an enumeration's)
}

auto GlobalScope::Impl::substFor(const Ty* classTy) -> Subst
{
  if (classTy)
    lookInto(classTy); // (a declaration in it is read with them)
  return argumentsOf(classTy);
}

auto GlobalScope::Impl::argumentsOf(const Ty* classTy) -> Subst
{
  Subst s;
  // (An enum of a class template's instance has the instance's arguments: `Flag<A>::Enum::True`.)
  if (!classTy || !classTy->decl || (classTy->kind != TyKind::Class && classTy->kind != TyKind::Enum))
    return s;
  Span<Decl*> params = effectiveParams(classTy->decl);
  // (none in the instance whose pack, its one parameter, is empty: until 2026-12-22 an `enum class Kind : typename
  // Wide<(sizeof...(Ts) > 1)>::Type` of Holder<> had the size of an int, silently)
  if (classTy->kind == TyKind::Enum && classTy->args.empty() &&
      (params.size() != 1 || params[0]->kind != NodeKind::TemplateParamDecl || !static_cast<TemplateParamDecl*>(params[0])->isPack))
    return s;
  // The arguments of the class template around a member class template's instance: one for each of its parameters, a
  // pack's a Pack (enclosingArgCount). Until 2026-12-02 its pack took the instance's own arguments too where the
  // instance had more than one (Outer<i8, i16>::Inner<i32, i64>, `sizeof...(Us)` codegen's "not a parameter pack").
  size_t first = std::min({enclosingArgCount(classTy->decl), params.size(), classTy->args.size()});
  for (size_t i = 0; i < first; ++i)
    s.pairs.push_back({params[i], classTy->args[i]});
  for (size_t i = first; i < params.size() && i < classTy->args.size(); ++i)
  {
    if (params[i]->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(params[i])->isPack)
    {
      // A pack before another parameter (a partial specialization's `template<u32... Indices, typename... Types>
      // struct Base<Seq<Indices...>, Types...>`, Unreal's TTupleBase): the pack its match deduced for it, an
      // argument per parameter (it took every argument, the two packs as one, and Types none).
      if (i + 1 < params.size() && classTy->args.size() == params.size() && classTy->args[i] && classTy->args[i]->kind == TyKind::Pack)
      {
        s.pairs.push_back({params[i], classTy->args[i]});
        continue;
      }
      // `template<typename R, typename... Args>`: the pack takes the rest of the arguments.
      std::vector<const Ty*> rest(classTy->args.begin() + i, classTy->args.end());
      if (rest.size() == 1 && rest[0]->kind == TyKind::Pack)
        s.pairs.push_back({params[i], rest[0]});
      else
        s.pairs.push_back({params[i], types.pack(Span<const Ty*>{rest.data(), uint32_t(rest.size())})});
      break;
    }
    s.pairs.push_back({params[i], classTy->args[i]});
  }
  if (!params.empty() && classTy->args.size() == params.size() - 1)
  {
    Decl* lastParam = params[params.size() - 1];
    if (lastParam->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(lastParam)->isPack)
      s.pairs.push_back({lastParam, types.pack({})}); // `Function<void()>`: an empty pack
  }
  if (instanceSubstOf(classTy->decl))
    return withInstanceSubst(classTy->decl, &s); // a class of an instance's body: that instance's arguments too
  return s;
}

auto GlobalScope::Impl::instantiatedBy(ExplicitInstantiationDecl* d, const TypeContext& ctx) -> ExplicitInstantiation
{
  ExplicitInstantiation out{d, nullptr};
  if (!d->type)
    return out;
  // (a static data member's class is what its name is qualified by)
  NamedType qualifier{};
  if (d->variable)
  {
    qualifier.kind = NodeKind::NamedType;
    qualifier.token = d->variable->token;
    qualifier.name = static_cast<NameExpr*>(d->variable)->name;
    qualifier.name.parts.count -= 1;
    Decl* member = static_cast<NameExpr*>(d->variable)->resolved;
    if (!member || member->kind != NodeKind::VariableDecl || !(member->flags & DF_Static) || !owningClassOf(member))
      return out;
    out.member = static_cast<VariableDecl*>(member);
  }
  const Ty* t = convertType(d->variable ? &qualifier : d->type, ctx, 0);
  t = t ? types.unqualified(t) : nullptr;
  if (!t || t->kind != TyKind::Class || !t->decl || types.isDependent(t))
    return out;
  if (TypeTable::ofInstance(t))
    out.cls = t;
  else
    out.specialized = !d->variable && (t->decl->flags & DF_Specialization);
  return out;
}

auto GlobalScope::Impl::foundInjectedClass(const Lookup& l) -> bool
{
  if (l.found == Found::No || !l.decl || l.decl->kind != NodeKind::ClassDecl || l.injectedAlso || l.twiceIn)
    return false;
  return l.injectedOf || (l.found == Found::Member && l.foundIn && l.foundIn->owner == l.decl && !effectiveParams(l.decl).empty());
}

auto GlobalScope::Impl::injectedClassIn(const Ty* of, const Lookup& l, int depth) -> const Ty*
{
  Scope* cls = foundInjectedClass(l) && depth <= maxNestedLevels ? classScopeOf(of) : nullptr;
  return cls ? instantiationOfBase(types.unqualified(types.stripRef(of)), cls, l.injectedOf ? l.injectedOf : l.foundIn, depth + 1) : nullptr;
}

auto GlobalScope::Impl::ofTwoBases(const Ty* t, const NamePart& part, const Lookup& l, int depth, bool bare) -> bool
{
  if (!l.ambiguousIn && (!l.twiceIn || !l.twiceOf || !l.twiceOf->owner))
    return false;
  t = types.unqualified(types.stripRef(t));
  Scope* const cls = classScopeOf(t);
  if (!cls || types.isDependent(t) || depth > maxNestedLevels)
    return false;
  if (!l.ambiguousIn) // (one instance that two bases reach is one class; none is of an enumeration that `using enum` names)
  {
    std::vector<const Ty*> instances;
    if (const Ty* derived = instantiationOfBase(t, cls, l.twiceIn, depth + 1))
      instantiationsOfBase(derived, l.twiceIn, l.twiceOf->owner, depth + 1, instances);
    std::erase_if(instances, [&](const Ty* in) { return classScopeOf(in) != l.twiceOf; }); // (a specialization's members are its own)
    if (instances.size() == 1)
      return false;
  }
  const BaseQuestion question = memberOfBases(part.symbol);
  const std::vector<const Ty*> bases = bare ? basesOfBareNames(t, cls, depth + 1, question) : directBaseInstances(t, cls, depth + 1, question);
  const auto isUsing = [](const Decl* d) { return d && d->kind == NodeKind::UsingNameDecl; };
  const auto mayBeType = [&](const Decl* d) { return isUsing(d) || (d && namesScope(d) && d->templateParams.empty()); };
  const auto oneType = [&]
  {
    const Ty* one = nullptr;
    for (const Ty* base : bases)
    {
      const Lookup in = base && base->kind == TyKind::Class ? instanceMember(base, part.symbol, depth + 1, part.qualifies) : Lookup{};
      if (in.found == Found::No || !in.decl)
        continue;
      const Ty* const named = mayBeType(in.decl) ? typeFoundIn(types.unqualified(base), part.symbol, in, depth + 1) : nullptr;
      if (!named || !named->isKnown() || (one && one != named))
        return false;
      one = named;
    }
    return one != nullptr;
  };
  if (mayBeType(l.decl) && (!l.ambiguousWith || mayBeType(l.ambiguousWith)) && oneType())
    return false;
  // (one static function or constant: two bases name it by their using-declarations, or one declares it and the other names it)
  return part.qualifies || !(l.twiceIn || isUsing(l.decl) || isUsing(l.ambiguousWith)) || !nameOneMember(bases, part.symbol);
}

auto GlobalScope::Impl::namesTwo(const Lookup& l, const NamePart& part, const Ty* of, const TypeContext& ctx, int depth) -> bool
{
  if (!l.ambiguousIn && !l.twiceIn)
    return l.ambiguousWith != nullptr;
  // (the injected class name of two bases that are instances of one template is, with arguments, the template: [temp.local] 4)
  if (!l.ambiguousIn && part.hasTemplateArgs && l.decl && l.foundIn && l.foundIn->owner == l.decl)
    return false;
  if (of)
    return ofTwoBases(of, part, l, depth + 1);
  Scope* const in = l.ambiguousIn ? l.ambiguousIn : l.twiceIn;
  for (Scope* s = ctx.scope; s; s = s->parent)
    if (s->kind == ScopeKind::Class && s->owner && s->owner->kind == NodeKind::ClassDecl)
    {
      Subst whole;
      const Subst* const args = withPacksWhole(ctx, whole);
      const Ty* const self = args ? substitute(selfType(s->owner), *args, depth + 1) : selfType(s->owner);
      if (self && self->kind == TyKind::Class && !types.isDependent(self) && instantiationOfBase(self, s, in, depth + 1))
        return ofTwoBases(self, part, l, depth + 1, true);
    }
  return false;
}

auto GlobalScope::Impl::memberTypeOf(const Ty* t, uint32_t symbol, int depth, bool orTemplate) -> const Ty*
{
  Scope* inside = classScopeOf(t);
  if (!inside || depth > maxNestedLevels)
    return nullptr;
  Lookup inner;
  lookupMember(inside, symbol, inner, depth + 1); // (`T::KeyType`: T's member, never its template's parameter KeyType)
  lookupThroughBaseInstances(t, symbol, inner, depth + 1); // (in the specialisation a base instance is)
  if (inner.found != Found::No && inner.decl)
    return typeFoundIn(t, symbol, inner, depth, orTemplate);
  if (types.isDependent(t) || inside->baseTypes.empty() || !inside->owner)
    return nullptr;
  Subst own = substFor(t);
  LocalStack params = baseClauseLocals(inside);
  ParsedFile* file = inside->owner->file;
  TypeContext ctx{inside->parent, &params, own.pairs.empty() ? nullptr : &own, file ? file->tokens : nullptr, file ? file->text : std::string_view()};
  std::optional<ClassBases> bases;
  for (uint32_t i = 0; i < inside->baseTypes.size(); ++i)
  {
    Type* b = inside->baseTypes[i];
    Type* named = b->kind == NodeKind::PackType ? static_cast<PackType*>(b)->pattern : b; // (a pack of bases: its pattern, `Ts` of `Ts...`)
    bool parameter = named->kind == NodeKind::NamedType && static_cast<NamedType*>(named)->name.parts.size() == 1 &&
                     !static_cast<NamedType*>(named)->name.parts[0].hasTemplateArgs;
    // `struct Const : Conditional<isIntegral<T>, Value<T>, T>`: a type trait, the class it picks
    // for these arguments (the lookup above searched the trait's own scope).
    bool trait = named->kind == NodeKind::NamedType && typeTraitPart(static_cast<NamedType*>(named)->name, ctx.scope, ctx.locals, depth + 1);
    if (!parameter && !trait)
      continue; // a written class's members were found by the lookup above
    if (!bases)
      bases = classBases(t, inside, depth + 1, memberOfBases(symbol));
    for (const ClassBase& base : bases->list)
      if (base.written == i && base.type && base.type->kind == TyKind::Class)
        if (const Ty* r = memberTypeOf(base.type, symbol, depth + 1, orTemplate))
          return r;
  }
  return nullptr;
}

auto GlobalScope::Impl::typeFoundIn(const Ty* t, uint32_t symbol, const Lookup& l, int depth, bool orTemplate) -> const Ty*
{
  if (const Ty* base = injectedClassIn(t, l, depth + 1))
    return base;
  NamePart part{};
  part.symbol = symbol;
  if (ofTwoBases(t, part, l, depth + 1))
    return types.refused();
  if ((l.decl->kind == NodeKind::ClassDecl || l.decl->kind == NodeKind::UsingAliasDecl) && !l.decl->templateParams.empty())
    return orTemplate ? memberTemplateIn(t, symbol, depth) : types.refused();
  const Subst own = memberSubst(t, l.foundIn, depth + 1); // a member of a base: that base's arguments
  const TypeContext inside{classScopeOf(t), nullptr, &own};
  return typeOfTypeDecl(l.decl, l, part, inside, depth + 1);
}

auto GlobalScope::Impl::typeNamedInClass(const Ty* t, const NamePart& part, const TypeContext& writtenIn, int depth) -> const Ty*
{
  Scope* inside = classScopeOf(t);
  if (!inside || part.symbol == UINT32_MAX || depth > maxNestedLevels)
    return nullptr;
  const auto* own = t->decl->kind == NodeKind::ClassDecl ? static_cast<const ClassDecl*>(t->decl) : nullptr;
  if (own && !part.hasTemplateArgs && !own->name.empty() && own->name.last().symbol == part.symbol)
    return t; // (its injected name; a specialization's scope holds none of its own)
  Lookup l = instanceMember(t, part.symbol, depth);
  if (part.qualifies && foundNoScope(l)) // (a variable or a function of the name hides none before a `::`, [basic.lookup.qual] 1)
    if (const Lookup scopes = instanceMember(t, part.symbol, depth, true); scopes.found != Found::No)
      l = scopes;
  if (l.found == Found::No || !l.decl)
    return part.hasTemplateArgs ? nullptr : memberTypeOf(t, part.symbol, depth + 1, !writtenIn.ofPart);
  const bool type = l.decl->kind == NodeKind::ClassDecl || l.decl->kind == NodeKind::EnumDecl || l.decl->kind == NodeKind::UsingAliasDecl ||
                    (l.decl->kind == NodeKind::VariableDecl && (l.decl->flags & DF_Typedef)) ||
                    (l.decl->kind == NodeKind::UsingNameDecl && part.hasTemplateArgs); // (`using Base<T>::With;`)
  if (!type || (part.hasTemplateArgs && l.decl->kind != NodeKind::UsingNameDecl && l.decl->templateParams.empty() && !(l.decl->flags & DF_Specialization)))
    return nullptr; // (`T::template With<i8>` of a T whose With is no template)
  if (const Ty* base = part.hasTemplateArgs ? nullptr : injectedClassIn(t, l, depth + 1))
    return base;
  if (ofTwoBases(t, part, l, depth + 1))
    return types.refused();
  Subst under = memberSubst(t, l.foundIn, depth + 1);
  NamePart named{};
  named.symbol = part.symbol;
  named.templateArgs = part.templateArgs;
  named.hasTemplateArgs = part.hasTemplateArgs;
  if (writtenIn.ofPart && namesTemplateAlone(l.decl, l, part, writtenIn.scope))
    return types.refused();
  TypeContext within{inside, nullptr, &under};
  TemplateUse* const use = writtenIn.useOf(part);
  if (!use)
    return typeOfTypeDecl(l.decl, l, named, within, depth + 1, &writtenIn);
  const Restore asked(use->part, std::exchange(use->part, &named));
  within.templateUse = use;
  return typeOfTypeDecl(l.decl, l, named, within, depth + 1, &writtenIn);
}

auto GlobalScope::Impl::namesNoType(Type* t, const TypeContext& ctx) -> bool
{
  for (;;)
    if (t && t->kind == NodeKind::PointerType)
      t = static_cast<PointerType*>(t)->pointee;
    else if (t && t->kind == NodeKind::LRefType)
      t = static_cast<LRefType*>(t)->referenced;
    else if (t && t->kind == NodeKind::RRefType)
      t = static_cast<RRefType*>(t)->referenced;
    else if (t && t->kind == NodeKind::ConstType)
      t = static_cast<ConstType*>(t)->inner;
    else if (t && t->kind == NodeKind::ArrayType)
      t = static_cast<ArrayType*>(t)->element;
    else
      break;
  auto* named = t && t->kind == NodeKind::NamedType ? static_cast<NamedType*>(t) : nullptr;
  if (!named || named->name.empty())
    return false;
  const Lookup l = named->sizeofOperand ? Lookup{} : lookupTypeName(named, ctx, 0);
  if (l.found == Found::No && boolTraitPart(named->name, ctx.scope, ctx.locals, 0))
    return true; // (`Holder<i32(std::isSame<A, B>)>`)
  bool dependent = false;
  Decl* d = named->sizeofOperand ? sizeofOperandDecl(named, ctx, 0) // (a parameter of the function too: `sizeof(x[N])`)
            : l.ambiguousWith    ? nullptr
                                 : throughUsing(l.decl, 0, &dependent); // (`using Base::LIMIT;` of a class)
  std::vector<Entry> functions;
  if (dependent) // (`using T::quiet;` of an instance, `Num<Single<Plain>::quiet()>`: its arguments tell what that is)
  {
    const Ty* of = nullptr;
    d = usingDeclaredMember(named->name, l, ctx, 0, of).decl;
    if (!d) // (`using Ts::quiet...;`)
      d = namedThroughUsings(named->name, l, ctx, 0, functions).decl;
  }
  if (!d)
    return false;
  switch (d->kind)
  {
    case NodeKind::FunctionDecl:
    case NodeKind::ParamDecl:
    case NodeKind::EnumeratorDecl: return true;
    case NodeKind::VariableDecl: return !(d->flags & DF_Typedef);
    case NodeKind::TemplateParamDecl: return !static_cast<TemplateParamDecl*>(d)->isType;
    default: return false;
  }
}

// The parser read a template argument `f(a, b)` as a function type and as a call (FunctionType::asCall), not knowing what
// its names are, and templateArgument takes the call for a constant parameter. A name of the type reading that is no type (a
// function, a variable, an enumerator, a constant parameter: `Holder<std::size(values)>`, `At<Point(x)>`) leaves the call
// the one reading C++ has ([temp.arg] 2 prefers the type only where both are valid), so the walk takes it as the expression
// it is: its names resolved and typed, as the interpreter needs them to bind a reference parameter to a local array no
// constant expression reads. Until 2026-12-02 no walk took it: `std::Array<Height, std::size(curve_maps)>` of a function's
// local array was "a constant the compiler could not evaluate" (OpenTTD's tgp.cpp). A name this walk cannot say yet (one
// that depends on a parameter, one not declared) keeps the type's walk, as before.
auto GlobalScope::Impl::onlyCallReading(FunctionType* f, const TypeContext& ctx) -> bool
{
  if (namesNoType(f->result, ctx))
    return true;
  for (Decl* p : f->params)
    if (p && p->kind == NodeKind::ParamDecl && namesNoType(static_cast<ParamDecl*>(p)->type, ctx))
      return true;
  return false;
}

auto GlobalScope::Impl::expressionReading(Node* n, const TypeContext& ctx) -> Expr*
{
  if (auto* called = n && n->kind == NodeKind::FunctionType ? static_cast<FunctionType*>(n) : nullptr)
    return called->asCall && onlyCallReading(called, ctx) ? called->asCall : nullptr;
  auto* indexed = n && n->kind == NodeKind::ArrayType ? static_cast<ArrayType*>(n) : nullptr;
  return indexed && indexed->asIndex && namesNoType(indexed, ctx) ? indexed->asIndex : nullptr;
}

auto GlobalScope::Impl::openArgument(Node* a, const TypeContext& around, int depth) -> const Ty*
{
  TypeContext ctx = around;
  ctx.ofPart = false; // (the parameter that it meets, a template's perhaps, is not known)
  if (Expr* read = expressionReading(a, ctx))
    a = read;
  else if (auto* named = a && a->kind == NodeKind::NamedType ? static_cast<NamedType*>(a) : nullptr;
           named && !named->elaborated && !named->name.empty() && !named->name.last().hasTemplateArgs)
    if (const Lookup l = lookupTypeName(named, ctx, depth + 1); l.decl && !l.openPart)
    {
      if (foundInjectedClass(l) && !l.decl->templateParams.empty())
        return types.unknown();
      if (const Ty* brought = templateGiven(named->name, l, ctx, depth))
        return brought;
    }
  return templateArgument(a, nullptr, ctx, depth + 1);
}

auto GlobalScope::Impl::openMember(const Ty* of, const NamePart& part, const TypeContext& ctx, int depth) -> const Ty*
{
  if (!part.hasTemplateArgs)
    return types.dependentMember(of, part.symbol);
  std::vector<const Ty*> args;
  for (Node* a : part.templateArgs)
    if (const Ty* made = openArgument(a, ctx, depth); !spliceIfPack(made, args))
      args.push_back(made);
  return types.dependentMember(of, part.symbol, Span<const Ty*>{args.data(), uint32_t(args.size())});
}

auto GlobalScope::Impl::typeOrTemplateUnder(const Ty* open, const Subst& s, int depth) -> const Ty*
{
  if (open && open->isExpansion)
    return substituteExpansion(open, s, depth, true);
  const Ty* made = substitute(open, s, depth);
  if (!open || open->kind != TyKind::DependentMember || open->isDependentTrait() || open->isAppliedMember() || open->isMemberTemplate() || (made && made->isKnown()))
    return made;
  const Ty* of = substitute(open->inner, s, depth);
  const Ty* named = of && of->kind == TyKind::Class && !types.isDependent(of) ? memberTemplateOf(of, uint32_t(open->value), depth + 1) : nullptr;
  return named ? named : made;
}

auto GlobalScope::Impl::memberApplied(const Ty* in, uint32_t symbol, const std::vector<const Ty*>& args, int depth) -> const Ty*
{
  NamePart part{};
  part.symbol = symbol;
  part.hasTemplateArgs = true;
  TypeContext naming{nullptr, nullptr, nullptr};
  naming.given = &args;
  return typeNamedInClass(in, part, naming, depth + 1);
}

auto GlobalScope::Impl::memberTemplateIn(const Ty* in, uint32_t symbol, int depth) -> const Ty*
{
  Scope* inside = classScopeOf(in);
  if (!inside || depth > maxNestedLevels)
    return nullptr;
  const Lookup l = instanceMember(in, symbol, depth);
  if (l.found == Found::No || !l.decl)
    return nullptr;
  if (l.decl->kind == NodeKind::UsingNameDecl) // (`using Base<T>::With;`: the template of that class)
  {
    const Ty* at = l.foundIn && l.foundIn != inside ? instantiationOfBase(in, inside, l.foundIn, depth + 1) : in;
    const Ty* of = at ? usingQualifierOf(static_cast<UsingNameDecl*>(l.decl), at, l.foundIn ? l.foundIn : inside, depth + 1) : nullptr;
    return of && of != in ? memberTemplateOf(of, symbol, depth + 1) : nullptr;
  }
  if ((l.decl->kind != NodeKind::ClassDecl && l.decl->kind != NodeKind::UsingAliasDecl) || l.decl->templateParams.empty())
    return nullptr;
  if (NamePart part{.symbol = symbol}; ofTwoBases(in, part, l, depth + 1))
    return types.refused();
  const Subst own = memberSubst(in, l.foundIn, depth + 1);
  return templateUnder(definitionFound(l), &own);
}

auto GlobalScope::Impl::memberTemplateOf(const Ty* of, uint32_t symbol, int depth) -> const Ty*
{
  if (types.isDependent(of))
  {
    const Ty* open = types.memberTemplate(of, symbol);
    const Ty* made = settledMember(open, of, {}, depth);
    return made ? made : open;
  }
  const Ty* in = resolveSpecialization(of, depth + 1);
  return in && in->kind == TyKind::Class && in->decl ? memberTemplateIn(in, symbol, depth + 1) : nullptr;
}

auto GlobalScope::Impl::memberNamedBy(const Ty* open, const Ty* in, const std::vector<const Ty*>& args, int depth) -> const Ty*
{
  const uint32_t symbol = uint32_t(open->value);
  return open->isAppliedMember()    ? memberApplied(in, symbol, args, depth)
         : open->isMemberTemplate() ? memberTemplateIn(in, symbol, depth)
                                    : memberTypeOf(in, symbol, depth);
}

auto GlobalScope::Impl::openMemberIn(const Ty* open, const Ty* of, const std::vector<const Ty*>& args) -> const Ty*
{
  const uint32_t symbol = uint32_t(open->value);
  return open->isAppliedMember()    ? types.dependentMember(of, symbol, Span<const Ty*>{const_cast<const Ty**>(args.data()), uint32_t(args.size())})
         : open->isMemberTemplate() ? types.memberTemplate(of, symbol)
                                    : types.dependentMember(of, symbol);
}

auto GlobalScope::Impl::specializationMayStandFor(const Ty* t, int depth) -> bool
{
  return t->kind == TyKind::Class && t->decl && types.isDependent(t) && (t->decl->attributes & ATTR_Specialized) &&
         !(t->decl->flags & DF_Specialization) && t != selfType(t->decl) && !partialSpecializationSelf(t, depth + 1);
}

auto GlobalScope::Impl::memberVaries(const Ty* of, uint32_t symbol, int depth) -> bool
{
  if (!of || !types.isDependent(of) || depth > maxNestedLevels)
    return false;
  if (of->kind != TyKind::Class || !of->decl || specializationMayStandFor(of, depth))
    return true;
  Scope* in = classScopeOf(of);
  if (UsingNameDecl* u = in ? usingDeclarationOf(in, symbol) : nullptr)
  {
    const Ty* named = usingQualifierOf(u, of, in, depth + 1);
    return !named || memberVaries(named, symbol, depth + 1);
  }
  if (!in || in->find(symbol))
    return false;
  const std::vector<const Ty*> bases = directBaseInstances(of, in, depth + 1);
  return std::any_of(bases.begin(), bases.end(), [&](const Ty* base) { return memberVaries(base, symbol, depth + 1); });
}

auto GlobalScope::Impl::memberStep(const Ty* of, const NamePart& part, const TypeContext& ctx, int depth) -> const Ty*
{
  of = of ? types.unqualified(of) : nullptr;
  if (!of || !of->isKnown() || part.special != 0)
    return types.unknown();
  const Ty* made = nullptr;
  if (types.isDependent(of))
  {
    const Ty* open = openMember(of, part, ctx, depth);
    made = settledMember(open, of, std::vector<const Ty*>(open->args.begin(), open->args.end()), depth);
    return made ? made : open;
  }
  if (const Ty* in = of->kind == TyKind::Class ? resolveSpecialization(of, depth + 1) : nullptr; in && in->kind == TyKind::Class && in->decl)
    made = typeNamedInClass(in, part, ctx, depth + 1);
  return made ? made : types.unknown();
}

auto GlobalScope::Impl::namePrefixType(const NamedType* n, size_t count, const TypeContext& ctx, int depth) -> const Ty*
{
  NamedType prefix{};
  prefix.kind = NodeKind::NamedType;
  prefix.token = n->token;
  prefix.name = n->name;
  prefix.name.parts.count = uint32_t(count);
  const Ty* t = convertType(&prefix, ctx, depth + 1);
  return t ? types.unqualified(t) : nullptr;
}

auto GlobalScope::Impl::typeNamedAtDestructor(NamedType* name, const TypeContext& ctx, int depth) -> const Ty*
{
  const NamePart& first = name->name.parts[0];
  if (name->name.parts.size() == 1 && !typeTraitPart(name->name, ctx.scope, ctx.locals, depth) &&
      lookupTypeName(name, ctx, depth + 1).found == Found::No)
    return first.hasTemplateArgs ? nullptr : builtinByName(first.symbol);
  const Ty* t = convertType(name, ctx, depth + 1);
  const Ty* of = t;
  while (of && of->kind == TyKind::DependentMember)
    of = of->inner;
  bool undeclared = of && of->kind == TyKind::Class && of->decl && (of->decl->attributes & ATTR_Draft); // (convertType's class for a name nothing declares)
  return t && t->isKnown() && !undeclared ? t : nullptr;
}

auto GlobalScope::Impl::memberQualifier(NamedType* qualifier, const Ty* object, const TypeContext& ctx, int depth) -> const Ty*
{
  const Ty* t = object ? types.unqualified(types.stripRef(object)) : nullptr;
  if (t && t->kind == TyKind::Class && !qualifier->name.global && !qualifier->name.typeQualifier)
    for (const NamePart& part : qualifier->name.parts)
    {
      t = t && t->kind == TyKind::Class ? typeNamedInClass(t, part, ctx, depth + 1) : nullptr;
      t = t ? types.unqualified(types.stripRef(t)) : nullptr;
    }
  else
    t = nullptr;
  if (!t || !t->isKnown())
    t = typeNamedAtDestructor(qualifier, ctx, depth);
  return t ? types.unqualified(types.stripRef(t)) : nullptr;
}

auto GlobalScope::Impl::instantiationOfBase(const Ty* t, Scope* cls, Scope* in, int depth, bool unqualified) -> const Ty*
{
  if (cls == in)
    return t;
  if (!cls || depth > maxNestedLevels || cls->baseTypes.empty() || !cls->owner)
    return nullptr;
  auto within = [&](const std::vector<const Ty*>& bases) -> const Ty*
  {
    for (const Ty* bt : bases)
    {
      if (!bt || bt->kind != TyKind::Class || !bt->decl)
        continue;
      Scope* bs = bt->decl->ownScope;
      if (!bs)
      {
        Entry e{bt->decl, nullptr};
        bs = scopeOfEntry(e, 0);
      }
      if (const Ty* found = instantiationOfBase(bt, bs, in, depth + 1))
        return found;
    }
    return nullptr;
  };
  // (the kept bases: converted at each lookup, `Level<N> : Mix<typename Level<N - 1>::First, typename Level<N - 1>::Second>`
  // took twice as long for each N)
  const BaseQuestion question{BaseQuestion::Of::Scoped, 0, in};
  return within(unqualified ? basesOfBareNames(t, cls, depth + 1, question) : directBaseInstances(t, cls, depth + 1, question));
}

auto GlobalScope::Impl::basesOfBareNames(const Ty* t, Scope* cls, int depth, const BaseQuestion& question) -> std::vector<const Ty*>
{
  const LocalStack params = baseClauseLocals(cls);
  if (!holdsTemplateParams(params))
    return directBaseInstances(t, cls, depth, question);
  // (The clause in the template's own terms, read as any: `struct Own : Num<Own::f()>` in a class template, whose f names Num, had
  // no end)
  std::vector<uint8_t> searched(cls->baseTypes.size());
  for (const ClassBase& b : writtenBases(selfType(cls->owner), cls, depth, question).list)
    searched[b.written] = !isDependentBase(b.type, cls->baseTypes[b.written], cls->parent, params);
  std::vector<const Ty*> bases;
  for (const ClassBase& b : classBases(t, cls, depth, question).list)
    if (searched[b.written])
      bases.push_back(b.type);
  return bases;
}

auto GlobalScope::Impl::replaceableBySpecialisation(const Decl* d) -> bool
{
  for (; d && d->kind == NodeKind::ClassDecl; d = d->parent)
    if (d->attributes & ATTR_Specialized)
      return true;
  return false;
}

auto GlobalScope::Impl::replaceableBefore(Scope* cls, Scope* in, int depth) -> bool
{
  if (!cls || cls == in)
    return false;
  return anyBaseScope(cls, depth, [&](Scope* b) { return replaceableBySpecialisation(b->owner) && isBaseScope(in, b); }, true, {in});
}

auto GlobalScope::Impl::reachedAsFound(const Ty* t, Scope* cls, Scope* in, int depth) -> bool
{
  if (cls == in)
    return true;
  if (!cls || depth > maxNestedLevels || cls->baseTypes.empty() || !cls->owner)
    return false;
  ensureBases(cls, depth);
  for (const Ty* bt : directBaseInstances(t, cls, depth + 1, {BaseQuestion::Of::Scoped, 0, in}))
  {
    Scope* bs = bt && bt->kind == TyKind::Class && bt->decl ? classScopeOf(bt) : nullptr;
    if (bs && std::find(cls->baseScopes.begin(), cls->baseScopes.end(), bs) != cls->baseScopes.end() && reachedAsFound(bt, bs, in, depth + 1))
      return true;
  }
  return false;
}

auto GlobalScope::Impl::lookupThroughBaseInstances(const Ty* t, uint32_t symbol, Lookup& l, int depth, bool scopesOnly) -> void
{
  if (!t || t->kind != TyKind::Class || !t->decl || depth > maxNestedLevels || types.isDependent(t))
    return;
  Scope* cls = classScopeOf(t);
  if (!cls || cls->baseTypes.empty() || !cls->owner || l.found == Found::Dependent || l.absent)
    return; // (a false `when`'s name is no base's)
  if (l.found != Found::No && l.foundIn != cls && linkedInClause(types.unqualified(t), cls, l.foundIn))
    l = {};
  if (l.found != Found::No)
  {
    // Found in the class itself, in a base no specialisation can replace, or in the base t
    // derives from as found (reachedAsFound), with no base beside it that the static lookup does not know as t's (a parameter,
    // `struct P : A, T`, or one that a specialization may stand for): the static lookup is t's. A class nested in a template that has a
    // specialisation can be replaced too, with it: `SelectIfImpl<C>::template Apply<T1, T2>` is
    // the primary's Apply for one C and SelectIfImpl<false>'s for another (until 2026-12-02 the
    // primary's member was every instance's, silently: `SelectIfCond<false, i32, f64>::which` 1).
    // So is a class that the primary of such a template derives from, `template<typename C, typename D> struct Impl :
    // Own`: the member of a partial specialization that does not derive from Own, or whose own hides Own's (until
    // 2026-12-22 `Holder<i32>::value` with `template<typename C> struct Holder : Impl<C, bool>` was Own's, silently).
    Scope* const in = l.foundIn;
    if (!in || in == cls || in->kind != ScopeKind::Class || !in->owner)
      return;
    const auto asFound = [&](Scope* s) { return !replaceableBySpecialisation(s->owner) || reachedAsFound(t, cls, s, depth + 1); };
    if (!hasUnlinkedBase(cls, depth + 1, in, l.ambiguousIn) && asFound(in) && (!l.ambiguousIn || asFound(l.ambiguousIn)) &&
        !(l.twiceIn && replaceableBySpecialisation(in->owner))) // (of Has<i8> and Has<i16> one may be a specialization without the member)
    {
      settleTwoBases(t, symbol, l, depth + 1, scopesOnly);
      return;
    }
  }
  Lookup instead;
  if (lookupInBaseInstances(t, cls, symbol, instead, depth + 1, scopesOnly))
  {
    l = instead;
    settleTwoBases(t, symbol, l, depth + 1, scopesOnly);
    return;
  }
  // Found only in a base class template's scope that t does not derive from (the static lookup's bases: the primary's
  // scope, where t's base is a specialisation), and none of t's bases, all known, has it: no member of t's. Until
  // 2026-12-14 the primary's member was t's: with `template<typename T> struct Holder : Base<T>` and a partial
  // specialisation Base<T[N]> that declares no Value, `Holder<i32[4]>::Value` was the primary's 7 where C++ has no
  // member, so `requires { Holder<T>::Value; }` held and `requires (Holder<F>::Value == 7)` was satisfied for arrays,
  // silently, where C++ calls another overload.
  if (l.found == Found::No)
    return;
  for (const Ty* bt : directBaseInstances(t, cls, depth + 1, whetherBasesEnd))
    if (!bt || !bt->isKnown() || types.isDependent(bt) || mentionsUnknown(bt))
      return; // (a base not known yet may have it)
  l = Lookup{};
}

auto GlobalScope::Impl::settleTwoBases(const Ty* t, uint32_t symbol, Lookup& l, int depth, bool scopesOnly) -> void
{
  const auto isUsing = [](const Decl* d) { return d && d->kind == NodeKind::UsingNameDecl; };
  if (!l.ambiguousIn || (!isUsing(l.decl) && !isUsing(l.ambiguousWith)))
    return;
  NamePart part{.symbol = symbol};
  part.qualifies = scopesOnly;
  if (ofTwoBases(t, part, l, depth + 1))
    return;
  l.ambiguousWith = nullptr;
  l.ambiguousIn = nullptr;
}

auto GlobalScope::Impl::instanceMember(const Ty* t, uint32_t symbol, int depth, bool scopesOnly) -> Lookup
{
  Lookup l;
  if (Scope* s = classScopeOf(t))
  {
    lookupMember(s, symbol, l, depth + 1, scopesOnly);
    lookupThroughBaseInstances(types.unqualified(types.stripRef(t)), symbol, l, depth + 1, scopesOnly);
  }
  return l;
}

auto GlobalScope::Impl::lookupInBaseInstances(const Ty* t, Scope* cls, uint32_t symbol, Lookup& out, int depth, bool scopesOnly) -> bool
{
  if (!cls || depth > maxNestedLevels || cls->baseTypes.empty() || !cls->owner)
    return false;
  bool any = false;
  for (const Ty* bt : directBaseInstances(t, cls, depth + 1, memberOfBases(symbol)))
  {
    if (!bt || bt->kind != TyKind::Class || !bt->decl || bt == t || types.isDependent(bt))
      continue;
    Scope* bs = classScopeOf(bt);
    if (!bs)
      continue;
    Lookup l;
    lookupMember(bs, symbol, l, depth + 1, scopesOnly);
    lookupThroughBaseInstances(bt, symbol, l, depth + 1, scopesOnly);
    if (l.found == Found::No)
      continue;
    if (any)
      withNextBase(out, l, symbol, cls, depth);
    else
      out = l;
    any = true;
  }
  return any;
}

auto GlobalScope::Impl::instantiationsOfBase(const Ty* t, Scope* cls, Decl* primary, int depth, std::vector<const Ty*>& out) -> void
{
  if (!primary)
    return;
  if ((cls && cls == primary->ownScope) || (t && t->decl != primary && primaryArgumentsOf(t, primary, depth + 1)))
  {
    if (std::find(out.begin(), out.end(), t) == out.end())
      out.push_back(t);
    return;
  }
  if (!cls || depth > maxNestedLevels || cls->baseTypes.empty() || !cls->owner)
    return;
  for (const Ty* bt : directBaseInstances(t, cls, depth, {BaseQuestion::Of::Instance, 0, primary}))
  {
    if (!bt || bt->kind != TyKind::Class || !bt->decl)
      continue;
    Scope* bs = bt->decl->ownScope;
    if (!bs)
    {
      Entry e{bt->decl, nullptr};
      bs = scopeOfEntry(e, 0);
    }
    instantiationsOfBase(bt, bs, primary, depth + 1, out);
  }
}

auto GlobalScope::Impl::bindingMembersClass(const Ty* t, int depth) -> const Ty*
{
  t = types.unqualified(types.stripRef(t));
  Scope* cs = classScopeOf(t);
  if (!cs || !cs->owner || cs->owner->kind != NodeKind::ClassDecl || depth > maxNestedLevels)
    return nullptr;
  Subst own = substFor(t);
  for (Decl* m : membersRead(static_cast<ClassDecl*>(cs->owner)))
    if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)) && !absentMember(m, own))
      return t;
  const Ty* found = nullptr;
  for (const Ty* bt : directBaseInstances(t, cs, depth + 1))
    if (const Ty* holder = bt && bt->kind == TyKind::Class ? bindingMembersClass(bt, depth + 1) : nullptr)
    {
      if (found)
        return nullptr; // members in two bases: no binding
      found = holder;
    }
  return found;
}

auto GlobalScope::Impl::boundMembers(const Ty* t, int depth) -> std::optional<BoundMembers>
{
  t = types.unqualified(types.stripRef(t));
  Scope* cs = classScopeOf(t);
  if (!cs || !cs->owner || cs->owner->kind != NodeKind::ClassDecl || depth > maxNestedLevels)
    return std::nullopt;
  BoundMembers all;
  const Subst own = substFor(t);
  for (Decl* m : membersRead(static_cast<ClassDecl*>(cs->owner)))
    if (anonymousMember(m))
      all.anonymous = true;
    else if (bindsMember(m) && !absentMember(m, own))
      ++all.count;
  bool some = all.count > 0 || all.anonymous;
  for (const Ty* base : directBaseInstances(t, cs, depth))
  {
    const std::optional<BoundMembers> inherited = base && base->kind == TyKind::Class ? boundMembers(base, depth + 1) : std::nullopt;
    if (!inherited)
      return std::nullopt;
    const bool has = inherited->count > 0 || inherited->anonymous;
    all.several |= inherited->several || (some && has);
    all.anonymous |= inherited->anonymous;
    all.count += inherited->count;
    some |= has;
  }
  return all;
}

auto GlobalScope::Impl::madeWithArguments(const Ty* t) -> bool
{
  return TypeTable::ofInstance(t) || (t->decl && instanceSubstOf(t->decl));
}

auto GlobalScope::Impl::bindingType(const VariableDecl* v, uint32_t symbol, const Ty* object, const Subst* subst) -> const Ty*
{
  size_t index = v->structuredBindings.size();
  for (size_t i = 0; i < v->structuredBindings.size(); ++i)
    if (static_cast<NameExpr*>(v->structuredBindings[i])->name.last().symbol == symbol)
      index = i;
  if (index == v->structuredBindings.size())
    return nullptr;
  if (!object || !object->isKnown())
    return types.unknown();
  const bool isConst = types.stripRef(object)->isConst;
  object = types.unqualified(types.stripRef(object));
  if (object->kind == TyKind::Array)
    return isConst ? types.qualified(object->inner, true, false) : object->inner;
  if (object->kind == TyKind::Param)
    return object; // the element of a range that depends on a template parameter
  if (object->kind != TyKind::Class)
    return types.unknown();
  // The class declaring the members: the object's, or the base all of them are in.
  const Ty* holder = bindingMembersClass(object);
  Scope* cs = holder ? classScopeOf(holder) : nullptr;
  if (!cs || !cs->owner || cs->owner->kind != NodeKind::ClassDecl)
    return types.unknown();
  const Subst s = substFor(holder); // (a function's class: its instance's arguments)
  size_t seen = 0;
  for (Decl* m : membersRead(static_cast<ClassDecl*>(cs->owner)))
  {
    if (bindsMember(m) && !absentMember(m, s) && seen++ == index)
    {
      const Ty* mt = declaredTypeOf(m, s.pairs.empty() ? subst : &s, 0);
      return mt && isConst ? types.qualified(mt, true, false) : mt;
    }
  }
  return types.unknown();
}

// Until 2026-12-22 the hidden object's type for a binding too: `auto [a, b] = pair; sizeof(a)` was the size of the pair, silently
// (sizeof a, an expression, was right). And no type for a function template's `auto n = f(x);`, which an instance's
// substitution gives its pattern alone: `u8 bytes[sizeof(n)]` and `static_assert(sizeof(n) == 4)` in it were "no constant".
auto GlobalScope::Impl::sizeofOperandType(Decl* d, const NamedType* named, const Subst* subst, const TypeContext& ctx, int depth) -> const Ty*
{
  // `sizeof(buffer<5>)`: a variable template's for these arguments. (Until 2026-12-23 constExpr alone took it so, and the walk of the
  // function that measures one read nothing of its type: spec kpp/server_variable_template_s_type_reads_a_changed_name.)
  if (d->kind == NodeKind::VariableDecl && !d->templateParams.empty() && named->name.last().hasTemplateArgs)
    return variableTemplateType(static_cast<VariableDecl*>(d), named->name.last(), ctx, nullptr,
                                subst == ctx.subst || subst == substOf(d, ctx) ? nullptr : subst);
  if (const Ty* among = typeAmongItsOwn(d, ctx, subst, depth))
    return among;
  // (a pack that a lambda holds by an initializer, `[...w = v]`: in a pattern the element that the locals bind it to)
  if (d->kind == NodeKind::VariableDecl && isParameterPack(d))
    if (const Ty* element = ctx.locals ? ctx.locals->deducedTypeOf(d) : nullptr)
      return element;
  const Ty* t = typeOfNamed(d, subst, depth);
  if (t && t->kind == TyKind::Pack && isParameterPack(d) && ctx.elementPacks && ctx.elementIndex < t->args.size())
    t = t->args[ctx.elementIndex]; // (as the code generator asks for one element, subst holding the packs whole)
  if (t && containsAuto(t))
  {
    if (const Ty* deduced = ctx.locals ? ctx.locals->deducedTypeOf(d) : nullptr)
      t = deduced;
    else if (const Ty* walked = d->cachedType.load(std::memory_order_acquire); walked && !containsAuto(walked) && !types.isDependent(walked))
      t = walked;
  }
  if (d->kind != NodeKind::VariableDecl || static_cast<VariableDecl*>(d)->structuredBindings.empty())
    return t;
  return bindingType(static_cast<VariableDecl*>(d), named->name.last().symbol, t, subst);
}

auto GlobalScope::Impl::baseInstances(Type* b, const TypeContext& ctx, int depth) -> std::vector<const Ty*>
{
  const Ty* bt = convertType(b, ctx, depth);
  if (bt && bt->kind == TyKind::Pack)
    return std::vector<const Ty*>(bt->args.begin(), bt->args.end());
  return {bt};
}

auto GlobalScope::Impl::classBases(const Ty* t, Scope* cls, int depth, const BaseQuestion& question) -> ClassBases
{
  ClassBases bases = writtenBases(t, cls, depth, question);
  if (t && cls && bases.known && !cls->baseTypes.empty())
    lookInto(t);
  if (asksItselfInClause(t))
  {
    // (one that is not known, for whoever asks: those that the clause gives would be told by who asked first)
    bases.list.assign(1, {types.unknown(), 0});
    bases.known = false;
    return bases;
  }
  if (!t || bases.list.empty() || cls->basesLinked)
    return bases;
  const BasesEnd end = basesEnd(t);
  if (end == BASES_NotKnown || end == BASES_Cycle)
    std::erase_if(bases.list, [&](const ClassBase& b) { return closesBaseCycle(t, b.type); });
  else if (end == BASES_Endless)
  {
    // (the way that basesEnd went: with two such bases each, there were 2^1024 ways. The last class on it has none: directBases has
    // said its error before)
    size_t next = 0;
    while (next < bases.list.size() && !(classOfBase(bases.list[next]) && basesEndKnown(classOfBase(bases.list[next])) == BASES_Endless))
      ++next;
    bases.list.resize(next < bases.list.size() ? next + 1 : 0);
  }
  else if (end == BASES_Many)
    bases.list.clear();
  return bases;
}

auto GlobalScope::Impl::classOfBase(const ClassBase& b) -> const Ty*
{
  const Ty* base = b.type ? types.unqualified(b.type) : nullptr;
  return base && base->kind == TyKind::Class && base->decl ? base : nullptr;
}

auto GlobalScope::Impl::directBaseInstances(const Ty* t, Scope* cls, int depth, const BaseQuestion& question) -> std::vector<const Ty*>
{
  std::vector<const Ty*> bases;
  for (const ClassBase& b : classBases(t, cls, depth, question).list)
    bases.push_back(b.type);
  return bases;
}

auto GlobalScope::Impl::writtenBases(const Ty* t, Scope* cls, int depth, const BaseQuestion& question) -> ClassBases
{
  ClassBases out;
  if (!cls || cls->baseTypes.empty() || !cls->owner)
    return out;
  t = t ? types.unqualified(t) : nullptr;
  auto compute = [&](int at)
  {
    for (size_t i = 0; i < basesInProgress.size(); ++i)
      if (basesInProgress[i].type == t && basesInProgress[i].cls == cls)
        return askedInItself(i, question, out);
    const size_t reading = basesInProgress.size();
    basesInProgress.push_back({t, cls, cachedLevels, question.of, RecordInto::depth});
    Subst own = argumentsOf(t); // (its askers look into t: classBases, basesEnd)
    LocalStack params = baseClauseLocals(cls);
    ParsedFile* file = cls->owner->file;
    TypeContext ctx{cls->parent, &params, own.pairs.empty() ? nullptr : &own, file ? file->tokens : nullptr, file ? file->text : std::string_view()};
    for (uint32_t i = 0; i < cls->baseTypes.size(); ++i)
      for (const Ty* bt : baseInstances(cls->baseTypes[i], ctx, at))
        out.list.push_back({bt, i});
    if (basesInProgress[reading].leftOut)
    {
      out.list.clear(); // (they rest on what is not there yet)
      out.leftOut = true;
    }
    else if (!answersHold(out.list) || ((instanceSubstOf(cls->owner) || !holdsTemplateParams(params)) && linkedToOthers(cls, out.list)))
      clauseAsksItself(t, cls); // (linkedToOthers last: to ask the questions again may link a class inside a function)
    basesInProgress.pop_back();
    if (out.leftOut)
      noteQuestion(t, question);
  };
  const bool anyType = answersKept.load(std::memory_order_relaxed) && !declaredInFunction(cls->owner);
  if (!t || !t->isKnown() || (!anyType && (types.isDependent(t) || mentionsUnknown(t))))
  {
    const OrdinaryLayout ordinary;
    const Restore level(cachedLevels);
    ++cachedLevels; // (deeper than whoever asks: begunSince)
    compute(depth + 1);
    out.kept = false;
    return out;
  }
  const std::pair<const Ty*, const Scope*> key{t, cls};
  DirectBasesShard& shard = directBasesShards[(std::hash<const void*>()(t) >> 4) % std::size(directBasesShards)];
  auto* kept = static_cast<const DirectBases*>(std::atomic_ref<const void*>(t->derived.bases).load(std::memory_order_acquire));
  if (!kept || kept->cls != cls)
  {
    kept = nullptr;
    // (its reads replayed after the lock is let go, as memberConstants' are)
    std::shared_lock lock(shard.mutex);
    if (auto it = shard.answers.find(key); it != shard.answers.end())
      kept = &it->second;
  }
  if (kept)
  {
    replayUses(kept->uses);
    if (cachedNestingFits(kept->needed))
      out.list = kept->bases;
    else
      out.known = out.kept = false;
    return out;
  }
  std::vector<CollectedUse> read;
  {
    CollectUses collected;
    // (the same whoever asks: the code generator's hooks tell the size of a class that it is laying out by the members it has so far, and
    // it asks for the bases first. A `struct Own : Num<Own::f()>` whose f needs the size of Own had one, silently)
    const OrdinaryLayout ordinary;
    CachedEvaluation evaluation;
    if (!evaluation.ok)
    {
      out.known = out.kept = false;
      return out;
    }
    // (where what began inside it cut a lookup short, the clause gives every asker the same: `using Type = typename Count<N - 1>::Type;`
    // is met again while it is looked up, at each reading of a clause that goes through such a recursion. Not kept, the bases of 9,800
    // classes of a converted Unreal Engine program, every TTuple<K, V> among them, were read anew for each asker, and with them those of
    // the classes that their clauses ask for)
    const int cutAround = std::exchange(lookupCutAt, INT_MAX);
    compute(1);
    out.kept = !out.leftOut && !evaluation.tripped() && !evaluation.cutFromOutside() && lookupCutAt > evaluation.levels;
    lookupCutAt = std::min(cutAround, lookupCutAt);
    if (out.kept)
    {
      std::unique_lock lock(shard.mutex);
      const auto at = shard.answers.emplace(key, DirectBases{out.list, collected.uses, evaluation.needed(), cls}).first;
      if (std::atomic_ref<const void*> first(t->derived.bases); !first.load(std::memory_order_relaxed))
        first.store(&at->second, std::memory_order_release);
    }
    if (ordinary.hooks)
      read = collected.uses;
  }
  replayUses(read); // (which its hooks were not told)
  return out;
}

auto GlobalScope::Impl::linkedToOthers(const Scope* cls, const std::vector<ClassBase>& bases) -> bool
{
  if (cls->baseState.load(std::memory_order_acquire) != 2 || !cls->linkedWhileAsked || bases.empty())
    return false; // (state: they are being linked)
  auto nameOf = [](const Scope* s)
  {
    const ClassDecl* c = s->owner && s->owner->kind == NodeKind::ClassDecl ? static_cast<const ClassDecl*>(s->owner) : nullptr;
    return c && !c->name.empty() ? c->name.last().symbol : UINT32_MAX;
  };
  auto linkedAs = [&](const Scope* linked, const ClassBase& b)
  {
    // (a template's specializations have a scope each, and the scopes link to the primary template's where a function's value picks one;
    // and nothing is said by a base that is not known)
    const Ty* base = classOfBase(b);
    const Scope* s = base ? classScopeOf(base) : nullptr;
    return !s || s == linked || (s->parent == linked->parent && nameOf(s) == nameOf(linked) && !(linked->owner->flags & DF_Specialization));
  };
  return std::any_of(cls->baseScopes.begin(), cls->baseScopes.end(), [&](const Scope* linked)
                     { return std::none_of(bases.begin(), bases.end(), [&](const ClassBase& b) { return linkedAs(linked, b); }); });
}

auto GlobalScope::Impl::clauseAsksItself(const Ty* t, const Scope* cls) -> void
{
  if (!t || !t->isKnown() || types.isDependent(t) || mentionsUnknown(t) || !cls->owner || cls->baseTypes.empty())
    return;
  if (std::atomic_ref<uint8_t>(types.unqualified(t)->asksItself).exchange(1, std::memory_order_acq_rel))
    return;
  anyAsksItself.store(true, std::memory_order_release);
  std::string name = types.toString(t, &symbols);
  if (name.size() > 200)
    name = name.substr(0, 200) + "...";
  // (reported by no unit, whoever asks: a walk that only tries, or an instance that nothing uses, would leave it out, and nobody is told
  // the class's bases from now on. No edit has to take it back: anyClassAsksItself. At the first base, so that an error which only
  // follows from it is told by the clause's text: errorOn)
  const CheckerError error{cls->owner->file, cls->baseTypes[0]->token,
                           "the base clause of " + name + " depends on " + name + " itself: a class is not complete in its own base clause"};
  std::lock_guard lock(checkerErrorsMutex);
  if (std::vector<const void*>& units = checkerErrorSet[error]; units.empty())
    units.push_back(nullptr);
}

auto GlobalScope::Impl::decidesBases(const Ty* t) -> bool
{
  return t && t->isKnown() && !types.isDependent(t) && !mentionsUnknown(t);
}

auto GlobalScope::Impl::readingBasesOf(const Ty* t) -> bool
{
  return std::any_of(basesInProgress.begin(), basesInProgress.end(), [&](const BasesInProgress& b) { return b.type == t && !b.given && decidesBases(t); });
}

auto GlobalScope::Impl::linkedInClause(const Ty* t, Scope* cls, Scope* in) -> bool
{
  return in && in->kind == ScopeKind::Class && std::any_of(basesInProgress.begin(), basesInProgress.end(), [&](const BasesInProgress& b)
  {
    return !b.given && b.cls != in && decidesBases(b.type) && (b.cls == cls ? b.type == t : isBaseScope(b.cls, cls) && isBaseScope(in, b.cls));
  });
}

auto GlobalScope::Impl::begunSince(const std::vector<BasesInProgress>& reading, int level) -> size_t
{
  size_t first = reading.size();
  while (first > 0 && reading[first - 1].level > level)
    --first;
  return first;
}

auto GlobalScope::Impl::canGoWithout(const BasesInProgress& b, bool inItself) -> bool
{
  using Of = BaseQuestion::Of;
  return b.given || b.asked == Of::Nothing || b.asked == Of::Associated || (inItself && b.asked != Of::All);
}

auto GlobalScope::Impl::goOnWithout(size_t first, bool alone) -> bool
{
  for (size_t i = basesInProgress.size(); i > first; --i)
    if (BasesInProgress& b = basesInProgress[i - 1]; decidesBases(b.type) && canGoWithout(b, alone))
      return b.leftOut = true;
  return false;
}

auto GlobalScope::Impl::goRound(int level) -> void
{
  const size_t first = begunSince(basesInProgress, level);
  const auto clauses = std::count_if(basesInProgress.begin() + first, basesInProgress.end(), [&](const BasesInProgress& b) { return decidesBases(b.type); });
  if (clauses == 0 || goOnWithout(first, clauses == 1))
    return;
  for (size_t i = first; i < basesInProgress.size(); ++i)
    clauseAsksItself(basesInProgress[i].type, basesInProgress[i].cls);
}

auto GlobalScope::Impl::answersInClause(size_t i) -> bool
{
  return basesInProgress[i].unit == RecordInto::depth &&
         std::none_of(basesInProgress.begin() + i + 1, basesInProgress.end(), [&](const BasesInProgress& b) { return decidesBases(b.type); });
}

auto GlobalScope::Impl::askedInItself(size_t i, const BaseQuestion& question, ClassBases& out) -> void
{
  using Of = BaseQuestion::Of;
  const Ty* const t = basesInProgress[i].type;
  const int level = basesInProgress[i].level;
  if (basesInProgress[i].given)
  {
    cycleCutAt = std::min(cycleCutAt, level);
    out.list = *basesInProgress[i].given;
    return;
  }
  if (!decidesBases(t))
    return cutCycle(level);
  const auto later = basesInProgress.begin() + i + 1;
  const bool further = std::any_of(later, basesInProgress.end(), [&](const BasesInProgress& b) { return decidesBases(b.type); });
  const bool again = std::any_of(later, basesInProgress.end(), [](const BasesInProgress& b) { return b.given != nullptr; }); // (answersHold)
  if (!again && (question.of == Of::Nothing || question.of == Of::Associated || (question.of != Of::All && !further)))
  {
    // (an answer that is noted for the end is one for every asker)
    if (question.of == Of::Nothing || answersInClause(i))
      cycleCutAt = std::min(cycleCutAt, level);
    out.leftOut = true;
    return noteQuestion(t, question);
  }
  cycleCutAt = std::min(cycleCutAt, level);
  if (goOnWithout(i + 1, false))
  {
    out.list.assign(1, {types.unknown(), 0}); // (for a clause that is left out)
    out.known = false;
    return;
  }
  for (size_t k = i; k < basesInProgress.size(); ++k)
    clauseAsksItself(basesInProgress[k].type, basesInProgress[k].cls);
}

auto GlobalScope::Impl::noteQuestion(const Ty* t, const BaseQuestion& question, std::vector<const void*> found, std::vector<const Ty*> argTypes) -> void
{
  t = types.unqualified(t);
  if (question.of < BaseQuestion::Of::Friend || !decidesBases(t))
    return;
  const NotedQuestion noted{question, std::move(found), std::move(argTypes)};
  for (size_t i = 0; i < basesInProgress.size(); ++i)
    if (BasesInProgress& b = basesInProgress[i]; b.type == t && !b.given && answersInClause(i))
    {
      if (std::find(b.questions.begin(), b.questions.end(), noted) == b.questions.end())
        b.questions.push_back(noted);
      return;
    }
  leaveQuestion(t, noted);
}

auto GlobalScope::Impl::leaveQuestion(const Ty* t, const NotedQuestion& noted) -> void
{
  std::lock_guard lock(questionsLeftMutex);
  std::vector<NotedQuestion>& left = questionsLeft[t];
  if (std::find(left.begin(), left.end(), noted) == left.end())
    left.push_back(noted);
  anyQuestionLeft.store(true, std::memory_order_release);
}

auto GlobalScope::Impl::allDecided(const std::vector<ClassBase>& bases) -> bool
{
  return std::all_of(bases.begin(), bases.end(), [&](const ClassBase& b) { return decidesBases(b.type); });
}

auto GlobalScope::Impl::answersHold(const std::vector<ClassBase>& bases) -> bool
{
  const size_t reading = basesInProgress.size() - 1;
  const std::vector<NotedQuestion> questions = std::exchange(basesInProgress[reading].questions, {});
  if (questions.empty())
    return true;
  if (!allDecided(bases))
    return false;
  basesInProgress[reading].given = &bases;
  const bool hold = std::none_of(questions.begin(), questions.end(), [&](const NotedQuestion& q) { return basesHave(bases, q); });
  if (!basesInProgress[reading].leftOut)
    return hold;
  // (to ask them takes what is not there yet: the bases are what the clause gives, whoever asked for them)
  for (const NotedQuestion& q : questions)
    leaveQuestion(basesInProgress[reading].type, q);
  return true;
}

auto GlobalScope::Impl::askQuestionsLeft() -> void
{
  std::unordered_map<const Ty*, size_t> asked;
  std::vector<const Ty*> depend; // (said once all are asked: no answer rests on another class's error)
  for (bool more = anyQuestionLeft.load(std::memory_order_acquire); more;)
  {
    std::vector<std::pair<const Ty*, NotedQuestion>> left; // (to ask one may leave another)
    {
      std::lock_guard lock(questionsLeftMutex);
      for (const auto& [t, questions] : questionsLeft)
        for (size_t& next = asked[t]; next < questions.size(); ++next)
          left.push_back({t, questions[next]});
    }
    more = !left.empty();
    for (const auto& [t, noted] : left)
      if (const ClassBases bases = classBases(t, classScopeOf(t), 0, whetherBasesEnd); !asksItselfInClause(t) && (!allDecided(bases.list) || basesHave(bases.list, noted)))
        depend.push_back(t);
  }
  for (const Ty* t : depend)
    clauseAsksItself(t, classScopeOf(t));
}

auto GlobalScope::Impl::basesHave(const std::vector<ClassBase>& bases, const NotedQuestion& noted) -> bool
{
  using Of = BaseQuestion::Of;
  const BaseQuestion& q = noted.question;
  if (q.of == Of::Class)
    return std::any_of(bases.begin(), bases.end(), [&](const ClassBase& b) { return derivesFrom(b.type, static_cast<const Ty*>(q.what)); });
  auto takesCall = [&](const std::vector<Entry>& entries, const Subst* classArgs)
  {
    std::vector<FunctionDecl*> functions;
    for (const Entry& e : entries)
      if (e.decl && e.decl->kind == NodeKind::FunctionDecl && std::find(noted.found.begin(), noted.found.end(), e.decl) == noted.found.end())
        functions.push_back(static_cast<FunctionDecl*>(e.decl));
    bool ambiguous = false;
    if (functions.empty() || (!chooseAmong(functions, noted.argTypes, classArgs, nullptr, ambiguous) && !ambiguous))
      return false;
    if (q.of == Of::Friend)
      return true;
    // (beside those that it finds without them, one of which may take it better)
    for (const void* f : noted.found)
      if (f && static_cast<const Decl*>(f)->kind == NodeKind::FunctionDecl)
        functions.push_back(static_cast<FunctionDecl*>(const_cast<void*>(f)));
    ambiguous = false;
    const FunctionDecl* taken = chooseAmong(functions, noted.argTypes, classArgs, nullptr, ambiguous);
    return !taken || std::find(noted.found.begin(), noted.found.end(), taken) == noted.found.end();
  };
  std::vector<const Ty*> classes; // (each once, their bases after them)
  auto reach = [&](const Ty* t)
  {
    t = t ? types.unqualified(t) : nullptr;
    if (t && t->kind == TyKind::Class && t->decl && std::find(classes.begin(), classes.end(), t) == classes.end())
      classes.push_back(t);
  };
  for (const ClassBase& b : bases)
    if (b.type && b.type->kind == TyKind::Lambda && q.of == Of::Member && q.symbol == opSymbols[size_t(P::LParen)])
      return true;
    else
      reach(b.type);
  const size_t direct = classes.size();
  for (size_t i = 0; i < classes.size(); ++i)
  {
    const Ty* const t = classes[i];
    ClassDecl* const def = classDefinition(t);
    if (q.of == Of::Member || q.of == Of::Conversion)
    {
      if (i < direct && (q.of == Of::Member ? instanceMember(t, q.symbol, 0).found != Found::No : hasConversionOperator(t)))
        return true;
      continue; // (theirs too)
    }
    if (q.of == Of::Scoped && classScopeOf(t) == q.what)
      return true;
    if (q.of == Of::Instance)
    {
      std::vector<const Ty*> instances;
      instantiationsOfBase(t, classScopeOf(t), static_cast<Decl*>(const_cast<void*>(q.what)), 0, instances);
      if (!instances.empty())
        return true;
      continue; // (theirs too)
    }
    if (const Ty* pattern = q.of == Of::Fitting ? static_cast<const Ty*>(q.what) : nullptr;
        pattern && argumentsFor(pattern, t, 0) && (pattern->kind != TyKind::Class || patternFits(pattern, t, true, 0)))
      return true;
    if (q.of == Of::Friend && def && std::find(noted.found.begin(), noted.found.end(), t) == noted.found.end())
      if (const std::vector<Entry>* friends = hiddenFriendsOf(def, q.symbol))
        if (const Subst own = substFor(t); takesCall(*friends, own.empty() ? nullptr : &own))
          return true;
    if (q.of == Of::Function)
    {
      std::vector<Scope*> namespaces;
      std::vector<const NamespaceDecl*> unnamed;
      namespacesAround(t, namespaces, &unnamed);
      FreeCandidates found;
      for (Scope* in : namespaces)
        found.add(associatedFunctions(q.symbol, in, static_cast<const ParsedFile*>(q.what), unnamed));
      if (takesCall(found.all, nullptr))
        return true;
    }
    if (Scope* scope = def ? def->ownScope : nullptr)
    {
      const ClassBases further = classBases(t, scope, 0, associatedBases);
      for (const ClassBase& b : further.list)
        reach(b.type);
      if (further.leftOut && !basesInProgress.empty())
        basesInProgress.back().leftOut = true; // (answersHold: not all are there yet)
    }
  }
  return false;
}

auto GlobalScope::Impl::asksItselfInClause(const Ty* t) -> bool
{
  return t && anyAsksItself.load(std::memory_order_acquire) && std::atomic_ref<uint8_t>(types.unqualified(t)->asksItself).load(std::memory_order_acquire);
}

auto GlobalScope::Impl::cycleStartsBefore(const Ty* a, const Ty* b) -> bool
{
  if (a == b)
    return false;
  if (const bool made = madeWithArguments(a); made != madeWithArguments(b))
    return !made;
  if (declaredBefore(a->decl, b->decl) || declaredBefore(b->decl, a->decl))
    return declaredBefore(a->decl, b->decl);
  const std::string nameA = types.toString(a, &symbols), nameB = types.toString(b, &symbols);
  return std::make_pair(nameA.size(), std::cref(nameA)) < std::make_pair(nameB.size(), std::cref(nameB));
}

auto GlobalScope::Impl::wayThroughBases(const Ty* from, const Ty* to, bool whole) -> std::vector<const Ty*>
{
  struct Step
  {
    const Ty* cls;
    size_t before; // the step whose base it is
  };
  const OrdinaryLayout ordinary;
  std::vector<Step> steps{{from, 0}};
  std::unordered_set<const Ty*> met{from};
  for (size_t at = 0; at < steps.size() && at < size_t(maxNestedLevels); ++at)
    for (const ClassBase& b : writtenBases(steps[at].cls, classScopeOf(steps[at].cls), 0, whetherBasesEnd).list)
    {
      const Ty* base = classOfBase(b);
      if (!base)
        continue;
      if (base == to)
      {
        std::vector<const Ty*> way{steps[at].cls};
        for (size_t i = at; i > 0; i = steps[i].before)
          way.push_back(steps[steps[i].before].cls);
        std::reverse(way.begin(), way.end());
        return way;
      }
      Scope* cls = classScopeOf(base);
      const BasesEnd end = basesEndKnown(base);
      if (cls && !cls->baseTypes.empty() && !cls->basesLinked && end < BASES_Endless && (whole || end != BASES_End) && !met.count(base) &&
          !cycleStartsBefore(base, from))
      {
        met.insert(base);
        steps.push_back({base, at});
      }
    }
  return {};
}

auto GlobalScope::Impl::closesBaseCycle(const Ty* t, const Ty* base) -> bool
{
  t = types.unqualified(t);
  base = base ? types.unqualified(base) : nullptr;
  if (!base || base->kind != TyKind::Class || !base->decl || cycleStartsBefore(t, base) || (base != t && wayThroughBases(base, t, false).empty()))
    return false;
  lookInto(base); // (an instance that nothing else looks into: its check says so)
  return true;
}

auto GlobalScope::Impl::basesEndKnown(const Ty* t) -> BasesEnd
{
  return BasesEnd(std::atomic_ref<uint8_t>(t->basesEnd).load(std::memory_order_acquire));
}

auto GlobalScope::Impl::basesEnd(const Ty* t) -> BasesEnd
{
  t = types.unqualified(t);
  if (const BasesEnd end = basesEndKnown(t))
    return end;
  if (!answersKept.load(std::memory_order_relaxed))
    return BASES_NotKnown; // (a class asked now may be asked too early)
  // (no read of an asker's: that bases end is asked so that a cycle is found, which the class's own check says, reading them all)
  const CollectNothing apart;
  const OrdinaryLayout ordinary;
  auto keep = [&](const Ty* cls, BasesEnd end)
  {
    std::atomic_ref<uint8_t>(cls->basesEnd).store(end, std::memory_order_release);
    if (!recordingDependencies)
      return;
    std::lock_guard lock(basesEndMutex);
    basesEndKept.push_back(cls);
  };
  struct Reached
  {
    const Ty* cls;
    ClassBases bases;
    size_t from;      // the one that it is a base of
    int instances;    // of templates, on the way to it and itself
    bool met = false; // on the second way down
  };
  std::vector<Reached> reached;
  std::unordered_map<const Ty*, size_t> where; // in reached
  auto reach = [&](const Ty* cls, size_t from, int instances)
  {
    where.emplace(cls, reached.size());
    reached.push_back({cls, writtenBases(cls, classScopeOf(cls), 0, whetherBasesEnd), from, instances + !cls->args.empty()});
  };
  // The classes down the bases, each once and the nearest ones first: where each instance has two more for its bases (`struct Gen :
  // Gen<2 * N>, Gen<2 * N + 1>`) there are too many before one is so far down that its arguments cannot be computed.
  reach(t, 0, 0);
  for (size_t i = 0; i < reached.size(); ++i)
    for (size_t k = 0; k < reached[i].bases.list.size(); ++k)
    {
      const Ty* base = classOfBase(reached[i].bases.list[k]);
      if (!base || where.count(base))
        continue;
      const BasesEnd end = basesEndKnown(base);
      if (end == BASES_Many || (!end && reached.size() > maxBasesOfOne))
      {
        lookInto(t); // (an instance that nothing else looks into: its check says so)
        keep(t, BASES_Many);
        return BASES_Many;
      }
      if (end == BASES_Endless || (!end && reached[i].instances > maxInstanceBases + 1 && !base->args.empty()))
      {
        // (the last one first: whoever sees that a class's bases have no end finds the base that has none, classBases)
        for (size_t at = i;; at = reached[at].from)
        {
          if (reached[at].bases.kept)
            keep(reached[at].cls, BASES_Endless);
          if (at == 0)
            return BASES_Endless;
        }
      }
      if (Scope* cls = end ? nullptr : classScopeOf(base); cls && !cls->baseTypes.empty() && !cls->basesLinked)
        reach(base, i, reached[i].instances);
    }
  // (A class is complete with its bases; not one of too many, each of whose checks would reach as many more. An asker that looks into
  // none, TypeTable::lookInto, leaves the answer to the next.)
  bool left = false;
  for (const Reached& r : reached)
    left = types.lookInto(r.cls) || left;
  // Down the bases once more: a class that is met again on the way there is its own base.
  struct Step
  {
    size_t at; // in reached
    size_t next = 0;
    BasesEnd end = BASES_End;
  };
  std::vector<Step> path{{0}};
  reached[0].met = true;
  for (;;)
  {
    Step& step = path.back();
    Reached& r = reached[step.at];
    if (step.next < r.bases.list.size())
    {
      const Ty* base = classOfBase(r.bases.list[step.next++]);
      const auto found = where.find(base);
      if (const BasesEnd end = base ? basesEndKnown(base) : BASES_NotKnown)
        step.end = std::max(step.end, end);
      else if (found != where.end() && reached[found->second].met)
        step.end = std::max(step.end, BASES_Cycle); // (on the way here, or one whose bases another asker may be given others of)
      else if (found != where.end())
      {
        reached[found->second].met = true;
        path.push_back({found->second});
      }
      continue;
    }
    const BasesEnd end = step.end;
    const bool kept = r.bases.kept;
    if (kept && !left)
      keep(r.cls, end);
    path.pop_back();
    if (path.empty())
      return end;
    path.back().end = std::max(path.back().end, end);
    ClassBases& below = reached[path.back().at].bases;
    below.kept = below.kept && kept;
  }
}

auto GlobalScope::Impl::normalizeValueArgs(Span<Decl*> params, std::vector<const Ty*>& args, int depth) -> void
{
  // (A pack's elements were left as written until 2026-12-01: `IntSeq<u8, 1>` and `IntSeq<u8, u8(1)>` of `template<class
  // T, T... I>` were two classes, each with its static members, silently; a function deduced I's elements as ints.)
  for (size_t i = 0; i < args.size() && !params.empty(); ++i)
  {
    size_t at = std::min(i, params.size() - 1); // the parameter args[i] is for: the last one's pack past its position
    auto* p = static_cast<TemplateParamDecl*>(params[at]);
    if (at < i && !p->isPack)
      break;
    const Ty* a = args[i];
    if (p->isType || !p->valueType || !a || a->kind != TyKind::Value || a->decl)
      continue; // a function as a constant keeps its own type
    args[i] = valueArgumentAs(a, valueParamType(params, at, Span<const Ty* const>{args.data(), uint32_t(args.size())}, depth));
  }
}

auto GlobalScope::Impl::valueParamType(Span<Decl*> params, size_t at, Span<const Ty* const> args, int depth) -> const Ty*
{
  auto* p = static_cast<TemplateParamDecl*>(params[at]);
  // The parameters before it by name, as its type may name them alone (`template<class T, Mode Mode>`: Mode the
  // enumeration, not the parameter itself).
  LocalStack own(p);
  Subst s;
  for (size_t k = 0; k < at && k < args.size(); ++k)
  {
    own.push(static_cast<TemplateParamDecl*>(params[k])->name, params[k]);
    s.pairs.push_back({params[k], args[k]});
  }
  return types.unqualified(typeOfConstantParam(p, own, s.pairs.empty() ? nullptr : &s, depth));
}

auto GlobalScope::Impl::valueParamTypeIn(Span<Decl*> params, size_t at, const Subst& s, int depth) -> const Ty*
{
  auto* p = static_cast<TemplateParamDecl*>(params[at]);
  LocalStack own(p); // (the parameters before it, as normalizeValueArgs has them)
  for (size_t k = 0; k < at; ++k)
    own.push(static_cast<TemplateParamDecl*>(params[k])->name, params[k]);
  return types.unqualified(typeOfConstantParam(p, own, &s, depth));
}

auto GlobalScope::Impl::typeOfConstantParam(TemplateParamDecl* p, LocalStack& names, const Subst* s, int depth) -> const Ty*
{
  const bool inFunction = declaredInFunction(p);
  const Subst withInstance = inFunction ? withInstanceSubst(p, s) : Subst{};
  const TypeContext context = contextOf(p, names, inFunction ? &withInstance : s);
  return convertType(p->valueType, context, depth + 1);
}

auto GlobalScope::Impl::isUnscopedEnum(const Ty* t) -> bool
{
  return t && t->kind == TyKind::Enum && t->decl && t->decl->kind == NodeKind::EnumDecl && !static_cast<const EnumDecl*>(t->decl)->isClass;
}

auto GlobalScope::Impl::valueNarrowing(const Ty* a, const Ty* of) -> std::string
{
  if (!a || a->kind != TyKind::Value || a->decl || a->isObjectValue() || !a->inner || !of || !of->isKnown() || types.isDependent(of))
    return {};
  const Ty* from = types.unqualified(a->inner);
  of = types.unqualified(of);
  if (of->kind != TyKind::Bool && of->kind != TyKind::Char && of->kind != TyKind::Int)
    return {}; // (a floating parameter takes its argument's value: valueArgumentAs)
  if (from->kind == TyKind::Float)
    return types.toString(a, &symbols) + " to " + types.toString(of, &symbols); // (never a converted constant expression's conversion)
  if (isUnscopedEnum(from)) // (an enumerator is a number of the type that holds its enumeration's: of which only a negative one tells more)
  {
    const Ty* holds = a->value < 0 ? declaredUnderlying(from) : nullptr;
    from = holds ? types.unqualified(holds) : types.intType(32);
  }
  if (from->kind != TyKind::Bool && from->kind != TyKind::Char && from->kind != TyKind::Int)
    return {}; // (a scoped enumeration's converts to none)
  // The value as written: a literal is typed by the parameter's type (templateArgument), its value kept whole, so
  // `Small<300>` of `template<u8 N>` is a u8 of 300 until converted, and `-1` for a u32 one a u32 of -1.
  bool negative = from->kind != TyKind::Bool && a->value < 0 && (!from->isUnsigned || from->bits < 64);
  uint64_t magnitude = negative ? 0 - uint64_t(a->value) : uint64_t(a->value);
  bool fits = false;
  if (of->kind == TyKind::Bool)
    fits = !negative && magnitude <= 1;
  else if (of->isUnsigned)
    fits = !negative && (of->bits >= 64 || magnitude < (uint64_t(1) << of->bits));
  else
    fits = of->bits >= 64 ? (negative || magnitude <= uint64_t(INT64_MAX)) : magnitude <= (uint64_t(1) << (of->bits - 1)) - (negative ? 0 : 1);
  if (fits)
    return {};
  return (negative ? std::to_string(a->value) : std::to_string(magnitude)) + " to " + types.toString(of, &symbols);
}

auto GlobalScope::Impl::valueSubstNarrowing(Span<Decl*> params, const Subst& s, int depth, size_t& at) -> std::string
{
  for (size_t i = 0; i < params.size(); ++i)
  {
    auto* p = static_cast<TemplateParamDecl*>(params[i]);
    if (p->isType || !p->valueType)
      continue;
    const Ty* a = nullptr;
    for (const Subst::Pair& pair : s.pairs)
      if (pair.param == p)
        a = pair.type; // (the last, as normalizeValueSubst takes it)
    if (!a || !(a->kind == TyKind::Pack || (a->kind == TyKind::Value && !a->decl)))
      continue;
    const Ty* of = valueParamTypeIn(params, i, s, depth);
    if (!of || !of->isKnown() || types.isDependent(of) || of->kind == TyKind::Pack)
      continue;
    for (const Ty* e : a->kind == TyKind::Pack ? a->args : Span<const Ty*>{&a, 1})
      if (std::string narrows = valueNarrowing(e, of); !narrows.empty())
      {
        at = i;
        return narrows;
      }
  }
  return {};
}

auto GlobalScope::Impl::normalizeValueSubst(Span<Decl*> params, Subst& s, int depth) -> void
{
  for (size_t i = 0; i < params.size(); ++i)
  {
    auto* p = static_cast<TemplateParamDecl*>(params[i]);
    if (p->isType || !p->valueType)
      continue;
    Subst::Pair* bound = nullptr;
    for (Subst::Pair& pair : s.pairs)
      if (pair.param == p)
        bound = &pair;
    const Ty* a = bound ? bound->type : nullptr;
    if (!a || !(a->kind == TyKind::Pack || (a->kind == TyKind::Value && !a->decl)))
      continue;
    const Ty* of = valueParamTypeIn(params, i, s, depth);
    if (!of || !of->isKnown() || types.isDependent(of) || of->kind == TyKind::Pack)
      continue;
    if (a->kind != TyKind::Pack)
    {
      bound->type = valueArgumentAs(a, of);
      continue;
    }
    std::vector<const Ty*> elements;
    for (const Ty* e : a->args)
      elements.push_back(valueArgumentAs(e, of));
    bound->type = types.pack(Span<const Ty*>{elements.data(), uint32_t(elements.size())});
  }
}

auto GlobalScope::Impl::valueArgumentAs(const Ty* a, const Ty* of) -> const Ty*
{
  if (!a || a->kind != TyKind::Value || a->decl || !of || !of->isKnown() || types.isDependent(of) || of == a->inner)
    return a;
  // (a floating one by its value, its bits in the parameter's type: a float's 0.5f for a double parameter is 0.5)
  bool floatingArg = a->inner && types.unqualified(a->inner)->kind == TyKind::Float;
  if (of->kind == TyKind::Float)
    return types.valueType(of, TypeTable::floatBits(floatingArg ? TypeTable::floatOfBits(a->value, types.unqualified(a->inner)->bits)
                                                                 : a->inner && a->inner->isUnsigned ? double(uint64_t(a->value)) : double(a->value), of->bits));
  if (floatingArg)
    return a;
  return types.valueType(of, of->kind == TyKind::Bool ? int64_t(a->value != 0) : a->value);
}

auto GlobalScope::Impl::derivesFromInstance(const Ty* t, Scope* cls, const Ty* base, int depth, bool* leftOut) -> bool
{
  if (!t || !cls || depth > maxNestedLevels)
    return false;
  if (types.unqualified(t) == base)
    return true;
  if (cls->baseTypes.empty() || !cls->owner)
    return false;
  const ClassBases bases = classBases(t, cls, depth + 1, {BaseQuestion::Of::Class, 0, base});
  if (leftOut && bases.leftOut)
    *leftOut = true;
  for (const ClassBase& b : bases.list)
  {
    const Ty* bt = b.type;
    if (!bt || bt->kind != TyKind::Class || !bt->decl)
      continue;
    Scope* bs = bt->decl->ownScope;
    if (!bs)
    {
      Entry e{bt->decl, nullptr};
      bs = scopeOfEntry(e, 0);
    }
    if (derivesFromInstance(bt, bs, base, depth + 1, leftOut))
      return true;
  }
  return false;
}

auto GlobalScope::Impl::memberSubst(const Ty* t, Scope* foundIn, int depth) -> Subst
{
  Scope* cls = t && t->decl ? t->decl->ownScope : nullptr;
  if (cls && foundIn && foundIn != cls && foundIn->kind == ScopeKind::Class)
    if (const Ty* base = instantiationOfBase(t, cls, foundIn, depth + 1))
      return substFor(base);
  return substFor(t);
}

auto GlobalScope::Impl::memberSubst(const Ty* t, Decl* member, Scope* foundIn, int depth) -> Subst
{
  const Ty* in = t && t->kind == TyKind::Class && !types.isDependent(t) ? memberInstance(t, member) : nullptr;
  return in ? substFor(in) : memberSubst(t, foundIn, depth);
}

auto GlobalScope::Impl::usingDeclarationOf(Scope* cls, uint32_t symbol) -> UsingNameDecl*
{
  if (symbol != UINT32_MAX)
    if (const std::vector<Entry>* entries = cls->find(symbol))
      for (const Entry& e : *entries)
        if (e.decl && e.decl->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(e.decl)->isEnum)
          return static_cast<UsingNameDecl*>(e.decl);
  return nullptr;
}

auto GlobalScope::Impl::usingQualifierOf(UsingNameDecl* u, const Ty* self, Scope* cls, int depth) -> const Ty*
{
  if (u->name.parts.size() < 2 || !cls->owner)
    return nullptr;
  NamedType written{};
  written.kind = NodeKind::NamedType;
  written.token = u->token;
  written.name = u->name;
  written.name.parts.count -= 1;
  Subst args = substFor(self);
  LocalStack params = namesAround(u); // (`using Base = Mine; using typename Base::Part;` of a class in a function with `using Mine = Shape<T>;`)
  for (Decl* p : cls->templateParams)
    params.push(static_cast<TemplateParamDecl*>(p)->name, p);
  pushEnclosingTemplateParams(cls->owner->parent, params);
  ParsedFile* file = u->file;
  const Ty* q = convertType(&written, TypeContext{lexicalScopeOf(u), &params, args.pairs.empty() ? nullptr : &args, file ? file->tokens : nullptr,
                                                   file ? file->text : std::string_view()}, depth + 1);
  q = q ? types.unqualified(types.stripRef(q)) : nullptr;
  return q && q->kind == TyKind::Class && q->decl ? q : nullptr;
}

auto GlobalScope::Impl::memberClassAround(Scope* in, const TypeContext& ctx, int depth) -> const Ty*
{
  Subst whole;
  const Subst* arguments = withPacksWhole(ctx, whole);
  for (Scope* cls = ctx.scope; cls; cls = cls->parent)
  {
    if (cls->kind != ScopeKind::Class || !cls->owner)
      continue;
    const Ty* around = selfType(cls->owner);
    if (around && arguments && !arguments->pairs.empty())
      around = substitute(around, *arguments);
    if (!around || around->kind != TyKind::Class)
      return nullptr;
    if (const Ty* self = instantiationOfBase(around, cls, in, depth))
      return self;
  }
  return nullptr;
}

auto GlobalScope::Impl::usingDeclaredMember(const QualifiedName& name, const Lookup& l, const TypeContext& ctx, int depth, const Ty*& named) -> Lookup
{
  named = nullptr;
  const bool unqualified = name.parts.size() == 1 && !name.typeQualifier && !name.global;
  if ((!name.qualified() && !unqualified) || !l.decl || !l.foundIn || l.foundIn->kind != ScopeKind::Class || !l.foundIn->owner)
    return {};
  const uint32_t symbol = functionSymbol(name);
  UsingNameDecl* u = l.decl->kind == NodeKind::UsingNameDecl ? static_cast<UsingNameDecl*>(l.decl) : usingDeclarationOf(l.foundIn, symbol);
  if (!u || u->isEnum)
    return {};
  const Ty* self = nullptr;
  if (unqualified)
  {
    if (l.found != Found::Member)
      return {};
    self = memberClassAround(l.foundIn, ctx, depth);
  }
  else
  {
    const Ty* qualifier = nullptr;
    qualifierSubst(name, ctx, depth, nullptr, &qualifier);
    Scope* qualifierScope = qualifier && qualifier->kind == TyKind::Class && !types.isDependent(qualifier) ? classScopeOf(qualifier) : nullptr;
    self = !qualifierScope ? nullptr : qualifierScope == l.foundIn ? qualifier : instantiationOfBase(qualifier, qualifierScope, l.foundIn, depth);
  }
  const Ty* of = self && self->kind == TyKind::Class && !types.isDependent(self) ? usingQualifierOf(u, self, l.foundIn, depth) : nullptr;
  if (!of || types.isDependent(of))
    return {};
  // The member of the class the qualifier names under these arguments, a specialization's where they pick one:
  // `using Base<T>::Value;` of Holder<i32[4]>, with a partial specialization Base<T[N]>, is that one's Value, and none
  // where it declares none. (Until 2026-12-14 the using-declaration's target without the arguments, the primary's Value
  // under the specialization's arguments: 7 where the specialization's is 9, silently.)
  // A member the named class has by a using-declaration of its own (Eigen's Matrix, `using Base::RowsAtCompileTime;` of
  // PlainObjectBase, which has it by `using Base::RowsAtCompileTime;` of DenseBase) is the one that using-declaration names
  // under the named class's arguments, as far as the chain goes.
  for (int hops = 0;; ++hops)
  {
    Lookup member;
    Scope* namedScope = of->kind == TyKind::Class ? classScopeOf(of) : nullptr;
    if (namedScope)
    {
      lookupInScopeOrPrivate(namedScope, ctx.scope, symbol, member, depth, ctx.locals);
      lookupThroughBaseInstances(of, symbol, member, depth);
    }
    UsingNameDecl* next = namedScope && member.decl && member.foundIn && member.foundIn->kind == ScopeKind::Class && member.foundIn->owner
                            ? usingDeclarationOf(member.foundIn, symbol) : nullptr;
    if (!next || next->isEnum)
    {
      named = of;
      return member;
    }
    const Ty* holder = member.foundIn == namedScope ? of : instantiationOfBase(of, namedScope, member.foundIn, depth);
    const Ty* further = holder && holder->kind == TyKind::Class && !types.isDependent(holder) ? usingQualifierOf(next, holder, member.foundIn, depth) : nullptr;
    if (!further || types.isDependent(further) || further == of || hops >= 64)
      return {};
    of = further;
  }
}

auto GlobalScope::Impl::classNamedThrough(const QualifiedName& name, const TypeContext& ctx, int depth) -> const Ty*
{
  if (!name.qualified())
    return nullptr;
  const Ty* qualifier = nullptr;
  qualifierSubst(name, ctx, depth + 1, nullptr, &qualifier);
  qualifier = qualifier ? types.unqualified(types.stripRef(qualifier)) : nullptr;
  return qualifier && qualifier->kind == TyKind::Class && qualifier->isKnown() && !types.isDependent(qualifier) ? qualifier : nullptr;
}

auto GlobalScope::Impl::namedInstances(const FunctionDecl* f, const QualifiedName& name, const TypeContext& ctx, int depth) -> std::vector<const Ty*>
{
  if (!f->parent || f->parent->kind != NodeKind::ClassDecl || effectiveParams(f->parent).empty())
    return {};
  const Ty* through = classNamedThrough(name, ctx, depth);
  return through ? namedInstances(through, f) : std::vector<const Ty*>{};
}

auto GlobalScope::Impl::namedThroughUsing(const QualifiedName& name, const Lookup& l, const TypeContext& ctx) -> Decl*
{
  bool dependent = false;
  Decl* const d = throughUsing(l.decl, 0, &dependent);
  if (!dependent && (!d || d->kind != NodeKind::UsingNameDecl || static_cast<UsingNameDecl*>(d)->isEnum))
    return d;
  // (`using T::index;` of a base Mixin<Root>: what only the base's arguments say. Not while it is looked up: usingTarget)
  static thread_local std::vector<const Decl*> underWay;
  if (std::find(underWay.begin(), underWay.end(), l.decl) != underWay.end())
    return ++lookupCuts, l.decl;
  underWay.push_back(l.decl);
  const Ty* named = nullptr;
  const Lookup member = usingDeclaredMember(name, l, ctx, 0, named);
  underWay.pop_back();
  return named && member.decl ? member.decl : l.decl;
}

auto GlobalScope::Impl::namedThroughUsings(const QualifiedName& name, const Lookup& l, const TypeContext& ctx, int depth, std::vector<Entry>& functions)
  -> Lookup
{
  auto isUsing = [](const Decl* d) { return d && d->kind == NodeKind::UsingNameDecl && !static_cast<const UsingNameDecl*>(d)->isEnum; };
  if (!l.foundIn || (!isUsing(l.decl) && (!l.overloads || std::none_of(l.overloads->begin(), l.overloads->end(), [&](const Entry& e) { return isUsing(e.decl); }))))
    return l;
  if (l.foundIn->kind != ScopeKind::Class)
    return withNamespaceUsings(l, depth);
  // Named through a class that the arguments here tell: the functions among which a call of the name chooses (one that is two bases'
  // once: namedInstances).
  if (const Ty* through = classNamedThrough(name, ctx, depth))
    if (const MemberFunctions set = memberFunctions(through, functionSymbol(name)); !set.functions.empty())
    {
      if (set.ambiguous)
        return l;
      for (FunctionDecl* f : set.functions)
        if (std::none_of(functions.begin(), functions.end(), [&](const Entry& e) { return e.decl == f; }))
          functions.push_back(Entry{f, nullptr});
      Lookup out = l;
      out.decl = functions.front().decl;
      out.overloads = &functions;
      out.foundIn = out.decl->parent && out.decl->parent->ownScope ? out.decl->parent->ownScope : l.foundIn;
      return out;
    }
  std::vector<Entry> alone{Entry{l.decl, nullptr}};
  const std::vector<Entry>& entries = l.overloads ? *l.overloads : alone;
  for (const Entry& e : entries)
    if (e.decl && e.decl->kind == NodeKind::FunctionDecl)
      functions.push_back(e);
  const size_t own = functions.size();
  // The class's own function hides a base's of its parameters, qualifiers and constraints ([namespace.udecl] 14).
  auto hidden = [&](Decl* base)
  {
    const Ty* bt = declaredTypeOf(base, nullptr, depth + 1);
    for (size_t i = 0; i < own; ++i)
      if (const Ty* ot = declaredTypeOf(functions[i].decl, nullptr, depth + 1);
          bt && ot && bt->kind == TyKind::Function && ot->kind == TyKind::Function && (functions[i].decl->flags & DF_Static) == (base->flags & DF_Static) &&
          sameObjects(static_cast<FunctionDecl*>(functions[i].decl), static_cast<FunctionDecl*>(base)) &&
          ot->args.size() == bt->args.size() && std::equal(ot->args.begin(), ot->args.end(), bt->args.begin()) &&
          writtenAlike(static_cast<FunctionDecl*>(functions[i].decl), nullptr, static_cast<FunctionDecl*>(base), nullptr))
        return true;
    return false;
  };
  Lookup out = l;
  for (const Entry& e : entries)
  {
    if (!isUsing(e.decl))
      continue;
    Lookup one = l;
    one.decl = e.decl;
    one.overloads = nullptr;
    const Ty* named = nullptr;
    const Lookup member = usingDeclaredMember(name, one, ctx, depth, named);
    if (!named || !member.decl)
      return l;
    if (member.decl->kind != NodeKind::FunctionDecl)
      return own == 0 && entries.size() == 1 && member.decl->kind == NodeKind::VariableDecl && !(member.decl->flags & DF_Typedef) ? member : l;
    // (functions of the class and of a class template's instance: each its own arguments, which no one overload set has)
    if (own && member.decl->parent && !effectiveParams(member.decl->parent).empty())
      return l;
    if (!member.overloads)
      functions.push_back(Entry{member.decl, nullptr});
    else
      for (const Entry& m : *member.overloads)
        if (m.decl && m.decl->kind == NodeKind::FunctionDecl && !hidden(m.decl))
          functions.push_back(m);
    if (!own)
      out.foundIn = member.foundIn;
  }
  if (functions.empty())
    return l;
  out.decl = functions.front().decl;
  out.overloads = &functions;
  return out;
}

auto GlobalScope::Impl::baseInstanceAround(Scope* in, const TypeContext& ctx, const Subst* own, uint32_t symbol, int depth) -> const Ty*
{
  const bool specialized = ctx.locals && specializedMemberAround(ctx.locals->code); // (its bases depend on nothing: lookupInClassAround)
  for (Scope* cls = ctx.scope; cls; cls = cls->parent)
  {
    if (cls->kind != ScopeKind::Class)
      continue;
    if (cls == in || !cls->owner)
      return nullptr;
    if (cls->baseTypes.empty())
      continue; // (`struct Helper` in Binned: the name is Binned's, or a base's of it)
    const Ty* self = selfType(cls->owner);
    if (self && own)
      self = substitute(self, *own);
    if (!self || self->kind != TyKind::Class)
      return nullptr;
    // The class's own using-declaration of the name (`using typename TBase<T>::Nested;`), which the lookup finds before any
    // base: the instance its qualifier names under self's arguments, a base that depends on the template's parameters too.
    if (UsingNameDecl* u = usingDeclarationOf(cls, symbol))
    {
      const Ty* named = usingQualifierOf(u, self, cls, depth + 1);
      Scope* namedScope = named ? classScopeOf(named) : nullptr;
      const Ty* base = namedScope ? instantiationOfBase(named, namedScope, in, depth + 1) : nullptr;
      return base != self ? base : nullptr;
    }
    // (Not asked for the bases where the scopes tell that the lookup found the name further out, lookupInClassAround: they may name it,
    // `struct Own : Part<Own::count()>` in a class template with a member template Part)
    if (specialized || isBaseScope(in, cls) || basesVaryByInstance(cls, depth + 1))
      if (const Ty* base = instantiationOfBase(self, cls, in, depth + 1, !specialized))
        return base != self ? base : nullptr;
  }
  return nullptr;
}

auto GlobalScope::Impl::sameWithoutBase(const Lookup& l, const NamePart& part, const TypeContext& ctx, int depth) -> bool
{
  if (l.decl->kind != NodeKind::ClassDecl || l.foundIn->owner != l.decl || enclosingParamCount(l.decl) != 0 ||
      !(part.hasTemplateArgs || l.decl->templateParams.empty()))
    return false;
  if (basesInProgress.empty())
    return true;
  Scope* cls = ctx.scope;
  while (cls && !(cls->kind == ScopeKind::Class && cls != l.foundIn && isBaseScope(l.foundIn, cls)))
    cls = cls->parent;
  // (found in a base of a class around that one, whose clause is being read as well: it has none there)
  if (!cls || std::any_of(basesInProgress.begin(), basesInProgress.end(), [&](const BasesInProgress& b) { return inCodeOf(cls->parent, b.cls); }))
    return false;
  const LocalStack around = namesAround(cls->owner);
  return lookupUnqualified(part.symbol, cls->parent, &around, depth + 1).scope == l.foundIn;
}

auto GlobalScope::Impl::baseSubstForUnqualified(const Lookup& l, const TypeContext& ctx, int depth, const NamePart* named) -> Subst
{
  if (l.found != Found::Member || !l.foundIn || l.foundIn->kind != ScopeKind::Class || !l.decl || depth > maxNestedLevels ||
      (named && sameWithoutBase(l, *named, ctx, depth)))
    return {};
  uint32_t symbol = l.decl->kind == NodeKind::EnumeratorDecl ? static_cast<EnumeratorDecl*>(l.decl)->name : absentName(l.decl);
  Subst whole;
  const Ty* base = baseInstanceAround(l.foundIn, ctx, withPacksWhole(ctx, whole), symbol, depth);
  if (!base || types.isDependent(base))
    return {};
  return substFor(base);
}

auto GlobalScope::Impl::qualifierSubst(const QualifiedName& name, const TypeContext& ctx, int depth, Scope* foundIn, const Ty** qualifierOut) -> Subst
{
  Subst s;
  if (name.typeQualifier && name.parts.size() == 1 && depth <= 96)
  {
    // `decltype(this->inventories)::mapped_type`: under the arguments of the class decltype gives.
    const Ty* q = convertType(name.typeQualifier, ctx, depth + 1);
    q = q ? types.unqualified(q) : nullptr;
    if (qualifierOut)
      *qualifierOut = q;
    if (q && q->kind == TyKind::Enum && !types.isDependent(q))
      return substFor(q);
    return q && q->kind == TyKind::Class && !types.isDependent(q) ? memberSubst(q, foundIn, depth) : s;
  }
  if (name.parts.size() < 2 || depth > 96) // (called with constEval's depth, which nests calls)
    return s;
  // The qualifier as a type: `Vector<int>::`, or `VT::` with `using VT = Vector<int>`.
  QualifiedName prefix = name;
  prefix.parts.count -= 1;
  // `std::Conditional<C, A<T>, B<T>>::make(x)`, a member of the class or the enumeration the trait gives (`::Type` is the
  // trait's own): under that class's arguments (until 2026-12-21 none: no constant).
  auto* of = foundIn && foundIn->owner && foundIn->owner->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(foundIn->owner) : nullptr;
  if (foundIn && !(of && of->file && of->file->isLibrary && !of->name.empty() && of->name.last().symbol == prefix.last().symbol) &&
      typeTraitPart(prefix, ctx.scope, ctx.locals, depth + 1))
  {
    NamedType written{};
    written.kind = NodeKind::NamedType;
    written.name = prefix;
    const Ty* q = convertType(&written, ctx, depth + 1);
    q = q ? types.unqualified(types.stripRef(q)) : nullptr;
    if (q && (q->kind == TyKind::Class || q->kind == TyKind::Enum) && !types.isDependent(q))
    {
      if (qualifierOut)
        *qualifierOut = q;
      return q->kind == TyKind::Enum ? substFor(q) : memberSubst(q, foundIn, depth);
    }
  }
  Lookup l = lookupQualified(prefix, ctx, depth + 1);
  if (!l.decl)
    return s;
  if (l.decl->kind == NodeKind::TemplateParamDecl && ctx.subst && prefix.last().hasTemplateArgs)
  {
    // `Predicate<T>::Value` with Predicate a template template parameter: the instance of the template it is bound
    // to made with these arguments, converted as the type the qualifier names (Unreal's TIsArrayOrRefOfTypeByPredicate;
    // until 2026-11-22 the bound template itself, without them: no constant).
    NamedType written{};
    written.kind = NodeKind::NamedType;
    written.name = prefix;
    const Ty* q = convertType(&written, ctx, depth + 1);
    q = q ? types.unqualified(types.stripRef(q)) : nullptr;
    if (qualifierOut)
      *qualifierOut = q;
    if (q && q->kind == TyKind::Class && !types.isDependent(q))
      return memberSubst(q, foundIn, depth);
    return s;
  }
  if (l.decl->kind == NodeKind::TemplateParamDecl && ctx.subst)
  {
    // `T::value_type` where T is a template parameter: the substituted class carries the
    // arguments that resolve the member (`using value_type = T;` inside Vec<int> needs
    // Vec's T mapped to int).
    // (the qualifier's type too: until 2026-12-22 none, and a constant that a using-declaration of the class names,
    // `T::Rows` with Eigen's MatrixBase, `using Base::Rows;`, was no constant, constOfUsingDeclaredMember)
    const Ty* sub = ctx.subst->find(l.decl);
    if (sub && sub->kind == TyKind::Class)
    {
      if (qualifierOut)
        *qualifierOut = types.unqualified(sub);
      return memberSubst(sub, foundIn, depth);
    }
    if (sub && sub->kind == TyKind::Enum)
      return substFor(sub); // `E::values` with E = Flag<A>::Enum
    return s;
  }
  // (A `typedef Vector<Result> ResultList;` as the qualifier too, as a `using` alias, and a using-declaration of a type,
  // `using Super::AllocatorType;`, as the type it names: until 2026-12-01 none, so that `AllocatorType::RequireRangeCheck`
  // of `enum { RequireRangeCheck = N > 4 };` in a class template's instance was no constant.)
  bool usingName = l.decl->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(l.decl)->isEnum;
  if (l.decl->kind != NodeKind::ClassDecl && l.decl->kind != NodeKind::UsingAliasDecl && l.decl->kind != NodeKind::EnumDecl &&
      !(l.decl->kind == NodeKind::VariableDecl && (l.decl->flags & DF_Typedef)) && !usingName)
    return s;
  // (`namespace OCIO = OpenColorIO_v2_5;`: no type. Until 2026-12-23 one of an unknown type, and `OCIO::BIT_DEPTH_UINT8` no
  // constant: "a case label that is not a constant", "the bound of the array held is no constant".)
  if (l.decl->kind == NodeKind::UsingAliasDecl && l.decl->templateParams.empty())
    if (const Scope* named = l.scope ? l.scope : scopeOfEntry(Entry{l.decl, nullptr}, depth + 1); named && named->kind == ScopeKind::Namespace)
      return s;
  const Ty* qualifier = nullptr;
  if ((prefix.parts.size() > 1 && !typeTraitPart(prefix, ctx.scope, ctx.locals, depth + 1)) || l.found == Found::Member || usingName) // (`std::Conditional<...>::Type`: the class, not the trait's choice)
  {
    // `PrototypeType::IDType::IndexType`: the qualifier converted as the type it names, so that
    // an alias it ends in has the arguments of the base declaring it (ID<EntityPrototype, uint16>);
    // `IDType::IndexType` inside a class deriving from Prototype<CollisionLayerID> likewise.
    NamedType written{};
    written.kind = NodeKind::NamedType;
    written.name = prefix;
    qualifier = convertType(&written, ctx, depth + 1);
  }
  else
    qualifier = typeOfTypeDecl(l.decl, l, prefix.last(), ctx, depth + 1);
  if (qualifier && qualifier->kind == TyKind::Enum)
    return substFor(qualifier); // `Fast::Enum::True`: the instance's enumerator
  if (qualifierOut)
    *qualifierOut = qualifier;
  if (!qualifier || qualifier->kind != TyKind::Class)
    return s;
  return memberSubst(qualifier, foundIn, depth);
}

auto GlobalScope::Impl::constantParamType(Decl* param, const Subst* earlier, const LocalStack* names, int depth) -> const Ty*
{
  auto* p = param && param->kind == NodeKind::TemplateParamDecl ? static_cast<TemplateParamDecl*>(param) : nullptr;
  if (!p || p->isType || !p->valueType)
    return nullptr;
  // The parameter's type under the earlier arguments, the instance's (`u16 (*GetCallback)(const Tspec*, Tobj*)` of
  // `template<typename Tspec, typename Tobj, ...>`), where they are given, their parameters by name, as the type names
  // them (normalizeValueArgs' context): until 2026-12-02 converted without them, so that the names were unknown, no
  // function matched, and the argument was unknown (OpenTTD's AnimationBase: no class of it was instantiated; Unreal's
  // TCbIntegerAccessors<int8, &FCbFieldView::AsInt8>, "a constant argument the compiler could not evaluate").
  LocalStack own(p);
  if (earlier && !names)
    for (const Subst::Pair& q : earlier->pairs)
      if (q.param && q.param->kind == NodeKind::TemplateParamDecl)
        own.push(static_cast<TemplateParamDecl*>(q.param)->name, q.param);
  if (declaredInFunction(p))
  {
    if (names)
      own = *names;
    return typeOfConstantParam(p, own, earlier, depth);
  }
  TypeContext pctx{lexicalScopeOf(param), names ? names : &own, earlier, param->file ? param->file->tokens : nullptr,
                   param->file ? param->file->text : std::string_view()};
  return convertType(p->valueType, pctx, depth + 1);
}

auto GlobalScope::Impl::ownConstantType(Decl* param, const Subst& out, int depth) -> const Ty*
{
  auto* p = param && param->kind == NodeKind::TemplateParamDecl ? static_cast<TemplateParamDecl*>(param) : nullptr;
  if (!p || p->isType || !p->valueType)
    return nullptr;
  const LocalStack names = p->of && p->valueType->kind != NodeKind::BuiltinType ? parametersOf(p->of, p) : LocalStack(p);
  const Ty* t = constantParamType(param, nullptr, &names, depth);
  if (t && t->isKnown() && types.isDependent(t))
  {
    Subst around;
    for (const Subst* s : {&out, out.others})
      if (s)
        for (const Subst::Pair& q : s->pairs)
          if (q.param && q.param->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(q.param)->of != p->of && !around.find(q.param))
            around.pairs.push_back(q);
    std::vector<Decl*> packs;
    packParamsIn(t, packs);
    if (!around.empty())
      t = substitute(packs.empty() ? t : types.expansion(t), around, depth);
  }
  return t && t->kind != TyKind::Pack ? types.unqualified(types.patternOf(t)) : t;
}

auto GlobalScope::Impl::pointerArgumentFits(const Ty* from, const Ty* to) -> bool
{
  if (from == to || types.qualificationConverts(from, to))
    return true;
  if (!from || !to || from->kind != to->kind)
    return false;
  if (from->kind == TyKind::Pointer)
    return losesNoexcept(from->inner, to->inner);
  if (from->kind != TyKind::MemberPointer || from->args.empty() || to->args.empty() || types.unqualified(from->args[0]) != types.unqualified(to->args[0]))
    return false;
  return losesNoexcept(from->inner, to->inner) || types.qualificationConverts(types.pointer(from->inner), types.pointer(to->inner));
}

auto GlobalScope::Impl::functionArgument(const Lookup& l, const QualifiedName& written, bool address, Decl* param, const TypeContext& ctx, int depth,
                                         const Subst* earlier, const LocalStack* names) -> const Ty*
{
  auto* p = param && param->kind == NodeKind::TemplateParamDecl ? static_cast<TemplateParamDecl*>(param) : nullptr;
  const Ty* pt = p && !p->isType && p->valueType ? types.unqualified(constantParamType(param, earlier, names, depth)) : nullptr;
  if (!pt || !pt->isKnown())
    return types.unknown();
  const bool toMember = pt->kind == TyKind::MemberPointer;
  const Ty* of = pt->kind == TyKind::Pointer || toMember || pt->isReference() ? types.unqualified(pt->inner) : pt; // (`template<i32 (&F)()>` too)
  const bool placeholder = !toMember && of->kind == TyKind::Auto; // `template<auto F>`, `template<auto* F>`
  const bool open = !placeholder && (types.isDependent(pt) || mentionsUnknown(pt));
  const Ty* want = of->kind == TyKind::Function && !types.isDependent(of) && !mentionsUnknown(of) ? of : nullptr;
  if (!want && !placeholder && !open)
    return types.unknown(); // (a parameter whose type is no function's)
  bool several = false;
  const std::vector<FunctionDecl*> functions = functionsNamed(l);
  const std::optional<ConstValue> given = constFunctionOf(functions, written, nullptr, ctx, depth + 1, want, toMember, address, several,
                                                          joinedAudiences(l, functionSymbol(written), depth + 1));
  if (!given)
  {
    std::string none = noFunctionOf(l, written, ctx, depth + 1, placeholder ? nullptr : want ? want : types.unknown());
    if (!none.empty())
      none.insert(0, "names no function: ");
    // `Any<&over>` of a `template<auto F>`: the argument is to give the parameter its type, so nothing chooses among several functions, nor a
    // template's arguments ([temp.arg.nontype] 1). (Until 2026-12-28 a constant that the compiler could not evaluate: no requirement could ask.
    // Where a requires clause tells the functions apart, CWG 2918 has it choose.)
    else if (placeholder && !written.last().hasTemplateArgs && std::none_of(functions.begin(), functions.end(), [&](FunctionDecl* f) { return constrained(f); }))
    {
      if (const FunctionDecl* only = onlyFunction(functions); !only)
        none = "names several functions, and nothing here gives the type that chooses one of them ([over.over])";
      else if (!only->templateParams.empty())
        none = "names a function template, and nothing here gives the type that chooses its arguments ([over.over])";
    }
    else if (several && want)
      none = "names several functions, more than one of them a " + types.toString(want, &symbols) + " ([over.over])";
    if (none.empty())
      return types.unknown();
    constWhy() = std::move(none);
    return types.refused();
  }
  const ConstTarget& t = *given->target;
  // (Where the parameter's type is not decided here, its class's arguments or its own not known: the only function of the name in a class
  // template's instance.)
  if (open && !want && (!given->isMemberPointer() || effectiveParams(t.decl->parent).empty()))
    return types.unknown();
  if (placeholder && of != pt && given->isMemberPointer())
    return types.unknown(); // (`auto*` is no pointer to a member)
  // The class that a member pointer's type names must be the function's own: no argument is converted from one of a base
  // ([temp.arg.nontype] 2). A type that names none known here (a caller that converts this argument alone) takes the function's.
  const Ty* cls = toMember && !pt->args.empty() && pt->args[0] && pt->args[0]->isKnown() && !types.isDependent(pt->args[0]) ? types.unqualified(pt->args[0]) : nullptr;
  if (cls && t.owner != cls)
    return types.unknown();
  return addressArgument(t, !want ? given->type : !toMember ? types.pointer(want) : cls ? pt : types.memberPointer(want, t.owner));
}

auto GlobalScope::Impl::addressArgument(const ConstTarget& t, const Ty* of) -> const Ty*
{
  // (A part of a variable, an object of the evaluation, a closure's function and a variable template's object: no argument holds them.)
  if (!t.decl || t.storage || !t.path.empty() || (t.decl->kind != NodeKind::FunctionDecl && !t.args.empty()))
    return types.unknown();
  const bool toMember = of->kind == TyKind::MemberPointer; // (its type names the class)
  if (t.owner && !toMember && t.decl->kind == NodeKind::VariableDecl && !(t.decl->flags & DF_Static))
    return types.unknown();
  std::vector<const Ty*> own;
  for (const auto& [param, arg] : t.args)
    own.push_back(arg);
  return types.functionValue(of, t.decl, toMember ? nullptr : t.owner, Span<const Ty*>{own.data(), uint32_t(own.size())});
}

auto GlobalScope::Impl::staticMemberInstance(const Lookup& l, const QualifiedName& written, const TypeContext& ctx, int depth) -> const Ty*
{
  // A static member function of a class template given as an argument (`This::destroy`, `Holder::show`, `&Holder<T>::show`
  // in Holder's code, `Holder<i8>::show`, `Derived<i16>::show` of a base's): the instance of the class that declares it,
  // which the qualifier names (a base's under a derived class's arguments) or, for a bare name, the context's arguments
  // bind (constInstanceOf); unknown where they do not (a pattern's), null for any other function. Until 2026-12-07 the
  // argument was the template's function without an instance, every instance's one argument: silently one instantiation
  // where nothing called the function (a `template <auto F>` counter's static of Holder<i8>::show and Holder<i16>::show
  // counted both), "codegen does not support emitting Holder::show of the class template Holder without its argument T"
  // where something did, and a partial specialization's went on to clang, which rejected the module (Unreal's
  // TRefCountingMixin<T, ERefCountingMode::ThreadSafe>, whose AddRef gives TAtomicRefCount's `template <auto DeleteFn>`
  // member `This::StaticDestroyMixin`).
  Decl* owner = l.decl && l.decl->kind == NodeKind::FunctionDecl && (l.decl->flags & DF_Static) && l.decl->parent ? l.decl->parent : nullptr;
  if (!owner || owner->kind != NodeKind::ClassDecl || effectiveParams(owner).empty())
    return nullptr;
  const Ty* instance = constInstanceOf(l.decl, written, ctx, depth);
  return instance && instance->kind == TyKind::Class && !types.isDependent(instance) && !mentionsUnknown(instance) ? instance : types.unknown();
}

auto GlobalScope::Impl::appendOwnDefaults(TemplateParamDecl* p, std::vector<const Ty*>& args, const Subst* around, int depth) -> void
{
  if (args.size() >= p->innerParams.size() || !p->of || std::any_of(args.begin(), args.end(), standsForAny))
    return;
  LocalStack names(p->of);
  for (Decl* d : p->of->templateParams)
    if (d != p)
      names.push(static_cast<TemplateParamDecl*>(d)->name, d);
  Subst s = around ? *around : Subst{};
  for (size_t i = 0; i < p->innerParams.size(); ++i)
  {
    auto* own = static_cast<TemplateParamDecl*>(p->innerParams[i]);
    if (own->isPack)
      return;
    if (i == args.size())
    {
      const Ty* t = own->defaultArg ? templateArgument(own->defaultArg, own, contextOf(p->of, names, &s), depth + 1) : nullptr;
      if (!t || !t->isKnown())
        return;
      args.push_back(t);
    }
    names.push(own->name, own);
    s.pairs.push_back({own, args[i]});
  }
}

auto GlobalScope::Impl::templateNamed(const QualifiedName& name, const Lookup& l, const TypeContext& ctx, int depth) -> const Ty*
{
  Decl* d = definitionFound(l);
  if (parametersAround(d).empty())
    return templateUnder(d, nullptr);
  // Until 2026-12-26 a class template without them, one and the same for every instance around it, silently (Take<Outer<i64>::Inner>
  // was Take<Outer<i8>::Inner>), and an alias template named through an instance with the parameters themselves.
  const Subst own = classArgumentsNamed(name, l, d, ctx, depth);
  return templateUnder(d, &own);
}

auto GlobalScope::Impl::classArgumentsNamed(const QualifiedName& name, const Lookup& l, Decl* d, const TypeContext& ctx, int depth) -> Subst
{
  Subst named;
  const Span<Decl*> params = parametersAround(d);
  if (params.empty())
    return named;
  const Subst in = name.qualified() ? qualifierSubst(name, ctx, depth, l.foundIn) : baseSubstForUnqualified(l, ctx, depth);
  Subst whole;
  const Subst* own = in.pairs.empty() ? withPacksWhole(ctx, whole) : &in;
  for (Decl* p : params)
    if (const Ty* a = own ? own->find(p) : nullptr)
      named.pairs.push_back({p, a});
  return named;
}

auto GlobalScope::Impl::templateGiven(const QualifiedName& name, const Lookup& l, const TypeContext& ctx, int depth) -> const Ty*
{
  auto* u = l.decl && l.decl->kind == NodeKind::UsingNameDecl ? static_cast<UsingNameDecl*>(l.decl) : nullptr;
  if (!u)
    return l.decl && (l.decl->kind == NodeKind::ClassDecl || l.decl->kind == NodeKind::UsingAliasDecl) && !l.decl->templateParams.empty()
             ? templateNamed(name, l, ctx, depth + 1) : nullptr;
  if (u->isEnum || depth > maxNestedLevels)
    return nullptr;
  if (!u->parent || u->parent->kind != NodeKind::ClassDecl) // (a namespace's, a block's)
  {
    const Lookup named = usingTarget(u, depth + 1);
    return named.decl != u ? templateGiven(name, named, ctx, depth + 1) : nullptr;
  }
  const Ty* of = nullptr;
  if (name.parts.size() > 1 || name.typeQualifier)
    qualifierSubst(name, ctx, depth, nullptr, &of);
  else if (l.foundIn)
    of = memberClassAround(l.foundIn, ctx, depth);
  return of && of->kind == TyKind::Class ? memberTemplateOf(types.unqualified(of), name.last().symbol, depth) : nullptr;
}

auto GlobalScope::Impl::definitionFound(const Lookup& l) -> Decl*
{
  return l.decl->kind == NodeKind::ClassDecl && l.scope && l.scope->owner ? l.scope->owner : l.decl;
}

auto GlobalScope::Impl::parametersAround(Decl* d) -> Span<Decl*>
{
  return d->kind == NodeKind::ClassDecl ? Span<Decl*>{effectiveParams(d).data, uint32_t(enclosingParamCount(d))} : classParamsOf(d);
}

auto GlobalScope::Impl::templateUnder(Decl* d, const Subst* own) -> const Ty*
{
  std::vector<const Ty*> outer;
  for (Decl* p : parametersAround(d))
  {
    const Ty* a = own ? own->find(p) : nullptr;
    outer.push_back(a ? a : types.param(p));
  }
  return types.classType(d, Span<const Ty*>{outer.data(), uint32_t(outer.size())});
}

auto GlobalScope::Impl::applyAliasTemplate(const Ty* bound, const std::vector<const Ty*>& written, int depth, TemplateUse* use) -> const Ty*
{
  // An alias template bound to a template template parameter (templateArgument): its type with these arguments, the
  // classes it is declared in under the arguments the binding carries.
  auto* alias = static_cast<UsingAliasDecl*>(bound->decl);
  Subst s;
  if (Decl* p = alias->parent; p && p->kind == NodeKind::ClassDecl)
  {
    Span<Decl*> outer = effectiveParams(p);
    for (size_t i = 0; i < outer.size() && i < bound->args.size(); ++i)
      s.pairs.push_back({outer[i], bound->args[i]});
  }
  std::vector<const Ty*> args;
  for (const Ty* a : written)
    if (!spliceIfPack(a, args))
      args.push_back(a);
  Span<Decl*> params = alias->templateParams;
  LocalStack own = namesAround(alias);
  for (Decl* p : params)
    own.push(static_cast<TemplateParamDecl*>(p)->name, p);
  for (size_t i = 0; i < params.size(); ++i)
  {
    if (static_cast<TemplateParamDecl*>(params[i])->isPack)
    {
      std::vector<const Ty*> rest(args.begin() + std::min(i, args.size()), args.end());
      s.pairs.push_back({params[i], types.pack(Span<const Ty*>{rest.data(), uint32_t(rest.size())})});
      break;
    }
    if (i >= args.size())
      return types.unknown(); // (an alias template's default arguments: not taken here)
    s.pairs.push_back({params[i], args[i]});
  }
  noteUse(use, alias, s, params.size(), args);
  TypeContext actx = contextOf(alias, own, &s);
  return convertType(alias->type, actx, depth + 1);
}

auto GlobalScope::Impl::objectArgumentOf(Node* arg, const Ty* reference, const TypeContext& ctx, int depth) -> const Ty*
{
  NameExpr named{};
  Expr* x = uint8_t(arg->kind) > uint8_t(NodeKind::PackType) ? static_cast<Expr*>(arg) : nullptr;
  if (arg->kind == NodeKind::NamedType && !static_cast<NamedType*>(arg)->elaborated)
  {
    named.kind = NodeKind::NameExpr; // (a bare name is a type to the parser)
    named.token = arg->token;
    named.name = static_cast<NamedType*>(arg)->name;
    x = &named;
  }
  if (!x)
    return nullptr;
  if (x->kind == NodeKind::NameExpr)
    if (Decl* d = lookupQualified(static_cast<NameExpr*>(x)->name, ctx, depth + 1).decl; d && d->kind == NodeKind::TemplateParamDecl)
      return nullptr; // (one passed on is the argument it is bound to)
  const Ty* of = reference->inner;
  const std::optional<ConstValue> address = constAddressOf(x, ctx, depth + 1, nullptr);
  if (!address || !address->isAddress() || !address->type || address->type->kind != TyKind::Pointer)
    return types.unknown();
  const ConstTarget& t = *address->target;
  if (!t.decl || t.decl->kind != NodeKind::VariableDecl || !t.path.empty() || !t.args.empty())
    return types.unknown(); // (a part of a variable, or a variable template's object: no argument it can hold yet)
  const Ty* object = address->type->inner;
  if (types.unqualified(of)->kind == TyKind::Auto)
    of = types.qualified(object, of->isConst, of->isVolatile);
  else if (!of->isKnown() || types.isDependent(of) || mentionsUnknown(of) || !pointerArgumentFits(types.pointer(object), types.pointer(of)))
    return types.unknown();
  return types.functionValue(types.lref(of), t.decl, t.owner);
}

GlobalScope::Impl::ArgumentsTold::ArgumentsTold(const TypeContext& ctx)
  : scope(ctx.scope), locals(ctx.locals), names(ctx.locals ? ctx.locals->items.size() : 0), code(ctx.locals ? ctx.locals->code : nullptr),
    befriending(ctx.locals ? ctx.locals->befriending : nullptr), enumeratorValuesOf(ctx.locals ? ctx.locals->enumeratorValuesOf : nullptr),
    typeOf(ctx.locals ? ctx.locals->typeOf : nullptr), subst(ctx.subst), bound(ctx.subst ? ctx.subst->pairs.size() : 0), env(ctx.env), bindings(ctx.env ? ctx.env->size() : 0),
    elementPacks(ctx.elementPacks), elementIndex(ctx.elementIndex), levels(cachedLevels), reporting(reportingUnit),
    described(TypeTable::described()), unit(recordingInto), unitNumbered(unitNumber), collector(usesCollector),
    collectionNumbered(collectionNumber), closures(elementClosures), fallback(fallbackTokens), hooks(constHooks()),
    enumerators(enumeratorValues), enumeratorsKnown(enumeratorValues ? enumeratorValues->values.size() : 0),
    measuring(Impl::measuring()), layouts(layoutsUnderWay), enumerations(enumeratorsUnderWay), whole(TypeTable::patternWhole()),
    alone(TypeTable::checkAlone()), throughBases(membersThroughBases), byType(argumentsByTypeAllowed), exact(exactLayoutOnly),
    outer(std::exchange(argumentsTold, this))
{
}

auto GlobalScope::Impl::ArgumentsTold::fits(const TypeContext& ctx) const -> bool
{
  return subst == ctx.subst && locals == ctx.locals && scope == ctx.scope && elementPacks == ctx.elementPacks &&
         elementIndex == ctx.elementIndex &&
         (!locals || (names == locals->items.size() && code == locals->code && befriending == locals->befriending &&
                      enumeratorValuesOf == locals->enumeratorValuesOf && typeOf == locals->typeOf)) &&
         (!subst || bound == subst->pairs.size()) && env == ctx.env && (!env || bindings == env->size()) && levels == cachedLevels &&
         reporting == reportingUnit && described == TypeTable::described() && unit == recordingInto && unitNumbered == unitNumber &&
         collector == usesCollector && collectionNumbered == collectionNumber && closures == elementClosures &&
         fallback == fallbackTokens && hooks == constHooks() && enumerators == enumeratorValues &&
         (!enumerators || enumeratorsKnown == enumerators->values.size()) && measuring == Impl::measuring() &&
         layouts == layoutsUnderWay && enumerations == enumeratorsUnderWay && whole == TypeTable::patternWhole() &&
         alone == TypeTable::checkAlone() && throughBases == membersThroughBases && byType == argumentsByTypeAllowed &&
         exact == exactLayoutOnly;
}

auto GlobalScope::Impl::ArgumentsTold::find(const Entry& asked) -> Entry*
{
  for (size_t i = 0; i < std::min(count, std::size(entries)); ++i)
    if (Entry& e = entries[i];
        e.argument == asked.argument && e.param == asked.param && e.earlier == asked.earlier && e.flags == asked.flags &&
        e.tokens == asked.tokens && e.function == asked.function && e.thisType == asked.thisType &&
        e.variableTemplate == asked.variableTemplate)
      return &e;
  return nullptr;
}

auto GlobalScope::Impl::ArgumentsTold::keep(const Entry& made) -> void
{
  if (Entry* before = find(made)) // (one that did not answer: asked deeper, or where constWhy had a reason already)
    *before = made;
  else
    entries[count++ % std::size(entries)] = made;
}

auto GlobalScope::Impl::ArgumentsTold::forget(const Node* arg) -> void
{
  for (size_t i = 0; i < std::min(count, std::size(entries)); ++i)
    if (entries[i].argument == arg)
      entries[i].argument = nullptr;
}

auto GlobalScope::Impl::writesTemplateArguments(const QualifiedName& name) -> bool
{
  return std::any_of(name.parts.begin(), name.parts.end(), [](const NamePart& p) { return p.hasTemplateArgs; });
}

auto GlobalScope::Impl::qualifiedByArguments(const QualifiedName& name) -> bool
{
  return name.parts.size() > 1 &&
         std::any_of(name.parts.begin(), name.parts.end() - 1, [](const NamePart& p) { return p.hasTemplateArgs; });
}

auto GlobalScope::Impl::expandsArguments(const Type* pattern, const TemplateParamDecl* param) -> bool
{
  if (uint8_t(pattern->kind) > uint8_t(NodeKind::PackType)) // `all<&size<Ts>...>` for `template<i32 (*... Fs)()>`: an expression
    return param->isPack && !param->isType && param->innerParams.empty();
  return pattern->kind != NodeKind::PackType && (!param->isType || !param->innerParams.empty()) && !isBarePack(pattern);
}

auto GlobalScope::Impl::templateArgument(Node* arg, Decl* param, const TypeContext& ctx, int depth, const Subst* earlier) -> const Ty*
{
  if (!arg)
    return types.unknown();
  if (ctx.ofPart) // (what an argument is asked for its parameter says)
  {
    TypeContext own = ctx;
    own.ofPart = false;
    return templateArgument(arg, param, own, depth, earlier);
  }
  ArgumentsTold* const told = ArgumentsTold::of(ctx);
  if (!told)
  {
    // (`Keep<typename Held<T>::Type>`: what its name finds, and the type that it is)
    std::optional<ArgumentsTold> own;
    if (arg->kind == NodeKind::NamedType && qualifiedByArguments(static_cast<NamedType*>(arg)->name) && ArgumentsTold::answers(ctx))
      own.emplace(ctx);
    return templateArgumentNow(arg, param, ctx, depth, earlier);
  }
  const auto* p = param && param->kind == NodeKind::TemplateParamDecl ? static_cast<const TemplateParamDecl*>(param) : nullptr;
  const bool ofType = p && p->isType && p->innerParams.empty();
  const uint64_t before = earlier && !ofType ? declaredHash(param, *earlier, false) : 0;
  const uint8_t flags = uint8_t((ctx.matched ? 1 : 0) | (ctx.openElement ? 2 : 0));
  ArgumentsTold::Entry entry{arg, param, before, ctx.tokens, ctx.function, ctx.thisType, ctx.variableTemplate, flags, false, false, INT_MIN,
                             nullptr, nullptr, UINT32_MAX};
  if (const ArgumentsTold::Entry* kept = told->find(entry); kept && kept->answers(depth))
  {
    layoutNeeded = layoutNeeded || kept->layout;
    if (kept->unevaluatedToken != UINT32_MAX)
      constUnevaluated() = ConstWhere{kept->unevaluated, kept->unevaluatedToken};
    return kept->type;
  }
  // (Not kept: one that something unfinished or a count's bound cut short, and one that is not known for a reason, which constWhy has for
  // its asker.)
  const int cut = std::exchange(cycleCutAt, INT_MAX);
  const bool needed = std::exchange(layoutNeeded, false);
  const uint64_t trips = evaluationTrips, cuts = lookupCuts, cycles = valueCycles;
  const std::string why = constWhy();
  const ConstWhere unevaluated = constUnevaluated();
  entry.type = templateArgumentNow(arg, param, ctx, depth, earlier);
  entry.layout = layoutNeeded;
  if (cycleCutAt == INT_MAX && evaluationTrips == trips && lookupCuts == cuts && valueCycles == cycles && entry.type)
  {
    const bool known = !mentionsUnknown(entry.type);
    if (!known)
    {
      entry.depth = depth;
      entry.unexplained = why.empty();
      if (const ConstWhere at = constUnevaluated(); at.file != unevaluated.file || at.token != unevaluated.token)
      {
        entry.unevaluated = at.file;
        entry.unevaluatedToken = at.token;
      }
    }
    if (known || constWhy() == why)
      told->keep(entry);
  }
  cycleCutAt = std::min(cut, cycleCutAt);
  layoutNeeded = needed || layoutNeeded;
  return entry.type;
}

auto GlobalScope::Impl::templateArgumentNow(Node* arg, Decl* param, const TypeContext& ctx, int depth, const Subst* earlier) -> const Ty*
{
  // A parameter's default (`u16 (*F)(const Tspec*) = callback`) is converted where the parameter is declared, its
  // context binding the parameters before it and naming them: what a constant parameter's type names (functionArgument).
  const LocalStack* earlierNames = nullptr;
  if (!earlier && param && param->kind == NodeKind::TemplateParamDecl && arg == static_cast<TemplateParamDecl*>(param)->defaultArg)
  {
    earlier = ctx.subst;
    earlierNames = ctx.locals;
  }
  Restore requiredRestore(constRequired);
  constRequired = true;
  if (arg->kind == NodeKind::FunctionType && static_cast<FunctionType*>(arg)->asCall && param && param->kind == NodeKind::TemplateParamDecl &&
      !static_cast<TemplateParamDecl*>(param)->isType)
    arg = static_cast<FunctionType*>(arg)->asCall; // `Frac<gcd(N, M)>`: a call, for a constant parameter
  if (arg->kind == NodeKind::ArrayType && static_cast<ArrayType*>(arg)->asIndex && param && param->kind == NodeKind::TemplateParamDecl &&
      !static_cast<TemplateParamDecl*>(param)->isType)
    arg = static_cast<ArrayType*>(arg)->asIndex; // `Take<table[2]>`: an index, for a constant parameter
  const bool typeAsked = param && param->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(param)->isType &&
                         static_cast<TemplateParamDecl*>(param)->innerParams.empty();
  const bool constantAsked = param && param->kind == NodeKind::TemplateParamDecl && !static_cast<TemplateParamDecl*>(param)->isType;
  auto asType = [&](Type* t) { return typeAsked ? partType(t, ctx, depth) : convertType(t, ctx, depth); };
  std::optional<ConstValue> v;
  Expr* address = nullptr;
  NameExpr* given = uint8_t(arg->kind) > uint8_t(NodeKind::PackType) ? nameWithin(static_cast<Expr*>(arg), address) : nullptr;
  const bool parenthesized = address && static_cast<UnaryExpr*>(address)->operand != given; // (`&(name)`)
  if (arg->kind == NodeKind::MemberExpr && !static_cast<MemberExpr*>(arg)->dynamicMember && static_cast<MemberExpr*>(arg)->op == P::Dot &&
      static_cast<MemberExpr*>(arg)->member.parts.size() == 1 && symbols.name(static_cast<MemberExpr*>(arg)->member.parts[0].symbol) == "pointer")
  {
    // `registerRead<f.pointer>` of a methods(T) descriptor (design.md 8.3): the pointer to its member function, the value
    // `&T::f` gives (functionArgument), so that both are one argument.
    auto* m = static_cast<MemberExpr*>(arg);
    const Ty* t = descriptorTypeOf(m->base, ctx);
    t = t ? types.stripRef(t) : nullptr;
    if (t && t->kind == TyKind::Member && t->decl && t->decl->kind == NodeKind::FunctionDecl)
      return t->inner && t->inner->isKnown() && !types.isDependent(t->inner) ? types.functionValue(t->inner, t->decl) : types.unknown();
  }
  if (auto* p = param && param->kind == NodeKind::TemplateParamDecl ? static_cast<TemplateParamDecl*>(param) : nullptr; p && !p->isType && p->valueType)
    if (const Ty* reference = types.unqualified(constantParamType(param, earlier, earlierNames, depth));
        reference && reference->kind == TyKind::LRef && types.unqualified(reference->inner)->kind != TyKind::Function)
      if (const Ty* object = objectArgumentOf(arg, reference, ctx, depth))
        return object;
  // An elaborated name is a type, never a constant of its name (`Box<class Value>`, or the enum's own name in its built-ins'
  // types, std::Optional<Round> of `enum class Round : u8 { Floor, Round }`, the parser's: until 2026-12-14 the enumerator,
  // so fromStr returned a std::Optional<1>): convertType, whose lookup of it passes over what names no type.
  if (arg->kind == NodeKind::NamedType && !static_cast<NamedType*>(arg)->elaborated)
  {
    const QualifiedName& an = static_cast<NamedType*>(arg)->name;
    if (const NamePart* trait = boolTraitPart(an, ctx.scope, ctx.locals, depth + 1))
    {
      // `EnableIf<isIntegral<T>>`: a trait's value, once its arguments are known.
      std::vector<const Ty*> targs = traitArgs(*trait, ctx, depth + 1);
      // (arguments that still depend on a parameter decide nothing yet: `std::IsSame<T, int>::value` in a partial
      // specialization's pattern was false whatever T, until 2026-11-10, so `Kind<T, EnableIfT<...>>` matched no int)
      if (std::any_of(targs.begin(), targs.end(), [&](const Ty* a) { return !a || types.isDependent(a) || mentionsUnknown(a); }))
        return types.unknown();
      std::optional<bool> b = targs.empty() ? std::nullopt : traitValue(symbols.name(trait->symbol), targs);
      return b ? types.valueType(types.boolType(), *b ? 1 : 0) : types.unknown();
    }
    // `Array<char, bufferSize>`: a bare name is a type to the parser; it may be a constant.
    Lookup l = lookupQualified(an, ctx, depth + 1);
    if (ownMemberOfItsType(l, static_cast<NamedType*>(arg))) // (`Box<Value> Value;`: the Value around the class, lookupTypeName)
      l = lookupQualified(an, lexicalScopeOf(l.decl->parent), ctx.locals, depth + 1, ctx.subst, ctx.elementPacks, ctx.elementIndex);
    else if (Decl* own = typedUnionAround(l, static_cast<NamedType*>(arg))) // (`{Circle, Box<Circle>}`)
      if (Lookup around = lookupQualified(an, lexicalScopeOf(own), ctx.locals, depth + 1, ctx.subst, ctx.elementPacks, ctx.elementIndex); namesScope(around.decl))
        l = around;
    // `Flag<sign>` with a local constant, where the context has no locals (the code generator's): what the walk found, as
    // constName has a name the context cannot see; also over a global of the name the local hides, which the lookup
    // finds there (until 2026-12-01 taken, silently: `constexpr usize count = 7; std::Array<i8, count> bytes;` beside a
    // global count of 50 was an Array of 50).
    // So is an enumerator of an enumeration the function declares, `Flag<count>` or `Flag<Step::One>` (until 2026-12-22 the
    // program's of that name, silently, and where it has none an argument without a value: Eigen's NeedToTranspose).
    if (l.found != Found::Local && !(l.decl && declaredInFunction(l.decl)))
      if (Decl* r = static_cast<NamedType*>(arg)->resolved; r && r != l.decl && namesFunctionsOwn(an, r))
        l = Lookup{Found::Local, r};
    // (`Buffer<Limit>` with a namespace's `using lib::Limit;`: lib's constant, variable template or function, as constName has it)
    if (Lookup named = throughNamespaceUsing(l, depth); named.decl != l.decl && named.decl &&
        ((named.decl->kind == NodeKind::VariableDecl && !(named.decl->flags & DF_Typedef)) || named.decl->kind == NodeKind::EnumeratorDecl || named.decl->kind == NodeKind::FunctionDecl))
      l = named;
    // `Take<T::template With>`, a template of a class that T's argument decides: which one, an instance knows. (Until 2026-12-27 as a
    // function's result a type without a size, and for a `Traits<T>` the primary template's With whatever T is, silently.)
    const bool asksTemplate = param && param->kind == NodeKind::TemplateParamDecl && !static_cast<TemplateParamDecl*>(param)->innerParams.empty() &&
                              !an.last().hasTemplateArgs;
    if (asksTemplate && (!l.decl || l.openPart || l.found == Found::Dependent))
      if (const Ty* open = convertType(static_cast<Type*>(arg), ctx, depth); open && open->kind == TyKind::DependentMember && !open->isDependentTrait())
        return types.memberTemplate(open->inner, uint32_t(open->value));
    // `IsSpec<T, Box>`: a class template given to a template template parameter, the template itself (its class without arguments, as
    // deduction binds such a parameter).
    // An alias template (`ByPredicate<T, CompatibleWithChar>` with `template<class S> using CompatibleWithChar = Compatible<S, char>`,
    // Unreal's TIsCharEncodingCompatibleWithCharType): the alias (applyAliasTemplate makes `Predicate<T>` of it). Until 2026-11-22 the
    // alias's type with its parameter left in it, a class template's instance that `Predicate<T>` applied wrong and no partial
    // specialization matched: the primary's answer, silently.
    if (const Ty* brought = asksTemplate ? templateGiven(an, l, ctx, depth) : nullptr)
      return brought;
    if (typeAsked && !l.openPart && namesValue(l.decl))
      return types.refused(); // (`Take<typename T::Own>` for a T whose Own is a constant or a function)
    if (constantAsked && !l.openPart)
      if (Decl* named = l.decl && l.decl->kind == NodeKind::UsingNameDecl ? throughUsing(l.decl, depth) : l.decl;
          namesTemplateAlone(named, l, an.last(), ctx.scope))
        return types.refused(); // (`Count<T::Own>` for a T whose Own is a class template)
    std::vector<Entry> throughUsings;
    if (Lookup f = l.decl ? namedThroughUsings(an, l, ctx, depth + 1, throughUsings) : l; f.decl && f.decl->kind == NodeKind::FunctionDecl)
      return functionArgument(f, an, false, param, ctx, depth, earlier, earlierNames); // `BinaryOperation<Add, Functions::add>`
    bool constant = l.decl && ((l.decl->kind == NodeKind::VariableDecl && !(l.decl->flags & DF_Typedef)) || l.decl->kind == NodeKind::EnumeratorDecl ||
                               (l.decl->kind == NodeKind::TemplateParamDecl && !static_cast<TemplateParamDecl*>(l.decl)->isType));
    if (constant && l.decl->kind == NodeKind::TemplateParamDecl && ctx.subst)
      if (const Ty* bound = ctx.subst->find(l.decl); bound && bound->kind == TyKind::Value && bound->decl)
        return bound; // a function passed on (`Op<func>` inside a template given one)
    // `MatrixBase<Derived>::SizeAtCompileTime` through MatrixBase's `using Base::SizeAtCompileTime;`: the member of the class
    // the using-declaration names, under the arguments the qualifier gives it, a specialization's where they pick one, as an
    // expression reads it (constOfUsingDeclaredMember). Until 2026-12-15 the using-declaration's target under the arguments
    // of the class that declares the using-declaration: no constant where it names the base's parameters (Eigen's
    // cross_impl), the primary's member where the base's arguments pick a specialization, silently.
    if (l.decl && (constant || l.decl->kind == NodeKind::UsingNameDecl) && constOfUsingDeclaredMember(an, l, ctx, depth + 1, v))
    {
      if (!v)
        return types.unknown(); // (the class names no such member, or its value is no constant)
    }
    else if (constant)
    {
      Subst qs; // `Array<int, Bits<int16_t>::valueBits>`: the member under the instantiation's arguments
      const Ty* qualifier = nullptr;
      if (an.parts.size() > 1 && (l.decl->kind == NodeKind::VariableDecl || l.decl->kind == NodeKind::EnumeratorDecl))
        qs = qualifierSubst(an, ctx, depth + 1, l.foundIn, &qualifier);
      // (found in a class that is no template through a qualifier still dependent, an alias's too, `P::Value` with `using P =
      // IsPtr<A>;`: no value yet, as constName has it)
      if (qs.pairs.empty() && qualifier && (!qualifier->isKnown() || types.isDependent(qualifier) || mentionsUnknown(qualifier)))
        return types.unknown();
      // `Instance<T, decltype(object->AsShared())::Mode>`: a static member of the class the decltype names (or of its base),
      // under that instance's arguments, as constName has it in an expression (Unreal's TDelegate::CreateSP; until
      // 2026-12-01 the member's initializer without them, no constant).
      if (an.parts.size() == 1 && an.typeQualifier && l.foundIn && (l.decl->kind == NodeKind::VariableDecl || l.decl->kind == NodeKind::EnumeratorDecl))
        if (const Ty* q = convertType(an.typeQualifier, ctx, depth + 1); q && types.unqualified(types.stripRef(q))->kind == TyKind::Class)
          qs = memberSubst(types.unqualified(types.stripRef(q)), l.foundIn, depth + 1);
      // (a member of a class whose arguments still depend on a parameter is no value yet: `IsSame<T, int>::value` in a
      // partial specialization's pattern was the primary's false whatever T, found in its base FalseType, until 2026-11-10)
      if (an.parts.size() > 1 && !an.typeQualifier && std::any_of(an.parts.begin(), an.parts.end() - 1, [](const NamePart& p) { return p.hasTemplateArgs; }))
      {
        NamedType qualifier{};
        qualifier.kind = NodeKind::NamedType;
        qualifier.token = arg->token;
        qualifier.name = an;
        qualifier.name.parts.count -= 1;
        if (const Ty* q = convertType(&qualifier, ctx, depth + 1); !q || !q->isKnown() || types.isDependent(q) || mentionsUnknown(q))
          return types.unknown();
      }
      // `EnableIf<std::conjunction<IsA<Ts>...>>`: a variable template named with its arguments, its value for them (until
      // 2026-11-22 its initializer without them, no value: Unreal's FCompositeBuffer constructor, `std::enable_if_t<
      // std::conjunction_v<CanAppendBufferType<std::decay_t<BufferTypes>>...>>* = nullptr`, was no candidate)
      // Where they give none, no value yet, never the initializer's without them: `On<models<C, T>, R>::type f()` with T still
      // a parameter took the overload models' `sizeof(resolve<C, T>(nullptr)) == 2` finds without T for true whatever T is, so
      // f was a candidate for every T (Unreal's FixupParams, TEnableIf<TModels_V<...>> beside its `!`, was ambiguous), and
      // `noexcept(f<bool>(1))` or `decltype(f<bool>(1))` was silently of the overload C++ drops.
      if (an.last().hasTemplateArgs && l.decl->kind == NodeKind::VariableDecl && !l.decl->templateParams.empty())
        if (VariableDecl* primary = primaryVariableTemplate(l))
        {
          Subst whole;
          const Span<Decl*> own = classParamsOf(primary);
          const Subst* outer = an.parts.size() == 1 ? withPacksWhole(ctx, whole, &own) : qs.pairs.empty() ? nullptr : &qs;
          v = variableTemplateValue(primary, an.last(), ctx, depth + 1, outer);
          if (!v)
            return types.unknown();
        }
      if (!v)
        v = qs.pairs.empty()                              ? constantNamedAlone(l.decl, ctx, depth)
            : l.decl->kind == NodeKind::EnumeratorDecl ? memberConstant(l.decl, ctx, qs)
                                                          : constValueOfDecl(l.decl, ctx, depth, &qs);
      if (!v && l.decl->kind == NodeKind::TemplateParamDecl)
      {
        // `Num<I>` in a template: the argument is still the parameter (dependent), or the one that this one is bound to:
        // `TypeOf<N>` with `template<i32 K> using TypeOf = One<K>::Type;` is One<N>::Type. Until 2026-12-23 it was
        // One<K>::Type, of the alias's own parameter, which no argument of the code that names the alias gives a value: the
        // call `field<2>()` of a function that returns `TypeOf<N>&` had a type that depends on K.
        const Ty* named = parameterNamed(l.decl, ctx);
        return named->kind == TyKind::Param || !named->isKnown() ? named : types.param(l.decl);
      }
    }
    else
      return asType(static_cast<Type*>(arg)); // (a written type's parts keep the depth: convertType)
  }
  else if (arg->kind == NodeKind::PackType && param && param->kind == NodeKind::TemplateParamDecl &&
           expandsArguments(static_cast<PackType*>(arg)->pattern, static_cast<TemplateParamDecl*>(param)))
  {
    // `Sum<One<Ts>::value...>`, `Sum<count<Ts>()...>`: a name and a call, types to the parser, are a constant for each element
    // where a constant is asked for. Until 2026-12-22 each was converted as a type, which it is none of. (So too
    // `Takes<Ts::template With...>`: a template of each.)
    Type* pattern = static_cast<PackType*>(arg)->pattern;
    std::vector<const Ty*> elements;
    std::optional<bool> expanded = forEachElement(pattern, ctx, [&](const TypeContext& c) {
      const Ty* made = templateArgument(pattern, param, c, depth + 1, earlier);
      elements.push_back(c.openElement ? types.expansion(made) : made);
    });
    if (!expanded)
      return types.unknown();
    return *expanded ? types.pack(Span<const Ty*>{elements.data(), uint32_t(elements.size())}) : types.expansion(elements[0]);
  }
  else if (uint8_t(arg->kind) <= uint8_t(NodeKind::PackType))
    return asType(static_cast<Type*>(arg));
  else if (given && !constLocal(given, ctx) && !(given->resolved && namesFunctionsOwn(given->name, given->resolved)))
  {
    // `BinaryOperation<Mul, &Functions::mul>`: the address of a function; `(&Functions::mul)`, `(mul)` too ([over.over] 1).
    const QualifiedName& written = given->name;
    Lookup l = throughNamespaceUsing(lookupQualified(written, ctx, depth + 1), depth);
    // (`&T::info` of a class whose `using Base::info;` names its base's: until 2026-12-22 no argument, so that a member
    // detection by it missed the member, silently)
    std::vector<Entry> throughUsings;
    l = namedThroughUsings(written, l, ctx, depth + 1, throughUsings);
    if (l.decl && l.decl->kind == NodeKind::FunctionDecl)
    {
      if (const std::vector<FunctionDecl*> functions = functionsNamed(l); parenthesized && std::any_of(functions.begin(), functions.end(), calledOnObject))
        return types.unknown(); // (`&(Reader::read)` is no pointer to a member: [expr.unary.op] 4)
      return functionArgument(l, written, address != nullptr, param, ctx, depth, earlier, earlierNames);
    }
    // The class a member's qualifier names, of a class template's member: the declaration is every
    // instance's. Null when the member's class is no template, unknown when it says none.
    auto instanceNamed = [&]() -> const Ty*
    {
      if (!l.decl || !l.decl->parent || l.decl->parent->kind != NodeKind::ClassDecl || effectiveParams(l.decl->parent).empty())
        return nullptr;
      if (written.parts.size() < 2)
        return types.unknown();
      NamedType qualifier{};
      qualifier.kind = NodeKind::NamedType;
      qualifier.token = arg->token;
      qualifier.name = written;
      qualifier.name.parts.count -= 1;
      const Ty* instance = convertType(&qualifier, ctx, depth + 1);
      if (!instance || instance->kind != TyKind::Class || !instance->isKnown() || types.isDependent(instance))
        return types.unknown();
      // (`&Derived::get` of a member of a base: the base's instance)
      const Ty* declaring = constInstanceOf(l.decl, written, ctx, depth + 1);
      return declaring && declaring->kind == TyKind::Class && declaring->isKnown() && !types.isDependent(declaring) ? declaring : instance;
    };
    // `readField<&Pos::x>` for `template<int Pos::*Field>`: a data member of a class, the pointer
    // to it a value of the member pointer type that holds the member's declaration, as a function's
    // value holds the function (D, 2026-11-06: no argument was made, and the instance could not be
    // emitted). Of a class template's member the qualifier says the instance (`&Holder<int>::a`),
    // which the value's type holds, so that two instances are two arguments.
    if (address && !parenthesized && l.decl && l.decl->kind == NodeKind::VariableDecl && !(l.decl->flags & (DF_Static | DF_Typedef)) && l.decl->parent &&
        l.decl->parent->kind == NodeKind::ClassDecl)
    {
      const Ty* instance = instanceNamed();
      if (instance && !instance->isKnown())
        return types.unknown();
      const Ty* of = constantParamType(param, earlier, earlierNames, depth);
      const Ty* u = of ? types.unqualified(types.stripRef(of)) : nullptr;
      Subst fieldOf = instance ? substFor(instance) : Subst{};
      const Ty* member = declaredTypeOf(l.decl, fieldOf.pairs.empty() ? nullptr : &fieldOf, depth + 1);
      const Ty* own = member && member->isKnown() ? types.memberPointer(member, instance ? instance : selfType(namedClass(l.decl->parent))) : nullptr;
      if (!u || u->kind != TyKind::MemberPointer || types.isDependent(u) || mentionsUnknown(u)) // (`int C::*F` beside `class C`: the field's own)
        u = own;
      else if (own && !types.isDependent(own) && !mentionsUnknown(own) && !pointerArgumentFits(own, u))
        return types.unknown(); // (a member of another type or class: a conversion no argument has)
      return u && u->isKnown() && !types.isDependent(u) ? types.functionValue(u, l.decl) : types.unknown();
    }
    v = constValue(static_cast<Expr*>(arg), ctx, depth + 1);
  }
  else if (const Ty* of = arg->kind == NodeKind::BraceInitExpr ? types.unqualified(types.stripRef(constantParamType(param, earlier, earlierNames, depth))) : nullptr;
           of && of->kind == TyKind::Class && !isUndeducedClassTemplate(of))
  {
    // `run<{.flatten = true}>()`: the braces initialize the parameter ([temp.arg.nontype] 1), whose class says what a designator and a
    // list inside it are. (Until 2026-12-31 designators had no value: the parameter's default was taken, silently.)
    if (of->isKnown() && !types.isDependent(of) && !mentionsUnknown(of))
      v = constInitialize(of, static_cast<Expr*>(arg), ctx, depth + 1);
  }
  else
    v = constValue(static_cast<Expr*>(arg), ctx, depth + 1);
  // A parameter of a class type, or of a placeholder for one (`template<FixedString S>`, C++20 [temp.param] 6), given a
  // value that is no object of that class (`lengthOf<"hello">()`): the parameter's object made from it as `FixedString S =
  // "hello";` makes it ([temp.arg.nontype] 1: copy-initialization, by an implicit constructor the interpreter runs), the
  // placeholder's class deduced from the argument as that declaration deduces it ([dcl.type.class.deduct] 1). Until
  // 2026-12-07 no argument, or for an integer a value of the class's type holding the number (Blender's `"..."_ustr`
  // literals, whose operator template takes a FixedString).
  // The parameter's type is the one the arguments before it give (constantParamType), for a number too: `typename
  // TEnableIf<sizeof(T) <= 4U, uint32>::Type X = 1U` is a uint32 of T's instance. Until 2026-12-22 a number's was read
  // without them, a type that still depended on T, so that a constant evaluation could call no such function (Unreal's
  // GetBitsNeeded: "the call of consteval GetMaxBits is no constant").
  const Ty* paramType = v ? constantParamType(param, earlier, earlierNames, depth) : nullptr;
  const Ty* paramClass = paramType ? types.unqualified(types.stripRef(paramType)) : nullptr;
  const Ty* classParam = paramClass && paramClass->kind == TyKind::Class ? paramClass : nullptr;
  bool placeholder = classParam && isUndeducedClassTemplate(classParam);
  // (of a placeholder: an instance of its template, a specialization's too)
  auto ofClassParam = [&](const ConstValue& value) {
    const Ty* given = value.isObject() && value.type ? types.unqualified(types.stripRef(value.type)) : nullptr;
    return given && (given == classParam || (placeholder && given->kind == TyKind::Class && !isUndeducedClassTemplate(given) &&
                                             (given->decl == classParam->decl || primaryArgumentsOf(given, classParam->decl, depth + 1))));
  };
  if (classParam && !ofClassParam(*v))
  {
    if (!placeholder && (!classParam->isKnown() || types.isDependent(classParam) || mentionsUnknown(classParam)))
      return types.unknown();
    Expr* e = uint8_t(arg->kind) > uint8_t(NodeKind::PackType) ? static_cast<Expr*>(arg) : nullptr;
    const Ty* target = classParam;
    if (placeholder)
    {
      const Ty* at = e ? typeOfSignatureExpression(e, ctx) : v->type ? types.lref(v->type) : nullptr;
      if (e && at)
        at = argumentType(e, at, types);
      target = at && at->isKnown() && !types.isDependent(at) && !mentionsUnknown(at) ? deduceClassArgs(classParam, {at}, ClassInit::Copy) : nullptr;
    }
    std::optional<ConstValue> made;
    if (target && target->isKnown() && !types.isDependent(target))
      made = e ? constInitialize(target, e, ctx, depth + 1) : constConstruct(target, {*v}, true, depth + 1);
    if (!made || !ofClassParam(*made))
      return types.unknown();
    v = made;
  }
  if (v && v->isObject() && v->type && types.unqualified(v->type)->kind == TyKind::Class)
  {
    // `scaled<Fixed{3, 14}>()`, `scaled<twoTen>()` for `template<Fixed F>`: the object's value, of
    // the parameter's class (C++20 [temp.param] 6), of an instance of a placeholder's template; an auto parameter takes
    // any object, a scalar what the conversion function of its class returns ([expr.const] 10: of that function's type, which tells
    // a narrowing), any other parameter none.
    if (classParam || !paramClass || paramClass->kind == TyKind::Auto)
    {
      const Ty* object = objectArgument(*v);
      return object ? object : types.unknown();
    }
    if (paramType->isReference() || !paramClass->isKnown() || !paramClass->isScalar() || types.isDependent(paramClass))
      return types.unknown();
    v = constConversionOf(*v, paramClass, depth + 1);
  }
  if (!v)
    return types.unknown();
  if (v->isFloat())
  {
    // `twice<1.25>()`, `Scaled<0.5f>`, `sizeOfAuto<2.5>()` (C++20, [temp.arg.nontype]): converted to the parameter's
    // floating type, an auto parameter's the value's own, and kept by its bits (TypeTable::floatBits). Until 2026-11-08
    // no argument, codegen's "a template parameter whose value is not known here".
    const Ty* u = paramClass;
    if (!u || !u->isKnown() || u->kind == TyKind::Auto)
      u = v->type ? types.unqualified(types.stripRef(v->type)) : nullptr;
    if (!u || u->kind != TyKind::Float)
      return types.unknown(); // (a floating value for an integer parameter: no converted constant expression gives it)
    return types.valueType(u, TypeTable::floatBits(v->f, u->bits));
  }
  if (v->isAddress() || v->isMemberPointer())
  {
    // `Holder<&table>`, a function pointer or a pointer to a member that a constant holds: the declaration's address, as an
    // argument that names it makes it, of the parameter's type where that is one of its kind.
    if (!v->type)
      return types.unknown();
    const Ty* of = types.unqualified(v->type);
    if (paramClass && (paramClass->kind == TyKind::Pointer || paramClass->kind == TyKind::MemberPointer) && paramClass->kind == of->kind &&
        !types.isDependent(paramClass) && !mentionsUnknown(paramClass) && !containsAuto(paramClass))
    {
      if (!pointerArgumentFits(of, paramClass))
        return types.unknown(); // (an `int*` for a `Data (*)()`: a conversion no argument has)
      of = paramClass; // (an `i32 (*)()` for a function that is noexcept is one argument, whichever way it is given)
    }
    return addressArgument(*v->target, of);
  }
  if (v->kind != ConstValue::Kind::Int)
    return types.unknown(); // an object, a pointer into an array the evaluation made: never a number
  // Converted to the parameter's type; for an auto parameter, or none in sight, the value's own type. A value the
  // parameter's type cannot hold stays as it is, its own type's, which the checker reports where it is written
  // (Walker::checkValueArgumentsFit, bindExplicitArgs: a narrowing, which C++ refuses in a converted constant expression):
  // until 2026-12-04 `Bits<300>` for a u8 parameter was Bits<44>, silently.
  const Ty* of = paramType;
  const Ty* u = paramClass;
  if (u && (u->kind == TyKind::Pointer || u->kind == TyKind::MemberPointer) && v->type && (v->type->isArithmetic() || v->type->kind == TyKind::Enum))
    return types.unknown(); // (no number is a pointer)
  if (u && v->type && (v->type->isArithmetic() || isUnscopedEnum(types.unqualified(v->type))) && u->isArithmetic())
    if (const Ty* own = types.valueType(types.unqualified(v->type), v->i); !valueNarrowing(own, u).empty())
      return own;
  if (u && (u->isArithmetic() || u->kind == TyKind::Enum))
    v = constArith().convert(*v, u);
  else if (!u || !u->isKnown() || u->kind == TyKind::Auto)
    // (`N<nullptr>` and a null `const char*`'s are no N<0>)
    of = v->type && (v->type->isArithmetic() || v->type->kind == TyKind::Enum || v->type->kind == TyKind::Nullptr || v->type->kind == TyKind::Pointer ||
                     v->type->kind == TyKind::MemberPointer) ? types.unqualified(v->type) : types.intType();
  if (!v)
    return types.unknown();
  if (v->isFloat())
    // `twice<3>()` of `template<f32 V>`: the number's value, kept by its bits as a floating argument's is (C++ refuses the
    // conversion; kpp takes it, as it takes 0.5f for a double). Until 2026-12-22 always 0, silently.
    return types.valueType(u, TypeTable::floatBits(v->f, u->bits));
  return types.valueType(of, v->i);
}

// C++20 [lex.ext] 5: a string literal with a suffix, `"abc"_x`, is `operator""_x<"abc">()` where the name finds a
// string literal operator template ([over.literal] 5: one constant template parameter, of a class type, and no function
// parameter; Blender's `template<FixedString FStr> UString operator""_ustr()`), and `operator""_x("abc", 3)` otherwise.
// The parser writes the nodes of both (userLiteral), and the counts of the name's template arguments and of the call's
// arguments show one: set here by each walk of the call, and by an evaluation of a call no walk met, before they read it
// (the lookup a name's resolution makes, so the same in each, and again where an edit changes what it finds). Until
// 2026-12-07 always the second, which such a template takes no arguments of: "no operator""_ustr takes (const char[9],
// uint64)", 29,442 times in kpp's check of Blender's conversion.
void GlobalScope::Impl::chooseLiteralForm(CallExpr* c, Scope* scope, const LocalStack* locals, int depth)
{
  auto* callee = c && c->callee && c->callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(c->callee) : nullptr;
  if (!callee || callee->name.parts.size() != 1 || !callee->name.parts[0].templateArgs.data || !c->args.data)
    return;
  NamePart& part = callee->name.parts[0];
  NamePart plain = part; // (the name without the template argument, as the call's form looks it up)
  plain.templateArgs = {};
  plain.hasTemplateArgs = false;
  QualifiedName name = callee->name;
  name.parts = Span<NamePart>{&plain, 1};
  Lookup l = lookupQualified(name, scope, locals, depth + 1);
  auto stringLiteralTemplate = [&](Decl* d)
  {
    if (!d || d->kind != NodeKind::FunctionDecl || d->templateParams.size() != 1 || !static_cast<FunctionDecl*>(d)->params.empty())
      return false;
    Decl* p = d->templateParams[0];
    if (p->kind != NodeKind::TemplateParamDecl || static_cast<TemplateParamDecl*>(p)->isType || static_cast<TemplateParamDecl*>(p)->isPack)
      return false;
    const Ty* t = constantParamType(p, nullptr, nullptr, depth + 1);
    return t && types.unqualified(types.stripRef(t))->kind == TyKind::Class; // (`template<i32 N>` is none: C++ refuses it)
  };
  bool templateForm = stringLiteralTemplate(l.decl);
  if (l.overloads)
    for (const Entry& e : *l.overloads)
      templateForm = templateForm || stringLiteralTemplate(e.decl);
  part.templateArgs.count = templateForm ? 1 : 0;
  part.hasTemplateArgs = templateForm;
  c->args.count = templateForm ? 0 : 2;
  c->literalForms = 2;
}

auto GlobalScope::Impl::objectArgument(const ConstValue& v, int depth) -> const Ty*
{
  if (!v.isObject() || !v.type || !v.parts || depth > 32)
    return nullptr;
  std::vector<const Ty*> parts;
  for (const ConstValue& p : *v.parts)
  {
    const Ty* pt = p.type ? types.unqualified(p.type) : nullptr;
    if (p.isChangeable())
      return nullptr;
    if (p.isObject())
    {
      const Ty* inner = objectArgument(p, depth + 1);
      if (!inner)
        return nullptr;
      parts.push_back(inner);
    }
    else if (p.kind == ConstValue::Kind::Int && pt && (pt->isIntegral() || pt->kind == TyKind::Enum))
      parts.push_back(types.valueType(pt, p.i));
    else if ((p.isFloat() || p.isUnset()) && pt && pt->kind == TyKind::Float)
      parts.push_back(types.valueType(pt, TypeTable::floatBits(p.isFloat() ? p.f : 0.0, pt->bits))); // (by its bits, as a floating argument)
    else if (p.isUnset() && pt && (pt->isIntegral() || pt->kind == TyKind::Enum))
      parts.push_back(types.valueType(pt, 0));
    else
      return nullptr;
  }
  return types.objectValue(types.unqualified(v.type), Span<const Ty*>{parts.data(), uint32_t(parts.size())});
}

auto GlobalScope::Impl::argumentObject(const Ty* t, int depth) -> std::optional<ConstValue>
{
  if (!t || !t->isObjectValue() || depth > 32)
    return std::nullopt;
  std::vector<ConstValue> parts;
  for (const Ty* p : t->args)
  {
    if (p && p->isObjectValue())
    {
      std::optional<ConstValue> inner = argumentObject(p, depth + 1);
      if (!inner)
        return std::nullopt;
      parts.push_back(*inner);
    }
    else if (p && p->kind == TyKind::Value && !p->decl && types.unqualified(p->inner)->kind == TyKind::Float)
      parts.push_back(ConstValue::floating(TypeTable::floatOfBits(p->value, types.unqualified(p->inner)->bits), p->inner));
    else if (p && p->kind == TyKind::Value && !p->decl)
      parts.push_back(ConstValue::integer(p->value, p->inner));
    else
      return std::nullopt;
  }
  return ConstValue::object(t->inner, std::move(parts));
}

auto GlobalScope::Impl::functionSymbolId() -> uint32_t
{
  if (functionSymbol_ == UINT32_MAX)
    functionSymbol_ = symbols.intern("Function");
  return functionSymbol_;
}

auto GlobalScope::Impl::functionImplSymbolId() -> uint32_t
{
  if (functionImplSymbol_ == UINT32_MAX)
    functionImplSymbol_ = symbols.intern("FunctionImpl");
  return functionImplSymbol_;
}

auto GlobalScope::Impl::isLibraryFunction(const Decl* d, bool impl) -> bool
{
  if (!d || d->kind != NodeKind::ClassDecl || static_cast<const ClassDecl*>(d)->name.empty() ||
      static_cast<const ClassDecl*>(d)->name.last().symbol != (impl ? functionImplSymbolId() : functionSymbolId()))
    return false;
  Lookup l;
  return lookupInScope(stdlibScope(), impl ? functionImplSymbolId() : functionSymbolId(), l, 0) && (l.decl == d || (l.scope && l.scope->owner == d));
}

auto GlobalScope::Impl::isReferenceWrapper(const Ty* t) -> bool
{
  if (!t || t->kind != TyKind::Class || !t->decl || t->args.size() != 1)
    return false;
  if (referenceWrapperSymbol_ == UINT32_MAX)
    referenceWrapperSymbol_ = symbols.intern("ReferenceWrapper");
  Lookup l;
  return lookupInScope(stdlibScope(), referenceWrapperSymbol_, l, 0) && l.scope && l.scope->owner == t->decl;
}

auto GlobalScope::Impl::functionOfSignature(const Ty* signature) -> const Ty*
{
  if (!signature || signature->kind != TyKind::Function)
    return nullptr;
  Lookup implLookup;
  if (!lookupInScope(stdlibScope(), functionImplSymbolId(), implLookup, 0) || !implLookup.scope || !implLookup.scope->owner)
    return nullptr;
  std::vector<const Ty*> implArgs{signature->inner};
  for (const Ty* a : signature->args)
    implArgs.push_back(a);
  return types.classType(implLookup.scope->owner, Span<const Ty*>{implArgs.data(), uint32_t(implArgs.size())});
}

auto GlobalScope::Impl::initializerListDecl() -> Decl*
{
  if (initializerListSymbol_ == UINT32_MAX)
    initializerListSymbol_ = symbols.intern("InitializerList");
  Lookup l;
  if (lookupInScope(stdlibScope(), initializerListSymbol_, l, 0) && l.scope && l.scope->owner)
    return l.scope->owner;
  return nullptr;
}

auto GlobalScope::Impl::braceListDecl() -> Decl*
{
  if (Decl* library = initializerListDecl())
    return library;
  std::lock_guard lock(draftStorageMutex);
  if (!braceListStandIn_)
  {
    // (a class as getOrCreateTag makes one, with no scope: no lookup finds it, and a parameter never has its type)
    auto cd = std::make_unique<ClassDecl>();
    cd->kind = NodeKind::ClassDecl;
    cd->keyword = Kw::class_;
    NamePart& part = tagNames.emplace_back();
    part.symbol = symbols.intern("InitializerList");
    cd->name.parts = Span<NamePart>{&part, 1};
    braceListStandIn_ = cd.get();
    draftClasses.push_back(std::move(cd));
  }
  return braceListStandIn_;
}

auto GlobalScope::Impl::isInitializerList(const Ty* t) -> bool
{
  return t && t->kind == TyKind::Class && t->decl && t->decl == initializerListDecl();
}

auto GlobalScope::Impl::textDecl() -> Decl*
{
  if (textSymbol_ == UINT32_MAX)
    textSymbol_ = symbols.intern("Text");
  Lookup l;
  if (lookupInScope(stdlibScope(), textSymbol_, l, 0) && l.scope && l.scope->owner && l.scope->owner->kind == NodeKind::ClassDecl)
    return l.scope->owner;
  return nullptr;
}

auto GlobalScope::Impl::isText(const Ty* t) -> bool
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  return t && t->kind == TyKind::Class && t->decl && t->decl == textDecl();
}

auto GlobalScope::Impl::intrinsicOf(const FunctionDecl* f) -> int
{
  if (!f || f->body || !f->file || !f->file->isLibrary || f->name.empty() || f->name.last().symbol == UINT32_MAX)
    return 0;
  std::string_view n = symbols.name(f->name.last().symbol);
  return n == "kppEnumeratorName" ? 1 : n == "kppEnumTypeName" ? 2 : 0;
}

auto GlobalScope::Impl::callIntrinsicOf(const FunctionDecl* f) -> CallIntrinsic
{
  if (!f || !f->file || !f->file->isLibrary || f->templateParams.size() != 1 || f->params.size() != 1)
    return CallIntrinsic::None;
  std::call_once(callIntrinsicsOnce, [this]
  {
    auto isReference = [](const Type* t) { return t && (t->kind == NodeKind::LRefType || t->kind == NodeKind::RRefType); };
    // (the library scope's entries as indexed, read directly: no walk's lookup, whose dependencies this would join)
    for (auto [name, which] : {std::pair<const char*, CallIntrinsic>{"move", CallIntrinsic::Move}, {"forward", CallIntrinsic::Forward},
                               {"asConst", CallIntrinsic::AsConst}})
      if (const std::vector<Entry>* entries = stdlibScope()->find(symbols.intern(name)))
        for (const Entry& e : *entries)
        {
          if (!e.decl || e.decl->kind != NodeKind::FunctionDecl)
            continue;
          auto* d = static_cast<const FunctionDecl*>(e.decl);
          if (!d->file || !d->file->isLibrary || d->templateParams.size() != 1 || d->params.size() != 1 || d->trailingReturn ||
              d->templateParams[0]->kind != NodeKind::TemplateParamDecl)
            continue;
          auto* parameter = static_cast<const TemplateParamDecl*>(d->templateParams[0]);
          if (parameter->isType && !parameter->isPack && d->params[0]->kind == NodeKind::ParamDecl &&
              isReference(static_cast<const ParamDecl*>(d->params[0])->type) && isReference(d->returnType))
            callIntrinsics.push_back({d, which});
        }
  });
  for (const auto& [d, which] : callIntrinsics)
    if (d == f)
      return which;
  return CallIntrinsic::None;
}

auto GlobalScope::Impl::constIntrinsic(int which, FunctionDecl* f, const std::vector<ConstValue>& args, const Subst* subst, int depth) -> std::optional<ConstValue>
{
  const Ty* charPointer = types.pointer(types.qualified(types.charType(8, false), true, false));
  auto text = [&](std::string_view s)
  {
    std::vector<ConstValue> chars;
    for (char c : s)
      chars.push_back(ConstValue::integer(int64_t(static_cast<signed char>(c)), types.charType(8, false)));
    chars.push_back(ConstValue::integer(0, types.charType(8, false)));
    return ConstValue::pointer(charPointer, std::make_shared<const std::vector<ConstValue>>(std::move(chars)), 0);
  };
  if (which == 2)
  {
    const Ty* e = subst && !f->templateParams.empty() ? subst->find(f->templateParams[0]) : nullptr;
    if (!e || !e->isKnown() || types.isDependent(e))
      return std::nullopt;
    return text(types.toString(types.unqualified(e), &symbols));
  }
  if (args.size() != 1 || args[0].kind != ConstValue::Kind::Int || !args[0].type)
    return std::nullopt;
  const Ty* e = types.unqualified(types.stripRef(args[0].type));
  if (e->kind != TyKind::Enum || !e->decl || e->decl->kind != NodeKind::EnumDecl)
    return std::nullopt;
  LocalStack ofEnumeration(e->decl);
  const TypeContext ctx = contextOf(e->decl, ofEnumeration, nullptr);
  for (Decl* d : enumeratorsRead(static_cast<EnumDecl*>(e->decl)))
    if (d->kind == NodeKind::EnumeratorDecl)
      if (std::optional<ConstValue> v = constValueOfDecl(d, ctx, depth + 1);
          v && v->kind == ConstValue::Kind::Int && v->i == args[0].i)
        return text(symbols.name(static_cast<EnumeratorDecl*>(d)->name));
  return ConstValue::integer(0, charPointer);
}

auto GlobalScope::Impl::markTextClosure(const Decl* closure) -> void
{
  std::lock_guard lock(textClosuresMutex);
  textClosures.insert(closure);
}

auto GlobalScope::Impl::isTextClosure(const Ty* t) -> bool
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!t || t->kind != TyKind::Lambda || !t->decl)
    return false;
  std::lock_guard lock(textClosuresMutex);
  return textClosures.count(t->decl) != 0;
}

auto GlobalScope::Impl::holdsText(const Ty* t, int depth) -> bool
{
  if (!t || depth > 16 || !textDecl())
    return false;
  t = types.unqualified(types.stripRef(t));
  switch (t->kind)
  {
    case TyKind::Pointer: case TyKind::Array: return holdsText(t->inner, depth + 1);
    case TyKind::Lambda: return isTextClosure(t);
    case TyKind::Class:
      if (isText(t))
        return true;
      for (const Ty* a : t->args)
        if (holdsText(a, depth + 1))
          return true;
      return false;
    default: return false;
  }
}

auto GlobalScope::Impl::namesTextLast(FunctionDecl* f) -> bool
{
  if (f->params.empty())
    return false;
  Type* t = static_cast<ParamDecl*>(f->params[f->params.size() - 1])->type;
  while (t && (t->kind == NodeKind::LRefType || t->kind == NodeKind::ConstType))
    t = t->kind == NodeKind::LRefType ? static_cast<LRefType*>(t)->referenced : static_cast<ConstType*>(t)->inner;
  if (!t || t->kind != NodeKind::NamedType || static_cast<NamedType*>(t)->name.empty())
    return false;
  if (textSymbol_ == UINT32_MAX)
    textSymbol_ = symbols.intern("Text");
  return static_cast<NamedType*>(t)->name.last().symbol == textSymbol_;
}

auto GlobalScope::Impl::textParameterOf(const Ty* ft) -> size_t
{
  if (!ft || ft->kind != TyKind::Function || ft->args.empty() || ft->variadic || !isText(ft->args[ft->args.size() - 1]))
    return SIZE_MAX;
  return ft->args.size() - 1;
}

auto GlobalScope::Impl::libraryDecl(std::string_view name, NodeKind kind) -> Decl*
{
  Lookup l;
  if (!lookupInScope(stdlibScope(), symbols.intern(name), l, 0))
    return nullptr;
  if (kind == NodeKind::ClassDecl)
    return l.scope && l.scope->owner && l.scope->owner->kind == NodeKind::ClassDecl ? l.scope->owner : nullptr;
  return l.decl && l.decl->kind == kind ? l.decl : nullptr;
}

auto GlobalScope::Impl::isNothrowTag(const Ty* t) -> bool
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  return t && t->kind == TyKind::Class && t->decl && t->decl == libraryDecl("nothrow_t", NodeKind::ClassDecl);
}

auto GlobalScope::Impl::textType() -> const Ty*
{
  Decl* d = textDecl();
  return d ? selfType(d) : nullptr;
}

auto GlobalScope::Impl::textPieceOf(const Expr* e, const Ty* given) -> TextPieceKind
{
  TextPieceKind out;
  const Ty* t = given ? types.unqualified(types.stripRef(given)) : nullptr;
  if (!t || !t->isKnown() || types.isDependent(t) || mentionsUnknown(t))
    return out;
  auto thunk = [&](std::string_view name)
  {
    out.thunk = static_cast<FunctionDecl*>(libraryDecl(name, NodeKind::FunctionDecl));
    if (!out.thunk)
      out.error = "the standard library has no " + std::string(name) + " for a piece of a Text (Text.kpp, design.md 14)";
    return out;
  };
  std::string name = types.toString(t, &symbols);
  // The text a char type's C text is: 8 bits narrow, wchar_t the target's wide text (UTF-16 on Windows, UTF-32
  // elsewhere), char16_t UTF-16 and char32_t UTF-32 on every target, each written as UTF-8 (CharText::None: no char).
  enum class CharText { None, Narrow, Wide, Utf16, Utf32 };
  auto charText = [&](const Ty* c)
  {
    c = c ? types.unqualified(c) : nullptr;
    if (!c || c->kind != TyKind::Char)
      return CharText::None;
    if (c->isWchar())
      return CharText::Wide;
    return c->bits == 8 ? CharText::Narrow : c->bits == 16 ? CharText::Utf16 : c->bits == 32 ? CharText::Utf32 : CharText::None;
  };
  // A string literal (by its element: `"..."`, `L"..."`, `u"..."`, `U"..."`) or an array of chars: C text, to its first
  // zero (as C++'s `out << text`), written as UTF-8. (An array of wide chars, Unreal's `TCHAR Buffer[1024]`, since
  // 2026-11-27. Until 2026-12-07 every literal was narrow text, silently: `u"Generic"`, `L"Wide"` and `U"Utf32"` printed
  // `G`, `W` and `U`, the bytes up to their first zero; and char16_t's text on Linux, Unreal's TCHAR there, and char32_t's
  // on Windows were no piece.)
  const Ty* literal = e ? stringLiteralArray(e, given, types) : nullptr;
  if (const Ty* array = literal ? literal : t->kind == TyKind::Array ? t : nullptr)
    switch (charText(array->inner))
    {
      case CharText::Narrow: return thunk("appendCTextPiece");
      case CharText::Wide: return thunk("appendWideCTextPiece");
      case CharText::Utf16: return thunk("appendUtf16CTextPiece");
      case CharText::Utf32: return thunk("appendUtf32CTextPiece");
      case CharText::None: break;
    }
  if (t->kind == TyKind::Pointer || t->kind == TyKind::Nullptr)
  {
    // A char pointer: C text, to its first zero, a null one stopping (kovarex, 2026-11-16: "the most basic
    // thing to expect"; until then an error asking for StringView(p)); a wchar_t, char16_t or char32_t pointer the same
    // text as its array's (a wchar_t one Unreal's TCHAR text on Windows, `*Name` of an FString, since 2026-11-22; a
    // char16_t one there on Linux, since 2026-12-07). Any other pointer prints through address(p).
    const char* const pointerThunks[] = {nullptr, "appendCPointerPiece", "appendWideCPointerPiece", "appendUtf16CPointerPiece",
                                         "appendUtf32CPointerPiece"};
    if (const char* pointerThunk = t->kind == TyKind::Pointer ? pointerThunks[int(charText(t->inner))] : nullptr)
    {
      out.type = t;
      return thunk(pointerThunk);
    }
    out.error = "a pointer (" + name + ") is no piece of a Text: write address(p) for its address (design.md 14)";
    return out;
  }
  if (t->kind == TyKind::Array || t->kind == TyKind::Function || t->kind == TyKind::MemberPointer || t->kind == TyKind::Void)
  {
    out.error = name + " is no piece of a Text (design.md 14)";
    return out;
  }
  const Ty* string = nullptr;
  if (Decl* d = libraryDecl("String", NodeKind::ClassDecl))
    string = selfType(d);
  uint32_t appendTo = symbols.intern("appendTo");
  if (string && t->kind == TyKind::Class)
  {
    // Its own `void appendTo(String& out) const`, or a base's.
    MemberFunctions members = constMembersNamed(t, appendTo, 0);
    members.filter([](const FunctionDecl* f) { return (f->flags & DF_Const) && !(f->flags & DF_Static); });
    bool ambiguous = false;
    if (chooseMember(members, {types.lref(string)}, types.lref(types.qualified(t, true, false)), ambiguous) && !ambiguous)
    {
      out.type = t;
      return thunk("appendMemberPiece");
    }
  }
  if (string && t->kind != TyKind::Class)
  {
    // A built-in type's or an enumeration's appendTo, which the standard library writes as a
    // free `void appendTo(T value, String& out)` (design.md 14: the member of every type, the
    // program writing none of its own), taking the type itself: no promotion or conversion
    // reaches one (an unscoped enumeration prints as itself, never as the integer it converts to).
    FunctionDecl* f = constFreeFunction(appendTo, {types.lref(types.qualified(t, true, false)), types.lref(string)}, TypeContext{stdlibScope()}, true);
    const Ty* ft = f && f->file && f->file->isLibrary ? declaredTypeOf(f, nullptr, 0) : nullptr;
    const Ty* takes = ft && ft->kind == TyKind::Function && ft->args.size() == 2 ? types.unqualified(types.stripRef(ft->args[0])) : nullptr;
    if (takes && (!f->templateParams.empty() || takes == t))
    {
      out.type = t;
      return thunk("appendFreePiece");
    }
  }
  out.error = name + " has no appendTo, so it cannot be a piece of a Text (design.md 14)";
  return out;
}

auto GlobalScope::Impl::enumFromStrDecl() -> Decl*
{
  if (enumFromStrSymbol_ == UINT32_MAX)
    enumFromStrSymbol_ = symbols.intern("enumFromStr");
  Lookup l;
  if (lookupInScope(stdlibScope(), enumFromStrSymbol_, l, 0) && l.decl && l.decl->kind == NodeKind::FunctionDecl)
    return l.decl;
  return nullptr;
}

auto GlobalScope::Impl::optionalDecl() -> Decl*
{
  if (optionalSymbol_ == UINT32_MAX)
    optionalSymbol_ = symbols.intern("Optional");
  Lookup l;
  if (lookupInScope(stdlibScope(), optionalSymbol_, l, 0) && l.decl && l.decl->kind == NodeKind::ClassDecl && !l.decl->templateParams.empty())
    return l.decl;
  return nullptr;
}

auto GlobalScope::Impl::variantDecl() -> Decl*
{
  if (variantSymbol_ == UINT32_MAX)
    variantSymbol_ = symbols.intern("Variant");
  Lookup l;
  if (lookupInScope(stdlibScope(), variantSymbol_, l, 0) && l.decl && l.decl->kind == NodeKind::ClassDecl && !l.decl->templateParams.empty())
    return l.decl;
  return nullptr;
}

auto GlobalScope::Impl::strongOrderingDecl() -> Decl*
{
  if (strongOrderingSymbol_ == UINT32_MAX)
    strongOrderingSymbol_ = symbols.intern("strong_ordering");
  Lookup l;
  if (lookupInScope(stdlibScope(), strongOrderingSymbol_, l, 0) && l.scope && l.scope->owner)
    return l.scope->owner;
  return nullptr;
}

auto GlobalScope::Impl::orderingType() -> const Ty*
{
  Decl* d = strongOrderingDecl();
  return d ? types.classType(d, {}) : types.intType();
}

auto GlobalScope::Impl::typeInfoDecl() -> Decl*
{
  if (typeInfoSymbol_ == UINT32_MAX)
    typeInfoSymbol_ = symbols.intern("TypeInfo");
  Lookup l;
  if (lookupInScope(stdlibScope(), typeInfoSymbol_, l, 0) && l.scope && l.scope->owner)
    return l.scope->owner;
  return nullptr;
}

auto GlobalScope::Impl::isFunctionImpl(const Ty* t) -> bool
{
  if (!t || t->kind != TyKind::Class || !t->decl || t->decl->kind != NodeKind::ClassDecl)
    return false;
  const QualifiedName& n = static_cast<ClassDecl*>(t->decl)->name;
  return !n.empty() && n.last().symbol == functionImplSymbolId() && (!stdScope || (t->decl->file && t->decl->file->isLibrary));
}

auto GlobalScope::Impl::callableWith(const Ty* a, const Ty* impl, int depth) -> bool
{
  if (const FunctionSet* set = functionSetOf(a); set && set->own)
    a = set->own;
  a = types.decay(a);
  const Ty* fn = nullptr;
  if (a->kind == TyKind::Lambda || a->kind == TyKind::Function)
    fn = a;
  else if (a->kind == TyKind::Pointer && a->inner->kind == TyKind::Function)
    fn = a->inner;
  if (impl->args.empty())
    return true;
  size_t n = impl->args.size() - 1;
  std::vector<const Ty*> given(impl->args.begin() + 1, impl->args.end());
  const Ty* result = nullptr;
  // A lambda whose parameters take more than one number of arguments (a pack, a default argument) or are of the types that the
  // arguments give them: as a call has it.
  bool asCalled = false;
  if (LambdaExpr* l = fn && fn->kind == TyKind::Lambda ? lambdaOf(fn) : nullptr)
  {
    asCalled = !l->templateParams.empty();
    for (Decl* p : l->params)
      asCalled = asCalled || static_cast<ParamDecl*>(p)->isPack || static_cast<ParamDecl*>(p)->defaultValue;
  }
  if (asCalled)
  {
    if (!invocable(a, given, nullptr).value_or(true))
      return false;
  }
  else if (fn)
  {
    if (fn->variadic ? fn->args.size() > n : fn->args.size() != n)
      return false;
    for (size_t i = 0; i < fn->args.size(); ++i)
      if (conversionRank(impl->args[i + 1], fn->args[i], depth + 1) >= NotViable)
        return false;
  }
  // What the call gives converts to the Function's result ([func.wrap.func.con], Lvalue-Callable); one whose type is not
  // known here is left to the call.
  const Ty* wanted = impl->args[0];
  if (!wanted || !wanted->isKnown() || types.isDependent(wanted) || types.unqualified(wanted)->kind == TyKind::Void)
    return true;
  if (!invocable(a, given, &result).value_or(false) || !result || !result->isKnown() || types.isDependent(result) || containsAuto(result))
    return true;
  return conversionRank(result, wanted, depth + 1) < NotViable;
}

auto GlobalScope::Impl::isUndeducedClassTemplate(const Ty* t) -> bool
{
  if (!t || t->kind != TyKind::Class || !t->decl)
    return false;
  Span<Decl*> params = t->decl->templateParams;
  // (A class template declared in a class template has the enclosing instance's arguments first, its own after them,
  // ClassDecl::instanceParams: `When` named in a member of Parser<Gen> is When<Gen, C>, which until 2026-12-02 was no
  // template to deduce, and `auto w = When(prec, outer, f);` had no type.)
  size_t enclosing = enclosingParamCount(t->decl);
  if (params.empty() || t->args.size() != enclosing + params.size())
    return false;
  for (size_t i = 0; i < params.size(); ++i)
    if (t->args[enclosing + i] != types.param(params[i]))
      return false;
  return true;
}

auto GlobalScope::Impl::deducesClassArgs(const Lookup& l, const NamePart& last) -> bool
{
  // (In a member of Vec2, `Vec2<T>(1, 0)` and `Vec2(0, 1)` are Vec2<T>: until 2026-11-29 a template's own walk deduced
  // Vec2<int32> from the arguments, and that instance was checked, Unreal's TVector2<int32> and TVector4<int32> failing
  // their static assertions. The injected class name is found as a member of the class it names, as `This` is.)
  return !last.hasTemplateArgs && !(l.found == Found::Member && l.foundIn && l.decl && l.foundIn->owner == l.decl);
}

auto GlobalScope::Impl::deducesClassArgs(Type* written, Scope* scope, const LocalStack* locals, const Subst* subst, int depth) -> bool
{
  while (written && written->kind == NodeKind::ConstType)
    written = static_cast<ConstType*>(written)->inner;
  if (!written || written->kind != NodeKind::NamedType)
    return true;
  const QualifiedName& name = static_cast<NamedType*>(written)->name;
  if (name.empty() || name.typeQualifier)
    return true;
  if (name.last().hasTemplateArgs)
    return false;
  return deducesClassArgs(lookupQualified(name, scope, locals, depth + 1, subst), name.last());
}

auto GlobalScope::Impl::takesArgumentCount(const FunctionDecl* f, size_t count) -> bool
{
  return takesArgumentCount(f->params, (f->flags & DF_Variadic) != 0, count);
}

auto GlobalScope::Impl::takesArgumentCount(Span<Decl*> params, bool variadic, size_t count) -> bool
{
  const bool pack = std::any_of(params.begin(), params.end(), [](const Decl* p) { return static_cast<const ParamDecl*>(p)->isPack; });
  return count >= requiredCount(params) && (pack || variadic || count <= params.size());
}

auto GlobalScope::Impl::requiredCount(Span<Decl*> params) -> size_t
{
  size_t required = 0, plain = 0; // (plain: the parameters so far that are no pack)
  for (const Decl* p : params)
    if (const auto* pd = static_cast<const ParamDecl*>(p); !pd->isPack)
    {
      ++plain;
      if (!pd->defaultValue)
        required = plain;
    }
  return required;
}

auto GlobalScope::Impl::ellipsisTakes(const std::vector<const Ty*>& argTypes, size_t first) -> bool
{
  for (size_t i = first; i < argTypes.size(); ++i)
    if (argTypes[i] && argTypes[i]->isBraceList())
      return false;
  return true;
}

auto GlobalScope::Impl::betterCandidate(const DeductionCandidate& a, const DeductionCandidate& b, const std::vector<const Ty*>& argTypes) -> bool
{
  // Their conversions of the arguments first ([over.match.best] 2.1), as a call's candidates' (conversionOrder): one that takes any
  // argument worse is not the better. An object of a class derived from Array binds `Span(Array<T, N>&)` and
  // `Span(const Array<T, N>&)` alike as a conversion to its base, and the first takes it, adding no const ([over.ics.rank] 3.2.6),
  // where until 2026-12-02 the second, the more specialized, did: OpenTTD's `std::span span{collection}` of a TypedIndexContainer
  // was a span of const elements, silently.
  bool aBetter = false;
  // (null: C's `...`)
  auto taking = [](const DeductionCandidate& c, size_t i) { return i < c.type->args.size() ? c.type->args[i] : nullptr; };
  for (size_t i = 0; i < a.ranks.size() && i < b.ranks.size(); ++i)
  {
    const int order = conversionOrder(argTypes[i], taking(a, i), a.ranks[i], taking(b, i), b.ranks[i]);
    if (order > 0)
      return false;
    aBetter = aBetter || order < 0;
  }
  if (aBetter)
    return true;
  // Of two that match alike, the more specialized ([over.match.best] 2.5): `ScopedLock(AdoptLock, M&...)` over
  // `ScopedLock(M&...)` given adoptLock and two mutexes (the first declared won, which the second took only while `M&...`
  // decayed the const AdoptLock and could not bind it). Of two alike either way, the one whose constraints subsume the
  // other's (2.6): `template<Small U> G(U)` over `template<class U> G(U)` given a short. Then a guide before a constructor
  // (2.10), the copy before a constructor (2.11), and a constructor that is no template before one that is (2.12).
  if (a.f && b.f)
  {
    const bool aMore = moreSpecialized(a.f, b.f, argTypes.size(), nullptr, nullptr), bMore = moreSpecialized(b.f, a.f, argTypes.size(), nullptr, nullptr);
    if (aMore != bMore)
      return aMore;
    const bool aNarrower = constraintsSubsume(a.f, b.f), bNarrower = constraintsSubsume(b.f, a.f);
    if (aNarrower != bNarrower)
      return aNarrower;
  }
  if (a.guide != b.guide)
    return a.guide;
  if (!a.f || !b.f)
    return !a.f && b.f;
  return a.f->templateParams.empty() && !b.f->templateParams.empty();
}

auto GlobalScope::Impl::bestCandidate(const std::vector<DeductionCandidate>& candidates, const std::vector<const Ty*>& argTypes, std::string* tied) -> const Ty*
{
  const DeductionCandidate* best = nullptr;
  for (const DeductionCandidate& c : candidates)
    if (!best || betterCandidate(c, *best, argTypes))
      best = &c;
  auto text = [&](const DeductionCandidate& c)
  {
    std::string params;
    for (const Ty* p : c.type->args)
      params += (params.empty() ? "" : ", ") + types.toString(p, &symbols);
    return types.toString(c.result, &symbols) + " by " + (!c.f ? "its copy" : (c.guide ? "the deduction guide (" : "the constructor (") + params + ")");
  };
  for (const DeductionCandidate& c : candidates)
    if (&c != best && c.result != best->result && !betterCandidate(*best, c, argTypes))
    {
      if (tied)
        *tied = text(*best) + " and " + text(c);
      return nullptr;
    }
  if (best && !best->undecided.empty())
    reportCheckerError(best->f->file, best->f->token, best->undecided);
  return best ? best->result : nullptr;
}

auto GlobalScope::Impl::deduceFromGuides(ClassDecl* cls, const std::vector<const Ty*>& argTypes, bool copyInit, bool lists, const Subst* outer,
                                         std::vector<DeductionCandidate>& out) -> void
{
  auto it = guidesOf.find(cls);
  if (it == guidesOf.end())
    return;
  for (FunctionDecl* g : it->second)
  {
    if ((copyInit && (g->flags & DF_Explicit)) || !takesArgumentCount(g, argTypes.size()) || (lists && !isListConstructor(g, outer ? *outer : Subst{})))
      continue;
    const Ty* ft = declaredTypeOf(g, outer, 0);
    if (!ft || ft->kind != TyKind::Function)
      continue;
    Subst d = outer ? *outer : Subst{}; // (a member guide's: the enclosing instance's arguments, bound before deduction)
    if (!deducesCall(g, ft, argTypes, d))
      continue;
    // What deduction leaves takes its default (`template<typename T, typename U = f64> G(T) -> G<T, U>;`): until
    // 2026-11-29 such a guide was no candidate, and `G g(1)` took the constructor's G<i32, i32>.
    if (!fillDefaultTemplateArgs(g, d))
      continue;
    bool all = true;
    for (Decl* p : g->templateParams)
      all = all && d.find(p);
    if (!all)
      continue;
    // Its constraints (`template<Small U> G(U) -> G<Box<U>>;`, a requires clause): a guide whose
    // constraints do not hold is no candidate ([over.match.class.deduct] 1 as [over.match.viable] 3);
    // until 2026-11-08 they were never checked, G(2.5) took it.
    if (!constraintsHold(g, d))
      continue;
    // (its parameters' types and its target, as a function's type; until 2026-12-28 one that a trait or a member decides was not
    // asked: `Box(C, i32, std::EnableIf<isText<C>, i32>* = nullptr) -> Box<i8>` took any C)
    const Formed formed = typeForms(g, ft, d);
    if (formed == Formed::No)
      continue;
    // Its target and parameters as written, under the arguments deduced: a type transform of a parameter
    // (`Holder(U&&) -> Holder<std::RemoveCvRef<U>>`) is the parameter itself in the guide's own type, settled only when
    // the written type is converted with the parameter's argument, so until 2026-11-30 the guide's type with the
    // arguments put in made a Holder<i32&> of an i32 lvalue, a reference where C++ has a copy, silently, and a decltype
    // of a member of a parameter had no type (Unreal's `TStringView(CharRangeType&&) -> TStringView<TElementType_T<...>>`).
    const Ty* inst = declaredTypeOf(g, &d, 0);
    const Ty* result = inst && inst->kind == TyKind::Function ? types.unqualified(inst->inner) : nullptr;
    // (The class's arguments may pick a specialization: `Box<M...>` with one M is `Box<M>`'s instance.)
    if (!result || result->kind != TyKind::Class || !result->isKnown() || types.isDependent(result) || mentionsUnknown(result) ||
        (result->decl != cls && !primaryArgumentsOf(result, cls, 0)))
      continue;
    DeductionCandidate candidate{g, inst, result, {}, true, formed == Formed::Undecided ? undecidedConstant(g, d) : std::string()};
    if (candidateTakes(candidate, argTypes))
      out.push_back(std::move(candidate));
  }
}

auto GlobalScope::Impl::candidateTakes(DeductionCandidate& c, const std::vector<const Ty*>& argTypes) -> bool
{
  for (size_t i = 0; i < argTypes.size() && i < c.type->args.size(); ++i)
  {
    c.ranks.push_back(conversionRank(argTypes[i], c.type->args[i]));
    if (c.ranks.back() >= NotViable)
      return false;
  }
  // `template<typename T> G(T, ...) -> G<T>;`: C's `...` takes what the parameters leave, by the conversion that is worse than
  // any other, as a call's (chooseAmong).
  if (!c.f || !(c.f->flags & DF_Variadic))
    return true;
  c.ranks.resize(std::max(c.ranks.size(), argTypes.size()), 6);
  return ellipsisTakes(argTypes, c.type->args.size());
}

auto GlobalScope::Impl::classConstraintsHold(ClassDecl* cls, const Subst& d) -> bool
{
  OrdinaryLayout ordinary; // (constraintsHold's)
  for (Decl* p : cls->templateParams)
    if (std::optional<bool> holds = typeConstraintHolds(static_cast<TemplateParamDecl*>(p), cls, d, 1); holds && !*holds)
      return false;
  if (!cls->requiresClause)
    return true;
  std::optional<bool> holds = constraintValue(cls->requiresClause, cls, d);
  return !holds || *holds;
}

auto GlobalScope::Impl::deduceClassArgs(const Ty* primary, const std::vector<const Ty*>& argTypes, ClassInit init, const Ty* list, std::string* tied)
  -> const Ty*
{
  const bool copyInit = init != ClassInit::Direct;
  // (A class template only declared has no scope, and is deduced by its guides all the same: the library's Function, a
  // name for FunctionImpl, `Function f = [](int x) { return x; };`, and Tuple, whose specializations are the definitions.)
  Scope* s = classScopeOf(primary);
  ClassDecl* cls = s && s->owner && s->owner->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(s->owner)
                   : primary && primary->decl && primary->decl->kind == NodeKind::ClassDecl && !primary->decl->templateParams.empty()
                     ? static_cast<ClassDecl*>(primary->decl)
                     : nullptr;
  if (!cls)
    return nullptr;
  // A class template declared in a class template (`auto w = When(prec, outer, f);` in a member of Parser<Gen>, uLang's
  // SWhenExpr in CParser<SGenerateVst>): primary's first arguments are the enclosing instance's (ClassDecl::
  // instanceParams), bound before the constructors and guides deduce the class's own, and kept before them in the class.
  Subst outer;
  std::vector<const Ty*> outerArgs;
  if (size_t enclosing = enclosingParamCount(cls); enclosing && primary->args.size() >= enclosing)
  {
    Span<Decl*> params = effectiveParams(cls);
    for (size_t i = 0; i < enclosing && i < params.size(); ++i)
    {
      outer.pairs.push_back({params[i], primary->args[i]});
      outerArgs.push_back(primary->args[i]);
    }
  }
  // `Pairish p = Pairish<int, double>(1, 2.5);`, `Duration budget = Milliseconds(5);`: a value of
  // an instantiation of the same template gives its arguments (C++'s copy deduction candidate).
  if (argTypes.size() == 1 && argTypes[0])
    if (const Ty* a = types.unqualified(types.stripRef(argTypes[0])); a && a->kind == TyKind::Class && ((a->decl == cls && TypeTable::ofInstance(a)) || primaryArgumentsOf(a, cls, 0)))
      return a;
  // The library's Function from one callable, as C++'s deduction guides for std::function deduce it: a function (or a
  // pointer to one), a lambda, or a class whose one operator() is no template (`Function f = [base](int x) { return x +
  // base; };`, `Function g = &twice;`, `Function d = Doubler();`): Function<R(A...)>, which is FunctionImpl<R, A...>. A
  // generic lambda or a template or overloaded operator() has no one signature: no deduction, as in C++. (The guides
  // could not be the library's: Function is only declared, a name, and a closure type's operator() is no member kpp
  // names; thread C's GuiUtil had `std::function filter = [...](...) {...};`, 2026-11-11.)
  if (isLibraryFunction(cls, false) && argTypes.size() == 1 && argTypes[0])
  {
    const Ty* a = types.decay(types.unqualified(types.stripRef(argTypes[0])));
    const Ty* callee = a && (a->kind == TyKind::Lambda || a->kind == TyKind::Function) ? a
                       : a && a->kind == TyKind::Pointer && a->inner && a->inner->kind == TyKind::Function ? a->inner
                                                                                                           : nullptr;
    if (a && a->kind == TyKind::Class && !isFunctionImpl(a))
      if (const Lookup call = instanceMember(a, opSymbols[uint32_t(P::LParen)], 0);
          call.decl && call.decl->kind == NodeKind::FunctionDecl && (!call.overloads || call.overloads->size() == 1) && call.decl->templateParams.empty())
      {
        Subst classArgs = memberSubst(a, call.foundIn, 0);
        callee = settledFunctionType(static_cast<FunctionDecl*>(call.decl), classArgs.empty() ? nullptr : &classArgs);
      }
    if (callee && (callee->kind == TyKind::Lambda || callee->kind == TyKind::Function) && callee->inner && callee->inner->isKnown() &&
        !types.isDependent(callee) && !mentionsUnknown(callee))
    {
      Lookup implLookup;
      if (lookupInScope(stdlibScope(), functionImplSymbolId(), implLookup, 0) && implLookup.scope && implLookup.scope->owner)
      {
        std::vector<const Ty*> implArgs{callee->inner};
        for (const Ty* p : callee->args)
          implArgs.push_back(p);
        return types.classType(implLookup.scope->owner, Span<const Ty*>{implArgs.data(), uint32_t(implArgs.size())});
      }
    }
  }
  // The class's arguments from what d deduced: what it does not say takes its default, a pack is empty.
  auto argumentsFrom = [&](Subst& d, std::vector<const Ty*>& args)
  {
    LocalStack own(cls); // the parameters by name, for defaults that name earlier ones: each once its default is made
    bool all = true;
    for (Decl* p : cls->templateParams)
    {
      const Ty* t = d.find(p);
      if (!t && static_cast<TemplateParamDecl*>(p)->isPack)
      {
        t = types.pack({}); // (`NP p;` of `template<typename... T> struct NP`)
        d.pairs.push_back({p, t});
      }
      if (!t && static_cast<TemplateParamDecl*>(p)->defaultArg)
      {
        // `Tuple(mask, gap, id)` of `template<A, B = Nothing, C = Nothing, D = Nothing>`: what the
        // constructor does not deduce takes its default.
        TypeContext dctx = contextOf(cls, own, &d);
        t = templateArgument(static_cast<TemplateParamDecl*>(p)->defaultArg, p, dctx, 0);
        if (t && t->isKnown())
          d.pairs.push_back({p, t});
        else
          t = nullptr;
      }
      if (!t)
        all = false;
      else if (!spliceIfPack(t, args)) // `Box(M&... values)`: Box<int, double>, its elements
        args.push_back(t);
      own.push(static_cast<TemplateParamDecl*>(p)->name, p);
    }
    return all;
  };
  bool hasConstructor = false;
  std::vector<DeductionCandidate> candidates;
  std::vector<Decl*> parameters; // (a constructor's to deduce: the class's, then its own)
  auto fromConstructors = [&](const std::vector<const Ty*>& given, bool lists)
  {
    for (Decl* m : membersRead(cls))
    {
      if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Constructor))
        continue;
      hasConstructor = true;
      auto* ctor = static_cast<FunctionDecl*>(m);
      if (!takesArgumentCount(ctor, given.size()) || (lists && !isListConstructor(ctor, outer)))
        continue;
      const Ty* ft = declaredTypeOf(ctor, outer.empty() ? nullptr : &outer, 0);
      if (!ft || ft->kind != TyKind::Function)
        continue;
      // `T&&` of the class's own T is no forwarding reference here ([temp.deduct.call] 3), so it takes no lvalue but a
      // function: `Optional o(position)` is by `Optional(const T&)`, never an Optional<Position&> by `Optional(T&&)`.
      bool lvalueRefused = false;
      for (size_t i = 0; i < given.size() && !ctor->params.empty(); ++i)
      {
        const size_t p = std::min(i, size_t(ctor->params.size() - 1)); // (a pack's pattern for each of its elements)
        const Ty* pattern = p < ft->args.size() ? ft->args[p] : nullptr;
        lvalueRefused = lvalueRefused || (pattern && pattern->kind == TyKind::RRef && pattern->inner->kind == TyKind::Param &&
                                          std::find(cls->templateParams.begin(), cls->templateParams.end(), pattern->inner->decl) != cls->templateParams.end() &&
                                          given[i] && given[i]->kind == TyKind::LRef && given[i]->inner->kind != TyKind::Function);
      }
      if (lvalueRefused)
        continue;
      Subst d = outer;
      parameters.assign(cls->templateParams.begin(), cls->templateParams.end());
      parameters.insert(parameters.end(), ctor->templateParams.begin(), ctor->templateParams.end());
      const Span<Decl*> own{parameters.data(), uint32_t(parameters.size())};
      if (!deducesCall(own, ctor->params, ft->args, given, d))
        continue;
      // A constructor template whose own parameters the arguments leave undeduced (and without
      // a default) failed deduction: no candidate. `template<class PrototypeType> Set(StringView,
      // ValueT PrototypeType::*, ValueT)` given a Cast would read ValueT off the last argument.
      bool undeduced = false;
      for (Decl* tp : ctor->templateParams)
      {
        auto* param = static_cast<TemplateParamDecl*>(tp);
        undeduced = undeduced || (!d.find(tp) && !param->defaultArg && !param->isPack);
      }
      if (undeduced)
        continue;
      std::vector<const Ty*> args = outerArgs;
      if (!argumentsFrom(d, args))
        continue;
      // The constructor's own parameters deduction leaves take their defaults, which its constraint may name (until
      // 2026-11-29 it was checked without them and held: `Wrap w(2.5, 7)` took a constructor that takes no double).
      if (!fillDefaultTemplateArgs(ctor, d))
        continue;
      bindUndeducedPacksEmpty(ctor, d); // (`template<typename... Others> Tup(Tup<Others...>&&)` given a `const char*`: Tup<>&&)
      // `Box b = 5;`: an explicit constructor's guide is no candidate of a copy-initialization ([over.match.class.deduct]
      // 3; an unmarked one's too, design.md "Explicit by default", rule 5). (After the
      // class's defaults are in d: an explicit(cond) may read them.)
      if (copyInit && isExplicit(ctor, &d))
        continue;
      // The guide's constraints, the class template's and the constructor's ([over.match.class.deduct]
      // 1.1: `template<class T> requires Small<T> struct W { W(T); };` deduces nothing from a double);
      // until 2026-11-08 neither was checked.
      if (!classConstraintsHold(cls, d) || !constraintsHold(ctor, d))
        continue;
      const Formed formed = typeForms(ctor, ft, d);
      if (formed == Formed::No)
        continue;
      // The better of all that take the arguments, as a call's functions ([over.match.class.deduct] 1). Until 2026-12-22 the
      // first constructor decided: `GArray(type, size, noInitialization)` was a GArray whose allocator is a NoInitialization,
      // by `GArray(const CPPType&, i64, Allocator = {})`, not by the constructor that names the class (Blender).
      DeductionCandidate candidate{ctor, parametersFor(ctor, own, ft->args, d, ft->variadic), nullptr, {}, false,
                                   formed == Formed::Undecided ? undecidedConstant(ctor, d) : std::string()};
      if (!candidateTakes(candidate, given))
        continue;
      // (The arguments may pick a specialization: `W w(&a)` is W<int*>, an instance of W<T*> if there is one.)
      candidate.result = resolveSpecialization(types.classType(cls, Span<const Ty*>{args.data(), uint32_t(args.size())}), 0, true);
      candidates.push_back(std::move(candidate));
    }
  };
  const Subst* around = outer.empty() ? nullptr : &outer;
  // `L l = {1, 2, 3};`: the constructors and guides that take an InitializerList come first, given the list as their one
  // argument, and the elements are the others' arguments only where none of them takes it ([over.match.list] 1).
  if (list && list->isBraceList())
  {
    deduceFromGuides(cls, {list}, copyInit, true, around, candidates);
    fromConstructors({list}, true);
    if (!candidates.empty())
      return bestCandidate(candidates, {list}, tied);
  }
  deduceFromGuides(cls, argTypes, copyInit, false, around, candidates);
  fromConstructors(argTypes, false);
  // `Fixed f(derived);`, an object of a class that derives from Fixed<8>: the copy of that base ([over.match.class.deduct] 1.3).
  if (argTypes.size() == 1 && argTypes[0])
    if (const Ty* a = types.unqualified(types.stripRef(argTypes[0])); a && a->kind == TyKind::Class && !a->isBraceList() && a->decl != cls && !types.isDependent(a))
      if (Scope* scope = classScopeOf(a))
      {
        std::vector<const Ty*> bases;
        instantiationsOfBase(a, scope, cls, 0, bases);
        if (bases.size() == 1 && bases[0]->isKnown() && !types.isDependent(bases[0]))
        {
          DeductionCandidate copy{nullptr, types.function(bases[0], Span<const Ty*>{bases.data(), 1}, false), bases[0], {}, false};
          if (candidateTakes(copy, argTypes))
            candidates.push_back(std::move(copy));
        }
      }
  if (!candidates.empty())
    return bestCandidate(candidates, argTypes, tied);
  if (hasConstructor)
    return nullptr;
  // A class of no constructor has the guide of `C()`, and an aggregate that has no guide one that takes a list, in braces or in
  // parentheses, as its members do ([over.match.class.deduct] 1).
  Subst d = outer;
  std::vector<const Ty*> args = outerArgs, members;
  if (!argTypes.empty() && (init == ClassInit::Copy || guidesOf.find(cls) != guidesOf.end() || !deduceAggregateArgs(cls, argTypes, list, d, members)))
    return nullptr;
  if (!argumentsFrom(d, args) || !classConstraintsHold(cls, d))
    return nullptr;
  DeductionCandidate aggregate{nullptr, substitute(types.function(types.voidType(), Span<const Ty*>{members.data(), uint32_t(members.size())}, false), d), nullptr, {}, false};
  if (!candidateTakes(aggregate, argTypes))
    return nullptr;
  return resolveSpecialization(types.classType(cls, Span<const Ty*>{args.data(), uint32_t(args.size())}), 0, true);
}

auto GlobalScope::Impl::deduceAggregateArgs(ClassDecl* cls, const std::vector<const Ty*>& argTypes, const Ty* list, Subst& d, std::vector<const Ty*>& members)
  -> bool
{
  std::vector<VariableDecl*> fields;
  for (Decl* m : membersRead(cls))
    if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)))
      fields.push_back(static_cast<VariableDecl*>(m));
  const Subst outer = d;
  std::vector<std::pair<const Ty*, const Ty*>> open; // (the members and their elements that wait for what the others give: Subst::open)
  // Each element deduces by itself, as a call's argument, and all alike: `P{1, 2.5}` of `struct P { T a; T b; }` is no P<i32>.
  auto deduceFrom = [&](const Ty* member, const Ty* arg)
  {
    Subst one = outer;
    deduce(member, arg, one);
    members.push_back(member);
    if (one.open)
      open.push_back({member, arg});
    const bool told = arg && arg->isKnown() && !types.isDependent(arg) && !mentionsUnknown(arg);
    return (!one.failed || !told) && !mergeDeduction(cls->templateParams, outer, one, d);
  };
  auto deduceOpen = [&]
  {
    const Subst known = d;
    return std::all_of(open.begin(), open.end(), [&](const auto& waiting)
    {
      Subst one = outer;
      one.others = &known;
      deduce(waiting.first, waiting.second, one);
      return !one.failed && !mergeDeduction(cls->templateParams, outer, one, d);
    });
  };
  // Each element deduces as a function's argument does: a member not a reference decays it, so `Array{"a", "bc"}` holds const
  // char*, as std::array's deduction guide has it.
  auto passed = [&](const Ty* member, const Ty* arg) { return member->isReference() || !arg ? arg : types.decay(arg); };
  // `{.b = 1.5}`: the members that the list names.
  if (const Ty* names = list ? TypeTable::designatorsOf(list) : nullptr)
  {
    for (size_t i = 0; i < argTypes.size() && i < names->args.size(); ++i)
    {
      auto named = [&](const VariableDecl* f) { return !f->name.empty() && f->name.last().symbol == uint32_t(names->args[i]->value); };
      const auto field = std::find_if(fields.begin(), fields.end(), named);
      const Ty* fieldTy = field == fields.end() ? nullptr : declaredTypeOf(*field, outer.empty() ? nullptr : &outer, 0);
      if (!fieldTy || !fieldTy->isKnown() || !deduceFrom(fieldTy, passed(fieldTy, argTypes[i])))
        return false;
    }
    return argTypes.size() == names->args.size() && deduceOpen();
  }
  size_t next = 0;
  LocalStack own(cls);
  for (Decl* p : cls->templateParams)
    own.push(static_cast<TemplateParamDecl*>(p)->name, p);
  for (size_t i = 0; i < cls->bases.size() && next < argTypes.size(); ++i)
  {
    const ClassDecl::Base& b = cls->bases[i];
    if (b.isVirtual || b.access == Access::Private || b.access == Access::Protected || (b.access == Access::Default && cls->keyword == Kw::class_))
      return false; // not an aggregate
    const Ty* baseTy = convertType(b.type, TypeContext{lexicalScopeOf(cls), &own, outer.empty() ? nullptr : &outer}, 1);
    if (!baseTy || !baseTy->isKnown())
      return false;
    if (!b.isPack)
    {
      if (!deduceFrom(baseTy, argTypes[next++]))
        return false;
      continue;
    }
    if (i + 1 != cls->bases.size() || !fields.empty() || baseTy->kind != TyKind::Param || !baseTy->decl || d.find(baseTy->decl))
      return false; // a pack of bases before other elements: not deduced here
    std::vector<const Ty*> elements;
    for (; next < argTypes.size(); ++next)
    {
      if (!argTypes[next] || !argTypes[next]->isKnown() || argTypes[next]->isBraceList())
        return false;
      elements.push_back(types.decay(argTypes[next]));
      members.push_back(elements.back());
    }
    d.pairs.push_back({baseTy->decl, types.pack(Span<const Ty*>{elements.data(), uint32_t(elements.size())})});
  }
  for (size_t i = 0; i < fields.size() && next < argTypes.size(); ++i)
  {
    const Ty* fieldTy = declaredTypeOf(fields[i], outer.empty() ? nullptr : &outer, 0);
    if (!fieldTy || !fieldTy->isKnown())
      return false;
    Decl* bound = nullptr;
    if (i + 1 == fields.size() && fieldTy->kind == TyKind::Array && fields[i]->type && fields[i]->type->kind == NodeKind::ArrayType)
      if (Expr* size = static_cast<ArrayType*>(fields[i]->type)->size; size && size->kind == NodeKind::NameExpr)
        if (const QualifiedName& n = static_cast<NameExpr*>(size)->name; n.parts.size() == 1)
          for (Decl* p : cls->templateParams)
            if (auto* tp = static_cast<TemplateParamDecl*>(p); !tp->isType && !tp->isPack && tp->name == n.parts[0].symbol)
              bound = p;
    const bool listed = fieldTy->kind == TyKind::Array && argTypes[next] && argTypes[next]->isBraceList(); // `{{1, 2}}`
    if (!bound || (listed && next + 1 == argTypes.size()))
    {
      const Ty* member = listed ? types.rref(fieldTy) : fieldTy;
      if (!deduceFrom(member, passed(member, argTypes[next])))
        return false;
      ++next;
      continue;
    }
    // `T items[N]`: the elements go into the array (brace elision).
    int64_t count = int64_t(argTypes.size() - next);
    for (; next < argTypes.size(); ++next)
      if (!deduceFrom(fieldTy->inner, passed(fieldTy->inner, argTypes[next])))
        return false;
    const Subst known = d;
    Subst one = outer;
    one.others = &known;
    deduceBound(bound, count, one, 0);
    if (one.failed || mergeDeduction(cls->templateParams, outer, one, d))
      return false;
  }
  return !d.failed && next == argTypes.size() && deduceOpen(); // (else more elements than members)
}

auto GlobalScope::Impl::outsideTemplates(const Decl* d) -> bool
{
  if (d->attributes & ATTR_InstanceCopy)
    return false;
  for (const Decl* p = d->parent; p; p = p->parent)
    if (p->kind != NodeKind::NamespaceDecl &&
        (p->kind != NodeKind::ClassDecl || p->isTemplate || !p->templateParams.empty() || (p->attributes & ATTR_InstanceCopy)))
      return false;
  return true;
}

auto GlobalScope::Impl::appliedTemplate(const Ty* of, std::vector<const Ty*> args, int depth, TemplateUse* use) -> const Ty*
{
  Decl* cls = of->decl;
  if (!isTemplateItself(of) || (cls->flags & DF_Specialization))
    return types.unknown(); // (bound to an instance, not a template: what a template template parameter takes is a template)
  const Span<Decl*> params = effectiveParams(cls);
  args.insert(args.begin(), of->args.begin(), of->args.end()); // (a member's: the enclosing instance's arguments first)
  if (args.size() > params.size() && !static_cast<TemplateParamDecl*>(params[params.size() - 1])->isPack)
    args.resize(params.size());
  if (!types.isDependent(types.classType(cls, Span<const Ty*>{args.data(), uint32_t(args.size())})))
  {
    const size_t written = args.size();
    const bool complete = completeArguments(cls, of->args.size(), args, depth);
    noteUse(use, cls, boundTo(params, args), written, args);
    if (!complete)
    {
      if (use)
        use->arguments = TemplateUse::Arguments::Failed;
      return types.unknown();
    }
  }
  return resolveSpecialization(types.classType(cls, Span<const Ty*>{args.data(), uint32_t(args.size())}), depth + 1, true);
}

auto GlobalScope::Impl::appliedOpen(const Ty* bound, const std::vector<const Ty*>& written) -> const Ty*
{
  if (!bound || !(bound->isMemberTemplate() || (bound->kind == TyKind::Param && bound->decl && bound->args.empty())))
    return nullptr;
  std::vector<const Ty*> args; // (a pack's elements for `TT<Ts...>`)
  for (const Ty* a : written)
    if (!spliceIfPack(a, args))
      args.push_back(a);
  const Span<const Ty*> given{args.data(), uint32_t(args.size())};
  return bound->isMemberTemplate() ? types.dependentMember(bound->inner, uint32_t(bound->value), given)
         : bound->isElement()      ? types.withParts(bound, nullptr, given)
                                   : types.param(bound->decl, given);
}

auto GlobalScope::Impl::appliedParameter(Decl* param, const NamePart& part, const TypeContext& ctx, int depth) -> const Ty*
{
  std::vector<const Ty*> args;
  for (Node* a : part.templateArgs)
    args.push_back(templateArgument(a, nullptr, ctx, depth + 1));
  appendOwnDefaults(static_cast<TemplateParamDecl*>(param), args, ctx.subst, depth);
  const Ty* sub = ctx.subst ? ctx.subst->find(param) : nullptr;
  if (const Ty* applied = appliedOpen(sub, args))
    return applied;
  if (!sub || sub->kind != TyKind::Class || !sub->decl)
    return types.param(param, Span<const Ty*>{args.data(), uint32_t(args.size())});
  if (sub->decl->kind == NodeKind::UsingAliasDecl)
    return applyAliasTemplate(sub, args, depth, ctx.useOf(part)); // `Predicate<T>` with Predicate bound to an alias template
  // (`TT<Ts...>`: the pack's elements, as substitute gives them: Two<int, int>, not
  // Two<{int, int}>, which codegen could not bind a Two<int, int> to.)
  std::vector<const Ty*> spliced;
  for (const Ty* a : args)
    if (!spliceIfPack(a, spliced))
      spliced.push_back(a);
  appendOwnDefaults(static_cast<TemplateParamDecl*>(param), spliced, ctx.subst, depth);
  return appliedTemplate(sub, std::move(spliced), depth, ctx.useOf(part));
}

auto GlobalScope::Impl::typeOfTypeDecl(Decl* d, const Lookup& l, const NamePart& lastPart, const TypeContext& ctx, int depth,
                                       const TypeContext* writtenIn) -> const Ty*
{
  // The arguments written in lastPart are the naming code's: its names, its arguments (writtenIn), never the qualifier's
  // that ctx binds first for d's own type (spec templates/member_template_named_through_another_instance).
  const TypeContext& argsCtx = writtenIn ? *writtenIn : ctx;
  const std::vector<const Ty*>* given = argsCtx.given; // (made already: memberApplied)
  const size_t argCount = given ? given->size() : lastPart.templateArgs.size();
  TemplateUse* const use = ctx.useOf(lastPart);
  auto argumentAt = [&](size_t i, Decl* param, const Subst* earlier) -> const Ty*
  {
    if (!given)
      return templateArgument(lastPart.templateArgs[i], param, argsCtx, depth, earlier);
    const Ty* a = (*given)[i];
    const Ty* as = a && a->kind == TyKind::Value && !a->decl ? constantParamType(param, earlier, nullptr, depth) : nullptr;
    return as ? valueArgumentAs(a, as) : a;
  };
  auto isExpansion = [&](size_t i)
  { return given ? (*given)[i] && standsForAny((*given)[i]) : lastPart.templateArgs[i] && lastPart.templateArgs[i]->kind == NodeKind::PackType; };
  // ctx's arguments with the packs of the class that declares d whole (withPacksWhole), for its member aliases, typedefs and
  // enumerations: `using VariantType = TVariant<Ts...>;` named in `{ &TVariantLoadFromArchiveCaller<Ts, VariantType>::Load... }`
  // is TVariant<bool, FString> for each element. Until 2026-12-02 it was TVariant<bool>, ..., one element's: the constant chose
  // another class's function, silently (spec templates/member_alias_in_an_expansion_has_the_packs_whole). (A namespace's alias
  // template has ctx's arguments as they are.)
  auto classPacksWhole = [&ctx, d](Subst& storage) {
    const Span<Decl*> own = classParamsOf(d);
    return withPacksWhole(ctx, storage, &own);
  };
  switch (d->kind)
  {
    case NodeKind::ClassDecl:
    {
      // Use the definition (the scope owner) so that all mentions share one decl.
      Decl* def = l.scope && l.scope->owner && l.scope->kind == ScopeKind::Class ? l.scope->owner : d;
      // A specialisation, picked for its scope because the primary template has no definition
      // (`template<typename...> struct IndexInTemplateList;` beside partial specialisations):
      // the arguments are the primary's, and they select the specialisation (or none). Without arguments the name is the
      // template's too, whose guides deduce them (until 2026-12-22 `Box(1, 2.5)` of a Box with no definition but its
      // specializations was taken for the first of them, an error).
      bool noPrimary = false;
      if ((def->flags & DF_Specialization) && l.overloads)
      {
        if (Decl* primary = primaryOf(*l.overloads))
          def = primary;
        else
          noPrimary = lastPart.hasTemplateArgs;
      }
      std::vector<const Ty*> args;
      Span<Decl*> params = noPrimary ? Span<Decl*>{} : effectiveParams(def);
      // The arguments of the class around the code, which its own name (its injected name, `This`, a base's found in it)
      // and a class nested in it take: in a pack expansion's pattern its packs whole (withPacksWhole), as C++'s injected
      // class name has them expanded already, never the element of an expansion around it. Until 2026-11-29
      // `static_cast<const Holder&>(this).get<Is>()...` in `template<u32... Is, typename... Ts> struct Holder<Seq<Is...>,
      // Ts...>` named Holder<0, i32>, a class of one element (Unreal's UE::Zip: its elements' types were unknown).
      Subst wholeOwn;
      const Subst* own = withPacksWhole(ctx, wholeOwn);
      if (!lastPart.hasTemplateArgs && !params.empty() && l.found == Found::Member && l.foundIn && l.foundIn == def->ownScope &&
          depth < 32)
      {
        // `using super = TargeterWithOwner;` in a class deriving from TargeterWithOwner<Entity,
        // Robot, 7>, or in a class nested in one: the base's injected class name, found in the
        // base, names that instance.
        if (const Ty* base = baseInstanceAround(l.foundIn, ctx, own, lastPart.symbol, depth))
          return base;
      }
      // A class template declared in a class template (`IteratorBase<ValueType>` in a member of
      // Heap<ValueType, Tag>): the instance has the enclosing instance's arguments first, as the
      // context binds the enclosing template's parameters (the parameters themselves where it
      // binds none: a mention in the template), then the ones written, its own.
      size_t enclosing = noPrimary ? 0 : enclosingParamCount(def);
      for (size_t i = 0; i < enclosing; ++i)
        args.push_back(own && own->find(params[i]) ? own->find(params[i]) : types.param(params[i]));
      if (argCount == 1 && isLibraryFunction(def, false))
      {
        // The library's `Function<R(Args...)>`: the compiler takes the signature apart, the
        // class behind it is FunctionImpl<R, Args...> (stdlib/core/Function.kpp). (A program's own Function<R(Args...)> is
        // the class it declares: until 2026-12-22 the library's as well, silently.)
        const Ty* signature = argumentAt(0, nullptr, nullptr);
        if (signature && signature->kind == TyKind::Function)
        {
          Lookup implLookup;
          if (lookupInScope(stdlibScope(), symbols.intern("FunctionImpl"), implLookup, 0) && implLookup.scope && implLookup.scope->owner)
          {
            std::vector<const Ty*> implArgs{signature->inner};
            for (const Ty* a : signature->args)
              implArgs.push_back(a);
            return types.classType(implLookup.scope->owner, Span<const Ty*>{implArgs.data(), uint32_t(implArgs.size())});
          }
        }
      }
      EarlierArguments earlier; // (the enclosing instance's first)
      for (size_t k = 0; k < enclosing; ++k)
        earlier.add(params[k], args[k]);
      // An expansion among them whose elements are not known stands for as many as its pack will have: `Fixed<T, extra...>` of
      // `template<typename T, i32 count, i32 alignment = -1> struct Fixed` leaves no parameter yet. Until 2026-12-23 the defaults
      // were added behind it, so `template<typename T, i32... extra> struct IsFixed<Fixed<T, extra...>>` was never taken for a
      // Fixed<i8, 2, 4>, and had one extra, not two, for a Fixed<i8, 2>, silently.
      bool open = false;
      bool expanded = false;
      for (size_t i = 0; i < argCount; ++i)
      {
        Decl* param = enclosing + i < params.size() ? params[enclosing + i] : nullptr;
        if (!param && params.size() > enclosing && static_cast<TemplateParamDecl*>(params[params.size() - 1])->isPack)
          param = params[params.size() - 1]; // the pack takes the rest
        const Ty* a = argumentAt(i, param, earlier.get());
        const bool expansion = isExpansion(i);
        expanded = expanded || expansion;
        if (a && a->kind == TyKind::Pack)
        {
          open = open || std::any_of(a->args.begin(), a->args.end(), standsForAny);
          args.insert(args.end(), a->args.begin(), a->args.end()); // `FunctionImpl<R, Args...>` inside the template: the elements
        }
        else
        {
          open = open || expansion;
          args.push_back(a);
        }
        earlier.add(param, a);
      }
      const size_t written = args.size();
      if (!open && (args.size() > enclosing || (lastPart.hasTemplateArgs && params.size() > enclosing)))
      {
        // Parameters not written take their defaults, which may use the earlier arguments
        // (`Less<>`: all of them).
        for (size_t i = args.size(); i < params.size(); ++i)
        {
          // (its own, or another declaration's of the template, in terms of that one's parameters: until 2026-11-10 a
          // default written only before the definition was not taken, `Def<char>` codegen's "the member b has an unknown
          // type")
          Decl* holder = static_cast<TemplateParamDecl*>(params[i])->defaultArg ? def : i >= enclosing ? templateDefaultHolder(def, i - enclosing) : nullptr;
          if (!holder)
            break;
          auto named = [&](size_t k) { return k < enclosing || holder == def ? params[k] : holder->templateParams[k - enclosing]; };
          auto* p = static_cast<TemplateParamDecl*>(named(i));
          Subst s;
          LocalStack own(holder); // the parameters by name: `= Less<K>` names an earlier one
          for (size_t k = 0; k < i; ++k)
          {
            s.pairs.push_back({named(k), args[k]});
            own.push(static_cast<TemplateParamDecl*>(named(k))->name, named(k));
          }
          TypeContext dctx = contextOf(holder, own, &s);
          args.push_back(defaultArgument(p, holder, dctx, depth + 1)); // (another declaration's: a step of depth, as a hop through a name is)
        }
      }
      // (an expansion's elements, too many or too few: `Row<Ts...>` of a Row of two parameters. Arguments written one by one are
      // the walk's error, checkTemplateArgumentCount.)
      if (expanded && !open && !noPrimary && !countFits(params, args.size()))
        return types.unknown();
      // `Signal<>` of `template<typename... Args>`: written, its pack empty (no arguments at all).
      bool emptyPack = lastPart.hasTemplateArgs && params.size() == enclosing + 1 && static_cast<TemplateParamDecl*>(params[enclosing])->isPack;
      if (args.size() == enclosing && params.size() > enclosing && !emptyPack)
      {
        // A specialization's injected class name in a class derived from it (`Traits` in `struct D : Traits<f32>`, the lookup's
        // injectedOf): that class, an explicit specialization's, or the instance of a partial specialization the base names.
        // (Two bases' classes of the template, injectedAlso: no class, beside the walk's error that the name is ambiguous.)
        if (!lastPart.hasTemplateArgs && l.injectedAlso)
          return types.unknown();
        if (!lastPart.hasTemplateArgs && l.injectedOf && l.injectedOf->owner && l.injectedOf->owner->kind == NodeKind::ClassDecl && depth < 32)
        {
          if (effectiveParams(l.injectedOf->owner).empty())
            return selfType(l.injectedOf->owner);
          if (const Ty* base = baseInstanceAround(l.injectedOf, ctx, own, lastPart.symbol, depth))
            return base;
        }
        // In a specialization of the template its name, unwritten arguments, is that specialization's
        // (`Spec self;` in a member of `Spec<T*>`, where lookup finds the primary: a specialization's
        // own scope holds no name of its own, as `Spec<int>` there means the template).
        if (!lastPart.hasTemplateArgs)
          for (Scope* s = ctx.scope; s; s = s->parent)
            if (s->owner && s->owner->kind == NodeKind::ClassDecl && (s->owner->flags & DF_Specialization) &&
                specializes(static_cast<ClassDecl*>(s->owner), def))
            {
              const Ty* self = selfType(s->owner);
              return self && own ? substitute(self, *own) : self;
            }
        // Injected class name inside its own template, or a dependent mention: keep parameters. A pack bound to its elements
        // gives them, as the instance's own type has them (substitute splices them; a pack before another parameter stays one
        // argument there, and here). Until 2026-11-29 `Row` in Row<i32, f64, u8> was Row<i32, [f64, u8]>, another type
        // printed alike: `std::isSame<Row, Row<T, Ts...>>` and `std::isSame<This, Row<T, Ts...>>` were false, silently,
        // `const Row* self = &this;` did not convert, and Unreal's TVariant's `const_cast<TVariant*>(&this)->TryGet<U>()`
        // reached a storage whose sizes were no constants.
        args.clear();
        const size_t first = argumentPerParameter(def) ? params.size() : enclosingArgCount(def);
        for (size_t i = 0; i < params.size(); ++i)
        {
          Decl* p = params[i];
          const Ty* a = own && own->find(p) ? own->find(p) : types.param(p);
          if (i >= first && a && a->kind == TyKind::Pack && static_cast<TemplateParamDecl*>(p)->isPack)
            args.insert(args.end(), a->args.begin(), a->args.end());
          else
            args.push_back(a);
        }
      }
      normalizeValueArgs(params, args, depth);
      if (use && !open && !noPrimary && lastPart.hasTemplateArgs)
        noteUse(use, def, boundTo(params, args), written, args);
      // `Nest<I - 1, T*>` in a member of Nest's primary: the injected class name, written with
      // arguments, names the template, whose specialisations they may pick (where it is declared).
      Lookup entries = l;
      if (!entries.overloads && lastPart.hasTemplateArgs && (def->attributes & ATTR_Specialized) && lastPart.symbol != UINT32_MAX)
        if (Lookup home; lookupAtDeclaration(def, lastPart.symbol, home, depth + 1, false) && home.overloads)
          entries = home;
      // The primary's instance these arguments name, whose match is cached as resolveSpecialization's is (the same answer:
      // the specialization, unknown for an argument not worked out, or the instance itself), for known arguments. Until
      // 2026-12-01 each conversion of a written name matched anew, every pattern deduced from the arguments whole: OpenTTD's
      // network command dispatch table, 146 commands by 27 callbacks, each instance converting `std::tuple_element_t<Tcb,
      // decltype(_callback_tuple)>` (TupleElement of a const Tuple of 27 function pointers) and CallbackArgsHelper's
      // arguments, took OpenTTD's check to 354 s (12.7 s with this, and lookupWritten's and the type table's answers kept).
      const Ty* whole = noPrimary ? nullptr : types.classType(def, Span<const Ty*>{args.data(), uint32_t(args.size())});
      // (Matched among the specializations resolveSpecialization's lookup finds: the same answer only then.)
      bool cacheable = whole && (def->attributes & ATTR_Specialized) && whole->isKnown() && !types.isDependent(whole) && !mentionsUnknown(whole);
      if (cacheable)
      {
        Lookup home;
        const QualifiedName& name = static_cast<ClassDecl*>(def)->name;
        cacheable = !name.empty() && lookupAtDeclaration(def, name.last().symbol, home, 1) && home.overloads && home.overloads == entries.overloads;
      }
      const Ty* cached = nullptr;
      if (cacheable)
        if (const Specialization* hit = cachedSpecialization(whole); hit && cachedNestingFits(hit->needed))
        {
          replayUses(hit->uses);
          cached = hit->type;
        }
      if (cached && cached != whole)
        return cached;
      if (!cached && (!params.empty() || noPrimary) && (!enclosing || (def->attributes & ATTR_Specialized)))
      {
        // A member template's specialisations are matched by its own arguments, the enclosing instance's bound to the
        // enclosing template's parameters: `Outer<i32>::Impl<f64, false>` is `template<typename T> struct Impl<T, false>` of
        // Outer<R>, T f64 and R i32, whose members may name R. Until 2026-11-30 no class, rather than the primary's (Unreal's
        // TTaskDelegate, its TTaskDelegateImpl<TCallableType, false>).
        Subst outer;
        for (size_t i = 0; i < enclosing && i < args.size(); ++i)
          outer.pairs.push_back({params[i], args[i]});
        std::vector<const Ty*> ownArgs(args.begin() + std::min(enclosing, args.size()), args.end());
        // As if asked from the top, whoever asks from how deep (a type nested 20 deep picked the
        // primary template: the match's own bounds counted from the asker's depth); a level as a
        // cached computation is (CachedEvaluation), which bounds a recursion through matches.
        CollectUses collected;
        CachedEvaluation level;
        if (!level.ok)
          return types.unknown();
        if (!stackRoomLeft()) // (its constraints' signatures start afresh)
          return evaluationTrip(levelsTooDeep()), types.unknown();
        SignaturesOfItsOwn signatures;
        const Ty* spec = matchSpecialization(entries, ownArgs, 1, nullptr, enclosing ? &outer : nullptr);
        // An argument the checker could not work out (`TAndValue<TIsPODType<T>::Value>` of an `__is_pod` kpp has not, no
        // constant): which of the template's classes it names is not known, so none, never the primary template (until
        // 2026-11-30 the primary, silently: Unreal's TCallTraits passed a TUniquePtr by value, TAndValue's primary being true).
        const Ty* result = spec ? spec : (def->attributes & ATTR_Specialized) && argsUndecided(args) ? types.unknown() : whole;
        if (cacheable && !level.tripped() && !level.cutFromOutside())
          cacheSpecialization(whole, result, collected.uses, level.needed());
        if (result != whole && result)
          return result; // a full specialisation is its own class; a partial one keeps its own parameters' arguments
      }
      if (noPrimary && !argsDependent(args))
        return types.unknown(); // specialisations only, none for these arguments: no class
      return types.classType(def, Span<const Ty*>{args.data(), uint32_t(args.size())});
    }
    case NodeKind::EnumDecl:
    {
      Decl* def = l.scope && l.scope->owner && l.scope->kind == ScopeKind::Enum ? l.scope->owner : d;
      if (!def->templateParams.empty() && lastPart.hasTemplateArgs)
      {
        // An enumeration template (`template<class Tag> enum class NamedBool : u8`, design.md 8.4): the arguments
        // written, each enumeration of them a type of its own (`NamedBool<A>` is not `NamedBool<B>`); the name alone
        // in its own body is the instance it is in (enumTypeIn, below).
        Span<Decl*> params = def->templateParams;
        std::vector<const Ty*> args;
        for (size_t i = 0; i < argCount && i < params.size(); ++i)
        {
          EarlierArguments earlier = EarlierArguments::of(params, Span<const Ty* const>{args.data(), uint32_t(args.size())});
          args.push_back(argumentAt(i, params[i], earlier.get()));
        }
        if (args.size() != params.size() || argCount != params.size())
          return types.unknown();
        normalizeValueArgs(params, args, depth);
        return types.enumType(def, Span<const Ty*>{args.data(), uint32_t(args.size())});
      }
      if (namesTemplateAlone(def, l, lastPart, ctx.scope))
        return types.refused(); // (nothing deduces an enumeration's arguments)
      // (`Kind` of a class template in the pattern of an expansion over its pack: the instance's. Until 2026-12-23 an enumeration
      // of each element's class, whose enumerators had the values of a pack of one, or no constant)
      Subst around;
      return enumTypeIn(def, substOf(def, ctx, around));
    }
    case NodeKind::TemplateParamDecl:
      return parameterNamed(d, ctx);
    case NodeKind::UsingAliasDecl:
    {
      auto* u = static_cast<UsingAliasDecl*>(d);
      if (!u->templateParams.empty())
      {
        // An alias template: its type with the written arguments (and defaults) substituted.
        Span<Decl*> params = u->templateParams;
        // A member alias template's arguments, defaults and type: the class's arguments, its packs whole, its own arguments written
        // in the pattern. (Until 2026-12-02 the defaults had none, `template <typename U, typename V = T> using With =
        // Pair<U, V>;` was Pair<U, T> with T unbound, codegen's "a class not instantiated yet": spec
        // templates/member_alias_template_default_names_the_class_parameter. Until 2026-12-29 the written ones had none for the
        // types of their constant parameters: of `template <T V> using Of = Held<V>;` in Outer<i64> `Outer<i64>::Of<5>` was an
        // int32's Held, silently, and a test whether a member forms `template <typename U, T U::*> using Has` was answered without
        // T: spec templates/a_constant_of_a_member_template_has_the_type_that_its_class_gives.) Not the arguments of another use of
        // the alias that this one stands in: until 2026-12-24 a default was taken from there, SILENTLY (spec
        // templates/alias_template_s_default_argument_in_its_own_use).
        Subst s;
        Subst whole;
        s.addAround(classPacksWhole(whole), params);
        std::vector<const Ty*> args;
        for (size_t i = 0; i < params.size(); ++i)
        {
          if (static_cast<TemplateParamDecl*>(params[i])->isPack)
          {
            // `template<typename... T> using PlusOne = Count<int, T...>`: the pack is the rest of
            // the arguments, none for `PlusOne<>`, an argument's pack spliced (`PlusOne<U...>`).
            // It took the first argument alone: `Same<char, short>` was Count<char>.
            std::vector<const Ty*> rest;
            for (size_t k = i; k < argCount; ++k)
              if (const Ty* a = argumentAt(k, params[i], &s); !spliceIfPack(a, rest))
                rest.push_back(a);
            args.push_back(types.pack(Span<const Ty*>{rest.data(), uint32_t(rest.size())}));
            s.pairs.push_back({params[i], args.back()});
            break;
          }
          if (i >= argCount)
            break;
          args.push_back(argumentAt(i, params[i], &s));
          s.pairs.push_back({params[i], args.back()});
        }
        const size_t written = args.size();
        LocalStack own(u); // the alias's parameters, found by name while its type is converted, by a default those before it
        for (Decl* param : params)
        {
          auto* p = static_cast<TemplateParamDecl*>(param);
          if (args.size() < params.size() && params[args.size()] == p && (p->defaultArg || p->isPack))
          {
            // `= Less<K>`: K is an earlier parameter, bound in s. (A pack behind a default that was taken has no elements.)
            TypeContext dctx = contextOf(u, own, &s);
            args.push_back(p->isPack ? types.pack(Span<const Ty*>{}) : defaultArgument(p, u, dctx, depth + 1));
            s.pairs.push_back({p, args.back()});
          }
          own.push(p->name, p);
        }
        if (!given && !lastPart.hasTemplateArgs && args.size() < params.size())
          return types.refused(); // (`Same` for `Same<i32>`: until 2026-12-28 the alias's type with its own parameter in it)
        TypeContext actx = contextOf(u, own, &s);
        // An argument that does not form, the arguments otherwise known, leaves the alias none, though its type may not
        // name it (`VoidT<decltype(f(declv<Ts>()...))>`, CWG 1558): a substitution failure where one is asked for.
        // Until 2026-11-10 the alias's type, so the detection idiom in a defaulted template argument always held.
        noteUse(use, u, s, written, args);
        if (argumentsFormed(args) == TemplateUse::Arguments::Failed && args.size() >= argCount)
          return types.unknown();
        // As a declared type is (declaredTypeOf): as if asked from the top, a level of its own.
        CachedEvaluation level;
        if (!level.ok)
          return types.unknown();
        return convertType(u->type, actx, 0);
      }
      // An alias local to a function body, named as a qualifier (`PrototypeType::IDType` after
      // `using PrototypeType = ListType::ThePrototypeType;` in a generic lambda): its type where
      // it is named, as convertType has a local alias named alone; the declaration's own context
      // does not see a lambda's template parameters (the body's declarations belong to the
      // enclosing function).
      if (LocalContext room; ctx.locals && !ctx.locals->items.empty() && d->parent && d->parent->kind == NodeKind::FunctionDecl)
        return convertType(u->type, contextOfLocal(d, ctx, room), depth + 1);
      // One outside every template (`using LabelString = SizeLimitedString<MAXIMUM_LABEL_SIZE>;` at namespace scope): its own
      // declared type, kept with what computing it read (declaredTypeOf with no arguments), wherever it is named. Until
      // 2026-12-14 an instance that named it had the type computed again under its arguments, which kept none of what that
      // read: the constant was read outside any recorded unit where the code generator asked first (a local of the type in an
      // instance's function), and a compile server built an edit of the constant from scratch ("the evaluator read a changed
      // constant outside any recorded unit": spec kpp/server_alias_of_an_edited_constant_named_in_template_code_is_incremental).
      if (outsideTemplates(d))
        return declaredTypeOf(d, nullptr, depth + 1);
      // (Under the instantiation's arguments, if any, and those alone: until 2026-12-29 with those of the code that names it, for
      // which `typename Named<T>::Rule` of a `using Rule = decltype([](T a) {...});` had another closure than Named<T>'s own
      // members have, SILENT where it was compared with them.)
      Subst whole, own;
      return declaredTypeOf(d, argumentsAround(d, classPacksWhole(whole), own), depth + 1);
    }
    case NodeKind::VariableDecl:
      if (d->flags & DF_Typedef)
      {
        // A typedef local to a function body named as a qualifier, as an alias is above (`typedef L::ThePrototypeType T;` in
        // a generic lambda: until 2026-12-02 its declaration's own context, which does not see the lambda's template
        // parameters, so no type, and a requires-expression over `const T&` was false, silently).
        if (LocalContext room; ctx.locals && !ctx.locals->items.empty() && d->parent && d->parent->kind == NodeKind::FunctionDecl)
          return convertType(static_cast<VariableDecl*>(d)->type, contextOfLocal(d, ctx, room), depth + 1);
        Subst whole, own;
        const Subst* around = outsideTemplates(d) ? nullptr : argumentsAround(d, classPacksWhole(whole), own);
        const Ty* t = declaredTypeOf(d, around, depth + 1); // (as an alias's, above)
        // An imported C header's typedef of a name kpp builds in (int64_t, uint64_t, size_t,
        // ptrdiff_t, intptr_t, uintptr_t, intmax_t, uintmax_t) is kpp's own type where the two agree in width and
        // signedness (thread B, 2026-11-05: design.md, "Targets and hosts"): glibc's `typedef long
        // int64_t;` and `typedef unsigned long size_t;` on LP64 targets made them C's long, a type of
        // its own (TypeTable::longType), so a C function taking int64_t* or size_t* refused kpp's i64*
        // and usize*, and kpp's int64_t meant long wherever stdint.h was imported. On the target they
        // are one C type (the same size and convention). One that differs in width stays the
        // header's (glibc's 64-bit int_fast32_t), as does one that names C's long itself.
        auto* v = static_cast<VariableDecl*>(d);
        if (t && t->kind == TyKind::Int && !t->isConst && !t->isVolatile && d->file && d->file->isImported && v->name.parts.size() == 1)
          if (const Ty* b = builtinByName(v->name.parts[0].symbol); b && b->kind == TyKind::Int && b->bits == t->bits && b->isUnsigned == t->isUnsigned)
            return b;
        return t;
      }
      return types.unknown();
    case NodeKind::UsingNameDecl:
    {
      Lookup inner = usingTarget(static_cast<UsingNameDecl*>(d), depth + 1);
      auto* u = static_cast<UsingNameDecl*>(d);
      const LocalStack ofDeclaration = namesAround(d);
      const ParsedFile* file = d->file; // (its text, for an expression in the qualifier: `using Base<i32(sizeof(T))>::Node;`)
      const TypeContext around{lexicalScopeOf(d), &ofDeclaration, ctx.subst, file ? file->tokens : nullptr, file ? file->text : std::string_view()};
      auto asWritten = [&]
      {
        NamedType written{};
        written.kind = NodeKind::NamedType;
        written.name = u->name;
        return convertType(&written, around, depth + 1);
      };
      // `using Packed = Bits<T, N>; using Packed::Value;` where the template Bits is only declared, or has no Value: the one of
      // the partial specialization that the instance's arguments pick. (Until 2026-12-23 a type unknown to every instance:
      // Blender's NormalizedIntVecBase.)
      const bool ofClass = d->parent && d->parent->kind == NodeKind::ClassDecl && u->name.parts.size() > 1;
      if (!inner.decl && !lastPart.hasTemplateArgs && ofClass)
        return asWritten();
      // `using typename Base<T>::Box;` in a class template, then `Box<i8>`: the member template of the class the qualifier
      // names under the arguments of the instance it is named in, of the specialization they pick, with that class's
      // arguments for its enclosing parameters and the written ones typed where it is named. Until 2026-12-14 the static
      // lookup's, the primary's Box with its enclosing parameter unbound: the primary's in the instance whose base is a
      // specialization with its own Box, silently, and "a local of unknown type" for a local of the type (spec
      // templates/using_declaration_names_the_member_of_the_specialization_its_arguments_pick). So a member alias template, and
      // in a class that is no template (`using Base<i64>::Box;`): until 2026-12-25 of an unknown type. So `using B::Box;` of a
      // parameter B: until 2026-12-25 the type B, silently (`sizeof(Box<i8>)` was B's size).
      const auto takesArguments = [](const Decl* named)
      { return (named->kind == NodeKind::ClassDecl || named->kind == NodeKind::UsingAliasDecl) && !named->templateParams.empty(); };
      const bool ofInstance = !inner.decl || inner.found == Found::Dependent; // (the class it names is known to an instance alone)
      if (lastPart.hasTemplateArgs && ofClass && (ofInstance || takesArguments(inner.decl)))
      {
        NamedType qualifier{};
        qualifier.kind = NodeKind::NamedType;
        qualifier.token = u->token;
        qualifier.name = u->name;
        qualifier.name.parts.count -= 1;
        const Ty* q = convertType(&qualifier, around, depth + 1);
        q = q ? types.unqualified(types.stripRef(q)) : nullptr;
        if (q && q->kind == TyKind::Class && q->decl && !types.isDependent(q))
          if (const Ty* picked = resolveSpecialization(q, depth + 1); picked && picked->kind == TyKind::Class && picked->decl)
            if (Scope* inside = classScopeOf(picked))
            {
              Lookup member;
              lookupMember(inside, lastPart.symbol, member, depth + 1);
              lookupThroughBaseInstances(picked, lastPart.symbol, member, depth + 1);
              if (member.decl && (takesArguments(member.decl) || member.decl->kind == NodeKind::UsingNameDecl)) // (`using Base<i64>::Box;` there)
              {
                Subst ms = memberSubst(picked, member.foundIn, depth + 1);
                TypeContext of{inside, nullptr, ms.empty() ? nullptr : &ms};
                of.templateUse = ctx.templateUse;
                return typeOfTypeDecl(member.decl, member, lastPart, of, depth + 1, writtenIn ? writtenIn : &ctx);
              }
            }
        if (ofInstance)
          return types.unknown();
      }
      if (inner.decl && inner.decl != d)
      {
        // `using typename T::Kind;` in a class template that derives from its parameter: the type of T's class. (Until 2026-12-23
        // a type unknown to every instance, "the member kind has an unknown type".)
        if (inner.found == Found::Dependent && !lastPart.hasTemplateArgs && ofClass)
          return asWritten();
        // `using std::Vector;` then `Vector<int>`: the arguments written where it is named, typed there (the declaration's
        // own name has none: until 2026-11-16 "no constructor or deduction guide of Vector deduces its arguments from ()").
        if (lastPart.hasTemplateArgs)
          return typeOfTypeDecl(inner.decl, inner, lastPart, ctx, depth + 1, writtenIn);
        // `using Super::Scope;` in a class: the type `Super::Scope` names there, as `using Scope = Super::Scope;` has it, a
        // base's member alias under the arguments the class gives that base, in the instance it is named in. The member's
        // own declaration alone was its base's parameters unsubstituted (Unreal Engine's TDelegate names its
        // FReadAccessScope so: "codegen does not support a local of unknown type (ReadScope)", until 2026-11-30).
        // (`using Super::Scope;` of a base's own `using Base::Scope;`, and of one that only the base's arguments tell, `using T::Scope;`
        // of a base Mixin<Root>: that one until 2026-12-28 a type unknown to every instance)
        bool dependent = false;
        Decl* target = throughUsing(inner.decl, depth + 1, &dependent);
        bool namesType = target->kind == NodeKind::ClassDecl || target->kind == NodeKind::EnumDecl || target->kind == NodeKind::UsingAliasDecl ||
                         (target->kind == NodeKind::VariableDecl && (target->flags & DF_Typedef));
        if ((namesType || dependent || target->kind == NodeKind::UsingNameDecl) && ofClass)
          return asWritten();
        return typeOfTypeDecl(inner.decl, inner, u->name.last(), TypeContext{lexicalScopeOf(d), &ofDeclaration, nullptr}, depth + 1);
      }
      return types.unknown();
    }
    default:
      return types.unknown();
  }
}

// Until 2026-12-07 the walk's answer alone: a name not walked yet was no variable, so `char(&)[sizeof(t) / sizeof(t[0]) + 1]`
// of a function template a call above it (or in a file walked first) made an instance of was `char(&)[0]`, silently (its
// sizeof 0), `u8 doubled[sizeof(sizes) / sizeof(sizes[0]) * 2]` asked for from above was `u8[0]`, and a member's
// `u8 copy[sizeof(values) / sizeof(values[0])]` was "no constant" (Unreal's UE_ARRAY_COUNT on Linux: thirteen of its
// static_asserts failed, by the order of the files, and a loop to it ran to SIZE_MAX).
auto GlobalScope::Impl::sizeofOperandDecl(NamedType* n, const TypeContext& ctx, int depth, Subst* of) -> Decl*
{
  if (!n)
    return nullptr;
  // (a qualified name under a template's arguments is what the lookup under them finds, as constName has it: the walk of the
  // template's own text bound `Holder<T>::Value` to the primary's member, where the class the arguments pick, a partial
  // specialization, may declare it with another type or not at all; until 2026-12-14 the size was the primary's member's,
  // silently: a class template's `u8 data[sizeof(Holder<T>::Value)]` took 4 bytes where the partial specialization's i64
  // makes 8, and a static_assert of it passed for one without the member)
  // (and one that finds a class's using-declaration, `sizeof(T::field)` of `class Opened : Base { public: using Base::field; }`:
  // what that names; until 2026-12-22 no variable, so that a member detection by it missed the member, silently)
  // (and a name alone that one brings in, `sizeof(Size)` with Eigen's `using Base::Size;`: the member, an enumerator too, of
  // the class that the arguments make, not the one that the walk of the template's own text found in the primary)
  const bool under = ctx.subst && !ctx.subst->pairs.empty();
  const bool qualifiedUnder = under && (n->name.parts.size() > 1 || n->name.typeQualifier);
  auto declaredByUsing = [&](const Lookup& l) -> Decl*
  {
    const Ty* named = nullptr;
    const Lookup member = l.ambiguousWith ? Lookup{} : usingDeclaredMember(n->name, l, ctx, depth + 1, named);
    if (!named || !member.decl || !member.foundIn || (member.decl->flags & DF_Typedef) ||
        (member.decl->kind != NodeKind::VariableDecl && member.decl->kind != NodeKind::EnumeratorDecl))
      return nullptr;
    if (of)
      *of = memberSubst(named, member.foundIn, depth + 1);
    return member.decl;
  };
  // (a member that n names through its class, `sizeof(Held<T>::value)`: of that class's instance; and one of the class around
  // the code, in an expansion's pattern: of the instance with its packs whole. One of a `when`, `sizeof(third)` in the type of
  // another member: that instance's own of the name, none where it has none, design.md 19.)
  auto declared = [&](Decl* r) -> Decl*
  {
    if (r && r->when && r->whenKnown < 0 && r->kind == NodeKind::VariableDecl && under && !n->name.qualified())
    {
      int holding = 0;
      bool undecided = false;
      Decl* const there = whenMemberOf(r, *ctx.subst, holding, undecided, depth + 1);
      if (!there && !undecided)
        return nullptr;
      r = there ? there : r;
    }
    if (!of || !r || (r->kind != NodeKind::VariableDecl && r->kind != NodeKind::EnumeratorDecl) || (r->flags & DF_Typedef))
      return r;
    if (n->name.qualified())
      *of = qualifierSubst(n->name, ctx, depth + 1, lexicalScopeOf(r->kind == NodeKind::EnumeratorDecl ? r->parent : r));
    else
    {
      const Span<Decl*> own = classParamsOf(r);
      Subst whole;
      if (withPacksWhole(ctx, whole, &own) == &whole)
        *of = whole;
    }
    return r;
  };
  if (Decl* r = n->resolved; r && !qualifiedUnder && !(r->kind == NodeKind::UsingNameDecl && r->parent && r->parent->kind == NodeKind::ClassDecl))
  {
    if (under && (r->kind == NodeKind::EnumeratorDecl || (r->kind == NodeKind::VariableDecl && r->parent && r->parent->kind == NodeKind::ClassDecl)))
      if (Decl* member = declaredByUsing(lookupTypeName(n, ctx, depth + 1)))
        return member;
    return declared(throughUsing(r, 0));
  }
  if (n->name.empty())
    return nullptr;
  const LocalStack* locals = ctx.locals;
  std::optional<LocalStack> withParams;
  if (ctx.function && !ctx.function->params.empty())
  {
    pushFunctionParams(ctx.function, withParams.emplace(localsOf(ctx)));
    locals = &*withParams;
  }
  Lookup l = lookupTypeName(n, ctx.scope, locals, depth + 1, ctx.subst, ctx.elementPacks, ctx.elementIndex);
  if (l.ambiguousWith || !l.decl || l.decl->kind != NodeKind::UsingNameDecl || !l.foundIn || l.foundIn->kind != ScopeKind::Class)
    return l.ambiguousWith ? nullptr : declared(throughUsing(l.decl, 0));
  if (Decl* member = declaredByUsing(l))
    return member;
  std::vector<Entry> functions;
  return namedThroughUsings(n->name, l, ctx, depth + 1, functions).decl;
}

// The depth steps where a name leads to another declaration's text, never for a written type's own
// parts (a pointee, an argument: the parser bounds how deep they nest), and a declaration's type is
// converted from depth 0 (declaredTypeOf): a type written 21 class templates deep, `W<W<...>>`, named
// its innermost class 'not declared'.
auto GlobalScope::Impl::convertType(Type* t, const TypeContext& ctx, int depth) -> const Ty*
{
  if (t && t->kind == NodeKind::NamedType && qualifiedByArguments(static_cast<NamedType*>(t)->name) && ArgumentsTold::wanted(ctx))
  {
    const ArgumentsTold told(ctx);
    return convertTypeNow(t, ctx, depth);
  }
  return convertTypeNow(t, ctx, depth);
}

auto GlobalScope::Impl::convertTypeNow(Type* t, const TypeContext& ctx, int depth) -> const Ty*
{
  if (!t || depth > 40)
    return types.unknown();
  if (ctx.ofPart && (t->kind == NodeKind::ArrayType || t->kind == NodeKind::FunctionType || t->kind == NodeKind::DecltypeType))
  {
    TypeContext own = ctx; // (an array's bound and a decltype's operand are code of their own)
    own.ofPart = false;
    return convertType(t, own, depth);
  }
  switch (t->kind)
  {
    case NodeKind::BuiltinType:
    {
      auto* b = static_cast<BuiltinType*>(t);
      switch (b->keyword)
      {
        case Kw::void_: return types.voidType();
        case Kw::bool_: return types.boolType();
        // char, signed char and unsigned char are three types, as in C++; the last two are
        // int8_t and uint8_t (i8, u8).
        case Kw::char_: return b->isUnsigned ? types.intType(8, true) : b->isSigned ? types.intType(8) : types.charType(8);
        case Kw::char8_t_: return types.charType(8, true);
        case Kw::char16_t_: return types.charType(16, true);
        case Kw::char32_t_: return types.charType(32, true);
        case Kw::wchar_t_: return types.wcharType(); // (the target's C wchar_t)
        case Kw::float_: return types.floatType(32);
        case Kw::double_: return types.floatType(64);
        case Kw::short_: return types.intType(16, b->isUnsigned);
        default:
          // int, long, long long, unsigned, signed: long a type of its own (C's, sized by the
          // target), long long 64 bits (i64).
          return b->longCount == 1 ? types.longType(b->isUnsigned) : types.intType(b->longCount >= 2 ? 64 : 32, b->isUnsigned);
      }
    }
    case NodeKind::NamedType:
    {
      auto* n = static_cast<NamedType*>(t);
      if (n->name.empty())
        return types.unknown();
      if (!n->elaborated && !n->sizeofOperand && namesNumberType(n->name, ctx.scope, ctx.locals))
        return builtinByName(n->name.parts[0].symbol);
      // `typename decltype(t.make())::made`: the decltype converted here, where the function whose parameters it may name
      // is known (lookupTypeName's context has none), then the member in the class it gives. Until 2026-11-10 such a
      // return type was no type under the deduced arguments, so its function never resolved (A's
      // templates/decltype_of_parameter_qualified_return_type).
      if (n->name.typeQualifier && n->name.typeQualifier->kind == NodeKind::DecltypeType && (ctx.function || ctx.tokens) &&
          std::none_of(n->name.parts.begin(), n->name.parts.end(), [](const NamePart& p) { return p.hasTemplateArgs; }))
      {
        const Ty* q = convertType(n->name.typeQualifier, ctx, depth + 1);
        q = q ? types.unqualified(q) : nullptr;
        if (q && q->isKnown() && !types.isDependent(q) && q->kind == TyKind::Class)
        {
          const Ty* m = q;
          for (const NamePart& part : n->name.parts)
            m = m && m->kind == TyKind::Class ? memberTypeOf(m, part.symbol, depth + 1, !ctx.ofPart && &part == &n->name.last()) : nullptr;
          if (m)
            return m;
        }
      }
      // An alias local to a function body (`using T = VectorType::value_type;`, `typedef VectorType::value_type T;`), as the
      // walk found it: also where the context has no locals (the code generator's typeOfAstIn).
      if (LocalContext room; n->name.parts.size() == 1 && n->resolved && n->resolved->kind == NodeKind::UsingAliasDecl &&
                             n->resolved->parent && n->resolved->parent->kind == NodeKind::FunctionDecl && n->resolved->templateParams.empty())
        return convertType(static_cast<UsingAliasDecl*>(n->resolved)->type, contextOfLocal(n->resolved, ctx, room), depth + 1);
      if (LocalContext room; n->name.parts.size() == 1 && n->resolved && n->resolved->kind == NodeKind::VariableDecl &&
                             (n->resolved->flags & DF_Typedef) && n->resolved->parent && n->resolved->parent->kind == NodeKind::FunctionDecl)
        return convertType(static_cast<VariableDecl*>(n->resolved)->type, contextOfLocal(n->resolved, ctx, room), depth + 1);
      // `sizeof(prefixes)` with prefixes a local array: the parser read a type, the walk found a
      // variable, so this is the variable's type (C++ reads `sizeof(name)` by what the name is;
      // template arguments that name constants never get here). Only there: anywhere else a variable's
      // name is no type (the walk's error), and `resolved` is what the walk of the name's own declaration
      // wrote, which another thread asks for before or after it (a base clause's `CHAINABLE_OBJ`, a `const
      // auto` of a class: until 2026-11-29 the class or no base, OpenTTD's Squirrel by the thread count).
      // (An enumerator's too, whose size is its enumeration's: until 2026-12-22 no type, so that `requires { sizeof(T::Row); }`
      // was not met, silently.)
      Subst of;
      if (Decl* r = n->sizeofOperand ? sizeofOperandDecl(n, ctx, depth, &of) : nullptr;
          r && (r->kind == NodeKind::ParamDecl || r->kind == NodeKind::EnumeratorDecl || (r->kind == NodeKind::VariableDecl && !(r->flags & DF_Typedef))))
        if (const Ty* vt = sizeofOperandType(r, n, of.pairs.empty() ? substOf(r, ctx) : &of, ctx, depth + 1); vt && vt->isKnown() && !containsAuto(vt))
          return vt;
      if (const NamePart* part = typeTraitPart(n->name, ctx.scope, ctx.locals, depth))
        if (const Ty* trait = typeTrait(*part, ctx, depth))
          return trait;
      // Under an instantiation the qualifier's arguments are known: `Pick<1, A, B>::Type` with
      // A = int finds the member in the specialisation those arguments pick.
      Lookup l = lookupTypeName(n, ctx, depth + 1);
      // A name that two bases or two namespaces have, a qualifier's or the last one, names no type (namesTwo): a candidate that
      // writes it is out, a specialization that asks for it does not match.
      if (l.twoAt != UINT32_MAX)
        return types.refused();
      if (l.ambiguousWith || l.twiceIn)
      {
        const bool ofClass = n->name.qualified() && (l.ambiguousIn || l.twiceIn);
        const size_t before = n->name.parts.size() - 1;
        const Ty* q = !ofClass ? nullptr : before ? namePrefixType(n, before, ctx, depth) : convertType(n->name.typeQualifier, ctx, depth + 1);
        q = q ? types.unqualified(q) : nullptr;
        if ((!ofClass || (q && q->kind == TyKind::Class)) && namesTwo(l, n->name.last(), q, ctx, depth))
          return types.refused();
      }
      // The class or enumeration a function's body declares, which the walk found where the name is written (n->resolved).
      auto localTypeDecl = [&](Decl* r)
      {
        Lookup found;
        found.found = Found::Local;
        found.decl = r;
        found.scope = r->ownScope;
        if (!found.scope)
        {
          Entry e{r, nullptr};
          found.scope = scopeOfEntry(e, depth + 1); // `struct ExtendedSupportData;` before its definition
        }
        return typeOfTypeDecl(r, found, n->name.parts[0], ctx, depth + 1);
      };
      // That one is what the name names, whatever a lookup in a context without the function's locals finds instead: the
      // program's class or enumeration of the name, where the evaluator runs a body of a class the function declares, or a
      // lambda's (until 2026-12-14 `sizeof(Inner)` there was the size of the program's Inner, silently). So is an instance's own
      // where the lookup finds the one of the body it is a copy of, a template's or that of an instance around it (whose arguments
      // are a part of its own): in a lambda of a generic lambda's body, whose closure is declared in the function around (until
      // 2026-12-24 no constant: "does not support this sizeof yet").
      auto copied = [&](const Decl* r)
      {
        if (!l.decl || l.decl->kind != r->kind || l.decl->token != r->token || l.decl->file != r->file)
          return false;
        const Subst *own = instanceSubstOf(r), *found = instanceSubstOf(l.decl);
        return own && (!found || found->pairs.size() < own->pairs.size());
      };
      if (Decl* r = n->resolved; r && r != l.decl && (r->kind == NodeKind::ClassDecl || r->kind == NodeKind::EnumDecl) &&
          n->name.parts.size() == 1 && !n->name.parts[0].hasTemplateArgs && r->templateParams.empty() && declaredInFunction(r) && !wasTakenOut(r) &&
          (l.found != Found::Local || copied(r)))
        return localTypeDecl(r);
      // `Lock Lock(&x);`: the initializer the parser makes, `Lock(&x)`, shares the declaration's type, and from there the
      // name finds the local, declared before its initializer ([basic.scope.pdecl] 1): the type is the declaration's
      // (until 2026-11-29 a variable's name read as its type, which came out the same).
      if (l.found == Found::Local && l.decl && l.decl->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(l.decl)->type == t)
        return declaredTypeOf(l.decl, ctx.subst, depth + 1);
      // `using ThrowOnError = NamedBool<class ThrowOnError>;` (SpriteBank): an elaborated `class X`
      // names a class, never a type alias of the name (C++ looks it up before the alias is declared,
      // and an alias it found would be ill-formed). Found, the alias was its own argument: an endless
      // NamedBool<NamedBool<...>>, cut at some depth, so that a call taking it resolved or not by the
      // order of the threads (the game's tests, 2026-11-05). The class the namespace gets instead. (Not C's
      // `typedef struct Handle Handle;`, which names the class: aliasOfItsTag.)
      auto aliasFound = [&] {
        return l.found != Found::No && l.decl &&
               (l.decl->kind == NodeKind::UsingAliasDecl || (l.decl->kind == NodeKind::VariableDecl && (l.decl->flags & DF_Typedef)));
      };
      if (n->elaborated && n->name.parts.size() == 1 && !n->name.parts[0].hasTemplateArgs && aliasFound() && !aliasOfItsTag(l.decl, n))
        l = Lookup{};
      if (l.found == Found::Local && l.decl && l.decl->when && n->resolved && n->resolved != l.decl && n->resolved->when)
      {
        l.decl = n->resolved; // (of several `when` locals of the name, the one the walk found existing: design.md 19)
        l.scope = n->resolved->ownScope;
      }
      if (l.found == Found::Local && l.decl && l.decl->when && l.decl->whenKnown == 0)
        return types.unknown(); // a local a false `when` declares: no type (the walk said so where it is used)
      // An elaborated name with template arguments names a class template's instance, never an alias found first (C++ finds
      // none such, [dcl.type.elab] 4): `template <struct Pool<Titem, Tindex> *Tpool>` in a class nested in Pool whose member
      // `typedef struct Pool<Titem, Tindex> Pool;` is (OpenTTD's PoolItem).
      if (n->elaborated && n->name.parts.size() == 1 && n->name.parts[0].hasTemplateArgs && aliasFound())
        l = lookupPastAlias(l.decl, n->name.parts[0].symbol, depth + 1);
      // What a name without a qualifier names: a member of a base under the base's arguments, `const_iterator it(*this);` in a
      // member of ParticleSurface : InfiniteRectangle<ParticleChunk*>.
      auto typeOfUnqualified = [&](const Lookup& found, const NamePart& part)
      {
        Subst bs = baseSubstForUnqualified(found, ctx, depth, &part);
        if (bs.empty())
          return typeOfTypeDecl(found.decl, found, part, ctx, depth);
        bs.addAround(ctx.subst);
        TypeContext c2{ctx.scope, ctx.locals, &bs, ctx.tokens, ctx.text};
        // Its written arguments are a pattern's own nodes still: `Leaf<A>::width()` in a fold over a
        // pack of bases names element k's base (until 2026-11-07 the whole pack's, Leaf<int, char>).
        c2.elementPacks = ctx.elementPacks;
        c2.elementIndex = ctx.elementIndex;
        c2.templateUse = ctx.templateUse;
        // (the arguments written are ctx's: `Of<N>` in `template<i32 N> struct Num<N>::Inner : Num<7>` is Num<7>::Of<3> of Num<3>)
        return typeOfTypeDecl(found.decl, found, part, c2, depth, &ctx);
      };
      if (n->name.parts.size() >= 2 && n->name.parts[n->name.parts.size() - 2].hasTemplateArgs)
      {
        // `Num<I>::Type` with I still a parameter: the member of whichever specialisation the
        // arguments pick once they are known; the primary's member must not stand in for it. Through
        // a namespace too (`Priv::Helper<T>::Type`, Unreal's TVectorRegisterType): until 2026-11-22 a
        // name of two parts only, so a namespace's template gave its primary's member, silently.
        QualifiedName prefix = n->name;
        prefix.parts.count -= 1;
        Lookup pl = lookupQualified(prefix, ctx, depth + 1);
        // (a namespace's template, through the namespace; a class's member template keeps the qualifier's arguments, which
        // typeOfTypeDecl of the last part alone has not: `Outer<long long>::Inner<char>::a`)
        if (pl.decl && pl.decl->kind == NodeKind::ClassDecl &&
            (n->name.parts.size() == 2 || !pl.decl->parent || pl.decl->parent->kind == NodeKind::NamespaceDecl))
        {
          const Ty* q = prefix.parts.size() == 1 ? typeOfUnqualified(pl, prefix.last()) : typeOfTypeDecl(pl.decl, pl, prefix.last(), ctx, depth + 1);
          if (q && q->kind == TyKind::Class && types.isDependent(q) && (!n->name.last().hasTemplateArgs || memberVaries(q, n->name.last().symbol, depth)))
            return openMember(q, n->name.last(), ctx, depth);
          // `typename ParamTypeHelper<T, PassByValue>::ParamType` with PassByValue no constant the checker could evaluate
          // (Unreal's TCallTraits, of an `__is_pod` kpp has not): the member of whichever class the arguments pick, which is
          // not known, so a member of the primary with those arguments that no lookup enters, for the code generator to name
          // in its error. (lookupWritten finds nothing; until 2026-11-30 the primary's member, silently.)
          if (q && !q->isKnown())
            if (const Ty* undecided = undecidedClass(pl, prefix.last(), ctx, depth + 1))
              return openMember(undecided, n->name.last(), ctx, depth);
        }
      }
      if (l.found == Found::No && n->name.parts.size() > 1 && depth < 64)
      {
        // `typename C::value_type` with C a `Const<Base>` that is `template<class T> struct
        // Const : T`: the member of the base the instance's argument makes, which the lookup in
        // the class's own scope does not see.
        const Ty* q = namePrefixType(n, n->name.parts.size() - 1, ctx, depth);
        if (q && q->kind == TyKind::Class && q->decl && !types.isDependent(q))
          if (const Ty* r = n->name.last().hasTemplateArgs ? typeNamedInClass(q, n->name.last(), ctx, depth + 1)
                                                           : memberTypeOf(q, n->name.last().symbol, depth + 1, !ctx.ofPart))
            return r;
        // `typename Box<T*, K>::Result::Deep`, which only the partial specialization has: a member of the member of the class
        // that the arguments pick. (Until 2026-12-22 one of a class invented under Box's name, which no instance had: a
        // function that returned it matched no declaration, and its result had no members.) So one that only a specialization has
        // of the class behind an alias, `typename Of::Deep` with `using Of = Box<T*, K>;`.
        if (memberVaries(q, n->name.last().symbol, depth))
          return openMember(q, n->name.last(), ctx, depth);
      }
      if (l.found == Found::No)
      {
        // `typename decltype(t)::Own` of a class without an Own: no type (until 2026-12-27 a class Own invented in the namespace, as
        // one for an undeclared name is below, so that `requires { typename decltype(t)::Own; }` held for every t, silently).
        if (n->name.typeQualifier)
          return types.unknown();
        if (n->name.parts.size() >= 1)
        {
          const NamePart& first = n->name.parts[0];
          if (n->name.parts.size() == 1 && !first.hasTemplateArgs)
            if (const Ty* b = builtinByName(first.symbol))
              return b;
          // A class or enumeration the walk found where this context does not see it: one a
          // function body declares, met again in a lambda's signature (`enum class Row` of a
          // constructor) or in a member of a class of that body (`Vector<PowerSwitchConnection>`).
          // Not one a compile server's edit took out, which a walk of a kept file found before: the name finds nothing now, as
          // from scratch. (Until 2026-12-13 `Tracked make(bool fail);` in a kept file was typed with the class Tracked taken out of
          // another, until the walk of make said 'Tracked' is not declared; the code generator kept its layout through the build
          // with errors, and the class put back was a second class of its name, `%struct.00709ad4416afcf3.2`.)
          if (n->resolved && (n->resolved->kind == NodeKind::ClassDecl || n->resolved->kind == NodeKind::EnumDecl) &&
              n->name.parts.size() == 1 && !first.hasTemplateArgs && n->resolved->templateParams.empty() && !wasTakenOut(n->resolved))
            return localTypeDecl(n->resolved);
          uint32_t sym = first.symbol;
          // (`struct Handle` names no template's parameter, whatever other template has one of that name: until 2026-12-23 it was
          // no type then, so that the handles of a C header, `typedef struct Handle Handle;`, were all one, silently)
          const bool tag = n->elaborated && n->name.parts.size() == 1 && !first.hasTemplateArgs;
          if (sym != UINT32_MAX && (tag || !templateParamNames.count(sym)))
          {
            // (the namespace: a file's view of it, or the scope of a package's or a library's names there, is no namespace of
            // its own)
            Scope* target = ctx.scope ? ctx.scope : &root;
            while (target->parent && (target->kind != ScopeKind::Namespace || target->privateTo || target->audience))
              target = target->parent;
            // `StrongTypedef<double, class ScaleTag, PositiveDoubleValidator>`: the elaborated
            // type specifier declares the class ScaleTag in the namespace, as C++ has it: the one the index declares such a
            // class in, with the program's other declarations of the name (declareElaborated). One that the imported C
            // headers name so is theirs, in the global namespace.
            if (tag)
              return types.classType(getOrCreateTag(importedTags.count(sym) ? &root : target, sym), {});
            ClassDecl* draft = getOrCreateDraft(target, sym);
            // The arguments live until the type is interned: a span into a vector destroyed
            // earlier read freed memory, which other threads' allocations overwrote (the
            // intermittent crash in isDependent on a garbage argument).
            std::vector<const Ty*> args;
            if (first.hasTemplateArgs)
              for (Node* a : first.templateArgs)
                args.push_back(templateArgument(a, nullptr, ctx, depth + 1));
            const Ty* base = types.classType(draft, Span<const Ty*>{args.data(), uint32_t(args.size())});
            for (size_t i = 1; i < n->name.parts.size(); ++i)
              base = openMember(base, n->name.parts[i], ctx, depth);
            return base;
          }
        }
        return types.unknown();
      }
      if (l.found == Found::Dependent && l.decl && l.decl->kind == NodeKind::TemplateParamDecl)
      {
        const bool applied = n->name.parts[0].hasTemplateArgs && !static_cast<TemplateParamDecl*>(l.decl)->innerParams.empty();
        if (n->name.parts.size() > l.parameterPart + 1 && (applied || l.parameterAlias || std::any_of(n->name.parts.begin() + 1, n->name.parts.end(), [](const NamePart& p) { return p.hasTemplateArgs; })))
        {
          // `T::template With<U>`, `typename TT<A>::Type` of a template template parameter, `typename Uses<T>::Mine::Unit` with `using Mine =
          // T;` in Uses: a member of what the parameter is here, applied to its arguments, or of what the alias names in its class, step by
          // step. Until 2026-12-27 the first was T itself and the others' first name was lost, silently where nothing needed the type.
          const Ty* of = l.parameterAlias ? namePrefixType(n, l.parameterPart + 1, ctx, depth)
                         : applied        ? appliedParameter(l.decl, n->name.parts[0], ctx, depth)
                                          : parameterNamed(l.decl, ctx);
          for (size_t i = l.parameterPart + 1; i < n->name.parts.size(); ++i)
            of = memberStep(of, n->name.parts[i], ctx, depth);
          return of;
        }
        if (n->name.parts.size() > 1)
        {
          // `T::Unit`, `T::Option::BuilderMapping`: a member of a member of T, each step resolved
          // once the one before is a class (substitute), under the instantiation's arguments
          // right away when T is bound.
          const Ty* t = types.patternOf(types.param(l.decl));
          for (size_t i = 1; i < n->name.parts.size(); ++i)
          {
            if (n->name.parts[i].special != 0)
              return types.unknown(); // (an operator or a destructor: no type)
            t = types.dependentMember(t, n->name.parts[i].symbol);
          }
          if (const Ty* bound = ctx.subst ? ctx.subst->find(l.decl) : nullptr)
          {
            const Ty* sub = ctx.ofPart ? substitute(t, *ctx.subst, depth + 1) : typeOrTemplateUnder(t, *ctx.subst, depth + 1);
            // A step left unresolved with T known names no member (`T::force_memcpy_save` with
            // T = int*): no type, which is what makes a detection idiom's argument ill-formed.
            if (!sub || (sub->kind == TyKind::DependentMember && !types.isDependent(bound)))
              return types.unknown();
            return sub;
          }
          return t;
        }
        return applied ? appliedParameter(l.decl, n->name.parts[0], ctx, depth) : parameterNamed(l.decl, ctx);
      }
      if (!l.decl)
        return types.unknown();
      if (ctx.ofPart && !n->elaborated && !n->name.last().hasTemplateArgs)
        if (Decl* named = l.decl->kind == NodeKind::UsingNameDecl ? throughUsing(l.decl, depth) : l.decl;
            namesTemplateAlone(named, l, n->name.last(), ctx.scope) || (!l.openPart && namesValue(named)))
          return types.refused(); // (`Box*`, `Take<Box>` with a class template Box: until 2026-12-28 a class of Box's own parameters)
      if (l.openPart)
      {
        // `typename Traits<T>::Type::Own`, `typename Policy::Own` with `using Policy = typename Select<T>::Type;`: the Own of whichever class the
        // arguments make of the qualifier, and nothing is deduced from it ([temp.deduct.type] 5.1). Until 2026-12-27 the one that the primary
        // templates give, silently, where Own is no template's member: a function's result `typename Traits<T>::Type::Own` was that for every
        // T. Until 2026-12-29 so where no specialization stands for the qualifier: `typename Outer<i32>::Inner<T>::Type` was the T that
        // Inner says, deduced from the argument.
        const Ty* qualifier = namePrefixType(n, n->name.parts.size() - 1, ctx, depth);
        if (qualifier && (qualifier->kind == TyKind::DependentMember || (qualifier->kind == TyKind::Class && types.isDependent(qualifier))))
          return openMember(qualifier, n->name.last(), ctx, depth);
      }
      if ((n->name.parts.size() > 1 || n->name.typeQualifier) && !n->name.last().hasTemplateArgs && foundInjectedClass(l))
      {
        // `using super_type = MapParams::Common;` in `struct MapParams : Common<K, Policy<D>>`, `typename T::Common`,
        // `Outside<i32>::Common`: a base by its injected class name, through the class derived from it: the instance the
        // qualifier's class derives from, whatever class this code is in. Until 2026-12-22 the template's own parameters,
        // Common<K, P>, so that a member type through it was unknown (abseil's btree_map: `super_type::slot_type`), and in a
        // class with a base of the template that base, silently: spec
        // templates/base_named_through_the_class_derived_from_it_is_that_class_s_instance.
        const Ty* qualifier = nullptr;
        qualifierSubst(n->name, ctx, depth, l.foundIn, &qualifier);
        qualifier = qualifier ? types.unqualified(types.stripRef(qualifier)) : nullptr;
        if (qualifier && qualifier->kind == TyKind::DependentMember)
          return types.dependentMember(qualifier, n->name.last().symbol);
        if (qualifier && qualifier->kind == TyKind::Class && qualifier->decl)
        {
          if (!types.isDependent(qualifier))
          {
            if (const Ty* base = memberTypeOf(qualifier, n->name.last().symbol, depth + 1))
              return base;
          }
          else if (specializationMayStandFor(qualifier, depth))
            return types.dependentMember(qualifier, n->name.last().symbol); // (whichever class the arguments pick)
          else if (const Ty* base = injectedClassIn(qualifier, l, depth + 1))
            return base;
        }
      }
      if ((n->name.parts.size() > 1 || n->name.typeQualifier) &&
          (l.decl->kind == NodeKind::UsingAliasDecl || (l.decl->kind == NodeKind::VariableDecl && (l.decl->flags & DF_Typedef)) ||
           (l.decl->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(l.decl)->isEnum) ||
           ((l.decl->kind == NodeKind::ClassDecl || l.decl->kind == NodeKind::EnumDecl) &&
            effectiveParams(l.decl).size() > l.decl->templateParams.size())))
      {
        // `Vector<int>::iterator`: the alias as the instantiation named by the qualifier has it;
        // `Holder<int>::Node`, `Flag<A>::Enum`, `Heap<Node>::IteratorBase<Node>`: the nested class
        // or enum with the enclosing instantiation's arguments; `ItemPrototype::IDType`: the alias
        // as the base it is declared in has it; `Derived<i64>::Scope` of a `using Super::Scope;`, the
        // type it names under Derived<i64>'s arguments (until 2026-11-30 its base's parameter).
        const Ty* qualifier = nullptr;
        Subst qs = qualifierSubst(n->name, ctx, depth, l.foundIn, &qualifier);
        // `Normalized::Type` with `using Normalized = Choose<B, T, i64>;`: as `typename Choose<B, T, i64>::Type` above, the
        // member of whichever class the arguments pick; the current instantiation's own is its class's, as substitute has
        // it. Until 2026-12-22 the primary's, T, so that a member function declared with such a type matched no definition
        // (Eigen's `const typename HNormalizedReturnType::Type hnormalized() const`).
        if (qualifier && (n->name.last().hasTemplateArgs ? memberVaries(types.unqualified(qualifier), n->name.last().symbol, depth)
                                                         : specializationMayStandFor(qualifier, depth)))
          return openMember(types.unqualified(qualifier), n->name.last(), ctx, depth);
        if (!qs.empty())
        {
          qs.addAround(ctx.subst);
          TypeContext c2{ctx.scope, ctx.locals, &qs, ctx.tokens, ctx.text};
          c2.elementPacks = ctx.elementPacks; // (its written arguments are a pattern's own nodes still)
          c2.elementIndex = ctx.elementIndex;
          c2.templateUse = ctx.templateUse;
          // The member's arguments written here are converted in ctx, not under the qualifier's arguments that qs binds
          // first: named in the class's own template, `Box<i32>::With<T>` in Box<i8>'s member is With<i8> of Box<i32>, and
          // `Lookup::With<Ts>` in a pattern typed for one element With<bool> of Lookup<bool, i64, i16>. Until 2026-12-02 T was
          // the qualifier's, i32, and Ts the whole pack: Pair<i32, i32> for Pair<i8, i32>, silently (spec
          // templates/member_template_named_through_another_instance).
          return typeOfTypeDecl(l.decl, l, n->name.last(), c2, depth, &ctx);
        }
        // `typename Dialog<T>::ResultMapping::value_type` in Dialog's out-of-line member: the
        // qualifier still a member of a dependent class, so the member of whatever it becomes
        // (substitute), not the member with its template's own parameters (`Pair<K, V>`).
        if (qualifier && qualifier->kind == TyKind::DependentMember)
          return openMember(qualifier, n->name.last(), ctx, depth);
      }
      return n->name.parts.size() == 1 ? typeOfUnqualified(l, n->name.last()) : typeOfTypeDecl(l.decl, l, n->name.last(), ctx, depth);
    }
    case NodeKind::PointerType: return types.pointer(inRole(TypeRole::Pointee, partType(static_cast<PointerType*>(t)->pointee, ctx, depth)));
    case NodeKind::LRefType: return types.lref(inRole(TypeRole::Referenced, partType(static_cast<LRefType*>(t)->referenced, ctx, depth)));
    case NodeKind::RRefType: return types.rref(inRole(TypeRole::Referenced, partType(static_cast<RRefType*>(t)->referenced, ctx, depth)));
    case NodeKind::ConstType:
    {
      auto* c = static_cast<ConstType*>(t);
      return types.qualified(convertType(c->inner, ctx, depth), c->isConst, c->isVolatile);
    }
    case NodeKind::ArrayType:
    {
      auto* a = static_cast<ArrayType*>(t);
      // `sizeof(nums[1])` with nums a variable: the parser read an array type, the walk found a
      // variable, so this is one of its elements (a level per subscript), not an array of them.
      {
        int levels = 0;
        Type* inner = a;
        for (; inner && inner->kind == NodeKind::ArrayType && levels < 8; ++levels)
          inner = static_cast<ArrayType*>(inner)->element;
        auto* named = inner && inner->kind == NodeKind::NamedType ? static_cast<NamedType*>(inner) : nullptr;
        Subst of;
        Decl* r = named && named->sizeofOperand ? sizeofOperandDecl(named, ctx, depth, &of) : nullptr; // (as above: an operand of sizeof alone)
        if (r && (r->kind == NodeKind::ParamDecl || (r->kind == NodeKind::VariableDecl && !(r->flags & DF_Typedef))))
        {
          // `sizeof(channels[0])` of a class object: what its operator[] returns for that index (as `channels[0]` written
          // as an expression would call), without the reference; no constant (an error) where the operator is a template,
          // the index's type is not known among operators that take different ones, or a const object has no const one
          // (until 2026-11-30 every class was no constant: imgui's `sizeof(_Channels[0])`).
          auto subscriptOf = [&](const Ty* object, Expr* index) -> const Ty* {
            Subst subst;
            const Ty* given = index && index->ty && index->ty->isKnown() ? argumentType(index, index->ty, types) : nullptr;
            std::vector<const Ty*> indexType{given};
            FunctionDecl* f =
              constPlaceMember(object, opSymbols[uint32_t(P::LBracket)], {1}, !object->isConst, subst, depth + 1, nullptr, &indexType);
            if (!f || !f->templateParams.empty() || (object->isConst && !(f->flags & DF_Const)))
              return types.unknown();
            const Ty* ft = settledFunctionType(f, subst.empty() ? nullptr : &subst, depth + 1);
            if (!ft || ft->kind != TyKind::Function || !ft->inner || !ft->inner->isKnown() || types.isDependent(ft->inner))
              return types.unknown();
            return types.stripRef(ft->inner);
          };
          const Ty* e = sizeofOperandType(r, named, of.pairs.empty() ? substOf(r, ctx) : &of, ctx, depth + 1);
          // (the subscripts in the order written: the outermost array type is the first, parseArraySuffixes)
          for (Type* level = a; levels > 0 && e && e->isKnown(); --levels, level = static_cast<ArrayType*>(level)->element)
          {
            e = types.stripRef(e);
            e = e->kind == TyKind::Array || e->kind == TyKind::Pointer ? e->inner
              : e->kind == TyKind::Class                                ? subscriptOf(e, static_cast<ArrayType*>(level)->size)
                                                                        : types.unknown();
          }
          return e ? e : types.unknown();
        }
      }
      auto n = constEval(a->size, ctx);
      const Ty* element = inRole(TypeRole::Element, partType(a->element, ctx, depth));
      if (!n && a->size && a->size->kind == NodeKind::NameExpr)
      {
        // `const T (&array)[N]` with N a constant parameter not yet bound: the bound is N. One bound to another parameter, or to what
        // another template computes, as substitute has it: `Row<N>` with `template<i32 K> using Row = i32[K];` is i32[N] (until
        // 2026-12-23 an array of no bound).
        Lookup l = lookupQualified(static_cast<NameExpr*>(a->size)->name, ctx, depth + 1);
        if (l.decl && l.decl->kind == NodeKind::TemplateParamDecl && !static_cast<TemplateParamDecl*>(l.decl)->isType)
        {
          const Ty* bound = ctx.subst ? ctx.subst->find(l.decl) : nullptr;
          bound = bound ? elementOf(l.decl, bound, ctx) : nullptr;
          if (!bound || (bound->kind == TyKind::Param && bound->decl && !bound->isElement()))
            return types.dependentArray(element, bound ? bound->decl : l.decl);
          if (bound->kind == TyKind::DependentMember || bound->isElement())
            return types.computedArray(element, bound);
        }
      }
      // (`T[i32(sizeof(T))]` in a template's own terms: until 2026-12-26 a `T[]`, so that a specialization for it was taken for an
      // i32[] and not for an i32[4], silently)
      if (!n && a->size)
        return types.computedArray(element, types.unknown());
      return types.array(element, n && *n > 0 ? uint32_t(*n) : 0, n && *n == 0); // (`T[0]`: a type of its own)
    }
    case NodeKind::FunctionType:
    {
      auto* f = static_cast<FunctionType*>(t);
      std::vector<const Ty*> params;
      // As a function's own (FunctionDecl): an array parameter is a pointer to its element (`unsigned (*)(unsigned rep[3])` is
      // `unsigned (*)(unsigned*)`), a function parameter a pointer to the function, a top-level const is no part of the type.
      auto addParameter = [&](const Ty* pt)
      {
        if (pt && (pt->kind == TyKind::Array || pt->kind == TyKind::Function))
          pt = types.decay(pt);
        params.push_back(pt && !pt->isReference() ? types.unqualified(pt) : pt);
      };
      for (Decl* p : f->params)
      {
        auto* pd = static_cast<ParamDecl*>(p);
        // `R (*)(Args...)`, `R(const Box<Args>&..., i32)` under an instantiation: one parameter per element, the pattern once
        // for each ([temp.variadic] 5), as a function's own parameters. Until 2026-12-22 a pattern that is not the pack itself
        // was one parameter, Box<A, B>, a class C++ does not have: `Count<void(Box<Args>...)>` of three arguments counted one
        // parameter, silently.
        const Ty* elements = pd->isPack && ctx.subst ? expandedPattern(pd, ctx, depth) : nullptr;
        Subst storage;
        if (!elements)
          elements = partType(pd->type, pd->isPack ? expansionContext(ctx, storage) : ctx, depth);
        std::vector<const Ty*> expanded;
        if (!pd->isPack)
          addParameter(elements);
        else if (spliceIfPack(elements, expanded))
          for (const Ty* e : expanded)
            addParameter(e);
        else
        {
          addParameter(elements);
          params.back() = types.expansion(params.back());
        }
      }
      // `noexcept(cond)`: as cond says; a template's own `noexcept(N)`, N not bound yet, is a pattern.
      bool isNoexcept = f->isNoexcept;
      Decl* noexceptParam = nullptr;
      if (f->isNoexcept && f->noexceptCondition)
      {
        std::optional<int64_t> v = constEval(f->noexceptCondition, ctx);
        isNoexcept = v && *v != 0;
        if (!v && f->noexceptCondition->kind == NodeKind::NameExpr)
        {
          Lookup l = lookupQualified(static_cast<NameExpr*>(f->noexceptCondition)->name, ctx, depth + 1);
          if (l.decl && l.decl->kind == NodeKind::TemplateParamDecl && !static_cast<TemplateParamDecl*>(l.decl)->isType)
            noexceptParam = l.decl;
        }
      }
      uint8_t memberQualifiers = (f->isConst ? TypeTable::MemberConst : 0) | (f->isVolatile ? TypeTable::MemberVolatile : 0) |
                                 (f->refQualifier == uint8_t(FunctionDecl::RefQualifier::LValue) ? TypeTable::MemberLValue : 0) |
                                 (f->refQualifier == uint8_t(FunctionDecl::RefQualifier::RValue) ? TypeTable::MemberRValue : 0);
      return types.function(inRole(TypeRole::Result, partType(f->result, ctx, depth)), Span<const Ty*>{params.data(), uint32_t(params.size())}, f->isVariadic, false,
                            isNoexcept, noexceptParam, memberQualifiers);
    }
    case NodeKind::AutoType: return static_cast<AutoType*>(t)->isDecltypeAuto ? types.decltypeAutoType() : types.autoType();
    case NodeKind::DecltypeType:
    {
      auto* d = static_cast<DecltypeType*>(t);
      // decltype's own rule ([dcl.type.decltype] 1): a plain name or member access is its declared
      // type, the type the walk gave it; any other lvalue a reference to its type (`decltype((x))`,
      // `decltype(++x)` are int&), an xvalue or prvalue its type (references the walk keeps).
      // (walked: the node the walk typed, d->expr or a copy typed anew, whose objectQualifiers say what a member access's
      // object added: `decltype(c.key)` of a const c is the member's type, until 2026-11-22 const too, silently, and
      // Unreal's TTuple Get of a const tuple named a base TTupleBaseElement<const int32> it does not have. Whether it is an
      // lvalue it alone knows too, what a template's own walk leaves open: until 2026-12-28 d->expr was asked, and
      // `decltype((h.x))` in a template's declaration was no reference, silently)
      auto decltypeOfExpr = [&](const Ty* typed, const Expr* walked) -> const Ty* {
        const Expr* e = walked ? walked : d->expr;
        if (!d->isAuto && e && e->kind == NodeKind::MemberExpr && typed)
          return declaredMemberType(static_cast<const MemberExpr*>(e), typed, types);
        // A string literal is an lvalue of its array, which the walk types as a pointer to its characters: `decltype("abc")`
        // is const char(&)[4] (until 2026-11-22 const char*, silently: Unreal's `TIsArrayOrRefOfTypeByPredicate<decltype(L"..."),
        // ...>` was false, "Formatting string must be a TCHAR array.").
        if (!d->isAuto && e && typed && typed->kind == TyKind::Pointer)
          if (const Ty* array = stringLiteralArray(e, typed, types))
            return types.lref(array);
        if (walked && walked->kind == NodeKind::NameExpr && typed && isTemplateObject(static_cast<const NameExpr*>(walked)->resolved, typed))
          return types.unqualified(typed); // (`decltype(P)` of `template<Point P>`: the parameter's type, not the const object's)
        if (!d->isAuto && typed && e && e->kind == NodeKind::NameofExpr && !static_cast<const NameofExpr*>(e)->operand)
          return types.stripRef(typed); // (`decltype(__func__)`: the name of a variable, whose declared type is `const char[N]`)
        if (d->isAuto || !e || !typed || !typed->isKnown() || typed->kind == TyKind::Pack ||
            e->kind == NodeKind::NameExpr || e->kind == NodeKind::MemberExpr || typed->kind == TyKind::Void)
          return typed;
        if (typed->kind == TyKind::RRef && isLvalueExpression(e))
          return types.lref(typed->inner); // (`(x.r)` of an `int&& r`: what a name says is an lvalue)
        if (!typed->isReference() && parenthesizedXvalueMember(e))
          return types.rref(typed); // `decltype((move(h).v))`: an xvalue's member is one, T&& ([expr.ref] 6.2)
        return typed->isReference() || !isLvalueExpression(e) ? typed : types.lref(typed);
      };
      // `a.type` of a for constexpr's descriptor a (the parser's decltype of it): the element's type, a member's or an
      // alternative's, where ctx binds a (coordinator, 2026-11-25: `typename a.type::IDType` and `a.type::baseID` were
      // "not declared", the expression typed anew having no type).
      if (d->expr && d->expr->kind == NodeKind::MemberExpr && !d->isAuto)
        if (auto* m = static_cast<MemberExpr*>(d->expr); m->op == P::Dot && m->base && m->base->kind == NodeKind::NameExpr && m->member.parts.size() == 1 &&
                                                          symbols.name(m->member.parts[0].symbol) == "type")
          if (const Ty* descriptor = descriptorTypeOf(m->base, ctx); descriptor && types.stripRef(descriptor)->kind == TyKind::Member &&
                                                                         types.stripRef(descriptor)->inner && !types.isDependent(types.stripRef(descriptor)))
            return types.stripRef(descriptor)->inner;
      // In the copy of a function's body that an instance has, the instance's walk made the closure of a lambda in it, and that
      // is the one for each that asks: in `Query<T, decltype([](T a, T b) {...})> query(5, {});` the variable's type and that of
      // the value it is made of, in `using Rule = decltype([](T a) {...}); Rule first; Rule second;` both variables'. (Until
      // 2026-12-29 each had one of its own from a copy typed anew, below: "no constructor of Query takes (Query<...>)", "a
      // closure assigned another lambda's closure".)
      const bool ofElement = ctx.elementPacks && !ctx.elementPacks->empty();
      if (ctx.subst && !ctx.subst->empty() && !d->isAuto && !ofElement && lambdasTypedFor(d->expr, *ctx.subst))
        return decltypeOfExpr(d->expr->ty, d->expr);
      // (Read once: another thread's walk of the declaration may type the operand meanwhile. Asked again below, it was typed there and not
      // here, and the type stayed unknown.)
      const Ty* walked = d->expr ? std::atomic_ref<const Ty*>(d->expr->ty).load(std::memory_order_acquire) : nullptr;
      const Ty* generic = walked ? decltypeOfExpr(walked, d->expr) : types.unknown();
      if (namesTupleBinding(d->expr))
        generic = types.stripRef(generic); // `decltype(a)` of a tuple-like binding: the type get gives it, not its reference
      // Before any walk typed it (`decltype(Definition::migrations)` in a member's type), a copy typed as the template's own
      // walk types it: with none of the instance's arguments, its generic type, whose parts say what depends on them
      // (genericParts). Which thread comes first, the template's walk or a call's substitution in another file, then decides
      // nothing. Until 2026-12-13 the copy was typed under the arguments, outside a substitution, where a call that does not
      // form forms, and its parts had no types to say it depends on them: that type was taken, so `decltype(f(a...))` of a
      // lambda given more arguments than it takes, substituted before its template was walked, kept its candidate where the
      // fallback is chosen (spec templates/decltype_in_a_signature_substituted_before_its_template_is_walked).
      Expr* genericParts = d->expr;
      if (d->expr && !walked && !d->isAuto)
      {
        TypeContext alone = ctx;
        LocalStack inScope = localsOf(ctx); // (with the parameters whose arguments it leaves aside: Walker::inGenericTemplate)
        if (ctx.subst)
          for (const Subst::Pair& p : ctx.subst->pairs)
            if (p.param && p.param->kind == NodeKind::TemplateParamDecl)
              inScope.push(LocalStack::parameterInScope, p.param);
        alone.locals = &inScope;
        alone.subst = nullptr;
        alone.elementPacks = nullptr;
        Expr* typedCopy = nullptr;
        if (const Ty* typed = typeOfSignatureExpression(d->expr, alone, &typedCopy, nullptr, false, nullptr, OperandOf::Decltype); typed && typed->isKnown())
          generic = decltypeOfExpr(typed, typedCopy);
        genericParts = typedCopy;
      }
      // `-> Future<decltype(callable())>` under an instantiation's arguments: the generic type of
      // a dependent expression (F) stands in for no call's result, so the expression is typed
      // anew with them. So is one that names a parameter they bind, whatever its generic type:
      // `decltype(check<T>(nullptr))` took the generic walk to the overload it could still judge
      // (`FalseType check(...)`, the other's return type depending on T).
      // (In a context with no tokens, a qualified name's template arguments as a lookup converts them,
      // `typename Conditional<isSame<M, N>, M, decltype(true ? declval<M>() : declval<N>())>::Type` in
      // an alias template: its own file's, so that it is typed anew there too; it kept the generic
      // walk's M&&, so lcm(u32, int) returned a type naming a template parameter, D 2026-11-06.)
      TypeContext own = ctx;
      if (!own.function && !own.tokens && d->file && d->file->tokens)
      {
        own.tokens = d->file->tokens;
        own.text = d->file->text;
      }
      // (and one with a part the template's own walk typed dependent: `decltype(t.size(), 1)` of a `T t`, whose int the
      // comma gives hides the call's dependence; until 2026-11-10 never typed anew, so it held for an int, silently)
      // (and one that names a function's parameter pack in the pattern of an expansion, `List<Wrap<decltype(values)>...>` of
      // `Ts&&... values`: the walk of the function's instance typed it with the pack whole. Until 2026-12-22 that was the type
      // for each element, `Wrap<A, B>` twice of an A and a B, silently.)
      // (and one that names a data member which its instance has or has not, `decltype(big) copy;` beside a `when (N > 3) i64 big;`)
      bool dependentExpr = d->expr && own.subst && !own.subst->empty() &&
                           (mentionsBound(d->expr, *own.subst) || (genericParts && dependentPart(genericParts)) || namesElement(d->expr, own) ||
                            namesInstanceMember(genericParts));
      // (and one whose generic type holds a value that no walk without the arguments knows, `Num<sizeof...(Ts)>`)
      if ((own.function || own.tokens) && own.subst && !own.subst->empty() && d->expr &&
          (!generic->isKnown() || types.isDependent(generic) || mentionsUnknown(generic) || dependentExpr))
      {
        bool concrete = std::all_of(own.subst->pairs.begin(), own.subst->pairs.end(), [&](const Subst::Pair& p) {
          return p.type && p.type->isKnown() && !types.isDependent(p.type) && !mentionsUnknown(p.type);
        });
        Expr* typedCopy = nullptr;
        NamingClasses through;
        const bool asksAccess = concrete && own.function;
        const Ty* typed = typeOfSignatureExpression(d->expr, own, &typedCopy, nullptr, true, asksAccess ? &through : nullptr, OperandOf::Decltype);
        if (typed && typed->isKnown() && !types.isDependent(typed))
        {
          // What it names must be accessible from the template's declaration, access checking being part of the
          // substitution ([temp.deduct] 8): `-> decltype(t.secret, 1)` of a private member is a substitution failure,
          // until 2026-11-10 the instance's error ("Priv::secret is private").
          if (asksAccess && typedCopy)
          {
            std::vector<Scope*> context;
            accessContext(own.function, context);
            if (!namesOnlyAccessible(typedCopy, own.function, context, selfUnder(own), through))
              return types.unknown();
          }
          return decltypeOfExpr(typed, typedCopy);
        }
        // An expression that does not form under the arguments, all of them known (`decltype(T::value)` with T = int,
        // `decltype(a + b)` of a class without operator+): no type, a substitution failure ([temp.deduct] 8), never
        // the generic walk's (until 2026-11-10 kept, so a template whose signature has it stayed a candidate with a
        // type made up: T, void*). (One that names a parameter of a generic lambda in an instance waits for that one's argument.)
        if ((!typed || !typed->isKnown()) && dependentExpr && concrete && !(ctx.matched && namesOpen(d->expr, ctx)))
          return types.unknown();
      }
      // The stand-in of the template's own walk is no type to match arguments with, nor one for other arguments than that walk has, for
      // which it names a parameter of the alias or class that the decltype is written in.
      if ((ctx.matched || (ctx.subst && !ctx.subst->empty())) && !d->isAuto && !mentionsAuto(generic) &&
          (types.isDependent(generic) ||
           (ctx.matched && mentionsUnknown(generic) && ((genericParts && dependentPart(genericParts)) || namesOpen(d->expr, ctx)))))
        return types.param(nullptr);
      return generic;
    }
    case NodeKind::MemberPointerType:
    {
      auto* m = static_cast<MemberPointerType*>(t);
      const Ty* cls = inRole(TypeRole::MemberClass, partType(m->classType, ctx, depth + 1));
      return types.memberPointer(inRole(TypeRole::Member, partType(m->pointee, ctx, depth + 1)), cls);
    }
    case NodeKind::PackType:
    {
      // `RemoveReference<Args>...`, `typename Unwrapped<Args>::Type...` with Args bound: the
      // pattern once per element, each pack it names bound to that element, as a pack (a bare
      // `Args...` is the pack itself).
      Type* pattern = static_cast<PackType*>(t)->pattern;
      // An expression's pattern (`IndexSequence<(I * 2)...>`, the parser's PackType of one): each element's constant, as a
      // template argument (spec templates/expression_expanded_in_template_arguments).
      std::vector<const Ty*> elements;
      std::optional<bool> expanded = forEachElement(pattern, ctx, [&](const TypeContext& c) {
        const Ty* made = uint8_t(pattern->kind) > uint8_t(NodeKind::PackType) ? templateArgument(pattern, nullptr, c, depth + 1) : convertType(pattern, c, depth + 1);
        elements.push_back(c.openElement ? types.expansion(made) : made);
      });
      if (!expanded)
        return types.unknown();
      return *expanded ? types.pack(Span<const Ty*>{elements.data(), uint32_t(elements.size())}) : types.expansion(elements[0]);
    }
    default: return types.unknown();
  }
}

auto GlobalScope::Impl::namesValue(const Decl* d) -> bool
{
  return d && (d->kind == NodeKind::FunctionDecl || d->kind == NodeKind::EnumeratorDecl || d->kind == NodeKind::ParamDecl ||
               (d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef)));
}

auto GlobalScope::Impl::partType(Type* t, const TypeContext& ctx, int depth) -> const Ty*
{
  if (ctx.ofPart)
    return convertType(t, ctx, depth);
  TypeContext part = ctx;
  part.ofPart = true;
  return convertType(t, part, depth);
}

auto GlobalScope::Impl::fitsRole(TypeRole role, const Ty* t) -> bool
{
  if (!t || !t->isKnown())
    return true;
  const bool function = t->kind == TyKind::Function;
  const bool memberFunction = function && t->memberQualifiers() != 0; // (`void() const`: a member's type alone, [dcl.fct] 7)
  switch (role)
  {
    case TypeRole::Alone: return true;
    case TypeRole::Object: return t->kind != TyKind::Void && !function;
    case TypeRole::New: return t->kind != TyKind::Void && !t->isReference() && !function;
    case TypeRole::Pointee: return !t->isReference() && !memberFunction;
    case TypeRole::Referenced: return t->kind != TyKind::Void && !memberFunction;
    case TypeRole::Element: return t->kind != TyKind::Void && !t->isReference() && !function && !t->isUnboundedArray();
    case TypeRole::Result: return t->kind != TyKind::Array && !function;
    case TypeRole::Member: return t->kind != TyKind::Void && !t->isReference();
    case TypeRole::MemberClass: return t->kind == TyKind::Class || t->kind == TyKind::Lambda || t->kind == TyKind::Param || t->kind == TyKind::DependentMember;
  }
  return true;
}

auto GlobalScope::Impl::roleFault(TypeRole role, const Ty* t) const -> std::string
{
  if (t && t->kind == TyKind::Pack)
  {
    for (const Ty* e : t->args)
      if (std::string fault = roleFault(role, e); !fault.empty())
        return fault;
    return {};
  }
  if (fitsRole(role, t))
    return {};
  const std::string name = types.toString(t, &symbols);
  const std::string what = t->isReference()             ? "a reference, " + name
                           : t->kind == TyKind::Void     ? name
                           : t->kind == TyKind::Array    ? (t->isUnboundedArray() ? "an array without a length, " : "an array, ") + name
                           : t->kind == TyKind::Function ? (t->memberQualifiers() ? "a member function's type, " : "a function, ") + name
                                                         : name;
  switch (role)
  {
    case TypeRole::Alone: break;
    case TypeRole::Object: return "there is no object of type " + (t->kind == TyKind::Void ? name + ", which holds no value" : name + ", a function's");
    case TypeRole::New: return "new makes no object of " + (t->kind == TyKind::Void ? "type " + name : what);
    case TypeRole::Pointee: return "there is no pointer to " + what;
    case TypeRole::Referenced: return "there is no reference to " + what;
    case TypeRole::Element: return "there is no array of " + what;
    case TypeRole::Result: return "a function cannot return " + what;
    case TypeRole::Member: return "there is no member pointer to " + what;
    case TypeRole::MemberClass: return "there is no pointer to a member of " + what + ", which is no class";
  }
  return {};
}

auto GlobalScope::Impl::inRole(TypeRole role, const Ty* t) -> const Ty*
{
  if (!t || t->kind != TyKind::Pack)
    return fitsRole(role, t) ? t : types.refused();
  if (std::all_of(t->args.begin(), t->args.end(), [&](const Ty* e) { return fitsRole(role, e); }))
    return t;
  std::vector<const Ty*> parts;
  for (const Ty* e : t->args)
    parts.push_back(fitsRole(role, e) ? e : types.refused());
  return types.pack(Span<const Ty*>{parts.data(), uint32_t(parts.size())});
}

auto GlobalScope::Impl::forEachElement(Node* pattern, const TypeContext& ctx, const std::function<void(const TypeContext&)>& each) -> std::optional<bool>
{
  // Inside a pattern converted for one element of another expansion (ctx.subst binds its packs to that element,
  // Subst::Pair::pack): this expansion expands the packs it names whole, as C++ expands a pack by the innermost
  // expansion naming it ([temp.variadic] 5), as the interpreter's expansions do. Until 2026-12-01 they were the
  // element, so `struct Holder : Mixin<List<Ts...>, Ts>...` derived from Mixin<List<i32>, i32> and Mixin<List<f64>,
  // f64> where C++'s Holder<i32, f64> derives from Mixin<List<i32, f64>, i32> and Mixin<List<i32, f64>, f64>: a
  // static member reading `Self::count` through it gave 1 for 2, silently, and OpenTTD's StrongType::Typedef, whose
  // mixins take the class itself, `TProperties::mixin<Typedef<TBaseType, TTag, TProperties...>, TBaseType>...`,
  // compared another class (spec templates/nested_expansion_in_a_pack_of_bases).
  Subst wholeSubst;
  const TypeContext whole = expansionContext(ctx, wholeSubst);
  std::vector<Decl*> packs;
  if (whole.subst && !(isTypeNode(pattern) && isBarePack(static_cast<Type*>(pattern))))
    packsNamedIn(pattern, *whole.subst, packs, 0, ctx.locals, ctx.scope);
  if (packs.empty())
  {
    each(whole);
    return false;
  }
  size_t n = whole.subst->find(packs[0])->args.size();
  bool counted = true;
  for (Decl* pack : packs)
  {
    if (whole.subst->find(pack)->args.size() != n)
      return std::nullopt;
    counted = counted && countedPack(whole.subst->find(pack));
  }
  // The packs beside them that have no arguments yet have as many elements ([temp.variadic] 5), each of them a parameter of its own:
  // `Both<Ts, Us>...` of a member template's Us in Holder<i8, i32>. (Until 2026-12-28 the whole of Us stood for each, so that it
  // was never deduced and the call took another overload, silently.)
  std::vector<Decl*> open;
  if (counted)
    openPacksNamedIn(pattern, whole, open);
  for (size_t i = 0; i < n; ++i)
  {
    Subst element = *whole.subst;
    for (Decl* pack : open)
      element.pairs.push_back({pack, types.element(pack, uint32_t(i), uint32_t(n)), types.elements(pack, uint32_t(n))});
    TypeContext ectx = whole;
    for (Subst::Pair& pair : element.pairs)
      if (std::find(packs.begin(), packs.end(), pair.param) != packs.end())
      {
        const Ty* pack = pair.type;
        ectx.openElement = ectx.openElement || standsForAny(pack->args[i]);
        pair = {pair.param, types.patternOf(pack->args[i]), pack};
      }
    ectx.subst = &element;
    each(ectx);
  }
  return true;
}

auto GlobalScope::Impl::openPacksNamedIn(Node* pattern, const TypeContext& ctx, std::vector<Decl*>& out) -> void
{
  Subst open;
  for (size_t i = 0; ctx.locals && i < ctx.locals->items.size(); ++i)
    if (Decl* d = ctx.locals->items[i].decl; d && d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isPack &&
                                             !(ctx.subst && ctx.subst->find(d)))
      open.pairs.push_back({d, types.pack({})});
  if (!open.empty())
    packsNamedIn(pattern, open, out, 0, ctx.locals, ctx.scope);
}

auto GlobalScope::Impl::elementIn(const Ty* t, const Decl* pack, int depth) -> const Ty*
{
  if (!t || depth > maxNestedLevels)
    return nullptr;
  if (t->isElement() && (!pack || t->decl == pack))
    return t;
  const Ty* found = elementIn(t->inner, pack, depth + 1);
  for (size_t i = 0; !found && i < t->args.size(); ++i)
    found = elementIn(t->args[i], pack, depth + 1);
  return found;
}

auto GlobalScope::Impl::countFits(Span<Decl*> params, size_t count) -> bool
{
  const bool pack = !params.empty() && static_cast<TemplateParamDecl*>(params[params.size() - 1])->isPack;
  return pack ? count + 1 >= params.size() : count == params.size();
}

auto GlobalScope::Impl::completeArguments(Decl* def, size_t enclosing, std::vector<const Ty*>& args, int depth) -> bool
{
  const Span<Decl*> params = effectiveParams(def);
  if (std::any_of(args.begin() + std::min(enclosing, args.size()), args.end(), standsForAny))
    return true;
  if (args.size() < params.size() && args.size() >= enclosing)
  {
    Subst outer;
    for (size_t i = 0; i < enclosing; ++i)
      outer.pairs.push_back({params[i], args[i]});
    std::vector<const Ty*> own(args.begin() + enclosing, args.end());
    appendDefaultPatterns(def, own, depth + 1, &outer);
    args.resize(enclosing);
    args.insert(args.end(), own.begin(), own.end());
  }
  return countFits(params, args.size());
}

auto GlobalScope::Impl::expandedPattern(ParamDecl* pd, const TypeContext& ctx, int depth) -> const Ty*
{
  if (!pd || !pd->type)
    return nullptr;
  // (the pack's own forms, `Args&&`, `const Args&`, `Args*`, stay as they were: the explicit pack arguments' quirks,
  // templates/explicit_pack_template_arguments and std::call_once, rely on them)
  const Type* core = pd->type;
  for (;;)
  {
    if (core && core->kind == NodeKind::ConstType)
      core = static_cast<const ConstType*>(core)->inner;
    else if (core && core->kind == NodeKind::LRefType)
      core = static_cast<const LRefType*>(core)->referenced;
    else if (core && core->kind == NodeKind::RRefType)
      core = static_cast<const RRefType*>(core)->referenced;
    else if (core && core->kind == NodeKind::PointerType)
      core = static_cast<const PointerType*>(core)->pointee;
    else
      break;
  }
  if (!core || isBarePack(core))
    return nullptr;
  PackType expansion = expansionOf(pd->type, pd->token);
  const Ty* elements = partType(&expansion, ctx, depth + 1);
  if (!elements || elements->kind != TyKind::Pack || std::any_of(elements->args.begin(), elements->args.end(), [](const Ty* e) { return !e || !e->isKnown(); }))
    return nullptr;
  if (std::none_of(elements->args.begin(), elements->args.end(), [&](const Ty* e) { return types.isDependent(e); }))
    return elements;
  // Elements that name what is deduced (`Both<Ts, Us>...`, `Both<Ts, U>...`) are parameters where a pack of the class gives them, or of
  // another template around: it has no others, as the innermost template's own may have beside its explicit arguments.
  std::vector<Decl*> packs;
  packsNamedIn(pd->type, *ctx.subst, packs, 0, ctx.locals, ctx.scope);
  const Decl* innermost = nullptr;
  for (size_t i = ctx.locals ? ctx.locals->items.size() : 0; i-- > 0 && !innermost;)
    if (const Decl* d = ctx.locals->items[i].decl; d && d->kind == NodeKind::TemplateParamDecl)
      innermost = static_cast<const TemplateParamDecl*>(d)->of;
  return std::all_of(packs.begin(), packs.end(), [&](Decl* pack) { return countedPack(ctx.subst->find(pack)); }) &&
             std::any_of(packs.begin(), packs.end(), [&](Decl* pack) { return static_cast<TemplateParamDecl*>(pack)->of != innermost; })
           ? elements : nullptr;
}

auto GlobalScope::Impl::expansionOf(Type* pattern, uint32_t token) -> PackType
{
  PackType expansion{};
  expansion.kind = NodeKind::PackType;
  expansion.token = token;
  expansion.pattern = pattern;
  return expansion;
}

auto GlobalScope::Impl::classAroundCode(FunctionDecl* f) -> Scope*
{
  if (f->name.parts.size() < 2)
    return nullptr;
  // `int Flag<true>::f(Inner i)`: the specialisation's scope
  if (auto it = specializationMembers.find(f); it != specializationMembers.end())
    return it->second;
  if (auto it = outOfLineScope.find(f); it != outOfLineScope.end())
    return it->second; // (as finishIndex attached it)
  QualifiedName qualifier = f->name;
  qualifier.parts.count -= 1;
  LocalStack params(f);
  for (Decl* tp : f->templateParams)
    params.push(static_cast<TemplateParamDecl*>(tp)->name, tp);
  Lookup l = lookupQualified(qualifier, lexicalScopeOf(f), &params, 0);
  // An instance's copy of a specialisation's member: that specialisation's scope too, whose members the body reads
  // (`R r;` in `template <typename T> usize P<T, bool>::g()` is P<T, bool>'s R, never the primary template's).
  Scope* cls = copiedSpecializationScope(f, qualifier, l, params);
  if (!cls)
    cls = l.scope;
  return cls && (cls->kind == ScopeKind::Class || cls->kind == ScopeKind::Enum) ? cls : nullptr; // (a kpp enum's method: the enum's)
}

auto GlobalScope::Impl::classAroundInitializer(VariableDecl* v) -> Scope*
{
  if (v->name.parts.size() < 2 || (v->parent && v->parent->kind == NodeKind::FunctionDecl))
    return nullptr;
  // `template<class T> int Box<T*>::made = 20;`: the partial specialisation's scope
  if (auto it = specializationMembers.find(v); it != specializationMembers.end())
    return it->second;
  QualifiedName qualifier = v->name;
  qualifier.parts.count -= 1;
  LocalStack params(v);
  for (Decl* tp : v->templateParams)
    params.push(static_cast<TemplateParamDecl*>(tp)->name, tp);
  Scope* cls = lookupQualified(qualifier, lexicalScopeOf(v), &params, 0).scope;
  return cls && (cls->kind == ScopeKind::Class || cls->kind == ScopeKind::Enum) ? cls : nullptr;
}

auto GlobalScope::Impl::declContextFor(Decl* d, DeclContext& out, uint32_t at) -> void
{
  out.scope = lexicalScopeOf(d);
  // Its code sees the private names of the file it is written in and those of the lists that name it (design.md 15), as the
  // walk has them (LocalStack::writtenIn, code): for a member defined out of its class not the class's file's, which the scope
  // below tells. So does what codegen and the interpreter look up again in it (a local's type, `sizeof(Box)`, an instance's
  // argument in a static member's initializer).
  out.params = LocalStack(d);
  // `const PositionFunction Belt::functions[2][2] = {...}` outside its class: the class scope,
  // as C++ has it for what follows the name (the initializer's `AlignTo::Begin`).
  if (d->kind == NodeKind::VariableDecl)
    if (Scope* cls = classAroundInitializer(static_cast<VariableDecl*>(d)))
      out.scope = cls;
  for (Decl* p = d; p; p = p->parent)
    if (p != d && (p->kind == NodeKind::ClassDecl || p->kind == NodeKind::EnumDecl) && p->ownScope)
      break; // a member of a class (one declared in a function body included): that class's scope
    else if (p->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(p)->lambdaInstance)
      continue; // (a generic lambda's instance: the function it is written in)
    else if (p->kind == NodeKind::FunctionDecl)
    {
      // `int Box::f(const Terminal t) const` outside its class: the class scope, as C++ has it,
      // for the function and everything declared inside it.
      if (Scope* cls = classAroundCode(static_cast<FunctionDecl*>(p)))
      {
        if (p->flags & DF_Friend)
          out.params.befriending = out.scope;
        out.scope = cls;
      }
      break;
    }
  std::vector<Decl*> chain;
  for (Decl* p = d; p; p = p->parent)
    chain.push_back(p);
  // In a class of one element's copy of a `for constexpr` body: the loops' variables, which no scope has.
  const Subst* loops = nullptr;
  if (std::any_of(chain.begin(), chain.end(), [](Decl* p) { return p->elementMark && (p->kind == NodeKind::ClassDecl || p->kind == NodeKind::EnumDecl); }))
    loops = instanceSubstOf(d);
  uint32_t element = elementMarkAround(d);
  // Outermost first: the template parameters of each declaration, and inside function bodies (a member of a class declared in
  // one, `RailWithDirection railWithDirection;` with `using RailWithDirection = ...;` before the class) the aliases, classes
  // and enums that the body declares before d, which the parameters of a template of such a class and the members of a class
  // hide, d's own when d is one (as in pushEnclosingLocals). Until 2026-12-24 the body's came first: `using T = i64; struct
  // Local { template<typename T> struct Inner { T v; }; };` had 8 bytes for each T, and with `struct Item { i64 v; };` in the
  // body `struct Local { struct Item { i8 v; }; Item item; };` that Item, silently.
  bool inBody = false;
  for (size_t i = chain.size(); i-- > 0;)
  {
    for (Decl* tp : chain[i]->templateParams)
      out.params.push(static_cast<TemplateParamDecl*>(tp)->name, tp);
    if (i == 0 && d->ownScope) // (a class's bases and its alignment, which are looked up from around it: baseClauseLocals)
      pushHeaderNames(d->ownScope, out.params);
    if (chain[i]->kind != NodeKind::FunctionDecl)
    {
      if (inBody)
        out.params.enterFor(chain[i], i > 0 ? chain[i - 1] : nullptr);
      continue;
    }
    if (i == 0 && at == UINT32_MAX)
      break;
    auto* f = static_cast<FunctionDecl*>(chain[i]);
    const bool given = at != UINT32_MAX && (i == 0 || at > d->token) && (!f->endToken || at < f->endToken);
    // (around a generic lambda's instance, up to the lambda: its body's declarations are the copy's, LambdaExpr::instanceFunction)
    const uint32_t place = i > 0 && chain[i - 1]->kind == NodeKind::FunctionDecl ? chain[i - 1]->token : given ? at : d->token;
    if (loops)
      for (const Subst::Pair& p : loops->pairs)
        if (p.param && p.param->kind == NodeKind::TemplateParamDecl)
          out.params.push(static_cast<TemplateParamDecl*>(p.param)->name, p.param);
    loops = nullptr;
    // (Its variables too. Until 2026-12-25 only those that hid a type or a constant declared around them: `struct Local { decltype(t) v; };`,
    // measured by a constant above the function, before its walk, had the type of the program's t.)
    if (f->lambda)
      pushLambdaHead(f->lambda, place, out.params);
    for (Decl* p : f->params)
      if (p && p->token < place)
        pushNamesOf(p, out.params, true);
    inBody = inBody || i > 0;
    if (f->body && f->body->token < place)
      collectVisibleLocalAliases(f->body, place, out.params, 0, element, true);
    else // (Or in a lambda of a constructor's initializers, whose declarations are the constructor's.)
      collectInitializerLambdaAliases(f, place, out.params, element, true);
  }
}

auto GlobalScope::Impl::typeOfNamed(Decl* d, const Subst* subst, int depth) -> const Ty*
{
  if (isParameterPack(d) && d->kind == NodeKind::ParamDecl && subst && subst->ofElement())
  {
    Subst storage;
    std::vector<Decl*> packs;
    packsOfParameter(d, *withPacksWhole(TypeContext{nullptr, nullptr, subst}, storage), packs, 0, nullptr, nullptr);
    if (std::any_of(packs.begin(), packs.end(), [&](const Decl* pack) { return subst->pairOf(pack)->pack; }))
    {
      recordUse(USE_DeclaredType, d);
      const CachedEvaluation level;
      return level.ok ? computeDeclaredType(d, subst, depth) : types.unknown();
    }
  }
  return declaredTypeOf(d, subst, depth);
}

auto GlobalScope::Impl::declaredTypeOf(Decl* d, const Subst* subst, int /*depth*/) -> const Ty*
{
  if (!d)
    return types.unknown();
  // A closure type's call operator (closureCall): the closure type's signature, under any
  // substitution (a class derived from the closure asks with its own arguments, which name none of
  // the lambda's types) but one that has the arguments of a generic lambda's own parameters. Made from the lambda's walk: no
  // declaration's type to record or cache.
  if (maybeClosureCall(d))
    if (ClosureCall* c = closureCallOf(static_cast<FunctionDecl*>(d)))
      return subst && c->decl.isTemplate && std::all_of(d->templateParams.begin(), d->templateParams.end(), [&](Decl* p) { return subst->find(p); })
               ? closureSignature(*c, *subst)
               : c->signature;
  recordUse(USE_DeclaredType, d);
  // What a lambda in an expansion's pattern declares: its element's.
  Subst element;
  const bool ofPattern = elementClosures && boundToElement(d, subst, element);
  if (ofPattern)
    subst = &element;
  // A variable outside every template, a class's data member too, has one type under any asker's arguments: the one without any, as
  // an alias has (typeOfTypeDecl). Until 2026-12-24 it was computed under them, where an initializer that holds a lambda gave none
  // before its file's walk had typed it: a function's `requires (GIVEN() == 1)` that calls a constant lambda of another file could not
  // be evaluated, or could, by which file was walked first, and a partial specialization `Size<sizeof(GIVEN)>` matched nothing, SILENT
  // (spec templates/auto_constant_named_under_arguments_before_its_declaration_is_walked).
  else if (subst && !subst->empty() && d->kind == NodeKind::VariableDecl && d->templateParams.empty() && outsideTemplates(d))
    subst = nullptr;
  bool useCache = !subst || subst->empty();
  if (useCache)
    if (const Ty* cached = d->cachedType.load(std::memory_order_acquire))
      return cachedNestingFits(unpackNesting(d->typeNeeded.load(std::memory_order_relaxed))) ? cached : types.unknown();
  // Under a substitution, the answer kept for the declaration and the substitution (DeclaredAnswer). A
  // static_assert's answers are its own: there a class's size is the code generator's, which an answer computed with the
  // ordinary layout would decide instead, and one that needed a size is not kept (as memberConstant's). Until 2026-12-21
  // none was kept there, so a type written through several members of an instance, each of which reads several of the
  // instance before it, was computed anew at each: Eigen's checks of `a * b * c` did not end.
  const bool exact = exactLayoutOnly;
  bool keep = !useCache && !(exact && constHooks()) && answersKept.load(std::memory_order_relaxed) && !declaredInFunction(d);
  size_t keptHash = keep ? declaredHash(d, *subst, exact) : 0;
  KeptShard<DeclaredAnswer>& keptShard = declaredShards[(keptHash >> 52) % std::size(declaredShards)];
  auto same = [&](const DeclaredAnswer& a) { return a.same(d, *subst, exact); };
  if (keep)
    if (const DeclaredAnswer* hit = keptShard.find(keptHash, same))
    {
      replayUses(hit->uses);
      return cachedNestingFits(hit->needed) ? hit->type : types.unknown();
    }
  // What computing it reads belongs to the declaration's type, which any later asker shares;
  // seen through a substitution it is the asker's own (and not cached).
  // A copy's declaration is its walk's, which asks first and is done again as a whole, with a new copy. Until 2026-12-23 the copy
  // shared the record of the declaration it was copied from, as whose the reads were taken: `u8 bytes[sizeof(Data)]` in the copy of a
  // constant's lambda kept its length when an edit gave Data a member, SILENT (spec
  // kpp/server_constant_that_measures_a_class_in_its_lambda_follows_an_edit).
  std::optional<RecordInto> into;
  std::optional<CollectNothing> apart;
  if (useCache && recordingDependencies && !d->inCopy)
    into.emplace(typeDependenciesOf(d));
  if (useCache && !d->inCopy)
    apart.emplace();
  // A declaration whose type this thread is computing already (a C struct's member `UOW UOW;`, whose
  // type's name finds the member first, then the typedef): no type from here, at once, and the way
  // past it is taken (a name's other meaning); it ran on to the bound of 40 before, and the bound of
  // levels now. Not kept by what it was cut through from (cycleCutAt).
  // Under a substitution, the same one: a member whose declared type names its class's next instance's
  // (Eigen's `h_array_reduce<Reducer, T, N, n - 1>::run` in its own return type) asks for itself again when the
  // argument is not known (`n - 1` of a template parameter n). Until 2026-12-13 only a computation without one was
  // cut: the recursion ran on until a bound stopped it, and nothing computed below that is kept, so each level asked
  // the next again: checking the class template alone passed 3 GB in 24 s, and converting Eigen 10 GB in 80 s.
  for (const TypeInProgress& p : typesInProgress)
    if (p.decl == d && sameArguments(p.subst, subst))
    {
      cutCycle(p.level);
      return types.unknown();
    }
  // Under a substitution, one computed earlier in the outermost such computation (SubstTypeMemo).
  std::optional<SubstTypeMemo> ownMemo;
  std::vector<const void*> memoKey;
  if (!useCache && !substTypeMemo)
  {
    ownMemo.emplace(); // the outermost one under a substitution: what it computes inside is kept there
    ownMemo->rootLevel = cachedLevels + 1;
  }
  else if (!useCache && cachedLevels + 1 - substTypeMemo->rootLevel >= SubstTypeMemo::fromLevel && !subst->ofElement()) // (whose key has no packs)
  {
    memoKey.push_back(d);
    for (const Subst::Pair& p : subst->pairs)
    {
      memoKey.push_back(p.param);
      memoKey.push_back(p.type);
    }
    if (substTypeMemo->types)
      if (auto it = substTypeMemo->types->find(memoKey); it != substTypeMemo->types->end())
      {
        replayUses(it->second.uses);
        layoutNeeded = layoutNeeded || it->second.layout;
        return cachedNestingFits(it->second.needed) ? it->second.type : types.unknown();
      }
  }
  struct MemoScope
  {
    explicit MemoScope(std::optional<SubstTypeMemo>& own) : active(own.has_value())
    {
      if (active)
        substTypeMemo = &*own;
    }
    ~MemoScope()
    {
      if (active)
        substTypeMemo = nullptr;
    }
    MemoScope(const MemoScope&) = delete;
    MemoScope& operator=(const MemoScope&) = delete;

    bool active;
  } memoScope(ownMemo);
  LayoutOfItsOwn layout;
  // What computing it reads, for the askers a kept answer or the memo's entry answers.
  std::optional<CollectUses> collected;
  if (keep || !memoKey.empty())
    collected.emplace();
  // As if asked from the top, whoever asks from how deep: a level of its own (CachedEvaluation),
  // which bounds a recursion through declarations (`using A2 = W<A1>;`, a member alias naming
  // its class's next instance's) and keeps how much deeper it nested beside the type it keeps.
  // (Each declaration counted the depth of its asker on, cut at 40: an alias of an alias of ... 8
  // deep, or a type written 21 class templates deep, named a class 'not declared'.)
  CachedEvaluation level;
  if (!level.ok)
    return types.unknown();
  struct InProgress
  {
    InProgress(Decl* d, const Subst* subst) { typesInProgress.push_back({d, subst, cachedLevels}); }
    ~InProgress() { typesInProgress.pop_back(); }
    InProgress(const InProgress&) = delete;
    InProgress& operator=(const InProgress&) = delete;
  } inProgress(d, useCache ? nullptr : subst);
  uint64_t cuts = lookupCuts;
  const Ty* result = computeDeclaredType(d, subst, 0, ofPattern);
  // A cycle cut through an outer computation's declaration: this answer holds for the way in this
  // asker came, not for every asker (kept, it would answer by which came first).
  bool cutFromOutside = level.cutFromOutside();
  // C's calling convention on what a C header declares (its functions' types, its typedefs', fields'
  // and parameters' function pointers) and on an extern "C" function's own type (withCConvention).
  if (result && result->isKnown() && d->file && d->file->isImported)
    result = withCConvention(result, true);
  else if (result && d->kind == NodeKind::FunctionDecl && (d->flags & DF_ExternC) && result->kind == TyKind::Function)
    result = withCConvention(result, false);
  // Only a known type, auto-free, computed without a trip: an unknown one may come from a deduction
  // not possible yet, and kept it would answer every later asker, so later uses were typed or not by
  // which thread asked first; one computed past a bound may hold unknown parts (W<?>).
  if (!memoKey.empty() && !level.tripped() && !cutFromOutside)
  {
    if (!substTypeMemo->types)
      substTypeMemo->types.emplace();
    substTypeMemo->types->emplace(std::move(memoKey), SubstTypeMemo::Entry{result, level.needed(), collected->uses, layoutNeeded});
  }
  if (keep && result->isKnown() && !containsAuto(result) && !mentionsUnknown(result) && !level.tripped() && !cutFromOutside && lookupCuts == cuts &&
      !(exact && layoutNeeded))
  {
    // (Another thread's where that one was first: the same type but for a closure in it, `using Rule = decltype([](T a) {...});`,
    // which each computation makes anew.)
    DeclaredAnswer answer{d, *subst, exact, keptHash, result, collected->uses, level.needed()};
    result = keptShard.keep(std::make_unique<DeclaredAnswer>(std::move(answer)), same)->type;
  }
  if (useCache && result->isKnown() && !containsAuto(result) && !level.tripped() && !cutFromOutside)
    if (std::optional<uint32_t> needed = packNesting(level.needed()))
    {
      d->typeNeeded.store(*needed, std::memory_order_relaxed);
      d->cachedType.store(result, std::memory_order_release);
    }
  return result;
}

auto GlobalScope::Impl::defaultArgument(TemplateParamDecl* p, const Decl* holder, const TypeContext& ctx, int depth) -> const Ty*
{
  const bool exact = exactLayoutOnly;
  if (!ctx.subst || ctx.subst->empty() || (exact && constHooks()) || !answersKept.load(std::memory_order_relaxed) ||
      holder->kind == NodeKind::FunctionDecl || declaredInFunction(holder))
    return templateArgument(p->defaultArg, p, ctx, depth);
  const Subst subst = *ctx.subst; // (the caller's grows with each default)
  const size_t hash = declaredHash(p, subst, exact);
  KeptShard<DeclaredAnswer>& shard = declaredShards[(hash >> 52) % std::size(declaredShards)];
  auto same = [&](const DeclaredAnswer& a) { return a.same(p, subst, exact); };
  if (const DeclaredAnswer* hit = shard.find(hash, same))
  {
    replayUses(hit->uses);
    return cachedNestingFits(hit->needed) ? hit->type : types.unknown();
  }
  // (a default that names its own template with too few arguments again: cut at once, as declaredTypeOf's cycles)
  for (const TypeInProgress& t : typesInProgress)
    if (t.decl == p && sameArguments(t.subst, &subst))
    {
      cutCycle(t.level);
      return types.unknown();
    }
  LayoutOfItsOwn layout;
  CollectUses collected;
  CachedEvaluation level;
  if (!level.ok)
    return types.unknown();
  const uint64_t cuts = lookupCuts;
  typesInProgress.push_back({p, &subst, cachedLevels});
  const Ty* result = templateArgument(p->defaultArg, p, ctx, 0);
  typesInProgress.pop_back();
  if (result && result->isKnown() && !containsAuto(result) && !mentionsUnknown(result) && !level.tripped() && !level.cutFromOutside() &&
      lookupCuts == cuts && !(exact && layoutNeeded))
  {
    DeclaredAnswer answer{p, subst, exact, hash, result, collected.uses, level.needed()};
    result = shard.keep(std::make_unique<DeclaredAnswer>(std::move(answer)), same)->type; // (as declaredTypeOf)
  }
  return result;
}

auto GlobalScope::Impl::sameArguments(const Subst* a, const Subst* b) -> bool
{
  bool aNone = !a || a->empty(), bNone = !b || b->empty();
  if (aNone || bNone)
    return aNone == bNone;
  return a->failed == b->failed && a->ofSpecialization == b->ofSpecialization && a->pairs == b->pairs;
}

auto GlobalScope::Impl::argumentsAround(const Decl* d, const Subst* s, Subst& storage) -> const Subst*
{
  if (!s || s->empty() || declaredInFunction(d))
    return s;
  // (another declaration of a class template, or the one that a specialization specializes, has parameters of its own)
  const auto sameClass = [](const Decl* a, const Decl* b)
  {
    if (a->kind != NodeKind::ClassDecl || b->kind != NodeKind::ClassDecl)
      return false;
    const QualifiedName& one = static_cast<const ClassDecl*>(a)->name;
    const QualifiedName& other = static_cast<const ClassDecl*>(b)->name;
    return !one.empty() && !other.empty() && one.last().symbol == other.last().symbol;
  };
  const auto named = [&](const Subst::Pair& p)
  {
    if (!p.param || p.param->kind != NodeKind::TemplateParamDecl)
      return true;
    const Decl* of = static_cast<const TemplateParamDecl*>(p.param)->of;
    if (!of || (of->kind != NodeKind::FunctionDecl && of->kind != NodeKind::ClassDecl))
      return true;
    for (const Decl* around = d->parent; around; around = around->parent)
      if (around == of || sameClass(around, of))
        return true;
    return false;
  };
  if (std::all_of(s->pairs.begin(), s->pairs.end(), named))
    return s;
  storage = *s;
  storage.pairs.clear();
  for (const Subst::Pair& p : s->pairs)
    if (named(p))
      storage.pairs.push_back(p);
  return &storage;
}

auto GlobalScope::Impl::declaredHash(const Decl* d, const Subst& s, bool exact) -> size_t
{
  uint64_t h = reinterpret_cast<uintptr_t>(d) * 0x9E3779B97F4A7C15ull;
  h = (h ^ (uint64_t(s.failed) | uint64_t(s.ofSpecialization) << 1 | uint64_t(exact) << 2)) * 0xC4CEB9FE1A85EC53ull;
  for (const Subst::Pair& p : s.pairs)
  {
    h = (h ^ reinterpret_cast<uintptr_t>(p.param)) * 0x9E3779B97F4A7C15ull;
    h = (h ^ reinterpret_cast<uintptr_t>(p.type)) * 0xFF51AFD7ED558CCDull;
    if (p.pack)
      h = (h ^ reinterpret_cast<uintptr_t>(p.pack)) * 0x9E3779B97F4A7C15ull;
  }
  return size_t(h ^ (h >> 29));
}

auto GlobalScope::Impl::namesFunctionsOwn(const QualifiedName& name, const Decl* d) const -> bool
{
  if (name.empty() || name.typeQualifier || std::any_of(name.parts.begin(), name.parts.end(), [](const NamePart& p) { return p.hasTemplateArgs; }))
    return false;
  if (d->kind != NodeKind::EnumeratorDecl && !(d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef)))
    return false;
  // The classes and enumerations around it, from the innermost, up to the function: those the name writes, by their names.
  size_t left = name.parts.size() - 1;
  for (const Decl* p = d->parent; p; p = p->parent)
  {
    if (p->kind == NodeKind::FunctionDecl)
      return left == 0;
    if (p->kind != NodeKind::EnumDecl && p->kind != NodeKind::ClassDecl)
      return false;
    const QualifiedName& around = p->kind == NodeKind::EnumDecl ? static_cast<const EnumDecl*>(p)->name : static_cast<const ClassDecl*>(p)->name;
    uint32_t symbol = around.empty() ? UINT32_MAX : around.last().symbol;
    if (left > 0 && symbol == name.parts[left - 1].symbol)
      --left;
    else if (left > 0 && p->kind == NodeKind::ClassDecl)
      return false;
  }
  return false;
}

auto GlobalScope::Impl::declaredInFunction(const Decl* d) -> bool
{
  for (const Decl* p = d->parent; p; p = p->parent)
    if (p->kind == NodeKind::FunctionDecl)
      return true;
  return false;
}

auto GlobalScope::Impl::withCConvention(const Ty* t, bool nested, int depth) -> const Ty*
{
  if (!t || depth > 16)
    return t;
  switch (t->kind)
  {
    case TyKind::Pointer:
    case TyKind::LRef:
    case TyKind::RRef:
    case TyKind::Array:
    {
      const Ty* inner = withCConvention(t->inner, true, depth + 1);
      if (inner == t->inner)
        return t;
      const Ty* r = t->kind == TyKind::Pointer ? types.pointer(inner)
                    : t->kind == TyKind::LRef  ? types.lref(inner)
                    : t->kind == TyKind::RRef  ? types.rref(inner)
                                               : types.arrayLike(t, inner);
      return types.qualified(r, t->isConst, t->isVolatile);
    }
    case TyKind::Function:
    {
      std::vector<const Ty*> params(t->args.begin(), t->args.end());
      const Ty* result = t->inner;
      bool changed = false;
      if (nested)
      {
        for (const Ty*& p : params)
        {
          const Ty* q = withCConvention(p, true, depth + 1);
          changed = changed || q != p;
          p = q;
        }
        const Ty* r = withCConvention(result, true, depth + 1);
        changed = changed || r != result;
        result = r;
      }
      auto byValue = [&](const Ty* x)
      {
        x = x ? types.unqualified(x) : nullptr;
        return x && x->kind == TyKind::Class;
      };
      bool c = t->isCConvention() || byValue(result) || std::any_of(params.begin(), params.end(), byValue);
      if (!changed && c == t->isCConvention())
        return t;
      return types.function(result, Span<const Ty*>{params.data(), uint32_t(params.size())}, t->variadic, c, t->isNoexcept(), t->decl, t->memberQualifiers());
    }
    default:
      return t;
  }
}

auto GlobalScope::Impl::instanceSubstShard(const Decl* copy) -> InstanceSubstShard&
{
  return instanceSubstShards[(reinterpret_cast<uintptr_t>(copy) >> 6) % std::size(instanceSubstShards)];
}

auto GlobalScope::Impl::recordInstanceSubst(const Decl* copy, const Subst& s, const PatternPlace& place) -> void
{
  InstanceArguments own{s, place.empty() ? nullptr : std::make_unique<const PatternPlace>(place)}; // copied outside the lock
  InstanceSubstShard& shard = instanceSubstShard(copy);
  std::lock_guard lock(shard.mutex);
  shard.records.emplace(copy, std::move(own));
}

auto GlobalScope::Impl::instanceSubstOf(const Decl* d) -> const Subst*
{
  bool inClass = false;
  for (const Decl* p = d; p; p = p->parent)
  {
    if (p->kind == NodeKind::ClassDecl || p->kind == NodeKind::EnumDecl)
    {
      inClass = true;
      if (p->elementMark) // (a class of one element's copy of a `for constexpr` body: its arguments, the element bound)
      {
        InstanceSubstShard& shard = instanceSubstShard(p);
        std::lock_guard lock(shard.mutex);
        if (auto it = shard.records.find(p); it != shard.records.end())
          return &it->second.subst;
      }
    }
    else if (p->kind == NodeKind::FunctionDecl && (p->attributes & ATTR_InstanceCopy))
    {
      if (!inClass && p->parent && p->parent->elementMark)
        continue; // (a private copy of a member of such a class: the class's, next)
      if (!inClass)
        return nullptr;
      InstanceSubstShard& shard = instanceSubstShard(p);
      std::lock_guard lock(shard.mutex);
      auto it = shard.records.find(p);
      return it == shard.records.end() ? nullptr : &it->second.subst;
    }
  }
  return nullptr;
}

auto GlobalScope::Impl::patternPlaceOf(const Decl* d) -> PatternPlace
{
  for (const Decl* p = d; p; p = p->parent)
    if (p->kind == NodeKind::FunctionDecl && static_cast<const FunctionDecl*>(p)->lambdaInstance)
    {
      InstanceSubstShard& shard = instanceSubstShard(p);
      std::lock_guard lock(shard.mutex);
      if (auto it = shard.records.find(p); it != shard.records.end() && it->second.place)
        return *it->second.place;
    }
  return {};
}

auto GlobalScope::Impl::withInstanceSubst(const Decl* d, const Subst* subst) -> Subst
{
  Subst out = subst ? *subst : Subst{};
  if (const Subst* inst = instanceSubstOf(d))
    for (const Subst::Pair& p : inst->pairs)
    {
      const auto known = std::find_if(out.pairs.begin(), out.pairs.end(), [&](const Subst::Pair& q) { return q.param == p.param; });
      if (known == out.pairs.end())
        out.pairs.push_back(p);
      else if (p.pack && (known->type == p.type || known->type == p.pack))
        *known = p;
    }
  return out;
}

auto GlobalScope::Impl::codeSubst(const Decl* d, Subst subst) -> Subst
{
  for (const Decl* p = d; p; p = p->parent)
    if (p->elementMark && (p->kind == NodeKind::ClassDecl || p->kind == NodeKind::EnumDecl))
      return withInstanceSubst(d, &subst);
  // (asked of the class: d may be a function's copy, whose own record is made of this)
  if (const Subst* around = d->parent ? instanceSubstOf(d->parent) : nullptr; around && around->ofElement())
    return withInstanceSubst(d->parent, &subst);
  return subst;
}

auto GlobalScope::Impl::argumentsIn(const Decl* context, const TemplateArgs& args) -> Subst
{
  Subst s = wholeSubst(args);
  if (!instanceSubstOf(context))
    return s;
  s = withInstanceSubst(context, &s);
  for (Subst::Pair& p : s.pairs)
    if (p.pack && std::find(args.elementPacks.begin(), args.elementPacks.end(), p.param) != args.elementPacks.end())
      p = {p.param, p.pack};
  return s;
}

auto GlobalScope::Impl::deducedFromInitializer(const Ty* t, VariableDecl* v, const TypeContext& ctx) -> const Ty*
{
  Span<Expr*> args{&v->init, 1};
  ClassInit init = v->bracedInit ? ClassInit::Direct : ClassInit::Copy;
  if (v->init->kind == NodeKind::BraceInitExpr)
  {
    args = static_cast<BraceInitExpr*>(v->init)->args;
    if (!v->bracedInit)
      init = ClassInit::CopyList;
  }
  else if (v->init->kind == NodeKind::FunctionalCastExpr && static_cast<FunctionalCastExpr*>(v->init)->type == v->type)
  {
    args = static_cast<FunctionalCastExpr*>(v->init)->args; // the parser's `T x(args)`
    init = ClassInit::Direct;
  }
  std::vector<Expr*> typed;
  std::vector<const Ty*> given;
  for (Expr* a : args)
  {
    Expr* copy = nullptr;
    const Ty* at = a && a->kind != NodeKind::BraceInitExpr ? typeOfSignatureExpression(a, ctx, &copy) : nullptr;
    if (!at || !at->isKnown() || types.isDependent(at))
      return nullptr;
    typed.push_back(copy);
    given.push_back(at);
  }
  // The name of several functions is the one that a parameter asks for, as where the walk deduces: until 2026-12-28 the first of them, so
  // that `constexpr Plain call{&over};` was made of it, silently, and a parameter that asks for another took none.
  ResolveStats scratch;
  Walker w(*this, scratch, localsOf(ctx), ctx.tokens ? *ctx.tokens : *v->file->tokens, ctx.tokens ? ctx.text : v->file->text);
  w.scope = ctx.scope;
  w.activeSubst = ctx.subst;
  const Span<Expr*> arguments{typed.data(), uint32_t(typed.size())};
  const Walker::WalkedArgs walked(w, arguments, std::move(given));
  std::vector<const Ty*> argTypes = w.argTypesOf(arguments);
  const Ty* list = nullptr;
  if (v->init->kind == NodeKind::BraceInitExpr && !argTypes.empty())
  {
    // (as braceListType makes it of a list that the walk has typed)
    const bool lvalues = types.stripRef(argTypes[0])->kind != TyKind::Array &&
                         std::all_of(argTypes.begin(), argTypes.end(), [](const Ty* a) { return a->kind == TyKind::LRef; });
    list = types.braceList(braceListDecl(), lvalues ? argTypes[0] : types.decay(argTypes[0]), Span<const Ty*>{argTypes.data(), uint32_t(argTypes.size())},
                           static_cast<BraceInitExpr*>(v->init)->designators);
  }
  return deduceClassArgs(t, argTypes, init, list);
}

auto GlobalScope::Impl::namesNothingAround(const Decl* d) -> bool
{
  const Type* t = nullptr;
  if (d->kind == NodeKind::ParamDecl)
    t = static_cast<const ParamDecl*>(d)->isPack ? nullptr : static_cast<const ParamDecl*>(d)->type;
  else if (d->kind == NodeKind::VariableDecl)
    t = d->builtin || static_cast<const VariableDecl*>(d)->name.parts.size() > 1 ? nullptr : static_cast<const VariableDecl*>(d)->type;
  while (t)
    switch (t->kind)
    {
      case NodeKind::BuiltinType: return true;
      case NodeKind::NamedType:
      {
        const auto* named = static_cast<const NamedType*>(t);
        const LocalStack code(d);
        return !named->elaborated && !named->sizeofOperand && namesNumberType(named->name, nullptr, &code);
      }
      case NodeKind::ConstType: t = static_cast<const ConstType*>(t)->inner; break;
      case NodeKind::PointerType: t = static_cast<const PointerType*>(t)->pointee; break;
      case NodeKind::LRefType: t = static_cast<const LRefType*>(t)->referenced; break;
      case NodeKind::RRefType: t = static_cast<const RRefType*>(t)->referenced; break;
      default: return false;
    }
  return false;
}

auto GlobalScope::Impl::computeDeclaredType(Decl* d, const Subst* subst, int depth, bool ofPattern) -> const Ty*
{
  DeclContext dc;
  if (namesNothingAround(d)) // (what is declared around it, a function's locals up to it, is collected for no name then)
    dc.params = LocalStack(d);
  else
    declContextFor(d, dc);
  Subst withInstance; // `const PrototypeType* prototype` in a class of an instance's body
  if (instanceSubstOf(d))
  {
    withInstance = withInstanceSubst(d, subst);
    subst = &withInstance;
  }
  TypeContext ctx{dc.scope, &dc.params, subst, d->file ? d->file->tokens : nullptr, d->file ? d->file->text : std::string_view()};
  // (a variable's or a parameter's own type is read by the walk of the template's code, which has stand-ins)
  ctx.matched = d->kind == NodeKind::FunctionDecl || d->kind == NodeKind::UsingAliasDecl || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef));
  switch (d->kind)
  {
    case NodeKind::VariableDecl:
    {
      auto* v = static_cast<VariableDecl*>(d);
      if (v->builtin == BUILTIN_EnumValues && v->parent && v->parent->kind == NodeKind::EnumDecl)
        // E::values (an edit of the enumerators forgets this type, and what read it is found as a changed declaration's type
        // is: GlobalScope::forgetEnumerators; recorded here, every edit of an enumeration would find E::values' declared type
        // reading a changed list, which declines it)
        return types.array(enumTypeIn(v->parent, subst), uint32_t(enumeratorCount(v->parent, false)));
      // An explicit specialization's static member defined outside its class (`template<> const char
      // Helper<char>::tabs[This::MAX_TABS + 1] = ...;`, Unreal's TCStringSpcHelper<ANSICHAR>::TabArray): its type under the
      // arguments its name gives the class, which the class's members it names need (until 2026-11-22 none: no constant bound).
      Subst ofInstance;
      if (!subst && v->name.parts.size() > 1 && v->name.parts[v->name.parts.size() - 2].hasTemplateArgs &&
          !(v->parent && v->parent->kind == NodeKind::FunctionDecl))
      {
        ofInstance = qualifierSubst(v->name, ctx, depth + 1, dc.scope);
        bool concrete = !ofInstance.pairs.empty() && std::all_of(ofInstance.pairs.begin(), ofInstance.pairs.end(), [&](const Subst::Pair& q) {
          return q.type && q.type->isKnown() && !types.isDependent(q.type);
        });
        if (concrete)
          ctx.subst = &ofInstance;
      }
      const Ty* t = writtenType(v, dc.params, ctx, depth + 1);
      if (!(v->flags & (DF_Typedef | DF_Extern | DF_ExternC))) // (`extern F puts;` declares a function)
        t = inRole(TypeRole::Object, t);
      // A string literal initialising an array of characters may stand in braces (`uint8_t
      // text[] = {"abc"}` is `= "abc"`, C++ [dcl.init.string]), and in parentheses (`char text[]("abc")`, until 2026-12-23
      // an array of one).
      Expr* literal = v->init;
      if (t && t->kind == TyKind::Array && literal && (types.unqualified(t->inner)->kind == TyKind::Char || types.unqualified(t->inner)->kind == TyKind::Int))
      {
        if (literal->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(literal)->args.size() == 1)
          literal = static_cast<BraceInitExpr*>(literal)->args[0];
        else if (literal->kind == NodeKind::FunctionalCastExpr && !static_cast<FunctionalCastExpr*>(literal)->braced &&
                 static_cast<FunctionalCastExpr*>(literal)->args.size() == 1)
          literal = static_cast<FunctionalCastExpr*>(literal)->args[0];
      }
      if (t && t->isUnboundedArray() && literal && literal->kind == NodeKind::LiteralExpr &&
          static_cast<LiteralExpr*>(literal)->literalKind == TokenKind::String)
      {
        if (std::optional<ConstValue> s = constString(static_cast<LiteralExpr*>(literal), ctx))
          t = types.array(t->inner, uint32_t(s->parts->size())); // `char s[] = "abc"`: its four chars
        else if (const Ty* wide = stringLiteralArray(literal, types.pointer(t->inner), types))
          t = types.array(t->inner, wide->count); // `const wchar_t w[] = L"abc"`: its code units and the null
      }
      else if (t && t->isUnboundedArray() && v->init && v->init->kind == NodeKind::BraceInitExpr)
      {
        // `double a[] = {1, 2}`: an element for each value, or for each run of values an element
        // takes with its braces elided (`In a[] = {1, 2, 3, 4}`: two, D, 2026-11-06: it was four).
        // The walk checks the bound again (checkElidedBound).
        t = arrayOfValues(t, static_cast<BraceInitExpr*>(v->init)->args, ctx);
      }
      else if (t && t->isUnboundedArray() && v->init && v->init->kind == NodeKind::FunctionalCastExpr &&
               !static_cast<FunctionalCastExpr*>(v->init)->braced && !static_cast<FunctionalCastExpr*>(v->init)->args.empty())
      {
        // `int a[](1, 2, 3)` (C++20, [dcl.init.general] 16.5): an element for each value, none elided.
        bool expands = false;
        for (Expr* a : static_cast<FunctionalCastExpr*>(v->init)->args)
          expands = expands || (a->kind == NodeKind::UnaryExpr && static_cast<UnaryExpr*>(a)->postfix && P(static_cast<UnaryExpr*>(a)->op) == P::Ellipsis);
        if (!expands)
          t = types.array(t->inner, uint32_t(static_cast<FunctionalCastExpr*>(v->init)->args.size()));
      }
      // A static data member declared without its bound (`static Type const types[];`) has the
      // bound of its out-of-line definition (`Highlights::types[] = {...}`), as in C++.
      if (t && t->isUnboundedArray() && !v->init)
      {
        auto it = variableDefinitions.find(v);
        if (it != variableDefinitions.end() && it->second != v)
          if (const Ty* defined = declaredTypeOf(it->second, subst, depth + 1); defined && defined->kind == TyKind::Array && defined->count != 0)
            t = types.array(t->inner, defined->count);
      }
      // `static constexpr Array accessors = {&S::a, &S::b};` used before the walk reaches the
      // initializer (by a member function written above it): the class's arguments from the
      // initializer (CTAD), as the walk deduces a local's.
      if (v->init && isUndeducedClassTemplate(t) && !(v->parent && v->parent->kind == NodeKind::FunctionDecl) &&
          deducesClassArgs(v->type, ctx.scope, ctx.locals, ctx.subst, depth))
        if (const Ty* deduced = deducedFromInitializer(t, v, ctx))
          t = t->isConst || t->isVolatile ? types.qualified(deduced, t->isConst, t->isVolatile) : deduced; // (`const Box g{1};` is a const Box<int>)
      // A constexpr variable is const (`decltype(COUNT)` is `const int`), an array of them of
      // const elements; one whose type is deduced stays as deduced.
      if ((v->flags & DF_Constexpr) && t && t->isKnown() && !t->isReference() && !containsAuto(t))
        t = t->kind == TyKind::Array ? types.arrayLike(t, types.qualified(t->inner, true, false)) : types.qualified(t, true, false);
      // `static constexpr auto parts = { Part(A), Part(B) };`, `constexpr auto numbers = { 5, 6, 7 };`: an InitializerList of the
      // elements' type ([dcl.type.auto.deduct] 4), from the copy of the initializer that a walk of its own types under the
      // class's arguments (constInitializerOf, the copy constant evaluation reads): a class template's instance has its own
      // elements' types, and a use before its file's walk reaches the declaration the type that a use after it has. Until
      // 2026-12-02 an instance's member stayed `auto` (codegen's "the type const auto of NameExpr": OpenTTD's goal_gui widgets).
      if (containsAuto(t) && !t->isReference() && v->init && v->init->kind == NodeKind::BraceInitExpr && !v->bracedInit && v->templateParams.empty() &&
          !(v->parent && v->parent->kind == NodeKind::FunctionDecl))
      {
        Span<Decl*> classParams = v->parent && v->parent->kind == NodeKind::ClassDecl ? effectiveParams(v->parent) : Span<Decl*>{};
        Subst ofClass; // (the class's arguments alone, the record's key, as constValueOfDecl has them)
        for (Decl* p : classParams)
          if (const Ty* a = subst ? subst->find(p) : nullptr)
            ofClass.pairs.push_back({p, a});
        if (ofClass.pairs.size() == classParams.size()) // (none for the template itself: the walk deduces its own)
          if (Expr* walked = constInitializerOf(v, ofClass.empty() ? nullptr : &ofClass); walked && walked != v->init && walked->kind == NodeKind::BraceInitExpr)
            if (const Ty* list = initializerListOfElements(static_cast<BraceInitExpr*>(walked)))
              if (const Ty* deduced = deduceVariable(v, t, list, walked); deduced && deduced->isKnown() && !containsAuto(deduced))
                return (v->flags & DF_Constexpr) && !deduced->isReference() ? types.qualified(deduced, true, false) : deduced;
      }
      // `auto migrate = [](auto& value, auto from, auto to) { ... };` at namespace scope, named above
      // it (a member function's body before it, order-independent symbols): its closure type from
      // a walk of its own of the initializer (constInitializerOf: a copy that keeps the walk's
      // closures, typed once and shared), the lambda's environment registered there, so that the
      // use above can call it. (Without it the use saw an unknown type until its file's walk
      // reached the declaration, by the walks' order.) So a class's static member too, a class template's from the copy for its
      // instance's arguments, whose closures are the ones that the instance's member holds (instanceInitializer): until 2026-12-24
      // it had the closure type of a copy made for the question alone, "a closure initialised from another lambda's closure". And a
      // variable template's, for its own arguments (until 2026-12-25 the same error, or "a variable template whose type the checker
      // could not tell").
      const bool staticMember = v->parent && v->parent->kind == NodeKind::ClassDecl && (v->flags & DF_Static);
      const bool ofNamespace = !v->parent || v->parent->kind == NodeKind::NamespaceDecl;
      if (containsAuto(t) && v->init && (ofNamespace || staticMember) && hasLambda(v->init))
      {
        // (the class's parameters, or a variable template's own and then its classes', the innermost's first, as constVariableInstance has
        // them: their arguments alone are the record's key)
        std::vector<Decl*> params(v->templateParams.begin(), v->templateParams.end());
        if (staticMember && params.empty())
          for (Decl* p : effectiveParams(v->parent))
            params.push_back(p);
        else if (staticMember)
          for (const Decl* cls = v->parent; cls && cls->kind == NodeKind::ClassDecl; cls = cls->parent)
            params.insert(params.end(), cls->templateParams.begin(), cls->templateParams.end());
        Subst own;
        for (Decl* p : params)
          if (const Ty* a = subst ? subst->find(p) : nullptr)
            own.pairs.push_back({p, a});
        if (own.pairs.size() == params.size() && (!own.empty() || !v->init->ty || !v->init->ty->isKnown()))
          if (Expr* walked = constInitializerOf(v, own.empty() ? nullptr : &own);
              walked && walked != v->init && walked->ty && walked->ty->isKnown() && !types.isDependent(walked->ty))
            if (const Ty* deduced = deduceVariable(v, t, walked->ty, walked); deduced && deduced->isKnown() && !containsAuto(deduced))
              return (v->flags & DF_Constexpr) && !deduced->isReference() ? types.qualified(deduced, true, false) : deduced;
      }
      if (containsAuto(t) && v->init && subst && !subst->empty() && staticMember)
      {
        // `static constexpr auto FOLD = fold;` in a class template: the initializer's type under
        // this instance's arguments (the walker deduces it only for the template itself).
        if (const Ty* init = typeOfSignatureExpression(v->init, ctx); init && init->isKnown() && !types.isDependent(init))
          if (const Ty* deduced = deduceVariable(v, t, init, v->init); deduced && deduced->isKnown() && !containsAuto(deduced))
            return (v->flags & DF_Constexpr) && !deduced->isReference() ? types.qualified(deduced, true, false) : deduced;
      }
      // (Also when its own file's walk typed the initializer as unknown: that walk came before
      // some uses and after others, so the uses saw it or this deduction by the threads' order. And a variable template's for the
      // arguments asked for, whose own walk types it for its parameters: until 2026-12-24 `sizeof(GIVEN<i64>)` of `template<typename T>
      // constexpr auto GIVEN = T(8);` was no constant once that walk had come.)
      const bool forArguments = subst && !subst->empty() && v->init && v->init->ty && types.isDependent(v->init->ty);
      // (A function's variable that its walk has not reached yet too: a class declared after it whose member is a `decltype(v)`.)
      const bool ofFunction = v->parent && v->parent->kind == NodeKind::FunctionDecl;
      if (containsAuto(t) && v->init && (!v->init->ty || (!ofFunction && !v->init->ty->isKnown()) || (!ofFunction && forArguments)) && v->init->kind != NodeKind::BraceInitExpr &&
          (!subst || subst->empty() || !v->parent || v->parent->kind == NodeKind::NamespaceDecl) && !hasLambda(v->init))
      {
        // `const auto CONTEXT_FULL = (CONTEXT_CONTROL | ...);` naming `const auto` globals the
        // walk has not reached yet: theirs from their initializers now, in any order (no lambda
        // among them, whose copy would be another closure type than the walk's).
        // Also inside a template instance: a namespace-scope variable's type depends on no arguments.
        if (const Ty* init = typeOfSignatureExpression(v->init, ctx); init && init->isKnown() && !types.isDependent(init))
          if (const Ty* deduced = deduceVariable(v, t, init, v->init); deduced && deduced->isKnown() && !containsAuto(deduced))
            return (v->flags & DF_Constexpr) && !deduced->isReference() ? types.qualified(deduced, true, false) : deduced;
      }
      // A namespace-scope variable's initializer that its file's walk has typed, while that walk has not stored the type it
      // deduces from it yet (Walker's cachedType.store, just after): that deduction, from the type the walk gave the
      // initializer, as the walker's own uses of a global's name take it. Until 2026-12-03 the declared `auto`, which a use
      // in another thread in between that takes its type from here alone kept: typeid(x), whose `x` the parser reads as a
      // type's name, was codegen's "typeid of an unknown type (operand: NamedType, auto)", in
      // kpp/lambda_names_with_a_file_left_out once on CI's Windows debug-info run and in 8 of 1,000 Linux builds of it, and
      // for an `auto` global without a lambda in 4 of 2,000. Not for the forms whose deduction the walk takes from a part of
      // the initializer (`auto f{e}`, `auto& r(x)`, a list's elements). (Nor a class template's static member, whose instances have
      // each their own.)
      if (containsAuto(t) && v->init && v->init->kind != NodeKind::BraceInitExpr &&
          !(v->init->kind == NodeKind::FunctionalCastExpr && static_cast<FunctionalCastExpr*>(v->init)->type == v->type) &&
          (!subst || subst->empty()) && (ofNamespace || (staticMember && outsideTemplates(v))) && v->templateParams.empty())
        if (const Ty* typed = v->init->ty; typed && typed->isKnown() && !types.isDependent(typed))
          if (const Ty* deduced = deduceVariable(v, t, typed, v->init); deduced && deduced->isKnown() && !containsAuto(deduced))
            return (v->flags & DF_Constexpr) && !deduced->isReference() ? types.qualified(deduced, true, false) : deduced;
      if (types.isDependent(t) && containsAuto(t))
        return t; // Deduced from the initializer by the walker when it reaches the declaration.
      return t;
    }
    case NodeKind::ParamDecl:
    {
      auto* pd = static_cast<ParamDecl*>(d);
      // `const Box<Ts>&... boxes` with Ts bound: the pack of its elements' types, as the function's type has them
      // (the code generator takes a pack parameter's elements from here)
      // In the pattern of an expansion the parameter of the function around it is that element's alone; one of a lambda in the
      // pattern, `Ts... rest`, is a pack there too.
      Subst storage;
      if (pd->isPack && subst && (ofPattern || !subst->ofElement()))
      {
        if (const Ty* elements = expandedPattern(pd, ctx, depth))
          return elements;
        ctx = expansionContext(ctx, storage);
      }
      const Ty* t = partType(pd->type, ctx, depth + 1);
      // `double m[3][3]` is a pointer parameter, and so is `PreChangeCheck check` of a function type, a pointer to it ([dcl.fct] 5;
      // until 2026-12-01 the function type: a call through it called the parameter's own slot)
      return parameterType(t);
    }
    case NodeKind::EnumeratorDecl:
      return d->parent && d->parent->kind == NodeKind::EnumDecl ? enumTypeIn(d->parent, subst) : types.intType();
    case NodeKind::FunctionDecl:
    {
      auto* f = static_cast<FunctionDecl*>(d);
      const Ty* result = declaredResult(f, ctx, depth);
      // A decltype in a parameter's type is typed anew too, naming the parameters before it ([basic.scope.param]:
      // `decltype(alloc.capacity()) n` after `A& alloc`). Until 2026-11-30 none was in scope there, so under the deduced
      // arguments the expression did not form and the template was no candidate: "a call that did not resolve yet" (spec
      // templates/decltype_parameter_type_after_deduction).
      TypeContext pctx = ctx;
      pctx.function = f;
      std::vector<const Ty*> params;
      const bool open = parameterTypes(f->params, pctx, depth, params);
      return types.function(result, Span<const Ty*>{params.data(), uint32_t(params.size())}, open || (f->flags & DF_Variadic));
    }
    case NodeKind::ClassDecl:
    case NodeKind::EnumDecl:
      return selfType(d);
    case NodeKind::TemplateParamDecl:
    {
      auto* p = static_cast<TemplateParamDecl*>(d);
      if (subst)
        if (const Ty* t = subst->find(d))
          return p->isType || t->kind != TyKind::Value ? t : t->inner; // a value parameter has its type
      if (p->isType)
        return types.param(d);
      return p->valueType ? convertType(p->valueType, ctx, depth + 1) : types.intType();
    }
    case NodeKind::UsingAliasDecl:
      return convertType(static_cast<UsingAliasDecl*>(d)->type, ctx, depth + 1);
    default:
      return types.unknown();
  }
}

auto GlobalScope::Impl::declaredResult(FunctionDecl* f, const TypeContext& ctx, int depth) -> const Ty*
{
  if (f->flags & (DF_Constructor | DF_Destructor))
    return types.voidType();
  if (f->flags & DF_Conversion)
    return asPattern(partType(f->name.last().convType, ctx, depth + 1));
  // A class's defaulted `auto operator<=>` (a member or friend defaulted in it, or a member defaulted after it) returns
  // the common comparison category of its bases' and members' `<=>` ([class.spaceship] 2), and has no body to deduce it
  // from: kpp's three orderings are one type, std::strong_ordering (orderingType). Until 2026-12-15 it stayed `auto`, so
  // `auto r = a <=> b;` was code generation's "a local of unknown type", a function returning `a <=> b` its "the type
  // auto of FunctionDecl", and a constant of it no constant.
  if (defaultedAutoThreeWay(f))
    return orderingType();
  TypeContext rctx = ctx;
  rctx.function = f; // a decltype in the return type is typed anew under an instantiation's arguments
  // An out-of-line member definition's leading return type is written before its class's name, and is looked up
  // where the definition is, not in the class (only what follows the name is: [basic.lookup.unqual]; the walk
  // reads it there too): `B A<B>::first()` returns the parameter B where A has a member B, which hides the
  // parameter in the definition's parameters and body ([temp.local] 7). An instance's copy of such a definition
  // too, which outOfLineScope does not hold (its class found from its name, declContextFor): the copy's result was
  // A's B, a struct, where the instance returns its argument, so the check of each instance's return statements
  // took `return 7;` for a conversion of 7 to A<u8>::B.
  const bool copy = (f->attributes & ATTR_InstanceCopy) && f->name.parts.size() > 1;
  const bool outOfLine = outOfLineScope.count(f) || (copy && ctx.scope && ctx.scope->kind == ScopeKind::Class);
  if (!f->trailingReturn && outOfLine)
    rctx.scope = lexicalScopeOf(f);
  return inRole(TypeRole::Result, partType(f->trailingReturn ? f->trailingReturn : f->returnType, rctx, depth + 1));
}

auto GlobalScope::Impl::resultForms(FunctionDecl* f, const Subst& s) -> bool
{
  if (!f->returnType || f->trailingReturn || (f->flags & (DF_Constructor | DF_Destructor | DF_Conversion)))
    return true; // (a closure's call operator writes none before its parameters)
  recordUse(USE_DeclaredType, f);
  for (const TypeInProgress& p : typesInProgress)
    if (p.decl == f && sameArguments(p.subst, &s))
    {
      cutCycle(p.level);
      return true; // (asked in computing it: nothing tells)
    }
  CachedEvaluation level;
  if (!level.ok)
    return true;
  DeclContext dc;
  declContextFor(f, dc);
  const Subst subst = instanceSubstOf(f) ? withInstanceSubst(f, &s) : s;
  TypeContext ctx{dc.scope, &dc.params, &subst, f->file ? f->file->tokens : nullptr,
                  f->file ? f->file->text : std::string_view()};
  ctx.matched = true;
  typesInProgress.push_back({f, &s, cachedLevels});
  const Ty* result = declaredResult(f, ctx, 0);
  typesInProgress.pop_back();
  return level.tripped() || (result && !mentionsUnknown(result) && !namesMissingMember(result));
}

auto GlobalScope::Impl::parameterTypes(Span<Decl*> params, const TypeContext& ctx, int depth, std::vector<const Ty*>& out) -> bool
{
  bool open = false;
  for (Decl* p : params)
  {
    auto* pd = static_cast<ParamDecl*>(p);
    if (const Ty* elements = pd->isPack && ctx.subst ? expandedPattern(pd, ctx, depth) : nullptr)
    {
      // `const Box<Ts>&... boxes` with Ts bound: the pattern once per element, one parameter each ([temp.variadic] 5);
      // until 2026-11-10 one parameter, the pack spliced into the class's arguments (Box<int, char>), so no call took it.
      // Before the pattern is converted with its pack whole: that made the class Box<int, char>, an instance C++ does not
      // have, whose static_asserts were then checked (until 2026-12-22; Unreal's `const TArrayView<T>& ...Views`).
      for (const Ty* e : elements->args)
        out.push_back(e->kind == TyKind::Array || e->kind == TyKind::Function ? parameterType(e) : !e->isReference() ? types.unqualified(e) : e);
      continue;
    }
    // (`f(double m[3][3])` takes a pointer, as in C, and `f(void callback(i32))` a pointer to the function)
    Subst storage;
    const Ty* pt = asPattern(parameterType(partType(pd->type, pd->isPack ? expansionContext(ctx, storage) : ctx, depth + 1)));
    if (pt && !pt->isReference() && pt->kind != TyKind::Pack)
      pt = types.unqualified(pt); // `f(const int x)` is f(int): the const is the definition's business
    if (pd->isPack && spliceIfPack(pt, out))
      continue; // a deduced pack (`Args...`, `Args&&...`): one parameter per element
    out.push_back(pt);
    open = open || pd->isPack;
  }
  return open;
}

auto GlobalScope::Impl::autoThreeWay(const FunctionDecl* f) -> bool
{
  if (f->name.empty() || f->name.last().special != 2 || P(f->name.last().opToken) != P::Spaceship)
    return false;
  const Type* written = f->trailingReturn ? f->trailingReturn : f->returnType;
  return written && written->kind == NodeKind::AutoType && !static_cast<const AutoType*>(written)->constraint &&
         !static_cast<const AutoType*>(written)->isDecltypeAuto;
}

auto GlobalScope::Impl::defaultedAutoThreeWay(const FunctionDecl* f) -> bool
{
  return (f->flags & DF_Default) && autoThreeWay(f) && ((f->parent && f->parent->kind == NodeKind::ClassDecl) || f->name.parts.size() > 1);
}

auto GlobalScope::Impl::containsAuto(const Ty* t) const -> bool
{
  for (; t; t = t->inner)
    if (t->kind == TyKind::Auto)
      return true;
  return false;
}

// The answer is kept in the type, which never changes (a draft is one from the start). Until 2026-12-29 each question walked the whole
// type, down to 16 levels: 3.7 % of the processor time of Blender's clean debug build, whose Eigen expressions are types of many levels.
auto GlobalScope::Impl::mentionsUnknown(const Ty* t, bool drafts) -> bool
{
  if (!t)
    return false;
  const int at = drafts ? 2 : 0;
  std::atomic_ref<uint8_t> kept(t->unknownIn);
  if (const int known = kept.load(std::memory_order_relaxed) >> at & 3)
    return known == 2;
  auto in = [&](const Ty* part) { return mentionsUnknown(part, drafts); };
  // (`{}`: a list of no elements, whose element's type is none)
  const bool found = !t->isKnown() || (drafts && t->kind == TyKind::Class && t->decl && (t->decl->attributes & ATTR_Draft)) ||
                     (!(t->isBraceList() && t->inner && t->inner->args.empty()) && (in(t->inner) || std::any_of(t->args.begin(), t->args.end(), in)));
  kept.fetch_or(uint8_t((found ? 2 : 1) << at), std::memory_order_relaxed);
  return found;
}

auto GlobalScope::Impl::mentionsRefused(const Ty* t, int depth) -> bool
{
  if (!t || depth > 16)
    return false;
  return t->isRefused() || mentionsRefused(t->inner, depth + 1) || std::any_of(t->args.begin(), t->args.end(), [&](const Ty* a) { return mentionsRefused(a, depth + 1); });
}

auto GlobalScope::Impl::mentionsAuto(const Ty* t, int depth) -> bool
{
  if (!t || depth > 16)
    return false;
  return t->kind == TyKind::Auto || mentionsAuto(t->inner, depth + 1) ||
         std::any_of(t->args.begin(), t->args.end(), [&](const Ty* a) { return mentionsAuto(a, depth + 1); });
}

auto GlobalScope::Impl::mentionsUntold(const Ty* t, int depth) -> bool
{
  if (!t || depth > 16)
    return false;
  return (t->kind == TyKind::Param && !t->decl) || mentionsUntold(t->inner, depth + 1) ||
         std::any_of(t->args.begin(), t->args.end(), [&](const Ty* a) { return mentionsUntold(a, depth + 1); });
}

auto GlobalScope::Impl::asPattern(const Ty* t) -> const Ty*
{
  if (!t || !types.isDependent(t) || !mentionsUntold(t))
    return t;
  Subst untold;
  untold.pairs.push_back({nullptr, types.unknown()});
  untold.keepsMembers = true;
  return substitute(t, untold);
}

auto GlobalScope::Impl::namesOpen(Node* n, const TypeContext& ctx) -> bool
{
  bool found = false;
  forEachNode(n, [&](Node* x)
  {
    const QualifiedName* name = x->kind == NodeKind::NamedType ? &static_cast<NamedType*>(x)->name : x->kind == NodeKind::NameExpr ? &static_cast<NameExpr*>(x)->name : nullptr;
    Decl* d = !found && ctx.locals && name && !name->global && !name->parts.empty() ? ctx.locals->find(name->parts[0].symbol) : nullptr;
    if (!d)
      return;
    if (d->kind == NodeKind::TemplateParamDecl)
    {
      const Ty* bound = ctx.subst ? ctx.subst->find(d) : nullptr;
      found = !bound || types.isDependent(bound);
    }
    else if (d->kind == NodeKind::ParamDecl || d->kind == NodeKind::VariableDecl)
    {
      const Ty* t = declaredTypeOf(d, ctx.subst, 0);
      found = t && types.isDependent(t);
    }
  });
  return found;
}

auto GlobalScope::Impl::listGiven(const BraceInitExpr* list, std::vector<const Ty*> elements) -> const Ty*
{
  const Ty* typed = braceListType(list, braceListDecl(), types);
  const auto several = [](const Ty* t) { return t && t->isFunctionSet(); };
  if (!typed || std::none_of(elements.begin(), elements.end(), several))
    return typed;
  const auto told = std::find_if_not(elements.begin(), elements.end(), several);
  return types.braceList(braceListDecl(), told != elements.end() && *told ? types.decay(*told) : elements[0],
                         Span<const Ty*>{elements.data(), uint32_t(elements.size())}, list->designators);
}

auto GlobalScope::Impl::initializerListOfElements(const BraceInitExpr* list) -> const Ty*
{
  Decl* il = initializerListDecl();
  if (!il || !list || list->args.empty() || !list->designators.empty())
    return nullptr;
  const Ty* element = nullptr;
  auto isElement = [&](const Ty* t)
  {
    if (!t->isKnown() || t->kind == TyKind::Pack || types.isDependent(t))
      return false;
    t = types.unqualified(types.decay(types.stripRef(t)));
    if (element && t != element)
      return false;
    element = t;
    return true;
  };
  for (const Expr* a : list->args)
  {
    if (!a || a->kind == NodeKind::BraceInitExpr || !a->ty)
      return nullptr;
    // (each that an expansion stands for, `{args..., last}`: until 2026-12-23 such a list had no type here)
    if (a->ty->kind == TyKind::Pack ? !std::all_of(a->ty->args.begin(), a->ty->args.end(), isElement) : !isElement(a->ty))
      return nullptr;
  }
  return element ? types.classType(il, Span<const Ty*>{&element, 1}) : nullptr; // (`{args...}` of no element: no type)
}

auto GlobalScope::Impl::deduceAuto(const Ty* pattern, const Ty* init, const Expr* initExpr) -> const Ty*
{
  if (!pattern || !init || !init->isKnown())
    return types.unknown();
  if (pattern == types.decltypeAutoType())
    return init; // `decltype(auto)`: the expression's decltype, references kept
  if (init->kind == TyKind::Pack)
  {
    // `[...w = values]`, `[&...w = values]`: a variable for each element. (Until 2026-12-22 each of its element's type as it is:
    // `[...w = values]() mutable { ((w.x = 1), ...); }` wrote a const object where a value was one, an error.)
    std::vector<const Ty*> elements;
    for (const Ty* element : init->args)
      elements.push_back(deduceAuto(pattern, element));
    return types.pack(Span<const Ty*>{elements.data(), uint32_t(elements.size())});
  }
  if (pattern->kind == TyKind::Auto)
    return pattern->isConst ? types.qualified(types.decay(init), true, false) : types.decay(init);
  // `const auto& marker = L"INVTEXT";`, `auto&& text = "abc";`: a string literal is an lvalue of its array (const
  // wchar_t[8]), which a reference binds whole, as a `const T&` parameter deduces T from it ([dcl.type.auto.deduct] 4);
  // `auto` and `auto*` take the pointer it decays to. Until 2026-11-30 the reference bound that pointer: sizeof(marker) was
  // a pointer's 8, silently, and Unreal's UE_ARRAY_COUNT(marker) no call. (`const auto&&` is left as it was: C++ binds no
  // rvalue reference to the literal.)
  if ((pattern->kind == TyKind::LRef || (pattern->kind == TyKind::RRef && pattern->inner->kind == TyKind::Auto && !pattern->inner->isConst &&
                                         !pattern->inner->isVolatile)) &&
      init->kind == TyKind::Pointer && initExpr)
    if (const Ty* array = stringLiteralArray(initExpr, init, types))
      init = types.lref(array);
  auto leaf = [&](const Ty* p) -> const Ty*
  {
    const Ty* base = types.stripRef(init);
    return types.qualified(base, p->isConst, p->isVolatile);
  };
  switch (pattern->kind)
  {
    case TyKind::LRef:
      return pattern->inner->kind == TyKind::Auto ? types.lref(leaf(pattern->inner)) : types.lref(deduceAuto(pattern->inner, init));
    case TyKind::RRef:
    {
      if (pattern->inner->kind != TyKind::Auto)
        return types.rref(deduceAuto(pattern->inner, init));
      // `auto&&`, a forwarding reference ([dcl.type.auto.deduct] 4, deduced as for a `T&&`
      // parameter): an lvalue reference for an lvalue (a named variable, a member, `*p`: their
      // type no reference, so initExpr says it; a call returning T&: its type), an rvalue
      // reference for an rvalue. Until 2026-11-05 `auto&& value = this->state;` was an AIState&&,
      // so decltype(value) and forward<decltype(value)>(value), which moved it, were not C++'s.
      // `const auto&&` is no forwarding reference: an rvalue reference to const, always.
      if (pattern->inner->isConst || pattern->inner->isVolatile)
        return types.rref(leaf(pattern->inner));
      if (init->kind == TyKind::LRef || isLvalueExpression(initExpr))
        return types.lref(types.stripRef(init));
      return init->kind == TyKind::RRef ? init : types.rref(init);
    }
    case TyKind::Pointer:
    {
      const Ty* base = types.stripRef(init);
      if (base->kind == TyKind::Array || base->kind == TyKind::Function)
        base = types.decay(base); // `auto* m = uniforms.matrix;`: the array decays to a pointer to its first element
      if (pattern->inner->kind == TyKind::Auto && base->kind == TyKind::Pointer)
        return types.qualified(types.pointer(types.qualified(base->inner, pattern->inner->isConst, false)), pattern->isConst, false);
      if (base->kind == TyKind::Pointer)
        return types.pointer(deduceAuto(pattern->inner, base->inner));
      return types.unknown();
    }
    default:
      return types.unknown();
  }
}

auto GlobalScope::Impl::walkedTypeOf(Decl* d) -> const Ty*
{
  auto told = [&](const Ty* t) { return t && t->isKnown() && !containsAuto(t); };
  if (const Ty* walked = d->cachedType.load(std::memory_order_acquire); told(walked))
    return walked;
  auto* v = d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d) : nullptr;
  if (!v || !v->init || !told(v->init->ty) || v->init->kind == NodeKind::BraceInitExpr)
    return types.unknown();
  const Ty* deduced = deduceVariable(v, declaredTypeOf(v, nullptr, 0), v->init->ty, v->init);
  if (!told(deduced))
    return types.unknown();
  return (v->flags & DF_Constexpr) && !deduced->isReference() ? types.qualified(deduced, true, deduced->isVolatile) : deduced;
}

auto GlobalScope::Impl::deduceVariable(const VariableDecl* v, const Ty* pattern, const Ty* init, const Expr* initExpr) -> const Ty*
{
  if (v && !v->structuredBindings.empty() && pattern && pattern->kind == TyKind::Auto && pattern != types.decltypeAutoType() && init && init->isKnown())
    if (const Ty* object = types.stripRef(init); object->kind == TyKind::Array)
      return types.qualified(object, pattern->isConst, pattern->isVolatile);
  // `decltype(auto)`: the initializer's decltype on every path that types the variable, `static inline decltype(auto) format =
  // "%.9g";` an lvalue of its array, const char(&)[5] (decltypeOfExpression, idempotent where a caller took it already). Until
  // 2026-11-30 a class template instance's static member, and any such variable named in a template instance, took the type of the
  // initializer as an expression, the pointer the literal decays to: sizeof 8, silently, and Unreal's `Builder.Appendf(
  // FConstants::FormatFloat32, ...)`, constrained on an array, no candidate.
  if (pattern == types.decltypeAutoType() && initExpr && init && init->isKnown())
    init = decltypeOfExpression(initExpr, init, types);
  return deduceAuto(pattern, init, initExpr);
}

auto GlobalScope::Impl::deducedShape(const Ty* pattern, const Ty* deduced) -> const Ty*
{
  if (pattern && containsAuto(pattern) && deduced && deduced->isKnown())
    return deduceAuto(pattern, deduced);
  return types.decay(deduced);
}

auto GlobalScope::Impl::astMentionsAuto(const Type* t) -> bool
{
  for (;;)
  {
    if (!t)
      return false;
    switch (t->kind)
    {
      case NodeKind::AutoType: return true;
      case NodeKind::DecltypeType: return static_cast<const DecltypeType*>(t)->isAuto;
      case NodeKind::ConstType: t = static_cast<const ConstType*>(t)->inner; break;
      case NodeKind::PointerType: t = static_cast<const PointerType*>(t)->pointee; break;
      case NodeKind::LRefType: t = static_cast<const LRefType*>(t)->referenced; break;
      case NodeKind::RRefType: t = static_cast<const RRefType*>(t)->referenced; break;
      default: return false;
    }
  }
}

auto GlobalScope::Impl::astMentionsDecltype(Node* n, int depth) -> bool
{
  if (!n || depth > 16 || !isTypeNode(n))
    return false;
  switch (n->kind)
  {
    case NodeKind::DecltypeType: return !static_cast<DecltypeType*>(n)->isAuto;
    case NodeKind::ConstType: return astMentionsDecltype(static_cast<ConstType*>(n)->inner, depth + 1);
    case NodeKind::PointerType: return astMentionsDecltype(static_cast<PointerType*>(n)->pointee, depth + 1);
    case NodeKind::LRefType: return astMentionsDecltype(static_cast<LRefType*>(n)->referenced, depth + 1);
    case NodeKind::RRefType: return astMentionsDecltype(static_cast<RRefType*>(n)->referenced, depth + 1);
    case NodeKind::NamedType:
      if (astMentionsDecltype(static_cast<NamedType*>(n)->name.typeQualifier, depth + 1))
        return true; // `typename decltype(t.make())::made`
      for (const NamePart& part : static_cast<NamedType*>(n)->name.parts)
        for (Node* arg : part.templateArgs)
          if (astMentionsDecltype(arg, depth + 1))
            return true;
      return false;
    default: return false;
  }
}

auto GlobalScope::Impl::dependentPart(Expr* e) const -> bool
{
  bool found = false;
  forEachNode(e, [&](Node* n)
  {
    const Ty* t = n->kind >= NodeKind::NameExpr ? static_cast<Expr*>(n)->ty : nullptr;
    found = found || (t && t->kind != TyKind::Function && types.isDependent(t)); // (a function template's name has the template's own type)
  });
  return found;
}

auto GlobalScope::Impl::mentionsBound(Node* n, const Subst& s, int depth) -> bool
{
  if (!n)
    return false;
  if (depth > 32)
    return true;
  auto bound = [&](uint32_t symbol)
  {
    for (const Subst::Pair& p : s.pairs)
      if (p.param && p.param->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(p.param)->name == symbol)
        return true;
    return false;
  };
  auto inName = [&](const QualifiedName& q)
  {
    if (q.typeQualifier && mentionsBound(q.typeQualifier, s, depth + 1))
      return true;
    for (const NamePart& part : q.parts)
    {
      if (part.symbol != UINT32_MAX && bound(part.symbol))
        return true;
      for (Node* a : part.templateArgs)
        if (mentionsBound(a, s, depth + 1))
          return true;
      if (part.convType && mentionsBound(part.convType, s, depth + 1))
        return true;
    }
    return false;
  };
  auto any = [&](Span<Expr*> list)
  {
    for (Expr* e : list)
      if (mentionsBound(e, s, depth + 1))
        return true;
    return false;
  };
  switch (n->kind)
  {
    case NodeKind::NamedType: return inName(static_cast<NamedType*>(n)->name);
    case NodeKind::PointerType: return mentionsBound(static_cast<PointerType*>(n)->pointee, s, depth + 1);
    case NodeKind::LRefType: return mentionsBound(static_cast<LRefType*>(n)->referenced, s, depth + 1);
    case NodeKind::RRefType: return mentionsBound(static_cast<RRefType*>(n)->referenced, s, depth + 1);
    case NodeKind::ConstType: return mentionsBound(static_cast<ConstType*>(n)->inner, s, depth + 1);
    case NodeKind::ArrayType:
      return mentionsBound(static_cast<ArrayType*>(n)->element, s, depth + 1) || mentionsBound(static_cast<ArrayType*>(n)->size, s, depth + 1);
    case NodeKind::DecltypeType: return mentionsBound(static_cast<DecltypeType*>(n)->expr, s, depth + 1);
    case NodeKind::PackType: return mentionsBound(static_cast<PackType*>(n)->pattern, s, depth + 1);
    case NodeKind::MemberPointerType:
      return mentionsBound(static_cast<MemberPointerType*>(n)->classType, s, depth + 1) || mentionsBound(static_cast<MemberPointerType*>(n)->pointee, s, depth + 1);
    case NodeKind::FunctionType: // (and a call that the parser took for one, `Kind<limit()>`)
    {
      auto* f = static_cast<FunctionType*>(n);
      return mentionsBound(f->result, s, depth + 1) || mentionsBound(f->noexceptCondition, s, depth + 1) || mentionsBound(f->asCall, s, depth + 1) ||
             std::any_of(f->params.begin(), f->params.end(), [&](Decl* p) { return p && mentionsBound(static_cast<ParamDecl*>(p)->type, s, depth + 1); });
    }
    case NodeKind::BuiltinType: case NodeKind::AutoType: return false;
    case NodeKind::NameExpr: return inName(static_cast<NameExpr*>(n)->name);
    case NodeKind::LiteralExpr: case NodeKind::ThisExpr: return false;
    case NodeKind::CallExpr: return mentionsBound(static_cast<CallExpr*>(n)->callee, s, depth + 1) || any(static_cast<CallExpr*>(n)->args);
    case NodeKind::MemberExpr: return mentionsBound(static_cast<MemberExpr*>(n)->base, s, depth + 1) || inName(static_cast<MemberExpr*>(n)->member);
    case NodeKind::IndexExpr: return mentionsBound(static_cast<IndexExpr*>(n)->base, s, depth + 1) || any(static_cast<IndexExpr*>(n)->args);
    case NodeKind::UnaryExpr: return mentionsBound(static_cast<UnaryExpr*>(n)->operand, s, depth + 1);
    case NodeKind::BinaryExpr: return mentionsBound(static_cast<BinaryExpr*>(n)->lhs, s, depth + 1) || mentionsBound(static_cast<BinaryExpr*>(n)->rhs, s, depth + 1);
    case NodeKind::ConditionalExpr:
      return mentionsBound(static_cast<ConditionalExpr*>(n)->cond, s, depth + 1) || mentionsBound(static_cast<ConditionalExpr*>(n)->then, s, depth + 1) ||
             mentionsBound(static_cast<ConditionalExpr*>(n)->else_, s, depth + 1);
    case NodeKind::CastExpr: return mentionsBound(static_cast<CastExpr*>(n)->type, s, depth + 1) || mentionsBound(static_cast<CastExpr*>(n)->operand, s, depth + 1);
    case NodeKind::NamedCastExpr:
      return mentionsBound(static_cast<NamedCastExpr*>(n)->type, s, depth + 1) || mentionsBound(static_cast<NamedCastExpr*>(n)->operand, s, depth + 1);
    case NodeKind::SizeofExpr: return mentionsBound(static_cast<SizeofExpr*>(n)->type, s, depth + 1) || mentionsBound(static_cast<SizeofExpr*>(n)->operand, s, depth + 1);
    case NodeKind::FunctionalCastExpr:
      return mentionsBound(static_cast<FunctionalCastExpr*>(n)->type, s, depth + 1) || any(static_cast<FunctionalCastExpr*>(n)->args);
    case NodeKind::BraceInitExpr: return any(static_cast<BraceInitExpr*>(n)->args);
    case NodeKind::ParenExpr: return mentionsBound(static_cast<ParenExpr*>(n)->inner, s, depth + 1);
    case NodeKind::NewExpr: return mentionsBound(static_cast<NewExpr*>(n)->type, s, depth + 1) || any(static_cast<NewExpr*>(n)->args);
    default: return true;
  }
}

auto GlobalScope::Impl::lambdasTypedFor(Expr* e, const Subst& s) -> bool
{
  if (!e || !e->ty || !e->ty->isKnown() || types.isDependent(e->ty) || mentionsUnknown(e->ty) || !hasLambda(e))
    return false;
  // The arguments of the walk that made l's closure are those of all that l is written in: s has them, and others only of what
  // names l from within (an alias that a generic lambda's body names, declared around it).
  const auto typedFor = [&](const LambdaExpr* l)
  {
    const Ty* t = l->ty; // (made by the walk of this very node, as no element's of a pack)
    if (!t || t->kind != TyKind::Lambda || t->decl != l->closure || t->count != 0 || t->value == 0 ||
        static_cast<const ClassDecl*>(l->closure)->patterns != 0)
      return false;
    const std::optional<Subst> made = lambdaInstanceSubst(t);
    const auto writtenIn = [&](const Decl* param)
    {
      for (const Decl* d = l->closure; d; d = d->parent)
        if (std::find(d->templateParams.begin(), d->templateParams.end(), param) != d->templateParams.end())
          return true;
      return false;
    };
    const auto same = [&](const Subst::Pair& p) { return s.findWhole(p.param) == p.whole(); };
    const auto notItsOwn = [&](const Subst::Pair& p) { return made->pairOf(p.param) || !writtenIn(p.param); };
    return made && std::all_of(made->pairs.begin(), made->pairs.end(), same) &&
           std::all_of(s.pairs.begin(), s.pairs.end(), notItsOwn);
  };
  bool found = false, typed = true;
  forEachNodeExcept(e, [&](Node* n)
  {
    if (n->kind != NodeKind::LambdaExpr)
      return;
    found = true;
    typed = typed && typedFor(static_cast<LambdaExpr*>(n));
  }, [](Node* n) { return n->kind == NodeKind::LambdaExpr; });
  return found && typed;
}

auto GlobalScope::Impl::hasLambda(Node* n, int depth) -> bool
{
  if (!n)
    return false;
  if (depth > 32)
    return true;
  auto any = [&](Span<Expr*> list)
  {
    for (Expr* e : list)
      if (hasLambda(e, depth + 1))
        return true;
    return false;
  };
  auto anywhereIn = [](Node* part) // (a type's bound, a template's argument, what a sizeof has)
  {
    bool lambda = false;
    forEachNode(part, [&](Node* x) { lambda = lambda || x->kind == NodeKind::LambdaExpr; });
    return lambda;
  };
  auto withArguments = [](const QualifiedName& name)
  {
    return std::any_of(name.parts.begin(), name.parts.end(), [](const NamePart& part) { return part.hasTemplateArgs; });
  };
  switch (n->kind)
  {
    case NodeKind::LambdaExpr: return true;
    case NodeKind::LiteralExpr: case NodeKind::ThisExpr: return false;
    case NodeKind::NameExpr: return withArguments(static_cast<NameExpr*>(n)->name) && anywhereIn(n);
    case NodeKind::SizeofExpr: return anywhereIn(n);
    case NodeKind::CallExpr: return hasLambda(static_cast<CallExpr*>(n)->callee, depth + 1) || any(static_cast<CallExpr*>(n)->args);
    case NodeKind::MemberExpr:
      return withArguments(static_cast<MemberExpr*>(n)->member) ? anywhereIn(n) : hasLambda(static_cast<MemberExpr*>(n)->base, depth + 1);
    case NodeKind::IndexExpr: return hasLambda(static_cast<IndexExpr*>(n)->base, depth + 1) || any(static_cast<IndexExpr*>(n)->args);
    case NodeKind::UnaryExpr: return hasLambda(static_cast<UnaryExpr*>(n)->operand, depth + 1);
    case NodeKind::BinaryExpr: return hasLambda(static_cast<BinaryExpr*>(n)->lhs, depth + 1) || hasLambda(static_cast<BinaryExpr*>(n)->rhs, depth + 1);
    case NodeKind::ConditionalExpr:
      return hasLambda(static_cast<ConditionalExpr*>(n)->cond, depth + 1) || hasLambda(static_cast<ConditionalExpr*>(n)->then, depth + 1) ||
             hasLambda(static_cast<ConditionalExpr*>(n)->else_, depth + 1);
    case NodeKind::CastExpr: return anywhereIn(static_cast<CastExpr*>(n)->type) || hasLambda(static_cast<CastExpr*>(n)->operand, depth + 1);
    case NodeKind::NamedCastExpr:
      return anywhereIn(static_cast<NamedCastExpr*>(n)->type) || hasLambda(static_cast<NamedCastExpr*>(n)->operand, depth + 1);
    case NodeKind::FunctionalCastExpr: return anywhereIn(static_cast<FunctionalCastExpr*>(n)->type) || any(static_cast<FunctionalCastExpr*>(n)->args);
    case NodeKind::BraceInitExpr: return any(static_cast<BraceInitExpr*>(n)->args);
    case NodeKind::ParenExpr: return hasLambda(static_cast<ParenExpr*>(n)->inner, depth + 1);
    default: return true;
  }
}

auto GlobalScope::Impl::parameterPackNamed(const Node* n, const LocalStack* locals) -> Decl*
{
  if (n->kind != NodeKind::NameExpr && n->kind != NodeKind::NamedType)
    return nullptr;
  const QualifiedName& name = n->kind == NodeKind::NameExpr ? static_cast<const NameExpr*>(n)->name : static_cast<const NamedType*>(n)->name;
  if (!name.alone() || name.parts[0].hasTemplateArgs || name.parts[0].symbol == UINT32_MAX)
    return nullptr;
  Decl* d = n->kind == NodeKind::NameExpr ? static_cast<const NameExpr*>(n)->resolved : static_cast<const NamedType*>(n)->resolved; // (`sizeof(ps)`: a type)
  if (!d && locals)
    d = locals->find(name.parts[0].symbol);
  // (a function's own, named in its signature by a call above it, before a walk has bound the names there: `sizeof(ps)`, `ps.size`)
  const Decl* code = !d && locals ? locals->code : nullptr;
  if (code && code->kind == NodeKind::FunctionDecl && (n->kind == NodeKind::NameExpr || static_cast<const NamedType*>(n)->sizeofOperand))
    for (Decl* p : static_cast<const FunctionDecl*>(code)->params)
      if (p && p->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(p)->name == name.parts[0].symbol)
        d = p;
  return d && d->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(d)->isPack ? d : nullptr;
}

auto GlobalScope::Impl::namesElement(Expr* e, const TypeContext& ctx) -> bool
{
  bool element = false;
  auto look = [&](Node* n)
  {
    Decl* pack = element ? nullptr : parameterPackNamed(n, ctx.locals);
    if (!pack)
      return;
    Subst storage;
    std::vector<Decl*> typePacks;
    packsOfParameter(pack, *withPacksWhole(ctx, storage), typePacks, 0, ctx.locals, ctx.scope);
    for (Decl* p : typePacks)
      element = element || ctx.subst->pairOf(p)->pack ||
                (ctx.elementPacks && std::find(ctx.elementPacks->begin(), ctx.elementPacks->end(), p) != ctx.elementPacks->end());
  };
  auto expandsItsOwn = [](Node* n)
  {
    auto* u = static_cast<UnaryExpr*>(n);
    return n->kind == NodeKind::PackType || n->kind == NodeKind::FoldExpr || (n->kind == NodeKind::SizeofExpr && static_cast<SizeofExpr*>(n)->isPack) ||
           (n->kind == NodeKind::UnaryExpr && !u->isKeyword && u->postfix && P(u->op) == P::Ellipsis);
  };
  if (e && ctx.subst)
    forEachNodeExcept(e, look, expandsItsOwn);
  return element;
}

auto GlobalScope::Impl::namesInstanceMember(Expr* e) -> bool
{
  bool found = false;
  auto look = [&](Node* n)
  {
    const Decl* named = n->kind == NodeKind::NameExpr   ? static_cast<NameExpr*>(n)->resolved
                        : n->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(n)->resolved
                                                          : nullptr;
    found = found || (named && named->when && named->whenKnown < 0);
  };
  if (e)
    forEachNode(e, look);
  return found;
}

auto GlobalScope::Impl::isBarePack(const Type* pattern) -> bool
{
  if (!pattern || pattern->kind != NodeKind::NamedType)
    return false;
  const QualifiedName& name = static_cast<const NamedType*>(pattern)->name;
  return name.parts.size() == 1 && !name.parts[0].hasTemplateArgs && !name.typeQualifier;
}

auto GlobalScope::Impl::argumentsOf(const Subst& s) -> std::vector<std::pair<Decl*, const Ty*>>
{
  std::vector<std::pair<Decl*, const Ty*>> args;
  for (const Subst::Pair& p : s.pairs)
    args.push_back({p.param, p.whole()});
  return args;
}

auto GlobalScope::Impl::templateArgs(const Subst& s, const Decl* d) -> TemplateArgs
{
  TemplateArgs args;
  args.pairs = argumentsOf(s);
  if (!s.ofElement())
    return args;
  patternPlaceOf(d).bindElement(args);
  if (!args.elementPacks.empty())
    return args;
  // (a `static_assert` in a lambda of which there is no copy for each element: any element of these types)
  const auto boundTo = [&](uint32_t element)
  {
    return std::all_of(s.pairs.begin(), s.pairs.end(), [&](const Subst::Pair& p)
    { return !p.pack || (element < p.pack->args.size() && p.pack->args[element] == p.type); });
  };
  size_t longest = 0;
  for (const Subst::Pair& p : s.pairs)
    if (p.pack)
    {
      args.elementPacks.push_back(p.param);
      longest = std::max<size_t>(longest, p.pack->args.size());
    }
  while (args.elementIndex < longest && !boundTo(args.elementIndex))
    ++args.elementIndex;
  return args;
}

auto GlobalScope::Impl::sameInstance(const ElementClosure& c, const Subst& s) -> bool
{
  return !c.packs.empty() && std::all_of(c.packs.begin(), c.packs.end(), [&](const std::pair<Decl*, const Ty*>& pack)
  {
    const Ty* bound = s.find(pack.first);
    return bound && (bound == pack.second || std::find(pack.second->args.begin(), pack.second->args.end(), bound) != pack.second->args.end());
  });
}

auto GlobalScope::Impl::declaredIn(const LambdaExpr* l, const Decl* d) -> bool
{
  if (!d->file || !l->closure || l->closure->file != d->file || d->token <= l->token)
    return false;
  return l->body && l->body->kind == NodeKind::BlockStmt && d->token < static_cast<const BlockStmt*>(l->body)->endToken;
}

auto GlobalScope::Impl::boundToElement(const Decl* d, const Subst* subst, Subst& out) -> bool
{
  std::vector<Decl*> bound;
  if (subst)
    for (const ElementClosure* c = elementClosures; c; c = c->around)
    {
      if (!declaredIn(c->lambda, d) || !sameInstance(*c, *subst))
        continue;
      if (bound.empty())
        out = *subst;
      for (const auto& [pack, whole] : c->packs)
      {
        if (std::find(bound.begin(), bound.end(), pack) != bound.end())
          continue; // (the lambda's in it, of an expansion of the same pack)
        bound.push_back(pack);
        for (Subst::Pair& p : out.pairs)
          if (p.param == pack)
            p = {pack, whole->args[c->index], whole};
      }
    }
  return !bound.empty();
}

auto GlobalScope::Impl::substOf(const Decl* d, const TypeContext& ctx, Subst& storage) -> const Subst*
{
  if (!d || d->kind == NodeKind::TemplateParamDecl || d->kind == NodeKind::ParamDecl)
    return substOf(d, ctx);
  // (one in a class or an enumeration that a function declares: by that)
  const Decl* outer = d;
  while (outer->parent && (outer->parent->kind == NodeKind::ClassDecl || outer->parent->kind == NodeKind::EnumDecl))
    outer = outer->parent;
  return outer == d || (outer->parent && outer->parent->kind == NodeKind::FunctionDecl) ? substOf(outer, ctx) : withPacksWhole(ctx, storage);
}

// Whether text has a name, alone or before `::`, that an item of locals which `later` picks declares, or may find in the
// namespace of a using-directive among those.
template<typename Later>
static bool namesOne(Node* text, const LocalStack& locals, const Later& later)
{
  bool found = false;
  auto check = [&](const QualifiedName& name)
  {
    if (name.empty() || name.global || name.typeQualifier)
      return;
    for (size_t i = locals.items.size(); !found && i-- > 0;)
      found = (locals.items[i].symbol == name.parts[0].symbol || locals.items[i].symbol == LocalStack::usingDirective) && later(locals.items[i]);
  };
  InlineVector<Node*, 8> rest;
  rest.push_back(text);
  while (!rest.empty() && !found)
  {
    Node* n = rest.back();
    rest.pop_back();
    if (!n)
      continue;
    switch (n->kind)
    {
      case NodeKind::BuiltinType: case NodeKind::LiteralExpr: break;
      case NodeKind::ConstType: rest.push_back(static_cast<ConstType*>(n)->inner); break;
      case NodeKind::PointerType: rest.push_back(static_cast<PointerType*>(n)->pointee); break;
      case NodeKind::LRefType: rest.push_back(static_cast<LRefType*>(n)->referenced); break;
      case NodeKind::RRefType: rest.push_back(static_cast<RRefType*>(n)->referenced); break;
      case NodeKind::NamedType:
        check(static_cast<NamedType*>(n)->name);
        for (const NamePart& part : static_cast<NamedType*>(n)->name.parts)
          for (Node* a : part.templateArgs)
            rest.push_back(a);
        rest.push_back(static_cast<NamedType*>(n)->name.typeQualifier);
        break;
      default:
        forEachNode(n, [&](Node* x)
        {
          if (x->kind == NodeKind::NamedType)
            check(static_cast<NamedType*>(x)->name);
          else if (x->kind == NodeKind::NameExpr)
            check(static_cast<NameExpr*>(x)->name);
        });
    }
  }
  return found;
}

auto GlobalScope::Impl::whereDeclared(const Decl* d, TypeContext& ctx, std::optional<LocalStack>& room) -> void
{
  const Decl* function = d->parent;
  while (function && function->kind != NodeKind::FunctionDecl)
    function = function->parent;
  if (!function || !ctx.locals || ctx.locals->items.empty())
    return;
  const LocalStack& locals = *ctx.locals;
  // By the text, not by the order of the items: some have the function's template parameters last, and the types alone without
  // the constants, d among them (declContextFor's).
  auto placeOf = [&](const Decl* x, uint32_t token) { return token != UINT32_MAX ? token : x && x->file == d->file ? x->token : 0; };
  auto laterThan = [&](uint32_t place) { return place > d->token && (!function->endToken || place < function->endToken); };
  auto later = [&](const LocalStack::Item& item) { return laterThan(placeOf(item.decl, item.token)); };
  // (in a class of the body that is declared after d, whose members a name finds before what is around the class)
  const bool inClass = !locals.classFrames.empty() && laterThan(placeOf(locals.classFrames.back().classScope->owner, UINT32_MAX));
  Node* type = d->kind == NodeKind::UsingAliasDecl  ? static_cast<const UsingAliasDecl*>(d)->type
               : d->kind == NodeKind::VariableDecl ? static_cast<const VariableDecl*>(d)->type
                                                   : nullptr;
  Node* value = d->kind == NodeKind::VariableDecl ? static_cast<const VariableDecl*>(d)->init : nullptr;
  // (an alias is declared after its type, [basic.scope.pdecl] 3)
  auto laterOrItself = [&](const LocalStack::Item& item) { return later(item) || item.decl == d; };
  if (!inClass && !(LocalStack::aliasOf(d) ? namesOne(type, locals, laterOrItself) : namesOne(type, locals, later)) && !namesOne(value, locals, later))
    return;
  LocalStack own = locals.withoutLocals();
  own.listsOf = locals.listsOf;
  std::vector<size_t> kept; // (how many of the items before each one stay)
  for (const LocalStack::Item& item : locals.items)
  {
    kept.push_back(own.items.size());
    if (!later(item) && placeOf(item.decl, item.token) != d->token)
      own.items.push_back(item);
  }
  kept.push_back(own.items.size());
  for (const LocalStack::ClassFrame& frame : locals.classFrames)
    if (!laterThan(placeOf(frame.classScope->owner, UINT32_MAX)))
      own.classFrames.push_back({kept[std::min(frame.floor, locals.items.size())], frame.classScope});
  for (const LocalStack::Pattern& pattern : locals.patterns)
    if (const size_t around = std::min(pattern.around, locals.items.size()); kept[around] == around) // (else d stands outside of it)
      own.patterns.push_back({around, pattern.subst});
  room.emplace(std::move(own));
  ctx.locals = &*room;
  if (inClass)
    ctx.scope = lexicalScopeOf(const_cast<Decl*>(d));
}

auto GlobalScope::Impl::contextOfLocal(const Decl* d, const TypeContext& ctx, LocalContext& room) -> TypeContext
{
  TypeContext own = ctx;
  own.subst = substOf(d, ctx);
  if (own.subst == ctx.subst && elementClosures && boundToElement(d, ctx.subst, room.element))
    own.subst = &room.element;
  if (own.subst != ctx.subst)
  {
    own.elementPacks = nullptr;
    own.elementIndex = 0;
  }
  // Until 2026-12-23 its names were looked up among the locals of the code that names it, and one that a block declares again
  // hid the one d names: `using C = Box<f64>; using P = C::Part; { using C = Box<i16>; P p; }` had an i16 for p, silently.
  whereDeclared(d, own, room.locals);
  return own;
}

// The packs of s that the type of a pack of parameters names, `Ts` of `const Ts&... values`.
auto GlobalScope::Impl::packsOfParameter(Decl* parameter, const Subst& s, std::vector<Decl*>& out, int depth, const LocalStack* locals, Scope* scope)
  -> void
{
  std::vector<Decl*> packs;
  packParamsIn(declaredTypeOf(parameter, nullptr, 0), packs);
  for (Decl* pack : packs)
    if (const Ty* bound = s.find(pack); bound && bound->kind == TyKind::Pack && std::find(out.begin(), out.end(), pack) == out.end())
      out.push_back(pack);
  // By what it writes where its type names none: a decltype that the arguments decide, and the parameter of a lambda or of a class's
  // function that an instance's code declares, whose type is that instance's. (Until 2026-12-26 none: `Nums<i32(sizeof(w + 1))...>` in
  // a generic lambda with `Ts... w` was the Nums of one, silently.)
  if (packs.empty())
    packsNamedIn(static_cast<ParamDecl*>(parameter)->type, s, out, depth + 1, locals, scope);
}

// (Until 2026-12-02 each pack of the name was expanded, so `template<typename... Ts> using Wrapped = Tuple<Wrap<Ts>...>;` named as
// Wrapped<i8, i16> in a template whose own Ts are three expanded packs of two lengths, no type: a tuple of one element, silently
// (spec templates/expansion_beside_a_pack_of_the_same_name). Until 2026-12-29 the one that s has where the name's own had no
// arguments yet, and in a constant the first one of the name: `i32 each(FnOf<Ts>... fs)` called in a `run(Ts... ts)` had as many
// parameters as run has elements, so in run<>() nothing was deduced, and a result `i32 (*)(Row<Id<Ts>...>)` was another type, silently
// (spec templates/a_pack_of_the_callers_packs_name_is_the_callees_own).)
auto GlobalScope::Impl::parameterCalled(uint32_t symbol, const Subst& s, Scope* scope, const LocalStack* locals, int depth) -> const Decl*
{
  const auto ofName = [&](const Subst::Pair& p)
  { return p.param && p.param->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(p.param)->name == symbol; };
  if (!scope || symbol == UINT32_MAX || std::none_of(s.pairs.begin(), s.pairs.end(), ofName))
    return nullptr;
  const Lookup l = lookupUnqualified(symbol, scope, locals, depth + 1);
  return l.decl && l.decl->kind == NodeKind::TemplateParamDecl ? l.decl : nullptr;
}

auto GlobalScope::Impl::packsNamedIn(Node* n, const Subst& s, std::vector<Decl*>& out, int depth, const LocalStack* locals, Scope* scope) -> void
{
  if (!n || depth > 32)
    return;
  // (each call below passes locals and scope on: packsNamedIn's own defaults would drop them)
  auto packsNamedIn = [&](Node* x, const Subst& s2, std::vector<Decl*>& o, int d) { this->packsNamedIn(x, s2, o, d, locals, scope); };
  auto named = [&](uint32_t symbol)
  {
    const Decl* found = parameterCalled(symbol, s, scope, locals, depth);
    for (const Subst::Pair& p : s.pairs)
      if (p.param && (!found || p.param == found) && p.param->kind == NodeKind::TemplateParamDecl &&
          static_cast<TemplateParamDecl*>(p.param)->isPack && static_cast<TemplateParamDecl*>(p.param)->name == symbol && p.type &&
          p.type->kind == TyKind::Pack && std::find(out.begin(), out.end(), p.param) == out.end())
        out.push_back(p.param);
  };
  auto inName = [&](const QualifiedName& q)
  {
    packsNamedIn(q.typeQualifier, s, out, depth + 1);
    // A function parameter pack (`ps` of `Ps*... ps`, a generic lambda's `const auto&... ps`): the template packs its
    // type names, bound whole by s (until 2026-11-22 none, so `Tuple<decltype(*ps)...>` was typed once, `Tuple<unknown>`:
    // Unreal's UE::Zip, `TTuple<decltype(*Iters)...>(*Iters...)`). As the walk bound the name, too, for the code generator
    // and the evaluator, whose contexts have none of the function's locals: until 2026-12-22 `List<Wrap<decltype(ps)>...>`
    // was a list of one there, however many ps there are, silently.
    if (Decl* d = parameterPackNamed(n, locals))
      packsOfParameter(d, s, out, depth, locals, scope);
    for (const NamePart& part : q.parts)
    {
      if (part.symbol != UINT32_MAX)
        named(part.symbol);
      for (Node* a : part.templateArgs)
        if (!a || a->kind != NodeKind::PackType) // an inner expansion expands its own packs
          packsNamedIn(a, s, out, depth + 1);
      packsNamedIn(part.convType, s, out, depth + 1);
    }
  };
  switch (n->kind)
  {
    case NodeKind::NamedType: inName(static_cast<NamedType*>(n)->name); break;
    case NodeKind::PointerType: packsNamedIn(static_cast<PointerType*>(n)->pointee, s, out, depth + 1); break;
    case NodeKind::LRefType: packsNamedIn(static_cast<LRefType*>(n)->referenced, s, out, depth + 1); break;
    case NodeKind::RRefType: packsNamedIn(static_cast<RRefType*>(n)->referenced, s, out, depth + 1); break;
    case NodeKind::ConstType: packsNamedIn(static_cast<ConstType*>(n)->inner, s, out, depth + 1); break;
    case NodeKind::ArrayType:
      packsNamedIn(static_cast<ArrayType*>(n)->element, s, out, depth + 1);
      packsNamedIn(static_cast<ArrayType*>(n)->size, s, out, depth + 1);
      packsNamedIn(static_cast<ArrayType*>(n)->asIndex, s, out, depth + 1); // (the reading that the walk bound the names of)
      break;
    case NodeKind::DecltypeType: packsNamedIn(static_cast<DecltypeType*>(n)->expr, s, out, depth + 1); break;
    case NodeKind::FunctionType:
      packsNamedIn(static_cast<FunctionType*>(n)->result, s, out, depth + 1);
      for (Decl* p : static_cast<FunctionType*>(n)->params)
        if (p && p->kind == NodeKind::ParamDecl && !static_cast<ParamDecl*>(p)->isPack) // (`T(Us...)`: an expansion of its own)
          packsNamedIn(static_cast<ParamDecl*>(p)->type, s, out, depth + 1);
      packsNamedIn(static_cast<FunctionType*>(n)->noexceptCondition, s, out, depth + 1);
      packsNamedIn(static_cast<FunctionType*>(n)->asCall, s, out, depth + 1); // (`Numbers<Wrap<decltype(ps)>::width()...>`)
      break;
    case NodeKind::NameExpr: inName(static_cast<NameExpr*>(n)->name); break;
    case NodeKind::CallExpr:
      packsNamedIn(static_cast<CallExpr*>(n)->callee, s, out, depth + 1);
      for (Expr* a : static_cast<CallExpr*>(n)->args)
        packsNamedIn(a, s, out, depth + 1);
      break;
    case NodeKind::SizeofExpr:
      if (static_cast<SizeofExpr*>(n)->isPack)
        break; // (`sizeof...(Types)` counts the pack, whole: it expands nothing)
      packsNamedIn(static_cast<SizeofExpr*>(n)->type, s, out, depth + 1);
      packsNamedIn(static_cast<SizeofExpr*>(n)->operand, s, out, depth + 1);
      break;
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<UnaryExpr*>(n);
      if (u->isKeyword || !u->postfix || P(u->op) != P::Ellipsis) // (an inner expansion expands its own packs, whole)
        packsNamedIn(u->operand, s, out, depth + 1);
      break;
    }
    case NodeKind::BinaryExpr:
      packsNamedIn(static_cast<BinaryExpr*>(n)->lhs, s, out, depth + 1);
      packsNamedIn(static_cast<BinaryExpr*>(n)->rhs, s, out, depth + 1);
      break;
    case NodeKind::ParenExpr: packsNamedIn(static_cast<ParenExpr*>(n)->inner, s, out, depth + 1); break;
    // (the expressions the code generator's typePacksIn looks into, so that a pattern the walker types per element is one
    // it emits per element: `t.get<Is>()`, `values[Is]`, `(T)x`, `Ts(x)`, `c ? Is : 0`)
    case NodeKind::MemberExpr: // (its template arguments, not the member's own name, a member of the object's class)
      packsNamedIn(static_cast<MemberExpr*>(n)->base, s, out, depth + 1);
      for (const NamePart& part : static_cast<MemberExpr*>(n)->member.parts)
        for (Node* a : part.templateArgs)
          if (!a || a->kind != NodeKind::PackType)
            packsNamedIn(a, s, out, depth + 1);
      break;
    case NodeKind::IndexExpr:
      packsNamedIn(static_cast<IndexExpr*>(n)->base, s, out, depth + 1);
      for (Expr* a : static_cast<IndexExpr*>(n)->args)
        packsNamedIn(a, s, out, depth + 1);
      break;
    case NodeKind::CastExpr:
      packsNamedIn(static_cast<CastExpr*>(n)->type, s, out, depth + 1);
      packsNamedIn(static_cast<CastExpr*>(n)->operand, s, out, depth + 1);
      break;
    case NodeKind::NamedCastExpr:
      packsNamedIn(static_cast<NamedCastExpr*>(n)->type, s, out, depth + 1);
      packsNamedIn(static_cast<NamedCastExpr*>(n)->operand, s, out, depth + 1);
      break;
    case NodeKind::ConditionalExpr:
      packsNamedIn(static_cast<ConditionalExpr*>(n)->cond, s, out, depth + 1);
      packsNamedIn(static_cast<ConditionalExpr*>(n)->then, s, out, depth + 1);
      packsNamedIn(static_cast<ConditionalExpr*>(n)->else_, s, out, depth + 1);
      break;
    case NodeKind::FunctionalCastExpr:
      packsNamedIn(static_cast<FunctionalCastExpr*>(n)->type, s, out, depth + 1);
      for (Expr* a : static_cast<FunctionalCastExpr*>(n)->args)
        packsNamedIn(a, s, out, depth + 1);
      break;
    case NodeKind::BraceInitExpr:
      for (Expr* a : static_cast<BraceInitExpr*>(n)->args)
        packsNamedIn(a, s, out, depth + 1);
      break;
    case NodeKind::LiteralExpr: case NodeKind::ThisExpr: case NodeKind::BuiltinType: case NodeKind::AutoType: break;
    // A lambda (a closure per element: `([&] { count += sizeof(Ts); }(), ...)`), and whatever else names one in what it holds:
    // `typeid(Ts)`, `noexcept(Ts())`, `new Ts(args)`, `requires(Ts x) { x.f(); }`, `throw Ts()`. Until 2026-12-22 only the
    // lambda, so a fold over any other "expands no parameter pack" (typePacksIn, the code generator's, alike).
    default:
      forEachPatternName(n, [&](Node* name) { packsNamedIn(name, s, out, depth + 1); });
      break;
  }
}

auto GlobalScope::Impl::astNeedsArguments(Node* n, Scope* scope, const LocalStack* locals, int depth) -> bool
{
  if (!n || depth > 12)
    return false;
  switch (n->kind)
  {
    case NodeKind::DecltypeType: return !static_cast<DecltypeType*>(n)->isAuto;
    case NodeKind::PackType: return !isBarePack(static_cast<PackType*>(n)->pattern); // `RemoveReference<Args>...`: per element
    case NodeKind::ConstType: return astNeedsArguments(static_cast<ConstType*>(n)->inner, scope, locals, depth + 1);
    case NodeKind::PointerType: return astNeedsArguments(static_cast<PointerType*>(n)->pointee, scope, locals, depth + 1);
    case NodeKind::LRefType: return astNeedsArguments(static_cast<LRefType*>(n)->referenced, scope, locals, depth + 1);
    case NodeKind::RRefType: return astNeedsArguments(static_cast<RRefType*>(n)->referenced, scope, locals, depth + 1);
    case NodeKind::ArrayType:
    {
      // `char (&f(const T (&)[N]))[N + 1]`: a bound computed from the parameters, which the generic type has as none (an
      // array of no bound). Until 2026-11-22 the call's result was that type substituted, a zero-length array, so its
      // sizeof was 0, silently (Unreal's UE_ARRAY_COUNT, `sizeof(UEArrayCountHelper(array)) - 1`, was SIZE_MAX).
      auto* a = static_cast<ArrayType*>(n);
      if (a->size && a->size->kind != NodeKind::LiteralExpr &&
          !(a->size->kind == NodeKind::NameExpr && static_cast<NameExpr*>(a->size)->name.parts.size() == 1 &&
            !static_cast<NameExpr*>(a->size)->name.parts[0].hasTemplateArgs))
        return true;
      return astNeedsArguments(a->element, scope, locals, depth + 1);
    }
    case NodeKind::NamedType:
    {
      auto* named = static_cast<NamedType*>(n);
      if (typeTraitPart(named->name, scope, locals, depth + 1))
        return true; // `RemoveReference<T>&&` (std::move's result): the trait of the deduced T, not T
      // `decltype(D)::PayloadType` of a `template<auto D>`: a member of the class the decltype gives under the arguments,
      // which the generic type cannot name, `auto` having no members (until 2026-11-29 the call's type was unknown, so a
      // requirement calling it was false, silently)
      if (named->name.typeQualifier && astNeedsArguments(named->name.typeQualifier, scope, locals, depth + 1))
        return true;
      bool hasArgs = false;
      for (size_t k = 0; k < named->name.parts.size(); ++k)
        for (size_t i = 0; i < named->name.parts[k].templateArgs.size(); ++i)
        {
          Node* arg = named->name.parts[k].templateArgs[i];
          hasArgs = true;
          if (!arg)
            continue;
          if (isTypeNode(arg))
          {
            if (astNeedsArguments(arg, scope, locals, depth + 1))
              return true;
            // `Choose<std::isIntegral<T>, f64, T>::Type`, `Choose<IsInt<T>::value, f64, T>::Type`, `Choose<T::isWide, f64,
            // i32>::Type`: a value the parser took for a type, which the generic type keeps no value of, so no
            // specialization is picked: computed from the parameters as an expression's are (until 2026-12-13 the call's
            // type was unknown, and a call taking it went to the first of its overloads, silently: `pick(i32)` beside
            // `pick(f64)`, std::real(5) given to std::println as a FILE*)
            if (arg->kind == NodeKind::NamedType)
            {
              const QualifiedName& argName = static_cast<NamedType*>(arg)->name;
              if (namesComputedValue(argName, scope, locals, depth + 1))
                return true;
              if ((argName.parts.size() > 1 || argName.typeQualifier) && valueParameterAt(named->name, k, i, scope, locals, depth + 1))
                return true;
            }
          }
          else if (arg->kind != NodeKind::LiteralExpr &&
                   !(arg->kind == NodeKind::NameExpr && static_cast<NameExpr*>(arg)->name.parts.size() == 1 &&
                     !static_cast<NameExpr*>(arg)->name.parts[0].hasTemplateArgs))
            return true; // a value computed from the parameters
        }
      if (!hasArgs)
        return false;
      Lookup l = lookupQualified(named->name, scope, locals, depth + 1);
      if (l.decl && l.decl->kind == NodeKind::UsingAliasDecl && !l.decl->templateParams.empty())
      {
        auto* alias = static_cast<UsingAliasDecl*>(l.decl);
        LocalStack own = namesAround(alias);
        for (Decl* p : alias->templateParams)
          own.push(static_cast<TemplateParamDecl*>(p)->name, p);
        return astNeedsArguments(alias->type, lexicalScopeOf(alias), &own, depth + 1);
      }
      return false;
    }
    default: return false;
  }
}

auto GlobalScope::Impl::namesComputedValue(const QualifiedName& name, Scope* scope, const LocalStack* locals, int depth) -> bool
{
  bool hasArgs = std::any_of(name.parts.begin(), name.parts.end(), [](const NamePart& p) { return p.hasTemplateArgs; });
  if (!hasArgs)
    return false; // a parameter, a constant or a member of a class that is no template: the substitution keeps it
  if (boolTraitPart(name, scope, locals, depth))
    return true;
  Lookup l = throughNamespaceUsing(lookupQualified(name, scope, locals, depth), depth);
  return l.decl && ((l.decl->kind == NodeKind::VariableDecl && !(l.decl->flags & DF_Typedef)) || l.decl->kind == NodeKind::EnumeratorDecl);
}

auto GlobalScope::Impl::valueParameterAt(const QualifiedName& name, size_t part, size_t index, Scope* scope, const LocalStack* locals, int depth) -> bool
{
  QualifiedName templ = name;
  templ.parts.count = part + 1;
  Lookup l = throughNamespaceUsing(lookupQualified(templ, scope, locals, depth), depth);
  if (!l.decl || l.decl->templateParams.empty())
    return false;
  Span<Decl*> params = l.decl->templateParams;
  auto* p = static_cast<TemplateParamDecl*>(params[std::min(index, params.size() - 1)]);
  return (index < params.size() || p->isPack) && !p->isType;
}

auto GlobalScope::Impl::dependsOn(const Ty* t, Span<Decl*> params) -> bool
{
  if (!t)
    return false;
  switch (t->kind)
  {
    case TyKind::Param:
      for (Decl* p : params)
        if (p == t->decl)
          return true;
      return false;
    case TyKind::Array:
      if (t->decl)
        for (Decl* p : params)
          if (p == t->decl)
            return true; // `T[N]`
      return dependsOn(t->inner, params);
    case TyKind::Pointer: case TyKind::LRef: case TyKind::RRef: case TyKind::MemberPointer:
      return dependsOn(t->inner, params);
    case TyKind::Function: case TyKind::Class: case TyKind::Lambda: case TyKind::DependentMember:
      if (dependsOn(t->inner, params))
        return true;
      for (const Ty* a : t->args)
        if (dependsOn(a, params))
          return true;
      return false;
    default:
      return false;
  }
}

// Whether out has an element of pack, not all of them (Subst::elementPacks).
static bool namesElementsOf(const Subst& out, const Decl* pack)
{
  return out.elementPacks && std::find(out.elementPacks->begin(), out.elementPacks->end(), pack) != out.elementPacks->end();
}

auto GlobalScope::Impl::withoutPlaceholder(const Ty* t) -> const Ty*
{
  if (!t || !containsAuto(t))
    return t;
  return t->kind == TyKind::Auto ? types.qualified(types.param(nullptr), t->isConst, t->isVolatile) : types.withParts(t, withoutPlaceholder(t->inner), t->args);
}

auto GlobalScope::Impl::typeOfConstant(const Ty* t, int depth) -> const Ty*
{
  if (!t || !t->isKnown())
    return nullptr;
  if (t->kind == TyKind::Value)
    return t->inner ? types.unqualified(t->inner) : nullptr;
  const Ty* of = t->kind == TyKind::Param && t->decl && t->args.empty() ? ownConstantType(t->decl, Subst{}, depth) : nullptr;
  return of && of->kind != TyKind::Pack ? withoutPlaceholder(of) : nullptr;
}

auto GlobalScope::Impl::deducesConstant(Decl* p, const Ty* of, const Ty* given, Subst& out, int depth) -> bool
{
  if (!of || !given || !of->isKnown() || !given->isKnown() || mentionsUnknown(of) || mentionsUnknown(given) || of->kind == TyKind::Auto)
    return true;
  if (containsAuto(of)) // `auto* P` (`const auto* P` takes no function's address, as `const T* P` does not)
    return types.unqualified(deduceAuto(of, given)) == given && patternFits(withoutPlaceholder(of), given, true, depth + 1);
  if (isUndeducedClassTemplate(of)) // `Text S` of a class template Text: an instance of it
    return given->kind == TyKind::Class && given->decl && (given->decl == of->decl || primaryArgumentsOf(given, of->decl, depth + 1));
  of = types.unqualified(of);
  if (!types.isDependent(of))
    return of == given;
  if (!patternFits(of, given, true, depth + 1))
    return false;
  Subst own;
  own.ofSpecialization = true;
  own.elementPacks = out.elementPacks;
  deduceArgument(of, given, own, depth + 1);
  if (own.failed)
    return false;
  for (const Subst::Pair& q : own.pairs)
    if (q.param && q.param->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(q.param)->of == static_cast<TemplateParamDecl*>(p)->of)
      bind(out, q.param, q.type);
  if (out.failed)
    return false;
  const Ty* made = substitute(of, out, depth);
  if (out.others)
    made = substitute(made, *out.others, depth);
  if (types.isDependent(given))
    return sameWhereDeduced(of, made, given, depth + 1); // (partial ordering)
  if (made && made->isKnown() && !types.isDependent(made))
    return types.unqualified(made) == given;
  out.open = out.open || !out.others;
  return true;
}

auto GlobalScope::Impl::deducesConstants(Decl* p, const Ty* of, Span<const Ty*> constants, Subst& out, int depth) -> bool
{
  if (!of || !of->isKnown())
    return true;
  auto typeAt = [&](size_t i) { return typeOfConstant(types.patternOf(constants[i]), depth); };
  if (of->kind == TyKind::Pack) // (of a class around: `template<typename... Ts> struct Row { template<Ts... Is> struct Of {}; }`)
  {
    bool takes = of->args.size() == constants.size();
    for (size_t i = 0; takes && i < constants.size(); ++i)
      takes = deducesConstant(p, types.unqualified(of->args[i]), typeAt(i), out, depth);
    return takes;
  }
  std::vector<Decl*> packs;
  packParamsIn(of, packs);
  std::vector<const Ty*> given;
  for (size_t i = 0; i < constants.size(); ++i)
  {
    const Ty* t = typeAt(i);
    if (packs.empty() && !deducesConstant(p, of, t, out, depth))
      return false;
    if (!packs.empty() && (!t || !t->isKnown()))
      return true;
    given.push_back(standsForAny(constants[i]) ? types.expansion(t) : t);
  }
  if (packs.empty())
    return true;
  Subst own;
  own.ofSpecialization = true;
  const Span<const Ty*> each{given.data(), uint32_t(given.size())};
  deduceExpansion(types.expansion(of), each, own, depth + 1);
  if (own.failed)
    return false;
  for (const Subst::Pair& q : own.pairs)
    if (q.param && q.param->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(q.param)->of == static_cast<TemplateParamDecl*>(p)->of)
    {
      if (static_cast<TemplateParamDecl*>(q.param)->isPack)
        bindPack(out, q.param, q.type);
      else
        bind(out, q.param, q.type);
    }
  if (out.failed)
    return false;
  const Ty* made = substitute(types.expansion(of), out, depth);
  if (out.others)
    made = substitute(made, *out.others, depth);
  if (!made || made->kind != TyKind::Pack || made->args.size() != given.size())
  {
    out.open = out.open || !out.others;
    return !made || made->kind != TyKind::Pack; // (as many as another place gives)
  }
  for (size_t i = 0; i < given.size(); ++i)
    if (const Ty* t = made->args[i]; t && t->isKnown() && !types.isDependent(t) && !types.isDependent(given[i]) && types.unqualified(t) != given[i])
      return false;
  return true;
}

auto GlobalScope::Impl::libraryIndexAs(Decl* p, Decl* cls, size_t index, const Ty* t, const Subst& out, int depth) -> const Ty*
{
  if (!cls || !cls->file || !cls->file->isLibrary || !t || t->kind != TyKind::Value || t->decl || !t->inner || types.unqualified(t->inner) != types.intType())
    return t;
  const Ty* of = ownConstantType(p, out, depth);
  if (!of || of->kind != TyKind::Int || of == types.intType() || ownConstantType(parameterFor(cls, index), Subst{}, depth) != types.intType() ||
      !valueNarrowing(t, of).empty())
    return t;
  return types.valueType(of, t->value);
}

auto GlobalScope::Impl::deduceRest(Decl* p, Span<const Ty*> rest, Subst& out, int depth, Decl* cls, size_t first) -> void
{
  std::vector<const Ty*> taken(rest.begin(), rest.end());
  for (size_t k = 0; k < taken.size(); ++k)
    taken[k] = libraryIndexAs(p, cls, first + k, taken[k], out, depth);
  const Span<const Ty*> elements{taken.data(), uint32_t(taken.size())};
  const Ty* pack = types.pack(elements);
  if (!argumentKindFits(pack, static_cast<TemplateParamDecl*>(p)) || !deducesConstants(p, ownConstantType(p, out, depth), elements, out, depth))
    out.failed = true; // (`Row<T, Rest...>` of a pack of types given a `Row<i8, Heap, 7>`, whose last argument is a constant)
  else
    bindPack(out, p, pack);
}

auto GlobalScope::Impl::deduceBound(Decl* param, int64_t count, Subst& out, int depth, const Ty* element) -> void
{
  if (element ? namedGiven(out, element) : out.wasGiven(param))
    return;
  const Ty* const size = types.sizeType();
  const Ty* of = ownConstantType(param, out, depth);
  if (!of || !of->isKnown() || mentionsUnknown(of) || of->kind == TyKind::Pack)
    of = size;
  if (containsAuto(of) || types.isDependent(of))
  {
    const Decl* owner = static_cast<TemplateParamDecl*>(param)->of;
    const Span<Decl*> own = owner ? owner->templateParams : Span<Decl*>{};
    const bool placeholder = containsAuto(of);
    const Ty* made = placeholder ? nullptr : substitute(of, out, depth);
    if (!made || dependsOn(made, own)) // (else this place has given it: `T (&)[N]`)
    {
      if (!out.others)
      {
        out.open = true;
        return;
      }
      if (placeholder)
      {
        const Ty* had = out.find(param) ? out.find(param) : out.others->find(param);
        made = had ? typeOfConstant(had, depth) : nullptr;
      }
      else if (made = substitute(made, *out.others, depth); dependsOn(made, own))
      {
        Subst fromSize;
        if (patternFits(of, size, true, depth + 1))
          deduceArgument(of, size, fromSize, depth + 1);
        for (const Subst::Pair& q : fromSize.pairs)
          bind(out, q.param, q.type);
        made = substitute(made, fromSize, depth);
      }
    }
    of = made && made->isKnown() && !types.isDependent(made) ? types.unqualified(made) : size;
  }
  const Ty* bound = types.valueType(size, count);
  if ((of->kind != TyKind::Bool && of->kind != TyKind::Char && of->kind != TyKind::Int) || !valueNarrowing(bound, of).empty())
    out.failed = true;
  else if (element)
    bindNamed(out, element, types.valueType(of, count));
  else
    bind(out, param, types.valueType(of, count));
}

auto GlobalScope::Impl::packsDeducedIn(const Ty* pattern, const Subst& out, int depth) -> std::vector<Decl*>
{
  std::vector<Decl*> packs;
  packParamsIn(pattern, packs);
  for (size_t k = 0; k < packs.size(); ++k)
    if (const auto* p = static_cast<TemplateParamDecl*>(packs[k]); !p->isType && p->valueType && p->valueType->kind != NodeKind::BuiltinType)
      if (const Ty* of = ownConstantType(packs[k], out, depth); of && of->isKnown() && of->kind != TyKind::Pack)
        packParamsIn(of, packs);
  return packs;
}

auto GlobalScope::Impl::deduceClassArgs(Decl* of, Span<const Ty*> patterns, Span<const Ty*> args, Subst& out, int depth, Decl* cls) -> void
{
  cls = cls ? cls : of;
  const size_t perParameter = !of ? 0 : argumentPerParameter(of) && patterns.size() == effectiveParams(of).size() ? patterns.size() : enclosingArgCount(of);
  // (An expansion before the last argument: until 2026-12-26 the first argument bound its pack to that one type, so that `f(Row<Ts...,
  // i32>)` took a Row<i64, i32>, silently.)
  for (size_t i = perParameter; i + 1 < patterns.size(); ++i)
    if (standsForAny(patterns[i]))
      return;
  for (size_t i = 0; i < patterns.size(); ++i)
  {
    const Ty* p = patterns[i];
    const size_t at = std::min(i, args.size());
    if (i + 1 == patterns.size() && isPackParam(p))
    {
      if (!namesElementsOf(out, p->decl))
        deduceRest(p->decl, Span<const Ty*>{args.data + at, uint32_t(args.size() - at)}, out, depth, cls, at);
      return;
    }
    // Another expansion (`Row<Types&...>`, `Row<K, Types*...>`, `Row<Opt<Types>...>`): each argument left gives an element, deduced
    // as the pattern deduces it ([temp.deduct.type] 9). Until 2026-11-30 the first argument bound the pack to one type, so no call
    // resolved (Unreal Engine's Swap of two TTuple<Types&...>, a zip iterator's elements), and until 2026-12-26 it did where the
    // pattern is no reference or pointer: `f(Row<Opt<Types>...>)` took a Row<Opt<i32>> alone, and another f the others, silently.
    if (i + 1 == patterns.size() && standsForAny(p))
    {
      deduceExpansion(p, Span<const Ty*>{args.data + at, uint32_t(args.size() - at)}, out, depth + 1);
      return;
    }
    if (i < args.size())
      deduceArgumentPart(p, p && p->kind == TyKind::Param && p->args.empty() ? libraryIndexAs(p->decl, cls, i, args[i], out, depth) : args[i], out, depth + 1);
  }
}

auto GlobalScope::Impl::deduceExpansion(const Ty* expansion, Span<const Ty*> args, Subst& out, int depth) -> void
{
  const Ty* pattern = types.patternOf(expansion);
  const std::vector<Decl*> packs = packsDeducedIn(pattern, out, depth);
  // (every pack given: whether args are what they make is for whoever compares the whole)
  const bool given = std::all_of(packs.begin(), packs.end(), [&](Decl* pack) { return out.wasGiven(pack); });
  Subst self; // (what the pattern can deduce: `std::Decay<Vs>...` leaves Vs to another parameter)
  self.elementPacks = &packs;
  deduceArgument(pattern, pattern, self, depth);
  std::vector<std::vector<const Ty*>> elements(packs.size());
  Subst others; // (what the elements deduce beside their packs, `Row<Pair<K, Ts>...>`'s K: one type from all of them)
  for (size_t i = 0; i < args.size(); ++i)
  {
    const bool open = standsForAny(args[i]); // (partial ordering: another template's expansion, which gives one)
    Subst each = givenForElement(out, out.given, packs, i);
    const Subst theirs = out.others ? givenForElement(*out.others, out.others->pairs.size(), packs, i) : Subst{};
    const size_t before = each.pairs.size();
    each.ofSpecialization = out.ofSpecialization;
    each.elementPacks = &packs;
    each.others = out.others ? &theirs : nullptr;
    deduceArgument(pattern, types.patternOf(args[i]), each, depth);
    bool fits = !each.failed;
    if (fits && each.open)
    {
      out.open = true;
      return;
    }
    for (size_t k = 0; k < packs.size() && fits; ++k)
      if (const Ty* element = each.find(packs[k]))
        elements[k].push_back(open ? types.expansion(element) : element);
      else
        fits = !self.find(packs[k]); // (`Row<Types*...>` given Row<i32>: no element fits the pattern)
    for (size_t k = before; k < each.pairs.size(); ++k)
      if (const Subst::Pair& q = each.pairs[k]; std::find(packs.begin(), packs.end(), q.param) == packs.end())
      {
        if (const Ty* had = others.find(q.param))
          fits = fits && sameDeduction(q.param, had, q.type);
        else
          others.pairs.push_back(q);
      }
    if (!fits)
    {
      out.failed = out.failed || !given;
      return;
    }
  }
  for (const Subst::Pair& q : others.pairs)
    bind(out, q.param, q.type);
  for (size_t k = 0; k < packs.size(); ++k)
    if (self.find(packs[k]) && !namesElementsOf(out, packs[k]))
      bindPack(out, packs[k], types.pack(Span<const Ty*>{elements[k].data(), uint32_t(elements[k].size())}));
}

auto GlobalScope::Impl::givenForElement(const Subst& out, size_t count, const std::vector<Decl*>& packs, size_t index) -> Subst
{
  Subst s;
  for (size_t k = 0; k < count; ++k)
  {
    const Subst::Pair& q = out.pairs[k];
    if (std::find(packs.begin(), packs.end(), q.param) == packs.end())
      s.pairs.push_back(q);
    else if (q.type && q.type->kind == TyKind::Pack && index < q.type->args.size())
      s.pairs.push_back({q.param, types.patternOf(q.type->args[index])});
  }
  return s;
}

auto GlobalScope::Impl::bind(Subst& out, Decl* param, const Ty* type) -> void
{
  if (!param)
    return; // (what an expression decides: asPattern)
  const Subst::Pair* had = out.pairOf(param);
  if (!had)
    out.pairs.push_back({param, type});
  else if (openElement(param, had->type) || openElement(param, type))
  {
    if (const Ty* both = joinedElements(param, had->type, type, out.wasGiven(param)))
      out.pairs[size_t(had - out.pairs.begin())].type = both;
    else
      out.failed = true;
  }
  else if (had >= out.pairs.begin() + out.given && !sameDeduction(param, had->type, type))
    out.failed = true;
}

auto GlobalScope::Impl::bindNamed(Subst& out, const Ty* pattern, const Ty* type) -> void
{
  if (!pattern->isElement())
    return bind(out, pattern->decl, type);
  std::vector<const Ty*> elements;
  for (uint32_t i = 0; i < uint32_t(pattern->value); ++i)
    elements.push_back(i + 1 == pattern->count ? type : types.element(pattern->decl, i, uint32_t(pattern->value)));
  const Ty* pack = types.pack(Span<const Ty*>{elements.data(), uint32_t(elements.size())});
  const Subst::Pair* had = out.pairOf(pattern->decl);
  if (!had)
    out.pairs.push_back({pattern->decl, pack});
  else if (const Ty* both = joinedElements(pattern->decl, had->type, pack, out.wasGiven(pattern->decl)))
    out.pairs[size_t(had - out.pairs.begin())].type = both;
  else
    out.failed = true;
}

auto GlobalScope::Impl::namedGiven(const Subst& out, const Ty* pattern) -> bool
{
  if (!out.wasGiven(pattern->decl))
    return false;
  const Ty* pack = pattern->isElement() ? out.find(pattern->decl) : nullptr;
  return !pack || pack->kind != TyKind::Pack || (pattern->count <= pack->args.size() && !isElementOf(pattern->decl, pack->args[pattern->count - 1]));
}

auto GlobalScope::Impl::joinedElements(Decl* pack, const Ty* had, const Ty* more, bool given) -> const Ty*
{
  if (!had || !more || had->kind != TyKind::Pack || more->kind != TyKind::Pack ||
      (had->args.size() != more->args.size() && !(given && had->args.size() < more->args.size())))
    return nullptr;
  std::vector<const Ty*> elements(more->args.begin(), more->args.end());
  for (size_t i = 0; i < had->args.size(); ++i)
    if (isElementOf(pack, elements[i]))
      elements[i] = had->args[i];
    else if (!isElementOf(pack, had->args[i]) && !sameDeduction(pack, had->args[i], elements[i]))
      return nullptr;
  return types.pack(Span<const Ty*>{elements.data(), uint32_t(elements.size())});
}

auto GlobalScope::Impl::openElement(const Decl* pack, const Ty* elements) -> const Ty*
{
  if (elements && elements->kind == TyKind::Pack)
    for (const Ty* e : elements->args)
      if (isElementOf(pack, e))
        return e;
  return nullptr;
}

auto GlobalScope::Impl::bindPack(Subst& out, Decl* pack, const Ty* elements) -> void
{
  if (!out.wasGiven(pack))
    return bind(out, pack, elements);
  for (Subst::Pair& q : out.pairs)
    if (q.param == pack && countedPack(q.type) && countedPack(elements) && q.type->args.size() < elements->args.size() &&
        std::equal(q.type->args.begin(), q.type->args.end(), elements->args.begin()))
      q.type = elements;
}

auto GlobalScope::Impl::sameDeduction(const Decl* param, const Ty* a, const Ty* b) -> bool
{
  if (!a || !b || sameArgumentFor(param, a, b))
    return true;
  if (a->kind == TyKind::Pack && b->kind == TyKind::Pack)
  {
    bool same = a->args.size() == b->args.size();
    for (size_t i = 0; same && i < a->args.size(); ++i)
      same = sameDeduction(param, a->args[i], b->args[i]);
    return same;
  }
  // (two ways to write one type of another template's parameters, in partial ordering: matchPatterns)
  return mentionsUnknown(a) || mentionsUnknown(b) || (types.isDependent(a) && types.isDependent(b) && settledType(a) == settledType(b));
}

// Whether arg can be what pattern is once its template parameters are deduced, told from their forms alone, before any type
// is made of the deduced arguments ([temp.deduct.type] 8: a `T*` deduces nothing for an `Opt<T>`, which fails there). A
// substitution first and a comparison after it made the instance the pattern would be (Opt<Big> of a Big* given for
// `Opt<T>&` beside a `T*&`), whose static_asserts are checked as those of any instance the program names, so a program
// that never names it failed. exact: a template argument, which nothing converts; else a call's argument or its pointee,
// which may derive from the class the pattern names ([temp.deduct.call] 4). True where the forms do not decide it.
auto GlobalScope::Impl::patternFits(const Ty* pattern, const Ty* arg, bool exact, int depth) -> bool
{
  if (!pattern || !arg || depth > 16 || !pattern->isKnown() || !arg->isKnown() || pattern == arg)
    return true;
  if (!exact)
  {
    pattern = types.stripRef(pattern);
    arg = types.stripRef(arg);
  }
  if (arg->kind == TyKind::Param || arg->kind == TyKind::DependentMember || arg->kind == TyKind::Pack || arg->kind == TyKind::Auto || arg->isBraceList())
    return true;
  if (!types.isDependent(pattern))
    return !exact || types.isDependent(arg) || containsAuto(pattern) || mayBeSame(pattern, arg);
  auto qualifiersFit = [&](bool atLeast)
  {
    if (!exact || arg->kind == TyKind::Array || pattern->kind == TyKind::Array)
      return true; // (an array's are its elements')
    return atLeast ? (!pattern->isConst || arg->isConst) && (!pattern->isVolatile || arg->isVolatile)
                   : pattern->isConst == arg->isConst && pattern->isVolatile == arg->isVolatile;
  };
  // Two lists of template arguments, position by position up to a pack on either side.
  auto listFits = [&](Span<const Ty*> patterns, const std::vector<const Ty*>& given)
  {
    for (size_t i = 0; i < patterns.size(); ++i)
    {
      const Ty* p = patterns[i];
      if (!p || p->kind == TyKind::Pack || isPackParam(p))
        return true;
      if (standsForAny(p)) // (`Row<Opt<Ts>...>`: each argument left)
        return i + 1 < patterns.size() || std::all_of(given.begin() + std::min(i, given.size()), given.end(), [&](const Ty* a) {
                 return patternFits(types.patternOf(p), types.patternOf(a), true, depth + 1);
               });
      if (i >= given.size() || !given[i] || given[i]->kind == TyKind::Pack || standsForAny(given[i]))
        return true;
      if (!patternFits(p, given[i], true, depth + 1))
        return false;
    }
    return true;
  };
  switch (pattern->kind)
  {
    case TyKind::Param:
    {
      if (pattern->args.empty())
        return arg->kind == TyKind::Value || qualifiersFit(true);
      // `TT<T>`: a class template's instance (or, given to a call, a class deriving from one, which deduceInstance looks for).
      if (arg->kind != TyKind::Class || !arg->decl)
        return false;
      if (!exact)
        return true;
      const std::optional<std::vector<const Ty*>> given = argumentsFor(pattern, types.unqualified(arg), depth + 1);
      return given && qualifiersFit(false) && listFits(pattern->args, *given);
    }
    case TyKind::LRef: case TyKind::RRef:
      return arg->kind == pattern->kind && patternFits(pattern->inner, arg->inner, true, depth + 1);
    case TyKind::Pointer:
      if (!exact && (arg->kind == TyKind::Array || arg->kind == TyKind::Function))
        return arg->kind == TyKind::Function || patternFits(pattern->inner, arg->inner, false, depth + 1);
      return arg->kind == TyKind::Pointer && qualifiersFit(false) && patternFits(pattern->inner, arg->inner, exact, depth + 1);
    case TyKind::Array:
      if (!exact && arg->kind == TyKind::Pointer)
        return patternFits(pattern->inner, arg->inner, false, depth + 1);
      if (arg->kind != TyKind::Array)
        return false;
      if (exact && (pattern->computedBound() || arg->computedBound() ? pattern->isUnboundedArray() || arg->isUnboundedArray()
                                                                     : !pattern->decl && !arg->decl && (pattern->count != arg->count || pattern->value != arg->value)))
        return false;
      return patternFits(pattern->inner, arg->inner, exact, depth + 1);
    case TyKind::MemberPointer:
      return arg->kind == TyKind::MemberPointer;
    case TyKind::Function:
    {
      if (arg->kind == TyKind::Lambda)
        return true;
      if (arg->kind != TyKind::Function)
        return false;
      // A parameter `T&&` of the pattern may be an lvalue reference ([temp.deduct.type] 10), as deduceArgument has it.
      auto parameterFits = [&](const Ty* p, const Ty* a)
      {
        return !p || !a || (p->kind == TyKind::RRef && a->kind == TyKind::LRef) || patternFits(p, a, true, depth + 1);
      };
      if (!parameterFits(pattern->inner, arg->inner))
        return false;
      for (size_t i = 0; i < pattern->args.size(); ++i)
      {
        if (standsForAny(pattern->args[i]))
          return true;
        if (i >= arg->args.size() || !parameterFits(pattern->args[i], arg->args[i]))
          return false;
      }
      return pattern->args.size() == arg->args.size();
    }
    case TyKind::Class:
    {
      if (!pattern->decl || pattern->args.empty() || pattern->decl->kind != NodeKind::ClassDecl)
        return true;
      if (arg->kind != TyKind::Class || !arg->decl)
        return false;
      if (!qualifiersFit(false))
        return false;
      if (isLibraryFunction(pattern->decl, false))
        return true; // (`Function<T>` given an instance of its FunctionImpl<R, Args...>)
      const Ty* a = types.unqualified(arg);
      auto fits = [&](const Ty* t)
      {
        // t's arguments as the pattern's template has them, none where t is no instance of it.
        const std::optional<std::vector<const Ty*>> given = t->decl == pattern->decl ? std::vector<const Ty*>(t->args.begin(), t->args.end())
                                                                                      : primaryArgumentsOf(t, pattern->decl, depth + 1);
        return given && listFits(pattern->args, *given);
      };
      if (fits(a))
        return true;
      if (exact)
        return false;
      Scope* cls = classScopeOf(a);
      if (!cls || cls->baseTypes.empty())
        return types.isDependent(a);
      std::vector<const Ty*> bases; // (another instance of a's own template too: `Chain<T*>` of a Chain<i32> that derives from Chain<i32*>)
      nearestBases(a, pattern, depth + 1, fits, bases);
      return !bases.empty();
    }
    default:
      return true;
  }
}

auto GlobalScope::Impl::deduceArgument(const Ty* pattern, const Ty* arg, Subst& out, int depth) -> void
{
  const Restore given(out.given);
  out.given = uint32_t(out.pairs.size());
  deduceArgumentPart(pattern, arg, out, depth);
}

auto GlobalScope::Impl::deduceArgumentPart(const Ty* pattern, const Ty* arg, Subst& out, int depth) -> void
{
  if (pattern && arg && pattern->kind == TyKind::Param && pattern->args.empty() && arg->isReference() && !pattern->isConst && !pattern->isVolatile)
  {
    if (!namedGiven(out, pattern))
      bindNamed(out, pattern, arg);
  }
  else
    deducePart(pattern, arg, out, depth);
}

auto GlobalScope::Impl::arrayQualifiersOff(const Ty* a, bool isConst, bool isVolatile) -> const Ty*
{
  if (!a || a->kind != TyKind::Array || !a->inner || (!isConst && !isVolatile))
    return a;
  const Ty* e = a->inner->kind == TyKind::Array ? arrayQualifiersOff(a->inner, isConst, isVolatile)
                : types.qualified(types.unqualified(a->inner), a->inner->isConst && !isConst, a->inner->isVolatile && !isVolatile);
  // (an array whose bound is a parameter keeps it: `const T` deduced from partial ordering's `const U[N]` is U[N], which
  // until 2026-12-01 lost N, so that neither of `S<const T>` and `S<const T[N]>` was at least as specialized as the other)
  return e == a->inner ? a : types.arrayLike(a, e);
}

auto GlobalScope::Impl::deduce(const Ty* pattern, const Ty* arg, Subst& out, int depth) -> void
{
  const Restore given(out.given);
  out.given = uint32_t(out.pairs.size());
  deducePart(pattern, arg, out, depth);
}

auto GlobalScope::Impl::deduceAlone(const Ty* pattern, const Ty* arg, Subst& out, int depth, bool argument, const Subst* beside) -> void
{
  const Subst before = out;
  auto round = [&] { argument ? deduceArgument(pattern, arg, out, depth) : deduce(pattern, arg, out, depth); };
  round();
  if (!out.open || out.failed)
    return;
  Subst known = std::exchange(out, before);
  known.addAround(beside);
  out.others = &known;
  round();
  out.others = nullptr;
}

auto GlobalScope::Impl::deducePart(const Ty* pattern, const Ty* arg, Subst& out, int depth) -> void
{
  if (const FunctionSet* set = pattern && depth <= 16 ? functionSetOf(arg) : nullptr)
    return deduceFromSet(*set, pattern, out, depth);
  if (!pattern || !arg || depth > 16 || !arg->isKnown())
    return;
  if (pattern->isReference() && types.unqualified(types.stripRef(arg))->kind == TyKind::Void)
  {
    // A void value (design.md 8.5, void as a value) given to `const T&` or `T&&`: no reference to void exists, so the
    // candidate fails ([temp.deduct] 11.4), as `out << u[a]` beside a `Serialiser& operator<<(Serialiser&, void)`
    // needs: the class's `template<class T> operator<<(const T&)` took it with T void.
    out.failed = true;
    return;
  }
  if (pattern->kind == TyKind::DependentMember)
    return; // `typename T::Unit` is not a deduced context
  if (arg->isBraceList())
  {
    // `{a, b}` deduces only an `InitializerList<P>` and an array `P[N]`, for any other parameter, `const T&` included, it is a
    // non-deduced context: P from each value as from an argument of a parameter `P`, all alike (`f(T, InitializerList<T>)` takes no
    // (2.5, {1, 2.5}), nor `Pair e{5, i64(6)}` a `template<class O> Pair(InitializerList<O>)`), and N from their number
    // ([temp.deduct.call] 1).
    const Ty* p = types.unqualified(types.stripRef(pattern));
    const bool array = p->kind == TyKind::Array;
    if (!array && (p->kind != TyKind::Class || p->decl != arg->decl || p->args.size() != 1 || arg->args.size() != 1))
      return;
    const Ty* value = array ? p->inner : p->args[0];
    const Ty* values = arg->inner && arg->inner->kind == TyKind::Pack ? arg->inner : nullptr;
    if (!values || values->args.empty())
    {
      if (!array)
        deducePart(value, types.decay(arg->args[0]), out, depth + 1); // (values not known one by one: the first's type)
      return;
    }
    for (const Ty* v : values->args)
      deducePart(value, !v || v->isBraceList() || value->kind == TyKind::Array ? v : types.decay(v), out, depth + 1);
    if (array && p->decl)
      deduceBound(p->decl, int64_t(values->args.size()), out, depth);
    return;
  }
  if (pattern->kind == TyKind::Param && !pattern->args.empty())
  {
    // `Container<T>` (Container a template template parameter) against `Vector<int>`: the
    // parameter binds to the template itself (its class type without arguments), its written
    // arguments to the instantiation's.
    const Ty* a = types.unqualified(types.stripRef(arg));
    // Partial ordering's argument, another template template parameter applied (`UU<int>` of
    // `S<UU<int>>` against `S<TT<T>>`): TT is UU, T int. Until 2026-11-08 nothing deduced from it,
    // so neither of `S<TT<int>>` and `S<TT<T>>` was at least as specialized as the other: ambiguous.
    const Span<Decl*> asked = static_cast<TemplateParamDecl*>(pattern->decl)->innerParams;
    if (a->kind == TyKind::Param && a->decl && !a->args.empty())
    {
      if (bool more = false; !templateFits(asked, a->decl, &more) || more)
      {
        out.failed = true;
        return;
      }
      bindNamed(out, pattern, types.param(a->decl));
      // ([temp.deduct.type] 9: a pattern that is no expansion against one that is fails.)
      for (size_t i = 0; i < std::min(pattern->args.size(), a->args.size()); ++i)
        if (standsForAny(a->args[i]) && !standsForAny(pattern->args[i]))
        {
          out.failed = true;
          return;
        }
      deduceClassArgs(nullptr, pattern->args, a->args, out, depth);
      return;
    }
    if (a->kind == TyKind::Class && a->decl)
      deduceInstance(pattern, a, out, depth);
    return;
  }
  if (pattern->kind == TyKind::Param)
  {
    // `Of<TT>` of a template template parameter takes no Of<Num> of a template with other parameters than it asks for.
    if (auto* p = static_cast<TemplateParamDecl*>(pattern->decl); p && !p->innerParams.empty())
      if (bool more = false; !argumentKindFits(types.unqualified(types.stripRef(arg)), p, &more) || more)
      {
        out.failed = true;
        return;
      }
    // A constant parameter takes no constant of another type ([temp.deduct.type] 20): `template<int I> struct N<I>` does not match
    // N<'a'> nor N<nullptr> of `template<auto V> struct N`, which took the int one for both, the value converted. g++ has it so;
    // clang calls N<'a'> ambiguous between `int I` and `char C`.
    if (!namedGiven(out, pattern) && (arg->kind == TyKind::Value || arg->kind == TyKind::Param))
      if (const Ty* given = typeOfConstant(arg, depth); given && !deducesConstant(pattern->decl, ownConstantType(pattern->decl, out, depth), given, out, depth))
      {
        out.failed = true;
        return;
      }
    // `const T` and `volatile T` given a function type deduce nothing: no function type has a
    // qualifier, so none is `const T` (S<const T, U> matched S<int(char), U>, T the function; clang
    // and g++ have it so, as for `const T*` given a function below).
    if (depth > 0 && (pattern->isConst || pattern->isVolatile) && types.stripRef(arg)->kind == TyKind::Function)
    {
      out.failed = true;
      return;
    }
    // `T value` takes the decayed argument; inside a pointer or a class (`T*`, `Vector<T>`) T
    // keeps the argument's qualifiers: `const int*` against `T*` makes T `const int`, but
    // against `const T*` int (the pattern's own qualifiers come off, as C++ deduces).
    if (namedGiven(out, pattern))
      return;
    const Ty* bound = depth == 0 ? types.decay(arg) : types.stripRef(arg);
    if (depth > 0 && bound && (pattern->isConst || pattern->isVolatile))
      bound = types.qualified(types.unqualified(bound), bound->isConst && !pattern->isConst, bound->isVolatile && !pattern->isVolatile);
    if (depth > 0 && bound && bound->kind == TyKind::Array)
      bound = arrayQualifiersOff(bound, pattern->isConst, pattern->isVolatile);
    bindNamed(out, pattern, bound);
    return;
  }
  if (pattern->isReference())
  {
    // `const T&` binds T to the argument without its reference and top-level const; `T&`
    // keeps the argument's const (`forward(const Event&)` deduces T = const Event, as C++
    // does); the forwarding reference `T&&` given an lvalue of type U binds T to U& (which
    // collapses the parameter to U&), so that the callee sees an lvalue and copies rather
    // than moves.
    const Ty* a = types.stripRef(arg);
    if (pattern->inner->kind == TyKind::Param && pattern->inner->args.empty())
    {
      bool forwarding = pattern->kind == TyKind::RRef && !pattern->inner->isConst && depth == 0;
      if (!namedGiven(out, pattern->inner))
      {
        // (of the argument's const and volatile what the parameter does not take itself: `const T&` given a volatile int is T volatile int)
        const Ty* bound = pattern->inner->isConst || pattern->inner->isVolatile ? types.qualified(types.unqualified(a), a->isConst && !pattern->inner->isConst, a->isVolatile && !pattern->inner->isVolatile) : a;
        if (bound->kind == TyKind::Array)
          bound = arrayQualifiersOff(bound, pattern->inner->isConst, pattern->inner->isVolatile);
        if (forwarding && (arg->kind == TyKind::LRef || a->kind == TyKind::Function))
          bound = types.lref(a); // (a function is an lvalue: T = int (&)(int) given fun)
        bindNamed(out, pattern->inner, bound);
      }
      return;
    }
    deducePart(pattern->inner, a, out, depth + 1);
    return;
  }
  const Ty* a = types.stripRef(arg);
  switch (pattern->kind)
  {
    case TyKind::Pointer:
      // (an array or a function is the pointer that the parameter itself is, `T*`: neither one that a reference is to, `T* const&`, nor a
      // part of its type, [temp.deduct.call] 2)
      if (depth > 0 && (a->kind == TyKind::Array || a->kind == TyKind::Function))
        out.failed = out.failed || types.isDependent(pattern);
      else if (a->kind == TyKind::Pointer)
        deducePart(pattern->inner, a->inner, out, depth + 1);
      else if (a->kind == TyKind::Array)
        deducePart(pattern->inner, a->inner, out, depth + 1);
      else if (a->kind == TyKind::Function && pattern->inner &&
               (pattern->inner->kind == TyKind::Function || (!pattern->inner->isConst && !pattern->inner->isVolatile)))
        deducePart(pattern->inner, a, out, depth + 1); // `StringType (*toString)(T)` or `T*` given a function: its pointer ([temp.deduct.call] 2; `const T*` deduces nothing, as clang and g++ have it)
      break;
    case TyKind::Array:
      if (a->kind == TyKind::Array || a->kind == TyKind::Pointer)
        deducePart(pattern->inner, a->inner, out, depth + 1);
      if (const Ty* element = pattern->computedBound(); element && element->isElement() && a->kind == TyKind::Array && a->count > 0)
        deduceBound(element->decl, int64_t(a->count), out, depth, element);
      if (!pattern->decl || a->kind != TyKind::Array || out.wasGiven(pattern->decl))
        break;
      if (a->count > 0)
        deduceBound(pattern->decl, int64_t(a->count), out, depth); // `const T (&array)[N]` given an int[5]: N = 5
      // `T[N]` from `U[M][K]` (partial ordering): N is M, the other's bound, or what the other computes.
      else if (a->decl)
      {
        const Ty* of = ownConstantType(pattern->decl, out, depth);
        if (of && types.isDependent(of) && !deducesConstant(pattern->decl, of, typeOfConstant(types.patternOf(types.param(a->decl)), depth), out, depth))
          out.failed = true; // (T of `T N` is the type of M)
        bind(out, pattern->decl, types.param(a->decl));
      }
      else if (a->computedBound() && a->computedBound()->isKnown())
        bind(out, pattern->decl, a->computedBound());
      break;
    case TyKind::MemberPointer:
      if (a->kind == TyKind::MemberPointer)
      {
        deducePart(pattern->inner, a->inner, out, depth + 1);
        if (!pattern->args.empty() && !a->args.empty())
          deducePart(pattern->args[0], a->args[0], out, depth + 1);
      }
      break;
    case TyKind::Class:
    {
      // `Function<T>` (T a parameter) given FunctionImpl<R, Args...>: T is the signature R(Args...).
      auto deduceSignature = [&](const Ty* impl)
      {
        std::vector<const Ty*> params;
        for (size_t i = 1; i < impl->args.size(); ++i)
          if (!spliceIfPack(impl->args[i], params))
            params.push_back(impl->args[i]);
        deducePart(pattern->args[0], types.function(impl->args[0], Span<const Ty*>{params.data(), uint32_t(params.size())}, false), out, depth + 1);
      };
      Lookup implLookup;
      if (a->kind == TyKind::Class && pattern->args.size() == 1 && !a->args.empty() && a->decl != pattern->decl &&
          isLibraryFunction(pattern->decl, false) && isLibraryFunction(a->decl, true))
        deduceSignature(a);
      else if (a->kind == TyKind::Class && a->decl && pattern->args.size() == 1 && isLibraryFunction(pattern->decl, false) &&
               !out.ofSpecialization && lookupInScope(stdlibScope(), functionImplSymbolId(), implLookup, 0) && implLookup.scope &&
               implLookup.scope->owner)
      {
        // And given a class deriving from one ([temp.deduct.call] 4.3): T from that base, when it has one such base. Until
        // 2026-12-20 none was looked for, so `which(const Function<F>&)` beside `which(...)` called the other one given a
        // class deriving from Function<i32(i32)>, silently.
        std::vector<const Ty*> bases;
        instantiationsOfBase(a, classScopeOf(a), implLookup.scope->owner, depth + 1, bases);
        bases.erase(std::remove(bases.begin(), bases.end(), a), bases.end());
        if (bases.size() == 1 && !bases[0]->args.empty())
          deduceSignature(bases[0]);
      }
      else if (a->kind == TyKind::Class && a->decl)
        deduceInstance(pattern, types.unqualified(a), out, depth);
      break;
    }
    case TyKind::Enum:
      // `const NamedBool<Tag>&` given NamedBool<DragBuildTag>, an enumeration template's instance; an enumeration of a
      // class template's instance (`typename Flag<T>::Enum`) is a non-deduced context, as in C++.
      if (a->kind == TyKind::Enum && a->decl == pattern->decl && !pattern->decl->templateParams.empty())
        deduceClassArgs(pattern->decl, pattern->args, a->args, out, depth);
      break;
    case TyKind::Function:
      if (a->kind == TyKind::Function || a->kind == TyKind::Lambda)
      {
        // A function type's return and parameter types are deduced as they are, references kept
        // (`ValueType (Desc::*)() const` given `&Desc::getName` returning `const Name&`).
        deduceArgumentPart(pattern->inner, a->inner, out, depth + 1);
        // `R (*)(A...) noexcept(N)`: N, as the function is.
        if (pattern->decl && a->kind == TyKind::Function)
          bind(out, pattern->decl, types.valueType(types.boolType(), a->isNoexcept() ? 1 : 0));
        // `R (*)(A...)`: the pack the parameter types from its place on (none for `short()`); `R (*)(Opt<A>...)`, an element from each.
        // One before other parameters is not deduced ([temp.deduct.type] 5.7).
        size_t n = pattern->args.size();
        const size_t pack = size_t(std::find_if(pattern->args.begin(), pattern->args.end(), standsForAny) - pattern->args.begin());
        for (size_t i = 0; i < pack && i < a->args.size(); ++i)
          deduceArgumentPart(pattern->args[i], a->args[i], out, depth + 1);
        if (pack + 1 == n && a->kind == TyKind::Function && a->args.size() + 1 >= n)
          deduceClassArgs(nullptr, Span<const Ty*>{pattern->args.data + pack, 1}, Span<const Ty*>{a->args.data + pack, uint32_t(a->args.size() - pack)}, out, depth);
      }
      break;
    default:
      break;
  }
}

auto GlobalScope::Impl::argumentsFor(const Ty* pattern, const Ty* t, int depth) -> std::optional<std::vector<const Ty*>>
{
  if (pattern->kind == TyKind::Class)
  {
    if (t->decl == pattern->decl)
      return std::vector<const Ty*>(t->args.begin(), t->args.end());
    // `Owner<T>` given an instance of Owner's specialisation `Owner<T, Del<T>>`: the primary template's arguments it stands for
    // (Owner<int, Del<int>>). Until 2026-11-30 a base that is one was not seen, so `const Elem<i32, D, 2>&` given a class deriving
    // from Elem<i32, 0, 2>, of `template<typename T> struct Elem<T, 0, 2>`, and from Elem<f64, 1, 2> deduced D = 1 from the other
    // one, and the call took another overload, silently (Unreal's tuple getter by type on a pair).
    return pattern->args.empty() ? std::nullopt : primaryArgumentsOf(t, pattern->decl, depth + 1);
  }
  // `TT<T>`. An instance of an explicit or partial specialization (`One<int>` with `template<> struct One<int>`): the template is the
  // primary, its arguments the primary's. Until 2026-11-08 the parameter was the specialization's own declaration with its own
  // arguments (none), so `Q<TT<T>>` did not match Q<One<int>> and `Q<TT<Ts...>>` matched it with Ts empty; and until 2026-12-26 a
  // class that is no instance was one of no arguments, so that `f(TT<Ts...>)` took it.
  t = primaryInstance(t, depth + 1);
  bool more = false;
  if (t->decl->templateParams.empty() || !templateFits(static_cast<TemplateParamDecl*>(pattern->decl)->innerParams, t->decl, &more) || more)
    return std::nullopt;
  return ownArguments(t, depth + 1);
}

auto GlobalScope::Impl::nearestBases(const Ty* t, const Ty* pattern, int depth, const std::function<bool(const Ty*)>& fits, std::vector<const Ty*>& out)
  -> void
{
  Scope* cls = classScopeOf(t);
  if (!cls || depth > maxNestedLevels || cls->baseTypes.empty() || !cls->owner)
    return;
  for (const Ty* base : directBaseInstances(t, cls, depth, {BaseQuestion::Of::Fitting, 0, types.unqualified(pattern)}))
  {
    base = base ? types.unqualified(base) : nullptr;
    if (!base || base->kind != TyKind::Class || !base->decl || std::find(out.begin(), out.end(), base) != out.end())
      continue;
    if (fits(base))
      out.push_back(base);
    else
      nearestBases(base, pattern, depth + 1, fits, out);
  }
}

auto GlobalScope::Impl::deduceInstance(const Ty* pattern, const Ty* a, Subst& out, int depth) -> void
{
  const bool ofParameter = pattern->kind == TyKind::Param;
  auto deduceFrom = [&](const Ty* t, std::vector<const Ty*> given, Subst& to)
  {
    if (ofParameter && !namedGiven(to, pattern))
    {
      const Ty* primary = primaryInstance(t, depth + 1);
      bindNamed(to, pattern, types.classType(primary->decl, Span<const Ty*>{primary->args.data, uint32_t(enclosingParamCount(primary->decl))}));
    }
    // (as a class's own arguments: until 2026-12-24 the T of `TT<T>` was i32 for a Box<i32&>, and `TT<Ts*...>` took one element
    // alone, so an overload that takes anything was called instead, silently)
    deduceClassArgs(ofParameter ? nullptr : pattern->decl, pattern->args, Span<const Ty*>{given.data(), uint32_t(given.size())}, to, depth,
                    ofParameter ? primaryInstance(t, depth + 1)->decl : pattern->decl);
  };
  // Whether t is what the pattern makes of the arguments that t gives: a specialization's instance may be written as the primary's.
  auto deduces = [&](const Ty* t, Subst& tried)
  {
    std::optional<std::vector<const Ty*>> given = argumentsFor(pattern, t, depth);
    // A pattern of more arguments than the instance has, but for its packs, matches none and deduces nothing
    // ([temp.deduct.type] 9): `read(const TT<T, T>&)` takes no Box<i32>, though `TT<i32, i32>` is one where TT is Box
    // (appliedTemplate).
    if (!given || size_t(std::count_if(pattern->args.begin(), pattern->args.end(), [](const Ty* p) { return !standsForAny(p); })) > given->size())
      return false;
    deduceFrom(t, *given, tried);
    if (tried.failed)
      return false;
    const Ty* made = substitute(pattern, tried);
    if (made && types.isDependent(made)) // (a parameter that another argument of the call deduces, or none: `Chain<T*>` of a Chain<i32>)
      return patternFits(types.unqualified(made), t, true, depth + 1);
    made = made && made->isKnown() ? types.unqualified(made) : nullptr;
    if (!made || made->kind != TyKind::Class || !made->decl)
      return false;
    // (a value that the parameters compute deduces nothing, `Two<T, Num<i32(sizeof(T))>>`: the call asks for it, with the argument)
    const bool computed = mentionsUnknown(made);
    auto same = [&](const Ty* x, const Ty* y) { return computed ? mayBeSame(x, y) : sameArgument(x, y); };
    return same(made, t) || same(primaryInstance(made, depth + 1), primaryInstance(t, depth + 1));
  };
  const std::optional<std::vector<const Ty*>> own = argumentsFor(pattern, a, depth);
  Scope* cls = out.ofSpecialization || pattern->args.empty() ? nullptr : classScopeOf(a);
  const bool derives = cls && !cls->baseTypes.empty();
  if (Subst tried = out; own && (derives || ofParameter) && deduces(a, tried))
  {
    out = std::move(tried);
    return;
  }
  if (derives)
  {
    // `const Opt<T>&` given a class derived from Opt<int>: T from that base, as C++ has it. Of several bases of the template, direct
    // or not (Holder<2, int>, Holder<1, double> of a tuple), the one that the pattern with what is bound already matches
    // (`holderOf<1>(t)`, `Holder<I, X>&` with I = 1). Until 2026-12-26 `TT<T>` looked at no base, so that `f(...)` was called beside
    // `f(TT<T>)`, silently, and `Rec<T>` not beyond the first Rec, `Rec<i32, i64>`, which derives from Rec<i64>.
    std::vector<const Ty*> bases;
    std::vector<Subst> deduced;
    const Ty* instance = nullptr; // (a base that the pattern does not make)
    nearestBases(a, pattern, depth + 1, [&](const Ty* base)
    {
      if (Subst tried = out; deduces(base, tried))
      {
        deduced.push_back(std::move(tried));
        return true;
      }
      if (!instance && argumentsFor(pattern, base, depth))
        instance = base;
      return false;
    }, bases);
    for (size_t i = bases.size(); i-- > 0;)
    {
      std::vector<const Ty*> above; // (a base of another one that fits is not asked)
      for (size_t k = 0; k < bases.size() && above.empty(); ++k)
        if (k != i)
          nearestBases(bases[k], pattern, depth + 1, [&](const Ty* t) { return t == bases[i]; }, above);
      if (!above.empty())
      {
        bases.erase(bases.begin() + i);
        deduced.erase(deduced.begin() + i);
      }
    }
    if (bases.size() == 1)
    {
      out = std::move(deduced[0]);
      return;
    }
    if (bases.size() > 1)
    {
      out.failed = true; // ([temp.deduct.call] 5)
      return;
    }
    if (!own && instance && !ofParameter)
      deduceFrom(instance, *argumentsFor(pattern, instance, depth), out); // (what it gives, for the message)
  }
  if (ofParameter)
    out.failed = true; // (the instance of no template, of one that TT does not take, or one of other arguments: a `TT<T>` is no Two<i32, i64>)
  else if (own)
    deduceFrom(a, *own, out);
}

auto GlobalScope::Impl::packParamOf(const Ty* t) -> Decl*
{
  for (int i = 0; t && i < 8; ++i)
  {
    if (t->kind == TyKind::Param)
      return !t->isElement() && t->decl && t->decl->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(t->decl)->isPack ? t->decl : nullptr;
    if (t->isReference())
      t = t->inner;
    else
      return nullptr; // `Args*...`: each element from its argument's pointee (deduceCall's general case)
  }
  return nullptr;
}

auto GlobalScope::Impl::packParamsIn(const Ty* t, std::vector<Decl*>& out, int depth) -> void
{
  if (!t || depth > 16)
    return;
  // (Until 2026-12-26 not an array's bound: `Row<i8[Ns]...>` and `i8 (&... arrays)[Ns]` deduced nothing for two elements, and another
  // template, or `f(...)`, was taken, silently.)
  if (Decl* param = t->isElement() ? nullptr : t->namedParam(); param && param->kind == NodeKind::TemplateParamDecl &&
                                                                static_cast<TemplateParamDecl*>(param)->isPack && std::find(out.begin(), out.end(), param) == out.end())
    out.push_back(param);
  packParamsIn(t->inner, out, depth + 1);
  for (const Ty* a : t->args)
    if (!a || !a->isExpansion)
      packParamsIn(a, out, depth + 1);
}

auto GlobalScope::Impl::parametersUnder(Span<Decl*> own, Span<const Ty*> patterns, const Subst& s, bool variadic) -> const Ty*
{
  if (std::none_of(own.begin(), own.end(), [](const Decl* d) { return d->kind == NodeKind::TemplateParamDecl && static_cast<const TemplateParamDecl*>(d)->isPack; }))
    return substitute(types.function(types.voidType(), patterns, variadic), s);
  std::vector<const Ty*> written;
  for (const Ty* pattern : patterns)
  {
    std::vector<Decl*> packs;
    packParamsIn(pattern, packs);
    const bool ofPack = std::any_of(packs.begin(), packs.end(), [&](Decl* d) { return std::find(own.begin(), own.end(), d) != own.end(); });
    written.push_back(ofPack ? types.expansion(pattern) : pattern);
  }
  return substitute(types.function(types.voidType(), Span<const Ty*>{written.data(), uint32_t(written.size())}, variadic), s);
}

auto GlobalScope::Impl::parametersFor(FunctionDecl* f, Span<Decl*> own, Span<const Ty*> patterns, const Subst& s, bool variadic) -> const Ty*
{
  const Ty* made = parametersUnder(own, patterns, s, variadic);
  const Ty* typed = mentionsUnknown(made) ? declaredTypeOf(f, &s, 0) : nullptr;
  return typed && typed->kind == TyKind::Function ? typed : made;
}

auto GlobalScope::Impl::countedPack(const Ty* pack) -> bool
{
  return pack && pack->kind == TyKind::Pack && std::none_of(pack->args.begin(), pack->args.end(), standsForAny);
}

auto GlobalScope::Impl::packDeducible(FunctionDecl* f, Decl* pack) -> bool
{
  const Ty* signature = declaredTypeOf(f, nullptr, 0);
  if (!signature || signature->kind != TyKind::Function)
    return false;
  // (each parameter's type deduced from itself binds what a call's argument deduces)
  for (const Ty* parameter : signature->args)
  {
    const std::vector<Decl*> packs = packsDeducedIn(parameter, Subst{}, 0);
    if (std::find(packs.begin(), packs.end(), pack) == packs.end())
      continue;
    Subst self;
    deduceArgument(parameter, parameter, self, 1);
    if (self.find(pack))
      return true;
  }
  return false;
}

auto GlobalScope::Impl::fillDefaultTemplateArgs(FunctionDecl* f, Subst& s, FormingNote* note) -> bool
{
  LocalStack own = namesOutside(f); // (each parameter once its default is made: below)
  std::vector<Decl*> defaulted; // (the parameters this call gives their defaults)
  // C++: a pack nothing deduces is empty ([temp.arg.explicit] 4: `assignIf<Index + 1, Tail...>(widget)` with Tail empty names
  // `assignIf<Index + 1>`, whose `template<size_t Index, class Head, class... Tail>` has an empty Tail), one before other
  // parameters too (`template<typename... Ts, typename F = Call<Ts...>>`), whose defaults may name it: before those. One a
  // parameter takes is the call's to deduce.
  for (Decl* d : f->templateParams)
    if (static_cast<TemplateParamDecl*>(d)->isPack && !s.find(d) && !packDeducible(f, d))
      s.pairs.push_back({d, types.pack({})});
  const auto known = [&](const Subst::Pair& q)
  {
    return !q.param || q.param->kind != NodeKind::TemplateParamDecl || !static_cast<TemplateParamDecl*>(q.param)->isType ||
           (q.type && q.type->isKnown() && !types.isDependent(q.type) && !mentionsUnknown(q.type));
  };
  const auto allKnown = [&] { return std::all_of(s.pairs.begin(), s.pairs.end(), known); };
  // (A parameter that the call leaves open, an argument's type being not known yet: `-> decltype(This::key(std::forward<Key>(k),
  // 0))` of a member template of a class template, asked under the class's arguments before a call gives Key. Until 2026-12-24
  // the constant's type was asked without it, "this constant in the type of key cannot be evaluated for ? = 0"; Abseil's hash
  // tables, spec templates/member_template_s_return_type_calls_constrained_overloads.)
  const bool open = std::any_of(f->templateParams.begin(), f->templateParams.end(), [&](Decl* d)
  { return !static_cast<TemplateParamDecl*>(d)->isPack && !static_cast<TemplateParamDecl*>(d)->defaultArg && !s.find(d); });
  const bool givenConcrete = !open && allKnown(); // (the arguments that are not made from a default here)
  // A qualified name a default writes in a template argument list must name something, though the type drops it
  // (`class = AlwaysVoid<T::Special>::type`, or `class = EnableIf<T::big>::type` for a double, whose value is then no
  // type the arguments give; [temp.deduct] 8, CWG 1558), with or without `typename`: until 2026-12-13 such a default was
  // void whatever T was, so the template was a candidate, and called where C++ calls another overload.
  // So must a constant that a default, or a constant parameter's type below, gives a template or an array (`typename =
  // Helper<Data (*)(), &T::info>`, `typename = VoidT<char[sizeof(T::field)]>`), and the type of an alias template there, and
  // what they name must be accessible to f (writtenForms): until 2026-12-22 such a template was a candidate whatever T was,
  // the class's argument unknown.
  auto form = [&](Node* written, const TypeContext& ctx) {
    Subst names;
    for (Decl* p : f->templateParams)
      names.pairs.push_back({p, nullptr});
    FormingNote why;
    why.asked(note);
    Formed formed = isTypeNode(written) ? writtenForms(written, f, &names, ctx, 1, &why) : expressionTypesForm(written, f, &names, ctx, 1, &why);
    if (note && formed != Formed::Yes && !note->undecided)
      *note = why;
    return formed;
  };
  for (Decl* d : f->templateParams)
  {
    auto* p = static_cast<TemplateParamDecl*>(d);
    if (!s.find(d) && p->defaultArg && !p->isPack)
    {
      TypeContext ctx = contextOf(f, own, &s);
      const Ty* t = templateArgument(p->defaultArg, d, ctx, 0);
      // (`class = EnableIfT<SameT<U, int>::value>` for a char names EnableIf<false>'s missing type: a substitution failure,
      // until 2026-11-10 a candidate, so two such member templates were "ambiguous" and one alone was called. So is one of another
      // kind, `typename U = typename T::Own` for a T whose Own is a constant: until 2026-12-28 a candidate, SILENTLY)
      if (!t || !t->isKnown() || namesMissingMember(t) || !argumentKindFits(t, p))
      {
        // (`typename U = decltype(Num<T::value()>().n)` with a value that the compiler cannot compute: until 2026-12-30 no candidate, SILENTLY)
        if (!note || !givenConcrete || !mayNotForm(writes(p, f), &s) || form(p->defaultArg, ctx) != Formed::Undecided)
          return false;
        for (Decl* left : f->templateParams)
          if (!s.find(left))
            s.pairs.push_back({left, types.unknown()});
        return true; // (nothing tells whether it is a candidate)
      }
      // (and one with a part that names nothing, `typename = void (*)(typename T::Own)`, or whose value does not tell,
      // `i32 N = sizeof(Take<typename T::Own>*)`: a walk of it does)
      if (givenConcrete && mayNotForm(writes(p, f), &s) &&
          (nameNotFormed(p->defaultArg, f->templateParams, ctx) || form(p->defaultArg, ctx) == Formed::No ||
           (!p->isType && !constantAccessible(p->defaultArg, t, f, ctx, 1, note)) ||
           ((!p->isType || mentionsUnknown(t)) && refusedUnder(p->defaultArg, ctx))))
        return false;
      s.pairs.push_back({d, t});
      defaulted.push_back(d);
    }
    // In scope from here on, its default before it ([basic.scope.pdecl] 10). Until 2026-12-23 every default saw all of the
    // parameters, its own and the later ones without an argument yet, so that a walk of it took itself for the template's own:
    // `bool B = requires(T t) { t.f(); }` was false for every T, silently, and `bool B = noexcept(T())` did not form.
    own.push(p->name, d);
  }
  // A constant parameter's type under the arguments, a defaulted one's too, must form ([temp.deduct] 7, 8):
  // `EnableIfT<(sizeof(T) > 2), int> = 0` (or `typename EnableIf<...>::type = 0`) names no type for a char, so
  // the template is no candidate. Until 2026-11-10 that type was never typed under the arguments, so two
  // enable_if overloads were both candidates ("ambiguous"). Only for type arguments all known (a constant's value
  // has its parameter's type, unknown exactly when it does not form).
  if (!open && allKnown())
  {
    for (size_t i = 0; i < f->templateParams.size(); ++i)
    {
      Decl* d = f->templateParams[i];
      auto* p = static_cast<TemplateParamDecl*>(d);
      if (p->isType || !p->valueType || !p->innerParams.empty() || !s.find(d))
        continue;
      // Under the arguments of the parameters before it, as C++ scopes a parameter's type, never under its own value or a
      // later constant's: a default the loop above made has its parameter's generic type, and a decltype in the type is typed
      // anew only under arguments all known. Where that generic type was dependent (the type a walk left on the decltype),
      // `decltype(std::declval<H>().pimpl)*` stayed the generic walk's and formed for any H: until 2026-11-29 a template was a
      // candidate for an argument without the member (Unreal's FTaskBase::AddPrerequisites "ambiguous" for a TArray of events,
      // and a derived class's call took it over the base's non-template overload, a silent wrong answer).
      Subst before;
      for (const Subst::Pair& q : s.pairs)
        if ((q.param && q.param->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(q.param)->isType) ||
            std::find(f->templateParams.begin() + i, f->templateParams.end(), q.param) == f->templateParams.end())
          before.pairs.push_back(q);
      TypeContext ctx = contextOf(f, own, &before);
      const Ty* t = convertType(p->valueType, ctx, 0);
      const bool forming = mayNotForm(writes(p, f), &before);
      Formed formed = forming ? form(p->valueType, ctx) : Formed::Yes;
      if (formed == Formed::Undecided && note)
        return true; // (`EnableIf<(limit<T>() > 2), int>::type = 0`: nothing tells whether it is a candidate)
      if (formed == Formed::No || !t || !t->isKnown() || mentionsUnknown(t) || namesMissingMember(t))
        return false;
      // (and so must a name that the type writes in a template argument list, `VoidT<T::Special>* = nullptr`, as a default's above)
      if (forming && nameNotFormed(p->valueType, f->templateParams, ctx))
        return false;
      // (a default made before its parameter's type was known, `std::EnableIf<...>* = nullptr`: its value of the type the
      // arguments give, which names the instance; until 2026-11-22 of the parameter's generic type, unknown, and the
      // call's instance was "the function template f without its argument". A default made here always takes it: the
      // generic type its value was made with is the one a walk left on a decltype, which the threads' order decides.)
      bool madeHere = std::find(defaulted.begin(), defaulted.end(), d) != defaulted.end();
      // (`template<typename E, E N = 300>` given an i8 for E: the default is no value of that type, [temp.arg.nontype] 2)
      if (madeHere && argumentForms(p->defaultArg, s.find(d), p, &before, ctx, 1) == Formed::No)
        return false;
      for (Subst::Pair& q : s.pairs)
        if (q.param == d && q.type && q.type->kind == TyKind::Value && !q.type->decl && !q.type->isObjectValue() &&
            (madeHere || !q.type->inner || !q.type->inner->isKnown() || types.isDependent(q.type->inner) || mentionsUnknown(q.type->inner)) &&
            types.stripRef(t)->kind != TyKind::Float && !types.isDependent(t))
          q.type = types.valueType(t, q.type->value);
    }
  }
  return true;
}

auto GlobalScope::Impl::isMemberSpecialization(const FunctionDecl* f) -> bool
{
  if (!(f->flags & DF_Specialization) || !f->templateParams.empty() || f->name.parts.size() < 2 || f->name.last().hasTemplateArgs || f->ofMemberTemplate)
    return false;
  if (f->attributes & ATTR_MemberSpecialization)
    return true; // the instance named through an alias (finishIndex)
  for (size_t i = 0; i + 1 < f->name.parts.size(); ++i)
    if (f->name.parts[i].hasTemplateArgs)
      return true;
  return false;
}

auto GlobalScope::Impl::specializedClassOf(Decl* d, const QualifiedName& name) -> const Ty*
{
  QualifiedName qualifier = name;
  qualifier.parts.count -= 1;
  NamedType written{};
  written.kind = NodeKind::NamedType;
  written.token = d->token;
  written.name = qualifier;
  LocalStack ofDefinition(d);
  const Ty* t = convertType(&written, contextOf(d, ofDefinition, nullptr), 0);
  return t && t->kind == TyKind::Class && !types.isDependent(t) ? t : nullptr;
}

auto GlobalScope::Impl::specializedMemberAround(const Decl* code) -> const Decl*
{
  for (const Decl* d = code; d && d->kind != NodeKind::NamespaceDecl; d = d->parent)
    if ((d->flags & DF_Specialization) && d->templateParams.empty() &&
        (d->kind == NodeKind::FunctionDecl ? static_cast<const FunctionDecl*>(d)->name.parts.size() > 1
                                           : d->kind == NodeKind::VariableDecl && static_cast<const VariableDecl*>(d)->name.parts.size() > 1))
      return d;
  return nullptr;
}

auto GlobalScope::Impl::instanceOfMemberSpecialization(const Decl* d) -> const Ty*
{
  static thread_local std::vector<const Decl*> asked; // (the names in d's qualifier are looked up from d too)
  if (std::find(asked.begin(), asked.end(), d) != asked.end())
    return nullptr;
  asked.push_back(d);
  TokenScope tokenScope(d->file ? d->file->tokens : nullptr, d->file ? d->file->text : std::string_view());
  const Ty* written = specializedClassOf(const_cast<Decl*>(d), d->kind == NodeKind::FunctionDecl ? static_cast<const FunctionDecl*>(d)->name
                                                                                                 : static_cast<const VariableDecl*>(d)->name);
  asked.pop_back();
  return written && TypeTable::ofInstance(written) ? written : nullptr;
}

auto GlobalScope::Impl::nameDefinitionParameters(const VariableDecl* def, Span<Decl*> classParams, Subst& args, LocalStack* locals) -> void
{
  if (classParams.size() > def->templateParams.size())
    return;
  for (size_t i = 0; i < classParams.size(); ++i)
  {
    Decl* own = def->templateParams[i];
    if (const Ty* t = args.find(classParams[i]); t && !args.find(own))
      args.pairs.push_back({own, t});
    if (locals)
      locals->push(static_cast<TemplateParamDecl*>(own)->name, own);
  }
}

auto GlobalScope::Impl::variableDefinitionFor(VariableDecl* v, const Subst* s) -> VariableDecl*
{
  if (s && !s->pairs.empty() && v->parent && v->parent->kind == NodeKind::ClassDecl)
    if (auto it = variableSpecializations.find(v); it != variableSpecializations.end())
      for (VariableDecl* candidate : it->second)
      {
        TokenScope tokenScope(candidate->file ? candidate->file->tokens : nullptr, candidate->file ? candidate->file->text : std::string_view());
        const Ty* written = specializedClassOf(candidate, candidate->name);
        if (!written)
          continue;
        Subst ws = substFor(written);
        bool same = true;
        for (Decl* p : effectiveParams(v->parent))
          same = same && ws.find(p) && ws.find(p) == s->find(p);
        if (same)
          return candidate;
      }
  auto it = variableDefinitions.find(v);
  return it != variableDefinitions.end() ? it->second : v;
}

auto GlobalScope::Impl::fullSpecializationScope(const QualifiedName& qualifier, Scope* context, const LocalStack* locals, const ParsedFile* file, uint32_t token) -> Scope*
{
  if (qualifier.empty() || !qualifier.last().hasTemplateArgs)
    return nullptr;
  NamedType written{};
  written.kind = NodeKind::NamedType;
  written.token = token;
  written.name = qualifier;
  TokenScope tokenScope(file ? file->tokens : nullptr, file ? file->text : std::string_view());
  TypeContext ctx{context, locals, nullptr, file ? file->tokens : nullptr, file ? file->text : std::string_view()};
  const Ty* t = convertType(&written, ctx, 0);
  if (!t || t->kind != TyKind::Class || !t->decl || !(t->decl->flags & DF_Specialization) || !t->decl->templateParams.empty())
    return nullptr;
  return t->decl->ownScope;
}

auto GlobalScope::Impl::partialSpecializationScope(const QualifiedName& qualifier, const Lookup& l, Scope* context, const Decl* definition, bool* tied) -> Scope*
{
  Span<Decl*> defParams = definition ? definition->templateParams : Span<Decl*>{};
  if (qualifier.empty() || !qualifier.last().hasTemplateArgs || !l.overloads || defParams.empty())
    return nullptr;
  // The definition's parameters are the specialization's, then a member template's own (`template<typename E, u32 Mode>
  // template<typename Other> i32 View<E, Mode, Sparse>::solve(...)`, Eigen's TriangularViewImpl<MatrixType, Mode, Sparse>
  // ::solveInPlace): the specialization's are the first, after an enclosing template's. Until 2026-12-13 only a definition of
  // as many parameters as the specialization's found it, and a member template's took the name's first specialization with
  // a definition, the class's Dense one there, which declared no such member: "matches no declaration".
  auto ownParamsAt = [](Decl* c) { return enclosingParamCount(c); };
  bool candidates = false; // (a partial specialisation of as many parameters: the arguments are evaluated only then)
  for (const Entry& e : *l.overloads)
    candidates = candidates || (e.decl && e.decl->kind == NodeKind::ClassDecl && (e.decl->flags & DF_Specialization) &&
                                e.decl->ownScope && !e.decl->templateParams.empty() &&
                                ownParamsAt(e.decl) + e.decl->templateParams.size() <= defParams.size());
  if (!candidates)
    return nullptr;
  Decl* primary = primaryOf(*l.overloads);
  const NamePart& part = qualifier.last();
  std::vector<const Ty*> written;
  {
    const ParsedFile* file = definition->file;
    LocalStack params(definition);
    for (Decl* p : defParams)
      params.push(static_cast<TemplateParamDecl*>(p)->name, p);
    TokenScope tokenScope(file ? file->tokens : nullptr, file ? file->text : std::string_view());
    TypeContext dctx{context, &params, nullptr, file ? file->tokens : nullptr, file ? file->text : std::string_view()};
    Subst itself;
    for (Decl* p : defParams)
      itself.pairs.push_back({p, types.param(p)});
    for (size_t i = 0; i < part.templateArgs.size(); ++i)
    {
      EarlierArguments earlier = EarlierArguments::of(primary ? primary->templateParams : Span<Decl*>{}, Span<const Ty* const>{written.data(), uint32_t(written.size())});
      const Ty* t = templateArgument(part.templateArgs[i], parameterFor(primary, i), dctx, 0, earlier.get());
      written.push_back(withComputedNamed(t, part.templateArgs[i], const_cast<Decl*>(definition), itself, defParams[0]));
    }
  }
  std::vector<ClassDecl*> found;
  for (const Entry& e : *l.overloads)
  {
    if (!e.decl || e.decl->kind != NodeKind::ClassDecl || !(e.decl->flags & DF_Specialization) || !e.decl->ownScope)
      continue;
    auto* c = static_cast<ClassDecl*>(e.decl);
    size_t at = ownParamsAt(c);
    if (!c->isDefinition || c->name.empty() || c->templateParams.empty() || at + c->templateParams.size() > defParams.size() ||
        c->name.last().templateArgs.size() != written.size())
      continue;
    LocalStack own(c);
    for (Decl* p : c->templateParams)
      own.push(static_cast<TemplateParamDecl*>(p)->name, p);
    Subst s;
    for (size_t i = 0; i < c->templateParams.size(); ++i)
      s.pairs.push_back({c->templateParams[i], types.param(defParams[at + i])});
    TokenScope tokenScope(c->file ? c->file->tokens : nullptr, c->file ? c->file->text : std::string_view());
    TypeContext cctx = contextOf(c, own, nullptr);
    bool same = true;
    std::vector<const Ty*> patterns;
    for (size_t i = 0; i < written.size() && same; ++i)
    {
      EarlierArguments earlier = EarlierArguments::of(primary ? primary->templateParams : Span<Decl*>{}, Span<const Ty* const>{patterns.data(), uint32_t(patterns.size())});
      Node* a = c->name.last().templateArgs[i];
      patterns.push_back(templateArgument(a, parameterFor(primary, i), cctx, 0, earlier.get()));
      // (a value that the parameters compute by its words: until 2026-12-26 a member of `Kind<T, Num<i32(sizeof(T)) * 2>>` defined
      // outside it was taken for the one of `Kind<T, Num<i32(sizeof(T))>>`)
      same = sameArgumentFor(parameterFor(primary, i), withComputedNamed(substitute(patterns.back(), s), a, c, s, defParams[0]), written[i]);
    }
    if (same)
      found.push_back(c);
  }
  if (found.size() < 2)
    return found.empty() ? nullptr : found[0]->ownScope;
  // Specializations of one pattern, which their constraints tell apart. Until 2026-12-22 each definition was the first one's,
  // so the others' members had none ("is used, but no definition of it was found").
  const Expr* clause = nullptr; // (what the header of the class writes: FunctionDecl::classRequires)
  if (definition->kind == NodeKind::FunctionDecl)
  {
    auto* f = static_cast<const FunctionDecl*>(definition);
    clause = f->classRequires == 2 ? static_cast<BinaryExpr*>(f->requiresClause)->lhs : f->classRequires ? f->requiresClause : nullptr;
  }
  else if (definition->kind == NodeKind::VariableDecl)
    clause = static_cast<const VariableDecl*>(definition)->requiresClause;
  else if (definition->kind == NodeKind::ClassDecl)
    clause = static_cast<const ClassDecl*>(definition)->requiresClause;
  for (bool qualified : {true, false})
  {
    std::vector<ClassDecl*> alike;
    for (ClassDecl* c : found)
    {
      size_t at = ownParamsAt(c);
      Span<Decl*> own{defParams.data, uint32_t(at + c->templateParams.size())};
      if (writtenConstraint(own, at, clause, qualified) == writtenConstraint(effectiveParams(c), at, c->requiresClause, qualified))
        alike.push_back(c);
    }
    if (alike.size() == 1)
      return alike[0]->ownScope;
  }
  if (tied)
    *tied = true;
  return nullptr;
}

auto GlobalScope::Impl::specializationScope(const QualifiedName& qualifier, const Lookup& l, Scope* context, const LocalStack* locals,
                                            const Decl* definition, const ParsedFile* file, uint32_t token, bool* tied) -> Scope*
{
  if (Scope* special = fullSpecializationScope(qualifier, context, locals, file, token))
    return special;
  if (Scope* partial = partialSpecializationScope(qualifier, l, context, definition, tied))
    return partial;
  // A class nested in the specialisation that the names before its own name. Until 2026-12-22 the class of that name in the
  // primary template, which such a static data member's definition gave its value to, silently, and whose member functions'
  // had none ("used, but no definition of it was found"); where the primary template declares no such class, "matches no
  // declaration": GTEngine's `template <typename Real> TIQuery<Real, AlignedBox3<Real>, OrientedBox3<Real>>::Result::Result(
  // Real inEpsilon) {...}`.
  QualifiedName around = qualifier;
  if (around.parts.size() < 2)
    return nullptr;
  around.parts.count -= 1;
  if (std::none_of(around.parts.begin(), around.parts.end(), [](const NamePart& p) { return p.hasTemplateArgs; }))
    return nullptr;
  Scope* outer = specializationScope(around, lookupQualified(around, context, locals, 0), context, locals, definition, file, token, tied);
  const std::vector<Entry>* entries = outer ? outer->find(qualifier.last().symbol) : nullptr;
  if (!entries)
    return nullptr;
  Lookup nested;
  nested.overloads = entries;
  if (Scope* partial = partialSpecializationScope(qualifier, nested, context, definition, tied))
    return partial; // (`Box<T*>::Inner<U*>`, a partial specialisation nested in one)
  Decl* cls = primaryOf(*entries);
  for (const Entry& e : *entries)
    if (!cls && e.decl && e.decl->kind == NodeKind::ClassDecl)
      cls = e.decl;
  return cls && cls->kind == NodeKind::ClassDecl ? cls->ownScope : nullptr;
}

auto GlobalScope::Impl::reportTiedSpecializations(const Decl* d, const QualifiedName& name) -> void
{
  reportCheckerError(d->file, d->token, "the out-of-line definition of " + std::string(symbols.name(name.parts[name.parts.size() - 2].symbol)) + "::" + namePartText(name.last()) +
                                            " is written with the constraint of none of the partial specializations its class may be: write the one of its class in its template header");
}

auto GlobalScope::Impl::copiedSpecializationScope(FunctionDecl* f, const QualifiedName& qualifier, const Lookup& l, const LocalStack& params) -> Scope*
{
  if (!(f->attributes & ATTR_InstanceCopy))
    return nullptr;
  // (asked of every instance's copy: the class found, or one around it, has a specialisation, or is one, the first defined,
  // where the primary template is only declared; or the primary template has no such class)
  bool specialized = !l.scope;
  for (Scope* s = l.scope; s && s->kind == ScopeKind::Class && !specialized; s = s->parent)
    specialized = s->owner && ((s->owner->attributes & ATTR_Specialized) || (s->owner->flags & DF_Specialization));
  return specialized ? specializationScope(qualifier, l, lexicalScopeOf(f), &params, f, f->file, f->token) : nullptr;
}

auto GlobalScope::Impl::memberSpecializationIsFor(FunctionDecl* f, const Ty* classTy) -> bool
{
  TokenScope tokenScope(f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view());
  const Ty* written = specializedClassOf(f);
  if (!written || !classTy || !classTy->decl)
    return false;
  Subst ws = substFor(written), cs = substFor(classTy);
  for (Decl* p : effectiveParams(classTy->decl))
    if (!ws.find(p) || ws.find(p) != cs.find(p))
      return false;
  return true;
}

auto GlobalScope::Impl::isFunctionSpecialization(const FunctionDecl* f) -> bool
{
  return (f->flags & DF_Specialization) && f->isTemplate && f->templateParams.empty() && !isMemberSpecialization(f);
}

auto GlobalScope::Impl::isPlainFunction(const Decl* d) -> bool
{
  return d && d->kind == NodeKind::FunctionDecl && d->templateParams.empty() && !isFunctionSpecialization(static_cast<const FunctionDecl*>(d));
}

auto GlobalScope::Impl::calledOnObject(const Decl* d) -> bool
{
  return d && d->kind == NodeKind::FunctionDecl && !(d->flags & (DF_Static | DF_Friend)) && d->parent &&
         (d->parent->kind == NodeKind::ClassDecl || d->parent->kind == NodeKind::EnumDecl);
}

auto GlobalScope::Impl::functionsNamed(const Lookup& l) -> std::vector<FunctionDecl*>
{
  std::vector<FunctionDecl*> functions;
  auto add = [&](Decl* d)
  {
    auto* f = d && d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d) : nullptr;
    if (f && !isFunctionSpecialization(f) && std::find(functions.begin(), functions.end(), f) == functions.end())
      functions.push_back(f);
  };
  add(l.decl);
  if (l.overloads)
    for (const Entry& e : *l.overloads)
      add(e.decl);
  return functions;
}

auto GlobalScope::Impl::onlyFunction(const std::vector<FunctionDecl*>& functions) -> FunctionDecl*
{
  const bool one = !functions.empty() && std::all_of(functions.begin(), functions.end(), [&](FunctionDecl* f) { return f == functions[0] || sameFunction(functions[0], f); });
  return one ? functions[0] : nullptr;
}

thread_local const std::vector<GlobalScope::Impl::FunctionSet>* GlobalScope::Impl::functionSets = nullptr;

auto GlobalScope::Impl::functionSetOf(const Ty* t) -> const FunctionSet*
{
  return t && t->isFunctionSet() && functionSets && t->count <= functionSets->size() ? &(*functionSets)[t->count - 1] : nullptr;
}

auto GlobalScope::Impl::functionFor(const FunctionSet& set, const Ty* target, int depth) -> const Ty*
{
  target = target ? types.unqualified(types.stripRef(target)) : nullptr;
  const bool toMember = target && target->kind == TyKind::MemberPointer;
  const Ty* want = target && (target->kind == TyKind::Pointer || toMember) ? target->inner : target;
  if (!want || want->kind != TyKind::Function || types.isDependent(want))
    return nullptr;
  bool several = false;
  const std::optional<ConstValue> chosen = constFunctionOf(set.functions, set.name->name, set.name->resolved, set.ctx, depth + 1, want, toMember, set.address, several, set.joined);
  return !chosen ? nullptr : set.address ? chosen->type : chosen->type->inner;
}

auto GlobalScope::Impl::functionSetRank(const FunctionSet& set, const Ty* arg, const Ty* param, int depth, bool userDefined) -> int
{
  if (!param->isKnown() || types.isDependent(param))
    return 2;
  const Ty* p = types.unqualified(types.stripRef(param));
  if (const Ty* f = p->kind == TyKind::Pointer || p->kind == TyKind::MemberPointer ? p->inner : p; f && f->kind == TyKind::Function)
  {
    const Ty* given = functionFor(set, p, depth);
    return given ? conversionRank(given, param, depth, false) : NotViable;
  }
  if (set.own)
    return conversionRank(set.own, param, depth, userDefined);
  // An object that one of its class's constructors makes of the function, or a typed union of an alternative that is a pointer to it.
  if (!userDefined || depth > 4 || p->kind != TyKind::Class || (param->isReference() && !bindsTemporary(param)))
    return NotViable;
  bool converts = convertsByConstructor(arg, p, depth);
  if (auto* u = p->decl && p->decl->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(p->decl) : nullptr; u && u->isTypedUnion && !converts)
  {
    const Subst s = substFor(p);
    converts = std::any_of(u->alternatives.begin(), u->alternatives.end(),
                           [&](Decl* alt) { return functionFor(set, declaredTypeOf(alt, s.pairs.empty() ? nullptr : &s, 0), depth) != nullptr; });
  }
  return !converts ? NotViable : param->kind == TyKind::LRef ? 5 : 4;
}

auto GlobalScope::Impl::deduceFromSet(const FunctionSet& set, const Ty* pattern, Subst& out, int depth) -> void
{
  const Ty* p = types.unqualified(types.stripRef(pattern));
  const Ty* function = p->kind == TyKind::Pointer || p->kind == TyKind::MemberPointer ? p->inner : p;
  const NamePart& written = set.name->name.last();
  // The types that the argument may have: those of its functions whose constraints hold, a template's where the written arguments give
  // them all; none of a name of a template without any.
  std::vector<const Ty*> given;
  if (!function || function->kind != TyKind::Function)
    given.push_back(set.own);
  else if (written.hasTemplateArgs || std::all_of(set.functions.begin(), set.functions.end(), [](FunctionDecl* f) { return f->templateParams.empty(); }))
    for (FunctionDecl* f : set.functions)
    {
      if (calledOnObject(f) && !set.address)
        continue;
      std::vector<const Ty*> instances = namedInstances(f, set.name->name, set.ctx, depth + 1);
      if (instances.empty())
        instances.push_back(nullptr);
      for (const Ty* in : instances)
      {
        const std::optional<ConstValue> a = constFunctionAddress(f, set.name->name, set.ctx, depth + 1, nullptr, nullptr, in);
        if (!a)
          continue;
        Subst s = a->target->owner ? substFor(a->target->owner) : Subst{};
        for (const auto& [param, arg] : a->target->args)
          s.pairs.push_back({param, arg});
        const Ty* type = set.address ? a->type : a->type->inner;
        if ((!constrained(f) || constraintsHold(f, s)) && std::find(given.begin(), given.end(), type) == given.end())
          given.push_back(type);
      }
    }
  std::optional<Subst> deduced;
  for (const Ty* type : given)
  {
    if (!type)
      continue;
    Subst one = out;
    deducePart(pattern, type, one, depth);
    const Ty* made = one.failed ? nullptr : substitute(pattern, one);
    // (a pointer to it, which the parameter is: of a pattern that another argument's parameters are in still, by its form)
    const Ty* pointer = type->kind == TyKind::Function && p->kind == TyKind::Pointer ? types.pointer(type) : type;
    if (!made || (types.isDependent(made) ? !patternFits(made, pointer, false, depth + 1) : conversionRank(type, made, depth + 1, false) > 2))
      continue;
    if (deduced)
      return; // (several of them: it deduces nothing)
    deduced = std::move(one);
  }
  if (deduced)
    out = std::move(*deduced);
}

auto GlobalScope::Impl::bindWritten(FunctionDecl* f, const NamePart& written, const TypeContext& ctx, int depth, Subst& s, bool* refused) -> bool
{
  const auto takesNone = [&]
  {
    if (refused)
      *refused = true;
    return false;
  };
  const Span<Decl*> params = f->templateParams;
  EarlierArguments earlier = EarlierArguments::of({}, {}, &s); // (`&animate<Spec, callback>` of `template<typename T, u16 (*F)(const T*)>`)
  std::vector<const Ty*> given;
  for (Node* arg : written.templateArgs)
  {
    const size_t at = paramOfWritten(params, given.size());
    if (!arg)
      return false;
    const bool expansion = arg->kind == NodeKind::PackType;
    if (at == params.size() && (!expansion || params.empty())) // (an expansion may be empty: `which<i8, Ps...>` of a `template<typename A> i32 which()`)
      return takesNone();
    auto* param = static_cast<TemplateParamDecl*>(params[std::min(at, params.size() - 1)]);
    const Ty* t = templateArgument(arg, param, ctx, depth + 1, earlier.get());
    if (!t || !t->isKnown() || types.isDependent(t) || mentionsUnknown(t))
      return mentionsRefused(t) ? takesNone() : false;
    std::string mismatch;
    if (!param->isType && param->innerParams.empty() && !expansion && argumentForms(arg, t, param, earlier.get(), ctx, depth + 1, &mismatch) == Formed::No)
      return takesNone();
    earlier.add(expansion ? nullptr : param, t);
    if (expansion && t->kind == TyKind::Pack)
      given.insert(given.end(), t->args.begin(), t->args.end());
    else
      given.push_back(t->kind == TyKind::Pack && t->args.size() == 1 && !param->isPack && !expansion ? t->args[0] : t);
  }
  for (size_t i = 0; i < given.size(); ++i)
  {
    const size_t at = paramOfWritten(params, i);
    auto* param = at < params.size() ? static_cast<TemplateParamDecl*>(params[at]) : nullptr;
    if (!param || !argumentKindFits(given[i], param))
      return takesNone();
    if (param->isPack)
    {
      std::vector<const Ty*> rest(given.begin() + i, given.end());
      if (!std::all_of(rest.begin(), rest.end(), [&](const Ty* t) { return argumentKindFits(t, param); }))
        return takesNone();
      s.pairs.push_back({param, types.pack(Span<const Ty*>{rest.data(), uint32_t(rest.size())})});
      break;
    }
    s.pairs.push_back({param, given[i]});
  }
  size_t narrowed = 0;
  if (!valueSubstNarrowing(params, s, depth + 1, narrowed).empty())
    return takesNone();
  normalizeValueSubst(params, s, depth + 1);
  return true;
}

auto GlobalScope::Impl::namedIn(const Decl* param, const Decl* context) -> bool
{
  if (!param || param->kind != NodeKind::TemplateParamDecl)
    return false;
  const Decl* of = static_cast<const TemplateParamDecl*>(param)->of; // (none: a `for constexpr` variable)
  bool specialized = false;
  for (const Decl* d = of ? context : nullptr; d; d = d->parent)
  {
    if (d == of)
      return true;
    specialized = specialized || (d->kind == NodeKind::FunctionDecl  ? isExplicitSpecialization(static_cast<const FunctionDecl*>(d))
                                  : d->kind == NodeKind::VariableDecl ? (d->flags & DF_Specialization) && d->templateParams.empty()
                                                                      : false);
  }
  return !specialized;
}

auto GlobalScope::Impl::functionSpecializationFor(FunctionDecl* f, const Subst& args) -> FunctionDecl*
{
  std::vector<FunctionDecl*> candidates = specializationCandidates(f);
  // (one only declared, or deleted, after those with a body. Until 2026-12-23 it was passed over, and the template's own body
  // ran for its arguments, silently)
  std::stable_partition(candidates.begin(), candidates.end(), [](const FunctionDecl* spec) { return spec->body != nullptr; });
  for (FunctionDecl* spec : candidates)
    if (specializationMatches(f, spec, &args) && !specializesAnother(f, spec))
      return spec;
  return nullptr;
}

auto GlobalScope::Impl::functionSpecializationsOf(FunctionDecl* f) -> std::vector<FunctionDecl*>
{
  std::vector<FunctionDecl*> out = specializationCandidates(f);
  std::erase_if(out, [&](FunctionDecl* spec) { return !specializationMatches(f, spec, nullptr) || specializesAnother(f, spec); });
  return out;
}

auto GlobalScope::Impl::specializationCandidates(FunctionDecl* f) -> std::vector<FunctionDecl*>
{
  std::vector<FunctionDecl*> candidates;
  if (f->templateParams.empty() || f->name.empty())
    return candidates;
  uint32_t symbol = functionSymbol(f->name);
  auto consider = [&](Decl* d)
  {
    if (d && d != f && d->kind == NodeKind::FunctionDecl && isFunctionSpecialization(static_cast<FunctionDecl*>(d)) &&
        functionSymbol(static_cast<FunctionDecl*>(d)->name) == symbol && withinAudienceOf(f, d))
      candidates.push_back(static_cast<FunctionDecl*>(d));
  };
  forEachDeclarationOf(f, symbol, consider); // (in a file with private names, beyond them too)
  // `template<> void Box::put<int>(int)` (of an enumeration's member template too: until 2026-12-29 every call ran the template
  // itself, silently. Spec kpp/specialization_of_an_enumerations_member_template_is_run)
  if (f->parent && (f->parent->kind == NodeKind::ClassDecl || f->parent->kind == NodeKind::EnumDecl) && f->parent->ownScope)
    for (FunctionDecl* m : f->parent->ownScope->outOfLineMembers)
      consider(m);
  return candidates;
}

auto GlobalScope::Impl::specializationRun(FunctionDecl* f, const Subst& subst, const Subst* classSubst) -> FunctionDecl*
{
  if (!f->templateParams.empty())
  {
    // (a member template's with its class's: until 2026-12-22 a call of one had the template's type, so that `auto x =
    // box.pair(1);` of `template<> template<> auto Box<i32>::pair(i32)` read another type than it returned, silently)
    Subst all = subst;
    if (classSubst)
      for (const Subst::Pair& pair : classSubst->pairs)
        if (!all.find(pair.param))
          all.pairs.push_back(pair);
    return functionSpecializationFor(f, all);
  }
  const Subst* forClass = classSubst ? classSubst : &subst;
  Decl* cls = forClass->empty() ? nullptr : owningClassOf(f);
  if (!cls || cls->kind != NodeKind::ClassDecl || effectiveParams(cls).empty())
    return nullptr;
  TemplateArgs classArgs;
  for (const Subst::Pair& pair : forClass->pairs)
    classArgs.pairs.push_back({pair.param, pair.type});
  Decl* d = outer->definitionOf(f, classArgs);
  return d && d != f && d->kind == NodeKind::FunctionDecl && isMemberSpecialization(static_cast<FunctionDecl*>(d)) ? static_cast<FunctionDecl*>(d) : nullptr;
}

auto GlobalScope::Impl::deletedFor(FunctionDecl* f, const Subst& args) -> bool
{
  const FunctionDecl* spec = f->templateParams.empty() ? nullptr : functionSpecializationFor(f, args);
  return ((spec ? spec : f)->flags & DF_Delete) != 0;
}

auto GlobalScope::Impl::argumentKindFits(const Ty* t, const TemplateParamDecl* p, bool* more) -> bool
{
  if (!t || !t->isKnown())
    return !t || !t->isRefused();
  if (t->kind == TyKind::Pack)
  {
    for (const Ty* e : t->args)
      if (!argumentKindFits(e, p, more))
        return false;
    return true;
  }
  if (!p->innerParams.empty())
  {
    // Until 2026-12-24 anything was taken: `Helper<Num>` with a `template<typename, i32> Num` for a `template<typename,
    // typename>`, `nothing<i32>()`, and an overload for the one kind of template took the objects of the other's, silently.
    if (t->kind == TyKind::DependentMember)
      return !t->isAppliedMember(); // (`T::template Inner`: an instance knows; `T::template Inner<U>` is a type)
    if (t->kind == TyKind::Param)
      return t->args.empty() && t->decl && !static_cast<TemplateParamDecl*>(t->decl)->innerParams.empty() && templateFits(p->innerParams, t->decl, more);
    // (a template's arguments are those of the class templates around it, templateNamed)
    return (t->kind == TyKind::Class || t->kind == TyKind::Enum) && t->decl && !t->decl->templateParams.empty() &&
           (t->kind == TyKind::Enum ? t->args.empty() : t->decl->kind == NodeKind::UsingAliasDecl || isTemplateItself(t)) && templateFits(p->innerParams, t->decl, more);
  }
  bool constantParam = t->kind == TyKind::Param && t->decl && !static_cast<TemplateParamDecl*>(t->decl)->isType;
  if (p->isType)
    return (t->kind != TyKind::Value && !constantParam && !t->isMemberTemplate()) || !kindTold(p);
  return t->kind == TyKind::Value || constantParam || (t->kind == TyKind::DependentMember && !t->isMemberTemplate()); // `T::value` may be either
}

auto GlobalScope::Impl::templateFits(Span<Decl*> asked, Decl* d, bool* more) -> bool
{
  const Span<Decl*> own = d->kind == NodeKind::TemplateParamDecl ? static_cast<TemplateParamDecl*>(d)->innerParams : d->templateParams;
  auto at = [&](size_t i) { return static_cast<TemplateParamDecl*>(own[i]); };
  size_t i = 0;
  for (Decl* a : asked)
  {
    auto* p = static_cast<TemplateParamDecl*>(a);
    for (; p->isPack && i < own.size(); ++i)
      if (!templateParameterFits(p, at(i), more))
        return false;
    if (i >= own.size())
    {
      if (more && !p->isPack)
        *more = true;
      return true;
    }
    if (!templateParameterFits(p, at(i), more))
      return false;
    if (!at(i)->isPack)
      ++i;
  }
  for (; i < own.size(); ++i)
    if (!at(i)->isPack && !at(i)->defaultArg && !templateDefaultHolder(d, i))
      return false;
  return true;
}

auto GlobalScope::Impl::templateParameterFits(TemplateParamDecl* asked, TemplateParamDecl* own, bool* more) -> bool
{
  if (asked->isType != own->isType || asked->innerParams.empty() != own->innerParams.empty())
    return false;
  if (!asked->innerParams.empty())
    return templateFits(own->innerParams, asked, more); // (own is given what asked is given)
  if (asked->isType)
    return true;
  // Two constants: a value of the one's type is given to the other, any integer for any, no scoped enumerator for one.
  const Ty* from = constantParamType(asked, nullptr, nullptr, 0);
  const Ty* to = constantParamType(own, nullptr, nullptr, 0);
  for (const Ty* t : {from, to})
    if (!t || !t->isKnown() || types.isDependent(t) || mentionsUnknown(t) || types.unqualified(t)->kind == TyKind::Auto || isUndeducedClassTemplate(types.unqualified(t)))
      return true;
  from = types.unqualified(from);
  to = types.unqualified(to);
  return from == to || pointerArgumentFits(from, to) || conversionRank(from, to, 0, false) != NotViable;
}

auto GlobalScope::Impl::specializationMatches(FunctionDecl* f, FunctionDecl* spec, const Subst* args, Subst* found) -> bool
{
  if (!sameObjects(f, spec))
    return false; // (`template<> int Box::get<int>() const` and a `get` that is not const: another function's)
  TokenScope tokenScope(spec->file ? spec->file->tokens : nullptr, spec->file ? spec->file->text : std::string_view());
  Subst written;
  // The instance of f's class: until 2026-12-22 none was asked for, so that every other instance's calls ran the
  // specialization too (`template<> template<> int Box<int>::put<float>(float)`, a Box<double>'s put), silently.
  Decl* cls = spec->name.parts.size() > 1 ? owningClassOf(f) : nullptr;
  if (cls && !effectiveParams(cls).empty())
  {
    written = substFor(specializedClassOf(spec));
    for (Decl* p : effectiveParams(cls))
      if (const Ty* t = written.find(p); !t || (args && args->find(p) && args->find(p) != t))
        return false;
  }
  // One written in the class template is each instance's, for that one's arguments: `template<> i32 value<i32(sizeof(T))>()`.
  // (Until 2026-12-28 T had none here, and such a specialization was never taken, silently.)
  if (!cls && args)
    for (Decl* p : classParamsOf(f))
      if (const Ty* t = args->find(p))
        written.pairs.push_back({p, t});
  const Subst instance = written;
  const Subst* of = instance.empty() ? nullptr : &instance;
  const Ty* primary = declaredTypeOf(f, of, 0);
  const Ty* st = declaredTypeOf(spec, of, 0);
  if (!primary || primary->kind != TyKind::Function || !st || st->kind != TyKind::Function)
    return false;
  // The arguments its name writes, one for each parameter, a pack's the rest: more of them than f has parameters, or one of
  // another kind than f's, and it is another template's. Until 2026-12-22 the further ones were passed over and a pack took one,
  // so that `template<> int put<int, float>(int)` ran for the calls of a `template<class T> int put(T)` beside its own, and the
  // one of a template with a pack never, both silently.
  LocalStack ofSpecialization(spec);
  TypeContext ctx = contextOf(spec, ofSpecialization, of);
  if (auto it = nameWrittenIn.find(spec); it != nameWrittenIn.end())
    ctx.scope = it->second;
  const size_t own = f->templateParams.size();
  size_t at = 0;
  std::vector<const Ty*> rest;
  for (Node* argument : spec->name.last().templateArgs)
  {
    if (at == own)
      return false;
    auto* param = static_cast<TemplateParamDecl*>(f->templateParams[at]);
    const Ty* t = templateArgument(argument, param, ctx, 0, &written);
    if (!argumentKindFits(t, param) || (argument->kind == NodeKind::BraceInitExpr && argumentForms(argument, t, param, &written, ctx, 0) == Formed::No))
      return false; // (`template<> i32 small<{301}>()` of an i8 member)
    if (param->isPack)
      rest.push_back(t);
    else
    {
      written.pairs.push_back({param, t});
      ++at;
    }
  }
  if (!rest.empty())
    written.pairs.push_back({f->templateParams[at], types.pack(Span<const Ty*>{rest.data(), uint32_t(rest.size())})});
  if (size_t narrowed = 0; !valueSubstNarrowing(f->templateParams, written, 0, narrowed).empty())
    return false;
  normalizeValueSubst(f->templateParams, written, 0);
  auto differs = [&](Decl* p)
  {
    const Ty* t = args ? written.find(p) : nullptr;
    // (written in the class template, in terms of its parameters: `template<> void put<T>(T)`)
    return t && (types.isDependent(t) ? substitute(t, *args) : t) != args->find(p);
  };
  for (size_t i = 0; i < at; ++i)
    if (differs(f->templateParams[i]))
      return false;
  if (!deduceFromType(f, st, written, 0) || !fillDefaultTemplateArgs(f, written))
    return false;
  for (Decl* p : f->templateParams)
    if (!written.find(p) || differs(p))
      return false;
  if (!args && constrained(f) && !constraintsHold(f, written))
    return false; // (a call's arguments met them)
  if (found)
    *found = written;
  const Ty* expected = declaredTypeOf(f, &written, 0);
  if (expected == st)
    return true;
  // A constant that a parameter's type computes from the arguments, which the type without them does not hold: Eigen's
  // `template<typename Packet> Packet pblend(const Selector<unpacket_traits<Packet>::size>&, const Packet&, const Packet&)`
  // and `template<> Packet4f pblend(const Selector<4>&, const Packet4f&, const Packet4f&)`. The type as the template writes
  // it, under them. (Until 2026-12-22 "no function template pblend of its scope has its type".)
  if (declaredTypeOf(f, &written, 0) == st)
    return true;
  // A placeholder return type (`template<> auto* getSpec<A>(i32)` of `template<typename T> auto* getSpec(i32)`, OpenTTD's
  // newgrf_act3.cpp): the specialization writes the primary's placeholder ([dcl.spec.auto] 13), and the type kept for it
  // is the signature its body deduced (the walk caches that for callers): its parameters decide, and its return type as
  // written. Until 2026-12-01 the deduced `A*(int32)` met `auto*(int32)`, so no call found the specialization ("getSpec
  // is used, but no definition of it was found").
  Type* writtenReturn = spec->trailingReturn ? spec->trailingReturn : spec->returnType;
  if (!expected || expected->kind != TyKind::Function || !containsAuto(expected->inner) || !writtenReturn || !astMentionsAuto(writtenReturn) ||
      expected->variadic != st->variadic || expected->args.size() != st->args.size())
    return false;
  for (size_t i = 0; i < st->args.size(); ++i)
    if (expected->args[i] != st->args[i])
      return false;
  return convertType(writtenReturn, ctx, 0) == expected->inner;
}

auto GlobalScope::Impl::ofOneInstance(const Decl* d, const QualifiedName& qualifier, const Scope* cls) -> bool
{
  if (!cls || cls->kind != ScopeKind::Class || !cls->owner || effectiveParams(cls->owner).empty())
    return false;
  Subst own;
  for (Decl* p : d->templateParams)
    own.pairs.push_back({p, types.param(p)});
  bool written = false;
  for (const NamePart& part : qualifier.parts)
    for (Node* a : part.templateArgs)
    {
      if (mentionsBound(a, own))
        return false;
      written = true;
    }
  return written;
}

auto GlobalScope::Impl::specializesAnother(FunctionDecl* f, FunctionDecl* spec) -> bool
{
  // Until 2026-12-22 it was each one's: `size<int*>(p)`, a call of the `size(T)` that it names no pointer for, ran the
  // specialization of `size(T*)`, silently.
  const size_t count = spec->params.size();
  bool another = false;
  forEachOverloadOf(f, [&](Decl* d)
  {
    auto* g = d && d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d) : nullptr;
    if (another || !g || g == f || g->templateParams.empty() || (g->flags & DF_Specialization) || !specializationMatches(g, spec, nullptr) || sameFunction(g, f))
      return;
    another = moreSpecialized(g, f, count, nullptr, nullptr) || (!moreSpecialized(f, g, count, nullptr, nullptr) && moreConstrained(g, f, nullptr, nullptr));
  });
  return another;
}

auto GlobalScope::Impl::specializedMember(FunctionDecl* spec, bool& untold) -> FunctionDecl*
{
  untold = false;
  Decl* cls = owningClassOf(spec);
  if (!cls || (cls->kind != NodeKind::ClassDecl && cls->kind != NodeKind::EnumDecl))
    return nullptr;
  TokenScope tokenScope(spec->file ? spec->file->tokens : nullptr, spec->file ? spec->file->text : std::string_view());
  const Ty* written = effectiveParams(cls).empty() ? nullptr : specializedClassOf(spec);
  const Subst args = written ? substFor(written) : Subst{};
  const Subst* of = args.empty() ? nullptr : &args;
  const Ty* type = declaredTypeOf(spec, of, 0);
  if (!type || type->kind != TyKind::Function || mentionsUnknown(type))
    return nullptr; // (said where the type is)
  const bool ofTemplate = isFunctionSpecialization(spec);
  const uint32_t special = DF_Constructor | DF_Destructor | DF_Conversion;
  bool matched = false;
  for (Decl* m : cls->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(cls)->members : static_cast<EnumDecl*>(cls)->members)
  {
    auto* f = m->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(m) : nullptr;
    if (!f || f == spec || (f->flags & special) != (spec->flags & special) || f->templateParams.empty() == ofTemplate ||
        (!(f->flags & special) && functionSymbol(f->name) != functionSymbol(spec->name)))
      continue;
    if (!(ofTemplate ? specializationMatches(f, spec, nullptr) : sameObjects(f, spec) && (declaredTypeOf(f, of, 0) == type || declaredTypeOf(f, of, 0) == declaredTypeOf(spec, nullptr, 0))))
      continue;
    if (!ofTemplate || !specializesAnother(f, spec))
      return f;
    matched = true;
  }
  untold = !matched;
  return nullptr;
}

auto GlobalScope::Impl::declaredInItsClass(FunctionDecl* f) -> bool
{
  if (declarationOfDefinition(f))
    return true;
  Decl* cls = owningClassOf(f);
  if (!cls || (cls->kind != NodeKind::ClassDecl && cls->kind != NodeKind::EnumDecl))
    return true;
  // Constructors, destructors and conversions are no entries of the class's scope: its members.
  // (Not a read of the member list: a special member that another definition outside the class defines is asked about here
  // alone, and an edit of one defined outside its class, or only declared in it, is never built from the kept program:
  // BodyGraft's plainSpecialMember.)
  const uint32_t special = f->flags & (DF_Constructor | DF_Destructor | DF_Conversion);
  const Span<Decl*> members = cls->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(cls)->members : static_cast<EnumDecl*>(cls)->members;
  return special && std::any_of(members.begin(), members.end(), [&](Decl* m)
  {
    if (m->kind != NodeKind::FunctionDecl || m == f || (m->flags & (DF_Constructor | DF_Destructor | DF_Conversion)) != special)
      return false;
    auto* declaration = static_cast<FunctionDecl*>(m);
    return !declaration->body && ((special & DF_Destructor) || typeAs(f, declaration) == matchedType(declaration)) && definesDeclaration(f, declaration, cls);
  });
}

auto GlobalScope::Impl::specializedTemplateOf(FunctionDecl* spec) -> FunctionDecl*
{
  if (spec->name.parts.size() != 1)
    return nullptr;
  uint32_t symbol = functionSymbol(spec->name);
  if (symbol == UINT32_MAX)
    return nullptr;
  FunctionDecl* found = nullptr;
  forEachDeclarationOf(spec, symbol, [&](Decl* d)
  {
    auto* f = d && d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d) : nullptr;
    if (!found && f && f != spec && !f->templateParams.empty() && !(f->flags & DF_Specialization) && specializationMatches(f, spec, nullptr))
      found = f;
  });
  return found;
}

auto GlobalScope::Impl::typeAs(FunctionDecl* candidate, FunctionDecl* f) -> const Ty*
{
  const Ty* t = declaredTypeOf(candidate, nullptr, 0);
  if (candidate == f)
    return t;
  // The definition names the class's parameters first (`template<typename T, int N> void
  // Ring<T, N>::push(...)`), then the member's own; the declaration inside the class has only
  // its own, the class's being in scope.
  Span<Decl*> classParams; // a nested class's are the enclosing template's (`Outer<K, V>::Inner::load`)
  if (f->parent && (f->parent->kind == NodeKind::ClassDecl || f->parent->kind == NodeKind::EnumDecl))
    classParams = effectiveParams(f->parent);
  if (candidate->templateParams.size() != classParams.size() + f->templateParams.size())
    return t;
  Subst s;
  for (size_t i = 0; i < classParams.size(); ++i)
    s.pairs.push_back({candidate->templateParams[i], types.param(classParams[i])});
  for (size_t i = 0; i < f->templateParams.size(); ++i)
    s.pairs.push_back({candidate->templateParams[classParams.size() + i], types.param(f->templateParams[i])});
  return s.pairs.empty() ? t : settledType(substitute(t, s));
}

auto GlobalScope::Impl::templatesBeside(FunctionDecl* f) -> std::vector<FunctionDecl*>
{
  std::vector<FunctionDecl*> out;
  if (f->templateParams.empty() || f->name.empty())
    return out;
  forEachOverloadOf(f, [&](Decl* d)
  {
    auto* g = d && d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d) : nullptr;
    if (g && g != f && !g->templateParams.empty() && !(g->flags & DF_Specialization))
      out.push_back(g);
  });
  return out;
}

auto GlobalScope::Impl::mayCoincide(const Ty* a, const Ty* b, Subst& bound, int depth) -> bool
{
  if (a == b || depth > 32)
    return true;
  if (!a || !b)
    return false;
  auto undecided = [](const Ty* t) { return !t->isKnown() || t->kind == TyKind::DependentMember || t->kind == TyKind::Auto; };
  auto isParameter = [](const Ty* t) { return t && t->kind == TyKind::Param && t->args.empty(); };
  if (undecided(a) || undecided(b))
    return true;
  if (!isParameter(a))
    std::swap(a, b);
  if (isParameter(a))
  {
    const Ty* parameter = types.unqualified(a);
    if (types.unqualified(types.stripRef(b)) == parameter)
      return true; // (`T` beside `const T` or `T&`)
    if (const Ty* t = bound.find(a->decl))
      return mayCoincide(types.qualified(t, a->isConst, a->isVolatile), b, bound, depth + 1);
    if (Decl* own[1] = {a->decl}; namesDeducedParam(b, Span<Decl*>{own, 1}, Subst{}, 0))
      return false; // (`T` beside `T*` or `Row<T>`: no argument holds itself)
    const Ty* held = b; // (`const T` is an array of const elements where T is an array)
    while (held->kind == TyKind::Array && held->inner)
      held = held->inner;
    if (((a->isConst && !held->isConst) || (a->isVolatile && !held->isVolatile)) && !held->isReference() && !isParameter(held) && !undecided(held))
      return false;
    if (a == parameter)
      bound.pairs.push_back({a->decl, b});
    return true;
  }
  if (a->kind == TyKind::Param || b->kind == TyKind::Param) // (`TT<A>`: an instance of some template, a specialized one too)
  {
    auto instance = [](const Ty* t) { return !t->args.empty() || (t->kind == TyKind::Class && t->decl && (t->decl->flags & DF_Specialization)); };
    return instance(a) && instance(b);
  }
  if (a->kind != b->kind)
  {
    // (`T&&` is `Item&` where T is that, and so is `typename Id<T>::Type&&`)
    const Ty* rvalue = a->kind == TyKind::RRef ? a : b;
    return a->isReference() && b->isReference() && rvalue->inner && (rvalue->inner->kind == TyKind::Param || undecided(rvalue->inner));
  }
  if (a->isConst != b->isConst || a->isVolatile != b->isVolatile || a->variadic != b->variadic)
    return false;
  switch (a->kind)
  {
    case TyKind::Class:
      if (a->decl != b->decl)
      {
        // `Row` in the specialization of Row for T* is the `Row<T*>` that another names, and a std::Function<T> an instance of the
        // class that they all are. (Until 2026-12-28 neither was, and two functions had one name, silently.)
        a = primaryInstance(a, 0), b = primaryInstance(b, 0);
        if (a->decl != b->decl)
          return isLibraryFunction(a->decl, false) ? isLibraryFunction(b->decl, true) : isLibraryFunction(b->decl, false) && isLibraryFunction(a->decl, true);
      }
      return mayCoincide(a->args, b->args, bound, depth + 1);
    case TyKind::Enum: return a->decl == b->decl && mayCoincide(a->args, b->args, bound, depth + 1);
    case TyKind::Pointer:
    case TyKind::LRef:
    case TyKind::RRef:
      return mayCoincide(a->inner, b->inner, bound, depth + 1);
    case TyKind::Array:
    {
      const bool counted = !a->decl && !b->decl && !a->computedBound() && !b->computedBound();
      return a->isUnboundedArray() == b->isUnboundedArray() && (!counted || a->count == b->count) && mayCoincide(a->inner, b->inner, bound, depth + 1);
    }
    case TyKind::Function:
      return mayCoincide(a->inner, b->inner, bound, depth + 1) && mayCoincide(a->args, b->args, bound, depth + 1);
    case TyKind::MemberPointer:
      return mayCoincide(a->inner, b->inner, bound, depth + 1) &&
             (a->args.empty() || b->args.empty() ? a->decl == b->decl : mayCoincide(a->args, b->args, bound, depth + 1));
    case TyKind::Pack: return mayCoincide(a->args, b->args, bound, depth + 1);
    case TyKind::Value: return sameArgument(a, b);
    default: return false;
  }
}

auto GlobalScope::Impl::mayCoincide(Span<const Ty*> a, Span<const Ty*> b, Subst& bound, int depth) -> bool
{
  for (size_t i = 0; i < a.size() || i < b.size(); ++i)
  {
    const Ty* x = i < a.size() ? a[i] : nullptr;
    const Ty* y = i < b.size() ? b[i] : nullptr;
    if ((x && x->isExpansion) || (y && y->isExpansion))
      return true; // (of any number from here on)
    if (!x || !y || !mayCoincide(x, y, bound, depth))
      return false;
  }
  return true;
}

auto GlobalScope::Impl::differAnyway(const Ty* a, const Ty* b, int depth) -> bool
{
  // (the kinds that a type keeps, whatever is bound in it)
  auto plain = [](const Ty* t)
  {
    switch (t && t->isKnown() ? t->kind : TyKind::Param)
    {
      case TyKind::Void:
      case TyKind::Bool:
      case TyKind::Char:
      case TyKind::Int:
      case TyKind::Float:
      case TyKind::Nullptr:
      case TyKind::Pointer:
      case TyKind::LRef:
      case TyKind::RRef:
      case TyKind::Enum: return true;
      // (but a specialization, which other types name as an instance of its template, and std::Function<T>: mayCoincide)
      case TyKind::Class: return t->decl && !(t->decl->flags & DF_Specialization);
      default: return false;
    }
  };
  if (a == b || depth > 32 || !plain(a) || !plain(b))
    return false;
  if (a->kind != b->kind)
    return !a->isReference() || !b->isReference();
  if (a->isConst != b->isConst || a->isVolatile != b->isVolatile)
    return true;
  switch (a->kind)
  {
    case TyKind::Class:
    case TyKind::Enum:
      return a->decl != b->decl ? !isLibraryFunction(a->decl, false) && !isLibraryFunction(b->decl, false) : differAnyway(a->args, b->args, depth + 1);
    case TyKind::Pointer:
    case TyKind::LRef:
    case TyKind::RRef: return differAnyway(a->inner, b->inner, depth + 1);
    default: return true;
  }
}

auto GlobalScope::Impl::differAnyway(Span<const Ty*> a, Span<const Ty*> b, int depth) -> bool
{
  for (size_t i = 0; i < a.size() || i < b.size(); ++i)
  {
    const Ty* x = i < a.size() ? a[i] : nullptr;
    const Ty* y = i < b.size() ? b[i] : nullptr;
    if ((x && x->isExpansion) || (y && y->isExpansion))
      return false; // (of any number from here on)
    if (!x || !y || differAnyway(x, y, depth))
      return true;
  }
  return false;
}

auto GlobalScope::Impl::signaturesMayCoincide(FunctionDecl* f, FunctionDecl* g) -> bool
{
  auto qualifiers = [](const FunctionDecl* x) { return x->flags & DF_Static ? 0 : x->flags & (DF_Const | DF_Volatile); };
  auto refQualifier = [](const FunctionDecl* x) { return x->flags & DF_Static ? FunctionDecl::RefQualifier::None : FunctionDecl::RefQualifier(x->refQualifier); };
  if (qualifiers(f) != qualifiers(g) || refQualifier(f) != refQualifier(g))
    return false;
  auto parameter = [](Decl* p) { return static_cast<TemplateParamDecl*>(p); };
  auto fixed = [&](FunctionDecl* x) // (its parameters before the first pack)
  { return size_t(std::find_if(x->templateParams.begin(), x->templateParams.end(), [&](Decl* p) { return parameter(p)->isPack; }) - x->templateParams.begin()); };
  size_t ofF = fixed(f), ofG = fixed(g);
  const bool packF = ofF < f->templateParams.size(), packG = ofG < g->templateParams.size();
  if ((packF && ofF + 1 < f->templateParams.size()) || (packG && ofG + 1 < g->templateParams.size()))
    return true; // (a pack before another parameter: which of the arguments are its own, only a call tells)
  // (Until 2026-12-28 the types of g were made anew in f's parameters for every two of a name: 400 templates of one name, each used
  // once, took the code generator 0.7 s of 0.9.)
  if (const Ty *a = declaredTypeOf(f, nullptr, 0), *b = declaredTypeOf(g, nullptr, 0);
      a && b && a->kind == TyKind::Function && b->kind == TyKind::Function && differAnyway(a->args, b->args, 0))
    return false;
  // g's parameters are told by f's: a pack of g's stands for all that f has from its place on.
  if (packF && (!packG || ofF < ofG))
    std::swap(f, g), std::swap(ofF, ofG);
  const bool pack = ofG < g->templateParams.size();
  if (pack ? ofG > ofF : ofG != ofF)
    return false;
  Subst s;
  for (size_t i = 0; i < ofG; ++i)
  {
    if (parameter(g->templateParams[i])->isType != parameter(f->templateParams[i])->isType ||
        parameter(g->templateParams[i])->innerParams.empty() != parameter(f->templateParams[i])->innerParams.empty())
      return false;
    s.pairs.push_back({g->templateParams[i], types.param(f->templateParams[i])});
  }
  if (pack)
  {
    std::vector<const Ty*> rest;
    for (size_t i = ofG; i < f->templateParams.size(); ++i)
      rest.push_back(types.param(f->templateParams[i]));
    if (rest.empty())
      return false; // (an empty pack is an argument in a name: `<int32, >`, no `<int32>`)
    s.pairs.push_back({g->templateParams[ofG], rest.size() == 1 && rest[0]->isExpansion
                                                 ? rest[0]
                                                 : types.pack(Span<const Ty*>{rest.data(), uint32_t(rest.size())})});
  }
  const Ty* a = declaredTypeOf(f, nullptr, 0);
  const Ty* b = substitute(declaredTypeOf(g, nullptr, 0), s);
  if (!a || !b || a->kind != TyKind::Function || b->kind != TyKind::Function || a->variadic != b->variadic)
    return false;
  if (a->inner == b->inner && std::equal(a->args.begin(), a->args.end(), b->args.begin(), b->args.end()))
    return false;
  Subst bound;
  return (!(f->flags & DF_Conversion) || mayCoincide(a->inner, b->inner, bound)) && mayCoincide(a->args, b->args, bound, 0);
}

auto GlobalScope::Impl::signatureMark(FunctionDecl* f) -> uint64_t
{
  const std::vector<FunctionDecl*> beside = templatesBeside(f);
  if (std::none_of(beside.begin(), beside.end(), [&](FunctionDecl* g) { return signaturesMayCoincide(f, g); }))
    return 0;
  const ParameterPlaces places(f->templateParams);
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : types.toString(declaredTypeOf(f, nullptr, 0), &symbols, true))
    h = (h ^ c) * 1099511628211ull;
  return h ? h : 1;
}

auto GlobalScope::Impl::settledType(const Ty* t) -> const Ty*
{
  Subst entering; // (of no parameter: what substitute does with the names of member types)
  entering.pairs.push_back({nullptr, nullptr});
  // A step enters the names that t writes, `QR<M>::Sequence` or `PlainDiagonal<M>::type`, and gives what they name as that is
  // written, whose arguments may name such types in turn: until nothing changes. (Until 2026-12-22 one step, on each side:
  // `typename QR<M>::Sequence QR<M>::q() const`, a typedef of `Seq<M, typename PlainDiagonal<M>::type>`, had that one's
  // argument unentered where the declaration's was entered, and matched no declaration in QR.)
  for (int step = 0; step < 8; ++step)
  {
    const Ty* next = substitute(t, entering);
    if (next == t)
      break;
    t = next;
  }
  return t;
}

auto GlobalScope::Impl::matchedType(FunctionDecl* f) -> const Ty*
{
  const Ty* t = declaredTypeOf(f, nullptr, 0);
  const bool ofClass = f->parent && (f->parent->kind == NodeKind::ClassDecl || f->parent->kind == NodeKind::EnumDecl);
  return f->templateParams.empty() && !(ofClass && !effectiveParams(f->parent).empty()) ? t : settledType(t);
}

auto GlobalScope::Impl::namesMemberOfGiven(const Ty* t, const Subst& given, int depth) -> bool
{
  if (!t || depth > maxNestedLevels)
    return false;
  if (t->kind == TyKind::DependentMember)
  {
    // (the member of a member, `typename T::template With<U>::In`, deduces nothing, whatever With is)
    if (!t->isAppliedMember() && !t->isMemberTemplate())
      return false;
    const Ty* of = substitute(t->inner, given);
    return of && !types.isDependent(of);
  }
  return namesMemberOfGiven(t->inner, given, depth + 1) ||
         std::any_of(t->args.begin(), t->args.end(), [&](const Ty* a) { return namesMemberOfGiven(a, given, depth + 1); });
}

auto GlobalScope::Impl::patternsUnder(const Subst& given, Span<Decl*> own, Span<const Ty*> patterns, std::vector<const Ty*>& made) -> Span<const Ty*>
{
  if (given.pairs.empty() || std::none_of(patterns.begin(), patterns.end(), [&](const Ty* p) { return namesMemberOfGiven(p, given); }))
    return patterns;
  // (a pack of its own has the elements that are given at least: the arguments may give it more)
  Subst whole;
  for (const Subst::Pair& q : given.pairs)
    if (!q.param || !static_cast<TemplateParamDecl*>(q.param)->isPack || std::find(own.begin(), own.end(), q.param) == own.end())
      whole.pairs.push_back(q);
  for (const Ty* p : patterns)
    made.push_back(namesMemberOfGiven(p, given) ? substitute(p, whole) : p);
  return Span<const Ty*>{made.data(), uint32_t(made.size())};
}

auto GlobalScope::Impl::deduceCall(FunctionDecl* f, const Ty* fnTy, const std::vector<const Ty*>& argTypes, Subst& out) -> void
{
  std::vector<const Ty*> made;
  if (fnTy && fnTy->kind == TyKind::Function)
    deduceParams(f->templateParams, calledParams(f), patternsUnder(out, f->templateParams, fnTy->args, made), argTypes, out);
}

auto GlobalScope::Impl::deducesCall(FunctionDecl* f, const Ty* fnTy, const std::vector<const Ty*>& argTypes, Subst& out, DeductionFailure* failure) -> bool
{
  return !fnTy || fnTy->kind != TyKind::Function || deducesCall(f->templateParams, calledParams(f), fnTy->args, argTypes, out, failure);
}

auto GlobalScope::Impl::deducesCall(Span<Decl*> own, Span<Decl*> params, Span<const Ty*> patterns, const std::vector<const Ty*>& argTypes, Subst& out,
                                    DeductionFailure* failure) -> bool
{
  std::vector<const Ty*> made;
  patterns = patternsUnder(out, own, patterns, made);
  return argumentFormsFit(own, params, patterns, argTypes, out, failure) && deduceParams(own, params, patterns, argTypes, out, failure);
}

auto GlobalScope::Impl::deduceFromType(FunctionDecl* f, const Ty* t, Subst& out, int depth) -> bool
{
  // (its type in its own parameters: in the code of an instance of f, f's name is any instance's)
  Subst around;
  for (const Subst::Pair& q : out.pairs)
    if (std::find(f->templateParams.begin(), f->templateParams.end(), q.param) == f->templateParams.end())
      around.pairs.push_back(q);
  const Ty* type = declaredTypeOf(f, around.empty() ? nullptr : &around, depth);
  return type && type->kind == TyKind::Function && t && t->kind == TyKind::Function &&
         deduceSignature(f->templateParams, asPattern(type->inner), type->args, t, true, out, depth);
}

auto GlobalScope::Impl::deduceSignature(Span<Decl*> own, const Ty* result, Span<const Ty*> params, const Ty* t, bool ofFunction, Subst& out, int depth)
  -> bool
{
  std::vector<const Ty*> made, madeResult;
  params = patternsUnder(out, own, params, made);
  result = patternsUnder(out, own, Span<const Ty*>{&result, 1}, madeResult)[0];
  Subst deduced = out;
  std::vector<const Ty*> patterns;
  std::vector<Subst::Pair> given; // (a pack's first elements, from explicit arguments: the type has the others, [temp.arg.explicit] 9)
  for (size_t i = 0; i < params.size(); ++i)
  {
    const Ty* p = types.unqualified(params[i]);
    const Ty* forwarded = ofFunction && p->kind == TyKind::RRef && p->inner->kind == TyKind::Param && p->inner->args.empty() && !p->inner->isConst &&
                          !p->inner->isVolatile ? p->inner : nullptr;
    std::vector<Decl*> packs;
    packParamsIn(p, packs);
    if (packs.empty())
    {
      const size_t at = patterns.size();
      patterns.push_back(forwarded && at < t->args.size() && t->args[at]->kind == TyKind::LRef ? forwarded : p);
      continue;
    }
    if (i + 1 < params.size())
    {
      // A pack before other parameters is not deduced ([temp.deduct.type] 5.7): empty but for explicit arguments.
      for (Decl* pack : packs)
        if (!deduced.find(pack))
          deduced.pairs.push_back({pack, types.pack({})});
      spliceIfPack(substitute(types.expansion(p), deduced, depth), patterns);
      continue;
    }
    Subst others;
    for (const Subst::Pair& q : deduced.pairs)
      if (std::find(packs.begin(), packs.end(), q.param) != packs.end())
        given.push_back(q);
      else
        others.pairs.push_back(q);
    deduced.pairs = others.pairs;
    if (forwarded)
    {
      std::vector<const Ty*> elements;
      for (size_t k = patterns.size(); k < t->args.size(); ++k)
        elements.push_back(t->args[k]->kind == TyKind::RRef ? t->args[k]->inner : t->args[k]);
      deduced.pairs.push_back({forwarded->decl, types.pack(Span<const Ty*>{elements.data(), uint32_t(elements.size())})});
    }
    patterns.push_back(types.expansion(p));
  }
  // (a placeholder is what the body says, no part of the deduction: [temp.deduct.funcaddr] 2)
  const bool placeholder = !result || !result->isKnown() || containsAuto(result);
  const Ty* pattern = types.function(placeholder ? t->inner : result, Span<const Ty*>{patterns.data(), uint32_t(patterns.size())}, false);
  const Ty* target = types.function(t->inner, t->args, false);
  if (!patternFits(pattern, target, true, depth))
    return false;
  deduceAlone(pattern, target, deduced, depth);
  // Each part of the two is one type, those that deduce nothing aside: `i64 f(T*, T)` is no `i64(const i32*, i32)`, whose first
  // parameter makes T a const i32 and whose second an i32.
  if (deduced.failed || std::any_of(own.begin(), own.end(), [&](Decl* pack) { return openElement(pack, deduced.find(pack)); }) ||
      !sameWhereDeduced(pattern, substitute(pattern, deduced, depth), target))
    return false;
  for (const Subst::Pair& q : given)
    if (const Ty* all = deduced.find(q.param); !all)
      deduced.pairs.push_back(q);
    else if (q.type->kind == TyKind::Pack && (all->kind != TyKind::Pack || all->args.size() < q.type->args.size() ||
                                              !std::equal(q.type->args.begin(), q.type->args.end(), all->args.begin())))
      return false;
  out = std::move(deduced);
  return true;
}

auto GlobalScope::Impl::mergeDeduction(Span<Decl*> own, const Subst& given, const Subst& one, Subst& out) -> const Subst::Pair*
{
  const Subst::Pair* other = nullptr;
  for (size_t k = 0; k < one.pairs.size(); ++k)
  {
    const Subst::Pair& q = one.pairs[k];
    const bool extended = k < given.pairs.size(); // (a pack, of which explicit arguments gave the first elements: bindPack)
    if (extended && q.type == given.pairs[k].type)
      continue;
    const Subst::Pair* had = out.pairOf(q.param);
    const bool partly = had && (openElement(q.param, had->type) || openElement(q.param, q.type));
    if (!had)
      out.pairs.push_back(q);
    else if (const Ty* both = partly ? joinedElements(q.param, had->type, q.type, extended && had->type == given.pairs[k].type) : nullptr)
      out.pairs[size_t(had - out.pairs.begin())].type = both;
    else if (partly)
      other = other ? other : &q;
    else if (extended && had->type == given.pairs[k].type)
      out.pairs[size_t(had - out.pairs.begin())].type = q.type;
    else if (!other && std::find(own.begin(), own.end(), q.param) != own.end() && !types.isDependent(had->type) && !types.isDependent(q.type) &&
             !sameDeduction(q.param, had->type, q.type))
      other = &q;
  }
  return other;
}

// Whether param is one of template d's own parameters.
static bool ownsParam(const Decl* d, const Decl* param)
{
  return std::find(d->templateParams.begin(), d->templateParams.end(), param) != d->templateParams.end();
}

auto GlobalScope::Impl::deduceParams(Span<Decl*> own, Span<Decl*> params, Span<const Ty*> patterns, const std::vector<const Ty*>& argTypes, Subst& out,
                                     DeductionFailure* failure) -> bool
{
  const Subst given = out;
  bool deduced = true;
  bool open = false; // (an argument waits for what the others give: Subst::open)
  // The message of the first failure.
  std::vector<std::pair<const Decl*, std::string>> sources; // (which arguments a parameter is deduced from)
  auto fail = [&](std::string why, bool conflict)
  {
    if (failure->why.empty())
      *failure = {std::move(why), conflict};
  };
  auto text = [&](const Ty* t) { return t->kind == TyKind::Pack ? "(" + types.toString(t, &symbols) + ")" : types.toString(t, &symbols); };
  // What one parameter deduced by itself, made from given, from count arguments from the one at first on.
  auto merge = [&](const Subst& one, size_t first, size_t count)
  {
    const Subst::Pair* other = mergeDeduction(own, given, one, out);
    if (failure)
    {
      const std::string from = count == 0   ? "no argument"
                               : count == 1 ? "argument " + std::to_string(first + 1)
                                            : "arguments " + std::to_string(first + 1) + " to " + std::to_string(first + count);
      auto sourceOf = [&](const Decl* param) { return std::find_if(sources.begin(), sources.end(), [&](const auto& s) { return s.first == param; }); };
      if (other)
      {
        const uint32_t name = static_cast<TemplateParamDecl*>(other->param)->name;
        fail((name == UINT32_MAX ? std::string("a template parameter") : std::string(symbols.name(name))) + " deduced as " + text(out.find(other->param)) +
               " from " + (sourceOf(other->param) == sources.end() ? std::string("another") : sourceOf(other->param)->second) + " and as " + text(other->type) +
               " from " + from, true);
      }
      for (size_t k = 0; k < out.pairs.size(); ++k)
        if ((k >= given.pairs.size() || out.pairs[k].type != given.pairs[k].type) && sourceOf(out.pairs[k].param) == sources.end())
          sources.push_back({out.pairs[k].param, from});
    }
    deduced = deduced && !other;
  };
  // pattern deduces nothing from the argument at: an error where that one's type is known and a template argument is asked for.
  auto refuse = [&](const Ty* pattern, size_t at)
  {
    const Ty* a = argTypes[at];
    if (!a || !a->isKnown() || types.isDependent(a) || mentionsUnknown(a) || !namesDeducedParam(pattern, own, given, given.pairs.size()))
      return;
    if (failure)
      fail(noDeductionText(pattern, a, at), a->isBraceList()); // (a list's values, which deduce two types)
    deduced = false;
  };
  auto deduceFrom = [&](const Ty* pattern, size_t at)
  {
    Subst one = given;
    one.failed = false;
    deduce(pattern, argTypes[at], one);
    open = open || one.open;
    if (one.failed)
      refuse(pattern, at);
    merge(one, at, 1);
  };
  size_t i = 0; // params[p]'s pattern
  size_t a = 0; // and its argument: past a pack before other parameters, after the elements it was given
  for (size_t p = 0; p < params.size() && i < patterns.size(); ++p)
  {
    auto* pd = static_cast<ParamDecl*>(params[p]);
    const Ty* pattern = patterns[i];
    if (!pd->isPack)
    {
      if (a < argTypes.size())
        deduceFrom(pattern, a);
      ++i;
      ++a;
      continue;
    }
    const std::vector<Decl*> packs = packsDeducedIn(pattern, given, 0);
    const std::optional<size_t> ofClass = parametersOfPack(pd, &given);
    const bool enclosing = ofClass || packs.empty() || expandsEnclosingPack(pd);
    // (`template<typename... As> f(As..., Ts...)` of a class whose Ts are none: As is the last)
    if (p + 1 < params.size() && (enclosing || i + 1 < patterns.size()))
    {
      // A pack before other parameters is a non-deduced context ([temp.deduct.type] 5.7): it has the elements the explicit
      // arguments give it, else none ([temp.arg.explicit] 4), and the parameters after it take the arguments after those.
      // Until 2026-11-30 it took every argument left and those parameters none: `g(1, 2)` of `template<typename... A>
      // usize g(A... a, i32 x)` called g(i32, i32, i32), whose third argument nobody passed (a silent wrong answer, where
      // clang and g++ find no g to call).
      if (enclosing)
      {
        // The enclosing class template's pack, which the function's type has expanded (`pairs(A... a, B... b)` of
        // `Outer<i32, i32>`): its elements are patterns of their own, as many as the type has more than the declaration.
        // An empty one has none, and the pattern here is the next parameter's: `TSRef<T>::New(a, b)` of uLang's
        // `static TSPtrG New(AllocatorArgsType&&... AllocatorArgs, CtorArgsType&&... CtorArgs)`, TSRef<T> giving no
        // allocator arguments, took CtorArgs's pattern for this pack's and left CtorArgs empty (until 2026-12-02 "a call
        // that did not resolve yet", spec templates/enclosing_pack_empty_before_a_deduced_pack).
        size_t width = ofClass ? *ofClass : patterns.size() + 1 - std::min(params.size(), patterns.size() + 1);
        // (`Both<Ts, Us>..., i32` with Us the function's own is a pack before other parameters still: nothing deduces Us)
        for (size_t k = 0; k < width && i < patterns.size(); ++k, ++i, ++a)
          if (a < argTypes.size() && !elementIn(patterns[i]))
            deduceFrom(patterns[i], a);
        continue;
      }
      size_t elements = 0;
      Decl* owner = pd->parent; // (the function, or a generic lambda's closure: its own packs are the ones left empty)
      for (Decl* pack : packs)
        if (const Ty* had = out.find(pack); had && had->kind == TyKind::Pack)
          elements = std::max(elements, size_t(had->args.size()));
        else if (!had && (!owner || std::find(owner->templateParams.begin(), owner->templateParams.end(), pack) != owner->templateParams.end()))
          out.pairs.push_back({pack, types.pack({})});
      a += elements;
      ++i;
      continue;
    }
    // (the class's pack, which the function's type has expanded: each of its elements a parameter, `Both<Ts, U>...` in Holder<Ts...>)
    if (ofClass || packs.empty())
    {
      for (; i < patterns.size(); ++i, ++a)
        if (a < argTypes.size())
          deduceFrom(patterns[i], a);
      break;
    }
    // The last one: each argument left gives an element of its packs. One that explicit arguments gave its first elements takes
    // the further arguments as deduced elements after them ([temp.arg.explicit] 9): `count<i32, i64>(1, 2, 3.5, 'x')` has four.
    // Until 2026-11-30 the explicit elements alone, the further arguments dropped (2 for 4, a silent wrong answer; Unreal's
    // `ConstructAndDispatchWhenReady<const FDelegate&>(delegate, statId, thread)`).
    const size_t left = argTypes.size() - std::min(a, argTypes.size());
    Subst one = given;
    one.failed = false;
    one.given = uint32_t(given.pairs.size());
    if (Decl* pack = packParamOf(pattern))
    {
      const Ty* had = given.find(pack);
      std::vector<const Ty*> elements;
      if (had && had->kind == TyKind::Pack)
        elements.assign(had->args.begin(), had->args.end());
      const size_t from = a + elements.size();
      bool undeduced = had && had->kind != TyKind::Pack;
      const bool forwarding = pattern->kind == TyKind::RRef && pattern->inner->kind == TyKind::Param && !pattern->inner->isConst;
      for (size_t j = from; j < argTypes.size() && !undeduced; ++j)
      {
        const Ty* at = argTypes[j];
        const FunctionSet* set = functionSetOf(at);
        at = set && set->own ? set->own : at;
        if (set && !set->own)
          undeduced = true; // (`Fs... fs` given a name of several functions: a non-deduced context)
        else if (!at)
          elements.push_back(types.unknown());
        else if (at->isBraceList())
          undeduced = true; // (`const Args&...` given `{a, b}`: a non-deduced context, the pack stays unbound)
        else if (forwarding && (at->kind == TyKind::LRef || at->kind == TyKind::Function))
          elements.push_back(types.lref(types.stripRef(at))); // `emplace_back(name)`: Args = String&
        else if (forwarding)
        {
          // A const prvalue of a class, `move(constObject)`: Args = const Program, as a single
          // T&& deduces; a prvalue of a scalar is never const ([expr.type]).
          const Ty* e = types.stripRef(at);
          if (at->kind != TyKind::RRef && e->kind != TyKind::Class && e->kind != TyKind::Array)
            e = types.unqualified(e);
          elements.push_back(e);
        }
        else if (pattern->isReference())
        {
          // `const Ts&...`, `Ts&...`: each element as a single `const T&` or `T&` deduces, an
          // array or a function as it is (it decayed: `sz(arr)` took sizeof of a pointer, and
          // `const Ts&...` given a function lost to `Ts&&...`).
          Subst each;
          deduce(pattern, at, each);
          if (each.failed)
            refuse(pattern, j);
          const Ty* e = each.find(pack);
          elements.push_back(e ? e : types.decay(at));
        }
        else
          elements.push_back(types.decay(at));
      }
      if (!undeduced)
        bindPack(one, pack, types.pack(Span<const Ty*>{elements.data(), uint32_t(elements.size())}));
    }
    // A pattern built around the packs (`auto C::*... members`, `const Vector<Args>&...`): each argument deduces one element of
    // each, the elements explicit arguments gave staying as given.
    else if (std::none_of(argTypes.end() - left, argTypes.end(), [](const Ty* t) { return !t || !(t->isKnown() || t->isFunctionSet()) || t->isBraceList(); }))
    {
      std::vector<std::vector<const Ty*>> elements(packs.size());
      for (size_t j = a; j < argTypes.size() && !packs.empty(); ++j)
      {
        Subst each = givenForElement(given, given.pairs.size(), packs, j - a);
        const Subst theirs = given.others ? givenForElement(*given.others, given.others->pairs.size(), packs, j - a) : Subst{};
        const size_t before = each.pairs.size();
        each.elementPacks = &packs;
        each.others = given.others ? &theirs : nullptr;
        deduce(pattern, argTypes[j], each);
        open = open || each.open;
        if (each.failed)
          refuse(pattern, j);
        for (size_t k = 0; k < packs.size(); ++k)
          if (const Ty* e = each.find(packs[k]))
            elements[k].push_back(e);
        Subst others = given; // (`Pair<K, Ts>... entries`: K, one type from all of them)
        for (size_t k = before; k < each.pairs.size(); ++k)
          if (std::find(packs.begin(), packs.end(), each.pairs[k].param) == packs.end())
            others.pairs.push_back(each.pairs[k]);
        if (others.pairs.size() > given.pairs.size())
          merge(others, j, 1);
      }
      for (size_t k = 0; k < packs.size(); ++k)
        if (elements[k].size() == left)
          bindPack(one, packs[k], types.pack(Span<const Ty*>{elements[k].data(), uint32_t(left)}));
    }
    merge(one, a, left);
    // As many arguments as the function has parameters ([over.match.viable] 2), an element of the packs each, whoever gave them.
    if (std::all_of(argTypes.begin(), argTypes.end(), [&](const Ty* t)
                    { return t && (t->isKnown() || t->isFunctionSet()) && !types.isDependent(t) && t->kind != TyKind::Pack; }))
      for (Decl* pack : packs)
        if (const Ty* elements = out.find(pack); countedPack(elements) && elements->args.size() != left)
        {
          const size_t taken = a + elements->args.size();
          if (failure)
            fail("it takes " + std::to_string(taken) + (taken == 1 ? " argument" : " arguments") + ", its parameter pack the elements " + text(elements), false);
          deduced = false;
        }
    break;
  }
  if (open && deduced && !given.others) // (the second round looks at the packs below, once each argument has told what it can)
  {
    const Subst known = std::exchange(out, given);
    out.others = &known;
    deduced = deduceParams(own, params, patterns, argTypes, out, failure);
    out.others = nullptr;
    return deduced;
  }
  // (beside a pack of the class that has no element, `Both<Ts, Us>...` in Holder<>: none)
  for (Decl* p : params)
    if (auto* pd = static_cast<ParamDecl*>(p); parametersOfPack(pd, &given) == std::optional<size_t>(0))
      for (Decl* pack : packsExpandedBy(pd))
        if (const Ty* elements = out.find(pack); ownsParam(pd->parent, pack) && (!elements || !elements->args.empty()))
        {
          if (!elements)
            out.pairs.push_back({pack, types.pack({})});
          else if (failure)
            fail("its pack " + std::string(symbols.name(static_cast<TemplateParamDecl*>(pack)->name)) + " has the elements " + text(elements) +
                   " beside a pack of the class that has none", false);
          deduced = deduced && !elements;
        }
  // A pack beside one whose elements are known, `Both<Ts, Us>...` in an instance of Holder<Ts...>: as many, each of them deduced or given.
  if (std::all_of(argTypes.begin(), argTypes.end(), [&](const Ty* t) { return t && (t->isKnown() || t->isFunctionSet()) && !types.isDependent(t) && t->kind != TyKind::Pack; }))
    for (Decl* pack : own)
    {
      const Ty* element = nullptr;
      for (size_t k = 0; static_cast<TemplateParamDecl*>(pack)->isPack && k < patterns.size() && !element; ++k)
        element = elementIn(patterns[k], pack);
      const Ty* elements = element ? out.find(pack) : nullptr;
      if (!element || (elements && elements->kind == TyKind::Pack && int64_t(elements->args.size()) == element->value && !openElement(pack, elements)))
        continue;
      if (failure)
        fail("its pack " + std::string(symbols.name(static_cast<TemplateParamDecl*>(pack)->name)) + " has " + std::to_string(element->value) +
               (element->value == 1 ? " element" : " elements") + " beside a pack of the class, and the arguments do not give " + (element->value == 1 ? "it" : "them"),
             false);
      deduced = false;
    }
  return deduced;
}

auto GlobalScope::Impl::noDeductionText(const Ty* pattern, const Ty* arg, size_t at) -> std::string
{
  const std::string wanted = types.toString(types.stripRef(pattern), &symbols);
  if (arg->isBraceList())
    return "the values of argument " + std::to_string(at + 1) + " (" + types.toString(arg->inner, &symbols) + ") deduce no one " + wanted;
  return "argument " + std::to_string(at + 1) + " (" + types.toString(types.stripRef(arg), &symbols) + ") deduces no " + wanted;
}

auto GlobalScope::Impl::packsExpandedBy(ParamDecl* pd) -> std::vector<Decl*>
{
  std::vector<Decl*> packs;
  Decl* owner = pd ? pd->parent : nullptr;
  if (!owner || owner->kind != NodeKind::FunctionDecl)
    return packs;
  auto* f = static_cast<FunctionDecl*>(owner);
  auto at = std::find(f->params.begin(), f->params.end(), static_cast<Decl*>(pd));
  // The declaration's own type, under no substitution: a pattern for each parameter, the class's packs not expanded.
  const Ty* declared = at == f->params.end() ? nullptr : declaredTypeOf(f, nullptr, 0);
  if (size_t index = size_t(at - f->params.begin()); declared && declared->kind == TyKind::Function && index < declared->args.size())
    packParamsIn(declared->args[index], packs);
  return packs;
}

auto GlobalScope::Impl::expandsEnclosingPack(ParamDecl* pd) -> bool
{
  const std::vector<Decl*> packs = packsExpandedBy(pd);
  return !packs.empty() && std::none_of(packs.begin(), packs.end(), [&](Decl* pack) { return ownsParam(pd->parent, pack); });
}

auto GlobalScope::Impl::parametersOfPack(ParamDecl* pd, const Subst* around) -> std::optional<size_t>
{
  auto ofAnother = [&](const Subst::Pair& q) { return countedPack(q.type) && !ownsParam(pd->parent, q.param); };
  if (around && pd->isPack && pd->parent && std::any_of(around->pairs.begin(), around->pairs.end(), ofAnother)) // (most have none)
    for (Decl* pack : packsExpandedBy(pd))
      if (const Ty* elements = ownsParam(pd->parent, pack) ? nullptr : around->find(pack); countedPack(elements))
        return elements->args.size();
  return std::nullopt;
}

// (whoever asks, from how deep: the match is computed as if asked from the top, CachedEvaluation;
// a type nested 20 deep got the primary template from a bound here)
auto GlobalScope::Impl::resolveSpecialization(const Ty* classTy, int /*depth*/, bool instance) -> const Ty*
{
  Decl* d = classTy ? classTy->decl : nullptr;
  if (!d || d->kind != NodeKind::ClassDecl || d->templateParams.empty() || (d->flags & DF_Specialization) || !(d->attributes & ATTR_Specialized) ||
      (!instance && isTemplateItself(classTy)))
    return classTy;
  const QualifiedName& name = static_cast<ClassDecl*>(d)->name;
  if (name.empty())
    return classTy;
  bool known = classTy->isKnown() && !types.isDependent(classTy) && !mentionsUnknown(classTy);
  if (known)
    if (const Specialization* hit = cachedSpecialization(classTy))
    {
      replayUses(hit->uses);
      // (past a bound, no specialization was matched: as computing it here would have tripped)
      return cachedNestingFits(hit->needed) ? hit->type : classTy;
    }
  CollectUses collected;
  CachedEvaluation evaluation;
  if (!evaluation.ok)
    return classTy;
  if (!stackRoomLeft())
    return evaluationTrip(levelsTooDeep()), classTy;
  SignaturesOfItsOwn signatures;
  Lookup l;
  // (in a file with private names, beyond them too: lookupAt; until 2026-12-01 none there, and such an instance stayed the
  // primary's where its arguments pick a specialization)
  if (!lookupAtDeclaration(d, name.last().symbol, l, 1) || !l.overloads)
    return classTy;
  std::vector<const Ty*> args(classTy->args.begin(), classTy->args.end());
  // A member template's instance: the enclosing instance's arguments first, bound to the enclosing template's parameters
  // as its specialisations are matched by its own (typeOfTypeDecl: `Outer<i32>::Impl<f64, false>`).
  Subst outer;
  if (size_t enclosing = enclosingParamCount(d))
  {
    Span<Decl*> params = effectiveParams(d);
    for (size_t i = 0; i < enclosing && i < params.size() && i < args.size(); ++i)
      outer.pairs.push_back({params[i], args[i]});
    args.erase(args.begin(), args.begin() + std::min(enclosing, args.size()));
  }
  const Ty* spec = matchSpecialization(l, args, 1, nullptr, outer.empty() ? nullptr : &outer);
  if (!spec && argsUndecided(args))
    return types.unknown(); // (an argument the checker could not work out: no class, never the primary's, as typeOfTypeDecl)
  const Ty* result = spec ? spec : classTy;
  if (known && !evaluation.tripped() && !evaluation.cutFromOutside())
    cacheSpecialization(classTy, result, collected.uses, evaluation.needed());
  return result;
}

auto GlobalScope::Impl::cachedSpecialization(const Ty* t) -> const Specialization*
{
  SpecializationShard& shard = specializationShardOf(t);
  std::shared_lock lock(shard.mutex);
  auto it = shard.answers.find(t);
  return it == shard.answers.end() ? nullptr : &it->second;
}

auto GlobalScope::Impl::cacheSpecialization(const Ty* t, const Ty* type, const std::vector<CollectedUse>& uses, Nesting needed) -> void
{
  Specialization answer{type, uses, needed};
  SpecializationShard& shard = specializationShardOf(t);
  std::unique_lock lock(shard.mutex);
  shard.answers.emplace(t, std::move(answer));
}

auto GlobalScope::Impl::primaryArgumentsOf(const Ty* t, Decl* primary, int depth) -> std::optional<std::vector<const Ty*>>
{
  auto* c = t && t->kind == TyKind::Class && t->decl && t->decl->kind == NodeKind::ClassDecl && (t->decl->flags & DF_Specialization)
              ? static_cast<ClassDecl*>(t->decl) : nullptr;
  if (!specializes(c, primary))
    return std::nullopt;
  const bool known = !types.isDependent(t);
  std::vector<const Ty*> patterns;
  std::vector<size_t> byValue; // (which no type of the template's own holds, as matchPatterns has them)
  if (!specializationPatterns(c, primary, patterns, depth, known ? &byValue : nullptr))
    return std::nullopt;
  Subst s = substFor(t);
  const Span<Node*> written = c->name.last().templateArgs;
  const bool expansion = !written.empty() && written[written.size() - 1] && written[written.size() - 1]->kind == NodeKind::PackType;
  LocalStack own = namesAround(c);
  for (Decl* p : c->templateParams)
    own.push(static_cast<TemplateParamDecl*>(p)->name, p);
  const TypeContext sctx = contextOf(c, own, &s);
  std::vector<const Ty*> made;
  for (size_t i = 0; i < patterns.size(); ++i)
  {
    const Ty* sub = substitute(patterns[i], s, depth + 1);
    // `Traits<T *, EnableIf<isObject<T>>>`, `Row<T, N + 1>`: what the generic type does not hold, from what is written, under the
    // arguments. Until 2026-12-23 the instance had no such argument, so that nothing was deduced from it: `Is<Traits<T>>` took
    // the general template for a Traits<i32*> of that specialization, silently, where C++ takes the one for Traits<T>
    // (nlohmann::json's is_iterator_traits, so that a json made of a vector was no array).
    if (known && i < written.size() && written[i] && written[i]->kind != NodeKind::PackType &&
        (!sub || !sub->isKnown() || types.isDependent(sub) || mentionsUnknown(sub) || std::find(byValue.begin(), byValue.end(), i) != byValue.end() ||
         astNeedsArguments(written[i], sctx.scope, &own, depth + 1)))
    {
      const EarlierArguments earlier = EarlierArguments::of(primary->templateParams, Span<const Ty* const>{made.data(), uint32_t(made.size())}, &s);
      if (const Ty* again = templateArgument(written[i], parameterFor(primary, i), sctx, depth + 1, earlier.get()); again && again->isKnown())
        sub = again;
    }
    if (!spliceIfPack(sub, made))
      made.push_back(sub);
  }
  if (known && !expansion && patterns.size() < primary->templateParams.size())
    appendDefaultPatterns(primary, made, depth, &s); // (a default that a value decides, `i32 N = sizeof(U)`)
  // (A member template's specialization: the enclosing instance's arguments first, as the primary's instances have them.)
  std::vector<const Ty*> out;
  for (size_t i = 0; i < enclosingParamCount(c) && i < t->args.size(); ++i)
    out.push_back(t->args[i]);
  out.insert(out.end(), made.begin(), made.end());
  return out;
}

auto GlobalScope::Impl::partialSpecializationSelf(const Ty* t, int depth) -> const Ty*
{
  Decl* primary = t && t->kind == TyKind::Class ? t->decl : nullptr;
  if (!primary || primary->kind != NodeKind::ClassDecl || (primary->flags & DF_Specialization) || !(primary->attributes & ATTR_Specialized) ||
      t->args.empty() || static_cast<ClassDecl*>(primary)->name.empty() || !types.isDependent(t))
    return nullptr;
  // (Only a specialization whose first parameter t names: the parameters of the specialization t is its own type of.)
  std::vector<const Decl*> named;
  auto collect = [&](auto& self, const Ty* x, int level) -> void
  {
    if (!x || level > 16)
      return;
    if (Decl* param = x->namedParam())
      named.push_back(param);
    self(self, x->inner, level + 1);
    for (const Ty* a : x->args)
      self(self, a, level + 1);
  };
  for (const Ty* a : t->args)
    collect(collect, a, 0);
  if (named.empty())
    return nullptr;
  Lookup l;
  if (!lookupAtDeclaration(primary, static_cast<ClassDecl*>(primary)->name.last().symbol, l, 1) || !l.overloads)
    return nullptr;
  for (const Entry& e : *l.overloads)
  {
    auto* c = e.decl && e.decl != primary && e.decl->kind == NodeKind::ClassDecl && (e.decl->flags & DF_Specialization)
                ? static_cast<ClassDecl*>(e.decl) : nullptr;
    if (!c || c->templateParams.empty() || std::find(named.begin(), named.end(), c->templateParams[0]) == named.end())
      continue;
    const Ty* self = selfType(c);
    std::optional<std::vector<const Ty*>> args = primaryArgumentsOf(self, primary, depth + 1);
    if (args && args->size() == t->args.size() && std::equal(args->begin(), args->end(), t->args.begin()))
      return self;
  }
  return nullptr;
}

auto GlobalScope::Impl::spliceIfPack(const Ty* sub, std::vector<const Ty*>& out) -> bool
{
  if (!sub)
    return false;
  if (sub->kind == TyKind::Pack)
  {
    for (const Ty* e : sub->args)
      out.push_back(e);
    return true;
  }
  if ((sub->kind == TyKind::LRef || sub->kind == TyKind::RRef || sub->kind == TyKind::Pointer) && sub->inner && sub->inner->kind == TyKind::Pack)
  {
    for (const Ty* e : sub->inner->args)
      out.push_back(sub->kind == TyKind::LRef ? types.lref(e) : sub->kind == TyKind::RRef ? types.rref(e)
                                              : types.qualified(types.pointer(e), sub->isConst, sub->isVolatile));
    return true;
  }
  return false;
}

auto GlobalScope::Impl::parameterType(const Ty* t) -> const Ty*
{
  if (!t || (t->kind != TyKind::Pack && t->kind != TyKind::Array && t->kind != TyKind::Function))
    return t;
  if (t->kind != TyKind::Pack)
    return types.decay(t);
  if (std::none_of(t->args.begin(), t->args.end(), [](const Ty* e) { return e && (e->kind == TyKind::Array || e->kind == TyKind::Function); }))
    return t;
  std::vector<const Ty*> elements(t->args.begin(), t->args.end());
  for (const Ty*& e : elements)
    e = parameterType(e);
  return types.pack(Span<const Ty*>{elements.data(), uint32_t(elements.size())});
}

auto GlobalScope::Impl::elementUnder(const Ty* element, const Subst& s) -> const Ty*
{
  const Ty* pack = s.findWhole(element->decl);
  if (!pack || pack->kind != TyKind::Pack)
    return isPackParam(pack) ? types.element(pack->decl, element->count - 1, uint32_t(element->value)) : nullptr;
  if (int64_t(pack->args.size()) > element->value)
    return types.refused(); // ([temp.variadic] 5: packs of one length)
  const Ty* at = element->count <= pack->args.size() ? pack->args[element->count - 1] : nullptr;
  return standsForAny(at) ? nullptr : at;
}

auto GlobalScope::Impl::substituteExpansion(const Ty* t, const Subst& s, int depth, bool orTemplate) -> const Ty*
{
  // (in the pattern of another, for one of its elements: the packs whole, which this one expands itself, [temp.variadic] 5)
  if (isPackParam(t))
  {
    const Ty* pack = s.findWhole(t->decl);
    return !pack ? t : pack->kind == TyKind::Pack || isPackParam(pack) ? pack : types.expansion(types.unknown()); // (one element: the others are not told)
  }
  const Ty* pattern = types.patternOf(t);
  std::vector<Decl*> packs;
  packParamsIn(pattern, packs);
  size_t count = 0;
  bool open = packs.empty(); // (one of them not bound to its elements: an expansion still)
  std::vector<const Ty*> wholes;
  for (size_t k = 0; k < packs.size(); ++k)
  {
    const Ty* given = s.findWhole(packs[k]);
    if (given && given->kind != TyKind::Pack && !isPackParam(given))
      return types.expansion(types.unknown());
    if (!given || given->kind != TyKind::Pack)
      open = true;
    else if (k > 0 && !open && given->args.size() != count)
      return types.unknown(); // ([temp.variadic] 5: packs of one length)
    else
      count = given->args.size();
    wholes.push_back(given);
  }
  // Those that are not bound beside one whose elements are known have as many, each a parameter of its own (forEachElement).
  if (open)
    if (auto known = std::find_if(wholes.begin(), wholes.end(), countedPack); known != wholes.end())
    {
      count = (*known)->args.size();
      for (const Ty* w : wholes)
        if (w && w->kind == TyKind::Pack && countedPack(w) && w->args.size() != count)
          return types.unknown();
      open = std::any_of(wholes.begin(), wholes.end(), [](const Ty* w) { return w && w->kind == TyKind::Pack && !countedPack(w); });
      for (size_t k = 0; k < packs.size() && !open; ++k)
        if (!wholes[k] || wholes[k]->kind != TyKind::Pack)
          wholes[k] = types.elements(wholes[k] ? wholes[k]->decl : packs[k], uint32_t(count));
    }
  auto isPack = [&](Decl* d) { return std::find(packs.begin(), packs.end(), d) != packs.end(); };
  Subst others; // (the arguments of the other parameters, behind an element's)
  others.keepsMembers = s.keepsMembers;
  for (const Subst::Pair& q : s.pairs)
    if (const Ty* given = q.whole(); !isPack(q.param) || (open && given && given->kind != TyKind::Pack))
      others.pairs.push_back({q.param, given});
  if (open)
    return types.expansion(substitute(pattern, others, depth));
  std::vector<const Ty*> elements;
  for (size_t i = 0; i < count; ++i)
  {
    Subst element;
    element.keepsMembers = s.keepsMembers;
    bool openElement = false;
    for (size_t k = 0; k < packs.size(); ++k)
    {
      openElement = openElement || standsForAny(wholes[k]->args[i]);
      element.pairs.push_back({packs[k], types.patternOf(wholes[k]->args[i]), wholes[k]});
    }
    for (const Subst::Pair& q : others.pairs)
      element.pairs.push_back(q);
    const Ty* made = orTemplate ? typeOrTemplateUnder(pattern, element, depth) : substitute(pattern, element, depth);
    elements.push_back(openElement ? types.expansion(made) : made);
  }
  return types.pack(Span<const Ty*>{elements.data(), uint32_t(elements.size())});
}

// A type's own parts (arguments, a pointee) keep the depth, as a written type's do (convertType): a
// type 17 class templates deep kept its parameters past the bound (a function template's return type
// `W<W<...<T>...>>` was unknown). What leads to another declaration (resolveSpecialization,
// memberTypeOf) takes a step.
auto GlobalScope::Impl::settledMember(const Ty* open, const Ty* of, const std::vector<const Ty*>& args, int depth) -> const Ty*
{
  // (Also the current instantiation, the class with its own parameters: `typename ID<T,
  // I>::IndexType` in `ID<T, I>::loadIndex`'s definition is ID's IndexType, I.)
  // (So too a partial specialization's, written with the primary's name and the specialization's pattern: `typename
  // TViewImpl<M_, Mode_, Dense>::TriangularViewType` in an out-of-line member of that specialization, Eigen's
  // TriangularViewImpl<MatrixType_, Mode_, Dense>. Until 2026-12-13 it stayed the primary's dependent member, and the
  // definition matched no declaration: templates/out_of_line_member_of_a_partial_specialization_through_its_typedef.)
  // (And a dependent instance of a template that has no specialisations, `Map<int*, T>`:
  // whatever T becomes, its member is the primary's, under these arguments.)
  auto ownType = [&](const Ty* c) -> const Ty*
  {
    if (c && c->kind == TyKind::Class && c->decl && types.isDependent(c) && (c->decl->attributes & ATTR_Specialized) &&
        !(c->decl->flags & DF_Specialization))
      if (const Ty* own = partialSpecializationSelf(c, depth + 1))
        return own;
    return c;
  };
  // Whether the member that m names is another in some instance of the class c. (A plain name's, found in a base, is taken for the one that
  // the primary template has: `typename Derived<T>::Type` of a definition outside its class is the type that the declaration writes.)
  auto varies = [&](const Ty* m, const Ty* c)
  {
    return types.isDependent(c) && ((c != selfType(c->decl) && (c->decl->attributes & ATTR_Specialized)) ||
                                    ((m->isAppliedMember() || m->isMemberTemplate()) && memberVaries(c, uint32_t(m->value), depth)));
  };
  of = ownType(of);
  if (!of || of->kind != TyKind::Class || !of->decl || varies(open, of))
    return nullptr;
  const Ty* r = memberNamedBy(open, of, args, depth + 1);
  // A member that names another class's member (`using CountType = Button<IDType>::CountType;` in Slot, a class
  // deriving from Button<IDType>): that one too, by the same rule, so that the class's name for the type and the
  // other class's are one type. Until 2026-11-10 the first step alone: an out-of-line `typename Slot<IDType>::CountType
  // Slot<IDType>::getCount() const` was Button<IDType>::CountType where its declaration's was uint32, and matched none.
  for (int step = 0; step < 16 && r && r->kind == TyKind::DependentMember && !r->isDependentTrait(); ++step)
  {
    const std::vector<const Ty*> own(r->args.begin(), r->args.end());
    const Ty* in = ownType(r->inner);
    // (an instance with an argument that is not known: no class to enter, as the qualifier's above. Until 2026-12-22 the
    // primary's member: `typename Base<T>::UintType Base<T>::bits()` with `using UintType = typename
    // Unsigned<sizeof(T)>::Type;` was the primary's Type, and matched no declaration in Base)
    if (in && in->kind == TyKind::Class && !types.isDependent(in))
      in = resolveSpecialization(in, depth + 1);
    if (in && !in->isKnown())
      return types.qualified(openMemberIn(r, in, own), r->isConst, r->isVolatile);
    if (!in || in->kind != TyKind::Class || !in->decl || varies(r, in))
      break;
    const Ty* next = memberNamedBy(r, in, own, depth + 1);
    if (!next || next == r)
      break;
    r = types.qualified(next, r->isConst || next->isConst, r->isVolatile || next->isVolatile);
  }
  return r;
}

auto GlobalScope::Impl::substitute(const Ty* t, const Subst& s, int depth) -> const Ty*
{
  if (!t || s.empty() || depth > 16)
    return t;
  if (t->isExpansion)
    return substituteExpansion(t, s, depth);
  switch (t->kind)
  {
    case TyKind::Param:
      if (const Ty* r = t->isElement() ? elementUnder(t, s) : s.find(t->decl))
      {
        if (isPackParam(r))
          r = types.patternOf(r); // (t an element of its pack, which is another template's here: that one's)
        if (!t->args.empty() && r->kind == TyKind::Class && r->decl && r->decl->kind == NodeKind::UsingAliasDecl)
        {
          std::vector<const Ty*> args;
          for (const Ty* a : t->args)
            args.push_back(substitute(a, s, depth));
          return types.qualified(applyAliasTemplate(r, args, depth), t->isConst, t->isVolatile); // bound to an alias template
        }
        if (!t->args.empty() && r->kind == TyKind::Class && r->decl)
        {
          // `Container<T>` with Container bound to a class template: that template with the
          // arguments (a pack's elements for `Spec<Args...>`).
          std::vector<const Ty*> args;
          for (const Ty* a : t->args)
            if (const Ty* sub = substitute(a, s, depth); !spliceIfPack(sub, args))
              args.push_back(sub);
          appendOwnDefaults(static_cast<TemplateParamDecl*>(t->decl), args, &s, depth);
          return types.qualified(appliedTemplate(r, std::move(args), depth), t->isConst, t->isVolatile);
        }
        if (!t->args.empty())
        {
          std::vector<const Ty*> args;
          for (const Ty* a : t->args)
            args.push_back(substitute(a, s, depth));
          if (const Ty* applied = appliedOpen(r, args))
            return types.qualified(applied, t->isConst, t->isVolatile);
        }
        return types.qualified(r, t->isConst || r->isConst, t->isVolatile || r->isVolatile); // T = const int keeps its const
      }
      if (!t->args.empty())
      {
        std::vector<const Ty*> args;
        for (const Ty* a : t->args)
          args.push_back(substitute(a, s, depth));
        return types.withParts(t, nullptr, Span<const Ty*>{args.data(), uint32_t(args.size())});
      }
      return t;
    case TyKind::DependentMember:
    {
      // A type trait of a dependent type (`std::RemoveReference<U>`, TypeTable::dependentTrait): the trait applied to the type
      // substituted once no template parameter decides it, to a pack's elements each (`std::Decay<Ts>` with Ts bound).
      if (t->isDependentTrait())
      {
        const Ty* sub = substitute(t->inner, s, depth);
        if (sub == t->inner)
          return t;
        auto apply = [&](const Ty* x) -> const Ty*
        {
          if (!x || !x->isKnown())
            return types.unknown();
          if (types.isDependent(x) && !traitOfForm(uint32_t(t->value), x, t->inner, s))
            return types.dependentTrait(x, uint32_t(t->value));
          const Ty* r = applyTypeTrait(uint32_t(t->value), x, TypeContext{nullptr, nullptr, nullptr}, depth + 1);
          return r ? r : types.unknown();
        };
        if (sub && sub->kind == TyKind::Pack)
        {
          std::vector<const Ty*> elements;
          for (const Ty* e : sub->args)
            elements.push_back(apply(e));
          return types.qualified(types.pack(Span<const Ty*>{elements.data(), uint32_t(elements.size())}), t->isConst, t->isVolatile);
        }
        return types.qualified(apply(sub), t->isConst, t->isVolatile);
      }
      // `T::Unit` with T now a class, `Num<I>::Type` with I now known: the member type inside
      // it (inside the specialisation the arguments pick, when there is one).
      const Ty* sub = substitute(t->inner, s, depth);
      if (sub && sub->kind == TyKind::Class && !types.isDependent(sub) && !s.keepsMembers)
        sub = resolveSpecialization(sub, depth + 1);
      std::vector<const Ty*> args;
      for (const Ty* a : t->args)
        if (const Ty* made = typeOrTemplateUnder(a, s, depth); !spliceIfPack(made, args))
          args.push_back(made);
      if (const Ty* r = s.keepsMembers ? nullptr : settledMember(t, sub, args, depth))
        return types.qualified(r, t->isConst || r->isConst, t->isVolatile);
      return types.qualified(openMemberIn(t, sub, args), t->isConst, t->isVolatile);
    }
    case TyKind::Pointer: return types.qualified(types.pointer(inRole(TypeRole::Pointee, substitute(t->inner, s, depth))), t->isConst, t->isVolatile);
    case TyKind::LRef: return types.lref(inRole(TypeRole::Referenced, substitute(t->inner, s, depth)));
    case TyKind::RRef: return types.rref(inRole(TypeRole::Referenced, substitute(t->inner, s, depth)));
    case TyKind::Array:
    {
      const Ty* element = inRole(TypeRole::Element, substitute(t->inner, s, depth));
      if (const Ty* bound = t->decl ? s.find(t->decl) : nullptr) // `T[N]`: N's value once bound
      {
        if (bound->kind == TyKind::Value && !bound->decl && bound->value > 0)
          return types.array(element, uint32_t(bound->value));
        if (bound->isElement())
          return types.computedArray(element, types.unqualified(bound));
        if (bound->kind == TyKind::Param && bound->decl && bound->args.empty())
          return types.dependentArray(element, bound->decl); // N bound to another parameter M: `T[M]`
        if (bound->kind == TyKind::DependentMember || !bound->isKnown())
          return types.computedArray(element, types.patternOf(bound)); // (or to what another template computes)
      }
      return types.arrayLike(t, element);
    }
    case TyKind::MemberPointer:
      return types.memberPointer(inRole(TypeRole::Member, substitute(t->inner, s, depth)),
                                 t->args.empty() ? nullptr : inRole(TypeRole::MemberClass, substitute(t->args[0], s, depth)));
    case TyKind::Member:
      return types.member(substitute(t->inner, s, depth), t->decl, t->args.empty() ? nullptr : substitute(t->args[0], s, depth));
    case TyKind::Value:
    {
      // A function as an argument, a class template's static member (`&Holder::show of Holder<T>`) or a function template's instance
      // (`&size<T>`): of the arguments bound now.
      if (!t->decl || t->args.empty())
        return t;
      const Ty* instance = t->functionInstance();
      std::vector<const Ty*> own;
      for (const Ty* a : t->functionArguments())
        own.push_back(substitute(a, s, depth));
      return types.functionValue(substitute(t->inner, s, depth), t->decl, instance ? substitute(instance, s, depth) : nullptr,
                                 Span<const Ty*>{own.data(), uint32_t(own.size())});
    }
    case TyKind::Enum:
    {
      if (t->args.empty())
        return t;
      std::vector<const Ty*> args; // `Flag<Tag>::Enum` with Tag bound: that instance's enum
      const size_t first = argumentPerParameter(t->decl) && t->args.size() == effectiveParams(t->decl).size() ? t->args.size() : enclosingArgCount(t->decl);
      for (size_t i = 0; i < t->args.size(); ++i)
        if (const Ty* sub = substitute(t->args[i], s, depth); i < first || !spliceIfPack(sub, args))
          args.push_back(sub);
      return types.qualified(types.enumType(t->decl, Span<const Ty*>{args.data(), uint32_t(args.size())}), t->isConst, t->isVolatile);
    }
    case TyKind::Function:
    case TyKind::Class:
    case TyKind::Lambda:
    case TyKind::Pack:
    {
      // A class whose parameters have a pack before the last one (a partial specialization's `template<u32... Indices,
      // typename... Types>`, Unreal's TTupleBase) keeps an argument per parameter, each pack one argument, as its match
      // made it: spliced, the instance had a second form (0, int32 for Pack(0), Pack(int32)) whose substFor bound the
      // first pack to every argument, and deduction through its bases failed.
      bool packPerArgument = false;
      // (A member class template's instance: the enclosing template's arguments an argument per parameter, as substFor
      // reads them, before its own, which follow the rules below as a class template's do. Until 2026-12-02 an enclosing
      // pack made its own pack one argument too, Inner<[i8, i16], [i32]> where Outer<i8, i16>::Inner<i32> named it
      // Inner<[i8, i16], i32>: two types, `std::isSame<Inner, Outer<i8, i16>::Inner<i32>>` false in its own code, silently.)
      size_t first = 0;
      if (t->kind == TyKind::Class && t->decl)
      {
        Span<Decl*> params = effectiveParams(t->decl);
        first = std::min(enclosingArgCount(t->decl), params.size());
        // (and a partial specialization's own type, an argument per parameter as its match makes its instances:
        // `Callable` in `template<class R, class... Ps> class Callable<R(Ps...)>` is Callable<int, [char]>, the instance
        // Callable<int(char)> resolves to; spliced, Callable<int, char> was another type, so `std::isSame<Self,
        // Callable<int(char)>>` was false, silently, and Unreal's TFunction had no assignment of its own)
        packPerArgument = t->args.size() == params.size() && argumentPerParameter(t->decl);
      }
      std::vector<const Ty*> args;
      bool valueBound = false; // (a value where a parameter was, or a pack of them: normalized below)
      bool open = false;       // (one that stands for any number of arguments: typeOfTypeDecl)
      for (size_t i = 0; i < t->args.size(); ++i)
      {
        const Ty* sub = substitute(t->args[i], s, depth);
        open = open || (t->kind == TyKind::Class && i >= first && !packPerArgument && standsForAny(t->args[i]));
        if (sub && sub != t->args[i] && sub->kind == TyKind::Value && !sub->decl)
          valueBound = true;
        else if (sub && sub != t->args[i] && sub->kind == TyKind::Pack)
          for (const Ty* e : sub->args)
            valueBound = valueBound || (e && e->kind == TyKind::Value && !e->decl);
        if (t->kind != TyKind::Pack && i >= first && !packPerArgument && spliceIfPack(sub, args))
          continue;
        args.push_back(sub);
      }
      if (open && t->decl && t->decl->kind == NodeKind::ClassDecl && !(t->decl->flags & DF_Specialization) && !t->isBraceList() &&
          !completeArguments(t->decl, first, args, depth))
        return types.unknown();
      // A value bound to a parameter among a class's arguments takes the type of the class's own parameter, as a written
      // argument does (normalizeValueArgs; [temp.arg.nontype] 2, a converted constant expression of that type):
      // `std::Array<f32, size>` of `template<u32 size>` with size 4 is the std::Array<f32, 4> written elsewhere, its N a
      // usize. Until 2026-12-04 the value kept its own type, another class printed alike, so `sum<4>(values, weights)`
      // of a std::Array<f32, 4> resolved to nothing. (Deduction still takes a value of the parameter's own type only,
      // [temp.deduct.type] 20: `sum(values, weights)` deduces no u32 size from a usize.)
      if (valueBound && t->kind == TyKind::Class && t->decl && t->decl->kind == NodeKind::ClassDecl && !t->isBraceList())
        normalizeValueArgs(effectiveParams(t->decl), args, depth + 1);
      if (t->kind == TyKind::Function)
        for (const Ty*& a : args)
          a = parameterType(a);
      Span<const Ty*> span{args.data(), uint32_t(args.size())};
      if (t->kind == TyKind::Pack)
        return types.pack(span);
      if (t->kind == TyKind::Function)
      {
        bool isNoexcept = t->isNoexcept();
        Decl* noexceptParam = t->decl; // `noexcept(N)` with N bound: as N says
        if (const Ty* n = noexceptParam ? s.find(noexceptParam) : nullptr; n && n->kind == TyKind::Value)
        {
          isNoexcept = n->value != 0;
          noexceptParam = nullptr;
        }
        else if (n && n->kind == TyKind::Param)
          noexceptParam = n->decl;
        return types.function(inRole(TypeRole::Result, substitute(t->inner, s, depth)), span, t->variadic, t->isCConvention(), isNoexcept, noexceptParam,
                              t->memberQualifiers());
      }
      if (t->kind == TyKind::Lambda) // (const as it is: until 2026-12-22 `const F&` of a class template's F became `F&` in its member template)
      {
        if (!types.isDependent(t))
          return t;
        // (one written in a template's own declaration, `template<typename T, typename Less = decltype([](const T& a, const T& b) { return
        // a < b; })>`, is its instance's with the parameters bound: what it takes and gives says whether it depends on another)
        const bool unbound = t->isUnboundClosure() && (s.empty() || std::any_of(s.pairs.begin(), s.pairs.end(), [&](const Subst::Pair& p) { return !p.type || types.isDependent(p.type); }));
        return types.qualified(types.lambda(substitute(t->inner, s, depth), span, t->decl, t->value, t->count, unbound), t->isConst, t->isVolatile);
      }
      if (args.size() == 1 && args[0] && args[0]->kind == TyKind::Function && isLibraryFunction(t->decl, false))
        if (const Ty* f = functionOfSignature(args[0]))
          return types.qualified(f, t->isConst, t->isVolatile); // `Function<T>` with T = void(): FunctionImpl<void>
      const Ty* c = types.classType(t->decl, span);
      if (t->decl && (t->decl->attributes & ATTR_Specialized) && !types.isDependent(c))
        c = resolveSpecialization(c, depth + 1, !isTemplateItself(t)); // `Owner<T>` with T = int: the specialisation Owner<int, Del<int>> picks
      return types.qualified(c, t->isConst, t->isVolatile);
    }
    default:
      return t;
  }
}
