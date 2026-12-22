// struct Emitter's members: for constexpr, range-for, conditions and switch; their declarations in
// ControlFlow.hpp, part of the struct's body in Codegen/Emitter.hpp. A translation unit of its own
// since 2026-11-05 (codegen.cpp split, stage 2), moved without a change.
#include "Emitter.hpp"

auto codegen::Emitter::isTypesList(const NamedType* n) -> bool
{
  return n->name.parts.size() == 1 && n->name.parts[0].hasTemplateArgs && sym(n->name.parts[0].symbol) == "types";
}

auto codegen::Emitter::reflectionSubject(Node* list, bool* alternatives, bool* methods, bool* own, bool* enumerators) -> Expr*
{
  if (!list || list->kind != NodeKind::CallExpr)
    return nullptr;
  auto* c = static_cast<CallExpr*>(list);
  if (!c->callee || c->callee->kind != NodeKind::NameExpr || c->args.size() != 1)
    return nullptr;
  const QualifiedName& name = static_cast<NameExpr*>(c->callee)->name;
  if (name.parts.size() != 1 || name.parts[0].hasTemplateArgs)
    return nullptr;
  std::string which = sym(name.parts[0].symbol);
  if (which != "members" && which != "alternatives" && which != "methods" && which != "ownMembers" && which != "enumerators")
    return nullptr;
  if (own)
    *own = which == "ownMembers";
  if (alternatives)
    *alternatives = which == "alternatives";
  if (methods)
    *methods = which == "methods";
  if (enumerators)
    *enumerators = which == "enumerators";
  return c->args[0];
}

auto codegen::Emitter::collectMembers(const Ty* cls, std::vector<const Ty*>& out, Node* at, int depth, bool withBases) -> void
{
  if (depth > maxClassNesting)
    unsupported(at, "a class nested too deep for members(T)");
  ClassDecl* def = classDef(cls->decl, at);
  if (!def)
    unsupported(at, "members(T) of a class without a definition");
  TemplateArgs classArgs = global.classArgsOf(cls);
  for (const Ty* written : withBases ? basesOf(def, classArgs, at) : std::vector<const Ty*>{}) // (ownMembers(T): none)
  {
    const Ty* bt = written ? types.unqualified(types.stripRef(written)) : nullptr;
    if (!isClass(bt))
      unsupported(at, "members(T) with a base class of unknown type");
    collectMembers(canonicalClass(bt, at), out, at, depth + 1);
  }
  for (Decl* d : def->members)
  {
    if (d->kind != NodeKind::VariableDecl || (d->flags & (DF_Static | DF_Typedef)))
      continue;
    auto* v = static_cast<VariableDecl*>(d);
    if (v->name.empty())
      continue;
    const Ty* t = global.typeOfDeclIn(v, classArgs);
    if (!t || !t->isKnown())
      unsupported(at, "members(T) with a member of unknown type (" + sym(v->name.last().symbol) + ")");
    out.push_back(types.member(t, v, cls));
  }
}

auto codegen::Emitter::forConstexpr(ForConstexprStmt* f) -> void
{
  // `break` leaves the statement and `continue` goes on to the next element, each destroying the
  // element's objects on the way, as in C++26's expansion statements ([stmt.expand]); until
  // 2026-11-10 both were errors ("break outside a loop or switch", E's battery a3).
  std::string endL = newLabel("forconstexpr.end");
  size_t outside = scopes.size();
  forEachConstexprElement(f, [&](size_t)
  {
    std::string nextL = newLabel("forconstexpr.next");
    pushScope();
    loops.push_back({endL, nextL, outside});
    statement(f->body);
    loops.pop_back();
    popScope();
    emitBranch(nextL);
    startBlock(nextL);
  });
  emitBranch(endL);
  startBlock(endL);
}

auto codegen::Emitter::labelsCases(ForConstexprStmt* f) -> bool
{
  for (Stmt* inner : bodyStatements(f->body))
    if (inner->kind == NodeKind::CaseStmt || inner->kind == NodeKind::DefaultStmt)
      return true;
  return false;
}

auto codegen::Emitter::ownElement(const std::optional<ConstValue>& v) -> const Ty*
{
  const Ty* t = v && v->type ? types.unqualified(types.stripRef(v->type)) : nullptr;
  if (!t)
    return nullptr;
  if (v->kind == ConstValue::Kind::Int && t->isIntegral())
    return types.valueType(t, v->i);
  if (v->isFloat() && t->kind == TyKind::Float)
    return types.valueType(t, TypeTable::floatBits(v->f, t->bits));
  return nullptr;
}

auto codegen::Emitter::bodyStatements(Stmt* body) -> std::vector<Stmt*>
{
  if (!body)
    return {};
  if (body->kind == NodeKind::BlockStmt)
    return std::vector<Stmt*>(static_cast<BlockStmt*>(body)->stmts.begin(), static_cast<BlockStmt*>(body)->stmts.end());
  return {body};
}

