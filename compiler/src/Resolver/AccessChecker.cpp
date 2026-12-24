// GlobalScope::Impl, access checking (design.md, "struct and class") (its declarations in AccessChecker.hpp, part of GlobalScopeImpl.hpp): a translation unit
// of its own since 2026-11-05 (resolver.cpp split, stage 2), moved without a change.
#include "GlobalScopeImpl.hpp"
#include <cstdio>

auto GlobalScope::Impl::accessContext(Decl* d, std::vector<Scope*>& out) -> void
{
  for (int depth = 0; d && depth < 64; ++depth)
  {
    if (d->kind == NodeKind::ClassDecl && d->ownScope)
    {
      // With the classes its scope is nested in (`struct Button::Helper {...}` defined outside
      // Button, whose declaration the index moved into it).
      for (Scope* s = d->ownScope; s && s->kind == ScopeKind::Class; s = s->parent)
        out.push_back(s);
    }
    // A kpp enum's methods are in the enum (`friend RobotChargeState;` in a class gives them its private members,
    // grantingFriend; until 2026-11-23 they were in no context of the enum's).
    if (d->kind == NodeKind::EnumDecl && d->ownScope)
      out.push_back(d->ownScope);
    Decl* owner = nullptr;
    if (d->kind == NodeKind::FunctionDecl)
    {
      // (`friend i32 Shut::open(const Shut::Hidden& h);` declares a function of the other class, whose names it may use)
      if (Scope* other = (d->flags & DF_Friend) ? classAroundCode(static_cast<FunctionDecl*>(d)) : nullptr)
        for (Scope* s = other; s && s->kind == ScopeKind::Class; s = s->parent)
          out.push_back(s);
      owner = owningClassOf(d);
    }
    else if (d->kind == NodeKind::VariableDecl || d->kind == NodeKind::ClassDecl)
    {
      owner = d->kind == NodeKind::VariableDecl ? owningClassOf(d) : nullptr;
      // (`const void* const Info<void>::typeId = Info<void>::typePointer;`: a specialisation's static data member)
      if (auto it = specializationMembers.find(d); it != specializationMembers.end())
        owner = it->second->owner;
      const QualifiedName& name = d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d)->name : static_cast<ClassDecl*>(d)->name;
      if (!owner && name.parts.size() > 1)
      {
        // `int Cache::limit = Cache::defaultLimit();`: a static data member's definition is the
        // class's; `struct Button::Helper {...}` is nested in Button where it is defined.
        QualifiedName qualifier = name;
        qualifier.parts.count -= 1;
        const LocalStack ofDefinition(d);
        Lookup l = lookupQualified(qualifier, lexicalScopeOf(d), &ofDefinition, 0);
        if (l.scope && l.scope->kind == ScopeKind::Class)
          owner = l.scope->owner;
      }
    }
    d = owner ? owner : d->parent;
  }
}

auto GlobalScope::Impl::functionAround(const Decl* d) -> FunctionDecl*
{
  for (Decl* p = d->parent; p; p = p->parent)
    if (p->kind == NodeKind::FunctionDecl)
      return static_cast<FunctionDecl*>(p);
  return nullptr;
}

auto GlobalScope::Impl::sameNamePart(const NamePart& a, const NamePart& b) -> bool
{
  return a.symbol == b.symbol && a.special == b.special && (a.special != 2 || a.opToken == b.opToken);
}

auto GlobalScope::Impl::grantingFriend(Decl* owner, FunctionDecl* fn, const std::vector<Scope*>& context, const Ty* ownerType,
                                       const Ty* self) -> Decl*
{
  const Decl* code = innermostCode(fn, context);
  if (!code)
    return nullptr;
  std::optional<CodePlace> place;
  for (Decl* m : membersRead(static_cast<ClassDecl*>(owner)))
  {
    if (!m || !(m->flags & DF_Friend))
      continue;
    if (!place)
      place = codePlaceOf(code);
    if (m->kind == NodeKind::ClassDecl ? friendClassHolds(static_cast<ClassDecl*>(m), owner, ownerType, code, *place, self)
                                       : m->kind == NodeKind::FunctionDecl && friendFunctionHolds(static_cast<FunctionDecl*>(m), owner, ownerType, code, self))
      return m;
  }
  return nullptr;
}

auto GlobalScope::Impl::innermostCode(FunctionDecl* fn, const std::vector<Scope*>& context) -> Decl*
{
  Decl* const cls = context.empty() ? nullptr : context.front()->owner;
  for (Decl* d = fn ? cls : nullptr; d; d = d->parent)
    if (d == fn)
      return cls;
  return fn ? fn : cls;
}

auto GlobalScope::Impl::friendOfName(Decl* owner, FunctionDecl* fn, const std::vector<Scope*>& context) -> Decl*
{
  if (!owner || owner->kind != NodeKind::ClassDecl)
    return nullptr;
  for (Decl* m : membersRead(static_cast<ClassDecl*>(owner)))
  {
    const QualifiedName* named = m && (m->flags & DF_Friend) ? qualifiedNameOf(m) : nullptr;
    if (!named || named->empty())
      continue;
    for (Decl* d = innermostCode(fn, context); d; d = d->kind == NodeKind::FunctionDecl && owningClassOf(d) ? owningClassOf(d) : d->parent)
    {
      const bool alike = m->kind == NodeKind::FunctionDecl ? d->kind == NodeKind::FunctionDecl : d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl;
      if (const QualifiedName* its = alike ? qualifiedNameOf(d) : nullptr; its && !its->empty() && sameNamePart(its->last(), named->last()))
        return m;
    }
  }
  return nullptr;
}

auto GlobalScope::Impl::friendSubst(Decl* owner, const Ty* ownerType) -> Subst
{
  return ownerType && ownerType->kind == TyKind::Class && classDefinition(ownerType) == owner ? substFor(ownerType) : Subst{};
}

auto GlobalScope::Impl::friendName(const Decl* m, const QualifiedName& name, Decl* owner, std::vector<NamePart>& parts) -> QualifiedName
{
  static const std::string_view written = "Suite", space = "__kpp_suite_";
  QualifiedName out = name;
  const std::string first = name.parts.size() > 1 && !name.typeQualifier && name.parts[0].symbol != UINT32_MAX ? std::string(symbols.name(name.parts[0].symbol)) : std::string();
  if (!first.starts_with(written))
    return out;
  const LocalStack ofFriend(m);
  if (lookupQualified(name, owner->ownScope ? owner->ownScope : lexicalScopeOf(owner), &ofFriend, 0).found != Found::No)
    return out;
  parts.assign(name.parts.begin(), name.parts.end());
  parts[0].symbol = symbols.intern(std::string(space) + first.substr(written.size()));
  out.parts = Span<NamePart>{parts.data(), uint32_t(parts.size())};
  return out;
}

auto GlobalScope::Impl::friendContext(Decl* m, Decl* owner, const Subst& s, LocalStack& params) -> TypeContext
{
  for (Decl* p : effectiveParams(owner))
    params.push(static_cast<TemplateParamDecl*>(p)->name, p);
  for (Decl* p : m->templateParams)
    params.push(static_cast<TemplateParamDecl*>(p)->name, p);
  const ParsedFile* file = m->file;
  return TypeContext{owner->ownScope ? owner->ownScope : lexicalScopeOf(owner), &params, s.pairs.empty() ? nullptr : &s, file ? file->tokens : nullptr,
                     file ? file->text : std::string_view()};
}

auto GlobalScope::Impl::friendConverted(Decl* m, Node* written, Decl* param, Decl* owner, const Subst& s, Scope* in) -> const Ty*
{
  LocalStack params(m);
  TypeContext ctx = friendContext(m, owner, s, params);
  if (in)
  {
    params.befriending = ctx.scope;
    ctx.scope = in;
  }
  return param ? templateArgument(written, param, ctx, 0) : convertType(static_cast<Type*>(written), ctx, 0);
}

auto GlobalScope::Impl::friendType(Decl* m, Type* written, Decl* owner, const Subst& s) -> const Ty*
{
  const Ty* t = friendConverted(m, written, nullptr, owner, s);
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  return t && t->isKnown() && (t->kind == TyKind::Class || t->kind == TyKind::Enum) && t->decl ? t : nullptr;
}

auto GlobalScope::Impl::innermostNamespace(Decl* d) -> Scope*
{
  Scope* s = d->ownScope ? d->ownScope : lexicalScopeOf(d);
  while (s && s->kind != ScopeKind::Namespace)
    s = s->parent;
  return ordinaryScope(s);
}

auto GlobalScope::Impl::friendClassHolds(ClassDecl* m, Decl* owner, const Ty* ownerType, const Decl* code, const CodePlace& place, const Ty* self) -> bool
{
  if (m->name.empty())
    return false;
  std::vector<NamePart> parts;
  const QualifiedName n = friendName(m, m->name, owner, parts);
  const Subst s = friendSubst(owner, ownerType);
  const bool alone = n.parts.size() == 1 && !n.global && !n.typeQualifier;
  Decl* named = nullptr;
  const Ty* instance = nullptr; // (the one of a class template's that m names)
  auto parameter = [&](uint32_t symbol)
  {
    TemplateParamDecl* found = nullptr;
    for (Decl* p : effectiveParams(owner))
      if (p && p->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(p)->isType && static_cast<TemplateParamDecl*>(p)->name == symbol)
        found = static_cast<TemplateParamDecl*>(p);
    return found;
  };
  TemplateParamDecl* first = n.global || n.typeQualifier ? nullptr : parameter(n.parts[0].symbol);
  if (first && alone)
  {
    // `friend BasicJsonType;` naming a parameter of the class template (nlohmann json's iter_impl, whose private members
    // basic_json, its argument, reads): the class the instance's argument is, its cv-qualifiers ignored, and none where
    // the argument is no class ([class.friend] 3). Not known in a template's own code, where the argument is a parameter: its
    // instances are checked as their own. No instance (ownerType) known: none.
    const Ty* bound = s.find(first);
    bound = bound ? types.unqualified(bound) : nullptr;
    if (bound && bound->kind != TyKind::Class && types.isDependent(bound))
      return true;
    if (!bound || (bound->kind != TyKind::Class && bound->kind != TyKind::Enum))
      return false;
    instance = bound;
  }
  else if (first || n.typeQualifier || std::any_of(n.parts.begin(), n.parts.end(), [](const NamePart& p) { return p.hasTemplateArgs; }))
  {
    NamedType written{};
    written.kind = NodeKind::NamedType;
    written.token = m->token;
    written.name = n;
    instance = friendType(m, &written, owner, s);
    if (!instance && first)
      return std::any_of(place.places.begin(), place.places.end(), [&](const Audience::Place& p)
                         { return std::any_of(p.path.begin(), p.path.end(), [&](const NamePart& at) { return sameNamePart(at, n.last()); }); });
  }
  if (instance)
    named = instance->decl;
  else
  {
    // A class of a function befriends one that the function declares, which no scope holds ([class.friend] 11).
    FunctionDecl* around = alone ? functionAround(owner) : nullptr;
    for (const Decl* d = around ? code : nullptr; d; d = d->parent)
      if (d->kind == NodeKind::ClassDecl && !static_cast<const ClassDecl*>(d)->name.empty() &&
          sameNamePart(static_cast<const ClassDecl*>(d)->name.last(), n.last()) && functionAround(d) && sameDeclaration(functionAround(d), around))
        return true;
    const LocalStack ofFriend(m);
    const Lookup found = lookupQualified(n, owner->ownScope ? owner->ownScope : lexicalScopeOf(owner), &ofFriend, 0);
    const Lookup l = throughNamespaceUsing(found, 0);
    // (a function or a variable beside the class of its name)
    auto isClass = [](const Decl* d)
    {
      return d && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl ||
                   (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)));
    };
    named = isClass(l.decl) ? l.decl : nullptr;
    if (!named && l.overloads)
      for (const Entry& e : *l.overloads)
        named = named || !isClass(e.decl) ? named : e.decl;
    // `friend class Helper;` names the Helper of a class around it or of the innermost namespace, and where these have none, one
    // that the namespace has not ([namespace.memdef] 3): not one of a namespace further out, as `friend Helper;` does. (One that
    // the namespace has by a using-declaration is its.)
    if (named && alone && !m->friendByName && found.foundIn && found.foundIn->kind == ScopeKind::Namespace)
    {
      Scope* const inner = innermostNamespace(owner);
      Scope* in = ordinaryScope(found.foundIn);
      while (in != inner && in->parent && std::find(in->parent->inlineScopes.begin(), in->parent->inlineScopes.end(), in) != in->parent->inlineScopes.end())
        in = in->parent;
      if (around || in != inner)
        return false;
    }
    if (named && named->kind != NodeKind::ClassDecl && named->kind != NodeKind::EnumDecl)
    {
      // `friend Super;` with `using Super = TNotNullBase<T>;` (Unreal's TNotNull): the class that the alias names.
      const Ty* aliased = declaredTypeOf(named, owningClassOf(named) == owner && !s.pairs.empty() ? &s : nullptr, 0);
      aliased = aliased ? types.unqualified(aliased) : nullptr;
      instance = aliased && (aliased->kind == TyKind::Class || aliased->kind == TyKind::Enum) ? aliased : nullptr;
      named = instance ? instance->decl : nullptr;
    }
    // (a class of owner's own template, one around it among them, is that of owner's instance: `friend class Outer;` in Outer<T>)
    if (named && !instance && m->templateParams.empty() && !effectiveParams(named).empty())
      instance = substitute(selfType(named), s);
  }
  if (!named)
    return false; // (the program has no class of that name)
  const CodePlace its = codePlaceOf(named);
  if (its.places.empty() || !placeHolds(its.places.front(), place))
    return false;
  // Of a class template's instances and specializations the one it names alone (`template<typename U> friend class Box;` names them
  // all). The class around the code that is of its place:
  std::vector<Scope*> around;
  accessContext(const_cast<Decl*>(code), around);
  const FunctionDecl* const fn = code->kind == NodeKind::FunctionDecl ? static_cast<const FunctionDecl*>(code) : functionAround(code);
  for (Scope* s : around)
    if (const CodePlace at = codePlaceOf(s->owner); !at.places.empty() && samePlace(at.places.front(), its.places.front()))
      return !m->templateParams.empty() || !(anotherClass(named, instance, s->owner) || anotherInstance(instance, self, fn));
  return true;
}

auto GlobalScope::Impl::anotherClass(Decl* named, const Ty* type, const Decl* cls) -> bool
{
  if (named == cls || (type && types.isDependent(type)))
    return false;
  if (!named->ownScope)
    if (Scope* const s = scopeOfEntry(Entry{named, nullptr}, 0)) // (declared there, defined elsewhere)
      named = s->owner;
  return named != cls;
}

auto GlobalScope::Impl::instanceAround(const Decl* cls, const Ty* self, const FunctionDecl* fn) -> const Ty*
{
  self = self ? types.unqualified(types.stripRef(self)) : nullptr;
  if (self && self->decl && (self->kind == TyKind::Class || self->kind == TyKind::Enum))
  {
    if (self->decl == cls)
      return self;
    const Decl* around = self->decl->parent;
    while (around && around != cls)
      around = around->parent;
    if (const Subst own = around ? substFor(self) : Subst{}; !own.empty())
      return substitute(selfType(const_cast<Decl*>(cls)), own);
  }
  for (; fn; fn = functionAround(fn))
  {
    const Subst* const arguments = argumentsOfCopy(fn);
    const Ty* own = arguments ? substitute(selfType(const_cast<Decl*>(cls)), *arguments) : nullptr;
    if (!own && fn == specializedMemberAround(fn)) // (`template<> i32 Box<i32>::get() { ... }`)
      own = specializedClassOf(const_cast<FunctionDecl*>(fn));
    if (own && own->decl == cls && !types.isDependent(own))
      return own;
  }
  return nullptr;
}

auto GlobalScope::Impl::anotherInstance(const Ty* named, const Ty* self, const FunctionDecl* fn) -> bool
{
  named = named ? types.unqualified(types.stripRef(named)) : nullptr;
  if (!named || !named->decl || types.isDependent(named) || effectiveParams(named->decl).empty())
    return false;
  const Ty* own = instanceAround(named->decl, self, fn);
  return own && own != named && !types.isDependent(own);
}

auto GlobalScope::Impl::argumentsOfCopy(const FunctionDecl* f) -> const Subst*
{
  if (!(f->attributes & ATTR_InstanceCopy))
    return nullptr;
  InstanceSubstShard& shard = instanceSubstShard(f);
  std::lock_guard lock(shard.mutex);
  auto it = shard.substs.find(f);
  return it == shard.substs.end() ? nullptr : &it->second; // (kept once recorded)
}

auto GlobalScope::Impl::friendFunctionHolds(FunctionDecl* m, Decl* owner, const Ty* ownerType, const Decl* code, const Ty* self) -> bool
{
  if (m->name.empty())
    return false;
  std::optional<FriendFunction> named; // (found for the first function of m's name)
  const auto* f = code->kind == NodeKind::FunctionDecl ? static_cast<const FunctionDecl*>(code) : functionAround(code);
  for (; f; f = functionAround(f))
  {
    if (sameDeclaration(f, m)) // (defined there: the friend of the instance that it is made with)
    {
      if (anotherInstance(ownerType, nullptr, f))
        continue;
      return true;
    }
    if (f->name.empty() || !sameNamePart(m->name.last(), f->name.last()))
      continue;
    const Subst s = friendSubst(owner, ownerType);
    if (!named)
      named = friendFunction(m, owner, s);
    // (of a class template's member the one of the instance or the specialization that m names)
    if (Decl* const cls = named->of ? owningClassOf(const_cast<FunctionDecl*>(f)) : nullptr;
        cls && (anotherClass(named->of->decl, named->of, cls) || anotherInstance(named->of, argumentsOfCopy(f) ? nullptr : self, f)))
      continue;
    const CodePlace its = codePlaceOf(f);
    if (std::any_of(its.places.begin(), its.places.end(), [&](const Audience::Place& p)
                    { return std::any_of(named->places.begin(), named->places.end(), [&](const Audience::Place& q) { return samePlace(p, q); }); }) &&
        friendTakesAs(m, const_cast<FunctionDecl*>(f), named->of, owner, s))
      return true;
  }
  return false;
}

auto GlobalScope::Impl::friendFunction(FunctionDecl* m, Decl* owner, const Subst& s) -> FriendFunction
{
  FriendFunction named;
  std::vector<Audience::Place>& out = named.places;
  std::vector<NamePart> parts;
  const QualifiedName n = friendName(m, m->name, owner, parts);
  Scope* const from = owner->ownScope ? owner->ownScope : lexicalScopeOf(owner);
  Scope* in = n.global ? &root : innermostNamespace(owner);
  if (n.parts.size() > 1 || n.typeQualifier)
  {
    // (a member of a class, by an alias of the class or a parameter of owner's too, or a function of a namespace)
    NamedType written{};
    const LocalStack ofFriend(m);
    QualifiedName qualifier = n;
    qualifier.parts.count -= 1;
    Lookup l = n.typeQualifier ? Lookup{} : throughNamespaceUsing(lookupQualified(qualifier, from, &ofFriend, 0), 0);
    in = l.scope;
    if (!in || in->kind != ScopeKind::Namespace)
      if ((named.of = friendType(m, writtenQualifier(n, m->token, written), owner, s)))
        in = named.of->kind == TyKind::Class ? classScopeOf(named.of) : named.of->decl->ownScope;
  }
  if (!in)
    return named;
  if (in->kind != ScopeKind::Namespace)
  {
    if (in->owner)
      for (Audience::Place& p : codePlaceOf(in->owner).places)
      {
        p.path.push_back(n.last());
        out.push_back(std::move(p));
      }
    return named;
  }
  const LocalStack ofFriend(m);
  const uint32_t symbol = functionSymbol(n);
  Lookup l;
  auto finds = [&](Scope* at) { return symbol != UINT32_MAX && lookupInScopeOrPrivate(at, from, symbol, l, 0, &ofFriend); };
  // `friend i32 read(const Shut&);` declares a function of the namespace itself, not one of an inline namespace in it or of a
  // namespace further out; a name with template arguments, `friend i32 made<>(const Shut&);`, is looked up ([namespace.memdef] 3).
  const bool alone = n.parts.size() == 1 && !n.global;
  const bool declares = alone && !n.last().hasTemplateArgs;
  bool found = finds(in);
  for (Scope* at = alone && !declares ? in->parent : nullptr; at && !found; at = at->parent)
    if ((found = finds(at)))
      in = at;
  out.push_back({in, {n.last()}});
  if (!found)
    return named;
  // (and those that the class sees there of narrower audiences, its file's private ones among them)
  auto add = [&](Decl* d)
  {
    if (d && d->kind == NodeKind::FunctionDecl)
      for (Audience::Place& p : codePlaceOf(d).places)
        if ((!declares || ordinaryScope(p.home) == in) && std::none_of(out.begin(), out.end(), [&](const Audience::Place& q) { return samePlace(p, q); }))
          out.push_back(std::move(p));
  };
  add(l.decl);
  if (l.overloads)
    for (const Entry& e : *l.overloads)
      add(e.decl);
  return named;
}

