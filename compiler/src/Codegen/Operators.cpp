// struct Emitter's members: assignments, operator calls, arithmetic, comparison and call
// expressions; their declarations in Operators.hpp, part of the struct's body in
// Codegen/Emitter.hpp. A translation unit of its own since 2026-11-05 (codegen.cpp split, stage 2),
// moved without a change.
#include "Emitter.hpp"
#include <bit>
#include <charconv>
#include <cmath>

auto codegen::Emitter::isAssignment(P op) -> bool
{
  switch (op)
  {
    case P::Assign: case P::PlusAssign: case P::MinusAssign: case P::StarAssign: case P::SlashAssign: case P::PercentAssign:
    case P::AmpAssign: case P::PipeAssign: case P::CaretAssign: case P::ShlAssign: case P::ShrAssign:
      return true;
    default:
      return false;
  }
}

auto codegen::Emitter::baseOp(P op) -> P
{
  switch (op)
  {
    case P::PlusAssign: return P::Plus;
    case P::MinusAssign: return P::Minus;
    case P::StarAssign: return P::Star;
    case P::SlashAssign: return P::Slash;
    case P::PercentAssign: return P::Percent;
    case P::AmpAssign: return P::Amp;
    case P::PipeAssign: return P::Pipe;
    case P::CaretAssign: return P::Caret;
    case P::ShlAssign: return P::Shl;
    case P::ShrAssign: return P::Shr;
    default: return op;
  }
}

auto codegen::Emitter::mayWrite(Expr* e) -> bool
{
  if (!e)
    return false;
  auto classOperand = [&](Expr* x) { return x && x->ty && isClass(types.unqualified(types.stripRef(x->ty))); };
  auto any = [&](Span<Expr*> list) {
    for (Expr* x : list)
      if (mayWrite(x))
        return true;
    return false;
  };
  switch (e->kind)
  {
    case NodeKind::CallExpr: case NodeKind::NewExpr: case NodeKind::DeleteExpr: case NodeKind::ThrowExpr: case NodeKind::FunctionalCastExpr:
      return true;
    case NodeKind::BraceInitExpr: return classOperand(e) || any(static_cast<BraceInitExpr*>(e)->args);
    case NodeKind::ParenExpr: return mayWrite(static_cast<ParenExpr*>(e)->inner);
    case NodeKind::CastExpr: return classOperand(e) || mayWrite(static_cast<CastExpr*>(e)->operand);
    case NodeKind::NamedCastExpr: return classOperand(e) || mayWrite(static_cast<NamedCastExpr*>(e)->operand);
    case NodeKind::MemberExpr:
    {
      auto* m = static_cast<MemberExpr*>(e);
      return (m->op == P::Arrow && classOperand(m->base)) || mayWrite(m->base) || mayWrite(m->dynamicMember); // (a class's operator->)
    }
    case NodeKind::IndexExpr:
    {
      auto* x = static_cast<IndexExpr*>(e);
      return classOperand(x->base) || mayWrite(x->base) || any(x->args); // (a class's operator[])
    }
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<UnaryExpr*>(e);
      if (u->isKeyword)
        return mayWrite(u->operand);
      P op = P(u->op);
      return op == P::PlusPlus || op == P::MinusMinus || classOperand(u->operand) || mayWrite(u->operand);
    }
    case NodeKind::BinaryExpr:
    {
      auto* b = static_cast<BinaryExpr*>(e);
      return (!b->isKeyword && isAssignment(P(b->op))) || classOperand(b->lhs) || classOperand(b->rhs) || mayWrite(b->lhs) || mayWrite(b->rhs);
    }
    case NodeKind::ConditionalExpr:
    {
      // (an operand of a class is copied into a conditional that is a value, and one of another type converted, by a function)
      auto* c = static_cast<ConditionalExpr*>(e);
      const bool place = e->ty && (e->ty->isReference() || isLvalueExpression(e));
      auto made = [&](Expr* x) { return classOperand(x) && !(place && types.unqualified(types.stripRef(x->ty)) == types.unqualified(types.stripRef(e->ty))); };
      return mayWrite(c->cond) || mayWrite(c->then) || mayWrite(c->else_) || classOperand(c->cond) || made(c->then) || made(c->else_);
    }
    case NodeKind::LambdaExpr:
      for (const LambdaCapture& c : static_cast<LambdaExpr*>(e)->captures)
        if (mayWrite(c.init))
          return true;
      return false;
    default:
      return false;
  }
}

auto codegen::Emitter::bindsRightOperand(BinaryExpr* b, FunctionDecl* chosen) -> bool
{
  const Ty* rty = b->rhs && b->rhs->ty ? types.unqualified(types.stripRef(b->rhs->ty)) : nullptr;
  if (!rty || isClass(rty) || isLambda(rty) || rty->kind == TyKind::Array || rty->kind == TyKind::Function)
    return true;
  FunctionDecl* f = chosen ? chosen : b->callee;
  const Ty* param = f && !f->params.empty() ? global.typeOfDecl(f->params[f->params.size() - 1]) : nullptr;
  if (!param || !param->isReference())
    return false;
  return types.isDependent(param) || types.unqualified(types.stripRef(param)) == rty;
}

auto codegen::Emitter::madeParameter(BinaryExpr* b) -> const Ty*
{
  FunctionDecl* f = recordedOperator(b);
  const Ty* object = b->lhs->ty ? types.unqualified(types.stripRef(b->lhs->ty)) : nullptr;
  if (!f || !object || !conditionHolds(f))
    return nullptr;
  const std::vector<const Ty*> operands = {argumentType(b->lhs, b->lhs->ty, types), argumentType(b->rhs, b->rhs->ty, types)};
  const Ty* in = !b->calleeMember ? friendClass(f, operands, b) : object->kind == TyKind::Enum ? enumInstance(object) : isClass(object) ? declaringClass(object, f, b) : nullptr;
  if (b->calleeMember && !in)
    return nullptr;
  TemplateArgs args = in ? global.classArgsOf(in) : TemplateArgs{};
  if (!f->templateParams.empty())
    global.deduceArgs(f, b->calleeMember ? std::vector<const Ty*>{operands[1]} : operands, args);
  // The right operand's among the parameters, of which a pack (`operator=(Args&&... args)`) has one for each of its elements.
  std::vector<const Ty*> parameters;
  {
    ArgsScope scope(*this, &args);
    for (Decl* p : f->params)
      if (const Ty* t = declType(p); t && t->kind == TyKind::Pack)
        parameters.insert(parameters.end(), t->args.begin(), t->args.end());
      else
        parameters.push_back(t);
  }
  const size_t index = b->calleeMember ? 0 : 1;
  const Ty* parameter = index < parameters.size() ? parameters[index] : nullptr;
  if (!parameter || !parameter->isKnown() || types.isDependent(parameter))
    return nullptr;
  if (b->rhs->kind == NodeKind::BraceInitExpr)
    return parameter;
  const Ty* given = b->rhs->ty && b->rhs->ty->isKnown() && !types.isDependent(b->rhs->ty) ? types.unqualified(types.stripRef(b->rhs->ty)) : nullptr;
  if (!given)
    return nullptr;
  const Ty* made = types.unqualified(types.stripRef(parameter));
  if (!parameter->isReference())
    return isAggregate(made) || isClass(given) || isLambda(given) ? parameter : nullptr;
  if (isClass(made))
    return isClass(given) && (classKey(given) == classKey(made) || isOrDerivesFrom(given, made, b)) ? nullptr : parameter;
  return isClass(given) ? parameter : nullptr;
}

auto codegen::Emitter::fixedPlace(Expr* e) -> bool
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  if (e && e->kind == NodeKind::IndexExpr)
  {
    auto* x = static_cast<IndexExpr*>(e);
    const Ty* bt = x->base && x->base->ty ? types.unqualified(types.stripRef(x->base->ty)) : nullptr;
    if (!bt || x->args.size() != 1 || !fixedPlace(x->base))
      return false;
    if (typedUnionOf(bt, e))
      return true;
    return bt->kind == TyKind::Array && !mayWrite(x->args[0]) && evalConst(x->args[0]).has_value();
  }
  return fixedName(e);
}

auto codegen::Emitter::fixedName(Expr* e) -> bool
{
  if (!e)
    return false;
  if (e->kind == NodeKind::NameExpr)
  {
    Decl* d = static_cast<NameExpr*>(e)->resolved;
    return d && (d->kind == NodeKind::VariableDecl || d->kind == NodeKind::ParamDecl); // (a member named alone: `this->` it)
  }
  if (e->kind == NodeKind::UnaryExpr)
  {
    auto* u = static_cast<UnaryExpr*>(e);
    return !u->isKeyword && P(u->op) == P::Star && u->operand && u->operand->kind == NodeKind::ThisExpr; // `*this`
  }
  if (e->kind != NodeKind::MemberExpr)
    return false;
  auto* m = static_cast<MemberExpr*>(e);
  if (!m->resolved || m->resolved->kind != NodeKind::VariableDecl || m->dynamicMember)
    return false;
  if (m->op == P::Arrow)
    return m->base && m->base->kind == NodeKind::ThisExpr;
  return fixedPlace(m->base);
}

auto codegen::Emitter::verifyDecisions() -> bool
{
  static const bool on = [] { const char* v = std::getenv("KPP_VERIFY_DECISIONS"); return v && *v && *v != '0'; }();
  return on;
}

auto codegen::Emitter::operatorCallName(OperatorCall c) -> const char*
{
  switch (c)
  {
    case OperatorCall::Undecided: return "undecided";
    case OperatorCall::Builtin: return "the built-in operator";
    case OperatorCall::Function: return "a function";
    case OperatorCall::Rewritten: return "a rewritten comparison";
  }
  return "?";
}

auto codegen::Emitter::verifyRangeFunctions(RangeForStmt* f, bool members, FunctionDecl* begin, FunctionDecl* end, const Ty* range) -> void
{
  if (members == f->rangeMembers && begin == f->begin && end == f->end)
    return;
  auto name = [&](FunctionDecl* g) { return g ? writtenName(g) + " (" + locationOf(g, g->file) + ")" : std::string("none"); };
  std::string where = currentFunctionName.empty() ? std::string() : " (in " + currentFunctionName + ")";
  error(f, "decision check: codegen's range-for over " + types.toString(range, &symbols) + " calls " + (members ? "the members " : "the free ") +
               name(begin) + " and " + name(end) + ", the checker chose " + (f->rangeMembers ? "the members " : "the free ") + name(f->begin) +
               " and " + name(f->end) + where);
}