auto codegen::Emitter::forEachConstexprElement(ForConstexprStmt* f, const std::function<void(size_t)>& body) -> void
{
  auto* var = static_cast<TemplateParamDecl*>(f->var);
  if (!currentFunction)
    unsupported(f, "for constexpr outside a function");
  TemplateArgs none;
  TemplateArgs original = currentArgs ? *currentArgs : none;
  std::vector<const Ty*> elements;
  Node* list = f->list;
  if (list && list->kind == NodeKind::NamedType && isTypesList(static_cast<NamedType*>(list)))
  {
    if (!var->isType)
      unsupported(f, "a list of types for a for constexpr value variable");
    for (Node* arg : static_cast<NamedType*>(list)->name.parts[0].templateArgs)
    {
      if (!arg || uint8_t(arg->kind) > uint8_t(NodeKind::PackType))
        unsupported(f, "an element of types<...> that is not a type");
      const Ty* t = global.typeOfAstIn(static_cast<Type*>(arg), currentFunction, original);
      if (!t || !t->isKnown())
        unsupported(f, "an element of types<...> whose type is unknown");
      if (arg->kind == NodeKind::PackType && t->kind == TyKind::Pack)
      {
        elements.insert(elements.end(), t->args.begin(), t->args.end()); // `types<Ts...>`: each type of the pack in turn
        continue;
      }
      elements.push_back(t);
    }
  }
  else if (list && list->kind == NodeKind::BraceInitExpr)
  {
    if (var->isType)
      unsupported(f, "a list of values for a for constexpr type variable");
    const Ty* elementTy = var->valueType ? global.typeOfAstIn(var->valueType, currentFunction, original) : nullptr;
    // `for constexpr (auto v : {1, 'c', 2.5})`: each element of its own type, as C++26's expansion
    // statement and a `template<auto V>` argument have it (until 2026-11-10 an error, "a for constexpr
    // value variable without a written type").
    bool ownTypes = elementTy && elementTy->kind == TyKind::Auto;
    if (!elementTy || (!elementTy->isKnown() && !ownTypes))
      unsupported(f, "a for constexpr value variable without a written type");
    for (Expr* e : static_cast<BraceInitExpr*>(list)->args)
    {
      if (ownTypes)
      {
        const Ty* element = ownElement(foldConst(e));
        if (!element)
          unsupported(e, "a for constexpr element of an `auto` variable that is not an integer, enumeration or floating constant");
        elements.push_back(element);
        continue;
      }
      std::optional<int64_t> v = evalConst(e);
      if (!v)
        unsupported(e, "a for constexpr element that is not a constant");
      elements.push_back(types.valueType(elementTy, *v));
    }
  }
  else if (bool enumerators = false; reflectionSubject(list, nullptr, nullptr, nullptr, &enumerators) && enumerators)
  {
    // `enumerators(E)`: an enum's values, the first enumerator of each, in declaration order (design.md 8.3).
    if (var->isType)
      unsupported(f, "enumerators(E) for a for constexpr type variable");
    Expr* subject = reflectionSubject(list);
    const Ty* e = nullptr;
    if (subject->kind == NodeKind::NameExpr)
    {
      NamedType tmp{};
      tmp.kind = NodeKind::NamedType;
      tmp.name = static_cast<NameExpr*>(subject)->name;
      e = global.typeOfAstIn(&tmp, currentFunction, original);
    }
    e = e ? types.unqualified(types.stripRef(e)) : nullptr;
    if (!e || e->kind != TyKind::Enum)
      unsupported(f, "enumerators(E) where E is not an enum");
    if (!global.enumeratorDescriptorsOf(e, elements))
      unsupported(f, "enumerators(E) of an enum whose values the compiler cannot list");
  }
  else if (bool alternatives = false, methods = false, own = false; Expr* subject = reflectionSubject(list, &alternatives, &methods, &own))
  {
    // `members(T)`: T's non-static data members, bases first, in declaration order; `ownMembers(T)` the ones T declares;
    // `alternatives(U)`: a typed union's alternatives, in declaration order;
    // `methods(T)`: the member functions declared in T that have an address, in declaration order (design.md 8.3).
    if (var->isType)
      unsupported(f, "members(T), methods(T) or alternatives(U) for a for constexpr type variable");
    const Ty* cls = nullptr;
    if (subject->kind == NodeKind::NameExpr && static_cast<NameExpr*>(subject)->resolved && locals.count(static_cast<NameExpr*>(subject)->resolved) &&
        sym(static_cast<NameExpr*>(subject)->name.last().symbol).starts_with("__kpp_union"))
      cls = locals.at(static_cast<NameExpr*>(subject)->resolved).ty; // (`u[]`'s switch, design.md 8.5: the type of the u it binds)
    else if (subject->kind == NodeKind::NameExpr)
    {
      NamedType tmp{};
      tmp.kind = NodeKind::NamedType;
      tmp.name = static_cast<NameExpr*>(subject)->name;
      cls = global.typeOfAstIn(&tmp, currentFunction, original);
    }
    cls = cls ? types.unqualified(types.stripRef(cls)) : nullptr;
    if (!isClass(cls))
      unsupported(f, alternatives ? "alternatives(U) where U is not a class" : "members(T) where T is not a class");
    cls = canonicalClass(cls, f);
    if (methods)
    {
      if (!global.methodDescriptorsOf(cls, elements))
        unsupported(f, "methods(T) of a class whose member functions the compiler cannot list");
    }
    else if (alternatives)
    {
      ClassDecl* u = typedUnionOf(cls, f);
      if (!u)
        unsupported(f, "alternatives(U) where U is not a typed union");
      for (size_t i = 0; i < u->alternatives.size(); ++i)
        elements.push_back(types.member(static_cast<VariableDecl*>(u->alternatives[i])->voidAlternative ? types.voidType() : alternativeType(u, cls, i, f),
                                        u->alternatives[i], cls)); // (a void alternative's a.type is void: design.md 8.5)
    }
    else
      collectMembers(cls, elements, f, 0, !own); // (ownMembers(T): T's own members alone, without its bases', design.md 8.3)
  }
  else
    unsupported(f, "a for constexpr list that is neither types<...>, members(T), methods(T), alternatives(U), enumerators(E) nor a brace list of constants");
  const TemplateArgs* savedArgs = currentArgs;
  // Each element re-types the statements down to the loop and the loop, not the whole function: a loop of n elements
  // in a function of size m cost n * m before (kovarex, 2026-11-17: 400 alternatives beside a 2,000-case switch, 0.47 s
  // of codegen, the switch alone 0.02 s).
  std::vector<Stmt*> path;
  if (!retypedLambda && currentFunction && currentFunction->body && !statementPath(currentFunction->body, f, path))
    path.clear();
  Stmt* sharedBody = f->body;
  if (!f->elementBodies.empty() && f->elementBodies.size() != elements.size())
    unsupported(f, "a for constexpr whose copies of its body were made for another number of elements");
  uint64_t wholeBefore = wholeRetypes;
  for (size_t index = 0; index < elements.size(); ++index)
  {
    if (!f->elementBodies.empty())
      f->body = f->elementBodies[index]; // (what this element has its own of; the walk below types this copy)
    TemplateArgs elementArgs = original;
    bool bound = false;
    for (auto& [d, t] : elementArgs.pairs)
      if (d == var)
        t = elements[index], bound = true;
    if (!bound)
      elementArgs.pairs.push_back({var, elements[index]});
    retypeForElement(elementArgs, false, &path);
    currentArgs = &elementArgs;
    {
      Restore typingRestore(elementTyping);
      elementTyping = {&elementArgs, false, &path};
      body(index);
    }
    currentArgs = savedArgs;
  }
  f->body = sharedBody;
  if (wholeRetypes != wholeBefore)
    path.clear(); // (a lambda's expansion in the body retyped the whole function: all of it back, as forEachPackElement)
  // Typed back for the arguments around the loop only after a walk of the whole function, or inside an expansion's pattern,
  // whose element these arguments do not bind (as forEachPackElement): nothing after the loop reads its body's nodes again,
  // and each element's walk typed the rest of the path as before the loop.
  if (!elements.empty() && (path.empty() || elementInEffect))
    retypeForElement(original, false, &path);
}