auto GlobalScope::Impl::friendTakesAs(FunctionDecl* m, FunctionDecl* f, const Ty* of, Decl* owner, const Subst& s) -> bool
{
  const uint32_t compared = DF_Const | DF_Volatile | DF_RefQual;
  if (m->params.size() != f->params.size() || (m->flags & compared) != (f->flags & compared) || m->refQualifier != f->refQualifier)
    return false;
  // A name with template arguments is a template's specialization, a qualified one of no template may be; an unqualified one of no
  // template is none ([temp.friend] 1). (A class template's member defined out of it has the class's header as its own.)
  const NamePart& last = m->name.last();
  Decl* const cls = owningClassOf(f);
  const bool ofClassTemplate = cls && !effectiveParams(cls).empty();
  const bool ofTemplate = !f->templateParams.empty() || (f->flags & DF_Specialization);
  const bool everyInstance = !m->templateParams.empty() && !ofClassTemplate; // (`template<typename T> friend i32 made(const T&);`)
  if (!ofClassTemplate && (everyInstance || last.hasTemplateArgs ? !ofTemplate : ofTemplate && m->name.parts.size() < 2))
    return false;
  const Subst* const its = argumentsOfCopy(f);
  const Ty* a = nullptr;
  const Ty* b = nullptr;
  if (everyInstance)
  {
    if (f->flags & DF_Specialization)
      return true;
    if (m->templateParams.size() != f->templateParams.size())
      return false;
    if (s.pairs.empty() && !effectiveParams(owner).empty())
      return true; // (owner's arguments are not known)
    Subst parameters; // (f's own by m's)
    for (size_t i = 0; i < f->templateParams.size(); ++i)
      parameters.pairs.push_back({f->templateParams[i], types.param(m->templateParams[i])});
    a = settledType(declaredTypeOf(m, s.pairs.empty() ? nullptr : &s, 0));
    b = settledType(substitute(declaredTypeOf(f, nullptr, 0), parameters));
  }
  else
  {
    const Subst ofClass = its || !of || of->kind != TyKind::Class || types.isDependent(of) ? Subst{} : substFor(of);
    a = declaredTypeOf(m, s.pairs.empty() ? nullptr : &s, 0);
    b = declaredTypeOf(f, its ? its : ofClass.pairs.empty() ? nullptr : &ofClass, 0);
  }
  if (!a || !b || a->kind != TyKind::Function || b->kind != TyKind::Function)
    return true;
  if (a->args.size() != b->args.size() || a->variadic != b->variadic)
    return false;
  // (what is not known here differs in no way: in a template's own code its arguments are parameters)
  auto same = [&](const Ty* x, const Ty* y)
  {
    return !x || !y || x == y || mentionsUnknown(x) || mentionsUnknown(y) || (!everyInstance && (types.isDependent(x) || types.isDependent(y)));
  };
  for (size_t i = 0; i < a->args.size(); ++i)
    if (!same(types.unqualified(a->args[i]), types.unqualified(b->args[i])))
      return false;
  if (last.hasTemplateArgs && its && !ofClassTemplate)
    for (size_t i = 0; i < last.templateArgs.size() && i < f->templateParams.size(); ++i)
    {
      auto* p = static_cast<TemplateParamDecl*>(f->templateParams[i]);
      if (p->isPack)
        break;
      if (!same(friendConverted(m, last.templateArgs[i], p, owner, s), its->find(p)))
        return false;
    }
  // (a conversion function is named by its type)
  return last.special != 3 || !last.convType ||
         same(friendConverted(m, last.convType, nullptr, owner, s, of && of->kind == TyKind::Class ? classScopeOf(of) : nullptr), b->inner);
}

auto GlobalScope::Impl::friendMember(FunctionDecl* m, const Ty* of, Decl* owner, const Subst& s) -> FunctionDecl*
{
  ClassDecl* const cls = of && of->kind == TyKind::Class ? classDefinition(of) : nullptr;
  for (Decl* d : cls ? membersRead(cls) : Span<Decl*>{})
    if (auto* f = d && d->kind == NodeKind::FunctionDecl && !(d->flags & DF_Friend) ? static_cast<FunctionDecl*>(d) : nullptr;
        f && !f->name.empty() && sameNamePart(f->name.last(), m->name.last()) && friendTakesAs(m, f, of, owner, s))
      return f;
  return nullptr;
}

auto GlobalScope::Impl::friendNameDepends(Decl* m, Decl* owner) -> bool
{
  const QualifiedName* name = qualifiedNameOf(m);
  if (!name || (name->parts.size() < 2 && !name->typeQualifier))
    return false;
  NamedType written{};
  const Ty* q = friendConverted(m, writtenQualifier(*name, m->token, written), nullptr, owner, Subst{});
  return q && types.isDependent(q);
}

auto GlobalScope::Impl::checkFriendName(Decl* m, ClassDecl* c, const Ty* instance, const AccessReport& report) -> void
{
  const QualifiedName* const name = m && (m->flags & DF_Friend) ? qualifiedNameOf(m) : nullptr;
  auto* const f = m && m->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(m) : nullptr;
  if (!name || name->empty() || (f && name->parts.size() < 2 && !name->typeQualifier))
    return; // (`friend i32 read(const Shut&);`: a function of the namespace)
  const Subst none{};
  const Subst s = friendSubst(c, instance);
  LocalStack params(m), own(m);
  const TypeContext ctx = friendContext(m, c, s, params), written = friendContext(m, c, none, own);
  std::vector<Scope*> context;
  accessContext(c, context);
  for (size_t p = 0; p < name->parts.size(); ++p)
  {
    const Ty* through = nullptr; // (the class that the member is named in)
    Decl* member = nullptr;
    if (f && p + 1 == name->parts.size())
    {
      const Ty* const before = instance ? friendFunction(f, c, none).of : nullptr;
      if (before && !types.isDependent(before))
        return; // (what the template's own walk said)
      through = friendFunction(f, c, s).of;
      member = through && !types.isDependent(through) ? friendMember(f, through, c, s) : nullptr; // (`template<typename T> friend i32 Of<T>::f();`)
    }
    else if (p > 0 || name->typeQualifier)
    {
      if (instance && memberNamedAt(*name, m->token, p, written, 0, through))
        continue;
      member = memberNamedAt(*name, m->token, p, ctx, 0, through);
    }
    else if (Lookup l = instance || name->global ? Lookup{} : lookupUnqualified(name->parts[0].symbol, ctx.scope, &params, 0, true);
             l.found == Found::Member && l.foundIn)
    {
      member = l.decl;
      for (Scope* at = ctx.scope; at && at != l.foundIn && !through; at = at->parent)
        if (at->kind == ScopeKind::Class && at->owner && isBaseScope(l.foundIn, at))
          through = selfType(at->owner);
    }
    if (!member)
      continue;
    if (const std::string denied = checkAccessUse(member, m, c, nullptr, context, through ? classScopeOf(through) : nullptr, instance, through,
                                                  isInstanceMember(member) ? through : nullptr);
        !denied.empty())
    {
      report(m->token, denied);
      return;
    }
  }
}

auto GlobalScope::Impl::namePartText(const NamePart& p) const -> std::string
{
  if (p.special == 1)
    return "~" + debugName(p.symbol);
  if (p.special == 2 && p.opToken < uint32_t(P::Count)) // (`operator=`, `operator[]`, an access error's name)
  {
    P op = P(p.opToken);
    return op == P::LBracket ? "operator[]" : op == P::LParen ? "operator()" : "operator" + std::string(punctuatorSpelling(op));
  }
  if (p.special == 2)
    return "operator";
  if (p.special == 3)
    return "a conversion operator";
  return debugName(p.symbol);
}

auto GlobalScope::Impl::accessName(Decl* d) -> std::string
{
  std::string name;
  switch (d->kind)
  {
    case NodeKind::ClassDecl: name = static_cast<ClassDecl*>(d)->name.empty() ? "(anonymous)" : namePartText(static_cast<ClassDecl*>(d)->name.last()); break;
    case NodeKind::FunctionDecl:
    {
      const QualifiedName& own = static_cast<FunctionDecl*>(d)->name;
      const Ty* conversion = !own.empty() && own.last().special == 3 ? declaredTypeOf(d, nullptr, 0) : nullptr;
      name = own.empty() ? "?"
             : conversion && conversion->kind == TyKind::Function && conversion->inner ? "operator " + types.toString(conversion->inner, &symbols)
                                                                                      : namePartText(own.last());
      break;
    }
    case NodeKind::VariableDecl: name = static_cast<VariableDecl*>(d)->name.empty() ? "?" : namePartText(static_cast<VariableDecl*>(d)->name.last()); break;
    case NodeKind::EnumDecl: name = static_cast<EnumDecl*>(d)->name.empty() ? "(anonymous enum)" : namePartText(static_cast<EnumDecl*>(d)->name.last()); break;
    case NodeKind::UsingAliasDecl: name = debugName(static_cast<UsingAliasDecl*>(d)->name); break;
    case NodeKind::UsingNameDecl: name = static_cast<UsingNameDecl*>(d)->name.empty() ? "?" : namePartText(static_cast<UsingNameDecl*>(d)->name.last()); break;
    case NodeKind::EnumeratorDecl: name = debugName(static_cast<EnumeratorDecl*>(d)->name); break;
    default: name = "?"; break;
  }
  for (Decl* p = d->parent; p && p->kind == NodeKind::ClassDecl; p = p->parent)
    name = (static_cast<ClassDecl*>(p)->name.empty() ? std::string("(anonymous)") : namePartText(static_cast<ClassDecl*>(p)->name.last())) + "::" + name;
  return name;
}

auto GlobalScope::Impl::accessGroup(const ParsedFile* file) -> const char*
{
  if (!file)
    return "game";
  if (file->isLibrary)
    return "stdlib";
  std::string path = file->path;
  std::transform(path.begin(), path.end(), path.begin(), [](char c) { return c == '/' ? '\\' : char(std::tolower(uint8_t(c))); });
  return path.find("\\tests\\") != std::string::npos || path.find("\\unittest++\\") != std::string::npos ? "tests" : "game";
}

auto GlobalScope::Impl::labelAudienceHolds(const Decl* member, const Decl* code) -> bool
{
  const ParsedFile* from = code ? code->file : nullptr;
  if (!member->labelAudience || !from || !member->file)
    return false;
  if (member->labelAudience == AUDIENCE_List)
  {
    const Audience* list = member->file->audienceLists[member->audienceList - 1].audience;
    return list && listOpenTo(list, codePlaceOf(code));
  }
  if (member->labelAudience == AUDIENCE_File)
    return from == member->file || from->path == member->file->path; // (a compile server's file parsed again is the same file)
  const Audience* a = member->file->audience;
  if (member->labelAudience == AUDIENCE_Library)
    while (a && a->wider)
      a = a->wider;
  return a && a->holds(from->audience);
}

auto GlobalScope::Impl::labelAudienceShown(const Decl* member) -> std::string
{
  if (!member->file)
    return {};
  if (member->labelAudience == AUDIENCE_List)
    return member->file->audienceLists[member->audienceList - 1].shown;
  if (member->labelAudience == AUDIENCE_File)
    return member->file->path;
  const Audience* a = member->file->audience;
  if (member->labelAudience == AUDIENCE_Library)
    while (a && a->wider)
      a = a->wider;
  return a ? a->shown() : std::string();
}

auto GlobalScope::Impl::closesMembers(Scope* cls, int depth) -> bool
{
  if (!cls || cls->kind != ScopeKind::Class || !cls->owner || cls->owner->kind != NodeKind::ClassDecl)
    return false;
  if (const uint8_t known = cls->closedMembers.load(std::memory_order_relaxed))
    return known == 2;
  if (depth > maxNestedLevels)
    return true;
  const auto* c = static_cast<const ClassDecl*>(cls->owner);
  ensureBases(cls, depth);
  // (a base that only an instance's arguments give, or a specialization that they pick, may have any)
  bool closed = cls->baseScopes.size() < cls->baseTypes.size();
  for (const ClassDecl::Base& b : c->bases)
    closed = closed || !publicBase(c, b);
  for (const Decl* m : c->members)
    closed = closed || (m && m->kind == NodeKind::UsingNameDecl && (m->access == Access::Private || m->access == Access::Protected));
  for (size_t i = 0; i < cls->baseScopes.size(); ++i)
  {
    const Decl* base = cls->baseScopes[i]->owner;
    closed = closed || (cls->baseScopeDependent[i] && base && (base->attributes & ATTR_Specialized)) || closesMembers(cls->baseScopes[i], depth + 1);
  }
  cls->closedMembers.store(closed ? 2 : 1, std::memory_order_relaxed);
  return closed;
}

auto GlobalScope::Impl::ownNameIn(const Decl* used, Scope* naming) -> bool
{
  return used->kind == NodeKind::ClassDecl && naming && used->ownScope && (naming == used->ownScope || isBaseScope(used->ownScope, naming));
}

auto GlobalScope::Impl::openToOwnCode(Access access, Decl* owner, const Ty* of, const std::vector<Scope*>& context, const Ty* self, const FunctionDecl* fn,
                                      const Ty* object) -> bool
{
  for (Scope* s : context)
    if (s == owner->ownScope && !anotherInstance(of, self, fn)) // (two instances of a class template are two classes)
      return true;
  if (access != Access::Protected)
    return false;
  const bool instance = of && !types.isDependent(of);
  of = of && !types.isDependent(of) ? of : types.classType(owner, {});
  Scope* objectScope = object && !types.isDependent(object) ? classScopeOf(object) : nullptr;
  for (Scope* s : context)
  {
    // A base reached through a class template's instance, which the scopes do not link
    // (`class ConditionDragPane : public DragPaneWidget<...>` naming Widget's members): as types. The member's class a
    // template too (any instance of it), as one a template's parameter names: `class CYapfT : public Ttypes::PfBase`,
    // PfBase CYapfBaseT<...>, whose protected members CYapfShip, derived from CYapfT<...>, names (OpenTTD's yapf_ship;
    // until 2026-12-02 only a class that is no template was looked for so).
    if (const Ty* own = instance && s->owner && !effectiveParams(s->owner).empty() ? instanceAround(s->owner, self, fn) : nullptr; own && !types.isDependent(own))
    {
      if (isBaseClass(of, own) && (!objectScope || object == own || isBaseClass(own, object)))
        return true;
      continue;
    }
    const Ty* cls = s->owner && s->owner->kind == NodeKind::ClassDecl && s->owner->templateParams.empty() ? types.classType(s->owner, {}) : nullptr;
    if (!isBaseScope(owner->ownScope, s) && !(cls && isBaseClass(of, cls)))
      continue;
    if (!objectScope || objectScope == s || isBaseScope(s, objectScope) || (cls && isBaseClass(cls, object)))
      return true;
  }
  // In an instance of a class template whose base its arguments choose (`class DragPaneWidget :
  // public WidgetType` naming agui::Layout's members as an instance with WidgetType a Table).
  return self && !types.isDependent(self) && isBaseClass(of, self) && (!objectScope || object == self || isBaseClass(self, object));
}

auto GlobalScope::Impl::accessOf(Decl* used, FunctionDecl* fn, const std::vector<Scope*>& context, Scope* naming, const Ty* self,
                                 const Ty* namingType, const Decl* from, const Ty* object) -> AccessDecision
{
  if (!from)
    from = fn;
  const AccessDecision open;
  const bool enumerator = used->kind == NodeKind::EnumeratorDecl && used->parent && used->parent->kind == NodeKind::EnumDecl;
  Decl* member = enumerator ? used->parent : used; // an enumerator is as accessible as its enum
  const bool isPublic = (member->access != Access::Private && member->access != Access::Protected) || (member->flags & DF_Friend);
  const bool closed = naming && closesMembers(naming); // (a base or a using-declaration between them that is not public)
  if ((isPublic && !closed) || ownNameIn(used, naming))
    return open;
  // A class's debugValue, the debugger's expression (design.md 26), names any member, its bases' private ones
  // too: the debugger sees them all, and a view reads them without the functions that guard them (kovarex,
  // 2026-11-13: Targeter's view reads its base's target, not get() with its assert).
  if (fn && !fn->name.empty() && owningClassOf(fn) && namePartText(fn->name.last()) == "debugValue")
    return open;
  Decl* owner = owningClassOf(member);
  const bool ofClass = owner && owner->kind == NodeKind::ClassDecl && owner->ownScope && !static_cast<ClassDecl*>(owner)->isClosure;
  // (`enum class Enum {...}; public: using enum Enum;`: the enumerators are members of the using-declaration's class, as
  // accessible as it is, whatever the enumeration's own access and wherever it is declared)
  Scope* const enumerators = enumerator ? member->ownScope : nullptr;
  Scope* const start = naming ? naming : ofClass ? owner->ownScope : nullptr;
  if (!ofClass && !(enumerators && start))
    return open;
  const bool inherited = enumerators ? start != nullptr : naming && naming != owner->ownScope;
  if (isPublic && !inherited)
    return open;
  // `public: using A::twice;` in the class the name is looked up in: the name is as accessible as the
  // using-declaration is ([namespace.udecl] 19, [class.access.base] 5); until 2026-11-10 a protected
  // base member made public so was refused (thread A's battery). Not a constructor's: one inherited by
  // `using Base::Base;` is as accessible as the base's, the using-declaration's own access ignored.
  // Also one in a class between the naming class and the member's: `class C : public M` naming B's protected get, M's
  // `public: using B::get;` making it public in M, and so in C (usingsOnPath; until 2026-12-01 only the naming class's
  // was seen, `c.get()` an error), and an operator's, by its symbol (functionSymbol: `public: using B::operator[];`
  // was not seen at all, the name part of an operator having no symbol of its own).
  // (and an enumerator's, by its own name, and a type's: until 2026-12-22 neither, `T::Id` of `public: using Base::Id;`
  // with a protected Id was refused)
  // One that is not public closes a member that its class has public in the same way, `private: using Base::count;`: the lookup in
  // the naming class finds the nearest of them, not the member. (Until 2026-12-24 it closed nothing, silently.)
  const Ty* ownerType = namingType && ofClass ? baseOfClass(namingType, owner) : nullptr;
  if (!isPublic && !closed && ofClass && openToOwnCode(member->access, owner, ownerType, context, self, fn, object))
    return open;
  std::vector<std::pair<UsingNameDecl*, Scope*>> usings;
  if (const uint32_t symbol = inherited ? usingSymbol(used) : UINT32_MAX; symbol != UINT32_MAX)
    usingsOnPath(start, ofClass ? owner->ownScope : nullptr, symbol, usings, enumerators);
  for (auto [u, in] : usings)
    if (u->access == Access::Public || openToOwnCode(u->access, in->owner, namingType ? baseOfClass(namingType, in->owner) : nullptr, context, self, fn, object))
      return open;
  AccessDecision closest;
  for (auto [u, in] : usings)
    if (closest = grantedAccess(u, in->owner, fn, context, naming, self, namingType, from); closest.allowed)
      return closest;
  if (!usings.empty())
    return closest;
  if (isPublic || !ofClass || (closed && openToOwnCode(member->access, owner, ownerType, context, self, fn, object)))
    return open;
  return grantedAccess(member, owner, fn, context, naming, self, namingType, from);
}

auto GlobalScope::Impl::grantedAccess(Decl* member, Decl* owner, FunctionDecl* fn, const std::vector<Scope*>& context, Scope* naming, const Ty* self,
                                      const Ty* namingType, const Decl* from) -> AccessDecision
{
  AccessDecision a;
  const bool isProtected = member->access == Access::Protected;
  a.member = member;
  a.owner = owner;
  a.isProtected = isProtected;
  // A member under `private(package):` (design.md 15): the code of its audience may name it, beside its class's.
  if (labelAudienceHolds(member, from))
  {
    a.byAudience = true;
    return a;
  }
  // (owner's instance whose member is named, as the object's type has it: a friend its template's parameter names is the
  // argument's class)
  const Ty* ownerType = namingType ? baseOfClass(namingType, owner) : nullptr;
  a.grantedBy = grantingFriend(owner, fn, context, ownerType, self);
  if (!a.grantedBy && isProtected && naming && naming != owner->ownScope && naming->owner && naming->owner->kind == NodeKind::ClassDecl)
    a.grantedBy = grantingFriend(naming->owner, fn, context, namingType, self);
  // A friend of a class between the naming class and the member's (`allocator.trimEpoch` of a Binned2, in a friend of
  // its base Common, the member Common's base's protected one): the member is accessible named in that base, and so
  // through the class derived from it ([class.access.base] 5.4). Until 2026-11-22 refused: Unreal's
  // FMallocBinnedCommonUtils, a friend of TMallocBinnedCommon, reading FMallocBinnedCommonBase::MemoryTrimEpoch.
  if (!a.grantedBy && isProtected && naming && naming != owner->ownScope)
  {
    std::vector<Scope*> pending{naming};
    std::set<Scope*> seen;
    while (!pending.empty() && !a.grantedBy)
    {
      Scope* b = pending.back();
      pending.pop_back();
      if (!b || !seen.insert(b).second || seen.size() > 64)
        continue;
      ensureBases(b, 0);
      for (Scope* up : b->baseScopes)
        if (up && up != owner->ownScope && isBaseScope(owner->ownScope, up))
        {
          if (up->owner && up->owner->kind == NodeKind::ClassDecl)
            a.grantedBy = grantingFriend(up->owner, fn, context, namingType ? baseOfClass(namingType, up->owner) : nullptr, self);
          if (a.grantedBy)
            break;
          pending.push_back(up);
        }
    }
  }
  a.allowed = a.grantedBy != nullptr;
  return a;
}

auto GlobalScope::Impl::usingSymbol(Decl* member) const -> uint32_t
{
  if (member->flags & DF_Constructor)
    return UINT32_MAX;
  if (member->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(member)->name.empty())
    return functionSymbol(static_cast<FunctionDecl*>(member)->name);
  if (member->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(member)->name.empty())
    return static_cast<VariableDecl*>(member)->name.last().symbol;
  if (member->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(member)->name.empty())
    return static_cast<ClassDecl*>(member)->name.last().symbol;
  if (member->kind == NodeKind::EnumDecl && !static_cast<EnumDecl*>(member)->name.empty())
    return static_cast<EnumDecl*>(member)->name.last().symbol;
  return member->kind == NodeKind::UsingAliasDecl   ? static_cast<UsingAliasDecl*>(member)->name
         : member->kind == NodeKind::EnumeratorDecl ? static_cast<EnumeratorDecl*>(member)->name : UINT32_MAX;
}

