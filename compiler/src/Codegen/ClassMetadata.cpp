// struct Emitter's members: constructors, destructors, member initialisation and copies; their
// declarations in ClassMetadata.hpp, part of the struct's body in Codegen/Emitter.hpp. A
// translation unit of its own since 2026-11-05 (codegen.cpp split, stage 2), moved without a
// change.
#include "Emitter.hpp"

auto codegen::Emitter::constructorFor(const Ty* classTy, Span<Expr*> args, Node* at, bool implicitOnly, bool* ambiguous) -> FunctionDecl*
{
  std::vector<bool> nulls;
  bool anyNull = false;
  // (a copy-initialization's constructor marked `implicit`: a use of the mark, --implicit-uses)
  auto noted = [&](FunctionDecl* ctor) {
    if (ctor && implicitOnly && (ctor->flags & DF_Implicit) && implicitUsesOn() && currentFile && at)
      noteImplicitUse(ctor->file, ctor->token, locationOf(at, currentFile, false));
    return ctor;
  };
  for (Expr* a : args)
  {
    if (a && isPackExpansion(a))
      return noted(findConstructor(classTy, argTypesOf(args), at, {}, implicitOnly, ambiguous)); // (the elements are no literals)
    nulls.push_back(nullPointerConstant(a));
    anyNull = anyNull || nulls.back();
  }
  return noted(findConstructor(classTy, argTypesOf(args), at, anyNull ? nulls : std::vector<bool>{}, implicitOnly, ambiguous));
}

auto codegen::Emitter::findConstructor(const Ty* classTy, const std::vector<const Ty*>& argTypes, Node* at, const std::vector<bool>& nulls,
                                       bool implicitOnly, bool* ambiguous) -> FunctionDecl*
{
  const Ty* canonical = canonicalClass(classTy, at);
  ConstructorKey key{canonical, argTypes, nulls, implicitOnly};
  auto answer = [&](const ChosenConstructor& kept)
  {
    if (ambiguous)
      *ambiguous = kept.ambiguous;
    return kept.f;
  };
  if (auto it = constructors.find(key); it != constructors.end())
    return answer(it->second);
  // The one rule (design.md 24, GlobalScope::chooseConstructor), for the interpreter and the checker
  // to follow as well: the class's own constructors and those it inherits by `using
  // Base::Base;`. When an inherited one wins, null: constructInto builds that base from the
  // arguments (`MoveOnly direct("abc")` takes Text(const char*), not the move constructor through
  // a conversion by it).
  const Ty* inheritedFrom = nullptr;
  ChosenConstructor chosen;
  chosen.f = global.chooseConstructor(canonical, argTypes, nulls.empty() ? nullptr : &nulls, &inheritedFrom, implicitOnly, &chosen.ambiguous);
  if (inheritedFrom)
    chosen.f = nullptr;
  return answer(constructors.emplace(std::move(key), chosen).first->second);
}

auto codegen::Emitter::argTypesOf(Span<Expr*> args) -> std::vector<const Ty*>
{
  std::vector<const Ty*> out;
  for (Expr* a : args)
  {
    if (a && isPackExpansion(a))
    {
      // `args...`: one argument per element of the pack, under the current instantiation: the
      // parameter's own element types, or for a longer pattern the elements of its first pack.
      Expr* pattern = static_cast<UnaryExpr*>(a)->operand;
      Decl* param = packIn(a);
      if (param && pattern->kind == NodeKind::NameExpr && static_cast<NameExpr*>(pattern)->resolved == param)
      {
        for (const Local& element : packLocals[param])
          out.push_back(argumentType(pattern, element.ty, types));
        continue;
      }
      // A longer pattern (`*ps...` of `int*... ps`): each element's own type, as the walk typed the expansion for this
      // instantiation, presented as the pattern is (an lvalue's as a reference). Until 2026-11-22 the pack's element types,
      // `int` for `*ps`, an rvalue: `Probe(int&&, int&&)` was chosen over `Probe(int&, int&)`, and Unreal's
      // `TTuple<decltype(*Iters)...>(*Iters...)` found no constructor of its `const T&` element types.
      if (param && a->ty && a->ty->kind == TyKind::Pack && a->ty->args.size() == packLocals[param].size() &&
          std::all_of(a->ty->args.begin(), a->ty->args.end(), [&](const Ty* e) { return e && e->isKnown() && !types.isDependent(e); }))
      {
        for (const Ty* element : a->ty->args)
          out.push_back(argumentType(pattern, element, types));
        continue;
      }
      std::vector<Decl*> packs = param ? templatePacksOf(param) : std::vector<Decl*>{};
      const Ty* pack = nullptr;
      if (!packs.empty() && currentArgs)
        for (auto& [d, t] : currentArgs->pairs)
          if (d == packs[0])
            pack = t;
      if (pack && pack->kind == TyKind::Pack)
      {
        for (const Ty* element : pack->args)
          out.push_back(argumentType(a, element, types));
        continue;
      }
      // `values[I]...`, `get<Is>(tuple)...` over a template parameter pack: each element's own type, as the walk typed the
      // expansion for this instantiation, else as the pattern is typed for each element (forEachPackElement, as a call's
      // arguments are). Until 2026-11-29 the pattern's type once per element, which is the type of the walk's last element:
      // `Mixed(std::get<Is>(t)...)` of a Tuple<i32, f64> took Mixed(f64, f64) over Mixed(i32, f64) (a silent wrong answer:
      // 2 where C++ has 1), and of `"abc", 2` String(ContainerSize, char), which the code generator then refused.
      if (Decl* valuePack = !param && currentArgs ? typePackIn(pattern) : nullptr)
        if (const Ty* bound = boundPack(valuePack); bound && bound->kind == TyKind::Pack)
        {
          if (a->ty && a->ty->kind == TyKind::Pack && a->ty->args.size() == bound->args.size() &&
              std::all_of(a->ty->args.begin(), a->ty->args.end(), [&](const Ty* e) { return e && e->isKnown() && !types.isDependent(e); }))
            for (const Ty* element : a->ty->args)
              out.push_back(argumentType(pattern, element, types));
          else
            forEachPackElement(pattern, a, [&](size_t) { out.push_back(pattern->ty ? argumentType(pattern, pattern->ty, types) : nullptr); });
          continue;
        }
    }
    if (a && a->kind == NodeKind::BraceInitExpr)
    {
      out.push_back(braceListType(a, global.braceListDecl(), types));
      continue;
    }
    out.push_back(a ? argumentType(a, a->ty, types) : nullptr);
  }
  return out;
}

auto codegen::Emitter::isInitializerListType(const Ty* t) -> bool
{
  Decl* d = global.initializerListDecl();
  return d && t && t->kind == TyKind::Class && t->decl == d;
}

auto codegen::Emitter::holdsList(const Ty* t, Node* at) -> bool
{
  t = types.unqualified(types.stripRef(t));
  if (t->kind == TyKind::Array)
    return holdsList(t->inner, at);
  if (isLambda(t))
  {
    for (auto& [index, ft] : closureValueFields(t, at))
      if (holdsList(ft, at))
        return true;
    return false;
  }
  if (!isClass(t) || !t->decl || !global.initializerListDecl())
    return false;
  if (isInitializerListType(t))
    return true;
  noteLayout(t);
  if (auto known = listCache.find(t); known != listCache.end())
    return known->second;
  if (!listPending.insert(t).second)
  {
    listGuessed = true; // false for now, and no other class's false is final until the outermost answer
    return false;
  }
  const StructInfo& info = structFor(t, at);
  ClassDecl* c = classDef(t->decl, at);
  bool result = false;
  if (c->isTypedUnion)
  {
    for (size_t i = 0; i < c->alternatives.size() && !result; ++i)
      result = holdsList(alternativeType(c, t, i, at), at);
    for (auto& [index, d] : ownMembers(c, t, at))
      result = result || (!info.fieldTypes[index]->isReference() && holdsList(info.fieldTypes[index], at));
  }
  else
    for (size_t i = 0; i < info.fieldTypes.size() && !result; ++i)
      result = !info.fieldTypes[i]->isReference() && holdsList(info.fieldTypes[i], at);
  listPending.erase(t);
  if (result || !listGuessed || listPending.empty())
    listCache.emplace(t, result);
  if (listPending.empty())
    listGuessed = false;
  return result;
}

auto codegen::Emitter::initializerListTemporary(const Ty* listTy, BraceInitExpr* b, Node* at, const std::string& object) -> std::string
{
  if (listTy->args.empty())
    unsupported(at, "an InitializerList without its element type");
  const Ty* element = listTy->args[0];
  // A pack expansion among the elements (`{args...}`) gives one element per element of the pack.
  uint32_t n = 0;
  for (Expr* a : b->args)
    n += isPackExpansion(a) ? uint32_t(packElementCount(static_cast<UnaryExpr*>(a)->operand, at)) : 1;
  const Ty* arrayTy = types.array(element, n);
  bool staticArray = !object.empty() && object[0] == '@';
  // A variable's own list, or one that a part of it holds: the array lives as a temporary bound to a reference would
  // ([dcl.init.list] 6). Any other list's is a temporary of the full expression, one an operand that did not run never made.
  // (Until 2026-12-22 an array lived to the end of the block wherever the braces initialized an object, a temporary's too:
  // `c ? sum(InitializerList<T>{T(1), T(2)}) : 0` destroyed two T that were never made when c was false.)
  const bool kept = !object.empty() && extendingParts.count(object) != 0;
  // A list that an object of static or thread storage holds, a part of it or a thread_local itself (`Holder global = {{1, 2},
  // 7}`, `thread_local InitializerList<i32> list = {...}`): its array is of static storage too (one per thread for a
  // thread_local's), as a temporary that the object's initializer extends (staticTemporary). Until 2026-12-02 it was a slot of
  // the initializer's own frame, which the list pointed at once the initializer returned: a silent wrong answer, the sum of
  // whatever the stack held there (until 2026-12-22 still for a list among another's elements).
  bool extendedStatic = !staticArray && kept && !extendingStatic.empty();
  std::string array;
  if (staticArray)
  {
    std::string owner = object.substr(0, object.size() - (object.back() == '"' ? 1 : 0));
    array = owner + ".list." + std::to_string(namedPlaces++) + (object.back() == '"' ? "\"" : "");
    addOwnedEntry(array + " = internal global " + llType(arrayTy, at) + " zeroinitializer\n");
  }
  else if (extendedStatic)
    array = staticTemporary(arrayTy, at);
  else
    array = newObjectSlot(arrayTy, at);
  if (kept)
    extendingParts.insert(array); // (its elements' lists live as long: `InitializerList<InitializerList<T>> l = {{a}, {b}};`)
  uint32_t i = 0;
  {
    // The elements built so far are destroyed if a later one's construction throws, as an array's
    // are (initializeArrayElements), until the array is registered whole below (until 2026-11-09
    // `f({a, b, c})` left the first ones undestroyed when the last one's copy threw).
    InlineParts parts(*this, at, true);
    auto initializeElement = [&](Expr* value)
    {
      std::string slot = newTemp();
      append(fn, "  ", slot, " = getelementptr inbounds ", llType(arrayTy, at), ", ptr ", array, ", i64 0, i64 ", decimal(i++), "\n");
      partOf(slot, array);
      initializeFrom(slot, element, value, at);
      parts.built(slot, element);
    };
    for (Expr* a : b->args)
    {
      if (isPackExpansion(a))
      {
        Expr* pattern = static_cast<UnaryExpr*>(a)->operand;
        forEachPackElement(pattern, at, [&](size_t) { initializeElement(pattern); });
      }
      else
        initializeElement(a);
    }
  }
  // A variable's own list of static storage: its elements destroyed at the program's exit after the variable, as a
  // temporary its initializer extends is (staticTemporaries; until 2026-12-02 "an InitializerList in static storage of
  // elements that need destruction": OpenTTD's airport tile tables, lists of layouts holding a vector).
  if (staticArray || extendedStatic)
    keepStaticTemporary(array, arrayTy, at);
  else if (needsDestruction(arrayTy, at))
  {
    statementTemps.push_back({array, arrayTy});
    if (kept)
      extendedTemporaries.push_back(array); // (the variable's scope destroys it: ExtendingScope::keepInScope)
  }
  std::string list = object.empty() ? newObjectSlot(listTy, at) : object;
  const StructInfo& info = structFor(listTy, at);
  if (info.fieldDecls.size() < 2)
    unsupported(at, "an InitializerList class without its two fields");
  append(fn, "  store ptr ", array, ", ptr ", gep(info.name, list, fieldIndexOf(info, info.fieldDecls[0])), "\n");
  // The count in its field's own type (the library's ContainerSize).
  uint32_t countField = fieldIndexOf(info, info.fieldDecls[1]);
  append(fn, "  store ", llType(info.fieldTypes[countField], at), " ", decimal(n), ", ptr ", gep(info.name, list, countField), "\n");
  return list;
}

auto codegen::Emitter::isArrayBraces(Expr* e) -> bool
{
  if (e->kind == NodeKind::BraceInitExpr)
    return !static_cast<BraceInitExpr*>(e)->text; // (a Text's packed arguments are no list)
  if (e->kind != NodeKind::FunctionalCastExpr || !e->ty || types.stripRef(e->ty)->kind != TyKind::Array)
    return false;
  auto* c = static_cast<FunctionalCastExpr*>(e);
  return c->braced && c->args.size() == 1 && c->args[0]->kind == NodeKind::BraceInitExpr && !static_cast<BraceInitExpr*>(c->args[0])->text;
}

auto codegen::Emitter::arrayTemporary(Expr* braces, const Ty* array, Node* at, const std::string& into) -> std::string
{
  Expr* list = braces;
  if (braces->kind == NodeKind::FunctionalCastExpr)
  {
    // The type the braces name, the one the reference refers to (the checker matched them).
    const Ty* named = types.stripRef(braces->ty);
    if (named->count != array->count || llType(named, at) != llType(array, at))
      unsupported(at, "a " + types.toString(named, &symbols) + " bound to a reference to " + types.toString(array, &symbols));
    list = static_cast<FunctionalCastExpr*>(braces)->args[0];
  }
  if (array->count == 0)
    unsupported(at, "a temporary array of no length the compiler could evaluate (" + types.toString(array, &symbols) + ")");
  std::string addr = into.empty() ? newObjectSlot(array, at) : into;
  if (braces == extendingObject)
    extendingParts.insert(addr);
  initializeFrom(addr, array, list, at);
  if (into.empty() && needsDestruction(array, at))
    statementTemps.push_back({addr, array});
  return addr;
}

auto codegen::Emitter::textTemporary(BraceInitExpr* b, Node* at) -> std::string
{
  const Ty* textTy = b->ty ? types.unqualified(types.stripRef(b->ty)) : nullptr;
  if (!textTy || !isClass(textTy))
    unsupported(at, "a Text without its type");
  const StructInfo& info = structFor(textTy, at);
  if (info.fieldDecls.size() < 2)
    unsupported(at, "a Text class without its two fields");
  uint32_t piecesField = fieldIndexOf(info, info.fieldDecls[0]);
  uint32_t countField = fieldIndexOf(info, info.fieldDecls[1]);
  const Ty* piecesTy = info.fieldTypes[piecesField];
  const Ty* pieceTy = piecesTy && piecesTy->kind == TyKind::Pointer ? types.unqualified(piecesTy->inner) : nullptr;
  if (!pieceTy || !isClass(pieceTy))
    unsupported(at, "a Text whose first field is no pointer to its pieces");
  const StructInfo& pieceInfo = structFor(pieceTy, at);
  if (pieceInfo.fieldDecls.size() < 2)
    unsupported(at, "a TextPiece class without its two fields");
  uint32_t n = 0;
  for (Expr* a : b->args)
    n += isPackExpansion(a) ? uint32_t(packElementCount(static_cast<UnaryExpr*>(a)->operand, at)) : 1;
  const Ty* arrayTy = types.array(pieceTy, n);
  std::string array = newObjectSlot(arrayTy, at);
  uint32_t i = 0;
  auto piece = [&](Expr* value)
  {
    const Ty* t = value->ty ? withCurrentArgs(value->ty) : nullptr;
    TextPieceKind kind = global.textPieceOf(value, t);
    if (!kind.thunk)
      unsupported(value, kind.error.empty() ? "a piece of a Text of no known type" : kind.error);
    // Its address: a string literal's chars, an lvalue's own object, a temporary otherwise.
    const Ty* object = kind.type ? types.qualified(kind.type, true, false) : nullptr;
    if (!object)
    {
      object = stringLiteralArray(value, t, types);
      if (!object)
        object = types.unqualified(types.stripRef(t)); // an array of chars
    }
    std::string address = argumentText(types.lref(object), value, at).substr(4); // ("ptr " ...)
    TemplateArgs fargs;
    if (kind.type && !kind.thunk->templateParams.empty())
      fargs.pairs.push_back({kind.thunk->templateParams[0], kind.type});
    std::string function = useFunction(kind.thunk, fargs, nullptr, at);
    std::string slot = newTemp();
    append(fn, "  ", slot, " = getelementptr inbounds ", llType(arrayTy, at), ", ptr ", array, ", i64 0, i64 ", decimal(i++), "\n");
    fn += "  store ptr " + address + ", ptr " + gep(pieceInfo.name, slot, fieldIndexOf(pieceInfo, pieceInfo.fieldDecls[0])) + "\n";
    fn += "  store ptr " + function + ", ptr " + gep(pieceInfo.name, slot, fieldIndexOf(pieceInfo, pieceInfo.fieldDecls[1])) + "\n";
  };
  for (Expr* a : b->args)
  {
    if (isPackExpansion(a))
    {
      Expr* pattern = static_cast<UnaryExpr*>(a)->operand;
      forEachPackElement(pattern, at, [&](size_t) { piece(pattern); });
    }
    else
      piece(a);
  }
  std::string text = newObjectSlot(textTy, at);
  append(fn, "  store ptr ", array, ", ptr ", gep(info.name, text, piecesField), "\n");
  append(fn, "  store ", llType(info.fieldTypes[countField], at), " ", decimal(n), ", ptr ", gep(info.name, text, countField), "\n");
  return text;
}

auto codegen::Emitter::InlineParts::built(const std::string& addr, const Ty* t) -> void
{
  if (!e.needsDestruction(t, at))
    return;
  Object o{addr, t};
  o.unwindOnly = true;
  add(o);
}

auto codegen::Emitter::InlineParts::add(const Object& o) -> void
{
  size_t at = start == SIZE_MAX ? e.statementTemps.size() : std::min(start + parts.size(), e.statementTemps.size());
  e.statementTemps.insert(e.statementTemps.begin() + ptrdiff_t(at), o);
  parts.push_back(o.addr);
}

auto codegen::Emitter::InlineParts::builtCounted(const std::string& addr, const Ty* arrayTy, const std::string& countSlot) -> void
{
  if (!e.needsDestruction(arrayTy, at))
    return;
  Object o{addr, arrayTy};
  o.unwindOnly = true;
  o.countSlot = countSlot;
  add(o);
}

codegen::Emitter::InlineParts::~InlineParts()
{
  if (parts.empty())
    return;
  e.statementTemps.erase(std::remove_if(e.statementTemps.begin(), e.statementTemps.end(),
                                        [&](const Object& o) { return o.unwindOnly && std::find(parts.begin(), parts.end(), o.addr) != parts.end(); }),
                         e.statementTemps.end());
}

auto codegen::Emitter::constructArray(const std::string& addr, const Ty* t, Node* at) -> void
{
  InlineParts parts(*this, at);
  auto constructAt = [&](const std::string& index)
  {
    std::string element = newTemp();
    append(fn, "  ", element, " = getelementptr inbounds ", llType(t, at), ", ptr ", addr, ", i64 0, i64 ", index, "\n");
    partOf(element, addr);
    size_t temps = statementTemps.size();
    if (isClass(t->inner))
      defaultConstruct(element, t->inner, at);
    else if (t->inner->kind == TyKind::Array)
      constructArray(element, t->inner, at);
    else
      storeZero(t->inner, element, at);
    destroyPartTemps(temps); // (its default arguments', before the next element is built: [class.temporary] 5)
    return element;
  };
  // (an element whose members' initializers make InitializerLists has arrays of its own, which a loop's body has once)
  const Ty* object = t->inner;
  while (object->kind == TyKind::Array)
    object = object->inner;
  if (t->count <= 8 || (isClass(object) && !hasUserConstructors(classDef(object->decl, at)) && holdsList(object, at)))
  {
    for (uint32_t i = 0; i < t->count; ++i)
      parts.built(constructAt(std::to_string(i)), t->inner);
    return;
  }
  std::string slot = "%v" + std::to_string(temp++);
  append(allocas, "  ", slot, " = alloca i64\n");
  append(fn, "  store i64 0, ptr ", slot, "\n");
  parts.builtCounted(addr, t, slot); // (the loop's count: the elements built before the one under way)
  std::string loopL = newLabel("array.loop"), bodyL = newLabel("array.body"), endL = newLabel("array.end");
  emitBranch(loopL);
  startBlock(loopL);
  std::string index = newTemp(), done = newTemp();
  append(fn, "  ", index, " = load i64, ptr ", slot, "\n");
  append(fn, "  ", done, " = icmp eq i64 ", index, ", ", decimal(t->count), "\n");
  append(fn, "  br i1 ", done, ", label %", endL, ", label %", bodyL, "\n");
  startBlock(bodyL);
  constructAt(index);
  std::string next = newTemp();
  append(fn, "  ", next, " = add i64 ", index, ", 1\n");
  append(fn, "  store i64 ", next, ", ptr ", slot, "\n");
  emitBranch(loopL);
  startBlock(endL);
}

auto codegen::Emitter::findDestructor(ClassDecl* c, const Ty* t, Node* at) -> FunctionDecl*
{
  // (until 2026-11-30 the first one written, whatever its constraint: `~Opt() requires (!trivial<T>) { ... }` beside
  // `~Opt() requires trivial<T> = default` ran for an Opt<int> too, silently; spec
  // classes/constrained_special_members_of_a_class_template)
  bool declared = false;
  for (Decl* m : c->members)
    declared = declared || (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Destructor));
  FunctionDecl* f = declared ? global.destructorOf(canonicalClass(t, at)) : nullptr;
  return f && !(f->flags & DF_Default) ? f : nullptr;
}

auto codegen::Emitter::memberHolds(FunctionDecl* f, const TemplateArgs& args) -> bool
{
  return !f->requiresClause || global.constraintsHold(f, args);
}

auto codegen::Emitter::hasUserConstructors(ClassDecl* c) -> bool
{
  for (Decl* m : c->members)
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor) && !(m->flags & DF_Default))
      return true;
  return false;
}

auto codegen::Emitter::parenthesizedListIsAnArgument(const Ty* t, Node* at) -> bool
{
  ClassDecl* c = classDef(t->decl, at);
  return c && (hasUserConstructors(c) || inheritsAnyConstructors(c));
}

auto codegen::Emitter::memberwiseBesideConstructors(ClassDecl* c) -> bool
{
  return c && c->keyword == Kw::struct_ && !c->isTypedUnion && !c->isClosure;
}

auto codegen::Emitter::constructorsTake(ClassDecl* c, const Ty* t, Span<Expr*> args, Node* at, bool copyInit) -> bool
{
  if (!hasUserConstructors(c))
    return false;
  if (!memberwiseBesideConstructors(c) || args.empty() || constructorFor(t, args, at, copyInit) != nullptr)
    return true;
  // (a value for every base and member, positionally: GlobalScope::Impl::aggregateTakes beside constructors)
  const StructInfo& info = structFor(t, at);
  return argTypesOf(args).size() != info.bases.size() + aggregateMembers(info, c).size();
}

auto codegen::Emitter::needsConstruction(const Ty* t, Node* at, int depth) -> bool
{
  t = types.stripRef(t);
  if (t->kind == TyKind::Array)
    return needsConstruction(t->inner, at, depth);
  if (t->kind == TyKind::Enum)
    return global.enumWithConstructors(t) != nullptr; // a kpp enum's default constructor makes it (kovarex, 2026-11-11)
  if (!isClass(t) || !t->decl || depth > maxClassNesting)
    return false;
  ClassDecl* c = classDef(t->decl, at);
  if (hasUserConstructors(c))
    return true;
  // A typed union holds its first alternative, default-constructed (design.md 8.5), where its fields are only the tag and
  // the alternatives' storage: it needs constructing where that alternative does, or is held on the heap. (Until
  // 2026-12-12 only a union built by itself was: one that was a member, an array's element, a global or a `new` object
  // was zeroed, its first alternative's default member initializers never run, `struct Holder { Shape shape; };` held a
  // Circle of radius 0 where `Circle { i32 radius = 1; }`.)
  if (c && c->isTypedUnion && !c->alternatives.empty() &&
      (boxedAlternative(c, t, 0, at) || needsConstruction(alternativeType(c, t, 0, at), at, depth + 1)))
    return true;
  const StructInfo& info = structFor(t, at);
  if (info.polymorphic)
    return true;
  for (Decl* m : info.fieldDecls)
  {
    if (m->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(m)->init)
      return true;
    // (a storage unit of bit fields: any of its fields' default initializers, `unsigned b : 5 = 6;`
    // after `unsigned a : 3;`, which a global left zeroed)
    if (m->kind == NodeKind::VariableDecl && bitfieldIn(info, m))
      for (Decl* f : unitMembers(info, classDef(t->decl, at), m))
        if (f->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(f)->init)
          return true;
  }
  for (const Ty* ft : info.fieldTypes)
    if (needsConstruction(ft, at, depth + 1))
      return true;
  return false;
}

auto codegen::Emitter::needsDestruction(const Ty* t, Node* at) -> bool
{
  t = types.stripRef(t);
  if (t->kind == TyKind::Array)
    return needsDestruction(t->inner, at);
  if (isLambda(t))
  {
    for (auto& [index, ft] : closureValueFields(t, at))
      if (needsDestruction(ft, at))
        return true;
    return false;
  }
  if (!isClass(t))
    return false;
  noteLayout(t);
  if (auto mine = destructionCache.find(t); mine != destructionCache.end())
    return mine->second;
  if (bool known; sh.finalDestruction.find(t, known))
    return destructionCache.emplace(t, known).first->second;
  // Computed by this emitter without the shared lock: the answer is the class's destructor's and
  // its complete layout's fields' (a typed union's alternatives'), the same whichever emitter
  // computes it, so two may compute it at once and either publishes it. (Computed under the shared
  // lock, the emitters' first answers queued there at codegen's start.)
  const StructInfo& info = structFor(t, at); // (laid out first: structFor takes the locks it needs)
  if (!destructionPending.insert(t).second)
  {
    destructionGuessed = true; // reached again inside its own answer: false for now, and nothing final until the outermost answer
    return false;
  }
  struct Pending
  {
    ~Pending()
    {
      e.destructionPending.erase(t);
      if (e.destructionPending.empty())
        e.destructionGuessed = false;
    }

    Emitter& e;
    const Ty* t;
  } pending{*this, t};
  ClassDecl* c = classDef(t->decl, at);
  bool result = false;
  if (c->isTypedUnion)
  {
    // A typed union destroys whichever alternative it holds, and its own members.
    for (size_t i = 0; i < c->alternatives.size() && !result; ++i)
      result = boxedAlternative(c, t, i, at) || needsDestruction(alternativeType(c, t, i, at), at); // (a boxed one is freed)
    for (auto& [index, d] : ownMembers(c, t, at))
      result = result || (!info.fieldTypes[index]->isReference() && needsDestruction(info.fieldTypes[index], at));
  }
  else
  {
    result = findDestructor(c, t, at) != nullptr;
    for (size_t i = 0; i < info.fieldTypes.size() && !result; ++i)
      result = !info.fieldTypes[i]->isReference() && needsDestruction(info.fieldTypes[i], at); // a reference member owns nothing
  }
  // Final when the layout is complete (this emitter's own copy still being built may not be yet)
  // and no class was reached again inside its own answer.
  if (info.complete && !destructionGuessed)
  {
    destructionCache.emplace(t, result);
    sh.finalDestruction.publish(t, result);
  }
  return result;
}

