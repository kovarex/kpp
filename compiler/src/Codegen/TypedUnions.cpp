// struct Emitter's members: typed unions; their declarations in TypedUnions.hpp, part of the
// struct's body in Codegen/Emitter.hpp. A translation unit of its own since 2026-11-05 (codegen.cpp
// split, stage 2), moved without a change.
#include "Emitter.hpp"

auto codegen::Emitter::typedUnionOf(const Ty* t, Node* at) -> ClassDecl*
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!isClass(t))
    return nullptr;
  ClassDecl* c = classDef(t->decl, at);
  return c && c->isTypedUnion ? c : nullptr;
}

auto codegen::Emitter::tagAddress(ClassDecl* c, const Ty* t, const std::string& obj, Node* at) -> std::string
{
  std::string addr;
  if (!fieldAddress(types.unqualified(types.stripRef(t)), c->tagField, obj, addr, at))
    unsupported(at, "a typed union without its tag");
  return addr;
}

auto codegen::Emitter::loadTag(ClassDecl* c, const Ty* t, const std::string& obj, Node* at) -> std::string
{
  return load(tagAddress(c, t, obj, at), tagType(c), at).text;
}

auto codegen::Emitter::alternativeType(ClassDecl* c, const Ty* t, size_t index, Node* at) -> const Ty*
{
  const Ty* cls = canonicalClass(types.unqualified(types.stripRef(t)), at);
  const Ty* alt = global.typeOfDeclIn(c->alternatives[index], global.classArgsOf(cls));
  if (!alt || !alt->isKnown())
    unsupported(at, "an alternative of a typed union whose type is unknown");
  return alt;
}

auto codegen::Emitter::alternativeSlot(ClassDecl* c, const Ty* t, const std::string& obj, size_t index, Node* at) -> std::string
{
  std::string addr;
  if (!fieldAddress(types.unqualified(types.stripRef(t)), c->alternatives[index], obj, addr, at))
    unsupported(at, "a typed union without its storage");
  return addr;
}

auto codegen::Emitter::alternativeAddress(ClassDecl* c, const Ty* t, const std::string& obj, size_t index, Node* at) -> std::string
{
  std::string slot = alternativeSlot(c, t, obj, index, at);
  if (!boxedAlternative(c, t, index, at))
    return slot;
  std::string p = newTemp(); // (a boxed alternative: the address its storage holds)
  append(fn, "  ", p, " = load ptr, ptr ", slot, "\n");
  return p;
}

auto codegen::Emitter::typedUnionOfStorage(Decl* m) -> ClassDecl*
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

auto codegen::Emitter::boxesAlternative(ClassDecl* u, const TemplateArgs& args, const Ty* altTy, Node* at) -> bool
{
  if (!u->inlineLimit)
    return false;
  std::optional<int64_t> limit;
  {
    ArgsScope scope(*this, &args);
    ConstContextScope context(*this, u);
    Restore<ParsedFile*> fileRestore(currentFile);
    currentFile = u->file ? u->file : currentFile;
    limit = requiredInteger(u->inlineLimit);
  }
  if (!limit || *limit <= 0)
    fail(at, "inline(N) of the typed union " + writtenName(u) + " is no constant positive number of bytes");
  if (sizeOf(altTy, at) <= uint64_t(*limit))
    return false;
  if (alignOf(altTy, at) > 16)
    unsupported(at, "an alternative of the typed union " + writtenName(u) + " kept on the heap and aligned to more than 16 bytes");
  return true;
}

auto codegen::Emitter::boxedAlternative(ClassDecl* c, const Ty* t, size_t index, Node* at) -> bool
{
  if (!c->inlineLimit)
    return false;
  const Ty* cls = canonicalClass(types.unqualified(types.stripRef(t)), at);
  auto found = boxedAlternatives.find(cls);
  if (found == boxedAlternatives.end())
  {
    std::vector<char> answers;
    for (size_t i = 0; i < c->alternatives.size(); ++i)
      answers.push_back(boxesAlternative(c, global.classArgsOf(cls), alternativeType(c, cls, i, at), at) ? 1 : 0);
    found = boxedAlternatives.emplace(cls, std::move(answers)).first;
  }
  return found->second[index] != 0;
}

auto codegen::Emitter::placeForAlternative(ClassDecl* c, const Ty* t, const std::string& obj, size_t index, Node* at) -> std::string
{
  std::string slot = alternativeSlot(c, t, obj, index, at);
  if (!boxedAlternative(c, t, index, at))
    return slot;
  // The allocation, freed if the construction throws (as new's: the union holds none meanwhile).
  const Ty* altTy = alternativeType(c, t, index, at);
  ensureMalloc();
  std::string p = newTemp();
  emitCall(p + " = ", "ptr @malloc(i64 " + std::to_string(std::max<uint64_t>(sizeOf(altTy, at), 1)) + ")", false);
  checkAllocation(p, at);
  append(fn, "  store ptr ", p, ", ptr ", slot, "\n");
  Object allocation{p, altTy};
  allocation.unwindOnly = true;
  allocation.freeMemory = true;
  statementTemps.push_back(allocation);
  boxesBuilding.push_back(statementTemps.size() - 1);
  return p;
}

auto codegen::Emitter::builtAlternative(ClassDecl* c, const Ty* t, size_t index, Node* at) -> void
{
  if (!boxedAlternative(c, t, index, at))
    return;
  statementTemps.erase(statementTemps.begin() + ptrdiff_t(boxesBuilding.back()));
  boxesBuilding.pop_back();
}

auto codegen::Emitter::buildAlternativeFrom(ClassDecl* c, const Ty* t, const std::string& dst, const std::string& src, size_t index, Given given,
                                            Node* at) -> void
{
  const Ty* altTy = alternativeType(c, t, index, at);
  if (!boxedAlternative(c, t, index, at))
  {
    std::string to = alternativeSlot(c, t, dst, index, at), from = alternativeSlot(c, t, src, index, at);
    transferPart(to, from, altTy, at, given);
    return;
  }
  std::string toSlot = alternativeSlot(c, t, dst, index, at), fromSlot = alternativeSlot(c, t, src, index, at);
  std::string from = newTemp();
  append(fn, "  ", from, " = load ptr, ptr ", fromSlot, "\n");
  if (given == Given::Ending)
  {
    // The allocation changes hands; the source holds none (reading it stops on the check).
    append(fn, "  store ptr ", from, ", ptr ", toSlot, "\n");
    append(fn, "  store ptr null, ptr ", fromSlot, "\n");
    return;
  }
  // A copy: a new allocation of the value, none of a source that holds none (moved from).
  std::string none = newTemp(), copyL = newLabel("boxed.copy"), noneL = newLabel("boxed.none"), doneL = newLabel("boxed.copied");
  append(fn, "  ", none, " = icmp eq ptr ", from, ", null\n");
  append(fn, "  br i1 ", none, ", label %", noneL, ", label %", copyL, "\n");
  blockTerminated = true;
  startBlock(noneL);
  append(fn, "  store ptr null, ptr ", toSlot, "\n");
  emitBranch(doneL);
  startBlock(copyL);
  std::string to = placeForAlternative(c, t, dst, index, at);
  transferPart(to, from, altTy, at, given);
  builtAlternative(c, t, index, at);
  emitBranch(doneL);
  startBlock(doneL);
}

