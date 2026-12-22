// GlobalScope::Impl::Walker: whether C++ forms an expression of operands of these types, for a requirement and a
// substitution, whose answer is all that a wrong one shows in ([temp.deduct] 8, [expr.prim.req.simple]): the casts,
// constructions, deletions and conditions. In a body each is an error of its own, the checker's or the code generator's.
#include "GlobalScopeImpl.hpp"

auto GlobalScope::Impl::Walker::inClassOf(const Ty* t) -> bool
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  Scope* own = t && t->kind == TyKind::Class ? impl.classScopeOf(t) : nullptr;
  if (!own)
    return false;
  std::vector<Scope*> context;
  if (Decl* code = bodyOf ? bodyOf : probedBody)
    impl.accessContext(code, context);
  for (Scope* s = scope; s; s = s->parent)
    if (s->kind == ScopeKind::Class)
      context.push_back(s);
  return std::find(context.begin(), context.end(), own) != context.end();
}

// t without the const and volatile of it and of what it points to, at every level.
static const Ty* bare(TypeTable& types, const Ty* t, int depth = 0)
{
  if (t->kind == TyKind::LRef)
    return types.lref(bare(types, t->inner, depth));
  if (t->kind == TyKind::RRef)
    return types.rref(bare(types, t->inner, depth));
  t = types.unqualified(t);
  if (depth > 16 || !t->inner)
    return t;
  if (t->kind == TyKind::Pointer)
    return types.pointer(bare(types, t->inner, depth + 1));
  if (t->kind == TyKind::Array && !t->decl)
    return types.arrayLike(t, bare(types, t->inner, depth + 1));
  return t;
}

auto GlobalScope::Impl::Walker::losesQualifiers(const Ty* from, const Ty* to) -> bool
{
  for (int depth = 0; depth < 16 && from && to; ++depth)
  {
    if ((Impl::isConstObject(from) && !Impl::isConstObject(to)) || (Impl::isVolatileObject(from) && !Impl::isVolatileObject(to)))
      return true;
    from = types.unqualified(from);
    to = types.unqualified(to);
    if (from->kind != to->kind || (from->kind != TyKind::Pointer && from->kind != TyKind::Array))
      return false;
    from = from->inner;
    to = to->inner;
  }
  return false;
}