auto codegen::Emitter::statementPath(Stmt* s, Stmt* target, std::vector<Stmt*>& path, int depth) -> bool
{
  if (!s || depth > maxClassNesting) // (as deep as anything the walk goes into)
    return false;
  path.push_back(s);
  if (s == target)
    return true;
  auto in = [&](Stmt* c) { return statementPath(c, target, path, depth + 1); };
  bool found = false;
  switch (s->kind)
  {
    case NodeKind::BlockStmt:
      for (Stmt* c : static_cast<BlockStmt*>(s)->stmts)
        if ((found = in(c)))
          break;
      break;
    case NodeKind::IfStmt: found = in(static_cast<IfStmt*>(s)->init) || in(static_cast<IfStmt*>(s)->then) || in(static_cast<IfStmt*>(s)->else_); break;
    case NodeKind::ForStmt: found = in(static_cast<ForStmt*>(s)->init) || in(static_cast<ForStmt*>(s)->body); break;
    case NodeKind::RangeForStmt: found = in(static_cast<RangeForStmt*>(s)->body); break;
    case NodeKind::ForConstexprStmt: found = in(static_cast<ForConstexprStmt*>(s)->body); break; // (the body being emitted: an element's copy)
    case NodeKind::WhileStmt: found = in(static_cast<WhileStmt*>(s)->body); break;
    case NodeKind::DoStmt: found = in(static_cast<DoStmt*>(s)->body); break;
    case NodeKind::SwitchStmt: found = in(static_cast<SwitchStmt*>(s)->init) || in(static_cast<SwitchStmt*>(s)->body); break;
    case NodeKind::TryStmt:
      found = in(static_cast<TryStmt*>(s)->body);
      for (const TryStmt::Handler& h : static_cast<TryStmt*>(s)->handlers)
        found = found || in(h.body);
      break;
    default: break;
  }
  if (!found)
    path.pop_back();
  return found;
}

auto codegen::Emitter::rangeTemporaryBase(Expr* e) -> const Ty*
{
  bool member = false;
  for (;;)
  {
    while (e && e->kind == NodeKind::ParenExpr)
      e = static_cast<ParenExpr*>(e)->inner;
    if (e && e->kind == NodeKind::MemberExpr && static_cast<MemberExpr*>(e)->op == P::Dot)
    {
      Decl* d = static_cast<MemberExpr*>(e)->resolved;
      if (!d || d->kind != NodeKind::VariableDecl || (d->flags & DF_Static))
        return nullptr;
      e = static_cast<MemberExpr*>(e)->base;
      member = true;
      continue;
    }
    if (e && e->kind == NodeKind::IndexExpr && static_cast<IndexExpr*>(e)->base && static_cast<IndexExpr*>(e)->base->ty &&
        types.stripRef(static_cast<IndexExpr*>(e)->base->ty)->kind == TyKind::Array)
    {
      e = static_cast<IndexExpr*>(e)->base;
      member = true;
      continue;
    }
    break;
  }
  if (!member || !e || !e->ty || e->ty->isReference() || isLvalueExpression(e) || !isClass(e->ty))
    return nullptr;
  return types.unqualified(e->ty);
}

auto codegen::Emitter::extendRangeTemporary(const Ty* cls, size_t since, Node* at) -> void
{
  for (size_t i = statementTemps.size(); i-- > since;)
    if (statementTemps[i].ty && isClass(statementTemps[i].ty) && canonicalClass(statementTemps[i].ty, at) == canonicalClass(cls, at))
    {
      scopes.back().push_back(statementTemps[i]);
      statementTemps.erase(statementTemps.begin() + i);
      return;
    }
}

// The string literal a range is, parenthesised or not (`for (char c : "GIMS")`), or null.
static LiteralExpr* stringLiteralRange(Expr* e)
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  return e && e->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(e)->literalKind == TokenKind::String ? static_cast<LiteralExpr*>(e) : nullptr;
}