auto GlobalScope::Impl::mayName(Decl* used, FunctionDecl* fn, const std::vector<Scope*>& context, Scope* naming, const Ty* self, const Ty* namingType,
                                const Decl* from, std::string* why, bool* unreached, const Ty* object) -> bool
{
  AccessDecision a = accessOf(used, fn, context, naming, self, namingType, from, object);
  const bool reached = !a.allowed || !namingType || reachesMember(namingType, used, fn, context, self, object);
  if (unreached)
    *unreached = !reached;
  if (why && !a.allowed)
    *why = accessName(a.member) + " is " + (a.isProtected ? "protected" : "private");
  else if (why && !reached)
    *why = accessName(used) + " is a member of a base of " + types.toString(namingType, &symbols) + " that is not accessible";
  return a.allowed && reached;
}

auto GlobalScope::Impl::usesEnumeration(Scope* cls, const Scope* enumeration, int depth) -> bool
{
  if (!cls || cls->kind != ScopeKind::Class || depth > maxNestedLevels)
    return false;
  if (!cls->usingEnums.empty())
  {
    ensureUsingEnums(cls, depth);
    if (cls->usingEnumState.load(std::memory_order_acquire) == 2 &&
        std::find(cls->usingEnumScopes.begin(), cls->usingEnumScopes.end(), enumeration) != cls->usingEnumScopes.end())
      return true;
  }
  ensureBases(cls, depth);
  return std::any_of(cls->baseScopes.begin(), cls->baseScopes.end(), [&](Scope* b) { return usesEnumeration(b, enumeration, depth + 1); });
}

auto GlobalScope::Impl::usingsOnPath(Scope* naming, Scope* owner, uint32_t symbol, std::vector<std::pair<UsingNameDecl*, Scope*>>& out,
                                     const Scope* enumeration) -> void
{
  auto namesEnumeration = [&](UsingNameDecl* u)
  {
    const LocalStack ofDeclaration(u);
    return enumeration && lookupQualified(u->name, lexicalScopeOf(u), &ofDeclaration, 0).scope == enumeration;
  };
  std::vector<Scope*> pending{naming};
  std::set<Scope*> seen;
  while (!pending.empty())
  {
    Scope* k = pending.back();
    pending.pop_back();
    if (!k || (k == owner && !enumeration) || !k->owner || k->owner->kind != NodeKind::ClassDecl || !seen.insert(k).second || seen.size() > 64)
      continue;
    const size_t before = out.size();
    for (Decl* m : membersRead(static_cast<ClassDecl*>(k->owner)))
      if (auto* u = m && m->kind == NodeKind::UsingNameDecl ? static_cast<UsingNameDecl*>(m) : nullptr;
          u && (u->isEnum ? namesEnumeration(u) : k != owner && u->name.parts.size() >= 2 && functionSymbol(u->name) == symbol))
        out.push_back({u, k});
    if (out.size() != before || k == owner)
      continue; // (it hides those of its bases)
    ensureBases(k, 0);
    for (Scope* up : k->baseScopes)
      if (up && (enumeration || (up != owner && isBaseScope(owner, up))))
        pending.push_back(up);
  }
}

auto GlobalScope::Impl::checkAccessUse(Decl* used, Node* at, Decl* d, FunctionDecl* fn, const std::vector<Scope*>& context, Scope* naming, const Ty* self,
                                       const Ty* namingType, const Ty* object) -> std::string
{
  AccessDecision a = accessOf(used, fn, context, naming, self, namingType, d, object);
  // A member of a base that this code may not name: `d.count` of a Derived whose Base with the count is private, `d.Base::count` too.
  Scope* objectScope = object ? classScopeOf(object) : nullptr;
  const bool unreached = a.allowed &&
                         ((namingType && naming && closesMembers(naming) && !reachesMember(namingType, used, fn, context, self, object)) ||
                          (namingType && objectScope && objectScope != naming && closesMembers(objectScope) && isBaseClass(namingType, object) &&
                           !baseAccessibleAt(object, namingType, fn, context, self))) &&
                         !(fn && !fn->name.empty() && namePartText(fn->name.last()) == "debugValue" && owningClassOf(fn)); // (as in accessOf)
  if (!unreached && (!a.member || ((a.byAudience || a.grantedBy) && !accessWarnings)))
    return {}; // (allowed, by a friend or an audience too, which --access-warnings alone tells of)
  Decl* member = a.member ? a.member : used;
  bool isProtected = a.isProtected;
  std::string where = locationOf(d->file, at->token);
  std::string name = accessName(member);
  Decl* f = a.grantedBy;
  std::string use = name + (unreached                 ? " is a member of a base of " + types.toString(types.unqualified(object ? object : namingType), &symbols) + " that is not accessible"
                            : isProtected             ? std::string(" is protected")
                            : member->labelAudience ? " is private to its class and to " + labelAudienceShown(member)
                                                    : std::string(" is private")) +
                    ", named in " + codeName(d);
  if (a.byAudience && !unreached)
  {
    std::lock_guard lock(accessMutex);
    accessAudienceUses.insert(where + ": note: " + use + ", which that audience allows");
    return {};
  }
  if (f && !unreached)
  {
    std::lock_guard lock(accessMutex);
    accessFriendUses.insert(where + ": note: " + use + ", which a friend " + (f->kind == NodeKind::ClassDecl ? "class" : "function") +
                            " declaration allows");
    accessFriendsUsed.insert(f);
    return {};
  }
  if (accessErrors)
  {
    Decl* const near = unreached ? nullptr : friendOfName(a.owner, fn, context);
    if (!near)
      return use;
    const NamePart& named = qualifiedNameOf(near)->last();
    return use + ", which is not the " + (named.special == 3 ? "conversion operator" : namePartText(named)) + " that the friend declaration at " +
           locationOf(near->file, near->token) + " names";
  }
  const char* kind = member->kind == NodeKind::VariableDecl     ? ((member->flags & DF_Static) ? "static data member" : "data member")
                     : member->kind == NodeKind::FunctionDecl   ? "function"
                     : member->kind == NodeKind::EnumDecl && used != member ? "enumerator"
                                                                : "type";
  std::string message = where + ": warning: " + use;
  std::lock_guard lock(accessMutex);
  accessViolations.emplace(std::move(message), AccessViolation{accessGroup(d->file), isProtected, kind});
  return use;
}

auto GlobalScope::Impl::codeName(Decl* d) -> std::string
{
  if (d->kind != NodeKind::FunctionDecl)
    return d->kind == NodeKind::StaticAssertDecl     ? "a static_assert"
           : d->kind == NodeKind::FriendDecl         ? "a friend declaration"
           : d->kind == NodeKind::DeductionGuideDecl ? "a deduction guide"
                                                     : accessName(d);
  const auto* f = static_cast<const FunctionDecl*>(d);
  Decl* cls = owningClassOf(d);
  if (!cls)
    return "the function " + accessName(d);
  // (with its class also where it is defined outside it)
  return f->parent != cls && !f->name.empty() ? accessName(cls) + "::" + accessName(d) : accessName(d);
}

auto GlobalScope::Impl::arrowObject(const Ty* t, int depth) -> const Ty*
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!t || depth > maxArrowChain)
    return nullptr;
  if (t->kind == TyKind::Pointer)
    return t->inner;
  Scope* cls = t->kind == TyKind::Class && !types.isDependent(t) ? classScopeOf(t) : nullptr;
  Lookup arrow;
  if (!cls || !lookupInScope(cls, opSymbols[uint32_t(P::Arrow)], arrow, 0) || !arrow.decl || arrow.decl->kind != NodeKind::FunctionDecl)
    return nullptr;
  Subst subst = substFor(t);
  const Ty* ft = declaredTypeOf(arrow.decl, subst.empty() ? nullptr : &subst, 0);
  if (!ft || ft->kind != TyKind::Function || !ft->inner || !ft->inner->isKnown() || containsAuto(ft->inner))
    return nullptr;
  return arrowObject(ft->inner, depth + 1);
}

auto GlobalScope::Impl::usedAt(Node* n, const NamingClasses& through, const Ty* self, const ProbedOperatorCalls* probed) -> NamedAt
{
  NamedAt at;
  auto qualified = [&]
  {
    if (auto it = through.classes.find(n); it != through.classes.end())
    {
      at.type = it->second;
      at.naming = !types.isDependent(at.type) ? classScopeOf(at.type) : at.type->decl ? at.type->decl->ownScope : nullptr;
    }
  };
  if (n->kind == NodeKind::NameExpr || n->kind == NodeKind::NamedType)
  {
    if (through.ofEnumeration.count(n))
      return at;
    qualified();
    at.used = n->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(n)->resolved : static_cast<NamedType*>(n)->resolved;
    return at;
  }
  // Through the class of an object: under self's arguments where its type is dependent.
  auto throughObject = [&](const Ty* object)
  {
    // `this.elements.Num()` in a class template's body, elements an Array<T> whose `public: using SuperType::Num;`
    // makes its base's protected Num public: the object's class under the instance's arguments (self's), else the
    // template's own (the walk of an instance named the member in the template's body; without a naming class
    // the using-declaration was not seen, "Base::Num is protected", Unreal's TSet naming TSparseArray's Num).
    if (object && object->kind == TyKind::Class && types.isDependent(object) && self && self->kind == TyKind::Class && !types.isDependent(self))
      if (Subst s = substFor(self); !s.empty())
        if (const Ty* bound = substitute(object, s); bound && !types.isDependent(bound))
          object = bound;
    if (!object || object->kind != TyKind::Class)
      return;
    at.type = at.object = object;
    at.naming = !types.isDependent(object) ? classScopeOf(object) : object->decl ? object->decl->ownScope : nullptr;
  };
  // An operator that calls a function (`a = b` of a class's operator=, `a < b`, `-a`): that function, whose access C++
  // checks as a named one's once overload resolution has chosen it ([over.match.oper], [class.access] 4), a member named
  // through its left operand's class. Until 2026-12-01 none was checked: `a = b` of a private operator= compiled, and a
  // requirement calling one was satisfied, std::isAssignable true where C++ answers false (an if constexpr on it taking
  // its other branch, silently). A comparison C++ rewrites (`a != b` as `!(a == b)`, `a > b` as `(a <=> b) > 0`, `3 == id`
  // as `id == 3`, its member named through the right operand's class) names the operator== or operator<=> it calls through
  // in a requirement's probe, which keeps it (no walk records it on the node): until 2026-12-01 a requirement comparing
  // through a private one was met.
  if (n->kind == NodeKind::BinaryExpr || n->kind == NodeKind::UnaryExpr)
  {
    bool binary = n->kind == NodeKind::BinaryExpr;
    OperatorCall call = binary ? static_cast<BinaryExpr*>(n)->call : static_cast<UnaryExpr*>(n)->call;
    FunctionDecl* callee = binary ? static_cast<BinaryExpr*>(n)->callee : static_cast<UnaryExpr*>(n)->callee;
    bool member = binary ? static_cast<BinaryExpr*>(n)->calleeMember : static_cast<UnaryExpr*>(n)->calleeMember;
    bool reversed = false;
    if (call != OperatorCall::Function || !callee)
    {
      auto it = probed ? probed->find(n) : ProbedOperatorCalls::const_iterator();
      if (!probed || it == probed->end())
        return at;
      callee = it->second.function;
      member = it->second.member;
      reversed = it->second.reversed;
    }
    Expr* object = !binary ? static_cast<UnaryExpr*>(n)->operand : reversed ? static_cast<BinaryExpr*>(n)->rhs : static_cast<BinaryExpr*>(n)->lhs;
    if (member && object && object->ty && object->ty->isKnown())
      throughObject(types.unqualified(types.stripRef(object->ty)));
    at.used = callee;
    return at;
  }
  // An object's operator[] or operator() (`box[1]`, `box(2)`): the member function its walk chose, named through the
  // object's class, as an operator's ([over.sub], [over.call]). Until 2026-12-01 neither was checked: both compiled of a
  // private one, and a requirement subscripting or calling an object, std::isInvocable too, was met where C++ has it unmet.
  if (n->kind == NodeKind::IndexExpr || n->kind == NodeKind::CallExpr)
  {
    bool index = n->kind == NodeKind::IndexExpr;
    FunctionDecl* callee = index ? static_cast<IndexExpr*>(n)->callee : static_cast<CallExpr*>(n)->callOperator;
    if (!callee)
    {
      auto it = probed ? probed->find(n) : ProbedOperatorCalls::const_iterator();
      if (!probed || it == probed->end())
        return at;
      callee = it->second.function;
    }
    Expr* object = index ? static_cast<IndexExpr*>(n)->base : static_cast<CallExpr*>(n)->callee;
    if (object && object->ty && object->ty->isKnown())
      throughObject(types.unqualified(types.stripRef(object->ty)));
    at.used = callee;
    return at;
  }
  if (n->kind != NodeKind::MemberExpr)
    return at;
  auto* m = static_cast<MemberExpr*>(n);
  // `object.[m]` reads the member its descriptor names, whatever its access: members(T) and ownMembers(T) list private
  // and protected fields, and the descriptor is the permission (design.md 8.3; kovarex, 2026-11-25, the prototype
  // explorer reading every class's own members from Values)
  if (m->dynamicMember)
    return at;
  if (const Ty* object = m->resolved && m->base && m->base->ty && m->base->ty->isKnown() ? types.stripRef(m->base->ty) : nullptr)
  {
    if (m->op == P::Arrow)
      object = arrowObject(object);
    throughObject(object ? types.unqualified(types.stripRef(object)) : nullptr);
  }
  if (m->member.qualified()) // `o.Base::x`
    qualified();
  at.used = m->resolved;
  return at;
}

auto GlobalScope::Impl::ObjectOfName::visit(const Node* n) -> void
{
  if (n->kind == NodeKind::UnaryExpr && !static_cast<const UnaryExpr*>(n)->isKeyword && P(static_cast<const UnaryExpr*>(n)->op) == P::Amp)
    addressed = static_cast<const UnaryExpr*>(n)->operand;
}

auto GlobalScope::Impl::ObjectOfName::complete(const Node* n, const Decl* member, NamedAt& at) const -> void
{
  if (!isInstanceMember(member) || (member->flags & DF_Constructor))
    at.object = nullptr;
  else if (at.type && (n->kind == NodeKind::NameExpr || n->kind == NodeKind::NamedType)) // (a type to the parser: `sizeof(Base::count)`)
    at.object = own && n != addressed ? own : at.type;
}

auto GlobalScope::Impl::thisClassIn(Decl* d, const Ty* self) -> const Ty*
{
  Decl* cls = (d->kind == NodeKind::FunctionDecl || d->kind == NodeKind::VariableDecl) && !(d->flags & DF_Static) ? owningClassOf(d) : nullptr;
  if (!cls || cls->kind != NodeKind::ClassDecl)
    return nullptr;
  return self && self->decl == cls ? self : selfType(cls);
}

auto GlobalScope::Impl::namesOnlyAccessible(Node* n, FunctionDecl* fn, const std::vector<Scope*>& context, const Ty* self,
                                            const NamingClasses& through, const ProbedOperatorCalls* probed, const Decl* from,
                                            std::string* why) -> bool
{
  bool accessible = true;
  Decl* code = fn ? fn : const_cast<Decl*>(from);
  ObjectOfName alone{code ? thisClassIn(code, self) : nullptr};
  forEachNode(n, [&](Node* node)
  {
    if (!accessible)
      return;
    if (auto it = through.others.find(node); it != through.others.end())
      for (const NamingClasses::Part& part : it->second)
        accessible = accessible && mayName(part.member, fn, context, part.through ? classScopeOf(part.through) : nullptr, self, part.through, from, why);
    alone.visit(node);
    NamedAt at = usedAt(node, through, self, probed);
    alone.complete(node, throughUsing(at.used, 0), at);
    if (accessible && at.used)
      accessible = mayName(at.used, fn, context, at.naming, self, at.type, from, why, nullptr, at.object);
    if (accessible)
      accessible = convertsOnlyAccessibly(node, fn, context, self, probed);
  });
  return accessible;
}

auto GlobalScope::Impl::selfUnder(const TypeContext& ctx) -> const Ty*
{
  Decl* cls = ctx.scope ? enclosingClassDecl(ctx.scope) : nullptr;
  if (!cls || cls->kind != NodeKind::ClassDecl)
    return nullptr;
  return ctx.subst ? substitute(selfType(cls), *ctx.subst) : selfType(cls);
}

auto GlobalScope::Impl::expressionAccessible(Expr* e, Decl* code, const TypeContext& ctx, FormingNote* note, const Ty** type) -> bool
{
  std::string why = constWhy();
  Expr* typed = nullptr;
  NamingClasses through;
  const Ty* t = typeOfSignatureExpression(e, ctx, &typed, nullptr, true, &through);
  if (type)
    *type = t;
  constWhy() = why;
  if (!typed)
    return true;
  std::vector<Scope*> context;
  accessContext(code, context);
  return namesOnlyAccessible(typed, code->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(code) : functionAround(code), context, selfUnder(ctx),
                             through, nullptr, code, note ? &note->why : nullptr);
}

auto GlobalScope::Impl::memberNamedAt(const QualifiedName& name, uint32_t token, size_t part, const TypeContext& ctx, int depth, const Ty*& through)
  -> Decl*
{
  through = nullptr;
  const uint32_t symbol = name.parts[part].symbol;
  if (symbol == UINT32_MAX || (part == 0 && !name.typeQualifier))
    return nullptr;
  QualifiedName upTo = name;
  upTo.parts.count = uint32_t(part + 1);
  NamedType written{};
  const Ty* q = convertType(writtenQualifier(upTo, token, written), ctx, depth + 1);
  q = q ? types.unqualified(types.stripRef(q)) : nullptr;
  if (!q || q->kind != TyKind::Class || types.isDependent(q) || !classScopeOf(q))
    return nullptr;
  through = q;
  return memberNamedIn(q, symbol, depth);
}

auto GlobalScope::Impl::memberNamedIn(const Ty* cls, uint32_t symbol, int depth) -> Decl*
{
  Scope* inside = symbol == UINT32_MAX || types.isDependent(cls) ? nullptr : classScopeOf(cls);
  if (!inside)
    return nullptr;
  Lookup member;
  lookupMember(inside, symbol, member, depth + 1);
  if (member.found == Found::No)
    lookupThroughBaseInstances(cls, symbol, member, depth + 1);
  return member.found == Found::No ? nullptr : member.decl;
}

auto GlobalScope::Impl::nameAccessible(const QualifiedName& name, uint32_t token, Decl* code, const Subst* naming, const TypeContext& ctx, int depth,
                                       FormingNote* note) -> bool
{
  bool decided = !naming || (name.typeQualifier && mentionsBound(name.typeQualifier, *naming));
  for (size_t p = 0; p < name.parts.size(); ++p)
  {
    const Ty* through = nullptr;
    if (Decl* member = decided ? memberNamedAt(name, token, p, ctx, depth, through) : nullptr; member && member->kind != NodeKind::FunctionDecl)
    {
      std::vector<Scope*> context;
      accessContext(code, context);
      bool unreached = false;
      if (!mayName(member, code->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(code) : nullptr, context, classScopeOf(through),
                   selfUnder(ctx), through, code, note ? &note->why : nullptr, &unreached))
      {
        if (note)
          note->unreached = unreached;
        if (!unreached || !note || !note->throughBases)
          return false;
      }
    }
    NamedType one{};
    one.kind = NodeKind::NamedType;
    one.name.parts = Span<NamePart>{name.parts.data + p, 1};
    decided = decided || mentionsBound(&one, *naming);
  }
  return true;
}

