// struct Emitter's members: expressions: rvalues, unary and binary operators, three-way comparison;
// their declarations in Expressions.hpp, part of the struct's body in Codegen/Emitter.hpp. A
// translation unit of its own since 2026-11-05 (codegen.cpp split, stage 2), moved without a
// change.
#include "Emitter.hpp"

// The declarations of the class and enumeration instances in t whose aliases TypeTable::sourceName looks up, each once: t's
// own and its arguments', through pointers, references and arrays (qualifiednameof's name, Shared::namesWritten).
static void instancesNamed(const Ty* t, std::vector<const Decl*>& out)
{
  while (t && (t->kind == TyKind::Pointer || t->isReference() || t->kind == TyKind::Array))
    t = t->inner;
  if (!t || (t->kind != TyKind::Class && t->kind != TyKind::Enum) || t->args.empty())
    return;
  if (t->decl && std::find(out.begin(), out.end(), t->decl) == out.end())
    out.push_back(t->decl);
  for (const Ty* a : t->args)
    if (a && a->kind == TyKind::Pack)
      for (const Ty* element : a->args)
        instancesNamed(element, out);
    else if (a && a->kind != TyKind::Value)
      instancesNamed(a, out);
}

auto codegen::Emitter::arrowOperand(Value p, Node* at) -> Value
{
  for (int depth = 0; depth < maxArrowChain && isClass(p.ty); ++depth)
  {
    const Ty* foundIn = nullptr;
    if (!findMemberFunction(p.ty, "operator->", {}, conversionObject(p), at, &foundIn, true))
      break;
    p = callRvalue(operatorCall(p, "operator->", {}, at, true), at);
  }
  return p;
}

auto codegen::Emitter::baseInstantiation(const Ty* derived, Decl* baseDecl, Node* at) -> const Ty*
{
  ClassDecl* target = classDef(baseDecl, at);
  StructInfo& info = structFor(derived, at);
  std::vector<const Ty*> candidates;
  for (auto& [baseDef, index] : info.bases)
    candidates.push_back(info.fieldTypes[index]);
  for (const Ty* b : candidates)
  {
    if (static_cast<ClassDecl*>(canonicalClass(b, at)->decl) == target)
      return canonicalClass(b, at);
    if (const Ty* deeper = baseInstantiation(b, baseDecl, at))
      return deeper;
  }
  return nullptr;
}

auto codegen::Emitter::isOrDerivesFrom(const Ty* derived, const Ty* base, Node* at) -> bool
{
  std::vector<std::pair<std::string, uint32_t>> path;
  return basePath(derived, base, path, at);
}

auto codegen::Emitter::addressedTemplateArgs(FunctionDecl* f, NameExpr* n, Expr* e, TemplateArgs& fargs) -> void
{
  const NamePart& last = n->name.last();
  size_t given = 0;
  // A pack takes the rest (`getOrCreate<Expression, const NoiseExpression&, const NoiseExpression&>`), wherever it stands (the
  // parameters after it are deduced or their defaults), and is empty when nothing is left for it.
  size_t packAt = paramOfWritten(f->templateParams, f->templateParams.size());
  std::vector<const Ty*> packElements;
  for (size_t i = 0; i < last.templateArgs.size(); ++i)
  {
    Node* arg = last.templateArgs[i];
    TemplateArgs none;
    const Ty* t = nullptr;
    if (uint8_t(arg->kind) > uint8_t(NodeKind::PackType))
    {
      // `checkArray<16>`: a constant argument, its parameter's type.
      Decl* param = i < f->templateParams.size() ? f->templateParams[i] : nullptr;
      std::optional<int64_t> v = requiredInteger(static_cast<Expr*>(arg));
      if (const Ty* of = v ? valueParamType(param, arg, typingContext(), currentArgs ? *currentArgs : none) : nullptr)
        t = types.valueType(of, *v);
      else
      {
        // `&call<&Obj::weight>`, `&viaTyped<double, &Obj::weight>`: a function or a member as the argument, the value an
        // instantiation takes for it (until 2026-11-23 "a constant argument the compiler could not evaluate"), of the
        // parameter's type under the arguments before it and the class's, fargs (`&callIt<Spec, u32, over>` of
        // `template<typename Tspec, typename Textra, u16 (*F)(const Tspec*, Textra)>`).
        t = global.templateArgumentIn(arg, param, typingContext(), currentArgs ? *currentArgs : none, &fargs);
        if (!t || !t->isKnown() || types.isDependent(t) || !t->decl)
          unsupported(e, "a constant argument the compiler could not evaluate in the address of a function template");
      }
    }
    else if (Decl* param = f->templateParams.empty() ? nullptr : f->templateParams[std::min(i, f->templateParams.size() - 1)];
             param && !static_cast<TemplateParamDecl*>(param)->isType)
      t = global.templateArgumentIn(arg, param, typingContext(), currentArgs ? *currentArgs : none, &fargs); // `&bytes<Color::Red>`, `&choose<bool(flag)>`: a name, a cast that the parser read as a type; `&total<Ts::count...>`
    else
      t = global.typeOfAstIn(static_cast<Type*>(arg), typingContext(), currentArgs ? *currentArgs : none);
    if (packAt < f->templateParams.size() && i >= packAt)
    {
      if (t && t->kind == TyKind::Pack)
        packElements.insert(packElements.end(), t->args.begin(), t->args.end()); // `Args...` of the enclosing instance
      else
        packElements.push_back(t);
      continue;
    }
    if (i >= f->templateParams.size())
      break;
    fargs.pairs.push_back({f->templateParams[i], t});
    ++given;
  }
  auto bindPack = [&]
  {
    fargs.pairs.push_back({f->templateParams[packAt], types.pack(Span<const Ty*>{packElements.data(), uint32_t(packElements.size())})});
    ++given;
  };
  if (!packElements.empty())
    bindPack();
  // The checker typed the name as the instance a function pointer of a known type wants
  // (`construct<Neg>` for a `const Expr& (*)(const Expr&)`, the trailing pack deduced
  // from its parameters): the arguments not written, deduced the same way.
  const Ty* typed = e->ty ? withCurrentArgs(types.unqualified(types.stripRef(e->ty))) : nullptr;
  if (typed && (typed->kind == TyKind::Pointer || typed->kind == TyKind::MemberPointer))
    typed = typed->inner;
  if (given < f->templateParams.size() && typed && typed->kind == TyKind::Function && typed->isKnown() && !types.isDependent(typed))
  {
    std::vector<const Ty*> paramTypes(typed->args.begin(), typed->args.end());
    global.deduceArgs(f, paramTypes, fargs);
    given = 0;
    for (Decl* p : f->templateParams)
      for (auto& [d, t] : fargs.pairs)
        if (d == p)
        {
          ++given;
          break;
        }
  }
  if (packAt < f->templateParams.size() && given + 1 == f->templateParams.size() &&
      std::none_of(fargs.pairs.begin(), fargs.pairs.end(), [&](const auto& pair) { return pair.first == f->templateParams[packAt]; }))
    bindPack();
  if (given < f->templateParams.size())
    unsupported(e, "taking the address of a function template without all its arguments");
}

auto codegen::Emitter::operatorRvalue(Value v, Node* e) -> Value
{
  if (!operatorWatch || e != operatorWatch->step)
    return callRvalue(v, e);
  operatorWatch->seen = true;
  operatorWatch->returned = v;
  return operatorWatch->place ? v : callRvalue(v, e);
}

auto codegen::Emitter::callRvalue(Value v, Node* at) -> Value
{
  if (v.ty && v.ty->isReference())
  {
    if (isClass(types.stripRef(v.ty)))
      return {v.text, types.unqualified(types.stripRef(v.ty)), false};
    return load(v.text, v.ty, at);
  }
  return v;
}

auto codegen::Emitter::freeDereference(UnaryExpr* u) -> FunctionDecl*
{
  const Ty* cls = u->operand->ty && u->operand->ty->isKnown() ? types.unqualified(types.stripRef(u->operand->ty)) : nullptr;
  if (!cls || !isClass(cls) || u->calleeMember)
    return nullptr;
  if (FunctionDecl* chosen = recordedOperator(u))
    return chosen;
  if (choicesRecorded && u->call != OperatorCall::Undecided)
    return nullptr;
  const Ty* object = argumentType(u->operand, u->operand->ty, types);
  const Ty* in = nullptr;
  FunctionDecl* member = findMemberFunction(cls, operatorName(P::Star), {}, object, u, &in, true);
  if (member && !freeOperatorBeats(member, in, P::Star, object, nullptr, u))
    return nullptr;
  return freeOperator(P::Star, object, nullptr, u);
}

auto codegen::Emitter::operatorPlace(Expr* e, Value& value) -> std::optional<std::string>
{
  OperatorWatch watch{e, true};
  {
    Restore restoreWatch(operatorWatch);
    operatorWatch = &watch;
    value = rvalue(e);
  }
  return watch.seen ? std::optional<std::string>(resultAddress(watch.returned, e)) : std::nullopt;
}

auto codegen::Emitter::rvalue(Expr* e) -> Value
{
  std::optional<Value> kept = extendingObjects.empty() ? std::nullopt : extendedTemporary(e);
  Value v = kept ? *kept : rvalueOf(e);
  // (a const or volatile object as the checker typed it: the conversion operator a const or volatile object takes)
  if (v.ty && (!v.ty->isConst || !v.ty->isVolatile) && isClass(v.ty) && e->ty && e->ty->isKnown() && !types.isDependent(e->ty))
    if (const Ty* declared = types.stripRef(e->ty); ((declared->isConst && !v.ty->isConst) || (declared->isVolatile && !v.ty->isVolatile)) && isClass(declared) &&
                                                    classKey(declared) == classKey(v.ty))
      v.ty = types.qualified(v.ty, v.ty->isConst || declared->isConst, v.ty->isVolatile || declared->isVolatile);
  // (an lvalue: a name, a member, a call or cast giving T&; an rvalue: a temporary, `move(x)`, a call giving T or T&&)
  if (isClass(v.ty) && e->ty && e->ty->isKnown() && !types.isDependent(e->ty))
    v.category = isLvalueExpression(e) || e->ty->kind == TyKind::LRef ? Value::Category::Lvalue : Value::Category::Rvalue;
  return v;
}

// A fold of assignments: `((E1 op E2) op ...) op En` and `E1 op (E2 op (... op En))` ([temp.variadic] 10). An assignment
// evaluates its right operand before its left one ([expr.ass] 1), so the operands from the last one back: a left fold's right
// operands all before E1 and any of its assignments, a right fold's each assignment as its left operand is reached. Each step
// is `a op b` as binary() emits it, a class's or an enumeration's own operator as in a plain assignment. Its result is E1, the
// object (foldAssignedPlace, for lvalue), a fold of one operand that operand.
auto codegen::Emitter::foldOfAssignments(FoldExpr* f, Expr* pattern, Expr* init, bool right, Decl* typePack) -> Value
{
  std::deque<PlaceName> places;
  std::deque<NamedCastExpr> casts;
  std::deque<BinaryExpr> steps;
  const Ty* bound = typePack ? boundPack(typePack) : nullptr;
  if (typePack && !bound)
    unsupported(f, "a fold of assignments over a pack that is not bound here");
  size_t operands = (typePack ? bound->args.size() : packElementCount(pattern, f)) + (init ? 1 : 0);
  if (operands == 0)
    unsupported(f, "a fold over an empty pack without an initial value");
  auto fromTheLast = [&](auto&& visit)
  {
    if (init && right)
      visit(init);
    if (typePack)
      forEachTypePackElement(typePack, [&](size_t) { visit(pattern); }, pattern, true);
    else
      forEachPackElement(pattern, f, [&](size_t) { visit(pattern); }, true);
    if (init && !right)
      visit(init);
  };
  auto place = [&](Expr* x) -> Expr*
  {
    if (bitfieldNamed(x))
      unsupported(f, "a fold of assignments to a bit field");
    foldAssignedPlace = lvalue(x);
    foldAssignedAt = f;
    return &places.emplace_back(*this, foldAssignedPlace, types.unqualified(types.stripRef(x->ty)), f->token).name;
  };
  // A value standing as an operand: a scalar in a slot of its own, a class's object as itself, a temporary as an xvalue.
  auto standIn = [&](const Value& v) -> Expr*
  {
    const Ty* t = types.unqualified(types.stripRef(v.ty));
    std::string at = v.text;
    if (!isClass(t))
    {
      at = newObjectSlot(t, f);
      store(v, at, t, f);
    }
    PlaceName& named = places.emplace_back(*this, at, t, f->token);
    if (isClass(t) && !v.isTemporary)
      return &named.name;
    NamedCastExpr& cast = casts.emplace_back();
    cast.kind = NodeKind::NamedCastExpr;
    cast.token = f->token;
    cast.castKind = Kw::static_cast_;
    cast.operand = &named.name;
    cast.ty = isClass(t) ? types.rref(t) : t;
    return &cast;
  };
  auto assign = [&](Expr* target, const Value& value)
  {
    if (value.ty && types.stripRef(value.ty)->kind == TyKind::Void)
      unsupported(f, "a fold of assignments over an operator that gives nothing");
    BinaryExpr& step = steps.emplace_back();
    step.kind = NodeKind::BinaryExpr;
    step.token = f->token;
    step.op = f->op;
    step.lhs = target;
    step.rhs = standIn(value);
    return binary(&step);
  };
  size_t seen = 0;
  Value result{"", types.voidType()};
  if (operands == 1 && (!f->ty || f->ty->kind != TyKind::LRef)) // (one operand, a value: `(1 += ... += none)`)
  {
    fromTheLast([&](Expr* x) { result = rvalue(x); });
    return result;
  }
  if (right)
  {
    fromTheLast([&](Expr* x)
    {
      if (++seen == 1 && operands > 1)
        result = rvalue(x);
      else if (Expr* target = place(x); seen == 1)
        result = rvalue(target); // (one operand: the fold is it)
      else
        result = assign(target, result);
    });
    return result;
  }
  std::vector<Value> assigned;
  Expr* target = nullptr;
  fromTheLast([&](Expr* x)
  {
    if (++seen < operands)
      assigned.push_back(rvalue(x));
    else
      target = place(x);
  });
  if (assigned.empty())
    return rvalue(target);
  for (size_t i = assigned.size(); i-- > 0;)
  {
    result = assign(target, assigned[i]);
    if (isClass(types.stripRef(target->ty)) && i > 0) // (what a class's own operator gave takes the next one)
      target = standIn(result);
  }
  return result;
}

// A fold with an operand of a class, a closure or an enumeration ([expr.prim.fold], [temp.variadic] 10): an operator
// function may be called at any step, so each step is `a op b` as binary() emits it, the operator its operands' types
// choose (the fold's one node records no choice for each element). `((init op E0) op E1) op E2` calls each operator
// before the next element is evaluated, as `<<` sequences them; `E0 op (E1 op (E2 op init))` evaluates every element,
// then calls the innermost operator first. Each operand is what it is in C++: a step takes the expression itself where
// it can (init, and the element whose pass it is), an lvalue or an xvalue stands as the place it designates, and a
// prvalue is kept as it was made, for a by-value parameter to take. Until 2026-11-09 every element was evaluated first
// and a scalar's value copied into a slot of its own: `(a << ... << forward<Args>(args))` called operator<<(Acc&, int&&)
// for an int&, a const int& and an int&& alike (3333 where C++ gives 1323), an int& parameter was "no operator<<", and
// the elements of a `<<` fold all ran before its first operator.
auto codegen::Emitter::foldCallsOperator(FoldExpr* f, P op, const std::vector<const Ty*>& operandTypes) -> bool
{
  for (const Ty* t : operandTypes)
  {
    if (!t || !t->isKnown() || !(isClass(t) || isLambda(t) || t->kind == TyKind::Enum))
      continue;
    // (two lvalues of the type: the operator found for them, no code emitted)
    PlaceName a(*this, "", t, f->token), b(*this, "", t, f->token);
    BinaryExpr probe{};
    probe.kind = NodeKind::BinaryExpr;
    probe.token = f->token;
    probe.op = uint32_t(op);
    probe.lhs = &a.name;
    probe.rhs = &b.name;
    if (userLogicalOperator(&probe, op) || userEnumLogicalOperator(&probe, op))
      return true;
  }
  return false;
}

auto codegen::Emitter::foldOverOperators(FoldExpr* f, Expr* pattern, Expr* init, bool right, Decl* typePack) -> Value
{
  std::deque<PlaceName> places;
  std::deque<NamedCastExpr> casts;
  std::deque<ParenExpr> holders;
  std::deque<HeldExpr> held;
  std::deque<BinaryExpr> steps;
  ErrorExpr noObject{}; // (what a held value's parenthesis holds: never an lvalue, whatever the pattern it came from)
  noObject.kind = NodeKind::ErrorExpr;
  struct Forget
  {
    ~Forget()
    {
      for (const ParenExpr& p : holders)
        heldValues.erase(&p);
    }

    std::unordered_map<const ParenExpr*, HeldValue>& heldValues;
    std::deque<ParenExpr>& holders;
  } forget{heldValues, holders};
  auto place = [&](const std::string& at, const Ty* t, bool xvalue) -> Expr*
  {
    PlaceName& named = places.emplace_back(*this, at, t, f->token);
    if (!xvalue)
      return &named.name;
    NamedCastExpr& cast = casts.emplace_back();
    cast.kind = NodeKind::NamedCastExpr;
    cast.token = f->token;
    cast.castKind = Kw::static_cast_;
    cast.operand = &named.name;
    cast.ty = types.rref(t);
    return &cast;
  };
  auto value = [&](const Value& v) -> Expr*
  {
    ParenExpr& holder = holders.emplace_back();
    holder.kind = NodeKind::ParenExpr;
    holder.token = f->token;
    holder.ty = v.ty;
    holder.inner = &noObject;
    heldValues[&holder] = HeldValue{v, std::string()};
    HeldExpr& one = held.emplace_back();
    one.kind = NodeKind::HeldExpr;
    one.token = f->token;
    one.ty = v.ty;
    one.holder = &holder;
    return &one;
  };
  // An operand evaluated now that a later step takes, in its element's pass, where the pattern means that element.
  auto operand = [&](Expr* x) -> Expr*
  {
    if (!x->ty || !x->ty->isKnown())
      unsupported(f, "a fold over an operator with an operand of unknown type");
    const Ty* t = types.stripRef(x->ty);
    if (bindsBitField(x))
    {
      // (no address of its own: its value in a place of its own, const so that no T& binds it)
      const Ty* plain = types.unqualified(t);
      std::string slot = newObjectSlot(plain, x);
      store(rvalue(x), slot, plain, x);
      return place(slot, types.qualified(plain, true, false), false);
    }
    if (isLvalueExpression(x) || x->ty->kind == TyKind::LRef)
      return place(lvalue(x), t, false);
    if (isXvalue(x))
      return place(lvalue(x), t, true);
    return value(rvalue(x));
  };
  // One operand and no step, where the fold initializes an object: the operand initializes it, as it would alone.
  auto alone = [&](Expr* x) -> std::optional<Value>
  {
    if (inPlaceOperator != f || !x->ty || !x->ty->isKnown())
      return std::nullopt;
    const Ty* t = types.unqualified(types.stripRef(f->ty));
    Restore restoreOperator(inPlaceOperator, inPlaceOperator);
    std::string slot = inPlaceSlot;
    inPlaceOperator = nullptr;
    initializeFrom(slot, t, x, f);
    return Value{slot, t};
  };
  Expr* last = nullptr; // what the next step takes: init, the first element, the result of the step before
  Value made;
  auto step = [&](Expr* lhs, Expr* rhs, bool lastStep)
  {
    BinaryExpr& b = steps.emplace_back();
    b.kind = NodeKind::BinaryExpr;
    b.token = f->token;
    b.op = f->op;
    b.lhs = lhs;
    b.rhs = rhs;
    OperatorWatch watch{&b};
    {
      Restore restoreWatch(operatorWatch);
      Restore restoreOperator(inPlaceOperator);
      operatorWatch = &watch;
      if (lastStep && inPlaceOperator == f)
        inPlaceOperator = &b; // (the fold's value: built in the object the fold initializes)
      made = binary(&b);
    }
    // (an operator function's reference is the object it refers to, its const and its category kept for the next step)
    const Ty* returned = watch.seen ? watch.returned.ty : nullptr;
    last = returned && returned->isReference() ? place(watch.returned.text, types.stripRef(returned), returned->kind == TyKind::RRef) : value(made);
  };
  auto eachElement = [&](auto&& visit)
  {
    if (typePack)
      forEachTypePackElement(typePack, [&](size_t) { visit(pattern); }, pattern);
    else
      forEachPackElement(pattern, f, [&](size_t) { visit(pattern); });
  };
  size_t count = typePack ? boundPack(typePack)->args.size() : packElementCount(pattern, f);
  if (count == 0)
  {
    if (!init)
      unsupported(f, "a fold over an empty pack without an initial value");
    if (std::optional<Value> whole = alone(init))
      return *whole;
    return rvalue(init);
  }
  if (count == 1 && !init)
  {
    eachElement([&](Expr* x)
    {
      std::optional<Value> whole = alone(x);
      made = whole ? *whole : rvalue(x);
    });
    return made;
  }
  if (!right)
  {
    size_t done = 0;
    last = init;
    eachElement([&](Expr* x)
    {
      if (last)
        step(last, x, ++done + (init ? 0 : 1) == count);
      else
        last = operand(x);
    });
  }
  else
  {
    std::vector<Expr*> lefts;
    eachElement([&](Expr* x)
    {
      if (lefts.size() + 1 < count)
        lefts.push_back(operand(x));
      else if (init)
        step(x, init, lefts.empty());
      else
      {
        Expr* lhs = lefts.back();
        lefts.pop_back();
        step(lhs, x, lefts.empty());
      }
    });
    for (; !lefts.empty(); lefts.pop_back())
      step(lefts.back(), last, lefts.size() == 1);
  }
  return made;
}

