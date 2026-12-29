// struct Emitter's members: lambdas and their closures; their declarations in Lambdas.hpp, part of
// the struct's body in Codegen/Emitter.hpp. A translation unit of its own since 2026-11-05
// (codegen.cpp split, stage 2), moved without a change.
#include "Emitter.hpp"

auto codegen::Emitter::localNamed(Decl* d, uint32_t symbol) -> bool
{
  if (d && d->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(d)->name.empty())
    return static_cast<VariableDecl*>(d)->name.last().symbol == symbol;
  return d && d->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(d)->name == symbol;
}

auto codegen::Emitter::captureNames(Node* n, std::unordered_set<Decl*>& inner, std::vector<Decl*>& used, bool& usesThis, std::unordered_map<Decl*, const Ty*>* useTypes, int depth, bool keptBranches,
                                    std::vector<BindingUse>* bindingUses) -> void
{
  // The checker's (GlobalScope::lambdaNames): its view of what a closure holds by value, which its
  // traits and destructor answers come from, is made from the same names (closureValueParts).
  global.lambdaNames(n, inner, used, usesThis, useTypes, depth, keptBranches, bindingUses);
}

auto codegen::Emitter::captureList(LambdaExpr* l, const GlobalScope::LambdaNames& names, const Ty* closureTy) -> std::vector<CaptureSlot>
{
  std::vector<CaptureSlot> out;
  bool thisCaptured = false;
  // A structured binding is captured on its own, as C++20 captures it: `[x, &y]` of `auto [x, y] =
  // p` holds x's value and y's place, never the object they are parts of in the first one's way
  // (y was read from x's copy: 34 where C++ gives 39, until 2026-11-06, thread A's survey).
  auto bindingObject = [](Decl* d) { return d && d->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(d)->structuredBindings.empty(); };
  auto bindingTypeOf = [&](Decl* d, uint32_t name) -> const Ty*
  {
    const Ty* use = nullptr;
    for (const BindingUse& b : names.bindingUses)
      if (!use && b.object == d && b.name == name && b.type && b.type->isKnown())
        use = b.type;
    return global.capturedBindingType(static_cast<VariableDecl*>(d), name, use, closureTy);
  };
  auto captureBinding = [&](Decl* d, uint32_t name, bool byRef)
  {
    if (std::none_of(out.begin(), out.end(), [&](const CaptureSlot& s) { return s.decl == d && s.binding == name; }))
      out.push_back({d, byRef, nullptr, -1, nullptr, name, bindingTypeOf(d, name)});
  };
  // A parameter pack's elements: the parameter's type under the instantiation's arguments, as the walk of the copy that
  // declares the closure had them (typeInInstanceOf: whichever function lays the closure out first, a caller that holds
  // a closure an instance returned too), or as the function's emission has them (currentArgs, in its body or in a
  // lambda's in it); the parameter's own type is the template's (`Ts`).
  // Of an init-capture's (`[...w = v * 2]`), l's own or a lambda's around it: as its initializer's walk has them.
  auto packOf = [&](Decl* d) -> const Ty*
  {
    if (d->kind == NodeKind::VariableDecl)
    {
      auto noted = names.held.find(d);
      const Expr* init = static_cast<VariableDecl*>(d)->init;
      const Ty* pack = noted != names.held.end() ? noted->second : init->ty ? types.unqualified(withCurrentArgs(init->ty)) : nullptr;
      if (!pack || pack->kind != TyKind::Pack)
        pack = global.typeOfDecl(d);
      return pack && pack->kind == TyKind::Pack ? pack : nullptr;
    }
    const Ty* pack = l->closure ? global.typeInInstanceOf(d, l->closure) : nullptr;
    if (!pack || pack->kind != TyKind::Pack)
    {
      Decl* writer = l->closure ? l->closure->parent : nullptr;
      while (writer && writer->kind != NodeKind::FunctionDecl)
        writer = writer->parent;
      bool inWriter = writer && (writer == static_cast<const Decl*>(checkerChecked) || writer == currentFunction);
      pack = inWriter && currentArgs ? declType(d) : nullptr;
    }
    return pack && pack->kind == TyKind::Pack ? pack : nullptr;
  };
  // The type of the object that such an element is: an init-capture's by copy an `auto`'s, decayed.
  auto elementType = [&](Decl* d, const Ty* element)
  {
    const bool byCopy = d->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(d)->type->kind != NodeKind::LRefType;
    return byCopy ? types.decay(element) : types.stripRef(element);
  };
  for (const LambdaCapture& cap : l->captures)
  {
    if (cap.init)
    {
      // `[x = expr]`: a field of the closure, initialised from expr when the closure is made;
      // `[&x = expr]`: one pointing at what expr names.
      if (!cap.decl)
        unsupported(l, "an init-capture without its variable");
      if (cap.isPack)
      {
        // `[...w = v * 2]`: a field for each element of the pack the pattern expands to, each
        // initialised from the pattern for that element (an `auto` of its value: decayed; by
        // reference the object it names); the body's expansions of w read them (packLocals).
        Expr* pattern = static_cast<UnaryExpr*>(cap.init)->operand;
        const Ty* pack = packOf(cap.decl);
        if (!pack)
          unsupported(l, "an init-capture pack whose elements are not known");
        for (size_t k = 0; k < pack->args.size(); ++k)
          out.push_back({cap.decl, cap.byRef, pattern, int(k), elementType(cap.decl, pack->args[k])});
        continue;
      }
      out.push_back({cap.decl, cap.byRef, cap.init});
      continue;
    }
    if (cap.isThis)
    {
      thisCaptured = true;
      continue;
    }
    Decl* d = nullptr;
    for (Decl* u : names.used)
      if (localNamed(u, cap.symbol) || bindsName(u, cap.symbol))
        d = d ? d : u;
    if (!d && forConstexprVariable(l, cap.symbol))
      continue; // `[v]` of a for constexpr variable: the element's constant, which the body reads as `[]`'s does
    if (!d)
      d = cap.variable; // (one the body does not use, `[guard]` kept alive)
    if (!d)
      unsupported(l, "a capture that is not a local variable (" + sym(cap.symbol) + ")");
    if (bindingObject(d))
    {
      captureBinding(d, cap.symbol, cap.byRef); // `[mixingConnection]` of a structured binding
      continue;
    }
    if (isParameterPack(d) && !cap.expandsPack)
    {
      // `[&args]` in a pack expansion's pattern: the element the closure is made for, its type the element's.
      uint32_t element = closureTy && closureTy->kind == TyKind::Lambda ? closureTy->count : 0;
      if (element == 0)
        unsupported(l, "a capture of one element of the parameter pack " + sym(cap.symbol) + " in a lambda that is no part of a pack expansion's pattern");
      const Ty* pack = packOf(d);
      if (!pack || element > pack->args.size())
        unsupported(l, "a capture of an element of a parameter pack whose elements are not known");
      CaptureSlot slot{d, cap.byRef, nullptr, -1, elementType(d, pack->args[element - 1])};
      slot.packElement = int(element - 1);
      out.push_back(slot);
      continue;
    }
    if (std::none_of(out.begin(), out.end(), [&](const CaptureSlot& s) { return s.decl == d && !s.init; }))
      out.push_back({d, cap.byRef, nullptr});
  }
  if (l->defaultCapture != 0)
  {
    // In a pack expansion's pattern a parameter pack that the lambda names outside an expansion of its own (`([&] {
    // use(args); }(), ...)`) is the element the closure is made for, captured as `[&args]` captures it. Until 2026-12-22
    // "a fold expression that expands no parameter pack". One that it names in an expansion of its own too (`use(args,
    // args...)`) it captures whole, that element among the others (emitLambda): until 2026-12-25 it held the element twice, so
    // that a mutable one that wrote all of them read the element as it was.
    uint32_t element = closureTy && closureTy->kind == TyKind::Lambda ? closureTy->count : 0;
    for (Decl* d : names.used)
    {
      if (element && isParameterPack(d) && std::none_of(out.begin(), out.end(), [&](const CaptureSlot& s) { return s.decl == d; }))
      {
        if (PackNames written = packNamesIn(l, d); written.alone > 0 && written.all == written.alone)
        {
          const Ty* pack = packOf(d);
          if (!pack || element > pack->args.size())
            unsupported(l, "a capture of an element of a parameter pack whose elements are not known");
          CaptureSlot slot{d, l->defaultCapture == 2, nullptr, -1, elementType(d, pack->args[element - 1])};
          slot.packElement = int(element - 1);
          out.push_back(slot);
          continue;
        }
      }
      if (bindingObject(d))
      {
        for (const BindingUse& b : names.bindingUses)
          if (b.object == d)
            captureBinding(d, b.name, l->defaultCapture == 2);
        continue;
      }
      if (std::none_of(out.begin(), out.end(), [&](const CaptureSlot& s) { return s.decl == d; }))
        out.push_back({d, l->defaultCapture == 2, nullptr});
    }
    thisCaptured = thisCaptured || names.usesThis;
  }
  if (thisCaptured)
    out.push_back({nullptr, true, nullptr});
  // A parameter pack of the function or of a lambda around: a slot per element, in order (packOf). The body's names of it are typed
  // as the pack or as one element. (A generic lambda's call operator that expands it is emitted from a private copy
  // retyped per element: emitLambda.)
  std::vector<CaptureSlot> expanded;
  for (const CaptureSlot& s : out)
  {
    if (!isParameterPack(s.decl) || s.init || s.packElement >= 0)
    {
      expanded.push_back(s);
      continue;
    }
    const Ty* pack = packOf(s.decl);
    if (!pack)
      unsupported(l, "a capture of a parameter pack whose elements are not known");
    for (size_t k = 0; k < pack->args.size(); ++k)
      expanded.push_back({s.decl, s.byRef, nullptr, int(k), elementType(s.decl, pack->args[k])});
  }
  return expanded;
}

auto codegen::Emitter::capturesOfFields(LambdaExpr* l, const Ty* t, const ClosureInfo& info) -> std::vector<CaptureSlot>
{
  // (a private copy of an instantiation has variables of its own, in the same places of the text)
  auto same = [](const Decl* a, const Decl* b) { return a == b || (a && b && a->kind == b->kind && a->token == b->token && a->file == b->file); };
  GlobalScope::LambdaNames names = global.namesOfLambda(l, true);
  std::erase_if(names.used, [&](const Decl* d) { return std::none_of(info.captured.begin(), info.captured.end(), [&](const Decl* held) { return same(d, held); }); });
  std::vector<CaptureSlot> named = captureList(l, names, t);
  auto isOf = [&](const CaptureSlot& s, size_t field)
  { return s.byRef == info.byRef[field] && s.binding == info.bindings[field] && same(s.decl, info.captured[field]); };
  std::vector<CaptureSlot> out;
  std::vector<bool> taken(named.size());
  for (size_t field = 0; field < info.captured.size(); ++field)
  {
    size_t i = 0;
    while (i < named.size() && (taken[i] || !isOf(named[i], field)))
      ++i;
    if (i == named.size())
      unsupported(l, "a lambda whose captures differ from its closure's");
    taken[i] = true;
    out.push_back(named[i]);
  }
  return out;
}

auto codegen::Emitter::capturedElementPack(LambdaExpr* l, const LambdaCapture& cap) -> Decl*
{
  if (cap.init || cap.isThis || cap.expandsPack || cap.symbol == UINT32_MAX)
    return nullptr;
  // As the body names it, else the one pack of the name the function being emitted has (a capture the body does not use).
  std::unordered_set<Decl*> inner(l->params.begin(), l->params.end());
  for (const LambdaCapture& c : l->captures)
    if (c.decl)
      inner.insert(c.decl);
  std::vector<Decl*> used;
  bool usesThis = false;
  captureNames(l->body, inner, used, usesThis, nullptr, 0, l->templateParams.empty());
  for (Decl* u : used)
    if (localNamed(u, cap.symbol))
      return isParameterPack(u) && packLocals.count(u) ? u : nullptr;
  Decl* only = nullptr;
  for (auto& [d, elements] : packLocals)
    if (isParameterPack(d) && localNamed(d, cap.symbol))
    {
      if (only)
        return nullptr;
      only = d;
    }
  return only;
}