auto codegen::Emitter::rangeFor(RangeForStmt* f) -> void
{
  pushScope();
  const Ty* rt = types.stripRef(f->range->ty);
  const Ty* temporaryBase = rangeTemporaryBase(f->range);
  size_t tempsBefore = statementTemps.size();
  if (!rt || !rt->isKnown())
    unsupported(f, "a range of unknown type");
  std::string beginV, endV;
  const Ty* elementTy;
  if (rt->kind == TyKind::Array)
  {
    std::string base;
    if (f->range->kind == NodeKind::BraceInitExpr)
    {
      // `for (X* kids : {&a, &b})`: the elements in a temporary array. Objects are destroyed after the
      // loop, the last first, as C++'s initializer_list's array is ([dcl.init.list] 6), each kept by the
      // loop's scope once built (one that throws leaves those before it destroyed). Until 2026-11-08
      // they were never destroyed.
      auto* b = static_cast<BraceInitExpr*>(f->range);
      base = newObjectSlot(rt, f);
      const std::vector<const Expr*> none; // (the elements' lists live for the loop too)
      ExtendingScope extending(*this, none, std::string(), false, 0, holdsList(rt->inner, f) ? base : std::string());
      bool destroyed = needsDestruction(rt->inner, f);
      for (size_t i = 0; i < b->args.size(); ++i)
      {
        std::string slot = newTemp();
        append(fn, "  ", slot, " = getelementptr inbounds ", llType(rt, f), ", ptr ", base, ", i64 0, i64 ", decimal(i), "\n");
        partOf(slot, base);
        initializeFrom(slot, rt->inner, b->args[i], f);
        extending.keepInScope();
        if (destroyed)
          scopes.back().push_back({slot, rt->inner});
      }
    }
    else if (isArrayBraces(f->range))
    {
      // `for (const Noisy& n : Two{Noisy(1), Noisy(2)})`: the temporary array lives for the loop, as
      // C++'s `auto&& __range` keeps it ([stmt.ranged] 1), never only to the end of the range's
      // expression.
      {
        const std::vector<const Expr*> none; // (the elements' lists live for the loop too)
        ExtendingScope extending(*this, none, std::string(), false, 0);
        extendingObject = holdsList(rt, f) ? f->range : nullptr;
        base = arrayTemporary(f->range, rt, f);
        extending.keepInScope();
      }
      for (size_t i = statementTemps.size(); i-- > tempsBefore;)
        if (statementTemps[i].addr == base)
        {
          scopes.back().push_back(statementTemps[i]);
          statementTemps.erase(statementTemps.begin() + i);
        }
    }
    else
      base = lvalue(f->range);
    if (temporaryBase)
      extendRangeTemporary(temporaryBase, tempsBefore, f);
    beginV = newTemp();
    append(fn, "  ", beginV, " = getelementptr inbounds ", llType(rt, f), ", ptr ", base, ", i64 0, i64 0\n");
    endV = newTemp();
    append(fn, "  ", endV, " = getelementptr inbounds ", llType(rt, f), ", ptr ", base, ", i64 0, i64 ", decimal(rt->count), "\n");
    elementTy = rt->inner;
  }
  else if (isClass(rt))
  {
    // An InitializerList's array lives for the loop with the range that is the list, or that it is a part of: `for (const
    // Noisy& n : InitializerList<Noisy>{Noisy(1), Noisy(2)})`.
    std::optional<ExtendingScope> extending;
    const std::vector<const Expr*> none;
    if (const Expr* listsOf = boundObjectWithLists(f->range, f))
    {
      extending.emplace(*this, none, std::string(), false, 0);
      extendingObject = listsOf;
    }
    Value range = rvalue(f->range);
    if (extending)
    {
      extending->keepInScope();
      extending.reset();
    }
    if (temporaryBase)
      extendRangeTemporary(temporaryBase, tempsBefore, f);
    if (range.isTemporary)
    {
      for (size_t i = statementTemps.size(); i-- > 0;)
        if (statementTemps[i].addr == range.text)
          statementTemps.erase(statementTemps.begin() + i);
      scopes.back().push_back({range.text, range.ty});
    }
    const Ty* beginIn = nullptr;
    const Ty* endIn = nullptr;
    // The begin and end the checker chose (design.md 24), in a body its walk typed for this
    // function; KPP_VERIFY_DECISIONS keeps codegen's own choice, compared with the recorded one.
    bool recorded = choicesRecorded && f->begin && f->end;
    FunctionDecl* begin = nullptr;
    FunctionDecl* end = nullptr;
    if (recorded && !verifyDecisions())
    {
      if (f->rangeMembers)
      {
        begin = f->begin;
        end = f->end;
        beginIn = declaringClass(range.ty, begin, f);
        endIn = declaringClass(range.ty, end, f);
        if (!beginIn || !endIn)
          unsupported(f, "a range's begin() and end() the checker chose, on a class that does not declare them");
      }
    }
    else
    {
      // On the range's const as the checker typed it: a const range's `begin() const`.
      const Ty* object = withCheckedConst(range, f->range).ty;
      begin = findMember(object, "begin", f, &beginIn);
      end = findMember(object, "end", f, &endIn);
    }
    Value b, e;
    if (recorded && verifyDecisions() && begin && end)
      verifyRangeFunctions(f, true, begin, end, range.ty);
    if (begin && end)
    {
      // On the base that declares them, where it is (`for (T* t : *this)` in TriggerList, a
      // Vector<T*> after a polymorphic base: not at the object's address).
      auto on = [&](const Ty* in)
      {
        std::string object = range.text;
        if (canonicalClass(range.ty, f) != in)
          baseAddress(range.ty, in, range.text, object, f);
        return object;
      };
      b = callFunction(begin, global.classArgsOf(beginIn), beginIn, on(beginIn), "", {}, f);
      e = callFunction(end, global.classArgsOf(endIn), endIn, on(endIn), "", {}, f);
    }
    else
    {
      // Not both as members: begin(__range) and end(__range), the free functions found for the
      // range (GlobalScope::rangeFunction), called with the range evaluated once (C++'s rule).
      // (its const kept, as the checker typed it: a const range's `begin(const Bag&)`)
      const Ty* rangeRef = types.lref(types.stripRef(withCheckedConst(range, f->range).ty));
      FunctionDecl* freeBegin = recorded && !verifyDecisions() ? f->begin : global.rangeFunction("begin", rangeRef, typingContext());
      FunctionDecl* freeEnd = recorded && !verifyDecisions() ? f->end : global.rangeFunction("end", rangeRef, typingContext());
      if (recorded && verifyDecisions())
        verifyRangeFunctions(f, false, freeBegin, freeEnd, range.ty);
      if (!freeBegin || !freeEnd) // (the walk's error at the loop: the one shown)
        unsupported(f, "a range without begin()/end()", !global.checkerErrorWithin(currentFile, f->token, f->token, checkerChecked));
      VariableDecl& var = rangeVariables.emplace_back();
      var.kind = NodeKind::VariableDecl;
      var.token = f->range->token;
      var.file = currentFile;
      std::string slot = "%v" + std::to_string(temp++);
      append(allocas, "  ", slot, " = alloca ptr\n");
      append(fn, "  store ptr ", range.text, ", ptr ", slot, "\n");
      locals[&var] = {slot, rangeRef, true};
      referenceByValue(locals[&var], range.text);
      NameExpr& name = rangeNames.emplace_back();
      name.kind = NodeKind::NameExpr;
      name.token = f->range->token;
      name.resolved = &var;
      name.ty = types.stripRef(rangeRef);
      Expr* arg = &name;
      auto call = [&](FunctionDecl* callee) -> Value
      {
        const Ty* classTy = friendClass(callee, {rangeRef}, f); // (`friend T* begin(Bag& bag) {...}` in Bag<T>: the range's instance's)
        TemplateArgs calleeArgs = classTy ? global.classArgsOf(classTy) : TemplateArgs{};
        if (!callee->templateParams.empty())
        {
          const size_t ofClass = calleeArgs.pairs.size();
          global.deduceArgs(callee, {rangeRef}, calleeArgs);
          if (calleeArgs.pairs.size() < ofClass + callee->templateParams.size())
            unsupported(f, "a call to " + writtenName(callee) + " whose template arguments could not be deduced");
        }
        return callFunction(callee, calleeArgs, classTy, "", "", Span<Expr*>{&arg, 1}, f);
      };
      b = call(freeBegin);
      e = call(freeEnd);
    }
    // `Iterator& begin()`, `const Iterator& end()`: the loop works on copies, C++'s `auto __begin
    // = range.begin()` (HeuristicEntitySearch hands out its own iterator member).
    auto byValue = [&](Value v) -> Value
    {
      if (!v.ty || !v.ty->isReference())
        return v;
      const Ty* t = types.unqualified(types.stripRef(v.ty));
      if (t->kind == TyKind::Pointer)
        return load(v.text, t, f);
      if (!isClass(t))
        return v;
      std::string copy = newObjectSlot(t, f);
      copyConstruct(copy, v.text, t, f);
      return {copy, t, true};
    };
    b = byValue(b);
    e = byValue(e);
    if (b.ty && isClass(b.ty))
    {
      iteratorLoop(f, b, e);
      popScope();
      return;
    }
    if (!b.ty || b.ty->kind != TyKind::Pointer)
      unsupported(f, "a range whose iterators are not pointers");
    beginV = b.text;
    endV = e.text;
    elementTy = b.ty->inner;
  }
  else if (LiteralExpr* text = stringLiteralRange(f->range); text && rt->kind == TyKind::Pointer)
  {
    // `for (char c : "GIMS")`: the literal's array, its characters and the terminating zero, as C++ iterates an array to its
    // bound ([lex.string] 1, [stmt.ranged] 1); OpenTTD's `for (char c : "GIMSbcmnpqrstv")` was "this kind of range" until
    // 2026-12-02.
    uint32_t unitBytes = 1;
    size_t units = stringLiteralUnits(text, unitBytes) + 1;
    beginV = stringConstant(text);
    endV = newTemp();
    append(fn, "  ", endV, " = getelementptr inbounds i", decimal(unitBytes * 8), ", ptr ", beginV, ", i64 ", decimal(units), "\n");
    elementTy = rt->inner;
  }
  else
    unsupported(f, "this kind of range");
  std::string itSlot = "%v" + std::to_string(temp++);
  append(allocas, "  ", itSlot, " = alloca ptr\n");
  append(fn, "  store ptr ", beginV, ", ptr ", itSlot, "\n");
  destroyTemps();
  std::string cL = newLabel("range.cond"), bL = newLabel("range.body"), sL = newLabel("range.step"), eL = newLabel("range.end");
  emitBranch(cL);
  startBlock(cL);
  std::string it = newTemp();
  append(fn, "  ", it, " = load ptr, ptr ", itSlot, "\n");
  std::string done = newTemp();
  append(fn, "  ", done, " = icmp eq ptr ", it, ", ", endV, "\n");
  append(fn, "  br i1 ", done, ", label %", eL, ", label %", bL, "\n");
  startBlock(bL);
  // The iteration's scope, the loop variable's: break and continue leave it too (iteratorLoop's).
  size_t outside = scopes.size();
  pushScope();
  // The loop variable: a reference binds to the element, a value copies it.
  auto* v = static_cast<VariableDecl*>(f->var);
  const Ty* vt = declType(v);
  if (!vt || !vt->isKnown() || types.isDependent(vt))
    unsupported(v, "a loop variable of unknown type");
  std::string element = newTemp();
  append(fn, "  ", element, " = load ptr, ptr ", itSlot, "\n");
  std::string slot = "%v" + std::to_string(temp++);
  if (vt->isReference())
  {
    // (an element of another class that a constructor of the variable's class takes: no elementAs of it, which converts
    // to a base or by a conversion operator only)
    bool constructs = elementConstructsInto(elementTy, vt, v);
    if (constructs && vt->kind == TyKind::LRef && !types.stripRef(vt)->isConst)
      fail(v, "the loop variable of type " + types.toString(vt, &symbols) + " over elements of type " + types.toString(elementTy, &symbols) +
                  ": a non-const lvalue reference binds only an element of its type");
    std::string target = constructs ? element : elementAs(element, elementTy, vt, v);
    if (constructs || elementMadeInto(elementTy, vt))
    {
      // `for (const String& name : {"ref"})`: a String made from the element, the reference's
      // (it lives for the iteration).
      const Ty* cls = types.unqualified(types.stripRef(vt));
      target = newObjectSlot(cls, v);
      makeFromElement(target, cls, element, elementTy, v);
      if (needsDestruction(cls, v))
        scopes.back().push_back({target, cls});
    }
    append(allocas, "  ", slot, " = alloca ptr\n");
    append(fn, "  store ptr ", target, ", ptr ", slot, "\n");
    locals[v] = {slot, vt, true, scopes.size()};
    referenceByValue(locals[v], target); // (each iteration's: the body follows it)
    if (!v->name.empty())
      debugVariable(sym(v->name.last().symbol), v, slot, vt); // the loop variable, each iteration's
  }
  else
  {
    if (v == namedReturn)
      slot = sretAddr; // built in the caller's result, each iteration (builtInResult)
    else
      append(allocas, "  ", slot, " = alloca ", llType(vt, v), "\n");
    // (`for (Span<i32> shard : vectors)`: by Span's constructor; `for (W w : ws)` by a constructor template that takes the
    // element, an lvalue, better than the copy constructor, templateTakesObject)
    if (elementMadeInto(elementTy, vt) || elementConstructsInto(elementTy, vt, v) || templateTakesObjectOf(vt, types.lref(types.stripRef(elementTy)), v, true))
      makeFromElement(slot, vt, element, elementTy, v);
    else if (isClass(vt))
      copyConstruct(slot, elementAs(element, elementTy, vt, v), vt, v);
    else if (const Ty* array = types.unqualified(vt); array->kind == TyKind::Array)
    {
      // `for (auto [u, w] : pairs)` over arrays: the hidden object a copy of each element array
      // ([dcl.struct.bind] 1), element by element (its value as a scalar's stored nothing).
      const Ty* from = types.unqualified(types.stripRef(elementTy));
      if (from->kind != TyKind::Array || from->count != array->count || types.unqualified(from->inner) != types.unqualified(array->inner))
        unsupported(v, "a loop variable of " + types.toString(vt, &symbols) + " over elements of " + types.toString(elementTy, &symbols));
      transferArray(slot, element, array, v, false, false);
    }
    else
      store(load(element, elementTy, v), slot, vt, v);
    locals[v] = {slot, vt, false, scopes.size()};
    if (!v->name.empty())
      debugVariable(sym(v->name.last().symbol), v, slot, vt); // the loop variable, each iteration's
    if (needsDestruction(vt, v))
      scopes.back().push_back({slot, vt});
  }
  declareTupleBindings(v); // `for (auto& [a, b] : tuples)`: each element's get<i>
  loops.push_back({eL, sL, outside});
  subStatement(f->body);
  loops.pop_back();
  popScope();
  emitBranch(sL);
  startBlock(sL);
  debugLine(f);
  std::string cur = newTemp();
  append(fn, "  ", cur, " = load ptr, ptr ", itSlot, "\n");
  std::string next = newTemp();
  append(fn, "  ", next, " = getelementptr inbounds ", llType(elementTy, f), ", ptr ", cur, ", i64 1\n");
  append(fn, "  store ptr ", next, ", ptr ", itSlot, "\n");
  emitBranch(cL);
  startBlock(eL);
  popScope();
}