auto codegen::Emitter::destroyBoxed(ClassDecl* c, const Ty* t, const std::string& obj, size_t index, Node* at) -> void
{
  // A boxed alternative: its value destroyed and its allocation freed, none for one moved from.
  const Ty* altTy = alternativeType(c, t, index, at);
  std::string p = alternativeAddress(c, t, obj, index, at), some = newTemp(), freeL = newLabel("boxed.free"), doneL = newLabel("boxed.freed");
  append(fn, "  ", some, " = icmp ne ptr ", p, ", null\n");
  append(fn, "  br i1 ", some, ", label %", freeL, ", label %", doneL, "\n");
  blockTerminated = true;
  startBlock(freeL);
  if (needsDestruction(altTy, at))
    destroy(p, altTy, at);
  ensureMalloc();
  emitCall("", "void @free(ptr " + p + ")", false);
  emitBranch(doneL);
  startBlock(doneL);
}

auto codegen::Emitter::alternativeForValue(ClassDecl* c, const Ty* t, const Ty* valueTy, Node* at) -> size_t
{
  const Ty* v = types.typedUnionValueType(valueTy); // (references and const removed, a function's pointer: design.md 8.5)
  std::vector<size_t> found;
  for (size_t i = 0; i < c->alternatives.size(); ++i)
    if (types.unqualified(alternativeType(c, t, i, at)) == v)
      found.push_back(i);
  auto name = [&](size_t i) { return sym(static_cast<EnumeratorDecl*>(static_cast<EnumDecl*>(c->tagEnum)->enumerators[i])->name); };
  if (found.empty())
    fail(at, "the typed union " + writtenName(c) + " has no alternative of type " + types.toString(v, &symbols));
  if (found.size() > 1)
    fail(at, "a " + types.toString(v, &symbols) + " is ambiguous for the typed union " + writtenName(c) + ": its alternatives " +
                 name(found[0]) + " and " + name(found[1]) + " both have that type (name one: " + writtenName(c) + "(" + writtenName(c) +
                 "::" + name(found[0]) + ", value), or u[" + name(found[0]) + "] = value)");
  return found[0];
}

auto codegen::Emitter::setsAlternative(ClassDecl* c, const Ty* t, const Ty* valueTy, Node* at) -> bool
{
  const Ty* v = types.typedUnionValueType(valueTy);
  size_t found = 0;
  for (size_t i = 0; i < c->alternatives.size(); ++i)
    found += types.unqualified(alternativeType(c, t, i, at)) == v ? 1 : 0;
  return found == 1;
}

auto codegen::Emitter::constantTag(ClassDecl* c, Expr* e) -> std::optional<int64_t>
{
  Expr* x = e;
  while (x && x->kind == NodeKind::ParenExpr)
    x = static_cast<ParenExpr*>(x)->inner;
  if (x && x->kind == NodeKind::MemberExpr)
  {
    auto* m = static_cast<MemberExpr*>(x);
    const Ty* bt = m->base && m->base->ty ? types.stripRef(m->base->ty) : nullptr;
    if (bt && bt->kind == TyKind::Member && !m->member.empty() && sym(m->member.last().symbol) == "tag")
      if (int64_t index = descriptorAlternative(c, bt); index >= 0)
        return index;
  }
  return evalConst(e);
}

auto codegen::Emitter::descriptorAlternative(ClassDecl* c, const Ty* descriptor) -> int64_t
{
  if (!descriptor || descriptor->kind != TyKind::Member)
    return -1;
  for (size_t i = 0; i < c->alternatives.size(); ++i)
    if (c->alternatives[i] == descriptor->decl)
      return int64_t(i);
  return -1;
}

auto codegen::Emitter::alternativeIndex(ClassDecl* c, IndexExpr* i, Node* at) -> size_t
{
  if (i->args.size() != 1)
    unsupported(at, "a typed union indexed with more than one alternative");
  const Ty* indexTy = i->args[0]->ty ? types.stripRef(i->args[0]->ty) : nullptr;
  // `u[UpgradeID::Item]`: the checker read the name as the alternative's tag (its creator is `UpgradeID::Item(value)`),
  // which the constant folding would look up again by its qualified name (coordinator 2026-11-23).
  Expr* index = i->args[0];
  while (index && index->kind == NodeKind::ParenExpr)
    index = static_cast<ParenExpr*>(index)->inner;
  if (index && index->kind == NodeKind::NameExpr && c->tagEnum)
    if (Decl* d = static_cast<NameExpr*>(index)->resolved; d && d->kind == NodeKind::EnumeratorDecl && d->parent == c->tagEnum)
    {
      const auto& tags = static_cast<EnumDecl*>(c->tagEnum)->enumerators;
      for (size_t k = 0; k < tags.size() && k < c->alternatives.size(); ++k)
        if (tags[k] == d)
          return k;
    }
  std::optional<int64_t> v = indexTy && indexTy->kind == TyKind::Member ? descriptorAlternative(c, indexTy) : evalConst(i->args[0]);
  if (!v || *v < 0 || size_t(*v) >= c->alternatives.size())
    unsupported(at, "a typed union indexed with something other than one of its alternatives");
  return size_t(*v);
}

auto codegen::Emitter::alternativeLvalue(ClassDecl* c, Value base, IndexExpr* i, Node* at, bool check) -> std::string
{
  size_t index = alternativeIndex(c, i, at);
  if (check)
  {
    std::string tag = loadTag(c, base.ty, base.text, at);
    std::string same = newTemp();
    append(fn, "  ", same, " = icmp eq ", llType(tagType(c), at), " ", tag, ", ", decimal(index), "\n");
    std::string okL = newLabel("alt.ok"), failL = newLabel("alt.fail");
    append(fn, "  br i1 ", same, ", label %", okL, ", label %", failL, "\n");
    startBlock(failL);
    auto [line, column] = lineColumnOf(at->token);
    callAssertFailed(line, column, cStringConstant("the typed union holds another alternative"));
    fn += "  unreachable\n";
    startBlock(okL);
  }
  std::string addr = alternativeAddress(c, base.ty, base.text, index, at);
  if (check && boxedAlternative(c, base.ty, index, at))
  {
    // A boxed alternative moved from holds no allocation: reading it stops here, never at null.
    std::string none = newTemp(), okL = newLabel("boxed.ok"), failL = newLabel("boxed.fail");
    append(fn, "  ", none, " = icmp eq ptr ", addr, ", null\n");
    append(fn, "  br i1 ", none, ", label %", failL, ", label %", okL, "\n");
    startBlock(failL);
    auto [line, column] = lineColumnOf(at->token);
    callAssertFailed(line, column, cStringConstant("the typed union's alternative was moved from"));
    fn += "  unreachable\n";
    startBlock(okL);
  }
  return addr;
}

auto codegen::Emitter::setTag(ClassDecl* c, const Ty* t, const std::string& obj, size_t index, Node* at) -> void
{
  append(fn, "  store ", llType(tagType(c), at), " ", decimal(index), ", ptr ", tagAddress(c, t, obj, at), "\n");
}

auto codegen::Emitter::constructAlternative(ClassDecl* c, const Ty* t, const std::string& obj, size_t index, Expr* init, Node* at) -> void
{
  // Holding none while the alternative is built (valueless: the tag Tag::count, which no switch on
  // it takes), its own tag once it is: a construction that throws leaves a union nothing destroys
  // again, as std::variant's valueless_by_exception (until 2026-11-06 the tag came first, and the
  // union destroyed the alternative never built: E's battery, kpp/typed_union_alternative_that_throws_is_not_destroyed).
  setTag(c, t, obj, c->alternatives.size(), at);
  const Ty* altTy = alternativeType(c, t, index, at);
  std::string addr = placeForAlternative(c, t, obj, index, at);
  partOf(addr, obj);
  if (init)
    initializeFrom(addr, altTy, init, at);
  else if (isClass(altTy))
    defaultConstruct(addr, altTy, at);
  else if (altTy->kind == TyKind::Array && needsDestruction(altTy, at))
    constructArray(addr, altTy, at);
  else
    storeZero(altTy, addr, at);
  builtAlternative(c, t, index, at);
  setTag(c, t, obj, index, at);
}