auto codegen::Emitter::bindingPlace(VariableDecl* v, uint32_t name, Node* at, const BitfieldInfo** bits) -> std::string
{
  if (bits)
    *bits = nullptr;
  if (auto it = bindingCaptures.find({v, name}); it != bindingCaptures.end())
  {
    if (!it->second.isRef)
      return it->second.addr;
    std::string r = newTemp();
    append(fn, "  ", r, " = load ptr, ptr ", it->second.addr, "\n");
    return r;
  }
  Expr* declared = nullptr;
  for (Expr* b : v->structuredBindings)
    if (b && b->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(b)->name.empty() && static_cast<NameExpr*>(b)->name.last().symbol == name)
      declared = b;
  std::string out;
  if (!declared || !bindingAddress(v, declared, out))
    unsupported(at, "a capture of the structured binding " + sym(name) + " where the object it is a part of is not known");
  if (bits && lvalueBitfield.first == declared)
    *bits = lvalueBitfield.second;
  return out;
}

auto codegen::Emitter::bindsName(Decl* d, uint32_t symbol) -> bool
{
  if (!d || d->kind != NodeKind::VariableDecl)
    return false;
  for (Node* b : static_cast<VariableDecl*>(d)->structuredBindings)
    if (b && b->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(b)->name.empty() && static_cast<NameExpr*>(b)->name.last().symbol == symbol)
      return true;
  return false;
}

auto codegen::Emitter::forConstexprVariable(LambdaExpr* l, uint32_t symbol) -> bool
{
  auto holds = [&](Node* root)
  {
    bool found = false;
    forEachNode(root, [&](Node* n) { found = found || (n->kind == NodeKind::LambdaExpr && n->token == l->token); }); // (l may be a copy)
    return found;
  };
  for (Decl* d = l->closure ? l->closure->parent : nullptr; d; d = d->parent)
  {
    if (d->kind != NodeKind::FunctionDecl || !static_cast<FunctionDecl*>(d)->body)
      continue;
    bool found = false;
    forEachNode(static_cast<FunctionDecl*>(d)->body, [&](Node* n)
    {
      if (found || n->kind != NodeKind::ForConstexprStmt)
        return;
      auto* fc = static_cast<ForConstexprStmt*>(n);
      auto* v = static_cast<TemplateParamDecl*>(fc->var);
      if (v->isType || v->name != symbol)
        return;
      found = holds(fc->body);
      for (Stmt* each : fc->elementBodies)
        found = found || holds(each);
    });
    if (found)
      return true;
  }
  return false;
}

auto codegen::Emitter::captureType(Decl* d, Expr* init, const GlobalScope::LambdaNames& names, LambdaExpr* l, const Ty* t) -> const Ty*
{
  if (const Ty* held = global.capturedType(d, init, names, l, t))
    return held;
  unsupported(l, "a capture of " + (d->kind == NodeKind::VariableDecl ? sym(static_cast<VariableDecl*>(d)->name.last().symbol) : std::string("a parameter")) +
                     " whose type the code generator could not work out");
}

auto codegen::Emitter::closureStructName(const Ty* t) -> std::string
{
  t = types.unqualified(t); // `const auto f = [..]{..}`: the const variable holds the same closure
  if (auto mine = closureNames.find(t); mine != closureNames.end())
    return mine->second;
  auto lock = sharedLock();
  ClosureInfo& info = closures[t];
  if (info.structName.empty())
    info.structName = irTypeName("%closure.", t);
  closureNames.emplace(t, info.structName);
  return info.structName;
}

auto codegen::Emitter::closureFor(const Ty* t, Node* at, bool) -> ClosureInfo&
{
  t = types.unqualified(t);
  noteLayout(t); // (as structFor notes a class: laid out again when one that it holds by value is)
  if (auto mine = closureCache.find(t); mine != closureCache.end())
    return *mine->second;
  if (ClosureInfo* known; sh.finalClosures.find(t, known))
    return *closureCache.emplace(t, known).first->second;
  auto known = [&](ClosureInfo& info) -> ClosureInfo&
  {
    if (info.laidOut)
    {
      closureCache.emplace(t, &info);
      if (mayPublish())
        sh.finalClosures.publish(t, &info);
      return info;
    }
    Restore<bool> layoutRestore(failingAtLayout);
    failingAtLayout = true;
    fail(at, "the closure of " + irString(t) + " could not be laid out (" + info.failure + ")", info.failureShown);
  };
  {
    auto lock = sharedLock(); // a laid-out closure does not change, so its reference may be read after
    if (auto it = closures.find(t); it != closures.end() && (it->second.laidOut || !it->second.failure.empty()))
      return known(it->second);
  }
  // Laid out without the lock (its captures' classes may be laid out meanwhile, as structFor lays a class out) and published
  // under it whole, the first layout of the closure taken where two emitters laid it out at once (the same layout).
  size_t errorsBefore = errors.size();
  ClosureInfo info;
  std::string line;
  try
  {
    layOutClosure(t, at, info, line);
  }
  catch (Unsupported&)
  {
    // Every use, the first one like the others, reports the closure and why: the same lines
    // whichever function asks first. None where the lambda's text holds an error the checker reported (an init-capture
    // naming a member the class does not have): the failure follows from that error, which the build fails with, as a
    // failure on an expression that holds one does (fail). Until 2026-12-13 it was reported beside the checker's error,
    // and a compile server whose closure was laid out before the edit that made the error reported the checker's alone
    // (kpp/server_closure_of_a_capture_naming_a_member_taken_out_reports_only_the_checker_error).
    std::string why = lastFailure;
    errors.resize(errorsBefore);
    auto lock = sharedLock();
    ClosureInfo& failed = closures[t];
    if (!failed.laidOut && failed.failure.empty())
    {
      failed.failure = why;
      failed.failureShown = lastFailureAsked && !lambdaHoldsCheckerError(t);
      ++sh.failedLayouts;
    }
    return known(failed);
  }
  auto lock = sharedLock();
  ClosureInfo& published = closures[t];
  if (published.laidOut || !published.failure.empty())
    return known(published);
  decls += line;
  published = std::move(info);
  return published;
}

auto codegen::Emitter::closureFields(LambdaExpr* l, const Ty* t, ClosureInfo& info) -> void
{
  const GlobalScope::LambdaNames names = global.closureNames(l, t);
  for (const CaptureSlot& s : captureList(l, names, t))
  {
    info.captured.push_back(s.decl);
    info.byRef.push_back(s.byRef);
    info.inits.push_back(s.init);
    info.bindings.push_back(s.binding);
    if (s.binding != UINT32_MAX)
    {
      // A structured binding: its own type (what it names; by reference the field points at it).
      if (!s.bindingType || !s.bindingType->isKnown() || types.isDependent(s.bindingType))
        unsupported(l, "a capture of the structured binding " + sym(s.binding) + " whose type the code generator could not work out");
      info.fieldTypes.push_back(types.stripRef(s.bindingType));
      continue;
    }
    // `this`: a pointer field; the class it points to is the writer's (enclosingClass).
    // An element of a parameter pack: its own type (`Ts&... ts`: the object an element refers to).
    info.fieldTypes.push_back(s.element >= 0 || s.packElement >= 0 ? s.elementType : s.decl ? captureType(s.decl, s.init, names, l, t) : types.pointer(types.voidType()));
  }
}

auto codegen::Emitter::closureFieldsStand(const Ty* t, const ClosureInfo& laidOut) -> bool
{
  LambdaExpr* l = lambdaOf(t);
  if (!l)
    return false;
  ClosureInfo now;
  const ErrorsSoFar before = errorsSoFar();
  try
  {
    closureFields(l, t, now);
  }
  catch (Unsupported&)
  {
    takeErrorsBack(before); // (not this build's error: codegen in full reports it where the closure is laid out)
    return false;
  }
  return now.captured == laidOut.captured && now.byRef == laidOut.byRef && now.bindings == laidOut.bindings &&
         now.fieldTypes == laidOut.fieldTypes;
}

auto codegen::Emitter::layOutClosure(const Ty* t, Node* at, ClosureInfo& info, std::string& line) -> void
{
  LambdaExpr* l = lambdaOf(t); // the instantiation's own lambda, or its element's: the same whoever lays it out
  if (!l)
    unsupported(at, "a lambda without its expression");
  // Laid out aside and published whole: a capture that fails (an unsupported one, a field whose
  // class cannot be laid out) leaves the closure unbuilt for every later use, not half built.
  info.structName = closureStructName(t);
  closureFields(l, t, info);
  // The checker answers a closure's traits and whether its destructor may throw from what it holds
  // by value as it sees it (GlobalScope::closureValueParts): the parts laid out here, or an error,
  // never a trait of another class than the one built (isTriviallyCopyable choosing memcpy for a
  // closure holding a String).
  if (std::optional<std::vector<GlobalScope::ClosurePart>> seen = global.closureValueParts(t))
  {
    std::vector<const Ty*> built, told;
    for (size_t i = 0; i < info.fieldTypes.size(); ++i)
      if (!info.byRef[i])
        built.push_back(info.fieldTypes[i]);
    for (const GlobalScope::ClosurePart& p : *seen)
      told.push_back(p.type);
    std::sort(built.begin(), built.end());
    std::sort(told.begin(), told.end());
    if (built != told)
    {
      auto list = [&](const std::vector<const Ty*>& v)
      {
        std::string s;
        for (const Ty* p : v)
          append(s, (s.empty() ? "" : ", "), types.toString(p, &symbols));
        return s.empty() ? std::string("nothing") : s;
      };
      fail(l, "the checker sees this lambda holding " + list(told) + " by value, and its closure is laid out holding " + list(built));
    }
  }
  line = info.structName + " = type { ";
  for (size_t i = 0; i < info.fieldTypes.size(); ++i)
    append(line, (i ? ", " : ""), (info.byRef[i] ? std::string("ptr") : llType(info.fieldTypes[i], at)));
  line += info.fieldTypes.empty() ? "i8 }\n" : " }\n";
  const Ty* ft = t;
  std::string params;
  for (size_t i = 0; i < ft->args.size(); ++i)
    append(params, (i ? ", " : ""), irString(ft->args[i]));
  info.functionName = "@\"" + irString(t) + "::operator()(" + params + ")\"";
  info.laidOut = true;
}