auto codegen::Emitter::destroy(const std::string& addr, const Ty* t, Node* at, bool dynamic) -> void
{
  t = types.stripRef(t);
  if (t->kind == TyKind::Array)
  {
    if (!needsDestruction(t->inner, at))
      return;
    if (destructionMayThrow(t->inner, at))
    {
      // (an element's destructor that throws leaves the elements before it to be destroyed)
      pushScope();
      for (uint32_t i = 0; i < t->count; ++i)
      {
        std::string e = newTemp();
        append(fn, "  ", e, " = getelementptr inbounds ", llType(t, at), ", ptr ", addr, ", i64 0, i64 ", decimal(i), "\n");
        scopes.back().push_back({e, t->inner});
      }
      popScope();
      return;
    }
    for (uint32_t i = t->count; i-- > 0;)
    {
      std::string e = newTemp();
      append(fn, "  ", e, " = getelementptr inbounds ", llType(t, at), ", ptr ", addr, ", i64 0, i64 ", decimal(i), "\n");
      destroy(e, t->inner, at);
    }
    return;
  }
  if (isLambda(t))
  {
    std::vector<std::pair<uint32_t, const Ty*>> fields = closureValueFields(t, at);
    std::string structName = closureFor(t, at).structName;
    if (destructionMayThrow(t, at))
    {
      pushScope();
      for (size_t i = 0; i < fields.size(); ++i)
        if (needsDestruction(fields[i].second, at))
          scopes.back().push_back({gep(structName, addr, fields[i].first), fields[i].second});
      popScope();
      return;
    }
    for (size_t i = fields.size(); i-- > 0;)
      if (needsDestruction(fields[i].second, at))
        destroy(gep(structName, addr, fields[i].first), fields[i].second, at);
    return;
  }
  if (!isClass(t))
    return;
  if (dynamic)
  {
    // A virtual destructor: the dynamic class's, also when this class has nothing to destroy
    // (`virtual ~Shape() = default`) and the derived one does.
    if (int slot = slotKeyed(structFor(t, at), "~"); slot >= 0)
    {
      std::string fp = loadSlot(addr, slot);
      callDestructor(fp, addr, destructionMayThrow(t, at));
      return;
    }
  }
  if (!needsDestruction(t, at))
    return;
  ClassDecl* c = classDef(t->decl, at);
  if (c->isTypedUnion)
  {
    // A typed union is destroyed through its destructor helper, its switch over the alternatives
    // spelled out once there, not inline wherever one is destroyed: the game's InputAction (a union
    // enum of 120 alternatives since kpp-factorio's #8778) put that switch into every test that
    // performs an action, at each end of scope and in each cleanup, 333 -> 718 MB of the tests' IR
    // (factorio-test debug, 2026-11-23). The helper's own body spells it out.
    if (t != destructorHelperFor)
    {
      callDestructor(destructorThunk(t, at), addr, destructionMayThrow(t, at));
      return;
    }
    destroyTypedUnion(c, t, addr, at);
    return;
  }
  if (FunctionDecl* dtor = findDestructor(c, t, at))
  {
    TemplateArgs args = global.classArgsOf(canonicalClass(t, at));
    callDestructor(useFunction(dtor, args, canonicalClass(t, at)), addr, destructionMayThrow(t, at));
    return;
  }
  // A class whose destruction spells out more than a few calls is destroyed through its
  // destructor helper (one definition, `@kpp.dtor.<class>`), not inline wherever one is
  // destroyed: a constructor's cleanups destroy every member built so far, and inline each
  // member's members (ControlSettings' constructor held 100,648 String destructor calls, 25.9 MB
  // of IR, 70% of the game's largest module). The helper's own body spells them out.
  if (t != destructorHelperFor && destructionCalls(t, at) > 8)
  {
    callDestructor(destructorThunk(t, at), addr, destructionMayThrow(t, at));
    return;
  }
  destroyMembers(addr, t, at);
}

auto codegen::Emitter::destructionMayThrow(const Ty* t, Node* at, int depth) -> bool
{
  t = types.stripRef(t);
  if (t->kind == TyKind::Array)
    return destructionMayThrow(t->inner, at, depth + 1);
  if (!(isClass(t) || isLambda(t)))
    return false;
  if (auto it = throwingDestructionCache.find(t); it != throwingDestructionCache.end())
    return it->second;
  bool result = false;
  if (isLambda(t))
  {
    for (const auto& [index, ft] : closureValueFields(t, at))
      result = result || destructionMayThrow(ft, at, depth + 1);
  }
  else
  {
    noteLayout(t);
    ClassDecl* c = classDef(t->decl, at);
    // (the resolver's rule, [except.spec] 8; it leaves to this walk a class with a closure among its parts)
    if (std::optional<bool> known = global.destructorMayThrow(canonicalClass(t, at)))
      result = *known;
    else if (depth > maxClassNesting)
      fail(at, "the destruction of " + types.toString(t, &symbols) + ", nested too deeply to say whether it may throw");
    else if (c->isTypedUnion)
    {
      for (size_t i = 0; i < c->alternatives.size() && !result; ++i)
        result = destructionMayThrow(alternativeType(c, t, i, at), at, depth + 1);
      for (auto& [index, d] : ownMembers(c, t, at))
        if (const Ty* ft = structFor(t, at).fieldTypes[index]; !result && !ft->isReference())
          result = destructionMayThrow(ft, at, depth + 1);
    }
    else
      for (const Ty* ft : std::vector<const Ty*>(structFor(t, at).fieldTypes))
        result = result || (!ft->isReference() && destructionMayThrow(ft, at, depth + 1));
  }
  throwingDestructionCache.emplace(t, result);
  return result;
}

auto codegen::Emitter::callDestructor(const std::string& dtor, const std::string& object, bool mayThrow) -> void
{
  if (!mayThrow || funcletOverride.empty())
  {
    emitCall("", "void " + dtor + "(ptr " + object + ")", mayThrow);
    return;
  }
  markEH();
  if (declaredNames.claim("@abort"))
    decls += "declare void @abort()\n";
  {
    auto lock = sharedLock();
    if (!emittedShared["@kpp_destroy_unwinding"])
    {
      emittedShared["@kpp_destroy_unwinding"] = true;
      append(shared, sharedComdat("@kpp_destroy_unwinding"),
                "define linkonce_odr void @kpp_destroy_unwinding(ptr %dtor, ptr %object) comdat personality ptr @__C_specific_handler {\nentry:\n"
                "  invoke void %dtor(ptr %object) to label %done unwind label %terminate\n"
                "done:\n  call void asm sideeffect \"nop\", \"\"()\n  ret void\n"
                "terminate:\n  %pad = cleanuppad within none []\n  call void @abort() [ \"funclet\"(token %pad) ]\n  unreachable\n}\n");
    }
  }
  append(fn, "  call void @kpp_destroy_unwinding(ptr ", dtor, ", ptr ", object, ")", bundle(), "\n");
}

auto codegen::Emitter::destructionCalls(const Ty* t, Node* at, int depth) -> size_t
{
  t = types.stripRef(t);
  noteLayout(t);
  // A part more than 16 deep counts 1000, so a count is kept with the depth it was asked at (TypeAtDepth), the type's at
  // that depth whatever this emitter asked before. Until 2026-12-13 the first answer was kept for every depth: a class
  // asked about first deep in another counted 1000 when asked at the top, one asked about first near the top counted
  // its calls deep in another, and whether a function destroyed a deep class through its helper depended on what its
  // emitter had emitted before, which another thread's share of the work or a compile server's build (whose emitters
  // are the builds' before) changes: main called `@kpp.dtor` where a build from scratch spelled the destruction out
  // (the edit fuzzer, seed 47: language/member_of_a_class_many_bases_up_at_run_time). memberwiseCalls' too.
  if (depth > 16)
    return 1000;
  if (auto it = destructionCallCounts.find({t, depth}); it != destructionCallCounts.end())
    return it->second;
  size_t n = 0;
  if (t->kind == TyKind::Array)
    n = needsDestruction(t->inner, at) ? std::min<size_t>(1000, size_t(t->count) * destructionCalls(t->inner, at, depth + 1)) : 0;
  else if (isLambda(t))
  {
    for (const auto& [index, ft] : closureValueFields(t, at))
      if (needsDestruction(ft, at))
        n += destructionCalls(ft, at, depth + 1);
  }
  else if (isClass(t) && needsDestruction(t, at))
  {
    ClassDecl* c = classDef(t->decl, at);
    if (c->isTypedUnion || findDestructor(c, t, at))
      n = 1;
    else
    {
      const StructInfo& info = structFor(t, at);
      for (const Ty* ft : info.fieldTypes)
        if (!ft->isReference() && needsDestruction(ft, at))
          n += destructionCalls(ft, at, depth + 1);
    }
  }
  n = std::min<size_t>(n, 1000);
  destructionCallCounts.emplace(TypeAtDepth{t, depth}, n);
  return n;
}

auto codegen::Emitter::destroyMembers(const std::string& addr, const Ty* t, Node* at) -> void
{
  StructInfo& info = structFor(t, at);
  std::string name = info.name;
  std::vector<Decl*> fieldDecls = info.fieldDecls;
  std::vector<const Ty*> fieldTypes = info.fieldTypes;
  std::unordered_map<Decl*, uint32_t> fieldIndex = info.fieldIndex;
  std::vector<std::pair<Decl*, uint32_t>> bases = info.bases;
  if (std::any_of(fieldTypes.begin(), fieldTypes.end(), [&](const Ty* ft) { return !ft->isReference() && destructionMayThrow(ft, at); }))
  {
    // `~S() noexcept = default;` over a member's that may throw: the program ends there, so the members
    // go in a noexcept frame of their own, the helper's, as a function of no body has none.
    if (needsDestruction(t, at) && !destructionMayThrow(t, at) && !emittingNoexcept())
    {
      callDestructor(destructorThunk(t, at), addr, false);
      return;
    }
    // A member's or base's destructor may throw: they are a scope of their own, built in order
    // (bases, then members), so that one throwing leaves those built before it to be destroyed.
    pushScope();
    for (auto& [base, index] : bases)
      if (needsDestruction(fieldTypes[index], at))
        scopes.back().push_back({gep(name, addr, index), fieldTypes[index]});
    for (Decl* d : fieldDecls)
      if (const Ty* ft = fieldTypes[fieldIndex[d]]; !ft->isReference() && needsDestruction(ft, at))
        scopes.back().push_back({gep(name, addr, fieldIndex[d]), ft});
    popScope();
    return;
  }
  for (size_t i = fieldDecls.size(); i-- > 0;)
  {
    const Ty* ft = fieldTypes[fieldIndex[fieldDecls[i]]];
    if (!ft->isReference() && needsDestruction(ft, at))
      destroy(gep(name, addr, fieldIndex[fieldDecls[i]]), ft, at);
  }
  for (size_t i = bases.size(); i-- > 0;)
  {
    const Ty* bt = fieldTypes[bases[i].second];
    if (needsDestruction(bt, at))
      destroy(gep(name, addr, bases[i].second), bt, at);
  }
}

auto codegen::Emitter::defaultConstruct(const std::string& addr, const Ty* t, Node* at) -> void
{
  ClassDecl* c = classDef(t->decl, at);
  if (c->isTypedUnion && !findConstructor(t, {}, at))
  {
    // `Property p;`: its own members, then the first alternative, default-constructed (a default
    // constructor of the union's own: below, as any class's).
    defaultConstructTypedUnion(c, t, addr, at);
    return;
  }
  if (hasUserConstructors(c))
  {
    // (None declared: the implicit one, which kpp keeps beside the class's other constructors, kovarex 2026-11-17;
    // the checker said where a part has none.)
    FunctionDecl* ctor = findConstructor(t, {}, at);
    if (ctor && !(ctor->flags & DF_Default))
    {
      // Through callFunction: `Style(const Style* parent = nullptr)` wants its default argument.
      TemplateArgs args = global.classArgsOf(canonicalClass(t, at));
      if (!ctor->templateParams.empty())
        global.deduceArgs(ctor, {}, args); // `template<typename... Args> OnHeap(Args&&...)`: Args is empty
      callFunction(ctor, args, canonicalClass(t, at), addr, "", {}, at);
      return;
    }
    // `T() = default;` next to other constructors: the memberwise default construction below.
  }
  storeZero(t, addr, at);
  initializeMembers(addr, t, {}, at, false, true);
}

auto codegen::Emitter::enumConstructs(const Ty* t, Span<Expr*> args) -> bool
{
  if (!t || !global.enumWithConstructors(t))
    return false;
  std::vector<const Ty*> argTypes = argTypesOf(args);
  if (argTypes.size() != 1)
    return true;
  const Ty* a = argTypes[0] ? types.unqualified(types.stripRef(argTypes[0])) : nullptr;
  return !a || !(a->isArithmetic() || a->kind == TyKind::Enum);
}

auto codegen::Emitter::valueMakesEnum(const Ty* t, Expr* value) -> bool
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  auto* d = t && t->kind == TyKind::Enum && t->decl && t->decl->kind == NodeKind::EnumDecl ? static_cast<EnumDecl*>(t->decl) : nullptr;
  if (!d || d->isExplicitType || (!d->underlying && !d->isClass) || !value || !value->ty)
    return false;
  const Ty* v = withCurrentArgs(value->ty);
  v = v && v->isKnown() && !types.isDependent(v) ? types.unqualified(types.stripRef(v)) : nullptr;
  if (!v)
    return false;
  switch (v->kind)
  {
    case TyKind::Int: case TyKind::Char: case TyKind::Bool: case TyKind::Float: return true;
    case TyKind::Enum: return v->decl && v->decl->kind == NodeKind::EnumDecl && !static_cast<EnumDecl*>(v->decl)->isClass;
    default: return false;
  }
}

auto codegen::Emitter::constructEnum(const std::string& addr, const Ty* t, Span<Expr*> args, Node* at) -> void
{
  const Ty* e = types.unqualified(types.stripRef(t));
  std::vector<const Ty*> argTypes = argTypesOf(args);
  FunctionDecl* ctor = global.chooseConstructor(e, argTypes);
  if (argTypes.empty() && (!ctor || ((ctor->flags & DF_Default) && !(ctor->flags & DF_Delete))))
  {
    // No default constructor declared: the implicit one stays beside the others, as a class's does (design.md 29,
    // kovarex 2026-11-21 for enums: RailLayer with `RailLayer(Deserialiser&, bool load = true)` had no default value),
    // and makes the zero value, as an enum without constructors does. A deleted one is chosen, and refused, above.
    append(fn, "  store ", llType(e, at), " 0, ptr ", addr, "\n"); // (not storeZero, which constructs an enum with constructors)
    return;
  }
  if (ctor && (ctor->flags & DF_Delete) && argTypes.empty())
    fail(at, "a value of " + types.toString(e, &symbols) + " is made without an initializer, and its default constructor is deleted");
  if (!ctor)
  {
    std::string list;
    for (const Ty* a : argTypes)
      append(list, (list.empty() ? "" : ", "), (a ? types.toString(a, &symbols) : std::string("?")));
    fail(at, argTypes.empty() ? "a value of " + types.toString(e, &symbols) + " is made without an initializer, and no constructor of it takes none"
                              : "no constructor of " + types.toString(e, &symbols) + " takes (" + list + ")");
  }
  const Ty* instance = enumInstance(e);
  callFunction(ctor, instance ? global.classArgsOf(instance) : TemplateArgs{}, instance, addr, "", args, at);
}

auto codegen::Emitter::constructedEnum(const Ty* t, Span<Expr*> args, Node* at) -> Value
{
  const Ty* e = types.unqualified(types.stripRef(t));
  std::string slot = newObjectSlot(e, at);
  constructEnum(slot, e, args, at);
  std::string v = newTemp();
  append(fn, "  ", v, " = load ", llType(e, at), ", ptr ", slot, "\n");
  return {v, e};
}

auto codegen::Emitter::constructorWritten() -> FunctionDecl*
{
  // A constructor inlined into its caller (inlineCall) is initializerOf, the caller currentFunction.
  if (initializerOf)
    return initializerOf->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(initializerOf) : nullptr;
  return currentFunction;
}

auto codegen::Emitter::fromOwnConstructor(const Ty* cls, Node* at) -> bool
{
  FunctionDecl* f = constructorWritten();
  return f && global.owningClass(f) && classDef(global.owningClass(f), at) == classDef(canonicalClass(cls, at)->decl, at);
}

auto codegen::Emitter::initializerArgs(const Ty* cls, Node* at) -> TemplateArgs
{
  // An out-of-class constructor of a class template declares the class's parameters anew
  // (`template<class T> Derived<T>::Derived(int v) : T(v) {}`): the constructor's own arguments
  // (currentArgs) bind them. The class's alone left `T` unresolved, and the base it names was
  // default-constructed instead (Factorio's EntityButtonBase got the default style: a 0x0
  // entity preview, 2026-11-15).
  if (fromOwnConstructor(cls, at) && currentArgs)
    return *currentArgs;
  return global.classArgsOf(canonicalClass(cls, at));
}

auto codegen::Emitter::initializerClass(const Ty* t, const FunctionDecl::CtorInit& init, Node* at, const TemplateArgs* args) -> const Ty*
{
  if (init.member.empty())
    return nullptr;
  const Ty* cls = canonicalClass(t, at);
  ClassDecl* c = classDef(cls->decl, at);
  NamedType named{};
  named.kind = NodeKind::NamedType;
  named.token = at ? at->token : 0;
  named.name = init.member;
  // Looked up from inside the class: from the constructor when it is the one being emitted.
  Decl* context = fromOwnConstructor(cls, at) ? static_cast<Decl*>(constructorWritten()) : c;
  const Ty* nt = global.typeOfAstIn(&named, context, args ? *args : initializerArgs(cls, at));
  return nt && (isClass(nt) || isLambda(nt)) && !types.isDependent(nt) ? canonicalClass(nt, at) : nullptr; // (a closure: `F(f)` with the base F a lambda's type)
}

auto codegen::Emitter::initializerNamesOther(const Ty* t, const FunctionDecl::CtorInit& init, const Ty* cls, Node* at) -> bool
{
  // Only a name with template arguments or a qualified one can name another class than its
  // last part spells: `Chain<Tail...>(...)`, `UnitTest::TestRunner(reporter)` in a TestRunner.
  if (init.member.empty() || (!init.member.last().hasTemplateArgs && init.member.parts.size() == 1))
    return false;
  const Ty* named = initializerClass(t, init, at);
  return named && named != canonicalClass(cls, at);
}

auto codegen::Emitter::initializerNamingBase(const Ty* t, const Ty* baseTy, Span<FunctionDecl::CtorInit> inits, Node* at) -> const FunctionDecl::CtorInit*
{
  const Ty* base = canonicalClass(baseTy, at);
  for (const FunctionDecl::CtorInit& init : inits)
    if (!init.isPack && initializerClass(t, init, at) == base) // (a pack expansion's elements: packInitializerOf)
      return &init;
  return nullptr;
}

auto codegen::Emitter::packInitializerOf(const Ty* t, const Ty* baseTy, Span<FunctionDecl::CtorInit> inits, size_t& element, Node* at) -> const FunctionDecl::CtorInit*
{
  const Ty* base = canonicalClass(baseTy, at);
  TemplateArgs args = initializerArgs(t, at); // (`template<class... Ts> Many<Ts...>::Many(...) : Ts(x)... {}`: the definition's Ts)
  size_t count = 0;
  for (auto& [d, bound] : args.pairs)
    if (bound && bound->kind == TyKind::Pack)
      count = std::max(count, size_t(bound->args.size()));
  for (const FunctionDecl::CtorInit& init : inits)
    if (init.isPack)
      for (size_t k = 0; k < count; ++k)
      {
        // The pattern's element k: its mentions of the class's packs name their element k, the packs bound whole
        // (TemplateArgs::elementPacks), so that `sizeof...(Types)` in `Element<Types, sizeof...(Types)>(values)...`
        // counts them all, as in the list of bases (the resolver's convertType, wholePacks). Until 2026-11-30 each pack
        // was bound to its element: sizeof... was no constant and no base matched, "names no direct base or data
        // member" (Unreal's TTupleBase; spec templates/sizeof_pack_in_a_pack_expansion_of_base_initializers).
        TemplateArgs one = args;
        one.elementPacks.clear();
        for (auto& [d, bound] : one.pairs)
          if (bound && bound->kind == TyKind::Pack && k < bound->args.size())
            one.elementPacks.push_back(d);
        one.elementIndex = uint32_t(k);
        if (initializerClass(t, init, at, &one) == base)
        {
          element = k;
          return &init;
        }
      }
  return nullptr;
}

auto codegen::Emitter::bindReferenceMember(const std::string& fieldAddr, const Ty* refTy, Expr* source, Node* at, bool listElement) -> void
{
  withSingleElement(source, at, [&](Expr* one)
  {
    std::string target;
    // A list of one element binds that element itself when it is of the referenced class or one derived
    // from it, or an array of the referenced array's type ([dcl.init.list] 3.9: `P p{{point}}`, `A
    // a{{arr}}`), never a copy; a scalar reference's list is its one value. Any other list makes the
    // temporary below.
    if (const Ty* bound = refTy ? types.stripRef(refTy) : nullptr; bound && one->kind == NodeKind::BraceInitExpr && !static_cast<BraceInitExpr*>(one)->text &&
                                                                   static_cast<BraceInitExpr*>(one)->args.size() == 1 && static_cast<BraceInitExpr*>(one)->designators.empty())
    {
      Expr* only = static_cast<BraceInitExpr*>(one)->args[0];
      const Ty* given = only->kind != NodeKind::BraceInitExpr && only->ty && only->ty->isKnown() ? withCurrentArgs(types.stripRef(only->ty)) : nullptr;
      if (given && types.isDependent(given))
        given = nullptr;
      const Ty* referenced = types.unqualified(bound);
      std::vector<std::pair<std::string, uint32_t>> path;
      if (bound->kind == TyKind::Array ? given && given->kind == TyKind::Array && given->count == bound->count && llType(given, at) == llType(bound, at)
          : isClass(referenced) ? given && isClass(types.unqualified(given)) &&
                                    (sameClass(given, referenced, at) || basePath(types.unqualified(given), referenced, path, at))
                                : only->kind != NodeKind::BraceInitExpr)
        one = only;
    }
    // An element of a variable's brace list that makes a temporary: it lives as long as the
    // variable (initializeExtending), one of static storage's in static storage of its own.
    bool listed = extendingElements && std::find(extendingElements->begin(), extendingElements->end(), one) != extendingElements->end();
    bool extended = listed && !isLvalueExpression(one) && !(one->ty && one->ty->isReference());
    // A temporary made for the member: by braces (`Holder h{{1, 2}}` with `const Point& p`, `Holder
    // h{Two{T(1), T(2)}}` and `{T(1), T(2)}` with `const T (&r)[2]`: the list initializes it,
    // [dcl.init.list] 3.10, an array as for a reference to an array, arrayTemporary) or of the
    // referenced class from a value of no class (`Named n{5}` with `const Name& name`: copy-initialized
    // from it, [dcl.init.ref] 5.4); kept as long as the variable when it is an element of the
    // variable's lists, an object of static storage of its own for a static's; else (a temporary
    // Holder's: `show(Holder{Two{...}})`) destroyed with the statement. Only an aggregate's braces bind
    // one here. (Until 2026-11-08 "a temporary array ... other than for a reference to an array" and
    // "the expression kind BraceInitExpr", and a value of no class was bound itself, its bytes taken
    // for the class's, the constructor never run.)
    const Ty* valueTy = one->kind != NodeKind::BraceInitExpr && one->ty && one->ty->isKnown() ? withCurrentArgs(types.unqualified(types.stripRef(one->ty))) : nullptr;
    if (valueTy && types.isDependent(valueTy))
      valueTy = nullptr;
    bool braces = one->kind == NodeKind::BraceInitExpr && !static_cast<BraceInitExpr*>(one)->text;
    if (const Ty* bound = refTy ? types.stripRef(refTy) : nullptr;
        bound && (bound->kind == TyKind::Array ? isArrayBraces(one)
                                               : isClass(types.unqualified(bound)) && !types.isDependent(bound) &&
                                                   (braces || (valueTy && !isClass(valueTy) && !isLambda(valueTy) && valueTy->kind != TyKind::Function))))
    {
      std::string what = bound->kind == TyKind::Array ? "a temporary array"
                         : braces                     ? "a temporary made by braces"
                                                      : "a temporary " + types.toString(types.unqualified(bound), &symbols) + " made from a value of type " + types.toString(valueTy, &symbols);
      if (!listElement)
        fail(at, "the reference member of type " + types.toString(refTy, &symbols) + " bound to " + what +
                     " outside an aggregate's braces: in a constructor's member initializer C++ rejects it ([class.base.init] 11), and a default member initializer's temporary is not kept as long as the aggregate yet");
      const Ty* element = bound;
      while (element->kind == TyKind::Array)
        element = element->inner;
      if (refTy->kind != TyKind::RRef && !bound->isConst && !element->isConst)
        fail(at, "the reference member of type " + types.toString(refTy, &symbols) + " given " + what +
                     ": a non-const lvalue reference binds only an object, never a temporary made for it");
      const Ty* made = bound->kind == TyKind::Array ? bound : withCurrentArgs(types.unqualified(bound));
      if (listed && !extendingStatic.empty())
      {
        target = staticTemporary(made, at);
        if (made->kind == TyKind::Array)
          arrayTemporary(one, made, at, target);
        else
          initializeFrom(target, made, one, at, braces ? ConversionContext::Unknown : ConversionContext::Copy);
        keepStaticTemporary(target, made, at);
      }
      else if (made->kind == TyKind::Array)
        target = arrayTemporary(one, made, at);
      else
      {
        target = newObjectSlot(made, at);
        initializeFrom(target, made, one, at, braces ? ConversionContext::Unknown : ConversionContext::Copy);
        if (needsDestruction(made, at))
          statementTemps.push_back({target, made});
      }
      if (listed && extendingStatic.empty())
        extendedTemporaries.push_back(target);
      append(fn, "  store ptr ", target, ", ptr ", fieldAddr, "\n");
      return;
    }
    // `Ref r{make().name};`: what was made, whose part the member is bound to, lives as long as r, as a reference's does (declareLocal).
    BoundTemporaries whole(*this, listed ? temporariesOfSubobject(one) : std::vector<const Expr*>());
    if (!whole.objects.empty() && !extendingStatic.empty() && !extended)
      unsupported(at, "a reference member of static storage bound to a part of a temporary");
    auto keepWhole = [&]
    {
      if (extendingStatic.empty())
        extendedTemporaries.insert(extendedTemporaries.end(), whole.addresses.begin(), whole.addresses.end());
    };
    if (isClass(types.stripRef(one->ty)))
    {
      Value object;
      if (extended && !extendingStatic.empty())
      {
        const Ty* made = withCurrentArgs(types.unqualified(types.stripRef(one->ty)));
        std::string kept = staticTemporary(made, at);
        initializeFrom(kept, made, one, at);
        keepStaticTemporary(kept, made, at);
        object = {kept, made};
      }
      else
        object = rvalue(one);
      target = object.text;
      if (extended && object.isTemporary)
        extendedTemporaries.push_back(object.text);
      keepWhole();
      const Ty* referenced = refTy ? types.unqualified(types.stripRef(refTy)) : nullptr;
      if (referenced && isClass(referenced) && !types.isDependent(referenced) && isClass(object.ty) && !sameClass(object.ty, referenced, at))
        target = convert(object, referenced, at).text; // to the base, or through a conversion operator
    }
    else
    {
      // A reference member of another scalar type than its initializer (`const double& r` given an
      // int): an error, as in C++, where another type's would be a temporary that dies with the
      // constructor ([class.base.init] 8); and an rvalue reference member given an lvalue of its
      // type. Until 2026-11-05 it bound the int's own bytes.
      const Ty* want = refTy ? types.unqualified(types.stripRef(refTy)) : nullptr;
      const Ty* have = one->ty && one->ty->isKnown() && !types.isDependent(one->ty) ? types.unqualified(types.stripRef(one->ty)) : nullptr;
      if (want && have && want->isKnown() && !types.isDependent(want) && !isAggregate(want) && !isAggregate(have) && have != want &&
          llType(have, at) != llType(want, at))
        fail(at, "the reference member of type " + types.toString(refTy, &symbols) + " given a value of type " + types.toString(have, &symbols) +
                     ": a reference member binds only an object of its type (another type's would be a temporary, which dies with the constructor)");
      if (refTy && refTy->kind == TyKind::RRef && have == want && isLvalueExpression(one))
        fail(at, "the reference member of type " + types.toString(refTy, &symbols) +
                     " given an lvalue of its type: an rvalue reference binds only a temporary or what move() gives, never the object itself");
      requireSameClosure(have, want, true, at); // (a `const decltype(l1)&` member given l2: an error, never l2 bound as l1)
      // `Refers r{x.bits};`: a temporary of the field's value, as a reference's (scalarReferenceTarget). Until 2026-12-22 the unit
      // that holds the field and its neighbours was bound.
      bool bitField = want && !isAggregate(want) && bindsBitField(one);
      if (bitField && refTy->kind == TyKind::LRef && !types.stripRef(refTy)->isConst)
        fail(at, "the reference member of type " + types.toString(refTy, &symbols) + " given a bit-field: a non-const lvalue reference binds no bit-field (C++ refuses it, "
                     "[dcl.init.ref] 5)");
      if (bitField && !listElement)
        fail(at, "the reference member of type " + types.toString(refTy, &symbols) +
                     " given a bit-field: it would refer to a temporary of the field's value, which dies with the constructor (C++ refuses it, [class.base.init] 8)");
      if ((extended || (listed && bitField)) && !extendingStatic.empty() && want && !isAggregate(want))
      {
        // (a local's scalar temporary is the function's: it outlives the variable)
        target = staticTemporary(want, at);
        initializeFrom(target, want, one, at);
      }
      else if (bitField)
      {
        target = newObjectSlot(want, at);
        initializeFrom(target, want, one, at);
      }
      else
        target = lvalue(one);
      keepWhole();
    }
    append(fn, "  store ptr ", target, ", ptr ", fieldAddr, "\n");
  });
}

auto codegen::Emitter::storeVptrs(const std::string& addr, const StructInfo& info) -> void
{
  if (!info.polymorphic)
    return;
  useVtable(info);
  std::vector<std::string> where = vptrAddresses(addr, info);
  for (size_t i = 0; i < where.size(); ++i)
    fn += "  store ptr " + info.vtables[i].vptrValue + ", ptr " + where[i] + vptrAccess(sh.sanitizeThread) + "\n";
}

auto codegen::Emitter::loadVptrs(const std::string& addr, const StructInfo& info) -> std::vector<std::string>
{
  std::vector<std::string> saved; // pairs: the value, then where it goes back
  if (!info.polymorphic)
    return saved;
  for (const std::string& at : vptrAddresses(addr, info))
  {
    saved.push_back(newTemp());
    append(fn, "  ", saved.back(), " = load ptr, ptr ", at, "\n");
    saved.push_back(at);
  }
  return saved;
}

auto codegen::Emitter::restoreVptrs(const std::vector<std::string>& saved) -> void
{
  for (size_t i = 0; i + 1 < saved.size(); i += 2)
    append(fn, "  store ptr ", saved[i], ", ptr ", saved[i + 1], "\n");
}