auto GlobalScope::Impl::Walker::castForms(CastForm form, Expr* operand, const Ty* from, const Ty* to) -> bool
{
  if (!told(from) || !told(to))
    return true;
  const Ty* source = types.stripRef(from);
  const Ty* f = types.unqualified(source);
  const Ty* t = types.unqualified(types.stripRef(to));
  if (f->isBraceList() || t->isBraceList() || f->kind == TyKind::Pack || t->kind == TyKind::Pack)
    return true;
  const bool reference = to->isReference();
  if (!reference && t->kind == TyKind::Void)
    return form == CastForm::Static || form == CastForm::Explicit;
  if (f->kind == TyKind::Void)
    return false;
  // The operand as a prvalue: an array and a function as the pointers they decay to.
  const Ty* value = f->kind == TyKind::Array && f->inner ? types.pointer(f->inner) : f->kind == TyKind::Function ? types.pointer(f) : f;
  auto classLike = [](const Ty* x) { return x->kind == TyKind::Class || x->kind == TyKind::Lambda; };
  auto integral = [](const Ty* x) { return x->kind == TyKind::Bool || x->kind == TyKind::Char || x->kind == TyKind::Int; };
  // The two alike but for their qualifiers ([conv.qual] 2).
  auto similar = [&](const Ty* a, const Ty* b) { return bare(types, a) == bare(types, b); };
  switch (form)
  {
    case CastForm::Const:
      // [expr.const.cast] 3, 4: between pointers to objects, or to data members, that differ in their qualifiers alone, and to a
      // reference as between the pointers: an lvalue's to an lvalue reference, a glvalue's or a class prvalue's to an rvalue one.
      if (reference)
        return (from->kind == TyKind::LRef || (to->kind == TyKind::RRef && (from->isReference() || classLike(f) || f->kind == TyKind::Array))) &&
               t->kind != TyKind::Function && similar(f, t);
      return ((t->kind == TyKind::Pointer && value->kind == TyKind::Pointer) || (t->kind == TyKind::MemberPointer && value->kind == TyKind::MemberPointer)) &&
             t->inner->kind != TyKind::Function && similar(value, t);
    case CastForm::Dynamic:
    {
      // [expr.dynamic.cast]: a pointer or a glvalue of a class, to a pointer or a reference to the class, to a base of it, or to
      // any class where its own is polymorphic; a pointer to void* there too.
      const Ty* object = reference ? source : value->kind == TyKind::Pointer ? value->inner : nullptr;
      const Ty* target = reference ? to->inner : t->kind == TyKind::Pointer ? t->inner : nullptr;
      if (!object || !target || (to->kind == TyKind::LRef && from->kind != TyKind::LRef))
        return false;
      const Ty* o = types.unqualified(object);
      const Ty* w = types.unqualified(target);
      if (o->kind == TyKind::Lambda && o == w)
        return !losesQualifiers(object, target);
      if (o->kind != TyKind::Class || (w->kind != TyKind::Class && (reference || w->kind != TyKind::Void)) || losesQualifiers(object, target))
        return false;
      if (o == w)
        return true;
      if (w->kind == TyKind::Class && impl.isBaseClass(w, o))
        return impl.publicBaseOf(o, w).value_or(true) || inClassOf(o);
      return impl.polymorphicClass(o).value_or(true);
    }
    case CastForm::Reinterpret:
    {
      // [expr.reinterpret.cast]: a glvalue as another object's, a pointer and an integer that holds it, an integer or an
      // enumeration and a pointer, two pointers, two pointers to members of one kind, and a scalar that is no number of a
      // fraction to its own type. Not nullptr to a pointer (11), and no class.
      if (reference)
        return from->isReference() && !losesQualifiers(source, to->inner);
      if (value == t)
        return integral(t) || t->kind == TyKind::Enum || t->kind == TyKind::Pointer || t->kind == TyKind::MemberPointer;
      if (t->kind == TyKind::Pointer)
        return integral(value) || value->kind == TyKind::Enum || (value->kind == TyKind::Pointer && !losesQualifiers(value->inner, t->inner));
      if (t->kind == TyKind::MemberPointer)
        return value->kind == TyKind::MemberPointer && (value->inner->kind == TyKind::Function) == (t->inner->kind == TyKind::Function) &&
               !losesQualifiers(value->inner, t->inner);
      return integral(t) && t->kind != TyKind::Bool && (value->kind == TyKind::Pointer || value->kind == TyKind::Nullptr) && t->bits >= types.sizeType()->bits;
    }
    case CastForm::Explicit:
    {
      // `(T)e` and `T(e)`, [expr.cast] 4: what const_cast does, static_cast, reinterpret_cast, or one of these two and a
      // const_cast after it, a static_cast to or from a base out of reach too.
      if (!reference && classLike(t))
        return castForms(CastForm::Static, operand, from, to);
      if (castForms(CastForm::Const, operand, from, to) || castForms(CastForm::Static, operand, from, to))
        return true;
      if (classLike(f) && !reference) // (its conversion function's pointer to const, whose const the const_cast after it takes)
        return t->kind == TyKind::Pointer && t->inner->kind != TyKind::Function &&
               impl.traitValue("isConstructible", {types.pointer(types.qualified(t->inner, true, t->inner->isVolatile)), from}).value_or(true);
      const Ty* bareFrom = bare(types, from);
      const Ty* bareTo = bare(types, to);
      const Ty* bf = types.unqualified(types.stripRef(bareFrom));
      const Ty* bt = types.unqualified(types.stripRef(bareTo));
      if (reference && classLike(bf) && classLike(bt) && (impl.isBaseClass(bf, bt) || impl.isBaseClass(bt, bf)))
        return to->kind == TyKind::RRef || from->kind == TyKind::LRef;
      return castForms(CastForm::Static, operand, bareFrom, bareTo) || castForms(CastForm::Reinterpret, operand, bareFrom, bareTo);
    }
    case CastForm::Static:
      break;
  }
  // [expr.static.cast] 4: what a direct-initialization of a T from the operand takes, a reference's as well.
  if (reference)
  {
    if (impl.traitValue("isConstructible", {to, from}) != std::optional<bool>(false))
      return true;
    // (3, 2: an lvalue as an rvalue of its type or a base's; an object of a base as one of the class derived from it)
    const Ty* target = to->inner;
    bool up = f == t || (classLike(f) && classLike(t) && impl.isBaseClass(t, f));
    bool down = classLike(f) && classLike(t) && impl.isBaseClass(f, t);
    if ((!up && !down) || losesQualifiers(source, target) || (to->kind == TyKind::LRef && from->kind != TyKind::LRef))
      return false;
    const Ty* derived = up ? f : t;
    return f == t || impl.publicBaseOf(derived, up ? t : f).value_or(true) || inClassOf(derived);
  }
  if (classLike(f) || classLike(t) || t->kind == TyKind::Array || t->kind == TyKind::Function)
    return initializesItself(t, {from}) || impl.traitValue("isConstructible", {t, from}) != std::optional<bool>(false);
  return staticCastRefused(operand, from, to).empty();
}