auto codegen::Emitter::destroyAlternative(ClassDecl* c, const Ty* t, const std::string& obj, Node* at) -> void
{
  auto destroyed = [&](size_t i) { return boxedAlternative(c, t, i, at) || needsDestruction(alternativeType(c, t, i, at), at); };
  // More than two alternatives to destroy: through the union's helper, not a switch spelled out here.
  // The game's InputAction (120 alternatives) is set alternative by alternative in its loading
  // (`this[a.tag] = input.load<a.type>()` in a `for constexpr` over them), each setting destroying the
  // one held first: 120 such switches in one function, 13.7 MB of IR (factorio-test debug, 2026-11-23).
  size_t count = 0;
  for (size_t i = 0; i < c->alternatives.size(); ++i)
    count += destroyed(i) ? 1 : 0;
  if (count > 2 && types.stripRef(t) != alternativeHelperFor)
  {
    bool mayThrow = false;
    for (size_t i = 0; i < c->alternatives.size() && !mayThrow; ++i)
      mayThrow = destroyed(i) && destructionMayThrow(alternativeType(c, t, i, at), at);
    callDestructor(alternativeDestructorHelper(c, t, at), obj, mayThrow);
    return;
  }
  forHeldAlternative(c, t, obj, at, destroyed,
                     [&](size_t i)
                     {
                       if (boxedAlternative(c, t, i, at))
                         destroyBoxed(c, t, obj, i, at);
                       else
                         destroy(alternativeAddress(c, t, obj, i, at), alternativeType(c, t, i, at), at);
                     });
}

auto codegen::Emitter::alternativeDestructorHelper(ClassDecl* c, const Ty* t, Node* at) -> std::string
{
  t = types.stripRef(t);
  std::string name = "@kpp.dtor.alt." + structFor(t, at).name.substr(8);
  auto lock = sharedLock(); // its name claimed (claimSharedHelper, which says when the lock is held over its emission)
  if (!claimSharedHelper(name, lock))
    return name;
  FunctionState saved = saveState();
  std::string savedOverride = funcletOverride;
  const Ty* savedHelperFor = alternativeHelperFor;
  alternativeHelperFor = t; // (its own body spells the switch out)
  funcletOverride.clear();
  resetFunctionState();
  choicesRecorded = false;
  auto restore = [&]
  {
    restoreState(saved);
    funcletOverride = savedOverride;
    alternativeHelperFor = savedHelperFor;
  };
  try
  {
    bool mayThrow = false;
    for (size_t i = 0; i < c->alternatives.size() && !mayThrow; ++i)
      mayThrow = destructionMayThrow(alternativeType(c, t, i, at), at);
    noexceptDestructorHelper = !mayThrow;
    startBody();
    destroyAlternative(c, t, "%o", at);
    fn += "  ret void\n";
    shared += sharedComdat(name) + "define linkonce_odr void " + name + "(ptr %o) comdat " + (usesEH ? "personality ptr " + personality() + " " : std::string()) +
              "{\nentry:\n" + allocas + fn + ehBlocks + "}\n";
  }
  catch (Unsupported&)
  {
    restore();
    ++sh.failuresRemembered; // (marked emitted: its later uses do not fail)
    throw;
  }
  restore();
  return name;
}

auto codegen::Emitter::ownMembers(ClassDecl* c, const Ty* t, Node* at) -> std::vector<std::pair<uint32_t, Decl*>>
{
  // (The storage of the alternatives is the anonymous union that they are the members of; the tag is
  // c->tagField. Until 2026-11-16 every operation below saw only those two, and a member was never
  // built, copied or destroyed: kpp/typed_union_data_members. Until 2026-12-25 an anonymous struct or union
  // among the members was taken for that storage: kpp/typed_union_anonymous_member_is_copied_and_assigned.)
  const StructInfo& info = structFor(t, at);
  const Decl* const storage = c->alternatives.empty() ? nullptr : c->alternatives[0]->parent;
  std::vector<std::pair<uint32_t, Decl*>> members;
  for (Decl* d : info.fieldDecls)
    if (d != c->tagField && d != storage)
      members.push_back({fieldIndexOf(info, d), d});
  return members;
}

auto codegen::Emitter::ownConstructorTakes(ClassDecl* c, const Ty* t, Span<Expr*> args, Node* at) -> bool
{
  if (!hasUserConstructors(c))
    return false;
  FunctionDecl* f = findConstructor(t, argTypesOf(args), at);
  return f && !(f->flags & DF_Default);
}

auto codegen::Emitter::initializeOwnMembers(ClassDecl* c, const Ty* t, const std::string& addr, InlineParts& parts, Node* at,
                                            Span<FunctionDecl::CtorInit> inits) -> void
{
  std::vector<std::pair<uint32_t, Decl*>> members = ownMembers(c, t, at);
  if (members.empty())
    return;
  // The class's member initialization: the members by a constructor's initializers or their default
  // member initializers, the tag left zero, the alternatives' storage untouched (no alternative has an
  // initializer).
  initializeMembers(addr, t, inits, at);
  const StructInfo& info = structFor(t, at);
  for (auto& [index, d] : members)
    parts.built(gep(info.name, addr, index), info.fieldTypes[index]);
}

auto codegen::Emitter::defaultConstructTypedUnion(ClassDecl* c, const Ty* t, const std::string& addr, Node* at) -> void
{
  constructTypedUnion(c, t, addr, at, [&]
  {
    if (!c->alternatives.empty())
      constructAlternative(c, t, addr, 0, nullptr, at);
  });
}

auto codegen::Emitter::copyTypedUnion(ClassDecl* c, const Ty* t, const std::string& dst, const std::string& src, Given given, Node* at) -> void
{
  // In layout order, as memberwiseConstruct: the members, each destroyed if a later part's copy
  // throws, then the alternative (a valueless source copies as valueless).
  const StructInfo& info = structFor(t, at);
  InlineParts parts(*this, at);
  for (auto& [index, d] : ownMembers(c, t, at))
  {
    const Ty* ft = info.fieldTypes[index];
    std::string to = gep(info.name, dst, index), from = gep(info.name, src, index);
    transferPart(to, from, ft, at, GlobalScope::partGiven(given, false, d->flags & DF_Mutable));
    parts.built(to, ft);
  }
  copyAlternative(c, t, dst, src, given, at);
}

auto codegen::Emitter::assignTypedUnion(ClassDecl* c, const Ty* t, const std::string& dst, const std::string& src, bool move, Node* at) -> void
{
  // One alternative in both: its operator=, as std::variant. Else the alternative held goes, the
  // source's alternative and tag come. Nothing for `u = u`, which copied from the alternative it
  // had destroyed (until 2026-11-06: a String's freed text).
  std::string same = newTemp(), assignL = newLabel("union.assign"), heldL = newLabel("union.same"), otherL = newLabel("union.other"),
              doneL = newLabel("union.assigned");
  append(fn, "  ", same, " = icmp eq ptr ", dst, ", ", src, "\n");
  append(fn, "  br i1 ", same, ", label %", doneL, ", label %", assignL, "\n");
  startBlock(assignL);
  move = move && global.typedUnionMoves(t);
  assignOwnMembers(c, t, dst, src, move, at); // (its own members first, in layout order)
  std::string sameTag = newTemp(), toTag = loadTag(c, t, dst, at), fromTag = loadTag(c, t, src, at);
  append(fn, "  ", sameTag, " = icmp eq ", llType(tagType(c), at), " ", toTag, ", ", fromTag, "\n");
  append(fn, "  br i1 ", sameTag, ", label %", heldL, ", label %", otherL, "\n");
  startBlock(heldL);
  assignHeldAlternative(c, t, dst, src, move, at);
  emitBranch(doneL);
  startBlock(otherL);
  if (move)
  {
    destroyAlternative(c, t, dst, at);
    copyAlternative(c, t, dst, src, Given::Ending, at);
  }
  else
    copyOverAlternative(c, t, dst, src, at);
  emitBranch(doneL);
  startBlock(doneL);
}