auto codegen::Emitter::rvalueOf(Expr* e) -> Value
{
  if (e->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(e)->text)
    return {textTemporary(static_cast<BraceInitExpr*>(e), e), types.unqualified(types.stripRef(e->ty)), false}; // (design.md 14)
  if (++recursionDepth > maxExpressionNesting)
  {
    recursionDepth = 0;
    fail(e, "expression nested too deeply");
  }
  struct DepthGuard { ~DepthGuard() { --d; } int& d; } dg{recursionDepth};
  switch (e->kind)
  {
    case NodeKind::LiteralExpr:
    {
      auto* l = static_cast<LiteralExpr*>(e);
      const Ty* t = e->ty;
      if (l->literalKind == TokenKind::String)
        return {stringConstant(l), t};
      if (l->literalKind == TokenKind::Keyword)
        return {l->keyword == Kw::nullptr_ ? "null" : l->keyword == Kw::true_ ? "true" : "false", t};
      if (t->kind == TyKind::Nullptr) // (a literal 0 that the checker took as the nullptr it is to be: --zero-null-warnings)
        return {"null", t};
      if (t->kind == TyKind::Float)
      {
        std::string digits;
        std::string spliced;
        // The digit separators out and the suffix (f, F, l, L) at the end, as consteval's literal
        // reads it: a hexadecimal one's f is a digit (0x1.fp3 is 15.5; every f was dropped, 0x1p3,
        // and 0xABCDEF.1p4 lost a digit).
        for (char c : literalSpelling(l, l->token, spliced))
          if (c != '\'')
            digits += c;
        while (!digits.empty() && strchr("fFlL", digits.back()))
          digits.pop_back();
        double d = strtod(digits.c_str(), nullptr);
        // LLVM wants the exact value: the bits of the double (rounded through float first for f32).
        double exact = t->bits == 32 ? double(float(d)) : d;
        uint64_t bits;
        memcpy(&bits, &exact, sizeof bits);
        char buf[32];
        snprintf(buf, sizeof buf, "0x%016llX", (unsigned long long)bits);
        return {buf, t};
      }
      auto v = evalConst(e);
      if (!v)
        unsupported(e, "this literal");
      return {std::to_string(*v), t};
    }
    case NodeKind::NameExpr:
    {
      auto* n = static_cast<NameExpr*>(e);
      Decl* d = n->resolved;
      if (!d)
      {
        GlobalScope::clearConstantReason();
        if (std::optional<int64_t> c = evalConst(e)) // a builtin trait used as a value
          return {e->ty && e->ty->kind == TyKind::Bool ? std::string(*c ? "true" : "false") : std::to_string(*c), e->ty};
        // One the compiler could not evaluate (`std::isSame<P, const Owner&>` with P a member of a class its arguments do not
        // decide, its template having specializations): an error. Until 2026-11-30 lvalue's temporary for it asked for its
        // value here again, endlessly: "expression nested too deeply".
        if (!n->name.parts.empty() && n->name.last().hasTemplateArgs && e->ty && e->ty->kind == TyKind::Bool)
        {
          std::string why = GlobalScope::constantReason();
          fail(e, "the trait " + sym(n->name.last().symbol) + " is no constant the compiler could evaluate" + (why.empty() ? std::string() : ": " + why));
        }
      }
      if (d && d->kind == NodeKind::EnumeratorDecl)
        return {std::to_string(enumeratorNamed(static_cast<EnumeratorDecl*>(d), e)), e->ty};
      if (d && d->kind == NodeKind::TemplateParamDecl)
      {
        // A non-type template parameter is a constant of the instantiation; a function given
        // for `float (*func)(float, float)` is that function's address.
        if (std::string object = templateParameterObject(d, e); !object.empty())
          return {object, templateParameterClass(d)};
        if (const Ty* object = templateParameterReferred(d))
          return load(globalAddress(static_cast<VariableDecl*>(object->decl), e, object->functionInstance()), object->inner, e);
        if (currentArgs)
          for (auto& [p, bound] : currentArgs->pairs)
          {
            if (p == d && bound && bound->kind == TyKind::Value && bound->decl && bound->decl->kind == NodeKind::FunctionDecl && bound->inner &&
                types.unqualified(types.stripRef(bound->inner))->kind == TyKind::MemberPointer)
            {
              // `template<int (A::*M)()>` given &A::f: what `&A::f` is here, a thunk for a virtual one.
              {
                auto lock = sharedLock();
                sh.functionArguments.insert(bound->decl);
              }
              NameExpr name{};
              name.kind = NodeKind::NameExpr;
              name.token = e->token;
              name.resolved = bound->decl;
              UnaryExpr address{};
              address.kind = NodeKind::UnaryExpr;
              address.token = e->token;
              address.op = uint32_t(P::Amp);
              address.operand = &name;
              address.ty = types.unqualified(types.stripRef(bound->inner));
              return unary(&address);
            }
            if (p == d && bound && bound->kind == TyKind::Value && bound->decl && bound->decl->kind == NodeKind::FunctionDecl)
            {
              auto* f = static_cast<FunctionDecl*>(bound->decl);
              refuseCAddress(f, e);
              {
                auto lock = sharedLock();
                sh.functionArguments.insert(f);
              }
              // A static member function of a class template: the instance's the argument holds (TypeTable::functionValue),
              // the class that declares it.
              TemplateArgs fargs;
              const Ty* classTy = nullptr;
              if (const Ty* instance = bound->functionInstance())
              {
                classTy = instantiationIn(instance, global.owningClass(f), e);
                if (!classTy)
                  unsupported(e, "a static member function given as a template argument whose class's instance is not known");
                fargs = global.classArgsOf(classTy);
              }
              return {useFunction(f, fargs, classTy, e), bound->inner};
            }
            // `template<int* P>` given &g: the variable's address (until 2026-11-08 "a template parameter whose value is
            // not known here", in the class's members and in a function template, deduced or not).
            if (p == d && bound && bound->kind == TyKind::Value && bound->decl && bound->decl->kind == NodeKind::VariableDecl && bound->inner &&
                types.unqualified(bound->inner)->kind == TyKind::Pointer)
              return {globalAddress(static_cast<VariableDecl*>(bound->decl), e, bound->functionInstance()), types.unqualified(bound->inner)};
            if (p == d && bound && bound->kind == TyKind::Value && bound->decl && bound->decl->kind == NodeKind::VariableDecl && bound->inner &&
                types.unqualified(types.stripRef(bound->inner))->kind == TyKind::MemberPointer)
            {
              // `template<int Pos::*Field>` given &Pos::x: the field's offset, as `&Pos::x` gives it.
              const Ty* mp = types.unqualified(types.stripRef(bound->inner));
              const Ty* cls = mp->args.empty() ? nullptr : withCurrentArgs(mp->args[0]);
              std::string addr;
              if (!cls || !isClass(cls) || !fieldAddress(cls, bound->decl, "null", addr, e))
                unsupported(e, "a pointer to a member given as a template argument that is no field of its class");
              std::string r = newTemp();
              append(fn, "  ", r, " = ptrtoint ptr ", addr, " to ", memberOffsetType(), "\n");
              return {r, mp};
            }
          }
        // `template<double D>` given 1.25 (C++20): the exact constant its bits are (TypeTable::floatBits); of a pack of
        // them (`(Ds + ... + 0.0)`), the element bound now (forEachPackElement).
        if (currentArgs)
          for (auto& [p, bound] : currentArgs->pairs)
          {
            const Ty* one = p == d ? bound : nullptr;
            if (one && one->kind == TyKind::Pack)
            {
              const std::vector<Decl*>& element = currentArgs->elementPacks;
              bool expanding = std::find(element.begin(), element.end(), d) != element.end();
              one = expanding && currentArgs->elementIndex < one->args.size() ? one->args[currentArgs->elementIndex] : nullptr;
            }
            if (one && one->kind == TyKind::Value && !one->decl && !one->isObjectValue() && one->inner && types.unqualified(one->inner)->kind == TyKind::Float)
            {
              const Ty* ft = types.unqualified(one->inner);
              return {floatConstant(TypeTable::floatOfBits(one->value, ft->bits), ft->bits), ft};
            }
          }
        std::optional<int64_t> v = evalConst(e);
        const Ty* t = e->ty ? types.stripRef(e->ty) : nullptr;
        if (t && t->kind == TyKind::Value && t->inner)
          t = t->inner;
        // (`{M...}` in a default member initializer: typed once as the pack, one element bound now)
        if (t && t->kind == TyKind::Pack && currentArgs)
        {
          for (auto& [p, bound] : currentArgs->pairs)
            if (p == d && bound && bound->kind == TyKind::Value && bound->inner)
              t = bound->inner;
          const std::vector<Decl*>& element = currentArgs->elementPacks;
          if (t->kind == TyKind::Pack && std::find(element.begin(), element.end(), d) != element.end() && currentArgs->elementIndex < t->args.size())
          {
            const Ty* one = t->args[currentArgs->elementIndex];
            if (one && one->kind == TyKind::Value && one->inner)
            {
              t = one->inner;
              v = one->value;
            }
          }
        }
        if (!v || !t || !t->isKnown())
          unsupported(e, "a template parameter whose value is not known here");
        if ((t->kind == TyKind::Pointer || t->kind == TyKind::Nullptr) && *v == 0)
          return {"null", t}; // `fold = nullptr` for a function pointer parameter; `template<auto V>` given nullptr
        return {t->kind == TyKind::Bool ? std::string(*v ? "true" : "false") : std::to_string(*v), t};
      }
      if (d && d->kind == NodeKind::FunctionDecl)
      {
        auto* f = static_cast<FunctionDecl*>(d);
        if (f->templateParams.empty() && !global.isTemplateContext(f))
        {
          refuseCAddress(f, e);
          return {useFunction(f, {}, nullptr, e), types.pointer(types.withNoexcept(declType(d), global.isNoexcept(f, {})))};
        }
        // `&FunctionImpl<R, Args...>::call<F>`: a member of an instantiation, with explicit arguments.
        TemplateArgs fargs;
        const Ty* classTy = nullptr;
        if (global.owningClass(f))
        {
          if (n->name.qualified())
          {
            // (`&decltype(other)::make` too: until 2026-12-22 this instance's own function, silently)
            const Ty* q = qualifierOf(n);
            q = q ? types.unqualified(types.stripRef(q)) : nullptr;
            if (q && isClass(q))
              classTy = canonicalClass(q, e);
          }
          else if (currentClassTy)
            classTy = canonicalClass(currentClassTy, e);
          // `Expression::computeConstant` with Expression deriving from the class template
          // instance that declares it (ComplexExpressionWithOperation<QuickMultioctaveNoise, 2,
          // 10>): that instance's member, with its arguments. So is one of a base that a template's code declares beside its class,
          // whose arguments are the code's. (Until 2026-12-25 named after the class: a second function, with static locals of its
          // own, beside the one that `Local::next()` calls.)
          if (classTy)
            if (const Ty* declaring = instantiationIn(classTy, global.owningClass(f), e);
                declaring && (!declaring->args.empty() || !global.classArgsOf(declaring).empty()))
              classTy = declaring;
          if (!classTy)
            unsupported(e, "taking the address of a member of an unknown instantiation");
          fargs = global.classArgsOf(classTy);
        }
        addressedTemplateArgs(f, n, e, fargs);
        std::string name = useFunction(f, fargs, classTy, e);
        ArgsScope scope(*this, &fargs);
        return {name, types.pointer(types.withNoexcept(declType(f), global.isNoexcept(f, fargs)))};
      }
      if (d && d->kind == NodeKind::VariableDecl && !locals.count(d))
      {
        const Ty* t = types.stripRef(declType(d));
        // A variable template's value where it is a constant, else its object, read as one (variableTemplateObject: an error where
        // it has to be a constant).
        if (!d->templateParams.empty())
        {
          if (std::optional<Value> value = variableTemplateConstant(e, t))
            return *value;
          // (a class object's or an array's address is its value)
          if (const Ty* object = withCurrentArgs(types.unqualified(types.stripRef(e->ty))); object && (isClass(object) || object->kind == TyKind::Array))
            return load(variableTemplateObject(n, static_cast<VariableDecl*>(d), e), object, e);
        }
        else if (t && t->isConst && (t->kind == TyKind::Int || t->kind == TyKind::Enum || t->kind == TyKind::Char || t->kind == TyKind::Bool))
          if (auto c = evalConst(e))
            return {t->kind == TyKind::Bool ? (*c ? "true" : "false") : std::to_string(*c), types.unqualified(t)};
      }
      // A parameter of a call inlined here, taken by value: the value the call passed (inlineCall), of the type the
      // load would have; one of the function's own code that the code only reads, its own value (onlyReadParameters).
      if (d)
        if (auto local = locals.find(d); local != locals.end() && !local->second.inlineValue.empty() && !local->second.isRef)
        {
          const Ty* t = e->ty && e->ty->isKnown() ? e->ty : local->second.ty;
          const Ty* read = types.unqualified(types.stripRef(t));
          if (llType(read, e) == local->second.inlineType)
            return {local->second.inlineValue, read};
        }
      std::string addr = lvalue(e);
      const Ty* type = e->ty;
      if ((!type || !type->isKnown()) && d)
        if (auto local = locals.find(d); local != locals.end() && local->second.ty && local->second.ty->isKnown())
          type = local->second.ty; // `auto xmm0 = _mm_loadu_si128(...)`: the type the code generator gave the local
      if (const BitfieldInfo* bits = bitfieldNamed(e)) // a member bit-field named without `this->`
        return loadBitfield(addr, *bits, types.stripRef(type ? type : declType(d)), e);
      return load(addr, type ? type : (d ? declType(d) : nullptr), e);
    }
    case NodeKind::ThisExpr:
    {
      std::string p = thisPointer(e);
      const Ty* t = types.stripRef(e->ty);
      if (t && t->kind == TyKind::Enum)
      {
        std::string r = newTemp(); // in an enum's methods `this` is the value
        append(fn, "  ", r, " = load ", llType(t, e), ", ptr ", p, "\n");
        return {r, t};
      }
      return {p, e->ty};
    }
    case NodeKind::ParenExpr:
      return static_cast<ParenExpr*>(e)->holds ? holdValue(static_cast<ParenExpr*>(e)) : rvalue(static_cast<ParenExpr*>(e)->inner);
    case NodeKind::HeldExpr:
    {
      const HeldValue& held = heldValues.at(static_cast<HeldExpr*>(e)->holder);
      return held.address.empty() ? held.value : load(held.address, held.value.ty, e);
    }
    case NodeKind::DefaultValueExpr:
    {
      const Ty* t = types.stripRef(e->ty);
      if (!t || !t->isKnown())
        unsupported(e, "the default value of an unknown type");
      if (t->kind == TyKind::Void)
        return {"", t};
      std::string slot = newObjectSlot(t, e);
      initializeFrom(slot, t, e, e);
      if (!isClass(t))
        return load(slot, t, e);
      if (needsDestruction(t, e))
        statementTemps.push_back({slot, t});
      return {slot, t};
    }
    case NodeKind::MemberExpr:
    {
      auto* m = static_cast<MemberExpr*>(e);
      if (m->resolved && m->resolved->kind == NodeKind::EnumeratorDecl)
      {
        if (m->base->kind != NodeKind::NameExpr)
          rvalue(m->base); // `make().E` calls make, as `make().staticMember` does
        return {std::to_string(enumeratorNamed(static_cast<EnumeratorDecl*>(m->resolved), e)), e->ty};
      }
      if (!m->dynamicMember && m->member.parts.size() == 1 && reflectionSubject(m->base) && sym(m->member.last().symbol) == "size")
      {
        // `members(T).size`: the number of descriptors, a constant (design.md 8.3).
        std::optional<int64_t> count = evalConst(e);
        if (!count)
          unsupported(e, "members(T).size or alternatives(U).size of a type the compiler cannot list");
        return {std::to_string(*count), types.sizeType()};
      }
      if (const Ty* bt = m->base->ty ? types.stripRef(m->base->ty) : nullptr; bt && bt->kind == TyKind::Member && !m->dynamicMember)
      {
        // A reflection descriptor: m.name is the member's name, m.offset its offset in the class;
        // an alternative's (alternatives(U)) a.name is the alternative's, a.tag its tag value.
        std::string which = m->member.empty() ? std::string() : sym(m->member.last().symbol);
        if (bt->decl && bt->decl->kind == NodeKind::EnumeratorDecl)
        {
          // An enumerator's (enumerators(E), design.md 8.3): e.name, and e.value, its value as E.
          auto* en = static_cast<EnumeratorDecl*>(bt->decl);
          if (which == "name")
            return {cStringConstant(sym(en->name)), e->ty};
          if (which == "value")
            return {std::to_string(enumeratorNamed(en, e)), bt->inner};
          unsupported(e, "an enumerator's descriptor has name and value only");
        }
        if (bt->decl && bt->decl->kind == NodeKind::FunctionDecl)
        {
          // A method's (methods(T), design.md 8.3): f.name, f.isNoDiscard, f.parameterNames, and f.pointer, what `&T::f` is here.
          auto* function = static_cast<FunctionDecl*>(bt->decl);
          if (which == "name")
            return {cStringConstant(function->name.empty() ? std::string() : sym(function->name.last().symbol)), e->ty};
          if (which == "isNoDiscard")
            return {(function->attributes & ATTR_NoDiscard) ? "true" : "false", types.boolType()};
          if (which == "parameterNames")
            return {parameterNamesConstant(function), e->ty};
          if (which == "pointer" && bt->inner && types.unqualified(bt->inner)->kind == TyKind::MemberPointer)
          {
            NameExpr name{};
            name.kind = NodeKind::NameExpr;
            name.token = e->token;
            name.resolved = function;
            UnaryExpr address{};
            address.kind = NodeKind::UnaryExpr;
            address.token = e->token;
            address.op = uint32_t(P::Amp);
            address.operand = &name;
            address.ty = types.unqualified(bt->inner);
            return unary(&address);
          }
          unsupported(e, "a descriptor of methods(T) has name, pointer, isNoDiscard and parameterNames only");
        }
        auto* field = static_cast<VariableDecl*>(bt->decl);
        if (ClassDecl* u = bt->args.empty() ? nullptr : typedUnionOf(bt->args[0], e))
          if (int64_t index = descriptorAlternative(u, bt); index >= 0)
          {
            auto* en = static_cast<EnumeratorDecl*>(static_cast<EnumDecl*>(u->tagEnum)->enumerators[size_t(index)]);
            if (which == "name")
              return {cStringConstant(sym(en->name)), e->ty};
            if (which == "tag")
              return {std::to_string(enumeratorValue(en)), tagType(u)};
            if (which == "boxed") // (kept on the heap: design.md 8.5, "inline(N)")
              return {boxedAlternative(u, bt->args[0], size_t(index), e) ? "true" : "false", types.boolType()};
            unsupported(e, "an alternative descriptor has name, type, tag and boxed only");
          }
        if (which == "name")
          return {cStringConstant(field->name.empty() ? std::string() : sym(field->name.last().symbol)), e->ty};
        if (which == "offset")
        {
          const Ty* cls = bt->args.empty() ? nullptr : bt->args[0];
          std::string addr;
          if (!cls || !fieldAddress(cls, field, "null", addr, e))
            unsupported(e, "the offset of a member that is not a field");
          std::string r = newTemp();
          append(fn, "  ", r, " = ptrtoint ptr ", addr, " to i64\n");
          return {r, e->ty};
        }
        if (which == "initializer")
          return memberInitializerAlone(bt, field, e);
        if (which == "hasInitializer")
          return {field->init ? "true" : "false", types.boolType()};
        unsupported(e, "a member descriptor has name, type, offset, initializer and hasInitializer only");
      }
      std::string addr = lvalue(e);
      // Use the field's declared type when the expression type is unknown.
      const Ty* memberTy = e->ty;
      const Ty* memberTyStripped = memberTy ? types.stripRef(memberTy) : nullptr;
      if ((!memberTyStripped || !memberTyStripped->isKnown()) && m->resolved && m->resolved->kind == NodeKind::VariableDecl)
        memberTy = declType(m->resolved);
      memberTyStripped = memberTy ? types.stripRef(memberTy) : nullptr;
      if ((!memberTyStripped || !memberTyStripped->isKnown()) && !m->member.empty())
      {
        // Try finding the field by name for its declared type.
        const Ty* bt = m->base->ty ? types.stripRef(m->base->ty) : nullptr;
        if (m->op == P::Arrow && bt && bt->kind == TyKind::Pointer)
          bt = types.stripRef(bt->inner);
        if (bt && isClass(bt))
          if (Decl* fd = findFieldByName(bt, m->member.last().symbol, e))
            memberTy = declType(fd);
      }
      if (const BitfieldInfo* bits = bitfieldNamed(e)) // (one whose place is not known is an error, never its whole unit)
        return loadBitfield(addr, *bits, types.stripRef(memberTy), e);
      return load(addr, memberTy, e);
    }
    case NodeKind::IndexExpr:
    {
      auto* i = static_cast<IndexExpr*>(e);
      Value written = i->indexFirst ? subscriptIndex(i, e) : Value{}; // (`2[a]`: from the left)
      Value base = withCheckedConst(rvalue(i->base), i->base);
      if (ClassDecl* c = typedUnionOf(base.ty, e))
      {
        std::string addr = alternativeLvalue(c, base, i, e, true);
        const Ty* altTy = types.stripRef(e->ty);
        if (altTy->kind == TyKind::Void)
          return Value{"", types.voidType(), false}; // `u[Stop]` of a void alternative, checked held: the void value (design.md 8.5)
        return isClass(altTy) ? Value{addr, altTy, false} : load(addr, altTy, e);
      }
      if (isClass(base.ty))
      {
        std::optional<Value> pointer = subscriptPointer(base, i, e); // (`scoped[i]` of a class with no operator[])
        if (!pointer)
          return callRvalue(operatorCall(base, operatorName(P::LBracket), i->args, e, true, operatorResult(e)), e);
        base = *pointer;
      }
      Value index = i->indexFirst ? written : subscriptIndex(i, e);
      if (base.ty->kind != TyKind::Pointer)
        unsupported(e, "indexing a non-pointer");
      std::string r = newTemp();
      append(fn, "  ", r, " = getelementptr inbounds ", llType(base.ty->inner, e), ", ptr ", base.text, ", i64 ", index.text, "\n");
      noteElementAlignment(base.text, r, base.ty->inner, e);
      return load(r, base.ty->inner, e);
    }
    case NodeKind::CallExpr: return callRvalue(callValue(static_cast<CallExpr*>(e), ""), e);
    case NodeKind::TypeidExpr:
    {
      auto* t = static_cast<TypeidExpr*>(e);
      if (t->qualifiedName)
      {
        // `qualifiednameof(x)` (design.md 8.3): x's type, or the type x names, as kpp source names it from anywhere. An
        // expression is not evaluated; its type is its static one, without its reference and its top-level const.
        const Ty* named = t->operandDecl || (t->operand && uint8_t(t->operand->kind) <= uint8_t(NodeKind::PackType)) ? t->operandType
                        : t->operand ? static_cast<Expr*>(t->operand)->ty : nullptr;
        if (named && t->operandDecl)
          named = types.unqualified(types.stripRef(named));
        else if (named && t->operand && uint8_t(t->operand->kind) > uint8_t(NodeKind::PackType))
          named = types.unqualified(types.stripRef(named));
        named = named ? withCurrentArgs(named) : nullptr;
        if (!named || !named->isKnown() || types.isDependent(named))
          unsupported(e, "qualifiednameof of an unknown type");
        std::string why;
        // A template's instance one alias names is written by it (`EntityID`, not `ID<EntityPrototype>`).
        std::string text = types.sourceName(named, symbols, why, [&](const Ty* t) { return global.aliasNameOf(t); });
        if (!why.empty())
          fail(e, "qualifiednameof(" + types.toString(named, &symbols) + "): " + why + " has no name to write outside where it is declared");
        // (named again by a compile server's next build, Shared::namesWritten: an edit can give an instance in it another alias)
        if (why.empty() && GlobalScope::recordsDependencies())
        {
          std::vector<const Decl*> sources;
          instancesNamed(named, sources);
          if (!sources.empty())
          {
            for (const Decl* d : sources)
              noteInlined(d);
            std::lock_guard lock(sh.variableValuesMutex);
            sh.namesWritten[named] = Shared::NameWritten{std::move(sources), text};
          }
        }
        return {cStringConstant(text), e->ty};
      }
      const Ty* infoTy = e->ty ? types.stripRef(e->ty) : nullptr;
      if (!isClass(infoTy))
        unsupported(e, "typeid without the library's TypeInfo class");
      std::string namePtr, identity = "null";
      const Ty* staticTy = nullptr;
      if (t->operandDecl)
      {
        // typeid(q): the parser read the variable as a type name; the resolver found it.
        const Ty* xt = t->operandType ? types.stripRef(t->operandType) : nullptr;
        if (isClass(xt) && structFor(xt, e).polymorphic)
        {
          identity = loadSlot(addressOfDecl(t->operandDecl, e), -1);
          namePtr = descriptorName(identity);
        }
        else
          staticTy = xt;
      }
      else if (t->operand && uint8_t(t->operand->kind) <= uint8_t(NodeKind::PackType))
        staticTy = t->operandType ? types.stripRef(t->operandType) : nullptr; // typeid(Widget): typed by the resolver
      else if (t->operand)
      {
        auto* x = static_cast<Expr*>(t->operand);
        Decl* named = x->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(x)->resolved : nullptr;
        const Ty* xt = x->ty ? types.stripRef(x->ty) : nullptr;
        if (named && named->kind == NodeKind::ClassDecl)
          staticTy = canonicalClass(types.classType(named, {}), e); // typeid(Base): the parser read the type as a name
        else if (named && named->kind == NodeKind::EnumDecl)
          staticTy = types.enumType(named);
        else if (isClass(xt) && structFor(xt, e).polymorphic)
        {
          // The dynamic type: slot -1 of the object's vtable. `typeid(*p)` of a null p throws
          // bad_typeid ([expr.typeid] 3).
          std::string object = lvalue(x);
          Expr* inner = x;
          while (inner->kind == NodeKind::ParenExpr)
            inner = static_cast<ParenExpr*>(inner)->inner;
          if (inner->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(inner)->isKeyword && P(static_cast<UnaryExpr*>(inner)->op) == P::Star)
          {
            std::string isNull = newTemp(), nullL = newLabel("typeid.null"), okL = newLabel("typeid.ok");
            append(fn, "  ", isNull, " = icmp eq ptr ", object, ", null\n");
            append(fn, "  br i1 ", isNull, ", label %", nullL, ", label %", okL, "\n");
            startBlock(nullL);
            throwFromLibrary("throwBadTypeid", e, "typeid of the object a null pointer points to");
            blockTerminated = true;
            startBlock(okL);
          }
          identity = loadSlot(object, -1);
          namePtr = descriptorName(identity);
        }
        else
          staticTy = xt;
      }
      if (namePtr.empty())
      {
        if (!staticTy || !staticTy->isKnown() || staticTy->kind == TyKind::Pack || types.isDependent(staticTy))
          unsupported(e, "typeid of an unknown type (operand: " + std::string(t->operand ? nodeKindName(t->operand->kind) : "none") + ", " +
                             (staticTy ? types.toString(staticTy, &symbols) : std::string("no type")) + ")");
        namePtr = cStringConstant(types.toString(types.unqualified(staticTy), &symbols));
        // (a type's name does not tell it from another's of the name: a class's descriptor does, a constant of its own any
        // other type's, `a::Foo*` beside `b::Foo*`, `a::Mode` beside `b::Mode`; until 2026-12-01 such a type had none and
        // TypeInfo compared the names, the short ones, equal: classes/typeid_tells_types_of_one_name_apart)
        if (const Ty* cls = types.unqualified(staticTy); isClass(cls) && !declaredOnly(cls))
        {
          identity = descriptorFor(cls, e);
          useDescriptor(structFor(cls, e));
        }
        else
          identity = typeIdentity(cls);
      }
      std::string slot = newObjectSlot(infoTy, e);
      const StructInfo& info = structFor(infoTy, e);
      if (info.fieldDecls.size() < 2)
        unsupported(e, "a TypeInfo class without its name and identity fields");
      append(fn, "  store ptr ", namePtr, ", ptr ", gep(info.name, slot, fieldIndexOf(info, info.fieldDecls[0])), "\n");
      append(fn, "  store ptr ", identity, ", ptr ", gep(info.name, slot, fieldIndexOf(info, info.fieldDecls[1])), "\n");
      return {slot, infoTy, true};
    }
    case NodeKind::NoexceptExpr:
    {
      // The walk's answer (GlobalScope::canThrow); its operand is not evaluated.
      int8_t value = static_cast<NoexceptExpr*>(e)->value;
      if (value < 0)
        unsupported(e, "a noexcept operator the checker did not decide");
      return {value > 0 ? "true" : "false", types.boolType()};
    }
    case NodeKind::CallerExpr:
    {
      // `caller` in a default argument's expression (`caller.line()`): the location of the call it is emitted for.
      if (!callerSiteAt)
        unsupported(e, "`caller` outside a parameter's default argument");
      return {callerSiteLocation(e->ty), e->ty};
    }
    case NodeKind::NameofExpr:
    {
      Expr* o = static_cast<NameofExpr*>(e)->operand;
      std::string text;
      if (!o && static_cast<NameofExpr*>(e)->text == UINT32_MAX)
        unsupported(e, "`__PRETTY_FUNCTION__` whose text the walk did not write", !holdsCheckerError(e)); // (the walk said why)
      if (!o)
        text = sym(static_cast<NameofExpr*>(e)->text);
      else if (o->kind == NodeKind::NameExpr)
        text = sym(static_cast<NameExpr*>(o)->name.last().symbol);
      else if (o->kind == NodeKind::MemberExpr)
        text = sym(static_cast<MemberExpr*>(o)->member.last().symbol);
      else
        text = std::string(spelling(o->token));
      return {cStringConstant(text), e->ty};
    }
    case NodeKind::CastExpr:
      if (e->ty && types.unqualified(e->ty)->kind == TyKind::Void)
      {
        rvalue(static_cast<CastExpr*>(e)->operand); // `(void)x`: evaluated, result dropped
        return {"", types.voidType()};
      }
      if (e->ty && e->ty->isReference())
        return valueByCast(e, static_cast<CastExpr*>(e)->operand);
      if (const Ty* t = e->ty ? types.stripRef(e->ty) : nullptr; t && isClass(t))
      {
        // `(T)x` to a class is `static_cast<T>(x)` ([expr.cast] 4: no const_cast or reinterpret_cast gives a prvalue of a
        // class): a temporary T direct-initialized from x, by an explicit constructor too, never x itself. Until 2026-12-01
        // x's value was converted to T (explicitConvert), which took no constructor and gave x's own object, or its base's
        // part: `((Base)d).bump()` bumped d's Base, `((Counter)c).n` read c's, a reference to const bound to `(Base)d` read
        // d's later changes (silent wrong answers), and a constructor's conversion was "a conversion from ..." (Unreal's
        // `(FPlane)Matrix.TransformVector(V)`, OpenTTD's `(CompanyID)new_value` of an int32 by PoolID's explicit
        // constructor): language/c_style_cast_to_a_class_makes_a_temporary and c_style_cast_to_a_class_is_a_static_cast.
        std::string addr = newObjectSlot(t, e);
        Expr* one = static_cast<CastExpr*>(e)->operand;
        directInitialize(addr, t, Span<Expr*>{&one, 1}, false, e, true);
        statementTemps.push_back({addr, t});
        return {addr, t, true};
      }
      if (e->ty && isLambda(e->ty))
        return constructClosure(e->ty, Span<Expr*>{&static_cast<CastExpr*>(e)->operand, 1}, "", e); // `(D)f`: a copy
      return explicitConvert(rvalue(static_cast<CastExpr*>(e)->operand), e->ty, e);
    case NodeKind::NamedCastExpr:
    {
      auto* c = static_cast<NamedCastExpr*>(e);
      if (c->castKind == Kw::static_cast_ && e->ty && types.unqualified(e->ty)->kind == TyKind::Void)
      {
        // `static_cast<void>(copy(...))`: the operand evaluated, its value discarded ([expr.static.cast] 6), as `(void)x`'s
        // (until 2026-11-30 "a conversion from uint32 to void": Unreal's crash context discards a uint32 result so).
        rvalue(c->operand);
        return {"", types.voidType()};
      }
      if (c->castKind == Kw::dynamic_cast_)
        if (std::optional<Value> v = dynamicCast(c, e))
          return *v;
      if (const Ty* t = e->ty ? types.stripRef(e->ty) : nullptr; c->castKind == Kw::static_cast_ && t && !e->ty->isReference() && isClass(t))
      {
        // `static_cast<T>(x)` to a class: a temporary T direct-initialized from x, by an explicit
        // constructor too ([expr.static.cast] 4), as `T(x)` is (a copy of an object of T itself, a
        // base's part of a derived one). (Until 2026-11-05 an int for an explicit constructor was
        // "a conversion from int32 to Strict", thread D's spec language/static_cast_by_explicit_constructor.)
        std::string addr = newObjectSlot(t, e);
        Expr* one = c->operand;
        directInitialize(addr, t, Span<Expr*>{&one, 1}, false, e, true);
        statementTemps.push_back({addr, t});
        return {addr, t, true};
      }
      if (c->castKind == Kw::static_cast_ && e->ty && isLambda(e->ty))
        return constructClosure(e->ty, Span<Expr*>{&c->operand, 1}, "", e); // `static_cast<D>(f)`: a copy
      if (c->castKind != Kw::reinterpret_cast_ && e->ty && e->ty->isReference() && types.unqualified(types.stripRef(e->ty))->kind == TyKind::Array)
      {
        // `static_cast<A&&>(a)` with `A` = `const char (&)[6]` (forward's cast, a string literal to a forwarding template): the
        // array the operand names, read as any array is (load: its first element's address). The operand's value converted
        // to the array was "a conversion from const char* to const char[6]" (language/static_cast_forwards_an_array_reference).
        return load(lvalue(e), e->ty, e);
      }
      if (c->castKind == Kw::reinterpret_cast_ && e->ty && e->ty->isReference())
      {
        // `reinterpret_cast<unsigned&>(f)`: f's bytes read as an unsigned, no conversion of its value.
        const Ty* t = types.stripRef(e->ty);
        std::string addr = lvalue(c->operand);
        return isAggregate(t) ? Value{addr, t} : load(addr, t, e);
      }
      if (c->castKind == Kw::reinterpret_cast_ && e->ty && e->ty->kind == TyKind::Pointer)
      {
        // The address as it is: `reinterpret_cast<Base*>(derived)` moves to no base.
        Value v = rvalue(c->operand);
        return v.ty && v.ty->kind == TyKind::Pointer ? Value{v.text, e->ty} : explicitConvert(v, e->ty, e);
      }
      if (std::optional<std::string> address = c->castKind == Kw::static_cast_ ? castToReference(e, c->operand) : std::nullopt)
        return isAggregate(types.stripRef(e->ty)) ? Value{*address, types.unqualified(types.stripRef(e->ty))} : load(*address, types.stripRef(e->ty), e);
      return explicitConvert(rvalue(c->operand), e->ty, e);
    }
    case NodeKind::FunctionalCastExpr:
    {
      auto* c = static_cast<FunctionalCastExpr*>(e);
      const Ty* t = types.stripRef(e->ty);
      if (Expr* operand = castByName(e))
        return valueByCast(e, operand);
      if (Expr* list = listByName(e))
      {
        const std::string address = namedByList(e, list);
        return isAggregate(t) ? Value{address, types.unqualified(t)} : load(address, t, e);
      }
      if (e->ty->isReference())
        fail(e, "a " + types.toString(e->ty, &symbols) + " made of " + (c->args.empty() ? "no value" : "several values") + ": a reference is bound to one object");
      if (t && types.unqualified(t)->kind == TyKind::Void && c->args.size() <= 1)
      {
        // `void(x)` is `(void)x`, the operand evaluated and its value discarded; `void()` and `void{}` are no value ([expr.type.conv] 2)
        if (c->args.size() == 1 && !(c->args[0]->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(c->args[0])->args.empty()))
          rvalue(c->args[0]);
        return {"", types.voidType()};
      }
      if (isClass(t))
      {
        std::string addr = newObjectSlot(t, e);
        directInitialize(addr, t, c->args, c->braced, e, !c->braced); // `T(list)`: the list is a constructor's argument
        statementTemps.push_back({addr, t});
        return {addr, t, true};
      }
      if (isLambda(t))
        return constructClosure(t, c->args, "", e);
      if (t->kind == TyKind::Array) // (arrayTemporary makes one for a reference to an array, an aggregate's reference member and a pointer parameter: isArrayBraces)
        unsupported(e, "a temporary array (`" + types.toString(t, &symbols) + "{...}`) other than for a reference to an array or a pointer parameter");
      if (t->kind == TyKind::Vector && c->braced)
      {
        // `__m128{x, y, z, w}`, `__m128{}`: the lanes (vectorFromList), as a brace list gives them.
        Span<Expr*> values = c->args.size() == 1 && c->args[0]->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(c->args[0])->args : c->args;
        return vectorFromList(values, t, e);
      }
      // A kpp enum's constructor (kovarex, 2026-11-11): `Dir()`, `Dir{}`, `Dir(1, 2)`, `Dir d(input);`; `Dir(2)` stays its conversion.
      if (Span<Expr*> values = c->braced && c->args.size() == 1 && c->args[0]->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(c->args[0])->args : c->args;
          enumConstructs(t, values))
        return constructedEnum(t, values, e);
      // `value_type{forward<Args>(args)...}` with a scalar value_type: as `T(...)` below.
      Span<Expr*> args = c->args;
      if (args.size() == 1 && args[0]->kind == NodeKind::BraceInitExpr && !static_cast<BraceInitExpr*>(args[0])->text && static_cast<BraceInitExpr*>(args[0])->args.size() == 1 &&
          isPackExpansion(static_cast<BraceInitExpr*>(args[0])->args[0]))
        args = static_cast<BraceInitExpr*>(args[0])->args;
      if (args.size() == 1 && isPackExpansion(args[0]))
      {
        // `T(forward<Args>(args)...)` with a scalar T: the pack's one element, re-typed for it
        // (so that `forward<Args>` means forward<that element>).
        Expr* pattern = static_cast<UnaryExpr*>(args[0])->operand;
        size_t count = packElementCount(pattern, e);
        if (count == 0)
          return scalarZero(t, e);
        if (count != 1)
          unsupported(e, "a scalar built from a pack of several elements");
        Value v;
        forEachPackElement(pattern, e, [&](size_t) { v = c->braced ? listedScalar(t, pattern, e) : explicitConvert(rvalue(pattern), t, e); });
        return v;
      }
      if (c->args.size() == 1)
      {
        Expr* a = c->args[0];
        if (a->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(a)->args.empty())
          return scalarZero(t, e); // `mapped_type{}`: zero
        if (a->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(a)->args.size() == 1)
          return listedScalar(t, static_cast<BraceInitExpr*>(a)->args[0], e); // `T{x}`: direct-list-initialisation, no cast
        return explicitConvert(rvalue(a), t, e); // `T(x)` is the cast `(T)x`
      }
      if (c->args.empty())
        return scalarZero(t, e);
      unsupported(e, "this functional cast");
    }
    case NodeKind::RequiresExpr:
    {
      int8_t value = static_cast<RequiresExpr*>(e)->value;
      if (value < 0)
        unsupported(e, "a requires-expression that the type checker did not decide");
      return {value ? "true" : "false", types.boolType()};
    }
    case NodeKind::SizeofExpr:
    {
      auto* s = static_cast<SizeofExpr*>(e);
      if (s->isPack)
      {
        Decl* param = nullptr;
        if (s->type && s->type->kind == NodeKind::NamedType)
          param = static_cast<NamedType*>(s->type)->resolved;
        if (!param && s->operand)
          param = packIn(s->operand);
        if (!param && s->type && s->type->kind == NodeKind::NamedType && static_cast<NamedType*>(s->type)->name.parts.size() == 1)
        {
          // `sizeof...(xs)` of a generic lambda's `auto... xs`, parsed as a type name the walk did
          // not bind: the pack parameter of that name being emitted.
          uint32_t symbol = static_cast<NamedType*>(s->type)->name.parts[0].symbol;
          for (auto& [d, elements] : packLocals)
            if (d && d->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(d)->name == symbol)
              param = d;
        }
        if (param && param->kind == NodeKind::TemplateParamDecl && currentArgs)
          for (auto& [p, t] : currentArgs->pairs)
            if (p == param && t && t->kind == TyKind::Pack)
              return {std::to_string(t->args.size()), types.sizeType()}; // `sizeof...(Args)` of a template pack
        if (isParameterPack(param) && !packLocals.count(param))
        {
          // A pack of the function or of a lambda around the lambda being emitted, which captures nothing of it (`sizeof...(ts)`
          // names no element), or the one element that it is made for in a pattern (`([&] { use(ts, sizeof...(ts)); }(), ...)`: until
          // 2026-12-25 an error): as many as the instantiation's walk typed it with.
          const Ty* pack = param->cachedType.load(std::memory_order_acquire);
          if (!pack || pack->kind != TyKind::Pack)
            pack = global.typeOfDecl(param);
          if (!pack || pack->kind != TyKind::Pack)
            pack = param->kind == NodeKind::ParamDecl ? declType(param) : withCurrentArgs(static_cast<VariableDecl*>(param)->init->ty);
          if (pack = types.unqualified(pack); pack && pack->kind == TyKind::Pack)
            return {std::to_string(pack->args.size()), types.sizeType()};
        }
        if (!param || !packLocals.count(param))
          unsupported(e, "sizeof... of something that is not a parameter pack");
        return {std::to_string(packLocals[param].size()), types.sizeType()};
      }
      // `sizeof(a)` of a function parameter pack's element, bound while its expansion is emitted
      // (`(0 + ... + (sizeof(a) == 4 ? 1 : 0))`): that element's size (the pack's whole type has none).
      Decl* named = s->type && s->type->kind == NodeKind::NamedType ? static_cast<NamedType*>(s->type)->resolved
                  : s->operand && s->operand->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(s->operand)->resolved : nullptr;
      if (named && named->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(named)->isPack && s->sizeofKind != Kw::alignof_)
        if (auto local = locals.find(named); local != locals.end() && local->second.ty && local->second.ty->isKnown())
          return {std::to_string(sizeOf(types.stripRef(local->second.ty), e)), types.sizeType()};
      GlobalScope::clearConstantReason();
      auto v = evalConst(e);
      // `sizeof(n)` of a local whose type its initializer decides (`auto n = ...`) in a template's instance: the
      // parenthesized name is read as a type, which the instance's own type for the local is not (the declaration's is
      // the generic walk's), so no constant answered and code generation said "this sizeof" (Unreal's TArray::Append,
      // `sizeof(InCount)` of `auto InCount = GetNum(Source)`). The local as this function has it, as `sizeof n` is.
      // (A structured binding's name is the member it stands for: until 2026-12-23 the whole object's size, silently.)
      if (!v && named && named->kind == NodeKind::VariableDecl && s->sizeofKind != Kw::alignof_)
        if (auto local = locals.find(named); local != locals.end())
        {
          const Ty* t = local->second.ty;
          const QualifiedName& name = s->operand ? static_cast<NameExpr*>(s->operand)->name : static_cast<NamedType*>(s->type)->name;
          if (auto* object = static_cast<VariableDecl*>(named); t && t->isKnown() && !object->structuredBindings.empty())
            t = global.bindingType(object, name.last().symbol, t); // (a binding's own type)
          if (t && t->isKnown())
            return {std::to_string(sizeOf(types.stripRef(t), e)), types.sizeType()};
        }
      if (!v)
      {
        std::string why = GlobalScope::constantReason();
        fail(e, why.empty() ? "codegen does not support this sizeof yet" : "this sizeof is no constant the compiler could evaluate: " + why);
      }
      return {std::to_string(*v), types.sizeType()};
    }
    case NodeKind::FoldExpr:
    {
      auto* f = static_cast<FoldExpr*>(e);
      P op = P(f->op);
      // `(args op ...)` and `(args op ... op init)` fold to the right: E1 op (E2 op (... op init));
      // `(... op args)` and `(init op ... op args)` to the left: ((init op E1) op E2) op ...
      bool right = f->lhs && (packIn(f->lhs) || typePackIn(f->lhs));
      Expr* pattern = right ? f->lhs : f->rhs;
      Expr* init = right ? f->rhs : f->lhs;
      // A function parameter pack (`(args + ...)`), or a type pack the pattern names in a type
      // (`(func(Args()), ...)`, `(... || isSame<T, Args>)`).
      Decl* typePack = pattern && !packIn(pattern) ? typePackIn(pattern) : nullptr;
      if (!pattern || (!packIn(pattern) && !typePack))
        unsupported(e, "a fold expression that expands no parameter pack");
      // Operands in evaluation order: the elements, with init last (right fold) or first (left).
      auto eachOperand = [&](auto&& visit)
      {
        if (init && !right)
          visit(init);
        if (typePack)
          forEachTypePackElement(typePack, [&](size_t) { visit(pattern); }, pattern);
        else
          forEachPackElement(pattern, e, [&](size_t) { visit(pattern); });
        if (init && right)
          visit(init);
      };
      // A class's, a closure's or an enumeration's own `,`, `&&` or `||`: the fold is the chain of its calls
      // ([temp.variadic] 10), each step through binary(), which calls the operator function where one applies
      // and takes the built-in operator where none does. Until 2026-11-10 these three were the built-in ones
      // for every operand: a class's operator was never called, silently where the class converts to bool or
      // the comma fold's value is not used.
      // The walk's word for it, read before its elements are typed below, one by one; foldCallsOperator's, which asks each
      // operand's type for an operator of two such operands, only where no walk decided: `(v && ...)` of a Box and a Tag was
      // the built-in one beside an `operator&&(Box, Tag)` until 2026-12-22, silently where both convert to bool.
      if (op == P::Comma || op == P::AndAnd || op == P::OrOr)
      {
        const bool mixed = f->mixed;
        bool calls = f->call == OperatorCall::Function;
        if (f->call == OperatorCall::Undecided)
        {
          std::vector<const Ty*> operandTypes;
          eachOperand([&](Expr* x) { operandTypes.push_back(x->ty ? types.stripRef(x->ty) : nullptr); });
          calls = foldCallsOperator(f, op, operandTypes);
        }
        // (foldOverOperators evaluates a right fold's operands before its first step, which is the innermost: the built-in
        // operator evaluates what is right of it only where its left operand asks for it)
        if (calls && mixed && right && op != P::Comma)
          unsupported(e, "a right fold over " + std::string(op == P::AndAnd ? "`&&`" : "`||`") + " whose steps are the built-in operator and an operator function");
        if (calls)
          return foldOverOperators(f, pattern, init, right, typePack);
      }
      if (op == P::Comma)
      {
        // Its value is the last operand's, where the walk typed it so (operands of no class).
        Value last{"", types.voidType()};
        eachOperand([&](Expr* x) { last = rvalue(x); }); // (its temporaries live to the end of the full-expression)
        const Ty* t = e->ty ? types.stripRef(e->ty) : nullptr;
        if (!t || t->kind == TyKind::Void || !last.ty || types.stripRef(last.ty)->kind == TyKind::Void)
          return {"", types.voidType()};
        return isClass(t) || types.unqualified(types.stripRef(last.ty)) == types.unqualified(t) ? last : convert(last, t, e, false, ConversionContext::Copy);
      }
      if (op == P::AndAnd || op == P::OrOr)
      {
        // One operand, the only element or init beside an empty pack: the fold is that operand itself,
        // not its truth ([temp.variadic] 10: `(... && args)` of the int -10 is -10, `(init && ... && args)`
        // of none is init; until 2026-11-09 a bool, 1, as the walk now types it too).
        const Ty* bound = typePack ? boundPack(typePack) : nullptr;
        size_t elements = typePack ? (bound ? bound->args.size() : 2) : packElementCount(pattern, e);
        if (elements + (init ? 1 : 0) == 1)
        {
          Value only{"", types.voidType()};
          eachOperand([&](Expr* x) { only = rvalue(x); });
          const Ty* t = e->ty ? types.stripRef(e->ty) : nullptr;
          return !t || !t->isKnown() || isClass(t) || types.unqualified(types.stripRef(only.ty)) == types.unqualified(t)
                   ? only : convert(only, t, e, false, ConversionContext::Copy);
        }
        // Short-circuit: each operand that decides the result ends the fold (an empty pack
        // without init is true for &&, false for ||).
        bool isAnd = op == P::AndAnd;
        std::string endL = newLabel(isAnd ? "fold.and.end" : "fold.or.end");
        std::string phi;
        eachOperand([&](Expr* x)
        {
          size_t temps = statementTemps.size();
          Value v = convert(rvalue(x), types.boolType(), e, false, ConversionContext::Direct);
          keepOperandTemps(temps); // an operand runs only when the ones before did not decide
          std::string next = newLabel("fold.next");
          append(fn, "  br i1 ", v.text, ", label %", (isAnd ? next : endL), ", label %", (isAnd ? endL : next), "\n");
          append(phi, std::string(phi.empty() ? "" : ", "), "[ ", (isAnd ? "false" : "true"), ", %", currentBlock, " ]");
          startBlock(next);
        });
        append(phi, std::string(phi.empty() ? "" : ", "), "[ ", (isAnd ? "true" : "false"), ", %", currentBlock, " ]");
        emitBranch(endL);
        startBlock(endL);
        std::string r = newTemp();
        append(fn, "  ", r, " = phi i1 ", phi, "\n");
        return {r, types.boolType()};
      }
      if (isAssignment(op))
        return foldOfAssignments(f, pattern, init, right, typePack);
      // A class, a closure or an enumeration among the operands: a step may call an operator function
      // (foldOverOperators). Scalars alone: the built-in operator, step by step.
      bool operators = false;
      eachOperand([&](Expr* x)
      {
        const Ty* t = x->ty ? types.stripRef(x->ty) : nullptr;
        operators = operators || (t && (isClass(t) || isLambda(t) || t->kind == TyKind::Enum));
      });
      if (operators)
        return foldOverOperators(f, pattern, init, right, typePack);
      std::vector<Value> values;
      eachOperand([&](Expr* x) { values.push_back(rvalue(x)); });
      if (values.empty())
        unsupported(e, "a fold over an empty pack without an initial value");
      auto combine = [&](const Value& a, const Value& b)
      {
        if (isClass(a.ty) || isClass(b.ty))
          unsupported(e, "a fold over an operand of a class the checker did not type");
        if (op == P::EqEq || op == P::NotEq || op == P::Less || op == P::LessEq || op == P::Greater || op == P::GreaterEq)
          return compare(op, a, b, e);
        return arithmetic(op, a, b, e);
      };
      Value acc = right ? values.back() : values.front();
      if (right)
        for (size_t i = values.size() - 1; i-- > 0;)
          acc = combine(values[i], acc);
      else
        for (size_t i = 1; i < values.size(); ++i)
          acc = combine(acc, values[i]);
      return acc;
    }
    case NodeKind::UnaryExpr: return unary(static_cast<UnaryExpr*>(e));
    case NodeKind::BinaryExpr: return binary(static_cast<BinaryExpr*>(e));
    case NodeKind::ConditionalExpr:
    {
      auto* c = static_cast<ConditionalExpr*>(e);
      if (!c->then)
        unsupported(e, "the ?: elvis operator");
      const Ty* t = types.stripRef(e->ty);
      if (t && t->kind == TyKind::Array && t->inner)
        t = types.pointer(t->inner); // two arrays of one type: as a value, the chosen one decays (as load's)
      if (!t || !t->isKnown())
        return conditionalOfBranches(c);
      if (t && t->kind != TyKind::Void)
        if (Expr* beside = enterBranchBesideThrow(c))
        {
          Value v = rvalue(beside);
          return isClass(t) || isLambda(t) || v.ty == t ? v : convert(v, t, e, false, ConversionContext::Copy);
        }
      // A closure is an object as a class is (`c ? make(1) : make(2)` of one lambda's type): until
      // 2026-11-07 it took the scalars' path below, a phi of the closure's struct given the branches'
      // addresses, which clang rejected (thread J's lambda generator).
      const bool object = isClass(t) || isLambda(t);
      if (std::optional<std::string> place = object ? conditionalPlace(c) : std::nullopt)
        return {*place, t, false}; // (one of its operands, not a copy)
      Value cond = convert(rvalue(c->cond), types.boolType(), e, false, ConversionContext::Direct);
      coverCondition(c->cond, cond.text);
      std::string tL = newLabel("cond.then"), eL = newLabel("cond.else"), jL = newLabel("cond.end");
      append(fn, "  br i1 ", cond.text, ", label %", tL, ", label %", eL, "\n");
      if (object)
      {
        // Both branches build the one temporary (a copy of an lvalue, or the value itself).
        std::string slot = newObjectSlot(t, e);
        size_t temps = statementTemps.size();
        startBlock(tL);
        initializeFrom(slot, t, c->then, e, ConversionContext::Copy);
        keepOperandTemps(temps);
        emitBranch(jL);
        startBlock(eL);
        initializeFrom(slot, t, c->else_, e, ConversionContext::Copy);
        keepOperandTemps(temps);
        emitBranch(jL);
        startBlock(jL);
        if (needsDestruction(t, e))
          statementTemps.push_back({slot, t});
        return {slot, t, true};
      }
      // A scalar beside an SSE vector is given to every lane, as an operator's (vectorLaneOf: a float vector's, where nothing is
      // lost; interop/sse_vector_conditional_with_a_scalar). An integer vector's would be given to kpp's lanes of int32, not
      // clang's of int64; MMX's __m64 takes a 64-bit integer's bits, as a conversion does.
      auto branchValue = [&](Expr* x) -> Value
      {
        if (e->ty->isReference() && conditionalConverts(x, e->ty, e)) // `first ? count : counter` with `operator i32&()`
          return load(conditionalAddress(x, withCurrentArgs(types.unqualified(types.stripRef(x->ty))), e->ty, e), e->ty, e);
        Value v = rvalue(x);
        if (t->kind == TyKind::Void)
          return v;
        const Ty* vector = types.unqualified(t), *given = v.ty ? types.unqualified(types.stripRef(v.ty)) : nullptr;
        if (vector->kind != TyKind::Vector || !given || given->kind == TyKind::Vector || vector->count == 1 ||
            !(given->isArithmetic() || given->kind == TyKind::Enum))
          return convert(v, t, e, false, ConversionContext::Copy);
        if (!vector->inner || vector->inner->kind != TyKind::Float)
        {
          bool int32Lanes = vector->inner && vector->inner->kind == TyKind::Int && vector->inner->bits == 32 && (vector->count == 4 || vector->count == 8);
          fail(e, "a conditional of " + types.toString(vector, &symbols) + " and " + types.toString(given, &symbols) +
                      " is not built: the scalar would be given to every lane of an integer vector" +
                      (int32Lanes ? ", kpp's " + std::to_string(vector->count) + " of int32 where clang's are " + std::to_string(vector->count / 2) + " of int64"
                                  : std::string()) +
                      "; give it a vector of the value (_mm_set1_epi32, _mm_set1_epi64x ...)");
        }
        return splatLane(vectorLaneOf(v, x, vector, e), vector, e);
      };
      size_t temps = statementTemps.size();
      startBlock(tL);
      Value a = branchValue(c->then); // (a branch converts implicitly, [expr.cond] 4)
      keepOperandTemps(temps); // `number(isNumber ? strtodouble(String(data, length)) : 0)`: the String exists only when this branch ran
      std::string aEnd = currentBlock;
      emitBranch(jL);
      startBlock(eL);
      Value b = branchValue(c->else_);
      keepOperandTemps(temps);
      std::string bEnd = currentBlock;
      emitBranch(jL);
      startBlock(jL);
      if (t->kind == TyKind::Void)
        return {"", t};
      std::string r = newTemp();
      append(fn, "  ", r, " = phi ", llType(t, e), " [ ", a.text, ", %", aEnd, " ], [ ", b.text, ", %", bEnd, " ]\n");
      return {r, t};
    }
    case NodeKind::NewExpr:
    {
      auto* n = static_cast<NewExpr*>(e);
      const Ty* t = e->ty && e->ty->kind == TyKind::Pointer ? e->ty->inner : nullptr;
      if (!t)
        unsupported(e, "new of an unknown type");
      if (n->array)
        return {arrayNew(n, t, nullptr), e->ty}; // `using Row = i32[3]; new Row`, `new i32[]{1, 2}`
      if (n->type && n->type->kind == NodeKind::ArrayType && static_cast<ArrayType*>(n->type)->size)
        return {arrayNew(n, t, static_cast<ArrayType*>(n->type)->size), e->ty};
      std::string r;
      std::vector<std::string> placed; // the placement arguments as a class's operator new took them
      std::string endL; // (a non-throwing allocation function's: where the object built and its null meet)
      size_t buildTemps = 0;
      if (n->allocator)
      {
        // The class's own operator new, or a global one the program declares, with the size and
        // the placement arguments (the type checker's choice, Walker::chooseAllocation).
        const Ty* in = global.owningClass(n->allocator) ? declaringClass(t, n->allocator, e) : nullptr;
        if (global.owningClass(n->allocator) && !in)
          unsupported(e, "the operator new chosen for a class that does not declare it");
        // (a global operator new(size) for an over-aligned type: the type checker found no aligned one, which the
        // library declares, so only without the library; a class's own or a placement form gives its own block, as
        // C++'s fallback does)
        if (!global.owningClass(n->allocator) && n->placement.empty() && heapOverAligned(t, e) && !n->alignedAllocation)
          unsupported(e, "new of " + types.toString(t, &symbols) + ", aligned to " + std::to_string(alignOf(t, e)) +
                           " bytes, in a program with its own operator new and no operator new taking std::align_val_t");
        // (the aligned form: the type's alignment, a std::align_val_t, after the size)
        std::vector<std::string> leading{"i64 " + std::to_string(sizeOf(t, e))};
        if (n->alignedAllocation)
          leading.push_back("i64 " + std::to_string(alignOf(t, e)));
        TemplateArgs allocatorArgs = allocationArgs(n->allocator, in, n->allocatorArgs, e);
        r = callFunction(n->allocator, allocatorArgs, in, "", "", n->placement, e, "", leading, &placed).text;
        // A non-throwing allocation function says it has no block by returning null ([basic.stc.dynamic.allocation] 3):
        // the new-expression is then null, and nothing is built, its initializer not evaluated ([expr.new] 17). Until
        // 2026-12-07 the object was built at null (a program's `operator new(size_t, Arena&) noexcept` that ran out).
        if (global.isNoexcept(n->allocator, allocatorArgs))
        {
          std::string isNull = newTemp(), buildL = newLabel("new.build");
          endL = newLabel("new.end");
          append(fn, "  ", isNull, " = icmp eq ptr ", r, ", null\n");
          append(fn, "  br i1 ", isNull, ", label %", endL, ", label %", buildL, "\n");
          blockTerminated = true;
          startBlock(buildL);
          buildTemps = statementTemps.size();
        }
      }
      else if (n->placement.size() == 1)
      {
        Value place = rvalue(n->placement[0]); // any object's place, a const one too (design.md 11)
        r = convert(place, types.pointer(types.voidType()), e, place.ty && place.ty->kind == TyKind::Pointer).text;
        placed.push_back("ptr " + r); // (a class's own `operator delete(void*, void*)` is given it)
      }
      else if (!n->placement.empty())
        unsupported(e, "placement new with several arguments");
      else if (heapOverAligned(t, e))
      {
        // (malloc's block is aligned to 16: until 2026-11-27 an object aligned to more, the game's alignas(64)
        // TransportLineManager, was built at a place of the wrong alignment, silently)
        r = newTemp();
        emitCall(r + " = ", alignedAllocCall(t, e), false);
        checkAllocation(r, e);
      }
      else
      {
        ensureMalloc();
        r = newTemp();
        emitCall(r + " = ", "ptr @malloc(i64 " + std::to_string(sizeOf(t, e)) + ")", false);
        checkAllocation(r, e);
      }
      // (a kpp enum's constructor makes its value as a class's makes an object: kovarex, 2026-11-11)
      Span<Expr*> enumValues = n->args.size() == 1 && n->args[0]->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(n->args[0])->args : n->args;
      bool enumConstructor = !isClass(t) && enumConstructs(t, enumValues);
      bool closureCopy = isLambda(t) && n->args.size() == 1; // `new F(callable)` with F a lambda type: the closure, copied
      auto copyClosure = [&]
      {
        // (`new (p) F(forward<Args>(args)...)`: from the pack's one element)
        if (!isPackExpansion(n->args[0]))
          return initializeFrom(r, t, n->args[0], e, ConversionContext::Direct);
        Expr* pattern = static_cast<UnaryExpr*>(n->args[0])->operand;
        const size_t count = packElementCount(pattern, e);
        if (count > 1)
          unsupported(e, "a closure built from a pack of several elements");
        if (count == 0)
          return storeZero(t, r, e);
        forEachPackElement(pattern, e, [&](size_t) { initializeFrom(r, t, pattern, e, ConversionContext::Direct); });
      };
      // `new i32(object)` direct-initializes the number, as `i32 x(object)` does: by an explicit conversion function too.
      auto storeScalar = [&](Expr* init, bool converts)
      {
        const Value value = rvalue(init);
        store(convert(value, t, e, converts || isClass(value.ty), ConversionContext::Direct), r, t, e);
      };
      // An initialization that throws gives the memory back, as C++'s new does: freed while it runs if an
      // exception leaves it, and only then; by the class's operator delete when the type checker found one
      // ([expr.new] 26), and by none for a placement form without one.
      const bool givesBack = n->deallocator || (n->placement.empty() && !n->keepsBlock);
      const size_t allocated = statementTemps.size();
      if (givesBack)
      {
        Object allocation{r, t};
        allocation.unwindOnly = true;
        allocation.freeMemory = true;
        if (n->deallocator)
        {
          // (the alignment after the size: a placement form's, whose parameters after the block are its operator new's,
          // when that took it; a usual one's when it takes it)
          std::vector<std::string> extra = placed;
          if (n->placement.empty() ? n->alignedDeallocation : n->alignedAllocation)
            extra.insert(extra.begin(), "i64 " + std::to_string(alignOf(t, e)));
          allocation.freeCall = deallocationCall(n->deallocator, n->sizedDeallocation && n->placement.empty() ? std::to_string(sizeOf(t, e)) : "", t, r, extra, e,
                                                 n->deallocatorArgs);
        }
        else if (programAllocationFunctions())
          // (an over-aligned type's block by the aligned operator delete without the size, as clang and g++ give it
          // back from a constructor that throws; any other's with it)
          allocation.freeCall = heapOverAligned(t, e) ? globalFreeCall(r, "", false, e, alignOf(t, e)) : globalFreeCall(r, std::to_string(sizeOf(t, e)), false, e);
        else if (heapOverAligned(t, e))
          allocation.freeCall = alignedFreeCall(r);
        statementTemps.push_back(allocation);
      }
      if (isClass(t))
        constructInto(r, t, n->args, e, !n->braced && parenthesizedListIsAnArgument(t, e)); // `new Pick({1, 4})`
      else if (enumConstructor)
        constructEnum(r, t, enumValues, e); // `new (p) Dir(args...)`
      else if (closureCopy)
        copyClosure(); // `new (p) F(callable)`
      else if (n->args.size() == 1 && isPackExpansion(n->args[0]))
      {
        // `new (p) T(forward<Args>(args)...)` with a scalar T: the pack's one element.
        Expr* pattern = static_cast<UnaryExpr*>(n->args[0])->operand;
        size_t count = packElementCount(pattern, e);
        if (count == 0)
          storeZero(t, r, e);
        else if (count != 1)
          unsupported(e, "a scalar built from a pack of several elements");
        else
          forEachPackElement(pattern, e, [&](size_t) { storeScalar(pattern, false); });
      }
      else if (!n->args.empty())
      {
        Expr* a = n->args[0];
        size_t braced = a->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(a)->args.size() : 1;
        if (braced > 1)
          fail(e, "new of a scalar given " + std::to_string(braced) + " values in braces (it takes one at most)");
        if (braced == 0)
          storeZero(t, r, e); // `new int{}`: value-initialized, as `new int()` is
        else
        {
          bool list = a->kind == NodeKind::BraceInitExpr;
          if (list)
            a = static_cast<BraceInitExpr*>(a)->args[0];
          storeScalar(a, list && valueMakesEnum(t, a)); // `new Feature{byte}`, as `Feature x{byte}` (initializeFrom)
        }
      }
      else
        storeZero(t, r, e);
      if (givesBack)
        statementTemps.erase(statementTemps.begin() + allocated);
      if (!endL.empty())
      {
        keepOperandTemps(buildTemps); // (the initializer's temporaries exist only when it ran: `new (arena) Point(Note(3))`)
        emitBranch(endL);
        startBlock(endL); // (the value: r, which is null when nothing was built)
      }
      return {r, e->ty};
    }
    case NodeKind::LambdaExpr: return makeClosure(static_cast<LambdaExpr*>(e));
    case NodeKind::ThrowExpr:
      emitThrow(static_cast<ThrowExpr*>(e));
      return {"", types.voidType()};
    case NodeKind::DeleteExpr:
    {
      auto* d = static_cast<DeleteExpr*>(e);
      Value p = rvalue(d->operand);
      if (isClass(p.ty))
        if (std::optional<Value> pointer = contextuallyConverted(p, GlobalScope::ConversionKind::ToPointer, e))
          p = *pointer; // `delete image` of a ValueComparePointer: what its conversion to a pointer gives, as C++ has it
      if (p.ty->kind != TyKind::Pointer)
        unsupported(e, "delete of a non-pointer");
      ensureMalloc();
      if (d->isArray)
      {
        arrayDelete(p.text, p.ty->inner, e, d->deallocator, d->sizedDeallocation, d->alignedDeallocation);
        return {"", types.voidType()};
      }
      if (isClass(p.ty->inner) && (needsDestruction(p.ty->inner, e) || structFor(p.ty->inner, e).polymorphic))
      {
        // `delete p` with p null does nothing (C++): no destructor runs on address 0.
        std::string isNull = newTemp(), objectL = newLabel("delete.object"), endL = newLabel("delete.end");
        append(fn, "  ", isNull, " = icmp eq ptr ", p.text, ", null\n");
        append(fn, "  br i1 ", isNull, ", label %", endL, ", label %", objectL, "\n");
        blockTerminated = true;
        startBlock(objectL);
        // Through a base with a virtual destructor the object may be of a class that has this
        // base at an offset (a second base): the block starts at the whole object, which slot -2
        // of the vtable gives (read before the destructor runs).
        std::string block = p.text;
        std::string size = std::to_string(sizeOf(p.ty->inner, e)); // (none where the object may be of another class)
        std::string deleter; // through a virtual destructor: the object's own class's operator delete, slot -3 (null: free)
        if (slotKeyed(structFor(p.ty->inner, e), "~") >= 0)
        {
          std::string vptr = newTemp(), slot = newTemp(), offset = newTemp(), bytes = newTemp(), back = newTemp();
          block = newTemp();
          size.clear();
          append(fn, "  ", vptr, " = load ptr, ptr ", p.text, vptrAccess(sh.sanitizeThread), "\n");
          append(fn, "  ", slot, " = getelementptr inbounds ptr, ptr ", vptr, ", i64 -2\n");
          append(fn, "  ", offset, " = load ptr, ptr ", slot, "\n");
          append(fn, "  ", bytes, " = ptrtoint ptr ", offset, " to i64\n");
          append(fn, "  ", back, " = sub i64 0, ", bytes, "\n");
          append(fn, "  ", block, " = getelementptr i8, ptr ", p.text, ", i64 ", back, "\n");
          if (!d->global) // (`::delete p`: the global one)
          {
            std::string deleterSlot = newTemp();
            deleter = newTemp();
            append(fn, "  ", deleterSlot, " = getelementptr inbounds ptr, ptr ", vptr, ", i64 -3\n");
            append(fn, "  ", deleter, " = load ptr, ptr ", deleterSlot, "\n");
          }
        }
        destroy(p.text, p.ty->inner, e, true);
        if (!deleter.empty())
        {
          std::string isFree = newTemp(), freeL = newLabel("delete.free"), ownL = newLabel("delete.own");
          append(fn, "  ", isFree, " = icmp eq ptr ", deleter, ", null\n");
          append(fn, "  br i1 ", isFree, ", label %", freeL, ", label %", ownL, "\n");
          blockTerminated = true;
          startBlock(ownL);
          emitCall("", "void " + deleter + "(ptr " + block + ")", false);
          emitBranch(endL);
          startBlock(freeL);
          emitCall("", "void @free(ptr " + block + ")", false); // (deleterFor's null: no allocation function of the program's)
          emitBranch(endL);
          startBlock(endL);
          return {"", types.voidType()};
        }
        emitCall("", d->deallocator ? deallocationCall(d->deallocator, d->sizedDeallocation ? size : "", p.ty->inner, block,
                                                       d->alignedDeallocation ? std::vector<std::string>{"i64 " + std::to_string(alignOf(p.ty->inner, e))}
                                                                              : std::vector<std::string>{},
                                                       e)
                    : globalFreeCall(block, size, false, e, heapOverAligned(p.ty->inner, e) ? alignOf(p.ty->inner, e) : 0),
                 false);
        emitBranch(endL);
        startBlock(endL);
        return {"", types.voidType()};
      }
      if (isLambda(p.ty->inner) && needsDestruction(p.ty->inner, e))
      {
        // FunctionImpl's `delete (F*)target` of a closure: its captures by value are destroyed.
        std::string isNull = newTemp(), objectL = newLabel("delete.object"), endL = newLabel("delete.end");
        append(fn, "  ", isNull, " = icmp eq ptr ", p.text, ", null\n");
        append(fn, "  br i1 ", isNull, ", label %", endL, ", label %", objectL, "\n");
        blockTerminated = true;
        startBlock(objectL);
        destroy(p.text, p.ty->inner, e);
        // (as new took the block: in a program with allocation functions of its own the global operator delete's, with
        // the closure's size and its alignment when it is over-aligned; until 2026-12-01 free's, whatever the program's
        // operator new had given, silently)
        emitCall("", globalFreeCall(p.text, std::to_string(sizeOf(p.ty->inner, e)), false, e, heapOverAligned(p.ty->inner, e) ? alignOf(p.ty->inner, e) : 0), false);
        emitBranch(endL);
        startBlock(endL);
        return {"", types.voidType()};
      }
      if (d->deallocator && isClass(p.ty->inner))
      {
        // The class's own operator delete, not called for a null pointer (as clang has it).
        std::string isNull = newTemp(), objectL = newLabel("delete.object"), endL = newLabel("delete.end");
        append(fn, "  ", isNull, " = icmp eq ptr ", p.text, ", null\n");
        append(fn, "  br i1 ", isNull, ", label %", endL, ", label %", objectL, "\n");
        blockTerminated = true;
        startBlock(objectL);
        emitCall("", deallocationCall(d->deallocator, d->sizedDeallocation ? std::to_string(sizeOf(p.ty->inner, e)) : "", p.ty->inner, p.text,
                                      d->alignedDeallocation ? std::vector<std::string>{"i64 " + std::to_string(alignOf(p.ty->inner, e))}
                                                             : std::vector<std::string>{},
                                      e),
                 false);
        emitBranch(endL);
        startBlock(endL);
        return {"", types.voidType()};
      }
      if (programAllocationFunctions())
      {
        // The global operator delete, not called for a null pointer (as clang has it).
        std::string isNull = newTemp(), objectL = newLabel("delete.object"), endL = newLabel("delete.end");
        append(fn, "  ", isNull, " = icmp eq ptr ", p.text, ", null\n");
        append(fn, "  br i1 ", isNull, ", label %", endL, ", label %", objectL, "\n");
        blockTerminated = true;
        startBlock(objectL);
        const Ty* pointee = types.unqualified(p.ty->inner);
        emitCall("", globalFreeCall(p.text, pointee->kind == TyKind::Void ? "" : std::to_string(sizeOf(pointee, e)), false, e,
                                    heapOverAligned(pointee, e) ? alignOf(pointee, e) : 0),
                 false);
        emitBranch(endL);
        startBlock(endL);
        return {"", types.voidType()};
      }
      // (free(null) and _aligned_free(null) do nothing)
      emitCall("", heapOverAligned(p.ty->inner, e) ? alignedFreeCall(p.text) : "void @free(ptr " + p.text + ")", false);
      return {"", types.voidType()};
    }
    default:
      unsupported(e, std::string("the expression kind ") + nodeKindName(e->kind));
  }
}