auto GlobalScope::Impl::constantAccessible(Node* value, const Ty* made, Decl* code, const TypeContext& ctx, int depth, FormingNote* note) -> bool
{
  Expr* e = value->kind == NodeKind::FunctionType ? static_cast<FunctionType*>(value)->asCall
            : value->kind == NodeKind::ArrayType  ? static_cast<ArrayType*>(value)->asIndex
            : uint8_t(value->kind) > uint8_t(NodeKind::PackType) ? static_cast<Expr*>(value) : nullptr;
  if (!code)
    return true;
  // `&T::info`, `T::info`: of the functions of the name the one that the parameter's type chose (templateArgument).
  auto* address = e && e->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(e)->isKeyword && P(static_cast<UnaryExpr*>(e)->op) == P::Amp
                    ? static_cast<UnaryExpr*>(e)->operand : nullptr;
  const QualifiedName* chosen = !made || made->kind != TyKind::Value || !made->decl ? nullptr
                                : address && address->kind == NodeKind::NameExpr    ? &static_cast<NameExpr*>(address)->name
                                : value->kind == NodeKind::NamedType && made->decl->kind == NodeKind::FunctionDecl ? &static_cast<NamedType*>(value)->name
                                                                                                                   : nullptr;
  if (chosen)
  {
    const Ty* through = nullptr;
    memberNamedAt(*chosen, value->token, chosen->parts.size() - 1, ctx, depth, through);
    std::vector<Scope*> context;
    accessContext(code, context);
    return mayName(made->decl, code->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(code) : nullptr, context,
                   through ? classScopeOf(through) : nullptr, selfUnder(ctx), through, code, note ? &note->why : nullptr) &&
           nameAccessible(*chosen, value->token, code, nullptr, ctx, depth, note);
  }
  if (!e)
    return true; // (a name read as a type: writtenForms looks at it as at one)
  // The names of constants and types alone (`Traits<T>::small == 1 && std::isSame<T, U>`) are looked up; what else there is
  // needs the expression's types: which function a call or a name takes, an object's members, operators and conversions, and
  // each element of an expansion.
  bool typed = false;
  std::vector<Node*> names;
  forEachNode(e, [&](Node* x) {
    const QualifiedName* name = x->kind == NodeKind::NameExpr ? &static_cast<NameExpr*>(x)->name : x->kind == NodeKind::NamedType ? &static_cast<NamedType*>(x)->name : nullptr;
    if (name && (name->parts.size() > 1 || name->typeQualifier))
      names.push_back(x);
    typed = typed || !(name || isTypeNode(x) || x->kind == NodeKind::ParenExpr || x->kind == NodeKind::LiteralExpr || x->kind == NodeKind::SizeofExpr ||
                       x->kind == NodeKind::BinaryExpr || x->kind == NodeKind::ConditionalExpr ||
                       (x->kind == NodeKind::UnaryExpr && (static_cast<UnaryExpr*>(x)->isKeyword || P(static_cast<UnaryExpr*>(x)->op) != P::Ellipsis)));
  });
  for (Node* x : names)
  {
    if (typed)
      break;
    const QualifiedName& name = x->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(x)->name : static_cast<NamedType*>(x)->name;
    const Ty* through = nullptr;
    Decl* member = memberNamedAt(name, x->token, name.parts.size() - 1, ctx, depth, through);
    if (member && (member->kind == NodeKind::VariableDecl || member->kind == NodeKind::UsingNameDecl))
    {
      const Subst qs = memberSubst(through, member->parent ? member->parent->ownScope : nullptr, depth);
      const Ty* t = member->kind == NodeKind::VariableDecl ? declaredTypeOf(member, &qs, depth + 1) : nullptr;
      t = t ? types.unqualified(types.stripRef(t)) : nullptr;
      typed = !t || !(t->isArithmetic() || t->kind == TyKind::Bool || t->kind == TyKind::Enum || t->kind == TyKind::Pointer);
    }
    else
      typed = member && member->kind == NodeKind::FunctionDecl;
    if (!typed && !nameAccessible(name, x->token, code, nullptr, ctx, depth, note))
      return false;
  }
  return !typed || names.empty() || expressionAccessible(e, code, ctx, note);
}

auto GlobalScope::Impl::baseAccessibleAt(const Ty* derived, const Ty* base, FunctionDecl* fn, const std::vector<Scope*>& context, const Ty* self,
                                         const Ty* instance) -> bool
{
  std::optional<bool> reached = publicBaseOf(derived, base, 0);
  if (!reached || *reached)
    return true;
  base = types.unqualified(types.stripRef(base));
  std::vector<std::pair<const Ty*, ClassDecl*>> way; // (from derived down to the class whose bases are looked at)
  auto open = [&](Access access) // (to a base of the last of them)
  {
    const auto& [c, def] = way.back();
    if (access == Access::Public || openToOwnCode(access, def, c, context, self, fn, instance) || grantingFriend(def, fn, context, c, self))
      return true;
    // (a friend of a class deriving from it may name what is protected in it)
    for (size_t i = 0; access == Access::Protected && i + 1 < way.size(); ++i)
      if (grantingFriend(way[i].second, fn, context, way[i].first, self))
        return true;
    return false;
  };
  auto reaches = [&](auto& next, const Ty* c) -> bool
  {
    if (c == base)
      return true;
    ClassDecl* def = c->kind == TyKind::Class && !types.isDependent(c) ? classDefinition(c) : nullptr;
    std::vector<const Ty*> bases;
    std::vector<Access> accesses;
    if (!def || !def->ownScope || way.size() > 64 || !directBases(c, def, bases, &accesses))
      return true;
    way.push_back({c, def});
    bool found = false;
    for (size_t i = 0; i < bases.size() && !found; ++i)
      if (const Ty* u = types.unqualified(bases[i]); u == base || (u->kind == TyKind::Class && isBaseClass(base, u)))
        found = open(accesses[i]) && next(next, u);
    way.pop_back();
    return found;
  };
  return reaches(reaches, types.unqualified(types.stripRef(derived)));
}

auto GlobalScope::Impl::addUnnamed(FunctionDecl* f, const Ty* object, std::vector<NamingClasses::Unnamed>& out, const Ty* base) -> void
{
  object = object ? types.unqualified(types.stripRef(object)) : nullptr;
  base = base ? types.unqualified(base) : nullptr;
  if (!f || !object || object->kind != TyKind::Class || types.isDependent(object) || (base && (base->kind != TyKind::Class || types.isDependent(base))))
    return;
  // (a constructor is named in its own class, whatever the using-declaration that inherits it, [namespace.udecl] 19)
  const bool closed = f->access == Access::Private || f->access == Access::Protected ||
                      (!(f->flags & DF_Constructor) && !base && owningClassOf(f) != object->decl && closesMembers(classScopeOf(object)));
  if (NamingClasses::Unnamed used{f, object, base}; closed && std::find(out.begin(), out.end(), used) == out.end())
    out.push_back(used);
}

auto GlobalScope::Impl::addDestroyed(const Ty* t, std::vector<NamingClasses::Unnamed>& out, const Ty* object) -> void
{
  while (t && t->kind == TyKind::Array && t->inner)
    t = t->inner;
  t = t ? types.unqualified(t) : nullptr;
  if (!t || t->kind != TyKind::Class || !t->isKnown() || t->isBraceList() || types.isDependent(t) || mentionsUnknown(t) || !closesEnd(t))
    return;
  ClassDecl* def = classDefinition(t);
  if (FunctionDecl* d = def ? eligibleDestructor(def, t) : nullptr; d && !(d->flags & DF_Delete) && (d->access == Access::Private || d->access == Access::Protected))
    addUnnamed(d, object ? object : t, out, object ? t : nullptr);
  else if (NamingClasses::Unnamed used{nullptr, t, nullptr, true}; std::find(out.begin(), out.end(), used) == out.end())
    out.push_back(used);
}

auto GlobalScope::Impl::addUnnamedBase(const Ty* derived, const Ty* base, std::vector<NamingClasses::Unnamed>& out) -> bool
{
  derived = types.unqualified(derived);
  base = types.unqualified(base);
  if (derived == base || derived->kind != TyKind::Class || base->kind != TyKind::Class || types.isDependent(derived) || types.isDependent(base) ||
      !isBaseClass(base, derived))
    return false;
  const std::optional<bool> open = closesMembers(classScopeOf(derived)) ? publicBaseOf(derived, base, 0) : std::nullopt;
  if (NamingClasses::Unnamed used{nullptr, derived, base}; open && !*open && std::find(out.begin(), out.end(), used) == out.end())
    out.push_back(used);
  return true;
}

auto GlobalScope::Impl::closesConstruction(const Ty* t, ClassDecl* def, int depth) -> bool
{
  for (Decl* m : membersRead(def))
  {
    if (m && m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor) && (m->access == Access::Private || m->access == Access::Protected))
      return true;
    auto* u = m && m->kind == NodeKind::UsingNameDecl ? static_cast<UsingNameDecl*>(m) : nullptr;
    if (!u || !inheritsConstructors(u, def))
      continue;
    // (each as accessible as it is in the base, [namespace.udecl] 19; a base that is not known may close one)
    const Ty* base = depth < maxNestedLevels ? inheritedConstructorBase(def, t, u, 0) : nullptr;
    ClassDecl* own = base ? classDefinition(base) : nullptr;
    if (!own || closesConstruction(base, own, depth + 1))
      return true;
  }
  return false;
}

auto GlobalScope::Impl::closesPartsUncached(const Ty* t) -> bool
{
  ClassDecl* def = classDefinition(t);
  std::vector<const Ty*> parts;
  if (!def || !subobjectTypes(t, def, parts))
    return false;
  return std::any_of(parts.begin(), parts.end(), [&](const Ty* p)
  {
    if (p->isReference())
      return true;
    while (p->kind == TyKind::Array && p->inner)
      p = p->inner;
    p = types.unqualified(p);
    ClassDecl* own = p->kind == TyKind::Class ? classDefinition(p) : nullptr;
    return own && (closesConstruction(p, own) || closesEnd(p) || traitValue("isDefaultConstructible", {p}) == std::optional<bool>(false) ||
                   (aggregateClass(p) == std::optional<bool>(true) && closesParts(p)));
  });
}

auto GlobalScope::Impl::closesConversion(const Ty* t, int depth) -> bool
{
  ClassDecl* def = t && t->kind == TyKind::Class ? classDefinition(t) : nullptr;
  if (!def || depth > maxNestedLevels)
    return false;
  for (const Decl* m : membersRead(def))
    if (m && m->kind == NodeKind::FunctionDecl && (m->flags & DF_Conversion) && (m->access == Access::Private || m->access == Access::Protected))
      return true;
  std::vector<const Ty*> bases;
  directBases(t, def, bases);
  return std::any_of(bases.begin(), bases.end(), [&](const Ty* b) { return closesConversion(types.unqualified(types.stripRef(b)), depth + 1); });
}

auto GlobalScope::Impl::closesConvertedUncached(const Ty* t, int depth) -> bool
{
  ClassDecl* def = t && t->kind == TyKind::Class ? classDefinition(t) : nullptr;
  if (!def || depth > maxNestedLevels)
    return false;
  const Subst args = substFor(t);
  for (Decl* m : membersRead(def))
  {
    if (!m || m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Conversion))
      continue;
    if (m->access == Access::Private || m->access == Access::Protected)
      return true;
    // (a template's gives the very type that is asked for, which the asker judges)
    const Ty* fn = m->templateParams.empty() ? declaredTypeOf(m, args.empty() ? nullptr : &args, 0) : nullptr;
    if (fn && fn->kind == TyKind::Function && closesUses(fn->inner))
      return true;
  }
  std::vector<const Ty*> bases;
  directBases(t, def, bases);
  return std::any_of(bases.begin(), bases.end(), [&](const Ty* b) { return closesConvertedUncached(types.unqualified(types.stripRef(b)), depth + 1); });
}

auto GlobalScope::Impl::closesObjectUncached(const Ty* t) -> bool
{
  ClassDecl* def = classDefinition(t);
  return def && (closesConstruction(t, def) || closesConversion(t) || closesEnd(t));
}

auto GlobalScope::Impl::closesUses(const Ty* t) -> bool
{
  t = t && t->isKnown() ? types.unqualified(types.stripRef(t)) : nullptr;
  const bool pointer = t && t->kind == TyKind::Pointer && t->inner;
  t = pointer ? types.unqualified(t->inner) : t;
  if (!t || t->kind != TyKind::Class || t->isBraceList() || types.isDependent(t) || mentionsUnknown(t))
    return false;
  return closesMembers(classScopeOf(t)) || (!pointer && closesObject(t));
}

auto GlobalScope::Impl::closesArguments(const Ty* fnTy, const std::vector<const Ty*>& given) -> bool
{
  auto closes = [&](const Ty* t) { return closesUses(t); };
  return std::any_of(given.begin(), given.end(), closes) || std::any_of(fnTy->args.begin(), fnTy->args.end(), closes);
}

auto GlobalScope::Impl::usedUnnamed(const Ty* given, const Ty* to, bool direct, std::vector<NamingClasses::Unnamed>& out, int depth) -> void
{
  if (!given || !to || depth > 4 || !given->isKnown() || !to->isKnown() || types.isDependent(given) || types.isDependent(to))
    return;
  const Ty* from = types.unqualified(types.stripRef(given));
  const Ty* target = types.unqualified(types.stripRef(to));
  if (from->kind != TyKind::Class && target->kind != TyKind::Class && target->kind != TyKind::Pointer && target->kind != TyKind::MemberPointer)
    return; // (numbers and enumerations alone)
  if (mentionsUnknown(given) || mentionsUnknown(to))
    return;
  const Ty* pointer = types.decay(from); // (an array: the pointer to its first element)
  if (pointer->kind == TyKind::Pointer && target->kind == TyKind::Pointer && pointer->inner && target->inner)
  {
    addUnnamedBase(pointer->inner, target->inner, out);
    return;
  }
  if (from->kind == TyKind::MemberPointer && target->kind == TyKind::MemberPointer && !from->args.empty() && !target->args.empty())
  {
    addUnnamedBase(target->args[0], from->args[0], out); // (a member of the base as one of the derived class)
    return;
  }
  ClassDecl* made = target->kind == TyKind::Class && !target->isBraceList() ? classDefinition(target) : nullptr;
  ClassDecl* converted = from->kind == TyKind::Class && !from->isBraceList() ? classDefinition(from) : nullptr;
  if (!made && !converted)
    return;
  const bool related = made && converted && (from == target || addUnnamedBase(from, target, out));
  if (related && (to->isReference() || (from == target && !given->isReference())))
    return; // (bound to the object, or the object itself, [dcl.init] 17.6.1)
  const bool closed = made && closesObject(target) && (closesConstruction(target, made) || closesEnd(target));
  if (related && !closed)
    return;
  if (!related && !closed && !(converted && closesConverted(from)) &&
      !(converted && closesMembers(classScopeOf(from))) && !(pointer->kind == TyKind::Pointer && closesMembers(classScopeOf(pointer->inner))))
    return; // (nothing between the two that some code may not use)
  using By = GlobalScope::ObjectFrom::By;
  const Ty* object = conversionObject(given);
  GlobalScope::ObjectFrom how;
  if (to->isReference() && !related)
    how = referenceFrom(to, object, direct);
  else if (made)
    how = objectFrom(target, object, !direct);
  else
  {
    Subst args;
    bool ambiguous = false;
    how.function = chooseConversion(object, target, ConversionKind::ToType, direct, nullptr, &args, direct, &ambiguous);
    if (!how.function)
      return;
    how.by = By::Conversion;
    const Ty* fn = declaredTypeOf(how.function, args.pairs.empty() ? nullptr : &args, 0);
    how.result = fn && fn->kind == TyKind::Function ? fn->inner : nullptr;
  }
  switch (how.by)
  {
    case By::Object:
      addUnnamed(objectCopy(target, GlobalScope::givenAs(object)).constructor, target, out);
      addDestroyed(target, out);
      return;
    case By::Constructor:
    {
      addUnnamed(how.function, target, out); // (an inherited one too: it makes an object of the class that inherits it)
      addDestroyed(target, out);
      if (!how.function->templateParams.empty() || how.function->params.empty())
        return;
      const Subst s = substFor(how.in ? how.in : target);
      usedUnnamed(given, declaredTypeOf(how.function->params[0], s.pairs.empty() ? nullptr : &s, 0), false, out, depth + 1);
      return;
    }
    case By::Conversion:
      addUnnamed(how.function, from, out);
      if (how.result && !how.result->isReference())
        addDestroyed(how.result, out);
      if (how.result && !(to->isReference() && GlobalScope::refersTo(to, how.result, types) && types.unqualified(types.stripRef(how.result)) == target))
        usedUnnamed(how.result, to, direct, out, depth + 1);
      return;
    case By::Nothing:
    case By::Ambiguous:
      return;
  }
}

auto GlobalScope::Impl::baseOfClass(const Ty* t, Decl* cls, int depth) -> const Ty*
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!t || t->kind != TyKind::Class || !cls || depth > maxNestedLevels)
    return nullptr;
  if (t->decl == cls)
    return t;
  ClassDecl* def = types.isDependent(t) ? nullptr : classDefinition(t);
  std::vector<const Ty*> bases;
  if (!def || !directBases(t, def, bases))
    return nullptr;
  for (const Ty* b : bases)
    if (const Ty* found = baseOfClass(b, cls, depth + 1))
      return found;
  return nullptr;
}

auto GlobalScope::Impl::reachesMember(const Ty* object, Decl* member, FunctionDecl* fn, const std::vector<Scope*>& context, const Ty* self,
                                      const Ty* instance) -> bool
{
  object = object ? types.unqualified(types.stripRef(object)) : nullptr;
  if (!member || !object || object->kind != TyKind::Class || types.isDependent(object))
    return true;
  const bool enumerator = member->kind == NodeKind::EnumeratorDecl && member->parent && member->parent->kind == NodeKind::EnumDecl;
  Decl* owner = ownNameIn(member, classScopeOf(object)) ? member : owningClassOf(enumerator ? member->parent : member);
  if (owner && owner->kind != NodeKind::ClassDecl)
    owner = nullptr;
  if (owner ? object->decl == owner : !enumerator)
    return true;
  // Through the base whose class cls is: the path to it accessible. Not known (no such base found): accessible.
  auto through = [&](Decl* cls)
  {
    const Ty* base = baseOfClass(object, cls);
    const Ty* p = base ? types.unqualified(base) : nullptr;
    if (!p || p == object || p->kind != TyKind::Class || types.isDependent(p) || !isBaseClass(p, object))
      return true;
    return baseAccessibleAt(object, p, fn, context, self, instance);
  };
  uint32_t symbol = owner == member ? UINT32_MAX : usingSymbol(member);
  ClassDecl* def = symbol != UINT32_MAX && (enumerator || owner->ownScope) ? classDefinition(object) : nullptr;
  std::vector<std::pair<UsingNameDecl*, Scope*>> usings; // (which make it a member of their own class; their access is accessOf's)
  if (def && def->ownScope)
    usingsOnPath(def->ownScope, owner ? owner->ownScope : nullptr, symbol, usings, enumerator ? member->parent->ownScope : nullptr);
  for (auto [u, in] : usings)
    if (in == def->ownScope || (in->owner && through(in->owner)))
      return true;
  return usings.empty() && (!owner || through(owner));
}

auto GlobalScope::Impl::closedPartOperator(FunctionDecl* f, const Ty* part, const Ty* cls) -> std::string
{
  ClassDecl* const def = classDefinition(cls);
  if (!accessErrors || !def || (f->flags & DF_Friend) || !owningClassOf(f))
    return {};
  std::vector<Scope*> context;
  accessContext(def, context);
  FunctionDecl* fn = functionAround(def);
  if (!accessOf(f, fn, context, classScopeOf(part), cls, part, def, part).allowed)
    return f->access == Access::Protected ? "a protected" : "a private";
  return reachesMember(part, f, fn, context, cls) ? std::string() : "an inaccessible";
}