auto codegen::Emitter::vptrAddresses(const std::string& addr, const StructInfo& info) -> std::vector<std::string>
{
  std::vector<std::string> out;
  for (const Vtable& t : info.vtables)
  {
    std::string a = addr;
    const StructInfo* s = &info;
    for (uint32_t index : t.path)
    {
      a = gep(s->name, a, index);
      s = &structFor(s->fieldTypes[index], nullptr);
    }
    out.push_back(a);
  }
  return out;
}

auto codegen::Emitter::constructFromInitializer(const std::string& addr, const Ty* t, const FunctionDecl::CtorInit& init,
                                             Node* at) -> void
{
  // (until 2026-12-01 braces were taken for parentheses: `: values{5}` of a Vector made five elements and `: w{{3, 4}}`
  // called W(i32, i32), where C++ calls W(const Size&), silently; and until 2026-12-05 parentheses for braces: `: pick({3,
  // 4})`, `: super({7, 8})` and `: Pick({1, 2})` delegating called Pick(i32, i32), where `Pick p({3, 4});` and C++ call
  // Pick(Sum) with the list, as one argument, silently)
  if (!init.braced || init.designated || init.isPack)
  {
    constructInto(addr, t, init.args, at, !init.braced && parenthesizedListIsAnArgument(t, at));
    return;
  }
  BraceInitExpr list{};
  list.kind = NodeKind::BraceInitExpr;
  list.token = !init.args.empty() && init.args[0] ? init.args[0]->token : at ? at->token : 0;
  list.args = init.args;
  Expr* whole = &list;
  constructInto(addr, t, Span<Expr*>{&whole, 1}, at);
}

auto codegen::Emitter::zeroMakes(const Ty* t, Node* at, int depth) -> bool
{
  t = types.unqualified(types.stripRef(t));
  if (t->kind == TyKind::Array)
    return zeroMakes(t->inner, at, depth);
  if (!isClass(t) || !t->decl)
    return !needsConstruction(t, at);
  ClassDecl* c = classDef(t->decl, at);
  if (c->isTypedUnion)
    return !needsConstruction(t, at);
  if (depth > maxClassNesting || !memberwiseDefault(t, at))
    return false;
  const StructInfo& info = structFor(t, at);
  if (info.polymorphic)
    return false;
  for (Decl* m : info.fieldDecls)
  {
    if (m->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(m)->init)
      return false;
    if (m->kind == NodeKind::VariableDecl && bitfieldIn(info, m))
      for (Decl* f : unitMembers(info, c, m))
        if (f->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(f)->init)
          return false;
  }
  for (const Ty* ft : info.fieldTypes)
    if (!zeroMakes(ft, at, depth + 1))
      return false;
  return true;
}

auto codegen::Emitter::memberwiseDefault(const Ty* t, Node* at) -> bool
{
  ClassDecl* c = classDef(t->decl, at);
  if (c->isTypedUnion)
    return false;
  if (!hasUserConstructors(c))
    return true;
  FunctionDecl* ctor = findConstructor(t, {}, at);
  return !ctor || (ctor->flags & DF_Default);
}

auto codegen::Emitter::writtenBeforeTheirTurn(const StructInfo& info, Span<FunctionDecl::CtorInit> inits, Node* at) -> bool
{
  for (auto& [baseDef, index] : info.bases)
    if (needsConstruction(info.fieldTypes[index], at))
      return true;
  // (with --this-pointer a bare name of a member too)
  auto namesThis = [](Expr* e)
  {
    bool named = false;
    if (e)
      forEachNode(e, [&](Node* n)
      {
        const Decl* d = n->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(n)->resolved : nullptr;
        bool member = d && d->parent && d->parent->kind == NodeKind::ClassDecl && !(d->flags & DF_Static) &&
                      (d->kind == NodeKind::VariableDecl || d->kind == NodeKind::FunctionDecl);
        named = named || member || n->kind == NodeKind::ThisExpr;
      });
    return named;
  };
  for (const FunctionDecl::CtorInit& init : inits)
    for (Expr* e : init.args)
      if (namesThis(e))
        return true;
  for (Decl* d : info.fieldDecls)
    if (d->kind == NodeKind::VariableDecl && namesThis(static_cast<VariableDecl*>(d)->init))
      return true;
  return false;
}

auto codegen::Emitter::zeroUninitialized(const std::string& addr, const Ty* t, Span<FunctionDecl::CtorInit> inits, Node* at) -> void
{
  const StructInfo& info = structFor(t, at);
  if (info.isUnion) // (the member that its default member initializer makes, in its place)
  {
    storeZero(t, addr, at);
    return;
  }
  for (auto& [baseDef, index] : info.bases)
  {
    const Ty* bt = info.fieldTypes[index];
    if (zeroMakes(bt, at))
      storeZero(bt, gep(info.name, addr, index), at);
    else if (isClass(bt) && memberwiseDefault(bt, at))
      zeroUninitialized(gep(info.name, addr, index), bt, {}, at);
  }
  for (Decl* d : info.fieldDecls)
  {
    const size_t index = fieldIndexOf(info, d);
    const Ty* ft = info.fieldTypes[index];
    if (d->kind == NodeKind::ClassDecl) // an anonymous struct or union member
    {
      if (structFor(ft, at).isUnion)
        storeZero(ft, gep(info.name, addr, index), at);
      else
        zeroUninitialized(gep(info.name, addr, index), ft, inits, at);
      continue;
    }
    if (d->kind != NodeKind::VariableDecl)
      continue;
    if (bitfieldIn(info, d))
    {
      zeroBitfieldUnit(gep(info.name, addr, index), ft, at);
      continue;
    }
    auto* v = static_cast<VariableDecl*>(d);
    bool initialized = v->init != nullptr;
    for (const FunctionDecl::CtorInit& init : inits)
      initialized = initialized || (!init.member.empty() && !v->name.empty() && init.member.last().symbol == v->name.last().symbol);
    if (const Ty* declared = global.typeOfDecl(v); initialized || ft->isReference() || (declared && declared->isReference()))
      continue;
    if (zeroMakes(ft, at))
      storeZero(ft, gep(info.name, addr, index), at);
    else if (isClass(ft) && memberwiseDefault(ft, at))
      zeroUninitialized(gep(info.name, addr, index), ft, {}, at);
  }
}

auto codegen::Emitter::initializeMembers(const std::string& addr, const Ty* t, Span<FunctionDecl::CtorInit> inits, Node* at, bool built, bool zeroed) -> void
{
  const StructInfo& info = structFor(t, at);
  struct ImplicitScope
  {
    ~ImplicitScope()
    {
      e.implicitConstructionOf = saved;
      e.implicitConstructionTy = savedTy;
    }

    Emitter& e;
    Decl* saved;
    const Ty* savedTy;
  } implicitScope{*this, implicitConstructionOf, implicitConstructionTy};
  if (isClass(t) && t->decl)
    if (Decl* own = currentFunction && (currentFunction->flags & DF_Constructor) ? global.owningClass(currentFunction) : nullptr;
        !own || classDef(own, at) != classDef(t->decl, at))
    {
      implicitConstructionOf = classDef(t->decl, at);
      implicitConstructionTy = t;
    }
  // Each base and member made is destroyed if a later one's initializer throws ([except.ctor] 3):
  // an unwind-only cleanup. In a constructor's own body (built) its scope ends with the function.
  // Done inline (an implicit or defaulted constructor's work, no function of its own) the cleanups go
  // with the statement's temporaries, so that unwinding destroys them before a new-expression frees
  // the memory, and are dropped once the object is whole, which its owner destroys then. Until
  // 2026-11-05 the inline parts had none: `class Implicit { M a{3}; M b{fail(1)}; };` left a
  // undestroyed when b's initializer threw.
  InlineParts inlineParts(*this, at);
  auto builtPart = [&](const std::string& part, const Ty* pt)
  {
    if (!built)
      inlineParts.built(part, pt);
    else if (needsDestruction(pt, at))
    {
      Object o{part, pt};
      o.unwindOnly = true;
      scopes.back().push_back(o);
    }
  };
  auto initFor = [&](uint32_t symbol) -> const FunctionDecl::CtorInit*
  {
    for (const FunctionDecl::CtorInit& init : inits)
      if (!init.member.empty() && init.member.last().symbol == symbol)
        return &init;
    return nullptr;
  };
  if (isClass(t) && t->decl)
  {
    // `Frame(x) : Frame(x, "") {}`: a delegating constructor builds the whole object (not
    // `Chain<Tail...>(tail...)` in Chain<Head, Tail...>, which initializes its base).
    const QualifiedName& own = classDef(t->decl, at)->name;
    if (const FunctionDecl::CtorInit* self = own.empty() ? nullptr : initFor(own.last().symbol); self && !initializerNamesOther(t, *self, t, at))
    {
      constructFromInitializer(addr, t, *self, at);
      builtPart(addr, t); // (whole now: if the body throws, its destructor runs, [except.ctor] 4)
      return;
    }
  }
  // A typed union's own constructor (design.md 8.5): its members by the initializers, then its first
  // alternative, default-constructed, before the body, which may set another; from then on the body's
  // exception destroys the whole union, the alternative it holds then included (kpp/typed_union_own_constructor).
  if (built && isClass(t) && t->decl && classDef(t->decl, at)->isTypedUnion)
  {
    ClassDecl* u = classDef(t->decl, at);
    {
      InlineParts parts(*this, at);
      initializeOwnMembers(u, t, addr, parts, at, inits);
      if (!u->alternatives.empty())
        constructAlternative(u, t, addr, 0, nullptr, at);
    }
    builtPart(addr, t);
    return;
  }
  if (!inits.empty() && isClass(t) && t->decl && fromOwnConstructor(t, at))
    checkInitializersNamed(t, info, inits, at);
  // Each base's and member's initializer is a full-expression of its own ([class.base.init] 7):
  // the temporaries it made die when it is done, not when every member is (ControlSettings'
  // constructor kept 980 temporaries alive to its end, and each member's cleanup destroyed all
  // the earlier ones again: 97,512 destructor calls in 96,730 cleanup pads). But the arrays of the InitializerLists that are
  // members or parts of them (`InitializerList<T> list = {T(1), T(2)};`): those live until the constructor ends in its own
  // body, else as the object does, a variable (extendingParts) or a temporary.
  const std::vector<const Expr*> none;
  std::optional<ExtendingScope> lists;
  if (holdsList(t, at) && !extendingParts.count(addr))
    lists.emplace(*this, none, std::string(), false, 0, addr);
  auto endPart = [&](size_t mark)
  {
    if (built && lists)
      lists->keepInScope();
    destroyPartTemps(mark);
  };
  // A member that nothing initializes, or a base made part by part, is zero from the start where something that runs before
  // its turn may write it: a base's constructor (one that takes the object for the derived class's), an initializer that names
  // `this` (`Early() : ready(this.setUp()) {}`). What that wrote stays, as in C++, where nothing is done at such a member's
  // turn. (Until 2026-12-23 it was zeroed at its turn, silently: the defaults that the base's constructor of Cycles' nodes
  // sets through the members' offsets were lost, and Blender rendered a black cube.) Elsewhere it is zeroed at its turn,
  // beside the stores of the members around it.
  if (!zeroed && !info.isUnion && writtenBeforeTheirTurn(info, inits, at))
  {
    zeroUninitialized(addr, t, inits, at);
    zeroed = true;
  }
  for (auto& [baseDef, index] : info.bases)
  {
    size_t partTemps = statementTemps.size();
    const Ty* bt = info.fieldTypes[index];
    std::string baseAddr = gep(info.name, addr, index);
    const QualifiedName& bn = static_cast<ClassDecl*>(baseDef)->name;
    const FunctionDecl::CtorInit* init = bn.empty() ? nullptr : initFor(bn.last().symbol);
    if (init && (init->isPack || initializerNamesOther(t, *init, bt, at)))
      init = nullptr; // `Holder<0, H>(a)` met first for the base Holder<1, T>: by the type each names
    if (!init)
      init = initializerNamingBase(t, bt, inits, at);
    size_t element = 0;
    const FunctionDecl::CtorInit* packInit = init ? nullptr : packInitializerOf(t, bt, inits, element, at);
    if (packInit)
    {
      // `Many(A... a) : Leaf<A>(a)... {}`: the base of element k from the pattern with element k of
      // the packs it names (until 2026-11-07 a pack of bases was laid out only for `Ts...`).
      withPackElement(packInit->args, element, at, [&]
      {
        if (isLambda(bt) && packInit->args.size() == 1)
          initializeFrom(baseAddr, bt, packInit->args[0], at); // `Ts(ts)...` of closures
        else
          constructInto(baseAddr, bt, packInit->args, at);
      });
    }
    else if (init && isLambda(bt) && init->args.size() == 1)
      withSingleElement(init->args[0], at, [&](Expr* one) { initializeFrom(baseAddr, bt, one, at); }); // `F(f)`: the closure's values, as a member's
    else if (init)
      constructFromInitializer(baseAddr, bt, *init, at);
    else if (hasUserConstructors(static_cast<ClassDecl*>(baseDef)) && !(zeroed && memberwiseDefault(bt, at)))
      defaultConstruct(baseAddr, bt, at);
    else
      initializeMembers(baseAddr, bt, {}, at, false, zeroed);
    endPart(partTemps);
    builtPart(baseAddr, bt);
  }
  storeVptrs(addr, info);
  if (info.isUnion)
  {
    // A union with no member named by a constructor initializer: its member with a default
    // member initializer is the one initialized, as in C++ (`union { int64_t raw = 0; ... }`).
    // The members they name: one at most, as a union holds one ([class.base.init] 5), a member of its own or an anonymous
    // struct or union member whose members they name.
    size_t namedMembers = 0;
    ClassDecl* namedAnonymous = nullptr;
    for (Decl* d : info.fieldDecls)
      if (d->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(d)->name.empty() &&
          initFor(static_cast<VariableDecl*>(d)->name.last().symbol))
        ++namedMembers;
      else if (d->kind == NodeKind::ClassDecl && namesMemberOf(static_cast<ClassDecl*>(d), inits))
      {
        ++namedMembers;
        namedAnonymous = static_cast<ClassDecl*>(d);
      }
    if (namedMembers > 1)
      fail(at, "the constructor initializers of " + types.toString(t, &symbols) + " name " + std::to_string(namedMembers) +
                 " of its members: a union holds one");
    // An anonymous struct whose members they name (OpenTTD's `union ColourBGRA { uint32_t data; struct { uint8_t b, g, r, a;
    // }; }` with `: b(b), g(g), r(r), a(a)`): the member the union holds, at its start, its members initialized as an
    // anonymous member's are, the rest of the union zero. (Until 2026-12-05 those initializers were dropped, silently:
    // every colour of OpenTTD's game was zero, and the game drew its screens black.)
    if (namedAnonymous && namedMembers == 1)
    {
      storeZero(t, addr, at);
      initializeAnonymous(addr, unionMemberType(t, namedAnonymous, at), namedAnonymous, inits, at);
      return;
    }
    bool named = namedMembers != 0;
    // The member a constructor initializer names, at the union's start (UpgradableEntity's
    // `WrappedValue(EntityWithHealth& wrapped) : wrappedEntityWithHealth(&wrapped) {}`).
    if (named)
      for (Decl* d : info.fieldDecls)
        if (d->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(d)->name.empty())
          if (const FunctionDecl::CtorInit* init = initFor(static_cast<VariableDecl*>(d)->name.last().symbol))
          {
            const Ty* ft = unionMemberType(t, d, at);
            if (const BitfieldInfo* bits = bitfieldIn(info, d))
            {
              // `Packed(u32 v) : low(v) {}`: the value's low bits at the union's start, the rest zero (initializeBitfield)
              if (init->args.size() > 1)
                unsupported(at, "a union member initializer of several values");
              std::set<size_t> zeroedUnits;
              initializeBitfield(addr, t, info, static_cast<VariableDecl*>(d), *bits, true, init->args.empty() ? nullptr : init->args[0], zeroedUnits, at);
              break;
            }
            if (isClass(ft))
              constructFromInitializer(addr, ft, *init, at);
            else if (enumConstructs(ft, init->args))
              constructEnum(addr, ft, init->args, at); // a kpp enum's constructor (kovarex, 2026-11-11)
            else if (ft->kind == TyKind::Array)
              initializeArrayMember(addr, ft, *init, at);
            else if (init->args.empty())
              storeZero(ft, addr, at); // `: raw()`: value-initialized
            else if (init->args.size() == 1)
              withSingleElement(init->args[0], at, [&](Expr* one) { initializeFrom(addr, ft, one, at, scalarContext(ft, true)); });
            else
              unsupported(at, "a union member initializer of several values");
            break;
          }
    if (!named)
      for (Decl* d : info.fieldDecls)
        if (d->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(d)->init)
        {
          auto* v = static_cast<VariableDecl*>(d);
          if (const BitfieldInfo* bits = bitfieldIn(info, d))
          {
            // `u32 low : 6 = 45;`: its low bits at the union's start, the rest zero (until 2026-12-01 none was set)
            std::set<size_t> zeroedUnits;
            initializeBitfield(addr, t, info, v, *bits, false, nullptr, zeroedUnits, at);
            break;
          }
          const Ty* ft = unionMemberType(t, d, at);
          if (const Ty* declared = global.typeOfDecl(v); !ft->isReference() && !(declared && declared->isReference()))
            withMemberInitializer(addr, t, v, [&](Expr* value) { initializeFrom(addr, ft, value, v, scalarContext(ft, v->bracedInit)); });
          break;
        }
    return;
  }
  std::set<size_t> zeroedUnits; // the storage units of bit fields, each zeroed at its first member
  for (Decl* d : info.fieldDecls)
  {
    if (d->kind == NodeKind::ClassDecl)
    {
      // An anonymous struct or union member (`union { SharedString sharedStr; LongStr longStr;
      // ... }` with `: longStr{nullptr, 0}`): its members are initialised as the class's own,
      // by the same constructor initializers.
      initializeAnonymous(gep(info.name, addr, fieldIndexOf(info, d)), info.fieldTypes[fieldIndexOf(info, d)], static_cast<ClassDecl*>(d),
                          inits, at, zeroed);
      continue;
    }
    if (d->kind != NodeKind::VariableDecl)
      continue;
    auto* v = static_cast<VariableDecl*>(d);
    size_t partTemps = statementTemps.size();
    const Ty* ft = info.fieldTypes[fieldIndexOf(info, d)];
    const FunctionDecl::CtorInit* init = v->name.empty() ? nullptr : initFor(v->name.last().symbol);
    // (made already, zero, above; one with a destructor is a part to destroy all the same)
    if (zeroed && !init && !v->init && !bitfieldIn(info, d) && !ft->isReference() && !needsDestruction(ft, at) && zeroMakes(ft, at))
      if (const Ty* declared = global.typeOfDecl(v); !declared || !declared->isReference())
        continue;
    std::string fieldAddr = gep(info.name, addr, fieldIndexOf(info, d));
    if (bitfieldIn(info, d))
    {
      if (zeroed)
        zeroedUnits.insert(fieldIndexOf(info, d));
      // The unit's first bit field stands for the unit: each bit field in it is initialised.
      for (Decl* m : unitMembers(info, classDef(t->decl, at), d))
      {
        auto* bv = static_cast<VariableDecl*>(m);
        const FunctionDecl::CtorInit* bitInit = bv->name.empty() ? nullptr : initFor(bv->name.last().symbol);
        if (bitInit && bitInit->args.size() > 1)
          unsupported(at, "this member initializer");
        initializeBitfield(addr, t, info, bv, *bitfieldIn(info, m), bitInit != nullptr, bitInit && bitInit->args.size() == 1 ? bitInit->args[0] : nullptr,
                           zeroedUnits, at);
      }
      continue;
    }
    if (const Ty* declared = global.typeOfDecl(v); ft->isReference() || (declared && declared->isReference()))
    {
      // A reference member: the field holds the address of what it refers to.
      if (!init && v->init)
      {
        withMemberInitializer(addr, t, v, [&](Expr* source) { bindReferenceMember(fieldAddr, ft->isReference() ? ft : declared, source, at); });
        continue;
      }
      Expr* source = init && init->args.size() == 1 ? init->args[0] : nullptr;
      if (!source)
        unsupported(at, "a reference member without an initializer");
      bindReferenceMember(fieldAddr, ft->isReference() ? ft : declared, source, at);
      continue;
    }
    if (init)
    {
      if (isClass(ft))
        constructFromInitializer(fieldAddr, ft, *init, at);
      else if (enumConstructs(ft, init->args))
        constructEnum(fieldAddr, ft, init->args, at); // `made(a, 1)`, `made()`: a kpp enum's constructor (kovarex, 2026-11-11)
      else if (isLambda(ft) && init->args.size() == 1)
        withSingleElement(init->args[0], at, [&](Expr* one) { initializeFrom(fieldAddr, ft, one, at); }); // `f(f)`: the closure's bytes, not its address
      else if (ft->kind == TyKind::Array)
        initializeArrayMember(fieldAddr, ft, *init, at);
      else if (size_t values = expandedCount(init->args, at); values == 0)
        storeZero(ft, fieldAddr, at); // `value()`, `value(forward<Args>(args)...)` with Args empty: value-initialized
      else if (ft->kind == TyKind::Vector && init->braced)
        store(vectorFromList(init->args, ft, at), fieldAddr, ft, at); // `v{x}`: the lanes, the rest zero
      else if (values == 1)
        forEachExpanded(init->args, at, [&](Expr* one)
        {
          // `: buffer(0)` for a pointer: the literal 0, the walk's error at the 0 (design.md, "The core language"), not
          // a second one here at the constructor (initializeFrom stores the null C++ makes).
          if ((ft->kind == TyKind::Pointer || ft->kind == TyKind::MemberPointer) && nullPointerConstant(one))
          {
            initializeFrom(fieldAddr, ft, one, at);
            return;
          }
          // A member initializer is direct-initialization: a class value converts through an
          // explicit conversion operator too (Pair's `second(forward<U2>(second))` with
          // ParsedNoiseExpression's `explicit operator const NoiseExpression*()`).
          Value value = rvalue(one);
          if (isClass(value.ty) && !isClass(ft) && ft->kind != TyKind::Lambda && !ft->isReference())
            value = convert(value, ft, at, true);
          else if (init->braced && valueMakesEnum(ft, one))
            value = convert(value, ft, at, true, ConversionContext::Direct); // `feature{byte}`, as `Feature x{byte}` (initializeFrom)
          store(value, fieldAddr, ft, at);
        }); // `value(first, args...)`, args empty
      else
        unsupported(at, "this member initializer");
    }
    else if (v->init)
      withMemberInitializer(addr, t, v, [&](Expr* value) { initializeFrom(fieldAddr, ft, value, v, scalarContext(ft, v->bracedInit)); });
    else if (zeroed && zeroMakes(ft, at))
      ; // (zero already, above)
    else if (zeroed && isClass(ft) && memberwiseDefault(ft, at))
      initializeMembers(fieldAddr, ft, {}, at, false, true);
    else if (isClass(ft) && (hasUserConstructors(classDef(ft->decl, at)) || classDef(ft->decl, at)->isTypedUnion))
      defaultConstruct(fieldAddr, ft, at); // (a typed union: its first alternative, default-constructed, design.md 8.5)
    else if (isClass(ft))
      initializeMembers(fieldAddr, ft, {}, at);
    else if (ft->kind == TyKind::Array && (needsDestruction(ft, at) || needsConstruction(ft, at))) // elements with constructors or default member initializers
      constructArray(fieldAddr, ft, at);
    else
      storeZero(ft, fieldAddr, at);
    endPart(partTemps);
    builtPart(fieldAddr, ft);
  }
}

auto codegen::Emitter::checkInitializersNamed(const Ty* t, const StructInfo& info, Span<FunctionDecl::CtorInit> inits, Node* at) -> void
{
  // Every constructor initializer names a direct base or a data member, or the constructor
  // delegates (initializeMembers returned before this). One that matched nothing was skipped:
  // `template<class T> D<T>::D(int v) : T(v) {}` default-constructed its base until 2026-11-15.
  for (size_t i = 0; i < inits.size(); ++i)
  {
    const FunctionDecl::CtorInit& init = inits[i];
    if (init.member.empty())
      continue;
    Span<FunctionDecl::CtorInit> one{inits.data + i, 1};
    // (a member a false `when` dropped: its initializer is dropped with it, design.md 19)
    bool named = namesMemberOf(classDef(t->decl, at), one) || absentMemberInit(classDef(t->decl, at), init);
    for (auto& [baseDef, index] : info.bases)
    {
      if (named)
        break;
      const Ty* bt = info.fieldTypes[index];
      size_t element = 0;
      if (init.isPack)
        named = packInitializerOf(t, bt, one, element, at) != nullptr;
      else
      {
        const QualifiedName& bn = static_cast<ClassDecl*>(baseDef)->name;
        named = (!bn.empty() && bn.last().symbol == init.member.last().symbol && !initializerNamesOther(t, init, bt, at)) ||
                initializerClass(t, init, at) == canonicalClass(bt, at);
      }
    }
    if (!named)
      fail(at, "the constructor initializer `" + sym(init.member.last().symbol) + "(...)` names no direct base or data member of " +
                 types.toString(t, &symbols));
  }
}

auto codegen::Emitter::namesMemberOf(ClassDecl* c, Span<FunctionDecl::CtorInit> inits) -> bool
{
  for (Decl* m : c->members)
  {
    if (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.empty() && static_cast<ClassDecl*>(m)->isDefinition)
    {
      if (namesMemberOf(static_cast<ClassDecl*>(m), inits))
        return true;
      continue;
    }
    if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef)) || static_cast<VariableDecl*>(m)->name.empty())
      continue;
    for (const FunctionDecl::CtorInit& init : inits)
      if (!init.member.empty() && init.member.last().symbol == static_cast<VariableDecl*>(m)->name.last().symbol)
        return true;
  }
  return false;
}

auto codegen::Emitter::initializeAnonymous(const std::string& addr, const Ty* t, ClassDecl* c, Span<FunctionDecl::CtorInit> inits, Node* at, bool zeroed) -> void
{
  if (!structFor(t, at).isUnion)
  {
    initializeMembers(addr, t, inits, at, false, zeroed);
    return;
  }
  if (!zeroed)
    storeZero(t, addr, at);
  Decl* chosen = nullptr;
  for (Decl* m : c->members)
    if (((m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef))) ||
         (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.empty() && static_cast<ClassDecl*>(m)->isDefinition)) &&
        !chosen)
    {
      if (m->kind == NodeKind::ClassDecl ? namesMemberOf(static_cast<ClassDecl*>(m), inits) : false)
        chosen = m;
      else if (m->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(m)->name.empty())
        for (const FunctionDecl::CtorInit& init : inits)
          if (!init.member.empty() && init.member.last().symbol == static_cast<VariableDecl*>(m)->name.last().symbol)
            chosen = m;
    }
  if (!chosen)
    for (Decl* m : c->members)
      if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)) && static_cast<VariableDecl*>(m)->init && !chosen)
        chosen = m;
  if (!chosen)
    return;
  const Ty* mt = unionMemberType(t, chosen, at);
  if (chosen->kind == NodeKind::ClassDecl)
  {
    initializeAnonymous(addr, mt, static_cast<ClassDecl*>(chosen), inits, at); // a struct inside the union, at its start
    return;
  }
  auto* v = static_cast<VariableDecl*>(chosen);
  const FunctionDecl::CtorInit* init = nullptr;
  for (const FunctionDecl::CtorInit& i : inits)
    if (!i.member.empty() && i.member.last().symbol == v->name.last().symbol)
      init = &i;
  if (v->bitfield)
  {
    // `Subset(u32 bits) : childBits(bits) {}`, `u32 low : 6 = 3;`: the value's low bits at the union's start (its
    // layout's place for the field), the rest of it zero. (Until 2026-12-01 a union's layout had no bit-field places.)
    const BitfieldInfo* place = bitfieldIn(structFor(t, at), v);
    if (!place)
      unsupported(at, "a bit field of an anonymous union initialised by a constructor");
    BitfieldInfo bits = *place;
    const Ty* memberTy = types.unqualified(types.stripRef(mt));
    auto store = [&](Expr* e, Node* where)
    {
      if (!e)
        return; // (no default member initializer: zero)
      if (e->kind == NodeKind::BraceInitExpr)
      {
        auto* list = static_cast<BraceInitExpr*>(e);
        if (list->args.empty())
          return; // `{}`: zero, as the union already is
        if (list->args.size() != 1)
          unsupported(where, "a bit field initialised with a list of several values");
        e = list->args[0];
      }
      storeBitfield(convert(rvalue(e), memberTy, where), addr, bits, where);
    };
    if (!init)
      withMemberInitializer(addr, t, v, [&](Expr* value) { store(value, v); });
    else if (size_t values = expandedCount(init->args, at); values == 1)
      forEachExpanded(init->args, at, [&](Expr* one) { store(one, at); });
    else if (values != 0)
      unsupported(at, "this member initializer");
    return;
  }
  if (const Ty* declared = global.typeOfDecl(v); mt->isReference() || (declared && declared->isReference()))
    unsupported(at, "a reference member of an anonymous union");
  if (!init)
  {
    withMemberInitializer(addr, t, v, [&](Expr* value) { initializeFrom(addr, mt, value, v, scalarContext(mt, v->bracedInit)); });
    return;
  }
  if (isClass(mt))
    constructFromInitializer(addr, mt, *init, at);
  else if (enumConstructs(mt, init->args))
    constructEnum(addr, mt, init->args, at); // a kpp enum's constructor (kovarex, 2026-11-11)
  else if (mt->kind == TyKind::Array)
    initializeArrayMember(addr, mt, *init, at);
  else if (size_t values = expandedCount(init->args, at); values == 0)
    storeZero(mt, addr, at);
  else if (values == 1)
    forEachExpanded(init->args, at, [&](Expr* one) { initializeFrom(addr, mt, one, at, scalarContext(mt, true)); });
  else
    unsupported(at, "this member initializer");
}