auto codegen::Emitter::layOutClosuresIn(Node* n) -> void
{
  if (!n)
    return;
  switch (n->kind)
  {
    case NodeKind::LambdaExpr:
    {
      auto* l = static_cast<LambdaExpr*>(n);
      for (const LambdaCapture& c : l->captures)
        layOutClosuresIn(c.init);
      if (isLambda(l->ty))
      {
        closureFor(l->ty, l, true);
        noteClosureWriter(l->ty); // (a statement with an error may make no closure: the one laid out for it goes with its function)
      }
      return;
    }
    case NodeKind::CallExpr:
      layOutClosuresIn(static_cast<CallExpr*>(n)->callee);
      for (Expr* a : static_cast<CallExpr*>(n)->args)
        layOutClosuresIn(a);
      return;
    case NodeKind::MemberExpr: layOutClosuresIn(static_cast<MemberExpr*>(n)->base); return;
    case NodeKind::IndexExpr:
      layOutClosuresIn(static_cast<IndexExpr*>(n)->base);
      for (Expr* a : static_cast<IndexExpr*>(n)->args)
        layOutClosuresIn(a);
      return;
    case NodeKind::UnaryExpr:
    {
      // (not of an expansion of no element: its pattern is typed for none. Until 2026-12-29 `count([args] { ... }()...)` was an
      // error where args has none.)
      auto* u = static_cast<UnaryExpr*>(n);
      if (!(isPackExpansion(u) && u->ty && u->ty->kind == TyKind::Pack && u->ty->args.empty()))
        layOutClosuresIn(u->operand);
      return;
    }
    case NodeKind::BinaryExpr:
      layOutClosuresIn(static_cast<BinaryExpr*>(n)->lhs);
      layOutClosuresIn(static_cast<BinaryExpr*>(n)->rhs);
      return;
    case NodeKind::ConditionalExpr:
      layOutClosuresIn(static_cast<ConditionalExpr*>(n)->cond);
      layOutClosuresIn(static_cast<ConditionalExpr*>(n)->then);
      layOutClosuresIn(static_cast<ConditionalExpr*>(n)->else_);
      return;
    case NodeKind::CastExpr: layOutClosuresIn(static_cast<CastExpr*>(n)->operand); return;
    case NodeKind::NamedCastExpr: layOutClosuresIn(static_cast<NamedCastExpr*>(n)->operand); return;
    case NodeKind::FunctionalCastExpr:
      for (Expr* a : static_cast<FunctionalCastExpr*>(n)->args)
        layOutClosuresIn(a);
      return;
    case NodeKind::NewExpr:
      for (Expr* a : static_cast<NewExpr*>(n)->placement)
        layOutClosuresIn(a);
      for (Expr* a : static_cast<NewExpr*>(n)->args)
        layOutClosuresIn(a);
      return;
    case NodeKind::BraceInitExpr:
      for (Expr* a : static_cast<BraceInitExpr*>(n)->args)
        layOutClosuresIn(a);
      return;
    case NodeKind::ParenExpr: layOutClosuresIn(static_cast<ParenExpr*>(n)->inner); return;
    case NodeKind::ThrowExpr: layOutClosuresIn(static_cast<ThrowExpr*>(n)->operand); return;
    default: return;
  }
}

auto codegen::Emitter::closureValueFields(const Ty* t, Node* at) -> std::vector<std::pair<uint32_t, const Ty*>>
{
  ClosureInfo& info = closureFor(t, at);
  std::vector<std::pair<uint32_t, const Ty*>> fields;
  for (size_t i = 0; i < info.captured.size(); ++i)
    if (info.captured[i] && !info.byRef[i])
      fields.push_back({uint32_t(i), info.fieldTypes[i]});
  return fields;
}

auto codegen::Emitter::copyClosure(const std::string& dst, const std::string& src, const Ty* t, Node* at, Given given) -> void
{
  given = requireObjectCopy(t, given, at).parts;
  ClosureInfo& info = closureFor(t, at);
  InlineParts parts(*this, at); // (each capture copied is destroyed if a later one's copy throws)
  for (size_t i = 0; i < info.captured.size(); ++i)
  {
    std::string to = gep(info.structName, dst, uint32_t(i)), from = gep(info.structName, src, uint32_t(i));
    if (info.captured[i] && !info.byRef[i])
    {
      transferPart(to, from, info.fieldTypes[i], at, given);
      parts.built(to, info.fieldTypes[i]);
      continue;
    }
    std::string v = newTemp(); // a pointer: by reference, `this`
    append(fn, "  ", v, " = load ptr, ptr ", from, "\n");
    append(fn, "  store ptr ", v, ", ptr ", to, "\n");
  }
}

auto codegen::Emitter::initializeClosure(const std::string& addr, const Ty* t, Expr* init, Node* at) -> void
{
  Expr* inner = init;
  while (inner && inner->kind == NodeKind::ParenExpr)
    inner = static_cast<ParenExpr*>(inner)->inner;
  if (inner && inner->kind == NodeKind::LambdaExpr && types.unqualified(inner->ty) == types.unqualified(t))
  {
    makeClosure(static_cast<LambdaExpr*>(inner), addr);
    return;
  }
  if (inner && inner->kind == NodeKind::CallExpr && inner->ty && !inner->ty->isReference() && types.unqualified(inner->ty) == types.unqualified(t))
  {
    // `auto f = makeCounter(3);`, `return makeCounter(i);`: the call builds its closure in the
    // object itself (guaranteed elision, [dcl.init] 17.6.1), as a class result is
    // (initializeFrom). It was built in a temporary and moved, each capture's move constructor run
    // and the moved-from one destroyed.
    Value v = callValue(static_cast<CallExpr*>(inner), addr);
    if (v.text != addr)
      unsupported(at, "a call that built its closure result somewhere else than the object it initialises");
    return;
  }
  if (inner && inner->kind == NodeKind::FunctionalCastExpr && inner->ty && !inner->ty->isReference() && types.unqualified(inner->ty) == types.unqualified(t))
  {
    constructClosure(t, static_cast<FunctionalCastExpr*>(inner)->args, addr, at); // `D copy = D{f};`
    return;
  }
  if (inner && inner->kind == NodeKind::BraceInitExpr)
  {
    // `D f = {};`, a member's `f({})`, `return {};`: the closure of a lambda without captures ([expr.prim.lambda.closure] 15), or
    // the one that the braces hold. Until 2026-12-29 "codegen does not support the expression kind BraceInitExpr yet".
    constructClosure(t, Span<Expr*>{&inner, 1}, addr, at);
    return;
  }
  auto closureOf = [&](Expr* x)
  {
    return x && x->ty && withCurrentArgs(types.unqualified(types.stripRef(x->ty))) == withCurrentArgs(types.unqualified(t));
  };
  if (auto* c = inner && inner->kind == NodeKind::ConditionalExpr ? static_cast<ConditionalExpr*>(inner) : nullptr;
      c && c->then && closureOf(c->then) && closureOf(c->else_))
  {
    // `auto f = c ? make(1) : make(2);`, `return c ? make(3) : make(4);`: the chosen branch builds
    // the closure in the object itself (guaranteed elision, [expr.cond] 7 and [dcl.init] 17.6.1), as
    // initializeFrom does for a class (conditionalValueOf); an lvalue branch is copied into it.
    Value cond = convert(rvalue(c->cond), types.boolType(), at, false, ConversionContext::Direct);
    std::string tL = newLabel("cond.then"), eL = newLabel("cond.else"), jL = newLabel("cond.end");
    append(fn, "  br i1 ", cond.text, ", label %", tL, ", label %", eL, "\n");
    for (int branch = 0; branch < 2; ++branch)
    {
      startBlock(branch == 0 ? tL : eL);
      size_t temps = statementTemps.size();
      initializeClosure(addr, t, branch == 0 ? c->then : c->else_, at);
      keepOperandTemps(temps); // (a branch's own temporaries, built only when it ran)
      emitBranch(jL);
    }
    startBlock(jL);
    return;
  }
  Value v = rvalue(init);
  if (isClass(v.ty))
  {
    // A class derived from the closure type (the overload-set idiom given lambdas): its base
    // subobject, copied (moved from a temporary, which the statement still destroys whole).
    constructFromValue(addr, v, init, t, at);
    return;
  }
  if (!isLambda(v.ty))
    unsupported(at, "initialising a lambda variable from something else");
  requireSameClosure(v.ty, t, false, at); // (`decltype(l1) f = l2;`)
  if (v.isTemporary && relocatesBitwise(t, at))
  {
    // Its bytes are the closure now: the statement no longer destroys the temporary.
    for (size_t i = statementTemps.size(); i-- > 0;)
      if (statementTemps[i].addr == v.text)
        statementTemps.erase(statementTemps.begin() + i);
    copyBytes(addr, v.text, t, at);
    return;
  }
  copyClosure(addr, v.text, t, at, givenBy(init, v.isTemporary));
}

auto codegen::Emitter::constructClosure(const Ty* t, Span<Expr*> args, const std::string& into, Node* at) -> Value
{
  t = types.unqualified(t);
  if (args.size() == 1 && args[0] && args[0]->kind == NodeKind::BraceInitExpr)
    args = static_cast<BraceInitExpr*>(args[0])->args;
  Expr* pack = args.size() == 1 && isPackExpansion(args[0]) ? static_cast<UnaryExpr*>(args[0])->operand : nullptr;
  size_t given = pack ? packElementCount(pack, at) : args.size();
  if (given > 1)
    unsupported(at, "a lambda's closure made from several values");
  if (given == 0 && global.closureHasCaptures(withCurrentArgs(t)))
    fail(at, "this lambda's closure has no default constructor: it has captures");
  std::string addr = into.empty() ? newObjectSlot(t, at) : into;
  if (given == 0)
  {
    // (that of an element of an expansion whose pattern writes the lambda in the type, `made(decltype([](Ts a) { ...
    // }){})(args)...`: its operator is emitted where the pattern is typed for the element, emitUnmadeCallOperator)
    if (withCurrentArgs(t)->count != 0)
      emitCallOperatorWrittenHere(withCurrentArgs(t));
    storeZero(t, addr, at);
  }
  else if (pack)
    forEachPackElement(pack, at, [&](size_t) { initializeClosure(addr, t, pack, at); });
  else
    initializeClosure(addr, t, args[0], at);
  if (!into.empty())
    return {addr, t, false};
  if (needsDestruction(t, at))
    statementTemps.push_back({addr, t});
  return {addr, t, true};
}

auto codegen::Emitter::requireSameClosure(const Ty* given, const Ty* closure, bool reference, Node* at) -> void
{
  // Another lambda's closure (`decltype(l1) f = l2;`, `take(l2)` with `take(decltype(l1))` or `take(const
  // decltype(l1)&)`, `const decltype(l1)& r = l2;`, all of which C++ rejects: each lambda's closure is a type
  // of its own, with no conversion to another's). Until 2026-11-08 its bytes were taken for this closure's,
  // and a call ran this lambda's body on the other one's captures. The types compared after the current
  // template arguments, as conditionalObject compares them.
  const Ty* have = given ? withCurrentArgs(types.unqualified(types.stripRef(given))) : nullptr;
  const Ty* want = closure ? withCurrentArgs(types.unqualified(types.stripRef(closure))) : nullptr;
  if (!have || !want || !isLambda(have) || !isLambda(want) || have == want)
    return;
  fail(at, std::string(reference ? "a reference to a closure bound to" : "a closure initialised from") + " another lambda's closure (" +
               types.toString(have, &symbols) + " to " + types.toString(want, &symbols) +
               "): each lambda's closure is a type of its own, with no conversion to another's");
}

auto codegen::Emitter::refuseBitFieldCapture(Expr* init, LambdaExpr* l) -> void
{
  // `[&v = x.bits]` is `auto& v = x.bits;`. Until 2026-12-22 the closure referred to the unit that holds the field and its neighbours.
  if (!bindsBitField(init))
    return;
  if (types.stripRef(init->ty)->isConst)
    unsupported(l, "a const bit-field captured by reference");
  fail(l, "a bit-field captured by reference: a non-const lvalue reference binds no bit-field (C++ refuses it, [dcl.init.ref] 5)");
}

auto codegen::Emitter::capturedPlace(Expr* init, const std::string& field, LambdaExpr* l) -> std::string
{
  const Ty* named = init->ty && init->ty->isKnown() && !types.isDependent(init->ty) ? types.lref(types.stripRef(init->ty)) : nullptr;
  const bool kept = extendingParts.count(field) != 0;
  return named ? referenceTarget(named, init, false, kept, l, "capture") : boundPlace(init, kept);
}

auto codegen::Emitter::noteClosureWriter(const Ty* t, bool emitsOperator) -> void
{
  auto lock = sharedLock();
  ClosureWriter& writer = sh.closureWriters[types.unqualified(t)];
  if (!writer.writtenIn.empty() && !emitsOperator)
    return;
  writer.ownerHashed = false;
  writer.writtenIn = currentFunctionName;
  writer.owner = owner == currentFunctionName ? std::string() : owner;
  writer.writtenInContext = currentContext;
  writer.enclosingClass = currentClassTy;
}