auto codegen::Emitter::deallocationCall(FunctionDecl* f, const std::string& size, const Ty* t, const std::string& block, const std::vector<std::string>& extra, Node* at,
                                        Span<const Ty*> own) -> std::string
{
  const Ty* in = global.owningClass(f) ? declaringClass(innermostElement(t), f, at) : nullptr;
  if (global.owningClass(f) && !in)
    unsupported(at, "the operator delete chosen for a class that does not declare it");
  std::string text = "void " + useFunction(f, allocationArgs(f, in, own, at), in, at) + "(ptr " + block;
  if (!size.empty())
    append(text, ", i64 ", size);
  for (const std::string& x : extra)
    append(text, ", ", x);
  return text + ")";
}

auto codegen::Emitter::allocationArgs(FunctionDecl* f, const Ty* in, Span<const Ty*> own, Node* at) -> TemplateArgs
{
  TemplateArgs args = in ? global.classArgsOf(in) : TemplateArgs{};
  if (f->templateParams.empty())
    return args;
  if (own.size() != f->templateParams.size()) // (a class's own template, which the type checker refuses)
    unsupported(at, "a call of " + writtenName(f) + " whose template arguments the type checker did not deduce");
  for (size_t i = 0; i < own.size(); ++i)
    args.pairs.push_back({f->templateParams[i], withCurrentArgs(own[i])});
  return args;
}