auto codegen::Emitter::unionMemberType(const Ty* t, Decl* m, Node* at) -> const Ty*
{
  const Ty* key = canonicalClass(t, at);
  if (m->kind == NodeKind::VariableDecl)
    return global.typeOfDeclIn(m, global.classArgsOf(key));
  return types.classType(m, key->args);
}

auto codegen::Emitter::listConvertsTo(FunctionDecl* ctor, BraceInitExpr* list, const Ty* t, Node* at) -> bool
{
  TemplateArgs classArgs = global.classArgsOf(canonicalClass(t, at));
  ArgsScope scope(*this, &classArgs);
  const Ty* pt = declType(ctor->params[0]);
  pt = pt ? types.unqualified(types.stripRef(pt)) : nullptr;
  if (!pt || pt->args.empty())
    return true;
  const Ty* element = pt->args[0];
  for (Expr* a : list->args)
  {
    // A list as an element (`Vector<ID> ids{{ID(1), ID(2), ID(3)}}`): one only when the element
    // type is list-initialized from it; otherwise the list is the InitializerList itself, the
    // argument of the second phase.
    if (a && a->kind == NodeKind::BraceInitExpr && !types.isDependent(element))
      if (const Ty* inner = braceListType(a, global.initializerListDecl(), types); inner && !global.converts(inner, element))
        return false;
    if (!a || a->kind == NodeKind::BraceInitExpr || isPackExpansion(a) || !a->ty || !a->ty->isKnown())
      continue;
    const Ty* at = withCurrentArgs(a->ty);
    if (types.isDependent(at) || types.isDependent(element))
      continue;
    if (!global.converts(argumentType(a, at, types), element))
      return false;
  }
  return true;
}

auto codegen::Emitter::initializerListConstructor(ClassDecl* c, const Ty* t, Node* at) -> FunctionDecl*
{
  TemplateArgs classArgs = global.classArgsOf(canonicalClass(t, at));
  ArgsScope scope(*this, &classArgs);
  for (Decl* m : c->members)
  {
    if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Constructor) || (m->flags & DF_Delete))
      continue;
    auto* f = static_cast<FunctionDecl*>(m);
    if (f->params.empty() || !f->templateParams.empty())
      continue;
    bool othersDefaulted = true;
    for (size_t i = 1; i < f->params.size(); ++i)
      othersDefaulted = othersDefaulted && static_cast<ParamDecl*>(f->params[i])->defaultValue != nullptr;
    if (!othersDefaulted)
      continue;
    const Ty* pt = declType(f->params[0]);
    if (pt && isInitializerListType(types.stripRef(pt)))
      return f;
  }
  return nullptr;
}

auto codegen::Emitter::listConstructorInto(const std::string& addr, const Ty* t, BraceInitExpr* list, Span<Expr*> args, Node* at) -> bool
{
  const Ty* listTy = braceListType(list, global.initializerListDecl(), types);
  if (!listTy)
  {
    // (elements of no known type: the first InitializerList constructor they convert to, as before 2026-12-02)
    FunctionDecl* ctor = initializerListConstructor(classDef(t->decl, at), t, at);
    if (!ctor || !listConvertsTo(ctor, list, t, at))
      return false;
    TemplateArgs classArgs = global.classArgsOf(canonicalClass(t, at));
    callFunction(ctor, classArgs, canonicalClass(t, at), addr, "", args, at);
    return true;
  }
  const Ty* cls = canonicalClass(t, at);
  const Ty* inheritedFrom = nullptr;
  bool ambiguous = false;
  FunctionDecl* ctor = global.chooseListConstructor(cls, listTy, &inheritedFrom, &ambiguous);
  if (ambiguous)
    fail(at, "the list initializing " + types.toString(t, &symbols) + " is taken as well by more than one of its InitializerList constructors (ambiguous)");
  if (!ctor)
    return false;
  if (inheritedFrom)
  {
    // One the class inherits (`using Base::Base;`): that base built from the list, whose own list-initialization chooses the
    // same constructor, the class's own members from their defaults, as constructInto builds a base's constructor's.
    UsingNameDecl* through = global.inheritingDeclaration(cls, inheritedFrom);
    if (!through)
      unsupported(at, "constructing " + types.toString(t, &symbols) + " by an InitializerList constructor it inherits through no using-declaration found");
    if (std::string denied = global.checkConstructorAccess(ctor, implicitConstructionOf ? implicitConstructionOf : typingContext(),
                                                           implicitConstructionOf ? implicitConstructionOf : at,
                                                           implicitConstructionOf ? implicitConstructionTy : currentClassTy, cls);
        !denied.empty())
      error(at, denied);
    FunctionDecl::CtorInit init{};
    init.member = through->name;
    init.member.parts.count -= 1;
    init.args = args;
    initializeMembers(addr, t, Span<FunctionDecl::CtorInit>{&init, 1}, at);
    return true;
  }
  TemplateArgs ctorArgs = global.classArgsOf(cls);
  if (!ctor->templateParams.empty())
    global.deduceArgs(ctor, {listTy}, ctorArgs); // `template<class O> Pair(InitializerList<O>)`: O from the elements
  callFunction(ctor, ctorArgs, cls, addr, "", args, at);
  return true;
}

auto codegen::Emitter::directInitialize(const std::string& addr, const Ty* t, Span<Expr*> args, bool braced, Node* at, bool listElements) -> void
{
  if (braced && isInitializerListType(types.unqualified(t)))
  {
    // `InitializerList<TestCase>{{...}, {...}}` (a range-for's range in the tests): the list
    // over its elements' array, which lives as long as the object made here does.
    if (!listElements && args.size() == 1 && args[0] && args[0]->kind == NodeKind::BraceInitExpr && !static_cast<BraceInitExpr*>(args[0])->text)
    {
      initializerListTemporary(types.unqualified(t), static_cast<BraceInitExpr*>(args[0]), at, addr);
      return;
    }
    BraceInitExpr list{};
    list.kind = NodeKind::BraceInitExpr;
    list.token = at ? at->token : 0;
    list.args = args;
    initializerListTemporary(types.unqualified(t), &list, at, addr);
    return;
  }
  Expr* arg = args.size() == 1 && !braced ? args[0] : nullptr;
  const Ty* argTy = arg && arg->ty && arg->ty->isKnown() ? withCurrentArgs(types.unqualified(types.stripRef(arg->ty))) : nullptr;
  if (argTy && isClass(argTy) && !types.isDependent(argTy) && classKey(argTy) != classKey(t) && !isOrDerivesFrom(argTy, t, at) &&
      !constructorFor(t, args, at) && !global.converts(argumentType(arg, arg->ty, types), types.unqualified(t)))
  {
    // The operator gives the class (`operator AchievementId()`) or a reference to it (`operator
    // const Constant&()`): either way the copy or move constructor's argument.
    const Ty* value = types.unqualified(t);
    const Ty* reference = types.lref(types.qualified(value, true, false));
    const Ty* target = conversionOperator(argTy, value, at, nullptr, true) ? value : conversionOperator(argTy, reference, at, nullptr, true) ? reference : nullptr;
    // (one giving the class itself, a prvalue, builds the object where it is: constructInto, C++17's guaranteed
    // elision; until 2026-11-08 `A x(kb);` with `explicit operator A() const` moved a temporary into x)
    if (target && target == value && returnsInMemory(value))
    {
      constructInto(addr, t, args, at, listElements);
      return;
    }
    if (target)
    {
      constructFromConversion(addr, value, arg, true, at);
      return;
    }
  }
  constructInto(addr, t, args, at, listElements);
}

auto codegen::Emitter::constructInto(const std::string& addr, const Ty* t, Span<Expr*> args, Node* at, bool listElements, bool copyInit) -> void
{
  bool fromList = std::exchange(pendingList, false); // (a list-initialization's elements, pendingList)
  ClassDecl* c = classDef(t->decl, at);
  if (args.empty())
  {
    defaultConstruct(addr, t, at);
    return;
  }
  std::optional<ConstructingScope> guard;
  if (args.size() == 1)
  {
    const Ty* key = canonicalClass(t, at);
    for (auto& [k, a] : constructing)
      if (k == key && a == args[0])
        unsupported(at, "converting " + (args[0]->ty ? types.toString(args[0]->ty, &symbols) : std::string("a value")) + " to " +
                            types.toString(key, &symbols) + ": the constructor chosen needs the same conversion for its own parameter");
    guard.emplace(constructing, key, args[0]);
  }
  // (`return {{a, b}};` for an Optional<Pair<int, int>>: the inner list, one element of the
  // outer one, is an argument of a constructor, not the class's own list again; nor is the
  // one value of `{.effectTexture = {bitmap}}`, which is the designated member's; nor is an
  // aggregate's one element (`H h{{{2}, {3}}}`: its first member's list, as C++ has it; D,
  // 2026-11-05: it was H's own list again, `{3}` went to H's second member, and `H a{{{2}}}`
  // was unwrapped down to `2`).)
  if (args.size() == 1 && args[0]->kind == NodeKind::BraceInitExpr && !static_cast<BraceInitExpr*>(args[0])->text && !(listElements && hasUserConstructors(c)) &&
      !(listElements && !pendingDesignators.empty()) && !(listElements && !hasUserConstructors(c) && !c->isTypedUnion))
  {
    // `T x{y}` with y a T, or of a class derived from T: a copy or a move of y, before any
    // initializer-list constructor (C++ DR 1467): `[names{::move(names)}]` moves the Vector.
    auto* list = static_cast<BraceInitExpr*>(args[0]);
    if (list->args.size() == 1 && list->designators.empty() && list->args[0]->kind != NodeKind::BraceInitExpr && list->args[0]->ty)
    {
      const Ty* et = withCurrentArgs(types.stripRef(list->args[0]->ty));
      std::vector<std::pair<std::string, uint32_t>> path;
      if (et && isClass(et) && !types.isDependent(et) &&
          (canonicalClass(et, at) == canonicalClass(t, at) || basePath(et, t, path, at)))
      {
        constructInto(addr, t, list->args, at);
        return;
      }
    }
    // `Vector<Item> items = {}` of a class with a default constructor: value-initialisation (C++
    // [dcl.init.list] 3.5), not the InitializerList constructor, whose body copies elements (a
    // Vector of a move-only class: CommandProcessor's `Vector<SavedSpecialItemReference> ... = {}`).
    bool valueInitialised = list->args.empty() && findConstructor(t, {}, at);
    if (!valueInitialised && listConstructorInto(addr, t, list, args, at))
      return; // `Vector<int> v = {1, 2, 3}`, `Poly p({1, 2, 3, 4})`: the list as one InitializerList argument
    pendingDesignators = static_cast<BraceInitExpr*>(args[0])->designators;
    pendingList = true;
    constructInto(addr, t, static_cast<BraceInitExpr*>(args[0])->args, at, true);
    return;
  }
  Span<uint32_t> designators = pendingDesignators;
  pendingDesignators = {};
  // `T a(T{})`, `T b(make())`, `new T(T(5))`, a member initializer `t(T())`, `T c{T{}}`: a prvalue of
  // the class itself makes the object in place, with no copy or move (C++17 [dcl.init] 17.6.1), as
  // `T d = T{};` does (initializeFrom builds a T(...) and a call's result in the object itself).
  // Until 2026-11-05 the object was moved from a temporary, a silent wrong value where the move
  // constructor does more than move (thread D's spec language/direct_initialization_from_prvalue_is_in_place).
  if (args.size() == 1 && args[0] && args[0]->kind != NodeKind::BraceInitExpr && !isPackExpansion(args[0]) && args[0]->ty &&
      !args[0]->ty->isReference() && !isLvalueExpression(args[0]))
    if (const Ty* from = withCurrentArgs(types.unqualified(args[0]->ty));
        from && isClass(from) && !types.isDependent(from) && canonicalClass(from, at) == canonicalClass(t, at))
    {
      initializeFrom(addr, t, args[0], at);
      return;
    }
  // `U(U::Text, x)`, `U u(U::Where, 1, 2)`, `return U(U::Comment, s)`: a tag first names the
  // alternative, the rest build it (its value, or its constructor's arguments), whichever others
  // share its type, and nothing else is built first (design.md 8.5, decided by kovarex 2026-10-31).
  // (the tag's enum by its declaration: a class template's instance has a Tag type of its own, which was no
  // tagType(c), and `Holder<Tracked>(Holder<Tracked>::Value, 4)` was a list of the tag and the first alternative's
  // value, Tracked's constructor never run: kpp/typed_union_template_from_tag_and_value)
  if (c->isTypedUnion && !args.empty() && args[0]->ty && isTagOf(c, args[0]->ty) &&
      !ownConstructorTakes(c, t, args, at)) // (`InputAction(type, input, false)`: the union's own constructor of a tag read at run time)
  {
    std::optional<int64_t> index = constantTag(c, args[0]);
    if (!index || *index < 0 || size_t(*index) >= c->alternatives.size())
      fail(args[0], "the tag constructing the typed union " + writtenName(c) + " is no constant one of its alternatives");
    constructTypedUnion(c, t, addr, at, [&]
    {
      if (args.size() == 2 && isPackExpansion(args[1]))
      {
        // `U(U::Tag::X, forward<A>(a)...)` (a union enum class's creator, design.md 8.5): of one element, the
        // alternative built from it as from a value; of none, default-built; of more, its constructor's arguments.
        Expr* pattern = static_cast<UnaryExpr*>(args[1])->operand;
        size_t count = 0;
        forEachPackElement(pattern, at, [&](size_t) { ++count; });
        if (count <= 1)
        {
          bool built = false;
          forEachPackElement(pattern, at, [&](size_t) { constructAlternative(c, t, addr, size_t(*index), pattern, at); built = true; });
          if (!built)
            constructAlternative(c, t, addr, size_t(*index), nullptr, at);
          return;
        }
      }
      if (args.size() <= 2 && !(args.size() == 2 && isPackExpansion(args[1])))
        constructAlternative(c, t, addr, size_t(*index), args.size() == 2 ? args[1] : nullptr, at);
      else
      {
        setTag(c, t, addr, c->alternatives.size(), at); // (holding none meanwhile: constructAlternative)
        constructInto(placeForAlternative(c, t, addr, size_t(*index), at), alternativeType(c, t, size_t(*index), at),
                      Span<Expr*>{args.data + 1, uint32_t(args.size() - 1)}, at);
        builtAlternative(c, t, size_t(*index), at);
        setTag(c, t, addr, size_t(*index), at);
      }
    });
    return;
  }
  if (c->isTypedUnion && args.size() == 1 && args[0]->ty && args[0]->ty->isKnown() && !isPackExpansion(args[0]) && // an expansion: its element, below
      !ownConstructorTakes(c, t, args, at) && // (`InputAction(input)`: the union's own constructor, below)
      !(isClass(types.stripRef(args[0]->ty)) && conversionOperator(types.unqualified(types.stripRef(args[0]->ty)), t, at)))
  {
    // `Shape a(s)`, `Shape(7)`, a member initializer `shape(s)`, `new (slot) Shape(x)`: as
    // copy-initialization, a value of the union itself copies or moves it, any other the
    // alternative of its type (design.md 8.5).
    const Ty* argTy = types.stripRef(args[0]->ty);
    if (!(isClass(argTy) && classKey(argTy) == classKey(t)))
    {
      constructTypedUnion(c, t, addr, at, [&] { constructAlternative(c, t, addr, alternativeForValue(c, t, args[0]->ty, at), args[0], at); });
      return;
    }
    initializeFrom(addr, t, args[0], at);
    return;
  }
  // `T(input, forward<Args>(args)...)` of no Args: the arguments without the empty expansion, so that one value whose
  // class converts to T takes that conversion, not T's members (until 2026-11-20 DeserialiserHelper::loadIndirect's
  // `T(input)` of a struct the game's Deserialiser converts to was its member-wise construction from the Deserialiser).
  if (args.size() > 1)
  {
    std::vector<Expr*> kept;
    for (Expr* a : args)
      if (!(a && isPackExpansion(a) && packElementCount(static_cast<UnaryExpr*>(a)->operand, at) == 0))
        kept.push_back(a);
    if (kept.size() < args.size())
    {
      constructInto(addr, t, Span<Expr*>{kept.data(), uint32_t(kept.size())}, at, listElements, copyInit);
      return;
    }
  }
  // `using Base::Base;`: the base's constructors, when none of the class's own takes the
  // arguments (a copy stays a copy).
  bool copyLike = args.size() == 1 && args[0]->ty && isClass(types.stripRef(args[0]->ty)) && classKey(types.stripRef(args[0]->ty)) == classKey(t);
  // (A value whose class converts to t itself takes that conversion: `return connector;` for a
  // SignalID through SignalIDConnector's `operator SignalID()`, not a base's constructors.)
  // (the value as it is, an lvalue or an rvalue: `operator T() &&` converts a temporary only)
  auto valueObject = [&](Expr* e) {
    const Ty* a = argumentType(e, e->ty, types);
    return a && !a->isReference() && isClass(a) ? types.rref(a) : a;
  };
  // A list's one element of a class that is not t nor derived from it initializes an aggregate t's first member, as any
  // other element does ([dcl.init.list] 3.2, 3.4), whatever the class converts to: `S s{x};` of an X with `operator S()` and
  // `operator i32()` is S's i32 member made from x (until 2026-12-14 x's S, silently, and `S s{x};` of an X with only
  // `operator S()`, which C++ refuses, its S).
  bool aggregateElement = fromList && args.size() == 1 && !copyLike && args[0]->ty && isClass(types.stripRef(args[0]->ty)) &&
                          !types.isDependent(types.stripRef(args[0]->ty)) && !hasUserConstructors(c) &&
                          global.aggregateClass(withCurrentArgs(types.unqualified(t))) == std::optional<bool>(true) &&
                          !isOrDerivesFrom(withCurrentArgs(types.unqualified(types.stripRef(args[0]->ty))), t, at);
  bool converts = args.size() == 1 && !copyLike && !aggregateElement && args[0]->ty && isClass(types.stripRef(args[0]->ty)) &&
                  !types.isDependent(types.stripRef(args[0]->ty)) && conversionOperator(valueObject(args[0]), t, at, nullptr, !copyInit);
  // (a direct-initialization's an explicit one too, `A x(b);` with `explicit operator A()`, as clang and g++ take it;
  // a list's as well, as clang does, where g++ takes none for `A x = {b};`)
  if (!copyLike && !converts && (!hasUserConstructors(c) || !constructorFor(t, args, at, copyInit)))
    if (std::optional<QualifiedName> base = inheritedConstructorBase(c, t, args, at, copyInit))
    {
      // Inherited constructors: the arguments build that base, everything else is default.
      FunctionDecl::CtorInit init{};
      init.member = *base;
      init.args = args;
      initializeMembers(addr, t, Span<FunctionDecl::CtorInit>{&init, 1}, at);
      return;
    }
  if (args.size() == 1 && isPackExpansion(args[0]))
  {
    // `T(forward<Args>(args)...)`: the elements are the arguments. With one element the
    // constructor choice (copy, move, converting) sees that element's type; several elements
    // of a class without constructors fill its fields in order; otherwise the constructor
    // call below expands the pack itself.
    Expr* pattern = static_cast<UnaryExpr*>(args[0])->operand;
    size_t count = packElementCount(pattern, at);
    if (count == 0)
    {
      defaultConstruct(addr, t, at);
      return;
    }
    if (count == 1)
    {
      forEachPackElement(pattern, at, [&](size_t)
      {
        Expr* one = pattern;
        constructInto(addr, t, Span<Expr*>{&one, 1}, at);
      });
      return;
    }
    if (!constructorsTake(c, t, args, at, copyInit))
    {
      // An aggregate (or a struct no constructor of which takes them, design.md 30): the elements go to its parts as a
      // brace list's values do.
      storeZero(t, addr, at);
      initializeFromExpansion(addr, t, args, at);
      return;
    }
  }
  const Ty* firstTy = args.size() == 1 ? args[0]->ty : nullptr;
  // (A copy-initialization's: no explicit one, `B4 x = 11LL;` takes `implicit B4(int)` over `B4(bool)`;
  // until 2026-11-08 it took the best of all, which the checker had refused.)
  // (`Pos{.y = 2}` of a struct with constructors: its members, which no constructor takes by name, design.md 30)
  bool designated = false;
  for (uint32_t d : designators)
    designated = designated || d != UINT32_MAX;
  bool ambiguous = false;
  FunctionDecl* ctor = designated && memberwiseBesideConstructors(c) ? nullptr : constructorFor(t, args, at, copyInit, &ambiguous);
  if (ctor && firstTy && isClass(types.stripRef(firstTy)) && classKey(firstTy) == classKey(t))
  {
    // The same class: a copy or a move, below (constructFrom), unless the chosen constructor is a template that takes the
    // object better than the copy and move constructors (a converting one, deleted or not, reached through a conversion of the
    // class, loses to them: `Ref(const int&&) = delete` beside Ref's `operator const int&()`;
    // `ConvertingElement(const Tree&, uint32_t index = 0)` beside Tree's converting template).
    TemplateArgs templateArgs;
    if (ctor->templateParams.empty() || !constructorTakingObject(t, argumentType(args[0], withCurrentArgs(firstTy), types), at, copyInit, templateArgs))
      ctor = nullptr;
  }
  if (ctor && ambiguous && !converts)
  {
    std::string given;
    for (const Ty* a : argTypesOf(args))
      given += (given.empty() ? "" : ", ") + (a ? types.toString(a, &symbols) : std::string("?"));
    // (it goes on with the first of them: the checker reports the same where it types the construction, in an instance once this
    // emission named it, and the instances the rest of the function names are checked then too)
    failAndGoOn(at, "the construction of " + types.toString(t, &symbols) + " from (" + given + ") " + std::string(ambiguousConstruction));
  }
  if (firstTy && isClass(types.stripRef(firstTy)) && classKey(firstTy) != classKey(t) && ((ctor && !ctor->params.empty()) || converts))
  {
    const Ty* pt = nullptr;
    if (ctor && !ctor->params.empty())
    {
      TemplateArgs classArgs = global.classArgsOf(canonicalClass(t, at));
      ArgsScope scope(*this, &classArgs);
      pt = declType(ctor->params[0]);
    }
    // (a copy or move constructor of its own: no template, its one argument bound to a reference to the class itself)
    bool copies = ctor && ctor->templateParams.empty() && pt && pt->isReference() && isClass(types.stripRef(pt)) && classKey(types.stripRef(pt)) == classKey(t);
    // A copy-initialization's converting constructor takes no user-defined conversion of its
    // argument ([over.best.ics] 4): `A x = b;` with `A(int)` beside b's `operator int()` and
    // `operator A()` is the conversion function's, never b made an int (until 2026-11-08 two
    // conversions, the constructor's). A direct- or list-initialization takes the conversion function
    // as well over a constructor that needs a user-defined conversion of b (CWG2327, as clang and g++
    // do: the function's object an exact match): `A x(b);`, `A x{b};`, `A x = {b};` (until 2026-11-08
    // A(char) called through b's `operator char()`; g++ calls `A x = {b};` ambiguous).
    bool secondConversion = false;
    if (converts)
    {
      const Ty* p = pt ? types.unqualified(types.stripRef(pt)) : nullptr;
      const Ty* a = withCurrentArgs(types.unqualified(types.stripRef(firstTy)));
      std::vector<std::pair<std::string, uint32_t>> through;
      secondConversion = !types.isDependent(a) && !(p && isClass(p) && (classKey(p) == classKey(a) || basePath(a, p, through, at)));
    }
    if (copies || secondConversion)
    {
      // The copy constructor, chosen for a value of another class: that class converts to t
      // first (a base, or its conversion operator), the constructor is not called with it.
      std::vector<std::pair<std::string, uint32_t>> path;
      const Ty* fromTy = withCurrentArgs(types.stripRef(firstTy));
      if (!types.isDependent(fromTy) && !basePath(types.unqualified(fromTy), t, path, at))
        constructFromConversion(addr, t, args[0], !copyInit, at);
      else
        constructFromValue(addr, rvalue(args[0]), args[0], t, at);
      return;
    }
  }
  if (ctor && (ctor->flags & DF_Delete))
    unsupported(at, "constructing " + types.toString(t, &symbols) + " with a deleted constructor (copying a move-only object?)");
  if (ctor)
  {
    TemplateArgs ctorArgs = global.classArgsOf(canonicalClass(t, at));
    if (!ctor->templateParams.empty())
      global.deduceArgs(ctor, argTypesOf(args), ctorArgs); // `template<typename F> Function(F)`: F from the argument
    callFunction(ctor, ctorArgs, canonicalClass(t, at), addr, "", args, at);
    return;
  }
  if (args.size() == 1 && firstTy && isClass(types.stripRef(firstTy)) && classKey(firstTy) != classKey(t))
  {
    // A value of a class derived from t, no constructor of t taking it as written (t's copy
    // and move constructors are implicit, or t is an aggregate): its t part, copied or moved
    // (`Name(const Name& n) : Text(n)`, `: Plain(d)`).
    std::vector<std::pair<std::string, uint32_t>> path;
    if (const Ty* from = withCurrentArgs(types.unqualified(types.stripRef(firstTy))); !types.isDependent(from) && basePath(from, t, path, at))
    {
      constructFromValue(addr, rvalue(args[0]), args[0], t, at);
      return;
    }
  }
  if (args.size() == 1 && !aggregateElement && firstTy && isClass(types.stripRef(firstTy)) && classKey(firstTy) != classKey(t) &&
      conversionOperator(types.stripRef(firstTy), t, at))
  {
    // No constructor of t takes the value, its class converts to t: `ProtoID copy = connector;`
    // and `h.chosen = connector;` through IDConnector's `implicit operator IDType()`.
    constructFromConversion(addr, t, args[0], false, at);
    return;
  }
  if (args.size() == 1 && firstTy && isClass(types.stripRef(firstTy)) && classKey(firstTy) == classKey(t))
  {
    if (args[0]->kind == NodeKind::CallExpr && !firstTy->isReference())
    {
      // `: simulations(loadSimulations(input))`: the result built in the object itself (C++17),
      // as `T x = f();` is; a Map moved bitwise afterwards kept its header pointing at the dead
      // temporary.
      Value v = callValue(static_cast<CallExpr*>(args[0]), addr);
      if (isClass(v.ty) && v.text != addr)
        constructFromValue(addr, v, args[0], t, at);
      return;
    }
    constructFromValue(addr, rvalue(args[0]), args[0], t, at);
    return;
  }
  if (!hasUserConstructors(c) || (memberwiseBesideConstructors(c) && (designated || !constructorsTake(c, t, args, at, copyInit))))
  {
    // An aggregate: the values fill the fields in order; the fields left over get their
    // default member initializers (or default construction), as in C++. So do a struct's where no constructor it
    // declares takes them (ctor is null here: design.md 30, kovarex 2026-11-18; in C++ any constructor makes it no aggregate).
    const StructInfo& info = structFor(t, at);
    // `Item {load, ifNoPrototype, ::forward<Args>(args)...}` with Args empty: the expansion of an
    // empty pack is no value (InstanceLoader::registerLoader).
    std::vector<Expr*> values;
    bool expanded = false, elements = false;
    for (Expr* a : args)
    {
      if (!isPackExpansion(a))
      {
        values.push_back(a);
        continue;
      }
      expanded = true;
      elements = elements || expandedCount(Span<Expr*>{&a, 1}, at) != 0;
    }
    if (elements)
    {
      if (designated)
        unsupported(at, "a pack expanded beside designated values");
      storeZero(t, addr, at);
      initializeFromExpansion(addr, t, args, at); // `{7, values...}`
      return;
    }
    if (expanded)
      args = Span<Expr*>{values.data(), uint32_t(values.size())};
    storeZero(t, addr, at);
    storeVptrs(addr, info);
    if (info.isUnion && designators.empty() && args.size() == 1 && !info.fieldDecls.empty())
    {
      // `{nullptr}` for a union: its first member, at the union's start (Lua's TValue's Value); a bit field's low bits
      // there, the rest zero (`Packed{70}` of `u32 low : 6` is 6: its whole storage unit was 70 until 2026-12-01).
      if (const BitfieldInfo* bits = bitfieldIn(info, info.fieldDecls[0]))
      {
        std::set<size_t> zeroed{0}; // (the union is zero already)
        initializeBitfield(addr, t, info, static_cast<VariableDecl*>(info.fieldDecls[0]), *bits, true, args[0], zeroed, at);
        return;
      }
      initializeFrom(addr, unionMemberType(t, info.fieldDecls[0], at), args[0], at);
      return;
    }
    // C++17 aggregate init: base sub-objects consume the first args, then data members; each part
    // made is destroyed if a later one's initializer throws (InlineParts). A list that names members has no value for a
    // base ([dcl.init.aggr] 3.1), which stayed zero, its constructor uncalled, until 2026-12-22, silently.
    InlineParts parts(*this, at);
    size_t argIdx = 0;
    if (!info.bases.empty())
    {
      for (auto& [baseDef, baseFieldIdx] : info.bases)
      {
        std::string baseAddr = gep(info.name, addr, baseFieldIdx);
        const Ty* bt = info.fieldTypes[baseFieldIdx];
        if (!designators.empty())
        {
          if (!needsConstruction(bt, at))
            continue;
          defaultConstruct(baseAddr, bt, at);
        }
        else if (argIdx < args.size() && !initializesWhole(bt, args[argIdx], at))
        {
          // (a base's braces elided: `Der2 d{1, 2, 3}` over `struct Base2 { int u; int v; }` and
          // its own `int w` gives the base 1 and 2, as C++ does)
          size_t take = std::max<size_t>(1, elidedValues(bt, args, argIdx, at));
          initializeFromElided(baseAddr, bt, Span<Expr*>{args.begin() + argIdx, uint32_t(take)}, at);
          argIdx += take;
        }
        else if (argIdx < args.size())
          initializeFrom(baseAddr, bt, args[argIdx++], at);
        else if (needsConstruction(bt, at))
          defaultConstruct(baseAddr, bt, at); // a base no value is for: value-initialized, as from `{}` (D, 2026-11-05: it stayed zero)
        else
          continue;
        parts.built(baseAddr, bt);
      }
      storeVptrs(addr, info); // the bases built pointed it at theirs
    }
    // The members the values go to (aggregateMembers).
    std::vector<Decl*> members = aggregateMembers(info, c);
    // Which value goes to which member: in order, or by name for `.x = 1` designators.
    std::vector<Expr*> valueOf(members.size(), nullptr);
    std::vector<std::vector<Expr*>> elided(members.size()); // a member's values without their braces (an array's, an aggregate's)
    // The values whose designators name members of an anonymous struct or union among them, which initialize that one as a
    // list of its own ([dcl.init.aggr] 4.1): `R r{.buffer = {b}, .count = 1};` of `struct R { union { Buffer buffer; Image
    // image; }; i32 count; };`.
    struct Within
    {
      std::vector<Expr*> args;
      std::vector<uint32_t> designators;
      BraceInitExpr list{};
    };
    std::map<size_t, Within> within;
    size_t next = 0;
    for (size_t k = argIdx; k < args.size(); ++k)
    {
      uint32_t designator = k < designators.size() ? designators[k] : UINT32_MAX;
      if (designator != UINT32_MAX)
      {
        size_t found = members.size();
        for (size_t j = 0; j < members.size(); ++j)
          if (members[j]->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(members[j])->name.empty() &&
              static_cast<VariableDecl*>(members[j])->name.last().symbol == designator)
            found = j;
        for (size_t j = 0; j < members.size() && found == members.size(); ++j)
          if (members[j]->kind == NodeKind::ClassDecl && findFieldByName(types.classType(members[j], canonicalClass(t, at)->args), designator, at))
            found = j;
        // (the checker's errors, checkDesignatedElements; at the value, so that this one is not shown beside them)
        if (found == members.size())
          fail(args[k] ? static_cast<Node*>(args[k]) : at, "a designator naming no member of " + writtenName(c) + " (" + sym(designator) + ")");
        if (valueOf[found] || !elided[found].empty())
          fail(args[k] ? static_cast<Node*>(args[k]) : at, "the member " + sym(designator) + " of " + writtenName(c) + " is given a value twice in one list: name it once");
        if (info.isUnion && k > argIdx && !within.count(found))
          fail(args[k] ? static_cast<Node*>(args[k]) : at, "a second value for " + writtenName(c) + ", a union, which holds one of its members (" + sym(designator) + ")");
        if (members[found]->kind == NodeKind::ClassDecl)
        {
          within[found].args.push_back(args[k]);
          within[found].designators.push_back(designator);
        }
        else
          valueOf[found] = args[k];
        next = found + 1;
        continue;
      }
      if (next >= valueOf.size())
      {
        // More values than members: the checker's error where it types them (checkAggregateElements), shown once. Until
        // 2026-12-02 a class without members took any values here, never evaluated (`Empty e(bump());`).
        uint32_t first = at ? at->token : 0, last = first;
        for (Expr* a : args)
          if (a)
            forEachNode(a, [&](Node* n) { first = std::min(first, n->token); last = std::max(last, n->token); });
        fail(at, "more values than " + writtenName(c) + " has members",
             !(at && currentFile && global.checkerErrorIn(checkerChecked) && global.checkerErrorWithin(currentFile, first, last + 1)));
      }
      if (args[k] && args[k]->kind == NodeKind::DefaultArgumentExpr)
      {
        ++next; // (a member a construction by type left out, design.md 32: its default member initializer, as one at the end)
        continue;
      }
      // Brace elision ([dcl.init.aggr] 16): a member that is an array or an aggregate takes its
      // elements' values from the list itself when the value there does not initialize it whole
      // (initializesWhole): `GUID g = { 0x429b8c22, 0x9188, 0x4b0c, 0x87, ... }` fills Data4[8]
      // from the last eight, and `Out o{1, 2}` over `In in; int c;` gives in both (D, 2026-11-06:
      // an aggregate member took one value, in {1, 0} and c 2).
      if (const Ty* mt = aggregateMemberType(t, info, members[next], at); !initializesWhole(mt, args[k], at))
      {
        size_t take = std::max<size_t>(1, elidedValues(mt, args, k, at));
        elided[next] = std::vector<Expr*>(args.begin() + k, args.begin() + k + take);
        k += take - 1;
        ++next;
        continue;
      }
      valueOf[next++] = args[k];
    }
    for (auto& [j, part] : within)
    {
      part.list.kind = NodeKind::BraceInitExpr;
      part.list.token = part.args[0] ? part.args[0]->token : 0;
      part.list.args = {part.args.data(), uint32_t(part.args.size())};
      part.list.designators = {part.designators.data(), uint32_t(part.designators.size())};
      if (valueOf[j] || !elided[j].empty())
        fail(&part.list, "a member of an anonymous struct or union of " + writtenName(c) + " that is given a value of its own in one list");
      valueOf[j] = &part.list;
    }
    // (`{}` for a zero-length array, `T data[0]`, is its value; a last member of a class that holds such an array takes one)
    if (info.flexible && !valueOf.empty() && valueOf.back() && members.back()->kind == NodeKind::VariableDecl)
      if (auto* last = static_cast<VariableDecl*>(members.back()); last->type && last->type->kind == NodeKind::ArrayType)
      {
        bool zero = static_cast<ArrayType*>(last->type)->size;
        if (!zero || valueOf.back()->kind != NodeKind::BraceInitExpr || !static_cast<BraceInitExpr*>(valueOf.back())->args.empty())
          fail(at, "a value for " + writtenName(c) + "::" + sym(last->name.last().symbol) + ", " + (zero ? "a zero-length array" : "a flexible array member") +
                       ", which has no elements of its own to initialize");
      }
    size_t i = 0;
    std::set<size_t> zeroedUnits; // the storage units of bit fields, each zeroed at its first member
    // A union holds one member: the one a value is for (`{.effectTexture = {bitmap}}`), else
    // the one with a default member initializer, else its first (C++'s rule), each at the
    // union's start with its own type.
    Decl* unionMember = nullptr;
    if (info.isUnion)
    {
      for (size_t j = 0; j < members.size() && !unionMember; ++j)
        if (valueOf[j] || !elided[j].empty())
          unionMember = members[j];
      for (size_t j = 0; j < members.size() && !unionMember; ++j)
        if (members[j]->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(members[j])->init)
          unionMember = members[j];
      if (!unionMember && !members.empty())
        unionMember = members[0];
    }
    for (Decl* d : members)
    {
      if (info.isUnion && d != unionMember)
      {
        ++i;
        continue;
      }
      if (!elided[i].empty())
      {
        // The values its braces were elided from, then what they leave out value-initialized, as
        // from `{}` (initializeFromElided).
        const Ty* ft = types.unqualified(aggregateMemberType(t, info, d, at));
        std::string fieldAddr = info.isUnion ? addr : gep(info.name, addr, fieldIndexOf(info, d));
        initializeFromElided(fieldAddr, ft, Span<Expr*>{elided[i].data(), uint32_t(elided[i].size())}, at);
        if (!info.isUnion)
          parts.built(fieldAddr, ft);
        ++i;
        continue;
      }
      Expr* value = valueOf[i++];
      if (value && value->kind == NodeKind::PackElementExpr)
      {
        // One element of a pack the checker moved apart for a construction by type (design.md 32): its pattern for that
        // element alone.
        auto* element = static_cast<PackElementExpr*>(value);
        bool found = false;
        forEachPackElement(element->pattern, at, [&](size_t e)
        {
          if (e != element->index)
            return;
          initializeAggregateMember(addr, t, info, d, element->pattern, zeroedUnits, parts, at);
          found = true;
        });
        if (!found)
          unsupported(at, "element " + std::to_string(element->index + 1) + " of a pack expansion the pack has not");
        continue;
      }
      initializeAggregateMember(addr, t, info, d, value, zeroedUnits, parts, at);
    }
    return;
  }
  // (no constructor takes them, and the class is no aggregate: the checker reports this where it can type the
  // arguments; until 2026-11-20 this read "codegen does not support a constructor of T taking 1 arguments yet")
  std::string list;
  for (Expr* a : args)
    append(list, (list.empty() ? "" : ", "), (a && a->ty ? types.toString(a->ty, &symbols) : std::string("?")));
  // (shown once: the checker's error from the construction's start to its last argument is that one, `Target t(input);`)
  uint32_t first = at ? at->token : 0, last = first;
  for (Expr* a : args)
    if (a)
      forEachNode(a, [&](Node* n) { first = std::min(first, n->token); last = std::max(last, n->token); });
  bool shown = !(at && currentFile && global.checkerErrorIn(checkerChecked) && global.checkerErrorWithin(currentFile, first, last + 1));
  fail(at, "no constructor of " + writtenName(c) + " takes (" + list + ")", shown);
}