auto GlobalScope::Impl::convertsOnlyAccessibly(Node* node, FunctionDecl* fn, const std::vector<Scope*>& context, const Ty* self,
                                              const ProbedOperatorCalls* probed) -> bool
{
  // The operator function node's walk chose: recorded on it, else kept by a requirement's probe (a rewritten comparison's
  // there alone); whether a member, and whether it takes the operands reversed.
  auto chosen = [&](FunctionDecl* recorded, bool member) -> ProbedOperator
  {
    if (recorded)
      return {recorded, member, false};
    if (auto it = probed ? probed->find(node) : ProbedOperatorCalls::const_iterator(); probed && it != probed->end())
      return it->second;
    return {};
  };
  auto classOf = [&](const Expr* e, bool throughPointer) -> const Ty*
  {
    const Ty* t = e && e->ty && e->ty->isKnown() ? types.unqualified(types.stripRef(e->ty)) : nullptr;
    if (t && throughPointer && t->kind == TyKind::Pointer)
      t = t->inner ? types.unqualified(t->inner) : nullptr;
    return t && t->kind == TyKind::Class && !types.isDependent(t) ? t : nullptr;
  };
  // A value of type from given to type to (an argument to its parameter, an operand to an operator's, the right side of an
  // assignment to the left's class): a derived object, or a pointer to one, for a base through an accessible base (C++
  // checks the base's access after choosing the derived-to-base conversion, which is better than any conversion function);
  // else a user-defined conversion by a function this code may call, the converting constructor or conversion operator it
  // calls checked as a named member is ([class.access] 4), a base's conversion operator reached through an accessible base.
  // Until 2026-12-01 that function was not checked: a requirement giving a Narrowing to an i32 parameter through its private
  // `implicit operator i32()` was met, where C++ has it unmet.
  auto converts = [&](const Ty* from, const Ty* to) -> bool
  {
    if (!from || !to || !from->isKnown() || !to->isKnown())
      return true;
    const Ty* a = types.unqualified(types.stripRef(from));
    const Ty* p = types.unqualified(types.stripRef(to));
    if (a->kind == TyKind::Pointer && p->kind == TyKind::Pointer && a->inner && p->inner)
      a = types.unqualified(a->inner), p = types.unqualified(p->inner);
    if (a->kind == TyKind::Class && p->kind == TyKind::Class && a != p && !types.isDependent(a) && !types.isDependent(p) && isBaseClass(p, a))
      return baseAccessibleAt(a, p, fn, context, self);
    FunctionDecl* f = userConversionFunction(from, to);
    if (!f)
      return true;
    bool constructor = f->flags & DF_Constructor;
    const Ty* object = types.unqualified(types.stripRef(constructor ? to : from));
    if (object->kind != TyKind::Class || types.isDependent(object))
      return true;
    return accessOf(f, fn, context, classScopeOf(object), self, object).allowed && (constructor || reachesMember(object, f, fn, context, self));
  };
  // The object a member of a base is used through, as that base's class (reachesMember).
  auto objectToOwner = [&](const Ty* object, Decl* member) -> bool { return reachesMember(object, member, fn, context, self); };
  // The parameters of f as a call of it has them: a member of a class template's instance under the object's arguments,
  // a function template's under the call's deduced ones. Null when not known.
  auto parameters = [&](FunctionDecl* f, const Ty* object, const CallExpr* c) -> const Ty*
  {
    Subst s;
    if (object && f->parent && f->parent->kind == NodeKind::ClassDecl && f->parent->ownScope)
      s = memberSubst(object, f->parent->ownScope, 0);
    if (!f->templateParams.empty())
    {
      if (!c || c->templateArgCount != f->templateParams.size())
        return nullptr;
      for (size_t i = 0; i < c->templateArgCount; ++i)
        s.pairs.push_back({f->templateParams[i], c->templateArgs[i]});
    }
    const Ty* ft = declaredTypeOf(f, s.pairs.empty() ? nullptr : &s, 0);
    return ft && ft->kind == TyKind::Function && !types.isDependent(ft) ? ft : nullptr;
  };
  auto packAt = [](FunctionDecl* f, size_t i)
  {
    return i >= f->params.size() || (f->params[i]->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(f->params[i])->isPack);
  };
  // Whether the arguments of a call of f, whose type is ft, convert so to its parameters: each element of a pack's expansion
  // (`T::parse(std::declval<Args>()...)`) is an argument. Until 2026-12-22 the pack was one, which no conversion takes, so
  // that a private constructor or conversion operator that an element needs was not seen, silently; and to ask whether a class
  // with a constructor template takes the pack asked the constructor's traits for it, which nlohmann::json's push_back did
  // without an end.
  auto argumentsConvert = [&](const Span<Expr*>& args, FunctionDecl* f, const Ty* ft) -> bool
  {
    std::vector<const Ty*> given;
    for (const Expr* a : args)
      if (const Ty* t = a ? a->ty : nullptr; t && t->kind == TyKind::Pack)
        given.insert(given.end(), t->args.begin(), t->args.end());
      else
        given.push_back(t);
    for (size_t i = 0; ft && i < given.size() && i < ft->args.size() && !packAt(f, i); ++i)
      if (!converts(given[i], ft->args[i]))
        return false;
    return true;
  };
  switch (node->kind)
  {
    case NodeKind::MemberExpr:
    {
      // `u.x` with x a member of a base: named in u's class, as public there only through public bases ([class.access.base]
      // 5, 6), unless that class makes it public with a using-declaration. (Its own access accessOf decides.)
      auto* m = static_cast<MemberExpr*>(node);
      if (!m->resolved || m->dynamicMember || !m->base || m->resolved->access == Access::Private)
        return true;
      const Ty* object = m->base->ty && m->base->ty->isKnown() ? types.stripRef(m->base->ty) : nullptr;
      if (object && m->op == P::Arrow)
        object = arrowObject(object);
      object = object ? types.unqualified(types.stripRef(object)) : nullptr;
      if (!object || object->kind != TyKind::Class || types.isDependent(object) || m->member.empty())
        return true;
      return objectToOwner(object, m->resolved);
    }
    case NodeKind::IndexExpr:
    {
      // `box[1]` of a base's operator[]: the object to that base, and each index to its parameter.
      auto* i = static_cast<IndexExpr*>(node);
      FunctionDecl* f = chosen(i->callee, true).function;
      if (!f)
        return true;
      const Ty* object = classOf(i->base, false);
      if (!objectToOwner(object, f))
        return false;
      return argumentsConvert(i->args, f, parameters(f, object, nullptr));
    }
    case NodeKind::CallExpr:
    {
      auto* c = static_cast<CallExpr*>(node);
      if (FunctionDecl* f = chosen(c->callOperator, true).function)
      {
        // `box(2)` of a base's operator(): as a subscript
        const Ty* object = classOf(c->callee, false);
        if (!objectToOwner(object, f))
          return false;
        return argumentsConvert(c->args, f, parameters(f, object, c));
      }
      Expr* callee = c->callee;
      while (callee && callee->kind == NodeKind::ParenExpr)
        callee = static_cast<ParenExpr*>(callee)->inner;
      auto* member = callee && callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(callee) : nullptr;
      Decl* g = member ? member->resolved : callee && callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(callee)->resolved : nullptr;
      if (!g || g->kind != NodeKind::FunctionDecl)
        return true;
      auto* f = static_cast<FunctionDecl*>(g);
      return argumentsConvert(c->args, f, parameters(f, member ? classOf(member->base, member->op == P::Arrow) : nullptr, c));
    }
    case NodeKind::BinaryExpr:
    {
      auto* b = static_cast<BinaryExpr*>(node);
      if (ProbedOperator op = chosen(b->call == OperatorCall::Function ? b->callee : nullptr, b->calleeMember); op.function)
      {
        // (a rewritten comparison's reversed candidate, `3 == id` as `id == 3`: the right operand first)
        Expr* operands[2] = {op.reversed ? b->rhs : b->lhs, op.reversed ? b->lhs : b->rhs};
        const Ty* object = op.member ? classOf(operands[0], false) : nullptr;
        if (op.member && !objectToOwner(object, op.function))
          return false;
        const Ty* ft = parameters(op.function, object, nullptr);
        for (size_t i = op.member ? 1 : 0, p = 0; ft && i < 2 && p < ft->args.size(); ++i, ++p)
          if (!converts(operands[i] ? operands[i]->ty : nullptr, ft->args[p]))
            return false;
        return true;
      }
      // A class's implicit copy or move assignment takes a const reference to (or an rvalue of) its class. One the walk did
      // not record (a requirement's probe records no operator's call) takes it too where every operator= the class declares
      // takes its own class alone (`std::isAssignable<FCbFieldView, const FCbObjectView&>`, FCbFieldView declaring none).
      if (P(b->op) != P::Assign || (b->call != OperatorCall::Builtin && b->call != OperatorCall::Undecided))
        return true;
      // A pointer's built-in assignment: a derived class's pointer to its base's (`std::isAssignable<Base*&, Hidden*>`, true
      // until 2026-12-01 of a private base, silently).
      if (const Ty* lt = b->lhs && b->lhs->ty && b->lhs->ty->isKnown() ? types.unqualified(types.stripRef(b->lhs->ty)) : nullptr;
          lt && lt->kind == TyKind::Pointer)
        return converts(b->rhs ? b->rhs->ty : nullptr, lt);
      const Ty* l = classOf(b->lhs, false);
      ClassDecl* def = l ? classDefinition(l) : nullptr;
      if (!def)
        return true;
      if (b->call == OperatorCall::Undecided)
      {
        Subst s = substFor(l);
        for (Decl* m : membersRead(def))
        {
          if (m && m->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(m)->name.empty() &&
              static_cast<UsingNameDecl*>(m)->name.last().special == 2 && P(static_cast<UsingNameDecl*>(m)->name.last().opToken) == P::Assign)
            return true; // (a base's operator=, which may take anything)
          auto* f = m && m->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(m) : nullptr;
          if (!f || f->name.empty() || f->name.last().special != 2 || P(f->name.last().opToken) != P::Assign)
            continue;
          const Ty* p = f->templateParams.empty() && f->params.size() == 1 ? declaredTypeOf(f->params[0], s.pairs.empty() ? nullptr : &s, 0) : nullptr;
          if (!p || !p->isKnown() || types.unqualified(types.stripRef(p)) != l)
            return true;
        }
      }
      return converts(b->rhs ? b->rhs->ty : nullptr, l);
    }
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<UnaryExpr*>(node);
      ProbedOperator op = chosen(u->call == OperatorCall::Function ? u->callee : nullptr, u->calleeMember);
      if (op.function && op.member)
        return objectToOwner(classOf(u->operand, false), op.function);
      if (op.function)
        if (const Ty* ft = parameters(op.function, nullptr, nullptr); ft && !ft->args.empty())
          return converts(u->operand ? u->operand->ty : nullptr, ft->args[0]);
      return true;
    }
    default:
      return true;
  }
}

auto GlobalScope::Impl::checkAccessIn(Decl* d, const NamingClasses& through, const Ty* self, Node* root, const std::vector<const Node*>& apart,
                                      const AccessReport& report) -> void
{
  Node* top = root ? root : d;
  const FunctionDecl* own = d->kind == NodeKind::FunctionDecl ? static_cast<const FunctionDecl*>(d) : nullptr;
  FunctionDecl* fn = own ? static_cast<FunctionDecl*>(d) : functionAround(d);
  std::vector<Scope*> context;
  accessContext(d, context);
  // Not looked into: a local class (its members are checked as its own), and the branch of an if constexpr that the walk
  // did not take, which is not checked, as in C++ ([stmt.if] 2: an instance's discarded statement is not instantiated).
  // An instance's copy keeps the names its template's walk resolved there, but none of its expressions has a type, so
  // `this.elements.num()` had no naming class: TSet<..., true>'s (a multimap's) `if constexpr (!bAllowDuplicateKeys)`
  // branch was "TSparseArrayBase::Num is protected, named in TSet::TryReplaceExisting" until 2026-11-29 (Unreal Engine).
  std::unordered_set<const Node*> discarded(apart.begin(), apart.end());
  // Nor what an explicit specialization's declaration names, `template<> void take<Shut::Hidden>(Shut::Hidden hidden)`: of a
  // function its body and its default arguments are checked, of a variable its initializer ([temp.spec.general] 6).
  const auto* v = d->kind == NodeKind::VariableDecl ? static_cast<const VariableDecl*>(d) : nullptr;
  if ((own && own->isTemplate && own->templateParams.empty()) || (v && v->isTemplate && v->templateParams.empty()))
  {
    for (const NamePart& part : own ? own->name.parts : v->name.parts)
      discarded.insert(part.templateArgs.begin(), part.templateArgs.end());
    if (own)
      discarded.insert({own->returnType, own->trailingReturn, own->requiresClause, own->noexceptCondition});
    else
      discarded.insert(v->type);
    for (const Decl* p : own ? own->params : Span<Decl*>{})
      if (p->kind == NodeKind::ParamDecl)
        discarded.insert(static_cast<const ParamDecl*>(p)->type);
  }
  auto skipped = [&](Node* n)
  {
    return (!discarded.empty() && discarded.count(n)) || (n != top && n->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(n)->isClosure);
  };
  // A member named through a class of the template's parameters (`Set<W> s; s.storage`) is the primary template's in the walk of
  // the template itself. Where the class has specialisations, theirs is another one, of its own access, so the walk of each
  // instance checks the one it names ([temp.dep], as C++, which checks no dependent name before). Until 2026-12-22 the
  // primary's private member was an error although no instance named it: Unreal's `TPropertyCombinationSet<BitWidth> Set;
  // Set.Storage = 0;` in a test that the specialisations alone befriend.
  auto ofSpecialized = [&](Decl* used)
  {
    for (Decl* c = owningClassOf(used->kind == NodeKind::EnumeratorDecl ? used->parent : used); c && c->kind == NodeKind::ClassDecl; c = c->parent)
      if ((c->attributes & ATTR_Specialized) || (c->flags & DF_Specialization))
        return true;
    return false;
  };
  ObjectOfName alone{thisClassIn(d, self)};
  std::unordered_set<std::string> said; // (once on a line: a variable and the value that it is made of end by one destructor)
  auto say = [&](Node* n, const std::string& denied)
  {
    if (denied.empty() || !accessErrors || !said.insert(locationOf(d->file, n->token) + denied).second)
      return;
    if (report)
      report(n->token, denied);
    else
      reportCheckerError(d->file, n->token, denied); // (the walk's unit's: a walk again takes it back)
  };
  // Whether the code may not name what n names so, which is said.
  auto refused = [&](Node* n, const NamedAt& at)
  {
    if (!at.used || (at.type && types.isDependent(at.type) && ofSpecialized(at.used)))
      return false;
    const std::string denied = checkAccessUse(at.used, n, d, fn, context, at.naming, self, at.type, at.object);
    say(n, denied);
    return !denied.empty();
  };
  // Whether what the conversions at n use unnamed is open to the code.
  auto checkUnnamed = [&](Node* n, const NamingClasses::Unnamed& u)
  {
    if (u.undestroyed)
    {
      std::string why;
      destructible(u.object, nullptr, false, 0, &why);
      say(n, "the destructor of " + classText(u.object) + ", called in " + codeName(d) + ", is deleted" + (why.empty() ? "" : ": " + why));
    }
    else if (const Ty* of = u.base ? u.base : u.object; u.function)
      say(n, checkAccessUse(u.function, n, d, fn, context, classScopeOf(of), self, of, isInstanceMember(u.function) ? u.object : nullptr));
    else if (!baseAccessibleAt(u.object, u.base, fn, context, self))
      say(n, types.toString(u.base, &symbols) + " is a base of " + types.toString(u.object, &symbols) + " that is not accessible, converted to in " + codeName(d));
  };
  forEachNodeExcept(top, [&](Node* n)
  {
    if (skipped(n))
      return;
    if (!through.unnamed.empty())
      if (auto it = through.unnamed.find(n); it != through.unnamed.end())
        for (const NamingClasses::Unnamed& u : it->second)
          checkUnnamed(n, u);
    if (n->kind == NodeKind::IfStmt)
      if (auto* i = static_cast<IfStmt*>(n); i->isConstexpr && i->constexprKnown >= 0)
      {
        // (every branch a `for constexpr` element took, which constexprSeen gathers; constexprKnown is the last one's)
        uint8_t taken = i->constexprSeen ? i->constexprSeen : uint8_t(i->constexprKnown ? 1 : 2);
        if (!(taken & 1) && i->then)
          discarded.insert(i->then);
        if (!(taken & 2) && i->else_)
          discarded.insert(i->else_);
      }
    if (n->kind == NodeKind::NameExpr || n->kind == NodeKind::NamedType || n->kind == NodeKind::MemberExpr || n->kind == NodeKind::UsingNameDecl)
      if (auto it = through.others.find(n); it != through.others.end())
        for (const NamingClasses::Part& part : it->second)
          if (refused(n, NamedAt{part.member, part.through ? classScopeOf(part.through) : nullptr, part.through, part.object}))
            return;
    alone.visit(n);
    NamedAt at = usedAt(n, through, self);
    alone.complete(n, throughUsing(at.used, 0), at);
    refused(n, at);
  }, skipped);
}

auto GlobalScope::Impl::declaresVirtual(ClassDecl* c, bool record) -> bool
{
  for (Decl* m : record ? membersRead(c) : c->members)
    if (m && m->kind == NodeKind::FunctionDecl && (m->flags & (DF_Virtual | DF_Override | DF_Final | DF_Pure)))
      return true;
  return false;
}

auto GlobalScope::Impl::polymorphicBaseOf(ClassDecl* c, int depth, bool record) -> ClassDecl*
{
  if (depth > maxNestedLevels || !c->ownScope)
    return nullptr;
  // The bases as lookups link them (`Leaf<A>...`: Leaf), never what the walk of a base's own class wrote on its names
  // (`resolved`), which runs before or after this question on another thread: a struct deriving from a polymorphic class
  // through a class defined further on was an error or none by the walks' order (until 2026-11-29).
  ensureBases(c->ownScope, 0);
  for (Scope* s : c->ownScope->baseScopes)
  {
    if (!s->owner || s->owner->kind != NodeKind::ClassDecl)
      continue;
    auto* d = static_cast<ClassDecl*>(s->owner);
    if (declaresVirtual(d, record) || polymorphicBaseOf(d, depth + 1, record))
      return d;
  }
  return nullptr;
}

auto GlobalScope::Impl::structRule(Span<Decl*> decls, std::vector<std::string>& out, StructCounts& counts) -> void
{
  for (Decl* d : decls)
  {
    if (!d)
      continue;
    if (d->kind == NodeKind::NamespaceDecl)
    {
      structRule(static_cast<NamespaceDecl*>(d)->decls, out, counts);
      continue;
    }
    if (d->kind != NodeKind::ClassDecl)
      continue;
    auto* c = static_cast<ClassDecl*>(d);
    if (!c->isDefinition || c->isClosure || (c->flags & DF_Friend) || (c->file && c->file->isImported) || c->keyword == Kw::union_)
      continue;
    for (Decl* m : membersRead(c))
      if (m && (m->flags & DF_Friend))
      {
        ++counts.friends;
        // The friend, for comparing the warnings of a conversion with the C++ it read.
        std::string named = "?";
        if (m->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(m)->name.empty())
          named = "class " + namePartText(static_cast<ClassDecl*>(m)->name.last());
        else if (m->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(m)->name.empty())
        {
          const QualifiedName& n = static_cast<FunctionDecl*>(m)->name;
          named = "function ";
          for (size_t i = 0; i < n.parts.size(); ++i)
            named += (i ? "::" : "") + namePartText(n.parts[i]);
        }
        out.push_back(locationOf(m->file, m->token) + ": note: " + accessName(c) + " has the friend " + named);
      }
    std::array<size_t, 6>& n = counts.byGroup[accessGroup(c->file)];
    if (c->keyword == Kw::class_)
      ++n[1];
    else
    {
      ++n[0];
      bool privateMember = false, privateBase = false;
      for (Decl* m : membersRead(c))
        privateMember = privateMember || (m && !(m->flags & DF_Friend) && (m->access == Access::Private || m->access == Access::Protected));
      for (const ClassDecl::Base& b : c->bases)
        privateBase = privateBase || b.access == Access::Private || b.access == Access::Protected;
      bool isVirtual = declaresVirtual(c);
      bool byBase = !isVirtual && polymorphicBase(c, 0);
      n[2] += privateMember;
      n[3] += privateBase;
      n[4] += isVirtual;
      n[5] += byBase;
      std::vector<const char*> why;
      if (privateMember)
        why.push_back("a private or protected member");
      if (privateBase)
        why.push_back("a base that is not public");
      if (isVirtual)
        why.push_back("a virtual function");
      if (!why.empty())
      {
        std::string text = why[0];
        for (size_t i = 1; i < why.size(); ++i)
          text += std::string(i + 1 == why.size() ? " and " : ", ") + why[i];
        out.push_back(locationOf(c->file, c->token) + ": warning: struct " + accessName(c) + " has " + text + " (a struct is a public value type: make it a class)");
      }
    }
    structRule(c->members, out, counts);
  }
}

std::optional<std::string> GlobalScope::constantNumberText(const ConstValue& v)
{
  const Ty* t = v.type;
  if (v.kind == ConstValue::Kind::Float)
  {
    char text[64];
    std::snprintf(text, sizeof(text), "%.17g", v.f);
    return std::string(text);
  }
  if (v.kind != ConstValue::Kind::Int)
    return std::nullopt;
  if (t && t->kind == TyKind::Bool)
    return std::string(v.i ? "true" : "false");
  if (t && t->kind != TyKind::Int && t->kind != TyKind::Char)
    return std::nullopt; // an enumerator, a pointer's bits: no number the program wrote
  if (t && t->isUnsigned)
    return std::to_string(uint64_t(v.i) & (t->bits >= 64 ? ~uint64_t(0) : (uint64_t(1) << t->bits) - 1));
  return std::to_string(v.i);
}

std::string GlobalScope::staticAssertFailure(const StaticAssertDecl* s, const std::function<std::optional<ConstValue>(Expr*)>& value)
{
  const ParsedFile* file = s->file;
  if (!file || !file->tokens || file->tokens->empty())
    return std::string();
  const std::vector<Token>& tokens = *file->tokens;
  auto spelling = [&](const Token& t)
  {
    std::string spliced;
    return std::string(tokenSpelling(file->text, t, spliced));
  };
  std::string out;
  if (s->message && s->message->kind == NodeKind::LiteralExpr)
    out = ": " + spelling(tokens[std::min<size_t>(s->message->token, tokens.size() - 1)]);
  else if (s->cond)
  {
    // The condition as written: from after `static_assert(` to its `)` or the `,` before a message.
    size_t first = size_t(s->token) + 2, last = first, depth = 0;
    for (size_t i = first; i < tokens.size(); ++i)
    {
      const Token& t = tokens[i];
      if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::LBrace))
        ++depth;
      else if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::RBrace))
      {
        if (depth == 0)
          break;
        --depth;
      }
      else if (depth == 0 && t.is(P::Comma))
        break;
      last = i;
    }
    if (first < tokens.size() && last >= first)
      out = ": " + std::string(file->text.substr(tokens[first].offset, tokens[last].offset + tokens[last].length - tokens[first].offset));
  }
  // A comparison's operands, as a failing check prints them (kpp/test_check_values).
  Expr* cond = s->cond;
  while (cond && cond->kind == NodeKind::ParenExpr)
    cond = static_cast<ParenExpr*>(cond)->inner;
  if (!cond || cond->kind != NodeKind::BinaryExpr)
    return out;
  auto* b = static_cast<BinaryExpr*>(cond);
  P op = P(b->op);
  if (b->isKeyword || !(op == P::EqEq || op == P::NotEq || op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq))
    return out;
  if (b->lhs && b->rhs && b->lhs->kind == NodeKind::LiteralExpr && b->rhs->kind == NodeKind::LiteralExpr)
    return out; // (`1 == 2` says itself)
  std::optional<ConstValue> l = b->lhs ? value(b->lhs) : std::nullopt, r = b->rhs ? value(b->rhs) : std::nullopt;
  std::optional<std::string> lt = l ? constantNumberText(*l) : std::nullopt, rt = r ? constantNumberText(*r) : std::nullopt;
  if (lt && rt)
    out += " (" + *lt + " " + spelling(tokens[std::min<size_t>(b->token, tokens.size() - 1)]) + " " + *rt + ")";
  return out;
}