auto codegen::Emitter::classDeallocation(const Ty* cls, const Ty*& owner, bool& sized, Node* at, int depth) -> FunctionDecl*
{
  if (!cls || !isClass(cls) || depth > maxClassNesting)
    return nullptr;
  const Ty* key = canonicalClass(cls, at);
  ClassDecl* c = classDef(key->decl, at);
  if (!c)
    return nullptr;
  FunctionDecl* unsized = nullptr;
  FunctionDecl* withSize = nullptr;
  bool declared = false;
  // (whether f's second parameter is the size: `operator delete(void*, size_t)`, the usual sized form)
  auto takesSize = [&](FunctionDecl* f, const Ty* in)
  {
    const Ty* fnTy = global.typeOfDeclIn(f, global.classArgsOf(in));
    return fnTy && fnTy->kind == TyKind::Function && fnTy->args.size() == 2 && fnTy->args[1] &&
           types.unqualified(types.stripRef(fnTy->args[1])) == types.sizeType();
  };
  for (Decl* m : c->members)
  {
    if (m->kind != NodeKind::FunctionDecl)
      continue;
    auto* f = static_cast<FunctionDecl*>(m);
    if (f->name.empty() || f->name.last().special != 0 || sym(f->name.last().symbol) != "operator delete")
      continue;
    declared = true;
    // (a form taking std::align_val_t is no usual one here: the vtable's delete of an over-aligned class through it is not
    // built, and `(void*, align_val_t)` taken for the sized form would get the size as the alignment)
    bool takesAlignment = false;
    for (Decl* p : f->params)
    {
      Type* pt = static_cast<ParamDecl*>(p)->type;
      if (pt && pt->kind == NodeKind::NamedType && !static_cast<NamedType*>(pt)->name.empty() &&
          static_cast<NamedType*>(pt)->name.last().symbol != UINT32_MAX && sym(static_cast<NamedType*>(pt)->name.last().symbol) == "align_val_t")
        takesAlignment = true;
    }
    if (takesAlignment)
    {
      if (heapOverAligned(key, at))
        unsupported(at, "the delete of " + types.toString(key, &symbols) + " through its virtual destructor, by its operator delete taking std::align_val_t");
      continue;
    }
    if (!f->templateParams.empty())
      continue; // (a template is no usual deallocation function, [basic.stc.dynamic.deallocation] 3)
    if (f->params.size() == 1 && !unsized)
      unsized = f;
    else if (f->params.size() == 2 && !withSize && takesSize(f, key))
      withSize = f; // (never a placement form of two parameters: library/usual_operator_delete_is_never_a_placement_form)
  }
  if (declared)
  {
    if (!unsized && !withSize)
      fail(at, "the operator delete of " + types.toString(key, &symbols) + ", which a virtual destructor's delete calls, has no usual form, operator delete(void*) or operator delete(void*, size_t)");
    owner = key;
    sized = !unsized;
    return unsized ? unsized : withSize;
  }
  FunctionDecl* found = nullptr;
  for (const Ty* b : basesOf(c, global.classArgsOf(key), at))
  {
    const Ty* from = nullptr;
    bool fromSized = false;
    if (FunctionDecl* f = classDeallocation(b, from, fromSized, at, depth + 1))
    {
      if (found && f != found)
        fail(at, "the operator delete of " + types.toString(key, &symbols) + " is ambiguous: more than one of its bases declares one");
      found = f;
      owner = from;
      sized = fromSized;
    }
  }
  return found;
}

auto codegen::Emitter::deleterFor(const Ty* key, const std::string& irName, std::string& definitions, Node* at) -> std::string
{
  const Ty* owner = nullptr;
  bool sized = false;
  FunctionDecl* f = classDeallocation(key, owner, sized, at);
  // (an over-aligned class's own, its block given back as it was allocated: a delete through a base reads it)
  bool aligned = !f && !programAllocationFunctions() && heapOverAligned(key, at);
  if (!f && !programAllocationFunctions() && !aligned)
    return "null";
  std::string name = "@\"delete." + irName + "\"";
  std::string call = f ? deallocationCall(f, sized ? std::to_string(sizeOf(key, at)) : "", owner, "%block", {}, at)
                       : globalFreeCall("%block", std::to_string(sizeOf(key, at)), false, at, heapOverAligned(key, at) ? alignOf(key, at) : 0);
  append(definitions, "$", name.substr(1), " = comdat any\ndefine linkonce_odr void ", name, "(ptr %block) comdat {\nentry:\n  call ", call, "\n  ret void\n}\n");
  return name;
}

auto codegen::Emitter::templateParameterObject(Decl* d, Node* at) -> std::string
{
  const Ty* bound = nullptr;
  if (currentArgs)
    for (auto& [p, b] : currentArgs->pairs)
      if (p == d)
        bound = b;
  if (!bound || !bound->isObjectValue())
    return "";
  const Ty* cls = types.unqualified(bound->inner);
  std::optional<ConstValue> value = global.argumentObject(bound);
  std::optional<std::string> text = value ? constantText(*value, cls, at) : std::nullopt;
  if (!text)
    unsupported(at, "the object " + types.toString(bound, &symbols) + " given as a template argument");
  std::string name = "@\"template.object." + irString(bound) + "\""; // (its class by its whole name: `a::Pair{1, 2}` beside `b::Pair{1, 2}`)
  if (declaredNames.claim(name))
    append(decls, "$", name.substr(1), " = comdat any\n", name, " = linkonce_odr constant ", llType(cls, at), " ", *text, ", comdat\n");
  return name;
}

auto codegen::Emitter::templateParameterReferred(Decl* d) -> const Ty*
{
  if (currentArgs)
    for (auto& [p, b] : currentArgs->pairs)
    {
      const Ty* one = p == d ? b : nullptr;
      if (one && one->kind == TyKind::Pack && std::find(currentArgs->elementPacks.begin(), currentArgs->elementPacks.end(), d) != currentArgs->elementPacks.end())
        one = currentArgs->elementIndex < one->args.size() ? one->args[currentArgs->elementIndex] : nullptr;
      if (one && one->kind == TyKind::Value && one->decl && one->decl->kind == NodeKind::VariableDecl && one->inner && one->inner->isReference())
        return one;
    }
  return nullptr;
}

auto codegen::Emitter::templateParameterClass(Decl* d) -> const Ty*
{
  if (currentArgs)
    for (auto& [p, b] : currentArgs->pairs)
      if (p == d && b && b->isObjectValue())
        return types.unqualified(b->inner);
  return nullptr;
}

auto codegen::Emitter::programAllocationFunctions() -> bool
{
  if (programAllocates < 0)
    programAllocates = global.programAllocationFunctions() ? 1 : 0;
  return programAllocates == 1;
}

auto codegen::Emitter::heapOverAligned(const Ty* t, Node* at) -> bool
{
  const Ty* u = t ? types.unqualified(types.stripRef(t)) : nullptr;
  return u && u->isKnown() && u->kind != TyKind::Void && u->kind != TyKind::Function && alignOf(u, at) > 16;
}

auto codegen::Emitter::alignedAllocCall(const Ty* t, Node* at) -> std::string
{
  uint64_t align = alignOf(t, at), size = std::max<uint64_t>(sizeOf(t, at), 1);
  if (sh.target.windows())
  {
    if (declaredNames.claim("@_aligned_malloc"))
      decls += "declare ptr @_aligned_malloc(i64, i64)\n";
    return "ptr @_aligned_malloc(i64 " + std::to_string(size) + ", i64 " + std::to_string(align) + ")";
  }
  if (declaredNames.claim("@aligned_alloc"))
    decls += "declare ptr @aligned_alloc(i64, i64)\n";
  uint64_t rounded = (size + align - 1) / align * align; // (C11's aligned_alloc: a size its alignment divides)
  return "ptr @aligned_alloc(i64 " + std::to_string(align) + ", i64 " + std::to_string(rounded) + ")";
}

auto codegen::Emitter::alignedAllocBytesCall(const std::string& bytes, uint64_t align) -> std::string
{
  // (at least one byte, as malloc's block for new[] of no elements: aligned_alloc of 0 may give null, which is BadAlloc)
  std::string isEmpty = newTemp(), size = newTemp();
  append(fn, "  ", isEmpty, " = icmp eq i64 ", bytes, ", 0\n");
  append(fn, "  ", size, " = select i1 ", isEmpty, ", i64 1, i64 ", bytes, "\n");
  if (sh.target.windows())
  {
    if (declaredNames.claim("@_aligned_malloc"))
      decls += "declare ptr @_aligned_malloc(i64, i64)\n";
    return "ptr @_aligned_malloc(i64 " + size + ", i64 " + std::to_string(align) + ")";
  }
  if (declaredNames.claim("@aligned_alloc"))
    decls += "declare ptr @aligned_alloc(i64, i64)\n";
  // (C11's aligned_alloc: a size its alignment divides; new[]'s byte count is below 2^63, so the rounding cannot wrap)
  std::string up = newTemp(), rounded = newTemp();
  append(fn, "  ", up, " = add i64 ", size, ", ", decimal(align - 1), "\n");
  append(fn, "  ", rounded, " = and i64 ", up, ", ", decimal(~(align - 1)), "\n");
  return "ptr @aligned_alloc(i64 " + std::to_string(align) + ", i64 " + rounded + ")";
}

auto codegen::Emitter::alignedFreeCall(const std::string& block) -> std::string
{
  if (!sh.target.windows())
  {
    ensureMalloc();
    return "void @free(ptr " + block + ")";
  }
  if (declaredNames.claim("@_aligned_free"))
    decls += "declare void @_aligned_free(ptr)\n";
  return "void @_aligned_free(ptr " + block + ")";
}

auto codegen::Emitter::globalFreeCall(const std::string& block, const std::string& size, bool array, Node* at, uint64_t alignment) -> std::string
{
  if (!programAllocationFunctions())
  {
    if (alignment)
      return alignedFreeCall(block);
    ensureMalloc();
    return "void @free(ptr " + block + ")";
  }
  FunctionDecl* f = size.empty() ? nullptr : global.globalDeallocation(array, true, alignment != 0);
  std::string passed = f ? size : "";
  if (!f)
    f = global.globalDeallocation(array, false, alignment != 0);
  if (!f)
    unsupported(at, std::string("no global ") + (array ? "operator delete[]" : "operator delete") + (alignment ? " taking std::align_val_t" : "") +
                        " to give the block back with");
  return deallocationCall(f, passed, nullptr, block, alignment ? std::vector<std::string>{"i64 " + std::to_string(alignment)} : std::vector<std::string>{}, at);
}

auto codegen::Emitter::bitfieldNamed(Expr* e) -> const BitfieldInfo*
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  if (e && lvalueBitfield.first == e && lvalueBitfield.second)
    return lvalueBitfield.second;
  Decl* d = !e ? nullptr : e->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(e)->resolved
                         : e->kind == NodeKind::NameExpr    ? static_cast<NameExpr*>(e)->resolved
                                                            : nullptr;
  if (d && d->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(d)->bitfield)
    unsupported(e, "a bit-field whose place in its class is not known"); // never its whole storage unit
  return nullptr;
}

auto codegen::Emitter::enterBranchBesideThrow(ConditionalExpr* c) -> Expr*
{
  // `x > 0 ? x : throw x`: a branch that is a throw-expression leaves, and the result is the other
  // branch's (C++'s [expr.cond] 2). The throw's block ends unreachable; the code goes on in the other's.
  Expr* beside = branchBesideThrow(c);
  if (!beside)
    return nullptr;
  Value cond = convert(rvalue(c->cond), types.boolType(), c, false, ConversionContext::Direct);
  coverCondition(c->cond, cond.text);
  std::string on = newLabel("cond.on"), leaves = newLabel("cond.throw");
  bool thenThrows = beside == c->else_;
  append(fn, "  br i1 ", cond.text, ", label %", (thenThrows ? leaves : on), ", label %", (thenThrows ? on : leaves), "\n");
  // (What the throw's operand made is not made on the way on, and what the condition made is still there: the
  // throw destroys the statement's temporaries on its way out (emitThrow's destroyTemps), which left the list empty,
  // and a resize grew it again with empty records, kpp's crash on `c ? 1 : throw 2` where c made an object with a
  // destructor, until 2026-11-08: thread J's expression generator.)
  std::vector<Object> before(statementTemps.begin(), statementTemps.end());
  startBlock(leaves);
  rvalue(thenThrows ? c->then : c->else_);
  statementTemps = std::move(before);
  fn += "  unreachable\n";
  startBlock(on);
  return beside;
}

auto codegen::Emitter::conditionalOfBranches(ConditionalExpr* c) -> Value
{
  Value cond = convert(rvalue(c->cond), types.boolType(), c, false, ConversionContext::Direct);
  coverCondition(c->cond, cond.text);
  std::string tL = newLabel("cond.then"), eL = newLabel("cond.else"), jL = newLabel("cond.end");
  append(fn, "  br i1 ", cond.text, ", label %", tL, ", label %", eL, "\n");
  size_t temps = statementTemps.size();
  // Each branch's value kept in a slot of its own type, the two met where they join, converted
  // there to their common type: which branch ran picks one (no conversion has side effects).
  auto branch = [&](Expr* x, const std::string& label, std::string& slot, std::string& end) -> Value
  {
    startBlock(label);
    Value v = bitfieldOperand(x, rvalue(x));
    keepOperandTemps(temps);
    const Ty* vt = v.ty ? types.unqualified(types.stripRef(v.ty)) : nullptr;
    if (!vt || !vt->isKnown() || isClass(vt) || vt->kind == TyKind::Array)
      unsupported(c, "a conditional whose type the checker could not tell, with a branch of " + (vt ? types.toString(vt, &symbols) : std::string("unknown type")));
    if (vt->kind != TyKind::Void)
    {
      slot = "%condbranch" + std::to_string(temp++);
      append(allocas, "  ", slot, " = alloca ", llType(vt, c), "\n");
      append(fn, "  store ", llType(vt, c), " ", v.text, ", ptr ", slot, "\n");
    }
    end = currentBlock;
    emitBranch(jL);
    return {v.text, vt};
  };
  std::string slotA, slotB, aEnd, bEnd;
  Value a = branch(c->then, tL, slotA, aEnd);
  Value b = branch(c->else_, eL, slotB, bEnd);
  startBlock(jL);
  if (a.ty->kind == TyKind::Void || b.ty->kind == TyKind::Void)
    return {"", types.voidType()};
  auto arithmeticOrEnum = [](const Ty* t) { return t->isArithmetic() || (t->kind == TyKind::Enum && !static_cast<EnumDecl*>(t->decl)->isClass); };
  const Ty* ct = nullptr;
  if (a.ty == b.ty)
    ct = a.ty;
  else if (arithmeticOrEnum(a.ty) && arithmeticOrEnum(b.ty))
    ct = commonArithmetic(a.ty, b.ty); // ([expr.cond] 7.2, the usual arithmetic conversions)
  else if (a.ty->kind == TyKind::Nullptr && b.ty->kind == TyKind::Pointer)
    ct = b.ty;
  else if (b.ty->kind == TyKind::Nullptr && a.ty->kind == TyKind::Pointer)
    ct = a.ty;
  else if (a.ty->kind == TyKind::Pointer && b.ty->kind == TyKind::Pointer)
    ct = impliedPointerConversion(b.ty, a.ty, c) ? a.ty : impliedPointerConversion(a.ty, b.ty, c) ? b.ty : nullptr;
  if (!ct)
    unsupported(c, "a conditional of " + types.toString(a.ty, &symbols) + " and " + types.toString(b.ty, &symbols) + " whose type the checker could not tell");
  std::string took = newTemp();
  append(fn, "  ", took, " = phi i1 [ true, %", aEnd, " ], [ false, %", bEnd, " ]\n");
  Value ca = convert(load(slotA, a.ty, c), ct, c), cb = convert(load(slotB, b.ty, c), ct, c);
  std::string r = newTemp();
  append(fn, "  ", r, " = select i1 ", took, ", ", llType(ct, c), " ", ca.text, ", ", llType(ct, c), " ", cb.text, "\n");
  return {r, ct};
}