auto codegen::Emitter::makeClosure(LambdaExpr* l, const std::string& into) -> Value
{
  const Ty* t = l->ty;
  if (!isLambda(t))
    unsupported(l, "a lambda whose type is unknown");
  ClosureInfo info = closureFor(t, l, true);
  noteClosureWriter(t);
  // This lambda's own captures, field by field (in a private copy of an instantiation they name
  // the copy's locals; the layout was read from the instantiation's).
  const std::vector<CaptureSlot> slots = capturesOfFields(l, t, info);
  std::string slot = into.empty() ? newObjectSlot(t, l) : into;
  InlineParts parts(*this, l); // (each capture made is destroyed if a later one's copy throws)
  for (size_t i = 0; i < info.captured.size(); ++i)
  {
    std::string field = gep(info.structName, slot, uint32_t(i));
    partOf(field, slot); // (`[l = InitializerList<T>{a, b}]`, `[&r = make().name]`: what a variable's closure refers to lives as long as it)
    Decl* d = slots[i].decl;
    if (!d)
    {
      append(fn, "  store ptr ", thisPointer(l), ", ptr ", field, "\n");
      continue;
    }
    // (`[x = v]` copy-initializes it, `[x(v)]` and `[x{v}]` directly)
    auto* declared = slots[i].init && d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d) : nullptr;
    const ConversionContext context = initializationContext(declared && (declared->bracedInit || declared->parenthesizedInit));
    if (slots[i].init && slots[i].element >= 0)
    {
      // An init-capture pack's fields (captureList): the pattern once for each element, in order.
      if (slots[i].element != 0)
        continue; // (filled with the first)
      size_t first = i;
      forEachPackElement(slots[first].init, l, [&](size_t k)
      {
        size_t at = first + k;
        if (at >= slots.size() || slots[at].decl != d)
          unsupported(l, "an init-capture pack whose elements are not the closure's");
        std::string elementField = gep(info.structName, slot, uint32_t(at));
        partOf(elementField, slot);
        if (slots[at].byRef)
        {
          refuseBitFieldCapture(slots[at].init, l);
          append(fn, "  store ptr ", capturedPlace(slots[at].init, elementField, l), ", ptr ", elementField, "\n");
        }
        else
        {
          initializeFrom(elementField, info.fieldTypes[at], slots[at].init, l, context);
          parts.built(elementField, info.fieldTypes[at]);
        }
      });
      continue;
    }
    // By copy: from the variable as the code here sees it, const where that is the copy of a lambda which is not mutable, though
    // the closure holds it as the variable's own type.
    auto seen = [&](const Ty* held) {
      return global.capturedFromConst(d, t, slots[i].binding) ? types.qualified(held, true, held->isVolatile) : held;
    };
    if (slots[i].init && slots[i].byRef)
    {
      // `[&entities = this->entities]`: the field points at what the initializer names.
      refuseBitFieldCapture(slots[i].init, l);
      append(fn, "  store ptr ", capturedPlace(slots[i].init, field, l), ", ptr ", field, "\n");
      continue;
    }
    if (slots[i].init)
    {
      initializeFrom(field, info.fieldTypes[i], slots[i].init, l, context); // `[x = expr]`
      parts.built(field, info.fieldTypes[i]);
      continue;
    }
    if (slots[i].binding != UINT32_MAX)
    {
      // A structured binding captured on its own: by reference the place it names, by copy its
      // value (a bit-field's read from its bits).
      const BitfieldInfo* bits = nullptr;
      std::string place = bindingPlace(static_cast<VariableDecl*>(d), slots[i].binding, l, &bits);
      const Ty* ft = info.fieldTypes[i];
      if (info.byRef[i])
      {
        if (bits)
          fail(l, "the structured binding " + sym(slots[i].binding) + " of a bit-field captured by reference: a bit-field cannot be ([expr.prim.lambda.capture] 12)");
        append(fn, "  store ptr ", place, ", ptr ", field, "\n");
      }
      else if (bits)
        store(loadBitfield(place, *bits, ft, l), field, ft, l);
      else if (isClass(ft))
      {
        constructFromPlace(field, ft, place, seen(ft), l, false);
        parts.built(field, ft);
      }
      else if (isLambda(ft))
      {
        copyClosure(field, place, ft, l, GlobalScope::givenAs(types.lref(seen(ft))));
        parts.built(field, ft);
      }
      else if (ft->kind == TyKind::Array)
      {
        transferArray(field, place, ft, l, GlobalScope::givenAs(types.lref(seen(ft))), false);
        parts.built(field, ft);
      }
      else
        store(load(place, ft, l), field, ft, l);
      continue;
    }
    Local* found = nullptr;
    // `[&args]` of element k: the pattern's mention of the pack names element k where the closure is built
    // (forEachPackElement binds it), the element the closure's type was made for.
    // (or the body of a lambda that captured it, for a lambda in that one)
    if (slots[i].packElement >= 0 && !(elementInEffect ? elementInEffect->elementIndex == uint32_t(slots[i].packElement) : capturedLocals.count(d) != 0))
      unsupported(l, "a closure made for element " + std::to_string(slots[i].packElement) + " of the parameter pack " + writtenName(d) +
                         " built where " + (elementInEffect ? "element " + std::to_string(elementInEffect->elementIndex) : std::string("no element")) + " is bound");
    if (slots[i].element >= 0)
    {
      // An element of a parameter pack: the function's own (or, in a lambda, its closure's field).
      auto pack = packLocals.find(d);
      if (pack == packLocals.end() || size_t(slots[i].element) >= pack->second.size())
        unsupported(l, "a capture of a parameter pack the function being emitted does not have");
      found = &pack->second[slots[i].element];
    }
    else
    {
      auto own = locals.find(d);
      if (own == locals.end())
      {
        // One that the lambda's body does not name, found by the walk of the function as written, in a function emitted
        // from a private copy: the copy's variable of that place and name.
        const uint32_t name = d->kind == NodeKind::ParamDecl ? static_cast<ParamDecl*>(d)->name
                              : d->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(d)->name.empty() ? static_cast<VariableDecl*>(d)->name.last().symbol
                                                                                                                  : UINT32_MAX;
        own = std::find_if(locals.begin(), locals.end(), [&](const auto& local)
          { return local.first && local.first->token == d->token && local.first->file == d->file && name != UINT32_MAX && localNamed(local.first, name); }); // (none: `this`)
      }
      if (own == locals.end())
        unsupported(l, "a capture of a variable the function being emitted does not have");
      found = &own->second;
    }
    Local& local = *found;
    std::string addr = local.addr;
    if (local.isRef && !local.inlineValue.empty())
      addr = local.inlineValue; // (a reference parameter: its value, referenceByValue)
    else if (local.isRef)
    {
      addr = newTemp();
      append(fn, "  ", addr, " = load ptr, ptr ", local.addr, "\n");
    }
    if (info.byRef[i])
      append(fn, "  store ptr ", addr, ", ptr ", field, "\n");
    else if (isAggregate(info.fieldTypes[i]))
    {
      if (isClass(info.fieldTypes[i]))
        constructFromPlace(field, info.fieldTypes[i], addr, seen(info.fieldTypes[i]), l, false); // (direct-initialized, [expr.prim.lambda.capture] 15: as `W c(a)`)
      else
        copyClosure(field, addr, info.fieldTypes[i], l, GlobalScope::givenAs(types.lref(seen(info.fieldTypes[i])))); // `[f]` of a closure
      parts.built(field, info.fieldTypes[i]);
    }
    else if (info.fieldTypes[i]->kind == TyKind::Array)
    {
      // `[a]` of an array: a copy, element by element ([expr.prim.lambda.capture] 15)
      transferArray(field, addr, info.fieldTypes[i], l, GlobalScope::givenAs(types.lref(seen(info.fieldTypes[i]))), false);
      parts.built(field, info.fieldTypes[i]);
    }
    else
      store(load(addr, info.fieldTypes[i], l), field, info.fieldTypes[i], l);
  }
  bool first = false; // this emitter emits the operator (a generic lambda's is emitted per call, once its types are known)
  {
    auto lock = sharedLock();
    if (!isGenericLambda(t))
      first = sh.closuresEmitted.insert(t).second;
  }
  if (first)
  {
    // (Several functions write one closure: a default member initializer's lambda each constructor,
    // a default argument's each call site: lambdaHome is the lambda's, whoever writes it. Its writer is the one whose
    // texts hold the operator, not the first that came to the lambda, which another thread may have overtaken since: an
    // edit takes both with the writer. Until 2026-12-25 an edit of the first one had the operator emitted a second time
    // beside the other's ("invalid redefinition of function"; spec
    // kpp/server_lambda_of_a_member_s_default_that_several_functions_make_has_one_operator).)
    noteClosureWriter(t, true);
    NameHome home(*this, lambdaHome(l, info.functionName));
    emitLambda(l, t, types.function(t->inner ? t->inner : types.voidType(), t->args, false), info.functionName, nullptr);
  }
  if (!into.empty())
    return {slot, t, false};
  if (needsDestruction(t, l))
    statementTemps.push_back({slot, t});
  return {slot, t, true};
}

auto codegen::Emitter::resetFunctionState() -> void
{
  // (fn's, allocas' and ehBlocks' buffers kept: a function's text grows in them without allocating again)
  std::string keptFn = std::move(fn), keptAllocas = std::move(allocas), keptEhBlocks = std::move(ehBlocks);
  static_cast<FunctionBody&>(*this) = FunctionBody{};
  keptFn.clear();
  keptAllocas.clear();
  keptEhBlocks.clear();
  fn = std::move(keptFn);
  allocas = std::move(keptAllocas);
  ehBlocks = std::move(keptEhBlocks);
  recursionDepth = 0;
}

auto codegen::Emitter::functionText(std::string header) -> std::string
{
  if (!targetFeatures.empty())
  {
    // Its SSE operations' instructions of an extension (sseExtension): the function compiled for it. LLVM takes a
    // function's target-features in place of the command line's; kpp gives clang none, so they add to the target's
    // baseline. Then not always inlined: LLVM inlines an always-inline function into any caller, one compiled for the
    // baseline too, whose instruction selection has no such instruction ("Cannot select"); an ordinary one only into a
    // caller with it.
    size_t body = header.rfind("{\nentry:");
    if (size_t at = header.rfind(" alwaysinline ", body); at != std::string::npos && at > header.rfind(')', body))
      header.erase(at + 1, std::string_view("alwaysinline ").size());
    std::string features; // (and a target attribute's, targetAttribute; one it takes away kept as "-evex512")
    for (const std::string& feature : targetFeatures)
      append(features, (features.empty() ? "" : ","), (feature[0] == '-' ? feature : "+" + feature));
    header.insert(header.rfind("{\nentry:"), "\"target-features\"=\"" + features + "\" ");
  }
  if (usesEH)
    header.insert(header.rfind("{\nentry:"), "personality ptr " + personality() + " ");
  if (size_t line = debugFile ? lineOf(debugAt, debugFile) : 0)
    return debugLines(header, line);
  append(header, allocas, fn, ehBlocks, "}\n\n");
  return header;
}

auto codegen::Emitter::closureWriterOf(const Ty* t) -> ClosureWriter
{
  auto lock = sharedLock();
  auto it = sh.closureWriters.find(types.unqualified(t));
  return it == sh.closureWriters.end() ? ClosureWriter{} : it->second;
}