auto codegen::Emitter::typedUnionThroughHelper(ClassDecl* c, const Ty* t, Node* at) -> bool
{
  return c->alternatives.size() > 2 && mayHaveHelper(memberwiseCalls(t, at));
}

auto codegen::Emitter::copyHelper(const Ty* t, Given given, bool assign, Node* at) -> std::string
{
  const bool move = given == Given::Ending;
  std::string name = std::string(assign ? (move ? "@kpp.moveassign." : given == Given::Lvalue ? "@kpp.assignnonconst." : "@kpp.assign.") :
                                 move ? "@kpp.move." : given == Given::Lvalue ? "@kpp.copynonconst." : "@kpp.copy.") +
                     structFor(t, at).name.substr(8);
  auto lock = sharedLock(); // its name claimed (claimSharedHelper, which says when the lock is held over its emission)
  if (!claimSharedHelper(name, lock))
    return name;
  FunctionState saved = saveState();
  std::string savedOverride = funcletOverride;
  funcletOverride.clear();
  resetFunctionState();
  choicesRecorded = false;
  try
  {
    ClassDecl* c = classDef(t->decl, at);
    startBody();
    if (assign && c->isTypedUnion)
      assignTypedUnion(c, t, "%dst", "%src", move, at);
    else if (assign)
      memberwiseAssign("%dst", "%src", t, at, given);
    else if (c->isTypedUnion)
      copyTypedUnion(c, t, "%dst", "%src", given, at);
    else
      memberwiseConstruct("%dst", "%src", t, at, given);
    fn += "  ret void\n";
    shared += sharedComdat(name) + "define linkonce_odr void " + name + "(ptr %dst, ptr %src) comdat " +
              (usesEH ? "personality ptr " + personality() + " " : std::string()) + "{\nentry:\n" + allocas + fn + ehBlocks + "}\n";
  }
  catch (Unsupported&)
  {
    restoreState(saved);
    funcletOverride = savedOverride;
    ++sh.failuresRemembered; // (marked emitted: its later uses do not fail)
    throw;
  }
  restoreState(saved);
  funcletOverride = savedOverride;
  return name;
}

auto codegen::Emitter::destroyTypedUnion(ClassDecl* c, const Ty* t, const std::string& addr, Node* at) -> void
{
  destroyAlternative(c, t, addr, at);
  const StructInfo& info = structFor(t, at);
  std::vector<std::pair<uint32_t, Decl*>> members = ownMembers(c, t, at);
  for (size_t i = members.size(); i-- > 0;)
  {
    const Ty* ft = info.fieldTypes[members[i].first];
    if (!ft->isReference() && needsDestruction(ft, at))
      destroy(gep(info.name, addr, members[i].first), ft, at);
  }
}

auto codegen::Emitter::assignOwnMembers(ClassDecl* c, const Ty* t, const std::string& dst, const std::string& src, bool move, Node* at) -> void
{
  const StructInfo& info = structFor(t, at);
  for (auto& [index, d] : ownMembers(c, t, at))
  {
    std::string to = gep(info.name, dst, index), from = gep(info.name, src, index);
    transferPart(to, from, info.fieldTypes[index], at, move ? Given::Ending : Given::ConstLvalue, true);
  }
}

auto codegen::Emitter::copyAlternative(ClassDecl* c, const Ty* t, const std::string& dst, const std::string& src, Given given, Node* at) -> void
{
  // (dst holds none, valueless, until the copy is built: a copy that throws leaves dst nothing to
  // destroy, as constructAlternative; a valueless src copies as valueless.)
  std::string tag = loadTag(c, t, src, at);
  setTag(c, t, dst, c->alternatives.size(), at);
  forHeldAlternative(c, t, src, at, [&](size_t) { return true; }, [&](size_t i) { buildAlternativeFrom(c, t, dst, src, i, given, at); });
  fn += "  store " + llType(tagType(c), at) + " " + tag + ", ptr " + tagAddress(c, t, dst, at) + "\n";
}

auto codegen::Emitter::copiedFirst(ClassDecl* c, const Ty* t, size_t index, Node* at) -> bool
{
  const Ty* altTy = alternativeType(c, t, index, at);
  return !boxedAlternative(c, t, index, at) && isClass(altTy) && global.constructsWithoutThrowing(altTy, Given::Ending) &&
         !global.constructsWithoutThrowing(altTy, Given::ConstLvalue); // (a boxed one's copy is a new allocation: buildAlternativeFrom)
}

auto codegen::Emitter::copyOverAlternative(ClassDecl* c, const Ty* t, const std::string& dst, const std::string& src, Node* at) -> void
{
  auto copied = [&](size_t i) { return copiedFirst(c, t, i, at); };
  bool any = false;
  for (size_t i = 0; i < c->alternatives.size(); ++i)
    any = any || copied(i);
  if (!any)
  {
    destroyAlternative(c, t, dst, at);
    copyAlternative(c, t, dst, src, Given::ConstLvalue, at);
    return;
  }
  // The copy: a union holding none, unless src's alternative is one of those. Only its alternative
  // is built, never the union's own members, so it is destroyed as an alternative, below, not as a
  // temporary of the union (which destroyed members never built: kpp/typed_union_data_members).
  // Nothing between can throw but a destructor: the moves to dst cannot, and the copies made there
  // leave the copy holding none.
  std::string copy = newObjectSlot(t, at);
  setTag(c, t, copy, c->alternatives.size(), at);
  forHeldAlternative(c, t, src, at, copied, [&](size_t i)
  {
    std::string to = alternativeAddress(c, t, copy, i, at), from = alternativeAddress(c, t, src, i, at);
    transferPart(to, from, alternativeType(c, t, i, at), at, Given::ConstLvalue);
    setTag(c, t, copy, i, at);
  });
  destroyAlternative(c, t, dst, at);
  std::string tag = loadTag(c, t, src, at);
  setTag(c, t, dst, c->alternatives.size(), at);
  forHeldAlternative(c, t, src, at, [&](size_t) { return true; }, [&](size_t i)
  {
    if (!copied(i))
    {
      buildAlternativeFrom(c, t, dst, src, i, Given::ConstLvalue, at);
      return;
    }
    std::string to = alternativeAddress(c, t, dst, i, at), from = alternativeAddress(c, t, copy, i, at);
    transferPart(to, from, alternativeType(c, t, i, at), at, Given::Ending);
  });
  fn += "  store " + llType(tagType(c), at) + " " + tag + ", ptr " + tagAddress(c, t, dst, at) + "\n";
  destroyAlternative(c, t, copy, at);
}

auto codegen::Emitter::convertsToUnion(ClassDecl* c, const Ty* t, BinaryExpr* b) -> bool
{
  const Ty* from = types.stripRef(b->rhs->ty);
  return !setsAlternative(c, t, from, b) &&
         (findConstructor(t, {argumentType(b->rhs, b->rhs->ty, types)}, b) || (isClass(from) && conversionOperator(conversionObject(b->rhs), t, b)));
}