auto GlobalScope::Impl::Walker::castRefused(CastForm form, Expr* operand, const Ty* from, const Ty* to) -> bool
{
  if ((!probing && !substituting) || !operand)
    return false;
  return functionsWithoutTarget(operand) ? !castChooses(operand, to) : !castForms(form, operand, argumentType(operand, from, types), to);
}

auto GlobalScope::Impl::Walker::castChooses(Expr* functions, const Ty* to) -> bool
{
  if (!told(to))
    return true;
  const Ty* t = types.unqualified(types.stripRef(to));
  const bool member = t->kind == TyKind::MemberPointer;
  const Ty* want = member || t->kind == TyKind::Pointer ? t->inner : t;
  if (want->kind == TyKind::Class)
    return true; // (a constructor's parameter chooses: the class's own conversions)
  OverloadSetArgument set;
  if (want->kind != TyKind::Function || !overloadSetArgument(functions, 0, set))
    return false;
  if (!set.set.overloads)
    return true;
  std::vector<Entry> alike; // (a member function only by a pointer to a member, another by none)
  for (const Entry& e : *set.set.overloads)
    if (e.decl && e.decl->kind == NodeKind::FunctionDecl &&
        member == (e.decl->parent && e.decl->parent->kind == NodeKind::ClassDecl && !(e.decl->flags & DF_Static)))
      alike.push_back(e);
  set.set.overloads = &alike;
  set.withTemplates = true;
  return setHasFunctionOf(set, want);
}

auto GlobalScope::Impl::Walker::unformedType(const Ty* t) -> const Ty*
{
  if (!t || !t->isKnown())
    return t;
  if (t->kind == TyKind::Pack)
    for (const Ty* one : t->args)
      if (one && !one->isKnown())
        return one;
  return nullptr;
}

auto GlobalScope::Impl::Walker::foldRefused(FoldExpr* f, const Ty* elements, bool right, const Ty* initType) -> bool
{
  Expr* init = right ? f->rhs : f->lhs;
  if ((!probing && !substituting) || (init && !told(initType)) || !std::all_of(elements->args.begin(), elements->args.end(), [&](const Ty* t) { return told(t); }))
    return false;
  if (elements->args.empty() && !init) // ([temp.variadic] 10: true, false, void() or nothing)
    return f->op != uint32_t(P::AndAnd) && f->op != uint32_t(P::OrOr) && f->op != uint32_t(P::Comma);
  std::vector<const Ty*> operands;
  for (const Ty* t : elements->args)
    operands.push_back(argumentType(right ? f->lhs : f->rhs, t, types));
  if (init)
    operands.insert(right ? operands.end() : operands.begin(), argumentType(init, initType, types));
  if (right) // (E1 op (E2 op E3): from the last)
    std::reverse(operands.begin(), operands.end());
  auto operand = [&](const Ty* t) {
    auto* one = impl.instanceArena().make<DefaultArgumentExpr>(); // (an expression of this type)
    one->kind = NodeKind::DefaultArgumentExpr;
    one->token = f->token;
    one->ty = t;
    return one;
  };
  const Ty* folded = operands.empty() ? nullptr : operands[0];
  for (size_t i = 1; i < operands.size(); ++i)
  {
    auto* step = impl.instanceArena().make<BinaryExpr>();
    step->kind = NodeKind::BinaryExpr;
    step->token = f->token;
    step->op = f->op;
    step->isKeyword = false;
    step->lhs = operand(right ? operands[i] : folded);
    step->rhs = operand(right ? folded : operands[i]);
    folded = walkExpr(step);
    if (!folded || !folded->isKnown())
      return true;
    folded = argumentType(step, folded, types);
  }
  return false;
}