auto codegen::Emitter::aggregateMembers(const StructInfo& info, ClassDecl* c) -> std::vector<Decl*>
{
  std::vector<Decl*> members;
  if (info.isUnion)
  {
    // A union's members each once (all of them share field 0, a bit field's storage unit too), an unnamed bit field none.
    for (Decl* d : info.fieldDecls)
      if (!(d->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(d)->bitfield && static_cast<VariableDecl*>(d)->name.empty()))
        members.push_back(d);
    return members;
  }
  for (Decl* d : info.fieldDecls)
    if (d->kind == NodeKind::VariableDecl && bitfieldIn(info, d))
    {
      for (Decl* m : unitMembers(info, c, d))
        if (!static_cast<VariableDecl*>(m)->name.empty())
          members.push_back(m);
    }
    else
      members.push_back(d);
  return members;
}

auto codegen::Emitter::initializeAggregateMember(const std::string& addr, const Ty* t, const StructInfo& info, Decl* d, Expr* value,
                                                 std::set<size_t>& zeroedUnits, InlineParts& parts, Node* at) -> void
{
  if (d->kind == NodeKind::VariableDecl)
    if (const BitfieldInfo* bits = bitfieldIn(info, d))
    {
      initializeBitfield(addr, t, info, static_cast<VariableDecl*>(d), *bits, value != nullptr, value, zeroedUnits, at);
      return;
    }
  std::string fieldAddr = info.isUnion ? addr : gep(info.name, addr, fieldIndexOf(info, d));
  const Ty* ft = info.isUnion ? unionMemberType(t, d, at) : info.fieldTypes[fieldIndexOf(info, d)];
  const Ty* declared = d->kind == NodeKind::VariableDecl ? global.typeOfDecl(d) : nullptr;
  bool reference = ft->isReference() || (declared && declared->isReference());
  if (value)
  {
    if (reference)
      bindReferenceMember(fieldAddr, ft->isReference() ? ft : declared, value, at, true); // `Ref r{x}`: the member refers to x
    else
    {
      initializeFrom(fieldAddr, ft, value, at);
      if (!info.isUnion)
        parts.built(fieldAddr, ft);
    }
    return;
  }
  if (d->kind != NodeKind::VariableDecl)
  {
    // An anonymous struct or union no value is for: its members' default member initializers, as from `{}`. (Until
    // 2026-12-22 it stayed zero, silently: `S s{1};` of `struct S { i32 x; struct { i32 y = 5; }; };` had y 0.)
    if (needsConstruction(ft, at))
      defaultConstruct(fieldAddr, ft, at);
    if (!info.isUnion)
      parts.built(fieldAddr, ft);
    return;
  }
  auto* v = static_cast<VariableDecl*>(d);
  if (v->init && reference)
    withMemberInitializer(addr, t, v, [&](Expr* value) { bindReferenceMember(fieldAddr, ft->isReference() ? ft : declared, value, v); });
  else if (v->init)
    withMemberInitializer(addr, t, v, [&](Expr* value) { initializeFrom(fieldAddr, ft, value, v, scalarContext(ft, v->bracedInit)); });
  else if (reference) // (a null reference until 2026-12-22, silently)
    fail(at, "the reference member " + (v->name.empty() ? std::string("?") : sym(v->name.last().symbol)) + " of " + types.toString(types.unqualified(t), &symbols) +
                 " is given no value here and has no default member initializer: a reference is bound where its object is made ([dcl.init.aggr] 5)");
  else if (isClass(ft))
    defaultConstruct(fieldAddr, ft, at);
  else if (global.enumWithConstructors(ft))
    constructEnum(fieldAddr, ft, {}, at); // a kpp enum's default constructor (kovarex, 2026-11-11)
  else if (ft->kind == TyKind::Array && (needsDestruction(ft, at) || needsConstruction(ft, at))) // elements with constructors or default member initializers
    constructArray(fieldAddr, ft, at);
  if (!reference && !info.isUnion)
    parts.built(fieldAddr, ft);
}

auto codegen::Emitter::memberInitializerAlone(const Ty* bt, VariableDecl* field, Expr* at) -> Value
{
  const Ty* t = at->ty ? types.unqualified(types.stripRef(at->ty)) : nullptr;
  if (!t || !t->isKnown() || t->kind == TyKind::Void)
    unsupported(at, "m.initializer of a member of unknown type");
  if (bt->inner && bt->inner->isReference())
  {
    const Ty* cls = bt->args.empty() ? nullptr : bt->args[0];
    fail(at, "m.initializer of " + (cls ? types.toString(types.unqualified(cls), &symbols) + "::" : std::string()) + sym(field->name.last().symbol) +
                 ", a reference member: a reference has no default value of its own");
  }
  std::string slot = newObjectSlot(t, at);
  storeZero(t, slot, at); // (a member without an initializer is zero, then constructed, as in the class)
  if (field->init)
  {
    const Ty* cls = bt->args.empty() ? nullptr : canonicalClass(bt->args[0], at);
    if (!cls)
      unsupported(at, "m.initializer of a member of an unknown class");
    TemplateArgs classArgs = global.classArgsOf(cls);
    Expr* init = global.instanceInitializer(field, classArgs);
    noteInlined(field); // (its code is the function's: withMemberInitializer)
    struct Restore
    {
      ~Restore()
      {
        if (self)
          e.locals[nullptr] = *self;
        else
          e.locals.erase(nullptr);
        e.currentClassTy = classTy;
        e.currentArgs = args;
        e.currentFile = file;
        e.initializerOf = initializer;
        e.initializerAloneAt = aloneAt;
        e.initializerAloneOf = aloneOf;
      }

      Emitter& e;
      std::optional<Local> self;
      const Ty* classTy;
      const TemplateArgs* args;
      ParsedFile* file;
      Decl* initializer;
      Node* aloneAt;
      Decl* aloneOf;
    } restore{*this, locals.count(nullptr) ? std::optional<Local>(locals[nullptr]) : std::nullopt, currentClassTy, currentArgs, currentFile,
              initializerOf, initializerAloneAt, initializerAloneOf};
    locals[nullptr] = {"<no object>", nullptr, false}; // `this` in the initializer is an error (thisPointer); a nested object's own is its own
    currentClassTy = cls;
    currentArgs = &classArgs;
    currentFile = field->file;
    initializerOf = field;
    initializerAloneAt = at;
    initializerAloneOf = field;
    OwnNodes own(*this);
    initializeFrom(slot, t, nodesOfInitializer(field, init, classArgs), field, scalarContext(t, field->bracedInit));
  }
  else if (isClass(t))
    defaultConstruct(slot, t, at);
  else if (global.enumWithConstructors(t))
    constructEnum(slot, t, {}, at); // a kpp enum's default constructor
  else if (t->kind == TyKind::Array && (needsDestruction(t, at) || needsConstruction(t, at)))
    constructArray(slot, t, at);
  if (!isClass(t))
    return load(slot, t, at);
  if (needsDestruction(t, at))
    statementTemps.push_back({slot, t});
  return {slot, t};
}

auto codegen::Emitter::aggregateMemberType(const Ty* t, const StructInfo& info, Decl* d, Node* at) -> const Ty*
{
  const Ty* declared = d->kind == NodeKind::VariableDecl ? global.typeOfDecl(d) : nullptr;
  if (d->kind == NodeKind::VariableDecl && bitfieldIn(info, d))
    return declared ? declared : types.intType(32); // (a scalar: one value)
  if (declared && declared->isReference())
    return declared;
  return info.isUnion ? unionMemberType(t, d, at) : info.fieldTypes[fieldIndexOf(info, d)];
}

// Whether value is a string literal and t an array of characters, which it initializes whole ([dcl.init.string] 1).
static bool isStringFor(const Ty* t, const Expr* value)
{
  return t->kind == TyKind::Array && t->inner && (t->inner->kind == TyKind::Char || t->inner->kind == TyKind::Int) && value &&
         value->kind == NodeKind::LiteralExpr && static_cast<const LiteralExpr*>(value)->literalKind == TokenKind::String;
}

auto codegen::Emitter::initializesWhole(const Ty* et, Expr* value, Node* at) -> bool
{
  if (!value || !et || et->isReference() || value->kind == NodeKind::BraceInitExpr)
    return true;
  et = types.unqualified(et);
  Expr* inner = value;
  while (inner->kind == NodeKind::ParenExpr)
    inner = static_cast<ParenExpr*>(inner)->inner;
  const Ty* vt = value->ty && value->ty->isKnown() ? types.unqualified(types.stripRef(withCurrentArgs(value->ty))) : nullptr;
  if (vt && types.isDependent(vt))
    vt = nullptr;
  if (et->kind == TyKind::Array)
  {
    // An array is initialized whole by an array of its own type, and one of characters by a
    // string literal (typed as a pointer to its characters); a string literal for an array of
    // pointers is its first element's (`Array<const char*, 3> a = {"a", "b", "c"}`): as the
    // checker's bracesElided has it.
    if (et->count == 0 || isStringFor(et, inner) || !vt)
      return true;
    return vt->kind == TyKind::Array && vt == et;
  }
  // Only an aggregate class has braces to elide: no constructor declared (`= default` either, C++20;
  // none inherited), no virtual functions, no typed union, no InitializerList: as the checker's
  // bracesElided has it, which counts an array's elements from its values.
  if (!isClass(et) || !et->decl || isInitializerListType(et) || typedUnionOf(et, at))
    return true;
  ClassDecl* c = classDef(et->decl, at);
  if (!c || inheritsAnyConstructors(c) || structFor(et, at).polymorphic)
    return true;
  for (Decl* m : c->members)
    if (m->kind == NodeKind::FunctionDecl && (m->flags & (DF_Constructor | DF_Virtual)))
      return true;
  if (!vt)
    return true; // (a value of a type the checker left open: taken as it is)
  if (!isClass(vt))
    return false; // a number, a pointer, an enumerator: no aggregate converts from one
  if (canonicalClass(vt, at) == canonicalClass(et, at))
    return true;
  std::vector<std::pair<std::string, uint32_t>> path;
  return basePath(vt, et, path, at) || conversionOperator(vt, et, at);
}

auto codegen::Emitter::elidedValues(const Ty* t, Span<Expr*> values, size_t start, Node* at, int depth) -> size_t
{
  t = types.unqualified(types.stripRef(t));
  size_t next = start;
  // One element of type et: the value there, or the values its own elements take.
  auto element = [&](const Ty* et) -> bool
  {
    if (next >= values.size())
      return false;
    if (depth > maxClassNesting || initializesWhole(et, values[next], at))
      ++next;
    else
      next += std::max<size_t>(1, elidedValues(et, values, next, at, depth + 1));
    return true;
  };
  if (t->kind == TyKind::Array)
  {
    for (uint32_t e = 0; e < t->count && element(t->inner); ++e)
    {
    }
    return next - start;
  }
  if (!isClass(t) || !t->decl)
    return start < values.size() ? 1 : 0;
  const StructInfo& info = structFor(t, at);
  for (auto& [baseDef, index] : info.bases)
    if (!element(info.fieldTypes[index]))
      return next - start;
  for (Decl* d : aggregateMembers(info, classDef(t->decl, at)))
    if (!element(aggregateMemberType(t, info, d, at)) || info.isUnion)
      break; // (a union: its first member alone)
  return next - start;
}

auto codegen::Emitter::initializeFromElided(const std::string& addr, const Ty* et, Span<Expr*> values, Node* at) -> void
{
  et = types.unqualified(types.stripRef(et));
  if (et->kind == TyKind::Array)
    initializeArrayElements(addr, et, values, at);
  else
  {
    pendingList = true; // (the elements of a list for et's members, its braces elided)
    constructInto(addr, et, values, at, true);
  }
}

auto codegen::Emitter::initializeArrayElements(const std::string& addr, const Ty* t, Span<Expr*> values, Node* at) -> void
{
  t = types.unqualified(types.stripRef(t));
  const Ty* et = t->inner;
  InlineParts parts(*this, at, true);
  size_t next = 0;
  uint32_t e = 0;
  if (std::any_of(values.begin(), values.end(), [&](Expr* v) { return isPackExpansion(v); }))
  {
    // `int a[] = {0, v..., 100}`, `{N * N...}`: the values the expansions give, in order. They were taken as one value
    // each ("taking the address of v").
    initializeFromExpansion(addr, t, values, at);
    return;
  }
  for (; e < t->count && next < values.size(); ++e)
  {
    std::string element = newTemp();
    append(fn, "  ", element, " = getelementptr inbounds ", llType(t, at), ", ptr ", addr, ", i64 0, i64 ", decimal(e), "\n");
    partOf(element, addr);
    if (initializesWhole(et, values[next], at))
      initializeFrom(element, et, values[next++], at);
    else
    {
      size_t take = std::max<size_t>(1, elidedValues(et, values, next, at));
      initializeFromElided(element, et, Span<Expr*>{values.begin() + next, uint32_t(take)}, at);
      next += take;
    }
    parts.built(element, et);
  }
  if (next < values.size())
    fail(at, "more values than an array of " + std::to_string(t->count) + " " + types.toString(et, &symbols) + " takes (" +
                 std::to_string(values.size()) + " where it takes " + std::to_string(next) + ")");
  if (e < t->count && needsConstruction(et, at))
  {
    // The elements the values leave out, value-initialized as from `{}`: their default constructor
    // or default member initializers (D, 2026-11-05: they stayed zero), in one loop for many.
    std::string rest = newTemp();
    append(fn, "  ", rest, " = getelementptr inbounds ", llType(t, at), ", ptr ", addr, ", i64 0, i64 ", decimal(e), "\n");
    partOf(rest, addr);
    constructArray(rest, types.array(et, t->count - e), at);
  }
}

auto codegen::Emitter::initializeArrayMember(const std::string& addr, const Ty* t, const FunctionDecl::CtorInit& init, Node* at) -> void
{
  if (init.args.size() == 1 && isStringFor(t, init.args[0]))
  {
    // (until 2026-12-23 of a union's member alone: a class's was "a conversion from const char* to char")
    initializeFrom(addr, t, init.args[0], at);
    return;
  }
  // (until 2026-12-23 `cells{}`, `cells()` and an expansion over an empty pack left every element zero, silently: no
  // constructor of a class's elements ran, and no default member initializer)
  storeZero(t, addr, at);
  initializeArrayElements(addr, t, init.args, at);
}

auto codegen::Emitter::initializeFromExpansion(const std::string& addr, const Ty* t, Span<Expr*> values, Node* at) -> void
{
  // An aggregate or an array whose parts take the values: the whole, then each part inside it whose braces are elided
  // around the value at hand.
  struct Filled
  {
    Filled(Emitter& emitter, const std::string& address, const Ty* type, Node* where)
      : addr(address), t(type), parts(emitter, where, type->kind == TyKind::Array) {}
    std::string addr;
    const Ty* t;
    const StructInfo* info = nullptr; // (a class's layout, and its members)
    std::vector<Decl*> members;
    size_t next = 0;              // the part the next value is for
    std::set<size_t> zeroedUnits; // the storage units of bit fields, each zeroed at its first member
    InlineParts parts;
  };
  struct Open
  {
    ~Open()
    {
      while (!stack.empty())
        stack.pop_back(); // (the inner first)
    }
    std::vector<std::unique_ptr<Filled>> stack;
  } open;
  auto partCount = [](const Filled& f) -> size_t
  {
    if (!f.info)
      return f.t->count;
    return f.info->bases.size() + (f.info->isUnion ? std::min<size_t>(1, f.members.size()) : f.members.size()); // (a union's first member alone)
  };
  auto partType = [&](const Filled& f, size_t i) -> const Ty*
  {
    if (!f.info)
      return f.t->inner;
    return i < f.info->bases.size() ? f.info->fieldTypes[f.info->bases[i].second] : aggregateMemberType(f.t, *f.info, f.members[i - f.info->bases.size()], at);
  };
  auto partAddress = [&](const Filled& f, size_t i) -> std::string
  {
    if (f.info)
      return i < f.info->bases.size()  ? gep(f.info->name, f.addr, f.info->bases[i].second)
             : f.info->isUnion         ? f.addr
                                       : gep(f.info->name, f.addr, fieldIndexOf(*f.info, f.members[i - f.info->bases.size()]));
    std::string element = newTemp();
    append(fn, "  ", element, " = getelementptr inbounds ", llType(f.t, at), ", ptr ", f.addr, ", i64 0, i64 ", decimal(i), "\n");
    partOf(element, f.addr);
    return element;
  };
  auto begin = [&](const std::string& address, const Ty* type)
  {
    type = types.unqualified(types.stripRef(type));
    open.stack.push_back(std::make_unique<Filled>(*this, address, type, at));
    Filled& f = *open.stack.back();
    if (type->kind == TyKind::Array)
      return;
    f.info = &structFor(type, at);
    f.members = aggregateMembers(*f.info, classDef(type->decl, at));
    storeVptrs(address, *f.info);
  };
  // The next part of f from value, or, with none, value-initialized as from `{}`.
  auto fill = [&](Filled& f, Expr* value)
  {
    size_t i = f.next++;
    if (!f.info)
    {
      std::string element = partAddress(f, i);
      initializeFrom(element, f.t->inner, value, at);
      f.parts.built(element, f.t->inner);
      return;
    }
    if (i < f.info->bases.size())
    {
      std::string base = partAddress(f, i);
      const Ty* bt = partType(f, i);
      if (value)
        initializeFrom(base, bt, value, at);
      else if (needsConstruction(bt, at))
        defaultConstruct(base, bt, at);
      else
        return;
      f.parts.built(base, bt);
      return;
    }
    if (i == f.info->bases.size() && !f.info->bases.empty())
      storeVptrs(f.addr, *f.info); // the bases built pointed it at theirs
    initializeAggregateMember(f.addr, f.t, *f.info, f.members[i - f.info->bases.size()], value, f.zeroedUnits, f.parts, at);
  };
  // The parts of the innermost one that no value came for, then it is a part made of the one around it.
  auto finish = [&]
  {
    Filled& f = *open.stack.back();
    if (!f.info)
    {
      if (f.next < f.t->count && needsConstruction(f.t->inner, at))
        constructArray(partAddress(f, f.next), types.array(f.t->inner, uint32_t(f.t->count - f.next)), at);
    }
    else
    {
      while (f.next < partCount(f))
        fill(f, nullptr);
      if (f.members.empty() && !f.info->bases.empty())
        storeVptrs(f.addr, *f.info);
    }
    std::string made = f.addr;
    const Ty* type = f.t;
    open.stack.pop_back();
    if (!open.stack.empty() && !(open.stack.back()->info && open.stack.back()->info->isUnion))
      open.stack.back()->parts.built(made, type);
  };
  begin(addr, t);
  forEachExpanded(values, at, [&](Expr* value)
  {
    for (;;)
    {
      Filled& f = *open.stack.back();
      if (f.next >= partCount(f))
      {
        if (open.stack.size() > 1)
        {
          finish();
          continue;
        }
        std::string total = std::to_string(expandedCount(values, at));
        fail(at, f.info ? "more values than " + types.toString(f.t, &symbols) + " takes (" + total + ")"
                        : "more values than an array of " + std::to_string(f.t->count) + " " + types.toString(f.t->inner, &symbols) + " takes (" + total + ")");
      }
      const Ty* part = partType(f, f.next);
      if (open.stack.size() > size_t(maxClassNesting) || initializesWhole(part, value, at))
      {
        fill(f, value);
        return;
      }
      begin(partAddress(f, f.next++), part); // (its braces elided: its own parts take this value and those after it)
      if (partCount(*open.stack.back()) == 0)
        fail(at, "a value for " + types.toString(part, &symbols) + ", which has no members");
    }
  });
  while (!open.stack.empty())
    finish();
}