auto codegen::Emitter::bitfieldOperand(Expr* e, Value v) -> Value
{
  const Ty* t = v.ty ? types.unqualified(types.stripRef(v.ty)) : nullptr;
  if (!t || (t->kind != TyKind::Int && t->kind != TyKind::Char) || t->bits < 32)
    return v; // (a narrower type's field promotes as its type does, an enumeration's and a bool's too)
  Expr* field = bitFieldDesignator(e);
  uint32_t width = 0;
  if (field)
  {
    if (lvalueBitfield.first != field || !lvalueBitfield.second)
      unsupported(e, "a bit-field operand whose width is not known here"); // (its value just read through its place)
    width = lvalueBitfield.second->width;
  }
  else if (const BitfieldInfo* bits = bindingBitfield(bindingDesignator(e)))
    width = bits->width; // (a structured binding of a bit field is that field: `auto [a] = s;`, a of `uint64_t w3 : 3`)
  else
    return v;
  if (width > 32)
    return v;
  return convert(v, width < 32 || !t->isUnsigned ? types.intType(32) : types.intType(32, true), e, true);
}

auto codegen::Emitter::ensureMalloc() -> void
{
  if (mallocKnown)
    return;
  mallocKnown = true;
  auto lock = sharedLock();
  if (mallocDeclared)
    return;
  mallocDeclared = true;
  if (declaredNames.claim("@malloc"))
    decls += "declare ptr @malloc(i64)\n";
  if (declaredNames.claim("@free"))
    decls += "declare void @free(ptr)\n";
}

auto codegen::Emitter::allocationFailure(Node* at, const std::string& stop) -> void
{
  throwFromLibrary("throwBadAlloc", at, stop);
}

auto codegen::Emitter::throwFromLibrary(const char* name, Node* at, const std::string& stop) -> void
{
  // The library's function (its names are reserved: no program function takes its place).
  FunctionDecl* thrower = global.libraryFunction(name);
  if (thrower && thrower->file && thrower->file->isLibrary && thrower->params.empty())
  {
    emitCall("", "void " + useFunction(thrower, {}, nullptr, at) + "()", true);
    fn += "  unreachable\n";
    return;
  }
  auto [line, column] = lineColumnOf(at->token);
  callAssertFailed(line, column, cStringConstant(stop));
  fn += "  unreachable\n";
}

auto codegen::Emitter::missingOperator(Node* at, const Ty* cls, const std::string& name) -> void
{
  std::string className = writtenName(cls->decl);
  if (name == "operator+=" && (global.isLibraryClass(cls, "String") || global.isLibraryClass(cls, "WString")))
    fail(at, className + " has no operator+=: `<<` appends to a " + className + " (docs/stdlib/text.md; design.md 14)");
  // A range-for's `__begin != __end` (iteratorLoop): the program's error, C++'s too, not a construct to build.
  if (comparedIterators && at && at->token == comparedIterators->token && name == "operator!=" && comparedEnd)
    fail(at, "no operator!= between " + types.toString(cls, &symbols) + " and " + types.toString(comparedEnd, &symbols) +
                 ", a range-for's iterator and its end: it compares them as `__begin != __end` does, by an operator== of the two");
  unsupported(at, className + " has no " + name);
}

auto codegen::Emitter::checkAllocation(const std::string& block, Node* at) -> void
{
  // (C++'s operator new throws std::bad_alloc when it cannot have the block, [basic.stc.dynamic.allocation]
  // 3; until 2026-11-06 the object was built at the null pointer malloc gave.)
  std::string isNull = newTemp(), okL = newLabel("new.ok"), failL = newLabel("new.fail");
  append(fn, "  ", isNull, " = icmp eq ptr ", block, ", null\n");
  append(fn, "  br i1 ", isNull, ", label %", failL, ", label %", okL, "\n");
  startBlock(failL);
  allocationFailure(at, "new could not have the block it needs: malloc gave none");
  startBlock(okL);
}

auto codegen::Emitter::innermostElement(const Ty* t) -> const Ty*
{
  while (t->kind == TyKind::Array)
    t = t->inner;
  return t;
}

auto codegen::Emitter::arrayCookie(const Ty* t, Node* at, bool sizedDelete) -> uint64_t
{
  if (!needsDestruction(t, at) && !sizedDelete)
    return 0;
  const Ty* inner = innermostElement(t);
  uint64_t align = isClass(inner) ? classSizeAndAlign(inner, at).second : sizeOf(inner, at);
  // (an element aligned to more than 16 bytes: a cookie of its alignment, on a block of it, as clang's; until 2026-12-01
  // codegen's refusal, Unreal's OodleScratchBuffer, alignas(64))
  if (align > 16)
    return std::max<uint64_t>(alignOf(inner, at), 16);
  return align > 8 ? 16 : 8;
}

auto codegen::Emitter::arrayNew(NewExpr* n, const Ty* t, Expr* sizeExpr) -> std::string
{
  Span<Expr*> list;
  bool valueInit = n->parenthesized;
  if (n->braced)
  {
    list = static_cast<BraceInitExpr*>(n->args[0])->args;
    valueInit = true;
  }
  else if (!n->args.empty())
  {
    // `new int[3](8, 9)` (C++20): the values initialize the first elements, each one whole (the checker
    // refused one that is no element), the rest value-initialized.
    list = n->args;
    valueInit = true;
  }
  // The elements the list initializes: one for each value, or for each run of values an element
  // takes with its braces elided (`new In[2]{1, 2, 3}` of `struct In { int a; int b; }`: {1, 2} and
  // {3, 0}, [dcl.init.aggr] 16; D, 2026-11-06: it was refused as three initializers for two).
  std::vector<std::pair<size_t, size_t>> runs; // each element's first value and how many it takes
  for (size_t k = 0; k < list.size();)
  {
    size_t take = initializesWhole(t, list[k], n) ? 1 : std::max<size_t>(1, elidedValues(t, list, k, n));
    runs.push_back({k, take});
    k += take;
  }
  // A count known here that is negative or below the elements the list initializes is C++'s
  // error (`new int[2]{1, 2, 3}` wrote past its block until 2026-11-05); one equal to it leaves no
  // rest to build (`new T[3]{a, b, c}` of a class with no default constructor).
  std::optional<int64_t> known = sizeExpr ? evalConst(sizeExpr) : std::optional<int64_t>(n->array->count);
  if (known && *known < 0)
    fail(n, "new[] of a negative count (" + std::to_string(*known) + ")");
  if (known && uint64_t(*known) < runs.size())
    fail(n, "new[] of " + std::to_string(*known) + " elements given " + std::to_string(runs.size()) + " initializers");
  // `new (space) T[n]`, C++'s placement form (the program declares no operator new[] that takes the place): the elements
  // are built in the space given, from its start (no cookie, as clang's: the Itanium ABI has none for that form), and an
  // element's constructor that throws destroys the elements built and frees nothing (re2's dfa.cc builds a state's
  // arrows and its instructions so in the block it makes the state in; until 2026-11-30 codegen did not support it).
  const bool inPlace = !n->placement.empty() && !n->allocator;
  if (inPlace && n->placement.size() != 1)
    unsupported(n, "placement new[] with several arguments");
  // The class's own operator new[], or a global one the program declares (the type checker's choice,
  // Walker::chooseAllocation). A non-throwing one makes the new-expression null, nothing built, where it gives no block,
  // and where the count is bad without being called ([expr.new] 8, 17): until 2026-12-07 the elements were built from
  // address 8, after a null block's cookie.
  const Ty* allocatorIn = nullptr;
  TemplateArgs allocatorArgs;
  if (n->allocator)
  {
    allocatorIn = global.owningClass(n->allocator) ? declaringClass(innermostElement(t), n->allocator, n) : nullptr;
    if (global.owningClass(n->allocator) && !allocatorIn)
      unsupported(n, "the operator new[] chosen for a class that does not declare it");
    allocatorArgs = allocationArgs(n->allocator, allocatorIn, n->allocatorArgs, n);
  }
  const std::string nullL = n->allocator && global.isNoexcept(n->allocator, allocatorArgs) ? newLabel("newarray.end") : std::string();
  std::vector<std::string> nullFrom; // (the blocks that come to nullL with no block)
  std::string count = sizeExpr ? convert(rvalue(sizeExpr), types.sizeType(), n).text : std::to_string(*known);
  std::string stride = "ptrtoint (ptr getelementptr (" + llType(t, n) + ", ptr null, i32 1) to i64)"; // LLVM's own element size
  uint64_t cookie = inPlace ? 0 : arrayCookie(t, n, n->sizedDeallocation);
  // A constant count whose block's size would not fit (C++'s ill-formed new-expression, [expr.new]
  // 9), never a size that wrapped: `new int[0x4000000000000001]` asked for 4 bytes.
  if (known && uint64_t(*known) > (uint64_t(INT64_MAX) - cookie) / std::max<uint64_t>(sizeOf(t, n), 1))
    fail(n, "new[] of " + std::to_string(*known) + " elements of " + types.toString(t, &symbols) + ": more bytes than a block can have");
  if (!known)
  {
    // A count that is negative (a huge size_t), too large for the block's size to be computed, or
    // below the list's length: C++ throws bad_array_new_length, a bad_alloc, and kpp BadAlloc
    // (allocationFailure), never a size that wrapped and a block too small.
    uint64_t element = std::max<uint64_t>(sizeOf(t, n), 1);
    std::string bad = newTemp();
    append(fn, "  ", bad, " = icmp ugt i64 ", count, ", ", decimal((uint64_t(INT64_MAX) - cookie) / element), "\n");
    if (!list.empty())
    {
      std::string fewer = newTemp(), either = newTemp();
      append(fn, "  ", fewer, " = icmp ult i64 ", count, ", ", decimal(runs.size()), "\n");
      append(fn, "  ", either, " = or i1 ", bad, ", ", fewer, "\n");
      bad = either;
    }
    std::string okL = newLabel("newarray.ok"), failL = newLabel("newarray.fail");
    append(fn, "  br i1 ", bad, ", label %", failL, ", label %", okL, "\n");
    startBlock(failL);
    if (!nullL.empty())
    {
      nullFrom.push_back(currentBlock);
      emitBranch(nullL);
    }
    else
      allocationFailure(n, list.empty() ? "new[]'s count is negative or too large" : "new[]'s count is negative, too large or below its initializer list's length");
    startBlock(okL);
  }
  ensureMalloc();
  std::string bytes = newTemp();
  append(fn, "  ", bytes, " = mul i64 ", count, ", ", stride, "\n");
  std::string total = bytes;
  if (cookie)
  {
    total = newTemp();
    append(fn, "  ", total, " = add i64 ", bytes, ", ", decimal(cookie), "\n");
  }
  std::string block;
  std::vector<std::string> placed; // the placement arguments as the class's operator new[] took them
  if (n->allocator)
  {
    // The allocator (above), with the size, the cookie's included, and the placement arguments.
    // (a global operator new[](size) for an over-aligned element: the type checker found no aligned one, as for one object)
    if (!global.owningClass(n->allocator) && n->placement.empty() && heapOverAligned(t, n) && !n->alignedAllocation)
      unsupported(n, "new[] of " + types.toString(t, &symbols) + ", aligned to " + std::to_string(alignOf(t, n)) +
                       " bytes, in a program with its own operator new and no operator new[] taking std::align_val_t");
    // (the aligned form: the element's alignment, a std::align_val_t, after the size)
    std::vector<std::string> leading{"i64 " + total};
    if (n->alignedAllocation)
      leading.push_back("i64 " + std::to_string(alignOf(t, n)));
    block = callFunction(n->allocator, allocatorArgs, allocatorIn, "", "", n->placement, n, "", leading, &placed).text;
    if (!nullL.empty())
    {
      std::string isNull = newTemp(), buildL = newLabel("newarray.build");
      append(fn, "  ", isNull, " = icmp eq ptr ", block, ", null\n");
      append(fn, "  br i1 ", isNull, ", label %", nullL, ", label %", buildL, "\n");
      nullFrom.push_back(currentBlock);
      blockTerminated = true;
      startBlock(buildL);
    }
  }
  else if (inPlace)
  {
    Value place = rvalue(n->placement[0]); // any object's place, a const one too (design.md 11)
    block = convert(place, types.pointer(types.voidType()), n, place.ty && place.ty->kind == TyKind::Pointer).text;
    placed.push_back("ptr " + block); // (a class's own `operator delete[](void*, void*)` is given it)
  }
  else if (heapOverAligned(t, n))
  {
    // (malloc's block is aligned to 16: until 2026-12-01 the elements of new[] of a type aligned to more, alignas(64),
    // were built at places of the wrong alignment, silently)
    block = newTemp();
    emitCall(block + " = ", alignedAllocBytesCall(total, alignOf(t, n)), false);
    checkAllocation(block, n);
  }
  else
  {
    block = newTemp();
    emitCall(block + " = ", "ptr @malloc(i64 " + total + ")", false);
    checkAllocation(block, n);
  }
  std::string base = block;
  if (cookie)
  {
    base = newTemp();
    append(fn, "  ", base, " = getelementptr inbounds i8, ptr ", block, ", i64 ", decimal(cookie), "\n");
    std::string countAddr = newTemp();
    append(fn, "  ", countAddr, " = getelementptr inbounds i8, ptr ", base, ", i64 -8\n");
    append(fn, "  store i64 ", count, ", ptr ", countAddr, "\n");
  }
  // An element's constructor or an initializer of the list that throws leaves with the elements
  // built so far destroyed, the last first, and the block freed ([expr.new] 26), as one object's
  // new frees its memory: the elements built are counted in an i64 slot, which the loop over the
  // rest uses as its index (until 2026-11-05 they were never destroyed, the block never freed).
  size_t mark = statementTemps.size();
  Object allocation{block, t};
  allocation.unwindOnly = true;
  allocation.freeMemory = true;
  if (n->deallocator)
  {
    // (the alignment after the size, as for one object: a placement form's when its operator new[] took it, a usual
    // one's when it takes it)
    std::vector<std::string> extra = placed;
    if (n->placement.empty() ? n->alignedDeallocation : n->alignedAllocation)
      extra.insert(extra.begin(), "i64 " + std::to_string(alignOf(t, n)));
    allocation.freeCall = deallocationCall(n->deallocator, n->sizedDeallocation && n->placement.empty() ? total : "", t, block, extra, n, n->deallocatorArgs);
  }
  else if (programAllocationFunctions() && n->placement.empty())
    // (an over-aligned element's block by the aligned operator delete[] without the size, as clang and g++ give it back)
    allocation.freeCall = heapOverAligned(t, n) ? globalFreeCall(block, "", true, n, alignOf(t, n)) : globalFreeCall(block, cookie ? total : "", true, n);
  else if (!n->allocator && heapOverAligned(t, n))
    allocation.freeCall = alignedFreeCall(block);
  bool released = n->deallocator || (n->placement.empty() && !n->keepsBlock); // (a placement form without its operator delete[] gives nothing back)
  if (released)
    statementTemps.push_back(allocation);
  std::string builtSlot = "%v" + std::to_string(temp++);
  append(allocas, "  ", builtSlot, " = alloca i64\n");
  append(fn, "  store i64 0, ptr ", builtSlot, "\n");
  bool counted = needsDestruction(t, n);
  if (counted)
  {
    Object elements{base, types.array(t, 0)};
    elements.unwindOnly = true;
    elements.countSlot = builtSlot;
    statementTemps.push_back(elements);
  }
  bool scalar = !isClass(t) && t->kind != TyKind::Array && !global.enumWithConstructors(t); // (a kpp enum's elements: its default constructor)
  if (scalar && valueInit)
  {
    // (pointers to a data member: all ones, -1, their null; storeZero's)
    if (declaredNames.claim("@llvm.memset.p0.i64"))
      decls += "declare void @llvm.memset.p0.i64(ptr, i8, i64, i1)\n";
    append(fn, "  call void @llvm.memset.p0.i64(ptr ", base, ", i8 ", (isDataMemberPointer(t) ? "-1" : "0"), ", i64 ", bytes, ", i1 false)\n");
  }
  for (size_t i = 0; i < runs.size(); ++i)
  {
    std::string element = newTemp();
    append(fn, "  ", element, " = getelementptr inbounds ", llType(t, n), ", ptr ", base, ", i64 ", decimal(i), "\n");
    auto [first, take] = runs[i];
    if (take == 1 && initializesWhole(t, list[first], n))
      initializeFrom(element, t, list[first], n, ConversionContext::Copy);
    else
    {
      if (!isClass(t) && t->kind != TyKind::Array)
        unsupported(n, "brace elision into a new[] element of " + types.toString(t, &symbols));
      storeZero(t, element, n);
      initializeFromElided(element, t, Span<Expr*>{list.begin() + first, uint32_t(take)}, n);
    }
    if (counted)
      append(fn, "  store i64 ", decimal(i + 1), ", ptr ", builtSlot, "\n");
  }
  bool rest = !known || uint64_t(*known) > runs.size();
  if (rest && !scalar && (valueInit || needsConstruction(t, n)))
  {
    append(fn, "  store i64 ", decimal(runs.size()), ", ptr ", builtSlot, "\n");
    std::string loopL = newLabel("array.loop"), bodyL = newLabel("array.body"), endL = newLabel("array.end");
    emitBranch(loopL);
    startBlock(loopL);
    std::string index = newTemp(), done = newTemp();
    append(fn, "  ", index, " = load i64, ptr ", builtSlot, "\n");
    append(fn, "  ", done, " = icmp uge i64 ", index, ", ", count, "\n");
    append(fn, "  br i1 ", done, ", label %", endL, ", label %", bodyL, "\n");
    startBlock(bodyL);
    std::string element = newTemp();
    append(fn, "  ", element, " = getelementptr inbounds ", llType(t, n), ", ptr ", base, ", i64 ", index, "\n");
    size_t temps = statementTemps.size();
    if (isClass(t))
      defaultConstruct(element, t, n);
    else if (global.enumWithConstructors(t))
      constructEnum(element, t, {}, n);
    else
      constructArray(element, t, n);
    destroyTempsFrom(temps); // (its default arguments', before the next element is built: [class.temporary] 5)
    std::string next = newTemp();
    append(fn, "  ", next, " = add i64 ", index, ", 1\n");
    append(fn, "  store i64 ", next, ", ptr ", builtSlot, "\n");
    emitBranch(loopL);
    startBlock(endL);
  }
  statementTemps.erase(statementTemps.begin() + mark, statementTemps.begin() + mark + (counted ? 1 : 0) + (released ? 1 : 0));
  if (nullL.empty())
    return base;
  // (null from the blocks that had no block, base from the one that built the elements; an element initializer's
  // temporaries exist only when it ran)
  keepOperandTemps(mark);
  std::string incoming;
  for (const std::string& from : nullFrom)
    append(incoming, (incoming.empty() ? "[ null, %" : ", [ null, %"), from, " ]");
  if (!blockTerminated)
    append(incoming, ", [ ", base, ", %", currentBlock, " ]");
  emitBranch(nullL);
  startBlock(nullL);
  std::string result = newTemp();
  append(fn, "  ", result, " = phi ptr ", incoming, "\n");
  return result;
}

auto codegen::Emitter::arrayDelete(const std::string& p, const Ty* t, Node* at, FunctionDecl* dealloc, bool sized, bool aligned) -> void
{
  uint64_t cookie = arrayCookie(t, at, sized);
  // (an over-aligned element's block: given back as it was allocated, by the global operator delete[] taking its
  // alignment or _aligned_free; the class's own takes it when aligned)
  uint64_t overAligned = heapOverAligned(t, at) ? alignOf(t, at) : 0;
  std::vector<std::string> alignment;
  if (dealloc && aligned)
    alignment.push_back("i64 " + std::to_string(alignOf(t, at)));
  if (!cookie && !dealloc && !programAllocationFunctions())
  {
    emitCall("", overAligned ? alignedFreeCall(p) : "void @free(ptr " + p + ")", false); // free(null) and _aligned_free(null) do nothing
    return;
  }
  if (!cookie)
  {
    // The class's own operator delete[], not called for a null pointer (as clang has it).
    std::string isNull = newTemp(), callL = newLabel("delete.array"), endL = newLabel("delete.end");
    append(fn, "  ", isNull, " = icmp eq ptr ", p, ", null\n");
    append(fn, "  br i1 ", isNull, ", label %", endL, ", label %", callL, "\n");
    blockTerminated = true;
    startBlock(callL);
    emitCall("", dealloc ? deallocationCall(dealloc, "", t, p, alignment, at) : globalFreeCall(p, "", true, at, overAligned), false);
    emitBranch(endL);
    startBlock(endL);
    return;
  }
  std::string isNull = newTemp(), arrayL = newLabel("delete.array"), endL = newLabel("delete.end");
  append(fn, "  ", isNull, " = icmp eq ptr ", p, ", null\n");
  append(fn, "  br i1 ", isNull, ", label %", endL, ", label %", arrayL, "\n");
  blockTerminated = true;
  startBlock(arrayL);
  std::string countAddr = newTemp(), count = newTemp();
  append(fn, "  ", countAddr, " = getelementptr inbounds i8, ptr ", p, ", i64 -8\n");
  append(fn, "  ", count, " = load i64, ptr ", countAddr, "\n");
  forEachElement(p, t, "0", count, true, at, [&](const std::string& element) { destroy(element, t, at); });
  std::string block = newTemp();
  append(fn, "  ", block, " = getelementptr inbounds i8, ptr ", p, ", i64 -", decimal(cookie), "\n");
  if (dealloc)
  {
    std::string size;
    if (sized)
    {
      // The size operator new[] was asked for: the elements' and the cookie's.
      std::string bytes = newTemp();
      size = newTemp();
      append(fn, "  ", bytes, " = mul i64 ", count, ", ", decimal(sizeOf(t, at)), "\n");
      append(fn, "  ", size, " = add i64 ", bytes, ", ", decimal(cookie), "\n");
    }
    emitCall("", deallocationCall(dealloc, size, t, block, alignment, at), false);
  }
  else if (programAllocationFunctions())
  {
    // The global operator delete[] with the size operator new[] was asked for.
    std::string bytes = newTemp(), size = newTemp();
    append(fn, "  ", bytes, " = mul i64 ", count, ", ", decimal(sizeOf(t, at)), "\n");
    append(fn, "  ", size, " = add i64 ", bytes, ", ", decimal(cookie), "\n");
    emitCall("", globalFreeCall(block, size, true, at, overAligned), false);
  }
  else
    emitCall("", overAligned ? alignedFreeCall(block) : "void @free(ptr " + block + ")", false);
  emitBranch(endL);
  startBlock(endL);
}