auto codegen::Emitter::assignAlternative(BinaryExpr* b, IndexExpr* named) -> Value
{
  Value base = rvalue(named->base);
  ClassDecl* c = typedUnionOf(base.ty, b);
  size_t index = alternativeIndex(c, named, b);
  if (static_cast<VariableDecl*>(c->alternatives[index])->voidAlternative)
  {
    // `u[Stop] = void()` (design.md 8.5): the alternative held goes and the void one is set; the union's own
    // members stay as they are.
    rvalue(b->rhs);
    destroyAlternative(c, base.ty, base.text, b);
    constructAlternative(c, base.ty, base.text, index, nullptr, b);
    return Value{"", types.voidType(), false};
  }
  return setAlternative(c, base.ty, base.text, index, b->rhs, b, b);
}

auto codegen::Emitter::setAlternative(ClassDecl* c, const Ty* t, const std::string& obj, size_t index, Expr* rhs, BinaryExpr* named, Node* at) -> Value
{
  // As std::variant ([variant.assign], design.md 8.5). The right operand comes first: it may read
  // what the union holds, and if evaluating it throws the union keeps its alternative. The
  // alternative held then takes it by its operator=. Another goes, the union holding none meanwhile
  // (constructAlternative), and the alternative is built in its place from what the operand made,
  // or from a temporary of its class built before anything goes, where that can throw and its move
  // cannot: a class that must not move at all is built in place by the union's destructor and
  // placement new, std::variant's emplace (kpp/typed_union_alternative_built_in_place).
  const Ty* altTy = alternativeType(c, t, index, at);
  // A value of another type makes the alternative as `X item = x` does, with no constructor that is not marked implicit; where an
  // operator= of the class's own takes it, as `X(x)`.
  const Ty* rhsTy = rhs->ty && rhs->ty->isKnown() ? types.stripRef(rhs->ty) : nullptr;
  const bool ownClass = rhsTy && isClass(rhsTy) && isClass(altTy) && classKey(rhsTy) == classKey(altTy);
  FunctionDecl* const chosen = named && isClass(altTy) && !ownClass ? recordedOperator(named) : nullptr;
  const bool byOperator = chosen && !isAssignmentOf(chosen, altTy, at);
  const ConversionContext context = byOperator ? ConversionContext::Direct : ConversionContext::Copy;
  if (boxedAlternative(c, t, index, at))
    return setBoxedAlternative(c, t, obj, index, rhs, context, at);
  std::string addr = alternativeAddress(c, t, obj, index, at);
  auto replaceBy = [&](auto&& build)
  {
    destroyAlternative(c, t, obj, at);
    setTag(c, t, obj, c->alternatives.size(), at);
    build();
    setTag(c, t, obj, index, at);
  };
  if (!isAggregate(altTy) && altTy->kind != TyKind::Array)
  {
    std::string value = newObjectSlot(altTy, at);
    initializeFrom(value, altTy, rhs, at, context);
    destroyAlternative(c, t, obj, at);
    copyBytes(addr, value, altTy, at);
    setTag(c, t, obj, index, at);
    return load(addr, altTy, at);
  }
  // (a temporary of the alternative's type: destroyed with the statement's)
  auto temporary = [&](const std::string& value)
  {
    if (needsDestruction(altTy, at))
      statementTemps.push_back({value, altTy});
  };
  if (altTy->kind == TyKind::Array || isLambda(altTy)) // (no operator= to call: the elements, or a closure, move to their place)
  {
    std::string value = newObjectSlot(altTy, at);
    initializeFrom(value, altTy, rhs, at);
    temporary(value);
    replaceBy([&]
    {
      if (isLambda(altTy))
        transferPart(addr, value, altTy, at, Given::Ending);
      else
        transferArray(addr, value, altTy, at, Given::Ending, false);
    });
    return load(addr, altTy, at);
  }
  bool list = !rhsTy || rhs->kind == NodeKind::BraceInitExpr; // (no value of its own: the class is built from it)
  if ((ownClass || list) && !movableByConstructor(altTy, at))
  {
    auto* name = static_cast<EnumeratorDecl*>(static_cast<EnumDecl*>(c->tagEnum)->enumerators[index]);
    std::string u = writtenName(c), alternative = sym(name->name);
    fail(at, "the alternative " + alternative + " of the typed union " + u + " cannot be assigned: " + types.toString(altTy, &symbols) +
                 " has no copy or move constructor, and the value comes first (build it in place: the union's destructor, then new (&u) " + u + "(" + u +
                 "::" + alternative + ", ...))");
  }
  // A class with a move constructor and no operator= for the value, which std::variant refuses, is replaced.
  bool assignable = global.alternativeAssigned(altTy, Given::Ending, t);
  std::string assignL = newLabel("alternative.assign"), otherL = newLabel("alternative.other"), doneL = newLabel("alternative.done");
  auto branchOnHeld = [&]
  {
    if (!assignable)
    {
      emitBranch(otherL);
      return;
    }
    std::string same = newTemp();
    append(fn, "  ", same, " = icmp eq ", llType(tagType(c), at), " ", loadTag(c, t, obj, at), ", ", decimal(index), "\n");
    append(fn, "  br i1 ", same, ", label %", assignL, ", label %", otherL, "\n");
    blockTerminated = true;
  };
  // Each branch's temporaries end with it: the other did not make them.
  auto branch = [&](const std::string& label, auto&& body)
  {
    startBlock(label);
    size_t temps = statementTemps.size();
    body();
    destroyTempsFrom(temps);
    emitBranch(doneL);
  };
  auto throughTemporary = [&](auto&& build)
  {
    std::string value = newObjectSlot(altTy, at);
    build(value);
    temporary(value);
    replaceBy([&] { moveConstruct(addr, value, altTy, at); });
  };
  const Ty* const given = list ? nullptr : argTypesOf(Span<Expr*>{&rhs, 1})[0];
  const bool straight = given && global.alternativeBuiltInPlace(canonicalClass(altTy, at), given, byOperator);
  if (!ownClass && !list)
  {
    // A value of another type, evaluated once: the alternative held takes it by the class's operator= for it, an object of another class
    // as `item = x` takes it (one of a class derived from the alternative's as one of the alternative's, any other by what its
    // conversion gives, a reference to an Item too); another goes for what makes an object of the class of it, at the place itself or
    // through a temporary. With neither to tell apart, it is a new value (below).
    const bool object = isClass(rhsTy);
    if (object)
      assignable = global.alternativeTakes(altTy, given, choicesRecorded ? named : nullptr, t);
    // (An alternative that is a typed union itself has none: x of the type of one of its alternatives sets that one, `u[Inner] = x`
    // as `inner = x`, and Inner's own data members stay.)
    ClassDecl* const inner = typedUnionOf(altTy, at);
    const bool ownOperator = byOperator || (named && inner && setsAlternative(inner, altTy, rhsTy, at));
    assignable = assignable || (ownOperator && !altTy->isConst);
    if (straight || ownOperator || object)
    {
      EvaluatedOperand value(*this, rhs, at);
      PlaceName alternative(*this, addr, altTy, rhs->token);
      branchOnHeld();
      if (assignable)
        branch(assignL, [&]
        {
          Restore<const Expr*> restore(evaluatedFirst);
          evaluatedFirst = value.standIn;
          BinaryExpr assignment = *named;
          assignment.lhs = &alternative.name;
          assignment.rhs = value.standIn;
          binary(&assignment);
        });
      branch(otherL, [&]
      {
        if (straight)
          replaceBy([&] { initializeFrom(addr, altTy, value.standIn, at, context); });
        else
          throughTemporary([&](const std::string& to) { initializeFrom(to, altTy, value.standIn, at, context); });
      });
      startBlock(doneL);
      return Value{addr, altTy, false};
    }
  }
  else if (ownClass && (isLvalueExpression(rhs) || isXvalue(rhs) || rhs->ty->kind == TyKind::LRef))
  {
    // An object: a move goes to the place itself, as a copy does where it cannot throw or the
    // class's move can; any other copy comes first, so that its throw leaves the union as it was.
    std::string from = lvalue(rhs);
    const Given as = givenBy(rhs);
    assignable = global.alternativeAssigned(altTy, as, t);
    auto build = [&](const std::string& to) { constructFromGiven(to, from, altTy, as, at); };
    branchOnHeld();
    if (assignable)
      branch(assignL, [&] { assignObject(addr, from, altTy, at, as); });
    branch(otherL, [&]
    {
      if (straight)
        replaceBy([&] { build(addr); });
      else
        throughTemporary(build);
    });
    startBlock(doneL);
    return Value{addr, altTy, false};
  }
  // A new value of the class: a temporary, assigned from or moved to the place.
  std::string value = newObjectSlot(altTy, at);
  initializeFrom(value, altTy, rhs, at, context);
  temporary(value);
  branchOnHeld();
  if (assignable)
    branch(assignL, [&] { assignObject(addr, value, altTy, at, Given::Ending); });
  branch(otherL, [&] { replaceBy([&] { moveConstruct(addr, value, altTy, at); }); });
  startBlock(doneL);
  return Value{addr, altTy, false};
}