auto codegen::Emitter::bindingAddress(VariableDecl* v, Node* e, std::string& out) -> bool
{
  if (v->structuredBindings.empty() || !e || e->kind != NodeKind::NameExpr || static_cast<NameExpr*>(e)->name.empty())
    return false;
  uint32_t symbol = static_cast<NameExpr*>(e)->name.last().symbol;
  size_t index = v->structuredBindings.size();
  for (size_t i = 0; i < v->structuredBindings.size(); ++i)
    if (static_cast<NameExpr*>(v->structuredBindings[i])->name.last().symbol == symbol)
      index = i;
  if (index == v->structuredBindings.size())
    return false;
  auto it = locals.find(v);
  if (it == locals.end())
    unsupported(e, "a structured binding outside its function");
  std::string base = localAddress(it->second);
  if (it->second.isRef && !it->second.inlineValue.empty())
    base = it->second.inlineValue; // (`auto& [a, b] = x`: x's address, referenceByValue)
  else if (it->second.isRef)
  {
    std::string r = newTemp();
    append(fn, "  ", r, " = load ptr, ptr ", base, "\n");
    base = r;
  }
  const Ty* object = types.unqualified(types.stripRef(it->second.ty));
  if (object->kind == TyKind::Array)
  {
    std::string r = newTemp();
    append(fn, "  ", r, " = getelementptr inbounds ", llType(object->inner, e), ", ptr ", base, ", i64 ", decimal(index), "\n");
    out = r;
    return true;
  }
  if (!isClass(object))
    unsupported(e, "a structured binding of something that is neither a class nor an array");
  // The class whose direct members the bindings name: the object's own class, or, when that
  // declares none, the one base that has them (C++'s rule: Vector2D's x and y are its CRTP
  // base Vector2's).
  const Ty* owner = object;
  for (int depth = 0; depth < maxClassNesting && structFor(owner, e).fieldDecls.empty(); ++depth)
  {
    const Ty* withMembers = nullptr;
    for (auto& [baseDef, baseIndex] : std::vector<std::pair<Decl*, uint32_t>>(structFor(owner, e).bases))
    {
      const Ty* bt = structFor(owner, e).fieldTypes[baseIndex];
      if (!structFor(bt, e).fieldDecls.empty() || !structFor(bt, e).bases.empty())
      {
        if (withMembers)
          unsupported(e, "a structured binding of a class whose data members are in several bases");
        withMembers = bt;
      }
    }
    if (!withMembers)
      break;
    std::string part;
    if (!baseAddress(owner, withMembers, base, part, e))
      unsupported(e, "a structured binding through a base the layout does not have");
    base = part;
    owner = withMembers;
  }
  Decl* member = bindingMember(owner, index, e);
  const BitfieldInfo* bits = nullptr;
  if (!member || !fieldAddress(owner, member, base, out, e, &bits))
    unsupported(e, "a structured binding of a class without that many data members");
  // A binding of a bit-field is that field, its own bits of the storage unit (lvalueBitfield, as a
  // member's lvalue records it): `auto [a, b] = s;` with `unsigned u3 : 3; unsigned rest : 29;`
  // read a as the whole unit, 17 for u3 1 and rest 2.
  lvalueBitfield = {static_cast<const Expr*>(e), bits};
  // A reference member's binding names the object the member refers to, as `pair.second` does
  // (TestBuildabilityChecks' `[testedLocation, surface]` over Pair<Locations, Surface&> read the
  // member's own storage as the Surface).
  if (const Ty* ft = fieldTypeIn(owner, member, e); ft && ft->isReference())
  {
    std::string referenced = newTemp();
    append(fn, "  ", referenced, " = load ptr, ptr ", out, "\n");
    out = referenced;
  }
  return true;
}

auto codegen::Emitter::bindingBitfield(Expr* e) -> const BitfieldInfo*
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  Decl* d = e && e->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(e)->name.empty() ? static_cast<NameExpr*>(e)->resolved : nullptr;
  auto* v = d && d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d) : nullptr;
  if (!v || v->structuredBindings.empty())
    return nullptr;
  uint32_t symbol = static_cast<NameExpr*>(e)->name.last().symbol;
  size_t index = v->structuredBindings.size();
  for (size_t i = 0; i < v->structuredBindings.size(); ++i)
    if (static_cast<NameExpr*>(v->structuredBindings[i])->name.last().symbol == symbol)
      index = i;
  auto it = locals.find(v);
  if (index == v->structuredBindings.size() || it == locals.end())
    return nullptr;
  const Ty* owner = types.unqualified(types.stripRef(it->second.ty));
  if (!isClass(owner))
    return nullptr;
  // (the class bindingAddress takes the member from: the object's, or the one base with members)
  for (int depth = 0; depth < maxClassNesting && structFor(owner, e).fieldDecls.empty(); ++depth)
  {
    const Ty* withMembers = nullptr;
    for (auto& [baseDef, baseIndex] : std::vector<std::pair<Decl*, uint32_t>>(structFor(owner, e).bases))
      if (const Ty* bt = structFor(owner, e).fieldTypes[baseIndex]; !structFor(bt, e).fieldDecls.empty() || !structFor(bt, e).bases.empty())
        withMembers = bt;
    if (!withMembers)
      break;
    owner = withMembers;
  }
  Decl* member = bindingMember(owner, index, e);
  return member ? bitfieldIn(structFor(owner, e), member) : nullptr;
}

auto codegen::Emitter::bindingMember(const Ty* owner, size_t index, Node* at) -> Decl*
{
  const StructInfo& info = structFor(owner, at);
  const Ty* key = canonicalClass(owner, at);
  auto* c = key && key->decl && key->decl->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(key->decl) : nullptr;
  if (!c)
    return nullptr;
  size_t seen = 0;
  for (Decl* m : c->members)
    if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef | DF_Friend)) && !static_cast<VariableDecl*>(m)->name.empty() &&
        info.fieldIndex.count(m) && seen++ == index)
      return m;
  return nullptr;
}

auto codegen::Emitter::elementIsOwnerRead(const Ty* elementTy, const Ty* vt) -> bool
{
  if (!elementTy || vt->kind != TyKind::LRef)
    return false;
  const Ty* target = types.unqualified(types.stripRef(vt));
  const Ty* et = types.unqualified(types.stripRef(elementTy));
  auto named = [&](const Ty* t, std::string_view want)
  {
    if (t->kind != TyKind::Class || !t->decl || t->decl->kind != NodeKind::ClassDecl || !t->decl->file || !t->decl->file->isLibrary)
      return false;
    const QualifiedName& n = static_cast<const ClassDecl*>(t->decl)->name;
    return !n.empty() && n.last().symbol != UINT32_MAX && symbols.name(n.last().symbol) == want;
  };
  // (the default deleter alone: another deleter's object is the program's, of a layout of its own)
  auto owned = [&](const Ty* t) -> const Ty*
  {
    if (!named(t, "UniquePtr") || t->args.empty() || t->args.size() > 2)
      return nullptr;
    if (t->args.size() == 2)
      if (const Ty* deleter = t->args[1]; !named(deleter, "DefaultDelete") || deleter->args.size() != 1 || deleter->args[0] != t->args[0])
        return nullptr;
    return t->args[0];
  };
  const Ty* read = owned(target);
  const Ty* held = owned(et);
  return read && held && target != et && target->decl == et->decl && read->isConst && !held->isConst && !read->isVolatile && !held->isVolatile &&
         types.unqualified(read) == held;
}

auto codegen::Emitter::constructFromPlace(const std::string& dst, const Ty* cls, const std::string& addr, const Ty* objectTy, Node* at, bool copyInit) -> void
{
  cls = types.unqualified(types.stripRef(cls));
  const Ty* given = types.lref(types.stripRef(objectTy));
  if (TemplateArgs args; !constructorTakingObject(cls, given, at, copyInit, args))
  {
    constructFrom(dst, addr, cls, GlobalScope::givenAs(given), at);
    return;
  }
  VariableDecl object{};
  object.kind = NodeKind::VariableDecl;
  object.token = at->token;
  NameExpr name{};
  name.kind = NodeKind::NameExpr;
  name.token = at->token;
  name.resolved = &object;
  name.ty = types.stripRef(objectTy);
  locals[&object] = {addr, types.stripRef(objectTy), false};
  struct Forget { ~Forget() { locals.erase(d); } std::unordered_map<Decl*, Local>& locals; Decl* d; } forget{locals, &object};
  Expr* one = &name;
  constructInto(dst, cls, Span<Expr*>{&one, 1}, at, false, copyInit);
}

auto codegen::Emitter::constructFromVector(const std::string& addr, const Ty* cls, Value v, bool copyInit, Node* at) -> void
{
  cls = types.unqualified(types.stripRef(cls));
  FunctionDecl* ctor = findConstructor(cls, {v.ty}, at);
  if (!ctor || (ctor->flags & DF_Delete))
    unsupported(at, "making " + types.toString(cls, &symbols) + " of a vector the checker could not type (" + types.toString(v.ty, &symbols) +
                        "): no constructor of it takes one");
  if (copyInit && global.isExplicit(ctor, global.classArgsOf(canonicalClass(cls, at))))
    fail(at, "copy-initialising " + types.toString(cls, &symbols) + " from a vector (" + types.toString(v.ty, &symbols) + ") by its explicit constructor");
  std::string slot = newObjectSlot(v.ty, at);
  append(fn, "  store ", llType(v.ty, at), " ", v.text, ", ptr ", slot, "\n");
  VariableDecl vector{};
  vector.kind = NodeKind::VariableDecl;
  vector.token = at->token;
  NameExpr name{};
  name.kind = NodeKind::NameExpr;
  name.token = at->token;
  name.resolved = &vector;
  name.ty = v.ty;
  locals[&vector] = {slot, v.ty, false};
  struct Forget { ~Forget() { locals.erase(d); } std::unordered_map<Decl*, Local>& locals; Decl* d; } forget{locals, &vector};
  Expr* one = &name;
  constructInto(addr, cls, Span<Expr*>{&one, 1}, at);
}

auto codegen::Emitter::implicitlyMovableLocal(Expr* e, const Ty*& cls) -> Decl*
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner; // `return (result);` (until 2026-11-08 a copy)
  if (!e || e->kind != NodeKind::NameExpr)
    return nullptr;
  Decl* d = static_cast<NameExpr*>(e)->resolved;
  if (!d || (d->kind != NodeKind::VariableDecl && d->kind != NodeKind::ParamDecl) || (d->flags & (DF_Static | DF_ThreadLocal | DF_Extern)))
    return nullptr;
  if (d->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(d)->structuredBindings.empty())
    return nullptr;
  if (capturedLocals.count(d))
    return nullptr; // `[m]() { return m; }`: the closure's member, copied
  auto it = locals.find(d);
  if (it == locals.end() || !isAggregate(types.stripRef(it->second.ty)))
    return nullptr;
  // An rvalue reference is moved from as its object is (`M f(M&& m) { return m; }`; until 2026-11-08
  // a copy, where C++20 moves), an lvalue reference never.
  const Ty* declared = declType(d);
  if (it->second.isRef && (!declared || declared->kind != TyKind::RRef))
    return nullptr;
  if (declared && types.stripRef(declared)->isVolatile)
    return nullptr;
  cls = types.qualified(types.unqualified(types.stripRef(it->second.ty)), declared && types.stripRef(declared)->isConst, false);
  return d;
}

auto codegen::Emitter::localObjectOfOtherClass(Expr* e) -> const Ty*
{
  const Ty* cls = nullptr;
  if (!implicitlyMovableLocal(e, cls) || classKey(cls) == classKey(currentReturn))
    return nullptr;
  return cls;
}

auto codegen::Emitter::returnTakesRvalue(const Ty* local, Node* at) -> bool
{
  if (findConstructor(currentReturn, {types.rref(local)}, at))
    return true;
  // (Until 2026-12-02 a derived local that no declared constructor takes as an rvalue was taken as an lvalue: a constructor
  // template binding a non-const lvalue, `template<class K, i32 N> F(F<K, N>& other)`, ran where C++ slices, silently.)
  const Ty* t = types.unqualified(types.stripRef(currentReturn));
  ClassDecl* c = isClass(t) ? classDef(t->decl, at) : nullptr;
  // (A typed union's alternative of the local's type is made of it, design.md 8.5, as a std::variant's constructor takes it.
  // Until 2026-12-23 it was copied there: `return result;` of a struct that holds a UniquePtr, in a function returning a typed
  // union, Blender's StaticMeshInfoOrDeformingMeshInfo, was an error, and a copy where C++ moves for any other.)
  if (c && c->isTypedUnion)
    return setsAlternative(c, t, local, at);
  return c && isOrDerivesFrom(types.unqualified(local), t, at) && !objectCopyOf(t, GlobalScope::givenAs(types.rref(local)), at).how.none;
}

auto codegen::Emitter::returnedLocalObject(Expr* e) -> Decl*
{
  const Ty* cls = nullptr;
  Decl* d = implicitlyMovableLocal(e, cls);
  if (!d || classKey(cls) != classKey(currentReturn))
    return nullptr;
  return d;
}

auto codegen::Emitter::builtInResult(VariableDecl* v, Node* at) -> VariableDecl*
{
  if (!v || sretAddr.empty())
    return nullptr;
  const Ty* t = localType(v);
  if (!t || !t->isKnown() || types.isDependent(t) || t->isReference() || !isAggregate(types.unqualified(t)) || !currentReturn ||
      classKey(types.unqualified(t)) != classKey(types.unqualified(currentReturn)))
  {
    fail(at, "the named return " + (v->name.empty() ? std::string("?") : sym(v->name.last().symbol)) + " is a " +
                 (t ? types.toString(t, &symbols) : std::string("?")) + ", not the returned " +
                 (currentReturn ? types.toString(currentReturn, &symbols) : std::string("?")) +
                 " (namedReturnVariable and codegen disagree)");
    return nullptr;
  }
  return v;
}

auto codegen::Emitter::rvalueReferenceGivenLvalue(const Ty* t, Expr* init, Node* at) -> bool
{
  // (`T&& r = given();` of a function that returns a T& too)
  if (!t || t->kind != TyKind::RRef || !init->ty || !(isLvalueExpression(init) || init->ty->kind == TyKind::LRef) || !init->ty->isKnown() ||
      types.isDependent(init->ty))
    return false;
  const Ty* given = types.unqualified(types.stripRef(init->ty)), *bound = types.unqualified(types.stripRef(t));
  std::vector<std::pair<std::string, uint32_t>> path;
  return given->kind != TyKind::Function &&
         (given == bound || (isClass(given) && isClass(bound) && (classKey(given) == classKey(bound) || basePath(given, bound, path, at))));
}

auto codegen::Emitter::checkRvalueReferenceResult(const Ty* ret, Expr* value) -> void
{
  // An rvalue reference result binds no lvalue of its type, as a variable does not: `int&& f(int&& x)
  // { return x; }` is an error, x being an lvalue (C++20's [dcl.init.ref] 5.4.4; C++23's P2266 would
  // make it an xvalue). Until 2026-11-08 x itself was returned.
  if (rvalueReferenceGivenLvalue(ret, value, value))
    fail(value, "a function returning " + types.toString(ret, &symbols) +
                    " returns an lvalue of its type: an rvalue reference binds only a temporary or what move() gives, never the object itself");
}

auto codegen::Emitter::returnsNamedReturn(Expr* e) -> bool
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  return namedReturn && e && e->kind == NodeKind::NameExpr && static_cast<NameExpr*>(e)->resolved == namedReturn;
}

auto codegen::Emitter::loadBitfield(const std::string& addr, const BitfieldInfo& bits, const Ty* memberTy, Node* at) -> Value
{
  std::string unitLl = llType(bits.unit, at);
  uint32_t unitBits = uint32_t(sizeOf(bits.unit, at) * 8);
  std::string unit = newTemp(), r;
  fn += "  " + unit + " = load " + unitLl + ", ptr " + addr + (bits.bytes ? ", align 1" : alignedAccess(addr, bits.unit, at)) + "\n";
  const Ty* valueTy = types.unqualified(memberTy);
  bool isSigned = (valueTy->kind == TyKind::Int || valueTy->kind == TyKind::Char) && !valueTy->isUnsigned;
  if (valueTy->kind == TyKind::Enum && valueTy->decl)
  {
    // An enumeration's field is as signed as its underlying type: a fixed one's (`enum class Color :
    // signed char` stored -2 and read 6 back, zero-extended), else the target's choice: int on
    // Windows (MSVC sign-extends every such field), and on the others int only when an enumerator
    // is negative, unsigned otherwise (the Itanium ABI's, as GCC and clang read them).
    Decl* def = global.definitionOf(valueTy->decl);
    auto* e = static_cast<EnumDecl*>(def ? def : valueTy->decl);
    if (e->underlying)
    {
      const Ty* u = types.unqualified(enumUnderlying(valueTy));
      isSigned = (u->kind == TyKind::Int || u->kind == TyKind::Char) && !u->isUnsigned;
    }
    else if (sh.target.windows())
      isSigned = true;
    else
    {
      isSigned = false;
      for (Decl* en : e->enumerators)
        if (en && en->kind == NodeKind::EnumeratorDecl && enumeratorValue(static_cast<EnumeratorDecl*>(en), valueTy) < 0)
          isSigned = true;
    }
  }
  if (isSigned)
  {
    std::string left = newTemp();
    append(fn, "  ", left, " = shl ", unitLl, " ", unit, ", ", decimal(unitBits - bits.shift - bits.width), "\n");
    r = newTemp();
    append(fn, "  ", r, " = ashr ", unitLl, " ", left, ", ", decimal(unitBits - bits.width), "\n");
  }
  else
  {
    std::string shifted = newTemp();
    append(fn, "  ", shifted, " = lshr ", unitLl, " ", unit, ", ", decimal(bits.shift), "\n");
    r = newTemp();
    uint64_t mask = bits.width >= 64 ? ~0ull : ((1ull << bits.width) - 1);
    append(fn, "  ", r, " = and ", unitLl, " ", shifted, ", ", decimal(mask), "\n");
  }
  // (a byte array's unit is no integer type of the member's: the value converts with the
  // member's own signedness, sign-extended by the shifts above)
  Value asUnit{r, bits.bytes ? types.intType(uint8_t(unitBits), !isSigned) : bits.unit};
  if (valueTy->kind == TyKind::Bool)
  {
    std::string b = newTemp();
    append(fn, "  ", b, " = icmp ne ", unitLl, " ", r, ", 0\n");
    return {b, valueTy};
  }
  // (as a cast: the unit's bits are the field's value, an enumeration's too; the program's own
  // conversions are checked where it makes them, `s.level = 1;` an error)
  return convert(asUnit, valueTy, at, true);
}

auto codegen::Emitter::storeBitfield(Value v, const std::string& addr, const BitfieldInfo& bits, Node* at) -> void
{
  std::string unitLl = llType(bits.unit, at);
  Value asUnit = convert(v, bits.unit, at, true); // (the field's value, already of its type: an enum class one's too)
  uint64_t mask = bits.width >= 64 ? ~0ull : ((1ull << bits.width) - 1);
  std::string old = newTemp(), cleared = newTemp(), masked = newTemp(), shifted = newTemp(), merged = newTemp();
  fn += "  " + old + " = load " + unitLl + ", ptr " + addr + (bits.bytes ? ", align 1" : alignedAccess(addr, bits.unit, at)) + "\n";
  append(fn, "  ", cleared, " = and ", unitLl, " ", old, ", ", decimal(~(mask << bits.shift)), "\n");
  append(fn, "  ", masked, " = and ", unitLl, " ", asUnit.text, ", ", decimal(mask), "\n");
  append(fn, "  ", shifted, " = shl ", unitLl, " ", masked, ", ", decimal(bits.shift), "\n");
  append(fn, "  ", merged, " = or ", unitLl, " ", cleared, ", ", shifted, "\n");
  fn += "  store " + unitLl + " " + merged + ", ptr " + addr + (bits.bytes ? ", align 1" : alignedAccess(addr, bits.unit, at)) + "\n";
}

auto codegen::Emitter::unitMembers(const StructInfo& info, ClassDecl* c, Decl* first) -> std::vector<Decl*>
{
  std::vector<Decl*> out;
  uint32_t index = fieldIndexOf(info, first);
  if (c)
    for (Decl* m : c->members)
      if (info.bitfields.count(m) && fieldIndexOf(info, m) == index)
        out.push_back(m);
  if (out.empty())
    out.push_back(first);
  return out;
}

auto codegen::Emitter::zeroBitfieldUnit(const std::string& addr, const Ty* unit, Node* at) -> void
{
  fn += "  store " + llType(unit, at) + (unit->kind == TyKind::Array ? " zeroinitializer" : " 0") + ", ptr " + addr + alignedAccess(addr, unit, at) + "\n";
}

auto codegen::Emitter::initializeBitfield(const std::string& addr, const Ty* t, const StructInfo& info, VariableDecl* v, const BitfieldInfo& bits, bool explicitInit, Expr* value, std::set<size_t>& zeroed, Node* at) -> void
{
  size_t index = fieldIndexOf(info, v);
  std::string fieldAddr = gep(info.name, addr, index);
  if (zeroed.insert(index).second)
    zeroBitfieldUnit(fieldAddr, info.fieldTypes[index], at);
  const Ty* memberTy = types.unqualified(types.stripRef(declType(v)));
  auto storeInto = [&](Expr* e, Node* where)
  {
    if (e && e->kind == NodeKind::BraceInitExpr)
    {
      auto* list = static_cast<BraceInitExpr*>(e);
      if (list->args.empty())
        return; // `{}`: zero, as the unit already is
      if (list->args.size() != 1)
        unsupported(where, "a bit field initialised with a list of several values");
      e = list->args[0];
    }
    storeBitfield(convert(rvalue(e), memberTy, where), fieldAddr, bits, where);
  };
  if (value)
    withSingleElement(value, at, [&](Expr* one) { storeInto(one, at); });
  else if (explicitInit)
    storeBitfield(Value{"0", bits.unit, false}, fieldAddr, bits, at);
  else if (v->init)
    withMemberInitializer(addr, t, v, [&](Expr* init) { storeInto(init, v); });
}

auto codegen::Emitter::addressOfDecl(Decl* d, Node* e) -> std::string
{
  if (d->kind == NodeKind::VariableDecl)
    if (std::string bound; bindingAddress(static_cast<VariableDecl*>(d), e, bound))
      return bound;
  auto it = locals.find(d);
  if (it != locals.end())
  {
    if (!it->second.inlineValue.empty())
      return inlineParameterAddress(it->second);
    if (it->second.isRef)
    {
      std::string r = newTemp();
      append(fn, "  ", r, " = load ptr, ptr ", localAddress(it->second), "\n");
      return r;
    }
    return localAddress(it->second);
  }
  if (d->kind == NodeKind::VariableDecl)
  {
    if (Decl* cls = global.owningClass(d); cls && !(d->flags & DF_Static))
    {
      if (!currentClassTy)
        unsupported(e, "a member used outside a method");
      return memberObject(currentClassTy, d, thisPointer(e), e);
    }
    return globalAddress(static_cast<VariableDecl*>(d), e, qualifierClass(e, e));
  }
  if (d->kind == NodeKind::ParamDecl && !packLocals.count(d))
    refuseOutsideItsFunction(d, e); // (its own function's are its locals)
  unsupported(e, "taking the address of " + writtenName(d) + " (" + nodeKindName(d->kind) + (packLocals.count(d) ? ", a parameter pack outside its expansion" : "") + ")");
}

auto codegen::Emitter::memberObject(const Ty* classTy, Decl* d, const std::string& object, Node* e, const BitfieldInfo** bits) -> std::string
{
  std::string addr;
  if (!fieldAddress(classTy, d, object, addr, e, bits))
  {
    // A `when` member on a class template's parameters that this instance does not have (design.md
    // 19): a use of it is an error in the instance being built.
    if (d->when && d->whenKnown < 0 && d->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(d)->name.empty())
      fail(e, "'" + sym(static_cast<VariableDecl*>(d)->name.last().symbol) + "' does not exist in " +
                  types.toString(types.unqualified(types.stripRef(classTy)), &symbols) + ": its `when` condition does not hold there (design.md 19)");
    unsupported(e, "a member that is not a field of the object's class");
  }
  const Ty* ft = fieldTypeIn(classTy, d, e);
  if (!ft)
    ft = d->kind == NodeKind::VariableDecl ? declType(d) : nullptr;
  if (ft && ft->isReference())
  {
    std::string referenced = newTemp();
    fn += "  " + referenced + " = load ptr, ptr " + addr + alignedAccess(addr, types.pointer(types.voidType()), e) + "\n";
    return referenced;
  }
  return addr;
}

auto codegen::Emitter::implicitCopyOrMoveTakes(ClassDecl* c, const Ty* t, const Ty* pt, const Ty* given, Node* at) -> bool
{
  if (!pt || !pt->isReference() || !isClass(types.stripRef(pt)) || classKey(types.stripRef(pt)) != classKey(t))
    return false;
  bool assignment = false, destructor = false;
  const GlobalScope::CopyConstructors own = global.copyConstructorsOf(canonicalClass(t, at));
  TemplateArgs args = global.classArgsOf(canonicalClass(t, at));
  ArgsScope scope(*this, &args);
  for (Decl* m : c->members)
  {
    if (m->kind != NodeKind::FunctionDecl)
      continue;
    auto* f = static_cast<FunctionDecl*>(m);
    if (f->flags & DF_Destructor)
      destructor = true;
    else if (!f->name.empty() && f->name.last().special == 2 && P(f->name.last().opToken) == P::Assign)
    {
      // Only a copy or move assignment takes the implicit move away, not `operator=(int)`.
      const Ty* q = f->params.size() == 1 ? declType(f->params[0]) : nullptr;
      assignment = assignment || (q && isClass(types.stripRef(q)) && classKey(types.stripRef(q)) == classKey(t));
    }
  }
  // (A non-const rvalue goes to the implicit move constructor, whose T&& binds it as well as a template's T&& and better than
  // a const T&& ([over.ics.rank] 3.2.6); a const one to a template's const T&&, which binds it better than the copy's const
  // T& (3.2.3) and which no move constructor takes: `W c(std::move(constant))` with a forwarding template, until 2026-12-02
  // a copy.)
  if (pt->kind == TyKind::RRef)
    return !types.stripRef(given)->isConst && !own.copyDeclared && !own.moveDeclared && !assignment && !destructor;
  return !own.copyDeclared && types.stripRef(pt)->isConst; // `const T&`; a non-const T& binds better than the copy's
}

auto codegen::Emitter::callCopyOrMove(FunctionDecl* f, const TemplateArgs& args, const std::string& dst, const std::string& src, const Ty* t, Node* at) -> void
{
  if (f->flags & DF_Delete)
    fail(at, "making " + types.toString(types.unqualified(t), &symbols) + " from another one by its deleted constructor template");
  const Ty* cls = canonicalClass(t, at);
  if (f->params.size() > 1)
  {
    callFunction(f, args, cls, dst, "", {}, at, "", {"ptr " + src});
    return;
  }
  noteTestCall(f, args, at);
  emitCall("", "void " + useFunction(f, args, cls) + "(ptr " + dst + ", ptr " + src + ")", callMayThrow(f, args, false));
}

auto codegen::Emitter::givenBy(Expr* e, bool temporary) -> Given
{
  const Ty* t = e && e->ty ? withCurrentArgs(e->ty) : nullptr;
  const Ty* given = t && t->isKnown() ? argumentType(e, t, types) : nullptr;
  if (given && (temporary || given->isReference()))
    return GlobalScope::givenAs(given);
  return temporary ? Given::Ending : Given::ConstLvalue;
}

auto codegen::Emitter::givenType(const Ty* t, Given given) -> const Ty*
{
  const Ty* object = types.qualified(types.unqualified(t), given == Given::ConstLvalue || given == Given::ConstEnding, false);
  return given == Given::Ending || given == Given::ConstEnding ? types.rref(object) : types.lref(object);
}

auto codegen::Emitter::objectCopyOf(const Ty* t, Given given, Node* at) -> const ObjectCopyAnswer&
{
  t = types.unqualified(types.stripRef(t));
  while (t->kind == TyKind::Array && t->inner)
    t = types.unqualified(t->inner);
  std::unique_ptr<ObjectCopyAnswer>& kept = objectCopies[t][size_t(given)];
  if (!kept)
  {
    ObjectCopyAnswer answer;
    std::vector<const Ty*> classes;
    answer.how = global.objectCopy(isClass(t) ? types.unqualified(canonicalClass(t, at)) : t, given, &answer.why, &classes);
    if (answer.how.by == GlobalScope::ObjectCopy::By::Unknown)
    {
      // (what a closure among its parts holds: each part is asked as it is made)
      const bool ends = given == Given::Ending;
      answer.how = {ends ? GlobalScope::ObjectCopy::By::Move : GlobalScope::ObjectCopy::By::Copy, nullptr, ends ? Given::Ending : Given::ConstLvalue};
    }
    for (const Ty* c : classes)
      answer.layouts.push_back(canonicalClass(c, at));
    std::sort(answer.layouts.begin(), answer.layouts.end());
    answer.layouts.erase(std::unique(answer.layouts.begin(), answer.layouts.end()), answer.layouts.end());
    kept = std::make_unique<ObjectCopyAnswer>(std::move(answer));
  }
  for (const Ty* layout : kept->layouts)
    noteLayout(layout);
  return *kept;
}

auto codegen::Emitter::requireObjectCopy(const Ty* t, Given given, Node* at) -> GlobalScope::ObjectCopy
{
  const ObjectCopyAnswer& answer = objectCopyOf(t, given, at);
  if (answer.how.by != GlobalScope::ObjectCopy::By::Refused)
    return answer.how;
  const bool ends = given == Given::Ending || given == Given::ConstEnding;
  t = types.unqualified(types.stripRef(t));
  while (t->kind == TyKind::Array && t->inner)
    t = types.unqualified(t->inner);
  fail(at, std::string(ends ? "moving " : "copying ") + (given == Given::ConstEnding ? "a const " : "") + (isLambda(t) ? "a closure" : types.toString(t, &symbols)) +
             ", " + answer.why + (!ends && answer.why == "whose copy constructor is deleted" ? " (move it instead)" : ""));
}