auto codegen::Emitter::condition(Node* cond, Node* at) -> Value
{
  Value v = conditionValue(cond, at);
  if (!at || at->kind != NodeKind::AssertStmt) // (an assert's is true whenever the program is right: not a branch to cover)
    coverCondition(cond, v.text);
  return v;
}

auto codegen::Emitter::conditionValue(Node* cond, Node* at) -> Value
{
  if (!cond)
    unsupported(at, "a missing condition");
  if (cond->kind == NodeKind::DeclStmt)
  {
    auto* d = static_cast<DeclStmt*>(cond);
    if (d->decls.size() != 1 || d->decls[0]->kind != NodeKind::VariableDecl)
      unsupported(at, "this condition declaration");
    auto* v = static_cast<VariableDecl*>(d->decls[0]);
    declareLocal(v);
    Local& l = locals[v];
    if (l.isRef || l.ty->isReference())
    {
      // `if (const IDConnector<ItemID>& spoilResultID = itemID->spoilResult)`: the object the
      // reference names is the condition (its operator bool), not the reference's address.
      std::string object = newTemp();
      append(fn, "  ", object, " = load ptr, ptr ", l.addr, "\n");
      const Ty* objectTy = types.stripRef(l.ty);
      return convert(isAggregate(objectTy) ? Value{object, objectTy, false, Value::Category::Lvalue} : load(object, objectTy, at), types.boolType(), at, false,
                     ConversionContext::Direct);
    }
    Value variable = load(l.addr, l.ty, at);
    if (isClass(variable.ty))
      variable.category = Value::Category::Lvalue; // (the variable: `if (Guard g = make())` calls an `operator bool() &`)
    return convert(variable, types.boolType(), at, false, ConversionContext::Direct);
  }
  return convert(rvalue(static_cast<Expr*>(cond)), types.boolType(), at, false, ConversionContext::Direct);
}