auto codegen::Emitter::setBoxedAlternative(ClassDecl* c, const Ty* t, const std::string& obj, size_t index, Expr* rhs, ConversionContext context, Node* at)
  -> Value
{
  // `u[Big] = x` for an alternative kept on the heap (design.md 8.5, "inline(N)"): x first, as a
  // value of the alternative's type; the alternative held, with its allocation, takes it by its
  // operator=; else what the union holds goes and x moves to a new allocation.
  const Ty* altTy = alternativeType(c, t, index, at);
  if (isClass(altTy) && !movableByConstructor(altTy, at))
  {
    auto* name = static_cast<EnumeratorDecl*>(static_cast<EnumDecl*>(c->tagEnum)->enumerators[index]);
    std::string u = writtenName(c), alternative = sym(name->name);
    fail(at, "the alternative " + alternative + " of the typed union " + u + " cannot be assigned: " + types.toString(altTy, &symbols) +
                 " has no copy or move constructor, and the value comes first (build it in place: the union's destructor, then new (&u) " + u + "(" + u +
                 "::" + alternative + ", ...))");
  }
  std::string value = newObjectSlot(altTy, at);
  initializeFrom(value, altTy, rhs, at, context);
  if (needsDestruction(altTy, at))
    statementTemps.push_back({value, altTy});
  std::string held = newTemp(), p = newTemp(), some = newTemp(), both = newTemp();
  std::string assignL = newLabel("boxed.assign"), otherL = newLabel("boxed.other"), doneL = newLabel("boxed.done");
  append(fn, "  ", held, " = icmp eq ", llType(tagType(c), at), " ", loadTag(c, t, obj, at), ", ", decimal(index), "\n");
  append(fn, "  ", p, " = load ptr, ptr ", alternativeSlot(c, t, obj, index, at), "\n");
  append(fn, "  ", some, " = icmp ne ptr ", p, ", null\n");
  append(fn, "  ", both, " = and i1 ", held, ", ", some, "\n");
  append(fn, "  br i1 ", both, ", label %", assignL, ", label %", otherL, "\n");
  blockTerminated = true;
  startBlock(assignL);
  const bool replaced = isAggregate(altTy) && !global.alternativeAssigned(altTy, Given::Ending, t);
  if (replaced)
    destroy(p, altTy, at); // (no operator= to call: the value moves to its place)
  transferPart(p, value, altTy, at, Given::Ending, !replaced);
  emitBranch(doneL);
  startBlock(otherL);
  destroyAlternative(c, t, obj, at);
  setTag(c, t, obj, c->alternatives.size(), at);
  std::string place = placeForAlternative(c, t, obj, index, at);
  transferPart(place, value, altTy, at, Given::Ending);
  builtAlternative(c, t, index, at);
  setTag(c, t, obj, index, at);
  emitBranch(doneL);
  startBlock(doneL);
  return Value{alternativeAddress(c, t, obj, index, at), altTy, false};
}

auto codegen::Emitter::isAssignmentOf(FunctionDecl* f, const Ty* cls, Node* at) -> bool
{
  if (f->params.size() != 1)
    return false;
  TemplateArgs args = global.classArgsOf(canonicalClass(cls, at));
  ArgsScope scope(*this, &args);
  const Ty* parameter = declType(f->params[0]);
  parameter = parameter ? types.stripRef(parameter) : nullptr;
  return parameter && isClass(parameter) && classKey(parameter) == classKey(cls);
}

auto codegen::Emitter::assignHeldAlternative(ClassDecl* c, const Ty* t, const std::string& dst, const std::string& src, bool move, Node* at) -> void
{
  forHeldAlternative(c, t, dst, at, [&](size_t) { return true; }, [&](size_t i)
  {
    const Ty* altTy = alternativeType(c, t, i, at);
    const bool assignable = global.alternativeAssigned(altTy, move ? Given::Ending : Given::ConstLvalue, t);
    if (boxedAlternative(c, t, i, at))
    {
      // A move takes src's allocation; a copy assigns the value where both hold one, else dst's goes
      // and a copy of src's comes (none for src moved from).
      std::string toSlot = alternativeSlot(c, t, dst, i, at), fromSlot = alternativeSlot(c, t, src, i, at);
      std::string to = newTemp(), from = newTemp();
      append(fn, "  ", to, " = load ptr, ptr ", toSlot, "\n");
      append(fn, "  ", from, " = load ptr, ptr ", fromSlot, "\n");
      if (move || !assignable)
      {
        // (the union holding none meanwhile: the copy may throw)
        destroyBoxed(c, t, dst, i, at);
        append(fn, "  store ptr null, ptr ", toSlot, "\n");
        buildAlternativeFrom(c, t, dst, src, i, move ? Given::Ending : Given::ConstLvalue, at);
        return;
      }
      std::string toSome = newTemp(), fromSome = newTemp(), both = newTemp(), assignL = newLabel("boxed.assign"), replaceL = newLabel("boxed.replace"),
                  doneL = newLabel("boxed.assigned");
      append(fn, "  ", toSome, " = icmp ne ptr ", to, ", null\n");
      append(fn, "  ", fromSome, " = icmp ne ptr ", from, ", null\n");
      append(fn, "  ", both, " = and i1 ", toSome, ", ", fromSome, "\n");
      append(fn, "  br i1 ", both, ", label %", assignL, ", label %", replaceL, "\n");
      blockTerminated = true;
      startBlock(assignL);
      transferPart(to, from, altTy, at, Given::ConstLvalue, true);
      emitBranch(doneL);
      startBlock(replaceL);
      destroyBoxed(c, t, dst, i, at);
      buildAlternativeFrom(c, t, dst, src, i, Given::ConstLvalue, at);
      emitBranch(doneL);
      startBlock(doneL);
      return;
    }
    std::string from = alternativeAddress(c, t, src, i, at), to = alternativeAddress(c, t, dst, i, at);
    if (assignable)
    {
      transferPart(to, from, altTy, at, move ? Given::Ending : Given::ConstLvalue, true);
      return;
    }
    // (no operator= to call: as for another alternative, the union holding none meanwhile)
    std::string tag = loadTag(c, t, dst, at);
    const bool first = !move && copiedFirst(c, t, i, at);
    if (first)
    {
      std::string copy = newObjectSlot(altTy, at);
      transferPart(copy, from, altTy, at, Given::ConstLvalue);
      from = copy;
    }
    if (needsDestruction(altTy, at))
      destroy(to, altTy, at);
    setTag(c, t, dst, c->alternatives.size(), at);
    transferPart(to, from, altTy, at, move || first ? Given::Ending : Given::ConstLvalue);
    fn += "  store " + llType(tagType(c), at) + " " + tag + ", ptr " + tagAddress(c, t, dst, at) + "\n";
    if (first && needsDestruction(altTy, at))
      destroy(from, altTy, at);
  });
}