auto codegen::Emitter::unary(UnaryExpr* u) -> Value
{
  if (u->isKeyword)
  {
    if (Kw(u->op) == Kw::not_)
    {
      Value v = convert(rvalue(u->operand), types.boolType(), u, false, ConversionContext::Direct);
      std::string r = newTemp();
      append(fn, "  ", r, " = xor i1 ", v.text, ", true\n");
      return {r, types.boolType()};
    }
    unsupported(u, "this keyword operator");
  }
  P op = P(u->op);
  if (op == P::Amp && u->ty && types.stripRef(u->ty)->kind == TyKind::MemberPointer)
  {
    // `&Style::field`: the field's offset within the class.
    auto* n = static_cast<NameExpr*>(u->operand);
    Decl* d = n->resolved;
    const Ty* mp = types.stripRef(u->ty);
    // (`&Proto::read` in a member of the class template: this instance's class, not the
    // template's own parameters the shared expression was typed with.)
    const Ty* cls = mp->args.empty() ? nullptr : withCurrentArgs(mp->args[0]);
    if (cls && types.isDependent(cls) && n->name.qualified())
    {
      // `&T::luaNewIndex` in LuaBinder<T>: typed with the declaring template's own parameters
      // (LuaPrototypeTemplate<TemplateType, ...>), which this instance does not bind; the
      // qualifier under this instance's arguments names the class.
      const Ty* q = qualifierOf(n);
      q = q ? types.unqualified(types.stripRef(q)) : nullptr;
      if (q && isClass(q) && !types.isDependent(q))
        cls = q;
    }
    if (const Ty* closure = cls ? types.unqualified(types.stripRef(cls)) : nullptr;
        d && d->kind == NodeKind::FunctionDecl && closure && closure->kind == TyKind::Lambda)
    {
      // `&L::operator()` of a lambda's closure type L: its call operator, the function a call of the lambda calls
      // (callClosure), which a call through the pointer gives the closure object first, then the result's place, as any
      // member function's (a closure has no base: the plain model). A generic lambda's call operator is a template, which
      // `&L::operator()` names no one function of: the walk's error.
      if (LambdaExpr* l = lambdaOf(closure); !l || !l->templateParams.empty())
        unsupported(u, "the address of a generic lambda's call operator");
      ClosureInfo info = closureFor(closure, u);
      const Ty* callTy = types.function(closure->inner ? closure->inner : types.voidType(), closure->args, false);
      {
        auto lock = sharedLock();
        sh.closureCalls.emplace(info.functionName, closure);
      }
      if (recordingRequests())
        withoutFailing([&] { recordRequestDeclaration(info.functionName, declarationText(lambdaSignatureOf(callTy, u), info.functionName)); });
      emitCallOperatorOnDemand(closure, callTy, info.functionName);
      return {info.functionName, mp};
    }
    if (d && d->kind == NodeKind::FunctionDecl && cls && isClass(cls))
    {
      // `&Calc::mul`: the function itself; a call through it passes the object first. A virtual
      // function, or one of a base at another place in the object, goes through a thunk that
      // calls the object's override, or moves `this` to that base.
      auto* f = static_cast<FunctionDecl*>(d);
      const Ty* key = canonicalClass(cls, u);
      const Ty* owner = key;
      if (Decl* ownerDecl = global.owningClass(f); ownerDecl && ownerDecl->kind == NodeKind::ClassDecl && classDef(ownerDecl, u) != classDef(key->decl, u))
        if (const Ty* base = baseInstantiation(key, ownerDecl, u))
          owner = base;
      std::vector<std::pair<std::string, uint32_t>> path;
      if (owner != key)
        basePath(key, owner, path, u);
      bool moved = false;
      for (auto& [structName, index] : path)
        moved = moved || index != 0;
      int slot = f->templateParams.empty() ? slotOf(owner, f, u) : -1;
      if (hasBaseAtOffset(key, u))
      {
        // The multiple model: the function as its own class's (a virtual one through that class's
        // thunk reading the object's vtable), `this` moved to that class by the adjustment.
        if (!f->templateParams.empty() && moved)
          unsupported(u, "the address of a member function template of a base at another place in the object");
        std::string function;
        if (slot >= 0)
          function = memberFunctionThunk(owner, owner, {}, f, slot, u);
        else
        {
          TemplateArgs fargs = global.classArgsOf(owner);
          if (!f->templateParams.empty())
            addressedTemplateArgs(f, n, u, fargs);
          function = useFunction(f, fargs, owner, u);
        }
        std::optional<uint64_t> offset = owner == key ? std::optional<uint64_t>(0) : baseOffsetIn(key, owner, u);
        if (!offset)
          unsupported(u, "a pointer to a member function of " + types.toString(owner, &symbols) + " as one of " + types.toString(key, &symbols));
        // (typed as key's: `&T::luaIndex` in LuaBinder<T> was typed with its declaring template's own
        // parameters, whose representation is not known)
        const Ty* typed = types.isDependent(mp) ? types.memberPointer(withCurrentArgs(mp->inner), key) : mp;
        return {memberFunctionValue(function, std::to_string(*offset)), typed};
      }
      if (slot < 0 && !moved)
      {
        // `&Bindable::debugChildren<Binder<T>>`: a member template's instance, its own
        // arguments with its class's.
        TemplateArgs fargs = global.classArgsOf(owner);
        if (!f->templateParams.empty())
          addressedTemplateArgs(f, n, u, fargs);
        return {useFunction(f, fargs, owner, u), mp};
      }
      if (!f->templateParams.empty())
        unsupported(u, "the address of a member function template of a base at another place in the object");
      return {memberFunctionThunk(key, owner, path, f, slot, u), mp};
    }
    if (!d || d->kind != NodeKind::VariableDecl || !cls || !isClass(cls))
      unsupported(u, "a pointer to a member that is neither a field nor a function");
    std::string addr;
    if (!fieldAddress(cls, d, "null", addr, u))
      unsupported(u, "a pointer to a member that is not a field");
    std::string r = newTemp();
    append(fn, "  ", r, " = ptrtoint ptr ", addr, " to ", memberOffsetType(), "\n");
    return {r, mp};
  }
  if (op == P::Amp && u->operand->kind == NodeKind::NameExpr && static_cast<NameExpr*>(u->operand)->resolved &&
      static_cast<NameExpr*>(u->operand)->resolved->kind == NodeKind::FunctionDecl)
  {
    // `&function`: the function itself is the pointer, noexcept as this instance of it is.
    Value function = rvalue(u->operand);
    bool known = function.ty && function.ty->kind == TyKind::Pointer && function.ty->inner && function.ty->inner->kind == TyKind::Function && !types.isDependent(function.ty);
    return {function.text, known ? function.ty : u->ty};
  }
  if (op == P::Amp)
  {
    // `&x` of a class with its own operator& (CComPtr's): the call, as the resolver typed it;
    // the built-in address where the class has none, whose result is a pointer to it. A class only
    // declared has no member: its object's address is the built-in one, as C++ takes an incomplete
    // class's ([expr.unary.op] 6; Unreal's `&SavePackageData->SavePackageContext`).
    const Ty* ot = u->operand->ty ? types.stripRef(u->operand->ty) : nullptr;
    if (ot && isClass(ot))
    {
      const Ty* cls = types.unqualified(ot);
      const Ty* foundIn = nullptr;
      if (!declaredOnly(cls) && findMemberFunction(cls, operatorName(P::Amp), {}, cls, u, &foundIn, true))
        return operatorRvalue(operatorCall(rvalue(u->operand), operatorName(P::Amp), {}, u, true, operatorResult(u)), u);
      const Ty* rt = u->ty ? types.stripRef(u->ty) : nullptr;
      if (!rt || rt->kind != TyKind::Pointer || !rt->inner || types.unqualified(rt->inner) != cls)
        unsupported(u, "a unary operator& that is no member function");
    }
    return {lvalue(u->operand), u->ty};
  }
  if (op == P::Star)
  {
    if (FunctionDecl* chosen = freeDereference(u))
    {
      Expr* operand = u->operand;
      return callChosenOperator(u, chosen, false, Span<Expr*>{&operand, 1});
    }
    Value p = rvalue(u->operand);
    if (isClass(p.ty))
    {
      // No operator* of its own: the class's conversion to a pointer, dereferenced
      // (`*this->undoFiller` through UndoItemFiller's `operator UndoItem*()`).
      const Ty* foundIn = nullptr;
      if (!findMemberFunction(p.ty, operatorName(P::Star), {}, p.ty, u, &foundIn, true))
        if (std::optional<Value> pointer = dereferencedPointer(p, u))
          p = *pointer;
      if (isClass(p.ty))
        return operatorRvalue(operatorCall(p, operatorName(P::Star), {}, u, true, operatorResult(u)), u);
    }
    if (p.ty->kind != TyKind::Pointer)
      unsupported(u, "* on something that is not a pointer");
    return load(p.text, p.ty->inner, u);
  }
  if (op == P::PlusPlus || op == P::MinusMinus)
  {
    const Ty* ot = types.stripRef(u->operand->ty);
    if (ot && types.unqualified(ot)->kind == TyKind::Vector)
      fail(u, std::string(punctuatorSpelling(op)) + " on " + types.toString(types.unqualified(ot), &symbols) +
                  ": a vector is not incremented or decremented (clang refuses it too): add or subtract a vector of ones");
    // `++g`, `g++` with free operators, the ones the checker chose: as an enumeration's, below.
    bool freeOnClass = isClass(ot) && !u->calleeMember && recordedOperator(u);
    if (isClass(ot) && !freeOnClass)
    {
      Value o = rvalue(u->operand);
      std::string opName = operatorName(op);
      if (u->postfix)
      {
        const Ty* foundIn = nullptr;
        std::vector<const Ty*> intArg = {types.intType(32)};
        FunctionDecl* pf = findMemberFunction(o.ty, opName, intArg, conversionObject(o), u, &foundIn, true);
        // No postfix operator++(int): an error, as in C++. (Until 2026-11-05 the prefix one was
        // called, MSVC's extension: `C d = c++;` gave d the incremented value.)
        if (!pf)
          fail(u, types.toString(o.ty, &symbols) + " has no postfix " + opName + " (" + opName + "(int)), which x" +
                      (op == P::PlusPlus ? "++" : "--") + " calls: C++ never takes the prefix one for it");
        std::string thisArg = o.text;
        if (canonicalClass(o.ty, u) != foundIn)
        {
          std::string addr;
          if (baseAddress(o.ty, foundIn, o.text, addr, u))
            thisArg = addr;
        }
        TemplateArgs fnArgs = global.classArgsOf(foundIn);
        std::string fname = useFunction(pf, fnArgs, foundIn);
        Signature s;
        const Ty* ret;
        {
          ArgsScope scope(*this, &fnArgs);
          s = signatureOf(pf);
          ret = declType(pf)->inner;
        }
        std::string argText = "ptr " + thisArg;
        std::string resultAddr = s.hasSret ? operatorResult(u) : std::string();
        const bool inPlace = !resultAddr.empty(); // (`T old = x++;`)
        if (s.hasSret)
        {
          if (!inPlace)
            resultAddr = newObjectSlot(ret, u);
          append(argText, ", ptr ", resultAddr);
        }
        argText += ", i32 0";
        std::string sig = s.returnType + " ";
        bool mayThrow = callMayThrow(pf, fnArgs, false);
        if (s.returnType == "void")
        {
          emitCall("", sig + fname + "(" + argText + ")", mayThrow);
          if (s.hasSret && !inPlace)
            statementTemps.push_back({resultAddr, ret}); // not before: a call that throws built no result to destroy
          return s.hasSret ? operatorRvalue({resultAddr, ret, !inPlace}, u) : Value{"", types.voidType(), false};
        }
        std::string r = newTemp();
        emitCall(r + " = ", sig + fname + "(" + argText + ")", mayThrow);
        return operatorRvalue({r, ret, false}, u);
      }
      return operatorRvalue(operatorCall(o, opName, {}, u, true, operatorResult(u)), u);
    }
    // `++direction`, `direction++` with an operator function declared for the enumeration: the one
    // the checker chose (Walker::enumUnaryOperator), never the built-in increment, which C++ does
    // not even have for an enumeration (language/enum_operand_calls_user_defined_operator).
    if (ot && (ot->kind == TyKind::Enum || freeOnClass))
    {
      FunctionDecl* chosen = verifyDecisions() ? nullptr : recordedOperator(u);
      if (verifyDecisions() && !freeOnClass)
      {
        chosen = freeOperator(op, argumentType(u->operand, u->operand->ty, types), u->postfix ? types.intType(32) : nullptr, u);
        verifyOperatorCall(u, chosen ? OperatorCall::Function : OperatorCall::Builtin, chosen, false);
      }
      if (chosen && u->calleeMember)
      {
        // A kpp enum's own (`Dir& operator++()`, `Dir operator++(i32)`): on the operand's place, a postfix one given 0.
        const Ty* number = types.intType(32);
        const std::string zero = u->postfix ? newObjectSlot(number, u) : "";
        if (u->postfix)
          append(fn, "  store i32 0, ptr ", zero, "\n");
        PlaceName given(*this, zero, number, u->token);
        Expr* operands[2] = {u->operand, &given.name};
        return callChosenOperator(u, chosen, true, Span<Expr*>{operands, u->postfix ? 2u : 1u});
      }
      if (chosen)
      {
        Expr* operand = u->operand;
        if (!u->postfix)
          return callChosenOperator(u, chosen, false, Span<Expr*>{&operand, 1});
        // `operator++(Direction&, int)`: the operand's address, and 0. A class template's hidden friend, as OpenTTD's
        // StrongType::Integer::mixin<TType, TBaseType> has `friend TType operator++(TType& lhs, int)`, under the instance
        // the operands name, as callChosenOperator has the prefix one (until 2026-12-01 under none: an error that the
        // function was emitted without its class's arguments).
        std::vector<const Ty*> argTypes{argumentType(u->operand, u->operand->ty, types), types.intType(32)};
        const Ty* classTy = friendClass(chosen, argTypes, u);
        TemplateArgs fnArgs = classTy ? global.classArgsOf(classTy) : TemplateArgs{};
        // (a template's own arguments, as the operand and the int deduce them: OpenTTD's `zoom++` of `template <typename E,
        // enable_if_t<...> = true> E operator++(E&, int)`, until 2026-12-01 never chosen: language/
        // enum_operand_calls_operator_template)
        if (!chosen->templateParams.empty())
        {
          global.deduceArgs(chosen, argTypes, fnArgs);
          if (fnArgs.pairs.size() < chosen->templateParams.size() + (classTy ? classTy->args.size() : 0))
            unsupported(u, "a call to " + writtenName(chosen) + " whose template arguments could not be deduced");
        }
        const Ty* ft;
        Signature s;
        std::string intType;
        {
          ArgsScope scope(*this, &fnArgs);
          ft = declType(chosen);
          if (!ft || ft->kind != TyKind::Function || ft->args.size() != 2 || ft->args[0]->kind != TyKind::LRef)
            unsupported(u, "a postfix " + std::string(punctuatorSpelling(op)) + " whose operator function " + writtenName(chosen) +
                             " takes no reference to the operand and an int");
          s = signatureOf(chosen);
          intType = llType(ft->args[1], u);
        }
        std::string fname = useFunction(chosen, fnArgs, classTy, u);
        const Ty* ret = ft->inner;
        std::string argText, resultAddr;
        if (s.hasSret)
        {
          resultAddr = newObjectSlot(ret, u);
          argText = "ptr " + resultAddr + ", ";
        }
        append(argText, "ptr ", lvalue(u->operand), ", ", intType, " 0");
        bool mayThrow = callMayThrow(chosen, fnArgs, false);
        if (s.returnType == "void")
        {
          emitCall("", s.returnType + " " + fname + "(" + argText + ")", mayThrow);
          if (s.hasSret)
            statementTemps.push_back({resultAddr, ret}); // (after the call: one that throws built no result)
          return s.hasSret ? operatorRvalue({resultAddr, ret, true}, u) : Value{"", types.voidType(), false};
        }
        std::string r = newTemp();
        emitCall(r + " = ", s.returnType + " " + fname + "(" + argText + ")", mayThrow);
        return operatorRvalue({r, ret, false}, u);
      }
    }
    std::string addr = lvalue(u->operand);
    prefixTarget = addr;
    // A bit-field: its own bits of the storage unit, read and written back as an assignment
    // does them, a prefix one's value read back (wrapped to the field's width).
    const BitfieldInfo* bits = bitfieldNamed(u->operand);
    Value old = bits ? loadBitfield(addr, *bits, ot, u) : load(addr, ot, u);
    // (an explicit type's one is of its own type, design.md 33: `++index`)
    const Ty* one = explicitType(ot) ? explicitType(ot) : types.intType(32);
    Value updated = arithmetic(op == P::PlusPlus ? P::Plus : P::Minus, old, Value{"1", one}, u);
    if (bits)
    {
      storeBitfield(convert(updated, ot, u), addr, *bits, u);
      return u->postfix ? old : loadBitfield(addr, *bits, ot, u);
    }
    store(updated, addr, ot, u);
    return u->postfix ? old : convert(updated, ot, u);
  }
  // A free `Coin operator-(const Coin&)`, a class's friend operator among them, when the class
  // has no member operator: called with the operand as written.
  bool operatorLooked = false, noOperator = false; // (the class's member and free operators, looked up here)
  // The operator function the checker chose (design.md 24); KPP_VERIFY_DECISIONS keeps codegen's
  // own choice below, to compare.
  if (FunctionDecl* chosen = verifyDecisions() ? nullptr : recordedOperator(u))
  {
    Expr* operand = u->operand;
    return callChosenOperator(u, chosen, u->calleeMember, Span<Expr*>{&operand, 1});
  }
  if (const Ty* ct = u->operand->ty && u->operand->ty->isKnown() ? types.unqualified(types.stripRef(u->operand->ty)) : nullptr; ct && isClass(ct))
  {
    const Ty* in = nullptr;
    const Ty* operand = argumentType(u->operand, u->operand->ty, types);
    operatorLooked = true;
    // On the object's const as the checker typed it (`~blankPosition` of a const one captured by
    // reference: `const BaseClass& operator~() const`).
    const Ty* object = constObject(u->operand) ? types.qualified(ct, true, ct->isVolatile) : ct;
    if (FunctionDecl* member = findMemberFunction(ct, operatorName(op), {}, object, u, &in); member && !freeOperatorBeats(member, in, op, operand, nullptr, u))
      verifyOperatorCall(u, OperatorCall::Function, member, true);
    else
    {
      noOperator = true;
      if (FunctionDecl* f = freeOperator(op, operand, nullptr, u))
      {
        verifyOperatorCall(u, OperatorCall::Function, f, false);
        const Ty* classTy = friendClass(f, {operand}, u);
        TemplateArgs fnArgs = classTy ? global.classArgsOf(classTy) : TemplateArgs{};
        if (!f->templateParams.empty())
        {
          global.deduceArgs(f, {operand}, fnArgs);
          if (fnArgs.pairs.size() < f->templateParams.size() + (classTy ? classTy->args.size() : 0))
            unsupported(u, "a call to " + writtenName(f) + " whose template arguments could not be deduced");
        }
        Expr* arg = u->operand;
        return operatorRvalue(callFunction(f, fnArgs, classTy, "", operatorResult(u), Span<Expr*>{&arg, 1}, u), u);
      }
    }
  }
  if (const Ty* et = u->operand->ty && u->operand->ty->isKnown() ? types.unqualified(types.stripRef(u->operand->ty)) : nullptr;
      et && et->kind == TyKind::Enum && verifyDecisions())
  {
    // KPP_VERIFY_DECISIONS: codegen's own choice for an enumeration operand (`!flags`), compared
    // with the checker's (Walker::enumUnaryOperator).
    FunctionDecl* f = freeOperator(op, argumentType(u->operand, u->operand->ty, types), nullptr, u);
    verifyOperatorCall(u, f ? OperatorCall::Function : OperatorCall::Builtin, f, false);
    if (f)
    {
      Expr* operand = u->operand;
      return callChosenOperator(u, f, false, Span<Expr*>{&operand, 1});
    }
  }
  Value v = rvalue(u->operand);
  if (isClass(v.ty))
  {
    const Ty* in = nullptr;
    if (op == P::Bang && (operatorLooked ? noOperator : !findMemberFunction(v.ty, "operator!", {}, v.ty, u, &in)))
    {
      // No operator!: the class's conversion to bool, negated.
      verifyOperatorCall(u, OperatorCall::Builtin);
      Value b = convert(v, types.boolType(), u, false, ConversionContext::Direct);
      std::string r = newTemp();
      append(fn, "  ", r, " = xor i1 ", b.text, ", true\n");
      return {r, types.boolType()};
    }
    // No operator function: the built-in operator on the class's conversion to a scalar
    // (`-limit` with a Const<double>), as the resolver typed it.
    const Ty* scalar = nullptr;
    if (operatorLooked ? noOperator : !findMemberFunction(v.ty, operatorName(op), {}, v.ty, u, &in))
    {
      scalar = global.scalarConversionOf(v.ty);
      // (a class converting to several scalar types: the best built-in candidate's, as the resolver typed it)
      if (!scalar && (op == P::Minus || op == P::Plus || op == P::Tilde))
        global.builtinOperands(uint32_t(op), conversionObject(v), nullptr, &scalar, nullptr);
    }
    if (!scalar)
      return operatorRvalue(operatorCall(withCheckedConst(v, u->operand), operatorName(op), {}, u, true, operatorResult(u)), u);
    verifyOperatorCall(u, OperatorCall::Builtin);
    v = convert(v, scalar, u, false, ConversionContext::Copy);
  }
  // An explicit type's -, + and ~ (design.md 33): computed as its underlying type, wrapped to it, typed the explicit type.
  if (const Ty* strong = explicitType(v.ty); strong && (op == P::Minus || op == P::Plus || op == P::Tilde) && enumUnderlying(strong)->kind != TyKind::Bool)
  {
    const Ty* under = enumUnderlying(strong);
    Value number = convert(v, under, u, true);
    if (op == P::Minus)
      number = arithmetic(P::Minus, Value{"0", under}, number, u);
    else if (op == P::Tilde)
      number = arithmetic(P::Caret, number, Value{"-1", types.intType(32)}, u);
    return convert(convert(number, under, u, true), strong, u, true);
  }
  switch (op)
  {
    case P::Bang:
    {
      Value b = convert(v, types.boolType(), u, false, ConversionContext::Direct);
      std::string r = newTemp();
      append(fn, "  ", r, " = xor i1 ", b.text, ", true\n");
      return {r, types.boolType()};
    }
    case P::Minus:
    {
      Value c = convert(v, u->ty, u);
      std::string r = newTemp();
      if (const Ty* ct = types.unqualified(c.ty); ct->kind == TyKind::Vector)
      {
        // An SSE vector's, lane by lane as clang's: a float vector's fneg; an integer vector's is not built.
        if (!ct->inner || ct->inner->kind != TyKind::Float)
          integerVectorNotBuilt("-", ct, nullptr, u);
        append(fn, "  ", r, " = fneg ", llType(ct, u), " ", c.text, "\n");
        return {r, ct};
      }
      if (c.ty->kind == TyKind::Float)
        append(fn, "  ", r, " = fneg ", llType(c.ty, u), " ", c.text, "\n");
      else if (!c.ty->isUnsigned && c.ty->kind != TyKind::Bool && checksOverflow(u))
      {
        // (--sanitize overflow: -INT_MIN overflows)
        std::string t = llType(c.ty, u), intrinsic = "@llvm.ssub.with.overflow." + t, pair = newTemp(), over = newTemp();
        if (declaredNames.claim(intrinsic))
          append(decls, "declare {", t, ", i1} ", intrinsic, "(", t, ", ", t, ")\n");
        append(fn, "  ", pair, " = call {", t, ", i1} ", intrinsic, "(", t, " 0, ", t, " ", c.text, ")\n");
        append(fn, "  ", r, " = extractvalue {", t, ", i1} ", pair, ", 0\n");
        append(fn, "  ", over, " = extractvalue {", t, ", i1} ", pair, ", 1\n");
        undefinedCheck(over, "signed overflow in int" + std::to_string(sizeOf(c.ty, u) * 8) + " (negation)", u);
      }
      else
        append(fn, "  ", r, " = sub ", llType(c.ty, u), " 0, ", c.text, "\n");
      return {r, c.ty};
    }
    case P::Plus: return convert(v, u->ty, u);
    case P::Tilde:
    {
      Value c = convert(v, u->ty, u);
      std::string r = newTemp();
      if (const Ty* ct = types.unqualified(c.ty); ct->kind == TyKind::Vector)
      {
        // An SSE integer vector's, its bits (clang's in any lane width); a float vector has none, as in clang.
        if (!ct->inner || ct->inner->kind == TyKind::Float)
          fail(u, "~ on " + types.toString(ct, &symbols) + " is not built: a float vector has + - * / only (clang refuses the others too)");
        std::string ones = "<";
        for (uint32_t i = 0; i < ct->count; ++i)
          append(ones, (i ? ", " : ""), llType(ct->inner, u), " -1");
        append(fn, "  ", r, " = xor ", llType(ct, u), " ", c.text, ", ", ones, ">\n");
        return {r, ct};
      }
      append(fn, "  ", r, " = xor ", llType(c.ty, u), " ", c.text, ", -1\n");
      return {r, c.ty};
    }
    default:
      unsupported(u, "this unary operator");
  }
}

auto codegen::Emitter::userLogicalOperator(BinaryExpr* b, P op) -> bool
{
  const Ty* lt = b->lhs->ty ? types.stripRef(b->lhs->ty) : nullptr;
  const Ty* rt = b->rhs->ty ? types.stripRef(b->rhs->ty) : nullptr;
  if (!lt || !rt || !lt->isKnown() || !rt->isKnown() || (!isClass(lt) && !isClass(rt)))
    return false;
  Expr* rhsExpr = b->rhs;
  Span<Expr*> one{&rhsExpr, 1};
  const Ty* foundIn = nullptr;
  if (isClass(lt) && findMemberFunction(types.unqualified(lt), operatorName(op), argTypesOf(one), types.unqualified(lt), b, &foundIn, true))
    return true;
  return freeOperator(op, argumentType(b->lhs, b->lhs->ty, types), argumentType(b->rhs, b->rhs->ty, types), b) != nullptr;
}

auto codegen::Emitter::userEnumLogicalOperator(BinaryExpr* b, P op) -> bool
{
  const Ty* lt = b->lhs->ty ? types.stripRef(b->lhs->ty) : nullptr;
  const Ty* rt = b->rhs->ty ? types.stripRef(b->rhs->ty) : nullptr;
  if (!lt || !rt || !lt->isKnown() || !rt->isKnown() || isClass(lt) || isClass(rt) || (lt->kind != TyKind::Enum && rt->kind != TyKind::Enum))
    return false;
  return global.enumOperator(uint32_t(op), argumentType(b->lhs, b->lhs->ty, types), argumentType(b->rhs, b->rhs->ty, types), currentFunction,
                             usingsAround(currentFunction) ? b->token : UINT32_MAX) != nullptr;
}

auto codegen::Emitter::callChosenOperator(Expr* e, FunctionDecl* f, bool member, Span<Expr*> operands) -> Value
{
  if (member)
  {
    // A kpp enum's own operator (design.md 8.4), called as its methods are (callMember): one that is not const on the
    // operand's place (`a += b` changes a), a const one on a copy of its value.
    if (const Ty* et = operands[0]->ty ? types.unqualified(types.stripRef(operands[0]->ty)) : nullptr; et && et->kind == TyKind::Enum)
    {
      std::string thisArg;
      if (!(f->flags & DF_Const))
        thisArg = lvalue(operands[0]);
      else
      {
        Value o = rvalue(operands[0]);
        thisArg = "%v" + std::to_string(temp++);
        append(allocas, "  ", thisArg, " = alloca ", llType(et, e), "\n");
        append(fn, "  store ", llType(et, e), " ", o.text, ", ptr ", thisArg, "\n");
      }
      const Ty* objectTy = enumInstance(et);
      return operatorRvalue(callFunction(f, global.classArgsOf(objectTy), objectTy, thisArg, operatorResult(e),
                                     Span<Expr*>{operands.begin() + 1, uint32_t(operands.size() - 1)}, e),
                        e);
    }
    Value object = withCheckedConst(rvalue(operands[0]), operands[0]);
    const Ty* foundIn = isClass(object.ty) ? declaringClass(object.ty, f, e) : nullptr;
    if (!foundIn)
      unsupported(e, "a call of the operator " + writtenName(f) + " the checker chose, on an object of a class that does not declare it");
    return operatorRvalue(memberCall(object, f, foundIn, Span<Expr*>{operands.begin() + 1, uint32_t(operands.size() - 1)}, e, operatorResult(e)), e);
  }
  std::vector<const Ty*> argTypes;
  for (Expr* o : operands)
    argTypes.push_back(argumentType(o, o->ty, types));
  const Ty* classTy = friendClass(f, argTypes, e);
  TemplateArgs fnArgs = classTy ? global.classArgsOf(classTy) : TemplateArgs{};
  if (!f->templateParams.empty())
  {
    global.deduceArgs(f, argTypes, fnArgs);
    if (fnArgs.pairs.size() < f->templateParams.size() + (operands.size() == 1 && classTy ? classTy->args.size() : 0)) // (as unary() and binary() had it)
      unsupported(e, "a call to " + writtenName(f) + " whose template arguments could not be deduced");
  }
  return operatorRvalue(callFunction(f, fnArgs, classTy, "", operatorResult(e), operands, e), e);
}

codegen::Emitter::PlaceName::PlaceName(Emitter& emitter, const std::string& at, const Ty* t, uint32_t token) : e(emitter)
{
  variable.kind = NodeKind::VariableDecl;
  variable.token = token;
  name.kind = NodeKind::NameExpr;
  name.token = token;
  name.resolved = &variable;
  name.ty = t;
  e.locals[&variable] = {at, t, false};
}

codegen::Emitter::PlaceName::~PlaceName() { e.locals.erase(&variable); }

codegen::Emitter::EvaluatedOperand::EvaluatedOperand(Emitter& e, Expr* rhs, Node* at, bool readValue)
  : place(e, placeOf(e, rhs, at, readValue), rhs->ty ? e.types.stripRef(rhs->ty) : nullptr, rhs->token)
{
  // An lvalue stands as a variable at its place; a temporary of a class, or an xvalue, as
  // `static_cast<T&&>` of one (still an rvalue, for operator=(T&&)); a scalar prvalue as the
  // value stored, cast back to a prvalue.
  const Ty* rty = place.name.ty;
  rvalueCast.kind = NodeKind::NamedCastExpr;
  rvalueCast.token = rhs->token;
  rvalueCast.castKind = Kw::static_cast_;
  rvalueCast.operand = &place.name;
  rvalueCast.ty = e.isClass(rty) || e.isLambda(rty) ? e.types.rref(rty) : rty; // (a closure too: `fn = [q = move(p)]() {...}`)
  standIn = isLvalueExpression(rhs) || (rhs->ty && rhs->ty->kind == TyKind::LRef) ? static_cast<Expr*>(&place.name) : &rvalueCast; // (`sourceRef()` returning T&)
}

auto codegen::Emitter::EvaluatedOperand::placeOf(Emitter& e, Expr* rhs, Node* at, bool readValue) -> std::string
{
  const Ty* rty = rhs->ty ? e.types.stripRef(rhs->ty) : nullptr;
  if (!rty || !rty->isKnown())
    e.unsupported(at, "an assignment whose right operand, evaluated first (C++17), has no known type");
  if ((isLvalueExpression(rhs) || (rhs->ty && rhs->ty->kind == TyKind::LRef) || isXvalue(rhs)) && !(readValue && !e.isClass(rty) && !e.isLambda(rty)))
    return e.lvalue(rhs);
  if (e.isClass(rty) || e.isLambda(rty))
    return e.rvalue(rhs).text; // (a temporary, destroyed with the statement's)
  std::string slot = e.newObjectSlot(rty, at);
  e.store(e.rvalue(rhs), slot, rty, at);
  return slot;
}