auto codegen::Emitter::constructorTakesObject(const Ty* t, Expr* source, Node* at, bool copyInit) -> bool
{
  // (Until 2026-12-02 only a direct-initialization, `W c(a)`, chose among the constructors: every other initialization
  // from an object of the class copied or moved it, and one from an object of a derived class sliced it, where C++ runs
  // the template, silently.)
  if (!source || !source->ty || !source->ty->isKnown())
    return false;
  TemplateArgs args;
  return constructorTakingObject(t, argumentType(source, withCurrentArgs(source->ty), types), at, copyInit, args) != nullptr;
}

auto codegen::Emitter::constructorTakingObject(const Ty* t, const Ty* given, Node* at, bool copyInit, TemplateArgs& args) -> FunctionDecl*
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!t || !isClass(t) || !given || !given->isKnown() || types.isDependent(given))
    return nullptr;
  const Ty* object = types.unqualified(types.stripRef(given));
  if (!isClass(object))
    return nullptr;
  ClassDecl* c = classDef(t->decl, at);
  if (!c || c->isTypedUnion || std::none_of(c->members.begin(), c->members.end(), [](Decl* m)
      { return m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor) && !static_cast<FunctionDecl*>(m)->templateParams.empty(); }))
    return nullptr;
  const bool same = classKey(object) == classKey(t);
  if ((same && !given->isReference()) || (!same && !isOrDerivesFrom(object, t, at)))
    return nullptr; // (a prvalue of t is the object itself, guaranteed elision; another class converts, constructInto)
  FunctionDecl* f = findConstructor(t, {given}, at, {}, copyInit);
  if (!f || f->templateParams.empty())
    return nullptr;
  args = global.classArgsOf(canonicalClass(t, at));
  global.deduceArgs(f, {given}, args);
  if (copyInit && global.isExplicit(f, args))
    return nullptr; // (`explicit(cond)` true for this argument)
  if (!same)
    return f; // (chooseConstructor weighed it against the implicit copy and move constructors, which take a derived object too)
  const Ty* pt;
  {
    ArgsScope scope(*this, &args);
    pt = declType(f->params[0]);
  }
  if (pt && pt->kind == TyKind::Pack)
    pt = pt->args.size() == 1 ? pt->args[0] : nullptr;
  // A parameter that is a reference to t binds the object as the copy or move constructor's does, where the implicit one, as
  // good, wins as no template (implicitCopyOrMoveTakes: a const lvalue, a movable xvalue); any other takes it worse.
  const bool toT = pt && pt->isReference() && isClass(types.stripRef(pt)) && classKey(types.stripRef(pt)) == classKey(t);
  if (!toT)
    return nullptr;
  if (!implicitCopyOrMoveTakes(c, t, pt, given, at))
    return f;
  // (an implicit move constructor that is deleted, as a part's class has none that moves it, is no candidate)
  return pt->kind == TyKind::RRef && objectCopyOf(t, Given::Ending, at).how.by != GlobalScope::ObjectCopy::By::Move ? f : nullptr;
}

auto codegen::Emitter::moveConstruct(const std::string& dst, const std::string& src, const Ty* t, Node* at) -> void
{
  t = types.unqualified(types.stripRef(t));
  TemplateArgs args;
  if (FunctionDecl* f = constructorTakingObject(t, types.rref(t), at, true, args))
    callCopyOrMove(f, args, dst, src, t, at);
  else
    constructFrom(dst, src, t, Given::Ending, at);
}

auto codegen::Emitter::constructFromLocal(const std::string& dst, Expr* local, const Ty* t, Node* at) -> void
{
  t = types.unqualified(types.stripRef(t));
  const Ty* object = nullptr;
  const bool constant = implicitlyMovableLocal(local, object) && object->isConst;
  Given given = constant ? Given::ConstEnding : Given::Ending;
  TemplateArgs args;
  FunctionDecl* f = constructorTakingObject(t, givenType(t, given), at, true, args);
  if (!f && objectCopyOf(t, given, at).how.none)
  {
    given = constant ? Given::ConstLvalue : Given::Lvalue;
    f = constructorTakingObject(t, givenType(t, given), at, true, args);
  }
  const std::string src = lvalue(local);
  if (f)
    callCopyOrMove(f, args, dst, src, t, at);
  else
    constructFrom(dst, src, t, given, at);
}

auto codegen::Emitter::constructFrom(const std::string& dst, const std::string& src, const Ty* t, Given given, Node* at) -> void
{
  t = types.unqualified(types.stripRef(t));
  if (isLambda(t))
  {
    copyClosure(dst, src, t, at, given);
    return;
  }
  const GlobalScope::ObjectCopy how = requireObjectCopy(t, given, at);
  if (how.by == GlobalScope::ObjectCopy::By::Constructor)
  {
    callCopyOrMove(how.constructor, global.classArgsOf(canonicalClass(t, at)), dst, src, t, at);
    return;
  }
  // Through its helper (copyHelper) where the member-wise copy spells out more than a few calls, as its destruction does:
  // the game's ElementImageSet was 26 KB of IR at each of its 54 copies, MapSettings 36 KB at each of 17 (2026-11-23). And a
  // typed union's, the switch over its alternatives spelled out once there, not at each copy: InputAction's (a union enum of
  // 120 alternatives) was 0.29 MB of IR at each of its 21 copies in the game's tests and 0.24 MB at each of its 17 moves
  // (factorio-test debug, 2026-11-23).
  ClassDecl* c = classDef(t->decl, at);
  if (c->isTypedUnion ? typedUnionThroughHelper(c, t, at) : throughHelper(memberwiseCalls(t, at)))
    emitCall("", "void " + copyHelper(t, how.parts, false, at) + "(ptr " + dst + ", ptr " + src + ")", !global.constructsWithoutThrowing(t, given));
  else if (c->isTypedUnion)
    copyTypedUnion(c, t, dst, src, how.parts, at);
  else
    memberwiseConstruct(dst, src, t, at, how.parts);
}

auto codegen::Emitter::constructFromValue(const std::string& addr, Value v, Expr* e, const Ty* t, Node* at) -> void
{
  t = types.unqualified(types.stripRef(t));
  if (e && e->ty && e->ty->isReference())
    v.isTemporary = false; // (`static_cast<const T&>(make())`: an lvalue, whose object ends with the full expression)
  const Given given = givenBy(e, v.isTemporary);
  if (isClass(v.ty) && (isLambda(t) || classKey(v.ty) != classKey(t)))
    constructFrom(addr, convert(v, t, at).text, t, given, at); // (its base's part; the statement destroys the temporary whole)
  else if (v.isTemporary)
    moveTemporary(addr, v, t, at);
  else
    constructFrom(addr, v.text, t, given, at);
}

auto codegen::Emitter::constructFromConversion(const std::string& addr, const Ty* t, Expr* e, bool explicitToo, Node* at) -> void
{
  t = types.unqualified(types.stripRef(t));
  Value object = rvalue(e);
  const Ty* owner = nullptr;
  const Ty* target = t;
  TemplateArgs args;
  FunctionDecl* op = conversionOperator(conversionObject(object), t, at, &owner, explicitToo, &args);
  if (!op) // (`operator const Constant&()`: the copy constructor's argument)
    if (const Ty* reference = types.lref(types.qualified(t, true, false)); (op = conversionOperator(conversionObject(object), reference, at, &owner, explicitToo, &args)))
      target = reference;
  const Ty* result = op ? conversionReturns(op, owner, &args) : nullptr;
  // One giving t itself, a prvalue, builds the object where it is (`A x = b;`, `A x{b}` with `operator A()`: C++17's
  // guaranteed elision; until 2026-11-08 a temporary moved or copied from).
  if (result && !result->isReference() && isClass(result) && classKey(result) == classKey(t) && returnsInMemory(t))
  {
    if (callConversion(op, object.ty, owner, object.text, at, &args, false, addr).text != addr)
      unsupported(at, "a conversion function's " + types.toString(t, &symbols) + " result built somewhere else than the object it initializes");
    return;
  }
  // (what the function's `T&&` refers to is moved from, never what its `const T&` does, whatever it is called on)
  Value made = convert(object, target, at, explicitToo);
  if (made.isTemporary)
    moveTemporary(addr, made, t, at);
  else
    constructFrom(addr, made.text, t, result && result->isReference() ? GlobalScope::givenAs(result) : Given::ConstLvalue, at);
}

auto codegen::Emitter::takesItsPlace(const FunctionDecl* f) -> bool
{
  if (!f || (f->flags & (DF_Default | DF_Delete)) || f->params.empty())
    return false;
  bool defaults = false;
  for (size_t i = 1; i < f->params.size(); ++i)
  {
    const auto* p = static_cast<const ParamDecl*>(f->params[i]);
    if (!p->defaultValue && !p->isPack)
      return false; // (a constructor template that an object alone never calls)
    defaults = defaults || p->defaultValue;
  }
  return defaults || f->testCode;
}

auto codegen::Emitter::memberwiseCalls(const Ty* t, Node* at, int depth) -> size_t
{
  t = types.unqualified(types.stripRef(t));
  if (depth > 16)
    return 1000; // (a count is kept with its depth, as destructionCalls' are)
  if (auto it = memberwiseCallCounts.find({t, depth}); it != memberwiseCallCounts.end())
  {
    for (const Ty* layout : it->second.layouts)
      noteLayout(layout); // (what computing it noted: see memberwiseCallCounts)
    return it->second.calls;
  }
  // The layouts this count reads, as noteLayout sees them; an inner count's own go into this one's at its end.
  std::vector<const Ty*> layouts;
  struct Recording
  {
    Emitter& emitter;
    std::vector<const Ty*>* outer;
    ~Recording() { emitter.memberwiseLayouts = outer; }
  } recording{*this, memberwiseLayouts};
  memberwiseLayouts = &layouts;
  size_t n = 0;
  bool polymorphic = false, atItsPlace = false;
  auto count = [&](const Ty* part, size_t times = 1)
  {
    if (part->isReference())
      return;
    const size_t calls = memberwiseCalls(part, at, depth + 1);
    polymorphic = polymorphic || calls == copiedInline;
    atItsPlace = atItsPlace || calls == copiedAtItsPlace;
    if (mayHaveHelper(calls))
      n = std::min<size_t>(1000, n + times * calls);
  };
  if (t->kind == TyKind::Array && t->count)
    count(t->inner, t->count);
  else if (isLambda(t))
  {
    for (auto& [index, ft] : closureValueFields(t, at))
      count(ft);
    n = 1;
  }
  else if (isClass(t))
  {
    ClassDecl* c = classDef(t->decl, at);
    const GlobalScope::CopyConstructors own = global.copyConstructorsOf(canonicalClass(t, at));
    if (c->isTypedUnion)
      for (size_t i = 0; i < c->alternatives.size(); ++i)
        if (!static_cast<VariableDecl*>(c->alternatives[i])->voidAlternative)
          count(alternativeType(c, t, i, at));
    for (const Ty* ft : structFor(t, at).fieldTypes)
      count(ft);
    auto written = [](FunctionDecl* f) { return f && !(f->flags & DF_Default); };
    const bool bytes = !needsDestruction(t, at) && relocatesBitwise(t, at);
    const bool ownConstructor = !bytes && (written(own.copy) || written(own.copyNonConst) || written(own.move));
    if (bytes || ownConstructor)
      polymorphic = false; // (and what its parts would be copied by)
    else if (structFor(t, at).polymorphic)
      polymorphic = true;
    if (bytes)
      n = 0;
    else if (ownConstructor || c->isTypedUnion)
      n = 1; // (a typed union's helper, or its switch where the copy of one of its parts stores a vtable pointer)
    for (FunctionDecl* f : {own.copy, own.copyNonConst, own.move, own.moveConst})
      atItsPlace = atItsPlace || takesItsPlace(f);
    for (Decl* m : c->members)
      if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor) && !static_cast<FunctionDecl*>(m)->templateParams.empty())
        atItsPlace = atItsPlace || takesItsPlace(static_cast<FunctionDecl*>(m));
  }
  n = atItsPlace ? copiedAtItsPlace : polymorphic ? copiedInline : n;
  std::sort(layouts.begin(), layouts.end());
  layouts.erase(std::unique(layouts.begin(), layouts.end()), layouts.end());
  if (recording.outer)
    recording.outer->insert(recording.outer->end(), layouts.begin(), layouts.end());
  memberwiseCallCounts.emplace(TypeAtDepth{t, depth}, MemberwiseCount{n, std::move(layouts)});
  return n;
}

auto codegen::Emitter::declaresMoveMember(ClassDecl* c, const Ty* t, bool assignment, Node* at) -> bool
{
  if (!assignment)
    return global.copyConstructorsOf(canonicalClass(t, at)).moveDeclared;
  TemplateArgs args = global.classArgsOf(canonicalClass(t, at));
  ArgsScope scope(*this, &args);
  for (Decl* m : c->members)
  {
    if (m->kind != NodeKind::FunctionDecl)
      continue;
    auto* f = static_cast<FunctionDecl*>(m);
    bool isAssignment = !f->name.empty() && f->name.last().special == 2 && P(f->name.last().opToken) == P::Assign;
    const Ty* pt = isAssignment && f->params.size() == 1 ? declType(f->params[0]) : nullptr;
    if (pt && pt->kind == TyKind::RRef && isClass(pt->inner) && classKey(pt->inner) == classKey(t))
      return true;
  }
  return false;
}

auto codegen::Emitter::memberwiseConstruct(const std::string& dst, const std::string& src, const Ty* t, Node* at, Given given) -> void
{
  // Bitwise when nothing needs destruction and no base or member has a copy or move constructor
  // of its own (agui::GenericTargetable's copy targets nothing: a widget copied bitwise shared
  // the original's targeters).
  if (!needsDestruction(t, at) && relocatesBitwise(t, at) && !templateTakesPart(t, given, at))
  {
    if (isClass(t) && structFor(t, at).empty)
      return; // no bytes to copy (and as a base, none of its own: its byte is the next member's)
    copyBytes(dst, src, t, at);
    if (isClass(t))
      storeVptrs(dst, structFor(t, at)); // the source may be of a derived class (a slicing copy)
    return;
  }
  // Memberwise: bases and members in order, each with its own copy semantics, each destroyed if a
  // later one's copy throws.
  const StructInfo& info = structFor(t, at);
  InlineParts parts(*this, at);
  for (auto& [baseDef, index] : info.bases)
  {
    std::string to = gep(info.name, dst, index), from = gep(info.name, src, index);
    transferPart(to, from, info.fieldTypes[index], at, given);
    parts.built(gep(info.name, dst, index), info.fieldTypes[index]);
  }
  storeVptrs(dst, info); // after the bases, whose constructors pointed it at theirs
  for (Decl* d : info.fieldDecls)
  {
    uint32_t index = fieldIndexOf(info, d);
    const Ty* ft = info.fieldTypes[index];
    std::string to = gep(info.name, dst, index), from = gep(info.name, src, index);
    transferPart(to, from, ft, at, GlobalScope::partGiven(given, false, d->flags & DF_Mutable));
    if (!info.isUnion)
      parts.built(to, ft);
  }
}

auto codegen::Emitter::templateTakes(const Ty* t, Given given, Node* at) -> bool
{
  bool constant = t->isConst;
  for (; t->kind == TyKind::Array && t->inner; constant = constant || t->isConst)
    t = t->inner;
  given = GlobalScope::partGiven(given, constant);
  if (given == Given::ConstLvalue || !isAggregate(t))
    return false; // (a copy constructor takes a const lvalue as well as any template, and is none)
  if (TemplateArgs args; constructorTakingObject(t, givenType(t, given), at, false, args))
    return true;
  const GlobalScope::ObjectCopy how = objectCopyOf(t, given, at).how;
  return (how.by == GlobalScope::ObjectCopy::By::Copy || how.by == GlobalScope::ObjectCopy::By::Move) && templateTakesPart(t, how.parts, at);
}

auto codegen::Emitter::templateTakesPart(const Ty* t, Given given, Node* at) -> bool
{
  if (given == Given::ConstLvalue)
    return false;
  t = types.unqualified(types.stripRef(t));
  objectCopyOf(t, given, at); // (its layouts noted)
  if (const std::optional<bool>& kept = objectCopies[t][size_t(given)]->templateTakesPart)
    return *kept;
  bool taken = false;
  if (isLambda(t))
    for (auto& [index, ft] : closureValueFields(t, at))
      taken = taken || templateTakes(ft, given, at);
  else if (!typedUnionOf(t, at))
  {
    const StructInfo& info = structFor(t, at);
    for (auto& [baseDef, index] : info.bases)
      taken = taken || templateTakes(info.fieldTypes[index], given, at);
    for (Decl* d : info.fieldDecls)
      if (const Ty* ft = info.fieldTypes[fieldIndexOf(info, d)]; !ft->isReference())
        taken = taken || templateTakes(ft, GlobalScope::partGiven(given, false, d->flags & DF_Mutable), at);
  }
  objectCopies[t][size_t(given)]->templateTakesPart = taken;
  return taken;
}

auto codegen::Emitter::transferPart(const std::string& dst, const std::string& src, const Ty* t, Node* at, Given given, bool assign) -> void
{
  size_t temps = statementTemps.size();
  // A const part of an object that is moved (`const Text name;`): no `T&&` binds it, so it is copied, but by a `T(const T&&)`.
  // Until 2026-12-22 it was moved out of, silently.
  if (!assign)
    given = GlobalScope::partGiven(given, t->isConst);
  TemplateArgs args;
  if (t->kind == TyKind::Array)
    transferArray(dst, src, t, at, given, assign);
  else if (isClass(t) && assign)
    assignObject(dst, src, t, at, given == Given::Ending);
  else if (FunctionDecl* f = isClass(t) ? constructorTakingObject(t, givenType(t, given), at, false, args) : nullptr)
    callCopyOrMove(f, args, dst, src, t, at);
  else if (isClass(t) || (isLambda(t) && !assign))
    constructFrom(dst, src, t, given, at); // (a closure: FunctionImpl<F>'s `F f`)
  else
    copyBytes(dst, src, t, at);
  destroyTempsFrom(temps);
}

auto codegen::Emitter::transferArray(const std::string& dst, const std::string& src, const Ty* t, Node* at, Given given, bool assign) -> void
{
  t = types.unqualified(t);
  if (!assign)
  {
    Given element = given;
    for (const Ty* e = t->inner; e; e = e->kind == TyKind::Array ? e->inner : nullptr)
      element = GlobalScope::partGiven(element, e->isConst);
    requireObjectCopy(t, element, at);
  }
  if ((!needsDestruction(t, at) && (assign ? assignsBitwise(t, at) : relocatesBitwise(t, at) && !templateTakes(t, given, at))) || t->count == 0)
  {
    copyBytes(dst, src, t, at);
    return;
  }
  InlineParts parts(*this, at); // (constructing, not assigning: the elements built so far)
  auto transferAt = [&](const std::string& index)
  {
    std::string to = newTemp(), from = newTemp();
    append(fn, "  ", to, " = getelementptr inbounds ", llType(t, at), ", ptr ", dst, ", i64 0, i64 ", index, "\n");
    append(fn, "  ", from, " = getelementptr inbounds ", llType(t, at), ", ptr ", src, ", i64 0, i64 ", index, "\n");
    transferPart(to, from, t->inner, at, given, assign);
    return to;
  };
  if (t->count <= 8)
  {
    for (uint32_t i = 0; i < t->count; ++i)
    {
      std::string to = transferAt(std::to_string(i));
      if (!assign)
        parts.built(to, t->inner);
    }
    return;
  }
  std::string slot = "%v" + std::to_string(temp++);
  append(allocas, "  ", slot, " = alloca i64\n");
  append(fn, "  store i64 0, ptr ", slot, "\n");
  if (!assign)
    parts.builtCounted(dst, t, slot);
  std::string loopL = newLabel("array.loop"), bodyL = newLabel("array.body"), endL = newLabel("array.end");
  emitBranch(loopL);
  startBlock(loopL);
  std::string index = newTemp(), done = newTemp();
  append(fn, "  ", index, " = load i64, ptr ", slot, "\n");
  append(fn, "  ", done, " = icmp eq i64 ", index, ", ", decimal(t->count), "\n");
  append(fn, "  br i1 ", done, ", label %", endL, ", label %", bodyL, "\n");
  startBlock(bodyL);
  transferAt(index);
  std::string next = newTemp();
  append(fn, "  ", next, " = add i64 ", index, ", 1\n");
  append(fn, "  store i64 ", next, ", ptr ", slot, "\n");
  emitBranch(loopL);
  startBlock(endL);
}

auto codegen::Emitter::assignObject(const std::string& dst, const std::string& src, const Ty* t, Node* at, bool move) -> void
{
  if (ClassDecl* c = typedUnionOf(t, at))
  {
    // Through its helper (copyHelper), as its copy: InputAction's assignment was 0.83 MB of IR at each of its uses
    // in the game's tests, its move assignment 0.62 MB (factorio-test debug, 2026-11-23).
    const Ty* u = types.unqualified(types.stripRef(t));
    if (typedUnionThroughHelper(c, u, at))
    {
      emitCall("", "void " + copyHelper(u, move ? Given::Ending : Given::ConstLvalue, true, at) + "(ptr " + dst + ", ptr " + src + ")");
      return;
    }
    assignTypedUnion(c, u, dst, src, move, at);
    return;
  }
  const Ty* foundIn = nullptr;
  // From an lvalue: operator=(const T&). From a temporary or `move(x)`: operator=(T&&) if there is one.
  std::vector<const Ty*> argTypes{move ? types.rref(types.unqualified(t)) : types.lref(types.qualified(t, true, false))};
  FunctionDecl* op = declaresAssignment(t, at) ? findMemberFunction(t, "operator=", argTypes, t, at, &foundIn) : nullptr;
  // A base's operator=, the class's own taking no T (`Mixed& operator=(int)`): the class's implicit
  // assignment, which hides the base's (C++ [class.copy.assign]) and assigns the class's own
  // members too, unless a using-declaration brought the base's in.
  if (op && foundIn && foundIn != canonicalClass(t, at) && !declaresAssignment(t, at, true))
    op = nullptr;
  // The class's implicit copy or move assignment beats an operator= that needs a conversion for the object, and a template
  // that only ties with it, as the checker decides (Impl::implicitAssignmentBeats): SmallProgressValue's `void operator=(f32)`
  // beside `implicit operator f32()` took the copy of the PeerInfo holding one, with the member's address as the float (the
  // sanitizer thread's find in the game's ClientPeerInfo, 2026-11-11).
  if (op && global.implicitAssignmentBeats(op, global.classArgsOf(foundIn), t, argTypes[0]))
    op = nullptr;
  bool defaulted = op && (op->flags & DF_Default);
  // Without a move assignment, declared or implicit, a move is a copy, its source left as it is
  // ([class.copy.assign] 4); `operator=(const T&) = default` is the copy assignment.
  if (defaulted)
  {
    TemplateArgs args = global.classArgsOf(foundIn);
    ArgsScope scope(*this, &args);
    const Ty* pt = op->params.size() == 1 ? declType(op->params[0]) : nullptr;
    move = move && pt && pt->kind == TyKind::RRef;
    op = nullptr; // the memberwise assignment below
  }
  else if (move && !op && !implicitCopyOrMoveTakes(classDef(t->decl, at), t, types.rref(types.unqualified(t)), types.rref(types.unqualified(t)), at))
    move = false;
  if (op)
  {
    if (op->flags & DF_Delete)
      unsupported(at, "assignment to " + writtenName(t->decl) + " through its deleted operator=");
    std::string thisArg = dst;
    if (canonicalClass(t, at) != foundIn)
      baseAddress(t, foundIn, dst, thisArg, at);
    std::string name = useFunction(op, global.classArgsOf(foundIn), foundIn);
    Signature s;
    std::string source = src;
    {
      TemplateArgs args = global.classArgsOf(foundIn);
      ArgsScope scope(*this, &args);
      s = signatureOf(op);
      // `T& operator=(T other)` (copy and swap): its parameter is an object of its own, a copy (or for a move, a
      // move) of the source, which the callee destroys; never the source itself (until 2026-11-27 the source member
      // was passed, and the operator swapped into it and destroyed it).
      const Ty* pt = s.paramTys.size() > 1 ? s.paramTys.back() : nullptr;
      if (pt && !pt->isReference() && isClass(pt) && isClass(t) && classKey(pt) == classKey(t))
      {
        source = newObjectSlot(types.unqualified(pt), at);
        if (move)
          moveConstruct(source, src, types.unqualified(pt), at);
        else
          constructFrom(source, src, types.unqualified(pt), Given::ConstLvalue, at);
      }
    }
    bool mayThrow = callMayThrow(op, global.classArgsOf(foundIn), false);
    if (s.returnType == "void")
      emitCall("", "void " + name + "(ptr " + thisArg + ", ptr " + source + ")", mayThrow);
    else
      emitCall(newTemp() + " = ", s.returnType + " " + name + "(ptr " + thisArg + ", ptr " + source + ")", mayThrow);
    return;
  }
  if (!needsDestruction(t, at) && assignsBitwise(t, at))
  {
    if (isClass(t) && structFor(t, at).empty)
      return; // no state, and as a base maybe no bytes of its own (the next member's)
    std::vector<std::string> vptrs = loadVptrs(dst, structFor(t, at));
    copyBytes(dst, src, t, at);
    restoreVptrs(vptrs);
    return;
  }
  // An implicit move assignment C++ defines as deleted, as a base's or a member's move assignment is
  // (`CopyOnly& operator=(CopyOnly&&) = delete`), is no candidate ([over.match.funcs] 8, [class.copy.assign]
  // 7): the implicit copy assignment takes the rvalue, base by base and member by member, every one copied.
  // Until 2026-11-08 the member was moved through its deleted operator=, an error (D's spec
  // classes/implicit_move_assignment_deleted_copies_memberwise). After the bitwise case, which is the same
  // either way.
  if (move && !defaulted && partAssignmentDeleted(t, true, at))
    move = false;
  // A destructor of its own leaves the class its implicit copy assignment (C++ only deprecates
  // it), a defaulted one is memberwise anyway (Trigger); a declared move constructor deletes the
  // implicit copy assignment.
  if (!defaulted && !move && declaresMoveMember(classDef(t->decl, at), t, false, at))
    unsupported(at, "assignment to " + writtenName(t->decl) + ", which declares a move constructor but no operator=");
  if (!defaulted && classDef(t->decl, at)->keyword == Kw::union_ && findDestructor(classDef(t->decl, at), t, at))
    unsupported(at, "assignment to " + writtenName(t->decl) + ", a union with a destructor but no operator=");
  // Through its helper (copyHelper) where the member-wise assignment spells out more than a few calls, as its copy.
  if (throughHelper(memberwiseCalls(t, at)))
  {
    emitCall("", "void " + copyHelper(types.unqualified(types.stripRef(t)), move ? Given::Ending : Given::ConstLvalue, true, at) + "(ptr " + dst + ", ptr " + src + ")");
    return;
  }
  memberwiseAssign(dst, src, t, at, move);
}

auto codegen::Emitter::declaresAssignment(const Ty* t, Node* at, bool usingOnly) -> bool
{
  ClassDecl* c = classDef(t->decl, at);
  for (Decl* m : c->members)
  {
    if (m->kind == NodeKind::FunctionDecl)
    {
      if (usingOnly)
        continue;
      auto* f = static_cast<FunctionDecl*>(m);
      if (!f->name.empty() && f->name.last().special == 2 && P(f->name.last().opToken) == P::Assign)
        return true;
    }
    else if (m->kind == NodeKind::UsingNameDecl)
    {
      const QualifiedName& name = static_cast<UsingNameDecl*>(m)->name;
      if (!name.empty() && name.last().special == 2 && P(name.last().opToken) == P::Assign)
        return true;
    }
  }
  return false;
}

auto codegen::Emitter::assignmentDeleted(const Ty* t, bool move, Node* at, int depth) -> bool
{
  t = types.unqualified(types.stripRef(t));
  while (t->kind == TyKind::Array && t->inner)
    t = types.unqualified(t->inner);
  if (!isClass(t) || isLambda(t) || depth > maxClassNesting || typedUnionOf(t, at))
    return false;
  const Ty* foundIn = nullptr;
  std::vector<const Ty*> argTypes{move ? types.rref(t) : types.lref(types.qualified(t, true, false))};
  FunctionDecl* op = declaresAssignment(t, at) ? findMemberFunction(t, "operator=", argTypes, t, at, &foundIn) : nullptr;
  if (op && foundIn && foundIn != canonicalClass(t, at) && !declaresAssignment(t, at, true))
    op = nullptr; // (a base's, which the implicit one hides: as assignObject)
  if (op && global.implicitAssignmentBeats(op, global.classArgsOf(foundIn), t, argTypes[0]))
    op = nullptr; // (one the implicit assignment beats: as assignObject)
  if (op && !(op->flags & DF_Default))
    return (op->flags & DF_Delete) != 0; // its own: deleted, or one that assigns as it is written
  ClassDecl* c = classDef(t->decl, at);
  bool movesParts = false; // the implicit or defaulted one that takes the value is a move assignment
  if (op)
  {
    TemplateArgs args = global.classArgsOf(foundIn);
    ArgsScope scope(*this, &args);
    const Ty* pt = op->params.size() == 1 ? declType(op->params[0]) : nullptr;
    movesParts = pt && pt->kind == TyKind::RRef;
  }
  else if (move && implicitCopyOrMoveTakes(c, t, types.rref(t), types.rref(t), at))
    movesParts = true;
  else if (declaresMoveMember(c, t, false, at) || declaresMoveMember(c, t, true, at))
    return true; // (a declared move constructor or move assignment deletes the implicit copy assignment)
  if (!movesParts)
    return partAssignmentDeleted(t, false, at, depth);
  return partAssignmentDeleted(t, true, at, depth) && assignmentDeleted(t, false, at, depth + 1);
}