auto codegen::Emitter::alternativeTags(ClassDecl* c) -> std::vector<int64_t>
{
  std::vector<int64_t> tags;
  if (auto* e = static_cast<EnumDecl*>(c->tagEnum))
    for (Decl* d : e->enumerators)
      if (d->kind == NodeKind::EnumeratorDecl)
        tags.push_back(enumeratorValue(static_cast<EnumeratorDecl*>(d)));
  return tags;
}

auto codegen::Emitter::plainKeyBits(const Ty* t, bool order, ClassDecl* of, Node* at, int depth) -> unsigned
{
  // The bits of t, a part of class of, when its == (order: and its <=>) is the built-in comparison of one integer it holds,
  // unsigned for an order: an integer or a character; an enumeration over one; a class (no typed union, no base, no virtual
  // function) whose one data member is such and fills it, compared by a defaulted == and <=> (an implicit == too). 0: another.
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!t || depth > 8)
    return 0;
  if (t->kind == TyKind::Int || t->kind == TyKind::Char)
    return order && !t->isUnsigned ? 0 : t->bits;
  if (t->kind != TyKind::Enum && (!isClass(t) || typedUnionOf(t, at)))
    return 0;
  using By = GlobalScope::PartComparison::By;
  auto byItsValue = [&](P op)
  {
    const GlobalScope::PartComparison c = global.partComparison(uint32_t(op), t, of);
    return c.by == By::BuiltIn || c.by == By::Parts || (c.by == By::Function && (c.function->flags & DF_Default));
  };
  if (!byItsValue(P::EqEq) || (order && !byItsValue(P::Spaceship)))
    return 0;
  if (t->kind == TyKind::Enum)
  {
    const Ty* u = enumUnderlying(t);
    return u ? plainKeyBits(u, order, of, at, depth + 1) : 0;
  }
  ClassDecl* def = classDef(t->decl, at);
  if (!def || !def->bases.empty())
    return 0; // (a vtable pointer makes it larger than its member: the size test below)
  TemplateArgs classArgs = global.classArgsOf(t);
  const Ty* only = nullptr;
  for (Decl* d : def->members)
  {
    if (d->kind != NodeKind::VariableDecl || (d->flags & (DF_Static | DF_Typedef)) || !whenMemberHolds(d, classArgs, t, at))
      continue;
    if (only || static_cast<VariableDecl*>(d)->bitfield || (d->flags & DF_Mutable))
      return 0;
    only = global.typeOfDeclIn(d, classArgs);
    if (!only || !only->isKnown())
      return 0;
  }
  unsigned bits = only ? plainKeyBits(only, order, def, at, depth + 1) : 0;
  return bits && sizeOf(t, at) * 8 == bits ? bits : 0;
}

auto codegen::Emitter::typedUnionKeyed(ClassDecl* c, const Ty* t, bool order, Node* at) -> std::optional<UnionKey>
{
  UnionKey key;
  key.widths.resize(c->alternatives.size(), 0);
  std::optional<size_t> stored;
  for (size_t k = 0; k < c->alternatives.size(); ++k)
  {
    if (static_cast<VariableDecl*>(c->alternatives[k])->voidAlternative)
    {
      key.voids.push_back(k);
      continue;
    }
    if (boxedAlternative(c, t, k, at))
      return std::nullopt;
    unsigned bits = plainKeyBits(alternativeType(c, t, k, at), order, c, at, 0);
    if (!bits)
      return std::nullopt;
    key.widths[k] = bits;
    if (bits > key.width)
      key.width = bits, stored = k;
  }
  unsigned tagBits = 1;
  while (tagBits < 63 && (uint64_t(1) << tagBits) <= c->alternatives.size() + 1)
    ++tagBits;
  if (!stored || !enumUnderlying(c->tagEnum) || key.width + tagBits > 64)
    return std::nullopt;
  for (int64_t tag : alternativeTags(c))
    if (tag < 0 || uint64_t(tag) >= c->alternatives.size())
      return std::nullopt; // (the tags are 0 .. N-1: valueless is N)
  key.stored = *stored;
  return key;
}

auto codegen::Emitter::typedUnionKey(ClassDecl* c, const std::string& obj, const Ty* t, bool order, Node* at) -> std::optional<Value>
{
  // A typed union whose alternatives are all void or plainKeyBits ones, W bits the widest, none on the heap: the
  // alternative held and its value as one i64, ((tag + 1) << W) | value, a narrower one's value its own bits of the
  // storage (little-endian: the low ones), a void alternative's value 0 and a
  // valueless union's key 0, so that == and <=> of two of them are one integer comparison, in the order the
  // alternative-then-value rule gives (design.md 8.5; kovarex, 2026-11-25, for the game's SignalIDBase).
  const std::optional<UnionKey> keyed = typedUnionKeyed(c, t, order, at);
  if (!keyed)
    return std::nullopt;
  const auto& [width, stored, voids, widths] = *keyed;
  const Ty* underlying = enumUnderlying(c->tagEnum);
  const std::vector<int64_t> tags = alternativeTags(c);
  Value tag = convert(Value{loadTag(c, t, obj, at), tagType(c), false}, underlying, at, true);
  std::string tagType64 = newTemp(), value = newTemp(), wide = newTemp(), shifted = newTemp(), key = newTemp(), held = newTemp(), plusOne = newTemp();
  std::string tagLL = llType(underlying, at);
  append(fn, "  ", tagType64, " = zext ", tagLL, " ", tag.text, " to i64\n");
  fn += "  " + value + " = load i" + std::to_string(width) + ", ptr " + alternativeSlot(c, t, obj, stored, at) + "\n";
  append(fn, "  ", wide, " = zext i", decimal(width), " ", value, " to i64\n");
  std::string payload = wide;
  for (size_t k = 0; k < c->alternatives.size(); ++k)
    if (widths[k] && widths[k] < width)
    {
      std::string isIt = newTemp(), own = newTemp(), chosen = newTemp();
      append(fn, "  ", isIt, " = icmp eq i64 ", tagType64, ", ", decimal(tags[k]), "\n");
      append(fn, "  ", own, " = and i64 ", payload, ", ", decimal((uint64_t(1) << widths[k]) - 1), "\n");
      append(fn, "  ", chosen, " = select i1 ", isIt, ", i64 ", own, ", i64 ", payload, "\n");
      payload = chosen;
    }
  for (size_t k : voids)
  {
    std::string isVoid = newTemp(), cleared = newTemp();
    append(fn, "  ", isVoid, " = icmp eq i64 ", tagType64, ", ", decimal(tags[k]), "\n");
    append(fn, "  ", cleared, " = select i1 ", isVoid, ", i64 0, i64 ", payload, "\n");
    payload = cleared;
  }
  append(fn, "  ", plusOne, " = add i64 ", tagType64, ", 1\n");
  append(fn, "  ", shifted, " = shl i64 ", plusOne, ", ", decimal(width), "\n");
  append(fn, "  ", key, " = or i64 ", shifted, ", ", payload, "\n");
  std::string valueless = newTemp();
  append(fn, "  ", valueless, " = icmp eq i64 ", tagType64, ", ", decimal(c->alternatives.size()), "\n");
  append(fn, "  ", held, " = select i1 ", valueless, ", i64 0, i64 ", key, "\n");
  return Value{held, types.intType(64, true), false};
}