auto codegen::Emitter::alternativeNamed(Expr* e) -> IndexExpr*
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  const Ty* base = e && e->kind == NodeKind::IndexExpr ? static_cast<IndexExpr*>(e)->base->ty : nullptr;
  return base && typedUnionOf(types.stripRef(base), e) ? static_cast<IndexExpr*>(e) : nullptr;
}

auto codegen::Emitter::assignedObject(const Ty* t, BinaryExpr* b) -> AssignedObject
{
  const Ty* from = b->rhs->ty && b->rhs->ty->isKnown() ? types.stripRef(b->rhs->ty) : nullptr;
  if (from && !isClass(from) && findConstructor(t, {argumentType(b->rhs, b->rhs->ty, types)}, b))
    return {convertedTemporary(t, b->rhs, b)}; // `flag = InvertColors::True`: the converting constructor makes a temporary to assign from.
  const bool otherClass = from && isClass(from) && classKey(from) != classKey(t) && !isOrDerivesFrom(from, t, b);
  if (otherClass && !typedUnionOf(t, b))
  {
    // `view = string`: the parameter of the implicit operator= is bound to what StringView's converting constructor makes, to
    // what string's conversion function gives, or to the object that function refers to, which is copied where it is.
    const Ty* reference = nullptr;
    if (global.assignedFrom(canonicalClass(t, b), argumentType(b->rhs, withCurrentArgs(b->rhs->ty), types), reference).by == GlobalScope::ObjectFrom::By::Ambiguous)
      fail(b, "the assignment of " + types.toString(from, &symbols) + " to " + types.toString(t, &symbols) +
                " is ambiguous: the implicit copy and move assignment take it by two conversions");
    if (std::optional<std::string> bound = boundByConversion(reference, b->rhs, false, b))
      return {*bound, reference->kind == TyKind::RRef ? Given::Ending : Given::ConstLvalue};
  }
  if (otherClass && (conversionOperator(from, t, b) || findConstructor(t, {argumentType(b->rhs, b->rhs->ty, types)}, b) ||
                     global.converts(argumentType(b->rhs, b->rhs->ty, types), t)))
    return {convertedTemporary(t, b->rhs, b)}; // (a typed union from an alternative's value)
  // A temporary of the class, destroyed at the statement's end.
  auto temporary = [&](auto make) -> AssignedObject
  {
    std::string made = newObjectSlot(t, b);
    make(made);
    if (needsDestruction(t, b))
      statementTemps.push_back({made, t});
    return {made};
  };
  // `*this = {}`, `this->data = {a, b}`, `mode = {Mode::MinLinear, Mode::MagLinear}`: list-initialised as `T tmp = {...};` would be
  // (an InitializerList constructor first).
  if (b->rhs->kind == NodeKind::BraceInitExpr)
    return temporary([&](const std::string& made) { initializeFrom(made, t, b->rhs, b); });
  Value r = rvalue(b->rhs);
  // A vector the checker could not type (an SSE operation clang's intrin.h has as a macro, _mm_shuffle_ps) assigned to a class that
  // wraps it: made of it by the class's constructor (constructFromVector).
  if (r.ty && r.ty->kind == TyKind::Vector)
    return temporary([&](const std::string& made) { constructFromVector(made, t, r, true, b); });
  if (!isClass(r.ty))
    unsupported(b, "assigning a non-class to a class");
  std::string address = r.text;
  if (classKey(r.ty) != classKey(t) && !baseAddress(r.ty, t, r.text, address, b))
    unsupported(b, "assigning an unrelated class");
  return {address, r.isTemporary || movable(b->rhs) ? Given::Ending : givenBy(b->rhs)};
}

auto codegen::Emitter::binary(BinaryExpr* b) -> Value
{
  if (b->isKeyword)
  {
    Kw k = Kw(b->op);
    if (k == Kw::and_ || k == Kw::or_)
      return logical(k == Kw::and_, b->lhs, b->rhs, b);
    unsupported(b, "this keyword operator");
  }
  P op = P(b->op);
  // A class's own operator&& or operator|| is called like any overloaded operator (below), both
  // operands evaluated (C++ [over.match.oper]): NamedBool's `guiCheck || GuiCheck::fromBool(x)`.
  // The built-in, short-circuit one is for operands no such function takes.
  FunctionDecl* chosen = verifyDecisions() ? nullptr : recordedOperator(b); // (design.md 24; below)
  if ((op == P::AndAnd || op == P::OrOr) && !chosen && !userLogicalOperator(b, op) && !userEnumLogicalOperator(b, op))
  {
    verifyOperatorCall(b, OperatorCall::Builtin);
    return logical(op == P::AndAnd, b->lhs, b->rhs, b);
  }
  if (builtinComma(b))
  {
    rvalue(b->lhs);
    return rvalue(b->rhs);
  }
  // (a class's operator->*, `object->*k` with object no pointer: called below as any operator)
  if ((op == P::DotStar || op == P::ArrowStar) && !(op == P::ArrowStar && b->lhs->ty && isClass(types.stripRef(b->lhs->ty))))
  {
    std::string addr = memberPointerAddress(b);
    const Ty* mt = b->ty ? types.stripRef(b->ty) : nullptr;
    if (!mt || !mt->isKnown())
      unsupported(b, "a member pointer of unknown type");
    return load(addr, mt, b);
  }
  const Ty* lt = types.stripRef(b->lhs->ty);
  const Ty* rt = b->rhs && b->rhs->ty ? types.stripRef(b->rhs->ty) : nullptr;
  // C++17 evaluates an assignment's right operand, simple or compound, built-in or a class's
  // operator, before its left ([expr.ass] 1, [over.match.oper] 2; design.md, "Evaluation
  // order"). The scalar assignment below does; a class's operator takes its operands as a call
  // does, the object first, so where the order can show (the right operand may write, the left
  // one is no fixed place) the right one is evaluated first and stands for itself in the
  // assignment, as the place it designates.
  // The left operand writing what the right one reads (`a.slot() = a.id;`, slot() changing id) shows the order as well: the
  // right one's value is read first where the parameter it initializes reads it ([expr.call] 8). A parameter that is made of the
  // right operand (`cells[next()] = text;` with an `operator=(Text)`) is made there too, by the constructor or the conversion
  // that makes it.
  const bool orderShows = isAssignment(op) && (isClass(lt) || isClass(rt) || (op != P::Assign && lt && lt->kind == TyKind::Enum)) && b->rhs &&
                          b->rhs != evaluatedFirst && !fixedPlace(b->lhs);
  if (orderShows && !(op == P::Assign && (typedUnionOf(lt, b) || alternativeNamed(b->lhs))))
    if (const Ty* parameter = madeParameter(b))
    {
      std::string text = argumentText(parameter, b->rhs, b);
      Restore<const Expr*> restore(evaluatedFirst);
      Restore restoreMade(madeArgument);
      evaluatedFirst = b->rhs;
      madeArgument = {b->rhs, std::move(text)};
      return binary(b);
    }
  if (orderShows && b->rhs->kind != NodeKind::BraceInitExpr && (mayWrite(b->rhs) || mayWrite(b->lhs)))
  {
    EvaluatedOperand evaluated(*this, b->rhs, b, mayWrite(b->lhs) && !bindsRightOperand(b, chosen));
    Restore<const Expr*> restore(evaluatedFirst);
    evaluatedFirst = evaluated.standIn;
    BinaryExpr assignment = *b;
    assignment.rhs = evaluated.standIn;
    // (what asks for b's result: the object it initializes, where a reference its operator function returns refers to)
    Restore restoreOperator(inPlaceOperator);
    if (inPlaceOperator == b)
      inPlaceOperator = &assignment;
    const bool watched = operatorWatch && operatorWatch->step == b;
    if (watched)
      operatorWatch->step = &assignment;
    Value assigned = binary(&assignment);
    if (watched)
      operatorWatch->step = b;
    if (assignedAt == &assignment)
      assignedAt = b;
    return assigned;
  }
  if (IndexExpr* named = op == P::Assign ? alternativeNamed(b->lhs) : nullptr)
    return assignAlternative(b, named); // `p[Integer] = 5`: the tag and the value
  if ((op == P::EqEq || op == P::NotEq) &&
      ((typedUnionOf(lt, b) && rt && rt->kind == TyKind::Enum) || (typedUnionOf(rt, b) && lt && lt->kind == TyKind::Enum)))
    return compareTag(b, op == P::NotEq);
  if (op == P::Assign && rt && rt->isKnown() && !types.isDependent(rt))
    if (ClassDecl* u = typedUnionOf(lt, b); u && !(isClass(rt) && canonicalClass(rt, b) == canonicalClass(lt, b)) && !convertsToUnion(u, lt, b))
    {
      // `s = Attacking{7};`: as `s[Attacking] = ...`, the alternative of the value's type (design.md 8.5).
      std::string obj = lvalue(b->lhs);
      setAlternative(u, lt, obj, alternativeForValue(u, lt, rt, b), b->rhs, nullptr, b);
      return {obj, lt, false};
    }
  // The operator function the checker chose (design.md 24): a class's member or free operator, an
  // enumeration's own. KPP_VERIFY_DECISIONS keeps codegen's own choice below, to compare.
  if (chosen)
  {
    Expr* operands[2] = {b->lhs, b->rhs};
    return callChosenOperator(b, chosen, b->calleeMember, Span<Expr*>{operands, 2});
  }
  // `O1 == P0` through `operator==(Plain, Other)`, its operands reversed, `a != b` as `!(a == b)`, `P0 < O1` as `(P0 <=> O1)
  // < 0` and `O1 <=> P0` as `0 <=> (P0 <=> O1)`, of operands of no class, an enumeration among them: the operator the checker
  // chose (Walker::enumComparison), given the operands in the order it takes them (until 2026-12-13 the built-in operator).
  if ((op == P::EqEq || op == P::NotEq || op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq || op == P::Spaceship) &&
      b->call == OperatorCall::Rewritten && b->callee && !isClass(lt) && !isClass(rt))
  {
    Expr* operands[2] = {b->rewrittenReversed ? b->rhs : b->lhs, b->rewrittenReversed ? b->lhs : b->rhs};
    Restore restoreWatch(operatorWatch);
    operatorWatch = nullptr; // (b is not what that function returns: `!(a == b)`)
    Value result = callChosenOperator(b, b->callee, b->calleeMember, Span<Expr*>{operands, 2});
    switch (op)
    {
      case P::EqEq:
        return result;
      case P::NotEq:
      {
        std::string r = newTemp();
        append(fn, "  ", r, " = xor i1 ", convert(result, types.boolType(), b, false, ConversionContext::Direct).text, ", true\n");
        return Value{r, types.boolType()};
      }
      case P::Spaceship:
        return threeWayResultTurned(result, b); // (`0 <=> (P0 <=> O1)`)
      default:
      {
        P cmp = !b->rewrittenReversed ? op : op == P::Less ? P::Greater : op == P::Greater ? P::Less : op == P::LessEq ? P::GreaterEq : P::LessEq;
        return threeWayResultHolds(cmp, result, b);
      }
    }
  }
  // `a | b` on an enum with its own `Flags operator|(Flags, Flags)`: the user's function, as the
  // resolver typed it (a scoped enum has no built-in one).
  if (op != P::Assign && !isClass(lt) && !isClass(rt) && ((lt && lt->kind == TyKind::Enum) || (rt && rt->kind == TyKind::Enum)) &&
      lt && lt->isKnown() && rt && rt->isKnown())
    if (FunctionDecl* f = global.enumOperator(uint32_t(op), argumentType(b->lhs, b->lhs->ty, types), argumentType(b->rhs, b->rhs->ty, types),
                                              currentFunction, usingsAround(currentFunction) ? b->token : UINT32_MAX))
    {
      verifyOperatorCall(b, OperatorCall::Function, f, false);
      Expr* args[2] = {b->lhs, b->rhs};
      return callChosenOperator(b, f, false, Span<Expr*>{args, 2}); // (a template's under the arguments the operands deduce)
    }
  // `a == b`, `a < b` of two typed unions of one type with no operator of their own: as
  // std::variant's, by the alternative held, then its values (design.md 8.5).
  if (ClassDecl* u = lt && rt ? typedUnionOf(lt, b) : nullptr;
      u && typedUnionOf(rt, b) && canonicalClass(lt, b) == canonicalClass(rt, b) &&
      (op == P::EqEq || op == P::NotEq || op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq || op == P::Spaceship))
  {
    Expr* rhsExpr = b->rhs;
    Span<Expr*> one{&rhsExpr, 1};
    auto own = [&](P which) {
      const Ty* foundIn = nullptr;
      return findMemberFunction(types.unqualified(lt), operatorName(which), argTypesOf(one), types.unqualified(lt), b, &foundIn, true) ||
             freeOperator(which, argumentType(b->lhs, b->lhs->ty, types), argumentType(b->rhs, b->rhs->ty, types), b);
    };
    bool equality = op == P::EqEq || op == P::NotEq;
    if (!own(op) && !(equality ? own(P::EqEq) : own(P::Spaceship)))
    {
      Value l = rvalue(b->lhs), r = rvalue(b->rhs);
      if (equality)
      {
        Value eq = typedUnionEqual(u, l.text, r.text, lt, b);
        if (op == P::EqEq)
          return eq;
        std::string ne = newTemp();
        append(fn, "  ", ne, " = xor i1 ", eq.text, ", true\n");
        return {ne, types.boolType(), false};
      }
      Value order = typedUnionOrder(u, l.text, r.text, lt, b);
      if (op == P::Spaceship)
        return orderingObject(order, b);
      const char* predicate = op == P::Less ? "slt" : op == P::Greater ? "sgt" : op == P::LessEq ? "sle" : "sge";
      std::string res = newTemp();
      append(fn, "  ", res, " = icmp ", predicate, " i8 ", order.text, ", 0\n");
      return {res, types.boolType(), false};
    }
  }
  // `area += limit` with a Const<float> and no function for it: the scalar assignment below, on
  // the right operand's conversion to a scalar; `recipeCopied = setupForCrafting(...)`, an
  // ActionResult converting to bool and to its Enum: the conversion to the left side's type.
  // An operand as the choice of a conversion function has it: an object an lvalue or an rvalue.
  auto object = [&](Expr* operand) {
    const Ty* a = argumentType(operand, operand->ty, types);
    return a && !a->isReference() && isClass(a) ? types.rref(a) : a;
  };
  // (What the right operand's object converts to, null where there is no such assignment. To an enumeration C++'s one built-in
  // candidate, `E& operator=(E&, E)` ([over.built]), takes the class's conversion to E itself, an `operator T()` template's too:
  // OpenTTD's `this->mode = this->window_number;`, WindowNumber's operator int32_t beside it.)
  auto assignedAs = [&]() -> const Ty*
  {
    if (!isAssignment(op) || !lt || !lt->isKnown() || isClass(lt) || !isClass(rt))
      return nullptr;
    if (const Ty* only = global.scalarConversionOf(rt))
      return op == P::Assign && types.unqualified(lt)->kind == TyKind::Enum ? lt : only;
    if (op == P::Assign)
      return conversionOperator(object(b->rhs), lt, b, nullptr, false, nullptr, ConversionContext::Copy) ? lt : nullptr;
    const Ty* taken = nullptr; // (several: the best built-in `L& operator+=(L&, R)`'s R)
    return global.builtinOperands(uint32_t(op), lt, object(b->rhs), nullptr, &taken) ? taken : nullptr;
  };
  const Ty* assigned = assignedAs();
  if (assigned && freeOperator(op, argumentType(b->lhs, b->lhs->ty, types), argumentType(b->rhs, b->rhs->ty, types), b))
    assigned = nullptr;
  if ((isClass(lt) || isClass(rt)) && !assigned)
  {
    std::string name = operatorName(op);
    Expr* rhsExpr = b->rhs;
    Span<Expr*> one{&rhsExpr, 1};
    const Ty* foundIn = nullptr;
    // `a = move(b)` of a class declaring no operator=: its implicit one (memberwise, below), not
    // a base's, which it hides. Also where the checker chose it beside the class's own (`a = {b}` with an `operator=(V)`).
    bool implicitAssignment = op == P::Assign && isClass(lt) &&
                              (!declaresAssignment(types.unqualified(lt), b) || (choicesRecorded && !verifyDecisions() && b->call == OperatorCall::Builtin));
    FunctionDecl* member = isClass(lt) && !implicitAssignment ? findMemberFunction(types.unqualified(lt), name, argTypesOf(one), types.unqualified(lt), b, &foundIn, true) : nullptr;
    // An operator= found in a base, with the class's own operator= taking none of these operands
    // (Optional's `operator=(const T&)` beside its implicit copy assignment): the class's implicit
    // one, which hides the base's (C++ [class.copy.assign]), unless a using-declaration brought it.
    if (member && op == P::Assign && foundIn && canonicalClass(foundIn, b) != canonicalClass(types.unqualified(lt), b) &&
        !declaresAssignment(types.unqualified(lt), b, true))
    {
      member = nullptr;
      implicitAssignment = true;
    }
    // An operator= that is no copy or move assignment, which needs a conversion for the right operand, against the class's
    // implicit copy or move assignment, an exact match: the implicit one, as the checker chooses (Impl::implicitAssignmentBeats;
    // SmallProgressValue's `c = a.progress` went through its `operator=(f32)` and `implicit operator f32()`).
    if (const std::vector<const Ty*> given = member && op == P::Assign ? argTypesOf(one) : std::vector<const Ty*>{};
        given.size() == 1 && given[0] && given[0]->isKnown() &&
        global.implicitAssignmentBeats(member, global.classArgsOf(foundIn), types.unqualified(lt), given[0]))
    {
      member = nullptr;
      implicitAssignment = true;
    }
    // `one < 1.5` that the checker rewrote as `(one <=> 1.5) < 0`, `w != x` as `!(w == x)`, `a <=> b` as `0 <=> (b <=> a)`,
    // each a better match than the class's own operator (Walker::rewrittenBeats): neither the member nor a free operator of
    // its own.
    bool rewrittenRelation = b->call == OperatorCall::Rewritten && (op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq ||
                                                                    op == P::EqEq || op == P::NotEq || op == P::Spaceship);
    if (rewrittenRelation)
      member = nullptr;
    // (a braced right side as the list a call is given: `matrix *= {1, 0, 0}`, until 2026-12-23 "Matrix has no operator*="
    // where the operator is a free one)
    const bool listGiven = isAssignment(op) && op != P::Assign && b->rhs && b->rhs->kind == NodeKind::BraceInitExpr;
    const Ty* leftGiven = b->lhs->ty && b->lhs->ty->isKnown() ? argumentType(b->lhs, b->lhs->ty, types) : nullptr;
    const Ty* rightGiven = listGiven ? argTypesOf(one)[0] : b->rhs && b->rhs->ty && b->rhs->ty->isKnown() ? argumentType(b->rhs, b->rhs->ty, types) : nullptr;
    // A free operator taking the operands strictly better than the member is called: C++ ranks
    // them together, as the checker does (classes/operator_member_and_free_ranked_together).
    if (member && op != P::Assign && leftGiven && rightGiven && freeOperatorBeats(member, foundIn, op, leftGiven, rightGiven, b))
      member = nullptr;
    if (member)
    {
      verifyOperatorCall(b, OperatorCall::Function, member, true);
      return operatorRvalue(operatorCall(rvalue(b->lhs), name, one, b, true, operatorResult(b)), b);
    }
    // A free `operator+(const char*, const String&)` and the like, templates among them
    // (`template<class B, class E> bool operator!=(const Opt<B, E>&, const Opt<B, E>&)`).
    if (!rewrittenRelation && leftGiven && rightGiven)
      if (FunctionDecl* f = freeOperator(op, leftGiven, rightGiven, b))
      {
        verifyOperatorCall(b, OperatorCall::Function, f, false);
        const Ty* classTy = friendClass(f, {leftGiven, rightGiven}, b);
        TemplateArgs fnArgs = classTy ? global.classArgsOf(classTy) : TemplateArgs{};
        if (!f->templateParams.empty())
        {
          global.deduceArgs(f, {leftGiven, rightGiven}, fnArgs);
          if (fnArgs.pairs.size() < f->templateParams.size())
            unsupported(b, "a call to " + writtenName(f) + " whose template arguments could not be deduced");
        }
        Expr* args[2] = {b->lhs, b->rhs};
        return operatorRvalue(callFunction(f, fnArgs, classTy, "", operatorResult(b), Span<Expr*>{args, 2}, b), b);
      }
    if (std::optional<Value> rewritten = rewrittenComparison(b, op, lt, rt))
      return *rewritten;
    // No operator function: C++'s built-in operator on the operands' conversions to a scalar
    // (`area < smallBlueprintAreaSize` with a Const<float>), as the resolver typed it.
    if (!isAssignment(op))
    {
      const Ty* lc = isClass(lt) ? global.scalarConversionOf(lt) : types.decay(lt); // (`list + object`: the array's pointer)
      const Ty* rc = isClass(rt) ? global.scalarConversionOf(rt) : types.decay(rt);
      // A class converting to several scalar types (`q + 0.25` of `operator int() &` and `operator
      // double() const`): the types the best built-in candidate takes, as the resolver typed it
      // (until 2026-11-08 "Q has no operator+").
      if ((!lc || !rc) && b->lhs->ty && b->rhs->ty && b->lhs->ty->isKnown() && b->rhs->ty->isKnown())
        if (!global.builtinOperands(uint32_t(op), object(b->lhs), object(b->rhs), &lc, &rc))
          lc = rc = nullptr;
      if (lc && rc && lc->isKnown() && rc->isKnown())
      {
        verifyOperatorCall(b, OperatorCall::Builtin);
        Value l = convert(rvalue(b->lhs), lc, b, false, ConversionContext::Copy);
        Value r = convert(rvalue(b->rhs), rc, b, false, ConversionContext::Copy);
        switch (op)
        {
          case P::EqEq: case P::NotEq: case P::Less: case P::LessEq: case P::Greater: case P::GreaterEq:
            return compare(op, l, r, b);
          case P::Spaceship:
            return orderingObject(orderOfScalars(l, r, b), b);
          default:
            return arithmetic(op, l, r, b);
        }
      }
    }
    if (!isClass(lt))
      unsupported(b, "an operator with a class on the right that no function defines");
    if (op == P::Assign)
    {
      verifyOperatorCall(b, OperatorCall::Builtin); // the implicit assignment
      const AssignedObject source = assignedObject(types.unqualified(withCurrentArgs(lt)), b); // (first: [expr.ass] 1)
      Value l = rvalue(b->lhs);
      assignObject(l.text, source.address, l.ty, b, source.given);
      return l;
    }
    missingOperator(b, rvalue(b->lhs).ty, name);
  }
  if (isAssignment(op))
  {
    const Ty* t = types.stripRef(b->lhs->ty);
    if ((!t || !t->isKnown()) && b->lhs->kind == NodeKind::MemberExpr)
    {
      auto* mx = static_cast<MemberExpr*>(b->lhs);
      if (mx->resolved && mx->resolved->kind == NodeKind::VariableDecl)
        t = types.stripRef(declType(mx->resolved));
      if ((!t || !t->isKnown()) && !mx->member.empty())
      {
        const Ty* bt = mx->base->ty ? types.stripRef(mx->base->ty) : nullptr;
        if (mx->op == P::Arrow && bt && bt->kind == TyKind::Pointer)
          bt = types.stripRef(bt->inner);
        if (bt && isClass(bt))
          if (Decl* fd = findFieldByName(bt, mx->member.last().symbol, b))
            t = types.stripRef(declType(fd));
      }
    }
    if ((!t || !t->isKnown()) && b->lhs->kind == NodeKind::NameExpr)
      if (auto local = locals.find(static_cast<NameExpr*>(b->lhs)->resolved); local != locals.end() && local->second.ty && local->second.ty->isKnown())
        t = types.stripRef(local->second.ty); // `xmm7 = _mm_shufflelo_epi16(...)` into an SSE `auto` local
    if (!t || !t->isKnown())
    {
      // Fall back to the RHS type when the LHS type is unknown.
      const Ty* rhsTy = b->rhs->ty ? types.stripRef(b->rhs->ty) : nullptr;
      if (rhsTy && rhsTy->isKnown())
        t = rhsTy;
      else
        unsupported(b, "an assignment to an expression of unknown type");
    }
    // The right operand first, then the left one's place (C++17 [expr.ass] 1).
    Value rhs = op == P::Assign && b->rhs->kind == NodeKind::BraceInitExpr ? braceScalar(static_cast<BraceInitExpr*>(b->rhs), t, b) // `mod->id.crc = {};`
                                                                            : rvalue(b->rhs);
    if (op != P::Assign)
      rhs = bitfieldOperand(b->rhs, rhs); // (`i /= u3`: an int division, u3 a bit-field)
    if (assigned)
    {
      // The class's scalar, converted on (`wide = number` through its operator int).
      verifyOperatorCall(b, OperatorCall::Builtin);
      rhs = convert(rhs, assigned, b, false, ConversionContext::Copy);
    }
    std::string addr = lvalue(b->lhs);
    const BitfieldInfo* bits = bitfieldNamed(b->lhs);
    assignedAt = bits ? nullptr : b; // (a bit field has no place to refer to)
    assignedPlace = addr;
    if (op != P::Assign)
    {
      Value old = bits ? bitfieldOperand(b->lhs, loadBitfield(addr, *bits, t, b)) : load(addr, t, b); // (`u3 /= -2` divides ints)
      rhs = arithmetic(baseOp(op), old, rhs, b);
    }
    if (bits)
    {
      storeBitfield(convert(rhs, t, b), addr, *bits, b);
      return loadBitfield(addr, *bits, t, b); // the field's value, wrapped to its width
    }
    store(rhs, addr, t, b);
    return convert(rhs, t, b);
  }
  Value l = bitfieldOperand(b->lhs, rvalue(b->lhs));
  if (isClass(l.ty))
  {
    // Late resolution: the AST type was Unknown but codegen resolved a class.
    std::string name = operatorName(op);
    Expr* rhsExpr = b->rhs;
    Span<Expr*> one{&rhsExpr, 1};
    Value result = operatorCall(l, name, one, b, false, operatorResult(b));
    if (result.ty)
      return operatorRvalue(result, b);
    if (std::optional<Value> rewritten = rewrittenComparison(b, op, l.ty, nullptr))
      return *rewritten;
    missingOperator(b, l.ty, name);
  }
  Value r = bitfieldOperand(b->rhs, rvalue(b->rhs));
  switch (op)
  {
    case P::EqEq: case P::NotEq: case P::Less: case P::LessEq: case P::Greater: case P::GreaterEq:
      return compare(op, l, r, b);
    case P::Spaceship:
      return orderingObject(orderOfScalars(l, r, b), b);
    default:
      return arithmetic(op, l, r, b);
  }
}

auto codegen::Emitter::orderingType() -> const Ty*
{
  Decl* d = global.strongOrderingDecl();
  return d ? types.classType(d, {}) : nullptr;
}