auto codegen::Emitter::findMemberFunction(const Ty* classTy, const std::string& name, const std::vector<const Ty*>& argTypes, const Ty* objectTy, Node* at, const Ty** foundIn, bool templates) -> FunctionDecl*
{
  FunctionDecl* found = nullptr;
  std::function<void(const Ty*)> search = [&](const Ty* cls)
  {
    // A closure as a base (the overload-set idiom given lambdas): its one member function, its call
    // operator (the resolver's closureCallOperator), which memberCall calls as the lambda.
    if (isLambda(cls))
    {
      if (name != "operator()")
        return;
      if (FunctionDecl* call = global.closureCallOperator(cls); call && global.chooseOverload({call}, argTypes, {}, objectTy ? objectTy : cls))
      {
        found = call;
        if (foundIn)
          *foundIn = cls;
      }
      return;
    }
    ClassDecl* c = classDef(cls->decl, at);
    std::vector<FunctionDecl*> candidates;
    for (Decl* m : c->members)
    {
      if (m->kind != NodeKind::FunctionDecl || (!templates && !m->templateParams.empty()))
        continue;
      auto* f = static_cast<FunctionDecl*>(m);
      const std::string& q = qualifiedName(f); // ends with "::" + name
      if (q.size() > name.size() + 1 && q.ends_with(name) && q.compare(q.size() - name.size() - 2, 2, "::") == 0)
        candidates.push_back(f);
    }
    // A using-declaration of the name (`using A::operator(); using B::operator();`, `using
    // X::operator();` with X a parameter of the class, `using Ts::operator()...;`): the functions
    // of the bases it names are candidates too, as the checker has them; the first base's alone
    // called A's operator()(int) for o(3.0) (B's double), its result read as a double.
    std::unordered_map<FunctionDecl*, const Ty*> usedFrom;
    TemplateArgs classArgs = global.classArgsOf(cls);
    for (Decl* m : c->members)
    {
      if (m->kind != NodeKind::UsingNameDecl || static_cast<UsingNameDecl*>(m)->isEnum)
        continue;
      const QualifiedName& un = static_cast<UsingNameDecl*>(m)->name;
      if (un.parts.size() != 2 || un.parts[0].hasTemplateArgs)
        continue;
      const NamePart& last = un.last();
      std::string usedName = last.special == 2 && last.opToken < uint32_t(P::Count) ? operatorName(P(last.opToken))
                             : last.special == 0 ? sym(last.symbol) : std::string();
      if (usedName.empty() || usedName != name)
        continue;
      // The bases it names: one written by its name, or the argument (each element of a pack)
      // of the class's parameter of that name.
      std::vector<const Ty*> named;
      for (const auto& [param, arg] : classArgs.pairs)
        if (param && param->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(param)->name == un.parts[0].symbol && arg)
        {
          if (arg->kind == TyKind::Pack)
            named.insert(named.end(), arg->args.begin(), arg->args.end());
          else
            named.push_back(arg);
        }
      StructInfo& info = structFor(cls, at);
      for (auto& [baseDef, index] : info.bases)
      {
        const Ty* base = info.fieldTypes[index];
        bool chosen = false;
        for (const Ty* n : named)
          chosen = chosen || ((isClass(n) || isLambda(n)) && canonicalClass(n, at) == canonicalClass(base, at));
        if (named.empty() && !isLambda(base))
          if (ClassDecl* bd = classDef(base->decl, at); bd && !bd->name.empty() && bd->name.last().symbol == un.parts[0].symbol)
            chosen = true;
        if (!chosen)
          continue;
        if (isLambda(base))
        {
          // `using Ts::operator()...;` with a closure among Ts: its call operator.
          if (FunctionDecl* call = name == "operator()" ? global.closureCallOperator(base) : nullptr)
          {
            candidates.push_back(call);
            usedFrom[call] = base;
          }
          continue;
        }
        for (Decl* bm : classDef(base->decl, at)->members)
        {
          if (bm->kind != NodeKind::FunctionDecl || (!templates && !bm->templateParams.empty()))
            continue;
          auto* f = static_cast<FunctionDecl*>(bm);
          const std::string& q = qualifiedName(f);
          if (q.size() > name.size() + 1 && q.ends_with(name) && q.compare(q.size() - name.size() - 2, 2, "::") == 0)
          {
            candidates.push_back(f);
            usedFrom[f] = canonicalClass(base, at);
          }
        }
      }
    }
    if (!candidates.empty())
    {
      const Ty* obj = objectTy ? objectTy : cls;
      found = global.chooseOverload(candidates, argTypes, classArgs, obj);
      if (found)
      {
        if (foundIn)
          *foundIn = usedFrom.count(found) ? usedFrom[found] : cls;
        return;
      }
    }
    StructInfo& info = structFor(cls, at);
    std::vector<const Ty*> baseTypes;
    for (auto& [baseDef, index] : info.bases)
      baseTypes.push_back(info.fieldTypes[index]);
    // Two closure bases whose call operators no using-declaration above joins in one overload set:
    // C++'s lookup finds the name in both, ambiguous (the checker's error); one the class names in a
    // way not followed here (`using decltype(l1)::operator();`) would be the first base's.
    if (name == "operator()" && std::count_if(baseTypes.begin(), baseTypes.end(), [&](const Ty* b) { return isLambda(b); }) > 1)
      unsupported(at, "a call of the call operators of " + types.toString(cls, &symbols) + "'s lambda closure bases that no `using Ts::operator()...;` names");
    for (const Ty* b : baseTypes)
      if (!found)
        search(b);
  };
  search(canonicalClass(classTy, at));
  return found;
}

auto codegen::Emitter::findOperator(const Ty* classTy, const std::string& name, size_t argCount, Node* at, const Ty** foundIn) -> FunctionDecl*
{
  std::vector<const Ty*> neutral(argCount, nullptr);
  return findMemberFunction(classTy, name, neutral, nullptr, at, foundIn);
}

auto codegen::Emitter::withCheckedConst(Value v, Expr* e) -> Value
{
  if (v.ty && !v.ty->isConst && isClass(v.ty) && constObject(e))
    v.ty = types.qualified(v.ty, true, v.ty->isVolatile);
  return v;
}

auto codegen::Emitter::constObject(Expr* e, int depth) -> bool
{
  if (!e || depth > maxExpressionNesting)
    return false;
  if (e->ty && types.stripRef(e->ty)->isConst)
    return true;
  if (e->kind == NodeKind::ParenExpr)
    return constObject(static_cast<ParenExpr*>(e)->inner, depth + 1);
  if (e->kind != NodeKind::MemberExpr)
    return false;
  auto* m = static_cast<MemberExpr*>(e);
  if (!m->resolved || m->resolved->kind != NodeKind::VariableDecl || (m->resolved->flags & (DF_Mutable | DF_Static)))
    return false;
  // A reference member names the object it refers to, const only as that object's type is (the
  // checker's type, above): MapGenerator's `this->surface.hiddenTiles[position] = tile` in a
  // const member function, with `Surface& surface`, called the const operator[] and assigned
  // to its copy.
  if (const Ty* ft = declType(m->resolved); ft && ft->isReference())
    return false;
  if (m->op != P::Arrow)
    return constObject(m->base, depth + 1);
  if (m->base && m->base->kind == NodeKind::ThisExpr && currentFunction && (currentFunction->flags & DF_Const))
    return true;
  const Ty* bt = m->base && m->base->ty ? types.stripRef(m->base->ty) : nullptr;
  return bt && bt->kind == TyKind::Pointer && bt->inner && bt->inner->isConst;
}

auto codegen::Emitter::operatorCall(Value object, const std::string& name, Span<Expr*> args, Node* at, bool required, const std::string& sret) -> Value
{
  const Ty* foundIn = nullptr;
  FunctionDecl* f = findMemberFunction(object.ty, name, argTypesOf(args), conversionObject(object), at, &foundIn, true); // (its value category: `&` beside `&&`)
  if (!f)
  {
    if (required)
      missingOperator(at, object.ty, name);
    return {"", nullptr};
  }
  return memberCall(object, f, foundIn, args, at, sret);
}

auto codegen::Emitter::declaringClass(const Ty* objectTy, FunctionDecl* f, Node* at) -> const Ty*
{
  std::function<const Ty*(const Ty*)> search = [&](const Ty* cls) -> const Ty*
  {
    if (classDef(cls->decl, at) == f->parent)
      return cls;
    StructInfo& info = structFor(cls, at);
    std::vector<const Ty*> baseTypes;
    for (auto& [baseDef, index] : info.bases)
      baseTypes.push_back(info.fieldTypes[index]);
    for (const Ty* b : baseTypes)
      if (const Ty* found = search(b))
        return found;
    return nullptr;
  };
  return search(canonicalClass(types.unqualified(types.stripRef(objectTy)), at));
}

auto codegen::Emitter::memberCall(Value object, FunctionDecl* f, const Ty* foundIn, Span<Expr*> args, Node* at, const std::string& sret) -> Value
{
  // A closure base's call operator (the overload-set idiom given lambdas): the lambda called on
  // that base subobject, its captures there.
  if (const Ty* closure = global.closureOfCallOperator(f))
  {
    std::string base = object.text;
    if (!baseAddress(object.ty, closure, object.text, base, at))
      unsupported(at, "a call of a lambda's call operator on " + types.toString(object.ty, &symbols) + ", which has no base of its closure type");
    return callClosure(Value{base, closure}, args, sret, at);
  }
  std::string thisArg = object.text;
  if (canonicalClass(object.ty, at) != foundIn)
  {
    std::string addr;
    if (baseAddress(object.ty, foundIn, object.text, addr, at))
      thisArg = addr;
  }
  TemplateArgs fnArgs = global.classArgsOf(foundIn);
  if (!f->templateParams.empty())
    global.deduceArgs(f, argTypesOf(args), fnArgs); // `template<typename U> bool operator==(const U*) const`
  std::string indirect;
  if (isClass(foundIn) && f->templateParams.empty() && structFor(foundIn, at).polymorphic)
    if (int slot = slotOf(foundIn, f, at); slot >= 0)
      indirect = virtualCallee(thisArg, foundIn, slot, at); // `*a == *b` on images: the dynamic type's operator==, through the declaring class's vtable pointer
  return callFunction(f, fnArgs, foundIn, thisArg, sret, args, at, indirect);
}

auto codegen::Emitter::integerVectorNotBuilt(const std::string& spelling, const Ty* vector, const Ty* scalar, Node* at) -> void
{
  std::string name = types.toString(vector, &symbols);
  std::string message = spelling + " on " + name + (scalar ? " and " + types.toString(scalar, &symbols) : std::string()) +
                        " is not built: an integer vector has only & | ^ of two of its type, and ~";
  const Ty* lane = vector->inner;
  if (lane && lane->kind == TyKind::Int && lane->bits == 32 && (vector->count == 4 || vector->count == 8))
    append(message, " (kpp's ", name, " has ", decimal(vector->count), " lanes of int32, clang's ", decimal(vector->count / 2),
               " of int64: another operator, or a scalar, would work on other lanes than clang's)");
  fail(at, message + "; use an intrinsic, which names its lanes (_mm_add_epi32, _mm_slli_epi32 ...)");
}