auto codegen::Emitter::emitLambda(LambdaExpr* l, const Ty* t, const Ty* callTy, const std::string& name, const TemplateArgs* args) -> void
{
  ClosureInfo info = closureFor(t, l);
  ClosureWriter writer = closureWriterOf(t);
  // A generic lambda's instance: the definition that holds its code holds the copy of its body that these arguments made, which a compile
  // server's resolver makes anew when it read a change, and gives by the lambda (rebuildModules' rechecked). Until 2026-12-23 the code
  // stayed where the function around it read nothing of the change, SILENT: `auto f = []<typename T>(const T&) { if constexpr (T::SIZE
  // == 4) return 4; else return 8; };` in main, called with an Item, went on returning 4 after an edit had made Item's SIZE 8 (spec
  // kpp/server_generic_lambda_that_alone_reads_a_change_is_made_again).
  if (args && isGenericLambda(t))
    noteInlined(types.unqualified(t)->decl);
  // Written outside any function (LambdaExpr::ownFunction: a global's or a static member's initializer, a data member's default,
  // a default argument), each of its lines is a position the code holds (--debug-info: its DISubprogram's, its statements'),
  // held by the definition that emits it (Shared::Definition::positions): a global's constructor, a constant's call operator
  // emitted on its own (emitOwnCallOperator), the function whose code made the closure first (a data member's default, a default
  // argument) or called a generic one's instance. A line moved above it or in it emits that definition again (rebuildLLVM's
  // positions' pass), as a moved line emits again a function a lambda is written in (BodyGraft's movedLines). Until 2026-12-13
  // only a constant's call operator held one, its first: after a comment added above `auto twice = [](i32 x) { ... };`, or
  // in a constant's lambda's body, the operator kept the lines of the build before (--verify-incremental with --debug-info:
  // "what it wrote differs"; spec kpp/server_lambda_written_outside_a_function_has_its_lines_after_lines_added_above_and_in_it).
  // (The lines of its tokens: one with none, empty or a comment, holds no code.)
  // So does one written in a function whose operator is emitted on its own, as no function's emission makes it (emitUnmadeCallOperator).
  if (sh.debugInfo && moduleCount > 1 && (l->ownFunction || owner == name) && l->closure && l->closure->file && l->closure->file->tokens &&
      l->body && l->body->kind == NodeKind::BlockStmt)
  {
    const ParsedFile* file = l->closure->file;
    const std::vector<Token>& toks = *file->tokens;
    const LineStarts& starts = linesOf(file);
    uint32_t end = std::min<uint32_t>(static_cast<BlockStmt*>(l->body)->endToken + 1, uint32_t(toks.size()));
    for (uint32_t k = l->token, held = UINT32_MAX; k < end; ++k)
      if (uint32_t line = uint32_t(starts.line(toks[k].offset)); line != held)
        positionsNow.push_back({file, held = line});
  }
  FunctionState saved = saveState();
  uint64_t retypesBefore = wholeRetypes;
  const TemplateArgs* savedArgs = currentArgs;
  ParsedFile* savedFile = currentFile;
  std::string savedName = currentFunctionName;
  Restore<std::string> nameRestore(currentFunctionName, savedName);
  currentFunctionName = name; // what the operator's own statics and filters are named after
  Restore<const DataDefining*> dataRestore(dataNow);
  dataNow = nullptr;
  // Its diagnostics name the function it is written in as the requester, not the function that
  // happened to emit it first.
  Restore<std::string> requesterRestore(currentRequestedBy);
  currentRequestedBy = writer.writtenIn;
  // As an error says it: the function it is written in and its line, which a lambda's closure
  // tag would not tell a reader (A, 2026-11-04).
  Restore<std::string> contextRestore1(currentContext);
  Restore<std::string> contextRestore2(currentRequestedByContext);
  // An error's notes: the chain of the function it is written in, when emitted in the middle of that
  // function's own emission (as its uses emit it); emitted from elsewhere, none.
  Restore chainRestore(currentChain);
  Restore chainOwnerRestore(chainOwner);
  // (a lambda in a lambda: the outer one's owner, still)
  if (savedName == writer.writtenIn && !writer.writtenIn.empty())
    chainOwner = chainOwner.empty() ? writer.writtenInContext : chainOwner;
  else
    currentChain.reset(), chainOwner.clear();
  {
    size_t line = lineOf(l, l->closure && l->closure->file ? l->closure->file : currentFile);
    currentContext = "a lambda" + (writer.writtenInContext.empty() ? std::string() : " in " + writer.writtenInContext) +
                     (line ? ", line " + std::to_string(line) : std::string());
    currentRequestedByContext.clear();
  }
  struct ContextRestore
  {
    ~ContextRestore()
    {
      lambda = savedLambda;
      initializer = savedInitializer;
    }

    Decl*& lambda;
    Decl*& initializer;
    Decl* savedLambda;
    Decl* savedInitializer;
  } contextRestore{lambdaContext, initializerOf, lambdaContext, initializerOf};
  // One written in a function, its body or its constructor's initializer list (whose declarations
  // the closure's context reaches), and one written outside any function, whose body is a function
  // of its own (LambdaExpr::ownFunction): a class its body declares is the class a name there finds,
  // its constants folded there too, not in the initializer of the global or member being emitted
  // (`sizeof(Box)`: until 2026-12-01 the program's Box).
  Restore<Decl*> constContextRestore(constContext);
  Restore<const LambdaExpr*> checkedRestore(checkedLambda);
  if (!l->templateParams.empty())
    checkedLambda = l; // (a lambda in its body: the same walk typed it)
  if (l->closure && (l->ownFunction || (l->closure->parent && l->closure->parent->kind == NodeKind::FunctionDecl)))
  {
    lambdaContext = contextOfLambda(l);
    initializerOf = nullptr;
    if (l->ownFunction)
      constContext = nullptr;
  }
  resetFunctionState();
  lambdaBody = l;
  if (!args) // (its nodes are among those of the code around it)
    elementRewrites = saved.elementRewrites;
  if (sh.debugInfo && debuggerSpellingDiffers(name) && name == info.functionName)
  {
    // (its name in the debugger's spelling: as closureFor makes the IR name)
    Restore spelling(debuggerNamesNow);
    debuggerNamesNow = true;
    std::string params;
    for (size_t i = 0; i < t->args.size(); ++i)
      append(params, (i ? ", " : ""), irString(t->args[i]));
    spelledName = "@\"" + irString(t) + "::operator()(" + params + ")\"";
  }
  else if (sh.debugInfo && debuggerSpellingDiffers(name) && !l->templateParams.empty() && args && callTy)
  {
    // (a generic lambda's instance: as genericOperatorName makes its IR name, from the arguments of its own parameters)
    TemplateArgs own;
    for (Decl* p : l->templateParams)
      for (auto& [d, ty] : args->pairs)
        if (d == p)
        {
          own.pairs.push_back({p, ty});
          break;
        }
    if (own.pairs.size() == l->templateParams.size() && name == genericOperatorName(t, own, callTy))
    {
      Restore spelling(debuggerNamesNow);
      debuggerNamesNow = true;
      spelledName = genericOperatorName(t, own, callTy);
    }
  }
  if (args)
  {
    // A generic lambda's call operator that expands a pack, or has a `for constexpr`, is emitted
    // from a private copy of its instance's body, retyped per element (retypeForElement) where no
    // other thread reads it (a caller reads the instance's own copy: its default arguments), and so is that of a lambda
    // written outside any function that is emitted on its own (emitOwnCallOperator). One
    // emitted on its own (a generic lambda's, one on demand) retypes nothing of its caller's.
    retyped = {};
    if ((l->ownFunction || !l->templateParams.empty()) && retypedPerElement(l->body, *args))
    {
      LambdaExpr* own = global.privateLambdaInstance(t, l, *args);
      if (!own)
        unsupported(l, "a lambda whose environment is not known");
      l = own;
      if (own->instanceFunction)
        lambdaContext = own->instanceFunction; // (the copy's classes)
      retyped.lambda = own;
      retyped.lambdaTy = t;
    }
  }
  bodyNow = l->body;
  static const TemplateArgs noArgs;
  FunctionDecl* callOperator = l->isNoexcept ? global.closureCallOperator(types.unqualified(t)) : nullptr;
  noexceptLambdaBody = callOperator && global.isNoexcept(callOperator, args ? *args : noArgs) ? l->body : nullptr;
  // The function it is written in is the current function while its body is emitted (not the
  // one that happened to emit it first, a generic lambda's first caller): its operators and free
  // functions are looked up from there, `this` is that function's, and its nodes are that
  // function's to retype (a pack expansion, a for constexpr). Restored with the saved state.
  FunctionDecl* emitting = currentFunction;
  if (l->closure && l->closure->parent && l->closure->parent->kind == NodeKind::FunctionDecl)
  {
    currentFunction = static_cast<FunctionDecl*>(l->closure->parent);
    // Written in an instantiation emitted from a private copy (emitFunction: one retyped per
    // element), the lambda is the copy's and its closure the instantiation's, whose own copy other
    // threads read: what a pack expansion or a for constexpr in the body retypes is the copy.
    if (currentFunction == checkerChecked && emitting && emitting != currentFunction)
      currentFunction = emitting;
  }
  // A lambda with a `for constexpr` is emitted from a private copy, of its own or of the function or the initializer it is
  // written in, whose loop alone has the body of the element emitted (forEachConstexprElement): its names are looked up there.
  // Until 2026-12-25 in the instance's, where a class that the loop's body declares is the one written, of no element:
  // `sizeof(Local().get(m.type(2)))` was no constant.
  if (lambdaContext && containsForConstexpr(l->body))
    lambdaContext = global.contextOfCopy(l, lambdaContext);
  if (args)
  {
    currentArgs = args;
    // A generic lambda's call operator from its instance's own copy of the body (lambdaInstance's,
    // typed for these arguments by a walk of its own, which recorded its choices: design.md 24), or
    // from a private copy (typed by privateLambdaInstance's walk, then per element by
    // retypeLambdaFor's). For a lambda emitted on demand codegen chooses.
    choicesRecorded = !l->templateParams.empty() || retyped.lambda;
  }
  // In a pack expansion's pattern: what it declares is of the element's types, that of the closure.
  std::optional<ElementClosure> element;
  std::optional<ElementClosures> elements; // (a generic one's, emitted for a call of it that may be anywhere)
  if (!args && t->count > 0 && currentArgs && !currentArgs->elementPacks.empty())
    element.emplace(l, currentArgs->elementPacks, currentArgs->pairs, currentArgs->elementIndex);
  else if (args && !l->templateParams.empty() && t->count > 0)
    elements.emplace(global.patternPlace(t));
  if (l->closure && l->closure->file)
    currentFile = l->closure->file;
  if (sh.debugInfo)
  {
    debugAt = l;
    debugFile = currentFile;
  }
  currentReturn = callTy->inner ? callTy->inner : types.voidType();
  returnUnknown = !currentReturn->isKnown();
  if (returnUnknown)
    currentReturn = types.pointer(types.voidType());
  sretAddr.clear();
  currentClassTy = writer.enclosingClass;
  try
  {
    Signature s = lambdaSignatureOf(callTy, l);
    std::string params = "ptr %closure";
    bool hasSret = s.hasSret;
    if (hasSret)
    {
      append(params, ", ptr", s.attributesOf(1), " %sret"); // (the result slot's and a copy's attributes: noalias, ...)
      sretAddr = "%sret";
    }
    std::vector<std::string> paramNames;
    for (size_t i = 0; i < callTy->args.size(); ++i)
    {
      std::string pn = "%p" + std::to_string(i);
      paramNames.push_back(pn);
      params += ", " + s.paramTypes[i + (hasSret ? 2 : 1)] + s.attributesOf(i + (hasSret ? 2 : 1)) + " " + pn;
    }
    std::string retType = s.returnType;
    std::string header = "define " + retType + " " + name + "(" + params + ") {\nentry:\n";
    pushScope();
    // Captures become locals: by-value captures live in the closure, references point out.
    // The body's own names for them, field by field (captureList of the lambda emitted).
    const std::vector<CaptureSlot> slots = capturesOfFields(l, t, info);
    for (const LambdaCapture& cap : l->captures)
      if (cap.isPack && cap.decl)
        packLocals[cap.decl] = {}; // (an init-capture pack of no elements is a pack too)
    for (size_t i = 0; i < info.captured.size(); ++i)
    {
      std::string field = gep(info.structName, "%closure", uint32_t(i));
      Decl* d = slots[i].decl;
      if (!d)
      {
        // `this` of the function around, read once: its value, as a function's own (FunctionDefinitions), with a slot
        // for the debugger alone.
        Local self{std::string(), nullptr, false};
        self.inlineValue = newTemp();
        append(fn, "  ", self.inlineValue, " = load ptr, ptr ", field, "\n");
        if (currentClassTy && sh.fullDebugInfo)
        {
          self.addr = "%v" + std::to_string(temp++);
          append(allocas, "  ", self.addr, " = alloca ptr\n");
          append(fn, "  store ptr ", self.inlineValue, ", ptr ", self.addr, "\n");
          // (const in a const member function's lambda, as that function's own `this`)
          debugVariable("this", l, self.addr, types.pointer(currentFunction ? types.qualified(currentClassTy, currentFunction->flags & DF_Const, currentFunction->flags & DF_Volatile) : currentClassTy));
        }
        locals[nullptr] = self;
        continue;
      }
      // (by value the capture is its field; by reference the field holds its address: a reference)
      const Ty* capturedTy = info.byRef[i] ? types.lref(info.fieldTypes[i]) : info.fieldTypes[i];
      if (slots[i].element >= 0)
      {
        // An element of a parameter pack of the function around: what the body's expansions of
        // the pack read (the function's own elements are other IR names).
        std::vector<Local>& elements = packLocals[d];
        if (elements.size() <= size_t(slots[i].element))
          elements.resize(size_t(slots[i].element) + 1);
        elements[slots[i].element] = {field, capturedTy, info.byRef[i]};
        // In the pattern of an expansion of that pack, the element that the lambda is made for: what its body names outside an
        // expansion of its own.
        if (!slots[i].init && uint32_t(slots[i].element) + 1 == t->count)
        {
          locals[d] = elements[slots[i].element];
          capturedLocals.insert(d);
        }
        if (std::string name = debugName(d); !name.empty())
          debugVariable(name + "#" + std::to_string(slots[i].element), d, field, capturedTy, 0, false, true);
        continue;
      }
      if (slots[i].binding != UINT32_MAX)
      {
        // A structured binding captured on its own: what the body's names of it read (bindingPlace).
        bindingCaptures[{d, slots[i].binding}] = {field, capturedTy, info.byRef[i]};
        debugVariable(sym(slots[i].binding), d, field, capturedTy, 0, false, true);
        continue;
      }
      locals[d] = {field, capturedTy, info.byRef[i]};
      capturedLocals.insert(d);
      if (std::string name = debugName(d); !name.empty())
        debugVariable(name, d, field, capturedTy, 0, false, true);
    }
    // The call operator's parameters, one slot each; a parameter pack (`auto... xs`) takes a slot for each of its elements
    // (packLocals: what the body's expansions and sizeof... read).
    const std::vector<size_t> counts = global.parameterCounts(l, callTy->args.size(), currentArgs ? *currentArgs : noArgs);
    if (counts.size() != l->params.size())
      unsupported(l, "a lambda's parameter packs that were not deduced");
    size_t slot = 0;
    for (size_t i = 0; i < l->params.size(); ++i)
    {
      auto* pd = l->params[i]->kind == NodeKind::ParamDecl ? static_cast<ParamDecl*>(l->params[i]) : nullptr;
      if (pd && pd->isPack)
        packLocals[pd] = {}; // (`g()` of `[](auto... xs)`: none)
      for (size_t k = 0; k < counts[i]; ++k, ++slot)
      {
        const Ty* pt = callTy->args[slot];
        Local local;
        std::string name = pd && pd->name != UINT32_MAX ? sym(pd->name) + (pd->isPack ? "#" + std::to_string(k) : std::string()) : std::string();
        if (isAggregate(pt))
        {
          local = {paramNames[slot], pt, false};
          if (needsDestruction(pt, l))
            scopes.back().push_back({paramNames[slot], pt});
          if (!name.empty())
            debugVariable(name, pd, paramNames[slot], pt, uint32_t(slot + 1));
        }
        else
        {
          bool isRef = pt->isReference();
          std::string ps = "%v" + std::to_string(temp++);
          append(allocas, "  ", ps, " = alloca ", (isRef ? std::string("ptr") : parameterType(pt, l)), "\n");
          append(fn, "  store ", (isRef ? std::string("ptr") : parameterType(pt, l)), " ", paramNames[slot], ", ptr ", ps, "\n");
          local = {ps, pt, isRef};
          referenceByValue(local, paramNames[slot]);
          if (!name.empty())
            debugVariable(name, pd, ps, pt, uint32_t(slot + 1));
        }
        if (pd && pd->isPack)
          packLocals[pd].push_back(local);
        else
          locals[l->params[i]] = local;
      }
    }
    startBody();
    namedReturn = builtInResult(global.namedReturnVariable(l->body, currentReturn, nullptr, currentArgs), l);
    // (named by the function it is written in, around any lambdas and local classes it is in, never by the function
    // whose emission asked for its body first: a generic lambda at namespace scope was "a lambda in" whichever of its
    // callers' threads came first, and the game's IR differed from run to run, 2026-11-17)
    Decl* writtenIn = l->closure ? l->closure->parent : nullptr;
    while (writtenIn && writtenIn->kind != NodeKind::FunctionDecl)
      writtenIn = writtenIn->parent;
    coverBegin(l, writtenIn ? "a lambda in " + writtenName(writtenIn) : std::string("a lambda"));
    statement(l->body);
    if (!blockTerminated)
    {
      popScope();
      if (currentReturn->kind == TyKind::Void || hasSret)
        fn += "  ret void\n";
      else
      {
        endReached(l->body);
        append(fn, "  ret ", (currentReturn->isReference() ? std::string("ptr null") : llType(currentReturn, l) + " zeroinitializer"), "\n");
      }
    }
    coverFinish();
    addFunction(name, functionText(header));
  }
  catch (Unsupported&)
  {
    // (A generic lambda's instance fails on its own, as a function template's: the function that asked for it first goes on as every
    // other that calls it. Until 2026-12-30 it failed too, and which one that was the threads decided: resultNotTold.)
    if (!args || l->templateParams.empty())
    {
      restoreState(saved);
      currentArgs = savedArgs;
      currentFile = savedFile;
      throw;
    }
  }
  restoreState(saved);
  currentArgs = savedArgs;
  currentFile = savedFile;
  // An expansion in its body retyped the function (or a generic lambda's copy) whole, for the whole pack at its end: the
  // element emitted around the lambda is typed for again (elementTyping).
  if (wholeRetypes != retypesBefore && elementTyping.args)
    retypeForElement(*elementTyping.args, elementTyping.packElement, elementTyping.path);
}