auto GlobalScope::Impl::Walker::unformedArgument(Span<Expr*> args) -> const Ty*
{
  if (!probing && !substituting)
    return nullptr;
  for (Expr* a : args)
    if (a && a->kind == NodeKind::BraceInitExpr)
    {
      if (const Ty* failed = unformedArgument(static_cast<BraceInitExpr*>(a)->args))
        return failed;
    }
    else if (const Ty* failed = a ? unformedType(a->ty) : nullptr; failed && !namesFunctionsWithoutTarget(a))
      return failed;
  return nullptr;
}

auto GlobalScope::Impl::Walker::constructionRefused(const Ty* t, Span<Expr*> args, bool allocated) -> bool
{
  if ((!probing && !substituting) || !told(t))
    return false;
  if (!allocated && args.size() == 1 && functionsWithoutTarget(args[0]))
    return !castChooses(args[0], t);
  std::vector<Expr*> from;
  std::vector<const Ty*> given = argTypesOf(args, &from);
  std::vector<const Ty*> traitArgs{t};
  for (const Ty* a : given)
  {
    if (!told(a) || a->kind == TyKind::Pack || a->isBraceList())
      return false; // (not told here)
    traitArgs.push_back(a);
  }
  const Ty* k = types.unqualified(t);
  if (k->isBraceList() || Impl::lambdaOf(k))
    return false;
  // `new T(args)` makes an object ([expr.new] 1), initialized as one declared.
  if (allocated)
  {
    if (t->isReference() || k->kind == TyKind::Void || k->kind == TyKind::Function)
      return true;
    if (k->kind == TyKind::Array) // (its elements: the caller's; `new T(a, b)` as the aggregate, [dcl.init] 16.5)
      return (k->count && given.size() > k->count) ||
             std::any_of(given.begin(), given.end(), [&](const Ty* g) { return impl.conversionRank(g, k->inner) >= NotViable; });
  }
  // `T()` is a value of an object type or void, `T(a)` the cast `(T)a`, `T(a, b)` an object made of them, no array
  // ([expr.type.conv] 2).
  else if (given.size() == 1 && from.size() == 1)
    return !castForms(CastForm::Explicit, from[0], given[0], t);
  else if (t->isReference() || k->kind == TyKind::Array || k->kind == TyKind::Function)
    return true;
  if (k->kind == TyKind::Void)
    return !given.empty();
  if (given.empty() && k->kind != TyKind::Class)
    return false;
  // (`new T(args)` calls no destructor, which the trait asks for)
  if (allocated && k->kind == TyKind::Class && impl.destructible(k) == std::optional<bool>(false))
  {
    if (given.empty())
      return !missingDefaultConstructor(t).empty();
    bool ambiguous = false;
    return types.unqualified(types.stripRef(given[0])) != k && impl.classDefinition(k) && !impl.chooseConstructor(k, given, nullptr, nullptr, false, &ambiguous);
  }
  return !initializesItself(t, given) && impl.traitValue("isConstructible", traitArgs) == std::optional<bool>(false);
}

auto GlobalScope::Impl::Walker::deletionRefused(const Ty* operand) -> bool
{
  if ((!probing && !substituting) || !told(operand))
    return false;
  // A pointer to an object, or a class's one implicit conversion to such ([expr.delete] 1, 2).
  const Ty* p = types.unqualified(types.stripRef(operand));
  if (p->kind == TyKind::Class)
  {
    if (!impl.classDefinition(p) || hasUnknownBase(impl.classScopeOf(p), 0))
      return false;
    bool ambiguous = false;
    p = impl.subscriptPointerOf(argumentType(nullptr, operand, types), &ambiguous);
    if (!p)
      return true;
  }
  if (p->kind != TyKind::Pointer)
    return true;
  const Ty* object = types.unqualified(p->inner);
  if (object->kind == TyKind::Void || object->kind == TyKind::Function)
    return true;
  return object->kind == TyKind::Class && impl.destructible(object) == std::optional<bool>(false) && !inClassOf(object);
}