auto codegen::Emitter::partAssignmentDeleted(const Ty* t, bool move, Node* at, int depth) -> bool
{
  const StructInfo& info = structFor(t, at);
  for (auto& [baseDef, index] : info.bases)
    if (assignmentDeleted(info.fieldTypes[index], move, at, depth + 1))
      return true;
  if (info.isUnion)
    return false;
  for (Decl* d : info.fieldDecls)
    if (d->kind == NodeKind::VariableDecl && !(global.typeOfDecl(d) && global.typeOfDecl(d)->isReference()) &&
        assignmentDeleted(info.fieldTypes[fieldIndexOf(info, d)], move, at, depth + 1))
      return true;
  return false;
}

auto codegen::Emitter::memberwiseAssign(const std::string& dst, const std::string& src, const Ty* t, Node* at, bool move) -> void
{
  const StructInfo& info = structFor(t, at);
  for (auto& [baseDef, index] : info.bases)
  {
    std::string to = gep(info.name, dst, index), from = gep(info.name, src, index);
    transferPart(to, from, info.fieldTypes[index], at, move ? Given::Ending : Given::ConstLvalue, true);
  }
  for (Decl* d : info.fieldDecls)
  {
    uint32_t index = fieldIndexOf(info, d);
    std::string to = gep(info.name, dst, index), from = gep(info.name, src, index);
    transferPart(to, from, info.fieldTypes[index], at, move ? Given::Ending : Given::ConstLvalue, true);
  }
}

auto codegen::Emitter::conditionalValueOf(ConditionalExpr* c, const Ty* t, Node* at) -> bool
{
  if (!c->then || !c->else_ || branchBesideThrow(c))
    return false;
  if (c->else_->kind == NodeKind::DefaultValueExpr)
    return true; // (`T a = p?->member;`: the copy of the member, or the default, is the object)
  const Ty* value = c->ty && !isLvalueExpression(c) ? withCurrentArgs(c->ty) : nullptr;
  return value && !value->isReference() && isClass(value) && !types.isDependent(value) &&
         canonicalClass(types.unqualified(value), at) == canonicalClass(types.unqualified(t), at);
}

auto codegen::Emitter::builtinComma(Expr* e) -> BinaryExpr*
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  auto* b = e && e->kind == NodeKind::BinaryExpr ? static_cast<BinaryExpr*>(e) : nullptr;
  if (!b || b->isKeyword || P(b->op) != P::Comma)
    return nullptr;
  // (an operator function the walk chose; one codegen finds where no walk did, for a fold's step)
  const bool undecided = b->call == OperatorCall::Undecided || !choicesRecorded || verifyDecisions();
  const bool own = recordedOperator(b) || (undecided && (userLogicalOperator(b, P::Comma) || userEnumLogicalOperator(b, P::Comma)));
  return own ? nullptr : b;
}

auto codegen::Emitter::initializeFrom(const std::string& addr, const Ty* t, Expr* init, Node* at, ConversionContext context) -> void
{
  bool copyInit = context == ConversionContext::Copy;
  t = types.stripRef(t);
  if (init && init->kind == NodeKind::DefaultValueExpr)
  {
    // `a?->b` when a is not set: `T()`, zeroed and then constructed.
    if (isClass(t))
      if (FunctionDecl* f = findConstructor(t, {}, at); f && (f->flags & DF_Delete))
        fail(at, "`?->` gives a default value when its object is not set, and " + writtenName(classDef(t->decl, at)) + "'s default constructor is deleted");
    storeZero(t, addr, at);
    if (isClass(t))
      constructInto(addr, t, {}, at);
    return;
  }
  // `[callback{::move(callback)}]`, `int x{5}`: one value in braces initialises what is not a
  // class as the value itself would.
  // A direct-list-initialization's (`float x{object};`, not a copy-initialization) takes an explicit conversion
  // function to t too, as a direct-initialization does ([over.match.conv] 1.1; until 2026-11-08 only the implicit ones).
  // So does an enumeration with a fixed underlying type's from a number or an unscoped enumeration, as by a cast
  // (`GrfSpecFeature feature{buf.ReadByte()};`, [dcl.init.list] 3.8 since C++17; the checker refuses a narrowing one,
  // and a copy-list-initialization, `E e = {1};`, is the error below). An explicit type is made from a number only by a
  // cast (design.md 33): not here.
  bool directList = false, enumValue = false;
  if (init && init->kind == NodeKind::BraceInitExpr && t->kind == TyKind::Vector && static_cast<BraceInitExpr*>(init)->designators.empty())
  {
    // `__m128 v = {x};`, `__m128 v{x, y};`: the lanes (vectorFromList), not one value as the vector.
    store(vectorFromList(static_cast<BraceInitExpr*>(init)->args, t, at), addr, t, at);
    return;
  }
  if (init && init->kind == NodeKind::BraceInitExpr && !isClass(t) && t->kind != TyKind::Array)
    if (auto* list = static_cast<BraceInitExpr*>(init); list->args.size() == 1 && list->designators.empty() &&
                                                        list->args[0]->kind != NodeKind::BraceInitExpr)
    {
      init = list->args[0];
      directList = context == ConversionContext::Direct && init->ty && init->ty->isKnown() && isClass(types.stripRef(init->ty));
      enumValue = context == ConversionContext::Direct && valueMakesEnum(t, init);
    }
  // A literal 0 for a pointer (an error in kpp, design.md, "The core language"; a warning under --zero-null-warnings):
  // a brace list's member (`Heap hh = { 0, 0, 0 };`), which the walk reports too since 2026-11-30
  // (said once: firstZeroNull). Reported at the 0 itself, the null stored as C++ would.
  if (init && t->kind == TyKind::Pointer && nullPointerConstant(init))
  {
    zeroIsNoPointer(init);
    storeZero(t, addr, at);
    return;
  }
  if (init && t->kind == TyKind::MemberPointer && nullPointerConstant(init))
  {
    // (The same for a member pointer, whose null is no zero: -1 for a data member, as MSVC has it.)
    if (!zeroIsNoPointer(init))
      store({t->inner && t->inner->kind == TyKind::Function ? (memberFunctionPointerAdjusts(t, at) ? "zeroinitializer" : "null") : "-1", t}, addr, t, at);
    return;
  }
  if (BinaryExpr* comma = isClass(t) || isLambda(t) ? builtinComma(init) : nullptr)
  {
    // `T a = (x, T(4));`, `return (side, make());`: the comma is its right operand once the left one
    // ran, so a prvalue there builds the object itself ([expr.comma] 1, guaranteed elision), as a
    // class that cannot move needs. Until 2026-11-07 it was built in a temporary and moved.
    rvalue(comma->lhs); // (its temporaries live to the end of the full-expression)
    initializeFrom(addr, t, comma->rhs, at, context);
    return;
  }
  if (isLambda(t))
  {
    initializeClosure(addr, t, init, at);
    return;
  }
  if (isClass(t) && init && init->kind == NodeKind::BraceInitExpr && isInitializerListType(t))
  {
    // `InitializerList<int> numbers = {1, 2, 3}`, `const auto entityNames = {"pipe", "tank"}`:
    // the list over an array that lives as long as the variable.
    initializerListTemporary(t, static_cast<BraceInitExpr*>(init), at, addr);
    return;
  }
  Expr* bare = init;
  while (bare && bare->kind == NodeKind::ParenExpr)
    bare = static_cast<ParenExpr*>(bare)->inner;
  auto* c = isClass(t) && bare && bare->kind == NodeKind::ConditionalExpr ? static_cast<ConditionalExpr*>(bare) : nullptr;
  if (Expr* beside = c ? enterBranchBesideThrow(c) : nullptr)
  {
    initializeFrom(addr, t, beside, at, context); // `T a = c ? throw x : make();`: the branch beside the throw is the initializer
    return;
  }
  if (c && conditionalValueOf(c, t, at))
  {
    // `T a = c ? T(1) : make(2);`: the chosen branch builds the object itself, no temporary
    // moved from (guaranteed elision, [expr.cond]/7 and [dcl.init]/17.6.1); `c ? make() : b`
    // copies b into it, the prvalue's conversion of the lvalue branch.
    Value cond = convert(rvalue(c->cond), types.boolType(), at, false, ConversionContext::Direct);
    std::string tL = newLabel("cond.then"), eL = newLabel("cond.else"), jL = newLabel("cond.end");
    append(fn, "  br i1 ", cond.text, ", label %", tL, ", label %", eL, "\n");
    for (int branch = 0; branch < 2; ++branch)
    {
      startBlock(branch == 0 ? tL : eL);
      size_t temps = statementTemps.size();
      initializeFrom(addr, t, branch == 0 ? c->then : c->else_, at, ConversionContext::Copy); // (converted implicitly)
      keepOperandTemps(temps); // (a branch's own temporaries, built only when it ran)
      emitBranch(jL);
    }
    startBlock(jL);
    return;
  }
  if (isClass(t))
  {
    // `T a = T(x)` and `T a = makeT()` build the object in place; an initializer of another
    // class (`Target a = make();` returning a Source) goes through the converting constructor below.
    const Ty* initTy = withCurrentArgs(init->ty);
    bool initIsClass = initTy && isClass(types.stripRef(initTy));
    // A template parameter the type checker left in (`shared_from_this()` of a base class
    // template, typed SharedPtr<T>): the value's own class decides once it is emitted.
    bool dependent = initIsClass && types.isDependent(initTy);
    bool sameClass = initIsClass && !dependent && canonicalClass(initTy, at) == canonicalClass(t, at);
    if (ClassDecl* u = typedUnionOf(t, at); u && !sameClass && !dependent && init->kind != NodeKind::BraceInitExpr && initTy && initTy->isKnown() &&
        !(initIsClass && conversionOperator(types.unqualified(types.stripRef(initTy)), t, at)) && // (`implicit operator InputAction()`: below)
        !ownConstructorTakes(u, t, Span<Expr*>{&init, 1}, at))
    {
      // `AIState s = Patrolling{1};`, `return Attacking{n};`: the alternative of the value's
      // type, constructed from it (design.md 8.5).
      size_t index = alternativeForValue(u, t, initTy, at);
      constructTypedUnion(u, t, addr, at, [&] { constructAlternative(u, t, addr, index, init, at); });
      return;
    }
    if (init->kind == NodeKind::FunctionalCastExpr && sameClass)
    {
      // `T(list)`: the list is a constructor's argument; `T{...}` has its list as the one argument.
      directInitialize(addr, t, static_cast<FunctionalCastExpr*>(init)->args, static_cast<FunctionalCastExpr*>(init)->braced, at,
                       !static_cast<FunctionalCastExpr*>(init)->braced);
      return;
    }
    if (sameClass && !init->ty->isReference() &&
        ((init->kind == NodeKind::NamedCastExpr && static_cast<NamedCastExpr*>(init)->castKind == Kw::static_cast_) || init->kind == NodeKind::CastExpr))
    {
      // `static_cast<T>(e)` and `(T)e`, a prvalue of T: the object itself direct-initialized from e, as `T(e)`
      // is (C++17's guaranteed elision), never a temporary moved into it.
      Expr* operand = init->kind == NodeKind::CastExpr ? static_cast<CastExpr*>(init)->operand : static_cast<NamedCastExpr*>(init)->operand;
      directInitialize(addr, t, Span<Expr*>{&operand, 1}, false, at, true);
      return;
    }
    if (init->kind == NodeKind::BraceInitExpr)
    {
      Expr* one = init; // constructInto sees the whole list: an InitializerList constructor, designators, or the fields
      constructInto(addr, t, Span<Expr*>{&one, 1}, at);
      return;
    }
    if (init->kind == NodeKind::CallExpr && sameClass && !init->ty->isReference())
    {
      // The result is built in place; a call that put it anywhere else would leave the
      // variable unset (`Chunk c = maker(5)` through operator() once did).
      Value v = callValue(static_cast<CallExpr*>(init), addr);
      if (isClass(v.ty) && v.text != addr)
        unsupported(at, "a call that built its " + types.toString(t, &symbols) + " result somewhere else than the object it initialises");
      return;
    }
    if (init->kind == NodeKind::CallExpr && dependent && !init->ty->isReference())
    {
      Value v = callValue(static_cast<CallExpr*>(init), "");
      if (!isClass(v.ty) || !v.isTemporary || canonicalClass(v.ty, at) != canonicalClass(t, at))
        unsupported(at, "initialising a " + types.toString(t, &symbols) + " from a call returning " + (v.ty ? types.toString(v.ty, &symbols) : std::string("?")));
      moveTemporary(addr, v, t, at);
      return;
    }
    if (init->kind == NodeKind::ParenExpr)
    {
      initializeFrom(addr, t, static_cast<ParenExpr*>(init)->inner, at, context);
      return;
    }
    // A call the checker could not type, evaluated once: an SSE operation clang's intrin.h has as a
    // macro (_mm_shuffle_ps) initialising a class that wraps its vector (float32x4) is made into it
    // by the class's constructor (constructFromVector); any other value is taken below.
    std::optional<Value> evaluated;
    if (init->kind == NodeKind::CallExpr && (!init->ty || !init->ty->isKnown()))
    {
      evaluated = rvalue(init);
      if (evaluated->ty && evaluated->ty->kind == TyKind::Vector)
      {
        constructFromVector(addr, t, *evaluated, true, at);
        return;
      }
    }
    if (!evaluated && init->ty && init->ty->isKnown() && !isClass(types.stripRef(init->ty)) && isClass(t))
    {
      // A non-class value: through a converting constructor (`String s = "text"`).
      Expr* one = init;
      constructInto(addr, t, Span<Expr*>{&one, 1}, at, false, copyInit);
      return;
    }
    if (!evaluated && initIsClass && !dependent && !sameClass)
    {
      // Another class: through a converting constructor, a base, or its conversion operator
      // (`String text = vec;` with `operator String()`), never by copying it as a t.
      Expr* one = init;
      constructInto(addr, t, Span<Expr*>{&one, 1}, at, false, copyInit);
      return;
    }
    // An object of the class that a constructor template takes better than the copy or move constructor (`W c = a;` of a
    // non-const a with a forwarding `template<typename T> implicit W(T&&)`): that template, as `W c(a)` runs it
    // (constructorTakesObject); or by its copy constructor `W(W&)`.
    if (!evaluated && sameClass && constructorTakesObject(t, init, at, copyInit))
    {
      Expr* one = init;
      constructInto(addr, t, Span<Expr*>{&one, 1}, at, false, copyInit);
      return;
    }
    // `T a = b + c;` and `T a = -b;`, an operator function's prvalue, builds the object itself, as a
    // call does (guaranteed elision): no temporary moved from, which a class with a copy or
    // destructor of its own sees, or a copy or move constructor of its own (`Outer m = o + n;` with a user
    // move constructor moved the result into m until 2026-11-09, found beside `This`); so does a fold's
    // last step (foldOverOperators). (Other classes keep the call the inliner can take.)
    bool operatorInPlace = !evaluated && sameClass &&
                           (init->kind == NodeKind::BinaryExpr || init->kind == NodeKind::UnaryExpr || init->kind == NodeKind::IndexExpr || init->kind == NodeKind::FoldExpr) &&
                           !init->ty->isReference() &&
                           !isLvalueExpression(init) && (needsDestruction(t, at) || !assignsBitwise(t, at) || !relocatesBitwise(t, at));
    const Node* outerOperator = inPlaceOperator;
    std::string outerSlot = inPlaceSlot;
    if (operatorInPlace)
    {
      inPlaceOperator = init;
      inPlaceSlot = addr;
    }
    Value src = evaluated ? *evaluated : rvalue(init);
    if (init->ty && init->ty->isReference())
      src.isTemporary = false; // (`static_cast<const T&>(make())`: an lvalue, whose object ends with the full expression)
    if (operatorInPlace)
    {
      inPlaceOperator = outerOperator;
      inPlaceSlot = outerSlot;
      if (src.text == addr)
        return;
    }
    if (!isClass(src.ty))
      unsupported(at, "initialising a class from a non-class value");
    if (canonicalClass(src.ty, at) != canonicalClass(t, at))
      unsupported(at, "initialising a " + types.toString(t, &symbols) + " from a " + types.toString(src.ty, &symbols) + " whose type the checker left open");
    constructFromValue(addr, src, init, t, at);
    return;
  }
  // `char text[16] = "edit me"` (also in braces or parentheses), `wchar_t name[8] = L"x"`: the
  // literal's characters and its terminating zero, the rest of the array zero.
  Expr* literal = init;
  while (literal && literal->kind == NodeKind::ParenExpr)
    literal = static_cast<ParenExpr*>(literal)->inner;
  if (literal && literal->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(literal)->args.size() == 1)
    literal = static_cast<BraceInitExpr*>(literal)->args[0];
  else if (literal && literal->kind == NodeKind::FunctionalCastExpr && t->kind == TyKind::Array && !static_cast<FunctionalCastExpr*>(literal)->braced &&
           static_cast<FunctionalCastExpr*>(literal)->args.size() == 1)
    literal = static_cast<FunctionalCastExpr*>(literal)->args[0]; // (`char text[16]("edit me")`, until 2026-12-23 an error)
  if (isStringFor(t, literal))
  {
    auto* l = static_cast<LiteralExpr*>(literal);
    uint32_t unitBytes = 1;
    size_t units = stringLiteralUnits(l, unitBytes);
    if (sizeOf(t->inner, at) != unitBytes)
      fail(at, "an array of " + types.toString(t->inner, &symbols) + " initialised from a string literal of " + std::to_string(unitBytes * 8) + "-bit characters");
    if (units > t->count)
      fail(at, "a string literal of " + std::to_string(units) + " characters initialises an array of " + std::to_string(t->count));
    storeZero(t, addr, at);
    if (declaredNames.claim("@llvm.memcpy.p0.p0.i64"))
      decls += "declare void @llvm.memcpy.p0.p0.i64(ptr, ptr, i64, i1)\n";
    fn += "  call void @llvm.memcpy.p0.p0.i64(ptr " + addr + ", ptr " + stringConstant(l) + ", i64 " +
          std::to_string(std::min<uint64_t>(units + 1, t->count) * unitBytes) + ", i1 false)\n";
    return;
  }
  if (t->kind == TyKind::Array && init->kind == NodeKind::FunctionalCastExpr && !static_cast<FunctionalCastExpr*>(init)->braced &&
      !static_cast<FunctionalCastExpr*>(init)->args.empty())
  {
    // `int a[3](1, 2)` (C++20, [dcl.init.general] 16.5): each value initializes an element whole (the
    // checker refused one that is no element: parentheses elide no braces), the rest value-initialized.
    storeZero(t, addr, at);
    initializeArrayElements(addr, t, static_cast<FunctionalCastExpr*>(init)->args, init); // (at the values: a failure the checker said is not said again)
    return;
  }
  if (t->kind == TyKind::Array && init->kind != NodeKind::BraceInitExpr)
  {
    // `auto [a, b, c] = arr;`: a structured binding's hidden object, an array copied from the one
    // it is given, element by element by their copy constructors (moved from an xvalue, `auto [a,
    // b] = move(arr)`), as [dcl.struct.bind] 1 has it (D, 2026-11-05: the hidden object was a
    // decayed pointer until then). Of anything else an array is no copy: an error, never the
    // value stored over it as a scalar's.
    const Ty* from = init->ty ? types.unqualified(types.stripRef(withCurrentArgs(init->ty))) : nullptr;
    if (!from || from->kind != TyKind::Array || from->count != t->count || types.unqualified(from->inner) != types.unqualified(t->inner))
      unsupported(at, "an array of " + types.toString(t, &symbols) + " initialised from " + (from ? types.toString(from, &symbols) : std::string("an expression of unknown type")));
    const Given given = givenBy(init);
    requireObjectCopy(t, given, at);
    transferArray(addr, lvalue(init), t, at, given, false);
    return;
  }
  if (init->kind == NodeKind::BraceInitExpr)
  {
    auto* bi = static_cast<BraceInitExpr*>(init);
    if (bi->args.empty())
    {
      storeZero(t, addr, at);
      // `Q arr[2] = {}`, `R arr[2]{}`: each element value-initialized, its default constructor run
      // or its default member initializers applied (D, 2026-11-05: zero alone left them out).
      if (t->kind == TyKind::Array && needsConstruction(t, at))
        constructArray(addr, t, at);
      return;
    }
    if (t->kind == TyKind::Array)
    {
      // Element by element, the braces of an element elided where it takes several values (`In
      // arr[2] = {1, 2, 3, 4}`), the elements the list leaves out value-initialized, as from `{}`
      // (initializeArrayElements); the rest of a scalar array zero.
      storeZero(t, addr, at);
      initializeArrayElements(addr, t, bi->args, at);
      return;
    }
    if (bi->designators.empty() && enumConstructs(t, bi->args))
    {
      constructEnum(addr, t, bi->args, at); // `Dir d{1, 2};`: a kpp enum's constructor (kovarex, 2026-11-11)
      return;
    }
    if (bi->args.size() != 1)
      unsupported(at, "this brace initializer");
    init = bi->args[0];
  }
  if (directList || enumValue)
  {
    store(convert(rvalue(init), t, at, true, ConversionContext::Direct), addr, t, at);
    return;
  }
  Value value = rvalue(init);
  if (context != ConversionContext::Unknown && isClass(value.ty))
    value = convert(value, t, at, false, context); // (`bool b = x;` takes no explicit operator bool, `bool b{x}` does)
  store(value, addr, t, at);
}

auto codegen::Emitter::withCurrentArgs(const Ty* t, int depth) -> const Ty*
{
  if (!t || !currentArgs || depth > 16 || !t->isKnown() || !types.isDependent(t))
    return t;
  switch (t->kind)
  {
    case TyKind::Param:
      for (auto& [d, a] : currentArgs->pairs)
        if (d == t->decl && a)
        {
          const Ty* bound = a;
          // (of one element's expansion: the pattern's mention of the pack, that element)
          if (a->kind == TyKind::Pack && currentArgs->elementIndex < a->args.size() &&
              std::find(currentArgs->elementPacks.begin(), currentArgs->elementPacks.end(), d) != currentArgs->elementPacks.end())
            bound = a->args[currentArgs->elementIndex];
          return types.qualified(bound, t->isConst || bound->isConst, t->isVolatile || bound->isVolatile);
        }
      return t;
    case TyKind::Pointer: return types.qualified(types.pointer(withCurrentArgs(t->inner, depth + 1)), t->isConst, t->isVolatile);
    case TyKind::LRef: return types.lref(withCurrentArgs(t->inner, depth + 1));
    case TyKind::RRef: return types.rref(withCurrentArgs(t->inner, depth + 1));
    case TyKind::Class:
    {
      std::vector<const Ty*> args;
      for (const Ty* a : t->args)
        args.push_back(withCurrentArgs(a, depth + 1));
      return types.qualified(types.classType(t->decl, Span<const Ty*>{args.data(), uint32_t(args.size())}), t->isConst, t->isVolatile);
    }
    case TyKind::Enum: // (an enumeration of a class template, named in its own code)
    {
      std::vector<const Ty*> args;
      for (const Ty* a : t->args)
        args.push_back(withCurrentArgs(a, depth + 1));
      return types.qualified(types.enumType(t->decl, Span<const Ty*>{args.data(), uint32_t(args.size())}), t->isConst, t->isVolatile);
    }
    default: return t;
  }
}

// Until 2026-11-08 `V<>::v()` was "V::v of the class template V without its argument Ts", and until 2026-12-22 `V<>::In::v()`,
// of a class nested in it, called a function that nothing defined, and `V<>::Dir::v()` had no instance.
auto codegen::Emitter::ofInstance(const Ty* t) -> bool
{
  if (!t->args.empty())
    return true;
  const Span<Decl*> params = instanceParamsOf(t->decl);
  return !params.empty() && std::all_of(params.begin(), params.end(), [](Decl* p) { return static_cast<TemplateParamDecl*>(p)->isPack; });
}

auto codegen::Emitter::enumInstance(const Ty* t) -> const Ty*
{
  t = t ? withCurrentArgs(types.unqualified(types.stripRef(t))) : nullptr;
  return t && t->kind == TyKind::Enum && ofInstance(t) && !types.isDependent(t) ? t : nullptr;
}

auto codegen::Emitter::relocatesBitwise(const Ty* t, Node* at, int depth) -> bool
{
  t = types.unqualified(types.stripRef(t));
  while (t->kind == TyKind::Array && t->inner)
    t = types.unqualified(t->inner);
  if (isLambda(t) && depth <= 32)
  {
    for (auto& [index, ft] : closureValueFields(t, at))
      if (!relocatesBitwise(ft, at, depth + 1))
        return false;
    return true;
  }
  if (!isClass(t) || depth > maxClassNesting)
    return true;
  const Ty* key = canonicalClass(t, at);
  noteLayout(key);
  if (auto it = bitwiseRelocation.find(key); it != bitwiseRelocation.end())
    return it->second;
  bitwiseRelocation[key] = true; // (a guard: no class holds itself by value, and a reference member is not followed)
  ClassDecl* c = classDef(key->decl, at);
  bool bitwise = !c->isTypedUnion;
  if (bitwise)
  {
    const GlobalScope::CopyConstructors own = global.copyConstructorsOf(key);
    auto written = [](FunctionDecl* f) { return f && !(f->flags & (DF_Default | DF_Delete)); };
    bitwise = !written(own.copy) && !written(own.copyNonConst) && !written(own.move); // `IDConnector(IDConnector&& other)`, `T(const T&)` of its own
  }
  if (bitwise)
  {
    const StructInfo& info = structFor(key, at);
    std::vector<const Ty*> fields = info.fieldTypes;
    // A reference member is an address, whatever it refers to. Followed as a member by value until 2026-11-29, it led
    // back to a class whose answer was still being worked out, taken as true: whichever class an emitter was asked about
    // first decided the others' answers, and a class holding a member with a copy constructor of its own was copied
    // bitwise (spec classes/implicit_copy_with_a_reference_cycle; the game's IR changed from one build to the next).
    for (const Ty* f : fields)
      if (!f->isReference() && !relocatesBitwise(f, at, depth + 1))
        bitwise = false;
  }
  bitwiseRelocation[key] = bitwise;
  return bitwise;
}

auto codegen::Emitter::assignsBitwise(const Ty* t, Node* at, int depth) -> bool
{
  t = types.unqualified(types.stripRef(t));
  while (t->kind == TyKind::Array && t->inner)
    t = types.unqualified(t->inner);
  if (!isClass(t) || depth > maxClassNesting)
    return true;
  const Ty* key = canonicalClass(t, at);
  noteLayout(key);
  if (auto it = bitwiseAssignment.find(key); it != bitwiseAssignment.end())
    return it->second;
  bitwiseAssignment[key] = true; // (a guard: no class holds itself by value, and a reference member is not followed)
  ClassDecl* c = classDef(key->decl, at);
  bool bitwise = !c->isTypedUnion;
  if (bitwise)
  {
    TemplateArgs args = global.classArgsOf(key);
    ArgsScope scope(*this, &args);
    for (Decl* m : c->members)
    {
      if (m->kind != NodeKind::FunctionDecl || (m->flags & (DF_Default | DF_Delete)) || !m->templateParams.empty())
        continue;
      auto* f = static_cast<FunctionDecl*>(m);
      bool isAssignment = !f->name.empty() && f->name.last().special == 2 && P(f->name.last().opToken) == P::Assign;
      if (!isAssignment || f->params.size() != 1 || !memberHolds(f, args))
        continue;
      const Ty* pt = declType(f->params[0]);
      if (pt && pt->isReference() && isClass(pt->inner) && classKey(pt->inner) == classKey(key))
        bitwise = false;
    }
  }
  if (bitwise)
  {
    const StructInfo& info = structFor(key, at);
    std::vector<const Ty*> fields = info.fieldTypes;
    for (const Ty* f : fields)
      if (!f->isReference() && !assignsBitwise(f, at, depth + 1)) // (as relocatesBitwise: a reference member is an address)
        bitwise = false;
  }
  bitwiseAssignment[key] = bitwise;
  return bitwise;
}

auto codegen::Emitter::moveTemporary(const std::string& dst, Value src, const Ty* t, Node* at) -> void
{
  for (size_t i = statementTemps.size(); i-- > 0;)
    if (statementTemps[i].addr == src.text)
    {
      statementTemps.erase(statementTemps.begin() + i);
      break;
    }
  if (isClass(t) && structFor(t, at).empty)
    return; // no state, and as a base maybe no bytes of its own (the next member's)
  if (isClass(t) && !relocatesBitwise(t, at) && !(src.ty && classKey(types.stripRef(src.ty)) != classKey(t)) && movableByConstructor(t, at))
  {
    // (Where the object could be built in place, it is: a call's result, an argument. Here it was
    // built elsewhere first; a class that may know its own address is moved by its constructor.)
    moveConstruct(dst, src.text, t, at);
    destroy(src.text, t, at);
    return;
  }
  copyBytes(dst, src.text, t, at);
  if (isClass(t) && src.ty && classKey(types.stripRef(src.ty)) != classKey(t))
    storeVptrs(dst, structFor(t, at)); // a temporary of a derived class, sliced
}

auto codegen::Emitter::newObjectSlot(const Ty* t, Node* at) -> std::string
{
  std::string slot = "%o" + std::to_string(temp++);
  allocas += "  " + slot + " = alloca " + llType(t, at) + alignSuffix(t, 0, at) + "\n";
  return slot;
}