auto codegen::Emitter::lambdaWriter(LambdaExpr* l) -> FunctionDecl*
{
  if (!l || !l->closure)
    return nullptr;
  Decl* writer = l->closure->parent;
  while (writer && writer->kind != NodeKind::FunctionDecl)
  {
    if (!writer->templateParams.empty())
      return nullptr;
    writer = writer->parent;
  }
  if (!writer || !writer->templateParams.empty())
    return nullptr;
  for (Decl* o = global.owningClass(writer); o; o = o->parent)
    if (!o->templateParams.empty() || (o->kind == NodeKind::FunctionDecl && o != writer))
      return nullptr;
  return static_cast<FunctionDecl*>(writer);
}

auto codegen::Emitter::lambdaHome(LambdaExpr* l, const std::string& name) -> unsigned
{
  if (FunctionDecl* writer = lambdaWriter(l))
    if (auto it = sh.fileModule.find(writer->file); it != sh.fileModule.end())
      return it->second;
  return moduleCount > 1 ? sh.homeModule(name) : currentModule;
}

auto codegen::Emitter::emitCallOperatorOnDemand(const Ty* t, const Ty* callTy, const std::string& name) -> void
{
  LambdaExpr* l = lambdaOf(t);
  FunctionDecl* writer = lambdaWriter(l);
  // One in a generic lambda's body, typed for the arguments of a call of that one (Ty::value), needs them, and they are in effect where
  // the outer operator's emission makes the closure. Until 2026-12-24 a caller that came to it while another thread was at the outer
  // operator emitted it with none, so it hung on the threads whether `[]<typename T>(T k) { return [k](i32 n) { return i32(sizeof(T)) +
  // k.v + n; }; }` of two callers was "codegen does not support this sizeof yet" (spec
  // templates/lambda_that_a_generic_lambda_gives_back_reads_its_types).
  if (!writer || t->value != 0)
    return;
  Decl* ownerClass = global.owningClass(writer);
  {
    auto lock = sharedLock();
    if (!sh.closuresEmitted.insert(t).second)
      return;
    ClosureWriter& recorded = sh.closureWriters[types.unqualified(t)];
    if (!recorded.enclosingClass && ownerClass && ownerClass->kind == NodeKind::ClassDecl)
      recorded.enclosingClass = types.classType(ownerClass, {}); // what `this` in the body points to
  }
  // Placed and owned as if its writer had made it, whichever caller needs it first (callers of one
  // level are emitted at once): where its closure's first writer puts it too (lambdaHome: the two
  // share closuresEmitted), belonging to the writer. An edit of the writer drops it, and rebuildLLVM
  // emits it again on its own (Shared::Definition::closure); what it inlines is its own, not its
  // first caller's.
  auto* writerFunction = static_cast<FunctionDecl*>(writer);
  struct Restore
  {
    ~Restore()
    {
      e.currentModule = module;
      e.owner = std::move(owner);
      e.inlinedNow = std::move(inlined);
      e.positionsNow = std::move(positions);
      e.onDemandNow = std::move(onDemand);
    }

    Emitter& e;
    unsigned module;
    std::string owner;
    std::vector<const void*> inlined;
    std::vector<std::pair<const ParsedFile*, uint32_t>> positions;
    OnDemand onDemand;
  } restore{*this, currentModule, owner, std::move(inlinedNow), std::move(positionsNow), onDemandNow};
  inlinedNow.clear();
  positionsNow.clear();
  if (moduleCount > 1)
    currentModule = lambdaHome(l, name);
  owner = functionName(writerFunction, {}, nullptr);
  onDemandNow = {name, t, callTy, writerFunction};
  TemplateArgs none;
  // A `for constexpr` in it types the function it is written in for each element (retypeForElement): a copy of its own, as that
  // function's emission has (emitFunction), whose lambda is the one emitted.
  ::Restore functionRestore(currentFunction);
  ::Restore checkedRestore(checkerChecked);
  if (!l->ownFunction && containsForConstexpr(l->body))
  {
    checkerChecked = writerFunction;
    currentFunction = global.privateInstance(writerFunction, none, nullptr);
    l = lambdaIn(currentFunction, t);
  }
  emitLambda(l, t, callTy, name, &none);
}

auto codegen::Emitter::lambdaIn(const FunctionDecl* f, const Ty* t) -> LambdaExpr*
{
  LambdaExpr* l = lambdaOf(t);
  const Decl* closure = l->closure;
  auto look = [&](Node* n)
  {
    if (n->kind == NodeKind::LambdaExpr && static_cast<LambdaExpr*>(n)->closure == closure)
      l = static_cast<LambdaExpr*>(n);
  };
  forEachNode(f->body, look);
  for (const FunctionDecl::CtorInit& init : f->ctorInits)
    for (Expr* a : init.args)
      forEachNode(a, look);
  return l->ofElement(t->value);
}