auto codegen::Emitter::typedUnionEqual(ClassDecl* c, const std::string& a, const std::string& b, const Ty* t, Node* at) -> Value
{
  // (std::variant's comparison is of the alternative alone; a union with members of its own would compare
  // without them, a silent wrong answer: its own operator decides, design.md 8.5.)
  if (!ownMembers(c, t, at).empty())
    fail(at, "the typed union " + writtenName(c) + " has data members of its own, which the built-in == would leave out: declare its operator== (design.md 8.5)");
  if (std::optional<Value> ka = typedUnionKey(c, a, t, false, at))
  {
    std::optional<Value> kb = typedUnionKey(c, b, t, false, at);
    std::string same = newTemp();
    append(fn, "  ", same, " = icmp eq i64 ", ka->text, ", ", kb->text, "\n");
    return {same, types.boolType(), false};
  }
  const Ty* underlying = enumUnderlying(c->tagEnum);
  Value ta = convert(Value{loadTag(c, t, a, at), tagType(c), false}, underlying, at, true); // (the tag's own: an enum class's too)
  Value tb = convert(Value{loadTag(c, t, b, at), tagType(c), false}, underlying, at, true); // (the tag's own: an enum class's too)
  std::string slot = "%equal" + std::to_string(temp++);
  append(allocas, "  ", slot, " = alloca i1\n");
  append(fn, "  store i1 false, ptr ", slot, "\n");
  std::string same = newTemp(), held = newLabel("unionequal.held"), done = newLabel("unionequal.done");
  append(fn, "  ", same, " = icmp eq ", llType(underlying, at), " ", ta.text, ", ", tb.text, "\n");
  append(fn, "  br i1 ", same, ", label %", held, ", label %", done, "\n");
  blockTerminated = true;
  startBlock(held);
  append(fn, "  store i1 true, ptr ", slot, "\n"); // (two valueless unions are equal, as std::variant's)
  forEachHeldAlternative(c, ta, done, at, [&](size_t k) {
    if (static_cast<VariableDecl*>(c->alternatives[k])->voidAlternative)
      return; // (no value: the same void alternative is equal, design.md 8.5)
    Value e = partsEqual(alternativeAddress(c, t, a, k, at), alternativeAddress(c, t, b, k, at), alternativeType(c, t, k, at), c, false, at);
    append(fn, "  store i1 ", e.text, ", ptr ", slot, "\n");
  });
  startBlock(done);
  return load(slot, types.boolType(), at);
}

auto codegen::Emitter::typedUnionOrder(ClassDecl* c, const std::string& a, const std::string& b, const Ty* t, Node* at) -> Value
{
  // (std::variant's comparison is of the alternative alone; a union with members of its own would compare
  // without them, a silent wrong answer: its own operator decides, design.md 8.5.)
  if (!ownMembers(c, t, at).empty())
    fail(at, "the typed union " + writtenName(c) + " has data members of its own, which the built-in <=> would leave out: declare its operator<=> (design.md 8.5)");
  if (std::optional<Value> ka = typedUnionKey(c, a, t, true, at))
  {
    std::optional<Value> kb = typedUnionKey(c, b, t, true, at);
    std::string less = newTemp(), greater = newTemp(), sign = newTemp(), order = newTemp();
    append(fn, "  ", less, " = icmp ult i64 ", ka->text, ", ", kb->text, "\n");
    append(fn, "  ", greater, " = icmp ugt i64 ", ka->text, ", ", kb->text, "\n");
    append(fn, "  ", sign, " = select i1 ", greater, ", i8 1, i8 0\n");
    append(fn, "  ", order, " = select i1 ", less, ", i8 -1, i8 ", sign, "\n");
    return {order, types.intType(8), false};
  }
  const Ty* underlying = enumUnderlying(c->tagEnum);
  Value ta = convert(Value{loadTag(c, t, a, at), tagType(c), false}, underlying, at, true); // (the tag's own: an enum class's too)
  Value tb = convert(Value{loadTag(c, t, b, at), tagType(c), false}, underlying, at, true); // (the tag's own: an enum class's too)
  std::string slot = "%order" + std::to_string(temp++);
  append(allocas, "  ", slot, " = alloca i8\n");
  std::string type = llType(underlying, at);
  std::string less = newTemp(), byTag = newTemp(), same = newTemp();
  // A valueless union (the tag Tag::count, constructAlternative) is less than any other, as
  // std::variant's valueless_by_exception; else the alternatives' order.
  std::string none = std::to_string(c->alternatives.size()), aNone = newTemp(), bNone = newTemp(), bSome = newTemp(), tagLess = newTemp(),
              someLess = newTemp();
  append(fn, "  ", aNone, " = icmp eq ", type, " ", ta.text, ", ", none, "\n");
  append(fn, "  ", bNone, " = icmp eq ", type, " ", tb.text, ", ", none, "\n");
  append(fn, "  ", bSome, " = xor i1 ", bNone, ", true\n");
  append(fn, "  ", tagLess, " = icmp ult ", type, " ", ta.text, ", ", tb.text, "\n");
  append(fn, "  ", someLess, " = select i1 ", bNone, ", i1 false, i1 ", tagLess, "\n");
  append(fn, "  ", less, " = select i1 ", aNone, ", i1 ", bSome, ", i1 ", someLess, "\n");
  append(fn, "  ", byTag, " = select i1 ", less, ", i8 -1, i8 1\n");
  append(fn, "  store i8 ", byTag, ", ptr ", slot, "\n");
  std::string held = newLabel("unionorder.held"), done = newLabel("unionorder.done");
  append(fn, "  ", same, " = icmp eq ", type, " ", ta.text, ", ", tb.text, "\n");
  append(fn, "  br i1 ", same, ", label %", held, ", label %", done, "\n");
  blockTerminated = true;
  startBlock(held);
  append(fn, "  store i8 0, ptr ", slot, "\n");
  forEachHeldAlternative(c, ta, done, at, [&](size_t k) {
    if (static_cast<VariableDecl*>(c->alternatives[k])->voidAlternative)
      return; // (no value: the same void alternative is equivalent, design.md 8.5)
    Value o = orderOfParts(alternativeAddress(c, t, a, k, at), alternativeAddress(c, t, b, k, at), alternativeType(c, t, k, at), c, false,
                           global.ordersPartially(nullptr, t), at);
    append(fn, "  store i8 ", o.text, ", ptr ", slot, "\n");
  });
  startBlock(done);
  return load(slot, types.intType(8), at);
}

auto codegen::Emitter::compareTag(BinaryExpr* b, bool negate) -> Value
{
  bool unionLeft = typedUnionOf(types.stripRef(b->lhs->ty), b) != nullptr;
  Expr* unionExpr = unionLeft ? b->lhs : b->rhs;
  Expr* tagExpr = unionLeft ? b->rhs : b->lhs;
  Value obj = rvalue(unionExpr);
  ClassDecl* c = typedUnionOf(obj.ty, b);
  const Ty* underlying = enumUnderlying(c->tagEnum);
  Value tag = convert(Value{loadTag(c, obj.ty, obj.text, b), tagType(c), false}, underlying, b, true); // (the tag's own: an enum class's too)
  Value given = rvalue(tagExpr);
  Value other = convert(given, underlying, b, isTagOf(c, given.ty)); // (`u == U::Tag::Count` of a `union enum class`: its own tag)
  std::string r = newTemp();
  append(fn, "  ", r, " = icmp ", (negate ? "ne " : "eq "), llType(underlying, b), " ", tag.text, ", ", other.text, "\n");
  return {r, types.boolType(), false};
}