auto codegen::Emitter::vectorLaneOf(Value scalar, Expr* given, const Ty* vector, Node* at) -> Value
{
  const Ty* s = types.unqualified(types.stripRef(scalar.ty));
  const Ty* lane = vector->inner;
  std::string lanes = types.toString(vector, &symbols) + "'s lanes", laneName = types.toString(lane, &symbols);
  std::string fix = " (clang refuses it too): convert it to " + laneName + " first";
  if (s->kind == TyKind::Enum)
    fail(at, "a value of an enumeration (" + types.toString(s, &symbols) + ") does not convert to " + lanes + fix);
  if (!s->isArithmetic())
    fail(at, "a value of type " + types.toString(s, &symbols) + " does not convert to " + lanes + ", " + laneName + fix);
  // A floating value of no more bits than the lane's, an integer of no more than its mantissa's (24 for a float, 53 for a
  // double): every value of the type is a lane's exactly.
  unsigned mantissa = lane->bits == 32 ? 24 : 53;
  if (s->kind == TyKind::Float ? s->bits <= lane->bits : sizeOf(s, at) * 8 <= mantissa)
    return convert(scalar, lane, at);
  // Another, only as a constant the lane holds exactly (`v - 0.5`, `v * 2`; not 0.1 or 16777217 as a float).
  std::optional<ConstValue> c = given ? foldConst(given) : std::nullopt;
  if (c && c->kind == ConstValue::Kind::Float)
  {
    if (lane->bits == 64 || std::isnan(c->f) || double(float(c->f)) == c->f)
      return convert(scalar, lane, at);
    char text[64];
    auto written = std::to_chars(text, text + sizeof text, c->f);
    fail(at, "the constant " + std::string(text, written.ptr) + " is no " + laneName + " exactly, so it does not convert to " + lanes + fix);
  }
  if (c && c->kind == ConstValue::Kind::Int)
  {
    bool negative = !s->isUnsigned && c->i < 0;
    uint64_t magnitude = negative ? 0 - uint64_t(c->i) : uint64_t(c->i);
    if (magnitude == 0 || unsigned(std::bit_width(magnitude >> std::countr_zero(magnitude))) <= mantissa)
      return convert(scalar, lane, at);
    fail(at, "the constant " + std::string(negative ? "-" : "") + std::to_string(magnitude) + " is no " + laneName + " exactly, so it does not convert to " +
                 lanes + fix);
  }
  fail(at, "a value of type " + types.toString(s, &symbols) + " does not convert to " + lanes + ", " + laneName + ", without loss" + fix);
}

auto codegen::Emitter::splatLane(Value lane, const Ty* vector, Node* at) -> Value
{
  std::string vt = llType(vector, at), one = newTemp(), all = newTemp();
  append(fn, "  ", one, " = insertelement ", vt, " undef, ", llType(vector->inner, at), " ", lane.text, ", i32 0\n");
  append(fn, "  ", all, " = shufflevector ", vt, " ", one, ", ", vt, " undef, <", decimal(vector->count), " x i32> zeroinitializer\n");
  return {all, vector};
}

auto codegen::Emitter::vectorArithmetic(P op, Value l, Value r, Node* at) -> Value
{
  std::string spelling(punctuatorSpelling(op));
  auto* b = at && at->kind == NodeKind::BinaryExpr ? static_cast<BinaryExpr*>(at) : nullptr;
  Expr* given[2] = {b ? b->lhs : nullptr, b ? b->rhs : nullptr}; // (a compound assignment's too: the left one's value, the right one)
  Value operands[2] = {l, r};
  bool vector[2] = {};
  for (int k = 0; k < 2; ++k)
  {
    const Ty* t = types.unqualified(types.stripRef(operands[k].ty));
    vector[k] = t->kind == TyKind::Vector;
    // A vector an SSE operation gave in another type of its lanes (_mm_unpacklo_epi64's <2 x int64>): as the type the
    // checker gave its operand (__m128i), as an assignment or an argument converts it.
    const Ty* checked = given[k] && given[k]->ty && given[k]->ty->isKnown() ? types.unqualified(types.stripRef(given[k]->ty)) : nullptr;
    if (vector[k] && checked && checked->kind == TyKind::Vector && checked != t && sizeOf(checked, at) == sizeOf(t, at))
      operands[k] = convert(operands[k], checked, at);
  }
  const Ty* lt = types.unqualified(types.stripRef(operands[0].ty)), *rt = types.unqualified(types.stripRef(operands[1].ty));
  const Ty* vt = vector[0] ? lt : rt;
  if (vector[0] && vector[1] && lt != rt)
    fail(at, spelling + " of " + types.toString(lt, &symbols) + " and " + types.toString(rt, &symbols) +
                 ", two vector types, is refused (clang reads the right one's bits as the left one's lanes): convert one first, by its value "
                 "or its bits (an intrinsic: _mm_cvtpd_ps, _mm_castpd_ps ...)");
  const Ty* lane = vt->inner;
  std::string res = newTemp();
  if (!lane || lane->kind != TyKind::Float)
  {
    if ((op != P::Amp && op != P::Pipe && op != P::Caret) || !vector[0] || !vector[1])
      integerVectorNotBuilt(spelling, vt, vector[0] && vector[1] ? nullptr : vector[0] ? rt : lt, at);
    append(fn, "  ", res, " = ", (op == P::Amp ? "and " : op == P::Pipe ? "or " : "xor "), llType(vt, at), " ", operands[0].text, ", ", operands[1].text, "\n");
    return {res, vt};
  }
  if (op != P::Plus && op != P::Minus && op != P::Star && op != P::Slash)
    fail(at, spelling + " on " + types.toString(vt, &symbols) + " is not built: a float vector has + - * / only (clang refuses the others too)");
  for (int k = 0; k < 2; ++k)
    if (!vector[k])
      operands[k] = splatLane(vectorLaneOf(operands[k], given[k], vt, at), vt, at);
  const char* ins = op == P::Plus ? "fadd" : op == P::Minus ? "fsub" : op == P::Star ? "fmul" : "fdiv";
  append(fn, "  ", res, " = ", ins, " ", llType(vt, at), " ", operands[0].text, ", ", operands[1].text, "\n");
  return {res, vt};
}

auto codegen::Emitter::arithmetic(P op, Value l, Value r, Node* at) -> Value
{
  if ((l.ty && types.unqualified(types.stripRef(l.ty))->kind == TyKind::Vector) || (r.ty && types.unqualified(types.stripRef(r.ty))->kind == TyKind::Vector))
    return vectorArithmetic(op, l, r, at);
  // An explicit type's arithmetic (design.md 33): two of one explicit type, or a shift of one by an integer, computed as its
  // underlying type and wrapped to it, typed the explicit type. Never with another type, an explicit bool's never.
  if (explicitType(l.ty) || explicitType(r.ty))
  {
    if (std::string refused = global.enumOperatorRefused(uint32_t(op), l.ty, r.ty); !refused.empty())
      fail(at, refused);
    const Ty* s = explicitType(l.ty) ? explicitType(l.ty) : explicitType(r.ty);
    const Ty* u = enumUnderlying(s);
    const bool shift = op == P::Shl || op == P::Shr;
    Value result = arithmetic(op, convert(l, u, at, true), shift ? r : convert(r, u, at, true), at);
    return convert(convert(result, u, at, true), s, at, true);
  }
  bool lp = l.ty->kind == TyKind::Pointer, rp = r.ty->kind == TyKind::Pointer;
  std::string res = newTemp();
  if (op == P::Plus || op == P::Minus)
  {
    if (lp && rp && op == P::Minus)
    {
      // Only pointers to one type subtract (C++'s [expr.add] 2): `&x - &y` of an int and a long
      // long, or `q - p` of a long long* and an int*, counted a difference in the left's elements
      // (an exact division by its size that is not exact is poison). Imported C keeps C's rule.
      const Ty* li = l.ty->inner ? types.unqualified(l.ty->inner) : nullptr, *ri = r.ty->inner ? types.unqualified(r.ty->inner) : nullptr;
      if (li && ri && li->isKnown() && ri->isKnown() && !types.isDependent(li) && !types.isDependent(ri) && !(currentFile && currentFile->isImported) &&
          li != ri && !(isClass(li) && isClass(ri) && canonicalClass(li, at) == canonicalClass(ri, at)))
        fail(at, "a difference of pointers to different types (" + types.toString(l.ty, &symbols) + " and " + types.toString(r.ty, &symbols) +
                     "): only pointers to one type subtract");
      std::string a = newTemp(), b = newTemp(), d = newTemp();
      append(fn, "  ", a, " = ptrtoint ptr ", l.text, " to i64\n");
      append(fn, "  ", b, " = ptrtoint ptr ", r.text, " to i64\n");
      append(fn, "  ", d, " = sub i64 ", a, ", ", b, "\n");
      append(fn, "  ", res, " = sdiv exact i64 ", d, ", ", decimal(std::max<uint64_t>(1, sizeOf(l.ty->inner, at))), "\n");
      return {res, types.ptrdiffType()};
    }
    if (lp || rp)
    {
      if (rp)
        std::swap(l, r);
      // C++ has no arithmetic on a pointer to void or to a function (no element size): an error,
      // never a `getelementptr inbounds void` LLVM rejects.
      if (!l.ty->inner || l.ty->inner->kind == TyKind::Void || l.ty->inner->kind == TyKind::Function || !l.ty->inner->isKnown())
        unsupported(at, "arithmetic on a pointer to " + (l.ty->inner ? types.toString(l.ty->inner, &symbols) : std::string("?")));
      Value idx = convert(r, types.intType(64), at);
      std::string i = idx.text;
      if (op == P::Minus)
      {
        std::string neg = newTemp();
        append(fn, "  ", neg, " = sub i64 0, ", i, "\n");
        i = neg;
      }
      append(fn, "  ", res, " = getelementptr inbounds ", llType(l.ty->inner, at), ", ptr ", l.text, ", i64 ", i, "\n");
      return {res, l.ty};
    }
  }
  // C++ has no other arithmetic on pointers (`(LPWSTR)&msg` with LPWSTR read as a variable is
  // `LPWSTR & msg`): an error, not an instruction LLVM rejects.
  if (lp || rp)
  {
    std::string spelling(punctuatorSpelling(op));
    unsupported(at, spelling + " on a pointer (" + types.toString(l.ty, &symbols) + " " + spelling + " " + types.toString(r.ty, &symbols) + ")");
  }
  // A shift has its left operand's promoted type, the count converted to it (LLVM shifts two
  // operands of one type), never a type common to both: `position.x >> sideBitShift` with an
  // int32 x and a uint32 count is an arithmetic shift of an int32 (ChunkPosition(TilePosition)).
  // An enum class has no arithmetic of its own (C++'s [expr.arith.conv]: no usual conversions for
  // it): only its overloaded operators, chosen before this.
  if (std::string refused = global.enumOperatorRefused(uint32_t(op), l.ty, r.ty); !refused.empty())
    fail(at, refused);
  const Ty* ct = op == P::Shl || op == P::Shr ? promoted(l.ty) : commonArithmetic(l.ty, r.ty);
  {
    bool outer = operandConversion;
    operandConversion = true;
    l = convert(l, ct, at);
    r = convert(r, ct, at);
    operandConversion = outer;
  }
  bool isFloat = ct->kind == TyKind::Float;
  bool isUnsigned = ct->isUnsigned;
  if (!isFloat && ct->kind != TyKind::Bool && (checksUndefined(at) || checksOverflow(at)))
  {
    std::string t = llType(ct, at);
    unsigned bits = unsigned(sizeOf(ct, at) * 8);
    std::string name = std::string(isUnsigned ? "uint" : "int") + std::to_string(bits);
    if (!isUnsigned && (op == P::Plus || op == P::Minus || op == P::Star) && checksOverflow(at))
    {
      const char* what = op == P::Plus ? "addition" : op == P::Minus ? "subtraction" : "multiplication";
      std::string intrinsic = std::string("@llvm.") + (op == P::Plus ? "sadd" : op == P::Minus ? "ssub" : "smul") + ".with.overflow." + t;
      if (declaredNames.claim(intrinsic))
        append(decls, "declare {", t, ", i1} ", intrinsic, "(", t, ", ", t, ")\n");
      std::string pair = newTemp(), over = newTemp();
      append(fn, "  ", pair, " = call {", t, ", i1} ", intrinsic, "(", t, " ", l.text, ", ", t, " ", r.text, ")\n");
      append(fn, "  ", res, " = extractvalue {", t, ", i1} ", pair, ", 0\n");
      append(fn, "  ", over, " = extractvalue {", t, ", i1} ", pair, ", 1\n");
      undefinedCheck(over, "signed overflow in " + name + " (" + what + ")", at);
      return {res, ct};
    }
    if ((op == P::Slash || op == P::Percent) && checksUndefined(at))
    {
      std::string zero = newTemp();
      append(fn, "  ", zero, " = icmp eq ", t, " ", r.text, ", 0\n");
      undefinedCheck(zero, "a division by zero", at);
      if (!isUnsigned)
      {
        std::string lowest = "-" + std::to_string(uint64_t(1) << (bits - 1));
        std::string isLowest = newTemp(), minusOne = newTemp(), both = newTemp();
        append(fn, "  ", isLowest, " = icmp eq ", t, " ", l.text, ", ", lowest, "\n");
        append(fn, "  ", minusOne, " = icmp eq ", t, " ", r.text, ", -1\n");
        append(fn, "  ", both, " = and i1 ", isLowest, ", ", minusOne, "\n");
        undefinedCheck(both, "signed overflow in " + name + " (division)", at);
        std::string either = newTemp();
        append(fn, "  ", either, " = or i1 ", zero, ", ", both, "\n");
        zero = either;
      }
      // (a hook that returns: the division by 1, never the processor's trap; INT_MIN / -1 gives INT_MIN)
      std::string divisor = newTemp();
      append(fn, "  ", divisor, " = select i1 ", zero, ", ", t, " 1, ", t, " ", r.text, "\n");
      r.text = divisor;
    }
  }
  // A shift count is taken modulo the width, as x86 and AArch64 shift (kovarex, 2026-11-11: "make it supported the way
  // game tests expected"; the arithmetic combinator's `<<` and `>>` of any two signals, and the game's tests of
  // INT32_MIN << INT32_MAX): C++ leaves a count outside 0 to the width minus one undefined, and LLVM's shift gives
  // poison, which an optimized build may fold into anything. A constant count in range needs no mask.
  if ((op == P::Shl || op == P::Shr) && !isFloat)
  {
    uint64_t width = sizeOf(ct, at) * 8;
    bool inRange = !r.text.empty() && std::all_of(r.text.begin(), r.text.end(), [](char c) { return c >= '0' && c <= '9'; }) &&
                   r.text.size() < 4 && std::stoull(r.text) < width;
    if (!inRange)
    {
      std::string masked = newTemp();
      append(fn, "  ", masked, " = and ", llType(ct, at), " ", r.text, ", ", decimal(width - 1), "\n");
      r.text = masked;
    }
  }
  const char* ins = nullptr;
  switch (op)
  {
    case P::Plus: ins = isFloat ? "fadd" : "add"; break;
    case P::Minus: ins = isFloat ? "fsub" : "sub"; break;
    case P::Star: ins = isFloat ? "fmul" : "mul"; break;
    case P::Slash: ins = isFloat ? "fdiv" : isUnsigned ? "udiv" : "sdiv"; break;
    case P::Percent: ins = isFloat ? "frem" : isUnsigned ? "urem" : "srem"; break;
    case P::Amp: ins = "and"; break;
    case P::Pipe: ins = "or"; break;
    case P::Caret: ins = "xor"; break;
    case P::Shl: ins = "shl"; break;
    case P::Shr: ins = isUnsigned ? "lshr" : "ashr"; break;
    default: unsupported(at, "this operator");
  }
  append(fn, "  ", res, " = ", ins, " ", llType(ct, at), " ", l.text, ", ", r.text, "\n");
  return {res, ct};
}

