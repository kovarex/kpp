// GlobalScope::Impl, overload resolution (its declarations in OverloadResolution.hpp, part of GlobalScopeImpl.hpp): a translation unit
// of its own since 2026-11-05 (resolver.cpp split, stage 2), moved without a change.
#include "GlobalScopeImpl.hpp"

auto GlobalScope::Impl::overridesVirtual(const Ty* t, const std::string& key, int depth) -> std::optional<bool>
{
  if (!t || !t->isKnown() || types.isDependent(t) || t->kind != TyKind::Class || depth > maxNestedLevels)
    return std::nullopt;
  ClassDecl* def = classDefinition(t);
  std::vector<const Ty*> bases;
  if (!def || !directBases(t, def, bases))
    return std::nullopt;
  bool unknown = false;
  for (const Ty* b : bases)
  {
    ClassDecl* bd = b && b->kind == TyKind::Class ? classDefinition(b) : nullptr;
    if (!bd)
    {
      unknown = true;
      continue;
    }
    if (key == "~" && hasVirtualDestructor(b))
      return true; // (a base's destructor, virtual by kpp's rule too: design.md 23b)
    // A virtual function of the base itself, or (not marked, or `override(condition)`: an override of its own) of a base of
    // it. Only one of the key's name can have the key: the others' keys are not made (each a declared type under the base's
    // arguments).
    for (Decl* m : membersRead(bd))
      if (m->kind == NodeKind::FunctionDecl && (saysVirtual(m) || (m->flags & DF_Pure)) && !(m->flags & (DF_Static | DF_Constructor)) &&
          m->templateParams.empty() && keyNamed(key, overrideName(static_cast<FunctionDecl*>(m))) &&
          overrideKey(static_cast<FunctionDecl*>(m), b) == key)
        return true;
    std::optional<bool> deeper = overridesVirtual(b, key, depth + 1);
    if (deeper && *deeper)
      return true;
    unknown = unknown || !deeper;
  }
  return unknown ? std::nullopt : std::optional<bool>(false);
}

auto GlobalScope::Impl::virtualIn(FunctionDecl* f, const Ty* t) -> bool
{
  return saysVirtual(f) || (f->overrideCondition && overridesVirtual(t, overrideKey(f, t)) == std::optional<bool>(true));
}

auto GlobalScope::Impl::checkOverrideCondition(FunctionDecl* f, const Ty* t, bool overrides, const ClassReport& report, const std::string& instance) -> void
{
  Subst s = substFor(t);
  if (std::any_of(s.pairs.begin(), s.pairs.end(), [](const Subst::Pair& p) { return !p.type || mentionsUnknown(p.type); }))
    return; // (an instance whose arguments the checker does not know decides nothing)
  DeclContext dc;
  declContextFor(f, dc);
  ParsedFile* file = f->file;
  TypeContext ctx{dc.scope, &dc.params, s.pairs.empty() ? nullptr : &s, file ? file->tokens : nullptr, file ? file->text : std::string_view()};
  ctx.variableTemplate = f; // (whose instance the requirements in the condition are asked for)
  TokenScope tokenScope(ctx.tokens, ctx.text);
  OrdinaryLayout ordinary;
  constWhy().clear();
  std::optional<bool> value = constCondition(f->overrideCondition, ctx, 0);
  if (value && *value == overrides)
    return;
  uint32_t at = UINT32_MAX;
  declaratorEnd(file, f->token, &at);
  // The condition as written, where it is one line's.
  std::string written;
  if (at != UINT32_MAX)
  {
    uint32_t end = at + 1;
    for (int depth = 0; end < file->tokens->size(); ++end)
      if ((*file->tokens)[end].is(P::LParen))
        ++depth;
      else if ((*file->tokens)[end].is(P::RParen) && --depth == 0)
        break;
    written = spelledTokens(file, at, end);
  }
  if (written.empty() || written.size() > 100 || written.find('\n') != std::string::npos)
    written = "override(...)";
  const NamePart& n = f->name.last();
  std::string name = n.special ? std::string("this operator") : debugName(n.symbol);
  std::string text = "`" + written + "` is ";
  if (value)
    text += (*value ? "true" : "false") + (instance.empty() ? ", and " : " in " + instance + ", where ") + name + " overrides " +
            (overrides ? "a virtual function" : "no virtual function");
  else
    text += "no constant" + (instance.empty() ? std::string() : " in " + instance) + (constWhy().empty() ? " that the compiler can evaluate" : ": " + constWhy());
  report(at != UINT32_MAX ? at : f->token, text);
}

auto GlobalScope::Impl::collectOverridden(const Ty* t, const std::string& key, std::vector<FunctionDecl*>& out, int depth) -> bool
{
  if (!t || !t->isKnown() || types.isDependent(t) || t->kind != TyKind::Class || depth > maxNestedLevels)
    return false;
  ClassDecl* def = classDefinition(t);
  std::vector<const Ty*> bases;
  if (!def || !directBases(t, def, bases))
    return false;
  for (const Ty* b : bases)
  {
    ClassDecl* bd = b && b->kind == TyKind::Class ? classDefinition(b) : nullptr;
    if (!bd)
      return false;
    for (Decl* m : bd->members)
      if (m && m->kind == NodeKind::FunctionDecl && (m->flags & (DF_Virtual | DF_Override | DF_Pure)) && !(m->flags & (DF_Static | DF_Constructor)) &&
          m->templateParams.empty() && keyNamed(key, overrideName(static_cast<FunctionDecl*>(m))) &&
          overrideKey(static_cast<FunctionDecl*>(m), b) == key && ((m->flags & DF_Pure) || virtualIn(static_cast<FunctionDecl*>(m), b)))
        out.push_back(static_cast<FunctionDecl*>(m));
    if (!collectOverridden(b, key, out, depth + 1))
      return false;
  }
  return true;
}

auto GlobalScope::Impl::finalOverridden(const Ty* t, const std::string& key, const Ty** base, int depth) -> FunctionDecl*
{
  if (!t || !t->isKnown() || types.isDependent(t) || t->kind != TyKind::Class || depth > maxNestedLevels)
    return nullptr;
  ClassDecl* def = classDefinition(t);
  std::vector<const Ty*> bases;
  if (!def || !directBases(t, def, bases))
    return nullptr;
  for (const Ty* b : bases)
  {
    ClassDecl* bd = b && b->kind == TyKind::Class ? classDefinition(b) : nullptr;
    if (!bd)
      continue;
    // (the key only of a function said final: few are)
    for (Decl* m : membersRead(bd))
      if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Final) && !(m->flags & (DF_Static | DF_Constructor)) && m->templateParams.empty() &&
          overrideKey(static_cast<FunctionDecl*>(m), b) == key)
      {
        if (base)
          *base = b;
        return static_cast<FunctionDecl*>(m);
      }
    if (FunctionDecl* deeper = finalOverridden(b, key, base, depth + 1))
      return deeper;
  }
  return nullptr;
}

auto GlobalScope::Impl::finalOverrideMessage(FunctionDecl* f, FunctionDecl* closed, const Ty* base, const ParsedFile* file, const std::string& instance)
  -> std::string
{
  const NamePart& n = f->name.last();
  std::string name = (f->flags & DF_Destructor) ? std::string("the destructor") : n.special ? std::string("this operator") : debugName(n.symbol);
  return name + (instance.empty() ? std::string() : " in " + instance) + " overrides " + types.toString(base, &symbols) + "'s, which is final (" +
         placeFrom(file, closed->file, closed->token) + "): " + ((f->flags & DF_Destructor) ? "remove that `final`" : "rename it, or remove that `final`");
}

auto GlobalScope::Impl::overriddenFunctions(const Ty* t, const std::string& key, std::vector<std::pair<FunctionDecl*, const Ty*>>& out, int depth)
  -> void
{
  if (!t || !t->isKnown() || types.isDependent(t) || t->kind != TyKind::Class || depth > maxNestedLevels)
    return;
  ClassDecl* def = classDefinition(t);
  std::vector<const Ty*> bases;
  if (!def || !directBases(t, def, bases))
    return;
  for (const Ty* b : bases)
  {
    ClassDecl* bd = b && b->kind == TyKind::Class ? classDefinition(b) : nullptr;
    if (!bd)
      continue;
    FunctionDecl* found = nullptr;
    for (Decl* m : membersRead(bd))
      if (m->kind == NodeKind::FunctionDecl && (m->flags & (DF_Virtual | DF_Override | DF_Pure | DF_Final)) &&
          !(m->flags & (DF_Static | DF_Constructor | DF_Destructor)) && m->templateParams.empty() &&
          keyNamed(key, overrideName(static_cast<FunctionDecl*>(m))) && overrideKey(static_cast<FunctionDecl*>(m), b) == key &&
          ((m->flags & (DF_Pure | DF_Final)) || virtualIn(static_cast<FunctionDecl*>(m), b)))
      {
        found = static_cast<FunctionDecl*>(m);
        break;
      }
    if (found)
      out.emplace_back(found, b);
    else
      overriddenFunctions(b, key, out, depth + 1);
  }
}

auto GlobalScope::Impl::overrideResultError(FunctionDecl* f, const Ty* self, const std::string& key, const ParsedFile* file, const std::string& instance)
  -> std::string
{
  if (f->flags & DF_Destructor)
    return {};
  std::vector<std::pair<FunctionDecl*, const Ty*>> overridden;
  overriddenFunctions(self, key, overridden);
  if (overridden.empty())
    return {};
  // (a result not known, or one that waits for deduction, is not judged)
  auto resultOf = [&](FunctionDecl* g, const Ty* cls) -> const Ty*
  {
    Subst s = substFor(cls);
    const Ty* t = declaredTypeOf(g, s.pairs.empty() ? nullptr : &s, 0);
    const Ty* r = t && t->kind == TyKind::Function ? t->inner : nullptr;
    return r && r->isKnown() && !types.isDependent(r) && !mentionsUnknown(r) && !containsAuto(r) ? r : nullptr;
  };
  const Ty* r = resultOf(f, self);
  if (!r)
    return {};
  for (auto [g, base] : overridden)
  {
    const Ty* s = resultOf(g, base);
    if (!s || s == r)
      continue;
    bool covariant = false;
    // (covariant: both pointers, both lvalue or both rvalue references, the same cv themselves, to the class or one derived from
    // it, as cv-qualified or less)
    if (r->kind == s->kind && (r->kind == TyKind::Pointer || r->isReference()) && r->isConst == s->isConst && r->isVolatile == s->isVolatile &&
        r->inner && s->inner && r->inner->kind == TyKind::Class && s->inner->kind == TyKind::Class && (!r->inner->isConst || s->inner->isConst) &&
        (!r->inner->isVolatile || s->inner->isVolatile))
    {
      const Ty* rc = types.unqualified(r->inner);
      const Ty* sc = types.unqualified(s->inner);
      covariant = rc == sc || derivesFrom(rc, sc);
      // (its base accessible in the code of the class that overrides, [class.virtual] 8)
      std::vector<Scope*> context;
      accessContext(f, context);
      if (covariant && (rc == sc || !accessErrors || baseAccessibleAt(rc, sc, f, context, self)))
        continue;
    }
    const NamePart& n = f->name.last();
    std::string name = n.special ? std::string("this operator") : debugName(n.symbol);
    std::string other = types.toString(base, &symbols) + (n.special ? std::string("'s") : "::" + name);
    return name + (instance.empty() ? std::string() : " in " + instance) + " returns " + types.toString(r, &symbols) + " and overrides " + other +
           ", which returns " + types.toString(s, &symbols) + " (" + placeFrom(file, g->file, g->token) + "): " +
           (covariant ? types.toString(types.unqualified(s->inner), &symbols) + " is a base of " + types.toString(types.unqualified(r->inner), &symbols) +
                          " that is not accessible in " + codeName(f)
                      : std::string("an override returns the type the function it overrides returns, or a pointer or reference to a class derived from the "
                                    "class that one does"));
  }
  return {};
}

auto GlobalScope::Impl::checkFinalBases(const Ty* t, ClassDecl* def, const ClassReport& report) -> void
{
  if (!t || !def || !def->file || def->file->isImported || def->bases.empty())
    return;
  // (a destructor of its own overrides a final one: Walker::checkOverride says so there)
  bool ownDestructor = false;
  for (Decl* m : membersRead(def))
    ownDestructor = ownDestructor || (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Destructor));
  for (const ClassBase& b : classBases(t, def->ownScope, 0).list)
  {
    const Ty* e = b.type;
    const bool known = e && e->kind == TyKind::Class && e->isKnown() && !types.isDependent(e);
    ClassDecl* bd = known && !pastInstanceBases(t, e) ? classDefinition(e) : nullptr;
    if (!bd)
      continue;
    Decl* closed = bd->isFinal ? bd : nullptr;
    if (!closed && !ownDestructor)
      for (Decl* m : membersRead(bd))
        if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Destructor) && (m->flags & DF_Final))
          closed = m;
    if (!closed)
      continue;
    std::string name = !t->args.empty() ? types.toString(t, &symbols) : def->name.empty() ? std::string("this class") : namePartText(def->name.last());
    report(def->bases[b.written].type->token, name + " derives from " + types.toString(e, &symbols) +
                                                  (closed == bd ? ", which is final (" : ", whose destructor is final (") +
                                                  placeFrom(def->file, closed->file, closed->token) + "): remove that `final`, or derive from another class");
  }
}

auto GlobalScope::Impl::checkOwnBase(const Ty* t, ClassDecl* def, const ClassReport& report) -> void
{
  if (!t || !def || !def->ownScope || def->bases.empty())
    return;
  // (its base clause read, whoever else asks for it: one that asks about the class itself is said there, clauseAsksItself)
  (void)writtenBases(t, def->ownScope, 0);
  if (def->ownScope->basesLinked || asksItselfInClause(t))
    return;
  const BasesEnd end = basesEnd(t);
  if (end == BASES_Endless || (end == BASES_End && !recordingInto))
    return;
  t = types.unqualified(t);
  // (what the bases on the way read is read by the class's walk, so that an edit which makes it its own base finds it)
  const std::vector<const Ty*> way = wayThroughBases(t, t, recordingInto != nullptr);
  auto name = [&](const Ty* cls)
  {
    const std::string text = types.toString(cls, &symbols);
    return text.size() > 200 ? text.substr(0, 200) + "..." : text;
  };
  if (end == BASES_Many)
  {
    ++endlessBases; // (each of its bases may have as many: the checks of instances end with it)
    report(def->token, name(t) + " has more than " + std::to_string(maxBasesOfOne) + " bases, theirs included");
  }
  if (end == BASES_Many || way.empty())
    return;
  std::string chain;
  for (size_t i = 0; i < way.size() && i < 8; ++i)
    chain += name(way[i]) + " : ";
  report(def->token, name(t) + " derives from itself (" + chain + (way.size() > 8 ? "... : " : "") + name(t) +
                       "): a class is not complete where it is its own base");
}

auto GlobalScope::Impl::checkInstanceBases(const Ty* t, ClassDecl* def, const ClassReport& report) -> void
{
  checkOwnBase(t, def, report);
  checkFinalBases(t, def, report);
  // Only a class with a virtual function, its own or a base's, or a member that says `override` (of nothing, a mixin over a
  // plain base) has anything to check: most (Vector<int>) have neither, and the check's overrideKey types each member (0.7 s
  // of a game build on one thread, B's profile 2026-11-07).
  bool anySays = false;
  for (Decl* m : membersRead(def))
    anySays = anySays || (m->kind == NodeKind::FunctionDecl && (m->flags & (DF_Override | DF_Final)));
  if (!anySays && polymorphicClass(t) != std::optional<bool>(true))
    return;
  const std::string instance = types.toString(t, &symbols);
  for (Decl* m : membersRead(def))
  {
    if (m->kind != NodeKind::FunctionDecl || !m->templateParams.empty() || (m->flags & (DF_Static | DF_Constructor)))
      continue;
    auto* f = static_cast<FunctionDecl*>(m);
    const std::string key = overrideKey(f, t);
    // (none overrides a base's final function, [class.virtual] 4, as Walker::checkOverride says of a class's own)
    const Ty* finalBase = nullptr;
    if (FunctionDecl* closed = finalOverridden(t, key, &finalBase))
    {
      report(m->token, finalOverrideMessage(f, closed, finalBase, def->file, instance));
      continue;
    }
    // (an override returns what the function it overrides returns, or a covariant pointer or reference, as Walker::checkOverride
    // says of a class's own)
    if (m->flags & (DF_Override | DF_Final))
      if (const std::string error = overrideResultError(f, t, key, def->file, instance); !error.empty())
      {
        report(m->token, error);
        continue;
      }
    if ((m->flags & DF_Destructor) && !(m->flags & DF_Override))
      continue; // (a destructor need not say it, Q5, but one that does overrides)
    const bool says = (m->flags & (DF_Override | DF_Final)) != 0;
    if (says && !(m->flags & DF_Override))
      continue; // (`final` alone may end a new virtual function)
    const std::optional<bool> overrides = overridesVirtual(t, key, 0);
    if (overrides && f->overrideCondition)
      checkOverrideCondition(f, t, *overrides, report, instance);
    if (!overrides || f->overrideCondition || *overrides == says)
      continue;
    const NamePart& n = f->name.last();
    const std::string name = (m->flags & DF_Destructor) ? std::string("the destructor") : n.special ? std::string("this operator") : debugName(n.symbol);
    // (an instance whose base is its parameter overrides or not by that argument: a mixin over a plain base)
    uint32_t overrideToken = UINT32_MAX;
    const std::string old = spelledTokens(def->file, m->token, declaratorEnd(def->file, m->token, &overrideToken));
    if (says)
      report(overrideToken != UINT32_MAX ? overrideToken : m->token,
             name + " says override and overrides no virtual function in " + instance +
               " (one that overrides in some instances alone says `override(condition)`): remove `override`");
    else
      report(m->token, name + " overrides a virtual function in " + instance + ": write `" + old + " override`, not `" + old + "`");
  }
}

auto GlobalScope::Impl::isBaseClass(const Ty* base, const Ty* derived) -> bool
{
  derived = types.unqualified(types.stripRef(derived));
  base = types.unqualified(types.stripRef(base));
  // A lambda's closure type as a base (`template<class F> struct Holder : private F`): its class has no scope of bases,
  // so the bases as types.
  if (base->kind == TyKind::Lambda)
    return derived->kind == TyKind::Class && !types.isDependent(derived) && derivesFrom(derived, base);
  Scope* in = classScopeOf(base), *cls = classScopeOf(derived);
  // The scopes link a class template by the bases of its primary, whatever specialization of it a base is (`struct Far :
  // Impl<i32, bool>` beside `Impl<A, bool>`): with one on the way the bases as types say it (where the arguments are known, a
  // class's of a function's instance as that instance's).
  auto told = [&](const Ty* t)
  {
    return !types.isDependent(t) && t->decl &&
           (TypeTable::ofInstance(t) || (t->decl->templateParams.empty() && (outsideTemplates(t->decl) || instanceSubstOf(t->decl))));
  };
  const bool inClause = !basesInProgress.empty() && (readingBasesOf(derived) || linkedInClause(derived, cls, in));
  const bool linked = !inClause && isBaseScope(in, cls);
  if (linked && !(told(base) && told(derived) && (replaceableBySpecialisation(in->owner) || replaceableBefore(cls, in, 0))))
  {
    // The scopes link a class template's instances as one: `IsPtr<int> : Constant<bool, false>`
    // derives from no Constant<bool, true>. An instance is a base only as one the bases make
    // (when they can be told).
    if (base->kind != TyKind::Class || !TypeTable::ofInstance(base) || !base->decl || !base->decl->ownScope || types.isDependent(base) || types.isDependent(derived))
      return true;
    bool leftOut = false;
    if (derivesFromInstance(derived, cls, base, 0, &leftOut))
      return true;
    if (leftOut) // (its base clause asks for this, by way of what asks here: it has none yet, whatever the scopes link)
      return false;
    const Ty* actual = instantiationOfBase(derived, cls, base->decl->ownScope, 0);
    return !actual || !actual->isKnown() || types.isDependent(actual) || mentionsUnknown(actual);
  }
  // (the class itself, or its template where the arguments are not known; another instance of its template may be a base:
  // derivesFrom)
  if (derived == base ||
      (derived->decl == base->decl && (!TypeTable::ofInstance(derived) || !TypeTable::ofInstance(base) || types.isDependent(derived) || types.isDependent(base))))
    return false;
  // An instantiation, or a class whose chain of bases, as the scopes link them (without
  // arguments), loses one (`class UtilitySprite : public UtilitySpriteInstance<Sprite>` with
  // `template<class T> class UtilitySpriteInstance : public T`): the bases as types.
  return (linked || inClause || TypeTable::ofInstance(derived) || hasUnlinkedBase(cls)) && derivesFrom(derived, base);
}

auto GlobalScope::Impl::hasUnlinkedBase(Scope* cls, int depth, const Scope* in, const Scope* also) -> bool
{
  auto unlinked = [&](Scope* s)
  {
    if (s->baseTypes.empty())
      return false;
    ensureBases(s, depth);
    return s->baseScopes.size() < s->baseTypes.size();
  };
  return cls && (unlinked(cls) || anyBaseScope(cls, depth, [&](Scope* b) { return replaceableBySpecialisation(b->owner) || unlinked(b); }, true, {in, also}));
}

auto GlobalScope::Impl::isBaseScope(Scope* base, Scope* derived, int depth) -> bool
{
  return base && derived && anyBaseScope(derived, depth, [&](Scope* b) { return b == base; });
}

auto GlobalScope::Impl::classScopeOf(const Ty* t) -> Scope*
{
  t = types.unqualified(types.stripRef(t));
  if (!t || t->kind != TyKind::Class || !t->decl)
    return nullptr;
  if (t->decl->ownScope)
    return t->decl->ownScope;
  Entry e{t->decl, nullptr};
  return scopeOfEntry(e, 0);
}

auto GlobalScope::Impl::enumWithMembers(const Ty* t) -> EnumDecl*
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!t || t->kind != TyKind::Enum || !t->decl)
    return nullptr;
  Decl* def = t->decl;
  if (!def->ownScope)
  {
    Entry e{def, nullptr};
    if (Scope* s = scopeOfEntry(e, 0))
      def = s->owner;
  }
  if (!def || def->kind != NodeKind::EnumDecl || !(static_cast<EnumDecl*>(def)->isKpp || static_cast<EnumDecl*>(def)->isExplicitType))
    return nullptr;
  return static_cast<EnumDecl*>(def);
}

auto GlobalScope::Impl::enumWithConstructors(const Ty* t) -> EnumDecl*
{
  EnumDecl* def = enumWithMembers(t);
  if (def)
    for (Decl* m : def->members)
      if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor))
        return def;
  return nullptr;
}

auto GlobalScope::Impl::enumConversion(const Ty* from, const Ty* to, bool direct) -> FunctionDecl*
{
  EnumDecl* def = types.isDependent(from) ? nullptr : enumWithMembers(from);
  if (!def || !to)
    return nullptr;
  const Ty* want = types.unqualified(types.stripRef(to));
  const Subst own = substFor(types.unqualified(types.stripRef(from)));
  for (Decl* m : def->members)
  {
    if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Conversion) || (!direct && !(m->flags & DF_Implicit)))
      continue;
    const Ty* ft = declaredTypeOf(m, own.empty() ? nullptr : &own, 0);
    if (ft && ft->kind == TyKind::Function && ft->inner && types.unqualified(types.stripRef(ft->inner)) == want)
      return static_cast<FunctionDecl*>(m);
  }
  return nullptr;
}

// design.md 24: the one rule for which constructor a construction runs, for codegen, the interpreter
// and the checker (GlobalScope::chooseConstructor says what it does). implicitOnly: an implicit
// conversion, which no explicit constructor makes (an explicit(cond) template's cond is decided by
// the caller, with its arguments deduced). ambiguous, when given: whether the choice was.
auto GlobalScope::Impl::chooseConstructor(const Ty* classType, const std::vector<const Ty*>& argTypes, const std::vector<bool>* nullConstants,
                                          const Ty** inheritedFrom, bool implicitOnly, bool* ambiguousOut, GlobalScope::ObjectFrom* from, const Ty* reference,
                                          bool explicitToo) -> FunctionDecl*
{
  if (inheritedFrom)
    *inheritedFrom = nullptr;
  if (ambiguousOut)
    *ambiguousOut = false;
  if (from)
    *from = {};
  const Ty* p = classType ? types.unqualified(types.stripRef(classType)) : nullptr;
  if (p && p->kind == TyKind::Enum)
  {
    // A kpp enum's own constructors (kovarex, 2026-11-11), chosen as a class's; an enum inherits none.
    EnumDecl* e = types.isDependent(p) ? nullptr : enumWithConstructors(p);
    if (!e)
      return nullptr;
    Subst own = substFor(p);
    std::vector<FunctionDecl*> candidates;
    for (Decl* m : e->members)
      if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor))
        if (auto* f = static_cast<FunctionDecl*>(m); !implicitOnly || (f->explicitCondition && !f->templateParams.empty()) || !isExplicit(f, own.empty() ? nullptr : &own))
          candidates.push_back(f);
    bool ambiguous = false;
    FunctionDecl* chosen = candidates.empty() ? nullptr : chooseAmong(candidates, argTypes, own.empty() ? nullptr : &own, nullptr, ambiguous, nullptr, nullConstants);
    if (ambiguousOut)
      *ambiguousOut = ambiguous;
    return chosen;
  }
  ClassDecl* def = p && p->kind == TyKind::Class ? classDefinition(p) : nullptr;
  if (!def || types.isDependent(p))
    return nullptr;
  // (for an implicit conversion: no explicit constructor; a template's explicit(cond) is asked once the arguments have
  // deduced its parameters)
  auto converts = [&](FunctionDecl* f, const Subst& s)
  { return (f->explicitCondition && !f->templateParams.empty()) || !isExplicit(f, s.empty() ? nullptr : &s); };
  auto parameterTypes = [&](FunctionDecl* f, const Subst& s)
  {
    std::vector<const Ty*> out;
    for (Decl* param : f->params)
      out.push_back(declaredTypeOf(param, s.empty() ? nullptr : &s, 0));
    return out;
  };
  const Subst ofClass = substFor(p);
  std::vector<const Ty*> inherited;
  inheritedConstructorSources(def, p, inherited, 0);
  // A constructor template is never instantiated to take the class itself by value, its first parameter, with every other
  // one defaulted ([class.copy.ctor] 5): `template<typename T> W(T value)` or `template<typename... A> W(A... values)` is no
  // candidate for a W, which the implicit copy or move constructor takes (null here: constructInto's copy, the
  // interpreter's). Until 2026-12-02 a direct-initialization ran the template's body where C++ copies, silently: `W c(a)`,
  // `W c{a}`, `new W(a)`, `W(a)`, `W c(std::move(a))` of a class declaring no copy constructor.
  const Ty* single = !argTypes.empty() && argTypes[0] ? types.unqualified(types.stripRef(argTypes[0])) : nullptr;
  auto takesItselfByValue = [&](FunctionDecl* f)
  {
    if (single != p || f->templateParams.empty() || f->params.empty())
      return false;
    auto* first = static_cast<ParamDecl*>(f->params[0]);
    const Ty* t = declaredTypeOf(first, ofClass.empty() ? nullptr : &ofClass, 0);
    if (!t || t->kind != TyKind::Param || std::find(f->templateParams.begin(), f->templateParams.end(), t->decl) == f->templateParams.end())
      return false; // (a reference, the class's own parameter, any other type: no copy constructor's signature)
    if (first->isPack)
      return f->params.size() == 1 && argTypes.size() == 1; // (its one element)
    // The other parameters as the arguments leave them: those not given an argument keep their defaults, and a pack given
    // one is a parameter with none.
    size_t positional = 1;
    for (size_t i = 1; i < f->params.size(); ++i)
      if (auto* other = static_cast<ParamDecl*>(f->params[i]); !other->isPack)
      {
        if (!other->defaultValue)
          return false;
        ++positional;
      }
    return argTypes.size() <= positional;
  };
  std::vector<FunctionDecl*> candidates;
  // Every own non-template constructor's parameters, an explicit one's too, which hides an inherited
  // one with the same parameters whether or not it converts (D's review); computed only when the
  // class inherits constructors.
  std::vector<std::vector<const Ty*>> ownParameters;
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor))
    {
      auto* f = static_cast<FunctionDecl*>(m);
      if (!inherited.empty() && f->templateParams.empty())
        ownParameters.push_back(parameterTypes(f, ofClass));
      if ((implicitOnly && !converts(f, ofClass)) || takesItselfByValue(f))
        continue;
      candidates.push_back(f);
    }
  size_t own = candidates.size();
  std::vector<const Ty*> chain{p};
  chain.insert(chain.end(), inherited.begin(), inherited.end());
  std::vector<const Ty*> declaringBase(candidates.size(), nullptr);
  // Each inherited one is typed under its base's arguments, which two instances of one class template have as two (`struct Both :
  // Base<i32>, Base<i64> { using Base<i32>::Base; using Base<i64>::Base; };`).
  std::vector<Subst> baseArgs;
  baseArgs.reserve(inherited.size());
  std::vector<const Subst*> candidateArgs(inherited.empty() ? 0 : candidates.size(), nullptr);
  for (const Ty* bt : inherited)
  {
    ClassDecl* bd = classDefinition(bt);
    if (!bd)
      continue;
    const Subst& bs = baseArgs.emplace_back(substFor(bt));
    for (Decl* m : membersRead(bd))
    {
      if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Constructor))
        continue;
      auto* f = static_cast<FunctionDecl*>(m);
      std::vector<const Ty*> params = f->templateParams.empty() ? parameterTypes(f, bs) : std::vector<const Ty*>{};
      const Ty* first = !params.empty() && params[0] ? types.unqualified(types.stripRef(params[0])) : nullptr;
      if (argTypes.size() == 1 && first && first->kind == TyKind::Class && !types.isDependent(first) &&
          std::find(chain.begin(), chain.end(), first) != chain.end())
        continue; // a copy or move constructor of the base, or one taking the class itself
      if (!params.empty() && std::find(ownParameters.begin(), ownParameters.end(), params) != ownParameters.end())
        continue; // hidden by the class's own constructor with these parameters
      if (implicitOnly && !converts(f, bs))
        continue;
      candidates.push_back(f);
      declaringBase.push_back(bt);
      candidateArgs.push_back(&bs);
    }
  }
  // The one object given, of a known class: one of the class itself, or of a class derived from it (related), is copied or
  // moved where the implicit constructors, or the class's own, take it best; one of another class may convert itself.
  const Ty* object = argTypes.size() == 1 && single && single->kind == TyKind::Class && !single->isBraceList() && single->isKnown() &&
                         !types.isDependent(single) && !mentionsUnknown(single)
                       ? single
                       : nullptr;
  const bool related = object && (object == p || isBaseClass(p, object));
  // A copy or move constructor of the class's own.
  auto copiesOne = [&](FunctionDecl* f) { return f->templateParams.empty() && !f->params.empty() && selfParameter(f->params[0], def, p) != 0; };
  const std::function<bool(size_t, Subst&)> afterDeduction = [&](size_t candidate, Subst& deduced)
  {
    FunctionDecl* f = candidates[candidate];
    if (implicitOnly && f->explicitCondition && isExplicit(f, &deduced))
      return false;
    if (argTypes.size() == 1 && !f->templateParams.empty() && isFunctionImpl(p) && !callableWith(argTypes[0], p, 0))
      return false; // (a std::Function takes what gives a result of its own: conversionRank's rule)
    if (!object || f->params.empty())
      return true;
    const Ty* base = declaringBase[candidate];
    if (!related && !base)
      return true;
    const Ty* first = declaredTypeOf(f->params[0], &deduced, 0);
    if (first && first->kind == TyKind::Pack)
      first = first->args.size() == 1 ? first->args[0] : nullptr;
    if (!first || !first->isKnown() || types.isDependent(first))
      return true;
    // Never instantiated to take its class by value ([class.copy.ctor] 5: `template<class K, u32 N> F(F<K, N> other)`), and an
    // inherited one is no candidate where it is a copy or move constructor of its base, or takes the class itself or a class
    // between the two ([over.match.funcs] 8).
    const Ty* to = types.unqualified(types.stripRef(first));
    if (!first->isReference())
      return to != (base ? base : p);
    return !base || !((to == base || isBaseClass(base, to)) && (to == p || isBaseClass(to, p)));
  };
  // What is no declared constructor and takes the object beside them: what madeOf says of it, a conversion function, or null
  // for the implicit copy or move constructor.
  std::vector<ConversionFunction> functions;
  std::vector<const ConversionFunction*> madeOf;
  bool conversionTied = false; // (two of the functions convert it equally well)
  Subst madeArgs[2]; // (each candidate typed under arguments of its own: no template of theirs is compared with another)
  const std::function<void(std::vector<Candidate>&)> beside = [&](std::vector<Candidate>& viable)
  {
    static FunctionDecl implicitConstructor;
    auto add = [&](FunctionDecl* f, const Ty* param, int rank, const Subst* args, const ConversionFunction* function)
    {
      Candidate c{f, {rank}, 0, 0, {param}};
      c.subst = args;
      c.index = candidates.size() + madeOf.size();
      c.conversion = function;
      c.plainObject = function && !function->refQualified() ? 0 : SIZE_MAX;
      c.resultRank = function ? function->rank : 0;
      madeOf.push_back(function);
      viable.push_back(std::move(c));
    };
    if (related)
    {
      if (std::all_of(viable.begin(), viable.end(), [&](const Candidate& c) { return c.index < own && copiesOne(c.f); }))
        return; // (objectCopy's to say how it is copied)
      const SpecialMembers special = specialMembersOf(def, p);
      auto moves = [&]
      {
        const GlobalScope::ObjectCopy::By by = objectCopy(p, GlobalScope::Given::Ending).by;
        return by == GlobalScope::ObjectCopy::By::Move || by == GlobalScope::ObjectCopy::By::Unknown;
      };
      // (a move constructor `= default` that is deleted, as a part cannot be moved, is no candidate, [class.copy.ctor] 10)
      std::erase_if(viable, [&](const Candidate& c)
                    { return (c.f->flags & DF_Default) && c.index < own && copiesOne(c.f) && selfParameter(c.f->params[0], def, p) == 3 && !moves(); });
      auto addImplicit = [&](const Ty* param, const Subst* args)
      {
        if (int rank = conversionRank(argTypes[0], param, 0, false); rank < NotViable)
          add(&implicitConstructor, param, rank, args, nullptr);
      };
      if (!special.copyCtorDeclared)
        addImplicit(types.lref(types.qualified(p, implicitCopyTakesConst(p, 0), false)), &madeArgs[0]);
      if (!special.copyCtorDeclared && !special.moveCtorDeclared && !special.copyAssignDeclared && !special.moveAssignDeclared &&
          !special.destructor && argTypes[0]->kind != TyKind::LRef && moves())
        addImplicit(types.rref(p), &madeArgs[1]);
      return;
    }
    if ((viable.empty() && !from) || !hasConversionOperator(object))
      return;
    const Ty* converted = conversionObject(argTypes[0]);
    auto addFunction = [&](const ConversionFunction& function)
    {
      // Its implicit object parameter, of the object's class wherever it is declared ([over.match.funcs] 4).
      const Ty* self = types.qualified(object, (function.f->flags & DF_Const) != 0, (function.f->flags & DF_Volatile) != 0);
      const bool ends = FunctionDecl::RefQualifier(function.f->refQualifier) == FunctionDecl::RefQualifier::RValue;
      add(function.f, ends ? types.rref(self) : types.lref(self), function.addedQualifiers ? 1 : 0, &function.args, &function);
    };
    if (implicitOnly)
    {
      functions = conversionFunctions(converted, p, reference ? ConversionKind::ToValue : ConversionKind::ToType, explicitToo, false);
      if (reference)
        std::erase_if(functions, [&](const ConversionFunction& function) { return dropsQualifiers(types.stripRef(function.result), reference->inner); });
      for (const ConversionFunction& function : functions)
        addFunction(function);
      return;
    }
    // A direct-initialization: a constructor that takes the object as it is comes before those that a conversion of the object
    // is needed for, the class's copy and move constructors among them ([over.match.ctor]). Of those, the object's conversion
    // to the class itself comes before what another constructor takes: made in place where the function gives an object (CWG
    // 2327), copied or moved where it gives a reference to one.
    std::erase_if(viable, [&](const Candidate& c) { return c.index < own && copiesOne(c.f) && c.ranks[0] >= 4; });
    if (std::any_of(viable.begin(), viable.end(), [](const Candidate& c) { return c.ranks[0] < 4; }))
      return;
    const ConversionFunction* best = conversionToCopy(p, def, converted, functions, conversionTied);
    if (functions.empty() && viable.empty())
    {
      // (no constructor takes it: an object of the class that a function gives needs none)
      functions = conversionFunctions(converted, p, ConversionKind::ToObject, true, false);
      best = bestConversion(functions, conversionTied);
    }
    if (functions.empty())
      return;
    best = best ? best : &functions[0];
    if (best->result->isReference() && !conversionTied && objectCopy(p, GlobalScope::givenAs(best->result)).none)
      return;
    if (types.unqualified(types.stripRef(best->result)) == p)
      return addFunction(*best);
    add(best->f, types.lref(types.qualified(p, true, false)), 5, &best->args, best);
    viable.back().conversion = nullptr; // (its parameter is a constructor's)
  };
  size_t index = 0;
  bool ambiguous = false;
  std::vector<FunctionDecl*> tied;
  const bool userDefined = !implicitOnly || argTypes.size() != 1 || related || !argTypes[0] || types.stripRef(argTypes[0])->isBraceList();
  FunctionDecl* chosen = nullptr;
  if (!candidates.empty() || (object && from))
    chosen = chooseAmong(candidates, argTypes, ofClass.empty() ? nullptr : &ofClass, nullptr, ambiguous, nullptr, nullConstants, &tied, nullptr,
                         inherited.empty() ? nullptr : &candidateArgs, &index, &afterDeduction, object ? &beside : nullptr, userDefined);
  // A struct's member-wise construction (design.md 30) that takes the arguments better than the deleted or tied
  // constructors chosen: none of them (SelectSlotParameters<T>'s deleted (T, i8) and (T, u8), tied for (T, u16) by narrowing, made its
  // member-wise (T, u16) unreachable, which the C++ constructor it replaced was not; kovarex, 2026-11-22).
  if ((chosen || ambiguous) && memberwiseBesideConstructors(def) && memberwiseOutranks(p, def, argTypes, chosen, tied, ofClass))
  {
    chosen = nullptr;
    ambiguous = false;
  }
  const bool made = chosen && index >= candidates.size(); // (no declared constructor)
  ambiguous = ambiguous || (made && conversionTied);
  if (made && !ambiguous && from)
  {
    if (const ConversionFunction* function = madeOf[index - candidates.size()])
      *from = objectOf(*function);
    else
      from->by = GlobalScope::ObjectFrom::By::Object;
  }
  if (made)
  {
    // (tied with a declared one: that one, as where declared ones tie)
    auto declared = std::find_if(tied.begin(), tied.end(), [&](FunctionDecl* f) { return std::find(candidates.begin(), candidates.end(), f) != candidates.end(); });
    chosen = ambiguous && declared != tied.end() ? *declared : nullptr;
    index = size_t(std::find(candidates.begin(), candidates.end(), chosen) - candidates.begin());
  }
  const Ty* declaring = chosen ? declaringBase[index] : nullptr;
  if (from && (ambiguous || !made))
  {
    // (two copy or move constructors of its own that tie are objectCopy's to refuse)
    const bool copies = related && (ambiguous ? std::all_of(tied.begin(), tied.end(), copiesOne) : !chosen || (!declaring && copiesOne(chosen)));
    from->by = copies    ? GlobalScope::ObjectFrom::By::Object
             : ambiguous ? GlobalScope::ObjectFrom::By::Ambiguous
             : chosen    ? GlobalScope::ObjectFrom::By::Constructor
                         : GlobalScope::ObjectFrom::By::Nothing;
    from->function = chosen;
    from->in = declaring;
  }
  if (ambiguousOut)
    *ambiguousOut = ambiguous;
  if (inheritedFrom)
    *inheritedFrom = declaring;
  return chosen;
}

auto GlobalScope::Impl::conversionToCopy(const Ty* t, ClassDecl* def, const Ty* object, std::vector<ConversionFunction>& functions, bool& ambiguous)
  -> const ConversionFunction*
{
  functions = conversionFunctions(object, t, ConversionKind::ToType, true, false);
  if (functions.empty())
    return nullptr;
  const SpecialMembers special = specialMembersOf(def, t);
  const bool declared = special.copyCtorDeclared || special.moveCtorDeclared || special.copyAssignDeclared || special.moveAssignDeclared || special.destructor;
  // Whether the class has a move constructor: one that is implicit or `= default` and deleted is none.
  bool moves = special.moveCtor && !(special.moveCtor->flags & DF_Default);
  if (!moves && (special.moveCtor || !declared))
  {
    const GlobalScope::ObjectCopy::By by = objectCopy(t, GlobalScope::Given::Ending).by;
    moves = by == GlobalScope::ObjectCopy::By::Move || by == GlobalScope::ObjectCopy::By::Unknown;
  }
  const bool copies = special.copyCtor || special.copyCtorNonConst || !special.copyCtorDeclared;
  const bool copiesConst = special.copyCtor || (copies && !special.copyCtorNonConst && implicitCopyTakesConst(t, 0));
  // `const T&` is bound to what a function refers to, and to a temporary only where none gives an lvalue.
  auto isLvalue = [&](const ConversionFunction& f) { return f.result->kind == TyKind::LRef; };
  auto isConst = [&](const ConversionFunction& f) { return types.stripRef(f.result)->isConst; };
  std::vector<ConversionFunction> copied, moved;
  for (const ConversionFunction& f : functions)
    if (isLvalue(f) && copies && (copiesConst || !isConst(f)))
      copied.push_back(f);
  const bool lvalue = !copied.empty();
  for (const ConversionFunction& f : functions)
    if (!isLvalue(f))
    {
      if (!lvalue && copiesConst)
        copied.push_back(f);
      if (moves && (!isConst(f) || special.moveCtorConst))
        moved.push_back(f);
    }
  bool copiedTied = false, movedTied = false;
  const ConversionFunction* copy = bestConversion(copied, copiedTied);
  const ConversionFunction* move = bestConversion(moved, movedTied);
  // The two constructors by what one function gives: the move, which binds a temporary better. By two functions, which the
  // object is as good for: by the one that gives the class itself, where the other gives one derived from it, else alike
  // ([over.ics.rank] 3.3).
  // (The move by a function that gives t by value is t made where it is, by no constructor.)
  const bool two = !copied.empty() && !moved.empty() && !(copy && move && copy->same(*move));
  const bool byCopy = moved.empty() || (two && copy && move && nearerConversion(*copy, *move, t));
  ambiguous = two && !byCopy ? !copy || !move || move->result->isReference() || !nearerConversion(*move, *copy, t) : byCopy ? copiedTied : movedTied;
  functions = std::move(byCopy ? copied : moved);
  return ambiguous ? nullptr : bestConversion(functions, ambiguous);
}

auto GlobalScope::Impl::nearerConversion(const ConversionFunction& a, const ConversionFunction& b, const Ty* t) -> bool
{
  if (a.f->refQualifier != b.f->refQualifier || ((a.f->flags ^ b.f->flags) & (DF_Const | DF_Volatile)) != 0)
    return false;
  auto itself = [&](const ConversionFunction& f) { return types.unqualified(types.stripRef(f.result)) == t; };
  return itself(a) && !itself(b);
}

auto GlobalScope::Impl::objectOf(const ConversionFunction& function) -> GlobalScope::ObjectFrom
{
  return {GlobalScope::ObjectFrom::By::Conversion, function.f, function.in, templateArgs(function.args, function.f), function.result};
}

auto GlobalScope::Impl::objectFrom(const Ty* t, const Ty* given, bool copyInit) -> GlobalScope::ObjectFrom
{
  GlobalScope::ObjectFrom from;
  chooseConstructor(t, {given}, nullptr, nullptr, copyInit, nullptr, &from);
  return from;
}

auto GlobalScope::Impl::referenceFrom(const Ty* reference, const Ty* given, bool direct) -> GlobalScope::ObjectFrom
{
  const Ty* bound = reference->inner;
  const bool toClass = types.unqualified(bound)->kind == TyKind::Class;
  GlobalScope::ObjectFrom from;
  // Whether from is what the best of the functions of that kind gives: of those that give an object which the reference binds,
  // or, to ToType, of all those that convert the object.
  // (byReference: of those that give an rvalue only the ones that give a reference.)
  auto chosen = [&](ConversionKind kind, bool explicitToo, bool byReference = false)
  {
    auto object = [&](const ConversionFunction& f) { return f.result->isReference() ? f.result->inner : types.unqualified(f.result); };
    std::vector<ConversionFunction> functions = conversionFunctions(conversionObject(given), bound, kind, explicitToo, false);
    // (Beside those that are not explicit an explicit one gives what the reference is bound to itself, and none where one of them
    // gives an lvalue: clang binds a `const i32&` through an `operator i64&()` first.)
    if (!toClass && kind == ConversionKind::ToType && explicitToo)
    {
      const std::vector<ConversionFunction> converting = conversionFunctions(conversionObject(given), bound, kind, false, false);
      auto isLvalue = [](const ConversionFunction& f) { return f.result->kind == TyKind::LRef; };
      const bool lvalue = reference->kind == TyKind::LRef && std::any_of(converting.begin(), converting.end(), isLvalue);
      std::erase_if(functions, [&](const ConversionFunction& f) {
        return std::none_of(converting.begin(), converting.end(), [&](const ConversionFunction& c) { return c.same(f); }) &&
               (lvalue || isLvalue(f) || !types.referenceCompatible(object(f), bound));
      });
    }
    if (!toClass && kind != ConversionKind::ToType)
      std::erase_if(functions, [&](const ConversionFunction& f) { return !types.referenceCompatible(object(f), bound) || (byReference && !f.result->isReference()); });
    // (An rvalue reference that binds the object one of them gives is no way to what another refers to: [over.match.ref] has no
    // candidate that gives an lvalue, or a reference to a pointer that the reference would bind a converted copy of.)
    if (!toClass && kind == ConversionKind::ToType && reference->kind == TyKind::RRef &&
        std::any_of(functions.begin(), functions.end(), [&](const ConversionFunction& f) { return !f.result->isReference() && types.referenceCompatible(object(f), bound); }))
      std::erase_if(functions, [&](const ConversionFunction& f)
                    { return f.result->isReference() && object(f)->kind != TyKind::Function && types.similar(object(f), bound); });
    bool ambiguous = false;
    const ConversionFunction* best = bestConversion(functions, ambiguous);
    // (The function is chosen as for an object of the type, and only then the reference binds what it gives: an rvalue one no
    // lvalue of its own type or a similar one, and one not to const no const object, one not to volatile no volatile one, whatever
    // another function would give.)
    if (best && !toClass && best->result->isReference() && types.similar(object(*best), bound) &&
        ((reference->kind == TyKind::RRef && best->result->kind == TyKind::LRef && object(*best)->kind != TyKind::Function) || dropsQualifiers(object(*best), bound)))
      return false;
    if (best)
      from = objectOf(*best);
    else if (ambiguous)
      from.by = GlobalScope::ObjectFrom::By::Ambiguous;
    return from.by != GlobalScope::ObjectFrom::By::Nothing;
  };
  if (reference->kind == TyKind::LRef)
    if (chosen(isConstObject(bound) ? ConversionKind::ToConstLvalue : ConversionKind::ToLvalue, direct) || !bindsTemporary(reference))
      return from;
  if (toClass)
  {
    chooseConstructor(bound, {given}, nullptr, nullptr, true, nullptr, &from, reference, direct);
    // (Where no function gives what an rvalue reference binds, its temporary is made as an object of the type is ([dcl.init.ref]
    // 5.4.1): one that gives an lvalue, or a const object, and takes the given one better than the constructor does leaves it none.)
    if (reference->kind == TyKind::RRef && from.by == GlobalScope::ObjectFrom::By::Constructor &&
        objectFrom(bound, given, true).by == GlobalScope::ObjectFrom::By::Conversion)
    {
      std::vector<ConversionFunction> functions = conversionFunctions(conversionObject(given), bound, ConversionKind::ToValue, direct, false);
      if (std::all_of(functions.begin(), functions.end(), [&](const ConversionFunction& f) { return types.stripRef(f.result)->isConst && !bound->isConst; }))
        from = {};
    }
  }
  // An rvalue reference to a number, a pointer or the like first binds what a function refers to. A temporary is made as an object
  // of the type is, by the best of all the functions ([dcl.init.ref] 5.4.1): `const i32&` by a non-const `operator u8()` of an
  // object that is not const, before an `operator i32() const`. In a direct initialization an explicit one that gives the type is
  // among them: `const f64& ratio(object)` takes an unmarked `operator f64()` before an `implicit operator bool()` ([over.match.ref]
  // 1, clang; g++ takes it only where no other converts the object).
  else if (!(reference->kind == TyKind::RRef && chosen(ConversionKind::ToValue, direct, true)))
    chosen(ConversionKind::ToType, direct);
  return from;
}

bool GlobalScope::Impl::bindsTemporary(const Ty* reference)
{
  return reference->kind == TyKind::RRef || (isConstObject(reference->inner) && !isVolatileObject(reference->inner));
}

auto GlobalScope::Impl::bindingFault(const Ty* reference, const Ty* given, bool direct) -> GlobalScope::BindingFault
{
  using Fault = GlobalScope::BindingFault;
  if (!reference || !reference->isReference() || !reference->inner || !reference->isKnown() || !given || !given->isKnown() || given->kind == TyKind::Pack)
    return Fault::None;
  const Ty* bound = reference->inner;
  const Ty* object = types.stripRef(given);
  // (most of them: an lvalue of the very type, or a `const T&` of a T)
  if (given == reference || (reference->kind == TyKind::LRef && bound == types.qualified(object, true, false) && !isVolatileObject(bound)))
    return Fault::None;
  if (types.isDependent(reference) || types.isDependent(given) || mentionsUnknown(reference) || mentionsUnknown(given))
    return Fault::None;
  if (object->kind == TyKind::Void || (bound->kind == TyKind::Function && object->kind == TyKind::Function))
    return Fault::None; // (no value at all; a function, an lvalue that both kinds of reference bind, by the type of a pointer to it)
  const bool lvalueAlone = !bindsTemporary(reference);
  if (object->isBraceList())
  {
    const Ty* element = boundListElement(object, reference);
    return element ? bindingFault(reference, element, direct) : lvalueAlone ? Fault::Value : Fault::None;
  }
  const bool lvalue = given->kind == TyKind::LRef;
  const bool ofClass = object->kind == TyKind::Class;
  const bool toBase = ofClass && classOrClosure(bound) && isBaseClass(types.unqualified(bound), types.unqualified(object));
  if (toBase || types.similar(object, bound))
  {
    // (a value that is no object of a class and no array has no const: [expr.type] 2)
    if (given->isReference() || ofClass || object->kind == TyKind::Lambda || object->kind == TyKind::Array)
    {
      if (isConstObject(object) && !isConstObject(bound))
        return Fault::Const;
      if (isVolatileObject(object) && !isVolatileObject(bound))
        return Fault::Volatile;
    }
    if (reference->kind == TyKind::RRef)
      return lvalue ? Fault::Lvalue : Fault::None;
    if (!lvalueAlone)
      return Fault::None;
    return !lvalue ? Fault::Value : toBase || types.referenceCompatible(object, bound) ? Fault::None : Fault::OtherType;
  }
  // Of another type: what a conversion function refers to, else a temporary, of which none is an array.
  const bool temporary = !lvalueAlone && bound->kind != TyKind::Array;
  const bool converted = ofClass && reference->kind == TyKind::RRef && bound->kind == TyKind::Class;
  if (temporary && !converted)
    return Fault::None;
  if (ofClass && referenceFrom(reference, given, direct).by != GlobalScope::ObjectFrom::By::Nothing)
    return Fault::None;
  if (!temporary)
    return lvalue || !lvalueAlone ? Fault::OtherType : Fault::Value;
  // (`Label&& l = wrapper;` with `operator const Label&()`: what the function gives is an lvalue, which a `T&&` binds no more than
  // one named, [dcl.init.ref] 5.4.1; nor the const object that an `operator const Label()` gives)
  const Ty* result = conversionResult(bound, given);
  return !result ? Fault::None : result->kind == TyKind::LRef ? Fault::Lvalue : types.stripRef(result)->isConst && !bound->isConst ? Fault::Const : Fault::None;
}

auto GlobalScope::Impl::conversionResult(const Ty* t, const Ty* given) -> const Ty*
{
  const GlobalScope::ObjectFrom from = objectFrom(types.unqualified(t), given, true);
  return from.by == GlobalScope::ObjectFrom::By::Conversion ? from.result : nullptr;
}

auto GlobalScope::Impl::castFault(const Ty* reference, const Ty* given, const Expr* cast) -> GlobalScope::BindingFault
{
  using Fault = GlobalScope::BindingFault;
  if (!reference || !reference->isReference() || !reference->inner || !given || !given->isKnown() || !reference->isKnown() || types.isDependent(reference) ||
      types.isDependent(given))
    return Fault::None;
  const Ty* bound = types.unqualified(reference->inner);
  const Ty* object = types.unqualified(types.stripRef(given));
  if (object->isBraceList() || object->kind == TyKind::Void)
    return Fault::None;
  const bool lvalue = given->kind == TyKind::LRef;
  const std::optional<Kw> named = cast->kind == NodeKind::NamedCastExpr ? std::optional<Kw>(static_cast<const NamedCastExpr*>(cast)->castKind) : std::nullopt;
  // A static_cast makes a temporary only as an initialization does ([expr.static.cast] 4). Where a cast in parentheses makes none it names
  // the bytes of the object ([expr.cast] 4), which a value and a closure do not have.
  if (named == Kw::static_cast_ && bindsTemporary(reference) && bound->isScalar() && !castNeeded(given, bound, false).empty())
    return Fault::Value;
  if (!named && castNamesBytes(reference, given))
  {
    if (bindsTemporary(reference) && (lambdaOf(object) || (bound->isScalar() && !given->isReference())))
      return Fault::Value;
    if (given->isReference() && !castReadsObject(reference, given))
      return Fault::OtherType;
  }
  // (until 2026-12-29 any cast of a function, `const_cast<bool&>(run)` too)
  const bool function = object->kind == TyKind::Function;
  const bool toFunction = bound->kind == TyKind::Function && named != Kw::const_cast_;
  if (function && (!named || named == Kw::reinterpret_cast_ || toFunction))
    return Fault::None;
  if (named == Kw::const_cast_ && (function || !types.similar(object, bound)))
    return Fault::OtherType;
  if (named == Kw::const_cast_ || named == Kw::dynamic_cast_)
    return (reference->kind == TyKind::LRef && !lvalue) || (named == Kw::const_cast_ && !given->isReference() && object->isScalar()) ? Fault::Value : Fault::None;
  if (given->isReference() && named != Kw::static_cast_)
    return Fault::None;
  if (named == Kw::reinterpret_cast_)
    return Fault::Value;
  if (classOrClosure(object) && bound->kind == TyKind::Class && object != bound && isBaseClass(object, bound))
    return reference->kind == TyKind::LRef && !lvalue ? Fault::Value : Fault::None;
  const Fault fault = bindingFault(reference, given, true);
  const bool toBase = object->kind == TyKind::Class && classOrClosure(bound) && isBaseClass(bound, object);
  if (fault == Fault::Lvalue && (toBase || types.referenceCompatible(types.stripRef(given), reference->inner)))
    return Fault::None;
  if (fault != Fault::None || object->kind != TyKind::Class || toBase || object == bound || mentionsUnknown(reference) || mentionsUnknown(given))
    return fault;
  // (a typed union is made of an alternative's value too, an enumeration by a constructor of its own)
  if (ClassDecl* def = bound->kind == TyKind::Class ? classDefinition(bound) : nullptr; (def && def->isTypedUnion) || enumWithConstructors(bound))
    return Fault::None;
  return referenceFrom(reference, given, true).by == GlobalScope::ObjectFrom::By::Nothing ? Fault::OtherType : Fault::None;
}

auto GlobalScope::Impl::elementIsOwnerRead(const Ty* element, const Ty* variable) -> bool
{
  if (!element || variable->kind != TyKind::LRef)
    return false;
  const Ty* read = types.unqualified(types.stripRef(variable));
  const Ty* held = types.unqualified(types.stripRef(element));
  if (read == held || read->kind != TyKind::Class || held->kind != TyKind::Class || read->decl != held->decl || read->args.empty() || held->args.empty() ||
      read->decl != libraryDecl("UniquePtr", NodeKind::ClassDecl))
    return false;
  // (the default deleter alone: another deleter's object is the program's, of a layout of its own)
  auto deletedByDefault = [&](const Ty* owner)
  {
    if (owner->args.size() == 1)
      return true;
    const Ty* deleter = owner->args[1];
    return deleter->kind == TyKind::Class && deleter->decl == libraryDecl("DefaultDelete", NodeKind::ClassDecl) && deleter->args.size() == 1 &&
           deleter->args[0] == owner->args[0];
  };
  const Ty* constant = read->args[0], *item = held->args[0];
  return constant->isConst && !item->isConst && !constant->isVolatile && !item->isVolatile && types.unqualified(constant) == item &&
         deletedByDefault(read) && deletedByDefault(held);
}

auto GlobalScope::Impl::castNamesBytes(const Ty* reference, const Ty* given) -> bool
{
  const Ty* bound = types.unqualified(reference->inner);
  const Ty* object = types.unqualified(types.stripRef(given));
  if (types.similar(object, bound) || bound->kind == TyKind::Function || object->isBraceList())
    return false;
  if (classOrClosure(object) && classOrClosure(bound) && (isBaseClass(bound, object) || isBaseClass(object, bound)))
    return false;
  if (object->kind == TyKind::Class)
    return referenceFrom(reference, given, true).by == GlobalScope::ObjectFrom::By::Nothing;
  if (!bindsTemporary(reference))
    return true;
  if (bound->kind == TyKind::Class)
  {
    ClassDecl* def = classDefinition(bound);
    return !(def && def->isTypedUnion) && conversionRank(given, bound, 0) >= NotViable;
  }
  if (!bound->isScalar())
    return true;
  // `(Base* const&)constDerived`: a static_cast to const Base*, and then a const_cast
  const Ty* from = types.decay(given);
  if (const Ty* a = from->inner, *b = bound->inner; from->kind == bound->kind && a && b && (bound->kind == TyKind::Pointer || bound->kind == TyKind::MemberPointer))
  {
    const Ty* to = types.qualified(types.unqualified(b), a->isConst || b->isConst, a->isVolatile || b->isVolatile);
    bound = bound->kind == TyKind::Pointer ? types.pointer(to) : types.memberPointer(to, bound->args.empty() ? nullptr : bound->args[0]);
  }
  return !castNeeded(given, bound, false).empty();
}

auto GlobalScope::Impl::castReadsObject(const Ty* reference, const Ty* given) -> bool
{
  const Ty* bound = types.unqualified(reference->inner);
  const Ty* object = types.unqualified(types.stripRef(given));
  if (!bindsTemporary(reference))
    return true;
  if (bound->kind == TyKind::Class)
    return object->kind == TyKind::Class || classOrClosure(object) || !classDefinition(bound) || objectFrom(bound, given, false).by == GlobalScope::ObjectFrom::By::Nothing;
  if (!bound->isScalar() || !object->isScalar())
    return true;
  auto isBool = [&](const Ty* t) { return t->kind == TyKind::Bool || (t->kind == TyKind::Enum && declaredUnderlying(t) && declaredUnderlying(t)->kind == TyKind::Bool); };
  if (isBool(bound) && !isBool(object))
    return false;
  const std::optional<int64_t> read = constSizeOf(bound, 0), there = constSizeOf(object, 0);
  return !read || !there || *read <= *there;
}

auto GlobalScope::Impl::bindingFaultText(GlobalScope::BindingFault fault, std::string_view what, const Ty* reference, const Ty* given) -> std::string
{
  using Fault = GlobalScope::BindingFault;
  const Ty* bound = types.stripRef(reference);
  const Ty* object = types.stripRef(given);
  if (const Ty* element = object->isBraceList() ? boundListElement(object, reference) : nullptr)
    return bindingFaultText(fault, what, reference, element);
  const std::string text = std::string(what) + " (" + types.toString(reference, &symbols) + ") is bound to ";
  std::string type = types.toString(object, &symbols);
  if ((fault == Fault::Const || fault == Fault::Lvalue) && object->kind == TyKind::Class && bound->kind == TyKind::Class && !types.similar(object, bound) &&
      !isBaseClass(types.unqualified(bound), types.unqualified(object)))
    if (const Ty* result = conversionResult(bound, given))
      type = "a " + types.toString(result, &symbols) + ", what a conversion function of " + type + " gives";
  switch (fault)
  {
    case Fault::Const:
      return text + "a const object (" + type + "): a non-const reference binds no const object, only a const reference does ([dcl.init.ref] 5)";
    case Fault::Volatile:
      return text + "a volatile object (" + type +
             "): a reference to a non-volatile object binds no volatile one, only a reference to volatile does ([dcl.init.ref] 5)";
    case Fault::Value:
      return text + "a value (" + (object->isBraceList() ? std::string("the temporary that a list makes") : types.toString(types.unqualified(object), &symbols)) +
             "), no lvalue: a " + (isConstObject(bound) ? "volatile" : "non-const") + " reference binds an object, never a temporary ([dcl.init.ref] 5)";
    case Fault::Lvalue:
      return text + "an lvalue (" + type +
             "): an rvalue reference binds only a temporary or what move() gives, never the object itself ([dcl.init.ref] 5)";
    case Fault::OtherType:
      return text + "an object of another type (" + type + "): " +
             (bound->kind == TyKind::Array ? "a reference to an array binds an array of its own type and length"
                                           : "a non-const reference binds an object of its own type, never one converted to it") +
             " ([dcl.init.ref] 5)";
    case Fault::None:
      break;
  }
  return std::string();
}

auto GlobalScope::Impl::castFaultText(GlobalScope::BindingFault fault, const Expr* cast, const Ty* reference, const Ty* given) -> std::string
{
  using Fault = GlobalScope::BindingFault;
  const Kw named = cast->kind == NodeKind::NamedCastExpr ? static_cast<const NamedCastExpr*>(cast)->castKind : Kw::static_cast_;
  const bool style = cast->kind != NodeKind::NamedCastExpr;
  const Ty* bound = types.stripRef(reference);
  const Ty* object = types.stripRef(given);
  if (named == Kw::static_cast_ && fault == Fault::Value && bindsTemporary(reference))
    return style ? "a cast to " + types.toString(reference, &symbols) + " of a value, whose bytes no reference names ([expr.cast] 4): " +
                     castNeeded(given, reference->inner, false)
                 : "a static_cast to " + types.toString(reference, &symbols) + " initializes the reference, as an equals sign does ([expr.static.cast] 4): " +
                     castNeeded(given, reference->inner, false);
  if (style && fault == Fault::OtherType && bindsTemporary(reference))
  {
    const std::string to = types.toString(types.unqualified(bound), &symbols);
    const std::optional<int64_t> read = constSizeOf(bound, 0), there = constSizeOf(object, 0);
    std::string why = ", since it does not convert to " + to + " without a cast";
    if (types.unqualified(bound)->kind == TyKind::Class)
      why = ", since the constructor of " + to + " that takes one is not marked implicit";
    else if (read && there && *read > *there)
      why = ", " + std::to_string(*read) + " where it has " + std::to_string(*there) + why;
    else
      why = ", which are no bool's" + why;
    return "a cast to " + types.toString(reference, &symbols) + " of an object of type " + types.toString(object, &symbols) + " names its bytes ([expr.cast] 4)" + why +
           ": a cast to " + to + " makes one of its value, a reinterpret_cast names the bytes";
  }
  if (!style && named == Kw::static_cast_ && fault == Fault::OtherType && bindsTemporary(reference) && object->kind == TyKind::Class &&
      bound->kind != TyKind::Array)
    return "static_cast<" + types.toString(reference, &symbols) + "> does not convert " + types.toString(types.unqualified(object), &symbols) + ": " +
           (types.unqualified(bound)->kind == TyKind::Class
              ? "neither class derives from the other, and no constructor or conversion function makes the one of the other"
              : "no conversion function of the class makes one") +
           " ([expr.static.cast] 2-4)";
  if (named == Kw::static_cast_)
    return bindingFaultText(fault, style ? "a cast" : "a static_cast", reference, given);
  const bool ofConst = named == Kw::const_cast_;
  const std::string text = std::string(ofConst ? "a const_cast" : named == Kw::reinterpret_cast_ ? "a reinterpret_cast" : "a dynamic_cast") + " to " +
                           types.toString(reference, &symbols) + " of ";
  const std::string type = types.toString(object, &symbols);
  if (fault == Fault::OtherType)
    return text + "an object of another type (" + type + "): it changes a type's const and volatile alone ([expr.const.cast] 3)";
  return text + "a value (" + type + "): it names an object that is there, never a temporary (" +
         (ofConst ? "[expr.const.cast] 4" : named == Kw::reinterpret_cast_ ? "[expr.reinterpret.cast] 11" : "[expr.dynamic.cast] 2") + ")";
}

// Whether t is an explicit type (`using ItemIndex = explicit u16;`, design.md 33).
static bool isExplicitType(const Ty* t)
{
  return t->kind == TyKind::Enum && t->decl && t->decl->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(t->decl)->isExplicitType;
}

auto GlobalScope::Impl::implicitConversionOfExplicitType(const Ty* t) -> const Ty*
{
  EnumDecl* e = enumWithMembers(t);
  if (!e || !e->isExplicitType)
    return nullptr;
  const Ty* found = nullptr;
  for (Decl* m : e->members)
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Conversion) && (m->flags & DF_Implicit))
    {
      const Ty* function = declaredTypeOf(m, nullptr, 0);
      if (!function || function->kind != TyKind::Function || !function->inner)
        continue;
      const Ty* target = types.unqualified(types.stripRef(function->inner));
      if (found && found != target)
        return nullptr; // (two: no one conversion)
      found = target;
    }
  return found;
}

auto GlobalScope::Impl::enumOperatorRefused(P op, const Ty* left, const Ty* right) -> std::string
{
  auto known = [&](const Ty* t) { return t->isKnown() && !types.isDependent(t) && !mentionsUnknown(t); };
  if (!left || !known(left) || (right && !known(right)))
    return {};
  const Ty* l = types.unqualified(types.stripRef(left)), *r = right ? types.unqualified(types.stripRef(right)) : nullptr;
  if (l->kind != TyKind::Enum && (!r || r->kind != TyKind::Enum))
    return {};
  auto enumClass = [](const Ty* t) { return t && t->kind == TyKind::Enum && t->decl && t->decl->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(t->decl)->isClass; };
  auto name = [&](const Ty* t) { return types.toString(t, &symbols); };
  const Ty* own = isExplicitType(l) ? l : r && isExplicitType(r) ? r : nullptr;
  const std::string spelling(punctuatorSpelling(op));
  const char* const byCast = "): an enum class converts to a number only by a cast";
  switch (op)
  {
    case P::Bang: case P::AndAnd: case P::OrOr:
      if (std::string needed = castNeeded(l, types.boolType(), true); !needed.empty() || !r)
        return needed;
      return castNeeded(r, types.boolType(), true);
    case P::EqEq: case P::NotEq: case P::Less: case P::Greater: case P::LessEq: case P::GreaterEq: case P::Spaceship:
      if (!r || l == r || (own && (implicitConversionOfExplicitType(l) || implicitConversionOfExplicitType(r))))
        return {};
      if (own)
        return "a comparison of " + name(l) + " and " + name(r) + ": an explicit type compares with its own type only; convert the other by a cast";
      return enumClass(l) || enumClass(r) ? "a comparison of a value of an enum class with another type (" + name(l) + " and " + name(r) + byCast : std::string();
    case P::Star: case P::Amp:
      if (!r)
        return {}; // (`*pointer`, `&object`)
      break;
    case P::Plus: case P::Minus: case P::Slash: case P::Percent: case P::Pipe: case P::Caret: case P::Shl: case P::Shr: case P::Tilde: case P::PlusPlus: case P::MinusMinus:
      break;
    default:
      return {};
  }
  if (const Ty* u = own ? declaredUnderlying(own) : nullptr; u && u->kind == TyKind::Bool)
    return spelling + " on an explicit bool (" + name(own) + "): it has no arithmetic, only !, &&, || and comparisons";
  if (own && (op == P::Shl || op == P::Shr))
    return r->kind == TyKind::Int || r->kind == TyKind::Char
             ? std::string()
             : spelling + " of " + name(l) + " and " + name(r) + ": a shift is by an integer; convert the count by a cast";
  if (own)
    return !r || l == r ? std::string()
                        : spelling + " of " + name(l) + " and " + name(r) + ": an explicit type's arithmetic is with its own type only; convert the other by a cast";
  if (enumClass(l) || enumClass(r))
    return spelling + " on a value of an enum class (" + name(l) + (r ? " " + spelling + " " + name(r) : std::string()) + byCast;
  if (op == P::PlusPlus || op == P::MinusMinus)
    return castNeeded(types.usualArithmetic(l, types.intType()), l, false); // (`++plain` is `plain = plain + 1`)
  return {};
}

auto GlobalScope::Impl::castNeeded(const Ty* given, const Ty* to, bool direct) -> std::string
{
  if (!given || !to || !given->isKnown() || !to->isKnown())
    return {};
  const Ty* from = types.decay(given);
  const Ty* t = types.unqualified(types.stripRef(to));
  if (from == t || !t->isScalar() || types.isDependent(from) || types.isDependent(t) || mentionsUnknown(from) || mentionsUnknown(t))
    return {};
  if (lambdaOf(from) && !enumWithConstructors(t))
    return closureCastNeeded(from, t);
  if (!from->isScalar() || conversionRank(from, t, 0, false) < NotViable || enumWithConstructors(t) || enumConversion(from, t, direct))
    return {};
  auto number = [](const Ty* x) { return x->isArithmetic() || x->kind == TyKind::Enum; };
  const bool numbers = number(from) && number(t);
  if (direct && t->kind == TyKind::Bool && (from->kind == TyKind::Nullptr || (isExplicitType(from) && declaredUnderlying(from) && declaredUnderlying(from)->kind == TyKind::Bool)))
    return {};
  const std::string source = types.toString(from, &symbols), target = types.toString(t, &symbols);
  if (numbers && t->kind == TyKind::Enum)
    return "a value of type " + source + " does not convert to the " + (isExplicitType(t) ? "explicit type " : "enumeration ") + target + " without a cast";
  if (numbers)
    return std::string("a value of the ") + (isExplicitType(from) ? "explicit type " : "enum class ") + source + " does not convert to " + target + " without a cast";
  if (from->kind == TyKind::MemberPointer)
    return memberPointerCastNeeded(from, t);
  // (a number with a fraction, a std::nullptr_t and a pointer to a member are made of an address or a number by no cast either)
  const bool cast = from->kind != TyKind::Float && t->kind != TyKind::Float && t->kind != TyKind::Nullptr && t->kind != TyKind::MemberPointer;
  const std::string converts = " does not convert to " + target + (cast ? " without a cast" : "");
  if (from->kind == TyKind::Pointer)
    return "a pointer (" + source + ")" + converts + (number(t) ? ": a pointer converts to bool and to other pointers only" : "");
  if (from->kind == TyKind::Nullptr)
    return "nullptr" + converts;
  if (from->kind == TyKind::Bool)
    return "a bool" + converts;
  return (from->kind == TyKind::Int || from->kind == TyKind::Char ? "an integer (" + source + ")" : "a value of type " + source) + converts;
}

auto GlobalScope::Impl::closureCastNeeded(const Ty* closure, const Ty* to) -> std::string
{
  const Ty* function = to->kind == TyKind::Pointer ? types.unqualified(to->inner) : nullptr;
  if (!function || function->kind != TyKind::Function)
    return "a lambda does not convert to " + types.toString(to, &symbols) + ": without captures it converts to a pointer to its function, and to nothing else";
  // (whether its operator is noexcept is known where it is an instance's: code generation asks)
  const Ty* own = types.withNoexcept(function, false);
  if (conversionRank(closure, types.pointer(own)) < NotViable)
    return {};
  if (!hasFunctionPointerConversion(closure))
    return "a lambda with a capture list (`[k]`, `[&]`, `[=]`, `[&this]`, whatever it captures) used as a pointer to function: only a lambda with nothing in "
           "its brackets converts to one, as in C++ ([expr.prim.lambda.closure] 8)";
  if (closureRuledOut(closure))
    return "a lambda whose requires clause does not hold converts to no pointer to function ([expr.prim.lambda.closure] 8)";
  if (const LambdaExpr* l = lambdaOf(closure); l && !l->templateParams.empty())
    return "a generic lambda converts to no " + types.toString(types.unqualified(to), &symbols) + ": the parameters of its call operator, deduced from "
           "the pointer's, and its result are not the pointer's, or its constraints are not satisfied ([expr.prim.lambda.closure] 9)";
  return "a lambda converts only to a pointer to its own function, " + types.toString(types.function(closure->inner, closure->args, closure->variadic), &symbols) +
         "*, not to " + types.toString(own, &symbols) + "* ([expr.prim.lambda.closure] 8)";
}

auto GlobalScope::Impl::memberPointerCastNeeded(const Ty* from, const Ty* to) -> std::string
{
  const Ty* f = types.unqualified(from->inner);
  const Ty* t = to->kind == TyKind::MemberPointer ? types.unqualified(to->inner) : nullptr;
  const bool function = f->kind == TyKind::Function;
  const std::string text = std::string("a pointer to a member") + (function ? " function" : "") + " (" + types.toString(from, &symbols) + ") does not convert to " +
                           types.toString(to, &symbols);
  if (!t)
    return text; // (nor by a cast)
  if (function && t->kind == TyKind::Function)
  {
    if (t->isNoexcept() && !f->isNoexcept())
      return text + " without a cast: noexcept goes, it does not come";
    if (t->memberQualifiers() != f->memberQualifiers())
      return text + " without a cast: their const, volatile and & differ";
    bool same = f->inner == t->inner && f->variadic == t->variadic && f->args.size() == t->args.size();
    for (size_t i = 0; same && i < f->args.size(); ++i)
      same = f->args[i] == t->args[i];
    if (!same)
      return text + " without a cast: their parameters or results differ";
  }
  if ((function || f == t) && !from->args.empty() && !to->args.empty() && types.unqualified(from->args[0]) != types.unqualified(to->args[0]))
    return "a pointer to a member of " + types.toString(from->args[0], &symbols) + " does not convert to one of " + types.toString(to->args[0], &symbols) +
           " without a cast: only a base's member pointer converts to a derived class's";
  return text + " without a cast";
}

auto GlobalScope::Impl::assignedFrom(const Ty* t, const Ty* given, const Ty*& reference) -> GlobalScope::ObjectFrom
{
  using By = GlobalScope::ObjectFrom::By;
  t = types.unqualified(types.stripRef(t));
  reference = types.lref(types.qualified(t, true, false));
  GlobalScope::ObjectFrom copied = referenceFrom(reference, given, false);
  // (the implicit move assignment: [class.copy.assign] 4)
  ClassDecl* def = classDefinition(t);
  const SpecialMembers special = def ? specialMembersOf(def, t) : SpecialMembers{};
  if (special.copyCtorDeclared || special.moveCtorDeclared || special.copyAssignDeclared || special.moveAssignDeclared || special.destructor)
    return copied;
  GlobalScope::ObjectFrom moved = referenceFrom(types.rref(t), given, false);
  if (moved.by == By::Nothing)
    return copied;
  // Two conversions by one function are told apart by what binds its result ([over.ics.rank] 3.3), by two they are alike, but
  // where the function that takes the object best of all gives the lvalue that is copied, as for a call (compareUserDefined).
  if (copied.by != By::Nothing && (copied.by != moved.by || copied.function != moved.function))
  {
    if (copied.by == By::Conversion && moved.by == By::Conversion && copied.result->kind == TyKind::LRef && !moved.result->isReference())
      if (const GlobalScope::ObjectFrom best = objectFrom(t, given, true); best.by == By::Conversion && best.function == copied.function)
        return copied;
    moved.by = By::Ambiguous;
  }
  reference = types.rref(t);
  return moved;
}

auto GlobalScope::Impl::conversionResultFrom(const Ty* t, const Ty* result, bool copyInit) -> GlobalScope::ObjectFrom
{
  // ([dcl.init] 17.6.3: the result of the call direct-initializes the object; the parameter of a copy or move constructor was
  // what a direct-initialization converted it for)
  if (copyInit)
    return objectFrom(t, result, false);
  GlobalScope::ObjectFrom from;
  from.by = GlobalScope::ObjectFrom::By::Object;
  return from;
}

auto GlobalScope::Impl::isListConstructor(FunctionDecl* f, const Subst& s) -> bool
{
  if (f->params.empty() || static_cast<ParamDecl*>(f->params[0])->isPack)
    return false;
  size_t packs = 0;
  for (size_t i = 1; i < f->params.size(); ++i)
  {
    auto* pd = static_cast<ParamDecl*>(f->params[i]);
    if (pd->isPack)
    {
      if (!expandsEnclosingPack(pd))
        return false;
      ++packs;
    }
    else if (!pd->defaultValue)
      return false;
  }
  const Ty* ft = declaredTypeOf(f, s.empty() ? nullptr : &s, 0);
  if (!ft || ft->kind != TyKind::Function || ft->args.empty() || !ft->args[0] || !isInitializerList(types.unqualified(types.stripRef(ft->args[0]))))
    return false;
  // (the instance's own type expands each pack of its class's with that pack's elements: none, when every one is empty)
  return packs == 0 || ft->args.size() + packs == f->params.size();
}

// [over.match.list] 1.1, the one rule for codegen, the interpreter and the checker (GlobalScope::chooseListConstructor). Until
// 2026-12-02 each took the first constructor whose first parameter was an InitializerList and whose others were defaulted,
// no template, when the elements converted to its element type: `Array<i32> a{5}` of a class template with a pack after its
// list (uLang's TArrayG) took Array(i32 count) silently, a constructor template's `InitializerList<O>` was never taken (`Pair
// d{5, 6}` took Pair(i32, i32), 11 where C++ has 1002), nor one inherited by `using Base::Base;`, and two were never ranked
// (`Ranked f{5}` took InitializerList<i64> over the template's identity; spec classes/initializer_list_constructor_chosen_as_cpp_chooses).
auto GlobalScope::Impl::chooseListConstructor(const Ty* classType, const Ty* list, const Ty** inheritedFrom, bool* ambiguousOut,
                                              const Ty** elementOut) -> FunctionDecl*
{
  if (inheritedFrom)
    *inheritedFrom = nullptr;
  if (ambiguousOut)
    *ambiguousOut = false;
  if (elementOut)
    *elementOut = nullptr;
  const Ty* p = classType ? types.unqualified(types.stripRef(classType)) : nullptr;
  ClassDecl* def = p && p->kind == TyKind::Class && !p->isBraceList() && !isInitializerList(p) ? classDefinition(p) : nullptr;
  if (!def || types.isDependent(p) || def->isTypedUnion || !list || !list->isBraceList() || TypeTable::designatorsOf(list))
    return nullptr; // (a list naming members is an aggregate's, [over.ics.list] 2)
  auto parameterTypes = [&](FunctionDecl* f, const Subst& s)
  {
    std::vector<const Ty*> out;
    for (Decl* param : f->params)
      out.push_back(declaredTypeOf(param, s.empty() ? nullptr : &s, 0));
    return out;
  };
  const Subst ofClass = substFor(p);
  std::vector<const Ty*> inherited;
  inheritedConstructorSources(def, p, inherited, 0);
  std::vector<FunctionDecl*> candidates;
  std::vector<const Ty*> declaringBase;
  std::vector<Subst> baseArgs; // (as chooseConstructor has them)
  baseArgs.reserve(inherited.size());
  std::vector<const Subst*> candidateArgs;
  std::vector<std::vector<const Ty*>> ownParameters; // (an own constructor hides an inherited one with its parameters)
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor))
    {
      auto* f = static_cast<FunctionDecl*>(m);
      if (!inherited.empty() && f->templateParams.empty())
        ownParameters.push_back(parameterTypes(f, ofClass));
      if (isListConstructor(f, ofClass))
      {
        candidates.push_back(f);
        declaringBase.push_back(nullptr);
        candidateArgs.push_back(nullptr);
      }
    }
  // `{}` takes no inherited one: the class has a default constructor of its own beside them (implicit, [class.default.ctor]
  // 1: a using-declaration inherits none, [namespace.udecl] 16), so the list value-initializes it ([dcl.init.list] 3.5), as
  // `mapped_type {}` of the game's FlatMap does its TransitionalRequestSources, which inherits std::Vector's.
  bool emptyList = list->inner && list->inner->kind == TyKind::Pack && list->inner->args.empty();
  for (const Ty* bt : emptyList ? std::vector<const Ty*>{} : inherited)
  {
    ClassDecl* bd = classDefinition(bt);
    if (!bd)
      continue;
    const Subst& bs = baseArgs.emplace_back(substFor(bt));
    for (Decl* m : membersRead(bd))
    {
      if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Constructor))
        continue;
      auto* f = static_cast<FunctionDecl*>(m);
      if (!isListConstructor(f, bs))
        continue;
      if (f->templateParams.empty())
        if (std::vector<const Ty*> params = parameterTypes(f, bs); std::find(ownParameters.begin(), ownParameters.end(), params) != ownParameters.end())
          continue;
      candidates.push_back(f);
      declaringBase.push_back(bt);
      candidateArgs.push_back(&bs);
    }
  }
  // A candidate's E, a template's as the elements deduce it (`template<class O> Pair(InitializerList<O>)` given `{5, 6}`:
  // i32); null where not known.
  auto elementOf = [&](FunctionDecl* f, const Ty* declaring) -> const Ty*
  {
    Subst own = declaring ? substFor(declaring) : substFor(p);
    if (!f->templateParams.empty())
    {
      if (const Ty* ft = declaredTypeOf(f, own.empty() ? nullptr : &own, 0); ft && ft->kind == TyKind::Function)
        deduceCall(f, ft, {list}, own);
      fillDefaultTemplateArgs(f, own);
    }
    const Ty* first = declaredTypeOf(f->params[0], own.empty() ? nullptr : &own, 0);
    first = first ? types.unqualified(types.stripRef(first)) : nullptr;
    if (!first || !isInitializerList(first) || first->args.empty() || !first->args[0] || !first->args[0]->isKnown() || types.isDependent(first->args[0]))
      return nullptr;
    return first->args[0];
  };
  // Each element as it converts to a candidate's E on its own, judged from the top: as the one argument the list is to
  // overload resolution, a list nested in an element runs out of conversionRank's depth and reads as viable, and
  // `Vector<Pair<i32, bool>> v{{{1, false}, {2, true}}}` would take one Pair from the two lists (spec
  // classes/nested_brace_list_is_the_initializer_list: the element list is the InitializerList, in the second phase).
  const Ty* each = list->inner && list->inner->kind == TyKind::Pack ? list->inner : nullptr;
  if (each)
    for (size_t i = 0; i < candidates.size();)
    {
      const Ty* element = elementOf(candidates[i], declaringBase[i]);
      bool converts = true;
      for (const Ty* e : element ? each->args : Span<const Ty*>{})
        converts = converts && (!e || conversionRank(e, element) < NotViable);
      if (converts)
        ++i;
      else
      {
        candidates.erase(candidates.begin() + ptrdiff_t(i));
        declaringBase.erase(declaringBase.begin() + ptrdiff_t(i));
        candidateArgs.erase(candidateArgs.begin() + ptrdiff_t(i));
      }
    }
  if (candidates.empty())
    return nullptr;
  bool ambiguous = false;
  size_t index = 0;
  FunctionDecl* chosen = chooseAmong(candidates, {list}, ofClass.empty() ? nullptr : &ofClass, nullptr, ambiguous, nullptr, nullptr, nullptr, nullptr,
                                     inherited.empty() ? nullptr : &candidateArgs, &index);
  if (ambiguousOut)
    *ambiguousOut = ambiguous;
  if (!chosen || ambiguous)
    return nullptr;
  const Ty* declaring = declaringBase[index];
  if (inheritedFrom)
    *inheritedFrom = declaring;
  if (elementOut)
    *elementOut = elementOf(chosen, declaring);
  return chosen;
}

auto GlobalScope::Impl::hasConversionOperator(const Ty* k, int level) -> bool
{
  ClassDecl* kd = k && k->kind == TyKind::Class ? classDefinition(k) : nullptr;
  if (!kd || level > 8)
    return false;
  for (Decl* m : membersRead(kd))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Conversion))
      return true;
  std::vector<const Ty*> bases;
  if (directBases(k, kd, bases, nullptr, conversionsOfBases))
    for (const Ty* b : bases)
      if (hasConversionOperator(b, level + 1))
        return true;
  return false;
}

// The walker's error where a value converts so (Walker::checkCopyAmbiguity), and no conversion for a trait (initializes).
auto GlobalScope::Impl::ambiguousCopy(const Ty* from, const Ty* to, const std::vector<bool>* nullConstants) -> bool
{
  if (!from || !to || !from->isKnown() || !to->isKnown() || types.isDependent(from) || types.isDependent(to) || mentionsUnknown(from) ||
      mentionsUnknown(to))
    return false;
  const Ty* t = types.unqualified(types.stripRef(to));
  const Ty* f = types.unqualified(types.stripRef(from));
  if (t->kind != TyKind::Class || f == t || f->isBraceList() || f->kind == TyKind::Pack || lambdaOf(t) ||
      (t->decl && (t->decl->attributes & ATTR_Draft)) || (f->kind == TyKind::Class && isBaseClass(t, f)))
    return false;
  ClassDecl* def = classDefinition(t);
  if (!def || def->isTypedUnion)
    return false; // (a typed union's alternatives are no constructors: two of the value's type are codegen's error)
  const bool operators = f->kind == TyKind::Class && hasConversionOperator(f);
  // (what its conversion functions give is weighed with the constructors, [over.match.copy]; a reference first binds what one
  // gives, whatever makes an object of its class, [dcl.init.ref] 5)
  if (operators)
    return (to->isReference() ? referenceFrom(to, from, false) : objectFrom(t, from, true)).by == GlobalScope::ObjectFrom::By::Ambiguous;
  // (one constructor that converts a value alone ties with none: most classes, asked no further)
  Subst s = substFor(t);
  int converting = 0;
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor))
      if (auto* c = static_cast<FunctionDecl*>(m);
          takesArgumentCount(c, 1) && ((c->explicitCondition && !c->templateParams.empty()) || !isExplicit(c, s.empty() ? nullptr : &s)))
        ++converting;
  std::vector<const Ty*> inherited;
  inheritedConstructorSources(def, t, inherited, 0);
  if (converting < 2 && inherited.empty())
    return false;
  return askedOnce({Question::AmbiguousCopy, from, nullptr, t, nullConstants && !nullConstants->empty() && nullConstants->front()}, [&]
  {
    if (conversionRank(from, t, 0) >= NotViable)
      return false;
    bool ambiguous = false;
    chooseConstructor(t, {from}, nullConstants, nullptr, true, &ambiguous);
    return ambiguous;
  });
}

template<typename Candidate>
auto GlobalScope::Impl::conversionsFound(const Ty* cls, Candidate&& candidate, bool ofOneName) -> std::vector<ConversionFunction>
{
  std::vector<ConversionFunction> found;
  struct Declared
  {
    const Ty* type; // it gives
    FunctionDecl* f;
  };
  // What a class's function hides in its bases: one to the same type ([class.conv.fct]), whatever the const, `&` and requires
  // clause of the two, as clang and g++ have it; two templates' types are the same but for the parameters' names
  // (`template<class T> operator T*()` in both).
  auto hides = [&](const Declared& a, const Declared& b)
  {
    if (a.f->templateParams.empty() || b.f->templateParams.empty())
      return a.type == b.type;
    Subst names;
    for (size_t i = 0; i < std::min(a.f->templateParams.size(), b.f->templateParams.size()); ++i)
      names.pairs.push_back({b.f->templateParams[i], types.param(a.f->templateParams[i])});
    return substitute(b.type, names) == a.type;
  };
  struct Searched
  {
    const Ty* cls;
    std::vector<Declared> hiding; // the functions of the classes derived from it, on the way to it alone (two bases of one class hide nothing of each other)
    bool named = false;           // one of those classes has a function of the one name
  };
  std::vector<Searched> classes{{cls ? types.unqualified(types.stripRef(cls)) : nullptr, {}}};
  for (size_t i = 0; i < classes.size() && i < 64; ++i)
  {
    Searched at = std::move(classes[i]);
    ClassDecl* def = at.cls && at.cls->kind == TyKind::Class && !types.isDependent(at.cls) ? classDefinition(at.cls) : nullptr;
    if (!def)
      continue;
    const Subst args = substFor(at.cls);
    std::vector<Declared> own;
    bool named = false;
    for (Decl* m : membersRead(def))
    {
      if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Conversion))
        continue;
      const Ty* ft = declaredTypeOf(m, args.empty() ? nullptr : &args, 0);
      const Ty* declared = ft && ft->kind == TyKind::Function && ft->inner && ft->inner->isKnown() ? ft->inner : nullptr;
      ConversionFunction function{static_cast<FunctionDecl*>(m), at.cls, args, declared};
      if (declared)
      {
        const Declared here{declared, function.f};
        if (std::any_of(at.hiding.begin(), at.hiding.end(), [&](const Declared& derived) { return hides(derived, here); }))
          continue;
        own.push_back(here);
      }
      if (!candidate(function) || (ofOneName && at.named))
        continue;
      named = true;
      if (!constrainedAway(function.f, args))
        found.push_back(std::move(function));
    }
    at.hiding.insert(at.hiding.end(), own.begin(), own.end());
    std::vector<const Ty*> bases;
    if (directBases(at.cls, def, bases, nullptr, conversionsOfBases))
      for (const Ty* b : bases)
        classes.push_back({types.unqualified(b), at.hiding, at.named || named});
  }
  return found;
}

auto GlobalScope::Impl::conversionsFound(const Ty* cls) -> std::vector<ConversionFunction>
{
  return conversionsFound(cls, [](const ConversionFunction&) { return true; });
}

auto GlobalScope::Impl::calledOn(const FunctionDecl* f, const Ty* from) -> bool
{
  const Ty* object = types.stripRef(from);
  if ((object->isConst && !(f->flags & DF_Const)) || (object->isVolatile && !(f->flags & DF_Volatile)))
    return false;
  const auto qualifier = FunctionDecl::RefQualifier(f->refQualifier);
  if (from->kind == TyKind::LRef)
    return qualifier != FunctionDecl::RefQualifier::RValue;
  return from->kind != TyKind::RRef || qualifier != FunctionDecl::RefQualifier::LValue || ((f->flags & DF_Const) && !(f->flags & DF_Volatile));
}

auto GlobalScope::Impl::contextualTypes(const Ty* from, ConversionKind kind) -> std::vector<const Ty*>
{
  std::vector<const Ty*> found;
  for (const ConversionFunction& c : conversionsFound(from))
  {
    // (a template gives no type of its own: it takes the one that the others give)
    if (c.isTemplate() || !c.result || isExplicit(c))
      continue;
    const Ty* given = types.unqualified(types.stripRef(c.result));
    // (a pointer to delete: to no function, [expr.delete] 1)
    const bool pointer = given->kind == TyKind::Pointer && given->inner && given->inner->kind != TyKind::Function;
    const bool taken = kind == ConversionKind::ToPointer ? pointer
                                                         : given->kind == TyKind::Enum || given->kind == TyKind::Int || given->kind == TyKind::Char ||
                                                             given->kind == TyKind::Bool;
    if (taken && std::find(found.begin(), found.end(), given) == found.end())
      found.push_back(given);
  }
  return found;
}

auto GlobalScope::Impl::conversionFunctions(const Ty* from, const Ty* to, ConversionKind kind, bool explicitCast, bool contextualBool)
  -> std::vector<ConversionFunction>
{
  const Ty* object = from ? types.stripRef(from) : nullptr;
  const Ty* target = to ? types.unqualified(types.stripRef(to)) : nullptr;
  if (!object || object->kind != TyKind::Class || types.isDependent(object) || !target)
    return {};
  OrdinaryLayout ordinary; // (a class's size in a template's result, `operator Pair<T, Num<i32(sizeof(T))>>()`)
  const bool named = kind == ConversionKind::Named;
  std::vector<ConversionFunction> candidates = conversionsFound(object, [&](ConversionFunction& c)
  {
    if (!c.result || !c.isTemplate())
      return c.result && (!named || c.result == to);
    // `template<class T> operator T()`, `operator const T&()`, `operator T*()`: T deduced from
    // the type converted to, the operator a candidate only when its constraints hold for it. One named by its type from that
    // type as it is written ([temp.mem] 6): `object.operator const i32&()` is `operator T&()` with T const i32.
    if (named)
      deduceAlone(c.result, to, c.args, 1, true);
    else
      deduceAlone(types.unqualified(types.stripRef(c.result)), target, c.args, 0);
    if (c.args.failed)
      return false;
    // The parameters deduction leaves unbound take their defaults, and one naming no type for this target makes the
    // template no candidate for it, as for a call (fillDefaultTemplateArgs): OpenTTD's LibraryLoader::Function, `template
    // <typename T, typename = EnableIf<isFunction<T>>> operator T*() const`. Until 2026-12-02 such a template was no
    // candidate for any type, "no implicit conversion operator", and silently none where the class has another one:
    // `template<typename T, typename = EnableIf<(sizeof(T) >= 4)>> operator T()` beside `operator i8()` gave an i32 99.
    if (!fillDefaultTemplateArgs(c.f, c.args))
      return false;
    for (Decl* p : c.f->templateParams)
      if (const Ty* bound = c.args.find(p); !bound || !bound->isKnown() || types.isDependent(bound))
        return false;
    if (!constraintsHold(c.f, c.args))
      return false;
    c.result = substitute(c.result, c.args);
    if (mentionsUnknown(c.result)) // (`operator Pair<T, Num<i32(sizeof(T))>>()`: the value that the arguments give)
    {
      Subst all = substFor(c.in);
      for (const Subst::Pair& q : c.args.pairs)
        all.pairs.push_back(q);
      const Ty* made = declaredTypeOf(c.f, &all, 0);
      c.result = made && made->kind == TyKind::Function ? made->inner : nullptr;
    }
    return c.result && c.result->isKnown() && (!named || c.result == to);
  }, named);
  // (a name that two bases have is ambiguous whatever object it is called on, [class.member.lookup] 6: bestConversion)
  const bool ofTwoBases = named && std::any_of(candidates.begin(), candidates.end(), [&](const ConversionFunction& c) { return c.in != candidates.front().in; });
  // The object's value category where the caller gives it (an lvalue as T&, an rvalue as T&&;
  // a plain T: not known, every candidate as for both): its implicit object parameter binds an
  // lvalue for `operator T() &`, an rvalue for `operator T() &&`, and a non-const `&` binds no
  // rvalue ([over.match.funcs] 5); `operator int() &` beside `operator int() &&` (until
  // 2026-11-08 ambiguous to every caller).
  // Each viable candidate with its rank, lower better: the standard conversion from its result to the target (an
  // exact match 0, a class derived from the target 1, then C++'s ranking of the scalar conversions).
  std::vector<ConversionFunction> viable;
  for (ConversionFunction& c : candidates)
  {
    if (!ofTwoBases && !calledOn(c.f, from))
      continue;
    bool isExplicitOne = isExplicit(c);
    const Ty* ret = types.unqualified(types.stripRef(c.result));
    int rank = NotViable;
    switch (kind)
    {
      case ConversionKind::ToPointer:
      case ConversionKind::ToIntegral:
        rank = !isExplicitOne && ret == target ? 0 : NotViable;
        break;
      case ConversionKind::Named:
        rank = 0;
        break;
      case ConversionKind::ToObject:
        rank = !c.result->isReference() && ret == target && (explicitCast || !isExplicitOne) ? 0 : NotViable;
        break;
      case ConversionKind::ToValue:
      case ConversionKind::ToLvalue:
      case ConversionKind::ToConstLvalue:
        if ((c.result->kind == TyKind::LRef) == (kind == ConversionKind::ToValue) || (kind != ConversionKind::ToValue && dropsQualifiers(types.stripRef(c.result), types.stripRef(to))))
          break;
        [[fallthrough]];
      case ConversionKind::ToType:
      {
        bool exact = ret == target || (ret->kind == TyKind::Array && unqualifiedDeep(ret) == unqualifiedDeep(target));
        bool derived = !exact && ret->kind == TyKind::Class && target->kind == TyKind::Class && !types.isDependent(ret) && isBaseClass(target, ret);
        // An explicit one only in a direct-initialization (a cast; a condition, contextually to bool) and
        // only where it gives the type itself, or a pointer that a qualification conversion makes it ([over.match.conv] 1.1):
        // `explicit operator float()` is no way to bool beside an implicit `operator short()` (until 2026-11-08 both were,
        // ambiguous), and `operator i32*()` one to a `const i32*`. No class derived from the type ([over.match.ref] 1).
        if (isExplicitOne && !((explicitCast || (contextualBool && target->kind == TyKind::Bool)) && (exact || types.qualificationConverts(ret, target))))
          break;
        if (exact)
          rank = 0;
        else if (derived)
          rank = 1;
        else if (ret->kind != TyKind::Class && target->kind != TyKind::Class)
        {
          // (A scalar is no way to a class: from it a converting constructor would be a second
          // user-defined conversion.)
          int r = conversionRank(ret, target);
          rank = r < 4 ? r : NotViable;
        }
        break;
      }
    }
    if (rank >= NotViable)
      continue;
    c.rank = rank;
    c.to = target;
    c.addedQualifiers = int((c.f->flags & DF_Const) && !object->isConst) + int((c.f->flags & DF_Volatile) && !object->isVolatile);
    c.rvalueBinding = from->kind == TyKind::RRef && FunctionDecl::RefQualifier(c.f->refQualifier) == FunctionDecl::RefQualifier::RValue;
    viable.push_back(std::move(c));
  }
  return viable;
}

auto GlobalScope::Impl::compareSources(const Ty* a, const Ty* b, const Ty* to) -> int
{
  a = types.decay(types.stripRef(a));
  b = types.decay(types.stripRef(b));
  if (to->kind == TyKind::Bool)
  {
    auto address = [](const Ty* t) { return t->kind == TyKind::Pointer || t->kind == TyKind::MemberPointer || t->kind == TyKind::Nullptr; };
    return address(a) == address(b) ? 0 : address(a) ? 1 : -1;
  }
  // The class that is nearer to the one converted to: a pointer's a base of the other's, a pointer to member's one derived from it.
  auto nearer = [&](const Ty* x, const Ty* y)
  {
    x = types.unqualified(x);
    y = types.unqualified(y);
    if (x == y || x->kind != TyKind::Class || y->kind != TyKind::Class)
      return 0;
    return isBaseClass(x, y) ? -1 : isBaseClass(y, x) ? 1 : 0;
  };
  if (to->kind == TyKind::MemberPointer)
    return a->kind == to->kind && b->kind == to->kind && !a->args.empty() && !b->args.empty() && a->args[0] && b->args[0] ? nearer(b->args[0], a->args[0]) : 0;
  if (to->kind != TyKind::Pointer || !to->inner)
    return 0;
  auto qualified = [&](const Ty* t)
  {
    return t->kind == TyKind::Pointer && t->inner && ((to->inner->isConst && !t->inner->isConst) || (to->inner->isVolatile && !t->inner->isVolatile));
  };
  if (qualified(a) != qualified(b))
    return qualified(a) ? 1 : -1;
  return a->kind == TyKind::Pointer && b->kind == TyKind::Pointer && a->inner && b->inner ? nearer(a->inner, b->inner) : 0;
}

auto GlobalScope::Impl::moreConstrainedConversion(const ConversionFunction& a, const ConversionFunction& b) -> bool
{
  const Subst ofA = substFor(a.in), ofB = substFor(b.in);
  if (a.isTemplate())
  {
    // Two templates: first the more specialized, by the types that they convert to ([temp.deduct.partial] 3.2).
    const Ty* at = declaredTypeOf(a.f, ofA.empty() ? nullptr : &ofA, 0);
    const Ty* bt = declaredTypeOf(b.f, ofB.empty() ? nullptr : &ofB, 0);
    if (!at || !bt || at->kind != TyKind::Function || bt->kind != TyKind::Function || !at->inner || !bt->inner)
      return false;
    Subst fromA, fromB;
    Type *writtenA = a.f->name.last().convType, *writtenB = b.f->name.last().convType;
    bool takesA = orderingDeduces(bt->inner, false, typeForOrdering(a.f, at->inner, writtenA, &ofA), false, fromA) && namesOnlyDeduced(b.f, writtenB, fromA);
    bool takesB = orderingDeduces(at->inner, false, typeForOrdering(b.f, bt->inner, writtenB, &ofB), false, fromB) && namesOnlyDeduced(a.f, writtenA, fromB);
    orderReferences(at->inner, bt->inner, takesA, takesB);
    if (takesA != takesB)
      return takesA;
    if (!takesA)
      return false;
  }
  // (of functions of two classes that are no templates neither)
  const Subst *argsA = ofA.empty() ? nullptr : &ofA, *argsB = ofB.empty() ? nullptr : &ofB;
  return (a.isTemplate() || a.in == b.in) && (constrained(a.f) || constrained(b.f)) && equivalentParameters(a.f, b.f, argsA, argsB) &&
         moreConstrained(a.f, b.f, argsA, argsB);
}

auto GlobalScope::Impl::bestConversion(const std::vector<ConversionFunction>& functions, bool& ambiguous, bool named) -> const ConversionFunction*
{
  // The implicit object parameter first, then the result's conversion ([over.match.best] 2.1 before
  // 2.2): of two reference bindings of the object, an rvalue one to an rvalue where both functions are
  // ref-qualified ([over.ics.rank] 3.2.3: `operator long() &&` over `operator long() const&` for a
  // temporary), then the one adding no const (3.2.6: of a non-const object a non-const operator beats a
  // const one whatever their results, `operator int&()` over `operator bool() const` in `if (x)`; until
  // 2026-11-08 the result first), then the result's standard conversion, then a function that is no
  // template's specialization beats one that is ([over.match.best] 2.4: `operator bool()` over
  // `template<class T> operator T()` with T = bool in `if (x)`). -1: a better, 1: b better.
  auto compare = [&](const ConversionFunction& a, const ConversionFunction& b) -> int {
    // (two bases' functions of one name: the object chooses neither, but a template's is looked for beside the others)
    if (named && a.in != b.in)
      return a.isTemplate() == b.isTemplate() ? 0 : a.isTemplate() ? 1 : -1;
    if (a.refQualified() && b.refQualified() && a.rvalueBinding != b.rvalueBinding)
      return a.rvalueBinding ? -1 : 1;
    if (a.addedQualifiers != b.addedQualifiers)
      return a.addedQualifiers < b.addedQualifiers ? -1 : 1;
    if (a.rank != b.rank)
      return a.rank < b.rank ? -1 : 1;
    if (a.rank == 3 && a.to)
      if (const int better = compareSources(a.result, b.result, a.to))
        return better;
    if (a.isTemplate() != b.isTemplate())
      return a.isTemplate() ? 1 : -1;
    return moreConstrainedConversion(a, b) ? -1 : moreConstrainedConversion(b, a) ? 1 : 0;
  };
  // The best: better than every other (two indistinguishable ones C++'s ambiguity: an operator that two instances of a class
  // template have, `struct Both : Base<i32>, Base<i64>`, or that a class has twice, by a base it has twice, is two of them).
  ambiguous = false;
  for (const ConversionFunction& v : functions)
    if (std::all_of(functions.begin(), functions.end(), [&](const ConversionFunction& w) { return &w == &v || compare(v, w) < 0; }))
      return &v;
  ambiguous = !functions.empty();
  return nullptr;
}

// design.md 24: the one rule for which conversion operator a conversion runs (GlobalScope::
// chooseConversion says what it does), for codegen, the interpreter and the checker.
auto GlobalScope::Impl::chooseConversion(const Ty* from, const Ty* to, ConversionKind kind, bool explicitCast, const Ty** foundIn, Subst* opArgs,
                                         bool contextualBool, bool* ambiguousOut) -> FunctionDecl*
{
  bool ambiguous = false;
  // A contextual conversion is to the one type its functions give, and ambiguous where they give several.
  if (kind == ConversionKind::ToPointer || kind == ConversionKind::ToIntegral)
  {
    const std::vector<const Ty*> given = contextualTypes(from, kind);
    ambiguous = given.size() > 1;
    to = given.size() == 1 ? given.front() : nullptr;
  }
  const std::vector<ConversionFunction> functions = ambiguous ? std::vector<ConversionFunction>() : conversionFunctions(from, to, kind, explicitCast, contextualBool);
  // (none, or two equally good: C++'s ambiguity, which codegen reports as no conversion)
  const ConversionFunction* best = ambiguous ? nullptr : bestConversion(functions, ambiguous, kind == ConversionKind::Named);
  if (ambiguousOut)
    *ambiguousOut = ambiguous;
  if (foundIn)
    *foundIn = best ? best->in : nullptr;
  if (opArgs)
    *opArgs = best ? best->args : Subst{};
  return best ? best->f : nullptr;
}

auto GlobalScope::Impl::inheritedConstructorSources(ClassDecl* def, const Ty* p, std::vector<const Ty*>& out, int depth, int level) -> void
{
  if (!def || level > 8)
    return;
  for (Decl* m : membersRead(def))
  {
    if (m->kind != NodeKind::UsingNameDecl || !inheritsConstructors(static_cast<UsingNameDecl*>(m), def))
      continue;
    std::vector<const Ty*> named;
    inheritedConstructorBases(def, p, static_cast<UsingNameDecl*>(m), depth, named);
    for (const Ty* bt : named)
    {
      out.push_back(bt);
      if (ClassDecl* bd = classDefinition(bt))
        inheritedConstructorSources(bd, bt, out, depth, level + 1);
    }
  }
}

auto GlobalScope::Impl::inheritedConstructorBases(ClassDecl* def, const Ty* p, UsingNameDecl* u, int depth, std::vector<const Ty*>& out) -> bool
{
  Subst s = substFor(p);
  NamedType written{};
  written.kind = NodeKind::NamedType;
  written.token = u->token;
  written.name = u->name;
  written.name.parts.count -= 1;
  PackType expansion{};
  expansion.kind = NodeKind::PackType;
  expansion.token = u->token;
  expansion.pattern = &written;
  LocalStack params = namesAround(u);
  for (Decl* tp : def->templateParams)
    params.push(static_cast<TemplateParamDecl*>(tp)->name, tp);
  ParsedFile* file = def->file;
  Scope* inside = classScopeOf(p) ? classScopeOf(p) : def->ownScope;
  TypeContext bctx{inside, &params, s.pairs.empty() ? nullptr : &s, file ? file->tokens : nullptr, file ? file->text : std::string_view()};
  const Ty* bt = u->isPack ? convertType(&expansion, bctx, depth + 1) : convertType(&written, bctx, depth + 1);
  std::vector<const Ty*> named;
  if (u->isPack && bt && bt->kind == TyKind::Pack)
    named.assign(bt->args.begin(), bt->args.end());
  else
    named.push_back(bt);
  for (const Ty*& one : named)
  {
    one = one ? types.unqualified(types.stripRef(one)) : nullptr;
    if (!one || one->kind != TyKind::Class || !one->decl || types.isDependent(one))
      return false;
  }
  out.insert(out.end(), named.begin(), named.end());
  return true;
}

auto GlobalScope::Impl::inheritingBase(const Ty* p, const Ty* declaring) -> const Ty*
{
  p = p ? types.unqualified(types.stripRef(p)) : nullptr;
  ClassDecl* def = p && declaring && p->kind == TyKind::Class && !types.isDependent(p) ? classDefinition(p) : nullptr;
  if (!def)
    return nullptr;
  for (Decl* m : membersRead(def))
  {
    auto* u = m->kind == NodeKind::UsingNameDecl ? static_cast<UsingNameDecl*>(m) : nullptr;
    std::vector<const Ty*> named;
    if (u && inheritsConstructors(u, def))
      inheritedConstructorBases(def, p, u, 0, named);
    for (const Ty* bt : named)
    {
      if (bt == declaring)
        return bt;
      std::vector<const Ty*> further;
      if (ClassDecl* bd = classDefinition(bt))
        inheritedConstructorSources(bd, bt, further, 0, 1);
      if (std::find(further.begin(), further.end(), declaring) != further.end())
        return bt;
    }
  }
  return nullptr;
}

auto GlobalScope::Impl::listInitRank(const Ty* list, const Ty* p, int depth) -> int
{
  if (!list->inner || list->inner->kind != TyKind::Pack || depth > 1 || !p->isKnown() || types.isDependent(p))
    return 2;
  std::vector<const Ty*> elems(list->inner->args.begin(), list->inner->args.end());
  for (const Ty* e : elems)
    if (!e || !e->isKnown() || types.isDependent(e))
      return 2;
  if (const Ty* names = TypeTable::designatorsOf(list))
    return designatedListRank(elems, names, p, depth);
  if (p->kind == TyKind::Array && p->inner)
  {
    // `take({1, 2, 3})` for a `const int (&)[3]`: an array the list initializes, each element
    // converted to the array's element type, the worst of them ([over.ics.list] 6); more elements
    // than its length, none.
    if (p->count && elems.size() > p->count)
      return NotViable;
    int worst = 0;
    for (const Ty* e : elems)
      if (int r = conversionRank(e, p->inner, depth + 1); r >= NotViable)
        return NotViable;
      else
        worst = std::max(worst, r);
    return worst;
  }
  if (p->kind != TyKind::Class)
  {
    if (elems.empty())
      return 0;
    return elems.size() == 1 ? conversionRank(elems[0], p, depth + 1) : NotViable;
  }
  if (elems.size() == 1)
  {
    const Ty* e = types.unqualified(types.stripRef(elems[0]));
    if (e == p)
      return 0;
    if (e->kind == TyKind::Class && !e->isBraceList() && isBaseClass(p, e))
      return 3;
  }
  ClassDecl* def = classDefinition(p);
  if (!def || (def->attributes & ATTR_Draft) || def->isTypedUnion || isFunctionImpl(p) || isInitializerList(p))
    return 2;
  Subst s = substFor(p);
  bool constructors = false;
  for (Decl* m : membersRead(def))
  {
    if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Constructor))
      continue;
    constructors = true;
    auto* f = static_cast<FunctionDecl*>(m);
    if (f->flags & DF_Delete)
      continue;
    // A constructor that is no template takes the list only where its requires clause holds for the class's arguments
    // ([over.match.viable] 3; a template's, deduced, constructorTakes): Blender's `VecBase(T x, T y) requires(Size == 2)`
    // takes no `{0.0f, 0.0f}` for a float3. Until 2026-12-14 it did, so `requires { only({1.0f, 2.0f}); }` held for an
    // only(float3), silently, and default_value({0.0f, 0.0f}) was ambiguous between float2, float3 and float4.
    if (f->templateParams.empty() && f->requiresClause && !constraintsHold(f, s))
      continue;
    if (elems.empty() && takesArgumentCount(f, 0))
      return 4; // `{}`: value-initialized by the default constructor (C++ [dcl.init.list] 3.5)
    if (f->params.empty())
      continue;
    // An InitializerList constructor takes the whole list; another, the elements as arguments.
    const Ty* first = declaredTypeOf(f->params[0], &s, 0);
    if (first && isInitializerList(types.unqualified(types.stripRef(first))) && takesArgumentCount(f, 1))
    {
      if (conversionRank(list, first, depth + 1) < NotViable)
        return 4;
      continue;
    }
    if (constructorTakes(f, elems, s, depth))
      return 4;
  }
  // `{0, 0}` for a Vector2D, whose constructors include Vector2's (`using Vector2::Vector2;`):
  // those take the elements too, its copy and move ones aside.
  std::vector<const Ty*> inherited;
  inheritedConstructorSources(def, p, inherited, depth);
  for (const Ty* bt : inherited)
  {
    ClassDecl* bd = classDefinition(bt);
    if (!bd)
      continue;
    constructors = true;
    Subst bs = substFor(bt);
    for (Decl* m : membersRead(bd))
    {
      if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Constructor))
        continue;
      auto* f = static_cast<FunctionDecl*>(m);
      if (f->flags & DF_Delete)
        continue;
      if (f->templateParams.empty() && f->requiresClause && !constraintsHold(f, bs))
        continue; // (as the class's own: of the base's arguments)
      if (elems.empty() && takesArgumentCount(f, 0))
        return 4; // `{}` for a Vector2D: value-initialized by Vector2's default constructor, which it inherits
      if (f->params.empty())
        continue;
      const Ty* first = declaredTypeOf(f->params[0], &bs, 0);
      if (elems.size() == 1 && first && types.unqualified(types.stripRef(first)) == bt)
        continue; // the base's copy or move constructor, given the base alone, is not inherited ([over.match.funcs] 8)
      if (constructorTakes(f, elems, bs, depth))
        return 4;
    }
  }
  // `{}` for a class that declares constructors but no default one: its implicit default constructor, which kpp keeps
  // beside the others (design.md 29; `Vector<Mapping>({ {1, 2}, {}, {3, 4} })` took no InitializerList constructor).
  if (constructors && elems.empty() && defaultConstructible(p) == std::optional<bool>(true))
    return 4;
  if (constructors)
    return NotViable;
  // An aggregate: its bases, then its data members, each from the next element.
  std::vector<const Ty*> members;
  if (!directBases(p, def, members))
    return 2;
  size_t bases = members.size();
  std::vector<VariableDecl*> fields; // (beside members, from its bases' count on)
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)) && !absentMember(m, s))
    {
      members.push_back(declaredTypeOf(m, s.pairs.empty() ? nullptr : &s, 0));
      fields.push_back(static_cast<VariableDecl*>(m));
    }
  // A member no element reaches (a brace elision takes more elements, never fewer) is initialized by its initializer, else
  // from `{}` ([dcl.init.aggr] 5.2), which initializes no reference: `{}` for a `struct { void*& p; }` is none (until
  // 2026-11-29 it was, and `requires { take<T>({}); }` held).
  for (size_t i = std::max(elems.size(), bases); i < members.size(); ++i)
    if (members[i] && members[i]->isReference() && !fields[i - bases]->init)
      return NotViable;
  // Several elements fill a member that is an array or an aggregate itself ([dcl.init.aggr] 14); any other class is made of one:
  // `{1, 2, 20}` is no `struct With { Values values; }` whose Values has an InitializerList constructor (Unreal's FWithArray of
  // a TArray, beside an overload that takes the TArray: "ambiguous" until 2026-12-22).
  auto elisionMayFill = [&](const Ty* member)
  {
    member = member ? types.unqualified(types.stripRef(member)) : nullptr;
    return !member || !member->isKnown() || member->kind == TyKind::Array ||
           (member->kind == TyKind::Class && !member->isBraceList() && aggregateClass(member) != std::optional<bool>(false));
  };
  for (size_t i = 0; i < elems.size(); ++i)
  {
    if (i >= members.size())
      return std::any_of(members.begin(), members.end(), elisionMayFill) ? 4 : NotViable;
    if (conversionRank(elems[i], members[i], depth + 1) >= NotViable && !elisionMayFill(members[i]))
      return NotViable;
  }
  return 4;
}

auto GlobalScope::Impl::designatedMember(ClassDecl* c, const Subst& s, uint32_t symbol, int depth) -> DesignatedMember
{
  for (Decl* m : membersRead(c))
    if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef | DF_Friend)))
    {
      auto* v = static_cast<VariableDecl*>(m);
      if (!v->name.empty() && v->name.last().symbol == symbol && (!m->when || whenMemberHolds(m, s).value_or(true)))
        return {v, {}};
    }
    else if (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.empty() && static_cast<ClassDecl*>(m)->isDefinition && depth < maxNestedLevels)
    {
      auto* anonymous = static_cast<ClassDecl*>(m);
      if (DesignatedMember found = designatedMember(anonymous, s, symbol, depth + 1); found.member)
      {
        found.in.insert(found.in.begin(), anonymous);
        return found;
      }
    }
  return {};
}

auto GlobalScope::Impl::designatedListRank(const std::vector<const Ty*>& elems, const Ty* names, const Ty* p, int depth) -> int
{
  if (p->kind != TyKind::Class || p->isBraceList() || isInitializerList(p) || isFunctionImpl(p))
    return NotViable;
  ClassDecl* def = classDefinition(p);
  if (!def || (def->attributes & ATTR_Draft))
    return 2;
  std::optional<bool> aggregate = aggregateClass(p);
  if (!aggregate)
    return 2;
  if (!*aggregate || names->args.size() != elems.size() || (def->keyword == Kw::union_ && elems.size() > 1))
    return NotViable; // (a union's one member is initialized)
  Subst s = substFor(p);
  const Subst* subst = s.pairs.empty() ? nullptr : &s;
  std::vector<Decl*> parts; // its members in order, an anonymous struct or union one of them
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::VariableDecl ? !(m->flags & (DF_Static | DF_Typedef)) && !static_cast<VariableDecl*>(m)->name.empty() && !absentMember(m, s)
                                          : m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.empty() && static_cast<ClassDecl*>(m)->isDefinition)
      parts.push_back(m);
  std::vector<bool> whole(parts.size(), false);
  std::vector<DesignatedMember> named;
  size_t next = 0;
  for (size_t i = 0; i < elems.size(); ++i)
  {
    size_t k = next; // (a value naming no member: the one after the last named, as code generation places it)
    const Ty* part = nullptr;
    if (int64_t name = names->args[i] ? names->args[i]->value : -1; name >= 0)
    {
      DesignatedMember member = designatedMember(def, s, uint32_t(name));
      if (!member.member || std::any_of(named.begin(), named.end(), [&](const DesignatedMember& n) { return n.member == member.member || ofOneUnion(def, n, member); }))
        return NotViable;
      k = size_t(std::find(parts.begin(), parts.end(), member.in.empty() ? static_cast<Decl*>(member.member) : member.in[0]) - parts.begin());
      if (k == parts.size() || whole[k])
        return NotViable;
      whole[k] = member.in.empty();
      part = declaredTypeOf(member.member, subst, 0);
      named.push_back(std::move(member));
    }
    else
    {
      if (k >= parts.size() || whole[k] || std::any_of(named.begin(), named.end(), [&](const DesignatedMember& n) { return !n.in.empty() && n.in[0] == parts[k]; }))
        return NotViable;
      whole[k] = true;
      part = parts[k]->kind == NodeKind::VariableDecl ? declaredTypeOf(parts[k], subst, 0) : subst ? substitute(selfType(parts[k]), s) : selfType(parts[k]);
    }
    next = k + 1;
    if (conversionRank(elems[i], part, depth + 1) >= NotViable)
      return NotViable;
  }
  // (a member left out is initialized by its initializer, else from `{}`, which initializes no reference)
  for (size_t j = 0; j < parts.size(); ++j)
    if (const Ty* member = !whole[j] && parts[j]->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(parts[j])->init
                             ? declaredTypeOf(parts[j], subst, 0)
                             : nullptr;
        member && member->isReference())
      return NotViable;
  return 4;
}

auto GlobalScope::Impl::constructorTakes(FunctionDecl* f, const std::vector<const Ty*>& argTypes, const Subst& s, int depth) -> bool
{
  if (!takesArgumentCount(f, argTypes.size()))
    return false;
  const Ty* ft = declaredTypeOf(f, s.pairs.empty() ? nullptr : &s, 0);
  if (size_t least = 0, most = 0; !(f->flags & DF_Variadic) && classPackArity(f->params, ft, least, most) && (argTypes.size() < least || argTypes.size() > most) &&
                                  std::none_of(argTypes.begin(), argTypes.end(), [](const Ty* t) { return t && t->kind == TyKind::Pack; }))
    return false; // (a pack of the class's: as many as its elements, chooseAmong)
  if (!f->templateParams.empty() && ft)
  {
    Subst d = s;
    if (!deducesCall(f, ft, argTypes, d))
      return false; // `template<U> Box(U, U)` given an int and a double: no deduction
    // Deduction fails when the arguments leave one of f's own parameters undeduced (one
    // without a default; a pack that is not the last): a brace list deduces nothing, so
    // `template<U1, U2> Pair(U1&&, U2&&)` takes no two lists (`{{1, false}, {2, true}}` is no
    // Pair), nor `Pair(Tuple<Args1...>&, Tuple<Args2...>&, IndexSequence<I1...>, ...)` four.
    for (size_t i = 0; i < f->templateParams.size(); ++i)
    {
      auto* param = static_cast<TemplateParamDecl*>(f->templateParams[i]);
      if (!d.find(param) && !param->defaultArg && (!param->isPack || i + 1 < f->templateParams.size()))
        return false;
    }
    // Its constraint too, with the defaults of the parameters left (until 2026-11-29 without them: one that names
    // a default held): Vector's `template<InputIt> Vector(InputIt, InputIt) requires (!isIntegral<InputIt>)` takes
    // no `{1, 2}`.
    if (!fillDefaultTemplateArgs(f, d))
      return false;
    bindUndeducedPacksEmpty(f, d);
    if (!constraintsHold(f, d))
      return false;
    // (nor one whose type does not form for them, `template<typename C> Host(C x, i32 y, typename C::type* = nullptr)` of a C
    // that is a bool: until 2026-12-28 it took them, silently in a requirement)
    const bool known = std::none_of(argTypes.begin(), argTypes.end(), [&](const Ty* t) { return !t || mentionsUnknown(t); });
    if (known && typeForms(f, ft, d) == Formed::No)
      return false;
    if (ft->kind == TyKind::Function)
      ft = parametersFor(f, f->templateParams, ft->args, d, ft->variadic);
  }
  if (!ft || ft->kind != TyKind::Function)
    return true;
  for (size_t i = 0; i < argTypes.size() && i < ft->args.size(); ++i)
  {
    const Ty* pt = ft->args[i];
    if (pt && pt->kind != TyKind::Pack && !f->templateParams.empty() && dependsOn(pt, f->templateParams))
      return false; // (`Tup(Tup<Others...>&&)` given `{"abc"}`: a parameter deduction did not make takes nothing)
    if (!pt || !pt->isKnown() || types.isDependent(pt) || pt->kind == TyKind::Pack)
      continue;
    if (conversionRank(argTypes[i], pt, depth + 1) >= NotViable)
      return false;
  }
  return !(f->flags & DF_Variadic) || ellipsisTakes(argTypes, ft->args.size());
}

auto GlobalScope::Impl::bindUndeducedPacksEmpty(FunctionDecl* f, Subst& s) -> void
{
  // A pack the arguments do not deduce is empty ([temp.arg.explicit] 4): `template<typename... Others> implicit
  // Tup(Tup<Others...>&& other)` given a `const char*` deduces none, and its parameter is Tup<>&&, which a `const char*`
  // does not convert to. Until 2026-11-29 the parameter stayed Tup<Others...>&&, whose rank is "not known", so every
  // argument converted to every Tup (Unreal's TTuple from another tuple: TMap<FString, V>::Add(L"key") was ambiguous
  // between Add(FString&&) and Add(TTuple<FString, V>&&), and isConvertible of anything to a TTuple was true).
  for (Decl* p : f->templateParams)
    if (static_cast<TemplateParamDecl*>(p)->isPack && !s.find(p))
      s.pairs.push_back({p, types.pack({})});
}

auto GlobalScope::Impl::isConstObject(const Ty* t) -> bool
{
  while (t && t->kind == TyKind::Array)
    t = t->inner;
  return t && t->isConst;
}

auto GlobalScope::Impl::isVolatileObject(const Ty* t) -> bool
{
  while (t && t->kind == TyKind::Array)
    t = t->inner;
  return t && t->isVolatile;
}

auto GlobalScope::Impl::unqualifiedDeep(const Ty* t) -> const Ty*
{
  if (t && t->kind == TyKind::Array && t->inner && !t->decl) // (`T[N]` with N a parameter: left as it is)
    return types.arrayLike(t, unqualifiedDeep(t->inner));
  return types.unqualified(t);
}

auto GlobalScope::Impl::namedFunctionType(Decl* d, const Ty* t, const Subst* subst) -> const Ty*
{
  if (!t || t->kind != TyKind::Function || !d || d->kind != NodeKind::FunctionDecl)
    return t;
  auto* f = static_cast<FunctionDecl*>(d);
  uint8_t qualifiers = ((f->flags & DF_Const) ? TypeTable::MemberConst : 0) | ((f->flags & DF_Volatile) ? TypeTable::MemberVolatile : 0) |
                       (f->refQualifier == FunctionDecl::RefQualifier::LValue ? TypeTable::MemberLValue : 0) |
                       (f->refQualifier == FunctionDecl::RefQualifier::RValue ? TypeTable::MemberRValue : 0);
  t = types.withMemberQualifiers(t, qualifiers);
  return isNoexcept(f, subst) == std::optional<bool>(true) ? types.withNoexcept(t, true) : t;
}

auto GlobalScope::Impl::dependentParameters(const Ty* ft) const -> bool
{
  return std::any_of(ft->args.begin(), ft->args.end(), [&](const Ty* p) { return !p || types.isDependent(p); });
}

auto GlobalScope::Impl::overriddenNoexcept(const Ty* t, FunctionDecl* f, const Ty* self, std::string& key, int depth)
  -> FunctionDecl*
{
  if (!t || !t->isKnown() || types.isDependent(t) || t->kind != TyKind::Class || depth > maxNestedLevels)
    return nullptr;
  ClassDecl* def = classDefinition(t);
  std::vector<const Ty*> bases;
  if (!def || !directBases(t, def, bases))
    return nullptr;
  const NamePart& name = f->name.last();
  for (const Ty* b : bases)
  {
    ClassDecl* bd = b && b->kind == TyKind::Class ? classDefinition(b) : nullptr;
    if (!bd)
      continue;
    for (Decl* m : membersRead(bd))
    {
      if (m->kind != NodeKind::FunctionDecl || !(m->flags & (DF_Virtual | DF_Override | DF_Pure)) || (m->flags & (DF_Static | DF_Constructor | DF_Destructor)) || !m->templateParams.empty())
        continue;
      auto* g = static_cast<FunctionDecl*>(m);
      if (g->name.empty() || g->name.last().symbol != name.symbol || g->name.last().special != name.special)
        continue;
      if (key.empty())
        key = overrideKey(f, self);
      if (overrideKey(g, b) != key || !((g->flags & DF_Pure) || virtualIn(g, b)))
        continue;
      Subst s = substFor(b);
      if (isNoexcept(g, s.pairs.empty() ? nullptr : &s) == std::optional<bool>(true))
        return g;
    }
    if (FunctionDecl* deeper = overriddenNoexcept(b, f, self, key, depth + 1))
      return deeper;
  }
  return nullptr;
}

auto GlobalScope::Impl::losesNoexcept(const Ty* from, const Ty* to) -> bool
{
  return from && to && from->isNoexcept() && !to->isNoexcept() && types.withNoexcept(from, false) == to;
}

auto GlobalScope::Impl::sameFunctionSignature(const Ty* closure, const Ty* fn) -> bool
{
  auto unknownHere = [&](const Ty* t) { return !t || !t->isKnown() || types.isDependent(t); };
  if (!closure || !fn || unknownHere(closure->inner) || unknownHere(fn->inner))
    return true;
  for (const Ty* t : closure->args)
    if (unknownHere(t))
      return true;
  for (const Ty* t : fn->args)
    if (unknownHere(t))
      return true;
  if (closure->args.size() != fn->args.size() || closure->variadic != fn->variadic || closure->inner != fn->inner)
    return false;
  for (size_t i = 0; i < closure->args.size(); ++i)
    if (closure->args[i] != fn->args[i] && types.unqualified(closure->args[i]) != types.unqualified(fn->args[i]))
      return false;
  return true;
}

auto GlobalScope::Impl::closureTemplateArgs(const Ty* closure, const Subst& deduced) -> std::optional<Subst>
{
  LambdaExpr* l = lambdaOf(closure);
  if (!l)
    return std::nullopt;
  Subst all = deduced;
  bool missing = false;
  for (Decl* p : l->templateParams)
    if (!all.find(p))
    {
      if (static_cast<TemplateParamDecl*>(p)->isPack)
        all.pairs.push_back({p, types.pack({})}); // ([temp.arg.explicit] 4)
      else
        missing = true;
    }
  if (missing)
  {
    // The default arguments may name what is in sight around the lambda, its template's parameters too.
    ClosureCall* call = closureCall(types.unqualified(closure));
    LambdaEnv env;
    if (call)
      lambdaEnvOf(call->closure, env);
    ArgumentsOfCode of(env, all);
    if (!call || !fillDefaultTemplateArgs(&call->decl, of.args))
      return std::nullopt;
    all = of.args;
  }
  Subst own;
  for (Decl* p : l->templateParams)
  {
    const Ty* a = all.find(p);
    if (!a || !a->isKnown() || types.isDependent(a))
      return std::nullopt;
    own.pairs.push_back({p, a});
  }
  return own;
}

auto GlobalScope::Impl::closureForPointer(const Ty* closure, const Ty* fn, Subst& own) -> std::optional<const Ty*>
{
  closure = types.unqualified(closure);
  if (!lambdaOf(closure) || !fn || fn->kind != TyKind::Function)
    return nullptr;
  if (!fn->inner || !fn->inner->isKnown() || types.isDependent(fn->inner))
    return std::nullopt;
  for (const Ty* t : fn->args)
    if (!t || !t->isKnown() || types.isDependent(t))
      return std::nullopt;
  // (`auto&&` is no forwarding reference here: only the address of a function template and a call make one of it, so that a pointer
  // to a function of an `i32&` takes no `[](auto&& a) {...}`, as clang and g++ have it)
  Subst deduced;
  std::optional<Subst> args = deduceSignature(lambdaOf(closure)->templateParams, closure->inner, closureCall(closure)->signature->args, fn, false, deduced, 0)
                                ? closureTemplateArgs(closure, deduced) : std::nullopt;
  if (!args)
    return nullptr;
  own = std::move(*args);
  if (ClosureCall* call = constrainedClosure(closure); call && !constraintsHold(&call->decl, own))
    return nullptr;
  const Ty* callTy = checkLambdaInstance(closure, own, nullptr, nullptr);
  if (!callTy || callTy->kind != TyKind::Function)
    return std::nullopt; // (its body is being typed, or has an error of its own)
  return sameFunctionSignature(callTy, fn) ? callTy : nullptr;
}

auto GlobalScope::Impl::closureFunctionPointer(const Ty* closure, const Subst* s) -> const Ty*
{
  if (!closure || closure->kind != TyKind::Lambda || isGenericLambda(closure) || !hasFunctionPointerConversion(closure) || !closure->inner ||
      closureRuledOut(closure))
    return nullptr;
  ClosureCall* call = closureCall(types.unqualified(closure));
  return types.pointer(types.function(closure->inner, closure->args, false, false, call && isNoexcept(&call->decl, s) == std::optional<bool>(true)));
}

auto GlobalScope::Impl::closureRuledOut(const Ty* closure) -> bool
{
  // (Until 2026-12-25 not asked where one converts to a pointer: `i32 (*p)() = []() requires (sizeof(T) < 8) {...};` of an i64
  // called it, silently.)
  ClosureCall* call = isGenericLambda(closure) ? nullptr : constrainedClosure(closure);
  return call && constrainedAway(&call->decl, {});
}

auto GlobalScope::Impl::conversionOrder(const Ty* arg, const Ty* paramA, int rankA, const Ty* paramB, int rankB, bool null,
                                        bool plainObject) -> int
{
  // (a name of several functions: the one that both parameters take)
  if (const FunctionSet* set = functionSetOf(arg))
  {
    const Ty* one = set->own ? set->own : functionFor(*set, paramA, 0);
    arg = one && (set->own || one == functionFor(*set, paramB, 0)) ? one : nullptr;
  }
  if (const Ty* list = arg ? types.stripRef(arg) : nullptr; list && list->isBraceList() && paramA && paramB)
  {
    // A brace list made an InitializerList beats one made anything else, whatever the other
    // rules say (C++ [over.ics.rank] 3.1): `FlatSet<ChunkPosition>({{-1, -1}, {0, -1}})` takes
    // the InitializerList constructor, not the move constructor through a conversion by it.
    const bool listA = isInitializerList(types.unqualified(types.stripRef(paramA)));
    const bool listB = isInitializerList(types.unqualified(types.stripRef(paramB)));
    if (listA != listB)
      return listA ? -1 : 1;
    if (int order = listTargetsOrder(list, paramA, paramB))
      return order;
    // (`{name}` where both parameters refer to name itself: as name given alone)
    if (const Ty* element = boundListElement(list, paramA); element && boundListElement(list, paramB))
      arg = element;
  }
  // A standard conversion before a user-defined one, and that before what C's `...` takes (2).
  auto form = [](int rank) { return rank < 4 ? 0 : rank < 6 ? 1 : 2; };
  if (form(rankA) != form(rankB))
    return form(rankA) < form(rankB) ? -1 : 1;
  if (!paramA || !paramB || form(rankA) == 2)
  {
    const int a = std::max(rankA, 1), b = std::max(rankB, 1);
    return a < b ? -1 : a > b ? 1 : 0;
  }
  return form(rankA) == 0 ? compareStandardConversions(arg, paramA, rankA, paramB, rankB, null, plainObject)
                          : compareUserDefined(arg, paramA, paramB);
}

auto GlobalScope::Impl::compareStandardConversions(const Ty* arg, const Ty* paramA, int rankA, const Ty* paramB, int rankB,
                                                   bool null, bool plainObject) -> int
{
  const Ty* given = arg ? types.stripRef(arg) : nullptr;
  const Ty* from = given ? types.decay(given) : nullptr;
  const Ty* a = unqualifiedDeep(types.stripRef(paramA));
  const Ty* b = unqualifiedDeep(types.stripRef(paramB));
  // 3.2.1: the identity before any other. A reference to an object of the argument's own type has it, whatever qualifiers it adds
  // ([over.ics.ref] 1), and what makes a pointer of an array or a function does not count: `f(const T&)` with T = Derived* beats
  // `f(const T*)` with T = Derived given a Derived*.
  auto named = [&](const Ty* to) // (the function itself)
  { return given && given->kind == TyKind::Function && to->kind == TyKind::Function; };
  auto identity = [&](const Ty* param, const Ty* to, int rank)
  { return rank == 0 || (rank == 1 && given && param->isReference() && (unqualifiedDeep(given) == to || named(to))); };
  const bool sameA = identity(paramA, a, rankA), sameB = identity(paramB, b, rankB);
  if (sameA != sameB)
    return sameA ? -1 : 1;
  // 3.2.2: the rank.
  const int rank = std::max(rankA, 1);
  if (rank != std::max(rankB, 1))
    return rank < rankB ? -1 : 1;
  // (a null pointer converts to every pointer alike, by one conversion: `pick(nullptr)` with pick(Base*) and pick(const Base*) is
  // ambiguous)
  null = null || (from && from->kind == TyKind::Nullptr);
  // Of two similar types, the one that a qualification conversion makes the other: `i32* const*` of `const i32* const*`. Its
  // conversion is the better: where it adds no qualifier itself, as a part of the other (3.2.1), else after what the references
  // say (3.2.5). Not of a reference to the lvalue itself beside a value made of it, which is no conversion of its type alone
  // (`const B* const* const&` and `B* const*` given a `B**` are alike).
  auto converts = [&](const Ty* x, const Ty* y) { return types.referenceCompatible(x, types.qualified(y, true, false)); };
  auto binds = [&](const Ty* param, const Ty* to)
  {
    return arg && arg->isReference() && param->isReference() && types.similar(given, to) &&
           types.referenceCompatible(given, types.stripRef(param));
  };
  const bool related = !null && a != b && types.similar(a, b) && binds(paramA, a) == binds(paramB, b);
  const int fewer = !related || converts(a, b) == converts(b, a) ? 0 : converts(a, b) ? -1 : 1;
  if (const Ty* to = fewer < 0 ? a : b;
      fewer && rank == 3 && from && from->inner && to->inner && from->inner->isConst == to->inner->isConst &&
      from->inner->isVolatile == to->inner->isVolatile)
    return fewer;
  // 4.1: what makes a pointer (or a pointer to a member) a bool is the worse: pick(const void*) over pick(bool) given a Derived*.
  if (rank == 3 && from && (from->kind == TyKind::Pointer || from->kind == TyKind::MemberPointer) &&
      (a->kind == TyKind::Bool) != (b->kind == TyKind::Bool))
    return a->kind == TyKind::Bool ? 1 : -1;
  // 4.2: an enumeration of a fixed underlying type to that type before the one it promotes to: take(uint8) over take(int32) given
  // an `enum Small : uint8_t`. (Asked where one of the two is a number's type alone: what a template's own enumeration holds is not
  // known, and was looked for anew each time.)
  auto number = [](const Ty* t) { return t->kind == TyKind::Int || t->kind == TyKind::Char || t->kind == TyKind::Bool; };
  if (const Ty* u = rank == 2 && from && from->kind == TyKind::Enum && (number(a) || number(b)) ? declaredUnderlying(from) : nullptr;
      u && (a == u) != (b == u))
    return a == u ? -1 : 1;
  // 4.4, 4.5: the nearer base, of an object and of a pointer to one (whatever the qualifiers: `pick(const D&)` over `pick(B&)`
  // and `pick(D*)` over `pick(const B* const&)` given a DD), the class nearer to the member's own for a pointer to a member, and
  // a class's pointer before void*.
  const Ty* x = a;
  const Ty* y = b;
  bool nearer = given && given->kind == TyKind::Class;
  if (a->kind == TyKind::Pointer && b->kind == TyKind::Pointer)
    nearer = !null, x = types.unqualified(a->inner), y = types.unqualified(b->inner);
  else if (a->kind == TyKind::MemberPointer && b->kind == TyKind::MemberPointer)
  {
    nearer = !null && !a->args.empty() && !b->args.empty() && a->args[0] && b->args[0];
    if (nearer)
      x = types.unqualified(b->args[0]), y = types.unqualified(a->args[0]);
  }
  if (nearer && x != y)
  {
    if (classOrClosure(x) && classOrClosure(y))
    {
      if (const bool xDerives = isBaseClass(y, x), yDerives = isBaseClass(x, y); xDerives != yDerives)
        return xDerives ? -1 : 1;
    }
    else if (const bool xVoid = x->kind == TyKind::Void, yVoid = y->kind == TyKind::Void;
             xVoid != yVoid && classOrClosure(xVoid ? y : x))
      return xVoid ? 1 : -1;
  }
  if (paramA->isReference() && paramB->isReference())
  {
    // 3.2.3: an rvalue reference takes what ends, the argument or the value made of it, before an lvalue reference does:
    // `Holder(Holder&& other) : UniquePtr<Entity>(move(other))` takes UniquePtr's move constructor, not its deleted copy.
    // 3.2.4: a function itself never ends, and an lvalue reference names it before an rvalue reference: c(int (&)(int)) over
    // c(int (&&)(int)).
    if (paramA->kind != paramB->kind && !plainObject)
    {
      const bool first = paramA->kind == TyKind::RRef;
      if (!named(first ? a : b))
        return first ? -1 : 1;
      if (named(first ? b : a))
        return first ? 1 : -1;
    }
    // 3.2.6: of references to one type, the one to the less qualified (after 3.2.5's similar types).
    if (a == b)
    {
      const bool constA = isConstObject(paramA->inner), constB = isConstObject(paramB->inner);
      const bool volatileA = isVolatileObject(paramA->inner), volatileB = isVolatileObject(paramB->inner);
      const bool fitsB = (!constA || constB) && (!volatileA || volatileB);
      const bool fitsA = (!constB || constA) && (!volatileB || volatileA);
      return fitsA == fitsB ? 0 : fitsB ? -1 : 1;
    }
  }
  return fewer;
}

auto GlobalScope::Impl::convertsByConstructor(const Ty* arg, const Ty* p, int depth) -> bool
{
  // (a name of several functions, alone or in a list, is one call's: functionSets)
  if (mentionsUnknown(arg) || types.stripRef(arg)->isBraceList())
    return convertsByConstructorNow(arg, p, depth);
  return askedOnce({Question::ConvertsByConstructor, arg, nullptr, p, depth}, [&] { return convertsByConstructorNow(arg, p, depth); });
}

auto GlobalScope::Impl::convertsByConstructorNow(const Ty* arg, const Ty* p, int depth) -> bool
{
  const Ty* a = types.stripRef(arg);
  Decl* def = p->decl && p->decl->ownScope ? p->decl : (classScopeOf(p) ? classScopeOf(p)->owner : nullptr);
  if (!def)
    return false;
  auto converts = [&](ClassDecl* owner, const Ty* ownerTy, const Subst& s) -> bool
  {
    for (Decl* m : membersRead(owner))
    {
      if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Constructor))
        continue;
      auto* f = static_cast<FunctionDecl*>(m);
      // `explicit(!isConvertible<U, T>)` of a constructor template (Optional's from a value
      // of another type): decided with U deduced, below.
      bool explicitWhenDeduced = f->explicitCondition && !f->templateParams.empty();
      if (!explicitWhenDeduced && isExplicit(f, &s))
        continue;
      // Callable with one argument: the others defaulted or a pack (`implicit
      // DragBuildInfo(DragBuild dragBuild, OptionalMapPosition startPosition = {})`).
      auto* second = f->params.size() > 1 ? static_cast<ParamDecl*>(f->params[1]) : nullptr;
      if (f->params.empty() || (second && !second->defaultValue && !second->isPack))
        continue;
      // (a pack of the class's own parameters has an element for each argument of the instance: `Tuple(const H& head, const T&...
      // tail)` of a Tuple<i32, i32> takes two. Until 2026-12-22 it counted as one that may be empty, so that
      // std::isConvertible<i32, std::Tuple<i32, i32>> held, and isInvocable of what takes such a Tuple, silently)
      if (const Ty* elements = second && second->isPack ? declaredTypeOf(second, &s, 0) : nullptr;
          elements && elements->kind == TyKind::Pack && !elements->args.empty() && !dependsOn(elements, f->templateParams))
        continue;
      Subst d = s;
      const Ty* ft = f->templateParams.empty() ? nullptr : declaredTypeOf(f, &s, 0);
      if (ft)
      {
        // `template<typename F> Function(F callable)`: F from the argument (as it is: an
        // lvalue for `template<class T> EntityAndIndex(T& entity)`).
        if (!deducesCall(f, ft, std::vector<const Ty*>{arg}, d))
          continue;
        if (isFunctionImpl(p) && !callableWith(a, p, depth))
          continue; // Function<void(double)> takes no `[]() {}`
        // A parameter the argument does not deduce and that has no default: deduction failed,
        // so no candidate (`UniquePtr(UniquePtr<U, E>&&)` given a const char*).
        bool undeduced = false;
        for (Decl* tp : f->templateParams)
        {
          auto* param = static_cast<TemplateParamDecl*>(tp);
          undeduced = undeduced || (!d.find(tp) && !param->defaultArg && !param->isPack);
        }
        if (undeduced)
          continue;
        // The ones it leaves take their defaults, which the constraint may name (`template<typename R, typename U =
        // RemoveCv<RemoveReference<R>>> requires(Fits<U>)`, Unreal's TArrayView from a range): until 2026-11-29 it was
        // checked without them, held, and every argument converted.
        if (!fillDefaultTemplateArgs(f, d))
          continue;
        bindUndeducedPacksEmpty(f, d);
      }
      if (explicitWhenDeduced && isExplicit(f, &d))
        continue;
      if (!constraintsHold(f, d))
        continue; // `template<typename F> Wrapper(F f) requires(!isPointer<F>)` given a pointer: no conversion
      // (nor by one whose type does not form for the argument, `template<typename F> Wrapper(F f, typename F::Result* =
      // nullptr)`: until 2026-12-28 it was one, so that a call was ambiguous, or took the function for which there is no
      // conversion)
      if (ft && !mentionsUnknown(arg) && typeForms(f, ft, d) == Formed::No)
        continue;
      const Ty* pt = declaredTypeOf(f->params[0], &d, 0);
      // A parameter pack (`template<typename... A> NotNull(A&&... args)`, Unreal's TNotNull): the one element
      // the argument deduced, `Mutex*&&` (the pack itself took nothing, and `Lock(&mutex)` with Lock's
      // `Lock(NotNull<Mutex*>)` had no constructor).
      if (pt && pt->kind == TyKind::Pack)
      {
        if (pt->args.size() != 1)
          continue;
        pt = pt->args[0];
      }
      if (!f->templateParams.empty() && pt && dependsOn(pt, f->templateParams))
        continue; // (a parameter deduction did not make: no conversion, never "unknown, so it converts")
      if (pt && types.stripRef(pt)->kind == TyKind::Class && types.unqualified(types.stripRef(pt)) == types.unqualified(ownerTy))
        continue; // The copy constructor is not a conversion (ReverseIterator<const T> from ReverseIterator<T> is).
      // (its argument by a standard conversion only: no second user-defined one, [over.best.ics] 4)
      if (conversionRank(arg, pt, depth + 1, false) < 4)
        return true;
    }
    return false;
  };
  // `using super::super;` (SignalFilter from IDWithQualityFilter<SignalIDBase>): the base's
  // constructors, with that base's arguments, and those it inherits in turn (CompressionState
  // from MipmapState from Handle).
  std::function<bool(Decl*, const Ty*, int)> inherits = [&](Decl* def, const Ty* p, int level) -> bool
  {
    Subst s = substFor(p);
    if (converts(static_cast<ClassDecl*>(def), p, s))
      return true;
    if (level > 8)
      return false;
    for (Decl* m : membersRead(static_cast<ClassDecl*>(def)))
    {
      // (`using BaseType::TFutureBase;` through an alias too: inheritsConstructors, as chooseConstructor has it)
      if (m->kind != NodeKind::UsingNameDecl || !inheritsConstructors(static_cast<UsingNameDecl*>(m), static_cast<ClassDecl*>(def)))
        continue;
      std::vector<const Ty*> named;
      inheritedConstructorBases(static_cast<ClassDecl*>(def), p, static_cast<UsingNameDecl*>(m), depth, named);
      for (const Ty* bt : named)
        if (Scope* bs = classScopeOf(bt); bs && bs->owner && bs->owner->kind == NodeKind::ClassDecl && inherits(bs->owner, bt, level + 1))
          return true;
    }
    return false;
  };
  return inherits(def, p, 0);
}

auto GlobalScope::Impl::boundListElement(const Ty* list, const Ty* reference) -> const Ty*
{
  if (!reference || !reference->isReference() || !list->inner || list->inner->kind != TyKind::Pack || list->inner->args.size() != 1 ||
      TypeTable::designatorsOf(list))
    return nullptr;
  const Ty* element = list->inner->args[0];
  const Ty* object = element && element->isKnown() ? types.stripRef(element) : nullptr;
  const Ty* referenced = types.stripRef(reference);
  if (!object || object->isBraceList() || types.isDependent(object) || !referenced->isKnown() || isInitializerList(referenced))
    return nullptr;
  const bool related = object->kind == TyKind::Class && classOrClosure(referenced) && isBaseClass(types.unqualified(referenced), types.unqualified(object));
  return related || types.similar(object, referenced) ? element : nullptr;
}

auto GlobalScope::Impl::listTargetsOrder(const Ty* list, const Ty* paramA, const Ty* paramB) -> int
{
  const Ty* a = types.unqualified(types.stripRef(paramA));
  const Ty* b = types.unqualified(types.stripRef(paramB));
  if (!a->isKnown() || !b->isKnown() || a->kind == TyKind::Class || b->kind == TyKind::Class)
    return 0;
  int rankA = listInitRank(list, a, 0), rankB = listInitRank(list, b, 0);
  if (rankA != rankB)
    return rankA < rankB ? -1 : 1;
  if (a->kind != TyKind::Array || b->kind != TyKind::Array || types.unqualified(a->inner) != types.unqualified(b->inner) || a->count == b->count)
    return 0;
  // (of an unknown bound: as many as the list has, worse than a written bound of that many)
  size_t given = list->inner && list->inner->kind == TyKind::Pack ? list->inner->args.size() : 0;
  size_t countA = a->count ? a->count : given, countB = b->count ? b->count : given;
  return countA != countB ? (countA < countB ? -1 : 1) : a->count ? -1 : 1;
}

// Whether t is an instance that nothing has looked into yet.
static bool isUnseenInstance(const Ty* t)
{
  return (t->kind == TyKind::Class || t->kind == TyKind::Enum) && !t->args.empty() && !t->isBraceList() && !TypeTable::isLookedInto(t);
}

auto GlobalScope::Impl::mayInstantiate(const Ty* arg, const Ty* param) -> bool
{
  if (!arg || !param)
    return false;
  if (functionSetOf(arg))
    return true;
  const Ty* from = types.unqualified(types.stripRef(arg));
  const Ty* to = types.unqualified(types.stripRef(param));
  // (what a pointer points to, the class of a member's pointer)
  const auto pointed = [](const Ty* t) -> const Ty*
  {
    if (t->kind == TyKind::Pointer)
      return t->inner;
    return t->kind == TyKind::MemberPointer && !t->args.empty() ? t->args[0] : nullptr;
  };
  const bool pointers = from->kind == to->kind && pointed(from) && pointed(to);
  if (pointers)
  {
    from = types.unqualified(pointed(from));
    to = types.unqualified(pointed(to));
  }
  if (from == to)
    return false;
  if (isUnseenInstance(from) || isUnseenInstance(to))
    return true;
  if (pointers || (from->kind == TyKind::Class && !from->isBraceList() && classOrClosure(to) && isBaseClass(to, from)))
    return false;
  return from->kind == TyKind::Class || from->kind == TyKind::Lambda || to->kind == TyKind::Class;
}

auto GlobalScope::Impl::convertsLast(const FunctionDecl* f, const Ty* declared, const Ty* arg, const Ty* param, bool written)
    -> bool
{
  if (!mayInstantiate(arg, param))
    return false;
  if (constrained(f))
    return true;
  return !f->templateParams.empty() && (written || !declared || dependsOn(declared, f->templateParams));
}

auto GlobalScope::Impl::refusesBeforeDefaults(const FunctionDecl* f, const Ty* ft, const std::vector<const Ty*>& argTypes, size_t count,
                                              const std::vector<bool>* nullConstants, bool userDefined) -> bool
{
  count = std::min({count, argTypes.size(), size_t(ft->args.size()), size_t(f->params.size())});
  for (size_t i = 0; i < count && !static_cast<const ParamDecl*>(f->params[i])->isPack; ++i)
  {
    const Ty *arg = argTypes[i], *param = ft->args[i];
    if (!arg || !param || !arg->isKnown() || types.isDependent(arg) || types.isDependent(param) || mentionsUnknown(param) ||
        (nullConstants && i < nullConstants->size() && (*nullConstants)[i])) // (a literal 0 may be a pointer)
      continue;
    if (!mayInstantiate(arg, param))
    {
      if (conversionRank(arg, param, 0, userDefined) >= NotViable)
        return true;
      continue;
    }
    // A reference that binds no temporary takes an object of another class through a conversion function alone.
    const Ty *from = types.unqualified(types.stripRef(arg)), *to = types.unqualified(types.stripRef(param));
    if (param->isReference() && !bindsTemporary(param) && from->kind == TyKind::Class && !from->isBraceList() && !isUnseenInstance(from) &&
        !isUnseenInstance(to) && !hasConversionOperator(from))
      return true;
  }
  return false;
}

auto GlobalScope::Impl::conversionRank(const Ty* arg, const Ty* param, int depth, bool userDefined) -> int
{
  if (const FunctionSet* set = param ? functionSetOf(arg) : nullptr)
    return functionSetRank(*set, arg, param, depth, userDefined);
  if (!arg || !param || !arg->isKnown() || !param->isKnown() || types.isDependent(arg) || types.isDependent(param))
    return 2; // Unknown types never decide an overload.
  if (depth > 4)
    return NotViable;
  // A prvalue of a scalar type is never const (C++'s [expr.type]): `c ? p.lineLength : p.frameCount`
  // over const members binds an `Args&&`.
  if (!arg->isReference() && arg->isConst && arg->kind != TyKind::Class && arg->kind != TyKind::Array)
    arg = types.unqualified(arg);
  const Ty* a = types.stripRef(arg);
  if (a->isBraceList() && !isInitializerList(types.stripRef(param)))
  {
    if (const Ty* element = boundListElement(a, param))
      return conversionRank(element, param, depth + 1, userDefined);
    // `{a, b}` for anything but an InitializerList: the object it list-initializes, whose
    // temporary binds a `T&&` better than a `const T&` (C++'s rvalue-reference rule) and a `T&`
    // not at all (`take({1, makeUnique<int>(5)})`).
    if (param->isReference() && !bindsTemporary(param))
      return NotViable;
    int r = listInitRank(a, types.unqualified(types.stripRef(param)), depth);
    if (r >= NotViable)
      return NotViable;
    return param->kind == TyKind::LRef && r >= 4 ? 5 : r;
  }
  if (a->isBraceList())
  {
    // `{"ab", text}` for an InitializerList<StringView>: as its elements convert, the worst of
    // them (the first one's type stands for them all when they are not known).
    const Ty* p = types.unqualified(types.stripRef(param));
    if (TypeTable::designatorsOf(a))
      return NotViable; // (`{.x = 1}` names members, which no InitializerList has: [over.ics.list] 2)
    if (p->args.empty() || a->args.empty())
      return 2;
    if (!a->inner || a->inner->kind != TyKind::Pack)
    {
      int r = conversionRank(a->args[0], p->args[0], depth + 1, userDefined);
      return r >= NotViable ? NotViable : r;
    }
    int worst = 0;
    for (const Ty* e : a->inner->args)
      if (int r = conversionRank(e, p->args[0], depth + 1, userDefined); r >= NotViable)
        return NotViable;
      else
        worst = std::max(worst, r);
    return worst;
  }
  if (param->isReference())
  {
    const Ty* pt = param->inner;
    // A function is an lvalue: `const Pred&` with Pred a function type (const has no say on
    // one) binds `Group::ascending` itself.
    if (a->kind == TyKind::Function && pt && pt->kind == TyKind::Function)
      return types.unqualified(a) == types.unqualified(pt) ? 0 : losesNoexcept(types.unqualified(a), types.unqualified(pt)) ? 1 : NotViable;
    bool lvalueToRvalueRef = param->kind == TyKind::RRef && arg->kind == TyKind::LRef; // `T&&` takes no lvalue directly
    // `frame << agui::horizontalLine` with the helper's `operator HorizontalLine&()`: a class
    // whose conversion operator gives an lvalue of pt's type (of a class derived from pt's class)
    // binds a non-const `pt&` (a user-defined conversion), whatever the object's own value category;
    // a pointer's too (Agui's ValueComparePointer<Image> with `operator T*&()` for an `Image*&`).
    const bool lvalueAlone = !bindsTemporary(param);
    if (userDefined && lvalueAlone && a->kind == TyKind::Class && types.unqualified(a) != types.unqualified(pt) &&
        !(classOrClosure(pt) && isBaseClass(pt, a)) && convertsByOperator(conversionObject(arg), param, depth + 1))
      return 4;
    if (lvalueAlone && (!arg->isReference() || arg->kind == TyKind::RRef))
      return NotViable; // `T&` binds no rvalue (a temporary, a lambda, `move(x)`): lvalues present themselves as `T&` (argumentType)
    if (types.unqualified(a) == types.unqualified(pt))
    {
      if (lvalueToRvalueRef || (!pt->isConst && a->isConst) || (!pt->isVolatile && a->isVolatile))
        return NotViable;
      return (pt->isConst && !a->isConst) || (pt->isVolatile && !a->isVolatile) ? 1 : 0;
    }
    if (a->kind == TyKind::Class && classOrClosure(pt) && isBaseClass(pt, a))
      return lvalueToRvalueRef || (!pt->isConst && a->isConst) || (!pt->isVolatile && a->isVolatile) ? NotViable : 3;
    // A pointer, a pointer to a member and an array (of either, too) are bound as they are where a qualification conversion makes
    // them pt: `const i32* const volatile&` of an `i32*`, `const i32 (&)[5]` of an i32[5], `const i32* const (&)[3]` of an
    // i32*[3]. Where it does not, no temporary made of an lvalue is bound: `const i32*&&` takes no `i32*` variable, nor
    // `const i32 Box::*&&` an `i32 Box::*` one ([dcl.init.ref] 5.4.4).
    const bool array = a->kind == TyKind::Array;
    const bool related = (array || a->kind == TyKind::Pointer || a->kind == TyKind::MemberPointer) && types.similar(a, pt);
    if (related && (lvalueToRvalueRef || (arg->isReference() && dropsQualifiers(a, pt))))
      return NotViable;
    if (related && (lvalueAlone || array) && types.referenceCompatible(a, pt))
      return 1;
    if (lvalueAlone) // (an lvalue reference that is not to const, or to volatile, binds to nothing else)
      return NotViable;
    // The argument as it is (an lvalue stays one): a converting constructor taking `T&`
    // binds it (`implicit EntityAndIndex(T& entity)` given a Tower lvalue).
    int r = conversionRank(arg, pt, depth + 1, userDefined);
    if (r >= NotViable)
      return NotViable;
    // An rvalue reference binds no lvalue that a conversion function gives, neither the lvalue
    // itself nor a copy of it (C++ [over.ics.ref] 3, as clang applies it): take(String&&) given
    // a class whose conversion is `operator const String&()` is no candidate, take(const
    // String&) is called (UnitTest's names, moved out of their objects through try_emplace). And
    // a `const T&` binds no copy of the volatile object that one gives.
    if (r >= 4 && a->kind == TyKind::Class && convertsByOperator(conversionObject(arg), pt, depth + 1) &&
        referenceFrom(param, arg, false).by == GlobalScope::ObjectFrom::By::Nothing)
      return NotViable;
    // (as the value it is bound to: `const char* const&` takes a text as well as `const char*` does. Until 2026-12-24 it counted
    // as a promotion, so that `f(const char* const&)` lost to a `template<typename T> f(const T&)` given one, silently.)
    return r;
  }
  a = types.decay(a);
  const Ty* p = types.unqualified(param);
  if (a == p)
    return 0;
  auto isInt = [](const Ty* t) { return t->kind == TyKind::Int || t->kind == TyKind::Char || t->kind == TyKind::Bool; };
  switch (p->kind)
  {
    case TyKind::Bool:
      // (not nullptr: a bool is initialised from it only directly, `bool(nullptr)` ([conv.bool]),
      // never as an argument or in a copy-initialisation)
      if (isInt(a) || a->kind == TyKind::Float || a->kind == TyKind::Pointer || a->kind == TyKind::MemberPointer)
        return 3;
      if (a->kind == TyKind::Enum && !static_cast<EnumDecl*>(a->decl)->isClass)
        return 3;
      break;
    case TyKind::Int:
    case TyKind::Char:
      if (isInt(a))
      {
        // to int only, never long; char32_t to unsigned int, not int ([conv.prom] 2)
        bool promotion = p != a && p == types.promoted(a);
        return promotion ? 2 : 3;
      }
      if (a->kind == TyKind::Float)
        return 3;
      if (a->kind == TyKind::Enum)
      {
        if (static_cast<EnumDecl*>(a->decl)->isClass)
          return NotViable;
        // An unscoped enumeration promotes to int (C++ [conv.prom] 3), one with a fixed
        // underlying type to that type and to the type that one promotes to ([conv.prom] 4):
        // `enum LuaEventType : uint32_t` to uint32, `enum Small : uint8_t` to uint8 and to int.
        bool toInt = p == types.intType(32);
        const Ty* u = declaredUnderlying(a);
        if (u && !u->isKnown())
          return p->kind == TyKind::Int && p->bits == 32 ? 2 : 3; // not known yet: as before it is
        if (u)
        {
          if (p == u)
            return 2;
          return p == types.promoted(types.unqualified(u)) ? 2 : 3;
        }
        return toInt ? 2 : 3;
      }
      break;
    case TyKind::Float:
      if (a->kind == TyKind::Float)
        return p->bits > a->bits ? 2 : 3;
      if (isInt(a))
        return 3;
      if (a->kind == TyKind::Enum && !static_cast<EnumDecl*>(a->decl)->isClass)
        return 3;
      break;
    case TyKind::Enum:
      // (One enum is `a == p` above: `Flag<A>::Enum` is not `Flag<B>::Enum`.) The declaration's,
      // its instance unknown on one side (no arguments).
      if (a->kind == TyKind::Enum && a->decl == p->decl && (!TypeTable::ofInstance(a) || !TypeTable::ofInstance(p)))
        return 0;
      break;
    case TyKind::MemberPointer:
    {
      if (a->kind == TyKind::Nullptr)
        return 3;
      if (a->kind != TyKind::MemberPointer || !a->inner || !p->inner)
        break;
      // The member's own type, or with a const more (`const i32 T::*` of an `i32 T::*`), never one less ([conv.qual]), or a function
      // that is noexcept for one that is not ([conv.fctptr]).
      const bool same = a->inner == p->inner;
      if (!same && !losesNoexcept(types.unqualified(a->inner), types.unqualified(p->inner)) && !types.qualificationConverts(types.pointer(a->inner), types.pointer(p->inner)))
        break;
      const Ty* from = a->args.empty() ? nullptr : a->args[0];
      const Ty* cls = p->args.empty() ? nullptr : p->args[0];
      if (a->decl == p->decl && (!from || !cls || types.unqualified(from) == types.unqualified(cls) || !TypeTable::ofInstance(from) || !TypeTable::ofInstance(cls)))
        return same ? 0 : 1;
      // `&LuaControlBehavior::luaReadEntity` for an `int32 (T::*)(lua_State*)` with T derived from
      // it: a pointer to a member of a base converts to one of the derived class.
      if (from && cls && from->kind == TyKind::Class && cls->kind == TyKind::Class && isBaseClass(from, cls))
        return 3;
      break;
    }
    case TyKind::Pointer:
      if (a->kind == TyKind::Nullptr)
        return 3;
      if (a->kind == TyKind::Pointer)
      {
        const Ty* ai = a->inner;
        const Ty* pi = p->inner;
        if (types.unqualified(ai) == types.unqualified(pi))
        {
          if ((ai->isConst && !pi->isConst) || (ai->isVolatile && !pi->isVolatile))
            return NotViable;
          return pi->isConst == ai->isConst && pi->isVolatile == ai->isVolatile ? 0 : 1;
        }
        if (losesNoexcept(types.unqualified(ai), types.unqualified(pi)))
          return 1; // the function pointer conversion, an exact match worse than the identity ([conv.fctptr])
        // `int (*)[2]` to `const int (*)[2]`, `int**` to `const int* const*`: the qualification
        // conversion at a deeper level or through an array's elements, an exact match ([conv.qual];
        // it was no candidate, so f(const void*) or f(bool) was called instead, a silent wrong answer)
        if (types.qualificationConverts(types.unqualified(a), p))
          return 1;
        // A pointer to an object converts to void* ([conv.ptr] 2), a pointer to a function does not: only a cast makes one
        // of it, as code generation says (until 2026-12-14 it was a pointer conversion here, so isConvertible<void (*)(),
        // void*> held and `g(&target)` called g(void*) beside g(bool), where C++ calls g(bool), and code generation refused
        // it).
        // (`const char*` is no `void*`, nor is a pointer to a row of a `const i32 grid[2][3]`: an array is as const as its
        // elements)
        if (pi->kind == TyKind::Void)
          return ai->kind == TyKind::Function || dropsQualifiers(ai, pi) ? NotViable : 3;
        if (ai->kind == TyKind::Class && classOrClosure(pi) && isBaseClass(pi, ai))
          return (ai->isConst && !pi->isConst) || (ai->isVolatile && !pi->isVolatile) ? NotViable : 3;
        return NotViable;
      }
      if (a->kind == TyKind::Lambda && p->inner->kind == TyKind::Function)
      {
        // A closure converts to the pointer to its own function only, and only where its lambda has no lambda-capture
        // ([expr.prim.lambda.closure] 8): the pointer's parameter and result types are its call operator's (a generic
        // one's instance is chosen by them: closureForPointer), and it may drop noexcept. Until 2026-11-30 any closure
        // converted to any pointer to function, so `take(i32 (*)(i32))` was chosen over `take(...)` for a lambda with
        // captures, a `[=]` capturing nothing or another signature, and isConvertible was true for them all, silently;
        // until 2026-12-23 a generic one still did.
        // (by its conversion function: a user-defined conversion)
        if (!hasFunctionPointerConversion(a) || closureRuledOut(a) || !userDefined)
          return NotViable;
        Subst own;
        if (isGenericLambda(a) ? closureForPointer(a, types.unqualified(p->inner), own) == std::optional<const Ty*>(nullptr)
                               : !sameFunctionSignature(a, types.unqualified(p->inner)))
          return NotViable;
        // (a closure's call operator noexcept or not: its pointer's type, which converts as one does)
        if (ClosureCall* c = p->inner->isNoexcept() ? closureCall(a) : nullptr;
            c && isNoexcept(&c->decl, own.pairs.empty() ? nullptr : &own) != std::optional<bool>(true))
          return NotViable;
        return 3;
      }
      break;
    case TyKind::Class:
    {
      if (a->kind == TyKind::Class)
      {
        if (types.unqualified(a)->decl == p->decl && a->args.size() == p->args.size())
        {
          bool same = true;
          for (size_t i = 0; i < a->args.size(); ++i)
            same = same && a->args[i] == p->args[i];
          if (same)
            return 0;
        }
        if (isBaseClass(p, a))
          return 3;
      }
      // A typed union from a value of an alternative's type, references and const removed
      // (design.md 8.5): a user-defined conversion, as through a converting constructor. Two
      // alternatives of that type make it ambiguous, which the code generator reports. A function's value is its
      // pointer (typedUnionValueType).
      if (p->decl && p->decl->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(p->decl)->isTypedUnion)
      {
        auto* u = static_cast<ClassDecl*>(p->decl);
        Subst s = substFor(p);
        for (Decl* alt : u->alternatives)
          if (types.unqualified(declaredTypeOf(alt, s.pairs.empty() ? nullptr : &s, 0)) == types.typedUnionValueType(a))
            return 4;
        // Otherwise as any class: a converting constructor of the union's own, or a conversion operator of a's
        // (the game's CustomTestInputHandler's `implicit operator InputAction()`; until 2026-11-16 nothing else made one).
      }
      // User-defined: a non-explicit single-argument constructor of p accepting a, its own or
      // one a `using Base::Base;` inherits (not the base's copy or move constructor).
      if (!userDefined)
        return NotViable;
      if (convertsByConstructor(arg, p, depth))
        return 4;
      break;
    }
    case TyKind::Lambda:
      // A class derived from the closure type: its base's copy, a derived-to-base conversion ([over.best.ics] 6).
      if (a->kind == TyKind::Class && isBaseClass(p, a))
        return 3;
      break;
    default:
      break;
  }
  // Conversion operator of the argument's class, or one it inherits (the object as it is, an lvalue
  // or an rvalue: `operator int() &` converts no temporary).
  if (userDefined && a->kind == TyKind::Class && convertsByOperator(conversionObject(arg), param, depth))
    return 4;
  return NotViable;
}

auto GlobalScope::Impl::scalarConversionOf(const Ty* cls, bool templates) -> const Ty*
{
  const Ty* found = nullptr;
  for (const ConversionFunction& c : conversionsFound(cls))
  {
    if (templates && c.isTemplate() && !isExplicit(c))
      return nullptr;
    const Ty* t = c.result && !types.isDependent(c.result) && !isExplicit(c) ? types.unqualified(types.stripRef(c.result)) : nullptr;
    if (!t || t->kind == TyKind::Class || t->kind == TyKind::Void || t->kind == TyKind::Lambda)
      continue;
    if (found && found != t)
      return nullptr;
    found = t;
  }
  return found;
}

auto GlobalScope::Impl::addQualifiedPointers(std::vector<const Ty*>& pointers, bool volatileToo) -> void
{
  for (size_t i = 0, n = pointers.size(); i < n; ++i)
  {
    const Ty* pointee = pointers[i]->kind == TyKind::Pointer ? pointers[i]->inner : nullptr;
    if (!pointee || pointee->kind == TyKind::Function || (pointee->isConst && !volatileToo))
      continue;
    const Ty* qualified = types.pointer(types.qualified(pointee, true, pointee->isVolatile || pointee->isConst));
    if (std::find(pointers.begin(), pointers.end(), qualified) == pointers.end())
      pointers.push_back(qualified);
  }
}

auto GlobalScope::Impl::takesObject(const FunctionDecl* f, const Ty* object) const -> bool
{
  const Ty* const o = object ? types.stripRef(object) : nullptr;
  if (!o || (f->flags & DF_Static))
    return true;
  if ((o->isConst && !(f->flags & DF_Const)) || (o->isVolatile && !(f->flags & DF_Volatile)))
    return false;
  if (f->refQualifier == FunctionDecl::RefQualifier::RValue)
    return object->kind != TyKind::LRef;
  // (a `const &` binds an rvalue too)
  return f->refQualifier != FunctionDecl::RefQualifier::LValue || object->kind != TyKind::RRef || ((f->flags & DF_Const) && !(f->flags & DF_Volatile));
}

auto GlobalScope::Impl::subscriptPointerOf(const Ty* object, bool* ambiguousOut, bool dereferenced) -> const Ty*
{
  if (ambiguousOut)
    *ambiguousOut = false;
  const Ty* cls = object ? types.unqualified(types.stripRef(object)) : nullptr;
  if (!cls || cls->kind != TyKind::Class || !cls->isKnown() || types.isDependent(cls))
    return nullptr;
  // The pointers to objects the class's implicit conversion operators give, its own and inherited ones.
  std::vector<const Ty*> results;
  bool anyTemplate = false;
  for (const ConversionFunction& c : conversionsFound(cls))
  {
    if (isExplicit(c))
      continue;
    if (c.isTemplate())
    {
      anyTemplate = true;
      continue;
    }
    const Ty* r = c.result && !types.isDependent(c.result) ? types.unqualified(types.stripRef(c.result)) : nullptr;
    const Ty* to = r && r->kind == TyKind::Pointer && r->inner && r->inner->isKnown() ? r->inner : nullptr;
    if (to && (dereferenced || to->kind != TyKind::Function) && to->kind != TyKind::Void &&
        std::find(results.begin(), results.end(), r) == results.end())
      results.push_back(r);
  }
  if (anyTemplate)
    addQualifiedPointers(results, !dereferenced);
  // Each such pointer type a built-in candidate `T& operator[](T*, std::ptrdiff_t)`, which the object takes by the
  // operator chooseConversion chooses for it. One whose operator gives another type loses to the candidate of that type,
  // the same operator with a better second standard conversion (`operator int*()` beside `operator const int*() const`
  // gives a non-const object int*, a const one const int*); two left, by two operators, are C++'s ambiguity, two
  // user-defined conversions neither better than the other ([over.ics.rank] 3.3).
  const Ty* chosen = nullptr;
  for (const Ty* r : results)
  {
    bool ambiguous = false;
    Subst opArgs;
    FunctionDecl* f = chooseConversion(object, r, GlobalScope::ConversionKind::ToType, false, nullptr, &opArgs, false, &ambiguous);
    const Ty* ft = f ? declaredTypeOf(f, opArgs.empty() ? nullptr : &opArgs, 0) : nullptr;
    if (ambiguous || (chosen && f && ft && ft->kind == TyKind::Function && ft->inner && types.unqualified(types.stripRef(ft->inner)) == r))
    {
      if (ambiguousOut)
        *ambiguousOut = true;
      return nullptr;
    }
    if (ft && ft->kind == TyKind::Function && ft->inner && types.unqualified(types.stripRef(ft->inner)) == r)
      chosen = r;
  }
  return chosen;
}

auto GlobalScope::Impl::builtinOperatorTakes(P op, const Ty* l, const Ty* r) -> bool
{
  auto unscopedEnum = [](const Ty* t) { return t->kind == TyKind::Enum && !(t->decl && static_cast<EnumDecl*>(t->decl)->isClass); };
  auto arithmetic = [&](const Ty* t) { return t->isArithmetic() || unscopedEnum(t) || t->kind == TyKind::Vector; };
  auto integral = [&](const Ty* t) {
    return t->kind == TyKind::Bool || t->kind == TyKind::Char || t->kind == TyKind::Int || unscopedEnum(t) ||
           (t->kind == TyKind::Vector && t->inner && t->inner->kind == TyKind::Int); // (no `&` of two float vectors)
  };
  auto pointer = [](const Ty* t) { return t->kind == TyKind::Pointer || t->kind == TyKind::Array; };
  auto truth = [&](const Ty* t) {
    return (arithmetic(t) && t->kind != TyKind::Vector) || pointer(t) || t->kind == TyKind::MemberPointer || t->kind == TyKind::Nullptr;
  };
  l = l ? types.unqualified(types.stripRef(l)) : nullptr;
  r = r ? types.unqualified(types.stripRef(r)) : nullptr;
  if (!l)
    return false;
  if (!r)
    switch (op)
    {
      case P::Plus: return arithmetic(l) || pointer(l);
      case P::Minus: return arithmetic(l);
      case P::Tilde: return integral(l);
      case P::Bang: return truth(l);
      case P::Star: return pointer(l);
      default: return true; // (++, --: not told apart here)
    }
  switch (op)
  {
    case P::Plus: return (arithmetic(l) && arithmetic(r)) || (pointer(l) && integral(r)) || (integral(l) && pointer(r));
    case P::Minus: return (arithmetic(l) && arithmetic(r)) || (pointer(l) && (integral(r) || pointer(r)));
    case P::Star: case P::Slash: return arithmetic(l) && arithmetic(r);
    case P::Percent: case P::Amp: case P::Pipe: case P::Caret: case P::Shl: case P::Shr: return integral(l) && integral(r);
    case P::Less: case P::Greater: case P::LessEq: case P::GreaterEq: case P::Spaceship:
      return (arithmetic(l) && arithmetic(r)) || (l->kind == TyKind::Enum && l == r) || (pointer(l) && pointer(r));
    case P::EqEq: case P::NotEq:
    {
      auto address = [&](const Ty* t) { return pointer(t) || t->kind == TyKind::Nullptr || t->kind == TyKind::MemberPointer; };
      return (arithmetic(l) && arithmetic(r)) || (l->kind == TyKind::Enum && l == r) || (address(l) && address(r));
    }
    case P::AndAnd: case P::OrOr: return truth(l) && truth(r);
    default: return true;
  }
}

auto GlobalScope::Impl::builtinOperands(P op, const Ty* l, const Ty* r, const Ty** lc, const Ty** rc, bool* ambiguousOut) -> bool
{
  if (ambiguousOut)
    *ambiguousOut = false;
  // (the two branches of `?:`: the candidates of a comparison, but for the unscoped enumerations', [over.built] 24, 25)
  const bool conditional = op == P::Question;
  if (conditional)
    op = P::EqEq;
  bool integralOnly = false;
  // An assignment's left operand is taken as it is, by `L& operator+=(L&, R)` for each promoted type R, a pointer's by
  // `T*& operator+=(T*&, std::ptrdiff_t)` ([over.built] 19, 21, 22), and converted by no conversion function ([over.match.oper] 4).
  bool assignment = false;
  switch (op)
  {
    case P::Plus: case P::Minus:
      break;
    case P::PercentAssign: case P::AmpAssign: case P::PipeAssign: case P::CaretAssign: case P::ShlAssign: case P::ShrAssign:
      integralOnly = true;
      [[fallthrough]];
    case P::PlusAssign: case P::MinusAssign: case P::StarAssign: case P::SlashAssign:
      if (!l || !r || types.unqualified(types.stripRef(l))->kind == TyKind::Class)
        return false;
      assignment = true;
      break;
    case P::Star: case P::Slash: case P::Less: case P::Greater: case P::LessEq: case P::GreaterEq: case P::EqEq: case P::NotEq: case P::Spaceship:
      if (!r)
        return false; // (unary *: a pointer's)
      break;
    case P::Percent: case P::Amp: case P::Pipe: case P::Caret: case P::Shl: case P::Shr:
      if (!r)
        return false;
      integralOnly = true;
      break;
    case P::Tilde:
      if (r)
        return false;
      integralOnly = true;
      break;
    default:
      return false;
  }
  const Ty* operands[2] = {l, r};
  size_t count = r ? 2 : 1;
  // A comparison of a class with a pointer: the candidates of the pointer types pointerComparisonCandidates gives,
  // `bool operator==(T*, T*)` each (until 2026-12-02 none, "no operator== between const TSPtrG<CExpressionBase, true,
  // CHeapRawAllocator> and const CExpressionBase*"); otherwise those of the promoted arithmetic types.
  std::vector<const Ty*> pointers;
  bool pointerComparison = r && pointerComparisonCandidates(op, l, r, pointers);
  bool anyClass = pointerComparison;
  // `buffer + n` and `end - buffer` of a class converting to pointers to objects: the candidates `T* operator+(T*,
  // std::ptrdiff_t)`, `T* operator+(std::ptrdiff_t, T*)`, `T* operator-(T*, std::ptrdiff_t)` and `std::ptrdiff_t
  // operator-(T*, T*)` ([over.built] 13, 14) of those pointer types and of a pointer operand's; a comparison of two such
  // classes, `bool operator==(T*, T*)`; and `T* operator+(T*)`. (Until 2026-12-22 none: OpenEXR's Array, `operator T*()`
  // beside `operator const T*() const`, "has no operator+".)
  const bool additive = r && (op == P::Plus || op == P::Minus);
  const bool takesPointers = additive || op == P::Plus || op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq ||
                             op == P::EqEq || op == P::NotEq || op == P::Spaceship;
  // An enumeration's own candidates are its comparisons, `bool operator==(E, E)` ([over.built] 15); an unscoped one is promoted
  // besides.
  const bool equality = op == P::EqEq || op == P::NotEq;
  const bool comparison = equality || op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq ||
                          op == P::Spaceship;
  std::vector<const Ty*> enumerations;
  auto scoped = [](const Ty* t) { return t->decl && static_cast<EnumDecl*>(t->decl)->isClass; };
  auto addEnumeration = [&](const Ty* t) {
    const bool own = conditional ? scoped(t) : comparison;
    if (own && std::find(enumerations.begin(), enumerations.end(), t) == enumerations.end())
      enumerations.push_back(t);
  };
  auto addPointer = [&](const Ty* t) {
    const Ty* pointee = t && t->inner ? types.unqualified(t->inner) : nullptr;
    if (pointee && !(additive && (pointee->kind == TyKind::Function || pointee->kind == TyKind::Void)) &&
        std::find(pointers.begin(), pointers.end(), t) == pointers.end())
      pointers.push_back(t);
  };
  bool anyTemplate = false; // (a template's function gives no type of its own: it converts the object to each candidate's)
  for (size_t i = 0; i < count && !pointerComparison; ++i)
  {
    const Ty* t = operands[i] ? types.unqualified(types.stripRef(operands[i])) : nullptr;
    if (!t || !t->isKnown() || types.isDependent(t))
      return false;
    if (t->kind == TyKind::Class)
    {
      // (A class converting to a nullptr_t or a pointer to a member where one is compared or added to: candidates not taken
      // here.)
      for (const ConversionFunction& c : conversionsFound(t))
      {
        if (c.isTemplate())
        {
          anyTemplate = anyTemplate || !isExplicit(c);
          continue;
        }
        const Ty* res = c.result && !types.isDependent(c.result) ? types.unqualified(types.stripRef(c.result)) : nullptr;
        if (!res)
          return false;
        if (res->kind == TyKind::Pointer)
        {
          // (none of the promoted arithmetic types takes a pointer)
          if (takesPointers && !isExplicit(c))
            addPointer(res);
        }
        else if (res->kind == TyKind::Enum)
        {
          // (a scoped one converts to none of the promoted arithmetic types)
          if (!isExplicit(c))
            addEnumeration(res);
        }
        else if (res->kind == TyKind::Nullptr || res->kind == TyKind::MemberPointer)
        {
          if (takesPointers)
            return false; // (nor these)
        }
        else if (!(res->isArithmetic() && res->kind != TyKind::Vector) && res->kind != TyKind::Class)
          return false; // (a class result converts the operand to no scalar)
      }
      anyClass = true;
    }
    else if (additive && (t->kind == TyKind::Pointer || t->kind == TyKind::Array))
      addPointer(types.decay(t));
    else if ((op == P::PlusAssign || op == P::MinusAssign) && i == 0 && t->kind == TyKind::Pointer)
      ;
    else if (t->kind == TyKind::Enum && (comparison || !scoped(t)))
      addEnumeration(t);
    else if (!(t->isArithmetic() && t->kind != TyKind::Vector))
      return false;
  }
  if (!anyClass)
    return false;
  // (two operands' pointers: each pair's composite pointer type too, `const Node*` of a Node* and a const Node*)
  if (!pointerComparison && op != P::Plus)
    for (size_t i = 0, n = pointers.size(); i < n; ++i)
      for (size_t j = 0; j < i; ++j)
        if (const Ty* composite = compositePointer(pointers[i], pointers[j]))
          addPointer(composite);
  if (anyTemplate && !pointerComparison)
    addQualifiedPointers(pointers, r && (types.stripRef(l)->kind != TyKind::Class || types.stripRef(r)->kind != TyKind::Class));
  // The promoted arithmetic types ([over.built] 2), the integral ones first.
  std::vector<const Ty*> promoted{types.intType(32), types.intType(32, true), types.longType(), types.longType(true), types.intType(64), types.intType(64, true)};
  if (!integralOnly)
  {
    promoted.push_back(types.floatType(32));
    promoted.push_back(types.floatType(64));
  }
  // An operand's implicit conversion sequence to a parameter: a standard one (rank: exact 0 ...
  // conversion 3) or a user-defined one (by f, then its second standard conversion's rank; an
  // ambiguous one, f null, indistinguishable from any other user-defined one, [over.best.ics] 10).
  struct Sequence
  {
    bool userDefined = false;
    FunctionDecl* f = nullptr;
    int rank = 0;
    const Ty* result = nullptr; // what f gives
    const Ty* in = nullptr;     // the class whose function f is
    const Ty* from = nullptr;   // what the standard conversion converts: result, or an operand of no class
  };
  auto sequence = [&](const Ty* operand, const Ty* param, Sequence& out) -> bool
  {
    const Ty* t = types.unqualified(types.stripRef(operand));
    if (t->kind != TyKind::Class)
    {
      int rank = conversionRank(t, param, 0, t->kind == TyKind::Lambda);
      if (rank >= 4)
        return false;
      out = {false, nullptr, rank, nullptr, nullptr, types.decay(t)};
      return true;
    }
    Subst opArgs;
    const Ty* foundIn = nullptr;
    bool ambiguous = false;
    FunctionDecl* f = chooseConversion(operand, param, GlobalScope::ConversionKind::ToType, false, &foundIn, &opArgs, false, &ambiguous);
    if (ambiguous)
    {
      out = {true, nullptr, 0};
      return true;
    }
    if (!f)
      return false;
    const Ty* ft = declaredTypeOf(f, opArgs.empty() ? nullptr : &opArgs, 0);
    const Ty* res = ft && ft->kind == TyKind::Function && ft->inner ? types.unqualified(types.stripRef(ft->inner)) : nullptr;
    int rank = res ? conversionRank(res, param, 0, false) : NotViable;
    if (rank >= 4)
      return false;
    out = {true, f, rank, res, foundIn, res};
    return true;
  };
  // Of the conversions to the parameters pa and pb, -1: a better, 1: b better, 0: neither ([over.ics.rank] 2, 3.2, 3.3).
  auto compare = [&](const Sequence& a, const Ty* pa, const Sequence& b, const Ty* pb) -> int
  {
    if (a.userDefined != b.userDefined)
      return a.userDefined ? 1 : -1;
    if (a.userDefined && (!a.f || a.f != b.f || a.in != b.in || a.result != b.result))
      return 0;
    if (a.rank != b.rank)
      return a.rank < b.rank ? -1 : 1;
    // (`&number` is made a const i32* rather than a const volatile one, 3.2.5, and a pointer to the nearer base, 4.4)
    const bool pointers = a.from && a.from->kind == TyKind::Pointer && pa->kind == TyKind::Pointer && pb->kind == TyKind::Pointer;
    return pointers ? compareStandardConversions(a.from, pa, a.rank, pb, b.rank) : 0;
  };
  struct Candidate
  {
    const Ty* params[2];
    Sequence sequences[2];
    bool ofPointers = false;
  };
  std::vector<Candidate> viable;
  auto consider = [&](const Ty* p0, const Ty* p1) {
    Candidate c{{p0, p1}, {}};
    bool ok = true;
    for (size_t i = 0; i < count && ok; ++i)
      ok = sequence(operands[i], c.params[i], c.sequences[i]);
    if (ok)
      viable.push_back(c);
  };
  for (const Ty* p : pointers)
    if (!r)
      consider(p, nullptr);
    else
    {
      if (op != P::Plus)
        consider(p, p);
      if (additive)
        consider(p, types.ptrdiffType());
      if (op == P::Plus)
        consider(types.ptrdiffType(), p);
    }
  for (Candidate& c : viable)
    c.ofPointers = additive;
  for (const Ty* e : enumerations)
    consider(e, e);
  if (assignment)
  {
    const Ty* left = types.unqualified(types.stripRef(l));
    if (left->kind == TyKind::Pointer)
      promoted = {types.ptrdiffType()};
    for (const Ty* p1 : promoted)
      consider(left, p1);
  }
  else if (!pointerComparison)
    for (const Ty* p0 : promoted)
      for (size_t j = 0; j < (r ? promoted.size() : 1); ++j)
        consider(p0, r ? promoted[j] : nullptr);
  const Candidate* best = nullptr;
  for (const Candidate& c : viable)
  {
    bool beatsAll = true;
    for (const Candidate& d : viable)
    {
      if (&d == &c)
        continue;
      bool better = false, worse = false;
      for (size_t i = 0; i < count; ++i)
      {
        int k = compare(c.sequences[i], c.params[i], d.sequences[i], d.params[i]);
        better = better || k < 0;
        worse = worse || k > 0;
      }
      if (!better || worse)
      {
        beatsAll = false;
        break;
      }
    }
    if (beatsAll)
    {
      best = &c;
      break;
    }
  }
  // (none better than all: ambiguous; an ambiguous conversion in the best candidate too, [over.best.ics] 10)
  bool ambiguousConversion = false;
  for (size_t i = 0; best && i < count; ++i)
    ambiguousConversion = ambiguousConversion || (best->sequences[i].userDefined && !best->sequences[i].f);
  if (!best || ambiguousConversion)
  {
    if (ambiguousOut)
      *ambiguousOut = !viable.empty();
    return false;
  }
  // ([over.match.oper] 9: an object is converted by its conversion function, to which no second conversion is applied, so
  // `list + s` of an s that gives a double is a pointer and a double, and `s == p` of an s that gives a double* and an int*
  // compares those two, each refused as C++ refuses it. In pointer arithmetic an operand of no class is as it is, and a pointer
  // everywhere.)
  auto taken = [&](size_t i) {
    const Ty* t = i < count ? types.unqualified(types.stripRef(operands[i])) : nullptr;
    // (a bool as the promoted type where another function, one that gives a pointer, would make a bool of the object)
    if (const Ty* result = i < count ? best->sequences[i].result : nullptr; result && (result->isArithmetic() || result->kind == TyKind::Pointer))
      return result->kind != TyKind::Bool || chooseConversion(operands[i], result, ConversionKind::ToType, false, nullptr, nullptr, false) == best->sequences[i].f
               ? result
               : best->params[i];
    const bool pointer = t && (t->kind == TyKind::Pointer || t->kind == TyKind::Array || t->kind == TyKind::Function);
    return pointer || (best->ofPointers && t && t->kind != TyKind::Class) ? types.decay(operands[i]) : best->params[i];
  };
  if (lc)
    *lc = taken(0);
  if (rc)
    *rc = taken(1);
  return true;
}

auto GlobalScope::Impl::pointerComparisonCandidates(P op, const Ty* l, const Ty* r, std::vector<const Ty*>& out) -> bool
{
  switch (op)
  {
    case P::EqEq: case P::NotEq: case P::Less: case P::Greater: case P::LessEq: case P::GreaterEq: case P::Spaceship:
      break;
    default:
      return false;
  }
  const Ty* a = l && r ? types.unqualified(types.stripRef(l)) : nullptr;
  const Ty* b = a ? types.unqualified(types.stripRef(r)) : nullptr;
  if (!a || !b || !a->isKnown() || !b->isKnown() || types.isDependent(a) || types.isDependent(b))
    return false;
  if (b->kind == TyKind::Class)
    std::swap(a, b);
  if (a->kind != TyKind::Class || b->kind == TyKind::Class)
    return false;
  bool null = b->kind == TyKind::Nullptr;
  if (b->kind != TyKind::Pointer && b->kind != TyKind::Array && !(null && (op == P::EqEq || op == P::NotEq)))
    return false;
  // The pointers the class's implicit conversion operators give, its own and inherited ones; a pointer converts to no
  // other result (an arithmetic type, an enumeration, a class), so those make no candidate here.
  bool notTaken = false, anyTemplate = false;
  for (const ConversionFunction& c : conversionsFound(a))
  {
    if (isExplicit(c))
      continue;
    if (c.isTemplate())
    {
      anyTemplate = true;
      continue;
    }
    const Ty* res = c.result && !types.isDependent(c.result) ? types.unqualified(types.stripRef(c.result)) : nullptr;
    if (!res)
      notTaken = true;
    else if (res->kind == TyKind::MemberPointer || res->kind == TyKind::Nullptr)
      notTaken = notTaken || null; // (nullptr converts to a pointer to member too, and is a nullptr_t)
    else if (res->kind == TyKind::Pointer && std::find(out.begin(), out.end(), res) == out.end())
      out.push_back(res);
  }
  if (anyTemplate && null)
    notTaken = notTaken || chooseConversion(types.unqualified(types.stripRef(l)) == a ? l : r, b, ConversionKind::ToType, false, nullptr, nullptr, false);
  if (notTaken || (out.empty() && !(anyTemplate && !null)))
  {
    out.clear();
    return true;
  }
  // Beside them the other operand's pointer and each one's composite pointer type with it (`const Node*` for a
  // TSPtrG<Node>'s `operator Node*() const` and a `const Node*`, a `Base*` for one giving a Derived*): the candidates
  // one of which C++'s overload resolution chooses, by the conversion sequences builtinOperands ranks.
  if (!null)
  {
    const Ty* other = types.decay(b);
    for (size_t i = 0, n = out.size(); i < n; ++i)
      if (const Ty* composite = compositePointer(out[i], other); composite && std::find(out.begin(), out.end(), composite) == out.end())
        out.push_back(composite);
    if (std::find(out.begin(), out.end(), other) == out.end())
      out.push_back(other);
  }
  if (anyTemplate)
    addQualifiedPointers(out, true);
  return true;
}

// Whether the built-in operator that takes an operand as a SIMD vector is no candidate beside an operator function of the
// program's. The candidates are those of two vectors, `+ - * /` and the comparisons (clang's; g++ has none): `v - 1` is
// the operator- of v's class, which converts to __m128i and from int, though the built-in `-` takes a vector and a
// scalar, and `m & v` of an __m128i and the class is its operator&.
static bool noVectorCandidate(P op, const Ty* l, const Ty* r)
{
  bool left = l && l->kind == TyKind::Vector, right = r && r->kind == TyKind::Vector;
  if (!r || (!left && !right))
    return false;
  switch (op)
  {
    case P::Percent: case P::Amp: case P::Pipe: case P::Caret: case P::Shl: case P::Shr:
      return true;
    default:
      return !left || !right;
  }
}

auto GlobalScope::Impl::freeOperatorAgainstBuiltin(FunctionDecl* f, const Subst* subst, P op, const std::vector<const Ty*>& operands) -> int
{
  const Ty* ft = declaredTypeOf(f, subst, 0);
  if (!ft || ft->kind != TyKind::Function || ft->args.size() < operands.size() || operands.empty() || operands.size() > 2)
    return 1;
  if (!f->templateParams.empty()) // (what it takes these operands as)
  {
    Subst deduced = subst ? *subst : Subst{};
    if (!deducesCall(f, ft, operands, deduced) || !fillDefaultTemplateArgs(f, deduced))
      return 1;
    ft = parametersFor(f, f->templateParams, ft->args, deduced, ft->variadic);
    if (!ft || ft->kind != TyKind::Function || ft->args.size() < operands.size())
      return 1;
  }
  if (op == P::Comma || (op == P::Amp && operands.size() == 1))
    return 1; // (the built-in one is no candidate: it is taken where no function is viable, [over.match.oper] 9)
  bool contextualBool = op == P::Bang || op == P::AndAnd || op == P::OrOr; // (an explicit operator bool converts there)
  bool anyClass = false;
  const Ty* reached[2] = {nullptr, nullptr}; // what the built-in operator takes each operand as
  for (size_t i = 0; i < operands.size(); ++i)
  {
    const Ty* t = types.unqualified(types.stripRef(operands[i]));
    reached[i] = t;
    if (!t || t->kind != TyKind::Class)
      continue;
    anyClass = true;
    reached[i] = contextualBool ? (convertsByOperator(t, types.boolType(), 0, 0, true) ? types.boolType() : nullptr) : scalarConversionOf(t, false);
    if (!reached[i])
      return 1; // no built-in operator takes it
  }
  if (!anyClass || !reached[0] || (operands.size() == 2 && !reached[1]) || !builtinOperatorTakes(op, reached[0], reached[1]) ||
      noVectorCandidate(op, reached[0], reached[1]))
    return 1;
  // Two of one enumeration compare as such, and that built-in operator is no candidate beside a function of its parameter
  // types that is no template's specialization ([over.match.oper] 3.3.4): Blender's `Axis::X <= axis` with `operator<=(Axis::Value,
  // Axis::Value)`, ambiguous until 2026-12-22. The others take an enumeration promoted.
  const bool enumComparison = operands.size() == 2 && reached[0]->kind == TyKind::Enum && reached[0] == reached[1] &&
                              (op == P::EqEq || op == P::NotEq || op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq || op == P::Spaceship);
  if (enumComparison && f->templateParams.empty() && ft->args[0] && ft->args[1] && types.unqualified(ft->args[0]) == reached[0] &&
      types.unqualified(ft->args[1]) == reached[0])
    return 1;
  auto promoted = [&](const Ty* t) {
    const Ty* underlying = t->kind == TyKind::Enum ? declaredUnderlying(t) : t;
    return underlying && underlying->isKnown() ? types.promoted(types.unqualified(underlying)) : types.intType(32);
  };
  bool fBetter = false, builtinBetter = false;
  for (size_t i = 0; i < operands.size(); ++i)
  {
    const Ty* t = types.unqualified(types.stripRef(operands[i]));
    const int rank = conversionRank(operands[i], ft->args[i]);
    int order = 0; // -1: f takes the operand better, 1: the built-in operator does
    if ((t->kind == TyKind::Class) != (rank >= 4))
      order = rank >= 4 ? 1 : -1;
    else if (!contextualBool && !enumComparison && (reached[i]->isArithmetic() || reached[i]->kind == TyKind::Enum))
    {
      // Both by a conversion function: one function's two compare by what comes after it ([over.ics.rank] 3.3), nothing
      // for an f that takes the enumeration and a promotion for the built-in operator. Both by a standard conversion:
      // by its rank (3.2).
      const Ty* param = promoted(reached[i]);
      order = conversionOrder(operands[i], ft->args[i], rank, param, conversionRank(operands[i], param));
    }
    fBetter = fBetter || order == -1;
    builtinBetter = builtinBetter || order == 1;
  }
  return fBetter == builtinBetter ? -1 : fBetter ? 1 : 0;
}

auto GlobalScope::Impl::memberOperatorAgainstBuiltin(FunctionDecl* f, const Subst* subst, P op, const Ty* lhs, const Ty* rhs) -> int
{
  switch (op)
  {
    case P::Plus: case P::Minus: case P::Star: case P::Slash: case P::Percent: case P::Less: case P::Greater: case P::LessEq:
    case P::GreaterEq: case P::EqEq: case P::NotEq: case P::Amp: case P::Pipe: case P::Caret: case P::Shl: case P::Shr:
    case P::AndAnd: case P::OrOr:
      break;
    default:
      return 1;
  }
  const Ty* ft = f ? declaredTypeOf(f, subst, 0) : nullptr;
  const Ty* l = lhs ? types.unqualified(types.stripRef(lhs)) : nullptr;
  const Ty* r = rhs ? types.unqualified(types.stripRef(rhs)) : nullptr;
  if (!ft || ft->kind != TyKind::Function || ft->args.empty() || !l || !r || l->kind != TyKind::Class || !l->isKnown() || !r->isKnown() ||
      types.isDependent(l) || types.isDependent(r))
    return 1;
  bool contextualBool = op == P::AndAnd || op == P::OrOr; // (an explicit operator bool converts there)
  auto reached = [&](const Ty* t) -> const Ty* {
    if (t->kind != TyKind::Class)
      return t;
    if (contextualBool)
      return convertsByOperator(t, types.boolType(), 0, 0, true) ? types.boolType() : nullptr;
    return scalarConversionOf(t, false);
  };
  const Ty* lb = reached(l);
  const Ty* rb = reached(r);
  if (!lb || !rb || !builtinOperatorTakes(op, lb, rb) || noVectorCandidate(op, lb, rb))
    return 1; // no built-in operator takes the operands
  bool userDefined = conversionRank(rhs, ft->args[0]) >= 4;
  return userDefined && r->kind != TyKind::Class ? -1 : 1;
}

auto GlobalScope::Impl::convertsByOperator(const Ty* a, const Ty* param, int depth, int baseDepth, bool allowExplicit) -> bool
{
  (void)depth;
  (void)baseDepth;
  const Ty* object = a; // (an lvalue as T&, an rvalue as T&&, for a ref-qualified operator; chooseConversion)
  a = a ? types.stripRef(a) : nullptr;
  if (!a || a->kind != TyKind::Class)
    return false;
  if (!param || !param->isKnown() || types.isDependent(param))
  {
    // A parameter not known decides no overload (conversionRank): any conversion operator takes it.
    std::function<bool(const Ty*, int)> any = [&](const Ty* k, int level) -> bool
    {
      ClassDecl* kd = k && k->kind == TyKind::Class ? classDefinition(k) : nullptr;
      if (!kd || level > 8)
        return false;
      for (Decl* m : membersRead(kd))
        if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Conversion))
          return true;
      std::vector<const Ty*> bases;
      if (directBases(k, kd, bases, nullptr, conversionsOfBases))
        for (const Ty* b : bases)
          if (any(b, level + 1))
            return true;
      return false;
    };
    return any(a, 0);
  }
  // The one rule codegen converts by (design.md 24, chooseConversion), so that an overload is viable
  // through an operator exactly when the call can run it.
  // (An ambiguous conversion is still a user-defined one, the overload viable; a call that chooses it is an error.)
  if (param->isReference() && param->inner && !bindsTemporary(param))
    return referenceFrom(param, object, allowExplicit).by != GlobalScope::ObjectFrom::By::Nothing; // (a non-const `T&`)
  Subst args;
  bool ambiguous = false;
  return chooseConversion(object, param, GlobalScope::ConversionKind::ToType, allowExplicit, nullptr, &args, allowExplicit, &ambiguous) || ambiguous;
}

auto GlobalScope::Impl::whenMemberHolds(Decl* m, const Subst& subst, int depth) -> std::optional<bool>
{
  Decl* c = m ? m->parent : nullptr;
  if (!m || !m->when || !c || c->kind != NodeKind::ClassDecl)
    return std::nullopt;
  // A condition that asks about the very instance that it is a member of (`when (std::isEmpty<S<N>>)`) asks for itself: it is no
  // constant, whatever it would make of an answer, and neither is one that asks about an instance with such a member.
  struct Deciding
  {
    const Decl* member;
    const Subst* subst;
    Deciding* outer;
    bool asked = false;
  };
  static thread_local Deciding* deciding = nullptr;
  auto undecided = [&]() -> std::optional<bool>
  {
    for (Deciding* d = deciding; d; d = d->outer)
      d->asked = true;
    cycleCutAt = std::min(cycleCutAt, 0); // (an answer that counts such a member is none to keep: the condition would read it later)
    return std::nullopt;
  };
  for (const Deciding* d = deciding; d; d = d->outer)
    if (d->member == m && sameArguments(d->subst, &subst))
      return undecided();
  // Read in its class's own scope, as the walk resolves it (classByteLayout's bit widths and alignas).
  DeclContext dc;
  declContextFor(c, dc);
  if (c->ownScope)
    enterOwnScope(c, dc);
  TypeContext wctx{dc.scope, &dc.params, &subst, m->file ? m->file->tokens : nullptr, m->file ? m->file->text : std::string_view()};
  Deciding own{m, &subst, deciding};
  std::optional<bool> holds;
  {
    const Restore outer(deciding);
    deciding = &own;
    // (`when (Small<N>::value == 44)` of a `template<u8 N> struct Small`, for an N of 300)
    const bool judged = (typeWrites(m->when, effectiveParams(c), dc.scope, &dc.params, 0) & WRITES_Judged) || leavesPartsOut(m->when);
    if (std::string refused = judged ? refusedName(m, m->when, wctx) : std::string(); !refused.empty())
      constWhy() = refused;
    else
      holds = constCondition(m->when, wctx, depth + 1);
  }
  return holds && !own.asked ? holds : undecided();
}

auto GlobalScope::Impl::absentMember(Decl* m, const Subst& subst) -> bool
{
  return m->when && m->whenKnown < 0 && whenMemberHolds(m, subst) == std::optional<bool>(false);
}

auto GlobalScope::Impl::absentInstanceInit(ClassDecl* cls, const FunctionDecl::CtorInit& init, const Subst& subst) -> bool
{
  if (init.member.parts.size() != 1 || init.member.global)
    return false;
  bool absent = false;
  for (Decl* m : membersRead(cls))
    if (m->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(m)->name.empty() &&
        static_cast<VariableDecl*>(m)->name.last().symbol == init.member.parts[0].symbol)
    {
      if (!absentMember(m, subst))
        return false; // (of several of the name, the one that is there)
      absent = true;
    }
  return absent;
}

auto GlobalScope::Impl::whenMemberOf(Decl* m, const Subst& subst, int& holding, bool& undecided, int depth) -> Decl*
{
  holding = 0;
  undecided = false;
  Decl* c = m ? m->parent : nullptr;
  if (!m || m->kind != NodeKind::VariableDecl || static_cast<VariableDecl*>(m)->name.empty() || !c || c->kind != NodeKind::ClassDecl || !c->ownScope)
  {
    undecided = true;
    return nullptr;
  }
  Lookup l;
  if (!lookupInScope(c->ownScope, static_cast<VariableDecl*>(m)->name.last().symbol, l, depth + 1) || !l.overloads)
  {
    holding = 1;
    return m;
  }
  Decl* chosen = nullptr;
  for (const Entry& e : *l.overloads)
  {
    if (!e.decl || e.decl->kind != NodeKind::VariableDecl || e.decl->parent != c)
      continue;
    std::optional<bool> holds = e.decl->when && e.decl->whenKnown < 0 ? whenMemberHolds(e.decl, subst, depth) : std::optional<bool>(e.decl->whenKnown != 0);
    if (!holds)
    {
      undecided = true;
      return nullptr;
    }
    if (*holds)
    {
      chosen = chosen ? chosen : e.decl;
      ++holding;
    }
  }
  return holding == 1 ? chosen : nullptr;
}

auto GlobalScope::Impl::namedReturnCandidate(const Stmt* body, std::string* why) -> VariableDecl*
{
  auto no = [&](std::string reason) -> VariableDecl*
  {
    if (why)
      *why = std::move(reason);
    return nullptr;
  };
  // What nested lambdas and local classes hold: their returns are their own.
  std::unordered_set<const Node*> nested;
  std::vector<const ReturnStmt*> returns;
  std::unordered_set<const Decl*> buildable; // declared by a declaration statement or a range-for
  forEachNode(const_cast<Stmt*>(body), [&](Node* n)
  {
    if ((n->kind == NodeKind::LambdaExpr || n->kind == NodeKind::ClassDecl) && !nested.count(n))
      forEachNode(n, [&](Node* inner) { if (inner != n) nested.insert(inner); });
    if (n->kind == NodeKind::ReturnStmt)
      returns.push_back(static_cast<const ReturnStmt*>(n));
    else if (n->kind == NodeKind::DeclStmt)
      for (Decl* d : static_cast<DeclStmt*>(n)->decls)
        buildable.insert(d);
    else if (n->kind == NodeKind::RangeForStmt)
      buildable.insert(static_cast<RangeForStmt*>(n)->var);
  });
  VariableDecl* v = nullptr;
  size_t own = 0;
  for (const ReturnStmt* r : returns)
  {
    if (nested.count(r))
      continue;
    ++own;
    const Expr* e = r->value;
    if (!e || e->kind != NodeKind::NameExpr)
      return no("a return of something other than a variable's name");
    const Decl* d = static_cast<const NameExpr*>(e)->resolved;
    if (d && d->kind == NodeKind::ParamDecl)
      return no("a parameter is returned");
    if (!d || d->kind != NodeKind::VariableDecl)
      return no("a return of something other than a local variable");
    if (v && d != v)
      return no("two variables are returned");
    v = const_cast<VariableDecl*>(static_cast<const VariableDecl*>(d));
  }
  if (!v || !own)
    return no("no return names a variable");
  if (v->flags & (DF_Static | DF_ThreadLocal | DF_Extern))
    return no("the variable is static, thread_local or extern");
  if (!v->structuredBindings.empty() || v->tupleBinding)
    return no("the variable is a structured binding");
  if (v->when && v->whenKnown == 0)
    return no("the variable is absent by its when");
  if (v->alignment)
    return no("the variable is declared alignas (the result's object has its class's alignment)");
  if (!buildable.count(v) || nested.count(v))
    return no("the variable is no declaration statement's or range-for's (a catch's parameter, a compile-time loop's)");
  return v;
}

auto GlobalScope::Impl::constNamedReturn(const Stmt* body, const Ty* result, const TypeContext& ctx, int depth) -> const VariableDecl*
{
  if (!body || !isObjectType(result))
    return nullptr;
  VariableDecl* candidate = nullptr;
  if (constEvaluating() > 0)
  {
    auto [it, added] = constNamedReturns().try_emplace(body, nullptr);
    if (added)
      it->second = namedReturnCandidate(body, nullptr);
    candidate = it->second;
  }
  else
    candidate = namedReturnCandidate(body, nullptr);
  if (!candidate)
    return nullptr;
  const Ty* vt = declaredTypeOf(candidate, ctx.subst, depth + 1);
  if (vt && containsAuto(vt))
    vt = constDeducedType(candidate, vt); // (`auto made = Text("a"); return made;`)
  if (!vt || vt->isVolatile || (types.unqualified(vt) != types.unqualified(result) && !constSameLambda(vt, result)) || vt->isReference())
    return nullptr;
  return candidate;
}

// [over.call.object] 2: an object no call operator of which takes the arguments is called through
// what a conversion function of it gives, a pointer or a reference to a function: the type (as the
// conversion gives it) of the one whose parameters take them best; null for none. A surrogate never
// beats a call operator that takes them (the object's conversion is the worse), so these are asked after.
auto GlobalScope::Impl::surrogateFunction(const Ty* object, const std::vector<const Ty*>& args, bool& ambiguous, FunctionDecl** chosen, const Ty** only) -> const Ty*
{
  ambiguous = false;
  std::vector<const Ty*> given;
  for (const ConversionFunction& c : conversionsFound(object))
  {
    if (!c.result || types.isDependent(c.result) || isExplicit(c) || !calledOn(c.f, object))
      continue;
    const Ty* callee = types.unqualified(types.stripRef(c.result));
    if (callee->kind == TyKind::Pointer)
      callee = types.unqualified(callee->inner);
    if (callee->kind == TyKind::Function && std::find(given.begin(), given.end(), c.result) == given.end())
      given.push_back(c.result);
  }
  struct Surrogate
  {
    const Ty* type;
    OperandConversions taken; // (each argument)
  };
  std::vector<Surrogate> viable;
  for (const Ty* t : given)
  {
    const Ty* callee = types.unqualified(types.stripRef(t));
    callee = callee->kind == TyKind::Pointer ? types.unqualified(callee->inner) : callee;
    if (args.size() < callee->args.size() || (args.size() > callee->args.size() && !callee->variadic))
      continue;
    Surrogate s{t, {}};
    for (size_t i = 0; i < args.size(); ++i)
      if (const Ty* p = i < callee->args.size() ? callee->args[i] : nullptr)
        s.taken.push_back({args[i] ? conversionRank(args[i], p) : 0, p});
      else
        s.taken.push_back({6, nullptr}); // (C's `...`)
    if (std::none_of(s.taken.begin(), s.taken.end(), [](const OperandConversion& c) { return c.rank >= NotViable; }))
      viable.push_back(std::move(s));
  }
  auto better = [&](const Surrogate& a, const Surrogate& b)
  {
    bool some = false;
    for (size_t i = 0; i < args.size(); ++i)
    {
      const int order = compareOperand(args[i], a.taken[i], b.taken[i]);
      if (order > 0)
        return false;
      some = some || order < 0;
    }
    return some;
  };
  const Surrogate* best = nullptr;
  for (const Surrogate& a : viable)
    if (std::all_of(viable.begin(), viable.end(), [&](const Surrogate& b) { return &a == &b || better(a, b); }))
      best = &a;
  ambiguous = !best && !viable.empty();
  if (ambiguous)
    best = &viable[0];
  // The function that gives it, as any conversion of the object to that type runs it: two alike (two bases have one each) are an
  // ambiguous call.
  if (best && !ambiguous)
  {
    FunctionDecl* f = chooseConversion(object, best->type, ConversionKind::ToType, false, nullptr, nullptr, false, &ambiguous);
    if (chosen)
      *chosen = f;
  }
  if (only)
    *only = !best && given.size() == 1 ? given[0] : nullptr;
  return best ? best->type : nullptr;
}

auto GlobalScope::Impl::pushEnclosingTemplateParams(Decl* d, LocalStack& own) -> void
{
  for (Decl* p = d; p; p = p->parent)
    for (Decl* tp : p->templateParams)
      own.push(static_cast<TemplateParamDecl*>(tp)->name, tp);
}

auto GlobalScope::Impl::pushHeaderNames(const Scope* cls, LocalStack& own) -> void
{
  const Span<Decl*> params = cls->headerParams.empty() ? Span<Decl*>{} : effectiveParams(cls->owner);
  for (size_t i = 0; i < cls->headerParams.size() && i < params.size(); ++i)
    own.push(static_cast<TemplateParamDecl*>(cls->headerParams[i])->name, params[i]);
}

auto GlobalScope::Impl::baseClauseLocals(const Scope* cls) -> LocalStack
{
  // (A class of a function template's body: `ElemProvider<ElemType>`. Until 2026-12-23 without the function's own names: a base
  // named by its alias was the program's type of the alias's name, or none.)
  LocalStack locals = namesAround(cls->owner);
  if (!declaredInFunction(cls->owner))
    pushEnclosingTemplateParams(cls->owner->parent, locals);
  // (the name of one that a function's body declares, as Walker::walkLocalDecl has it there: any other's is its scope's)
  else if (cls->owner->parent->kind == NodeKind::FunctionDecl && cls->owner->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(cls->owner)->name.empty())
    locals.push(static_cast<ClassDecl*>(cls->owner)->name.last().symbol, cls->owner);
  for (Decl* p : cls->templateParams)
    locals.push(static_cast<TemplateParamDecl*>(p)->name, p);
  pushHeaderNames(cls, locals);
  return locals;
}

auto GlobalScope::Impl::holdsTemplateParams(const LocalStack& locals) -> bool
{
  return std::any_of(locals.items.begin(), locals.items.end(), [](const auto& item) { return item.decl && item.decl->kind == NodeKind::TemplateParamDecl; });
}

auto GlobalScope::Impl::pushFunctionParams(Decl* d, LocalStack& own) -> void
{
  if (d && d->kind == NodeKind::FunctionDecl)
    for (Decl* p : static_cast<FunctionDecl*>(d)->params)
      if (p && p->kind == NodeKind::ParamDecl)
        own.push(static_cast<ParamDecl*>(p)->name, p);
}

auto GlobalScope::Impl::namesOutside(Decl* d) -> LocalStack
{
  LambdaEnv env;
  if (ClosureCall* closure = maybeClosureCall(d) ? closureCallOf(static_cast<FunctionDecl*>(d)) : nullptr; closure && lambdaEnvOf(closure->closure, env))
    return std::move(env.locals);
  return namesAround(d);
}

auto GlobalScope::Impl::constraintLocals(Decl* d, bool parameters) -> LocalStack
{
  LocalStack own = namesOutside(d);
  if (maybeClosureCall(d) || declaredInFunction(d))
  {
    for (Decl* p : d->templateParams)
      own.push(static_cast<TemplateParamDecl*>(p)->name, p);
  }
  else
    pushEnclosingTemplateParams(d, own);
  if (parameters)
    pushFunctionParams(d, own);
  return own;
}

auto GlobalScope::Impl::unboundAround(FunctionDecl* f, const Subst& s) -> bool
{
  if (!maybeClosureCall(f) && !declaredInFunction(f))
    return false;
  const Subst bound = withInstanceSubst(f, &s);
  const LocalStack names = constraintLocals(f, false);
  return std::any_of(names.items.begin(), names.items.end(), [&](const auto& named)
  {
    if (!named.decl || named.decl->kind != NodeKind::TemplateParamDecl)
      return false;
    const Ty* t = bound.find(named.decl);
    return !t || !t->isKnown() || types.isDependent(t) || mentionsUnknown(t);
  });
}

auto GlobalScope::Impl::argumentsKnown(const Decl* d, const Subst& s) -> bool
{
  for (; d; d = d->parent)
    for (Decl* p : d->templateParams)
      if (undecidedArgument(s.find(p)))
        return false;
  return true;
}

auto GlobalScope::Impl::undecidedArgument(const Ty* a) -> bool
{
  if (a && a->kind == TyKind::Pack)
    return std::any_of(a->args.begin(), a->args.end(), [&](const Ty* e) { return undecidedArgument(e); });
  return !a || (!a->isRefused() && (!a->isKnown() || types.isDependent(a) || mentionsUnknown(a)));
}

auto GlobalScope::Impl::namesRefused(Node* n, const Subst& s) -> bool
{
  auto refused = [](const Ty* a) { return a && a->isRefused(); };
  Subst without;
  for (const Subst::Pair& p : s.pairs)
    if (refused(p.type) || (p.type && p.type->kind == TyKind::Pack && std::any_of(p.type->args.begin(), p.type->args.end(), refused)))
      without.pairs.push_back(p);
  return !without.pairs.empty() && mentionsBound(n, without);
}

// Whether x has an operand that nothing evaluates: `sizeof(h[1])`, `noexcept(h(1))`, `typeid(h.x)`, `decltype(h[1])`.
static bool measuresExpression(const Node* x)
{
  if (x->kind == NodeKind::NoexceptExpr || x->kind == NodeKind::TypeidExpr)
    return true;
  if (x->kind == NodeKind::DecltypeType)
    return !static_cast<const DecltypeType*>(x)->isAuto;
  const auto* z = x->kind == NodeKind::SizeofExpr ? static_cast<const SizeofExpr*>(x) : nullptr;
  return z && !z->isPack && (z->operand || (z->type && z->type->kind == NodeKind::ArrayType)); // (`sizeof(h[1])`: a type to the parser)
}

auto GlobalScope::Impl::holdsOperand(Node* n) -> bool
{
  bool found = false;
  forEachNode(n, [&](Node* x) { found = found || measuresExpression(x); });
  return found;
}

auto GlobalScope::Impl::mayMeanNothing(Node* n, const TypeContext& ctx) -> bool
{
  bool writes = leavesPartsOut(n);
  std::vector<const Node*> called; // (the names of the functions that calls name: whether one takes the call, the call tells)
  forEachNode(n, [&](Node* x) {
    const QualifiedName* name = x->kind == NodeKind::NamedType ? &static_cast<NamedType*>(x)->name
                                : x->kind == NodeKind::NameExpr ? &static_cast<NameExpr*>(x)->name : nullptr;
    writes = writes || x->kind == NodeKind::MemberExpr || measuresExpression(x) ||
             (x->kind == NodeKind::FunctionalCastExpr && static_cast<FunctionalCastExpr*>(x)->braced); // (`i32{T()}` that narrows)
    if (x->kind == NodeKind::CallExpr)
      called.push_back(static_cast<CallExpr*>(x)->callee);
    if (writes || !name || name->parts.empty())
      return;
    writes = name->typeQualifier != nullptr;
    QualifiedName upTo = *name;
    for (size_t p = 0; !writes && p < name->parts.size() && (p + 1 < name->parts.size() || name->parts[p].hasTemplateArgs); ++p)
    {
      upTo.parts.count = uint32_t(p + 1);
      const Decl* d = throughUsing(lookupQualified(upTo, ctx.scope, ctx.locals, 0).decl, 0);
      writes = p + 1 < name->parts.size() ? !d || !(d->kind == NodeKind::NamespaceDecl || isNamespaceAlias(d))
             : d && d->kind == NodeKind::FunctionDecl ? std::find(called.begin(), called.end(), x) == called.end()
                                                      : d && d->kind == NodeKind::UsingAliasDecl && !d->templateParams.empty();
    }
  });
  return writes;
}

auto GlobalScope::Impl::refusedUnder(Node* written, const TypeContext& ctx) -> bool
{
  if (!written || !mayMeanNothing(written, ctx))
    return false;
  const Restore why(constWhy());
  Node* copy = nullptr;
  bool refused = false;
  walkInSignature(written, ctx, copy, nullptr, true, nullptr, OperandOf::Constant, refused);
  return refused;
}

auto GlobalScope::Impl::formsUnder(Node* written, Decl* code, const TypeContext& ctx, int depth) -> bool
{
  if (isTypeNode(written) ? writtenForms(written, code, nullptr, ctx, depth) == Formed::No
                          : expressionTypesForm(written, code, nullptr, ctx, depth, nullptr) == Formed::No ||
                              !constantAccessible(written, nullptr, code, ctx, depth, nullptr))
    return false;
  return !refusedUnder(written, ctx);
}

auto GlobalScope::Impl::constraintValue(Expr* e, Decl* f, const Subst& s, int depth, const TypeContext* around, bool* failed) -> std::optional<bool>
{
  if (!e || depth > 16)
    return std::nullopt;
  auto doesNotForm = [failed] {
    if (failed)
      *failed = true;
    return std::optional<bool>(false);
  };
  // Its code's names, f's parameters among them, and its context with them.
  auto locals = [&] { return around ? localsOf(*around) : constraintLocals(f, true); };
  auto contextWith = [&](LocalStack& own)
  {
    TypeContext ctx = around ? *around : contextOf(f, own, &s);
    ctx.locals = &own;
    ctx.subst = &s;
    return ctx;
  };
  // An atomic constraint is not satisfied where its types do not form for the arguments (`sizeof(InfoOf<T>)`, `!isSame<InfoOf<T>, i32>`),
  // where it names what f may not use (`T::count` of a private member) or what the arguments do not have, anywhere in it
  // (`!isSame<Take<typename T::Own>, i32>`), and where it names a parameter of its concept whose argument does not form
  // ([temp.constr.atomic] 3). Until 2026-12-22 the types and the access were not asked, until 2026-12-27 a type that the argument
  // lacks was not, and it held, silently (templates/clause_that_writes_a_type_its_argument_lacks_is_not_satisfied).
  auto formsHere = [&](const TypeContext& ctx, bool known) { return !namesRefused(e, s) && (!known || formsUnder(e, f, ctx, depth + 1)); };
  auto isNot = [](const UnaryExpr* u) { return u->isKeyword ? Kw(u->op) == Kw::not_ : P(u->op) == P::Bang; };
  // The concept that `has_str<T>` names, null where it names none.
  auto conceptNamed = [&](const QualifiedName& name, const TypeContext& ctx) -> VariableDecl* {
    return name.last().hasTemplateArgs ? conceptOf(throughNamespaceUsing(lookupQualified(name, ctx.scope, ctx.locals, depth + 1), depth).decl) : nullptr;
  };
  // Whether the operand of a `!` is asked for its truth by itself, as a constraint is: a trait or a concept (whose arguments may not
  // form), a requires-expression, a fold, and what `!`, `&&` and `||` make of them. Every other `!E` is the evaluator's as a whole: a
  // class may have an `operator!` of its own.
  std::function<bool(Expr*)> asksTraits = [&](Expr* x) -> bool
  {
    switch (x ? x->kind : NodeKind::LiteralExpr)
    {
      case NodeKind::ParenExpr: return asksTraits(static_cast<ParenExpr*>(x)->inner);
      case NodeKind::UnaryExpr: return isNot(static_cast<UnaryExpr*>(x)) && asksTraits(static_cast<UnaryExpr*>(x)->operand);
      case NodeKind::BinaryExpr:
      {
        auto* b = static_cast<BinaryExpr*>(x);
        const bool logical = b->isKeyword ? Kw(b->op) == Kw::and_ || Kw(b->op) == Kw::or_ : P(b->op) == P::AndAnd || P(b->op) == P::OrOr;
        return logical && asksTraits(b->lhs) && asksTraits(b->rhs);
      }
      case NodeKind::NameExpr:
      {
        LocalStack own = locals();
        const TypeContext ctx = contextWith(own);
        const QualifiedName& name = static_cast<NameExpr*>(x)->name;
        return boolTraitPart(name, ctx.scope, ctx.locals, depth + 1) || conceptNamed(name, ctx);
      }
      default: return x && (x->kind == NodeKind::RequiresExpr || x->kind == NodeKind::FoldExpr);
    }
  };
  switch (e->kind)
  {
    case NodeKind::ParenExpr: return constraintValue(static_cast<ParenExpr*>(e)->inner, f, s, depth + 1, around, failed);
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<UnaryExpr*>(e);
      if (isNot(u) && asksTraits(u->operand))
      {
        // `!E` is one atomic constraint, E with it ([temp.constr.normal] 1 makes atomic constraints of all but `&&` and `||`):
        // where a part of E does not form for the arguments, it is not satisfied, as E is. Until 2026-12-14 the `!` took the
        // false of such a part for a value, and `requires (!isSame<decltype(Holder<F>::Value), i32>)` held for an F whose
        // Holder declares no Value: a call took that overload where C++ has no candidate, silently.
        if (LocalStack own = locals(); !formsHere(contextWith(own), argumentsKnown(f, s)))
          return doesNotForm();
        bool operandFailed = false;
        std::optional<bool> v = constraintValue(u->operand, f, s, depth + 1, around, &operandFailed);
        if (operandFailed)
          return doesNotForm();
        return v ? std::optional<bool>(!*v) : std::nullopt;
      }
      break;
    }
    case NodeKind::BinaryExpr:
    {
      auto* b = static_cast<BinaryExpr*>(e);
      bool andOp = b->isKeyword ? Kw(b->op) == Kw::and_ : P(b->op) == P::AndAnd;
      bool orOp = b->isKeyword ? Kw(b->op) == Kw::or_ : P(b->op) == P::OrOr;
      if (!andOp && !orOp)
        break;
      // (the second only where the first does not decide, [temp.constr.op] 2 and 3; both in a `!`, which is one constraint)
      const std::optional<bool> l = constraintValue(b->lhs, f, s, depth + 1, around, failed);
      if (l && !failed && *l == orOp)
        return l;
      const std::optional<bool> r = constraintValue(b->rhs, f, s, depth + 1, around, failed);
      if (andOp)
        return (l && !*l) || (r && !*r) ? std::optional<bool>(false) : (l && r ? std::optional<bool>(true) : std::nullopt);
      return (l && *l) || (r && *r) ? std::optional<bool>(true) : (l && r ? std::optional<bool>(false) : std::nullopt);
    }
    case NodeKind::RequiresExpr:
      // `requires requires (const T& value, PropertyTree& ptree) { value.save(ptree); }`
      return namesRefused(e, s) ? doesNotForm() : requirementsHold(static_cast<RequiresExpr*>(e), f, s, around);
    case NodeKind::FoldExpr:
    {
      // A fold whose packs the arguments bind to different numbers of elements (`(isConstructible<Types, ArgTypes&&> &&
      // ...)` with two Types and no ArgTypes, Unreal's TTuple constructors): the expansion does not form ([temp.variadic]
      // 5), a substitution failure, so not satisfied ([temp.constr.atomic] 3), where it was no constant and the call an
      // error ("the requires clause of TTuple cannot be evaluated").
      std::optional<size_t> count;
      LocalStack around = locals();
      const TypeContext ctx = contextOf(f, around, &s);
      for (Expr* side : {static_cast<FoldExpr*>(e)->lhs, static_cast<FoldExpr*>(e)->rhs})
      {
        Subst probe = s;
        for (int guard = 0; side && guard < 8; ++guard)
        {
          Decl* pack = packNamedIn(side, probe, 0, ctx.locals, ctx.scope);
          const Ty* bound = pack ? probe.find(pack) : nullptr;
          if (!bound || bound->kind != TyKind::Pack)
            break;
          if (count && *count != bound->args.size())
            return doesNotForm();
          count = bound->args.size();
          for (Subst::Pair& q : probe.pairs)
            if (q.param == pack)
              q.type = types.unknown(); // looked at: the next one, if any (constExpand's walk of them)
        }
      }
      break;
    }
    default:
      break;
  }
  LocalStack own = locals();
  const TypeContext ctx = contextWith(own);
  const auto* name = e->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(e) : nullptr;
  const NamePart* trait = name ? boolTraitPart(name->name, ctx.scope, ctx.locals, depth + 1) : nullptr;
  // `has_str<T>` with `template<class T> concept has_str = requires(const T& value) { value.str(); };`: the atomic constraints of the
  // concept, each judged for the arguments alone that it names ([temp.constr.normal] 1.4).
  if (VariableDecl* concept_ = name && !trait ? conceptNamed(name->name, ctx) : nullptr)
    return conceptValue(concept_, name->name, name->token, f, ctx, depth + 1);
  const bool known = argumentsKnown(f, s);
  if (!formsHere(ctx, known))
    return doesNotForm();
  if (trait)
  {
    std::vector<const Ty*> args = traitArgs(*trait, ctx, depth + 1);
    if (args.empty())
      // Arguments that do not form for known parameters (`decltype(declval<T>().str())` for
      // a T without str()): a substitution failure, so not satisfied, as C++ has it.
      return known ? doesNotForm() : std::nullopt;
    return traitValue(symbols.name(trait->symbol), args);
  }
  // `sizeof(T) > 0` of a T that has no size, void, a function, an array of unknown bound or a class only declared, which no
  // file defines (design.md 2: C++'s incomplete type): sizeof does not form ([expr.sizeof] 1), nor alignof ([expr.alignof]
  // 1), and with it the atomic constraint ([temp.constr.atomic] 3: not satisfied). Unreal's MemoryOps tells overloads apart
  // so: `requires (sizeof(ElementType) > 0 && !TIsZeroConstructType<ElementType>::Value)`. Asked before the expression is
  // evaluated, whose sizeof would be an error of its own in the code generator's evaluation. Only a type with all its
  // arguments known: a variable's sizeof (`sizeof(v)`, which the parser reads as a type) stays the interpreter's.
  auto sizeless = [&](const SizeofExpr* z)
  {
    if (z->isPack || !z->type || z->operand)
      return false;
    if (z->type->kind == NodeKind::NamedType)
      if (Decl* named = sizeofOperandDecl(static_cast<NamedType*>(z->type), ctx, depth + 1);
          named && (((named->kind == NodeKind::VariableDecl || named->kind == NodeKind::ParamDecl) && !(named->flags & DF_Typedef)) ||
                    named->kind == NodeKind::EnumeratorDecl))
        return false;
    const Ty* q = convertType(z->type, ctx, depth + 1);
    q = q ? types.unqualified(types.stripRef(q)) : nullptr;
    if (!q || !q->isKnown() || types.isDependent(q) || mentionsUnknown(q))
      return false;
    if (q->kind == TyKind::Void || q->kind == TyKind::Function || q->isUnboundedArray())
      return true;
    return q->kind == TyKind::Class && !q->isBraceList() && q->decl && q->decl->kind == NodeKind::ClassDecl && !classDefinition(q);
  };
  bool measuresNothing = false;
  forEachNodeExcept(e, [&](Node* n) { measuresNothing = measuresNothing || (n->kind == NodeKind::SizeofExpr && sizeless(static_cast<SizeofExpr*>(n))); },
                    [](const Node* n) { return n->kind == NodeKind::RequiresExpr || n->kind == NodeKind::LambdaExpr; });
  if (measuresNothing)
    return doesNotForm();
  if (std::optional<bool> v = constCondition(e, ctx, depth + 1))
    return v;
  // An atomic constraint whose expression does not form for known arguments (`T::value` of a T that has none): a
  // substitution failure, so not satisfied ([temp.constr.atomic] 3), as a trait's arguments above. One that forms and
  // is no constant the compiler evaluates stays unknown, its callers' error, never a guess; so does one naming what
  // nothing declares (`requires (noSuchTrait<T>)`: no substitution fails there, the callers name it).
  if (!known)
    return std::nullopt;
  // (An operator has a type whatever its operands are, `Holder<F>::Value == 7`, `!T()` is a bool: the walk asks each part.)
  if (const Ty* t = typeOfSignatureExpression(e, ctx, nullptr, nullptr, true, nullptr, OperandOf::Constraint); t && t->isKnown())
    return std::nullopt;
  return undeclaredNameIn(e, f, own, depth + 1).empty() ? doesNotForm() : std::nullopt;
}

auto GlobalScope::Impl::primaryVariableTemplate(const Lookup& l) -> VariableDecl*
{
  // (one without an initializer only at namespace scope, a class object default-initialized there, variableTemplateValue's;
  // a class's static member is defined with its value outside the class)
  auto isPrimary = [](Decl* d) {
    auto* v = d && d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d) : nullptr;
    return v && !v->templateParams.empty() &&
           (v->init || (v->type && !(v->parent && v->parent->kind == NodeKind::ClassDecl) && !(v->flags & (DF_Extern | DF_ExternC)))) &&
           !v->name.empty() && !v->name.last().hasTemplateArgs;
  };
  if (isPrimary(l.decl))
    return static_cast<VariableDecl*>(l.decl);
  if (l.decl && l.decl->kind == NodeKind::VariableDecl && l.overloads)
    for (const Entry& e : *l.overloads)
      if (isPrimary(e.decl))
        return static_cast<VariableDecl*>(e.decl);
  return nullptr;
}

// A variable template's arguments as its partial specializations take them: a pack's elements flat.
static auto flatArguments(const Subst& bound) -> std::vector<const Ty*>
{
  std::vector<const Ty*> out;
  for (const Subst::Pair& p : bound.pairs)
    if (p.type->kind == TyKind::Pack && static_cast<TemplateParamDecl*>(p.param)->isPack)
      out.insert(out.end(), p.type->args.begin(), p.type->args.end());
    else
      out.push_back(p.type);
  return out;
}

auto GlobalScope::Impl::variableTemplateSource(VariableDecl* v, const NamePart& part, const TypeContext& ctx, int depth, bool dependent, Subst& out,
                                               std::string* unsatisfied, Subst* primaryArgs, const Subst* enclosing, bool* undecided) -> VariableDecl*
{
  size_t n = v->templateParams.size();
  if (n == 0 || depth > 16)
    return nullptr;
  auto* lastParam = static_cast<TemplateParamDecl*>(v->templateParams[n - 1]);
  // `template<typename E> struct Bits { template<E mask> static constexpr E same = mask; };`: mask is an E, the instance's.
  Subst around;
  if (enclosing)
    for (Decl* p = v->parent; p; p = p->parent)
      for (Decl* tp : p->templateParams)
        if (const Ty* a = enclosing->find(tp))
          around.pairs.push_back({tp, a});
  std::vector<const Ty*> given, packElements;
  for (Node* written : part.templateArgs)
  {
    size_t i = given.size() + packElements.size();
    Decl* param = v->templateParams[std::min(i, n - 1)];
    EarlierArguments earlier = EarlierArguments::of(v->templateParams, Span<const Ty* const>{given.data(), uint32_t(given.size())});
    for (const Subst::Pair& p : around.pairs)
      earlier.before.pairs.push_back(p);
    const Ty* a = templateArgument(written, param, ctx, depth + 1, earlier.get());
    if (!a || !a->isKnown() || (types.isDependent(a) && !dependent))
      return nullptr;
    std::vector<const Ty*> elements;
    if (written && written->kind == NodeKind::PackType && a->kind == TyKind::Pack)
      elements.assign(a->args.begin(), a->args.end());
    else
      elements.push_back(a);
    for (const Ty* t : elements)
      (lastParam->isPack && given.size() + 1 >= n ? packElements : given).push_back(t);
  }
  if (given.size() > n || (!lastParam->isPack && !packElements.empty()))
    return nullptr;
  Subst bound;
  for (size_t i = 0; i < given.size(); ++i)
    bound.pairs.push_back({v->templateParams[i], given[i]});
  LocalStack own(v); // (each of its own parameters once its argument is made: a default sees those before it)
  pushEnclosingTemplateParams(v->parent, own);
  for (const Subst::Pair& p : bound.pairs)
    own.push(static_cast<TemplateParamDecl*>(p.param)->name, p.param);
  Subst within; // (bound, and the class instance's arguments after it)
  auto withClasses = [&]() -> const Subst*
  {
    if (around.pairs.empty())
      return &bound;
    within = bound;
    for (const Subst::Pair& p : around.pairs)
      within.pairs.push_back(p);
    return &within;
  };
  for (size_t i = bound.pairs.size(); i < (lastParam->isPack ? n - 1 : n); ++i)
  {
    auto* p = static_cast<TemplateParamDecl*>(v->templateParams[i]);
    TypeContext dctx = contextOf(v, own, withClasses());
    const Ty* t = p->defaultArg ? templateArgument(p->defaultArg, p, dctx, depth + 1, around.pairs.empty() ? nullptr : dctx.subst) : nullptr;
    bound.pairs.push_back({p, t ? t : types.unknown()});
    if (!t || !t->isKnown() || (types.isDependent(t) && !dependent))
    {
      if (primaryArgs && p->defaultArg) // (a default that forms nothing, templateUse)
        *primaryArgs = std::move(bound);
      return nullptr; // `isX<A>` naming fewer arguments than the template has, and no default
    }
    own.push(p->name, p);
  }
  if (lastParam->isPack)
    bound.pairs.push_back({lastParam, types.pack(Span<const Ty*>{packElements.data(), uint32_t(packElements.size())})});
  // A value in its parameter's type where that names an earlier parameter (`typed<u8, 1>` of `template<class T, T V>`).
  if (withClasses() == &bound)
    normalizeValueSubst(v->templateParams, bound, depth + 1);
  else
  {
    normalizeValueSubst(v->templateParams, within, depth + 1);
    std::copy_n(within.pairs.begin(), bound.pairs.size(), bound.pairs.begin());
  }
  Subst specialised;
  const std::vector<const Ty*> all = flatArguments(bound);
  std::vector<Decl*> tied;
  VariableDecl* source = variableSpecialization(v, all, around.pairs.empty() ? nullptr : &around, specialised, tied);
  if (!source && unsatisfied)
  {
    std::string named;
    for (const Ty* a : all)
      named += (named.empty() ? "" : ", ") + types.toString(a, &symbols);
    *unsatisfied = "the partial specializations of " + debugName(v->name.last().symbol) + "<" + named + "> are ambiguous: " +
                   tiedSpecializationsText(tied, v, 0);
  }
  // Where the arguments are all known the template's constraints must hold, whichever specialization they pick (`template<class T>
  // requires Big<T> constexpr int v = ...;` named as v<char> is an error, [temp.names] 8; until 2026-11-10 the requires clause was
  // dropped, and until 2026-12-26 a specialization for a char took it).
  if (source && std::all_of(bound.pairs.begin(), bound.pairs.end(), [&](const Subst::Pair& q)
                            { return q.type && q.type->isKnown() && !types.isDependent(q.type) && !mentionsUnknown(q.type); }))
    if (std::optional<bool> holds = variableConstraintsHold(v, *withClasses()); !holds || !*holds)
    {
      if (unsatisfied)
      {
        std::string given;
        for (const Subst::Pair& q : bound.pairs)
          given += (given.empty() ? "" : ", ") + std::string(symbols.name(static_cast<TemplateParamDecl*>(q.param)->name)) + " = " + types.toString(q.type, &symbols);
        *unsatisfied = "the constraints of " + debugName(v->name.last().symbol) + (holds ? " are not satisfied" : " cannot be evaluated") + " for " + given;
      }
      if (undecided)
        *undecided = !holds;
      return nullptr;
    }
  if (source)
    out = source == v ? bound : specialised;
  if (source && primaryArgs)
    *primaryArgs = std::move(bound);
  return source;
}

auto GlobalScope::Impl::variableInstanceSource(VariableDecl* v, const Subst& bound, const Subst* enclosing, Subst& out) -> VariableDecl*
{
  if (v->templateParams.empty() || bound.pairs.size() != v->templateParams.size())
    return nullptr;
  for (const Subst::Pair& q : bound.pairs)
    if (!q.type || !q.type->isKnown() || types.isDependent(q.type))
      return nullptr;
  Subst specialised;
  std::vector<Decl*> tied;
  VariableDecl* source = variableSpecialization(v, flatArguments(bound), enclosing, specialised, tied);
  if (source)
    out = source == v ? bound : specialised;
  return source;
}

auto GlobalScope::Impl::variableTemplateValue(VariableDecl* v, const NamePart& part, const TypeContext& ctx, int depth, const Subst* enclosing)
  -> std::optional<ConstValue>
{
  Subst sourceSubst;
  std::string unsatisfied;
  VariableDecl* source = variableTemplateSource(v, part, ctx, depth, false, sourceSubst, &unsatisfied, nullptr, enclosing);
  if (!source)
  {
    if (constWhy().empty())
      constWhy() = std::move(unsatisfied);
    return std::nullopt;
  }
  // A member variable template of a class template (`template<usize E> static constexpr usize val = E + K;` in Wrapper<K>):
  // the instance's arguments for the parameters of the classes around it, beside its own, so that they are part of the
  // value's key too. Until 2026-11-30 K was unbound and `Wrapper<1>::val<2>` no constant (Unreal's TVariant Visit, whose
  // table of invokers is `{ WrapperType::FuncPtr<EncodedIndices>... }` of TWrapper<InvokeFn, VariantIndices...>).
  if (enclosing)
    for (Decl* p = source->parent; p; p = p->parent)
      for (Decl* tp : p->templateParams)
        if (const Ty* a = enclosing->find(tp); a && !sourceSubst.find(tp))
          sourceSubst.pairs.push_back({tp, a});
  return variableInstanceValue(source, std::move(sourceSubst));
}

auto GlobalScope::Impl::variableInstanceValue(VariableDecl* source, Subst sourceSubst, bool initial) -> std::optional<ConstValue>
{
  // One that is neither constexpr nor const is no constant, nor a volatile one, nor the mutable members of an object, as those of
  // a variable that is no template are none (constValueOfDecl). Until 2026-12-29 the value it starts with was one, silently:
  // `static_assert(counter<i32> == 3)` held, whatever the program wrote there.
  if (!initial)
  {
    const Type* written = source->type;
    while (written && written->kind == NodeKind::ConstType && !static_cast<const ConstType*>(written)->isVolatile)
      written = static_cast<const ConstType*>(written)->inner;
    const bool plain = !written || written->kind == NodeKind::BuiltinType || written->kind == NodeKind::AutoType;
    const Ty* t = nullptr;
    if (!plain || !(source->flags & DF_Constexpr)) // (a trait's `constexpr bool`: nothing to look up)
    {
      LocalStack own(source);
      pushEnclosingTemplateParams(source, own);
      t = source->type ? writtenType(source, own, contextOf(source, own, &sourceSubst), 1) : nullptr;
      const Ty* object = t && t->isReference() ? t->inner : t;
      if (object && isVolatileObject(object))
        return refuseChangeable("read", object), std::nullopt;
      if (!(source->flags & DF_Constexpr) && !(object && object->isConst))
        return std::nullopt;
    }
    return asRead(variableInstanceValue(source, std::move(sourceSubst), true), t && t->isReference(), 0);
  }
  // (one without an initializer: a class object default-initialized at namespace scope, below)
  if (!source->init && (!source->type || (source->parent && source->parent->kind == NodeKind::ClassDecl) || (source->flags & (DF_Extern | DF_ExternC))))
    return std::nullopt;
  // The value for these arguments is computed once (variableTemplateValues), as if asked from the top: its own level
  // (CachedEvaluation) and its own signature nesting, whoever asks it from how deep. Until 2026-11-30 each asking computed
  // it again, and a recursion through it ran on to the signature nesting's bound, its answer alternating with that
  // bound's parity: Unreal's TModels_V<CInsertable<FArchive&>, T>, asked by the operator<< candidates of each insertion it
  // checks, took Core's code generation from 2.5 minutes to more than 7.
  std::vector<const void*> key{source};
  const bool exact = exactLayoutOnly;
  bool keep = !(exact && constHooks()); // (a static_assert's: its own, as memberConstant's)
  for (const Subst::Pair& p : sourceSubst.pairs)
  {
    keep = keep && p.type && !types.isDependent(p.type);
    key.push_back(p.param);
    key.push_back(p.type);
  }
  if (exact)
    key.push_back(&inStaticAssert);
  // (the code generator's hook told each value it takes: ConstHooks::variable; one that is kept goes into a cached answer's collection
  // around it too, USE_TakenValue)
  auto told = [&](const ConstValue& value, bool isKept)
  {
    if (isKept && usesCollector && recordingDependencies && !exact)
      collectTaken(variableTemplateValues.taken(key));
    if (const ConstHooks* h = constHooks(); h && h->variable && keep)
    {
      std::vector<std::pair<Decl*, const Ty*>> args;
      for (const Subst::Pair& p : sourceSubst.pairs)
        args.push_back({p.param, p.type});
      h->variable(source, args, value);
      ++variablesTold; // (keptCalls)
    }
  };
  if (keep)
    if (const MemberConstant* hit = variableTemplateValues.find(key))
    {
      replayUses(hit->uses);
      if (!cachedNestingFits(hit->needed))
        return std::nullopt;
      told(hit->value, true);
      return hit->value;
    }
  // (in progress whether for a static_assert or not)
  auto arguments = [](const std::vector<const void*>& k)
  { return Span<const void* const>{k.data(), uint32_t(k.size() - (k.back() == &inStaticAssert ? 1 : 0))}; };
  for (const ValueInProgress& p : valuesInProgress)
    if (Span<const void* const> a = arguments(*p.key), b = arguments(key); std::equal(a.begin(), a.end(), b.begin(), b.end()))
    {
      cutCycle(p.level);
      ++valueCycles;
      return std::nullopt;
    }
  if (!stackRoomLeft()) // (its expressions' depth starts afresh)
    return evaluationTrip("an evaluation nested deeper than the compiler's stack"), std::nullopt;
  LayoutOfItsOwn layout;
  CollectUses collected;
  CachedEvaluation evaluation;
  if (!evaluation.ok)
    return std::nullopt;
  readInitializer(source); // (whose walk may decide it anew where nothing that this reads says so: `sizeof(T) == sizeof(made())`)
  struct InProgress
  {
    explicit InProgress(const std::vector<const void*>* key) { valuesInProgress.push_back({key, cachedLevels}); }
    ~InProgress() { valuesInProgress.pop_back(); }
    InProgress(const InProgress&) = delete;
    InProgress& operator=(const InProgress&) = delete;

    SignaturesOfItsOwn signatures;
  } inProgress(&key);
  Restore requiredRestore(constRequired);
  constRequired = constRequired || (source->flags & DF_Constexpr) != 0;
  LocalStack sourceOwn(source);
  pushEnclosingTemplateParams(source, sourceOwn);
  TypeContext vctx = contextOf(source, sourceOwn, &sourceSubst);
  vctx.variableTemplate = source;
  const Ty* declared = source->type ? writtenType(source, sourceOwn, vctx, 1) : nullptr;
  // A class object's: as a variable's initializer makes it, its braces given to the class (`template<i32 N> constexpr
  // Point diagonal{N, N * 2};`), and without an initializer zero- and default-initialized as a const object of static
  // storage is (Unreal's `template <uint32 Index> inline constexpr TGetElementByIndex<Index> GetElementByIndex;`). Until
  // 2026-12-01 neither was a constant: `diagonal<4>.x` in a static assertion was "a condition the compiler cannot evaluate
  // yet", and code generation refused the object. An array's elements the same (`template<typename T> constexpr i32
  // sizes[2] = {i32(sizeof(T)), 8};`), from braces or a string, until 2026-12-22 no constant.
  const Ty* object = declared && !declared->isReference() ? types.unqualified(declared) : nullptr;
  if (object && object->kind != TyKind::Class && object->kind != TyKind::Array)
    object = nullptr;
  // A lambda in the initializer is a type of each instance's own, which a copy typed under the arguments has, as a class
  // template's static member's (constInitializerOf). Until 2026-12-22 it was the template's own for all of them: the pointer
  // to its function in `template<typename T> constexpr Handler handler{[](i32 v) -> i32 { return v + i32(sizeof(T)); }};`
  // was one instance's for every T, silently. (Any other's stays the declaration's: the copy's reads are an instance's, which
  // a compile server's edit cannot check again.)
  // An expansion of a function's name needs the copy too (`template<typename... Ts> constexpr Fn table[] = {&Get<Ts>::from...};`):
  // which of several functions each element is, its walk has told by the type of what the element initializes. Until 2026-12-29
  // such a table was no constant.
  bool typed = false;
  forEachNode(source->init, [&](Node* n) {
    Expr* address = nullptr;
    const Expr* pattern = n->kind == NodeKind::UnaryExpr ? expansionPattern(static_cast<UnaryExpr*>(n)) : nullptr;
    const NameExpr* name = pattern && pattern != n ? nameWithin(const_cast<Expr*>(pattern), address) : nullptr;
    typed = typed || n->kind == NodeKind::LambdaExpr || (name && (!name->resolved || name->resolved->kind == NodeKind::FunctionDecl));
  });
  Expr* init = typed ? constInitializerOf(source, &sourceSubst) : source->init;
  if (!conceptOf(source))
    readInstanceInitializer(source, &sourceSubst);
  std::optional<ConstValue> value;
  {
    ConstTemps temps(false); // (its initializer is a full expression of its own, wherever the variable is read)
    if (VariableDecl* concept_ = conceptOf(source))
      value = conceptInstanceValue(concept_, sourceSubst);
    else if (object && !init)
      value = types.isDependent(object) ? std::nullopt : constEmpty(object, true, 1);
    else if (object && (object->kind == TyKind::Array || init->kind == NodeKind::BraceInitExpr))
      value = constAsDeclared(constInitialize(declared, init, vctx, 1), declared);
    else if (init)
      value = constAsDeclared(constInitValue(init, vctx, 1, declared), declared);
    if (value && constHasListArray(temps.list))
      value = constReleaseListArrays(*value, temps.list, 1);
    if (!constEndTemps(temps, 1, value.has_value()))
      value.reset();
  }
  const bool keeps = value && keep && !evaluation.tripped() && !evaluation.cutFromOutside() && !(exact && layoutNeeded);
  if (keeps)
  {
    std::erase_if(collected.uses, [](const CollectedUse& u) { return u.first == USE_TakenValue; }); // (its own stands for those it took)
    variableTemplateValues.keep(key, *value, collected.uses, evaluation.needed());
  }
  if (value)
    told(*value, keeps);
  return value;
}

auto GlobalScope::Impl::variableTemplateType(VariableDecl* v, const NamePart& part, const TypeContext& ctx, std::string* unsatisfied,
                                             const Subst* enclosing) -> const Ty*
{
  Subst sourceSubst;
  VariableDecl* source = variableTemplateSource(v, part, ctx, 0, true, sourceSubst, unsatisfied, nullptr, enclosing ? enclosing : ctx.subst);
  if (!source)
    return nullptr;
  // `Bits<u64>::same<7>`: the arguments of the class its qualifier names, also in a member of Bits<u8>, where until 2026-12-22
  // `sizeof(Bits<u64>::same<7>)` was silently 1. Inside an instance its arguments stay for what the declaration names of its own.
  for (const Subst* around : {enclosing, ctx.subst})
    if (around)
      for (const Subst::Pair& p : around->pairs)
        if (!sourceSubst.find(p.param))
          sourceSubst.pairs.push_back(p);
  const Ty* t = declaredTypeOf(source, &sourceSubst, 0);
  return t && t->isKnown() && !containsAuto(t) ? t : nullptr;
}

auto GlobalScope::Impl::conceptOf(Decl* d) -> VariableDecl*
{
  auto* v = d && d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d) : nullptr;
  return v && !v->type && v->init && !v->templateParams.empty() ? v : nullptr;
}

auto GlobalScope::Impl::conceptGiven(VariableDecl* concept_, const QualifiedName& name, uint32_t token, Decl* code, const TypeContext& ctx, int depth,
                                     std::vector<const Ty*>& given) -> bool
{
  NamedType named{};
  named.kind = NodeKind::NamedType;
  named.token = token;
  named.name = name;
  const Span<Node*>& written = name.last().templateArgs;
  const bool known = code && ctx.subst && argumentsKnown(code, *ctx.subst);
  const size_t n = concept_->templateParams.size();
  for (size_t i = 0; i < written.size(); ++i)
  {
    Formed forms = Formed::Yes;
    if (known && !namesRefused(written[i], *ctx.subst))
      argumentTaken(&named, name.parts.size() - 1, i, code, nullptr, ctx, depth, nullptr, forms);
    const bool refused = known && (forms == Formed::No || namesRefused(written[i], *ctx.subst) || refusedUnder(written[i], ctx));
    const bool expansion = written[i] && written[i]->kind == NodeKind::PackType;
    Decl* const asked = concept_->templateParams[std::min(given.size(), n - 1)];
    const EarlierArguments earlier = EarlierArguments::of(concept_->templateParams, Span<const Ty* const>{given.data(), uint32_t(given.size())});
    const Ty* a = refused && !expansion ? types.refused() : templateArgument(written[i], asked, ctx, depth, earlier.get());
    if (!expansion)
    {
      if (known && !argumentKindFits(a, static_cast<TemplateParamDecl*>(asked)))
        a = types.refused(); // (`IsNumber<typename T::Own>` for a T whose Own is a constant)
      if (undecidedArgument(a))
        return false;
      given.push_back(a);
      continue;
    }
    // `Args&&...`: its elements, those that are known where another one does not form.
    if (!a || a->kind != TyKind::Pack)
      return false;
    const bool untold = std::any_of(a->args.begin(), a->args.end(), [&](const Ty* e) { return undecidedArgument(e); });
    if (untold && !refused)
      return false;
    for (const Ty* e : a->args)
      given.push_back(refused && (!untold || undecidedArgument(e)) ? types.refused() : e);
  }
  return true;
}

auto GlobalScope::Impl::conceptValue(VariableDecl* concept_, const QualifiedName& name, uint32_t token, Decl* code, const TypeContext& ctx, int depth)
  -> std::optional<bool>
{
  if (!concept_ || depth > 16 || concept_->templateParams.empty())
    return std::nullopt;
  // The written arguments, an expansion (`Args&&...`) giving its elements; a trailing pack
  // parameter takes the rest (`has_load<T, Input, Args&&...>` with Args empty: none).
  std::vector<const Ty*> given;
  if (!conceptGiven(concept_, name, token, code, ctx, depth + 1, given))
    return std::nullopt;
  // Code generation, and in a compile server a cached answer's computation, takes it as a variable template's value for these arguments:
  // kept, so that a server's build can look it up again, and told to the code generator's hook (ConstHooks::variable). Until 2026-12-23
  // no one knew which code held it, and code that names a concept alone kept the value it had, SILENT: `bool b = Hides<Item>;` was still
  // false after an edit had given Item the function that Hides asks for (spec kpp/server_concept_s_value_in_plain_code_follows_an_edit).
  // (Not while it is being computed: a concept that asks for itself does not hold, requirementsHold.)
  const ConstHooks* h = constHooks();
  if (((h && h->variable) || (usesCollector && recordingDependencies)) &&
      std::none_of(given.begin(), given.end(), [](const Ty* a) { return a->isRefused(); }) &&
      std::none_of(valuesInProgress.begin(), valuesInProgress.end(), [&](const ValueInProgress& p) { return p.key->front() == concept_; }))
    if (std::optional<Subst> s = conceptArguments(concept_, given, depth))
    {
      std::optional<ConstValue> value = variableInstanceValue(concept_, std::move(*s));
      return value ? std::optional<bool>(value->i != 0) : std::nullopt;
    }
  return conceptHolds(concept_, given, depth);
}

auto GlobalScope::Impl::conceptInstanceValue(VariableDecl* concept_, const Subst& s) -> std::optional<ConstValue>
{
  std::vector<const Ty*> given;
  for (Decl* p : concept_->templateParams)
  {
    const Ty* a = s.find(p);
    if (!a)
      return std::nullopt;
    if (static_cast<TemplateParamDecl*>(p)->isPack && a->kind == TyKind::Pack)
      given.insert(given.end(), a->args.begin(), a->args.end());
    else
      given.push_back(a);
  }
  std::optional<bool> holds = conceptHolds(concept_, given, 1);
  return holds ? std::optional<ConstValue>(ConstValue::integer(*holds, types.boolType())) : std::nullopt;
}

auto GlobalScope::Impl::conceptHolds(VariableDecl* concept_, const std::vector<const Ty*>& given, int depth) -> std::optional<bool>
{
  if (!concept_ || !concept_->init || depth > 16 || concept_->templateParams.empty())
    return std::nullopt;
  const std::optional<Subst> cs = conceptArguments(concept_, given, depth);
  if (!cs)
    return std::nullopt;
  readInitializer(concept_); // (as variableInstanceValue: a constraint asks it here)
  return constraintValue(concept_->init, concept_, *cs, depth + 1);
}

auto GlobalScope::Impl::conceptArguments(VariableDecl* concept_, const std::vector<const Ty*>& given, int depth) -> std::optional<Subst>
{
  size_t n = concept_->templateParams.size();
  Subst cs;
  for (size_t i = 0; i < n; ++i)
  {
    auto* param = static_cast<TemplateParamDecl*>(concept_->templateParams[i]);
    if (param->isPack && i + 1 == n)
    {
      std::vector<const Ty*> rest(given.begin() + std::min(i, given.size()), given.end());
      cs.pairs.push_back({param, types.pack(Span<const Ty*>{rest.data(), uint32_t(rest.size())})});
      break;
    }
    if (i >= given.size())
    {
      // `SameAsU<int>` of `template<class T, class U = int> concept SameAsU`: the default, under the arguments before it
      // (until 2026-11-10 not read: such a concept-id was "a static assertion whose condition the compiler cannot evaluate
      // yet", a value "not a constant yet").
      if (!param->defaultArg)
        return std::nullopt;
      LocalStack own(concept_);
      for (const Subst::Pair& p : cs.pairs)
        own.push(static_cast<TemplateParamDecl*>(p.param)->name, p.param);
      TypeContext dctx = contextOf(concept_, own, &cs);
      const bool known = std::none_of(cs.pairs.begin(), cs.pairs.end(), [&](const Subst::Pair& p) { return undecidedArgument(p.type); });
      const bool refused = known && (namesRefused(param->defaultArg, cs) || !formsUnder(param->defaultArg, concept_, dctx, depth + 1));
      const Ty* t = refused ? types.refused() : templateArgument(param->defaultArg, param, dctx, depth + 1);
      if (undecidedArgument(t))
        return std::nullopt;
      cs.pairs.push_back({param, t});
      continue;
    }
    cs.pairs.push_back({param, given[i]});
  }
  if (given.size() > n && !static_cast<TemplateParamDecl*>(concept_->templateParams[n - 1])->isPack)
    return std::nullopt;
  return cs;
}

auto GlobalScope::Impl::requirementForms(Node* written, const TypeContext& ctx) -> Formed
{
  if (!isTypeNode(written))
    return expressionTypesForm(written, nullptr, nullptr, ctx, 1, nullptr);
  const uint8_t writes = typeWrites(written, {}, ctx.scope, ctx.locals, 0);
  return (writes & WRITES_Judged) || mayNotForm(writes, ctx.subst) ? writtenForms(written, nullptr, nullptr, ctx, 1) : Formed::Yes;
}

auto GlobalScope::Impl::requirementsHold(RequiresExpr* r, Decl* owner, const Subst& s, const TypeContext* around) -> std::optional<bool>
{
  // Not for arguments that are not known: the requirements would be probed on unknown types,
  // and `requires (const T::value_type& v) { toPtree(v); }` would ask the same of toPtree again.
  for (const Subst::Pair& q : s.pairs)
    if (mentionsUnknown(q.type) && undecidedArgument(q.type))
      return std::nullopt;
  // A constraint whose satisfaction depends on itself (ill-formed in C++), or a chain of
  // probes too deep to follow: not satisfied. Either answer is the way in this asker came: a cached computation inside the
  // one cut through (the chain's first, for its depth) keeps nothing it computed (cycleCutAt).
  struct InProgress { RequiresExpr* r; std::vector<Subst::Pair> pairs; int level; };
  static thread_local std::vector<InProgress> inProgress;
  for (const InProgress& p : inProgress)
    if (p.r == r && std::equal(p.pairs.begin(), p.pairs.end(), s.pairs.begin(), s.pairs.end()))
    {
      cutCycle(p.level);
      return false;
    }
  if (inProgress.size() >= 16)
  {
    cycleCutAt = std::min(cycleCutAt, inProgress.front().level);
    return false;
  }
  inProgress.push_back({r, std::vector<Subst::Pair>(s.pairs.begin(), s.pairs.end()), cachedLevels});
  struct Pop { ~Pop() { inProgress.pop_back(); } } pop;
  ParsedFile* file = owner->file;
  if (!file || !file->tokens)
    return std::nullopt;
  OrdinaryLayout ordinary;
  ResolveStats scratch;
  // (its locals: a function's own parameters too, which its requires clause names, `requires requires { range.size(); }` of
  // `f(R&& range)`, as constraintValue has them for its other atomic constraints. Until 2026-12-15 the probe did not know them,
  // and such a requirement did not hold: a call took another overload of the function, silently, or none, Blender's
  // threading::parallel_for_each: "its constraints are not satisfied")
  Walker probe(*this, scratch, around ? localsOf(*around) : constraintLocals(owner, true), *file->tokens, file->text);
  probe.file = file;
  probe.scope = around ? around->scope : lexicalScopeOf(owner);
  probe.activeSubst = &s;
  probe.probing = true;
  probe.unevaluated = true;
  probe.asksAccess = true;
  probe.probedBody = owner->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(owner) : nullptr;
  for (Decl* p : r->params)
    probe.locals.push(static_cast<ParamDecl*>(p)->name, p);
  // Each requirement probed on a copy of its own (the template's nodes, which other probes share,
  // keep nothing of these arguments), its names' access checked where owner is: a concept's
  // requirements name no private member, a constrained member's those its class may.
  FunctionDecl* fn = owner->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(owner) : functionAround(owner);
  std::vector<Scope*> context;
  accessContext(owner, context);
  InstanceCopier copier(instanceArena());
  bool dependent = false;
  bool undecided = false; // (a `{ e } noexcept` whose e canThrow does not decide yet, a constant the compiler cannot evaluate)
  // What a type gives a template or an array (`typename Helper<Data (*)(), &T::info>`, `typename Size<sizeof(T::field)>`),
  // or an alias template's type there: until 2026-12-22 one that does not form left the class an unknown argument, and the
  // requirement held, silently. (The access of the names written here is checked below.)
  TypeContext written{probe.scope, &probe.locals, &s, file->tokens, file->text};
  const Ty* self = selfUnder(written);
  // (a member function's requires clause has its object: until 2026-12-27 `requires requires { this.v; }` held for none, silently)
  if (around || owner->kind == NodeKind::FunctionDecl)
    probe.thisType = around ? around->thisType : thisIn(written);
  written.thisType = probe.thisType;
  auto forms = [&](Node* n) {
    const Formed formed = requirementForms(n, written);
    undecided = undecided || formed == Formed::Undecided;
    return formed != Formed::No;
  };
  auto typeHolds = [&](Type* t, bool ofParameter)
  {
    Type* copy = copier.typeAlone(t);
    indexCopy(copier, copy, probe.scope, &s);
    const uint32_t errorsBefore = probe.probeErrors;
    {
      const Restore declared(probe.declaredTypes);
      probe.declaredTypes += ofParameter;
      probe.walkType(copy); // (its names resolved, for their access)
    }
    const Ty* ty = probe.requiredType(copy, errorsBefore);
    if (!ty || mentionsRefused(ty))
      return false;
    undecided = undecided || mentionsUnknown(ty); // (a part of it that nothing tells: never taken for one that is there)
    if (types.isDependent(ty))
      return dependent = true;
    return namesOnlyAccessible(copy, fn, context, self, probe.namingClasses, owner) && forms(t);
  };
  for (Decl* p : r->params) // (`requires(InfoOf<T>* p) { p; }`, `requires(typename T::Own o) { ... }`)
    if (auto* pd = static_cast<ParamDecl*>(p); pd->type)
      if (PackType expansion = expansionOf(pd->type, pd->token); !typeHolds(pd->isPack ? static_cast<Type*>(&expansion) : pd->type, true))
        return false;
  for (Type* t : r->typeRequirements)
    if (!typeHolds(t, false))
      return false;
  std::vector<const Ty*> resultTypes;
  for (size_t i = 0; i < r->requirements.size(); ++i)
  {
    Expr* copy = copier.expression(r->requirements[i]);
    indexCopy(copier, copy, probe.scope, &s);
    uint32_t errorsBefore = probe.probeErrors; // (an error C++ makes ill-formed: the requirement not met)
    const Ty* ty = probe.walkExpr(copy);
    probe.checkFunctionNamesBound(0); // (`{ f(over); }` whose f takes none of the functions over, or anything, `f(...)`)
    probe.checkUnevaluated(copy);     // (`{ taken(t.size()); }` of a t without a size)
    if (!ty || !ty->isKnown() || probe.probeErrors != errorsBefore || probe.namesFunctionsWithoutTarget(copy))
      return false;
    if (types.isDependent(ty))
      dependent = true;
    else if (!namesOnlyAccessible(copy, fn, context, self, probe.namingClasses, owner))
      return false;
    else if (!forms(r->requirements[i]))
      return false;
    else if (i < r->noexceptRequired.size() && r->noexceptRequired[i] && !probe.inGenericTemplate())
    {
      // `{ t.size() } noexcept`: not satisfied when the expression is potentially-throwing ([expr.prim.req.compound] 1.2).
      std::string unsupported;
      bool throws = probe.canThrow(copy, unsupported);
      if (!unsupported.empty())
        undecided = true;
      else if (throws)
        return false;
    }
    resultTypes.push_back(argumentType(copy, ty, types));
  }
  if (dependent)
    return std::nullopt;
  std::optional<bool> extra = requirementsExtraHold(r, resultTypes, owner, s, written);
  return undecided && (!extra || *extra) ? std::nullopt : extra;
}

auto GlobalScope::Impl::requirementsMet(RequiresExpr* r, const TypeContext& ctx) -> std::optional<bool>
{
  // Until 2026-12-22 the node's answer was `false` where no walk had typed it, and the last instance's or the template's own
  // walk's where one had: `template<typename T, bool B = requires(T t) { t.f(); }>`, `Flag<requires(T t) { t.f(); }>`, a
  // member's `T table[requires(T t) { t.f(); } ? 2 : 5]` and a noexcept-specifier's had B false for every T, silently.
  if (r->value >= 0)
    return r->value != 0;
  LocalStack locals = localsOf(ctx);
  if (ctx.subst)
    for (const Subst::Pair& p : ctx.subst->pairs)
    {
      if (!p.type || mentionsUnknown(p.type))
        return std::nullopt;
      // (the code generator's contexts know the arguments, not the parameters' names)
      if (p.param && p.param->kind == NodeKind::TemplateParamDecl && (!ctx.locals || !ctx.locals->find(static_cast<TemplateParamDecl*>(p.param)->name)))
        locals.push(static_cast<TemplateParamDecl*>(p.param)->name, p.param);
    }
  // A type that such a context does not know (an alias of the function's) says nothing about the requirements that name it.
  bool known = true;
  if (!ctx.locals)
    forEachPatternName(r, [&](Node* n) {
      if (n->kind != NodeKind::NamedType)
        return;
      const QualifiedName& name = static_cast<NamedType*>(n)->name;
      if (name.parts.empty() || name.typeQualifier || name.global || isTypeTraitName(name.parts[0].symbol))
        return;
      Lookup l = lookupUnqualified(name.parts[0].symbol, ctx.scope, &locals, 0);
      known = known && (l.decl || l.found != Found::No);
    });
  if (!known)
    return std::nullopt;
  TypeContext own = ctx;
  own.locals = &locals;
  Expr* typed = nullptr;
  typeOfSignatureExpression(r, own, &typed);
  const int8_t value = typed && typed->kind == NodeKind::RequiresExpr ? static_cast<RequiresExpr*>(typed)->value : int8_t(-1);
  return value < 0 ? std::nullopt : std::optional<bool>(value != 0);
}

auto GlobalScope::Impl::resultConstraintHolds(Type* constraint, const Ty* type, Decl* owner, const Subst& s, const TypeContext& around)
  -> std::optional<bool>
{
  if (!constraint || constraint->kind != NodeKind::NamedType || !type || !type->isKnown() || types.isDependent(type))
    return std::nullopt;
  TypeContext ctx = around;
  ctx.subst = &s;
  const QualifiedName& name = static_cast<NamedType*>(constraint)->name;
  VariableDecl* concept_ = conceptOf(throughNamespaceUsing(lookupQualified(name, ctx.scope, ctx.locals, 1, &s), 1).decl);
  if (!concept_ || concept_->templateParams.empty())
    return false;
  std::vector<const Ty*> given{type};
  if (!conceptGiven(concept_, name, constraint->token, owner, ctx, 1, given))
    return std::nullopt;
  // The arguments are put in the constraint first ([expr.prim.req.compound] 1): `{ t } -> Same<Small<N>>` of a `template<u8 N>`
  // for an N of 300 is not met, whatever Same asks.
  if (std::any_of(given.begin() + 1, given.end(), [](const Ty* a) { return a->isRefused(); }))
    return false;
  return conceptHolds(concept_, given, 1);
}

auto GlobalScope::Impl::requirementsExtraHold(RequiresExpr* r, const std::vector<const Ty*>& resultTypes, Decl* owner, const Subst& s,
                                              const TypeContext& around) -> std::optional<bool>
{
  bool unknownYet = false;
  for (size_t i = 0; i < r->resultConstraints.size(); ++i)
  {
    if (!r->resultConstraints[i])
      continue;
    std::optional<bool> v = resultConstraintHolds(r->resultConstraints[i], i < resultTypes.size() ? resultTypes[i] : nullptr, owner, s, around);
    if (v && !*v)
      return false;
    unknownYet = unknownYet || !v;
  }
  for (Expr* e : r->nested)
  {
    std::optional<bool> v = constraintValue(e, owner, s, 1, &around);
    if (v && !*v)
      return false;
    unknownYet = unknownYet || !v;
  }
  return unknownYet ? std::nullopt : std::optional<bool>(true);
}

auto GlobalScope::Impl::signatureNesting() -> SignatureNesting&
{
  static thread_local SignatureNesting nesting;
  return nesting;
}

auto GlobalScope::Impl::typeOfSignatureExpression(Expr* e, const TypeContext& ctx, Expr** typed, const Ty* objectType, bool substituting,
                                                  NamingClasses* through, OperandOf operandOf) -> const Ty*
{
  Node* copy = nullptr;
  bool refused = false;
  const Ty* t = walkInSignature(e, ctx, copy, objectType, substituting, through, operandOf, refused);
  if (typed && copy)
    *typed = static_cast<Expr*>(copy);
  return refused ? types.unknown() : t;
}

auto GlobalScope::Impl::walkInSignature(Node* written, const TypeContext& ctx, Node*& copy, const Ty* objectType, bool substituting,
                                        NamingClasses* through, OperandOf operandOf, bool& refused, std::string* words, const Ty* initializes) -> const Ty*
{
  const bool ofDecltype = operandOf == OperandOf::Decltype;
  Expr* const e = isTypeNode(written) ? nullptr : static_cast<Expr*>(written);
  SignatureNesting& nesting = signatureNesting();
  FunctionDecl* f = ctx.function;
  const std::vector<Token>* tokens = f && f->file ? f->file->tokens : ctx.tokens ? ctx.tokens : fallbackTokens; // an alias template's: its own
  std::string_view text = f && f->file ? f->file->text : ctx.tokens ? ctx.text : fallbackText;
  if (!tokens)
    return nullptr;
  if (nesting.depth > 8)
  {
    cycleCutAt = std::min(cycleCutAt, nesting.baseLevel);
    return nullptr;
  }
  OrdinaryLayout ordinary;
  if (nesting.depth++ == 0)
    nesting.baseLevel = cachedLevels;
  InstanceCopier copier(instanceArena());
  Expr* const typed = e ? copier.expression(e) : nullptr;
  copy = e ? static_cast<Node*>(typed) : copier.typeAlone(static_cast<Type*>(written));
  indexCopy(copier, copy, ctx.scope, ctx.subst); // (the classes its lambdas declare)
  if (copier.holdsLambda)
    noteSignatureLambdas(written, copy);
  ResolveStats scratch;
  Walker probe(*this, scratch, localsOf(ctx), *tokens, text);
  // (in a substitution the file of a class's or an alias template's own code too, without which some of the walk's checks,
  // each of which makes the expression not well formed there, look at nothing; without arguments, as a specialization's
  // pattern is typed, its errors would be the program's: "'T' is not declared")
  const ParsedFile* around = substituting && (ctx.subst || initializes) && ctx.locals ? ctx.locals->writtenIn : nullptr;
  probe.file = f ? f->file : around && around->tokens == tokens ? around : nullptr;
  probe.classCode = !f;
  probe.scope = ctx.scope;
  probe.activeSubst = ctx.subst;
  probe.substituting = substituting;
  probe.asksAccess = through != nullptr;
  probe.usedError = words;
  probe.unmade = ofDecltype ? Walker::madeLast(typed) : nullptr;
  probe.unevaluated = ofDecltype || operandOf == OperandOf::Sizeof;
  probe.expandable = SIZE_MAX; // (whether the pack that e names stands in an expansion's pattern, the walk of what e is written in says)
  probe.apart = true;
  // `noexcept(noexcept(this.v = x))` in a member, `using Container = decltype(this.tasks);` in a class: its object, the
  // instance's under an instance's arguments. (Until 2026-12-22 only there: such an alias of a class that is no template had
  // no type outside its class, `Component::Container::Iterator Component::first() const {...}` "matches no declaration". Until
  // 2026-12-27 never const: `auto first() const -> decltype(this.at(1))` had the type of the `at` that is not const, silently,
  // and so had `sizeof(T::at(1))` in the body of a const function of a class derived from T.)
  probe.thisType = objectType ? types.pointer(objectType) : thisIn(ctx);
  if (ctx.elementPacks && !ctx.elementPacks->empty())
  {
    // One element of a pack expansion's pattern: the packs' mentions name it, ctx.subst binding them whole. The pattern
    // is e itself, so an expansion inside it takes its packs whole, as the code generator's typing of the element does
    // (`sumAll(sumAll(args, args...)...)`: the inner `args...` was that one element, sumAll(int, int) for the int
    // element, whose result the evaluator took for an int: 10 at compile time where run time gives 10.5, until 2026-11-16).
    probe.elementPacks = ctx.elementPacks;
    probe.elementIndex = ctx.elementIndex;
    probe.retypingElements = true;
    if (ctx.trail)
      probe.expansionTrail = *ctx.trail;
    probe.expansionTrail.push_back(ctx.elementIndex); // (a lambda in it: that element's closure)
  }
  if (f)
    for (Decl* p : f->params)
      probe.locals.push(static_cast<ParamDecl*>(p)->name, p);
  // Without arguments a template's code is typed as the template's own walk types it, which has the parameters of the classes
  // around it in scope too. (Until 2026-12-22 as plain code where the context held none of them: a call whose choice is the
  // arguments' was an error, "ambiguous", or the first function's.)
  if (!ctx.subst)
    for (const Decl* d = probe.locals.code; d; d = d->parent)
      for (Decl* p : d->templateParams)
        probe.locals.push(LocalStack::parameterInScope, p);
  // The parameters and locals of a function that e names, as the walk bound them, where the context does not hold them (a
  // type in a function's body typed anew under an instance's arguments where the code generator or the evaluator asks,
  // whose context has the body's aliases, not its variables): found first, as where e is written. (One the context holds,
  // the same declaration or an instance's copy of it, stays the context's, but where the walk of that one left its type open
  // and that of e's own copy tells it: `auto n = pick(v);` of a generic lambda `[](auto v) { ... }`, whose body each call's
  // arguments have a copy of.) Until 2026-12-01 looked up past them, so
  // `decltype(proj(std::declval<const T&>()))` of a parameter proj was no type, or a global proj's, silently.
  struct Named
  {
    uint32_t symbol;
    Decl* decl;
    uint32_t copiedBy; // (QualifiedName's)
  };
  std::vector<Named> named;
  std::vector<const Node*> own; // (what a lambda in e declares, whose copy has its own: the first `v` of `[](auto v) { return v; }(v)`)
  std::vector<uint32_t> lambdas; // (those lambdas, by their tokens)
  const auto told = [&](const Decl* d)
  {
    const auto known = [&](const Ty* t) { return t && t->isKnown() && !types.isDependent(t) && !containsAuto(t); };
    return d->kind != NodeKind::VariableDecl || known(d->cachedType.load(std::memory_order_acquire)) ||
           (static_cast<const VariableDecl*>(d)->init && known(static_cast<const VariableDecl*>(d)->init->ty));
  };
  forEachNode(written, [&](Node* n) {
    if (n->kind == NodeKind::ParamDecl || n->kind == NodeKind::VariableDecl)
      own.push_back(n);
    if (n->kind == NodeKind::LambdaExpr)
      lambdas.push_back(n->token);
    const bool operand = n->kind == NodeKind::NamedType && static_cast<NamedType*>(n)->sizeofOperand; // (`sizeof(proj)`, read as a type)
    if (n->kind != NodeKind::NameExpr && !operand)
      return;
    const QualifiedName& name = operand ? static_cast<NamedType*>(n)->name : static_cast<NameExpr*>(n)->name;
    Decl* r = operand ? static_cast<NamedType*>(n)->resolved : static_cast<NameExpr*>(n)->resolved;
    if (!r || name.parts.size() != 1 || name.typeQualifier)
      return;
    bool local = r->kind == NodeKind::VariableDecl && !(r->flags & DF_Typedef) && r->parent && r->parent->kind == NodeKind::FunctionDecl;
    if (r->kind == NodeKind::ParamDecl || local)
      named.push_back({name.parts[0].symbol, r, name.copiedBy});
  });
  for (const auto& [symbol, d, copiedBy] : named)
  {
    if (std::find(own.begin(), own.end(), d) != own.end())
      continue;
    const LocalStack::Item* held = probe.locals.innermost(symbol);
    if (!held || (held->decl != d && (held->decl->token != d->token || held->decl->file != d->file || (told(d) && !told(held->decl)))))
    {
      probe.locals.push(symbol, d);
      held = &probe.locals.items.back();
    }
    // (an `auto` variable's type is the one that the walk of the code gave it: the names around a lambda, namesAround, are
    // those of the body as it is written, which has none, also under the copy that a constant's run binds with its type,
    // constNames; an init-capture may be among them twice, declContextFor's and collectLambdaBodyAliases')
    if (containsAuto(declaredTypeOf(d, ctx.subst, 0)))
      for (LocalStack::Item& item : probe.locals.items)
        if (item.decl == held->decl && item.symbol == symbol && !item.type)
        {
          const Ty* walked = walkedTypeOf(d);
          item.type = walked->isKnown() || !held->type ? walked : held->type;
        }
    // Over it the copy that a lambda around e holds, const where the lambda is not mutable. Until 2026-12-24 the variable
    // alone: in a template `decltype((x))` and `decltype(pick(x))` were another type for the code generator and for a constant
    // than for the walk, silently.
    if (copiedBy == UINT32_MAX || held->copiedBy == copiedBy || std::find(lambdas.begin(), lambdas.end(), copiedBy) != lambdas.end())
      continue;
    if (!probe.pushCopy(size_t(held - probe.locals.items.data()), false, copiedBy))
    {
      probe.locals.push(symbol, d);
      probe.locals.items.back().type = types.unknown();
    }
  }
  const Ty* t = typed ? probe.walkExpr(typed) : nullptr;
  if (!typed)
    probe.walkTemplateArgument(copy);
  else if (substituting && operandOf != OperandOf::None)
    probe.checkUnevaluated(typed, operandOf == OperandOf::Constant);
  if (ofDecltype && typed)
    t = probe.declaredTypeOfName(typed, t);
  // A name of several functions of which nothing in e chooses one, `decltype(f(over))` of an `f(...)`, is no valid expression either.
  // (Where e is the name itself, or a list, the target is the asker's: a template argument's parameter, a constant's type.)
  if (Expr* address = nullptr; substituting && typed && typed->kind != NodeKind::BraceInitExpr && (ofDecltype || !functionNamed(typed, address)))
    probe.checkFunctionNamesBound(0);
  bool narrows = false;
  if (auto* list = initializes && typed && typed->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(typed) : nullptr)
    if ((narrows = probe.braceListRefused(initializes, list)))
    {
      const Subst none{}; // (a default's in a template, which no argument decides, has its words too)
      const Restore given(probe.activeSubst, std::exchange(probe.activeSubst, probe.activeSubst ? probe.activeSubst : &none));
      probe.checkListArgument(list, initializes); // (for its words)
    }
  --nesting.depth;
  if (through)
    *through = std::move(probe.namingClasses);
  // A call or an operator that two functions take equally well, anywhere in it (`decltype(Two::f(x), 1)`): no valid
  // expression, the substitution failed (Walker::reportAmbiguousCall; until 2026-12-14 the call's error, where C++ takes
  // the next overload).
  refused = substituting && (narrows || probe.probeErrors > 0 || (ofDecltype && probe.functionsWithoutTarget(typed)));
  return t;
}

auto GlobalScope::Impl::undeclaredNameIn(Expr* e, Decl* f, const LocalStack& own, int depth) -> std::string
{
  if (!e || depth > 16)
    return {};
  switch (e->kind)
  {
    case NodeKind::ParenExpr: return undeclaredNameIn(static_cast<ParenExpr*>(e)->inner, f, own, depth + 1);
    case NodeKind::UnaryExpr: return undeclaredNameIn(static_cast<UnaryExpr*>(e)->operand, f, own, depth + 1);
    case NodeKind::BinaryExpr:
    {
      std::string l = undeclaredNameIn(static_cast<BinaryExpr*>(e)->lhs, f, own, depth + 1);
      return l.empty() ? undeclaredNameIn(static_cast<BinaryExpr*>(e)->rhs, f, own, depth + 1) : l;
    }
    case NodeKind::NameExpr:
    {
      auto* n = static_cast<NameExpr*>(e);
      if (n->name.empty() || (n->name.parts.size() == 1 && (isBoolTraitName(n->name.parts[0].symbol) || builtinByName(n->name.parts[0].symbol))) ||
          boolTraitPart(n->name, lexicalScopeOf(f), &own, depth + 1))
        return {};
      Lookup l = lookupQualified(n->name, lexicalScopeOf(f), &own, depth + 1);
      if (l.found != Found::No || l.decl)
        return {};
      // A member of a class template's instance that a specialization of it declares (`Holder<F>::Extra` of a partial
      // specialization's, for arrays): declared, and an F whose class has none is a substitution failure, as C++ has it.
      if (n->name.parts.size() > 1 && n->name.parts[n->name.parts.size() - 2].hasTemplateArgs)
      {
        QualifiedName prefix = n->name;
        prefix.parts.count -= 1;
        Lookup q = lookupQualified(prefix, lexicalScopeOf(f), &own, depth + 1);
        if (q.overloads)
          for (const Entry& c : *q.overloads)
            if (Lookup m; c.decl && c.decl->kind == NodeKind::ClassDecl && c.scope &&
                          lookupMember(c.scope, n->name.last().symbol, m, depth + 1) && (m.found != Found::No || m.decl))
              return {};
      }
      std::string name;
      for (const NamePart& part : n->name.parts)
        name += (name.empty() ? "" : "::") + std::string(part.symbol == UINT32_MAX ? "" : symbols.name(part.symbol));
      return name;
    }
    case NodeKind::CallExpr:
    {
      // A function nothing declares given a type (`__is_union(T)`, a clang or MSVC type trait built-in that kpp has no
      // trait of): no lookup at instantiation finds a function that takes a type, so its name is the clause's error, as
      // C++'s "'T' does not refer to a value". (Until 2026-12-07 such a clause was a substitution failure, not satisfied,
      // silently: Unreal's `template<class T> requires (__is_array(T)) auto UEArrayCountHelper(T&)` was no candidate, and
      // an overload without the clause was called where one stood beside it.) A call given values stays a substitution
      // failure where nothing is found for them, as C++'s argument-dependent lookup has it.
      auto* c = static_cast<CallExpr*>(e);
      auto namesType = [&](Expr* a) {
        while (a && a->kind == NodeKind::ParenExpr)
          a = static_cast<ParenExpr*>(a)->inner;
        if (!a || a->kind != NodeKind::NameExpr || static_cast<NameExpr*>(a)->name.empty())
          return false;
        Decl* d = lookupQualified(static_cast<NameExpr*>(a)->name, lexicalScopeOf(f), &own, depth + 1).decl;
        return d && ((d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isType) || d->kind == NodeKind::ClassDecl ||
                     d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)));
      };
      if (c->callee && c->callee->kind == NodeKind::NameExpr && std::any_of(c->args.begin(), c->args.end(), namesType))
        return undeclaredNameIn(c->callee, f, own, depth + 1);
      return {};
    }
    default:
      return {};
  }
}

auto GlobalScope::Impl::typeConstraintOf(const TemplateParamDecl* p, Decl* owner) -> VariableDecl*
{
  return conceptOf(throughUsing(constraintNamed(p, owner), 0)); // (`using lib::Small;` of a namespace: the concept it names)
}

auto GlobalScope::Impl::constraintNamed(const TemplateParamDecl* p, Decl* owner) -> Decl*
{
  NamedType* named = p ? constraintWritten(p) : nullptr;
  if (!named || !owner)
    return nullptr;
  if (named->resolved)
    return named->resolved;
  LocalStack own(owner);
  pushEnclosingTemplateParams(owner, own);
  return lookupQualified(named->name, lexicalScopeOf(owner), &own, 0).decl;
}

auto GlobalScope::Impl::kindTold(const TemplateParamDecl* p) -> bool
{
  if (!p->isType || !p->of || !constraintWritten(p))
    return true;
  const Decl* d = constraintNamed(p, p->of);
  return d && !(d->attributes & ATTR_Draft);
}

auto GlobalScope::Impl::constraintWritten(const TemplateParamDecl* p) -> NamedType*
{
  if (p->isType)
    return p->valueType && p->valueType->kind == NodeKind::NamedType ? static_cast<NamedType*>(p->valueType) : nullptr;
  // `template<C auto V>`: C<decltype(V)>, the immediately-declared constraint for the type deduced for V ([temp.param] 4)
  return p->valueType && p->valueType->kind == NodeKind::AutoType ? static_cast<AutoType*>(p->valueType)->constraint : nullptr;
}

auto GlobalScope::Impl::typeConstraintHolds(TemplateParamDecl* p, Decl* owner, const Subst& s, int depth) -> std::optional<bool>
{
  VariableDecl* concept_ = typeConstraintOf(p, owner);
  if (!concept_)
    return true;
  const Ty* t = s.find(p);
  if (!t || !t->isKnown() || types.isDependent(t) || mentionsUnknown(t))
    return std::nullopt;
  if (!p->isType && !p->isPack)
  {
    if (t->kind != TyKind::Value || !t->inner)
      return std::nullopt;
    t = t->inner; // (the value's type: decltype(V))
  }
  // The arguments written after the concept's name (`SameAs<U> T`: U), under s; the parameter's
  // own argument comes first.
  LocalStack own = constraintLocals(owner, false);
  TypeContext ctx = contextOf(owner, own, &s);
  std::vector<const Ty*> given{t};
  if (!conceptGiven(concept_, constraintWritten(p)->name, constraintWritten(p)->token, owner, ctx, depth + 1, given))
    return std::nullopt;
  // A constrained pack (`template<Small... Ts>`): each element.
  std::vector<const Ty*> elements;
  if (p->isPack && t->kind == TyKind::Pack)
    elements.assign(t->args.begin(), t->args.end());
  else
    elements.push_back(t);
  for (const Ty* e : elements)
  {
    if (!p->isType && p->isPack)
    {
      if (!e || e->kind != TyKind::Value || !e->inner)
        return std::nullopt;
      e = e->inner; // (`template<C auto... Vs>`: each value's type)
    }
    given.front() = e;
    std::optional<bool> v = conceptHolds(concept_, given, depth + 1);
    if (!v || !*v)
      return v;
  }
  return true;
}

auto GlobalScope::Impl::constrainedTemplate(Decl* d) -> bool
{
  if (!d || (d->kind != NodeKind::ClassDecl && d->kind != NodeKind::UsingAliasDecl))
    return false;
  return (d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->requiresClause) ||
         std::any_of(d->templateParams.begin(), d->templateParams.end(), [&](Decl* p) { return typeConstraintOf(static_cast<TemplateParamDecl*>(p), d); });
}

auto GlobalScope::Impl::argumentsNamed(NamedType* t, Decl* def, Span<Decl*> params, const TypeContext& ctx, int depth, Subst& arguments) -> bool
{
  if (def->kind == NodeKind::UsingAliasDecl)
  {
    TemplateUse use = templateUse(t, def, ctx, depth);
    if (use.of != def || use.arguments != TemplateUse::Arguments::Known)
      return false;
    arguments = std::move(use.subst);
    return true;
  }
  const Ty* ty = convertType(t, ctx, depth + 1);
  if (!ty || ty->kind != TyKind::Class || types.isDependent(ty) || mentionsUnknown(ty))
    return false;
  // (a partial or explicit specialization's type names its own: `template<> class S<String>` has none, its arguments the
  // primary's String)
  if (ty->decl == def)
  {
    arguments = substFor(ty);
    return true;
  }
  const std::optional<std::vector<const Ty*>> found = primaryArgumentsOf(ty, def, 0);
  if (!found || found->empty())
    return false;
  arguments = boundTo(params, *found); // (a member template's: the enclosing instance's arguments first, a pack of theirs one argument)
  return true;
}

auto GlobalScope::Impl::nameWithArguments(Decl* def, Span<Decl*> params, const Subst& arguments) -> std::string
{
  std::vector<const Ty*> args;
  for (size_t i = 0; i < params.size(); ++i)
    if (const Ty* a = arguments.find(params[i]); a && a->kind == TyKind::Pack && i + 1 == params.size())
      args.insert(args.end(), a->args.begin(), a->args.end());
    else if (a)
      args.push_back(a);
  if (def->kind == NodeKind::ClassDecl)
    return types.toString(types.classType(def, Span<const Ty*>{args.data(), uint32_t(args.size())}), &symbols);
  std::string named;
  for (const Ty* a : args)
    named += (named.empty() ? "" : ", ") + types.toString(a, &symbols);
  return debugName(def->kind == NodeKind::UsingAliasDecl ? static_cast<UsingAliasDecl*>(def)->name : static_cast<VariableDecl*>(def)->name.last().symbol) +
         "<" + named + ">";
}

auto GlobalScope::Impl::unmetConstraint(NamedType* t, const Lookup& l, const TypeContext& ctx, int depth) -> std::optional<UnmetConstraint>
{
  Span<Decl*> params;
  size_t enclosing = 0;
  Decl* def = t->name.last().hasTemplateArgs ? argumentsTemplate(t, l, ctx.subst, params, enclosing) : nullptr;
  Subst s; // the template's parameters with the arguments that the name gives them
  if (!constrainedTemplate(def) || !argumentsNamed(t, def, params, ctx, depth, s))
    return std::nullopt;
  UnmetConstraint unmet;
  auto unsatisfied = [&](bool evaluated)
  {
    unmet.name = debugName(def->kind == NodeKind::UsingAliasDecl ? static_cast<UsingAliasDecl*>(def)->name : static_cast<ClassDecl*>(def)->name.last().symbol);
    unmet.named = nameWithArguments(def, params, s);
    unmet.evaluated = evaluated;
    return unmet;
  };
  auto undecided = [&](const Ty* a) { return !a || !a->isKnown() || types.isDependent(a) || mentionsUnknown(a); };
  for (Decl* p : def->templateParams)
  {
    auto* tp = static_cast<TemplateParamDecl*>(p);
    unmet.concept_ = typeConstraintOf(tp, def);
    if (!unmet.concept_)
      continue;
    const std::optional<bool> holds = typeConstraintHolds(tp, def, s, depth);
    unmet.given = s.find(tp);
    if (holds ? *holds : undecided(unmet.given))
      continue;
    unmet.param = tp;
    return unsatisfied(holds.has_value());
  }
  // Its requires clause (`template<class T> requires (sizeof(T) <= 4) struct S`), conjoined after the parameters' constraints
  // ([temp.constr.decl] 3).
  Expr* clause = def->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(def)->requiresClause : nullptr;
  if (!clause)
    return std::nullopt;
  const std::optional<bool> holds = constraintValue(clause, def, s);
  if (holds ? *holds : std::any_of(s.pairs.begin(), s.pairs.end(), [&](const Subst::Pair& p) { return undecided(p.type); }))
    return std::nullopt;
  return unsatisfied(holds.has_value());
}

auto GlobalScope::Impl::unmetText(const UnmetConstraint& unmet) -> std::string
{
  if (!unmet.param)
    return unmet.named + ": the requires clause of " + unmet.name + (unmet.evaluated ? " is not satisfied" : " cannot be evaluated");
  const std::string param(unmet.param->name == UINT32_MAX ? std::string_view("its parameter") : symbols.name(unmet.param->name));
  const std::string of = unmet.concept_->name.empty() ? std::string("its concept") : debugName(unmet.concept_->name.last().symbol);
  const std::string given = types.toString(unmet.given, &symbols);
  return unmet.named + (unmet.evaluated ? ": " + param + " = " + given + " does not satisfy " + of
                                        : ": the constraint " + of + " on " + param + " cannot be evaluated for " + given);
}

auto GlobalScope::Impl::constrained(const FunctionDecl* f) -> bool
{
  if (f->requiresClause)
    return true;
  for (Decl* tp : f->templateParams)
    if (typeConstraintOf(static_cast<TemplateParamDecl*>(tp), const_cast<FunctionDecl*>(f)))
      return true;
  return false;
}

auto GlobalScope::Impl::nonPositiveArrayBound(FunctionDecl* f, const Subst& deduced, bool resultAlone) -> std::optional<int64_t>
{
  std::vector<Node*> written{f->returnType, resultAlone ? nullptr : f->trailingReturn};
  if (!resultAlone)
    for (Decl* p : f->params)
      written.push_back(p && p->kind == NodeKind::ParamDecl ? static_cast<ParamDecl*>(p)->type : nullptr);
  auto boundOf = [](Node* n) -> Expr* {
    Expr* size = n->kind == NodeKind::ArrayType ? static_cast<ArrayType*>(n)->size : nullptr;
    return size && size->kind != NodeKind::LiteralExpr ? size : nullptr;
  };
  bool computed = false;
  for (Node* t : written)
    if (t)
      forEachNode(t, [&](Node* n) { computed = computed || boundOf(n); });
  if (!computed)
    return std::nullopt;
  DeclContext dc;
  declContextFor(f, dc);
  TypeContext ctx{dc.scope, &dc.params, &deduced, f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view()};
  ctx.function = f; // (`char (&)[sizeof(t) / sizeof(t[0]) + 1]`: its parameters, sizeofOperandDecl)
  std::optional<int64_t> wrong;
  std::function<void(Node*)> look = [&](Node* root) {
    forEachNodeExcept(root, [&](Node* n) {
      if (wrong)
        return;
      if (Expr* read = expressionReading(n, ctx)) // (`Num<TABLE[N]>`, `sizeof(t[N])`: what stands in its brackets is no bound)
        look(read);
      else if (Expr* size = boundOf(n))
        if (std::optional<int64_t> bound = constEval(size, ctx); bound && *bound <= 0)
          wrong = bound;
    }, [&](Node* n) { return expressionReading(n, ctx) != nullptr; });
  };
  for (Node* t : written)
    if (t && !wrong)
      look(t);
  return wrong;
}

auto GlobalScope::Impl::constrainedName(const FunctionDecl* f) const -> std::string
{
  return f->name.empty() ? std::string("?") : maybeClosureCall(f) ? std::string("a lambda") : namePartText(f->name.last());
}

auto GlobalScope::Impl::instanceName(FunctionDecl* f, const Subst& classArgs) -> std::string
{
  if (closureCallOf(f))
    return "the lambda's operator()";
  const Ty* of = f->parent && f->parent->kind == NodeKind::ClassDecl ? substitute(selfType(f->parent), classArgs) : nullptr;
  const std::string name = accessName(f);
  return of && of->kind == TyKind::Class ? types.toString(of, &symbols) + name.substr(accessName(f->parent).size()) : name;
}

// Whether t writes the type of an expression, `decltype(x.size())`, which may be none.
static bool writesDecltype(Node* t)
{
  bool found = false;
  if (t)
    forEachNode(t, [&](Node* n) { found = found || (n->kind == NodeKind::DecltypeType && !static_cast<DecltypeType*>(n)->isAuto); });
  return found;
}

// Whether t writes the arguments of a template, which that may refuse, or a decltype.
static bool writesArguments(Node* t)
{
  bool found = writesDecltype(t);
  if (t)
    forEachNode(t, [&](Node* n)
    {
      const QualifiedName* name = n->kind == NodeKind::NamedType ? &static_cast<NamedType*>(n)->name : n->kind == NodeKind::NameExpr ? &static_cast<NameExpr*>(n)->name : nullptr;
      if (name)
        found = found || std::any_of(name->parts.begin(), name->parts.end(), [](const NamePart& part) { return part.hasTemplateArgs; });
    });
  return found;
}

auto GlobalScope::Impl::constrainedClosure(const Ty* closure) -> ClosureCall*
{
  LambdaExpr* l = lambdaOf(closure);
  if (!l)
    return nullptr;
  const auto constrained = [](Decl* p) { return constraintWritten(static_cast<TemplateParamDecl*>(p)) != nullptr; };
  const auto mayNotForm = [](Decl* p) { return p->kind == NodeKind::ParamDecl && writesArguments(static_cast<ParamDecl*>(p)->type); };
  if (!l->requiresClause && std::none_of(l->templateParams.begin(), l->templateParams.end(), constrained) &&
      (l->templateParams.empty() || (!writesArguments(l->returnType) && std::none_of(l->params.begin(), l->params.end(), mayNotForm))))
    return nullptr;
  return closureCall(types.unqualified(closure));
}

auto GlobalScope::Impl::closureForms(ClosureCall& call, const Subst& s, FormingNote* note) -> Formed
{
  LambdaExpr* l = lambdaOf(call.closure);
  if (!l || l->templateParams.empty() || !argumentsKnown(&call.decl, s))
    return Formed::Yes; // (one that is no template: with the code that it is written in)
  LocalStack own = constraintLocals(&call.decl, true);
  const TypeContext ctx = contextOf(&call.decl, own, &s);
  Formed all = Formed::Yes;
  const auto look = [&](TypeRole of, Type* t, const TypeContext& c)
  {
    if (!t || all == Formed::No)
      return;
    const uint8_t writes = typeWrites(t, {}, c.scope, c.locals, 0) | roleWrites(of, t, c.scope, c.locals);
    if ((writes & WRITES_Judged) || mayNotForm(writes, c.subst))
      all = roleForms(of, t, nullptr, c, 1, note) ? std::min(all, writtenForms(t, nullptr, nullptr, c, 1, note)) : Formed::No;
  };
  look(TypeRole::Result, l->returnType, ctx);
  for (Decl* p : l->params)
    if (auto* param = p->kind == NodeKind::ParamDecl ? static_cast<ParamDecl*>(p) : nullptr)
    {
      if (!param->isPack)
        look(TypeRole::Alone, param->type, ctx);
      else if (!forEachElement(param->type, ctx, [&](const TypeContext& c) { look(TypeRole::Alone, param->type, c); }))
        return Formed::No;
    }
  return all;
}

auto GlobalScope::Impl::closureSignature(ClosureCall& call, const Subst& s) -> const Ty*
{
  LambdaExpr* l = lambdaOf(call.closure);
  LambdaEnv env;
  lambdaEnvOf(call.closure, env);
  const ArgumentsOfCode code(env, s);
  LocalStack names = constraintLocals(&call.decl, true);
  TypeContext ctx = contextOf(&call.decl, names, &code.args);
  ctx.function = &call.decl;
  std::vector<const Ty*> params;
  const bool open = parameterTypes(l->params, ctx, 0, params);
  const Ty* result = l->returnType ? inRole(TypeRole::Result, partType(l->returnType, ctx, 1)) : types.autoType();
  return types.function(result, Span<const Ty*>{params.data(), uint32_t(params.size())}, open || call.signature->variadic);
}

auto GlobalScope::Impl::closureTakes(ClosureCall& call, const Subst& s) -> bool
{
  if (!constraintsHoldFor(&call.decl, s))
    return false;
  const Formed formed = closureForms(call, s);
  if (formed == Formed::Undecided)
    reportCheckerError(call.decl.file, call.decl.token, undecidedConstant(&call.decl, s));
  if (formed != Formed::Yes)
    return false;
  // (what a decltype gives, as of a function template's signature: chooseAmong)
  LambdaExpr* l = lambdaOf(call.closure);
  const bool decides = !l->templateParams.empty() &&
                       (writesDecltype(l->returnType) || std::any_of(l->params.begin(), l->params.end(), [](Decl* p) { return writesDecltype(static_cast<ParamDecl*>(p)->type); }));
  return !decides || !argumentsKnown(&call.decl, s) || unboundAround(&call.decl, s) || !mentionsUnknown(closureSignature(call, s));
}

auto GlobalScope::Impl::closureRejection(ClosureCall& call, const Subst& own) -> std::string
{
  LambdaEnv env;
  lambdaEnvOf(call.closure, env);
  const ArgumentsOfCode code(env, own);
  if (!constraintsHoldFor(&call.decl, code.args))
    return "its constraints are not satisfied";
  FormingNote note;
  if (closureForms(call, code.args, &note) == Formed::No)
    return note.why.empty() ? "a constant or an alias template in its type does not form" : "its type does not form, as " + note.why;
  const Ty* const typed = closureSignature(call, code.args);
  for (size_t i = 0; i < typed->args.size(); ++i)
    if (mentionsUnknown(typed->args[i]))
      return "the type of its parameter " + std::to_string(i + 1) + " does not form";
  return "its result type does not form";
}

auto GlobalScope::Impl::constraintsHold(FunctionDecl* f, const Subst& deduced) -> bool
{
  // A lambda's name the parameters of the template that it is written in too: under the arguments of the instance that made the
  // closure, which its type tells and whoever asks does not know (`[](auto x) requires (sizeof(x) <= sizeof(T)) {...}`).
  if (ClosureCall* call = maybeClosureCall(f) ? closureCallOf(f) : nullptr)
  {
    if (LambdaEnv env; lambdaEnvOf(call->closure, env) && !env.subst.pairs.empty())
      return closureTakes(*call, ArgumentsOfCode(env, deduced).args);
    return closureTakes(*call, deduced);
  }
  return constraintsHoldFor(f, deduced);
}

auto GlobalScope::Impl::askedNesting() -> int&
{
  static thread_local int nesting = 0;
  return nesting;
}

auto GlobalScope::Impl::askedHash(const Asked& asked) -> size_t
{
  uint64_t h = declaredHash(static_cast<const Decl*>(asked.of), asked.subst ? *asked.subst : Subst{}, false);
  h = (h ^ reinterpret_cast<uintptr_t>(asked.to)) * 0x9E3779B97F4A7C15ull;
  h = (h ^ (uint64_t(asked.number) * 4 + uint64_t(asked.question))) * 0xFF51AFD7ED558CCDull;
  return size_t(h ^ (h >> 29));
}

auto GlobalScope::Impl::constraintsHoldFor(FunctionDecl* f, const Subst& deduced) -> bool
{
  if (!f->requiresClause && std::none_of(f->templateParams.begin(), f->templateParams.end(),
                                         [](Decl* p) { return constraintWritten(static_cast<TemplateParamDecl*>(p)) != nullptr; }))
    return true;
  // The candidate is chosen here: a class's size that they ask (`sizeof(T) == 0` of Unreal's CContiguousRange) is not left
  // to the code generator, as a static assertion's own is. Until 2026-12-22 it was one's that asks for the overload in a
  // trait (`static_assert(!std::isConvertible<Buffer&, View>)`): "the constraint on R of View cannot be evaluated".
  OrdinaryLayout ordinary;
  if (maybeClosureCall(f) || declaredInFunction(f))
    return constraintsHoldNow(f, deduced);
  return askedOnce({Question::ConstraintsHold, f, &deduced}, [&] { return constraintsHoldNow(f, deduced); });
}

auto GlobalScope::Impl::constraintsHoldNow(FunctionDecl* f, const Subst& deduced) -> bool
{
  // The template parameters' type-constraints first, then the requires clause, as C++ conjoins
  // them ([temp.constr.decl] 3). One that cannot be told while an argument is not known holds for
  // now; for known arguments it is an error, as an unevaluable requires clause is.
  for (Decl* tp : f->templateParams)
  {
    auto* p = static_cast<TemplateParamDecl*>(tp);
    std::optional<bool> v = typeConstraintHolds(p, f, deduced, 0);
    if (v && !*v)
      return false;
    if (v)
      continue;
    const Ty* t = deduced.find(p);
    if (!t || !t->isKnown() || types.isDependent(t) || mentionsUnknown(t) || unboundAround(f, deduced))
      continue;
    std::string name = constrainedName(f);
    std::string param(symbols.name(p->name));
    reportCheckerError(f->file, p->token, "the constraint on " + param + " of " + name + " cannot be evaluated for " + param + " = " + types.toString(t, &symbols),
                       false, holdsUnknown(t));
    return false;
  }
  return !f->requiresClause || requiresHolds(f, deduced);
}

auto GlobalScope::Impl::normalizeConstraint(NormalConstraint& n, const Node* e, Decl* owner, const Subst& s, int depth) -> int
{
  if (!e || !owner || depth > 32 || n.terms.size() > 256)
    return -1;
  auto join = [&](uint8_t kind, int l, int r) {
    if (l < 0 || r < 0)
      return -1;
    n.terms.push_back(ConstraintTerm{kind, l, r, -1});
    return int(n.terms.size() - 1);
  };
  switch (e->kind)
  {
    case NodeKind::ParenExpr: return normalizeConstraint(n, static_cast<const ParenExpr*>(e)->inner, owner, s, depth + 1);
    case NodeKind::BinaryExpr:
    {
      auto* b = static_cast<const BinaryExpr*>(e);
      bool andOp = b->isKeyword ? Kw(b->op) == Kw::and_ : P(b->op) == P::AndAnd;
      bool orOp = b->isKeyword ? Kw(b->op) == Kw::or_ : P(b->op) == P::OrOr;
      if (andOp || orOp)
        return join(andOp ? 1 : 2, normalizeConstraint(n, b->lhs, owner, s, depth + 1), normalizeConstraint(n, b->rhs, owner, s, depth + 1));
      break;
    }
    case NodeKind::NameExpr:
    {
      // A concept-id: the concept's definition, its parameters bound to the arguments named here.
      auto* name = static_cast<const NameExpr*>(e);
      if (!name->name.last().hasTemplateArgs)
        break;
      LocalStack own = constraintLocals(owner, false);
      VariableDecl* concept_ = conceptOf(throughNamespaceUsing(lookupQualified(name->name, lexicalScopeOf(owner), &own, depth + 1), depth).decl);
      if (!concept_)
        break;
      pushFunctionParams(owner, own); // (`IsInt<decltype(x)>` in a requires clause of `f(auto x)`: x, as constraintValue has it)
      TypeContext ctx = contextOf(owner, own, &s);
      std::vector<const Ty*> args;
      size_t count = concept_->templateParams.size();
      for (Node* written : name->name.last().templateArgs)
      {
        const EarlierArguments earlier = EarlierArguments::of(concept_->templateParams, Span<const Ty* const>{args.data(), uint32_t(args.size())});
        const Ty* a = templateArgument(written, concept_->templateParams[std::min(args.size(), count - 1)], ctx, depth + 1, earlier.get());
        if (!a || !a->isKnown())
          return -1;
        // `IsInt<decltype(x)>` of `f(auto x)`: x's type, the function's own invented parameter, taken as s takes it (the
        // other function's at the same position, moreConstrained), as a parameter named in the argument is (until
        // 2026-11-10 left as it was, so two abbreviated templates' same atom differed and neither was more constrained).
        if (types.isDependent(a))
          a = substitute(a, s);
        if (written && written->kind == NodeKind::PackType && a->kind == TyKind::Pack)
          args.insert(args.end(), a->args.begin(), a->args.end());
        else
          args.push_back(a);
      }
      Subst cs;
      for (size_t i = 0; i < count; ++i)
      {
        auto* param = static_cast<TemplateParamDecl*>(concept_->templateParams[i]);
        if (param->isPack && i + 1 == count)
        {
          std::vector<const Ty*> rest(args.begin() + std::min(i, args.size()), args.end());
          cs.pairs.push_back({param, types.pack(Span<const Ty*>{rest.data(), uint32_t(rest.size())})});
          break;
        }
        if (i >= args.size())
          return -1;
        cs.pairs.push_back({param, args[i]});
      }
      return normalizeConstraint(n, concept_->init, concept_, cs, depth + 1);
    }
    default: break;
  }
  ConstraintAtom atom;
  atom.e = e;
  for (Decl* tp : owner->templateParams)
    atom.mapping.push_back(s.find(tp));
  n.atoms.push_back(std::move(atom));
  n.terms.push_back(ConstraintTerm{0, -1, -1, int(n.atoms.size() - 1)});
  return int(n.terms.size() - 1);
}

auto GlobalScope::Impl::associatedConstraints(NormalConstraint& n, Decl* f, const Subst& s) -> int
{
  int root = -1;
  auto conjoin = [&](int t) {
    if (root == -2 || t < 0)
      return void(root = -2);
    if (root == -1)
      return void(root = t);
    n.terms.push_back(ConstraintTerm{1, root, t, -1});
    root = int(n.terms.size() - 1);
  };
  for (Decl* tp : f->templateParams)
  {
    auto* p = static_cast<TemplateParamDecl*>(tp);
    VariableDecl* concept_ = typeConstraintOf(p, f);
    if (!concept_)
      continue;
    if (p->isPack)
    {
      // `template<C... Ts>`: (C<Ts> && ...), an atom of its own (its own written constraint).
      ConstraintAtom atom;
      atom.e = p->valueType;
      for (Decl* q : f->templateParams)
        atom.mapping.push_back(s.find(q));
      n.atoms.push_back(std::move(atom));
      n.terms.push_back(ConstraintTerm{0, -1, -1, int(n.atoms.size() - 1)});
      conjoin(int(n.terms.size() - 1));
      continue;
    }
    // `template<C<X> T>` is `C<T, X>`: the concept's definition with T and the written arguments.
    LocalStack own = constraintLocals(f, false);
    TypeContext ctx = contextOf(f, own, &s);
    const Ty* self = s.find(p);
    std::vector<const Ty*> args{self ? self : types.param(p)};
    size_t count = concept_->templateParams.size();
    bool formed = true;
    for (Node* written : static_cast<NamedType*>(p->valueType)->name.last().templateArgs)
    {
      const EarlierArguments earlier = EarlierArguments::of(concept_->templateParams, Span<const Ty* const>{args.data(), uint32_t(args.size())});
      const Ty* a = templateArgument(written, concept_->templateParams[std::min(args.size(), count - 1)], ctx, 1, earlier.get());
      formed = formed && a && a->isKnown();
      if (formed)
        args.push_back(a);
    }
    Subst cs;
    for (size_t i = 0; formed && i < count; ++i)
    {
      auto* param = static_cast<TemplateParamDecl*>(concept_->templateParams[i]);
      if (param->isPack && i + 1 == count)
      {
        std::vector<const Ty*> rest(args.begin() + std::min(i, args.size()), args.end());
        cs.pairs.push_back({param, types.pack(Span<const Ty*>{rest.data(), uint32_t(rest.size())})});
        break;
      }
      formed = i < args.size();
      if (formed)
        cs.pairs.push_back({param, args[i]});
    }
    conjoin(formed ? normalizeConstraint(n, concept_->init, concept_, cs, 1) : -1);
  }
  if (f->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(f)->requiresClause)
    conjoin(normalizeConstraint(n, static_cast<FunctionDecl*>(f)->requiresClause, f, s, 1));
  else if (f->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(f)->requiresClause)
    conjoin(normalizeConstraint(n, static_cast<ClassDecl*>(f)->requiresClause, f, s, 1));
  else if (f->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(f)->requiresClause)
    conjoin(normalizeConstraint(n, static_cast<VariableDecl*>(f)->requiresClause, f, s, 1)); // (a variable template's partial specialization)
  return root;
}

auto GlobalScope::Impl::constraintsSubsume(Decl* a, Decl* b) -> bool
{
  if (a->templateParams.size() != b->templateParams.size())
    return false;
  Subst sa, sb;
  for (size_t i = 0; i < a->templateParams.size(); ++i)
  {
    sa.pairs.push_back({a->templateParams[i], types.param(a->templateParams[i])});
    sb.pairs.push_back({b->templateParams[i], types.param(a->templateParams[i])});
  }
  NormalConstraint an, bn;
  int at = associatedConstraints(an, a, sa), bt = associatedConstraints(bn, b, sb);
  if (at == -2 || bt == -2)
    return false;
  return subsumes(an, at, bn, bt);
}

auto GlobalScope::Impl::constraintClauses(const NormalConstraint& n, int t, bool disjunction, std::vector<std::vector<int>>& out) -> bool
{
  out.clear();
  if (t < 0)
  {
    if (disjunction)
      out.push_back({}); // true: one empty conjunction
    return true;          // (as a conjunction of disjunctions: none)
  }
  const auto& term = n.terms[size_t(t)];
  if (term.kind == 0)
  {
    out.push_back({term.atom});
    return true;
  }
  std::vector<std::vector<int>> l, r;
  if (!constraintClauses(n, term.left, disjunction, l) || !constraintClauses(n, term.right, disjunction, r))
    return false;
  // The operator that keeps the clauses apart (|| for a disjunctive form, && for a conjunctive
  // one) unites the lists; the other distributes, each clause of one with each of the other.
  bool unites = (term.kind == 2) == disjunction;
  if (unites)
  {
    out = std::move(l);
    out.insert(out.end(), r.begin(), r.end());
  }
  else
    for (const auto& x : l)
      for (const auto& y : r)
      {
        std::vector<int> c = x;
        c.insert(c.end(), y.begin(), y.end());
        out.push_back(std::move(c));
      }
  return out.size() <= 256;
}

auto GlobalScope::Impl::subsumes(const NormalConstraint& pn, int pt, const NormalConstraint& qn, int qt) -> bool
{
  std::vector<std::vector<int>> disjuncts, conjuncts;
  if (!constraintClauses(pn, pt, true, disjuncts) || !constraintClauses(qn, qt, false, conjuncts))
    return false;
  auto identical = [&](int i, int j) { return pn.atoms[size_t(i)].e == qn.atoms[size_t(j)].e && pn.atoms[size_t(i)].mapping == qn.atoms[size_t(j)].mapping; };
  for (const auto& p : disjuncts)
    for (const auto& q : conjuncts)
    {
      bool shared = false;
      for (int i : p)
        for (int j : q)
          shared = shared || identical(i, j);
      if (!shared)
        return false;
    }
  return true;
}

auto GlobalScope::Impl::moreConstrained(FunctionDecl* a, FunctionDecl* b, const Subst* ofA, const Subst* ofB) -> bool
{
  return orderByConstraints(a, b, ofA, ofB) < 0;
}

auto GlobalScope::Impl::sameByPlaces(const FunctionDecl* a, const FunctionDecl* b) -> Subst
{
  Subst out;
  for (size_t i = 0; i < a->templateParams.size(); ++i)
    out.pairs.push_back({b->templateParams[i], types.param(a->templateParams[i])});
  return out;
}

auto GlobalScope::Impl::orderByConstraints(FunctionDecl* a, FunctionDecl* b, const Subst* ofA, const Subst* ofB) -> int
{
  if (a == b || a->templateParams.size() != b->templateParams.size() || (!constrained(a) && !constrained(b)))
    return 0;
  Subst sa = ofA ? *ofA : Subst{}, sb = ofB ? *ofB : Subst{};
  for (const Subst::Pair& p : sameByPlaces(a, a).pairs)
    sa.pairs.push_back(p);
  for (const Subst::Pair& p : sameByPlaces(a, b).pairs)
    sb.pairs.push_back(p);
  NormalConstraint an, bn;
  int at = associatedConstraints(an, a, sa), bt = associatedConstraints(bn, b, sb);
  if (at == -2 || bt == -2)
    return 0;
  const bool aImpliesB = subsumes(an, at, bn, bt), bImpliesA = subsumes(bn, bt, an, at);
  return aImpliesB == bImpliesA ? 0 : aImpliesB ? -1 : 1;
}

auto GlobalScope::Impl::chooseForTarget(const std::vector<FunctionOfTarget>& matching, size_t parameters, const Decl* resolved, bool& several) -> size_t
{
  several = false;
  std::vector<size_t> left;
  for (size_t i = 0; i < matching.size(); ++i)
    if (!constrained(matching[i].function) || constraintsHold(matching[i].function, matching[i].subst))
      left.push_back(i);
  auto isTemplate = [&](size_t i) { return !matching[i].function->templateParams.empty(); };
  if (!std::all_of(left.begin(), left.end(), isTemplate))
    left.erase(std::remove_if(left.begin(), left.end(), isTemplate), left.end());
  auto better = [&](size_t i, size_t j)
  {
    FunctionDecl *f = matching[i].function, *g = matching[j].function;
    auto ofClass = [](const FunctionOfTarget& m) // (its class's arguments, its own parameters standing for themselves)
    {
      Subst s;
      for (const Subst::Pair& p : m.subst.pairs)
        if (std::find(m.function->templateParams.begin(), m.function->templateParams.end(), p.param) == m.function->templateParams.end())
          s.pairs.push_back(p);
      return s;
    };
    const Subst ofF = ofClass(matching[i]), ofG = ofClass(matching[j]);
    return (isTemplate(i) && moreSpecialized(f, g, parameters, &ofF, &ofG)) ||
           ((constrained(f) || constrained(g)) && equivalentParameters(f, g, &ofF, &ofG) && moreConstrained(f, g, &ofF, &ofG));
  };
  for (size_t i : left)
    if (std::all_of(left.begin(), left.end(), [&](size_t j) { return i == j || sameFunction(matching[i].function, matching[j].function) || better(i, j); }))
    {
      for (size_t j : left)
        if (matching[j].function == resolved && sameFunction(matching[i].function, matching[j].function))
          return j;
      return i;
    }
  several = !left.empty();
  return matching.size();
}

auto GlobalScope::Impl::equivalentHeads(Span<Decl*> a, Span<Decl*> b, const Subst* ofA, const Subst* ofB) -> bool
{
  if (a.size() != b.size())
    return false;
  // (a constant's type in terms of a's parameters before it: `template<typename T, T N>`)
  Subst own = ofA ? *ofA : Subst{}, s = ofB ? *ofB : Subst{};
  for (size_t i = 0; i < a.size(); ++i)
  {
    auto *p = static_cast<TemplateParamDecl*>(a[i]), *q = static_cast<TemplateParamDecl*>(b[i]);
    if (p->isType != q->isType || p->isPack != q->isPack || p->innerParams.empty() != q->innerParams.empty() ||
        !equivalentHeads(p->innerParams, q->innerParams, &own, &s))
      return false;
    if (!p->isType && p->innerParams.empty() &&
        types.unqualified(constantParamType(p, &own, nullptr, 0)) != types.unqualified(constantParamType(q, &s, nullptr, 0)))
      return false;
    own.pairs.push_back({p, types.param(p)});
    s.pairs.push_back({q, types.param(p)});
  }
  return true;
}

auto GlobalScope::Impl::equivalentParameters(FunctionDecl* a, FunctionDecl* b, const Subst* ofA, const Subst* ofB) -> bool
{
  if (a->params.size() != b->params.size() || !equivalentHeads(a->templateParams, b->templateParams, ofA, ofB))
    return false;
  const Ty* ta = declaredTypeOf(a, ofA, 0);
  const Ty* tb = declaredTypeOf(b, ofB, 0);
  if (!ta || !tb || ta->kind != TyKind::Function || tb->kind != TyKind::Function || ta->variadic != tb->variadic || ta->args.size() != tb->args.size())
    return false;
  const Subst s = sameByPlaces(a, b);
  for (size_t i = 0; i < ta->args.size(); ++i)
    if (!ta->args[i] || !tb->args[i] || (s.empty() ? tb->args[i] : substitute(tb->args[i], s)) != ta->args[i])
      return false;
  if ((a->flags & (DF_Const | DF_Volatile)) != (b->flags & (DF_Const | DF_Volatile)))
    return false;
  // The object parameters: without a ref-qualifier an lvalue reference as with `&` ([over.match.funcs.general] 4), and beside another
  // template what that one's is ([temp.func.order] 3).
  const auto qa = FunctionDecl::RefQualifier(a->refQualifier), qb = FunctionDecl::RefQualifier(b->refQualifier);
  if (!a->templateParams.empty() && (qa == FunctionDecl::RefQualifier::None || qb == FunctionDecl::RefQualifier::None))
    return true;
  return (qa == FunctionDecl::RefQualifier::RValue) == (qb == FunctionDecl::RefQualifier::RValue);
}

auto GlobalScope::Impl::argumentFormsFit(Span<Decl*> own, Span<Decl*> params, Span<const Ty*> patterns, const std::vector<const Ty*>& argTypes,
                                          const Subst& given, DeductionFailure* failure) -> bool
{
  for (size_t i = 0; i < params.size() && i < patterns.size() && i < argTypes.size(); ++i)
  {
    bool pack = static_cast<ParamDecl*>(params[i])->isPack;
    if (pack && i + 1 < params.size())
      return true; // (the parameters after it take other arguments than their places': deduceParams)
    for (size_t j = i; j < (pack ? argTypes.size() : i + 1); ++j)
    {
      // (a pattern for each element of the class's pack, one for all of the function's own)
      const Ty* p = patterns[std::min(j, patterns.size() - 1)];
      // Where every parameter it names is given its argument may convert, but for what a non-const lvalue reference binds: the
      // class itself, one derived from it or what a conversion operator returns ([dcl.init.ref] 5.1): `swap<Big>(a, b)` made the
      // Opt<Big> of `swap(Opt<T>&, T*&)` too.
      bool bindsAlone = p && p->kind == TyKind::LRef && p->inner && !p->inner->isConst;
      bool deduces = namesDeducedParam(p, own, given, given.pairs.size());
      if (!deduces && !bindsAlone)
        continue;
      if (const Ty* at = argTypes[j]; at && at->isKnown() && !types.isDependent(at) && !mentionsUnknown(at) &&
                                      (deduces || !hasConversionOperator(types.unqualified(types.stripRef(at)))) && !patternFits(p, at, false))
      {
        if (failure)
          *failure = {noDeductionText(p, at, j), false};
        return false;
      }
    }
  }
  return true;
}

auto GlobalScope::Impl::requiresHolds(FunctionDecl* f, const Subst& deduced) -> bool
{
  // No requires clause holds (convertsByOperator asks for every conversion template, a
  // `template<class T> operator T()` without one too).
  if (!f->requiresClause)
    return true;
  const uint32_t sizesAsked = ownSizeAsked.times;
  std::optional<bool> v = constraintValue(f->requiresClause, f, deduced);
  if (v)
    return *v;
  for (Decl* p = f; p; p = p->parent)
    for (Decl* tp : p->templateParams)
    {
      const Ty* t = deduced.find(tp);
      // (a whole pack: in the pattern of an expansion of no element)
      const bool whole = t && t->kind == TyKind::Pack && !static_cast<TemplateParamDecl*>(tp)->isPack;
      if (!t || !t->isKnown() || types.isDependent(t) || mentionsUnknown(t) || whole)
        return true;
    }
  if (unboundAround(f, deduced))
    return true;
  LocalStack own = constraintLocals(f, true);
  std::string undeclared = undeclaredNameIn(f->requiresClause, f, own);
  std::string name = constrainedName(f);
  if (undeclared.empty())
  {
    std::string args;
    bool follows = false;
    for (Decl* p = maybeClosureCall(f) ? f->parent : f; p; p = p->parent) // (a closure's template parameters are its call operator's)
      for (Decl* tp : p->templateParams)
      {
        const Ty* t = deduced.find(tp);
        args += (args.empty() ? "" : ", ") + debugName(static_cast<TemplateParamDecl*>(tp)->name) + " = " + types.toString(t, &symbols);
        follows = follows || holdsUnknown(t);
      }
    if (ownSizeAsked.times != sizesAsked) // (C++ takes another overload in the enumeration, and may take this one after it)
      args += ": " + ownSizeText();
    // (Until 2026-12-22 a `std::Vector<Holder>` was two errors in the library beside the one of the mistyped type of Holder's
    // member: spec language/undeclared_type_gives_no_error_that_only_follows_from_it.)
    reportCheckerError(f->file, f->requiresClause->token, "the requires clause of " + name + " cannot be evaluated for " + args, false, follows);
    return false;
  }
  reportCheckerError(f->file, f->requiresClause->token, "the requires clause of " + name + " names '" + undeclared + "', which is not declared");
  return false;
}

auto GlobalScope::Impl::orderingParam(FunctionDecl* f, const Ty* ft, const Subst* ofClass, size_t i) -> OrderingParam
{
  size_t at = 0; // ft's parameter that the written one is, the first of them where it expands a pack of the class
  const Span<Decl*> params = calledParams(f);
  for (Decl* p : params)
  {
    auto* written = static_cast<ParamDecl*>(p);
    const std::optional<size_t> elements = written->isPack ? parametersOfPack(written, ofClass) : 1;
    const bool last = p == params[params.size() - 1];
    if ((!elements && !last) || at >= ft->args.size())
      return {};
    if (!elements || i < at + *elements)
      return {i < ft->args.size() || !elements ? ft->args[elements ? i : at] : nullptr, !elements, written->type};
    at += *elements;
  }
  return {};
}

auto GlobalScope::Impl::expansionForOne(const Ty* p, const Ty* a, int depth) -> bool
{
  if (!p || !a || depth > 16)
    return false;
  if (p->kind == TyKind::Param && !p->args.empty() && a->kind == TyKind::Class && a->decl) // (`TT<T>` against a `Row<Ts...>`)
  {
    const std::vector<const Ty*> own = ownArguments(a, depth + 1);
    return expansionForOne(p->args, Span<const Ty*>{const_cast<const Ty**>(own.data()), uint32_t(own.size())}, depth);
  }
  return p->kind == a->kind && (expansionForOne(p->args, a->args, depth) || expansionForOne(p->inner, a->inner, depth + 1));
}

auto GlobalScope::Impl::expansionForOne(Span<const Ty*> ps, Span<const Ty*> as, int depth) -> bool
{
  // (an expansion at the end of ps is compared with each argument left)
  const bool rest = !ps.empty() && standsForAny(ps[ps.size() - 1]);
  for (size_t i = 0; i < as.size() && (i < ps.size() || rest); ++i)
  {
    const Ty* p = ps[std::min(i, ps.size() - 1)];
    if ((standsForAny(as[i]) && !standsForAny(p)) || expansionForOne(p, as[i], depth + 1))
      return true;
  }
  return false;
}

auto GlobalScope::Impl::orderingDeduces(const Ty* p, bool pFromPack, const Ty* a, bool aFromPack, Subst& s) -> bool
{
  if (aFromPack && !pFromPack)
    return false;
  const Ty* pt = types.unqualified(types.stripRef(p));
  const Ty* at = types.unqualified(types.stripRef(a));
  if (expansionForOne(pt, at))
    return false;
  const std::vector<Decl*> packs = pFromPack ? packsDeducedIn(pt, Subst{}, 0) : std::vector<Decl*>{};
  auto isPack = [&](Decl* d) { return std::find(packs.begin(), packs.end(), d) != packs.end(); };
  // Each parameter by itself, and what it deduces as the ones before it did ([temp.deduct.type] 2): the other template's types as
  // they are written, whose `typename Id<T>::Type` is no T.
  Subst trial;
  trial.elementPacks = pFromPack ? &packs : nullptr;
  deduceAlone(pt, at, trial, 1, false, &s);
  if (trial.failed)
    return false;
  for (const Subst::Pair& q : s.pairs)
    if (const Ty* own = isPack(q.param) ? nullptr : trial.find(q.param); own && !sameArgumentFor(q.param, q.type, own))
      return false;
    else if (!own && !isPack(q.param))
      trial.pairs.push_back(q);
  if (!sameWhereDeduced(pt, substitute(pt, trial), at))
    return false;
  s.pairs.clear();
  for (const Subst::Pair& q : trial.pairs)
    if (!isPack(q.param))
      s.pairs.push_back(q);
  return true;
}

auto GlobalScope::Impl::sameWhereDeduced(const Ty* p, const Ty* made, const Ty* a, int depth) -> bool
{
  if (made == a || !p || !p->isKnown() || p->kind == TyKind::DependentMember)
    return true;
  if (made && a && p->computedBound() && made->kind == TyKind::Array && a->kind == TyKind::Array && !a->isUnboundedArray())
    return sameWhereDeduced(p->inner, made->inner, a->inner, depth + 1); // (its bound deduces nothing)
  if (!made || !a || depth > 16 || (p->kind == TyKind::Param && p->args.empty()) || types.withParts(made, a->inner, a->args) != a ||
      !sameWhereDeduced(p->inner, made->inner, a->inner, depth + 1))
    return false;
  for (size_t i = 0; i < p->args.size(); ++i)
  {
    if (standsForAny(p->args[i]))
    {
      // (as many as its packs were deduced from: any number of a pattern that deduces none, `Row<typename Id<Ts>::Type...>`)
      const Ty* pattern = types.patternOf(p->args[i]);
      std::vector<Decl*> packs;
      packParamsIn(pattern, packs);
      Subst self;
      self.elementPacks = &packs;
      deduceArgument(pattern, pattern, self, 1);
      if (made->args.size() != a->args.size() && std::any_of(packs.begin(), packs.end(), [&](Decl* pack) { return self.find(pack) != nullptr; }))
        return false;
      for (size_t k = i; k < a->args.size(); ++k)
        if (!sameWhereDeduced(pattern, k < made->args.size() ? types.patternOf(made->args[k]) : pattern, types.patternOf(a->args[k]), depth + 1))
          return false;
      return true;
    }
    if (i >= made->args.size() || i >= a->args.size() || !sameWhereDeduced(p->args[i], made->args[i], a->args[i], depth + 1))
      return false;
  }
  return made->args.size() == a->args.size() && a->args.size() == p->args.size();
}

auto GlobalScope::Impl::namesOnlyDeduced(const FunctionDecl* f, Node* n, const Subst& s) -> bool
{
  Subst missing;
  for (Decl* p : f->templateParams)
    if (!static_cast<TemplateParamDecl*>(p)->isPack && !s.find(p))
      missing.pairs.push_back({p, nullptr});
  return missing.pairs.empty() || !mentionsBound(n, missing);
}

auto GlobalScope::Impl::typeForOrdering(FunctionDecl* f, const Ty* t, Node* n, const Subst* of) -> const Ty*
{
  if (!n || !mentionsUnknown(t) || f->templateParams.empty())
    return t;
  return withComputedNamed(t, n, f, of ? *of : Subst{}, f->templateParams[0]);
}

auto GlobalScope::Impl::dropsQualifiers(const Ty* from, const Ty* to) -> bool
{
  return (isConstObject(from) && !isConstObject(to)) || (isVolatileObject(from) && !isVolatileObject(to));
}

auto GlobalScope::Impl::moreQualified(const Ty* x, const Ty* y) -> bool
{
  // (an array's own are its elements')
  const bool xConst = isConstObject(x), yConst = isConstObject(y), xVolatile = isVolatileObject(x), yVolatile = isVolatileObject(y);
  return (xConst || !yConst) && (xVolatile || !yVolatile) && (xConst != yConst || xVolatile != yVolatile);
}

auto GlobalScope::Impl::orderReferences(const Ty* a, const Ty* b, bool& ofA, bool& ofB) -> void
{
  if (!ofA || !ofB || !a->isReference() || !b->isReference())
    return;
  if (a->kind != b->kind)
    (a->kind == TyKind::LRef ? ofB : ofA) = false;
  else if (moreQualified(a->inner, b->inner))
    ofB = false;
  else if (moreQualified(b->inner, a->inner))
    ofA = false;
}

auto GlobalScope::Impl::atLeastAsSpecialized(FunctionDecl* a, const Subst* ofA, const std::vector<OrderingParam>& paramsOfA, FunctionDecl* b,
                                             const Subst* ofB, const std::vector<OrderingParam>& paramsOfB) -> std::pair<bool, bool>
{
  Subst fromA, fromB; // b's template parameters deduced from a's types, a's from b's
  std::pair<bool, bool> atLeast{true, true};
  const size_t count = std::min(paramsOfA.size(), paramsOfB.size());
  for (size_t i = 0; i < count && (atLeast.first || atLeast.second); ++i)
  {
    const OrderingParam &pa = paramsOfA[i], &pb = paramsOfB[i];
    // (each pair by itself, whatever the ones before it said: of `(const Out&, T&)` and `(const O&, const T&)` neither is more
    // specialised, in either order of the parameters)
    bool aOk = orderingDeduces(pb.type, pb.fromPack, typeForOrdering(a, pa.type, pa.written, ofA), pa.fromPack, fromA);
    bool bOk = orderingDeduces(pa.type, pa.fromPack, typeForOrdering(b, pb.type, pb.written, ofB), pb.fromPack, fromB);
    orderReferences(pa.type, pb.type, aOk, bOk);
    atLeast = {atLeast.first && aOk, atLeast.second && bOk};
  }
  for (size_t i = 0; i < count; ++i)
  {
    atLeast.first = atLeast.first && namesOnlyDeduced(b, paramsOfB[i].written, fromA);
    atLeast.second = atLeast.second && namesOnlyDeduced(a, paramsOfA[i].written, fromB);
  }
  return atLeast;
}

auto GlobalScope::Impl::moreSpecialized(FunctionDecl* a, FunctionDecl* b, size_t count, const Subst* ofA, const Subst* ofB) -> bool
{
  const Ty* at = declaredTypeOf(a, ofA, 0);
  const Ty* bt = declaredTypeOf(b, ofB, 0);
  if (!at || !bt || at->kind != TyKind::Function || bt->kind != TyKind::Function)
    return false;
  std::vector<OrderingParam> ofFirst, ofSecond;
  for (size_t i = 0; i < count; ++i)
  {
    ofFirst.push_back(orderingParam(a, at, ofA, i));
    ofSecond.push_back(orderingParam(b, bt, ofB, i));
    if (!ofFirst.back().type || !ofSecond.back().type)
      return false;
  }
  const auto [aAtLeast, bAtLeast] = atLeastAsSpecialized(a, ofA, ofFirst, b, ofB, ofSecond);
  if (!aAtLeast)
    return false;
  if (bAtLeast)
  {
    // [temp.func.order]/5: b's trailing pack has no parameter of a's to match (it takes no argument here). One that expands a pack of the class
    // alone is none in the instance.
    auto hasPack = [&](FunctionDecl* f, const Subst* of)
    {
      const Span<Decl*> params = calledParams(f);
      auto* last = params.empty() ? nullptr : static_cast<ParamDecl*>(params[params.size() - 1]);
      return last && last->isPack && !(expandsEnclosingPack(last) && parametersOfPack(last, of));
    };
    return !hasPack(a, ofA) && hasPack(b, ofB) && !orderingParam(a, at, ofA, count).type && orderingParam(b, bt, ofB, count).fromPack;
  }
  return !bAtLeast;
}

auto GlobalScope::Impl::namesDeducedParam(const Ty* t, Span<Decl*> params, const Subst& s, size_t given, int depth) -> bool
{
  if (!t || depth > 16 || t->kind == TyKind::DependentMember)
    return false;
  if (Decl* param = t->namedParam(); param && std::find(params.begin(), params.end(), param) != params.end())
  {
    bool deduced = true;
    for (size_t i = 0; deduced && i < given && i < s.pairs.size(); ++i)
      deduced = s.pairs[i].param != param;
    if (deduced)
      return true;
  }
  if (namesDeducedParam(t->inner, params, s, given, depth + 1))
    return true;
  for (const Ty* a : t->args)
    if (namesDeducedParam(a, params, s, given, depth + 1))
      return true;
  return false;
}

auto GlobalScope::Impl::deducedClassFits(const Ty* written, const Ty* substituted, const Ty* arg, FunctionDecl* f, const Subst& s, size_t given) -> bool
{
  const Ty* w = types.unqualified(types.stripRef(written));
  const Ty* p = types.unqualified(types.stripRef(substituted));
  const Ty* a = types.unqualified(types.stripRef(arg));
  if (w->kind == TyKind::Pointer && p->kind == TyKind::Pointer)
  {
    if (a->kind != TyKind::Pointer && a->kind != TyKind::Array)
      return true; // conversions to a pointer are ranked elsewhere
    w = types.unqualified(w->inner);
    p = types.unqualified(p->inner);
    a = types.unqualified(a->inner);
  }
  if (w->kind != TyKind::Class || !w->decl || w->args.empty() || !namesDeducedParam(w, f->templateParams, s, given))
    return true;
  if (a->isBraceList() || a == p)
    return true;
  if (a->kind != TyKind::Class || !a->decl || p->kind != TyKind::Class)
    return false;
  // The instance deduced, not another of its template, which only a converting constructor makes one: `f(const Box<T, i64>&)`
  // is no candidate for a Box<Big, i32>, nor `f(const View<const T>&)` for a View<Big>. (An instance written two ways, its
  // constants of two types or by its specialization, is one.)
  if (a->decl == p->decl && (mentionsUnknown(a) || mentionsUnknown(p) || types.isDependent(a) || types.isDependent(p)))
    return true; // (not told yet)
  // (nor what an object of a derived class is given to, `Two<T, Num<i32(sizeof(T))>>`: a base may be it. Until 2026-12-26 none was, and
  // `f(...)` was called beside it, silently.)
  if (mentionsUnknown(p))
  {
    std::vector<const Ty*> bases;
    nearestBases(a, p, 0, [&](const Ty* base) { return mayBeSame(p, base); }, bases);
    return !bases.empty();
  }
  if (resolveSpecialization(a, 0) == resolveSpecialization(p, 0))
    return true;
  bool same = a->decl == p->decl && a->args.size() == p->args.size();
  for (size_t i = 0; same && i < a->args.size(); ++i)
    same = sameArgumentFor(parameterFor(a->decl, i), a->args[i], p->args[i]);
  if (same)
    return true;
  // (a base the scopes do not link, an instance's that a template parameter names: `Iter<Field>` of `template<class T> class
  // Iter : public T` given to `Buffer<T>` derives from Buffer<View> through Field; until 2026-11-29 no candidate)
  return isBaseClass(p, a);
}

auto GlobalScope::Impl::homeScope(FunctionDecl* f) -> Scope*
{
  if (Decl* cls = owningClassOf(f); cls && cls->ownScope)
    return cls->ownScope;
  if (f->name.parts.size() > 1)
  {
    QualifiedName qualifier = f->name;
    qualifier.parts.count -= 1;
    const LocalStack ofDefinition(f);
    if (Lookup l = lookupQualified(qualifier, lexicalScopeOf(f), &ofDefinition, 0); l.scope)
      return l.scope;
  }
  // A file with private names sees the global scope through its own (lexicalScopeOf), where a declaration not private
  // itself is the global scope's: one function with another file's declaration of it (until 2026-11-29 two, whose
  // calls were "ambiguous": Unreal's ReportCrash, declared in ExceptionHandling.h and defined beside private helpers).
  // (a package's or a library's function is in the scope of its audience's names, design.md 15)
  if (Scope* home = audienceHome(f))
    return home;
  Scope* lexical = lexicalScopeOf(f);
  if (lexical && lexical->privateTo && !f->filePrivate && lexical->parent)
    return lexical->parent;
  return lexical;
}

auto GlobalScope::Impl::cFunctionType(FunctionDecl* f) -> const Ty*
{
  TokenScope tokenScope(f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view());
  const Ty* t = declaredTypeOf(f, nullptr, 0);
  return t && t->kind == TyKind::Function && t->isKnown() && !mentionsUnknown(t) ? t : nullptr;
}

auto GlobalScope::Impl::oneCType(FunctionDecl* a, FunctionDecl* b) -> bool
{
  const Ty* of = a == b ? nullptr : cFunctionType(a);
  const Ty* other = of ? cFunctionType(b) : nullptr;
  if (!other)
    return true;
  bool same = of->inner == other->inner && of->variadic == other->variadic && of->args.size() == other->args.size();
  for (size_t i = 0; same && i < of->args.size(); ++i)
    same = types.unqualified(of->args[i]) == types.unqualified(other->args[i]);
  return same;
}

auto GlobalScope::Impl::checkCFunctionTypes() -> void
{
  std::vector<std::pair<uint32_t, std::vector<FunctionDecl*>*>> names;
  for (auto& [symbol, declarations] : cFunctions)
    if (declarations.size() > 1)
      names.push_back({symbol, &declarations});
  std::sort(names.begin(), names.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  // A C header's asm label (FunctionDecl::asmLabel) is the symbol of every declaration of the function:
  // kpp's own `extern "C"` declaration of one the header labels links the label too, as C does (one
  // function, one symbol). Two labels are two symbols for one function: an error.
  for (auto& [symbol, declarations] : names)
  {
    FunctionDecl* labelled = nullptr;
    for (FunctionDecl* f : *declarations)
      if (f->asmLabel != UINT32_MAX)
      {
        if (labelled && labelled->asmLabel != f->asmLabel)
          reportCheckerError(f->file, f->token,
                             "the C function " + std::string(symbols.name(symbol)) + " links as " + std::string(symbols.name(f->asmLabel)) + " here and as " +
                                 std::string(symbols.name(labelled->asmLabel)) + " at " + locationOf(labelled->file, labelled->token));
        labelled = labelled ? labelled : f;
      }
    if (labelled)
      for (FunctionDecl* f : *declarations)
        if (f->asmLabel == UINT32_MAX)
          f->asmLabel = labelled->asmLabel;
    // (and one that a declaration says is weak is, whichever of its declarations a use finds)
    if (std::any_of(declarations->begin(), declarations->end(), [](FunctionDecl* f) { return f->weak; }))
      for (FunctionDecl* f : *declarations)
        f->weak = true;
  }
  for (auto& [symbol, declarations] : names)
  {
    FunctionDecl* first = nullptr;
    for (FunctionDecl* f : *declarations)
      if (!cFunctionType(f))
        continue;
      else if (!first)
        first = f;
      else if (!oneCType(f, first))
        reportCheckerError(f->file, f->token,
                           "the C function " + std::string(symbols.name(symbol)) + " is declared with two types: " + types.toString(cFunctionType(f), &symbols) +
                               " here and " + types.toString(cFunctionType(first), &symbols) + " at " + locationOf(first->file, first->token));
  }
}

auto GlobalScope::Impl::closureCall(const Ty* lambdaTy) -> ClosureCall*
{
  LambdaExpr* l = lambdaOf(lambdaTy);
  if (!l)
    return nullptr;
  auto* closure = static_cast<ClassDecl*>(lambdaTy->decl);
  std::lock_guard lock(closureCallMutex);
  std::unique_ptr<ClosureCall>& slot = closureCalls[lambdaTy];
  if (slot)
    return slot.get();
  slot = std::make_unique<ClosureCall>();
  ClosureCall& c = *slot;
  FunctionDecl& f = c.decl;
  f.kind = NodeKind::FunctionDecl;
  f.token = l->token;
  f.file = closure->file;
  f.parent = closure;
  f.access = Access::Public;
  f.flags = DF_Operator | (l->isMutable ? 0u : uint32_t(DF_Const)) | (l->isNoexcept ? uint32_t(DF_Noexcept) : 0u);
  f.noexceptCondition = l->noexceptCondition;
  f.requiresClause = l->requiresClause;
  f.templateParams = l->templateParams;
  f.isTemplate = !l->templateParams.empty();
  f.params = l->params;
  f.endToken = closure->endToken;
  c.name.special = 2;
  c.name.opToken = uint32_t(P::LParen);
  f.name.parts = Span<NamePart>{&c.name, 1};
  c.closure = lambdaTy;
  c.each = closureParameters(lambdaTy, l);
  std::vector<const Ty*> patterns;
  for (const Ty* p : lambdaTy->args)
    patterns.push_back(asPattern(p));
  c.signature = types.function(lambdaTy->inner ? lambdaTy->inner : types.unknown(), Span<const Ty*>{patterns.data(), uint32_t(patterns.size())}, lambdaTy->variadic);
  c.entries.push_back(Entry{&f, nullptr});
  closureCallsByDecl[&f] = &c;
  return &c;
}

auto GlobalScope::Impl::closureParameters(const Ty* lambdaTy, LambdaExpr* l) -> Span<Decl*>
{
  // The pack that a parameter's pattern names by itself: one of the lambda's own, whose elements each call gives, or, null, one of the
  // code around it, which count then tells the elements of where around binds it.
  const auto packOf = [&](const ParamDecl* p, const Subst* around, std::optional<size_t>* count) -> Decl*
  {
    Decl* own = nullptr;
    forEachPatternName(p->type, [&](Node* n)
    {
      const QualifiedName& name = n->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(n)->name : static_cast<NamedType*>(n)->name;
      if (own || name.empty() || name.global || name.typeQualifier)
        return;
      const auto names = [&](Decl* d)
      {
        auto* param = d && d->kind == NodeKind::TemplateParamDecl ? static_cast<TemplateParamDecl*>(d) : nullptr;
        return param && param->isPack && param->name == name.parts[0].symbol;
      };
      for (Decl* d : l->templateParams)
        own = names(d) ? d : own;
      for (size_t i = around && count ? around->pairs.size() : 0; i-- > 0 && !*count;)
        if (const Subst::Pair& q = around->pairs[i]; names(q.param) && q.type && q.type->kind == TyKind::Pack)
          *count = q.type->args.size();
    });
    return own;
  };
  const Span<const Ty*> made = lambdaTy->args;
  size_t others = 0; // (those of the code around the lambda)
  for (Decl* d : l->params)
    others += static_cast<ParamDecl*>(d)->isPack && !packOf(static_cast<ParamDecl*>(d), nullptr, nullptr);
  if (others == 0 || made.size() + others < l->params.size())
    return l->params;
  const std::optional<Subst> around = others > 1 ? lambdaInstanceSubst(lambdaTy) : std::nullopt;
  std::vector<Decl*> each;
  bool same = true;
  for (Decl* d : l->params)
  {
    auto* p = static_cast<ParamDecl*>(d);
    const bool ofOthers = p->isPack && !packOf(p, nullptr, nullptr);
    std::optional<size_t> count = 1;
    if (ofOthers)
    {
      count = others == 1 ? std::optional<size_t>(made.size() + 1 - l->params.size()) : std::nullopt;
      if (!count)
        packOf(p, around ? &*around : nullptr, &count);
      if (!count)
        return l->params;
      same = same && *count == 1;
    }
    for (size_t k = 0; k < *count; ++k)
    {
      if (each.size() == made.size())
        return l->params;
      if (!ofOthers || standsForAny(made[each.size()])) // (in the template's own walk the pack is open)
      {
        each.push_back(d);
        continue;
      }
      auto* one = instanceArena().make<ParamDecl>();
      one->kind = NodeKind::ParamDecl;
      one->token = p->token;
      one->file = p->file;
      one->parent = p->parent;
      one->flags = p->flags;
      one->type = p->type;
      one->name = p->name;
      each.push_back(one);
      same = false;
    }
  }
  if (same || each.size() != made.size())
    return l->params;
  return Span<Decl*>{instanceArena().array(each.data(), each.size()), uint32_t(each.size())};
}

auto GlobalScope::Impl::parameterCounts(const LambdaExpr* l, size_t slots, const Subst* s) -> std::vector<size_t>
{
  std::vector<size_t> counts(l->params.size(), 1);
  size_t packs = 0;
  for (Decl* d : l->params)
    packs += d->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(d)->isPack;
  size_t sum = 0;
  for (size_t i = 0; i < counts.size(); ++i)
  {
    if (l->params[i]->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(l->params[i])->isPack)
    {
      // (one alone is what the others leave)
      const Ty* t = packs > 1 ? declaredTypeOf(l->params[i], s, 0) : nullptr;
      if (packs > 1 ? !t || t->kind != TyKind::Pack : slots + 1 < counts.size())
        return {};
      counts[i] = t ? t->args.size() : slots + 1 - counts.size();
    }
    sum += counts[i];
  }
  return sum == slots ? counts : std::vector<size_t>{};
}

auto GlobalScope::Impl::calledParams(const FunctionDecl* f) -> Span<Decl*>
{
  const ClosureCall* c = closureCallOf(f);
  return c ? c->each : f->params;
}

auto GlobalScope::Impl::closureCallOf(const FunctionDecl* f) -> ClosureCall*
{
  if (!maybeClosureCall(f))
    return nullptr;
  std::lock_guard lock(closureCallMutex);
  auto it = closureCallsByDecl.find(f);
  return it == closureCallsByDecl.end() ? nullptr : it->second;
}

// Whether the headers of two function templates with as many parameters say no more than that: types alone, in both.
static bool plainHeaders(const FunctionDecl* a, const FunctionDecl* b)
{
  for (size_t i = 0; i < a->templateParams.size(); ++i)
    for (const auto* p = static_cast<const TemplateParamDecl*>(a->templateParams[i]); const FunctionDecl* f : {a, b})
      if (const auto* q = static_cast<const TemplateParamDecl*>(f->templateParams[i]); !q->isType || q->isPack != p->isPack || !q->innerParams.empty())
        return false;
  return true;
}

auto GlobalScope::Impl::sameFunction(FunctionDecl* a, FunctionDecl* b, bool anyScope) -> bool
{
  if (a == b)
    return true;
  // Two closures' call operators are two functions, whatever their types (`[](int) {...}` twice in
  // one overload set: ambiguous, as in C++).
  if (closureCallOf(a) || closureCallOf(b))
    return false;
  // A C function's static is its linkage, which a later extern declaration takes from a visible
  // static one (C11 6.2.2p4): MSVC 14.44's time.h defines time static inline, CTime.kpp declares
  // it extern "C", one function.
  uint32_t compared = isCFunction(a) && isCFunction(b) ? DF_Const | DF_Volatile | DF_RefQual : DF_Const | DF_Volatile | DF_RefQual | DF_Static;
  if (a->params.size() != b->params.size() || a->name.empty() || b->name.empty() || functionSymbol(a->name) != functionSymbol(b->name) || !sameNamePart(a->name.last(), b->name.last()) ||
      a->templateParams.size() != b->templateParams.size() || (a->flags & compared) != (b->flags & compared) || a->refQualifier != b->refQualifier)
    return false;
  // A function declared `extern "C"` and then defined without it is one C function (C++
  // [dcl.link] 5: the later declaration takes the earlier one's linkage), as Lua's
  // lua_getnresults is in lua.kpp and ldebug.kpp.
  if (!anyScope && !(isCFunction(a) && isCFunction(b)) && homeScope(a) != homeScope(b))
    return false;
  // Two definitions of one signature that constraints tell apart are two overloads (`requires A<T>`
  // and `requires B<T>`, `template<Small T>` and `template<SmallInt T>`), never one function
  // declared twice, whose first declaration a tie took.
  if (a->body && b->body && (constrained(a) || constrained(b)))
    return false;
  // Two definitions of a function template are two templates: one template defined twice is an
  // error, and their types may differ only where the comparison cannot tell (results that depend on
  // a value, `typename OnlyIf<sizeof(T) == 4, int>::type` against `== 8`), which made the second a
  // redeclaration of the first and its calls the first's. A `when` pair, one of them absent in the
  // configuration, stays one function.
  if (a->body && b->body && !a->templateParams.empty() && !b->templateParams.empty() && !a->when && !b->when)
    return false;
  const Ty* const type = matchedType(a);
  if (typeAs(b, a) != type)
    return false;
  // Nor are two of which one is a declaration and whose types do not tell all that they write: an expression of the template's parameters
  // says something else, the header's constants do, or the constraints ([temp.over.link] 5 to 7).
  Decl* const cls = owningClassOf(a);
  if (cls != owningClassOf(b) || (a->templateParams.empty() && effectiveParams(cls).empty()) ||
      (tellsAll(type) && plainHeaders(a, b) && !constrained(a) && !constrained(b) && !((writes(a) | writes(b)) & WRITES_Forming)))
    return true;
  const auto alike = [&](Words words) { return writtenDifference(a, cls, type, words) == writtenDifference(b, cls, type, words); };
  return alike(Words::Qualified) || alike(Words::Meant);
}

namespace
{
  // The names of a template's declaration as two declarations of it have them alike (writtenText): a template's or a
  // function's parameter by its position, a member of the class around it without the class (`Box<T>::size` outside it,
  // `This::size` or `size` in it), any other by its symbols, qualified or not.
  struct WrittenNames
  {
    void place(uint32_t symbol)
    {
      if (symbol != UINT32_MAX)
        places[symbol] = next;
      ++next;
    }

    void placeParams(Span<Decl*> params)
    {
      for (Decl* p : params)
        place(static_cast<TemplateParamDecl*>(p)->name);
    }

    std::string of(Node* n)
    {
      if (!n)
        return "-;";
      noteCalls(n);
      auto toldOf = [this](Node* part, std::string& out)
      {
        const Ty* t = told(part);
        out += t ? textOf(t) : "";
        return t != nullptr;
      };
      return writtenText(n, [this](const QualifiedName& q, std::string& out, std::unordered_set<const Node*>& seenTo) { add(q, out, seenTo); },
                         [this](uint32_t symbol) { place(symbol); }, told ? toldOf : std::function<bool(Node*, std::string&)>()) + ";";
    }

    // Notes the names in n of functions that the arguments of their calls may bring others for: `weigh` of `weigh(v)`, unqualified, whose
    // argument the parameters decide. C++ compares such a name as it is written, whatever it finds there ([temp.over.link] 5).
    void noteCalls(Node* n)
    {
      if (!declared)
        return;
      std::unordered_set<uint32_t> own; // (the parameters of a requires-expression or a lambda in n)
      forEachNode(n, [&](Node* x)
      {
        if (x->kind == NodeKind::ParamDecl)
          own.insert(static_cast<ParamDecl*>(x)->name);
      });
      forEachNode(n, [&](Node* x)
      {
        auto* call = x->kind == NodeKind::CallExpr ? static_cast<CallExpr*>(x) : nullptr;
        const QualifiedName* q = call && call->callee->kind == NodeKind::NameExpr ? &static_cast<NameExpr*>(call->callee)->name : nullptr;
        if (!q || !q->alone() || q->last().special || places.count(q->last().symbol))
          return;
        bool decided = false;
        const auto look = [&](Node* y)
        {
          const QualifiedName* name = y->kind == NodeKind::NameExpr    ? &static_cast<NameExpr*>(y)->name
                                      : y->kind == NodeKind::NamedType ? &static_cast<NamedType*>(y)->name
                                                                       : nullptr;
          decided = decided || (y->kind == NodeKind::ThisExpr && ofTemplate) || (name && (ofParameter(*name) || (name->alone() && own.count(name->last().symbol))));
        };
        for (Expr* argument : call->args)
          forEachNode(argument, look);
        const Decl* const named = decided ? declared(*q) : nullptr; // (`Size(v)` of a type is a conversion)
        if (decided && (!named || named->kind == NodeKind::FunctionDecl))
          byArgument.insert(q);
      });
    }

    // Whether q begins with a parameter's name, or with the name of the class template around the declaration.
    bool ofParameter(const QualifiedName& q)
    {
      return !q.global && !q.typeQualifier && !q.empty() && (places.count(q.parts[0].symbol) || (ofTemplate && isClass(q.parts[0])));
    }

    // What told says that a node is, as the text of a name that stands for a type; a pack is its elements, one after another.
    static std::string textOf(const Ty* t)
    {
      if (t->kind != TyKind::Pack)
        return std::to_string(uint64_t(NodeKind::NamedType)) + " =" + std::to_string(uintptr_t(t)) + " ";
      std::string out;
      for (const Ty* element : t->args)
        out += textOf(element);
      return out;
    }

    // (`Row<Xs..., U>` in a class made for two types Xs has three arguments, as the Row<i32, i8, T> that it is)
    size_t argumentCount(const NamePart& part)
    {
      size_t count = 0;
      for (Node* a : part.templateArgs)
      {
        const Ty* t = told && a->kind == NodeKind::PackType ? told(a) : nullptr;
        count += t && t->kind == TyKind::Pack ? t->args.size() : 1;
      }
      return count;
    }

    std::string ofParams(Span<Decl*> params, size_t first)
    {
      std::string out;
      for (size_t i = first; i < params.size(); ++i)
      {
        auto* p = static_cast<TemplateParamDecl*>(params[i]);
        out += std::string(p->isType ? "type" : "value") + (p->isPack ? "..." : "") + std::to_string(p->innerParams.size());
        if (!p->innerParams.empty()) // (`template <typename X, X V> class Op`: names of its own)
        {
          const auto around = places;
          placeParams(p->innerParams);
          out += ofParams(p->innerParams, 0);
          places = around;
        }
        out += of(p->valueType);
      }
      return out;
    }

    // Whether the type written as n says something that t, the type that it is, does not tell: an expression of the parameters, whatever its
    // type is (`decltype(void(v.count))`), or a member of one that an alias template leaves out (`std::VoidT<typename T::Own>`).
    bool saysMore(Node* n, const Ty* t)
    {
      const std::function<bool(const Ty*)> holdsMember = [&](const Ty* part)
      { return part && (part->kind == TyKind::DependentMember || holdsMember(part->inner) || std::any_of(part->args.begin(), part->args.end(), holdsMember)); };
      const bool told = holdsMember(t);
      bool more = false;
      const auto inOperand = [&](Node* x)
      {
        more = more || (x->kind == NodeKind::ThisExpr && ofTemplate) || (x->kind == NodeKind::NameExpr && ofParameter(static_cast<NameExpr*>(x)->name)) ||
               (x->kind == NodeKind::NamedType && ofParameter(static_cast<NamedType*>(x)->name));
      };
      if (n)
        forEachNode(n, [&](Node* x)
        {
          if (Expr* operand = x->kind == NodeKind::DecltypeType ? static_cast<DecltypeType*>(x)->expr : nullptr)
            forEachNode(operand, inOperand);
          else if (const auto* q = x->kind == NodeKind::NamedType && !told ? &static_cast<NamedType*>(x)->name : nullptr)
            more = more || (q->parts.size() > 1 && ofParameter(*q));
        });
      return more;
    }

    bool isClass(const NamePart& part)
    {
      if (part.symbol == thisType)
        return true;
      if (part.special || part.symbol != className)
        return false;
      if (part.templateArgs.empty())
        return true; // (the class's injected name)
      if (part.templateArgs.size() != classArguments.size())
        return false;
      for (size_t i = 0; i < part.templateArgs.size(); ++i)
        if (of(part.templateArgs[i]) != classArguments[i])
          return false;
      return true;
    }

    void add(const QualifiedName& q, std::string& out, std::unordered_set<const Node*>& seenTo)
    {
      size_t from = 0;
      for (size_t i = 0; i + 1 < q.parts.size(); ++i)
        if (isClass(q.parts[i]))
          from = i + 1;
      // (a class or an enumeration that qualifies it, by what it is: `X::COUNT` in a class made for Host is `Host::COUNT`)
      const Ty* around = nullptr;
      for (size_t n = told && from == 0 && !q.typeQualifier ? q.parts.size() : 0; !around && n > 1;)
      {
        NamedType qualifier{};
        qualifier.kind = NodeKind::NamedType;
        qualifier.name = q;
        qualifier.name.parts.count = uint32_t(--n);
        if ((around = told(&qualifier)))
          from = n;
      }
      if (around)
        out += "=" + std::to_string(uintptr_t(around)) + " ";
      // (a name of a namespace's by its declaration, however it is qualified: `LIMIT` after `using lib::LIMIT;` is `lib::LIMIT`, and
      // `Box<T>::of` there `lib::Box<T>::of`)
      size_t known = from;
      while (known + 1 < q.parts.size() && !q.parts[known].hasTemplateArgs)
        ++known;
      QualifiedName upTo = q;
      upTo.parts.count = uint32_t(known + 1);
      const bool byName = byArgument.count(&q) != 0;
      const Decl* const named = around || byName || !declared ? nullptr : declared(upTo);
      if (named)
        from = known;
      else if (byName)
        out += "~ ";
      else if (qualified && q.global && from == 0)
        out += ":: ";
      for (size_t i = 0; i < from; ++i)
        for (Node* a : q.parts[i].templateArgs)
          seenTo.insert(a);
      for (size_t i = from; i < q.parts.size(); ++i)
      {
        const NamePart& part = q.parts[i];
        const bool alone = i == 0 && !part.special && !q.global;
        auto placed = alone ? places.find(part.symbol) : places.end();
        if (placed != places.end())
          out += "$" + std::to_string(placed->second);
        else if (const Ty* argument = alone ? argumentOf(part.symbol) : nullptr)
          out += "=" + std::to_string(uintptr_t(argument));
        else if (named && i == known)
          out += "@" + std::to_string(uintptr_t(named));
        else if (qualified || i + 1 == q.parts.size() || !part.templateArgs.empty())
          out += "#" + std::to_string(part.symbol) + "," + std::to_string(part.special) + "," + std::to_string(part.opToken);
        else
          continue;
        out += part.hasTemplateArgs ? "<" + std::to_string(argumentCount(part)) + " " : " ";
      }
    }

    const Ty* argumentOf(uint32_t symbol) const
    {
      if (arguments)
        for (const Subst::Pair& p : arguments->pairs)
          if (p.param && p.param->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(p.param)->name == symbol)
            return p.type;
      return nullptr;
    }

    uint32_t thisType = UINT32_MAX;
    uint32_t className = UINT32_MAX - 1;
    bool ofTemplate = false; // (its class is a template's)
    bool qualified = true;
    const Subst* arguments = nullptr; // (its class's parameters as the types of an instance: writtenAlike)
    std::function<const Decl*(const QualifiedName&)> declared; // (what another name names, for one that says it by its declaration)
    std::function<const Ty*(Node*)> told; // (what a type, a name or a literal is, for one that says it by that: writtenText)
    std::vector<std::string> classArguments;
    std::unordered_map<uint32_t, uint32_t> places;
    std::unordered_set<const QualifiedName*> byArgument; // (noteCalls)
    uint32_t next = 0;
  };
}

auto GlobalScope::Impl::writtenConstraint(Span<Decl*> params, size_t first, const Expr* clause, bool qualified) -> std::string
{
  WrittenNames names;
  names.qualified = qualified;
  names.placeParams(params);
  std::string constraints = names.ofParams(params, first); // (their constraints before the clause, as they are written)
  return constraints + names.of(const_cast<Expr*>(clause));
}

auto GlobalScope::Impl::namedInText(const QualifiedName& q, Decl* d, const LocalStack& names) -> const Decl*
{
  const Lookup l = throughNamespaceUsing(lookupQualified(q, lexicalScopeOf(d), &names, 0), 0);
  return l.found == Found::Dependent ? nullptr : l.decl;
}

auto GlobalScope::Impl::toldInText(Node* n, const TypeContext& ctx) -> const Ty*
{
  const Ty* t = nullptr;
  if (n->kind == NodeKind::LiteralExpr)
  {
    t = templateArgument(n, nullptr, ctx, 0);
    return t && t->kind == TyKind::Value ? t : nullptr;
  }
  if (n->kind == NodeKind::NameExpr)
  {
    // (`X()`, whose X is a class, a number type or a parameter that has an argument)
    const QualifiedName& name = static_cast<NameExpr*>(n)->name;
    Decl* const named = lookupQualified(name, ctx, 0).decl;
    if (!named)
      return name.alone() ? builtinByName(name.last().symbol) : nullptr;
    if (named->kind == NodeKind::TemplateParamDecl && !name.qualified())
      t = ctx.subst ? ctx.subst->find(named) : nullptr;
    else if (named->kind == NodeKind::ClassDecl || named->kind == NodeKind::EnumDecl || named->kind == NodeKind::UsingAliasDecl)
    {
      NamedType written{};
      written.kind = NodeKind::NamedType;
      written.token = n->token;
      written.name = name;
      t = convertType(&written, ctx, 0);
    }
  }
  else
    t = convertType(static_cast<Type*>(n), ctx, 0);
  return t && tellsAll(t) ? t : nullptr;
}

auto GlobalScope::Impl::withComputedNamed(const Ty* t, Node* n, Decl* d, const Subst& s, Decl* of) -> const Ty*
{
  t = asPattern(t);
  if (t && !mentionsUnknown(t))
    return t;
  LocalStack own = namesAround(d);
  for (Decl* p : d->templateParams)
    own.push(static_cast<TemplateParamDecl*>(p)->name, p);
  Subst arguments; // (a pack that is another template's, whole, as that one)
  for (const Subst::Pair& q : s.pairs)
  {
    const Ty* only = q.type && q.type->kind == TyKind::Pack && q.type->args.size() == 1 ? q.type->args[0] : nullptr;
    arguments.pairs.push_back({q.param, isPackParam(only) ? only : q.type});
  }
  WrittenNames names;
  names.declared = [&](const QualifiedName& q) { return namedInText(q, d, own); };
  // The type that stands for value, which is computed in ctx (in an expansion's pattern, for one of its elements). The types that it
  // names are what they are there: `sizeof(U)` with an Opt<T> for U is the `sizeof(Opt<T>)` that another template writes.
  auto computed = [&](Node* value, const TypeContext& ctx, const std::string& place) -> const Ty*
  {
    names.arguments = ctx.subst;
    names.told = [&](Node* w) { return toldInText(w, ctx); };
    return types.dependentMember(types.param(of), symbols.intern("<" + names.of(value) + place + ">"));
  };
  // place: which part of written's type this is, where written says no more of it.
  auto name = [&](auto& self, const Ty* part, Node* written, const TypeContext& ctx, const std::string& place, int depth) -> const Ty*
  {
    if (part && !mentionsUnknown(part))
      return part;
    Node* expansion = part && part->kind == TyKind::Pack && written->kind == NodeKind::PackType ? written : nullptr; // (its elements)
    if (written->kind == NodeKind::PackType)
      written = static_cast<PackType*>(written)->pattern;
    if (!part || !part->isKnown() || depth > 16)
      return part && part->isExpansion ? types.expansion(computed(written, ctx, place)) : computed(written, ctx, place);
    if (written->kind == NodeKind::ConstType)
      written = static_cast<ConstType*>(written)->inner;
    Node* inner = written->kind == NodeKind::PointerType && part->kind == TyKind::Pointer ? static_cast<PointerType*>(written)->pointee
                : written->kind == NodeKind::LRefType && part->kind == TyKind::LRef       ? static_cast<LRefType*>(written)->referenced
                : written->kind == NodeKind::RRefType && part->kind == TyKind::RRef       ? static_cast<RRefType*>(written)->referenced
                : written->kind == NodeKind::ArrayType && part->kind == TyKind::Array     ? static_cast<ArrayType*>(written)->element
                                                                                          : nullptr;
    Node* bound = written->kind == NodeKind::ArrayType && part->computedBound() ? static_cast<ArrayType*>(written)->size : nullptr;
    // (the class template's own name, no alias's, whose arguments are other ones)
    const QualifiedName* q = part->kind == TyKind::Class && written->kind == NodeKind::NamedType ? &static_cast<NamedType*>(written)->name : nullptr;
    const Span<Node*> args = expansion                                                            ? Span<Node*>{&expansion, 1}
                             : bound                                                              ? Span<Node*>{&bound, 1}
                             : q && q->last().hasTemplateArgs && names.declared(*q) == part->decl ? q->last().templateArgs
                                                                                                  : Span<Node*>{};
    std::vector<const Ty*> parts;
    auto unwritten = [&](size_t count) // (of a class around the template, or a default)
    {
      while (parts.size() < count)
        parts.push_back(self(self, part->args[parts.size()], written, ctx, place + "#" + std::to_string(parts.size()), depth + 1));
    };
    auto add = [&](Node* argument, const TypeContext& in)
    {
      if (parts.size() < part->args.size())
        parts.push_back(self(self, part->args[parts.size()], argument, in, place, depth + 1));
    };
    if (q && !args.empty())
      unwritten(std::min(enclosingArgCount(part->decl), part->args.size()));
    for (Node* a : args)
    {
      if (a->kind != NodeKind::PackType)
      {
        add(a, ctx);
        continue;
      }
      Type* pattern = static_cast<PackType*>(a)->pattern;
      const Ty* whole = isBarePack(pattern) ? convertType(pattern, ctx, 0) : nullptr;
      if (whole && whole->kind == TyKind::Pack)
        for (size_t i = 0; i < whole->args.size(); ++i)
          add(pattern, ctx);
      else
        forEachElement(pattern, ctx, [&](const TypeContext& element) { add(pattern, element); });
    }
    unwritten(part->args.size());
    return types.withParts(part, !part->inner ? nullptr : self(self, part->inner, inner ? inner : written, ctx, inner ? place : place + "#", depth + 1),
                           Span<const Ty*>{parts.data(), uint32_t(parts.size())});
  };
  return name(name, t, n, contextOf(d, own, &arguments), "", 0);
}

auto GlobalScope::Impl::writtenAlike(FunctionDecl* a, const Subst* ofA, FunctionDecl* b, const Subst* ofB, bool results) -> bool
{
  auto isConstrained = [](const FunctionDecl* f)
  {
    return f->requiresClause || std::any_of(f->templateParams.begin(), f->templateParams.end(), [](Decl* p)
                                            { return static_cast<TemplateParamDecl*>(p)->isType && static_cast<TemplateParamDecl*>(p)->valueType; });
  };
  // (its type, where that does not tell a parameter's or its result)
  auto open = [](const Ty* t) { return !tellsAll(t); };
  auto untold = [&](FunctionDecl* f, const Subst* of) -> const Ty*
  {
    const Ty* t = f->templateParams.empty() ? nullptr : declaredTypeOf(f, of && !of->pairs.empty() ? of : nullptr, 0);
    if (!t || t->kind != TyKind::Function || t->args.size() != f->params.size())
      return nullptr;
    return std::any_of(t->args.begin(), t->args.end(), open) || (results && open(t->inner)) ? t : nullptr;
  };
  const Ty* const typeOfA = untold(a, ofA);
  const Ty* const typeOfB = untold(b, ofB);
  if (!isConstrained(a) && !isConstrained(b) && !typeOfA && !typeOfB)
    return true;
  if (a->templateParams.size() != b->templateParams.size() || !a->requiresClause != !b->requiresClause)
    return false;
  auto written = [&](FunctionDecl* f, const Subst* of, const Ty* type)
  {
    LocalStack locals = constraintLocals(f, true);
    const TypeContext ctx = contextOf(f, locals, of);
    WrittenNames names;
    names.arguments = of;
    names.declared = [&](const QualifiedName& q) { return namedInText(q, f, locals); };
    // (what f's own parameters decide is compared by its words, in which they are placed)
    names.told = [&](Node* n)
    {
      const Ty* t = toldInText(n, ctx);
      return t && !types.isDependent(t) ? t : nullptr;
    };
    names.placeParams(f->templateParams);
    for (Decl* p : f->params)
      names.place(static_cast<ParamDecl*>(p)->name);
    std::string out;
    for (Decl* p : f->templateParams)
      if (static_cast<TemplateParamDecl*>(p)->isType) // (a constant's type is compared in the instance: Walker::withUsingOverloads)
        out += names.of(static_cast<TemplateParamDecl*>(p)->valueType);
    out += names.of(f->requiresClause);
    if (type && results && open(type->inner))
      out += "=" + names.of(f->trailingReturn ? f->trailingReturn : f->returnType ? f->returnType : f->name.last().convType);
    for (size_t i = 0; type && i < f->params.size(); ++i)
      if (open(type->args[i]))
        out += std::to_string(i) + ":" + names.of(static_cast<ParamDecl*>(f->params[i])->type);
    return out;
  };
  return written(a, ofA, typeOfA) == written(b, ofB, typeOfB);
}

auto GlobalScope::Impl::writtenDifference(FunctionDecl* f, Decl* cls, const Ty* type, Words words) -> std::string
{
  // (a definition outside the class has the class's parameters before its own: typeAs)
  Span<Decl*> shared = cls ? effectiveParams(cls) : Span<Decl*>{};
  const bool outside = cls && f->parent != cls;
  const size_t first = outside ? std::min(shared.size(), f->templateParams.size()) : 0;
  WrittenNames names;
  names.qualified = words != Words::LastParts;
  names.thisType = symThisType;
  names.ofTemplate = !shared.empty();
  if (!outside)
    names.placeParams(shared);
  names.placeParams(f->templateParams);
  if (auto* c = cls && cls->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(cls) : nullptr; c && !c->name.empty())
  {
    // The class's own arguments: a definition's qualifier writes them, a specialization's name, and a template's are its parameters.
    std::vector<std::string> arguments;
    const NamePart* self = outside && f->name.parts.size() > 1 ? &f->name.parts[f->name.parts.size() - 2] : &c->name.last();
    for (Node* a : self->templateArgs)
      arguments.push_back(names.of(a));
    if (!outside && self->templateArgs.empty())
      for (size_t i = shared.size() - c->templateParams.size(); i < shared.size(); ++i)
        arguments.push_back(std::to_string(uint32_t(NodeKind::NamedType)) + " $" + std::to_string(i) + " ;");
    names.className = c->name.last().symbol;
    names.classArguments = std::move(arguments);
  }
  for (Decl* p : f->params)
    names.place(static_cast<ParamDecl*>(p)->name);
  LocalStack locals = words == Words::Meant ? constraintLocals(f, true) : LocalStack(f);
  const TypeContext ctx = contextOf(f, locals, nullptr);
  if (words == Words::Meant)
  {
    names.declared = [&](const QualifiedName& q) { return namedInText(q, f, locals); };
    names.told = [&](Node* n)
    {
      const Ty* t = toldInText(n, ctx);
      return t && !types.isDependent(t) && !names.saysMore(n, t) ? t : nullptr;
    };
  }
  std::string out = names.ofParams(f->templateParams, first);
  Expr* clause = f->requiresClause;
  if (f->classRequires)
    clause = f->classRequires == 2 ? static_cast<BinaryExpr*>(clause)->rhs : nullptr;
  out += names.of(clause);
  const bool known = type && type->kind == TyKind::Function && type->args.size() == f->params.size();
  auto add = [&](Type* written, const Ty* t)
  {
    if (!t || !tellsAll(t) || names.saysMore(written, t))
      out += names.of(written);
  };
  add(f->trailingReturn ? f->trailingReturn : f->returnType ? f->returnType : f->name.last().convType, known ? type->inner : nullptr);
  for (size_t i = 0; i < f->params.size(); ++i)
    add(static_cast<ParamDecl*>(f->params[i])->type, known ? type->args[i] : nullptr);
  return out;
}

auto GlobalScope::Impl::definesDeclaration(FunctionDecl* def, FunctionDecl* declaration, Decl* cls) -> bool
{
  // (A plain function's type tells it from its overloads, but for the library's types in the C++ that the converter reads,
  // which has none of the library: `void put(const std::vector<int>&)` beside `void put(const std::vector<std::string>&)`.
  // Until 2026-12-22 the first definition of the two was both declarations', which took the default arguments of both.)
  if (def == declaration)
    return true;
  // (Until 2026-12-29 the first definition of the two was both's: where `template <typename T> i32 Kind::make()` was defined before `i32
  // Kind::make()`, a constant's call of the plain one ran the template's body.)
  if (!headerFits(def, declaration, cls))
    return false;
  if (def->templateParams.empty() && !mentionsUnknown(matchedType(declaration)))
    return true;
  const uint32_t special = DF_Constructor | DF_Destructor | DF_Conversion;
  std::vector<FunctionDecl*> others;
  auto consider = [&](Decl* d)
  {
    auto* other = d && d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d) : nullptr;
    const uint32_t compared = DF_Const | DF_Volatile | special;
    if (other && other != declaration && other != def && !other->body && other->params.size() == declaration->params.size() &&
        other->templateParams.size() == declaration->templateParams.size() && other->refQualifier == declaration->refQualifier &&
        (other->flags & compared) == (declaration->flags & compared) && typeAs(def, other) == matchedType(other))
      others.push_back(other);
  };
  uint32_t symbol = functionSymbol(declaration->name);
  if (!cls)
    forEachDeclarationOf(declaration, symbol, consider);
  else if ((declaration->flags & special) || symbol == UINT32_MAX) // (no entries of the class's scope)
  {
    if (cls->kind == NodeKind::ClassDecl)
      for (Decl* m : static_cast<ClassDecl*>(cls)->members)
        consider(m);
  }
  else if (const std::vector<Entry>* entries = cls->ownScope ? cls->ownScope->find(symbol) : nullptr)
    for (const Entry& e : *entries)
      consider(e.decl);
  if (others.empty())
    return true;
  const Ty* type = matchedType(declaration);
  for (Words words : {Words::Qualified, Words::Meant, Words::LastParts})
  {
    std::string written = writtenDifference(def, cls, type, words);
    bool own = writtenDifference(declaration, cls, type, words) == written;
    bool another = std::any_of(others.begin(), others.end(), [&](FunctionDecl* o) { return writtenDifference(o, cls, type, words) == written; });
    if (own || another)
      return own && (words != Words::LastParts || !another); // (two whose names' last parts are alike are two functions)
  }
  return false;
}

auto GlobalScope::Impl::definesAgain(FunctionDecl* a, FunctionDecl* b, Decl* cls) -> bool
{
  const uint32_t compared = DF_Const | DF_Volatile | DF_Constructor | DF_Destructor | DF_Conversion;
  if (a->params.size() != b->params.size() || (a->flags & compared) != (b->flags & compared) || a->refQualifier != b->refQualifier)
    return false;
  if (cls && (a->parent == cls || b->parent == cls))
  {
    // (defined in its class and again outside it; a specialization for one instance is none of the template's member)
    FunctionDecl* outside = a->parent == cls ? b : a;
    FunctionDecl* inside = a->parent == cls ? a : b;
    return outside->parent != cls && !(outside->flags & DF_Specialization) && typeAs(outside, inside) == matchedType(inside) &&
           definesDeclaration(outside, inside, cls);
  }
  if (a->templateParams.size() != b->templateParams.size() || (a->flags & DF_Specialization) != (b->flags & DF_Specialization))
    return false;
  Subst of; // the class's arguments, of a specialization for one instance
  if ((a->flags & DF_Specialization) && !effectiveParams(cls).empty())
  {
    auto instance = [&](FunctionDecl* f)
    {
      TokenScope tokenScope(f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view());
      return specializedClassOf(f);
    };
    const Ty* written = instance(a);
    if (!written || written != instance(b))
      return false;
    of = substFor(written);
  }
  Subst alike = of; // (b's own parameters as a's)
  for (size_t i = 0; i < b->templateParams.size(); ++i)
    alike.pairs.push_back({b->templateParams[i], types.param(a->templateParams[i])});
  const Ty* type = declaredTypeOf(a, of.empty() ? nullptr : &of, 0);
  const Ty* other = declaredTypeOf(b, of.empty() ? nullptr : &of, 0);
  if (!a->templateParams.empty())
  {
    type = settledType(type);
    other = settledType(substitute(other, alike));
  }
  return type && type == other && writtenDifference(a, cls, type, Words::Qualified) == writtenDifference(b, cls, type, Words::Qualified);
}

auto GlobalScope::Impl::repeatedFunctions(std::vector<FunctionDecl*>& definitions, const std::vector<FunctionDecl*>& templates, Decl* cls, Repeats& out)
  -> void
{
  std::stable_sort(definitions.begin(), definitions.end(), declaredBefore);
  std::map<std::vector<const void*>, FunctionDecl*> specialized; // by the template and its arguments
  for (size_t i = 0; i < definitions.size(); ++i)
  {
    FunctionDecl* g = definitions[i];
    if (!isFunctionSpecialization(g))
    {
      for (size_t k = 0; k < i; ++k)
        if (!isFunctionSpecialization(definitions[k]) && definesAgain(definitions[k], g, cls))
        {
          out.emplace(g, definitions[k]);
          break;
        }
      continue;
    }
    for (FunctionDecl* t : templates)
    {
      Subst args;
      if (!specializationMatches(t, g, nullptr, &args) || (templates.size() > 1 && specializesAnother(t, g)))
        continue;
      std::vector<const void*> of{t, g->filePrivate ? g->file : nullptr};
      if (cls)
        for (Decl* p : effectiveParams(cls))
          of.push_back(args.find(p));
      for (Decl* p : t->templateParams)
        of.push_back(args.find(p));
      if (auto [first, added] = specialized.try_emplace(std::move(of), g); !added)
        out.emplace(g, first->second);
      break;
    }
  }
}

// Whether g defines a function of the program that no condition may leave out (definedBefore).
static bool definesFunction(const FunctionDecl* g)
{
  return g->body && !g->when && !g->condition && !(g->flags & DF_Friend) && g->file && !g->file->isImported && !g->name.empty();
}

auto GlobalScope::Impl::repeatedMembers(Scope* cls, Repeats& out) -> void
{
  // (constructors, destructors and conversion functions have no symbol)
  auto nameOf = [&](const FunctionDecl* g)
  {
    return uint64_t(functionSymbol(g->name)) << 32 | (g->flags & (DF_Constructor | DF_Destructor | DF_Conversion));
  };
  struct OfName
  {
    std::vector<FunctionDecl*> definitions, templates;
  };
  std::unordered_map<uint64_t, OfName> names;
  for (FunctionDecl* g : cls->outOfLineMembers)
    if (definesFunction(g))
      names[nameOf(g)].definitions.push_back(g);
  if (names.empty())
    return;
  if (cls->owner && cls->owner->kind == NodeKind::ClassDecl)
    for (Decl* m : static_cast<ClassDecl*>(cls->owner)->members)
    {
      auto* g = m && m->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(m) : nullptr;
      auto of = g && !g->name.empty() ? names.find(nameOf(g)) : names.end();
      if (of == names.end())
        continue;
      if (!g->templateParams.empty())
        of->second.templates.push_back(g);
      // (one that is no template, in a class that is none, is checkDefinedOnce's)
      if (definesFunction(g) && (!g->templateParams.empty() || !effectiveParams(cls->owner).empty()))
        of->second.definitions.push_back(g);
    }
  for (auto& [name, of] : names)
    if (of.definitions.size() > 1)
      repeatedFunctions(of.definitions, of.templates, cls->owner, out);
}

auto GlobalScope::Impl::repeatedSpecializations(const std::vector<Entry>& entries, Repeats& out) -> void
{
  auto nameOf = [](const Decl* d) -> const QualifiedName*
  {
    return !d ? nullptr : d->kind == NodeKind::ClassDecl ? &static_cast<const ClassDecl*>(d)->name
         : d->kind == NodeKind::VariableDecl             ? &static_cast<const VariableDecl*>(d)->name
                                                         : nullptr;
  };
  Decl* primary = nullptr;
  std::vector<Decl*> definitions;
  for (const Entry& e : entries)
  {
    const QualifiedName* name = nameOf(e.decl);
    if (!name || name->parts.size() != 1 || e.decl->when || !e.decl->file || e.decl->file->isImported)
      continue;
    if (!name->last().hasTemplateArgs)
      primary = !e.decl->templateParams.empty() && !primary ? e.decl : primary;
    else if (e.decl->kind != NodeKind::ClassDecl || static_cast<ClassDecl*>(e.decl)->isDefinition)
      definitions.push_back(e.decl);
  }
  if (!primary || definitions.size() < 2)
    return;
  std::stable_sort(definitions.begin(), definitions.end(), declaredBefore);
  struct Kept
  {
    Decl* d;
    std::vector<const Ty*> args;
    std::vector<bool> written; // (those compared as they are written)
  };
  std::unordered_map<std::string, std::vector<Kept>> alike;
  auto what = [](const Ty* t) { return "=" + (t->kind == TyKind::Value ? std::string() : std::to_string(reinterpret_cast<uintptr_t>(t))) + ";"; }; // (values: sameArgumentFor)
  for (Decl* d : definitions)
  {
    TokenScope tokenScope(d->file->tokens, d->file->text);
    LocalStack own(d);
    Subst ownParams;
    WrittenNames names;
    names.qualified = true;
    names.placeParams(d->templateParams);
    for (Decl* p : d->templateParams)
    {
      own.push(static_cast<TemplateParamDecl*>(p)->name, p);
      ownParams.pairs.push_back({p, types.param(p)});
    }
    Expr* clause = d->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(d)->requiresClause : static_cast<VariableDecl*>(d)->requiresClause;
    std::string text = std::to_string(uint32_t(d->kind)) + (d->filePrivate ? "private " + std::to_string(d->file->index) + " " : std::string()) +
                       names.ofParams(d->templateParams, 0) + names.of(clause);
    TypeContext ctx = contextOf(d, own, nullptr);
    Kept kept{d, {}, {}};
    EarlierArguments earlier;
    bool known = true;
    Span<Node*> written = nameOf(d)->last().templateArgs;
    for (size_t i = 0; known && i < written.size(); ++i)
    {
      // An argument that its parameters decide is compared as it is written, its parameters by their places, any other by what it
      // is: `Map<f64, N>` and `Map<double, M>` are one, `Has<T, std::void_t<typename T::a>>` and one of `typename T::b` are two.
      const Ty* t = templateArgument(written[i], parameterFor(primary, i), ctx, 0, earlier.get());
      kept.written.push_back(written[i] && (written[i]->kind == NodeKind::PackType || mentionsBound(written[i], ownParams)));
      known = kept.written.back() || (t && t->isKnown() && !mentionsUnknown(t));
      text += kept.written.back() ? names.of(written[i]) : known ? what(t) : std::string();
      earlier.add(parameterFor(primary, i), t);
      kept.args.push_back(t);
    }
    if (!known)
      continue;
    if (d->templateParams.empty()) // (`Kind<f64>` beside `Kind<f64, 3>` of a template whose N is 3 by default)
    {
      appendDefaultPatterns(primary, kept.args, 0);
      for (size_t i = written.size(); i < kept.args.size(); ++i)
        text += what(kept.args[i]);
    }
    std::vector<Kept>& before = alike[text];
    auto first = std::find_if(before.begin(), before.end(), [&](const Kept& k)
    {
      Subst params; // (d's as k's)
      for (size_t i = 0; i < d->templateParams.size(); ++i)
        params.pairs.push_back({d->templateParams[i], types.param(k.d->templateParams[i])});
      bool same = k.args.size() == kept.args.size();
      for (size_t i = 0; same && i < k.args.size(); ++i)
      {
        const Ty *a = k.args[i], *b = kept.args[i];
        if (i >= kept.written.size() || !kept.written[i])
          same = sameArgumentFor(parameterFor(primary, i), a, b);
        else if (k.d->file != d->file && a && b && a->isKnown() && b->isKnown()) // (a file's private name is another in another file)
          same = a == substitute(b, params);
      }
      return same;
    });
    if (first != before.end())
      out.emplace(d, first->d);
    else
      before.push_back(std::move(kept));
  }
}

auto GlobalScope::Impl::definedBefore(Decl* d) -> const Decl*
{
  RecordInto none(nullptr); // (as Walker::checkDefinedOnce)
  std::array<const void*, 3> where{}; // what the answer is of: a class, or the entries of a name
  auto* f = d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d) : nullptr;
  Scope* cls = nullptr;
  Lookup l;
  if (f)
  {
    Scope* home = homeScope(f);
    if (home && home->kind != ScopeKind::Namespace)
      where[0] = cls = home;
    else
    {
      // (what forEachDeclarationOf goes over: another file's private names are not among them)
      Scope* lexical = lexicalScopeOf(f);
      size_t i = 0;
      for (Scope* s : {audienceHome(f), lexical, lexical && lexical->privateTo ? lexical->parent : nullptr})
        where[i++] = s ? s->find(functionSymbol(f->name)) : nullptr;
    }
  }
  else
  {
    const QualifiedName& name = d->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(d)->name : static_cast<VariableDecl*>(d)->name;
    if (lookupAtDeclaration(d, name.last().symbol, l, 0, false))
      where[0] = l.overloads;
  }
  if (where == std::array<const void*, 3>{})
    return nullptr;
  auto find = [&](const Repeats& repeats) -> const Decl*
  {
    auto it = repeats.find(d);
    return it == repeats.end() ? nullptr : it->second;
  };
  {
    std::lock_guard lock(repeatsMutex);
    if (auto it = repeatsOf.find(where); it != repeatsOf.end())
      return find(*it->second);
  }
  // (without the lock: what it types may wait for another thread's walk, which may ask this)
  auto repeats = std::make_unique<Repeats>();
  if (cls)
    repeatedMembers(cls, *repeats);
  else if (!f)
    repeatedSpecializations(*l.overloads, *repeats);
  else
  {
    std::vector<FunctionDecl*> definitions, templates;
    forEachDeclarationOf(f, functionSymbol(f->name), [&](Decl* other)
    {
      auto* g = other && other->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(other) : nullptr;
      if (g && !g->templateParams.empty())
        templates.push_back(g);
      else if (g && isFunctionSpecialization(g) && definesFunction(g))
        definitions.push_back(g);
    });
    if (definitions.size() > 1)
      repeatedFunctions(definitions, templates, nullptr, *repeats);
  }
  std::lock_guard lock(repeatsMutex);
  return find(*repeatsOf.try_emplace(where, std::move(repeats)).first->second);
}

// Whether t names a member of a class that is no longer dependent and has no such member (what
// substitute leaves of `typename OnlyIf<false, int>::type`), or a member of a type that is no class
// (`typename T::type` with T = int): a substitution failure.
auto GlobalScope::Impl::namesMissingMember(const Ty* t, int depth) -> bool
{
  if (!t || depth > 16)
    return false;
  if (t->kind == TyKind::DependentMember && t->inner && t->inner->kind == TyKind::Class && !types.isDependent(t->inner) &&
      std::all_of(t->inner->args.begin(), t->inner->args.end(), [](const Ty* a) { return a && a->isKnown(); }))
    return true;
  if (t->kind == TyKind::DependentMember && t->inner && t->inner->isKnown() && t->inner->kind != TyKind::Class && t->inner->kind != TyKind::Enum &&
      t->inner->kind != TyKind::Pack && !types.isDependent(t->inner) && !mentionsUnknown(t->inner))
    return true;
  if (namesMissingMember(t->inner, depth + 1))
    return true;
  for (const Ty* a : t->args)
    if (namesMissingMember(a, depth + 1))
      return true;
  return false;
}

// Whether f's result or a parameter's type, as written, has a decltype (`-> decltype(t.size())`,
// `decltype(T::value)* = nullptr`), which typing under the deduced arguments may find does not form.
static bool signatureHasDecltype(const FunctionDecl* f)
{
  bool found = false;
  auto look = [&](Type* t) {
    if (t && !found)
      forEachNode(t, [&](Node* n) { found = found || (n->kind == NodeKind::DecltypeType && !static_cast<DecltypeType*>(n)->isAuto); });
  };
  look(f->returnType);
  look(f->trailingReturn);
  for (Decl* p : f->params)
    if (p && p->kind == NodeKind::ParamDecl)
      look(static_cast<ParamDecl*>(p)->type);
  return found;
}

// Whether f's result or a parameter's type, as written, names a type trait isTrait says is one (`std::EnableIf<std::
// isFloatingPoint<T>, bool>`, Conditional), or a member of what one gives (`typename std::RemovePointer<T>::Pool*`): the
// declaration's own typing leaves it no type while its arguments depend on the template's parameters (typeTrait), and
// typing under the deduced arguments may find it gives none.
template<typename IsTrait>
static bool signatureNamesTrait(const FunctionDecl* f, IsTrait isTrait)
{
  bool found = false;
  auto look = [&](Type* t) {
    if (t && !found)
      forEachNode(t, [&](Node* n) {
        if (n->kind == NodeKind::NamedType)
          for (const NamePart& part : static_cast<NamedType*>(n)->name.parts)
            found = found || (part.hasTemplateArgs && isTrait(part.symbol));
      });
  };
  look(f->returnType);
  look(f->trailingReturn);
  for (Decl* p : f->params)
    if (p && p->kind == NodeKind::ParamDecl)
      look(static_cast<ParamDecl*>(p)->type);
  return found;
}

auto GlobalScope::Impl::writtenNameNotFormed(FunctionDecl* f, const Subst& s, bool resultAlone) -> NamedType*
{
  if (!(writes(f) & WRITES_Forming)) // (each name that a parameter qualifies is one)
    return nullptr;
  LocalStack own(f);
  for (Decl* p : f->templateParams)
    own.push(static_cast<TemplateParamDecl*>(p)->name, p);
  const TypeContext ctx = contextOf(f, own, &s);
  NamedType* found = nameNotFormed(f->returnType, f->templateParams, ctx);
  if (resultAlone)
    return found;
  if (!found)
    found = nameNotFormed(f->trailingReturn, f->templateParams, ctx);
  for (size_t i = 0; i < f->params.size() && !found; ++i)
    found = nameNotFormed(f->params[i], f->templateParams, ctx);
  return found;
}

auto GlobalScope::Impl::signatureForms(FunctionDecl* f, const Subst& s, FormingNote* note, bool resultAlone) -> Formed
{
  if (!mayNotForm(writes(f), &s))
    return Formed::Yes;
  for (Decl* p : f->templateParams)
    if (const Ty* t = s.find(p); t && (types.isDependent(t) || mentionsUnknown(t)))
      return Formed::Yes; // (a call in a template, given its parameter: nothing tells yet)
  // (Kept where it forms, as every call of the function with these arguments asks; where it does not, note says why.)
  if (!maybeClosureCall(f) && !declaredInFunction(f) &&
      askedOnce({Question::SignatureForms, f, &s, nullptr, resultAlone},
                [&] { FormingNote unread; return signatureFormsNow(f, s, &unread, resultAlone) == Formed::Yes; }))
    return Formed::Yes;
  return signatureFormsNow(f, s, note, resultAlone);
}

auto GlobalScope::Impl::signatureFormsNow(FunctionDecl* f, const Subst& s, FormingNote* note, bool resultAlone) -> Formed
{
  Subst own;
  for (Decl* p : f->templateParams)
    own.pairs.push_back({p, nullptr});
  DeclContext dc;
  declContextFor(f, dc);
  TypeContext ctx{dc.scope, &dc.params, &s, f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view()};
  ctx.function = f; // (its parameters, which a trailing return type names)
  Formed all = Formed::Yes;
  auto look = [&](TypeRole of, Type* t, const TypeContext& c) {
    if (all != Formed::No)
      all = std::min(all, writtenForms(t, f, &own, c, 1, note));
    if (all != Formed::No && t && !roleForms(of, t, &own, c, 1, note))
      all = Formed::No;
  };
  look(f->trailingReturn ? TypeRole::Alone : TypeRole::Result, f->returnType, ctx);
  if (resultAlone)
    return all;
  look(TypeRole::Result, f->trailingReturn, ctx);
  for (Decl* p : f->params)
    if (auto* param = p && p->kind == NodeKind::ParamDecl ? static_cast<ParamDecl*>(p) : nullptr)
    {
      if (!param->isPack)
        look(TypeRole::Alone, param->type, ctx);
      else if (!forEachElement(param->type, ctx, [&](const TypeContext& c) { look(TypeRole::Alone, param->type, c); }))
        return Formed::No;
    }
  return all;
}

auto GlobalScope::Impl::standsBeforeParameters(FunctionDecl* f, const Ty* declared, const Subst& s, bool throughBases)
    -> std::optional<bool>
{
  if (!declared || declared->kind != TyKind::Function)
    return std::nullopt;
  const auto asksClass = [&](const Ty* t) { return namesDependentMember(t) || mentionsUnknown(t); };
  // (`decltype(Value<C>().count)`: an i32 whatever C is, for which the expression is typed)
  const auto asksExpression = [](const Decl* p)
  {
    return p->kind == NodeKind::ParamDecl && writesDecltype(static_cast<const ParamDecl*>(p)->type);
  };
  if (std::none_of(declared->args.begin(), declared->args.end(), asksClass) &&
      std::none_of(f->params.begin(), f->params.end(), asksExpression))
    return std::nullopt;
  if (!constraintsHold(f, s) || nonPositiveArrayBound(f, s, true))
    return false;
  FormingNote note;
  if (!resultForms(f, s) || writtenNameNotFormed(f, s, true))
    return signatureForms(f, s, &note, true) == Formed::Undecided; // (typeForms says so)
  return signatureForms(f, s, &note, true) != Formed::No || (note.unreached && throughBases);
}

auto GlobalScope::Impl::typeForms(FunctionDecl* f, const Ty* declared, const Subst& s, FormingNote* note) -> Formed
{
  // A result or parameter type (one no argument is given for too: `typename T::type* = nullptr`) that names a member its class
  // does not have (`typename OnlyIf<sizeof(T) == 4, int>::type` for a double, OnlyIf<false> having no type), a member of a type
  // that is no class (`typename T::type` with T = int), or has a decltype whose expression does not form (`-> decltype(t.size())`
  // for an int), or a type trait that gives no type (`std::EnableIf<std::isIntegral<T>, bool>` for a float: until 2026-11-22 a
  // candidate, Unreal's LWCSerializerPrivate::SerializeFromMismatchedTag ambiguous) does not form. Until 2026-11-10 the result's
  // members only. So with an array bound computed from the arguments that is zero or negative (nonPositiveArrayBound: `char
  // (*)[B]` with B false, Unreal's Refines for a concept not modelled; until 2026-11-30 a candidate, an array of unknown bound,
  // silently).
  if (nonPositiveArrayBound(f, s))
    return Formed::No;
  const auto trait = [&](uint32_t t) { return t != UINT32_MAX && isTypeTraitName(t); };
  const auto computed = [&]
  {
    return signatureHasDecltype(f) || signatureNamesTrait(f, trait) || (writes(f) & WRITES_AliasOfTrait);
  };
  if (declared && declared->kind == TyKind::Function && (namesDependentMember(declared) || computed()))
  {
    // (typed again under the deduced arguments, as the call's result is: the declaration's own typing leaves a value such as
    // `sizeof(T) == 4` uncomputed. So does an alias template of a trait, `Pres<A, U>*` with `using Pres =
    // std::EnableIf<std::isBaseOf<U, S>>` (WRITES_AliasOfTrait): until 2026-12-21 never typed again, so a candidate whose
    // EnableIf gives no type stayed one, and was called where C++ calls another, silently)
    const Ty* typed = declaredTypeOf(f, &s, 0);
    // (A member the class does not have types as no type at all, or as that member of the class. So does what a constant that the
    // compiler cannot compute decides, `decltype(Num<T::value()>().n)`: until 2026-12-30 no candidate, SILENTLY.)
    if (typed && typed->kind == TyKind::Function && (!typed->inner || mentionsUnknown(typed) || namesMissingMember(typed)))
      return signatureForms(f, s, note) == Formed::Undecided ? Formed::Undecided : Formed::No;
  }
  // A qualified name that the type writes in a template argument list must name something too, though the type drops it
  // (`VoidT<T::Special>*`, `typename AlwaysVoid<typename T::Special>::type*`, CWG 1558): until 2026-12-13 such a template was a
  // candidate for a double, as the type was void whatever T was, and called where C++ calls another overload.
  if (writtenNameNotFormed(f, s))
    return Formed::No;
  // So must a constant that it gives a template or an array: `Helper<Data (*)(), &T::info>*`, the older way to ask whether a
  // class has such a member, `Size<sizeof(T::field)>*`, `Size<T::count + 1>*`. Until 2026-12-22 an argument that did not form
  // left the parameter's type unknown, which took any argument, so that the template was a candidate whatever T was, and called
  // where C++ calls the overload beside it (Unreal's GENERATE_MEMBER_FUNCTION_CHECK was always true). So must an alias template's
  // type there, and what it names be accessible to f (signatureForms): until 2026-12-22 `InfoOf<T>*` with `using InfoOf =
  // Helper<Data (*)(), &T::info>` took any class, silently, and `typename T::Id` of a class whose Id is private was an error
  // where C++ calls another overload.
  return signatureForms(f, s, note);
}

auto GlobalScope::Impl::undecidedConstant(FunctionDecl* f, const Subst& s) -> std::string
{
  std::string with;
  for (Decl* p : f->templateParams)
    if (uint32_t name = static_cast<TemplateParamDecl*>(p)->name; const Ty* t = s.find(p))
      if (t->isKnown()) // (a default that the constant leaves undecided is none)
        with += (with.empty() ? "" : ", ") + std::string(name == UINT32_MAX ? "?" : symbols.name(name)) + " = " + types.toString(t, &symbols);
  const std::string& why = constWhy();
  return "this constant in the type of " + constrainedName(f) + " cannot be evaluated for " +
         with + (why.empty() ? std::string() : " (" + why + ")") + ", so whether the call may take it is not known";
}

// Whether t names a member of a class (`typename X<...>::type`), anywhere in it.
auto GlobalScope::Impl::namesDependentMember(const Ty* t, int depth) -> bool
{
  if (!t || depth > 16)
    return false;
  if (t->kind == TyKind::DependentMember)
    return true;
  if (namesDependentMember(t->inner, depth + 1))
    return true;
  for (const Ty* a : t->args)
    if (namesDependentMember(a, depth + 1))
      return true;
  return false;
}

auto GlobalScope::Impl::classPackArity(Span<Decl*> params, const Ty* ft, size_t& least, size_t& most) -> bool
{
  if (!ft || ft->kind != TyKind::Function || ft->variadic)
    return false;
  size_t plain = 0, packs = 0; // (the parameters that are no pack, and the packs)
  for (Decl* p : params)
    (static_cast<ParamDecl*>(p)->isPack ? packs : plain) += 1;
  if (packs == 0 || ft->args.size() < plain)
    return false;
  std::vector<Decl*> open;
  for (const Ty* t : ft->args)
  {
    packParamsIn(t, open);
    if (!t || t->kind == TyKind::Pack || !open.empty())
      return false; // (an element that is a pack of another template's: as many as that one has)
  }
  most = ft->args.size();
  // The parameters at the end that have a default may be left out: those after the last pack with elements (an empty pack
  // is no parameter; several packs, some of them empty: those after the last pack, which takes fewer than C++ allows).
  size_t elements = most - plain, defaults = 0;
  for (size_t k = params.size(); k-- > 0;)
  {
    auto* param = static_cast<ParamDecl*>(params[k]);
    if (param->isPack)
    {
      if (elements > 0)
        break;
      continue;
    }
    if (!param->defaultValue)
      break;
    ++defaults;
  }
  least = most - defaults;
  return true;
}

auto GlobalScope::Impl::candidateRejection(FunctionDecl* f, const std::vector<const Ty*>& argTypes, const Subst* classSubst, const Subst* written)
  -> std::string
{
  // (chooseAmong's steps for this one candidate)
  if (isFunctionSpecialization(f) || (f->flags & DF_Variadic) || namesTextLast(f))
    return {};
  for (const Ty* at : argTypes)
    if (!at || !at->isKnown() || types.isDependent(at) || mentionsUnknown(at) || at->isBraceList() || at->kind == TyKind::Pack)
      return {};
  bool plain = f->templateParams.empty();
  if (plain && f->isTemplate)
    return {}; // (an explicit specialization's: its template is the candidate)
  const Span<Decl*> params = calledParams(f);
  if (size_t least = 0, most = 0; classPackArity(params, declaredTypeOf(f, classSubst, 0), least, most) && (argTypes.size() < least || argTypes.size() > most))
    return "it takes " + (least == most ? std::to_string(most) : std::to_string(least) + " to " + std::to_string(most)) +
           (most == 1 ? " argument" : " arguments") + ", its parameter pack the elements its class's arguments give";
  // A function parameter pack last (`template<typename... A> make(A&&... a)`, a union enum class's creator) takes the
  // arguments from its position on.
  size_t required = 0, packAt = SIZE_MAX, packBefore = SIZE_MAX;
  for (size_t i = 0; i < params.size(); ++i)
  {
    auto* p = static_cast<ParamDecl*>(params[i]);
    if (p->isPack)
    {
      if (i + 1 != params.size())
      {
        if (packBefore != SIZE_MAX)
          return {};
        packBefore = i;
        continue;
      }
      packAt = i;
      continue;
    }
    required += p->defaultValue ? 0 : 1;
  }
  if (packBefore != SIZE_MAX)
  {
    // A pack before other parameters is deduced from no argument ([temp.deduct.type] 5.7): with no elements written for
    // it, it has none (deduceParams), and f takes its other parameters' arguments alone (chooseAmong).
    const Ty* ft = packAt == SIZE_MAX ? declaredTypeOf(f, classSubst, 0) : nullptr;
    if (!ft || ft->kind != TyKind::Function)
      return {};
    Subst deduced = written ? *written : classSubst ? *classSubst : Subst{};
    deduceCall(f, ft, argTypes, deduced);
    if (!fillDefaultTemplateArgs(f, deduced))
      return {};
    const Ty* typed = declaredTypeOf(f, &deduced, 0);
    if (!typed || typed->kind != TyKind::Function || typed->variadic || mentionsUnknown(typed) || dependsOn(typed, f->templateParams))
      return {};
    size_t defaults = 0;
    for (size_t i = params.size(); i-- > packBefore + 1;)
      defaults += static_cast<ParamDecl*>(params[i])->defaultValue ? 1 : 0;
    size_t most = typed->args.size(), least = most - std::min(defaults, most);
    if (argTypes.size() >= least && argTypes.size() <= most)
      return {};
    const size_t elements = most + 1 - std::min(params.size(), most + 1);
    return "a pack before other parameters is given only the elements written for it ([temp.deduct.type] 5.7), here " +
           (elements == 0 ? std::string("none") : std::to_string(elements)) + ", so it takes " +
           (least == most ? std::to_string(most) : std::to_string(least) + " to " + std::to_string(most)) + (most == 1 ? " argument" : " arguments");
  }
  if (packAt != SIZE_MAX)
  {
    if (argTypes.size() < required)
      return {}; // (not said here yet)
  }
  else if (argTypes.size() < required || argTypes.size() > params.size())
    return required == params.size() ? "it takes " + std::to_string(required) + (required == 1 ? " argument" : " arguments")
                                     : "it takes " + std::to_string(required) + " to " + std::to_string(params.size()) + " arguments";
  const Ty* ft = declaredTypeOf(f, classSubst, 0);
  if (!ft || ft->kind != TyKind::Function)
    return {};
  if (plain)
  {
    for (size_t i = 0; i < argTypes.size() && i < ft->args.size(); ++i)
    {
      const Ty* pt = ft->args[i];
      if (!pt || !pt->isKnown() || types.isDependent(pt) || mentionsUnknown(pt))
        return {};
      if (conversionRank(argTypes[i], pt) >= NotViable)
        return "argument " + std::to_string(i + 1) + " (" + types.toString(types.stripRef(argTypes[i]), &symbols) + ") does not convert to " +
               types.toString(pt, &symbols);
    }
    return {};
  }
  Subst deduced = written ? *written : classSubst ? *classSubst : Subst{};
  if (DeductionFailure failure; !deducesCall(f, ft, argTypes, deduced, &failure))
    return failure.why;
  FormingNote inDefault;
  const bool filled = fillDefaultTemplateArgs(f, deduced, &inDefault);
  // (`typename U = typename T::Id` of a T without an Id, or with a private one; `EnableIf<(sizeof(T) > 8), i32>::type = 0`:
  // until 2026-12-22 only "codegen does not support a call that did not resolve yet")
  if (!filled || !inDefault.why.empty())
    return defaultRejection(f, deduced, inDefault);
  const std::optional<std::string> with = argumentsText(f, deduced);
  if (!with)
    return {};
  const auto unconverted = [&](size_t i, const Ty* pt) -> std::string
  {
    if (conversionRank(argTypes[i], pt) < NotViable)
      return {};
    const std::string given = types.toString(types.stripRef(argTypes[i]), &symbols);
    return "with " + *with + ", argument " + std::to_string(i + 1) + " (" + given + ") does not convert to " +
           types.toString(pt, &symbols);
  };
  std::vector<std::pair<size_t, const Ty*>> waiting; // (as chooseAmong's)
  const bool explicitArguments = written && written->pairs.size() > (classSubst ? classSubst->pairs.size() : 0);
  const Ty* typed = nullptr; // (f's type for these arguments, where they decide a part of a parameter's)
  for (size_t i = 0; i < argTypes.size() && i < ft->args.size() && i < packAt; ++i)
  {
    const Ty* pt = parameterType(substitute(ft->args[i], deduced));
    if (mentionsUnknown(pt))
    {
      typed = typed ? typed : declaredTypeOf(f, &deduced, 0);
      pt = typed && typed->kind == TyKind::Function && i < typed->args.size() ? typed->args[i] : pt;
    }
    if (!pt || !pt->isKnown() || mentionsUnknown(pt) || namesMissingMember(pt))
      continue; // (one that does not form: told below)
    if (dependsOn(pt, f->templateParams) || types.isDependent(pt))
      return {};
    if (convertsLast(f, ft->args[i], argTypes[i], pt, explicitArguments))
      waiting.push_back({i, pt});
    else if (const std::string why = unconverted(i, pt); !why.empty())
      return why;
  }
  std::string why = signatureRejection(f, deduced);
  for (size_t k = 0; k < waiting.size() && why.empty(); ++k)
    why = unconverted(waiting[k].first, waiting[k].second);
  return why;
}

auto GlobalScope::Impl::argumentsText(const FunctionDecl* f, const Subst& s) const -> std::optional<std::string>
{
  std::string text;
  for (Decl* p : f->templateParams)
  {
    const Ty* t = s.find(p);
    if (!t || !t->isKnown() || types.isDependent(t) || mentionsUnknown(t))
      return std::nullopt;
    const uint32_t name = static_cast<TemplateParamDecl*>(p)->name;
    text += (text.empty() ? "" : ", ") + std::string(name == UINT32_MAX ? "?" : symbols.name(name)) + " = " + types.toString(t, &symbols);
  }
  return text;
}

auto GlobalScope::Impl::defaultRejection(const FunctionDecl* f, const Subst& s, const FormingNote& note) const -> std::string
{
  std::string with;
  for (Decl* p : f->templateParams)
    if (const Ty* t = s.find(p); t && t->isKnown() && !types.isDependent(t) && !mentionsUnknown(t))
    {
      const uint32_t name = static_cast<TemplateParamDecl*>(p)->name;
      with += (with.empty() ? "" : ", ") + std::string(name == UINT32_MAX ? "?" : symbols.name(name)) + " = " + types.toString(t, &symbols);
    }
    else if (!static_cast<TemplateParamDecl*>(p)->defaultArg)
      return {};
  return (with.empty() ? "" : "with " + with + ", ") + "a template parameter's default argument or type does not form" + (note.why.empty() ? "" : ", as " + note.why);
}

auto GlobalScope::Impl::unformedName(FunctionDecl* f, const Subst& s) -> std::string
{
  const NamedType* n = writtenNameNotFormed(f, s);
  std::string name;
  if (n)
    for (const NamePart& part : n->name.parts)
      name += (name.empty() ? "" : "::") + namePartText(part);
  return n ? name + " in its type names nothing" : std::string();
}

auto GlobalScope::Impl::noFunctionWith(FunctionDecl* f, const QualifiedName& name, const TypeContext& ctx, int depth, const Ty* want) -> std::string
{
  Subst s;
  if (name.qualified())
  {
    const Subst named = qualifierSubst(name, ctx, depth, lexicalScopeOf(f));
    s.addAround(&named, f->templateParams);
  }
  s.addAround(ctx.subst, f->templateParams);
  bool refused = false;
  if (f->templateParams.empty() || !bindWritten(f, name.last(), ctx, depth, s, &refused))
    return refused ? std::string("it does not take ") + (name.last().templateArgs.size() == 1 ? "the template argument" : "the template arguments") + " given to it" : std::string();
  const auto open = [&](Decl* p) { return !s.find(p) || static_cast<TemplateParamDecl*>(p)->isPack; };
  if (want && std::any_of(f->templateParams.begin(), f->templateParams.end(), open) && (want->kind != TyKind::Function || !deduceFromType(f, want, s, depth + 1)))
    return {};
  for (size_t i = 0; i < f->templateParams.size(); ++i)
  {
    auto* p = static_cast<TemplateParamDecl*>(f->templateParams[i]);
    if (s.find(p) || p->defaultArg)
      continue;
    if (!p->isPack)
      return want ? std::string() : "nothing here gives its parameter " + (p->name == UINT32_MAX ? std::to_string(i + 1) : std::string(symbols.name(p->name)));
    s.pairs.push_back({p, types.pack({})}); // (a pack that nothing gives is empty, [temp.arg.explicit] 4)
  }
  FormingNote note;
  if (!fillDefaultTemplateArgs(f, s, &note) || !note.why.empty())
    return defaultRejection(f, s, note);
  return argumentsText(f, s) ? signatureRejection(f, s) : std::string();
}

auto GlobalScope::Impl::noFunctionOf(const Lookup& l, const QualifiedName& name, const TypeContext& ctx, int depth, const Ty* want) -> std::string
{
  std::string why;
  if (!l.decl || l.decl->kind != NodeKind::FunctionDecl || !name.last().hasTemplateArgs)
    return why;
  for (FunctionDecl* f : functionsNamed(l))
    if (!f->templateParams.empty())
    {
      const std::string one = noFunctionWith(f, name, ctx, depth, want);
      if (one.empty())
        return {};
      why += (why.empty() ? "" : "; ") + one + " (" + placeFrom(f->file && f->file->tokens == ctx.tokens ? f->file : nullptr, f->file, f->token) + ")";
    }
  return why;
}

auto GlobalScope::Impl::signatureStands(FunctionDecl* f, const Subst& s) -> bool
{
  if (!constraintsHold(f, s) || signatureForms(f, s) == Formed::No || writtenNameNotFormed(f, s) || nonPositiveArrayBound(f, s))
    return false;
  const Ty* typed = declaredTypeOf(f, &s, 0);
  return !typed || typed->kind != TyKind::Function || !(mentionsUnknown(typed) || namesMissingMember(typed));
}

auto GlobalScope::Impl::signatureRejection(FunctionDecl* f, const Subst& s) -> std::string
{
  const std::string with = "with " + argumentsText(f, s).value_or("its arguments") + ", ";
  if (!constraintsHold(f, s))
  {
    // A union enum class's creator (design.md 8.5, its constraint the parser's): the alternative it builds named.
    if (auto* u = f->parent && f->parent->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(f->parent) : nullptr;
        u && u->isTypedUnion && u->tagEnum && f->templateParams.size() == 1 && static_cast<TemplateParamDecl*>(f->templateParams[0])->name != UINT32_MAX &&
        symbols.name(static_cast<TemplateParamDecl*>(f->templateParams[0])->name) == "__KppArgs")
    {
      auto* tags = static_cast<EnumDecl*>(u->tagEnum);
      for (size_t k = 0; k < tags->enumerators.size() && k < u->alternatives.size(); ++k)
        if (static_cast<EnumeratorDecl*>(tags->enumerators[k])->name == f->name.last().symbol)
          if (const Ty* at = declaredTypeOf(u->alternatives[k], &s, 0))
            return "the creator builds the alternative " + std::string(symbols.name(f->name.last().symbol)) + " of type " + types.toString(at, &symbols) +
                   ", and no constructor of it takes them";
    }
    ClosureCall* const closure = maybeClosureCall(f) ? closureCallOf(f) : nullptr;
    return with + (closure ? closureRejection(*closure, s) : "its constraints are not satisfied");
  }
  if (std::optional<int64_t> bound = nonPositiveArrayBound(f, s))
    return with + "an array bound in its type is " + std::to_string(*bound) + ", which no array has";
  // (what a type that is not made is made of first: "as there is no reference to void")
  FormingNote note;
  const Formed formed = signatureForms(f, s, &note);
  if (formed == Formed::No && !note.why.empty())
    return with + "its type does not form, as " + note.why;
  if (const Ty* typed = declaredTypeOf(f, &s, 0); typed && typed->kind == TyKind::Function)
  {
    if (!typed->inner || mentionsUnknown(typed->inner) || namesMissingMember(typed->inner))
      return with + "its result type does not form";
    if (const std::string unformed = unformedName(f, s); !unformed.empty())
      return with + unformed;
    for (size_t i = 0; i < typed->args.size(); ++i)
      if (mentionsUnknown(typed->args[i]) || namesMissingMember(typed->args[i]))
        return with + "the type of its parameter " + std::to_string(i + 1) + " does not form";
    if (mentionsUnknown(typed) || namesMissingMember(typed))
      return with + "its type does not form";
  }
  if (formed == Formed::No)
    return with + "a constant or an alias template in its type does not form";
  const std::string unformed = unformedName(f, s);
  return unformed.empty() ? unformed : with + unformed;
}

auto GlobalScope::Impl::argumentsByType(FunctionDecl* f, const Ty* ft, const std::vector<const Ty*>& argTypes, std::string* why)
  -> std::optional<std::vector<int32_t>>
{
  if (!f || !f->templateParams.empty() || f->isTemplate || (f->flags & DF_Variadic) || !ft || ft->kind != TyKind::Function || ft->variadic ||
      ft->args.size() != f->params.size() || namesTextLast(f))
    return std::nullopt;
  size_t required = 0;
  for (Decl* p : f->params)
  {
    auto* param = static_cast<ParamDecl*>(p);
    if (param->isPack)
      return std::nullopt;
    if (!param->defaultValue)
      ++required; // (all before the first with a default: [dcl.fct.default] 4)
  }
  if (argTypes.size() <= required || argTypes.size() > f->params.size())
    return std::nullopt;
  for (const Ty* a : argTypes)
    if (!a || !a->isKnown() || types.isDependent(a) || mentionsUnknown(a) || types.stripRef(a)->isBraceList())
      return std::nullopt;
  for (size_t i = 0; i < required; ++i)
    if (!ft->args[i] || conversionRank(argTypes[i], ft->args[i]) >= NotViable)
      return std::nullopt;
  auto named = [&](size_t k)
  {
    uint32_t n = static_cast<ParamDecl*>(f->params[k])->name;
    return n == UINT32_MAX ? "parameter " + std::to_string(k + 1) : std::string(symbols.name(n));
  };
  std::vector<const Ty*> params(ft->args.begin(), ft->args.end());
  return matchByType(params, required, named, argTypes, why, "parameter");
}

auto GlobalScope::Impl::matchByType(const std::vector<const Ty*>& params, size_t required, const std::function<std::string(size_t)>& named,
                                    const std::vector<const Ty*>& argTypes, std::string* why, const char* part) -> std::optional<std::vector<int32_t>>
{
  auto typeName = [&](const Ty* t) { return types.toString(types.unqualified(types.stripRef(t)), &symbols); };
  std::vector<int32_t> argumentOf(params.size(), -1);
  for (size_t i = 0; i < required; ++i)
    argumentOf[i] = int32_t(i);
  for (size_t j = required; j < argTypes.size(); ++j)
  {
    const Ty* a = types.unqualified(types.stripRef(argTypes[j]));
    std::vector<size_t> exact, converts;
    for (size_t k = required; k < params.size(); ++k)
    {
      const Ty* pt = params[k];
      if (!pt || !pt->isKnown() || types.isDependent(pt) || conversionRank(argTypes[j], pt) >= NotViable)
        continue;
      (types.unqualified(types.stripRef(pt)) == a ? exact : converts).push_back(k);
    }
    const std::vector<size_t>& fits = exact.empty() ? converts : exact;
    if (fits.empty())
    {
      if (why)
        *why = std::string("no ") + part + " takes argument " + std::to_string(j + 1) + " (" + typeName(argTypes[j]) + ") by type";
      return std::nullopt;
    }
    if (fits.size() > 1)
    {
      if (why)
        *why = typeName(argTypes[j]) + " fits two of its " + part + "s (" + named(fits[0]) + " and " + named(fits[1]) + "), so it cannot be matched by type";
      return std::nullopt;
    }
    if (argumentOf[fits[0]] >= 0)
    {
      if (why)
        *why = std::string("its ") + part + " " + named(fits[0]) + " is given twice by type (arguments " + std::to_string(argumentOf[fits[0]] + 1) + " and " +
               std::to_string(j + 1) + ")";
      return std::nullopt;
    }
    argumentOf[fits[0]] = int32_t(j);
  }
  // (each argument where it stands: a call by position, which some other reason kept from being one; a member-wise
  // construction beside constructors takes no fewer values by position, so it is one by type then)
  bool inPlace = true;
  for (size_t j = 0; j < argTypes.size(); ++j)
    inPlace = inPlace && argumentOf[j] == int32_t(j);
  if (inPlace && std::string_view(part) == "parameter")
    return std::nullopt;
  return argumentOf;
}

auto GlobalScope::Impl::memberwiseByType(const Ty* t, ClassDecl* def, const std::vector<const Ty*>& argTypes, std::string* why)
  -> std::optional<std::vector<int32_t>>
{
  // A struct's member-wise construction (design.md 30) by type: its members as parameters, those before the first with
  // a default member initializer taking the first arguments in order; one without an initializer after it is
  // value-initialized where no argument is for it. Not with a base, a bit-field or an unnamed member.
  if (!def || !memberwiseBesideConstructors(def) || !def->bases.empty() || def->keyword == Kw::union_ || argTypes.empty())
    return std::nullopt;
  for (const Ty* a : argTypes)
    if (!a || !a->isKnown() || types.isDependent(a) || mentionsUnknown(a) || types.stripRef(a)->isBraceList())
      return std::nullopt;
  const Subst s = substFor(t);
  std::vector<VariableDecl*> members;
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)) && !absentMember(m, s))
    {
      auto* v = static_cast<VariableDecl*>(m);
      if (v->bitfield || v->name.empty())
        return std::nullopt;
      members.push_back(v);
    }
  std::vector<const Ty*> params;
  if (!fieldTypes(t, def, params) || params.size() != members.size() || argTypes.size() > params.size())
    return std::nullopt;
  size_t required = 0;
  while (required < members.size() && !members[required]->init)
    ++required;
  if (argTypes.size() < required || required == members.size())
    return std::nullopt;
  // The members before the first initializer take values of their own types only, no conversion: `S(input)` of
  // `struct S { A a; int b = 0; }` with `A(Deserialiser&)` is no construction of S, as DeserialiserHelper's
  // isConstructible<S, Deserialiser&> asks (design.md 30's Pair trap: the rest would never be loaded).
  for (size_t i = 0; i < required; ++i)
    if (types.unqualified(types.stripRef(argTypes[i])) != types.unqualified(types.stripRef(params[i])) || conversionRank(argTypes[i], params[i]) >= NotViable)
      return std::nullopt;
  auto named = [&](size_t k) { return std::string(symbols.name(members[k]->name.last().symbol)); };
  return matchByType(params, required, named, argTypes, why, "member");
}

auto GlobalScope::Impl::memberwiseOutranks(const Ty* t, ClassDecl* def, const std::vector<const Ty*>& argTypes, FunctionDecl* chosen,
                                           const std::vector<FunctionDecl*>& tied, const Subst& s) -> bool
{
  if (!def || argTypes.empty() || (!chosen && tied.empty()) || !memberwiseBesideConstructors(def))
    return false;
  // Only where C++ would refuse the construction: a deleted constructor chosen, or several tied. One it declares and
  // chooses keeps C++'s answer, though it converts where the members would not (`W(i64, i64)` for two ints).
  std::vector<FunctionDecl*> rivals = tied;
  if (rivals.empty())
  {
    if (!chosen || !(chosen->flags & DF_Delete))
      return false;
    rivals.push_back(chosen);
  }
  // Each rival's ranks first, cheaply: one that takes every argument exactly is never outranked (a copy, most calls).
  std::vector<std::vector<int>> rivalRanks;
  bool someInexact = false;
  for (FunctionDecl* f : rivals)
  {
    if (!f || !f->templateParams.empty() || f->params.size() < argTypes.size())
      return false; // (a template's or a pack's parameters: not compared, the constructor stays the choice)
    std::vector<int>& ranks = rivalRanks.emplace_back();
    for (size_t i = 0; i < argTypes.size(); ++i)
    {
      const Ty* pt = declaredTypeOf(f->params[i], s.empty() ? nullptr : &s, 0);
      if (!pt || !pt->isKnown() || types.isDependent(pt) || pt->kind == TyKind::Pack)
        return false;
      ranks.push_back(conversionRank(argTypes[i], pt));
      someInexact = someInexact || ranks.back() != 0;
    }
  }
  if (!someInexact || !memberwiseTakes(t, def, argTypes))
    return false;
  std::vector<const Ty*> parts;
  if (!directBases(t, def, parts) || !fieldTypes(t, def, parts) || parts.size() != argTypes.size())
    return false;
  std::vector<int> own;
  for (size_t i = 0; i < argTypes.size(); ++i)
    own.push_back(conversionRank(argTypes[i], parts[i]));
  for (const std::vector<int>& ranks : rivalRanks)
  {
    bool better = false;
    for (size_t i = 0; i < own.size(); ++i)
    {
      if (own[i] > ranks[i])
        return false;
      better = better || own[i] < ranks[i];
    }
    if (!better)
      return false;
  }
  return true;
}

auto GlobalScope::Impl::chooseByType(const std::vector<FunctionDecl*>& candidates, const std::vector<const Ty*>& argTypes, const Subst* sharedSubst,
                                     const Ty* objectTy, bool& ambiguous, const std::function<bool(FunctionDecl*, Subst&)>* bindExplicit,
                                     const std::vector<const Subst*>* candidateSubsts, size_t* chosenIndex) -> FunctionDecl*
{
  lastArgumentsByType = {};
  bool objectConst = objectTy && types.stripRef(objectTy)->isConst;
  bool objectVolatile = objectTy && types.stripRef(objectTy)->isVolatile;
  FunctionDecl* chosen = nullptr;
  const Ty* chosenType = nullptr;
  std::vector<int32_t> chosenOrder;
  size_t found = 0;
  std::string why;
  for (size_t index = 0; index < candidates.size(); ++index)
  {
    FunctionDecl* f = candidates[index];
    const Subst* classSubst = candidateSubsts && (*candidateSubsts)[index] ? (*candidateSubsts)[index] : sharedSubst;
    if (isFunctionSpecialization(f) || (f->flags & DF_Delete) || !f->templateParams.empty())
      continue;
    if (objectTy && !(f->flags & DF_Static) && ((objectConst && !(f->flags & DF_Const)) || (objectVolatile && !(f->flags & DF_Volatile))))
      continue;
    Subst s = classSubst ? *classSubst : Subst{};
    if (bindExplicit && !(*bindExplicit)(f, s))
      continue;
    const Ty* ft = declaredTypeOf(f, classSubst, 0);
    std::string one;
    std::optional<std::vector<int32_t>> order = argumentsByType(f, ft, argTypes, &one);
    if (!order)
    {
      if (why.empty())
        why = one;
      continue;
    }
    if (!constraintsHold(f, s))
      continue;
    if (++found == 1)
    {
      chosen = f;
      chosenType = ft;
      chosenOrder = std::move(*order);
      if (chosenIndex)
        *chosenIndex = index;
    }
  }
  if (found > 1)
  {
    ambiguous = true;
    lastArgumentsByType.why = "more than one function takes its arguments by type";
    return nullptr;
  }
  if (!chosen)
  {
    lastArgumentsByType.why = candidates.size() == 1 ? why : std::string();
    return nullptr;
  }
  lastArgumentsByType.chosen = chosen;
  lastArgumentsByType.params.assign(chosenType->args.begin(), chosenType->args.end());
  lastArgumentsByType.argumentOf = std::move(chosenOrder);
  return chosen;
}

auto GlobalScope::Impl::compareUserDefined(const Ty* arg, const Ty* paramA, const Ty* paramB) -> int
{
  const Ty* pa = types.unqualified(types.stripRef(paramA));
  const Ty* pb = types.unqualified(types.stripRef(paramB));
  // Two user-defined conversions through the same conversion function: the standard
  // conversion after it decides ([over.ics.rank] 3.3). A class whose one conversion to a
  // non-class type is `operator bool()` takes push(const bool&) over push(uint64_t) and
  // take(bool) over take(int64_t): bool's identity beats a conversion.
  if (arg)
  {
    const Ty* from = types.unqualified(types.stripRef(arg));
    // (the conversion function each takes, the object as the argument is, an lvalue or an rvalue: one
    // conversion function to both, its result's conversions compare; until 2026-11-08 only for a class
    // converting to one scalar type, so that of `operator int&()` beside `operator double()` A5(int, double
    // = 0.5) and A5(long) given the int& tied, and A5(long) was called)
    auto viaFunction = [&](const Ty* param, FunctionDecl*& f) -> const Ty* {
      Subst opArgs;
      bool twoOperators = false;
      f = chooseConversion(conversionObject(arg), param, GlobalScope::ConversionKind::ToType, false, nullptr, &opArgs, false, &twoOperators);
      const Ty* ft = f && !twoOperators ? declaredTypeOf(f, opArgs.empty() ? nullptr : &opArgs, 0) : nullptr;
      if (ft && ft->kind == TyKind::Function && ft->inner && !f->templateParams.empty())
        return substitute(ft->inner, opArgs);
      return ft && ft->kind == TyKind::Function ? ft->inner : nullptr;
    };
    FunctionDecl* fa = nullptr, *fb = nullptr;
    // (to two classes only where no constructor of either takes the object: Blender's BitVector, whose one `operator
    // MutableBoundedBitSpan()` gives the parameter MutableBoundedBitSpan of one operator|= and, by its base, the
    // MutableBitSpan of the other; until 2026-12-22 the two were ambiguous)
    const bool classes = pa->kind == TyKind::Class && pb->kind == TyKind::Class;
    const bool oneFunction = classes ? !convertsByConstructor(arg, pa, 0) && !convertsByConstructor(arg, pb, 0)
                                     : pa->kind != TyKind::Class && pb->kind != TyKind::Class;
    const Ty* resultA = from->kind == TyKind::Class && !from->isBraceList() && pa != pb && oneFunction ? viaFunction(pa, fa) : nullptr;
    const Ty* resultB = resultA ? viaFunction(pb, fb) : nullptr;
    // (`operator bool()` given f(double&&) and f(const long&) calls f(double&&), `operator int*()` given f(bool) and f(void*)
    // f(void*), `operator T*() const` given f(Object*) and f(const Object*) f(Object*), Unreal's TObjectPtr for
    // FProperty::ContainerPtrToValuePtr; until 2026-12-22 the last were ambiguous)
    // (two specializations of one conversion function template are two functions: `f(i32)` beside `f(f64)` given an object with
    // a `template<typename T> operator T()` is ambiguous; until 2026-12-25 the first declared was called, silently)
    if (resultA && resultB && fa == fb && resultA == resultB && resultA->isKnown() && !types.isDependent(resultA))
    {
      auto rank = [&](const Ty* param)
      {
        if (const int direct = conversionRank(resultA, param, 0, false); direct < 4)
          return direct;
        return conversionRank(types.unqualified(types.stripRef(resultA)), types.unqualified(types.stripRef(param)), 0, false);
      };
      return compareStandardConversions(resultA, paramA, rank(paramA), paramB, rank(paramB));
    }
  }
  // Two user-defined conversions to different types (a `const char*` made a StringView by
  // one candidate, a String by the other) are indistinguishable (C++ compares only those
  // through one conversion function): the other arguments and the object decide.
  if (unqualifiedDeep(pa) != unqualifiedDeep(pb)) // (an array's qualifiers are its elements')
    return 0;
  // One user-defined conversion to one class, the object taken by value by one candidate and
  // bound to a `const T&` by the other: the same sequence (only two reference bindings
  // compare, `T&&` over `const T&`): `f(FromInt)` beside `f(const FromInt&)` given a float is
  // ambiguous, as in C++.
  if (paramA->isReference() != paramB->isReference())
    return 0;
  // Two references to one type, each bound to what another function gives: alike too, whatever the references are, but where the
  // function that takes the object best of all gives what the lvalue reference names.
  const Ty* object = arg ? types.unqualified(types.stripRef(arg)) : nullptr;
  if (paramA->isReference() && object && object->kind == TyKind::Class && !object->isBraceList() && !types.isDependent(object) && hasConversionOperator(object))
  {
    using By = GlobalScope::ObjectFrom::By;
    const GlobalScope::ObjectFrom a = referenceFrom(paramA, arg, false), b = referenceFrom(paramB, arg, false);
    auto told = [](const GlobalScope::ObjectFrom& from) { return from.by == By::Conversion || from.by == By::Constructor || from.by == By::Ambiguous; };
    if (told(a) && told(b) && (a.by != b.by || a.function != b.function))
    {
      // (`add(const i32&)` beside `add(i32&&)` given a wrapper with an `operator i32&()` and an `operator i32() const`: the rvalue
      // reference has to pass over the function that takes the object best, the other names what it gives, and is called, as by
      // clang and g++; so with an `operator Item&()` and an `operator Tool()` of a class derived from Item. To the standard's
      // letter, [over.match.ref], the two are alike.)
      const bool lvalueFirst = paramA->kind == TyKind::LRef;
      const GlobalScope::ObjectFrom& named = lvalueFirst ? a : b;
      const GlobalScope::ObjectFrom& made = lvalueFirst ? b : a;
      // (but what an `operator Item&&()` refers to, which the rvalue reference is bound to directly, is as good)
      if (paramA->kind == paramB->kind || named.by != By::Conversion || made.by != By::Conversion || named.result->kind != TyKind::LRef ||
          made.result->isReference())
        return 0;
      if (pa->kind == TyKind::Class)
      {
        const GlobalScope::ObjectFrom best = objectFrom(pa, arg, true);
        return best.by == By::Conversion && best.function == named.function ? (lvalueFirst ? -1 : 1) : 0;
      }
      Subst opArgs;
      bool twoOperators = false;
      const FunctionDecl* best =
          chooseConversion(conversionObject(arg), pa, GlobalScope::ConversionKind::ToType, false, nullptr, &opArgs, false, &twoOperators);
      return best == named.function && !twoOperators ? (lvalueFirst ? -1 : 1) : 0;
    }
  }
  // One function or constructor for both: what it gives binds an rvalue reference before an lvalue reference, then the less
  // qualified (until 2026-12-24 `T&&` and `const T&&` were ambiguous).
  return compareStandardConversions(pa, paramA, 0, paramB, 0);
}

thread_local bool GlobalScope::Impl::membersThroughBases = true;

auto GlobalScope::Impl::chooseAmong(const std::vector<FunctionDecl*>& candidates, const std::vector<const Ty*>& givenTypes, const Subst* sharedSubst, const Ty* givenObject, bool& ambiguous, const std::function<bool(FunctionDecl*, Subst&)>* bindExplicit, const std::vector<bool>* nullConstants, std::vector<FunctionDecl*>* tiedOut, const std::vector<const Ty*>* bitFieldPromotions, const std::vector<const Subst*>* candidateSubsts, size_t* chosenIndex, const std::function<bool(size_t, Subst&)>* afterDeduction, const std::function<void(std::vector<Candidate>&)>* beside, bool userDefined, const std::vector<OperatorCandidate>* operators, std::vector<size_t>* tiedIndices) -> FunctionDecl*
{
  bool argsConcrete = true, argPack = false;
  for (const Ty* at : givenTypes)
  {
    argsConcrete = argsConcrete && at && (at->isKnown() || functionSetOf(at)) && !types.isDependent(at);
    argPack = argPack || (at && at->kind == TyKind::Pack);
  }
  bool byType = argumentsByTypeAllowed; // (this call's alone: what it asks inside is matched by position)
  AllowArgumentsByType inside(false);
  std::vector<Candidate> viable;
  std::vector<Candidate> throughBases; // (membersThroughBases: those that take the arguments where viable has none)
  // An operator's operands as a candidate takes them (chooseOperator): the first one a member's object, turned round for a
  // reversed one.
  struct Operands
  {
    const Ty* object = nullptr;
    std::vector<const Ty*> arguments;
  };
  std::optional<Operands> operandsOf[2][2];
  auto operandsFor = [&](const OperatorCandidate& c) -> const Operands&
  {
    std::optional<Operands>& operands = operandsOf[c.member][c.reversed];
    if (!operands)
    {
      operands = Operands{nullptr, givenTypes};
      std::vector<const Ty*>& arguments = operands->arguments;
      if (c.reversed)
        std::reverse(arguments.begin(), arguments.end());
      if (c.member)
      {
        const Ty* object = arguments.front();
        operands->object = object && object->isKnown() && !object->isReference() ? types.rref(object) : object; // (a prvalue: an rvalue)
        arguments.erase(arguments.begin());
      }
    }
    return *operands;
  };
  bool single = candidates.size() == 1 && !operators; // One candidate: arity decides, no ranking needed.
  for (size_t index = 0; index < candidates.size(); ++index)
  {
    FunctionDecl* f = candidates[index];
    const Operands* operands = operators ? &operandsFor((*operators)[index]) : nullptr;
    const std::vector<const Ty*>& argTypes = operands ? operands->arguments : givenTypes;
    const Ty* objectTy = operands ? operands->object : givenObject;
    bool objectConst = objectTy && types.stripRef(objectTy)->isConst;
    bool objectVolatile = objectTy && types.stripRef(objectTy)->isVolatile;
    // The object's value category where the caller gives it, an lvalue as T&, an rvalue as T&& (a
    // member call's object, argumentType's): a ref-qualified member function takes only the objects
    // its implicit object parameter binds ([over.match.funcs] 4, 5): `f() &&` no lvalue, a non-const
    // `f() &` no rvalue. A plain T: not known, every one is a candidate as before.
    bool objectRvalue = objectTy && objectTy->kind == TyKind::RRef;
    // (its own class arguments, or the call's)
    const Subst* classSubst = candidateSubsts && index < candidateSubsts->size() && (*candidateSubsts)[index] ? (*candidateSubsts)[index] : sharedSubst;
    if (isFunctionSpecialization(f))
      continue; // `template<> ForceID parse<ForceID>(...)`: its template is the candidate
    const Span<Decl*> params = calledParams(f);
    size_t required = requiredCount(params), total = params.size();
    const bool variadic = (f->flags & DF_Variadic) != 0 ||
                          std::any_of(params.begin(), params.end(), [](const Decl* p) { return static_cast<const ParamDecl*>(p)->isPack; });
    // A Text parameter (design.md 14), the last, takes the remaining arguments, however many.
    size_t textAt = SIZE_MAX;
    if (!variadic && total > 0 && !static_cast<ParamDecl*>(params[total - 1])->defaultValue && namesTextLast(f))
    {
      const size_t others = requiredCount(Span<Decl*>{params.data, uint32_t(total - 1)}); // (`void log(Level level = Level::Info, Text text)`)
      textAt = argTypes.size() >= others ? textParameterOf(declaredTypeOf(f, classSubst, 0)) : SIZE_MAX;
      if (textAt != SIZE_MAX)
        required = others;
    }
    if (argTypes.size() < required || (!variadic && textAt == SIZE_MAX && argTypes.size() > total))
      continue;
    Candidate c{f, {}, 0};
    c.subst = classSubst;
    c.index = index;
    bool constMethod = (f->flags & DF_Const) != 0;
    if (objectTy && !(f->flags & DF_Static) && !single)
    {
      bool volatileMethod = (f->flags & DF_Volatile) != 0;
      if (!takesObject(f, objectTy))
        continue;
      c.thisRank = ((!objectConst && constMethod) ? 1 : 0) + ((!objectVolatile && volatileMethod) ? 1 : 0); // (the fewer it adds the better; const against volatile ties)
      if (objectRvalue && f->refQualifier != FunctionDecl::RefQualifier::None)
        c.refRank = f->refQualifier == FunctionDecl::RefQualifier::RValue ? 1 : 2;
    }
    const Ty* ft = declaredTypeOf(f, classSubst, 0);
    // A parameter pack of its class's (`static bool Post(StringID err_message, Targs... args)` of CommandHelper<...,
    // StationID>, `Caller(i32 first, Ts... ts)` of Caller<i32, i32>) has the elements the class's arguments give, f's type
    // a parameter per element: the call gives that many arguments, as C++ has it. Until 2026-12-01 such a pack took any
    // number, so an argument short of its elements was read where none was passed (`Caller<i32, i32>::call(1)`, `Caller<i32,
    // i32> g(1, 2)`) and one past them was dropped, silently, and OpenTTD's `Command<Commands::OpenCloseAirport>::Post(
    // window_number)` was ambiguous between Post(StationID) and Post(StringID, StationID).
    if (variadic && argsConcrete && !argPack)
      if (size_t least = 0, most = 0; !(f->flags & DF_Variadic) && classPackArity(params, ft, least, most) && (argTypes.size() < least || argTypes.size() > most))
        continue;
    Subst deduced = classSubst ? *classSubst : Subst{};
    if (bindExplicit && !(*bindExplicit)(f, deduced))
      continue;
    size_t givenCount = deduced.pairs.size(); // the class's and the explicit arguments: not deduced
    if (!f->templateParams.empty() && ft && ft->kind == TyKind::Function)
    {
      if (!deducesCall(f, ft, argTypes, deduced))
        continue; // `f(1, 2.5)` of `f(T, T)`: T deduced as int and as double, no candidate
      if (refusesBeforeDefaults(f, ft, argTypes, textAt, nullConstants, userDefined))
        continue;
      FormingNote inDefault;
      if (!fillDefaultTemplateArgs(f, deduced, &inDefault))
        continue; // a default template argument that is no type: not a candidate
      c.undecided = argPack ? nullptr : inDefault.undecided; // (a whole pack: in the pattern of an expansion of no element)
      if (c.undecided)
        c.undecidedWhy = undecidedConstant(f, deduced);
      if (argsConcrete)
      {
        bool complete = true;
        for (Decl* p : f->templateParams)
          complete = complete && (deduced.find(p) || static_cast<TemplateParamDecl*>(p)->isPack);
        if (!complete)
          continue;
      }
      if (afterDeduction && !(*afterDeduction)(index, deduced))
        continue;
    }
    const std::optional<bool> stands =
      argsConcrete && !f->templateParams.empty() ? standsBeforeParameters(f, ft, deduced, membersThroughBases) : std::nullopt;
    if (stands == std::optional<bool>(false))
      continue;
    // A function parameter pack before other parameters (`template<typename... A> g(A... a, i32 x)`) has the elements the
    // explicit arguments give it, else none (deduceParams): the arguments match the parameters of f's type under the
    // deduced arguments one by one, as many as it has. Until 2026-11-30 the pack took every argument left, each past its
    // elements at rank 3: `g(1, 2)` called g(i32), A empty, with two arguments (the second dropped; before, A was i32,
    // i32 and the call read a third argument nobody passed), where clang and g++ find no g to call.
    // So does one at the end whose pattern does not name its packs (`decltype(Ts())... values`): deduceParams does not count it.
    const Ty* expanded = nullptr;
    bool packBeforeLast = false, packUnnamed = false;
    for (size_t p = 0; p + 1 < params.size(); ++p)
      packBeforeLast = packBeforeLast || static_cast<ParamDecl*>(params[p])->isPack;
    if (!f->templateParams.empty() && ft && ft->kind == TyKind::Function && ft->args.size() == params.size() && !params.empty() &&
        static_cast<ParamDecl*>(params[params.size() - 1])->isPack)
    {
      std::vector<Decl*> packs;
      packParamsIn(ft->args[ft->args.size() - 1], packs);
      packUnnamed = packs.empty();
    }
    if ((packBeforeLast || packUnnamed) && !f->templateParams.empty() && ft && ft->kind == TyKind::Function)
    {
      const Ty* typed = declaredTypeOf(f, &deduced, 0);
      if (typed && typed->kind == TyKind::Function && !typed->variadic && !mentionsUnknown(typed) && !dependsOn(typed, f->templateParams))
        expanded = typed;
      else if (argsConcrete && packBeforeLast)
        continue; // (deduction left a parameter no type)
    }
    if (expanded)
    {
      size_t defaults = 0; // (the parameters after the last pack that have a default)
      for (size_t p = params.size(); p-- > 0 && !static_cast<ParamDecl*>(params[p])->isPack;)
        defaults += static_cast<ParamDecl*>(params[p])->defaultValue ? 1 : 0;
      if (argTypes.size() > expanded->args.size() || argTypes.size() + defaults < expanded->args.size())
        continue;
    }
    bool ok = true, hidden = false; // (hidden: its type names a member through a base that is not accessible)
    const Ty* retyped = nullptr; // (f's type under the deduced arguments, typed once when a parameter needs it)
    const auto rankOf = [&](size_t i, const Ty* pt) -> int
    {
      int r = conversionRank(argTypes[i], pt, 0, userDefined);
      // (a bit-field's conversion to the type it promotes to by its width is a promotion; to its
      // declared type it stays an exact match)
      if (bitFieldPromotions && i < bitFieldPromotions->size() && (*bitFieldPromotions)[i] && r < NotViable && r > 2 &&
          (!pt->isReference() || (pt->kind == TyKind::LRef && types.stripRef(pt)->isConst)) &&
          types.unqualified(types.stripRef(pt)) == (*bitFieldPromotions)[i])
        r = 2;
      if (r >= NotViable && nullConstants && i < nullConstants->size() && (*nullConstants)[i])
      {
        // `CoInitializeEx(0, ...)`, `f(0)` with `f(Entity*)`: the literal 0 is a null pointer, a
        // conversion as int's to another arithmetic type is.
        // It reaches a class by a converting constructor taking a pointer (`f(FromText)` with
        // `FromText(const char*)`, a user-defined conversion), as nullptr does.
        const Ty* target = types.unqualified(types.stripRef(pt));
        if (target->kind == TyKind::Pointer || target->kind == TyKind::MemberPointer || target->kind == TyKind::Nullptr)
          r = 3; // (a std::nullptr_t too, [conv.ptr] 1: until 2026-12-22 none, so that a constructor's `(0)` was "ambiguous")
        else if (target->kind == TyKind::Class && userDefined)
          r = std::max(conversionRank(types.nullptrType(), pt), 4);
        c.zeroAsPointer = c.zeroAsPointer || r < NotViable;
      }
      return r;
    };
    // The conversions asked last: `EnableIf<isText<C>, Value<C>> find(const Value<C>&, const Key<C>&)` beside
    // `T find(const Value<C>&, const char*)`, called as `find<bool>(value, "name")`, is no candidate with C = bool, and nothing
    // looks into a Value<bool>, whose declarations are wrong. The others are asked at once, as they rule most candidates out.
    std::vector<size_t> waiting;
    const auto rank = [&](size_t i, const Ty* pt)
    {
      const Ty* declared = expanded || !ft || ft->args.empty() ? nullptr : ft->args[std::min<size_t>(i, ft->args.size() - 1)];
      const bool waits = convertsLast(f, declared, argTypes[i], pt, givenCount > (classSubst ? classSubst->pairs.size() : 0));
      if (waits)
        waiting.push_back(i);
      c.ranks.push_back(waits ? 0 : rankOf(i, pt));
      c.params.push_back(pt);
      ok = ok && c.ranks.back() < NotViable;
    };
    for (size_t i = 0; i < argTypes.size() && ok; ++i)
    {
      const Ty* pt = expanded ? expanded->args[i] : ft && ft->kind == TyKind::Function && i < ft->args.size() ? ft->args[i] : nullptr;
      if (i >= textAt && !(argTypes.size() == textAt + 1 && isText(argTypes[i])))
      {
        // A piece of the Text: packed as C's `...` takes an argument, worse than any standard or
        // user-defined conversion, so an overload taking the arguments as they are wins. Whether
        // its type has appendTo is checked once the call is chosen (an error, never another
        // overload). A brace list has no type to be a piece of.
        if (argTypes[i] && argTypes[i]->isBraceList())
          ok = false;
        c.ranks.push_back(6);
        c.params.push_back(nullptr);
        continue;
      }
      if (!pt)
      {
        // The C ellipsis (`f(...)`, `printf(const char*, ...)`): an ellipsis conversion, worse than
        // any standard or user-defined one ([over.ics.rank] 2), so `f(FromInt)` beats `f(...)`
        // given an int, and none for a list ([over.ics.list] 11) or for void, which has no value ([expr.call] 11); a pack's
        // element not known yet stays a conversion.
        if ((f->flags & DF_Variadic) && argTypes[i] && (argTypes[i]->isBraceList() || argTypes[i]->kind == TyKind::Void))
          ok = false;
        c.ranks.push_back((f->flags & DF_Variadic) ? 6 : 3);
        c.params.push_back(nullptr);
        continue;
      }
      bool expandedPack = expanded != nullptr;
      if (!expanded && !f->templateParams.empty() && i < params.size() && params[i] && params[i]->kind == NodeKind::ParamDecl &&
          static_cast<ParamDecl*>(params[i])->isPack && !packParamOf(pt))
        if (const Ty* typed = declaredTypeOf(f, &deduced, 0); typed && typed->kind == TyKind::Function && typed->args.size() >= i &&
                                                                !typed->variadic)
        {
          // A parameter pack whose pattern is built around the packs (`const Box<Ts>&... boxes`): the parameters the
          // declaration typed under the deduced arguments has, one per element (substitute splices the pack into the
          // class's arguments instead: Box<int, char>, which took no argument until 2026-11-10).
          std::vector<const Ty*> elements(typed->args.begin() + i, typed->args.end());
          pt = types.pack(Span<const Ty*>{elements.data(), uint32_t(elements.size())});
          expandedPack = true;
        }
      if (!f->templateParams.empty() && !expandedPack)
      {
        const Ty* written = pt;
        // (`walk<void(i32)>(3, nullptr)` of `Fn callback`: a pointer to the function. Until 2026-12-22 the function itself,
        // which no argument is: "a call that did not resolve yet", Blender's blenkernel)
        pt = parameterType(substitute(pt, deduced));
        const Ty* at = argTypes[i];
        if (at && (at->isKnown() || functionSetOf(at)) && !types.isDependent(at) && dependsOn(pt, f->templateParams))
        {
          // Deduction failed (`operator<<(UniquePtr<T>&)` given a Label&): not a candidate.
          ok = false;
          break;
        }
        if (at && at->isKnown() && !types.isDependent(at) && !deducedClassFits(written, pt, at, f, deduced, givenCount))
        {
          // `Direction != Direction` against `operator!=(const B&, const GameOptional<B>&)`: a
          // parameter deduction reads takes its template's instantiations (and classes derived
          // from one) only; C++ converts no argument to make it deducible.
          ok = false;
          break;
        }
        // A parameter the declaration's own typing left without a type, a decltype its template's parameters decide named
        // through an alias template (`SizeOf<A>& num` of `template<typename A> using SizeOf = decltype(std::declval<A&>()
        // .capacity())`, a non-deduced context): its type under the deduced arguments, as the instance declares it. Until
        // 2026-11-30 the unknown type itself, which an argument by value matched with a rank made up and a reference bound
        // none: no candidate, "a call that did not resolve yet" (Unreal's array growth helpers; spec
        // templates/decltype_parameter_type_after_deduction). So with an array of a length that the arguments compute,
        // `T (&)[Traits<T>::size]`: until 2026-12-22 no candidate, and until 2026-12-26 one inside another type none, or the
        // wrong one (`T (*)[i32(sizeof(T))]` took a pointer to any i32's array).
        if (argsConcrete && mentionsUnknown(pt))
        {
          if (!retyped)
            retyped = declaredTypeOf(f, &deduced, 0);
          if (retyped && retyped->kind == TyKind::Function && i < retyped->args.size() && retyped->args[i] &&
              !mentionsUnknown(retyped->args[i]) && !types.isDependent(retyped->args[i]))
            pt = retyped->args[i];
        }
      }
      if (pt->kind == TyKind::Pack)
      {
        // A deduced parameter pack: the remaining arguments match its elements one by one.
        for (size_t j = i; j < argTypes.size() && ok; ++j)
        {
          if (j - i < pt->args.size() && pt->args[j - i])
          {
            rank(j, pt->args[j - i]);
            continue;
          }
          c.ranks.push_back(3);
          c.params.push_back(nullptr);
        }
        break;
      }
      rank(i, pt);
    }
    if (ok && !stands && !constraintsHold(f, deduced))
      ok = false; // `requires isIntegral<T>`: the constraint fails for these arguments
    if (ok && argsConcrete && !argPack && !f->templateParams.empty())
    {
      FormingNote note;
      Formed formed = typeForms(f, ft, deduced, &note);
      if (formed == Formed::No && note.unreached && membersThroughBases)
      {
        note = {};
        note.throughBases = true;
        formed = typeForms(f, ft, deduced, &note);
        hidden = true;
      }
      ok = formed != Formed::No;
      if (formed == Formed::Undecided && !c.undecided)
      {
        c.undecided = note.undecided;
        c.undecidedWhy = undecidedConstant(f, deduced);
      }
    }
    if (ok && !waiting.empty())
    {
      // (`find<T>(value)` in a template's own walk is chosen anew in each instance: C++ looks into no class for it before that,
      // [temp.dep.expr] 3, [temp.point])
      const auto given = deduced.pairs.begin() + (classSubst ? classSubst->pairs.size() : 0);
      const auto dependent = [&](const Subst::Pair& q) { return q.type && types.isDependent(q.type); };
      const bool open = std::any_of(given, deduced.pairs.begin() + givenCount, dependent);
      const Restore check(TypeTable::checkAlone(), std::exchange(TypeTable::checkAlone(), TypeTable::checkAlone() || open));
      for (size_t i = 0; i < waiting.size() && ok; ++i)
      {
        c.ranks[waiting[i]] = rankOf(waiting[i], c.params[waiting[i]]);
        ok = c.ranks[waiting[i]] < NotViable;
      }
    }
    c.emptyText = textAt != SIZE_MAX && argTypes.size() <= textAt;
    if (ok && operators)
    {
      // Each operand's conversion in the operands' order, a member's object among them: to its implicit object parameter, which
      // without a ref-qualifier binds an object that ends too ([over.match.funcs] 4, 5).
      const OperatorCandidate& as = (*operators)[index];
      if (as.member)
      {
        const OperandConversion object = objectConversion(f, objectTy);
        c.ranks.insert(c.ranks.begin(), object.rank);
        c.params.insert(c.params.begin(), object.param);
        c.thisRank = c.refRank = 0;
        if (object.plainObject)
          c.plainObject = 0;
      }
      if (as.reversed)
      {
        std::reverse(c.ranks.begin(), c.ranks.end());
        std::reverse(c.params.begin(), c.params.end());
        if (c.plainObject != SIZE_MAX)
          c.plainObject = c.ranks.size() - 1;
      }
    }
    if (ok)
      (hidden ? throughBases : viable).push_back(std::move(c));
  }
  if (viable.empty())
    viable = std::move(throughBases);
  if (beside)
    (*beside)(viable);
  ambiguous = false;
  if (viable.empty())
    return byType && argsConcrete && !operators ? chooseByType(candidates, givenTypes, sharedSubst, givenObject, ambiguous, bindExplicit, candidateSubsts, chosenIndex)
                                                : nullptr;
  // Whether a takes no argument worse than b; someBetter: set where it takes one better.
  auto noWorse = [&](const Candidate& a, const Candidate& b, bool& someBetter)
  {
    for (size_t i = 0; i < a.ranks.size() && i < b.ranks.size(); ++i)
    {
      const bool null = nullConstants && i < nullConstants->size() && (*nullConstants)[i];
      const int order = conversionOrder(i < givenTypes.size() ? givenTypes[i] : nullptr, a.params[i], a.ranks[i], b.params[i],
                                        b.ranks[i], null, a.plainObject == i || b.plainObject == i);
      if (order > 0)
        return false;
      someBetter = someBetter || order < 0;
    }
    // The implicit object parameters: an rvalue object binding `&&` over `const&` ([over.ics.rank]
    // 3.2.3), then their constness (3.2.6). One without a ref-qualifier is as good as either, and a static function takes the
    // object as well as any other does ([over.match.best.general] 1): until 2026-12-25 each was better than a `const&` one, a
    // static one than a const one too, and `made().f(1)` ran `template<typename T> i32 f(T) const` before `i32 f(i32) const&`.
    if (!((a.f->flags | b.f->flags) & DF_Static))
    {
      const bool byQualifier = a.refRank && b.refRank && a.refRank != b.refRank;
      const int aObject = byQualifier ? a.refRank : a.thisRank, bObject = byQualifier ? b.refRank : b.thisRank;
      if (aObject > bObject)
        return false;
      if (aObject < bObject)
        someBetter = true;
    }
    return true;
  };
  auto better = [&](const Candidate& a, const Candidate& b)
  {
    bool someBetter = false;
    const bool alike = noWorse(a, b, someBetter);
    if (operators)
    {
      if (alike)
        return someBetter || orderOperators(a, b, *operators, givenTypes.size()) < 0;
      // (an operator as it is written beside one of the same parameters turned round, each taking one of the operands better:
      // itself, as `bool operator==(const P&)` that is not const of two that are not, or the `<=>` beside a `<` that both take
      // the class's base: the one as it is written, as clang and g++ have it with a warning)
      const OperatorCandidate &asA = (*operators)[a.index], &asB = (*operators)[b.index];
      bool other = false;
      return !asA.reversed && asB.reversed && asA.member == asB.member && (!asA.member || owningClassOf(a.f) == owningClassOf(b.f)) &&
             a.subst == b.subst && equivalentParameters(a.f, b.f, a.subst, b.subst) && !noWorse(b, a, other);
    }
    if (!alike)
      return false;
    // The arguments match alike, and one candidate's Text parameter takes none of them (design.md
    // 14): the other wins, before the template tie-breakers, as it would if the Text took a piece
    // (C's `...`): make(String) over make(String&&, Text) given a String, which C++ calls
    // ambiguous for a `...` taking nothing.
    if (!someBetter && a.emptyText != b.emptyText)
      return b.emptyText;
    if (!someBetter && a.conversion && b.conversion && a.resultRank != b.resultRank)
      return a.resultRank < b.resultRank;
    if (!someBetter && a.f->templateParams.empty() && !b.f->templateParams.empty())
      return true;
    if (!someBetter && a.conversion && b.conversion && a.conversion->isTemplate() == b.conversion->isTemplate())
      return moreConstrainedConversion(*a.conversion, *b.conversion);
    const bool templates = !a.f->templateParams.empty() && !b.f->templateParams.empty();
    if (!someBetter && templates && moreSpecialized(a.f, b.f, givenTypes.size(), a.subst, b.subst))
      return true; // `f(Vector<T>)` over `f(T&)`: C++'s partial ordering of function templates
    // Alike but for their constraints (the same parameters, b's template parameters taken as a's):
    // the more constrained ([temp.func.order] 6.2.2; of two non-templates, [over.match.best] 2.6):
    // `template<SmallInt T>` over `template<Small T>` with SmallInt = Small<T> && integral<T>,
    // `requires integral<T>` over no requires clause. Two whose constraints neither subsumes stay
    // tied: ambiguous (sameFunction keeps them apart). Until 2026-11-05 the first declared won. Of members that are no
    // templates neither is the better by their constraints but in one class: not two instances' members, nor a class's own
    // and the one that a using-declaration brings in (until 2026-12-25 the more constrained of these). An instance is told by
    // its arguments, which a caller may have for each candidate: std::isInvocable, false of a class with two such operators().
    const bool friends = (a.f->flags & b.f->flags & DF_Friend) != 0;
    auto oneInstance = [](const Subst* x, const Subst* y)
    {
      return x == y || (x && y && x->pairs == y->pairs);
    };
    const bool compared = templates || friends || (owningClassOf(a.f) == owningClassOf(b.f) && oneInstance(a.subst, b.subst));
    if (!someBetter && compared && a.f->templateParams.empty() == b.f->templateParams.empty() &&
        (constrained(a.f) || constrained(b.f)) && equivalentParameters(a.f, b.f, a.subst, b.subst) && moreConstrained(a.f, b.f, a.subst, b.subst))
      return true;
    return someBetter;
  };
  auto refuseUndecided = [&](const Candidate& c) {
    if (c.undecided)
      reportCheckerError(c.f->file, c.undecided->token, c.undecidedWhy);
  };
  // beats[i * n + j]: whether viable[i] is better than viable[j], each pair compared once (a
  // comparison costs: moreSpecialized deduces), kept for the ties below.
  size_t n = viable.size();
  char beatsSmall[256] = {};
  std::vector<char> beatsLarge(n * n > sizeof(beatsSmall) ? n * n : 0, 0);
  char* beats = beatsLarge.empty() ? beatsSmall : beatsLarge.data();
  for (size_t i = 0; i < n; ++i)
  {
    bool best = true;
    for (size_t j = 0; j < n; ++j)
      if (j != i && !(beats[i * n + j] = better(viable[i], viable[j])))
        best = false;
    if (best)
    {
      if (chosenIndex)
        *chosenIndex = viable[i].index;
      refuseUndecided(viable[i]);
      return viable[i].f;
    }
  }
  // No candidate better than all the others: those that no other beats, which may be one
  // function declared twice (sameFunction), then one candidate; otherwise the call is
  // ambiguous, and tiedOut gets one of each function.
  std::vector<const Candidate*> tied;
  for (size_t i = 0; i < n; ++i)
  {
    bool beaten = false;
    for (size_t j = 0; j < n; ++j)
      beaten = beaten || (j != i && beats[j * n + i]);
    if (!beaten)
      tied.push_back(&viable[i]);
  }
  if (tied.empty())
    for (const Candidate& c : viable)
      tied.push_back(&c); // each beaten by another, around a circle: all of them
  std::vector<const Candidate*> distinct;
  for (const Candidate* c : tied)
    if (std::none_of(distinct.begin(), distinct.end(), [&](const Candidate* d) { return c->subst == d->subst && sameFunction(c->f, d->f); }))
      distinct.push_back(c); // (one declaration under two instances' arguments: two functions)
  // One that no other beats and that does not beat every other, tying with one that a third beats: none is the best
  // ([over.match.best] 2), and the two are alike good. `operator=(const T&)`, `operator=(T)` and a template's
  // `operator=(U&&)` given a T: the template beats the first and loses to the second, which ties with the first.
  if (distinct.size() == 1)
    for (size_t i = size_t(distinct[0] - viable.data()), j = 0; j < n; ++j)
      if (j != i && !beats[i * n + j] && !(viable[i].subst == viable[j].subst && sameFunction(viable[i].f, viable[j].f)))
        distinct.push_back(&viable[j]);
  // A literal 0 is no pointer in kpp (design.md, "The core language"): of candidates C++ finds alike, one that would
  // take it as a pointer is none while another remains (`take(0)` with take(u64) and take(const
  // char*) is take(u64), the two conversions alike in C++, the call ambiguous). One that C++
  // prefers, its pointer conversion the better, stays the choice, and the walk reports its 0 (so
  // the converter writes nullptr there), as imported C's 0 stays C's null pointer.
  auto zeroAsPointer = [](const Candidate* c) { return c->zeroAsPointer; };
  if (distinct.size() > 1 && std::any_of(distinct.begin(), distinct.end(), zeroAsPointer) &&
      !std::all_of(distinct.begin(), distinct.end(), zeroAsPointer))
  {
    tied.erase(std::remove_if(tied.begin(), tied.end(), zeroAsPointer), tied.end());
    distinct.erase(std::remove_if(distinct.begin(), distinct.end(), zeroAsPointer), distinct.end());
  }
  ambiguous = distinct.size() > 1;
  for (const Candidate* c : distinct)
    refuseUndecided(*c);
  if (ambiguous && tiedOut)
    for (const Candidate* c : distinct)
      tiedOut->push_back(c->f);
  if (ambiguous && tiedIndices)
    for (const Candidate* c : distinct)
      tiedIndices->push_back(c->index);
  // The one taken (the one function, or after an ambiguity that is no error, the choice that
  // was): the smallest total rank, then non-template, then declaration order.
  const Candidate* pick = tied[0];
  auto total = [](const Candidate& c) { int t = c.thisRank; for (int r : c.ranks) t += r; return t; };
  for (const Candidate* c : tied)
    if (total(*c) < total(*pick) || (total(*c) == total(*pick) && c->f->templateParams.empty() && !pick->f->templateParams.empty()))
      pick = c;
  // A C function a header defines (static inline: no symbol of its own) and kpp declares: the
  // definition, which the call compiles, not the declaration's external symbol.
  if (!ambiguous && !pick->f->body && isCFunction(pick->f))
    for (const Candidate* c : tied)
      if (c->f->body && sameFunction(c->f, pick->f))
      {
        pick = c;
        break;
      }
  if (chosenIndex)
    *chosenIndex = pick->index;
  return pick->f;
}

auto GlobalScope::Impl::orderOperators(const Candidate& a, const Candidate& b, const std::vector<OperatorCandidate>& operators, size_t arity) -> int
{
  const bool ofTemplate = !a.f->templateParams.empty();
  if (ofTemplate != !b.f->templateParams.empty())
    return ofTemplate ? 1 : -1;
  const bool eitherConstrained = constrained(a.f) || constrained(b.f);
  // (of functions that are no templates: two friends, or two members of one class, not of its base's)
  const bool compared = (a.f->flags & b.f->flags & DF_Friend) || owningClassOf(a.f) == owningClassOf(b.f);
  if (!ofTemplate && eitherConstrained && compared && a.subst == b.subst && equivalentParameters(a.f, b.f, a.subst, b.subst))
    if (const int order = orderByConstraints(a.f, b.f, a.subst, b.subst))
      return order;
  const OperatorCandidate &asA = operators[a.index], &asB = operators[b.index];
  if (ofTemplate)
  {
    auto parameters = [&](const Candidate& c, const OperatorCandidate& as)
    {
      std::vector<OrderingParam> out;
      const Ty* ft = declaredTypeOf(c.f, c.subst, 0);
      if (!ft || ft->kind != TyKind::Function)
        return out;
      if (as.member)
        out.push_back({c.params[as.reversed ? arity - 1 : 0]});
      for (size_t i = 0; out.size() < arity; ++i)
        out.push_back(orderingParam(c.f, ft, c.subst, i));
      if (std::any_of(out.begin(), out.end(), [](const OrderingParam& p) { return !p.type; }))
        out.clear();
      if (as.reversed)
        std::reverse(out.begin(), out.end());
      return out;
    };
    std::vector<OrderingParam> ofA = parameters(a, asA), ofB = parameters(b, asB);
    if (ofA.size() == arity && ofB.size() == arity)
    {
      // (the object of a member without a ref-qualifier: a `T&&` beside one)
      auto besideRvalue = [&](const Candidate& c, std::vector<OrderingParam>& own, const std::vector<OrderingParam>& other)
      {
        if (c.plainObject != SIZE_MAX && other[c.plainObject].type->kind == TyKind::RRef)
          own[c.plainObject].type = types.rref(own[c.plainObject].type->inner);
      };
      besideRvalue(a, ofA, ofB);
      besideRvalue(b, ofB, ofA);
      const auto [aAtLeast, bAtLeast] = atLeastAsSpecialized(a.f, a.subst, ofA, b.f, b.subst, ofB);
      if (aAtLeast != bAtLeast)
        return aAtLeast ? -1 : 1;
      // (the constraints of one beside another that is turned round decide nothing: [temp.func.order] 6.2.1, which neither clang
      // nor g++ has)
      if (aAtLeast && eitherConstrained && asA.reversed == asB.reversed && a.f->templateParams.size() == b.f->templateParams.size())
      {
        const Subst asOfA = sameByPlaces(a.f, b.f);
        bool same = true;
        for (size_t i = 0; same && i < arity; ++i)
          same = substitute(ofB[i].type, asOfA) == ofA[i].type;
        if (const int order = same ? orderByConstraints(a.f, b.f, a.subst, b.subst) : 0)
          return order;
      }
    }
  }
  if (asA.rewritten != asB.rewritten)
    return asA.rewritten ? 1 : -1;
  if (asA.reversed != asB.reversed)
    return asA.reversed ? 1 : -1;
  return 0;
}

auto GlobalScope::Impl::chooseOperator(const std::vector<OperatorCandidate>& candidates, P op, const std::vector<const Ty*>& operands, std::vector<size_t>& tied,
                                       bool& builtinTied) -> size_t
{
  tied.clear();
  builtinTied = false;
  std::vector<FunctionDecl*> functions;
  std::vector<const Subst*> classArgs;
  for (const OperatorCandidate& c : candidates)
  {
    functions.push_back(c.function);
    classArgs.push_back(c.classArgs);
  }
  auto some = [&](TyKind kind)
  {
    return std::any_of(operands.begin(), operands.end(), [&](const Ty* o) { return o && types.unqualified(types.stripRef(o))->kind == kind; });
  };
  const bool ofEnumeration = some(TyKind::Enum) && !some(TyKind::Class);
  std::vector<BesideBuiltin> stands(candidates.size(), BesideBuiltin::NoCandidate);
  const std::function<void(std::vector<Candidate>&)> beside = [&](std::vector<Candidate>& viable)
  {
    const std::optional<OperandConversions> builtin = builtinEnumOperator(op, operands);
    std::erase_if(viable, [&](const Candidate& c)
    {
      OperatorCandidate as = candidates[c.index];
      if (op == P::NotEq)
        as.rewritten = as.reversed; // (`a != b` is `!(a == b)` with the choice that `a == b` makes)
      stands[c.index] = besideBuiltin(c, as, builtin, operands);
      return stands[c.index] == BesideBuiltin::NoCandidate;
    });
  };
  size_t chosen = SIZE_MAX;
  bool ambiguous = false;
  if (!chooseAmong(functions, operands, nullptr, nullptr, ambiguous, nullptr, nullptr, nullptr, nullptr, &classArgs, &chosen, nullptr,
                   ofEnumeration ? &beside : nullptr, true, &candidates, &tied))
    return SIZE_MAX;
  auto any = [&](BesideBuiltin how) { return std::find(stands.begin(), stands.end(), how) != stands.end(); };
  if (!ofEnumeration || any(BesideBuiltin::InItsPlace))
    return chosen;
  // The built-in operator is called where it is better than each of them, the one better than each other one where that one is
  // better than the built-in operator too.
  if (!any(BesideBuiltin::Better) && !any(BesideBuiltin::Alike))
  {
    tied.clear();
    return SIZE_MAX;
  }
  if (!tied.empty() || stands[chosen] == BesideBuiltin::Better)
    return chosen;
  builtinTied = true;
  if (stands[chosen] == BesideBuiltin::Alike)
    tied.push_back(chosen);
  else
    for (size_t i = 0; i < stands.size(); ++i)
      if (stands[i] == BesideBuiltin::Better || stands[i] == BesideBuiltin::Alike)
        tied.push_back(i);
  return tied.front();
}

auto GlobalScope::Impl::besideBuiltin(const Candidate& c, const OperatorCandidate& as, const std::optional<OperandConversions>& builtin,
                                      const std::vector<const Ty*>& operands) -> BesideBuiltin
{
  if (as.member && !as.reversed)
    return BesideBuiltin::InItsPlace;
  const bool ofTemplate = !c.f->templateParams.empty();
  bool some = false, every = true; // (it takes one enumeration operand, or each of them, as its type)
  bool builtinParameters = !as.reversed && !ofTemplate;
  bool better = false, worse = false;
  for (size_t i = 0; i < operands.size(); ++i)
  {
    const Ty* const operand = types.unqualified(types.stripRef(operands[i]));
    const Ty* const param = i < c.params.size() ? c.params[i] : nullptr;
    const bool takes = param && types.unqualified(types.stripRef(param)) == operand;
    builtinParameters = builtinParameters && takes && !param->isReference();
    if (operand->kind == TyKind::Enum)
    {
      some = some || takes;
      every = every && takes;
    }
    if (builtin && !builtin->empty() && i < c.ranks.size())
    {
      const int order = compareOperand(operands[i], {c.ranks[i], param}, (*builtin)[i]);
      better = better || order < 0;
      worse = worse || order > 0;
    }
  }
  if (builtin ? !some : !every)
    return BesideBuiltin::NoCandidate;
  if (!builtin || builtin->empty())
    return BesideBuiltin::Better;
  if (better || worse)
    return better && worse ? BesideBuiltin::Alike : better ? BesideBuiltin::Better : BesideBuiltin::Worse;
  if (builtinParameters)
    return BesideBuiltin::InItsPlace;
  return ofTemplate || as.rewritten ? BesideBuiltin::Worse : BesideBuiltin::Alike;
}

auto GlobalScope::Impl::builtinEnumOperator(P op, const std::vector<const Ty*>& operands) -> std::optional<OperandConversions>
{
  std::vector<const Ty*> plain;
  for (const Ty* o : operands)
  {
    if (!o || !o->isKnown() || types.isDependent(o))
      return std::nullopt;
    const Ty* t = types.unqualified(types.stripRef(o));
    bool known = t->kind == TyKind::Enum ? !(t->decl && static_cast<EnumDecl*>(t->decl)->isExplicitType) : t->isArithmetic() && t->kind != TyKind::Vector;
    if (!known)
      return std::nullopt;
    plain.push_back(t);
  }
  // Each operand's best conversion to one of the types the built-in operators take (all of their pairs are candidates,
  // so the best is each operand's own); none where one converts to none of them.
  auto best = [&](const std::vector<const Ty*>& targets) -> OperandConversions
  {
    OperandConversions taken;
    for (const Ty* o : operands)
    {
      OperandConversion c{NotViable, nullptr};
      for (const Ty* t : targets)
        if (const int rank = conversionRank(o, t); rank < c.rank)
          c = {rank, t};
      if (c.rank >= NotViable)
        return {};
      taken.push_back(c);
    }
    return taken;
  };
  std::vector<const Ty*> integral{types.intType(32), types.intType(32, true), types.longType(), types.longType(true), types.intType(64), types.intType(64, true)};
  std::vector<const Ty*> arithmetic = integral;
  arithmetic.push_back(types.floatType(32));
  arithmetic.push_back(types.floatType(64));
  bool enumLeft = plain[0]->kind == TyKind::Enum;
  if (plain.size() == 1)
    switch (op)
    {
      case P::Plus: case P::Minus: return best(arithmetic);
      case P::Tilde: return best(integral);
      case P::Bang: return best({types.boolType()});
      case P::PlusPlus: case P::MinusMinus: case P::Amp: // (++ and -- take an arithmetic lvalue; & has none)
        return OperandConversions{};
      default: return std::nullopt;
    }
  switch (op)
  {
    case P::Plus: case P::Minus: case P::Star: case P::Slash: return best(arithmetic);
    case P::Percent: case P::Amp: case P::Pipe: case P::Caret: case P::Shl: case P::Shr: return best(integral);
    case P::EqEq: case P::NotEq: case P::Less: case P::Greater: case P::LessEq: case P::GreaterEq: case P::Spaceship:
      if (enumLeft && plain[0] == plain[1])
        return OperandConversions{{0, plain[0]}, {0, plain[0]}}; // (`bool operator==(T, T)` of the enumeration T)
      return best(arithmetic);
    case P::AndAnd: case P::OrOr: return best({types.boolType()});
    case P::PlusPlus: case P::MinusMinus: return OperandConversions{}; // (a postfix one's operand and int)
    case P::PlusAssign: case P::MinusAssign: case P::StarAssign: case P::SlashAssign: case P::PercentAssign: case P::AmpAssign: case P::PipeAssign:
    case P::CaretAssign: case P::ShlAssign: case P::ShrAssign:
      if (enumLeft)
        return OperandConversions{}; // (the built-in compound assignments take an arithmetic lvalue)
      return std::nullopt;
    default: return std::nullopt;
  }
}

auto GlobalScope::Impl::objectConversion(FunctionDecl* f, const Ty* lhs) -> OperandConversion
{
  const OperandConversion itself{0, nullptr, true};
  const Ty* cls = lhs ? types.unqualified(types.stripRef(lhs)) : nullptr;
  Decl* owner = f ? owningClassOf(f) : nullptr;
  // (a kpp enum's methods are a class's)
  const bool ofEnum = cls && cls->kind == TyKind::Enum && enumWithMembers(cls);
  if (!cls || !cls->isKnown() || types.isDependent(cls) || !owner || (!ofEnum && (cls->kind != TyKind::Class || owner->kind != NodeKind::ClassDecl)))
    return itself;
  // The class whose member f is as the object has it: its own, or the base that it converts to.
  auto of = [&]() -> const Ty*
  {
    ClassDecl* def = ofEnum || cls->decl == owner ? nullptr : classDefinition(cls);
    if (!def || def == owner)
      return cls;
    // (a using-declaration's: a member of the class it is written in, [over.match.funcs] 4)
    Decl* declaring = owner;
    if (uint32_t symbol = usingSymbol(f); symbol != UINT32_MAX && owner->ownScope && def->ownScope)
    {
      std::vector<std::pair<UsingNameDecl*, Scope*>> usings;
      usingsOnPath(def->ownScope, owner->ownScope, symbol, usings);
      for (auto [u, in] : usings)
      {
        if (in == def->ownScope)
          return cls;
        if (in->owner && declaring == owner)
          declaring = in->owner; // (the first on the way: the nearest)
      }
    }
    const Ty* base = baseOfClass(cls, declaring);
    if (!base)
      base = baseOfClass(cls, owner);
    return base ? types.unqualified(base) : cls;
  }();
  const bool isConst = f->flags & DF_Const, isVolatile = f->flags & DF_Volatile;
  const Ty* object = types.qualified(of, isConst, isVolatile);
  const Ty* given = types.stripRef(lhs);
  const int rank = of != cls ? 3 : given->isConst == isConst && given->isVolatile == isVolatile ? 0 : 1;
  const bool plain = f->refQualifier == FunctionDecl::RefQualifier::None;
  return {rank, f->refQualifier == FunctionDecl::RefQualifier::RValue ? types.rref(object) : types.lref(object), plain};
}

bool GlobalScope::Impl::callableAssignment(ClassDecl* def, FunctionDecl* f)
{
  if (!def || f->parent == def)
    return true;
  for (Decl* m : def->members)
    if (m->kind == NodeKind::UsingNameDecl)
    {
      const QualifiedName& name = static_cast<UsingNameDecl*>(m)->name;
      if (!name.empty() && name.last().special == 2 && P(name.last().opToken) == P::Assign)
        return true;
    }
  return false;
}

auto GlobalScope::Impl::compareImplicitAssignment(ClassDecl* def, const Ty* self, FunctionDecl* f, const Subst& subst, const Ty* rhs) -> int
{
  // A class that declares no copy assignment has an implicit one ([class.copy.assign] 2; deleted where the class
  // declares a move constructor or a move assignment), and a move assignment where it declares none of those nor a
  // destructor (4). It is a candidate beside the operator= the class declares ([over.match.oper] 3, [over.match.funcs]):
  // binding an operand of the class as it is, it beats an operator= that needs a conversion, and on a tie a template
  // ([over.match.best] 2.4). SmallProgressValue's `c = a.progress` with `void operator=(f32)` beside `implicit operator
  // f32()` went through the float, and a copy of the PeerInfo holding one called it for the member (the sanitizer
  // thread's find in the game's ClientPeerInfo, 2026-11-11); `t2 = t1` called a `template<class U> operator=(const U&)`.
  // A forwarding `operator=(U&&)` still takes a non-const lvalue (`T&` binds it better than `const T&`), and an rvalue
  // where the class has no move assignment. The special members are the instance's own: in End<T>, `operator=(const
  // End<i32>&)` is End<i32>'s copy assignment, and End<u8>'s implicit one beats it for an End<u8> (the game's
  // WireDragSource, BasicWireEnd's instance beside WireEnd and PersistentWireEnd, whose `a = b` kpp sent through a
  // temporary WireEnd until 2026-11-30: classes/implicit_assignment_of_an_instance_beats_assignments_from_other_instances).
  // So for a base's that a using-declaration brings in, which leaves the class its implicit ones ([class.copy.assign] 8):
  // until 2026-12-22 `using Base::operator=;` of a `template<class U> Base& operator=(const U&)` took `b1 = b2`.
  if (!def || !self || !f || !rhs || f->params.size() != 1 || (f->templateParams.empty() && selfParameter(f->params[0], def, self)))
    return -1;
  const SpecialMembers special = specialMembersOf(def, self);
  if (special.copyAssignDeclared || !rhs->isKnown() || types.isDependent(rhs))
    return -1;
  Subst deduced = subst;
  if (!f->templateParams.empty())
  {
    deduceCall(f, declaredTypeOf(f, deduced.empty() ? nullptr : &deduced, 0), {rhs}, deduced);
    fillDefaultTemplateArgs(f, deduced);
    for (Decl* p : f->templateParams)
      if (!deduced.find(p))
        return -1; // (not decided here)
  }
  const Ty* param = declaredTypeOf(f->params[0], deduced.empty() ? nullptr : &deduced, 0);
  if (!param || !param->isKnown() || types.isDependent(param) || mentionsUnknown(param))
    return -1;
  // A class taken by value ranks as a `const&` would: C++ tells a binding that adds const from one that does not only
  // between two reference bindings ([over.ics.rank] 3.2.6), and copying an object of the class is no conversion.
  if (!param->isReference() && types.unqualified(param)->kind == TyKind::Class)
    param = types.lref(types.qualified(types.unqualified(param), true, false));
  // The implicit one's parameter: `T&&` for an rvalue where the class has the move assignment, else `const T&`, which `{b}`
  // of a variable b takes as well.
  const Ty* own = types.unqualified(types.stripRef(self));
  bool implicitMove = !special.copyCtorDeclared && !special.moveCtorDeclared && !special.moveAssignDeclared && !special.destructor;
  const Ty* copied = types.lref(types.qualified(own, true, false));
  const Ty* implicitParam = rhs->kind != TyKind::LRef && implicitMove ? types.rref(own) : copied;
  int implicitRank = conversionRank(rhs, implicitParam, 0);
  if (implicitRank >= NotViable && implicitParam != copied)
    implicitRank = conversionRank(rhs, implicitParam = copied, 0);
  if (implicitRank >= NotViable)
    return -1;
  const int rank = conversionRank(rhs, param, 0);
  const Ty* list = types.stripRef(rhs)->isBraceList() ? types.stripRef(rhs) : nullptr;
  // (`move(x)` of a const x: a `U&&` binds it before `const T&` does, [over.ics.rank] 3.2.3)
  if (!list && rank < 4 && rank == implicitRank && rhs->kind != TyKind::LRef && param->kind == TyKind::RRef && implicitParam->kind == TyKind::LRef)
    return -1;
  if (list && isInitializerList(types.unqualified(types.stripRef(param))))
    return implicitRank < 4 && implicitRank < rank ? 1 : -1; // ([over.ics.rank] 3.1: before any other object made of the list)
  if (implicitRank < 4 || rank < 4 || rank >= NotViable)
    return implicitRank < rank || (implicitRank == rank && !f->templateParams.empty()) ? 1 : -1;
  if (list)
  {
    // Of a list, both make an object. One whose constructor is unmarked is not made of one value, and of none first the
    // one that has a default constructor in C++ too (design.md 29: a class keeps its own beside its other constructors).
    const Ty* pack = list->inner && list->inner->kind == TyKind::Pack ? list->inner : nullptr;
    auto makes = [&](const Ty* t)
    {
      const Ty* c = types.unqualified(types.stripRef(t));
      ClassDecl* made = c->kind == TyKind::Class && pack ? classDefinition(c) : nullptr;
      if (!made || pack->args.size() > 1)
        return true;
      if (pack->args.empty())
      {
        bool constructors = false;
        for (Decl* m : membersRead(made))
          if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor))
          {
            constructors = true;
            if (takesArgumentCount(static_cast<FunctionDecl*>(m), 0))
              return true;
          }
        return !constructors;
      }
      bool ambiguous = false;
      if (chooseListConstructor(c, list, nullptr, &ambiguous) || ambiguous)
        return true;
      const Ty* inheritedFrom = nullptr;
      FunctionDecl* constructor = chooseConstructor(c, {pack->args[0]}, nullptr, &inheritedFrom, false, &ambiguous);
      const Subst of = constructor ? substFor(inheritedFrom ? inheritedFrom : c) : Subst{};
      return !constructor || ambiguous || !isExplicit(constructor, of.empty() ? nullptr : &of);
    };
    if (const bool own = makes(param); makes(implicitParam) != own)
      return own ? -1 : 1;
  }
  if (const int order = compareUserDefined(rhs, implicitParam, param))
    return -order;
  return f->templateParams.empty() ? 0 : 1;
}

auto GlobalScope::Impl::freeOperatorBeatsMember(FunctionDecl* free, const Subst& freeSubst, FunctionDecl* member, const Subst& memberSubst,
                                                         const Ty* lhs, const Ty* rhs) -> bool
{
  return compareFreeWithMember(free, freeSubst, member, memberSubst, lhs, rhs) == 1;
}

auto GlobalScope::Impl::compareFreeWithMember(FunctionDecl* free, const Subst& freeSubst, FunctionDecl* member, const Subst& memberSubst,
                                                       const Ty* lhs, const Ty* rhs) -> int
{
  const size_t arity = rhs ? 2 : 1;
  if (!free || !member)
    return 2;
  // (their classes' arguments alone: a template's own are deduced from the operands)
  auto ofClass = [](const FunctionDecl* f, const Subst& s)
  {
    Subst out;
    for (const Subst::Pair& p : s.pairs)
      if (std::find(f->templateParams.begin(), f->templateParams.end(), p.param) == f->templateParams.end())
        out.pairs.push_back(p);
    return out;
  };
  const Subst freeArgs = ofClass(free, freeSubst), memberArgs = ofClass(member, memberSubst);
  std::vector<const Ty*> operands{lhs};
  if (arity == 2)
    operands.push_back(rhs);
  std::vector<size_t> tied;
  bool builtinTied = false;
  const size_t chosen = chooseOperator({{member, memberArgs.empty() ? nullptr : &memberArgs, true}, {free, freeArgs.empty() ? nullptr : &freeArgs, false}},
                                       P(member->name.last().opToken), operands, tied, builtinTied);
  return chosen == SIZE_MAX ? 2 : !tied.empty() ? 0 : chosen == 1 ? 1 : -1;
}