auto codegen::Emitter::switchStatement(SwitchStmt* sw) -> void
{
  pushScope();
  if (sw->init)
    statement(sw->init);
  if (!sw->cond)
    unsupported(sw, "a switch without a condition");
  Value cond;
  const Ty* switchedTy = nullptr;
  if (sw->cond->kind == NodeKind::DeclStmt)
  {
    // `switch (const int type = table.get<uint32_t>("type"))`: the variable, in the switch's
    // scope, and its value switched on.
    auto* d = static_cast<DeclStmt*>(sw->cond);
    if (d->decls.size() != 1 || d->decls[0]->kind != NodeKind::VariableDecl)
      unsupported(sw, "this switch declaration");
    auto* v = static_cast<VariableDecl*>(d->decls[0]);
    declareLocal(v);
    Local& l = locals[v];
    cond = load(l.addr, l.ty, sw);
    switchedTy = types.stripRef(l.ty);
  }
  else
  {
    cond = rvalue(static_cast<Expr*>(sw->cond));
    switchedTy = types.stripRef(static_cast<Expr*>(sw->cond)->ty); // the written type: a kpp enum's switch names every value
  }
  if (ClassDecl* c = typedUnionOf(cond.ty, sw))
  {
    // `switch (p)` on a typed union: its tag.
    cond = Value{loadTag(c, cond.ty, cond.text, sw), tagType(c), false};
    switchedTy = cond.ty;
  }
  else if (isClass(cond.ty))
  {
    // `switch (direction)` on an object: its conversion to an enum or integer (Direction's `operator Enum()`).
    const Ty* owner = nullptr;
    FunctionDecl* op = integralConversionOperator(cond.ty, sw, &owner);
    if (!op)
      unsupported(sw->cond, "a switch on a class without a conversion to an enum or an integer"); // (the checker's error, Walker::checkSwitchOnClass)
    cond = callConversion(op, cond.ty, owner, cond.text, sw);
    switchedTy = cond.ty;
  }
  const Ty* ct = cond.ty->kind == TyKind::Enum ? enumUnderlying(cond.ty) : cond.ty;
  if (ct->kind != TyKind::Int && ct->kind != TyKind::Char && ct->kind != TyKind::Bool)
    unsupported(sw, "a switch on a non-integer");
  cond = convert(cond, ct, sw, true); // (an enumeration's value as its underlying integer: the switch's own)
  destroyTemps();
  if (!sw->body || sw->body->kind != NodeKind::BlockStmt)
    unsupported(sw, "a switch whose body is not a block");
  auto* body = static_cast<BlockStmt*>(sw->body);
  std::string endL = newLabel("switch.end");
  std::string defaultL;
  std::map<std::pair<const Stmt*, size_t>, std::string> caseLabels; // (label statement, for constexpr element) -> block
  std::set<int64_t> covered;
  std::string cases;
  constexpr size_t topLevel = SIZE_MAX;
  auto addLabel = [&](Stmt* st, size_t element)
  {
    if (st->kind == NodeKind::CaseStmt)
    {
      auto* c = static_cast<CaseStmt*>(st);
      if (c->rangeEnd)
        unsupported(st, "case ranges");
      std::string l = newLabel("case");
      caseLabels[{st, element}] = l;
      // (`case A, B, C:`: each value a case of the one block; a value twice is the checker's error, Walker::checkCaseValues)
      auto addValue = [&](Expr* value)
      {
        auto v = evalConst(value);
        // A label of class type, `case SToken(u8"+"):` (uLang's VerseGrammar): converted to the switched type by its class's
        // conversion function, a converted constant expression ([stmt.switch] 2, [expr.const] 12), as a copy-initialization
        // converts it (until 2026-12-02 "a case label that is not a constant").
        if (const Ty* given = value && value->ty ? withCurrentArgs(types.unqualified(types.stripRef(value->ty))) : nullptr;
            !v && given && isClass(given) && !types.isDependent(given))
        {
          bool layoutFailed = false;
          TemplateArgs none;
          Decl* context = constContext ? constContext : typingContext();
          std::optional<ConstValue> converted = global.evaluateInitializer(types.unqualified(switchedTy), value, currentFile, context,
                                                                           currentArgs ? *currentArgs : none, foldHooks(value, layoutFailed));
          if (!converted && layoutFailed)
            throw Unsupported{};
          if (converted && converted->kind == ConstValue::Kind::Int)
            v = converted->i;
        }
        if (!v)
          unsupported(value, "a case label that is not a constant");
        if (!covered.insert(*v).second)
          fail(value, "the case value " + std::to_string(*v) + " is a label of this switch twice");
        append(cases, "    ", llType(ct, sw), " ", decimal(*v), ", label %", l, "\n");
      };
      addValue(c->value);
      for (Expr* value : c->moreValues)
        addValue(value);
    }
    else if (st->kind == NodeKind::DefaultStmt)
    {
      defaultL = newLabel("default");
      caseLabels[{st, element}] = defaultL;
    }
  };
  for (Stmt* st : body->stmts)
  {
    if (st->kind == NodeKind::ForConstexprStmt && labelsCases(static_cast<ForConstexprStmt*>(st)))
    {
      // `for constexpr (typename T : kinds) case T::kind: ...`: one case per element.
      auto* fc = static_cast<ForConstexprStmt*>(st);
      forEachConstexprElement(fc, [&](size_t element)
      {
        for (Stmt* inner : bodyStatements(fc->body))
          addLabel(inner, element);
      });
      continue;
    }
    addLabel(st, topLevel);
  }
  std::string invalidL;
  const Ty* condTy = switchedTy; // before the conversion to the underlying type
  if (condTy && condTy->kind == TyKind::Enum && defaultL.empty())
  {
    Decl* def = global.definitionOf(condTy->decl);
    auto* e = def && def->kind == NodeKind::EnumDecl ? static_cast<EnumDecl*>(def) : nullptr;
    if (e && e->isKpp)
    {
      // A kpp enum: every value needs a case, and a value outside them aborts.
      std::string missing;
      for (Decl* d : e->enumerators)
        if (d->kind == NodeKind::EnumeratorDecl && !covered.count(enumeratorValue(static_cast<EnumeratorDecl*>(d), condTy)))
          append(missing, (missing.empty() ? "" : ", "), sym(static_cast<EnumeratorDecl*>(d)->name));
      if (!missing.empty())
        error(sw, "switch on " + writtenName(e) + " does not handle " + missing);
      invalidL = newLabel("switch.invalid");
    }
  }
  // --coverage: a switch without a default goes to a block of its own for the values no case has.
  std::string noDefaultL = coverActive && invalidL.empty() && defaultL.empty() ? newLabel("switch.nodefault") : "";
  std::string otherL = !invalidL.empty() ? invalidL : !defaultL.empty() ? defaultL : !noDefaultL.empty() ? noDefaultL : endL;
  append(fn, "  switch ", llType(ct, sw), " ", cond.text, ", label %", otherL, " [\n", cases, "  ]\n");
  blockTerminated = true;
  if (!noDefaultL.empty())
  {
    startBlock(noDefaultL);
    coverMissingDefault(sw);
    emitBranch(endL);
  }
  if (!invalidL.empty())
  {
    startBlock(invalidL);
    auto [line, column] = lineColumnOf(sw->token);
    callAssertFailed(line, column, cStringConstant("invalid value in switch on " + writtenName(condTy->decl)));
    fn += "  unreachable\n";
    blockTerminated = true;
  }
  loops.push_back({endL, "", scopes.size()});
  pushScope();
  size_t bodyScope = scopeInits.size() - 1;
  // --no-implicit-fallthrough (design.md "No implicit fallthrough"): each label begins a group of its own, a
  // group whose end is reached breaks unless it ends with `fallthrough;`, and each top-level group is a scope of its
  // own (rule 4: its objects are destroyed at its end). `case A: case B: x();` runs x() for B alone: A's group is
  // empty and does nothing (kovarex, 2026-11-08; until then labels side by side shared one group).
  // (Not a C header's: C's switch is C's, SwitchStmt::cRules.)
  bool implicitBreaks = noImplicitFallthroughOn() && !sw->cRules;
  enum class Last { Nothing, Label, Fallthrough, Statement } last = Last::Nothing;
  bool groupScope = false;
  auto emitLabelled = [&](Stmt* st, size_t element)
  {
    if (implicitBreaks && (st->kind == NodeKind::CaseStmt || st->kind == NodeKind::DefaultStmt))
    {
      if (groupScope)
        popScope(); // (the group before it ends: its objects with it)
      groupScope = false;
      if (last != Last::Nothing)
        emitBranch(last == Last::Fallthrough ? caseLabels[{st, element}] : endL); // (an empty group's too; nothing when its end is not reached)
    }
    if (st->kind == NodeKind::CaseStmt || st->kind == NodeKind::DefaultStmt)
    {
      // The switch jumps to it from before its body: past nothing initialized in the body's
      // scopes ([stmt.dcl] 3; until 2026-11-05 `case 0: Noisy n(1); break; case 1:` ran case 1 and
      // destroyed the n it never built).
      for (size_t d = bodyScope; d < scopeInits.size(); ++d)
        if (scopeInits[d] > 0)
          fail(st, std::string(st->kind == NodeKind::CaseStmt ? "the case label" : "the default label") +
                       " is reached past the initialization of a variable declared before it in the switch's body, which C++ makes ill-formed ([stmt.dcl] 3): put that case's declarations in a block");
      const std::string& l = caseLabels[{st, element}];
      emitBranch(l);
      startBlock(l);
      coverStatement(st);
      if (implicitBreaks && element == topLevel && !groupScope)
      {
        pushScope();
        groupScope = true;
      }
      last = Last::Label;
      return;
    }
    if (st->kind == NodeKind::FallthroughStmt)
    {
      last = Last::Fallthrough;
      return;
    }
    statement(st);
    if (st->kind != NodeKind::EmptyStmt)
      last = Last::Statement;
  };
  for (Stmt* st : body->stmts)
  {
    if (st->kind == NodeKind::ForConstexprStmt && labelsCases(static_cast<ForConstexprStmt*>(st)))
    {
      auto* fc = static_cast<ForConstexprStmt*>(st);
      // (its elements' labels begin groups of their own, each element its scope: the group before it ends here)
      if (implicitBreaks && groupScope)
      {
        popScope();
        groupScope = false;
      }
      forEachConstexprElement(fc, [&](size_t element)
      {
        pushScope();
        for (Stmt* inner : bodyStatements(fc->body))
          emitLabelled(inner, element);
        popScope();
      });
      continue;
    }
    emitLabelled(st, topLevel);
  }
  if (groupScope)
    popScope(); // (the last group's)
  popScope();
  loops.pop_back();
  emitBranch(endL);
  startBlock(endL);
  popScope();
}