auto codegen::Emitter::compare(P op, Value l, Value r, Node* at) -> Value
{
  // SSE vectors: clang compares them lane by lane, a vector of masks, which is not built (the checker types it bool), rather
  // than a `fcmp` of them used as one bool, which clang refused.
  for (const Value* v : {&l, &r})
    if (const Ty* t = v->ty ? types.unqualified(types.stripRef(v->ty)) : nullptr; t && t->kind == TyKind::Vector)
      fail(at, std::string(punctuatorSpelling(op)) + " on " + types.toString(t, &symbols) +
                   " is not built: clang compares vectors lane by lane, a vector of masks; use an intrinsic (_mm_cmplt_ps, _mm_cmpeq_epi32 ...)");
  // An explicit type compares with its own type only (design.md 33), as its underlying type.
  if (const Ty* ls = explicitType(l.ty), *rs = explicitType(r.ty); ls || rs)
  {
    // One declaring an implicit conversion (`class SurfaceIndex : explicit u32 { implicit operator u32() const; }`, design.md
    // 33) compares with another type as that conversion's value, as a class with one does.
    if (std::string refused = global.enumOperatorRefused(uint32_t(op), l.ty, r.ty); !refused.empty())
      fail(at, refused);
    if (ls != rs)
    {
      const Ty* lt = global.implicitConversionOfExplicitType(ls), *rt = global.implicitConversionOfExplicitType(rs);
      return compare(op, lt ? convert(l, lt, at) : l, rt ? convert(r, rt, at) : r, at);
    }
    const Ty* u = enumUnderlying(ls);
    return compare(op, convert(l, u, at, true), convert(r, u, at, true), at);
  }
  std::string res = newTemp();
  // Pointers to members (== and != only): both as the member pointer's type (nullptr or the
  // literal 0 becomes its null), a data member's offset (-1 when null) or a function.
  if ((l.ty->kind == TyKind::MemberPointer || r.ty->kind == TyKind::MemberPointer) && (op == P::EqEq || op == P::NotEq))
  {
    const Ty* mt = l.ty->kind == TyKind::MemberPointer ? l.ty : r.ty;
    l = convert(l, mt, at);
    r = convert(r, mt, at);
    bool function = mt->inner && mt->inner->kind == TyKind::Function;
    if (function && memberFunctionPointerAdjusts(mt, at))
    {
      // Equal: the same function and adjustment, or both null whatever their adjustments.
      auto [lf, la] = memberFunctionParts(l.text);
      auto [rf, ra] = memberFunctionParts(r.text);
      std::string sameFunction = newTemp(), sameAdjustment = newTemp(), isNull = newTemp(), either = newTemp(), equal = newTemp();
      append(fn, "  ", sameFunction, " = icmp eq ptr ", lf, ", ", rf, "\n");
      append(fn, "  ", sameAdjustment, " = icmp eq i32 ", la, ", ", ra, "\n");
      append(fn, "  ", isNull, " = icmp eq ptr ", lf, ", null\n");
      append(fn, "  ", either, " = or i1 ", isNull, ", ", sameAdjustment, "\n");
      append(fn, "  ", equal, " = and i1 ", sameFunction, ", ", either, "\n");
      if (op == P::EqEq)
        return {equal, types.boolType()};
      append(fn, "  ", res, " = xor i1 ", equal, ", true\n");
      return {res, types.boolType()};
    }
    append(fn, "  ", res, " = icmp ", (op == P::EqEq ? "eq " : "ne "), (function ? std::string("ptr ") : memberOffsetType() + " "), l.text, ", ", r.text, "\n");
    return {res, types.boolType()};
  }
  if (l.ty->kind == TyKind::Pointer || r.ty->kind == TyKind::Pointer || l.ty->kind == TyKind::Nullptr || r.ty->kind == TyKind::Nullptr)
  {
    const Ty* pt = l.ty->kind == TyKind::Pointer ? l.ty : r.ty->kind == TyKind::Pointer ? r.ty : types.pointer(types.voidType());
    // Both pointers: their composite pointer type ([expr.type]/4), the one the other converts to
    // (`this != &other`, a `C*` and a `const C*`, compare as `const C*`).
    if (l.ty->kind == TyKind::Pointer && r.ty->kind == TyKind::Pointer && l.ty != r.ty && l.ty->inner && r.ty->inner)
    {
      // (each side's pointee with the other's qualifiers too: `const Car*` against `Entity*` is
      // a `const Entity*`, the base)
      const Ty* a = l.ty->inner;
      const Ty* b = r.ty->inner;
      const Ty* lq = types.pointer(types.qualified(a, b->isConst, b->isVolatile));
      const Ty* rq = types.pointer(types.qualified(b, a->isConst, a->isVolatile));
      if (impliedPointerConversion(r.ty, lq, at))
        pt = lq;
      else if (impliedPointerConversion(l.ty, rq, at))
        pt = rq;
      else if (const Ty* composite = global.compositePointer(l.ty, r.ty))
        pt = composite; // (`int **` and `const int **`: `const int *const *`, neither's)
    }
    l = convert(l, pt, at);
    r = convert(r, pt, at);
    const char* pred = op == P::EqEq ? "eq" : op == P::NotEq ? "ne" : op == P::Less ? "ult" : op == P::LessEq ? "ule" : op == P::Greater ? "ugt" : "uge";
    append(fn, "  ", res, " = icmp ", pred, " ptr ", l.text, ", ", r.text, "\n");
    return {res, types.boolType()};
  }
  // An enum class compares with its own type only (C++: no usual conversions for it).
  if (!sameEnumeration(l.ty, r.ty))
    if (std::string refused = global.enumOperatorRefused(uint32_t(op), l.ty, r.ty); !refused.empty())
      fail(at, refused);
  const Ty* ct = (l.ty->kind == TyKind::Bool && r.ty->kind == TyKind::Bool) ? types.boolType() : commonArithmetic(l.ty, r.ty);
  {
    bool outer = operandConversion;
    operandConversion = true;
    l = convert(l, ct, at);
    r = convert(r, ct, at);
    operandConversion = outer;
  }
  if (ct->kind == TyKind::Float)
  {
    const char* pred = op == P::EqEq ? "oeq" : op == P::NotEq ? "une" : op == P::Less ? "olt" : op == P::LessEq ? "ole" : op == P::Greater ? "ogt" : "oge";
    append(fn, "  ", res, " = fcmp ", pred, " ", llType(ct, at), " ", l.text, ", ", r.text, "\n");
  }
  else
  {
    bool u = ct->isUnsigned || ct->kind == TyKind::Bool;
    const char* pred = op == P::EqEq ? "eq" : op == P::NotEq ? "ne" : op == P::Less ? (u ? "ult" : "slt") : op == P::LessEq ? (u ? "ule" : "sle")
                     : op == P::Greater ? (u ? "ugt" : "sgt") : (u ? "uge" : "sge");
    append(fn, "  ", res, " = icmp ", pred, " ", llType(ct, at), " ", l.text, ", ", r.text, "\n");
  }
  return {res, types.boolType()};
}