auto GlobalScope::Impl::enumeratorPastType(const Ty* u, int64_t before, std::string& shown) -> bool
{
  if (u->kind == TyKind::Bool)
  {
    shown = "2";
    return before != 0;
  }
  if (u->isUnsigned)
  {
    uint64_t greatest = u->bits >= 64 ? ~uint64_t(0) : (uint64_t(1) << u->bits) - 1;
    shown = u->bits >= 64 ? "18446744073709551616" : std::to_string(greatest + 1);
    return uint64_t(before) == greatest;
  }
  int64_t greatest = u->bits >= 64 ? std::numeric_limits<int64_t>::max() : (int64_t(1) << (u->bits - 1)) - 1;
  shown = u->bits >= 64 ? "9223372036854775808" : std::to_string(greatest + 1);
  return before == greatest;
}

auto GlobalScope::Impl::constantFitsType(const ConstValue& v, const Ty* u, std::string& shown) -> bool
{
  const Ty* vt = v.type ? types.unqualified(types.stripRef(v.type)) : nullptr;
  bool big = vt && vt->kind == TyKind::Int && vt->isUnsigned && vt->bits == 64 && v.i < 0;
  shown = big ? std::to_string(uint64_t(v.i)) : std::to_string(v.i);
  if (u->kind == TyKind::Bool)
    return !big && (v.i == 0 || v.i == 1);
  if (u->isUnsigned)
    return big ? u->bits == 64 : v.i >= 0 && (u->bits >= 64 || uint64_t(v.i) < (uint64_t(1) << u->bits));
  return !big && (u->bits >= 64 || (v.i >= -(int64_t(1) << (u->bits - 1)) && v.i < (int64_t(1) << (u->bits - 1))));
}

auto GlobalScope::Impl::checkInstanceEnumerators(EnumDecl* e, const Ty* cls, const std::string& instance) -> void
{
  // (each instance's: the walk of a class template's own body reports none of its errors, Walker::reportCheck, and no
  // instance's walk comes to its enumerations, whose values the evaluator finds when they are asked for)
  Subst subst = substFor(cls);
  if (subst.empty())
    return;
  for (const Subst::Pair& p : subst.pairs)
    if (!p.type || mentionsUnknown(p.type))
      return; // (an instance whose arguments the checker does not know decides nothing)
  const Ty* enumType = enumTypeIn(e, &subst);
  if (!enumType || types.isDependent(enumType) || mentionsUnknown(enumType))
    return;
  const Ty* u = e->underlying ? declaredUnderlying(enumType) : types.intType(32);
  u = u && u->isKnown() && !types.isDependent(u) ? types.unqualified(u) : nullptr;
  if (!u || !(u->kind == TyKind::Int || u->kind == TyKind::Char || u->kind == TyKind::Bool))
    return;
  TokenScope tokenScope(e->file ? e->file->tokens : nullptr, e->file ? e->file->text : std::string_view());
  LocalStack params(e);
  for (Decl* p : effectiveParams(e))
    if (p->kind == NodeKind::TemplateParamDecl)
      params.push(static_cast<TemplateParamDecl*>(p)->name, p);
  if (effectiveParams(e).empty())
    for (const Subst::Pair& p : subst.pairs)
      if (p.param->kind == NodeKind::TemplateParamDecl)
        params.push(static_cast<TemplateParamDecl*>(p.param)->name, p.param);
  params.enumeratorValuesOf = e->ownScope;
  Scope* scope = e->ownScope ? e->ownScope : lexicalScopeOf(e);
  TypeContext in{scope, &params, &subst, e->file ? e->file->tokens : nullptr, e->file ? e->file->text : std::string_view()};
  std::string of = instance + "'s " + (e->name.empty() ? std::string("unnamed enumeration") : debugName(e->name.last().symbol));
  bool known = true;
  int64_t before = -1; // (the first enumerator with no value written is 0)
  bool first = true;
  for (Decl* m : e->enumerators)
  {
    if (m->kind != NodeKind::EnumeratorDecl)
      continue;
    auto* en = static_cast<EnumeratorDecl*>(m);
    std::string shown;
    if (en->value)
    {
      std::string savedWhy = constWhy();
      std::optional<ConstValue> v = constValue(constWalkedCopy(en, en->value, e->file, scope, e, &subst), in, 0);
      constWhy() = savedWhy;
      known = v && v->kind == ConstValue::Kind::Int;
      if (known && !constantFitsType(*v, u, shown))
      {
        known = false;
        reportCheckerError(e->file, en->value->token, "the enumerator " + debugName(en->name) + " of " + of + " is " + shown + ", which its underlying type " +
                                                         types.toString(u, &symbols) + " cannot hold ([dcl.enum] 5): C++ refuses it");
      }
      before = known ? v->i : 0;
    }
    else if (first)
    {
      known = true;
      before = 0;
    }
    else if (known && enumeratorPastType(u, before, shown))
    {
      known = false;
      reportCheckerError(e->file, en->token, "the enumerator " + debugName(en->name) + " of " + of + ", one more than the one before, is " + shown +
                                                 ", which its underlying type " + types.toString(u, &symbols) + " cannot hold ([dcl.enum] 5): C++ refuses it");
    }
    else
      ++before;
    first = false;
  }
}

auto GlobalScope::Impl::checkStaticAssert(StaticAssertDecl* s, const TypeContext& ctx, const std::string& instance, const FunctionDecl* inFunction) -> void
{
  if (!s->cond)
    return;
  TokenScope tokenScope(ctx.tokens, ctx.text);
  // An instance whose arguments the checker does not know (`EnumType = ?`) decides nothing.
  bool knownInstance = true;
  if (ctx.subst)
    for (const Subst::Pair& p : ctx.subst->pairs)
      knownInstance = knownInstance && p.type && !mentionsUnknown(p.type);
  bool outerExact = exactLayoutOnly, outerNeeded = layoutNeeded; // (an assert met while another is evaluated)
  exactLayoutOnly = true;
  layoutNeeded = false;
  constWhy().clear();
  const FunctionDecl* outerBody = constBodyOf;
  if (inFunction)
    constBodyOf = inFunction; // (the function a `caller` default's call is written in; else the walk's)
  std::optional<bool> v = knownInstance ? constCondition(s->cond, ctx, 0) : std::nullopt;
  constBodyOf = outerBody;
  std::string why = v ? std::string() : constWhy();
  bool needed = layoutNeeded;
  exactLayoutOnly = outerExact;
  layoutNeeded = outerNeeded;
  if (!v && needed)
  {
    std::lock_guard lock(checkerErrorsMutex);
    LayoutAssert& a = layoutAsserts.emplace_back();
    a.decl = s;
    if (ctx.subst)
      a.subst = *ctx.subst;
    a.instance = instance;
    a.inFunction = inFunction;
    a.unit = reportingUnit;
    a.ofInstanceCheck = checkingInstanceAsserts;
    a.instanceTy = checkingInstanceAsserts ? checkedInstance : nullptr;
    return;
  }
  if (v && *v)
    return;
  // A condition that is no constant in C++ (a signed overflow, a division by zero) says why; one
  // the checker cannot evaluate yet is its gap.
  std::string message = v               ? "static assertion failed"
                      : !why.empty()    ? "static assertion whose condition is no constant: " + why
                                        : "static assertion whose condition the compiler cannot evaluate yet";
  if (v) // its message or condition, and a comparison's operand values (the layout the checker knows exactly)
  {
    bool outer = exactLayoutOnly;
    exactLayoutOnly = true;
    message += staticAssertFailure(s, [&](Expr* e) { return constValue(e, ctx, 0); });
    exactLayoutOnly = outer;
  }
  else if (s->message && s->message->kind == NodeKind::LiteralExpr && s->file && s->file->tokens && !s->file->tokens->empty())
  {
    const Token& t = (*s->file->tokens)[std::min<size_t>(s->message->token, s->file->tokens->size() - 1)];
    std::string spliced;
    message += ": " + std::string(tokenSpelling(s->file->text, t, spliced));
  }
  // A failure names its instance; a condition the checker cannot evaluate is its gap at that
  // place, one error however many instances meet it.
  if (v && !instance.empty())
    message += " (in " + instance + ")";
  if (inFunction)
  {
    std::lock_guard lock(checkerErrorsMutex);
    instanceAssertErrors[inFunction].push_back(CheckerError{s->file, s->token, message});
    return;
  }
  reportCheckerError(s->file, s->token, message);
}

auto GlobalScope::Impl::checkConstexprVariable(VariableDecl* v, const Ty* t, const TypeContext& ctx, const FunctionDecl* inFunction, const ParsedFile* in) -> void
{
  const ParsedFile* where = v->file ? v->file : in;
  if (!t || !t->isKnown() || types.isDependent(t) || mentionsUnknown(t) || containsAuto(t) || v->name.empty())
    return;
  if (ctx.subst)
    for (const Subst::Pair& p : ctx.subst->pairs)
      if (!p.type || mentionsUnknown(p.type))
        return; // an instance whose arguments the checker does not know decides nothing
  TokenScope tokenScope(ctx.tokens, ctx.text);
  bool outerExact = exactLayoutOnly, outerNeeded = layoutNeeded;
  exactLayoutOnly = true;
  layoutNeeded = false;
  constWhy().clear();
  constUnevaluated() = ConstWhere{nullptr, UINT32_MAX};
  std::optional<ConstValue> value = constInitialize(t, v->init, ctx, 0);
  // A reference bound to a variable of static storage or a part of one (`constexpr const Tile& first = tiles[0];`): an
  // address constant ([expr.const] 13), whether or not a constant expression may read the value it refers to (a const
  // array of no constexpr): the code generator binds it to the variable. Until 2026-12-02 its value was read: no constant.
  if (!value && t->isReference() && v->init)
    value = constOutermost(
        [&]() -> std::optional<ConstValue>
        {
          std::optional<ConstDesignated> a = constDesignated(v->init, ctx, 1);
          if (!a || a->target.storage || !a->target.decl || a->target.decl->kind != NodeKind::VariableDecl || (a->target.decl->flags & DF_ThreadLocal) ||
              !a->type || a->type->isReference())
            return std::nullopt;
          return ConstValue::address(types.pointer(a->type), a->target);
        },
        0);
  std::string why = value ? std::string() : constWhy();
  ConstWhere at = constUnevaluated();
  bool needed = layoutNeeded;
  exactLayoutOnly = outerExact;
  layoutNeeded = outerNeeded;
  if (value || needed)
    return;
  std::string message = "the constexpr variable " + std::string(symbols.name(v->name.last().symbol)) + " is no constant";
  if (!why.empty())
    message += ": " + why;
  else
  {
    // No reason of C++'s: the evaluator's gap, at the expression it has no value of.
    if (!at.file)
      at.file = where;
    if (std::string text = constExpressionText(at); !text.empty())
      message += ": the compiler cannot evaluate " + text + " (" + constWhereText(at) + ")";
  }
  if (inFunction)
  {
    std::lock_guard lock(checkerErrorsMutex);
    instanceAssertErrors[inFunction].push_back(CheckerError{where, v->token, message});
    return;
  }
  reportCheckerError(where, v->token, message);
}

auto GlobalScope::Impl::constOfDecl(Decl* d, const TypeContext& ctx, int depth, const Subst* classSubst) -> std::optional<int64_t>
{
  std::optional<ConstValue> v = constValueOfDecl(d, ctx, depth, classSubst);
  if (!v || v->isFloat())
    return std::nullopt;
  return v->i;
}

auto GlobalScope::Impl::constDeducedType(VariableDecl* v, const Ty* written, Expr* walked) -> const Ty*
{
  const Ty* cached = v->cachedType.load(std::memory_order_acquire);
  auto concrete = [&](const Ty* t) { return t && t->isKnown() && !types.isDependent(t) && !mentionsUnknown(t); };
  // `decltype(auto) r = (x);` is a reference to x. Until 2026-12-22 a constant copied x: `r = 5;` left x as it was, silently.
  if (written && written == types.decltypeAutoType() && v->init && v->init->kind != NodeKind::BraceInitExpr)
    if (const Ty* deduced = concrete(cached) ? cached : concrete(v->init->ty) ? decltypeOfExpression(v->init, v->init->ty, types) : nullptr;
        deduced && deduced->isReference())
      return deduced;
  // `constexpr auto numbers = { 5, 6, 7 };`: an InitializerList of the elements' type ([dcl.type.auto.deduct] 4), from the
  // initializer as walked: the copy evaluated (a class template's instance's, of its own elements' types), else the
  // variable's own (a local of the function run). Until 2026-12-02 its type was `auto`, as which no list is made: a copy of
  // such a constant was "no constant", and a constexpr function with such a local one that "the compiler cannot evaluate".
  if (written && containsAuto(written) && !written->isReference() && v->init && v->init->kind == NodeKind::BraceInitExpr && !v->bracedInit)
  {
    Expr* list = walked && walked->kind == NodeKind::BraceInitExpr ? walked : v->init;
    if (const Ty* elements = initializerListOfElements(static_cast<BraceInitExpr*>(list)); concrete(elements))
      return types.qualified(elements, written->isConst || (v->flags & DF_Constexpr), written->isVolatile);
  }
  // `auto b = a;` of a class: the class the walk deduced (else the initializer's), so that b is made
  // as `T b = a;` makes it, by T's copy constructor; as `auto` it was a copy of a's value with the
  // constructor skipped (a counting copy constructor counted 0 at compile time, 1 at run time, D
  // 2026-11-06). A closure's type the same (`auto g = f;`, copied with what it holds). Not a brace list's (`auto x = {1, 2}`)
  // or a reference's.
  if (written && !written->isReference() && containsAuto(written) && v->init && v->init->kind != NodeKind::BraceInitExpr)
  {
    const Ty* deduced = concrete(cached) ? cached : concrete(v->init->ty) ? types.qualified(types.unqualified(types.stripRef(v->init->ty)), written->isConst, written->isVolatile) : nullptr;
    if (deduced && !deduced->isReference() && isObjectType(types.unqualified(deduced)))
      return deduced;
    if (deduced && types.unqualified(written)->kind == TyKind::Pointer && types.unqualified(deduced)->kind == TyKind::Pointer)
      return deduced; // (`auto* p = &a[0];`)
  }
  if (written && written->isKnown() && !isUndeducedClassTemplate(types.unqualified(types.stripRef(written))))
    return written;
  return concrete(cached) ? cached : written;
}