auto codegen::Emitter::orderOfScalars(Value l, Value r, Node* at) -> Value
{
  Value less = compare(P::Less, l, r, at);
  Value greater = compare(P::Greater, l, r, at);
  std::string g = newTemp(), res = newTemp();
  // Neither less nor greater: equal, or for floating values, unordered when one is a NaN (C++
  // [expr.spaceship] 8: partial_ordering::unordered, the library's strong_ordering::unordered, 2,
  // which no comparison with 0 holds; until 2026-11-06 `nan <=> 1.0` was equal: E's battery).
  std::string otherwise = "0";
  if ((l.ty && types.unqualified(l.ty)->kind == TyKind::Float) || (r.ty && types.unqualified(r.ty)->kind == TyKind::Float))
  {
    Value equal = compare(P::EqEq, l, r, at);
    otherwise = newTemp();
    append(fn, "  ", otherwise, " = select i1 ", equal.text, ", i8 0, i8 2\n");
  }
  append(fn, "  ", g, " = select i1 ", greater.text, ", i8 1, i8 ", otherwise, "\n");
  append(fn, "  ", res, " = select i1 ", less.text, ", i8 -1, i8 ", g, "\n");
  return {res, types.intType(8)};
}

auto codegen::Emitter::orderHolds(P cmp, Value order, Node* at) -> Value
{
  Value plain = compare(cmp, order, Value{"0", types.intType(8)}, at);
  if (cmp != P::Greater && cmp != P::GreaterEq)
    return plain; // (unordered, 2, is neither < 0, <= 0 nor == 0, and is != 0)
  std::string ordered = newTemp(), r = newTemp();
  append(fn, "  ", ordered, " = icmp ne i8 ", order.text, ", 2\n");
  append(fn, "  ", r, " = and i1 ", plain.text, ", ", ordered, "\n");
  return {r, types.boolType()};
}

auto codegen::Emitter::orderingObject(Value order, Node* at) -> Value
{
  const Ty* ot = orderingType();
  if (!ot)
    return convert(order, types.intType(), at);
  std::string slot = newObjectSlot(ot, at);
  append(fn, "  store i8 ", order.text, ", ptr ", gep(structFor(ot, at).name, slot, 0), "\n");
  return {slot, ot, true};
}

auto codegen::Emitter::threeWayResultHolds(P cmp, Value result, Node* at) -> Value
{
  if (isClass(types.unqualified(types.stripRef(result.ty))))
    return orderHolds(cmp, orderOf(result, at), at);
  return compare(cmp, result, Value{"0", types.intType()}, at);
}

auto codegen::Emitter::threeWayResultTurned(Value result, Node* at) -> Value
{
  if (!isClass(types.unqualified(types.stripRef(result.ty))))
    return orderingObject(orderOfScalars(Value{"0", types.intType()}, result, at), at);
  // (unordered, 2, stays unordered: a NaN's is no less the other way round)
  std::string turned = newTemp(), unordered = newTemp(), negated = newTemp();
  std::string forward = orderOf(result, at).text;
  append(fn, "  ", turned, " = sub i8 0, ", forward, "\n");
  append(fn, "  ", unordered, " = icmp eq i8 ", forward, ", 2\n");
  append(fn, "  ", negated, " = select i1 ", unordered, ", i8 2, i8 ", turned, "\n");
  return orderingObject(Value{negated, types.intType(8)}, at);
}

auto codegen::Emitter::orderOf(Value ordering, Node* at) -> Value
{
  const Ty* t = types.stripRef(ordering.ty);
  if (isClass(t))
    return load(gep(structFor(t, at).name, ordering.text, 0), types.intType(8), at);
  return convert(ordering, types.intType(8), at);
}

auto codegen::Emitter::orderOfObjects(const std::string& a, const std::string& b, const Ty* t, Node* at) -> Value
{
  const Ty* foundIn = nullptr;
  std::vector<const Ty*> argTypes{types.lref(types.qualified(t, true, false))};
  FunctionDecl* op = findMemberFunction(t, "operator<=>", argTypes, t, at, &foundIn);
  if (freeOperatorBeats(op, foundIn, P::Spaceship, argTypes[0], argTypes[0], at, false))
    op = nullptr;
  if (ClassDecl* u = typedUnionOf(t, at); u && (!op || (op->flags & DF_Default)))
    return typedUnionOrder(u, a, b, t, at); // the alternative held, then its values (design.md 8.5)
  if (!op)
  {
    const Ty* operand = types.lref(types.qualified(t, true, false));
    if (global.findFreeOperator(uint32_t(P::Spaceship), operand, operand, currentFunction))
      return orderOf(comparedAt(P::Spaceship, a, b, t, at), at);
    // C++'s synthesized three-way comparison (what a defaulted <=> declaring its order type does
    // with a member that has no <=>): equal by ==, else less by <, else greater; a Direction
    // compares by its conversion to its Enum.
    Value equal = convert(comparedAt(P::EqEq, a, b, t, at), types.boolType(), at, false, ConversionContext::Direct);
    Value less = convert(comparedAt(P::Less, a, b, t, at), types.boolType(), at, false, ConversionContext::Direct);
    std::string ordered = newTemp(), order = newTemp();
    append(fn, "  ", ordered, " = select i1 ", less.text, ", i8 -1, i8 1\n");
    append(fn, "  ", order, " = select i1 ", equal.text, ", i8 0, i8 ", ordered, "\n");
    return {order, types.intType(8)};
  }
  if (op->flags & DF_Default) // (one that t inherits: the base's parts alone, as objectsEqual's)
  {
    std::string l = a, r = b;
    if (foundIn && canonicalClass(t, at) != foundIn && !(baseAddress(t, foundIn, a, l, at) && baseAddress(t, foundIn, b, r, at)))
      unsupported(at, "a defaulted comparison of a class that has its base twice");
    return memberwiseOrder(l, r, foundIn ? foundIn : t, at);
  }
  TemplateArgs args = global.classArgsOf(foundIn);
  Signature s;
  {
    ArgsScope scope(*this, &args);
    s = signatureOf(op);
  }
  std::string name = useFunction(op, args, foundIn);
  std::string thisArg = a;
  if (canonicalClass(t, at) != foundIn)
    baseAddress(t, foundIn, a, thisArg, at);
  if (s.returnType == "void")
  {
    const Ty* ot = orderingType();
    if (!ot)
      unsupported(at, "operator<=> returning an object without the library's strong_ordering");
    std::string tmp = newObjectSlot(ot, at); // the result object: this, sret, other
    std::string other = argumentCopy(s.paramTys.size() > 2 ? s.paramTys.back() : nullptr, b, at); // (by value: a copy of its own)
    emitCall("", "void " + name + "(ptr " + thisArg + ", ptr " + tmp + ", ptr " + other + ")", callMayThrow(op, args, false));
    return orderOf(Value{tmp, ot, true}, at);
  }
  std::string r = newTemp();
  std::string other = argumentCopy(s.paramTys.size() > 1 ? s.paramTys.back() : nullptr, b, at);
  emitCall(r + " = ", s.returnType + " " + name + "(ptr " + thisArg + ", ptr " + other + ")", callMayThrow(op, args, false));
  return convert(Value{r, types.intType(32), false}, types.intType(8), at);
}

auto codegen::Emitter::memberwiseOrder(const std::string& a, const std::string& b, const Ty* t, Node* at) -> Value
{
  const StructInfo& info = structFor(t, at);
  std::string slot = "%order" + std::to_string(temp++);
  append(allocas, "  ", slot, " = alloca i8\n");
  append(fn, "  store i8 0, ptr ", slot, "\n");
  std::string done = newLabel("order.done");
  auto part = [&](Value order)
  {
    append(fn, "  store i8 ", order.text, ", ptr ", slot, "\n");
    std::string ne = newTemp(), next = newLabel("order.next");
    append(fn, "  ", ne, " = icmp ne i8 ", order.text, ", 0\n");
    append(fn, "  br i1 ", ne, ", label %", done, ", label %", next, "\n");
    blockTerminated = true;
    startBlock(next);
  };
  for (auto& [baseDef, index] : info.bases)
    part(orderOfObjects(gep(info.name, a, index), gep(info.name, b, index), info.fieldTypes[index], at));
  for (Decl* d : info.fieldDecls)
  {
    uint32_t index = fieldIndexOf(info, d);
    const Ty* ft = info.fieldTypes[index];
    std::string fa = gep(info.name, a, index), fb = gep(info.name, b, index);
    if (d->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(d)->bitfield)
    {
      // (each bit field in declaration order: the unit as one integer ordered by its highest bits)
      for (auto [field, bits, fieldTy] : bitfieldsOfUnit(t, d, at))
        part(orderOfScalars(loadBitfield(fa, *bits, fieldTy, at), loadBitfield(fb, *bits, fieldTy, at), at));
      continue;
    }
    part(orderOfParts(fa, fb, ft, at));
  }
  emitBranch(done);
  startBlock(done);
  return load(slot, types.intType(8), at);
}

auto codegen::Emitter::orderOfParts(const std::string& a, const std::string& b, const Ty* t, Node* at) -> Value
{
  if (isClass(t))
    return orderOfObjects(a, b, t, at);
  if (t->kind == TyKind::Array)
    return orderOfArrays(a, b, t, at);
  return orderOfScalars(load(a, t, at), load(b, t, at), at);
}

auto codegen::Emitter::orderOfArrays(const std::string& a, const std::string& b, const Ty* t, Node* at) -> Value
{
  if (!t->count || !t->inner)
    unsupported(at, "a defaulted comparison of an array member without its length");
  std::string slot = "%order" + std::to_string(temp++), index = "%index" + std::to_string(temp++);
  append(allocas, "  ", slot, " = alloca i8\n  ", index, " = alloca i64\n");
  append(fn, "  store i8 0, ptr ", slot, "\n  store i64 0, ptr ", index, "\n");
  std::string arrayType = llType(t, at);
  std::string cond = newLabel("arrayorder.cond"), body = newLabel("arrayorder.body"), next = newLabel("arrayorder.next"), done = newLabel("arrayorder.done");
  emitBranch(cond);
  startBlock(cond);
  std::string i = newTemp(), more = newTemp();
  append(fn, "  ", i, " = load i64, ptr ", index, "\n");
  append(fn, "  ", more, " = icmp ult i64 ", i, ", ", decimal(t->count), "\n");
  append(fn, "  br i1 ", more, ", label %", body, ", label %", done, "\n");
  blockTerminated = true;
  startBlock(body);
  std::string ea = newTemp(), eb = newTemp();
  append(fn, "  ", ea, " = getelementptr inbounds ", arrayType, ", ptr ", a, ", i64 0, i64 ", i, "\n");
  append(fn, "  ", eb, " = getelementptr inbounds ", arrayType, ", ptr ", b, ", i64 0, i64 ", i, "\n");
  Value order = orderOfParts(ea, eb, t->inner, at);
  std::string differs = newTemp();
  append(fn, "  store i8 ", order.text, ", ptr ", slot, "\n");
  append(fn, "  ", differs, " = icmp ne i8 ", order.text, ", 0\n");
  append(fn, "  br i1 ", differs, ", label %", done, ", label %", next, "\n");
  blockTerminated = true;
  startBlock(next);
  std::string i2 = newTemp();
  append(fn, "  ", i2, " = add i64 ", i, ", 1\n  store i64 ", i2, ", ptr ", index, "\n");
  emitBranch(cond);
  startBlock(done);
  return load(slot, types.intType(8), at);
}

auto codegen::Emitter::usingsAround(const Decl* code) -> bool
{
  auto brings = [](Node* n)
  { return n->kind == NodeKind::UsingDirectiveDecl || (n->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(n)->isEnum); };
  for (const Decl* d = code; d; d = d->parent)
    if (const auto* f = d->kind == NodeKind::FunctionDecl ? static_cast<const FunctionDecl*>(d) : nullptr; f && f->body)
    {
      auto [it, added] = usingsIn.try_emplace(f->body, false); // (by body: a compile server's edit grafts a new one)
      if (added)
      {
        forEachNode(f->body, [&](Node* n) { it->second = it->second || brings(n); });
        for (const FunctionDecl::CtorInit& init : f->ctorInits) // (a lambda's body there)
          for (Expr* a : init.args)
            forEachNode(a, [&](Node* n) { it->second = it->second || brings(n); });
      }
      if (it->second)
        return true;
    }
  return false;
}

auto codegen::Emitter::freeOperator(P op, const Ty* first, const Ty* second, const Node* at) -> FunctionDecl*
{
  return global.findFreeOperator(uint32_t(op), first, second, currentFunction, usingsAround(currentFunction) ? at->token : UINT32_MAX);
}

auto codegen::Emitter::freeOperatorBeats(FunctionDecl* member, const Ty* foundIn, P op, const Ty* first, const Ty* second, Node* at, bool written) -> bool
{
  FunctionDecl* f = !member || !foundIn ? nullptr : written ? freeOperator(op, first, second, at) : global.findFreeOperator(uint32_t(op), first, second, currentFunction);
  if (!f)
    return false;
  std::vector<const Ty*> operands{first};
  if (second)
    operands.push_back(second);
  const Ty* friendOf = friendClass(f, operands, at);
  return global.freeOperatorBeatsMember(f, friendOf ? global.classArgsOf(friendOf) : TemplateArgs{}, member, global.classArgsOf(foundIn), first, second);
}

auto codegen::Emitter::rewrittenComparison(BinaryExpr* b, P op, const Ty* lt, const Ty* rt) -> std::optional<Value>
{
  Expr* rhsExpr = b->rhs;
  Span<Expr*> one{&rhsExpr, 1};
  auto freeBeats = [&](FunctionDecl* member, const Ty* foundIn, P which, Expr* first, Expr* second)
  {
    return member && first->ty && second && second->ty && first->ty->isKnown() && second->ty->isKnown() &&
           freeOperatorBeats(member, foundIn, which, argumentType(first, first->ty, types), argumentType(second, second->ty, types), b);
  };
  auto reversed = [&]() -> std::optional<Value>
  {
    // `3 == id` through Id::operator==(int): the operands the other way round.
    Expr* lhsExpr = b->lhs;
    Span<Expr*> left{&lhsExpr, 1};
    if (rt && isClass(rt))
    {
      const Ty* foundIn = nullptr;
      if (FunctionDecl* member = findMemberFunction(types.unqualified(rt), "operator==", argTypesOf(left), types.unqualified(rt), b, &foundIn, true);
          member && !freeBeats(member, foundIn, P::EqEq, b->rhs, b->lhs))
        return callRvalue(operatorCall(rvalue(b->rhs), "operator==", left, b, true), b);
    }
    // `a == b` through a free operator==(const B&, const A&), function templates among them: the
    // function given the operands the other way round (C++20's reversed candidate; until 2026-11-05
    // "A has no operator==").
    if (b->lhs->ty && b->rhs && b->rhs->ty && b->lhs->ty->isKnown() && b->rhs->ty->isKnown())
    {
      const Ty* la = argumentType(b->lhs, b->lhs->ty, types);
      const Ty* ra = argumentType(b->rhs, b->rhs->ty, types);
      if (FunctionDecl* f = freeOperator(P::EqEq, ra, la, b))
      {
        const Ty* classTy = friendClass(f, {ra, la}, b);
        TemplateArgs fnArgs = classTy ? global.classArgsOf(classTy) : TemplateArgs{};
        if (!f->templateParams.empty())
        {
          global.deduceArgs(f, {ra, la}, fnArgs);
          if (fnArgs.pairs.size() < f->templateParams.size())
            unsupported(b, "a call to " + writtenName(f) + " whose template arguments could not be deduced");
        }
        Expr* args[2] = {b->rhs, b->lhs};
        return callRvalue(callFunction(f, fnArgs, classTy, "", operatorResult(b), Span<Expr*>{args, 2}, b), b);
      }
    }
    return std::nullopt;
  };
  // A free operator of the two operands, in this order, a function template's under what they deduce.
  auto freeCall = [&](P which, Expr* first, Expr* second) -> std::optional<Value>
  {
    const Ty* fa = argumentType(first, first->ty, types);
    const Ty* sa = argumentType(second, second->ty, types);
    FunctionDecl* f = freeOperator(which, fa, sa, b);
    if (!f)
      return std::nullopt;
    const Ty* classTy = friendClass(f, {fa, sa}, b);
    TemplateArgs fnArgs = classTy ? global.classArgsOf(classTy) : TemplateArgs{};
    if (!f->templateParams.empty())
    {
      global.deduceArgs(f, {fa, sa}, fnArgs);
      if (fnArgs.pairs.size() < f->templateParams.size())
        unsupported(b, "a call to " + writtenName(f) + " whose template arguments could not be deduced");
    }
    Expr* args[2] = {first, second};
    return callRvalue(callFunction(f, fnArgs, classTy, "", operatorResult(b), Span<Expr*>{args, 2}, b), b);
  };
  auto call = [&](P which) -> std::optional<Value>
  {
    std::string name = operatorName(which);
    const Ty* foundIn = nullptr;
    if (FunctionDecl* member = isClass(lt) ? findMemberFunction(types.unqualified(lt), name, argTypesOf(one), types.unqualified(lt), b, &foundIn, true) : nullptr;
        member && !freeBeats(member, foundIn, which, b->lhs, b->rhs))
      return callRvalue(operatorCall(rvalue(b->lhs), name, one, b, true, operatorResult(b)), b);
    if (b->lhs->ty && b->rhs && b->rhs->ty && b->lhs->ty->isKnown() && b->rhs->ty->isKnown())
      if (std::optional<Value> free = freeCall(which, b->lhs, b->rhs))
        return free;
    return std::nullopt;
  };
  auto threeWayDefaulted = [&]()
  {
    const Ty* foundIn = nullptr;
    FunctionDecl* f = isClass(lt) ? findMemberFunction(types.unqualified(lt), "operator<=>", argTypesOf(one), types.unqualified(lt), b, &foundIn, true) : nullptr;
    return f && (f->flags & DF_Default);
  };
  auto orderCompare = [&](P cmp) -> std::optional<Value>
  {
    std::optional<Value> ordering = call(P::Spaceship);
    if (!ordering)
      return std::nullopt;
    return threeWayResultHolds(cmp, *ordering, b);
  };
  // `scale < ScreenshotRequest::MinScale` with a double on the left: the right operand's
  // `operator<=>(const double&)`, the operands the other way round (`0 < (b <=> a)`).
  auto reversedOrder = [&](P cmp) -> std::optional<Value>
  {
    // (Also with a class on the left whose own <=> does not take the right operand: C++20's
    // reversed candidate, `current > latest` with Optional's `operator<=>(const U&)`.)
    P swapped = cmp == P::Less ? P::Greater : cmp == P::Greater ? P::Less : cmp == P::LessEq ? P::GreaterEq : P::LessEq;
    Expr* lhsExpr = b->lhs;
    Span<Expr*> left{&lhsExpr, 1};
    const Ty* foundIn = nullptr;
    if (FunctionDecl* member = rt && isClass(rt) ? findMemberFunction(types.unqualified(rt), "operator<=>", argTypesOf(left), types.unqualified(rt), b, &foundIn, true)
                                                 : nullptr;
        member && !freeBeats(member, foundIn, P::Spaceship, b->rhs, b->lhs))
      return threeWayResultHolds(swapped, callRvalue(operatorCall(rvalue(b->rhs), "operator<=>", left, b, true), b), b);
    // `2 < o` through a free operator<=>(const O&, int).
    if (b->lhs->ty && b->rhs && b->rhs->ty && b->lhs->ty->isKnown() && b->rhs->ty->isKnown())
      if (std::optional<Value> ordering = freeCall(P::Spaceship, b->rhs, b->lhs))
        return threeWayResultHolds(swapped, *ordering, b);
    return std::nullopt;
  };
  // C++20: a class whose operator<=> is defaulted has a defaulted operator==(const T&) too, which
  // takes a value of another type through T's converting constructor (`alertType ==
  // AlertType::ALERTS_COUNT` beside AlertType's `operator<=>(const Enum&)`, which is no ==).
  // classOnRight: `this->value != MAX_TICK`, the scalar on the left converted to the MapTick on
  // the right (C++20's reversed candidate of the implicit ==).
  auto implicitEquality = [&](bool classOnRight) -> std::optional<Value>
  {
    Expr* classSide = classOnRight ? b->rhs : b->lhs;
    Expr* otherSide = classOnRight ? b->lhs : b->rhs;
    const Ty* classSideTy = classOnRight ? rt : lt;
    if (!isClass(classSideTy) || !otherSide->ty || !otherSide->ty->isKnown())
      return std::nullopt;
    const Ty* cls = canonicalClass(types.unqualified(classSideTy), b);
    bool defaulted = false;
    for (Decl* m : classDef(cls->decl, b)->members)
      if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Default) && !static_cast<FunctionDecl*>(m)->name.empty() &&
          static_cast<FunctionDecl*>(m)->name.last().special == 2 && P(static_cast<FunctionDecl*>(m)->name.last().opToken) == P::Spaceship)
        defaulted = true;
    const Ty* other = withCurrentArgs(types.unqualified(types.stripRef(otherSide->ty)));
    bool sameClass = isClass(other) && classKey(other) == classKey(cls);
    // (or a struct's implicit ==, design.md 31: two of one struct)
    if (!defaulted && !(sameClass && global.hasImplicitEquality(cls)))
      return std::nullopt;
    if (!sameClass && !findConstructor(cls, {argumentType(otherSide, otherSide->ty, types)}, b))
      return std::nullopt;
    auto otherValue = [&]() -> std::string
    {
      if (sameClass)
        return rvalue(otherSide).text;
      std::string r = newObjectSlot(cls, b);
      Expr* one = otherSide;
      constructInto(r, cls, Span<Expr*>{&one, 1}, b);
      if (needsDestruction(cls, b))
        statementTemps.push_back({r, cls});
      return r;
    };
    // The operands in the order they are written.
    if (classOnRight)
    {
      std::string l = otherValue();
      return objectsEqual(l, rvalue(classSide).text, cls, b);
    }
    Value l = rvalue(classSide);
    return objectsEqual(l.text, otherValue(), cls, b);
  };
  // The checker's choice of the operands' order (Walker::overloadedOperator): `id != n` as `!(n == id)` where n's
  // operator== takes them better than id's own (until 2026-12-03 the forward one wherever there was one, here as in
  // the checker; classes/reversed_equality_beats_operators_tied_by_conversions).
  bool reversedChosen = b->call == OperatorCall::Rewritten && b->rewrittenReversed;
  switch (op)
  {
    case P::NotEq:
    {
      std::optional<Value> eq = reversedChosen ? std::nullopt : call(P::EqEq);
      if (!eq && !reversedChosen && threeWayDefaulted())
        return orderCompare(P::NotEq);
      if (!eq)
        eq = reversed();
      if (!eq && !reversedChosen)
        eq = implicitEquality(false);
      if (!eq)
        eq = implicitEquality(true);
      if (!eq)
        return std::nullopt;
      std::string r = newTemp();
      append(fn, "  ", r, " = xor i1 ", convert(*eq, types.boolType(), b, false, ConversionContext::Direct).text, ", true\n");
      return Value{r, types.boolType()};
    }
    case P::EqEq:
      if (!reversedChosen && threeWayDefaulted())
        return orderCompare(P::EqEq);
      if (std::optional<Value> eq = reversed())
        return eq;
      if (!reversedChosen)
        if (std::optional<Value> eq = implicitEquality(false))
          return eq;
      return implicitEquality(true);
    case P::Less: case P::Greater: case P::LessEq: case P::GreaterEq:
      // (`m < two` as `0 < (two <=> m)` where two's operator<=> takes them better than m's own)
      if (reversedChosen)
        return reversedOrder(op);
      if (std::optional<Value> ordered = orderCompare(op))
        return ordered;
      return reversedOrder(op);
    case P::Spaceship:
    {
      // `minimum <=> scale`: the reversed `0 <=> (scale <=> minimum)`, its order turned (threeWayResultTurned), of the
      // type the resolver gives it (Walker::turnedOrderType). With a class on the left too where the checker chose the
      // reversed one (`a <=> b` through B's operator<=>(const A&); until 2026-12-15 "A has no operator<=>").
      if (!rt || !isClass(rt) || (lt && isClass(lt) && !reversedChosen))
        return std::nullopt;
      Expr* lhsExpr = b->lhs;
      Span<Expr*> left{&lhsExpr, 1};
      const Ty* foundIn = nullptr;
      std::optional<Value> reversedCall;
      if (FunctionDecl* member = findMemberFunction(types.unqualified(rt), "operator<=>", argTypesOf(left), types.unqualified(rt), b, &foundIn, true);
          member && !freeBeats(member, foundIn, P::Spaceship, b->rhs, b->lhs))
        reversedCall = callRvalue(operatorCall(rvalue(b->rhs), "operator<=>", left, b, true), b);
      else if (b->lhs->ty && b->rhs->ty && b->lhs->ty->isKnown() && b->rhs->ty->isKnown())
        reversedCall = freeCall(P::Spaceship, b->rhs, b->lhs); // `2 <=> m` through a free operator<=>(const M&, int)
      if (!reversedCall)
        return std::nullopt;
      return threeWayResultTurned(*reversedCall, b);
    }
    default:
      return std::nullopt;
  }
}

auto codegen::Emitter::memberPointerAddress(BinaryExpr* b) -> std::string
{
  Value object = rvalue(b->lhs);
  std::string base = object.text;
  if (P(b->op) == P::ArrowStar)
  {
    if (object.ty->kind != TyKind::Pointer)
      unsupported(b, "->* on something that is not a pointer");
  }
  else if (!isClass(object.ty))
    unsupported(b, ".* on something that is not an object");
  Value offset = rvalue(b->rhs);
  const Ty* mp = offset.ty ? types.stripRef(offset.ty) : nullptr;
  if (!mp || mp->kind != TyKind::MemberPointer)
    unsupported(b, "a member pointer of unknown type");
  // The offset is within the pointer's class: an object of a class derived from it moves to
  // that base first (`c.*p` with `int B::* p` and B the second base of C).
  const Ty* objectTy = P(b->op) == P::ArrowStar ? object.ty->inner : types.stripRef(object.ty);
  const Ty* memberOf = mp->args.empty() ? nullptr : withCurrentArgs(mp->args[0]);
  if (isClass(objectTy) && isClass(memberOf) && classKey(objectTy) != classKey(memberOf))
  {
    std::string moved;
    if (!baseAddress(objectTy, memberOf, base, moved, b))
      unsupported(b, "a pointer to a member of " + types.toString(memberOf, &symbols) + " used on " + types.toString(objectTy, &symbols) + ", which is not derived from it");
    base = moved;
  }
  std::string r = newTemp();
  append(fn, "  ", r, " = getelementptr inbounds i8, ptr ", base, ", ", memberOffsetType(), " ", offset.text, "\n"); // (an i32 index is sign-extended)
  return r;
}

auto codegen::Emitter::logical(bool isAnd, Expr* lhs, Expr* rhs, Node* at) -> Value
{
  Value l = convert(rvalue(lhs), types.boolType(), at, false, ConversionContext::Direct);
  if (!coverageIsLogical(lhs))
    coverCondition(lhs, l.text); // (each operand of a chain of && and || is a condition of its own)
  std::string rL = newLabel(isAnd ? "and.rhs" : "or.rhs"), eL = newLabel(isAnd ? "and.end" : "or.end");
  std::string lEnd = currentBlock;
  if (isAnd)
    append(fn, "  br i1 ", l.text, ", label %", rL, ", label %", eL, "\n");
  else
    append(fn, "  br i1 ", l.text, ", label %", eL, ", label %", rL, "\n");
  startBlock(rL);
  size_t temps = statementTemps.size();
  Value r = convert(rvalue(rhs), types.boolType(), at, false, ConversionContext::Direct);
  if (!coverageIsLogical(rhs))
    coverCondition(rhs, r.text);
  keepOperandTemps(temps); // `flag && Noisy(2).value() > 5`: the Noisy exists only when this operand ran
  std::string rEnd = currentBlock;
  emitBranch(eL);
  startBlock(eL);
  std::string res = newTemp();
  append(fn, "  ", res, " = phi i1 [ ", std::string(isAnd ? "false" : "true"), ", %", lEnd, " ], [ ", r.text, ", %", rEnd, " ]\n");
  return {res, types.boolType()};
}