auto codegen::Emitter::emitBranch(const std::string& target) -> void
{
  if (!blockTerminated)
    append(fn, "  br label %", target, "\n");
  blockTerminated = true;
}

auto codegen::Emitter::startBlock(const std::string& name) -> void
{
  append(fn, name, ":\n");
  blockTerminated = false;
  currentBlock = name;
  coverRegion = -1; // (--coverage: control may come here from elsewhere, so a new region)
}

auto codegen::Emitter::startBody() -> void
{
  if (!sh.sanitizeAddress)
    return;
  std::string body = newLabel("body");
  emitBranch(body);
  startBlock(body);
}

auto codegen::Emitter::callValue(CallExpr* c, const std::string& sret) -> Value
{
  Expr* callee = c->callee;
  if (callee->kind == NodeKind::NameExpr)
  {
    auto* n = static_cast<NameExpr*>(callee);
    Decl* d = n->resolved;
    // A C header's macro of a function that returns twice (MSVC's setjmp.h: `#define setjmp _setjmp`, which the import
    // makes `const auto setjmp = _setjmp;`): a call of the function itself, as C's preprocessor makes it. Through the
    // constant's pointer the call would be a plain one, not returns_twice, and on Windows without its caller's frame
    // (useFunction's setjmp).
    if (d && d->kind == NodeKind::VariableDecl)
    {
      Decl* target = d; // (through the macros of macros it names, as `#define setjmp _setjmp` with `#define _setjmp ...`)
      NameExpr* named = nullptr; // (target as the last constant names it)
      for (int depth = 0; depth < 8 && target && target->kind == NodeKind::VariableDecl; ++depth)
      {
        auto* v = static_cast<VariableDecl*>(target);
        named = v->file && v->file->isImported && v->init && v->init->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(v->init) : nullptr;
        target = named ? named->resolved : nullptr;
      }
      if (target && target->kind == NodeKind::FunctionDecl && cReturnsTwice(static_cast<FunctionDecl*>(target)))
        d = target;
      // A header's macro of an intrinsic (winnt.h's `#define MemoryBarrier _mm_mfence`, MSVC's of __faststorefence,
      // `#define YieldProcessor _mm_pause`): the intrinsic's own IR, as C's preprocessor makes the call one of the
      // intrinsic, which is no function a library defines. Through the constant's pointer the program needed one of its
      // name: OpenSSL's Windows link failed on _mm_mfence (threads_win.c's CRYPTO_THREAD_run_once).
      else if (target && target->kind == NodeKind::FunctionDecl && target->file && target->file->isImported)
      {
        if (std::optional<Value> v = sseBuiltin(named, c))
          return *v;
        if (std::optional<Value> v = msvcBuiltin(named, c))
          return *v;
        if (std::optional<Value> v = gccBuiltin(named, c))
          return *v;
      }
    }
    if (d && d->kind == NodeKind::FunctionDecl)
      if (int which = global.intrinsicOf(static_cast<FunctionDecl*>(d)))
        return enumIntrinsic(which, c);
    if (!d && n->name.qualified() && n->name.last().special == 2 && P(n->name.last().opToken) == P::Assign && c->args.size() == 1)
    {
      // `super::operator=(other)` of a class declaring none: its implicit assignment, as the
      // walker typed it, on this object (`this->super::operator=(other)`).
      const Ty* q = qualifierOf(n);
      q = q ? types.unqualified(types.stripRef(q)) : nullptr;
      if (!q || !isClass(q) || !currentClassTy)
        unsupported(c, "operator= qualified with no class of this object");
      return implicitAssignment(thisPointer(c), currentClassTy, canonicalClass(q, c), c->args[0], c);
    }
    if (d && d->kind == NodeKind::FunctionDecl && d->file && d->file->isImported)
    {
      // An intrinsic declared by intrin.h (its static inline body is not emitted, or there is
      // none): the code generator's own IR.
      if (std::optional<Value> v = sseBuiltin(n, c))
        return *v;
      if (std::optional<Value> v = msvcBuiltin(n, c))
        return *v;
      if (std::optional<Value> v = gccBuiltin(n, c))
        return *v;
    }
    if (d && d->kind == NodeKind::FunctionDecl)
    {
      auto* f = static_cast<FunctionDecl*>(d);
      std::string thisArg;
      const Ty* classTy = nullptr;
      if (Decl* owner = global.owningClass(f); owner && !(f->flags & DF_Static))
      {
        if (!currentClassTy)
          unsupported(c, "a method call outside a method");
        thisArg = thisPointer(c);
        classTy = isClass(currentClassTy) ? currentClassTy : enumInstance(currentClassTy); // (`isNorth()` in another method of S<T>::Dir)
        // `Right::get()`, `Chain<Tail...>::count()` in Chain<Head, Tail...>: this->Right::get().
        // (`Overloads::width(2.5)` of `using Base<Ts>::width...;`: the instance the walk chose, CallExpr::calleeClass,
        // Base<f64>, reached through the qualifier's class, not the qualifier's first instance of Base)
        const Ty* chosen = owner->kind == NodeKind::ClassDecl && classTy ? calleeInstance(c, c) : nullptr;
        if (const Ty* qualifier = owner->kind == NodeKind::ClassDecl && classTy ? implicitThisQualifier(n, c) : nullptr)
        {
          std::string addr;
          if (!chosen)
            moveToQualifier(classTy, thisArg, f, qualifier, c);
          else if (qualifier != canonicalClass(classTy, c) && baseAddress(classTy, qualifier, thisArg, addr, c))
          {
            thisArg = addr;
            classTy = qualifier;
          }
        }
        if (chosen)
          moveToQualifier(classTy, thisArg, f, chosen, c);
        if (owner->kind == NodeKind::ClassDecl && classTy && classDef(owner, c) != classDef(classTy->decl, c))
        {
          // Inherited method: find the base subobject of the right class.
          const Ty* base = baseInstantiation(classTy, owner, c);
          std::string addr;
          if (base && baseAddress(classTy, base, thisArg, addr, c))
          {
            thisArg = addr;
            classTy = base;
          }
        }
      }
      std::string indirect;
      if (classTy && isClass(classTy) && !n->name.qualified() && !thisArg.empty()) // (a qualified call is no virtual one: [class.virtual] 16)
        if (int slot = slotOf(classTy, f, c); slot >= 0)
          indirect = virtualCallee(thisArg, classTy, slot, c);
      if (!classTy && (f->flags & DF_Static) && !(f->flags & DF_Friend) && n->name.parts.size() == 1 && !n->name.typeQualifier && currentClassTy && isClass(currentClassTy))
        if (Decl* owner = global.owningClass(f); owner && owner->kind == NodeKind::ClassDecl)
        {
          // `listOptions()` inside Item<Mode>: a static member of the class being emitted (or
          // of a base), with that instantiation's arguments. (Not `decltype(wide)::code()`, whose class is the one decltype
          // names, below: in a member of Pair<i8, i16> it called Pair<i8, i16>::code for a Pair<i32, i64> until 2026-12-02,
          // silently. Nor a hidden friend, which is no member: its instance is the one the arguments
          // name, below. Until 2026-12-21 a member of View<char16_t> called View<char16_t>'s friend for a View<char>, silently.)
          if (classDef(owner, c) == classDef(currentClassTy->decl, c))
            classTy = currentClassTy;
          else if (const Ty* chosen = calleeInstance(c, c))
            classTy = instantiationIn(chosen, owner, c); // (of several instances' functions, the walk's: CallExpr::calleeClass)
          else if (const Ty* base = baseInstantiation(currentClassTy, owner, c))
            classTy = base;
        }
      if (!classTy && (f->flags & DF_Static) && (n->name.parts.size() > 1 || n->name.typeQualifier) && global.owningClass(f))
      {
        // `Box<T>::get()`: the instantiation comes from the qualifier; `decltype(p)::code()` from the class decltype names
        // (until 2026-12-02 the template's function without its arguments, "emitting Pair::code of the class template Pair
        // without its argument A").
        const Ty* q = qualifierOf(n);
        q = q ? types.unqualified(types.stripRef(q)) : nullptr;
        // `T::computeHash(args...)` with T a class deriving from the template that declares it
        // (ComplexExpressionWithOperation<BasisNoise> from ComplexExpression<BasisNoise, 2, 6>):
        // the member of that base instance, with its arguments.
        auto instance = [&](const Ty* t) { return t && isClass(t) && ofInstance(t); };
        const Ty* declaring = q && isClass(q) ? instantiationIn(q, global.owningClass(f), c) : nullptr;
        // (`Overloads<i32, f64>::size(2.5)` of `using Base<Ts>::size...;`: Base<f64>'s, the instance the walk chose
        // (CallExpr::calleeClass), where the qualifier's first instance of Base gave Base<i32>'s, silently)
        if (const Ty* chosen = calleeInstance(c, c))
          declaring = instantiationIn(chosen, global.owningClass(f), c);
        if (instance(declaring))
          classTy = declaring;
        else if (instance(q))
          classTy = canonicalClass(q, c);
        else if (enumInstance(q))
          classTy = enumInstance(q); // `S<short>::Dir::fromStr(text)`
      }
      // The library's move(x), forward(x) and asConst(x) (GlobalScope::callIntrinsicOf, by declaration):
      // identity casts (lref -> rref in the type system, but both are just a pointer in LLVM IR).
      if (!classTy && c->args.size() == 1 && c->templateArgs().size() != f->templateParams.size() &&
          global.callIntrinsicOf(f) != GlobalScope::CallIntrinsic::None)
      {
        std::string addr = lvalue(c->args[0]);
        const Ty* argTy = c->args[0]->ty;
        if (argTy) argTy = types.stripRef(argTy);
        return {addr, argTy ? argTy : types.unknown(), false};
      }
      if (!classTy && (f->flags & DF_Friend) && (f->flags & DF_Static))
      {
        classTy = calleeInstance(c, c); // (the friend of one of several instances: the walk's)
        if (!classTy)
          classTy = friendClass(f, argTypesOf(c->args), c); // `unwrap(holder)`: Holder<int>'s friend
      }
      return callFunction(f, calleeArgs(f, classTy, c, c), classTy, thisArg, sret, c->args, c, indirect);
    }
    if (!d)
      if (std::optional<Value> v = vaBuiltin(n, c))
        return *v;
    if (!d)
      if (std::optional<Value> v = sseBuiltin(n, c))
        return *v;
    if (!d)
      if (std::optional<Value> v = atomicBuiltin(n, c))
        return *v;
    if (!d)
      if (std::optional<Value> v = overflowBuiltin(n, c))
        return *v;
    if (!d)
      if (std::optional<Value> v = genericBuiltin(n, c))
        return *v;
    if (!d)
      if (std::optional<Value> v = cpuidMacro(n, c))
        return *v;
    if (!d || d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl ||
        (d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isType) || // `func(a, b)` with a function as a constant parameter: a call
        (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)))
    {
      const Ty* t = c->ty;
      if (!t || !t->isKnown())
      {
        // Try to derive the type from the resolved declaration.
        if (d && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl))
        {
          NamedType tmp{};
          tmp.kind = NodeKind::NamedType;
          tmp.name = n->name;
          TemplateArgs none;
          t = global.typeOfAstIn(&tmp, typingContext(), currentArgs ? *currentArgs : none);
          if (t) t = types.unqualified(types.stripRef(t));
          if (!t || !t->isKnown())
            t = d->kind == NodeKind::EnumDecl ? types.enumType(d) : types.classType(static_cast<ClassDecl*>(d), {});
        }
        else if (d && (d->kind == NodeKind::UsingAliasDecl || d->kind == NodeKind::TemplateParamDecl))
        {
          t = declType(d);
          if (t) t = types.unqualified(types.stripRef(t));
        }
        if (!t || !t->isKnown())
          unsupported(c, "a call that did not resolve");
      }
      if (Expr* operand = castByName(c, t))
        return valueByCast(c, operand);
      if (t->isReference() && c->args.size() == 1)
        unsupported(c, "a call that did not resolve");
      if (t->isReference())
        fail(c, "a " + types.toString(t, &symbols) + " made of " + (c->args.empty() ? "no value" : "several values") + ": a reference is bound to one object");
      if (isClass(t))
      {
        std::string addr = sret.empty() ? newObjectSlot(t, c) : sret;
        directInitialize(addr, t, c->args, false, c, true); // `Widths({{120, 0}})`: the list is the constructor's argument
        if (sret.empty())
          statementTemps.push_back({addr, t});
        return {addr, t, sret.empty()};
      }
      if (isLambda(t))
        return constructClosure(t, c->args, sret, c);
      if (enumConstructs(t, c->args))
        return constructedEnum(t, c->args, c); // `Dir()`, `Dir(1, 2)`, `Dir(input)`: a kpp enum's constructor (kovarex, 2026-11-11)
      if (c->args.size() == 1 && isPackExpansion(c->args[0]))
      {
        // `T(forward<Args>(args)...)` with a scalar T: the pack's one element, re-typed for it.
        Expr* pattern = static_cast<UnaryExpr*>(c->args[0])->operand;
        size_t count = packElementCount(pattern, c);
        if (count == 0)
          return scalarZero(t, c);
        if (count != 1)
          unsupported(c, "a scalar built from a pack of several elements");
        Value v;
        forEachPackElement(pattern, c, [&](size_t) { v = explicitConvert(rvalue(pattern), t, c); });
        return v;
      }
      if (c->args.size() == 1)
        return explicitConvert(rvalue(c->args[0]), t, c); // `uintptr_t(&x)` is the cast `(uintptr_t)&x`
      if (c->args.empty())
        return scalarZero(t, c);
      unsupported(c, "this functional cast");
    }
  }
  else if (callee->kind == NodeKind::MemberExpr)
  {
    auto* m = static_cast<MemberExpr*>(callee);
    if (!m->member.empty() && m->member.last().special == 1)
    {
      // Explicit destructor call.
      std::string addr;
      const Ty* objectTy;
      if (m->op == P::Arrow)
      {
        Value p = arrowOperand(rvalue(m->base), c);
        if (p.ty->kind != TyKind::Pointer)
          unsupported(c, "-> on something that is not a pointer");
        addr = p.text;
        objectTy = p.ty->inner;
      }
      else
      {
        Value o = rvalue(m->base);
        addr = o.text;
        objectTy = o.ty;
      }
      // A closure's (`p->~C()` with C a lambda's type, as std::destroyAt and std::Optional call it): its captures held by
      // copy, as when it goes out of scope. Until 2026-11-30 nothing, silently (Unreal's TTaskDelegate destroyed a lambda
      // holding a TDeleter so, which never finalized its task).
      if (isLambda(objectTy))
        destroy(addr, objectTy, c);
      if (isClass(objectTy))
      {
        // `p->~Base()` is a virtual call, `p->Base::~Base()` runs that destructor on that part.
        const Ty* qualifier = destructorQualifier(m, objectTy, c);
        if (std::string moved; qualifier && qualifier != canonicalClass(objectTy, c))
        {
          if (!baseAddress(objectTy, qualifier, addr, moved, c))
            unsupported(c, "a destructor of " + types.toString(qualifier, &symbols) + ", which is no base of " + types.toString(objectTy, &symbols));
          addr = moved;
          objectTy = qualifier;
        }
        destroy(addr, objectTy, c, !qualifier);
      }
      return {"", types.voidType()};
    }
    if (m->member.parts.size() == 1 && m->member.last().special == 2 && P(m->member.last().opToken) == P::LParen && isLambda(m->ty))
    {
      // `runTest.operator()<CraftingMachine>(name)`: a call of the lambda, its template arguments
      // on the call as the type checker recorded them.
      Value closure;
      if (m->op == P::Arrow)
      {
        Value p = arrowOperand(rvalue(m->base), c);
        if (p.ty->kind != TyKind::Pointer)
          unsupported(c, "-> on something that is not a pointer");
        closure = {p.text, p.ty->inner};
      }
      else
        closure = rvalue(m->base);
      return callClosure(closure, c->args, sret, c);
    }
    if ((!m->resolved || m->resolved->kind != NodeKind::FunctionDecl) && !m->member.empty() && m->member.last().special == 2 &&
        P(m->member.last().opToken) == P::Assign && c->args.size() == 1)
    {
      // `this->CollisionMask::operator=(other)` of a class declaring none: its implicit
      // assignment, member by member, of the base the name is qualified with; the object.
      std::string addr;
      const Ty* objectTy;
      if (m->op == P::Arrow)
      {
        Value p = arrowOperand(rvalue(m->base), c);
        if (p.ty->kind != TyKind::Pointer)
          unsupported(c, "-> on something that is not a pointer");
        addr = p.text;
        objectTy = p.ty->inner;
      }
      else
      {
        Value o = rvalue(m->base);
        addr = o.text;
        objectTy = o.ty;
      }
      objectTy = types.unqualified(types.stripRef(objectTy));
      if (!isClass(objectTy))
        unsupported(c, "operator= on a non-class object");
      const Ty* target = objectTy;
      if (const Ty* q = memberQualifier(m, objectTy, c))
        target = q;
      return implicitAssignment(addr, objectTy, target, c->args[0], c);
    }
    if (m->resolved && m->resolved->kind == NodeKind::FunctionDecl)
    {
      auto* f = static_cast<FunctionDecl*>(m->resolved);
      std::string thisArg;
      const Ty* objectTy = nullptr;
      if (!(f->flags & DF_Static))
      {
        if (m->op == P::Arrow)
        {
          Value p = arrowOperand(rvalue(m->base), c);
          if (p.ty->kind != TyKind::Pointer)
            unsupported(c, "-> on something that is not a pointer");
          thisArg = p.text;
          objectTy = p.ty->inner;
        }
        else if (const Ty* bt = m->base->ty ? types.stripRef(m->base->ty) : nullptr; bt && bt->kind == TyKind::Enum && !(f->flags & DF_Const))
        {
          // A method of an enum that is not const changes the value it is called on, as a class's changes its object: `this`
          // is that value's place (a temporary's for a value). Until 2026-11-11 every call passed a copy, and `d.turn()` left
          // d as it was, silently (kpp/enum_method_changes_the_value_it_is_called_on).
          thisArg = lvalue(m->base);
          objectTy = bt;
        }
        else
        {
          Value o = rvalue(m->base);
          if (isClass(o.ty))
          {
            thisArg = o.text;
            objectTy = o.ty;
          }
          else if (o.ty && types.stripRef(o.ty)->kind == TyKind::Enum)
          {
            // A const method of an enum: `this` is the value, passed by its address (a copy's).
            const Ty* et = types.stripRef(o.ty);
            std::string slot = "%v" + std::to_string(temp++);
            append(allocas, "  ", slot, " = alloca ", llType(et, c), "\n");
            append(fn, "  store ", llType(et, c), " ", o.text, ", ptr ", slot, "\n");
            thisArg = slot;
            objectTy = et;
          }
          else
            unsupported(c, "a method call on a non-class object");
        }
        if (isClass(objectTy))
        {
          objectTy = canonicalClass(objectTy, c);
          Decl* owner = global.owningClass(f);
          // A qualifier whose instance of the method's class is not the object's own: `this.TBase::height()` in
          // Icon<Icon<Base, true>>, TBase another instance of the object's class template, or a class deriving from one.
          // Until 2026-12-06 that call took the object's own instance's method, as an unqualified one does: the method
          // called itself without end (OpenTTD's DropDownIcon<DropDownIcon<...>>::Height, the game ending without a word
          // when a toolbar menu of companies opened).
          const Ty* qualifier = owner ? memberQualifier(m, objectTy, c) : nullptr;
          const Ty* qualified = qualifier ? instantiationIn(qualifier, owner, c) : nullptr;
          const auto isBase = [&](const Ty* of)
          {
            std::vector<std::pair<std::string, uint32_t>> path;
            return of && basePath(objectTy, of, path, c);
          };
          // `robot.Other::get()` where Robot has no base Other: Robot has no such member. Until 2026-12-24 Other's function ran on the
          // robot, SILENTLY (its data members read from the robot's), and one of a class template's instance was a name that nothing
          // defined (spec classes/member_function_of_a_class_that_is_no_base_is_error). One that Other has from a base of Robot's is that
          // base's, as clang takes it (spec classes/member_function_of_a_base_that_both_have_named_through_the_other_class).
          if (qualifier && !isBase(qualifier) && !isBase(qualified))
          {
            const std::string of = types.toString(qualifier, &symbols);
            fail(c, types.toString(objectTy, &symbols) + " has no member " + of + writtenName(f).substr(writtenName(owner).size()) + ": " + of +
                      " is none of its bases");
          }
          if (owner && (classDef(owner, c) != static_cast<ClassDecl*>(objectTy->decl) || (qualified && qualified != objectTy)))
          {
            // `r.Hook<Robot, TagB>::getId()`: the instance of the method's class template that
            // the qualifier is or derives from, not the first instance among the bases; `o.width(2.5)` of `using
            // Base<Ts>::width...;`, the instance the walk chose (CallExpr::calleeClass), reached through the qualifier.
            const Ty* chosen = calleeInstance(c, c);
            const Ty* base = chosen ? instantiationIn(chosen, owner, c) : qualified;
            if (!base)
              base = baseInstantiation(objectTy, owner, c);
            std::string addr;
            // (`b.Right::get()` with Base under both Left and Right: Right's Base, through Right.)
            if (base && qualifier && qualifier != objectTy && qualifier != base && baseAddress(objectTy, qualifier, thisArg, addr, c))
            {
              thisArg = addr;
              objectTy = qualifier;
            }
            if (base && chosen && chosen != objectTy && chosen != base && baseAddress(objectTy, chosen, thisArg, addr, c))
            {
              thisArg = addr;
              objectTy = chosen;
            }
            if (base && baseAddress(objectTy, base, thisArg, addr, c))
            {
              thisArg = addr;
              objectTy = base;
            }
          }
        }
        else
          objectTy = enumInstance(objectTy); // an enum: no bases; of a class template's, its instance's arguments
      }
      else if (m->base)
      {
        // A static member's call evaluates its object for what it does, as any member access does ([expr.ref] 1), before
        // the arguments: `get().f()` calls get(), `Noisy().f()` builds and destroys its temporary. Until 2026-11-30 only its
        // type was taken, so get() was never called, silently. (An object whose evaluation does nothing is left alone.)
        if (mayWrite(m->base))
        {
          if (m->op == P::Arrow)
            arrowOperand(rvalue(m->base), c);
          else
            rvalue(m->base);
        }
        const Ty* bt = types.stripRef(m->base->ty);
        if (bt && bt->kind == TyKind::Pointer)
          bt = bt->inner;
        if (isClass(bt))
        {
          objectTy = canonicalClass(bt, c);
          // `object.staticType()` with staticType a static member of a base class template
          // (ComplexExpression<WithOperation<7, 2, 0>, 2, 0>): that base instance's member,
          // as for a call through the derived class's name.
          Decl* owner = global.owningClass(f);
          // (A qualifier naming another instance of the object's own class template, `this.TBase::depth()` in
          // Icon<Icon<Base, true>>: that instance's function, as for a method; until 2026-12-06 the object's own, silently.)
          const Ty* qualifier = owner ? memberQualifier(m, objectTy, c) : nullptr;
          const Ty* qualified = qualifier ? instantiationIn(qualifier, owner, c) : nullptr;
          if (owner && (classDef(owner, c) != static_cast<ClassDecl*>(objectTy->decl) || (qualified && qualified != objectTy)))
          {
            // `m.Pair<2, short>::make()` with the bases Pair<2, char> and Pair<2, short>: the instance the qualifier
            // is or derives from, as for a method (the first instance among the bases was called, silently).
            if (const Ty* chosen = calleeInstance(c, c))
              qualified = instantiationIn(chosen, owner, c); // (`o.size(2.5)` of `using Base<Ts>::size...;`: CallExpr::calleeClass, a base of the qualifier's)
            if (qualified)
              objectTy = qualified;
            else if (const Ty* base = baseInstantiation(objectTy, owner, c))
              objectTy = base;
          }
        }
      }
      std::string indirect;
      if (objectTy && isClass(objectTy) && !thisArg.empty() && m->member.parts.size() == 1)
        if (int slot = slotOf(objectTy, f, c); slot >= 0)
          indirect = virtualCallee(thisArg, objectTy, slot, c);
      return callFunction(f, calleeArgs(f, objectTy, c, c), objectTy, thisArg, sret, c->args, c, indirect);
    }
  }
  // `(obj.*pmf)(args)` / `(p->*pmf)(args)`: a call through a pointer to a member function, the
  // object first.
  {
    Expr* inner = callee;
    while (inner && inner->kind == NodeKind::ParenExpr)
      inner = static_cast<ParenExpr*>(inner)->inner;
    if (inner && inner->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(inner)->isKeyword &&
        (P(static_cast<BinaryExpr*>(inner)->op) == P::DotStar || P(static_cast<BinaryExpr*>(inner)->op) == P::ArrowStar))
    {
      auto* b = static_cast<BinaryExpr*>(inner);
      const Ty* mp = b->rhs && b->rhs->ty ? types.stripRef(b->rhs->ty) : nullptr;
      if (mp && mp->kind == TyKind::MemberPointer && mp->inner && mp->inner->kind == TyKind::Function)
      {
        Value o = P(b->op) == P::ArrowStar ? arrowOperand(rvalue(b->lhs), c) : rvalue(b->lhs);
        std::string object = o.text;
        // The object as the pointer's class: an object of a class derived from it moves to that base.
        const Ty* objectTy = P(b->op) == P::ArrowStar ? (o.ty && o.ty->kind == TyKind::Pointer ? o.ty->inner : nullptr) : types.stripRef(o.ty);
        const Ty* memberOf = mp->args.empty() ? nullptr : withCurrentArgs(mp->args[0]);
        if (isClass(objectTy) && isClass(memberOf) && classKey(objectTy) != classKey(memberOf))
          baseAddress(objectTy, memberOf, o.text, object, c);
        Value fp = rvalue(b->rhs);
        if (memberFunctionPointerAdjusts(mp, c))
        {
          // `this` moved by the pointer's adjustment (a base's function at an offset in the class).
          auto [function, adjustment] = memberFunctionParts(fp.text);
          std::string wide = newTemp(), moved = newTemp();
          append(fn, "  ", wide, " = sext i32 ", adjustment, " to i64\n");
          append(fn, "  ", moved, " = getelementptr i8, ptr ", object, ", i64 ", wide, "\n");
          return callIndirect(function, mp->inner, moved, c->args, sret, c);
        }
        return callIndirect(fp.text, mp->inner, object, c->args, sret, c);
      }
    }
  }
  // Call through a closure or a function pointer.
  Value fnValue = rvalue(callee);
  if (isLambda(fnValue.ty))
    return callClosure(fnValue, c->args, sret, c);
  if (isClass(fnValue.ty))
  {
    Value called = operatorCall(fnValue, "operator()", c->args, c, false, sret); // a functor: object(args)
    if (called.ty)
      return called;
    // A conversion to a pointer or a reference to a function: `fn(4)`.
    const Ty* through = global.surrogateFunction(callee->ty ? withCurrentArgs(callee->ty) : fnValue.ty, argTypesOf(c->args));
    if (!through)
      missingOperator(c, fnValue.ty, "operator()");
    Value target = convert(fnValue, through, c);
    const Ty* ft = types.unqualified(types.stripRef(through));
    return callIndirect(target.text, ft->kind == TyKind::Pointer ? types.unqualified(ft->inner) : ft, "", c->args, sret, c);
  }
  const Ty* ft = fnValue.ty->kind == TyKind::Pointer ? fnValue.ty->inner : fnValue.ty;
  if (!ft || ft->kind != TyKind::Function)
    unsupported(c, "a call that did not resolve to a function (the callee has type " + types.toString(fnValue.ty, &symbols) + ")");
  return callIndirect(fnValue.text, ft, "", c->args, sret, c);
}