auto GlobalScope::Impl::constValueOfDecl(Decl* d, const TypeContext& ctx, int depth, const Subst* classSubst) -> std::optional<ConstValue>
{
  if (!d || depth > maxNestedLevels)
    return std::nullopt;
  if (d->kind == NodeKind::TemplateParamDecl)
  {
    if (ctx.subst)
      if (const Ty* t = elementOf(d, ctx.subst->find(d), ctx); t && t->kind == TyKind::Value)
      {
        if (t->isObjectValue())
          return argumentObject(t); // `template<Fixed F>`: the object given, by its parts
        if (!t->decl && t->inner && types.unqualified(t->inner)->kind == TyKind::Float)
          return ConstValue::floating(TypeTable::floatOfBits(t->value, types.unqualified(t->inner)->bits), t->inner); // (`template<double D>`: its bits)
        if (!t->decl)
          return ConstValue::integer(t->value, t->inner);
        // `Expr<add, 3>`'s fold: the address of the function (or variable) given, never the null
        // pointer its value field would read as; one of a class template's members, whose
        // instance the argument does not record, is no constant.
        if (t->decl->parent && t->decl->parent->kind == NodeKind::ClassDecl && !effectiveParams(t->decl->parent).empty())
          return std::nullopt;
        ConstTarget target;
        target.decl = t->decl;
        const Ty* pt = t->inner ? types.unqualified(t->inner) : nullptr;
        if (pt && pt->kind == TyKind::MemberPointer && (t->decl->kind == NodeKind::VariableDecl || t->decl->kind == NodeKind::FunctionDecl) && !pt->args.empty())
        {
          // `template<int Pos::*Field>` given &Pos::x: the member pointer, as `&Pos::x` makes it; `template<auto m>` given
          // &Obj::a, a member function's (until 2026-11-23 no constant: `static_assert(first != second)` of two of them
          // was "a condition the compiler cannot evaluate yet").
          target.owner = pt->args[0];
          return ConstValue::address(pt, std::move(target), ConstValue::Kind::MemberPointer);
        }
        if (!pt || pt->kind != TyKind::Pointer)
          return std::nullopt;
        return ConstValue::address(pt, std::move(target));
      }
    return std::nullopt;
  }
  if (d->kind == NodeKind::VariableDecl)
  {
    auto* v = static_cast<VariableDecl*>(d);
    if (v->builtin == BUILTIN_EnumCount && v->parent && v->parent->kind == NodeKind::EnumDecl)
      return ConstValue::integer(int64_t(enumeratorCount(v->parent)), types.intType()); // a kpp enum's count
    if (v->parent && v->parent->kind == NodeKind::ClassDecl && !(v->flags & DF_Static))
      return std::nullopt; // a data member: its value is an object's, not its initializer
    // A member of a class template: under the instantiation's arguments, the ones it was named
    // through or the context's when they bind the class's parameters (`count` read in another
    // member's initializer).
    bool member = v->parent && v->parent->kind == NodeKind::ClassDecl;
    Span<Decl*> classParams = member ? effectiveParams(v->parent) : Span<Decl*>{};
    const Subst* memberArgs = classSubst;
    Subst whole;
    if (!memberArgs && ctx.subst)
      for (Decl* p : classParams)
        if (ctx.subst->find(p))
        {
          memberArgs = withPacksWhole(ctx, whole, &classParams);
          break;
        }
    // `static const int LIMIT;` in the class, `const int Gui::LIMIT = 21;` outside; of an instance
    // with an explicit specialisation of the member, that one.
    VariableDecl* def = v->init ? v : variableDefinitionFor(v, member ? memberArgs : nullptr);
    if (!v->type)
      return std::nullopt;
    LocalStack ofDeclaration(v);
    const Ty* t = convertType(v->type, contextOf(v, ofDeclaration, nullptr), depth + 1);
    if (!(v->flags & DF_Constexpr) && !(t && t->isConst))
      return std::nullopt;
    if (!def->init)
    {
      // `const InPlaceSecond inPlaceSecond;` (the library's tag, which Map's and HashMap's operator[] pass): a const
      // object of a class defined at namespace scope without an initializer is zero-initialized and
      // default-initialized, as the program's static storage is: its members from their default member
      // initializers, its default constructor run (constEmpty). Not one declared extern or by a C import, whose
      // definition is elsewhere, nor a class's static member. A function's local only when it is constexpr, as kpp
      // makes a local (zero, then its constructor), its type under the context's arguments: `constexpr FCbFieldView
      // DefaultField;` in Unreal's CompactBinaryTest, which static assertions read (until 2026-11-29 "a condition the
      // compiler cannot evaluate yet").
      bool local = v->parent && v->parent->kind == NodeKind::FunctionDecl;
      if (local && (!(v->flags & DF_Constexpr) || v->name.parts.size() != 1))
        return std::nullopt;
      ElementSubsts element;
      const Ty* u = local ? convertType(v->type, contextOfLocal(v, ctx, element), depth + 1) : t;
      u = u ? types.unqualified(u) : nullptr;
      if (!u || u->kind != TyKind::Class || types.isDependent(u) || member || (v->flags & (DF_Extern | DF_ExternC)) ||
          (v->file && v->file->isImported))
        return std::nullopt;
      return constEmpty(u, true, depth + 1);
    }
    // The definition's initializer, read from its file, evaluated where the declaration is (the class).
    // A constant local to a function body (`constexpr bool sign = isSigned<T>;`): its initializer
    // under the context it is used in, which has the instantiation's arguments (a lambda's in an expansion's pattern its
    // element's: contextOfLocal).
    if (v->parent && v->parent->kind == NodeKind::FunctionDecl && v->name.parts.size() == 1)
    {
      ElementSubsts element;
      const TypeContext own = contextOfLocal(v, ctx, element);
      Restore requiredRestore(constRequired);
      constRequired = constRequired || (v->flags & DF_Constexpr) != 0;
      return constInitialize(constDeducedType(v, convertType(v->type, own, depth + 1)), def->init, own, depth + 1);
    }
    // A namespace's or a class's constant: what is computed of it depends on its initializer, as on a body run (a compile
    // server's edit of the initializer finds who read it).
    readInitializer(def);
    LocalStack params(v);
    for (Decl* p : classParams)
      params.push(static_cast<TemplateParamDecl*>(p)->name, p);
    LocalStack declaredParams = params;
    TypeContext declared = contextOf(v, declaredParams, memberArgs);
    Subst ofClass; // (the record's key: the class's arguments alone)
    if (memberArgs)
      for (Decl* p : classParams)
        if (const Ty* t = memberArgs->find(p))
          ofClass.pairs.push_back({p, t});
    std::pair<Decl*, std::vector<const Ty*>> key{def, {}};
    for (const Subst::Pair& p : ofClass.pairs)
      key.second.push_back(p.type);
    // (a definition outside the class template: under its own parameters too, as code generation has it, whose copy of the
    // initializer is this one)
    Subst inDefinition;
    const Subst* definitionArgs = memberArgs;
    if (def != v && !def->templateParams.empty())
    {
      if (memberArgs)
        inDefinition = *memberArgs;
      nameDefinitionParameters(def, classParams, inDefinition, &params);
      nameDefinitionParameters(def, classParams, ofClass);
      definitionArgs = &inDefinition;
    }
    TypeContext ictx = contextOf(v, params, definitionArgs, def);
    readInstanceInitializer(def, &ofClass);
    bool evaluating = constEvaluating() > 0; // (outside an evaluation nothing is kept)
    if (evaluating)
    {
      ++globalValueReads; // (keptCalls: its first read runs the initializer, the next ones take its value)
      if (auto known = constGlobalValues().find(key); known != constGlobalValues().end())
        return known->second;
    }
    Expr* init = constInitializerOf(def, ofClass.empty() ? nullptr : &ofClass);
    const Ty* declaredType = convertType(v->type, declared, depth + 1);
    Restore requiredRestore(constRequired);
    constRequired = constRequired || constantRequired(v, def, declaredType);
    std::optional<ConstValue> value;
    {
      ConstTemps temps(false); // (its initializer is a full expression of its own, wherever the variable is read)
      value = constInitialize(constDeducedType(v, declaredType, init), init, ictx, depth + 1);
      if (value && constHasListArray(temps.list))
        value = constReleaseListArrays(*value, temps.list, depth);
      if (!constEndTemps(temps, depth, value.has_value()))
        value.reset();
    }
    if (evaluating && value)
      constGlobalValues().emplace(std::move(key), *value);
    return value;
  }
  if (d->kind == NodeKind::EnumeratorDecl)
  {
    // Enumerators count up from zero, or from the last written value, converted to the
    // enumeration's underlying type when it was declared with one.
    auto* e = static_cast<EnumDecl*>(d->parent);
    if (!e || e->kind != NodeKind::EnumDecl)
      return std::nullopt;
    Restore requiredRestore(constRequired);
    constRequired = true;
    // In the enum's own scope: `GENERIC = NOTHING` names an earlier enumerator of an enum class.
    // Of the instance it is named through (`Flag<A>::Enum`, `Tm<3>::value`, its value written from
    // the template's parameters: `enum { value = N * 2 };`); the enum alone where none is bound. Named alone in an expansion's
    // pattern it is the class's with its packs whole: until 2026-12-22 `Nums<(size<Ts> * Count)...>` with `enum { Count =
    // Types<Ts...>::size };` counted the one element, silently.
    Subst whole;
    const Span<Decl*> own = effectiveParams(e);
    const Subst* instance = classSubst ? classSubst : withPacksWhole(ctx, whole, &own);
    const Ty* enumType = enumTypeIn(e, instance);
    if (types.isDependent(enumType))
    {
      enumType = types.enumType(e);
      instance = nullptr;
    }
    // Named in the values of its own enumeration: a number, of the type it has there.
    if (const Ty* among = typeAmongItsOwn(d, ctx, instance, depth + 1))
    {
      TypeContext outside = ctx;
      outside.locals = nullptr;
      std::optional<ConstValue> v = constValueOfDecl(d, outside, depth + 1, classSubst);
      return v && among->isKnown() && !types.isDependent(among) ? constConverted(v, among) : v;
    }
    LocalStack enumParams(e);
    for (Decl* p : effectiveParams(e))
      if (p->kind == NodeKind::TemplateParamDecl)
        enumParams.push(static_cast<TemplateParamDecl*>(p)->name, p);
    if (instance && effectiveParams(e).empty())
      for (const Subst::Pair& p : instance->pairs) // (in a function's instance: `enum { a = sizeof(T), b = a + 1 };`)
        if (p.param->kind == NodeKind::TemplateParamDecl)
          enumParams.push(static_cast<TemplateParamDecl*>(p.param)->name, p.param);
    enumParams.enumeratorValuesOf = e->ownScope; // (`This` in a value: the class around, design.md 23c)
    TypeContext ectx{e->ownScope ? e->ownScope : lexicalScopeOf(e), &enumParams, instance, e->file ? e->file->tokens : nullptr,
                     e->file ? e->file->text : std::string_view()};
    // An enumeration with no instance's arguments to depend on: all its enumerators' values, kept
    // once computed (keptEnumerators), where each one asked was computed again from the first.
    const bool plain = !instance || instance->pairs.empty();
    if (plain)
      if (std::shared_ptr<const EnumeratorTable> kept = keptEnumerators(enumType))
        if (auto it = kept->find(d); it != kept->end())
          return it->second;
    // An enumerator written from the one before (`F1 = 2 * F0`) asks for it while this loop
    // computes it: the values found so far answer, so that a chain is evaluated once, not again
    // for each link (2^n steps).
    // A written value, converted as the enumeration has it. (Off Windows an enumeration without a fixed type is as wide
    // as its enumerators, which are what is being found out: declaredUnderlying. `big = 0x100000000` stays, on Windows it
    // is int.)
    // An instance's enumerator whose value its fixed underlying type cannot hold is no constant ([dcl.enum] 5), said where
    // it is used, as C++ makes a scoped enumeration of a class template's instance, and an enumeration template's
    // instance, where it is used (the walk checks an enumeration outside a class template, checkInstanceEnumerators an
    // unscoped one of an instance, which C++ makes with its class). Until 2026-12-08 the value was wrapped to the type.
    const Ty* fixed = nullptr;
    if (!plain && (e->underlying || e->isClass))
    {
      fixed = e->underlying ? declaredUnderlying(enumType) : types.intType(32);
      fixed = fixed && fixed->isKnown() && !types.isDependent(fixed) ? types.unqualified(fixed) : nullptr;
      if (fixed && !(fixed->kind == TyKind::Int || fixed->kind == TyKind::Char || fixed->kind == TyKind::Bool))
        fixed = nullptr;
    }
    auto notHeld = [&](EnumeratorDecl* cur, const std::string& shown)
    {
      // (an enumeration of a class template's instance named through its class, `S<uint8>::Dir`, not as its type prints)
      std::string of = types.toString(enumType, &symbols);
      if (e->parent && e->parent->kind == NodeKind::ClassDecl && e->templateParams.empty() && !e->name.empty() && !enumType->args.empty())
        of = types.toString(types.classType(e->parent, enumType->args), &symbols) + "::" + debugName(e->name.last().symbol);
      constWhy() = "the enumerator " + debugName(cur->name) + " of " + of + " is " + shown + ", which its underlying type " + types.toString(fixed, &symbols) +
                   " cannot hold ([dcl.enum] 5)";
      return std::optional<ConstValue>();
    };
    auto writtenValue = [&](EnumeratorDecl* cur) -> std::optional<ConstValue>
    {
      // (its value as a walk of it typed it: constWalkedCopy)
      std::optional<ConstValue> written = constValue(constWalkedCopy(cur, cur->value, e->file, ectx.scope, e, instance), ectx, depth + 1);
      std::string shown;
      if (fixed && written && written->kind == ConstValue::Kind::Int && !constantFitsType(*written, fixed, shown))
        return notHeld(cur, shown);
      bool holdsItsValue = written && written->kind == ConstValue::Kind::Int && !e->underlying && !e->isClass && types.longBits() == 64;
      return holdsItsValue ? ConstValue::integer(written->i, enumType) : constConverted(written, enumType);
    };
    bool beingFound = false;
    for (const EnumeratorValues* f = enumeratorValues; f; f = f->outer)
      if (f->e == e && f->type == enumType)
      {
        for (const auto& [at, value] : f->values)
          if (at == d)
            return value;
        beingFound = true;
      }
    if (beingFound)
    {
      // One after the enumerator the loop below is at (`X = K, K = 3`: K asked while X is found): d alone, from the
      // last written value up to it, not the loop again from the first, which asked for d again without an end (until
      // 2026-11-10 "constants nested more than 1024 deep"; thread A's battery). A cycle (`X = K, K = X`) still ends there.
      int64_t offset = 0;
      EnumeratorDecl* from = nullptr;
      bool seen = false;
      for (size_t i = e->enumerators.size(); i-- > 0;)
      {
        Decl* m = e->enumerators[i];
        if (m->kind != NodeKind::EnumeratorDecl)
          continue;
        seen = seen || m == d;
        if (!seen)
          continue;
        if (static_cast<EnumeratorDecl*>(m)->value)
        {
          from = static_cast<EnumeratorDecl*>(m);
          break;
        }
        ++offset;
      }
      if (!seen)
        return std::nullopt;
      std::optional<ConstValue> v = from ? writtenValue(from) : std::optional<ConstValue>(ConstValue::integer(0, enumType));
      if (!v)
        return std::nullopt;
      if (!from)
        --offset; // (counting from 0: the first enumerator is 0, offset counted it)
      v->i += offset;
      return v;
    }
    EnumeratorValues found{e, enumType, {}, enumeratorValues};
    enumeratorValues = &found;
    struct Pop
    {
      ~Pop() { enumeratorValues = f.outer; }

      EnumeratorValues& f;
    } pop{found};
    ConstValue next = ConstValue::integer(0, enumType);
    // (a plain enumeration's loop goes on past d to its last enumerator, and keeps them all; one after
    // d that does not evaluate leaves d's value as before, its reason as it was at d, nothing kept)
    std::optional<ConstValue> asked;
    std::string whyAtAsked;
    bool firstEnumerator = true;
    for (Decl* m : e->enumerators)
    {
      if (m->kind != NodeKind::EnumeratorDecl)
        continue;
      auto* cur = static_cast<EnumeratorDecl*>(m);
      if (cur->value)
      {
        std::optional<ConstValue> v = writtenValue(cur);
        if (!v)
        {
          if (asked)
            constWhy() = whyAtAsked;
          return asked;
        }
        next = *v;
      }
      else if (fixed && !firstEnumerator)
      {
        // (the one before plus one: past the type's greatest value, or after a value past it)
        std::string shown;
        if (enumeratorPastType(fixed, next.i - 1, shown) || !constantFitsType(ConstValue::integer(next.i, fixed), fixed, shown))
          return notHeld(cur, shown);
      }
      firstEnumerator = false;
      if (cur == d)
      {
        if (!plain)
          return next;
        asked = next;
        whyAtAsked = constWhy();
      }
      found.values.push_back({cur, next});
      ++next.i;
    }
    if (asked)
    {
      auto table = std::make_shared<EnumeratorTable>();
      for (const auto& [at, value] : found.values)
        table->emplace(at, value);
      {
        std::lock_guard lock(enumeratorTablesMutex);
        enumeratorTables.emplace(enumType, std::move(table));
      }
      constWhy() = whyAtAsked; // (as the evaluation left it at d, where it returned before)
      return asked;
    }
  }
  return std::nullopt;
}

auto GlobalScope::Impl::constDeclaredAlign(ClassDecl* cls, Expr* alignment, const Subst* sp, int depth, bool limit, Scope* in) -> std::optional<int64_t>
{
  if (!alignment)
    return 1;
  DeclContext dc;
  declContextFor(cls, dc);
  if (in)
    dc.scope = in;
  TypeContext ctx2{dc.scope, &dc.params, sp, cls->file ? cls->file->tokens : nullptr, cls->file ? cls->file->text : std::string_view()};
  // `alignas(uint32)`, `alignas(T)`: a name of a type (a class, an enumeration, an alias, a typedef, a type
  // parameter) is C++'s alignas(alignof(type)) ([dcl.align] 3), as the code generator's alignmentValue reads
  // it (until 2026-11-22 no constant: the size of Unreal's `class alignas(uint32) FIoHash` was unknown, and
  // `requires (sizeof(T) > 0)` of every MemoryOps function could not be evaluated for it), and one with template
  // arguments, `alignas(ValueType<A>)` (until 2026-12-22 no constant either). Its own lookup: the walk that resolves
  // the name may not have run yet.
  Expr* named = alignment;
  while (named && named->kind == NodeKind::ParenExpr)
    named = static_cast<ParenExpr*>(named)->inner;
  if (named && named->kind == NodeKind::NameExpr)
  {
    const QualifiedName& name = static_cast<NameExpr*>(named)->name;
    Decl* d = throughNamespaceUsing(lookupQualified(name, ctx2.scope, ctx2.locals, depth + 1, sp), depth).decl;
    if (d && ((d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isType) || d->kind == NodeKind::ClassDecl ||
              d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))))
    {
      NamedType written{};
      written.kind = NodeKind::NamedType;
      written.token = named->token;
      written.name = name;
      const Ty* t = convertType(&written, ctx2, depth + 1);
      if (!t || !t->isKnown() || types.isDependent(t) || t->kind == TyKind::Pack)
        return std::nullopt;
      return constAlignOf(types.stripRef(t), depth + 1);
    }
  }
  Restore requiredRestore(constRequired);
  constRequired = true;
  std::optional<ConstValue> v = constValue(alignment, ctx2, depth + 1);
  if (!v || v->kind != ConstValue::Kind::Int || v->i < 0 || (v->i == 0 && limit))
    return std::nullopt;
  // alignas(0) has no effect, as clang and gcc take it (C++11's [dcl.align] 2 said so): Unreal's lock-free lists'
  // `alignas(TPaddingForCacheContention) TDoublePtr Head;` of a list without padding. Until 2026-11-29 no constant: the
  // size of every class holding one was unknown ("the bound of the array GAllocatorStorage is no constant").
  return v->i == 0 ? 1 : v->i;
}

auto GlobalScope::Impl::typedUnionOfAlternative(Decl* m) -> ClassDecl*
{
  // (the storage member's parent is the anonymous union, whose parent is the typed union)
  Decl* storage = m ? m->parent : nullptr;
  Decl* u = storage ? storage->parent : nullptr;
  if (!u || u->kind != NodeKind::ClassDecl || !static_cast<ClassDecl*>(u)->isTypedUnion)
    return nullptr;
  for (Decl* a : static_cast<ClassDecl*>(u)->alternatives)
    if (a == m)
      return static_cast<ClassDecl*>(u);
  return nullptr;
}

auto GlobalScope::Impl::constBoxedAlternative(ClassDecl* u, const Ty* altTy, const Subst* sp, int depth) -> std::optional<bool>
{
  if (!u->inlineLimit)
    return false;
  std::optional<int64_t> limit = constDeclaredAlign(u, u->inlineLimit, sp, depth, true);
  std::optional<int64_t> size = altTy && altTy->isKnown() && !types.isDependent(altTy) ? constSizeOf(altTy, depth + 1) : std::nullopt;
  if (!limit || !size)
    return std::nullopt;
  return *size > *limit;
}

auto GlobalScope::Impl::boxesAnyAlternative(const Ty* cls, ClassDecl* def) -> std::optional<bool>
{
  if (!def->isTypedUnion || !def->inlineLimit)
    return false;
  Subst subst = substFor(cls);
  const Subst* sp = subst.empty() ? nullptr : &subst;
  for (Decl* a : def->alternatives)
  {
    std::optional<bool> boxed = constBoxedAlternative(def, declaredTypeOf(a, sp, 0), sp, 0);
    if (!boxed || *boxed)
      return boxed;
  }
  return false;
}

auto GlobalScope::Impl::classBasesOf(const Ty* cls, ClassDecl*& def, int depth) -> std::vector<const Ty*>
{
  std::vector<const Ty*> out;
  def = nullptr;
  if (!cls || cls->kind != TyKind::Class || !cls->decl || depth > maxNestedLevels || types.isDependent(cls))
    return out;
  Decl* d = cls->decl;
  if (!d->ownScope)
  {
    Entry e{d, nullptr};
    if (Scope* s = scopeOfEntry(e, 0))
      d = s->owner;
  }
  if (!d || d->kind != NodeKind::ClassDecl || !static_cast<ClassDecl*>(d)->isDefinition)
    return out;
  def = static_cast<ClassDecl*>(d);
  Subst subst = substFor(cls);
  const Subst* sp = subst.empty() ? nullptr : &subst;
  for (const ClassDecl::Base& b : def->bases)
  {
    DeclContext dc;
    declContextFor(def, dc);
    TypeContext ctx2{dc.scope, &dc.params, sp, def->file ? def->file->tokens : nullptr, def->file ? def->file->text : std::string_view()};
    const Ty* bt = convertType(b.type, ctx2, depth + 1);
    if (bt && bt->kind == TyKind::Pack)
      for (const Ty* element : bt->args)
        out.push_back(element);
    else
      out.push_back(bt);
  }
  return out;
}

auto GlobalScope::Impl::classDeclaredPolymorphic(const Ty* cls, int depth) -> bool
{
  ClassDecl* def = nullptr;
  std::vector<const Ty*> bases = classBasesOf(cls, def, depth);
  if (!def)
    return false;
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & (DF_Virtual | DF_Override)) && !(m->flags & (DF_Static | DF_Constructor)) &&
        m->templateParams.empty())
      return true;
  for (const Ty* b : bases)
    if (classDeclaredPolymorphic(b, depth + 1))
      return true;
  return false;
}

auto GlobalScope::Impl::classDeclaredEmpty(const Ty* cls, int depth) -> bool
{
  ClassDecl* def = nullptr;
  std::vector<const Ty*> bases = classBasesOf(cls, def, depth);
  if (!def || classDeclaredPolymorphic(cls, depth))
    return false;
  for (Decl* m : membersRead(def))
    if ((m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef | DF_Friend))) ||
        (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.parts.empty() && static_cast<ClassDecl*>(m)->isDefinition))
      return false; // (a data member, or an anonymous struct's or union's)
  for (const Ty* b : bases)
    if (!classDeclaredEmpty(b, depth + 1))
      return false;
  return true;
}

auto GlobalScope::Impl::classHasBaseAtOffset(const Ty* cls, int depth) -> bool
{
  ClassDecl* def = nullptr;
  std::vector<const Ty*> bases = classBasesOf(cls, def, depth);
  if (!def)
    return false;
  bool anyPolymorphic = false;
  for (const Ty* b : bases)
    anyPolymorphic = anyPolymorphic || classDeclaredPolymorphic(b, depth + 1);
  // Something at offset 0 that takes bytes (the class's own vtable pointer, then each base in the
  // layout's order that is not empty): a base after it is at a non-zero offset.
  bool taken = !anyPolymorphic && classDeclaredPolymorphic(cls, depth);
  for (bool polymorphicPass : {true, false})
    for (const Ty* b : bases)
      if (b && classDeclaredPolymorphic(b, depth + 1) == polymorphicPass)
      {
        if (taken || classHasBaseAtOffset(b, depth + 1))
          return true;
        if (!classDeclaredEmpty(b, depth + 1))
          taken = true;
      }
  return false;
}

bool GlobalScope::hasBaseAtOffset(const Ty* cls) { return impl->classHasBaseAtOffset(cls, 0); }

auto GlobalScope::Impl::classStartsWithBase(const Ty* cls, const Ty* base, int depth) -> bool
{
  if (cls == base)
    return true;
  ClassDecl* def = nullptr;
  ClassDecl* baseDef = nullptr;
  std::vector<const Ty*> bases = classBasesOf(cls, def, depth);
  classBasesOf(base, baseDef, depth);
  if (!def)
    return false;
  if (def == baseDef && cls->args.size() == base->args.size() && std::equal(cls->args.begin(), cls->args.end(), base->args.begin()))
    return true; // (a forward declaration's type and the definition's)
  bool anyPolymorphic = false;
  for (const Ty* b : bases)
    anyPolymorphic = anyPolymorphic || classDeclaredPolymorphic(b, depth + 1);
  if (!anyPolymorphic && classDeclaredPolymorphic(cls, depth))
    return false; // (its own vtable pointer is at the start)
  for (const Ty* b : bases) // (the first one the layout places: the first polymorphic one, or the first)
    if (b && (!anyPolymorphic || classDeclaredPolymorphic(b, depth + 1)))
      return classStartsWithBase(b, base, depth + 1);
  return false;
}

bool GlobalScope::classStartsWith(const Ty* cls, const Ty* base) { return impl->classStartsWithBase(cls, base, 0); }

bool GlobalScope::classDerivesFrom(const Ty* cls, const Ty* base) { return impl->derivesFrom(cls, base); }

auto GlobalScope::Impl::arrayWithoutLength(const Ty* t) -> bool
{
  for (t = types.unqualified(t); t && t->kind == TyKind::Array; t = types.unqualified(t->inner))
    if (t->count == 0 && !t->isZeroBound())
      return true;
  return false;
}

auto GlobalScope::Impl::constSizeOf(const Ty* t, int depth) -> std::optional<int64_t>
{
  if (!t || depth > maxNestedLevels)
    return std::nullopt;
  if (arrayWithoutLength(t))
    return std::nullopt;
  if (const ConstHooks* h = constHooks(); h && h->layout)
  {
    if (measuresLayout(t))
      collectMeasured(t);
    return h->layout(t, false); // the code generator's layout, the exact one
  }
  t = types.unqualified(t);
  if ((t->kind == TyKind::Class || (t->kind == TyKind::Lambda && t->decl)) && exactLayoutOnly)
  {
    layoutNeeded = true;
    return std::nullopt;
  }
  switch (t->kind)
  {
    case TyKind::Bool: return 1;
    case TyKind::Char: case TyKind::Int: case TyKind::Float:
      return t->bits / 8;
    case TyKind::Nullptr: case TyKind::Pointer: case TyKind::LRef: case TyKind::RRef:
    case TyKind::Function:
      return 8;
    case TyKind::MemberPointer:
      // A data member's offset (4 bytes in MSVC's ABI, 8 in Itanium's: setMsvcAbi); a member function,
      // with the adjustment of `this` where its class has a base at an offset (hasBaseAtOffset, the
      // code generator's model).
      if (!t->inner || t->inner->kind != TyKind::Function)
        return msvcAbi ? 4 : 8;
      collectMeasured(t); // (the code generator's answer asks its class's layout)
      return !t->args.empty() && classHasBaseAtOffset(t->args[0], depth + 1) ? 16 : 8;
    case TyKind::Array:
    {
      auto inner = constSizeOf(t->inner, depth + 1);
      if (!inner) return std::nullopt;
      return int64_t(t->count) * *inner;
    }
    case TyKind::Enum:
    {
      // (Of the instance, and off Windows as wide as its enumerators: declaredUnderlying.)
      const Ty* u = declaredUnderlying(types.unqualified(t));
      if (u && u->isKnown())
        return constSizeOf(u, depth + 1);
      return 4; // default: int-sized
    }
    case TyKind::Lambda:
      if (!t->decl)
        return 8;
      [[fallthrough]];
    case TyKind::Class:
    {
      // The code generator's layout, ported (byteLayoutOf); the code generator checks it against its own.
      collectMeasured(t);
      ByteLayoutScope scope;
      std::shared_ptr<const ByteLayout> l = byteLayoutOf(t, depth + 1);
      if (!l)
        return std::nullopt;
      noteFrontLayout(t, l->size, l->align);
      return l->size;
    }
    case TyKind::Vector:
    {
      auto inner = constSizeOf(t->inner, depth + 1);
      if (!inner) return std::nullopt;
      return int64_t(t->count) * *inner;
    }
    default:
      return std::nullopt;
  }
}