auto codegen::Emitter::lambdaThunk(const Ty* t, const Ty* fnTy, Node* at) -> std::string
{
  t = types.unqualified(t);
  LambdaExpr* l = lambdaOf(t);
  ClosureInfo info = closureFor(t, at);
  // Only a lambda without a lambda-capture converts ([expr.prim.lambda.closure] 8), as the type checker's overloads and
  // traits take it: a `[=]` or `[&]` capturing nothing has no pointer either (it was given one until 2026-11-30).
  if (!info.captured.empty() || (l && (!l->captures.empty() || l->defaultCapture)))
    fail(at, "a lambda with a capture list (`[k]`, `[&]`, `[=]`, `[&this]`, whatever it captures) used as a pointer to function: "
             "only a lambda with nothing in its brackets converts to one, as in C++ ([expr.prim.lambda.closure] 8)");
  // The operator the pointer calls: the lambda's, or for a generic one (`[](const auto&
  // parameters, MapDeserialiser& input) -> ElemType*` as InstanceLoader's LoadFunction) the
  // instance whose parameters the pointer's give, each `auto` the pointer's type there.
  const Ty* callTy = types.function(t->inner ? t->inner : types.voidType(), t->args, false);
  std::string functionName = info.functionName;
  std::string suffix;
  if (l && !l->templateParams.empty())
  {
    TemplateArgs own;
    if (!global.closureForPointer(t, types.unqualified(fnTy), own))
      fail(at, "a generic lambda converts to no " + types.toString(types.pointer(fnTy), &symbols) + ": the parameters of its call operator, deduced from "
               "the pointer's, and its result are not the pointer's, or its constraints are not satisfied ([expr.prim.lambda.closure] 9)");
    TemplateArgs instanceArgs;
    LambdaExpr* genericBody = nullptr;
    callTy = global.lambdaInstance(t, own, &instanceArgs, &genericBody);
    if (!callTy || !genericBody)
      unsupported(at, "a generic lambda whose body could not be typed for the pointer's parameters");
    useCopy(genericBody);
    std::string params;
    for (size_t i = 0; i < callTy->args.size(); ++i)
      append(params, (i ? ", " : ""), irString(callTy->args[i]));
    functionName = genericOperatorName(t, own, callTy);
    suffix = "(" + params + ")";
    bool firstUse;
    {
      auto lock = sharedLock();
      firstUse = lambdaInstances.emplace(functionName, t).second;
    }
    if (firstUse)
    {
      NameHome home(*this, functionName);
      emitLambda(genericBody, t, callTy, functionName, &instanceArgs);
    }
  }
  // The pointer's parameter and result types are the call operator's ([expr.prim.lambda.closure] 8), references
  // included: a lambda returning `i32&` given as an `i32 (*)(i32)` returned the reference's address as the number
  // (480880592 for 42), silently, until 2026-11-30; and a generic lambda's `auto a` took by value what an `i32 (*)(i32&)`
  // refers to, the reference's address as the number, until 2026-12-23.
  const Ty* ret = fnTy->inner;
  const Ty* lambdaRet = callTy->inner ? callTy->inner : types.voidType();
  bool same = types.unqualified(ret) == types.unqualified(lambdaRet) && fnTy->args.size() == callTy->args.size();
  for (size_t i = 0; same && i < fnTy->args.size(); ++i)
    same = types.unqualified(fnTy->args[i]) == types.unqualified(callTy->args[i]);
  if (!same)
    fail(at, "a lambda converts only to a pointer to its own function, " + types.toString(types.withNoexcept(callTy, false), &symbols) +
                 "*, not to " + types.toString(fnTy, &symbols) + "* ([expr.prim.lambda.closure] 8)");
  // An object with a destructor taken by value is handed on as every parameter is, by its address: the caller built it
  // (handOverArguments) and the call operator destroys it at its end, as every kpp function does its parameters, so the
  // thunk does neither. Until 2026-12-02 such a pointer was refused (CADKernel's TFunction of a lambda taking a TArray).
  std::string name = "@\"" + irString(t) + "::thunk" + suffix + "\"";
  {
    auto lock = sharedLock();
    if (!lambdaInstances.emplace(name, t).second)
      return name;
    // (`F f; i32 (*p)(i32) = f;` of a type F = decltype(l) alone: emitUnmadeCallOperator)
    if (suffix.empty())
      sh.closureCalls.emplace(functionName, t);
  }
  if (suffix.empty() && recordingRequests()) // (declared as by a call: callClosure)
    withoutFailing([&] { recordRequestDeclaration(functionName, declarationText(lambdaSignatureOf(callTy, at), functionName)); });
  bool hasSret = returnsInMemory(ret);
  std::string retType = hasSret ? "void" : (!ret || !ret->isKnown()) ? "ptr" : ret->isReference() ? "ptr" : llType(ret, at);
  std::string params, args = "ptr null";
  if (hasSret)
  {
    params = "ptr %sret";
    args += ", ptr %sret";
  }
  for (size_t i = 0; i < fnTy->args.size(); ++i)
  {
    const Ty* pt = fnTy->args[i];
    std::string ty = parameterType(pt, at);
    append(params, (params.empty() ? "" : ", "), ty, " %a", decimal(i));
    append(args, ", ", ty, " %a", decimal(i));
  }
  std::string text = "define " + retType + " " + name + "(" + params + ") {\nentry:\n";
  if (hasSret || ret->kind == TyKind::Void)
    append(text, "  call void ", functionName, "(", args, ")\n  ret void\n");
  else
    append(text, "  %r = call ", retType, " ", functionName, "(", args, ")\n  ret ", retType, " %r\n");
  text += "}\n\n";
  NameHome home(*this, name);
  addFunction(name, text, true); // emitted once, at its first use: its own, not the user's
  {
    auto lock = sharedLock();
    sh.thunkClosures[name] = t; // (it goes with an old closure's operator: rebuildLLVM)
  }
  return name;
}

auto codegen::Emitter::emitOwnCallOperator(const Ty* t, const std::vector<std::pair<Decl*, const Ty*>>& instance, Node* at) -> bool
{
  t = types.unqualified(t);
  LambdaExpr* l = lambdaOf(t);
  if (!l || !l->templateParams.empty())
    return true;
  // Written in a template: its body under the arguments of the instance that made the closure, never those of whatever
  // is being emitted, which may be another instance's: `static constexpr i32 (*small)(i32) = Table<i32>::twice;` in
  // Table<T>, emitted for Table<i64>, would take i64's sizeof for the T of Table<i32>'s lambda.
  TemplateArgs args;
  args.pairs.assign(instance.begin(), instance.end());
  bool inTemplate = !args.empty() || (l->closure && global.isTemplateContext(l->closure));
  if (inTemplate && args.empty())
    return false;
  {
    auto lock = sharedLock();
    if (!sh.closuresEmitted.insert(t).second)
      return true;
  }
  // Not the function or global being emitted's: its own, as an operator emitted on demand is (Shared::Definition::closure). What
  // it inlines, the positions it holds and the layouts it uses are its definition's, and an edit that changes one of them emits
  // it again on its own (rebuildLLVM), under the arguments recorded here (Shared::ownCallOperators). Until 2026-12-07 it recorded
  // no layouts (no owner: noteLayout noted none), nor what it inlined or the positions it held, and a compile server kept its
  // code: a data member added to a class before the member it returns the address of left it at the old member, silently
  // (OpenTTD's tables of old savegames, `static_cast<Vehicle *>(b)->progress`: 7 for 2 in kpp/server_lambda_in_a_constant_
  // follows_a_layout_an_inlined_body_and_a_moved_line).
  {
    auto lock = sharedLock();
    sh.ownCallOperators[t] = {instance, false};
  }
  emitCallOperatorAlone(l, t, closureFor(t, at).functionName, inTemplate || retypedPerElement(l->body, args) ? &args : nullptr);
  return true;
}

auto codegen::Emitter::emitUnmadeCallOperator(const Ty* t) -> bool
{
  t = types.unqualified(t);
  LambdaExpr* l = lambdaOf(t);
  TemplateArgs args;
  const Ty* enclosing = nullptr;
  if (!l || !l->templateParams.empty() || t->count != 0 || !global.closurePlace(t, args, enclosing))
    return false;
  // (a body whose nodes are typed again for each element of an expansion needs a private copy, which only a lambda written outside any
  // function has: emitLambda)
  const bool perElement = retypedPerElement(l->body, args);
  if (perElement && !l->ownFunction)
    return false;
  {
    auto lock = sharedLock();
    if (!sh.closuresEmitted.insert(t).second)
      return false;
    if (ClosureWriter& recorded = sh.closureWriters[t]; !recorded.enclosingClass)
      recorded.enclosingClass = enclosing;
    // Its own, as emitOwnCallOperator's is. Until 2026-12-30 it was nobody's in a compile server's builds: `using Less = decltype([](Item a,
    // Item b) { return key(a.v) < key(b.v); });` went on with the key() of the build before an edit, SILENT, as a `constexpr` pointer to
    // function made of a lambda in a `for constexpr` did, even after an edit of the lambda (specs
    // kpp/server_lambda_that_only_its_type_makes_follows_its_edits, kpp/server_lambda_in_a_for_constexpr_as_a_pointer_to_function_is_followed).
    sh.ownCallOperators[t] = {{}, true};
  }
  // As where the lambda is written: under those arguments, its nodes' choices those their walk recorded.
  ArgsScope argsScope(*this, args.empty() ? nullptr : &args);
  Restore choicesRestore(choicesRecorded);
  choicesRecorded = true;
  Restore retypedRestore(retyped);
  retyped = {};
  emitCallOperatorAlone(l, t, closureFor(t, l).functionName, perElement ? &args : nullptr);
  return true;
}

auto codegen::Emitter::emitCallOperatorAlone(LambdaExpr* l, const Ty* t, const std::string& name, const TemplateArgs* args) -> void
{
  struct Restore
  {
    ~Restore()
    {
      e.owner = std::move(owner);
      e.inlinedNow = std::move(inlined);
      e.positionsNow = std::move(positions);
      e.layoutsNow = std::move(layouts);
      e.onDemandNow = std::move(onDemand);
      e.currentFunction = function;
    }

    Emitter& e;
    std::string owner;
    std::vector<const void*> inlined;
    std::vector<std::pair<const ParsedFile*, uint32_t>> positions;
    std::vector<const Ty*> layouts;
    OnDemand onDemand;
    FunctionDecl* function;
  } restore{*this, owner, std::move(inlinedNow), std::move(positionsNow), std::move(layoutsNow), onDemandNow, currentFunction};
  inlinedNow.clear();
  positionsNow.clear();
  layoutsNow.clear();
  const Ty* callTy = types.function(t->inner ? t->inner : types.voidType(), t->args, false);
  owner = name;
  onDemandNow = {name, t, callTy, nullptr}; // (no writer: no function's emission makes it again)
  // (its lines, --debug-info, are positions it holds: emitLambda)
  // Written outside any function, it is in none: not in the function whose use of the constant emitted it first, nor in the
  // one a compile server's emitter emitted last (a caller location's function in its body: rebuildLLVM's emission of it again
  // named the function emitted before it, kpp/server_lambda_in_a_constant_follows_a_layout_an_inlined_body_and_a_moved_line).
  currentFunction = nullptr;
  NameHome home(*this, lambdaHome(l, name));
  emitLambda(l, t, callTy, name, args);
}