auto codegen::Emitter::callIndirect(const std::string& fnText, const Ty* ft, const std::string& thisArg, Span<Expr*> callArgs, const std::string& sret, Node* c) -> Value
{
  if (ft->isCConvention())
  {
    if (!thisArg.empty())
      unsupported(c, "a call of C's calling convention through a pointer to a member function");
    return callIndirectC(fnText, ft, callArgs, sret, c);
  }
  Signature s;
  const Ty* ret = ft->inner;
  if (returnsInMemory(ret))
  {
    s.hasSret = true;
    s.returnType = "void";
  }
  else if (!ret || !ret->isKnown())
    s.returnType = "ptr";
  else
    s.returnType = ret->isReference() ? "ptr" : llType(ret, c);
  std::string args, resultAddr;
  if (!thisArg.empty())
  {
    args = "ptr " + thisArg;
    s.paramTypes.push_back("ptr");
  }
  // A result returned in memory into a slot of its own is a temporary the statement owns, destroyed with its others,
  // as callFunction's is (until 2026-11-23 never: `sink((obj->*pmf)())`, `fp();` and `sink(fp())` leaked the result,
  // the game's typed Lua reads returning a PropertyTree or a String, found by LeakSanitizer).
  bool resultTemp = false;
  if (s.hasSret)
  {
    resultTemp = sret.empty();
    resultAddr = resultTemp ? newObjectSlot(ret, c) : sret;
    append(args, (args.empty() ? "" : ", "), std::string("ptr "), resultAddr);
    s.paramTypes.push_back("ptr");
  }
  size_t position = 0;
  std::vector<std::string> passed; // (handOverArguments)
  auto addArgument = [&](Expr* arg)
  {
    const Ty* pt = position < ft->args.size() ? ft->args[position] : nullptr;
    // (a char, short or bool extended: the callee may be C's, which reads the whole register)
    passed.push_back(argumentText(pt, arg, c));
    std::string text = withNarrowExtension(pt, passed.back());
    append(args, (args.empty() ? "" : ", "), text);
    ++position;
  };
  for (Expr* arg : callArgs)
  {
    if (isPackExpansion(arg))
    {
      Expr* pattern = static_cast<UnaryExpr*>(arg)->operand;
      forEachPackElement(pattern, c, [&](size_t) { addArgument(pattern); });
    }
    else
      addArgument(arg);
  }
  if (!ft->variadic && position > ft->args.size())
    tooManyArguments(c, position, ft->args.size());
  for (const Ty* pt : ft->args)
    s.paramTypes.push_back(parameterType(pt, c));
  s.variadic = ft->variadic;
  handOverArguments(passed);
  std::string sig = signatureText(s);
  if (s.returnType == "void")
  {
    emitCall("", sig + " " + fnText + "(" + args + ")");
    if (resultTemp)
      statementTemps.push_back({resultAddr, ret}); // not before: a call that throws built no result to destroy
    if (s.hasSret)
      return {resultAddr, ret, sret.empty()};
    return {"", types.voidType()};
  }
  std::string r = newTemp();
  emitCall(r + " = ", sig + " " + fnText + "(" + args + ")");
  return {r, ret, false};
}