auto GlobalScope::Impl::measuresLayout(const Ty* t) -> bool
{
  t = types.unqualified(types.stripRef(t));
  while ((t->kind == TyKind::Array || t->kind == TyKind::Vector) && t->inner)
    t = types.unqualified(t->inner);
  return t->kind == TyKind::Class || t->kind == TyKind::MemberPointer || t->kind == TyKind::Value || (t->kind == TyKind::Lambda && t->decl);
}

auto GlobalScope::Impl::constAlignOf(const Ty* t, int depth) -> std::optional<int64_t>
{
  if (!t || depth > maxNestedLevels) return std::nullopt;
  if (const ConstHooks* h = constHooks(); h && h->layout)
  {
    if (measuresLayout(t))
      collectMeasured(t);
    return h->layout(t, true);
  }
  t = types.unqualified(t);
  if (t->kind == TyKind::Array)
    return constAlignOf(t->inner, depth + 1);
  if ((t->kind == TyKind::Class || (t->kind == TyKind::Lambda && t->decl)) && exactLayoutOnly)
  {
    layoutNeeded = true; // (a static_assert's or a constexpr variable's: the code generator's, with its own layout)
    return std::nullopt;
  }
  if (t->kind == TyKind::Class || (t->kind == TyKind::Lambda && t->decl))
  {
    collectMeasured(t);
    ByteLayoutScope scope;
    std::shared_ptr<const ByteLayout> l = byteLayoutOf(t, depth + 1);
    if (!l)
      return std::nullopt;
    noteFrontLayout(t, l->size, l->align);
    return l->align;
  }
  if (t->kind == TyKind::Lambda)
    return 8;
  auto s = constSizeOf(t, depth);
  if (!s) return std::nullopt;
  if (t->kind == TyKind::MemberPointer)
    return std::min<int64_t>(*s, 8); // (a { function, adjustment } of 16 bytes is aligned as its pointer, as the code generator lays it out)
  return std::max<int64_t>(1, *s);
}

auto GlobalScope::Impl::constFieldOffset(const Ty* t, Decl* m, int depth) -> std::optional<int64_t>
{
  if (!t || !m || depth > maxNestedLevels)
    return std::nullopt;
  t = types.unqualified(types.stripRef(t));
  if (t->kind != TyKind::Class)
    return std::nullopt;
  if (const ConstHooks* h = constHooks(); h && h->offset)
  {
    collectMeasured(t);
    return h->offset(t, m);
  }
  if (exactLayoutOnly)
  {
    layoutNeeded = true;
    return std::nullopt;
  }
  // The code generator's layout, ported (byteLayoutOf): a data member's own place, else its place in a base.
  collectMeasured(t);
  ByteLayoutScope scope;
  std::shared_ptr<const ByteLayout> l = byteLayoutOf(t, depth + 1);
  if (!l)
    return std::nullopt;
  for (const auto& [member, offset] : l->members)
    if (member == m)
    {
      noteFrontOffset(t, m, offset);
      return offset;
    }
  // A member of an anonymous struct or union (Unreal's FLinearColor, `union { struct { f32 R, G, B, A; }; f32 RGBA[4]; }`):
  // its place in that member. (Until 2026-12-21 none: `offsetof(FLinearColor, G)` was no constant.)
  for (const auto& [anonymous, offset] : l->anonymous)
    if (std::optional<int64_t> inner = constFieldOffset(anonymous, m, depth + 1))
    {
      noteFrontOffset(t, m, offset + *inner);
      return offset + *inner;
    }
  for (const auto& [base, offset] : l->bases)
    if (std::optional<int64_t> inner = constFieldOffset(base, m, depth + 1))
    {
      noteFrontOffset(t, m, offset + *inner);
      return offset + *inner;
    }
  return std::nullopt;
}

auto GlobalScope::Impl::constMemberOffset(Expr* e, const TypeContext& ctx, int depth) -> std::optional<int64_t>
{
  std::vector<Expr*> steps; // the members and subscripts, outermost first
  Expr* p = e;
  while (p && (p->kind == NodeKind::MemberExpr || p->kind == NodeKind::IndexExpr) && steps.size() < 32)
  {
    steps.push_back(p);
    p = p->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(p)->base : static_cast<IndexExpr*>(p)->base;
  }
  if (steps.empty() || !p || p->kind != NodeKind::CastExpr)
    return std::nullopt;
  auto* root = static_cast<CastExpr*>(p);
  if (!root->operand || root->operand->kind != NodeKind::LiteralExpr || static_cast<LiteralExpr*>(root->operand)->keyword != Kw::nullptr_)
    return std::nullopt;
  const Ty* pt = types.unqualified(convertType(root->type, ctx, depth + 1));
  if (!pt || pt->kind != TyKind::Pointer || !pt->inner)
    return std::nullopt;
  const Ty* current = types.unqualified(pt->inner);
  int64_t offset = 0;
  for (size_t i = steps.size(); i-- > 0;)
  {
    if (steps[i]->kind == NodeKind::IndexExpr)
    {
      auto* index = static_cast<IndexExpr*>(steps[i]);
      if (current->kind != TyKind::Array || index->args.size() != 1)
        return std::nullopt;
      std::optional<int64_t> k = constEval(index->args[0], ctx, depth + 1);
      std::optional<int64_t> size = constSizeOf(current->inner, depth + 1);
      if (!k || !size)
        return std::nullopt;
      offset += *k * *size;
      current = types.unqualified(current->inner);
      continue;
    }
    auto* m = static_cast<MemberExpr*>(steps[i]);
    if (current->kind != TyKind::Class || m->member.parts.size() != 1)
      return std::nullopt;
    Decl* field = m->resolved;
    if (!field || field->kind != NodeKind::VariableDecl)
    {
      Lookup l;
      Scope* s = classScopeOf(current);
      if (!s || !lookupInScope(s, m->member.parts[0].symbol, l, depth + 1) || !l.decl || l.decl->kind != NodeKind::VariableDecl)
        return std::nullopt;
      field = l.decl;
    }
    if ((field->flags & (DF_Static | DF_Typedef)) || static_cast<VariableDecl*>(field)->bitfield)
      return std::nullopt; // (a bit-field has no offset: the walk's error)
    std::optional<int64_t> at = constFieldOffset(current, field, depth + 1);
    if (!at)
      return std::nullopt;
    offset += *at;
    Scope* in = field->parent && field->parent->kind == NodeKind::ClassDecl ? field->parent->ownScope : nullptr;
    Subst s = memberSubst(current, in, depth + 1); // a base's member: that base's arguments
    const Ty* ft = declaredTypeOf(field, s.empty() ? nullptr : &s, depth + 1);
    if (!ft || !ft->isKnown())
      return std::nullopt;
    current = types.unqualified(types.stripRef(ft));
  }
  return offset;
}

auto GlobalScope::Impl::constCastValue(Type* type, Expr* operand, const TypeContext& ctx, int depth, CastForm form) -> std::optional<ConstValue>
{
  return type ? constCastValue(convertType(type, ctx, depth + 1), operand, ctx, depth, form) : constValue(operand, ctx, depth + 1);
}

auto GlobalScope::Impl::constCastValue(const Ty* t, Expr* operand, const TypeContext& ctx, int depth, CastForm form) -> std::optional<ConstValue>
{
  if (operand && operand->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(operand)->isKeyword && !static_cast<UnaryExpr*>(operand)->postfix &&
      P(static_cast<UnaryExpr*>(operand)->op) == P::Amp)
    if (t && types.unqualified(t)->kind == TyKind::Int)
      if (std::optional<int64_t> offset = constMemberOffset(static_cast<UnaryExpr*>(operand)->operand, ctx, depth + 1))
        return constConverted(ConstValue::integer(*offset, types.intType(64, true)), t); // offsetof(T, member)
  // `(T)x` and `static_cast<T>(x)` to a class: a temporary T direct-initialized from x ([expr.static.cast] 4, [expr.cast] 4),
  // as `T(x)` is: by T's copy constructor from an object of T, its base's part from an object of a derived class, else by
  // the constructor x chooses. Until 2026-12-01 a copy skipped T's copy constructor (`((Counter)c).n` 5 where run time and
  // C++ have 105, silently) and from any other type it was no constant (`static_cast<Base>(derived).x`).
  if (form != CastForm::Reinterpret && operand && t && !t->isReference() && t->isKnown() && !types.isDependent(t) && isObjectType(types.unqualified(t)))
    return constConstructFrom(t, Span<Expr*>{&operand, 1}, ctx, depth);
  // `static_cast<const i32&>(wrapper)`: what the wrapper's conversion function refers to, or gives converted
  if (form != CastForm::Reinterpret && operand && t && t->isReference() && t->isKnown() && !types.isDependent(t) && !isObjectType(types.unqualified(t->inner)))
  {
    bool other = false;
    if (const std::optional<ConstBound> bound = constBoundOf(operand, t, true, ctx, depth, other); other)
      return !bound ? std::nullopt : bound->place ? constRead(*bound->place) : bound->made;
  }
  // `static_cast<Thing&>(base)`: the object that base is a part of
  if (const Ty* given = form != CastForm::Reinterpret && operand && t && t->isReference() && t->isKnown() && !types.isDependent(t) ? constGivenType(operand) : nullptr)
    if (const Ty *want = types.unqualified(t->inner), *have = types.unqualified(types.stripRef(given));
        want->kind == TyKind::Class && have->kind == TyKind::Class && !have->isBraceList() && want != have && constBasePath(want, have, depth + 1))
    {
      std::optional<ConstValue> ran;
      const std::optional<ConstPlace> base = constPlaceOfObject(operand, ctx, depth, true, &ran);
      const std::optional<ConstPlace> derived = base ? constDerivedPlace(*base, t, depth) : std::nullopt;
      return derived ? constRead(*derived) : std::nullopt;
    }
  // `(u8)token`: its conversion function
  if (form != CastForm::Reinterpret && operand && t && !t->isReference() && types.unqualified(t)->isScalar() && constMayBeObject(operand))
    return constCastOf(operand, t, ctx, depth);
  std::optional<ConstValue> v = constValue(operand, ctx, depth + 1);
  if (!v)
  {
    // `(void)arg;` of a parameter or local of the function being run: a discarded value, which reads nothing
    // ([expr.context] 2: no lvalue-to-rvalue conversion of a name that is not volatile), so it is void whatever the
    // name's value, a reference parameter's bound to an object whose value no constant has (Blender's ARRAY_SIZE,
    // `template<class T, usize N> constexpr usize ARRAY_SIZE(const T (&arg)[N]) { (void)arg; return N; }` of a local
    // array, in a static_assert: until 2026-12-19 "a condition the compiler cannot evaluate yet").
    const Expr* named = operand;
    while (named && named->kind == NodeKind::ParenExpr)
      named = static_cast<const ParenExpr*>(named)->inner;
    if (named && named->kind == NodeKind::NameExpr && ctx.env)
      if (const QualifiedName& name = static_cast<const NameExpr*>(named)->name; name.parts.size() == 1 && !name.global && !name.typeQualifier)
        if (t && t->kind == TyKind::Void)
          for (size_t i = ctx.env->size(); i-- > 0;)
            if ((*ctx.env)[i].symbol == name.parts[0].symbol)
            {
              if ((*ctx.env)[i].pack)
                break;
              constWhy().clear();
              return ConstValue::integer(0, types.voidType());
            }
  }
  if (!v)
    return v;
  // `(u32&)f`, `reinterpret_cast<u32&>(f)`: f's bytes read as a u32, as the code generator reads them (a C cast to a reference
  // to a non-const T where no static_cast makes it, [expr.cast] 4), which no constant expression does ([expr.const] 5.15):
  // never f's value converted, which it was (1 for a float's 1065353216) until 2026-11-30.
  if (t && t->isReference() && v->type && v->isScalar() && form != CastForm::Static &&
      types.unqualified(types.stripRef(t)) != types.unqualified(types.stripRef(v->type)) &&
      (form == CastForm::Reinterpret || castNamesBytes(t, types.lref(types.stripRef(v->type)))) &&
      !types.similar(types.unqualified(types.stripRef(t)), types.unqualified(types.stripRef(v->type))))
  {
    if (constWhy().empty())
      constWhy() = "a cast that reads a value's bytes as another type (`(u32&)f`, `reinterpret_cast<u32&>(f)`), which no constant expression does";
    return std::nullopt;
  }
  if (t && t->isReference() && v->type && !v->isScalar())
  {
    // `(T&&)value` (forward, move): the same object, another value category; an array of the
    // element type the target names without its length (`const char(&)[]`) stays what it is. Of an object of a
    // class derived from the target's, its part of that class, a temporary's where it lives to the full expression's end.
    const Ty* want = types.unqualified(types.stripRef(t));
    const Ty* have = types.unqualified(types.stripRef(v->type));
    bool same = want == have || (want->kind == TyKind::Array && have->kind == TyKind::Array && (!want->count || want->count == have->count) &&
                                 want->inner && have->inner && types.unqualified(want->inner) == types.unqualified(have->inner));
    if (same)
      return constNamedValue(operand, *v); // (`static_cast<const T&>(make())`: what was made ends with the full expression)
    if (std::optional<ConstPath> base = want->kind == TyKind::Class && have->kind == TyKind::Class ? constBasePath(have, want, 0) : std::nullopt)
    {
      Expr* source = nullptr;
      const bool polymorphic = !v->target && constPolymorphic(have);
      if (constCategory(operand, source) == 0 && (polymorphic || constDestroyRunsCode(have)))
        if (std::optional<ConstPlace> made = constMaterialize(*v, have); made && polymorphic)
          v->target = std::make_shared<const ConstTarget>(constStorageTarget(*made));
      return constPart(*v, *base);
    }
  }
  if (form != CastForm::Reinterpret)
    constTemporary(operand, v); // (`(void)make()`)
  return constConverted(v, t);
}

auto GlobalScope::Impl::stackRoomLeft() -> bool
{
#if defined(_WIN32)
  static thread_local uintptr_t low = 0;
  if (!low)
  {
    unsigned long long l = 0, h = 0;
    GetCurrentThreadStackLimits(&l, &h);
    low = uintptr_t(l);
  }
  char here;
  return uintptr_t(&here) - low > (uintptr_t(1) << 20);
#else
  return true;
#endif
}

auto GlobalScope::Impl::evaluationTrip(const char* why) -> void
{
  if (constWhy().empty())
    constWhy() = why;
  ++evaluationTrips;
}

namespace
{
  const char* const namesTooDeep = "constants nested more than 1024 deep (each name's value needing the next one's, as a template recursion does)";
  const char* const callsTooDeep = "calls nested more than 512 deep";
  const char* const stackTooDeep = "an evaluation nested deeper than the compiler's stack";
  const char* const cachedTooDeep = "declarations' types, class templates' specialisations, layouts, traits and static members nested more than 4096 deep";
}

auto GlobalScope::Impl::levelsTooDeep() -> const char* { return cachedTooDeep; }

auto GlobalScope::Impl::enterName() -> bool
{
  deepestNames = std::max(deepestNames, ++nameEvaluations);
  if (nameEvaluations > maxNestedNames)
    return evaluationTrip(namesTooDeep), false;
  if (!stackRoomLeft())
    return evaluationTrip(stackTooDeep), false;
  return true;
}

auto GlobalScope::Impl::enterCall() -> bool
{
  deepestCalls = std::max(deepestCalls, ++constCalls());
  if (constCalls() > maxNestedCalls)
    return evaluationTrip(callsTooDeep), false;
  if (!stackRoomLeft())
    return evaluationTrip(stackTooDeep), false;
  return true;
}

auto GlobalScope::Impl::cachedNestingFits(Nesting needed) -> bool
{
  int names = nameEvaluations + needed.names, calls = constCalls() + needed.calls, levels = cachedLevels + needed.levels;
  deepestNames = std::max(deepestNames, names);
  deepestCalls = std::max(deepestCalls, calls);
  deepestLevels = std::max(deepestLevels, levels);
  if (names > maxNestedNames)
    return evaluationTrip(namesTooDeep), false;
  if (calls > maxNestedCalls)
    return evaluationTrip(callsTooDeep), false;
  if (levels > maxNestedLevels)
    return evaluationTrip(cachedTooDeep), false;
  return true;
}

auto GlobalScope::Impl::constantNamedAlone(Decl* d, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  // (Until 2026-12-22 each asker computed it again: a builder whose functions' default template arguments ask its enumerators
  // of each other's calls, Unreal's TNetSerializerBuilder, typed one of them 470,000 times for 5 instances.)
  Decl* of = d && d->templateParams.empty() && (d->kind == NodeKind::EnumeratorDecl || d->kind == NodeKind::VariableDecl) ? d->parent : nullptr;
  bool own = of && (of->kind == NodeKind::ClassDecl || of->kind == NodeKind::EnumDecl);
  for (Decl* p = of; own && p; p = p->parent)
    own = p->kind != NodeKind::FunctionDecl; // (a local class's may be made of the function's arguments)
  const Span<Decl*> params = own ? effectiveParams(of) : Span<Decl*>{};
  if (params.empty())
    return constValueOfDecl(d, ctx, depth);
  Subst whole, ofClass;
  const Subst* around = withPacksWhole(ctx, whole, &params);
  std::vector<const void*> key{d, exactLayoutOnly ? &inStaticAssert : nullptr};
  for (Decl* p : params)
  {
    const Ty* t = around ? around->find(p) : nullptr;
    if (t && t->isKnown() && !types.isDependent(t) && !mentionsUnknown(t))
      ofClass.pairs.push_back({p, t});
    key.push_back(t);
  }
  if (ofClass.pairs.size() == params.size())
    return memberConstant(d, ctx, ofClass);
  // In the template's own code, which does not know the arguments, it has a value where it needs none of them. That is asked
  // for as often, so each answer, none too, is kept for as long as the outermost of these evaluations runs (and nests its own
  // signatures: SignaturesOfItsOwn).
  struct Answer
  {
    std::optional<ConstValue> value;
    std::vector<CollectedUse> uses;
    Nesting needed;
  };
  using Answers = std::map<std::vector<const void*>, Answer>;
  static thread_local Answers* kept = nullptr;
  Answers mine;
  Restore outermost(kept);
  if (!kept)
    kept = &mine;
  if (auto it = kept->find(key); it != kept->end())
  {
    replayUses(it->second.uses);
    return cachedNestingFits(it->second.needed) ? it->second.value : std::nullopt;
  }
  CollectUses collected;
  CachedEvaluation evaluation;
  SignaturesOfItsOwn signatures;
  if (!evaluation.ok)
    return std::nullopt;
  std::optional<ConstValue> v = constValueOfDecl(d, ctx, depth);
  if (!evaluation.tripped() && !evaluation.cutFromOutside() && !(exactLayoutOnly && layoutNeeded))
    kept->emplace(std::move(key), Answer{v, collected.uses, evaluation.needed()});
  return v;
}

auto GlobalScope::Impl::memberConstant(Decl* d, const TypeContext& ctx, const Subst& classSubst) -> std::optional<ConstValue>
{
  // (a static_assert evaluated with the code generator's hooks, which lend it a layout, is not kept: its answers hold with them)
  const bool exact = exactLayoutOnly;
  if (exact && constHooks())
    return constValueOfDecl(d, ctx, 0, &classSubst);
  // A class whose arguments name a template parameter has no value yet. Its evaluation recursed to the
  // nesting limit instead, and was not kept, so every asker recursed again: Unreal Engine's
  // `TAnd<TIsContiguousContainer<CVUnqualifiedOtherRangeType>, TOr<...>>::Value`, asked while a
  // constructor's constraint was checked, tripped 248 million times converting Core.
  for (const Subst::Pair& p : classSubst.pairs)
    if (p.type && types.isDependent(p.type))
      return std::nullopt;
  std::vector<const void*> key{d};
  for (const Subst::Pair& p : classSubst.pairs)
  {
    key.push_back(p.param);
    key.push_back(p.type);
  }
  // A static_assert's answers are its own (a class's layout is left to the code generator there), and one that needed a
  // layout is not kept (layoutNeeded), as a constant function's result is (keptCallKey). Until 2026-12-20 none was kept: a
  // chain of 6 instances was "an evaluation of more than a million steps", and ceres' checks of Eigen's expressions did not end.
  if (exact)
    key.push_back(&inStaticAssert);
  if (const MemberConstant* hit = memberConstants.find(key))
  {
    replayUses(hit->uses);
    if (!cachedNestingFits(hit->needed))
      return std::nullopt;
    return hit->value;
  }
  LayoutOfItsOwn layout;
  CollectUses collected;
  CachedEvaluation evaluation;
  if (!evaluation.ok)
    return std::nullopt;
  std::optional<ConstValue> v = constValueOfDecl(d, ctx, 0, &classSubst);
  if (evaluation.tripped())
    return std::nullopt;
  if (v && !evaluation.cutFromOutside() && !(exact && layoutNeeded))
    memberConstants.keep(std::move(key), *v, collected.uses, evaluation.needed());
  return v;
}