auto codegen::Emitter::emitCallOperatorWrittenHere(const Ty* t) -> bool
{
  t = types.unqualified(t);
  LambdaExpr* l = lambdaOf(t);
  Decl* writer = l && l->templateParams.empty() && l->closure ? l->closure->parent : nullptr;
  if (!writer || (writer != currentFunction && writer != checkerChecked))
    return false;
  ClosureInfo info = closureFor(t, l);
  {
    auto lock = sharedLock();
    ClosureWriter& recorded = sh.closureWriters[t];
    if (recorded.writtenIn.empty())
    {
      recorded.writtenIn = currentFunctionName;
      recorded.owner = owner == currentFunctionName ? std::string() : owner;
      recorded.writtenInContext = currentContext;
      recorded.enclosingClass = currentClassTy;
    }
    if (!sh.closuresEmitted.insert(t).second)
      return true;
  }
  // The lambda of the body being emitted: a private copy's where an expansion or a `for constexpr` in it retypes the function.
  // (Until 2026-12-22 the instance's, which stayed as its walk had typed it: `static constexpr i32 (*p)() = [] { return
  // total(pick(Ts(1))...); };` called one element's pick for all of them, silently.)
  l = lambdaIn(currentFunction, t);
  NameHome home(*this, lambdaHome(l, info.functionName));
  emitLambda(l, t, types.function(t->inner ? t->inner : types.voidType(), t->args, false), info.functionName, nullptr);
  return true;
}

auto codegen::Emitter::useClosureMaker(const Ty* t, Node* at) -> bool
{
  t = types.unqualified(t);
  std::optional<GlobalScope::ClosureMaker> maker = global.closureMaker(t);
  if (!maker)
    return false;
  // (its class's arguments, then its own, as a call has them)
  const Ty* classTy = maker->classType ? canonicalClass(maker->classType, at) : nullptr;
  TemplateArgs args = classTy ? global.classArgsOf(classTy) : TemplateArgs{};
  args.pairs.insert(args.pairs.end(), maker->args.begin(), maker->args.end());
  std::string writer = useFunction(maker->function, args, classTy, at);
  std::string name = closureFor(t, at).functionName;
  auto lock = sharedLock();
  sh.constantOperators[name] = std::move(writer);
  return true;
}

auto codegen::Emitter::genericOperatorName(const Ty* t, const TemplateArgs& own, const Ty* callTy) -> std::string
{
  std::string args, params;
  for (size_t i = 0, written = 0; i < own.pairs.size(); ++i)
  {
    std::string one = irString(own.pairs[i].second);
    if (one.empty() && debuggerNamesNow)
      continue; // (a debugger's name: an empty pack is nothing, with no comma before it)
    append(args, (written++ ? ", " : ""), one);
  }
  for (size_t i = 0; i < callTy->args.size(); ++i)
    append(params, (i ? ", " : ""), irString(callTy->args[i]));
  return "@\"" + irString(t) + "::operator()<" + args + ">(" + params + ")\"";
}

// Whether an instance of a generic lambda whose body returns a value has no result's type to be told, for an error of the checker's in it: it
// is typed as one that gives nothing, and what a caller makes of that says no more than the error. Until 2026-12-30 `const auto told = [](auto
// n) { return i32(n) + Missing{}; };` had, beside "no operator+ between int32 and Missing", a "conversion from void to int32" at the calls of
// every function but the one whose thread emitted the instance first, others from build to build (spec
// templates/error_in_a_generic_lambda_s_body_is_told_once_in_every_build).
static bool resultNotTold(GlobalScope& global, LambdaExpr* body)
{
  bool returns = false;
  if (body && body->body && global.checkerErrorIn(nullptr, body))
    forEachNodeExcept(body->body, [&](Node* n) { returns = returns || (n->kind == NodeKind::ReturnStmt && static_cast<ReturnStmt*>(n)->value); },
                      [](Node* n) { return n->kind == NodeKind::LambdaExpr || n->kind == NodeKind::ClassDecl; });
  return returns;
}

auto codegen::Emitter::callClosure(Value closure, Span<Expr*> callArgs, const std::string& sret, Node* at) -> Value
{
  const Ty* t = types.unqualified(closure.ty); // a const lambda variable calls the same operator
  ClosureInfo info = closureFor(t, at);
  const Ty* callTy = types.function(t->inner ? t->inner : types.voidType(), t->args, false);
  std::string functionName = info.functionName;
  TemplateArgs instanceArgs;
  LambdaExpr* genericBody = nullptr; // a generic lambda's copy of its parameters and body for this call's arguments
  LambdaExpr* genericLambda = lambdaOf(t);
  if (genericLambda && genericLambda->templateParams.empty())
    genericLambda = nullptr;
  if (LambdaExpr* l = genericLambda)
  {
    // A generic lambda: the call's deduced arguments (recorded by the type checker, as for a
    // function template) pick the instantiation of its call operator, emitted at first use.
    CallExpr* call = at && at->kind == NodeKind::CallExpr ? static_cast<CallExpr*>(at) : nullptr;
    const Span<const Ty*> deduced = call ? call->templateArgs() : Span<const Ty*>{};
    if (deduced.size() != l->templateParams.size())
      unsupported(at, "a call to a generic lambda whose parameter types were not deduced");
    TemplateArgs own;
    for (size_t i = 0; i < l->templateParams.size(); ++i)
      own.pairs.push_back({l->templateParams[i], deduced[i]});
    callTy = global.lambdaInstance(t, own, &instanceArgs, &genericBody);
    if (!callTy || !genericBody)
      unsupported(at, "a generic lambda whose body could not be typed for this call");
    useCopy(genericBody);
    functionName = genericOperatorName(t, own, callTy);
  }
  else
  {
    // Emitted with the function the lambda is written in: checked once generation is done.
    {
      auto lock = sharedLock();
      sh.closureCalls.emplace(functionName, t);
    }
    // Declared by the call, for a program piece whose function calls an operator its writer (an
    // instance) emits at a later level (Shared::requestDeclarations).
    if (recordingRequests())
      withoutFailing([&] { recordRequestDeclaration(functionName, declarationText(lambdaSignatureOf(callTy, at), functionName)); });
    emitCallOperatorOnDemand(t, callTy, functionName);
  }
  const Ty* ret = callTy->inner ? callTy->inner : types.voidType();
  std::string argText = "ptr " + closure.text;
  std::string resultAddr = sret;
  bool hasSret = returnsInMemory(ret);
  bool resultTemp = false; // owned by the statement once the call returned it
  if (hasSret)
  {
    if (resultAddr.empty())
    {
      resultAddr = newObjectSlot(ret, at);
      resultTemp = true;
    }
    append(argText, ", ptr ", resultAddr);
  }
  std::string sig = (hasSret ? "void" : ret->isReference() ? "ptr" : llType(ret, at)) + std::string(" (ptr") + (hasSret ? ", ptr" : "");
  std::vector<std::string> passed; // (handOverArguments)
  auto argument = [&](const Ty* pt, Expr* e, Node* where)
  {
    passed.push_back(argumentText(pt, e, where));
    append(argText, ", ", passed.back());
  };
  size_t position = 0;
  for (Expr* arg : callArgs)
  {
    if (isPackExpansion(arg))
    {
      Expr* pattern = static_cast<UnaryExpr*>(arg)->operand;
      forEachPackElement(pattern, at, [&](size_t)
      {
        const Ty* pt = position < callTy->args.size() ? callTy->args[position] : nullptr;
        if (!pt)
          unsupported(at, "too many arguments to a lambda");
        append(sig, ", ", parameterType(pt, at));
        argument(pt, pattern, at);
        ++position;
      });
      continue;
    }
    const Ty* pt = position < callTy->args.size() ? callTy->args[position] : nullptr;
    if (!pt)
      unsupported(at, "too many arguments to a lambda");
    append(sig, ", ", parameterType(pt, at));
    argument(pt, arg, at);
    ++position;
  }
  // Parameters the call left out take their default arguments: GuiTargetItemBase's loader calls
  // `[&](auto& value, OpenGuiType initIfType, bool load = true)` with two, and the operator read
  // whatever its third register held (no targeter was read, and the map loading lost its place).
  LambdaExpr* declared = genericBody ? genericBody : lambdaOf(t);
  std::vector<size_t> counts; // (a pack, `[](Ts... values, i32 n = 5)`, is one parameter and as many arguments as it has elements)
  if (declared && position < callTy->args.size())
  {
    TemplateArgs around;
    const Ty* enclosing = nullptr;
    if (!genericBody && !global.closurePlace(t, around, enclosing))
      around = {};
    counts = global.parameterCounts(declared, callTy->args.size(), genericBody ? instanceArgs : around);
  }
  size_t parameter = 0, end = 0; // (the parameter that takes the argument, and the arguments up to its last one)
  for (; position < callTy->args.size(); ++position)
  {
    while (parameter < counts.size() && end + counts[parameter] <= position)
      end += counts[parameter++];
    auto* pd = parameter < counts.size() ? static_cast<ParamDecl*>(declared->params[parameter]) : nullptr;
    if (!pd || pd->isPack || !pd->defaultValue)
      unsupported(at, "a call to a lambda without an argument for its parameter " +
                        (pd && pd->name != UINT32_MAX ? sym(pd->name) : std::to_string(position + 1)));
    const Ty* pt = callTy->args[position];
    append(sig, ", ", parameterType(pt, at));
    // Emitted from where the lambda is written, under the arguments of the instance that made its closure, as a function's is
    // from its declaration (emitCall's defaultArgument). Until 2026-12-22 as the caller's code: `[](i32 n = i32(sizeof(T))) {
    // return n; }`, made by sizer<i8> and called in other<i64>, took the T of other, silently, and one that names a pack was
    // no expansion in a function without the pack.
    const bool caller = pd->defaultValue->kind == NodeKind::CallerExpr;
    TemplateArgs args;
    const Ty* enclosing = nullptr;
    if (!caller && !global.closurePlace(t, args, enclosing))
      unsupported(at, "the default argument of a lambda whose environment is not known");
    DefaultArgumentScope scope(*this, at, declared->closure && declared->closure->file ? declared->closure->file : currentFile);
    if (caller) // `CallerLocation here = caller`: this call's location, as for a function
    {
      append(argText, ", ptr ", callerSiteLocation(pt));
      continue;
    }
    noteDefault(pd);
    if (genericBody)
      args = instanceArgs;
    OwnNodes own(*this);
    const Span<Decl*> params = parametersOfDefault(declared, t, parameter, args);
    Expr* value = static_cast<ParamDecl*>(params[parameter])->defaultValue;
    if (genericBody)
      useCopy(pd); // (its errors, which the instance's walk found, count)
    Restore<Decl*> lambdaRestore(lambdaContext);
    Restore<Decl*> contextRestore(initializerOf);
    if (declared->closure)
    {
      lambdaContext = contextOfLambda(declared);
      initializerOf = nullptr;
    }
    ArgsScope argsScope(*this, &args);
    Restore<const Ty*> classRestore(currentClassTy);
    if (enclosing)
      currentClassTy = enclosing;
    UnevaluatedPacks packs(*this, params);
    argument(pt, value, value);
  }
  sig += ")";
  // The instantiation's operator is emitted after the arguments: a lambda argument's closure
  // (its capture list) is built here, in the function that writes it, before the operator's
  // body calls it.
  bool firstUse = false;
  if (genericLambda)
  {
    auto lock = sharedLock();
    firstUse = lambdaInstances.emplace(functionName, t).second;
  }
  if (firstUse)
  {
    NameHome home(*this, functionName);
    emitLambda(genericBody, t, callTy, functionName, &instanceArgs);
  }
  if (ret->kind == TyKind::Void && resultNotTold(global, genericBody))
    unsupported(at, "a call of a lambda whose body has an error", false);
  handOverArguments(passed);
  calleeAvx = 0; // (a lambda has not the target attribute of its function, as in clang: avxCall)
  if (hasSret || ret->kind == TyKind::Void)
  {
    emitCall("", sig + " " + functionName + "(" + argText + ")");
    if (resultTemp)
      statementTemps.push_back({resultAddr, ret}); // not before: a call that throws built no result to destroy
    return hasSret ? Value{resultAddr, ret, sret.empty()} : Value{"", types.voidType(), false};
  }
  std::string r = newTemp();
  emitCall(r + " = ", sig + " " + functionName + "(" + argText + ")");
  return {r, ret, false};
}