auto GlobalScope::Impl::Walker::destructionRefused(const Ty* object) -> bool
{
  if ((!probing && !substituting) || !told(object))
    return false;
  const Ty* o = types.unqualified(types.stripRef(object));
  if (o->kind == TyKind::Void || o->kind == TyKind::Array || o->kind == TyKind::Function)
    return true;
  return o->kind == TyKind::Class && impl.destructible(o) == std::optional<bool>(false) && !inClassOf(o);
}

auto GlobalScope::Impl::Walker::throwRefused(Expr* operand, const Ty* t) -> bool
{
  if ((!probing && !substituting) || !told(t))
    return false;
  const Ty* thrown = types.unqualified(types.decay(types.stripRef(t)));
  if (thrown->kind == TyKind::Void)
    return true;
  return thrown->kind == TyKind::Class && !thrown->isBraceList() && impl.classDefinition(thrown) &&
         impl.traitValue("isConstructible", {thrown, argumentType(operand, t, types)}) == std::optional<bool>(false);
}

auto GlobalScope::Impl::Walker::memberPointerRefused(BinaryExpr* b, const Ty* pointer) -> bool
{
  const Ty* object = b->lhs ? b->lhs->ty : nullptr;
  if ((!probing && !substituting) || !told(object) || !told(pointer) || pointer->args.empty())
    return false;
  object = types.stripRef(object);
  if (P(b->op) == P::ArrowStar)
  {
    if (object->kind != TyKind::Pointer && object->kind != TyKind::Array)
      return true;
    object = object->inner;
  }
  const Ty* o = types.unqualified(object);
  const Ty* c = types.unqualified(pointer->args[0]);
  if (o->kind != TyKind::Class || (o != c && (!impl.isBaseClass(c, o) || (impl.publicBaseOf(o, c) == std::optional<bool>(false) && !inClassOf(o)))))
    return true;
  // (a member function called on an object more const or volatile than it takes)
  return pointer->inner->kind == TyKind::Function && ((object->isConst && !(pointer->inner->memberQualifiers() & TypeTable::MemberConst)) ||
                                                      (object->isVolatile && !(pointer->inner->memberQualifiers() & TypeTable::MemberVolatile)));
}

auto GlobalScope::Impl::Walker::conditionRefused(const Ty* t) -> bool
{
  if ((!probing && !substituting) || !told(t))
    return false;
  // A value converted to bool as `bool b(value);` converts it ([conv.general] 4): no scoped enumeration's, no explicit type's
  // (design.md 33), and a class's by its conversion function.
  const Ty* v = types.unqualified(types.stripRef(t));
  if (v->kind == TyKind::Void)
    return true;
  if (v->kind == TyKind::Enum)
    return v->decl && v->decl->kind == NodeKind::EnumDecl && (static_cast<EnumDecl*>(v->decl)->isClass || static_cast<EnumDecl*>(v->decl)->isExplicitType);
  return v->kind == TyKind::Class && !v->isBraceList() && impl.classDefinition(v) && !hasUnknownBase(impl.classScopeOf(v), 0) &&
         !impl.convertsByOperator(t, types.boolType(), 0, 0, true);
}

auto GlobalScope::Impl::Walker::listAssignmentRefused(const Ty* object, const Ty* lhs, BraceInitExpr* list, uint32_t token) -> bool
{
  const Ty* t = types.unqualified(object);
  if (list->text || !list->designators.empty() || t->isBraceList() || Impl::lambdaOf(t))
    return false; // (not told here)
  if (t->kind == TyKind::Void || t->kind == TyKind::Array || t->kind == TyKind::Function)
    return true;
  if (t->kind != TyKind::Class)
    return !probedAssignment(object, lhs, t) || listInitializationRefused(t, list->args);
  Expr* value = list;
  std::vector<const Ty*> given = argTypesOf(Span<Expr*>{&value, 1});
  if (given.size() != 1 || !given[0]->isBraceList() || !impl.classDefinition(t))
    return false;
  const Ty* result = overloadedOperator(P::Assign, lhs, given[0], token, 2, false, lhs, list);
  if (!result || !result->isKnown())
    return true;
  if (operatorCall != OperatorCall::Builtin)
    return false; // (an operator= of its own, which takes the list)
  if (list->args.empty())
    return impl.traitValue("isConstructible", {t}) == std::optional<bool>(false);
  return listInitializationRefused(t, list->args) || (list->args.size() == 1 && explicitByDefaultOn() && explicitListConstructor(t, list)); // (checkExplicitListCopy)
}