auto codegen::Emitter::vaBuiltin(NameExpr* n, CallExpr* c) -> std::optional<Value>
{
  if (n->name.parts.size() != 1)
    return std::nullopt;
  std::string name = sym(n->name.parts[0].symbol);
  // SysV's va_list (the imported headers' __kpp_va_list, main.cpp's vaListForSysV) is an array of
  // one register save area, which the intrinsics and va_arg take the address of: a local's own,
  // a parameter's (decayed to a pointer, as C passes one on) the pointer it holds.
  auto sysvList = [&](Expr* e)
  {
    const Ty* lt = e->ty ? types.unqualified(types.stripRef(e->ty)) : nullptr;
    if (lt && lt->kind == TyKind::Pointer)
      return rvalue(e).text;
    return lvalue(e);
  };
  if (name == "va_arg" && c->args.size() == 2 && c->args[1]->kind == NodeKind::SizeofExpr && c->ty && sh.target.arm64() && !sh.target.mac())
  {
    // `va_arg(list, T)` on Linux's AAPCS64, lowered as clang lowers it: the va_list is { ptr __stack,
    // ptr __gr_top, ptr __vr_top, i32 __gr_offs, i32 __vr_offs }. An integer (a pointer, an
    // enumeration) comes from the general registers' save area while __gr_offs is negative (8 bytes
    // each, 16 for one aligned to 16), a float or double from the vector registers' (16 bytes each,
    // __vr_offs), any other from the stack, in 8-byte steps (16-aligned for one aligned to 16).
    const Ty* t = withCurrentArgs(types.unqualified(types.stripRef(c->ty)));
    if (isAggregate(t) || t->kind == TyKind::Vector)
      unsupported(c, "va_arg of a struct or vector on " + sh.target.triple);
    std::string list = sysvList(c->args[0]);
    uint64_t size = sizeOf(t, c), align = alignOf(t, c);
    bool fp = t->kind == TyKind::Float;
    if (fp && size > 8)
      unsupported(c, "va_arg of a long double on " + sh.target.triple);
    uint64_t step = fp ? 16 : (size + 7) / 8 * 8;
    std::string offsetAddr = newTemp(), offset = newTemp(), negative = newTemp();
    std::string tryL = newLabel("vaarg.try"), regL = newLabel("vaarg.reg"), memL = newLabel("vaarg.mem"), endL = newLabel("vaarg.end");
    append(fn, "  ", offsetAddr, " = getelementptr inbounds i8, ptr ", list, ", i64 ", (fp ? "28" : "24"), "\n");
    append(fn, "  ", offset, " = load i32, ptr ", offsetAddr, "\n");
    append(fn, "  ", negative, " = icmp slt i32 ", offset, ", 0\n");
    append(fn, "  br i1 ", negative, ", label %", tryL, ", label %", memL, "\n");
    startBlock(tryL);
    std::string from = offset;
    if (!fp && align > 8)
    {
      std::string up = newTemp();
      from = newTemp();
      append(fn, "  ", up, " = add i32 ", offset, ", 15\n");
      append(fn, "  ", from, " = and i32 ", up, ", -16\n");
    }
    std::string nextOffset = newTemp(), fits = newTemp();
    append(fn, "  ", nextOffset, " = add i32 ", from, ", ", decimal(step), "\n");
    append(fn, "  store i32 ", nextOffset, ", ptr ", offsetAddr, "\n");
    append(fn, "  ", fits, " = icmp sle i32 ", nextOffset, ", 0\n");
    append(fn, "  br i1 ", fits, ", label %", regL, ", label %", memL, "\n");
    startBlock(regL);
    std::string topAddr = newTemp(), top = newTemp(), from64 = newTemp(), inRegister = newTemp();
    append(fn, "  ", topAddr, " = getelementptr inbounds i8, ptr ", list, ", i64 ", (fp ? "16" : "8"), "\n");
    append(fn, "  ", top, " = load ptr, ptr ", topAddr, "\n");
    append(fn, "  ", from64, " = sext i32 ", from, " to i64\n");
    append(fn, "  ", inRegister, " = getelementptr inbounds i8, ptr ", top, ", i64 ", from64, "\n");
    std::string regEnd = currentBlock;
    emitBranch(endL);
    startBlock(memL);
    std::string stack = newTemp(), next = newTemp();
    append(fn, "  ", stack, " = load ptr, ptr ", list, "\n");
    std::string inMemory = stack;
    if (align > 8)
    {
      std::string bits = newTemp(), up = newTemp(), aligned = newTemp();
      inMemory = newTemp();
      append(fn, "  ", bits, " = ptrtoint ptr ", stack, " to i64\n");
      append(fn, "  ", up, " = add i64 ", bits, ", 15\n");
      append(fn, "  ", aligned, " = and i64 ", up, ", -16\n");
      append(fn, "  ", inMemory, " = inttoptr i64 ", aligned, " to ptr\n");
    }
    append(fn, "  ", next, " = getelementptr inbounds i8, ptr ", inMemory, ", i64 ", decimal((size + 7) / 8 * 8), "\n");
    append(fn, "  store ptr ", next, ", ptr ", list, "\n");
    std::string memEnd = currentBlock;
    emitBranch(endL);
    startBlock(endL);
    std::string address = newTemp();
    append(fn, "  ", address, " = phi ptr [ ", inRegister, ", %", regEnd, " ], [ ", inMemory, ", %", memEnd, " ]\n");
    return load(address, t, c);
  }
  if (name == "va_arg" && c->args.size() == 2 && c->args[1]->kind == NodeKind::SizeofExpr && c->ty && !sh.target.windows() && !sh.target.arm64())
  {
    // `va_arg(list, T)` on SysV x86-64, lowered as clang lowers it, not by LLVM's va_arg
    // instruction: at -O0 that read the va_list's pointer back from a stack slot nothing wrote
    // when the va_list was a parameter (spec language/variadic_with_own_format crashed on Linux
    // and FreeBSD). The va_list is { i32 gp_offset, i32 fp_offset, ptr overflow_arg_area,
    // ptr reg_save_area }: a value of the INTEGER class (an integer, a pointer, an enumeration)
    // comes from the six general registers' save area while gp_offset leaves room for its
    // eightbytes, a floating one from the eight vector registers' (16 bytes each, fp_offset 48 to
    // 176), any other from the overflow area, an argument there in 8-byte steps. (AArch64's
    // va_list, stage 7, is another.)
    const Ty* t = withCurrentArgs(types.unqualified(types.stripRef(c->ty)));
    if (isAggregate(t) || t->kind == TyKind::Vector)
      unsupported(c, "va_arg of a struct or vector on " + sh.target.triple);
    std::string list = sysvList(c->args[0]);
    uint64_t size = sizeOf(t, c), align = alignOf(t, c);
    bool sse = t->kind == TyKind::Float;
    uint64_t eightbytes = (size + 7) / 8;
    uint64_t limit = sse ? 176 - 16 : 48 - 8 * eightbytes, step = sse ? 16 : 8 * eightbytes;
    std::string offsetAddr = newTemp(), offset = newTemp(), fits = newTemp();
    std::string regL = newLabel("vaarg.reg"), memL = newLabel("vaarg.mem"), endL = newLabel("vaarg.end");
    append(fn, "  ", offsetAddr, " = getelementptr inbounds i8, ptr ", list, ", i64 ", (sse ? "4" : "0"), "\n");
    append(fn, "  ", offset, " = load i32, ptr ", offsetAddr, "\n");
    append(fn, "  ", fits, " = icmp ule i32 ", offset, ", ", decimal(limit), "\n");
    append(fn, "  br i1 ", fits, ", label %", regL, ", label %", memL, "\n");
    startBlock(regL);
    std::string saveAddr = newTemp(), save = newTemp(), offset64 = newTemp(), inRegister = newTemp(), nextOffset = newTemp();
    append(fn, "  ", saveAddr, " = getelementptr inbounds i8, ptr ", list, ", i64 16\n");
    append(fn, "  ", save, " = load ptr, ptr ", saveAddr, "\n");
    append(fn, "  ", offset64, " = zext i32 ", offset, " to i64\n");
    append(fn, "  ", inRegister, " = getelementptr inbounds i8, ptr ", save, ", i64 ", offset64, "\n");
    append(fn, "  ", nextOffset, " = add i32 ", offset, ", ", decimal(step), "\n");
    append(fn, "  store i32 ", nextOffset, ", ptr ", offsetAddr, "\n");
    std::string regEnd = currentBlock;
    emitBranch(endL);
    startBlock(memL);
    std::string areaAddr = newTemp(), area = newTemp(), next = newTemp();
    append(fn, "  ", areaAddr, " = getelementptr inbounds i8, ptr ", list, ", i64 8\n");
    append(fn, "  ", area, " = load ptr, ptr ", areaAddr, "\n");
    std::string inMemory = area;
    if (align > 8)
    {
      // (one aligned to more than 8, an __int128, starts at its alignment there)
      std::string bits = newTemp(), up = newTemp(), aligned = newTemp();
      inMemory = newTemp();
      append(fn, "  ", bits, " = ptrtoint ptr ", area, " to i64\n");
      append(fn, "  ", up, " = add i64 ", bits, ", ", decimal(align - 1), "\n");
      append(fn, "  ", aligned, " = and i64 ", up, ", ", decimal(-int64_t(align)), "\n");
      append(fn, "  ", inMemory, " = inttoptr i64 ", aligned, " to ptr\n");
    }
    append(fn, "  ", next, " = getelementptr inbounds i8, ptr ", inMemory, ", i64 ", decimal(8 * eightbytes), "\n");
    append(fn, "  store ptr ", next, ", ptr ", areaAddr, "\n");
    std::string memEnd = currentBlock;
    emitBranch(endL);
    startBlock(endL);
    std::string address = newTemp();
    append(fn, "  ", address, " = phi ptr [ ", inRegister, ", %", regEnd, " ], [ ", inMemory, ", %", memEnd, " ]\n");
    return load(address, t, c);
  }
  if (name == "va_arg" && c->args.size() == 2 && c->args[1]->kind == NodeKind::SizeofExpr && c->ty)
  {
    // `va_arg(list, T)` (Parser::parseVaArg): x64 Windows passes each variadic argument in an
    // 8-byte slot, one larger than 8 bytes or of another size than 1, 2, 4, 8 by its address. Apple's
    // arm64 has every variadic argument on the stack, in 8-byte slots, its va_list a pointer too (a
    // scalar of up to 8 bytes; a larger one, a struct, is not lowered there).
    const Ty* t = withCurrentArgs(types.unqualified(types.stripRef(c->ty)));
    if (sh.target.mac() && sh.target.arm64() && (isAggregate(t) || t->kind == TyKind::Vector || sizeOf(t, c) > 8))
      unsupported(c, "va_arg of a struct, a vector or a scalar wider than 8 bytes on " + sh.target.triple);
    std::string list = lvalue(c->args[0]);
    std::string slot = newTemp(), next = newTemp();
    append(fn, "  ", slot, " = load ptr, ptr ", list, "\n");
    append(fn, "  ", next, " = getelementptr inbounds i8, ptr ", slot, ", i64 8\n");
    append(fn, "  store ptr ", next, ", ptr ", list, "\n");
    uint64_t size = sizeOf(t, c);
    if (size > 8 || (size != 1 && size != 2 && size != 4 && size != 8))
    {
      std::string address = newTemp();
      append(fn, "  ", address, " = load ptr, ptr ", slot, "\n");
      return load(address, t, c);
    }
    return load(slot, t, c);
  }
  if (name != "va_start" && name != "va_end" && name != "va_copy")
    return std::nullopt;
  if (c->args.size() < (name == "va_start" ? 2u : name == "va_copy" ? 2u : 1u))
    unsupported(c, name + " with too few arguments");
  bool pointerList = sh.target.windows() || (sh.target.mac() && sh.target.arm64()); // (va_list a char*)
  std::string list = pointerList ? lvalue(c->args[0]) : sysvList(c->args[0]);
  std::string intrinsic = name == "va_start" ? "@llvm.va_start.p0" : name == "va_end" ? "@llvm.va_end.p0" : "@llvm.va_copy.p0";
  if (declaredNames.claim(intrinsic))
    append(decls, "declare void ", intrinsic, (name == "va_copy" ? "(ptr, ptr)\n" : "(ptr)\n"));
  if (name == "va_copy")
    append(fn, "  call void ", intrinsic, "(ptr ", list, ", ptr ", (pointerList ? lvalue(c->args[1]) : sysvList(c->args[1])), ")\n");
  else
    append(fn, "  call void ", intrinsic, "(ptr ", list, ")\n");
  return Value{"", types.voidType(), false};
}
