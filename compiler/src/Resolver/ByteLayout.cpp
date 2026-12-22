// GlobalScope::Impl, the layouts of classes and closures for the constants the front end evaluates (sizeof, alignof and
// offsetof in a template argument, an array's length, an if constexpr, a requires clause): the code generator's layout
// (Codegen/Layout.cpp, buildStruct, alignPadding and fieldsSize; Codegen/Lambdas.cpp, a closure's fields), step by step,
// without its IR (its declarations in AccessChecker.hpp, part of GlobalScopeImpl.hpp). The code generator checks each
// layout a constant took against its own (GlobalScope::takeFrontLayouts).
#include "GlobalScopeImpl.hpp"

namespace
{
  int64_t roundUp(int64_t n, int64_t a) { return a > 1 ? (n + a - 1) / a * a : n; }
  bool powerOfTwo(int64_t a) { return a > 0 && (a & (a - 1)) == 0; }
}

auto GlobalScope::Impl::layoutClassKey(const Ty* t) -> const Ty*
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!t || !t->decl)
    return nullptr;
  if (t->kind == TyKind::Lambda)
    return t; // (a closure is its own: its class is synthetic, declared only)
  if (t->kind != TyKind::Class || t->isBraceList())
    return nullptr;
  auto definition = [&](Decl* d) -> Decl*
  {
    if (d->ownScope)
      return d;
    Entry e{d, nullptr};
    Scope* s = scopeOfEntry(e, 0);
    return s ? s->owner : nullptr;
  };
  Decl* def = definition(t->decl);
  if (!def || def->kind != NodeKind::ClassDecl || !static_cast<ClassDecl*>(def)->isDefinition)
    return nullptr;
  // Its arguments' classes their definitions' too (codegen's definitionsIn), so that a class named through a forward
  // declaration is the one class.
  auto definitionsIn = [&](auto& self, const Ty* a, int depth) -> const Ty*
  {
    if (!a || depth > 64)
      return a;
    const Ty* u = types.unqualified(a);
    const Ty* result = u;
    switch (u->kind)
    {
      case TyKind::Pointer: result = types.pointer(self(self, u->inner, depth + 1)); break;
      case TyKind::LRef: result = types.lref(self(self, u->inner, depth + 1)); break;
      case TyKind::RRef: result = types.rref(self(self, u->inner, depth + 1)); break;
      case TyKind::Array: result = u->decl ? u : types.arrayLike(u, self(self, u->inner, depth + 1)); break;
      case TyKind::Class:
        if (!u->isBraceList())
        {
          Decl* d = u->decl ? definition(u->decl) : nullptr;
          std::vector<const Ty*> args;
          bool changed = d && d != u->decl && d->kind == NodeKind::ClassDecl;
          for (const Ty* x : u->args)
          {
            args.push_back(self(self, x, depth + 1));
            changed = changed || args.back() != x;
          }
          if (changed)
            result = types.classType(d && d->kind == NodeKind::ClassDecl ? d : u->decl, Span<const Ty*>{args.data(), uint32_t(args.size())});
        }
        break;
      default: break;
    }
    if (result != u && (a->isConst || a->isVolatile))
      return types.qualified(result, a->isConst, a->isVolatile);
    return result == u ? a : result;
  };
  std::vector<const Ty*> args;
  bool changed = def != t->decl;
  for (const Ty* a : t->args)
  {
    args.push_back(definitionsIn(definitionsIn, a, 0));
    changed = changed || args.back() != a;
  }
  return changed ? types.classType(def, Span<const Ty*>{args.data(), uint32_t(args.size())}) : t;
}

auto GlobalScope::Impl::byteLayoutOf(const Ty* t, int depth) -> std::shared_ptr<const ByteLayout>
{
  if (!t || depth > maxNestedLevels || !stackRoomLeft())
    return nullptr;
  t = types.unqualified(types.stripRef(t));
  if ((t->kind != TyKind::Class && t->kind != TyKind::Lambda) || !t->decl || types.isDependent(t))
    return nullptr;
  bool keep = constEvaluating() > 0 || ByteLayoutScope::depth() > 0;
  const uint64_t unit = recordingInto ? unitNumber : 0, collection = usesCollector ? collectionNumber : 0;
  if (keep)
  {
    ++layoutReads; // (keptCalls: computed at its first read in the evaluation, and kept for the next)
    // (One that this unit and collection read. Until 2026-12-23 it was taken by any: `u8 bytes[sizeof(Data) + TOTAL]` had read Data's
    // layout when TOTAL's copy was typed, whose record did not have it, and an edit of Data's members left the copy as it was: spec
    // kpp/server_constant_that_measures_a_class_in_its_lambda_follows_an_edit.)
    if (auto known = byteLayouts().find(t); known != byteLayouts().end() && (!unit || known->second.unit == unit) &&
                                            (!collection || known->second.collection == collection))
      return known->second.layout;
  }
  // A class that holds itself, through a member or a base (codegen's "which contains itself"), has no layout.
  static thread_local std::vector<std::pair<const Ty*, int>> underWay; // (each with its level, cachedLevels)
  for (const auto& [measured, level] : underWay)
    if (measured == t)
    {
      cutLookup(level);
      goRound(level);
      return nullptr;
    }
  underWay.push_back({t, cachedLevels});
  std::optional<ByteLayout> l = t->kind == TyKind::Lambda ? closureByteLayout(t, depth) : classByteLayout(t, depth);
  underWay.pop_back();
  if (!l)
    return nullptr;
  auto shared = std::make_shared<const ByteLayout>(std::move(*l));
  if (keep)
    byteLayouts().insert_or_assign(t, KeptByteLayout{shared, unit, collection});
  return shared;
}

auto GlobalScope::Impl::fieldBytes(const Ty* t, int depth) -> std::optional<FieldBytes>
{
  if (!t || depth > maxNestedLevels)
    return std::nullopt;
  t = types.unqualified(t);
  FieldBytes f;
  switch (t->kind)
  {
    case TyKind::Bool: f.size = 1; break;
    case TyKind::Char: case TyKind::Int: case TyKind::Float: f.size = t->bits / 8; break;
    case TyKind::Nullptr: case TyKind::Pointer: case TyKind::LRef: case TyKind::RRef: case TyKind::Function: f.size = 8; break;
    case TyKind::MemberPointer:
      // (a data member's offset: 4 bytes in MSVC's ABI, 8 in Itanium's; a member function's { function, adjustment }
      // aligned as its pointer: constSizeOf's)
      if (!t->inner || t->inner->kind != TyKind::Function)
        f.size = f.align = msvcAbi ? 4 : 8;
      else
      {
        f.size = !t->args.empty() && classHasBaseAtOffset(t->args[0], depth + 1) ? 16 : 8;
        f.align = 8;
      }
      f.llvmAlign = f.align;
      return f;
    case TyKind::Array:
    {
      std::optional<FieldBytes> inner = fieldBytes(t->inner, depth + 1);
      if (!inner)
        return std::nullopt;
      inner->size *= int64_t(t->count);
      return inner; // (its alignments, and the layout of what it holds: arrays stripped)
    }
    case TyKind::Vector:
    {
      std::optional<FieldBytes> inner = fieldBytes(t->inner, depth + 1);
      if (!inner)
        return std::nullopt;
      f.size = int64_t(t->count) * inner->size;
      f.align = f.llvmAlign = f.requiredAlign = f.size; // (an SSE vector is aligned to its size, and MSVC requires it)
      return f;
    }
    case TyKind::Enum:
    {
      const Ty* u = enumLaidOutAs(t);
      return u ? fieldBytes(u, depth + 1) : std::nullopt;
    }
    case TyKind::Lambda:
      if (!t->decl)
      {
        f.size = f.align = f.llvmAlign = 8;
        return f;
      }
      [[fallthrough]];
    case TyKind::Class:
    {
      f.layout = byteLayoutOf(t, depth + 1);
      if (!f.layout)
        return std::nullopt;
      f.size = f.layout->size;
      f.align = f.layout->align;
      f.llvmAlign = f.layout->llvmAlign;
      f.requiredAlign = f.layout->requiredAlign; // (a closure's 1: it is no class to requiredAlignment)
      f.overAligned = f.layout->overAligned;
      return f;
    }
    default:
      return std::nullopt;
  }
  f.align = f.llvmAlign = std::max<int64_t>(1, f.size);
  return f;
}

auto GlobalScope::Impl::layoutHoldsAny(const Ty* t, const std::unordered_set<const void*>& classes, int depth) -> bool
{
  if (!t)
    return false;
  if (depth > maxNestedLevels)
    return true; // (too deep to tell: as if it held one)
  t = types.unqualified(types.stripRef(t));
  while ((t->kind == TyKind::Array || t->kind == TyKind::Vector) && t->inner)
    t = types.unqualified(t->inner);
  if (t->kind == TyKind::MemberPointer) // (its size asks whether its class has a base at an offset)
    return !t->args.empty() && layoutHoldsAny(t->args[0], classes, depth + 1);
  if (t->kind != TyKind::Class && !(t->kind == TyKind::Lambda && t->decl))
    return false;
  const Ty* held = layoutClassKey(t);
  if (!held)
    return true;
  if (held->decl && classes.count(held->decl))
    return true;
  std::shared_ptr<const ByteLayout> l = byteLayoutOf(held, depth + 1);
  if (!l)
    return true;
  for (const Ty* field : l->held)
    if (layoutHoldsAny(field, classes, depth + 1))
      return true;
  return false;
}

auto GlobalScope::Impl::layoutHoldsClass(const Ty* t, const Ty* wanted, int depth) -> bool
{
  if (!t || depth > maxNestedLevels)
    return false;
  t = types.unqualified(t);
  while (t->kind == TyKind::Array)
    t = types.unqualified(t->inner);
  if (t->kind != TyKind::Class && !(t->kind == TyKind::Lambda && t->decl))
    return false;
  const Ty* held = layoutClassKey(t);
  if (!held)
    return false;
  if (held == wanted)
    return true;
  std::shared_ptr<const ByteLayout> l = byteLayoutOf(held, depth + 1);
  if (!l)
    return false;
  for (const Ty* field : l->held)
    if (layoutHoldsClass(field, wanted, depth + 1))
      return true;
  return false;
}

auto GlobalScope::Impl::closureByteLayout(const Ty* t, int depth) -> std::optional<ByteLayout>
{
  // As the code generator lays a closure out (Codegen/Layout.cpp, sizeOf and alignOf of a lambda; buildStruct's
  // closure): its slots in order, one by reference a pointer; its size where LLVM puts the fields (their LLVM alignment),
  // rounded up, one byte when it holds nothing; its alignment its fields' largest (8 for a reference's pointer).
  std::optional<std::vector<ClosureSlot>> slots = closureSlots(t);
  if (!slots)
    return std::nullopt;
  ByteLayout l;
  int64_t size = 0, llvmAlign = 1, align = 1;
  for (const ClosureSlot& s : *slots)
  {
    int64_t fieldSize = 8, fieldLlvmAlign = 8, fieldAlign = 8;
    if (!s.byRef)
    {
      std::optional<FieldBytes> f = s.type && s.type->isKnown() && !types.isDependent(s.type) ? fieldBytes(s.type, depth + 1) : std::nullopt;
      if (!f)
        return std::nullopt;
      fieldSize = f->size;
      fieldLlvmAlign = f->llvmAlign;
      fieldAlign = f->align;
      l.held.push_back(s.type);
    }
    size = roundUp(size, fieldLlvmAlign) + fieldSize;
    llvmAlign = std::max(llvmAlign, fieldLlvmAlign);
    align = std::max(align, fieldAlign);
  }
  l.size = std::max<int64_t>(roundUp(size, llvmAlign), 1);
  l.align = align;
  l.llvmAlign = align; // (llvmAlignOf of a lambda is its alignOf, as buildStruct's closure has it)
  l.empty = slots->empty();
  return l;
}

auto GlobalScope::Impl::storesCLongDouble(const Type* t, Scope* scope, const LocalStack* locals, int depth) -> bool
{
  if (!cLongDoubleWider || !t || depth > 32)
    return false;
  switch (t->kind)
  {
    case NodeKind::BuiltinType:
    {
      auto* b = static_cast<const BuiltinType*>(t);
      return b->ofC && b->keyword == Kw::double_ && b->longCount > 0;
    }
    case NodeKind::ConstType:
      return storesCLongDouble(static_cast<const ConstType*>(t)->inner, scope, locals, depth + 1);
    case NodeKind::ArrayType:
      return storesCLongDouble(static_cast<const ArrayType*>(t)->element, scope, locals, depth + 1);
    case NodeKind::NamedType:
    {
      auto* n = static_cast<const NamedType*>(t);
      Decl* d = n->resolved ? n->resolved : scope ? lookupTypeName(n, scope, locals, depth + 1, nullptr).decl : nullptr;
      const Type* named = !d ? nullptr
                        : d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef) ? static_cast<const VariableDecl*>(d)->type
                        : d->kind == NodeKind::UsingAliasDecl && d->templateParams.empty() ? static_cast<const UsingAliasDecl*>(d)->type : nullptr;
      if (!named)
        return false;
      DeclContext dc;
      declContextFor(d, dc);
      LocalStack own(d);
      return storesCLongDouble(named, dc.scope, &own, depth + 1);
    }
    default:
      return false; // (a pointer to one is a pointer as any)
  }
}

auto GlobalScope::Impl::cLongDoubleMember(ClassDecl* c) -> Decl*
{
  if (!cLongDoubleWider || !c || !c->file || !c->file->isImported)
    return nullptr;
  DeclContext dc;
  declContextFor(c, dc);
  LocalStack own(c);
  for (Decl* m : membersRead(c))
    if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)) && storesCLongDouble(static_cast<VariableDecl*>(m)->type, dc.scope, &own, 0))
      return m;
  return nullptr;
}

auto GlobalScope::Impl::classByteLayout(const Ty* t, int depth) -> std::optional<ByteLayout>
{
  LayoutReads layoutReads; // (a constant its bit-fields' widths or alignments read: its edit is a build from scratch)
  const Ty* key = layoutClassKey(t);
  if (!key || key->kind != TyKind::Class)
    return std::nullopt;
  auto* c = static_cast<ClassDecl*>(key->decl);
  if ((c->attributes & ATTR_Draft) || c->importError || cLongDoubleMember(c))
    return std::nullopt; // (an undeclared type's placeholder, a C struct read in part or of C's long double: the code generator's errors)
  for (const Ty* a : key->args)
    if (!a || !a->isKnown())
      return std::nullopt; // (an argument the checker could not work out: the code generator's error)
  Subst subst = substFor(key);
  const Subst* sp = subst.empty() ? nullptr : &subst;
  DeclContext dc;
  declContextFor(c, dc);
  TypeContext ctx{dc.scope, &dc.params, sp, c->file ? c->file->tokens : nullptr, c->file ? c->file->text : std::string_view()};
  // Its members' bit widths, alignas and `when` conditions are read in its own scope, as C++ looks them up and the walk
  // resolves them: `u16 storeIndex : This::STORE_INDEX_BITS;` (Unreal's FMapHandle, FNameEntryHeader) asked for before the
  // walk had resolved the width found no `This` around the class (until 2026-12-21 no layout: every class holding one had no
  // constant offset, "narrows uint64, which is no constant" in UHT's tables).
  DeclContext inside = dc;
  if (c->ownScope)
    enterOwnScope(c, inside);
  TypeContext memberCtx = ctx;
  memberCtx.scope = inside.scope;
  memberCtx.locals = &inside.params;
  // The class's own declarations (its members' types, alignas, `when` conditions, bit widths) are evaluated afresh, at
  // depth 0, as the code generator evaluates them: the layouts around this one are no nesting of theirs, and convertType
  // stops at 40 levels (Unreal's `alignas(ElementType)` of an inline allocator's storage, a dozen layouts deep in a
  // container of containers, was no constant, and so were the sizes of 385 sparse arrays' elements).
  auto known = [&](const Ty* x) { return x && x->isKnown() && !types.isDependent(x); };
  auto facts = [&](const Ty* x) { return fieldBytes(x, depth + 1); };
  auto isDataMember = [](Decl* m) { return m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef | DF_Friend)); };
  auto isAnonymous = [](Decl* m)
  { return m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.empty() && static_cast<ClassDecl*>(m)->isDefinition; };
  // A `when` member on the template's parameters is in this instance's layout where its condition holds (design.md 19).
  auto whenHolds = [&](Decl* m) -> std::optional<bool>
  {
    if (!m->when || m->whenKnown >= 0)
      return m->whenKnown != 0;
    return whenMemberHolds(m, subst);
  };
  // An alignas, under the class's arguments: a power of two (1 for none and for alignas(0)), else none.
  auto alignmentOf = [&](Expr* alignment, Scope* in = nullptr) -> std::optional<int64_t>
  {
    std::optional<int64_t> a = constDeclaredAlign(c, alignment, sp, 0, false, in);
    if (!a || !powerOfTwo(*a))
      return std::nullopt;
    return a;
  };
  std::optional<int64_t> classAlignment = alignmentOf(c->alignment);
  if (!classAlignment)
    return std::nullopt;
  // The integer type that a bit field declared of type ft has its size and alignment from, or null.
  auto bitfieldUnit = [&](const Ty* ft) -> const Ty*
  {
    const Ty* unit = types.unqualified(ft);
    if (unit->kind == TyKind::Enum)
    {
      // An enumeration without a fixed type whose enumerators fit in int (MSVC's always; declaredUnderlying names only a
      // wider one): int, as the code generator's layout has it (enumUnderlying). A program's class had
      // `Mode mode : MODE_BITS + 1;`; until 2026-12-21 its class had no layout here, and a
      // requires clause asking `sizeof(Element) > 0` was "cannot be evaluated".
      unit = !types.isDependent(unit) && unit->decl && unit->decl->kind == NodeKind::EnumDecl ? enumLaidOutAs(unit) : declaredUnderlying(unit);
    }
    return unit && unit->kind == TyKind::Bool ? types.intType(8, true) : unit;
  };
  Span<Decl*> members = membersRead(c);
  // Whether m is declared as an array without elements of its own: its length, under the class's arguments, is absent
  // (`T data[]`) or 0 (`T data[0]`).
  auto zeroLength = [&](Decl* m)
  {
    Type* declared = static_cast<VariableDecl*>(m)->type;
    if (!declared || declared->kind != NodeKind::ArrayType)
      return false;
    Expr* length = static_cast<ArrayType*>(declared)->size;
    if (!length)
      return true;
    std::optional<int64_t> n = constEval(length, memberCtx, 0);
    return n && *n == 0;
  };
  auto lastDataMember = [&](Decl* m)
  {
    auto after = std::find(members.begin(), members.end(), m) + 1;
    return std::none_of(after, members.end(), [&](Decl* d) { return (isDataMember(d) && whenHolds(d) != std::optional<bool>(false)) || isAnonymous(d); });
  };
  ByteLayout out;
  if (c->keyword == Kw::union_)
  {
    // One block of storage, every member at its start (buildStruct's union): integers of the union's alignment up to
    // i128, over-aligned past 16.
    int64_t size = 1, align = 1, required = 1, written = 1; // written: the alignments written on its members
    int64_t bitFields = 1;                                  // the alignment its bit fields give it off Windows
    // An array without a length, `u8 data[0]` or `u8 data[]`, beside the union's other members: no size of its own
    // (buildStruct's union).
    bool lengthless = false, sized = false;
    for (Decl* m : members)
    {
      const Ty* ft = nullptr;
      if (isDataMember(m))
      {
        std::optional<bool> holds = whenHolds(m);
        if (!holds)
          return std::nullopt;
        if (!*holds)
          continue;
        ft = declaredTypeOf(m, sp, 0);
        // An alternative of an `inline(N)` typed union larger than N: its address (design.md 8.5).
        if (ClassDecl* u = typedUnionOfAlternative(m); u && u->inlineLimit && known(ft))
        {
          std::optional<bool> boxed = constBoxedAlternative(u, ft, sp, 0);
          if (!boxed)
            return std::nullopt;
          if (*boxed)
          {
            std::optional<FieldBytes> alternative = facts(ft);
            if (!alternative || alternative->align > 16)
              return std::nullopt; // (the code generator's error: one kept on the heap aligned to more than 16 bytes)
            ft = types.pointer(ft);
          }
        }
      }
      else if (isAnonymous(m))
        ft = types.classType(m, key->args);
      else
        continue;
      if (!known(ft))
        return std::nullopt;
      bool withoutLength = false;
      for (const Ty* a = types.unqualified(ft); a->kind == TyKind::Array; a = types.unqualified(a->inner))
        if (a->count == 0 && !(c->file && c->file->isImported))
        {
          if (a != types.unqualified(ft) || !isDataMember(m) || !zeroLength(m))
            return std::nullopt; // (a length that is no constant: the code generator's error)
          withoutLength = true;
        }
      (withoutLength ? lengthless : sized) = true;
      if (Expr* widthExpr = isDataMember(m) ? static_cast<VariableDecl*>(m)->bitfield : nullptr)
      {
        // (its bytes at the union's start, as the code generator has them; until 2026-12-22 a member of its whole type)
        const Ty* unit = bitfieldUnit(ft);
        std::optional<FieldBytes> uf = unit ? facts(unit) : std::nullopt;
        std::optional<int64_t> w = constEval(widthExpr, memberCtx, 0);
        if (!uf || !w || *w < 0 || *w > uf->size * 8)
          return std::nullopt;
        auto* v = static_cast<VariableDecl*>(m);
        bool named = !v->name.empty(), packed = c->pack || packedByGcc(c) || (m->attributes & ATTR_Packed);
        if (*w > 0)
          size = std::max(size, windowsTarget || (named && !packed) ? uf->size : (*w + 7) / 8);
        if (*w > 0 && named && !windowsTarget && (!(c->attributes & ATTR_Packed) || packedByGcc(c)))
        {
          std::optional<int64_t> declared = alignmentOf(v->alignment, memberCtx.scope);
          if (!declared)
            return std::nullopt;
          bitFields = std::max(bitFields, int64_t(bitfieldAlignBits(c, m, uint64_t(uf->align) * 8, v->alignment ? uint64_t(*declared) * 8 : 0) / 8));
        }
        out.members.push_back({m, 0});
        continue;
      }
      std::optional<FieldBytes> f = facts(ft);
      if (!f)
        return std::nullopt;
      size = std::max(size, f->size);
      if (m->kind != NodeKind::VariableDecl || !(m->attributes & ATTR_Packed)) // (a packed member: alignment 1, as in a struct)
        align = std::max(align, f->align);
      else if (msvcAbi) // (but for its type's required alignment on MSVC's target, as in a struct: alignPadding)
        align = std::max(align, f->requiredAlign);
      required = std::max(required, f->requiredAlign);
      if (isDataMember(m) && static_cast<VariableDecl*>(m)->alignment)
      {
        std::optional<int64_t> declared = alignmentOf(static_cast<VariableDecl*>(m)->alignment, memberCtx.scope);
        if (!declared)
          return std::nullopt;
        align = std::max(align, *declared);
        written = std::max(written, *declared);
        required = std::max(required, *declared);
      }
      if (isAnonymous(m))
        out.anonymous.push_back({ft, 0});
      else
        out.members.push_back({m, 0});
    }
    if (lengthless && !sized)
      return std::nullopt; // (such an array alone in a union: the code generator's error)
    required = std::max(required, *classAlignment);
    if (c->pack)
      align = std::max(std::min<int64_t>(align, c->pack), msvcAbi ? required : 1);
    // A packed union has the alignments written on its members (GCC's packed), and on MSVC's target one that GCC's
    // attribute packs (an imported C union too) has its members' required alignments as well, as clang lays it out there.
    if (c->attributes & ATTR_Packed)
      align = msvcAbi && packedByGcc(c) ? required : c->pack && !msvcAbi ? std::min<int64_t>(written, c->pack) : written;
    align = std::max({align, bitFields, *classAlignment}); // (its own alignment, a packed one's too, in its storage)
    int64_t unit = std::min<int64_t>(align, 16), total = roundUp(size, align);
    out.llvmAlign = unit;
    out.requiredAlign = required;
    if (align > unit)
    {
      out.size = total;
      out.align = align;
      out.overAligned = true;
      return out;
    }
    out.align = std::max(unit, *classAlignment); // (fieldsSize of its one field, the storage)
    out.size = std::max<int64_t>(roundUp(total, out.align), 1);
    return out;
  }
  // The fields as buildStruct makes them: each a type (the code generator's field types: bit fields' storage units and
  // padding as arrays of bytes), in its order.
  std::vector<const Ty*> fieldTypes;
  std::vector<Decl*> fieldDecls;
  std::unordered_map<const Decl*, uint32_t> fieldIndex;
  std::vector<std::pair<const Ty*, uint32_t>> bases; // in declaration order: the base's class and its field
  std::vector<std::pair<uint32_t, int64_t>> zeroWidthAligned;
  int64_t bitFieldAlign = 0;
  std::vector<const Ty*> baseKeys;
  const ClassBases written = classBases(key, c->ownScope, 0);
  if (!written.known)
    return std::nullopt;
  for (const ClassBase& b : written.list)
  {
    const Ty* bt = b.type;
    if (!bt || (bt->kind != TyKind::Class && !(bt->kind == TyKind::Lambda && bt->decl)) || types.isDependent(bt))
      return std::nullopt;
    const Ty* baseKey = layoutClassKey(bt);
    std::shared_ptr<const ByteLayout> bl = baseKey ? byteLayoutOf(baseKey, depth + 1) : nullptr;
    if (!bl || bl->flexible)
      return std::nullopt; // (a base with a flexible array member: the code generator's error)
    baseKeys.push_back(baseKey);
  }
  auto layoutOf = [&](const Ty* x) { return byteLayoutOf(x, depth + 1); };
  // The primary base is the first polymorphic one, at offset 0; a polymorphic class without one has a vtable pointer of
  // its own there. Polymorphic bases are laid out first, then the others (MSVC's order, design.md section 9).
  int primary = -1;
  for (size_t i = 0; i < baseKeys.size() && primary < 0; ++i)
    if (layoutOf(baseKeys[i])->polymorphic)
      primary = int(i);
  bool ownVptr = false;
  if (primary < 0)
    for (Decl* m : members)
      if (m->kind == NodeKind::FunctionDecl && saysVirtual(m) && !(m->flags & (DF_Static | DF_Constructor)) &&
          m->templateParams.empty())
        ownVptr = true;
  out.polymorphic = primary >= 0 || ownVptr;
  // [[no_unique_address]] members of an empty class take no storage (buildStruct's overlappingMembers): at offset 0,
  // their fields first, unless another part of the class holds their class or they are aligned to more than a byte.
  std::vector<Decl*> overlapping;
  {
    std::vector<Decl*> dataMembers;
    bool any = false;
    for (Decl* m : members)
      if (isDataMember(m))
      {
        dataMembers.push_back(m);
        any = any || (m->attributes & ATTR_NoUniqueAddress);
      }
    if (any)
    {
      std::vector<Decl*> present;
      for (Decl* m : dataMembers)
      {
        std::optional<bool> holds = whenHolds(m);
        if (!holds)
          return std::nullopt;
        if (*holds && known(declaredTypeOf(m, sp, 0)))
          present.push_back(m);
      }
      for (Decl* m : present)
      {
        const Ty* held = types.unqualified(declaredTypeOf(m, sp, 0));
        if (!(m->attributes & ATTR_NoUniqueAddress) || static_cast<VariableDecl*>(m)->alignment ||
            (held->kind != TyKind::Class && !(held->kind == TyKind::Lambda && held->decl)))
          continue;
        const Ty* cls = layoutClassKey(held);
        std::shared_ptr<const ByteLayout> cl = cls ? layoutOf(cls) : nullptr;
        if (!cl)
          return std::nullopt;
        if (!cl->empty || cl->align > 1)
          continue;
        bool shared = false;
        for (const Ty* base : baseKeys)
          shared = shared || layoutHoldsClass(base, cls, depth + 1);
        for (Decl* other : present)
          shared = shared || (other != m && layoutHoldsClass(declaredTypeOf(other, sp, 0), cls, depth + 1));
        if (!shared)
          overlapping.push_back(m);
      }
    }
  }
  auto isOverlapping = [&](Decl* m) { return std::find(overlapping.begin(), overlapping.end(), m) != overlapping.end(); };
  for (Decl* m : members)
    if (isOverlapping(m))
    {
      fieldIndex[m] = uint32_t(fieldTypes.size());
      fieldTypes.push_back(declaredTypeOf(m, sp, 0));
    }
  const size_t overlappingFields = fieldTypes.size();
  // The class of the first data member that takes storage, or null (an empty base of that class keeps its byte).
  auto firstMemberClass = [&]() -> const Ty*
  {
    for (Decl* m : fieldDecls)
      if (!isOverlapping(m))
        return types.unqualified(types.stripRef(fieldTypes[fieldIndex[m]]));
    return nullptr;
  };
  if (ownVptr)
    fieldTypes.push_back(types.pointer(types.voidType()));
  std::vector<uint32_t> baseIndex(baseKeys.size());
  for (bool polymorphicPass : {true, false})
    for (size_t i = 0; i < baseKeys.size(); ++i)
      if (layoutOf(baseKeys[i])->polymorphic == polymorphicPass)
      {
        baseIndex[i] = uint32_t(fieldTypes.size());
        fieldTypes.push_back(baseKeys[i]);
      }
  for (size_t i = 0; i < baseKeys.size(); ++i)
    bases.push_back({baseKeys[i], baseIndex[i]});
  auto isBaseField = [&](size_t i)
  {
    for (auto& [base, index] : bases)
      if (index == i)
        return true;
    return false;
  };
  const Ty* byte = types.intType(8, true);
  int bitUnitIndex = -1;    // the storage field the current run of bit fields shares (MSVC's rules)
  int64_t bitUnitBits = 0;  // its size in bits
  int64_t bitUsed = 0;
  // Off Windows, SysV's rules (the target's C), but for a [[packed]] class: the next free bit while a run of bit fields
  // goes on, the storage unit open (its field, its first and end byte).
  bool sysvBits = !windowsTarget && (!(c->attributes & ATTR_Packed) || packedByGcc(c));
  bool sysvRun = false;
  int64_t sysvNextBit = 0;
  int sysvUnit = -1;
  int64_t sysvUnitStart = 0, sysvUnitEnd = 0;
  bool failed = false;
  // The alignment a field is placed at off Windows, as the code generator's buildStruct has it (placedAt).
  auto placedAt = [&](size_t i, const FieldBytes& bytes) -> int64_t
  {
    bool base = std::any_of(bases.begin(), bases.end(), [&](const auto& b) { return b.second == i; });
    int64_t align = packedByGcc(c) && !base ? 1 : bytes.align;
    for (Decl* m : fieldDecls)
      if (auto* v = static_cast<VariableDecl*>(m); m->kind == NodeKind::VariableDecl && !v->bitfield && fieldIndex[m] == i)
      {
        if (m->attributes & ATTR_Packed)
          align = 1;
        std::optional<int64_t> written = alignmentOf(v->alignment, memberCtx.scope);
        failed = failed || !written;
        align = std::max(align, written.value_or(1));
      }
    return c->pack ? std::min<int64_t>(align, c->pack) : align;
  };
  // Where the fields end (an empty base takes no byte unless the first data member is of its class).
  auto layoutEnd = [&]() -> int64_t
  {
    const Ty* firstMember = firstMemberClass();
    int64_t end = 0;
    for (size_t i = overlappingFields; i < fieldTypes.size(); ++i)
    {
      const Ty* f = fieldTypes[i];
      if (isBaseField(i))
      {
        std::shared_ptr<const ByteLayout> bl = layoutOf(f);
        if (!bl)
        {
          failed = true;
          return 0;
        }
        if (bl->empty && types.unqualified(types.stripRef(f)) != firstMember)
          continue;
      }
      std::optional<FieldBytes> ff = facts(f);
      if (!ff)
      {
        failed = true;
        return 0;
      }
      end = roundUp(end, placedAt(i, *ff)) + ff->size;
    }
    return end;
  };
  auto padTo = [&](int64_t at)
  {
    int64_t end = layoutEnd();
    if (at > end)
      fieldTypes.push_back(types.array(byte, uint32_t(at - end)));
  };
  auto closeUnit = [&]()
  {
    if (sysvUnit < 0)
      return;
    fieldTypes[sysvUnit] = types.array(byte, uint32_t(sysvUnitEnd - sysvUnitStart));
    sysvUnit = -1;
  };
  auto endRun = [&]()
  {
    if (!sysvRun)
      return;
    closeUnit();
    padTo((sysvNextBit + 7) / 8);
    sysvRun = false;
  };
  for (Decl* m : members)
  {
    if (failed)
      return std::nullopt;
    if (isAnonymous(m))
    {
      // An anonymous struct or union: a field laid out under the enclosing instance's arguments.
      const Ty* ft = types.classType(m, key->args);
      if (!layoutOf(ft))
        return std::nullopt;
      endRun();
      fieldIndex[m] = uint32_t(fieldTypes.size());
      fieldDecls.push_back(m);
      fieldTypes.push_back(ft);
      bitUnitIndex = -1;
      continue;
    }
    if (!isDataMember(m))
      continue;
    std::optional<bool> holds = whenHolds(m);
    if (!holds)
      return std::nullopt;
    if (!*holds)
      continue;
    auto* v = static_cast<VariableDecl*>(m);
    if (!v->name.empty())
      for (Decl* f : fieldDecls)
        if ((m->when || f->when) && f->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(f)->name.empty() &&
            static_cast<VariableDecl*>(f)->name.last().symbol == v->name.last().symbol)
          return std::nullopt; // (two `when` declarations of one member at once: the code generator's error)
    if (isOverlapping(m))
    {
      fieldDecls.push_back(m); // (its field is among the first)
      bitUnitIndex = -1;       // (bit fields before and after it share no unit)
      endRun();
      continue;
    }
    const Ty* ft = declaredTypeOf(m, sp, 0);
    if (!known(ft))
      return std::nullopt;
    // A flexible array member (`char data[];`) or a zero-length array (`char data[0];`): the last data member of a struct
    // with others, without a bit width.
    for (const Ty* a = types.unqualified(ft); a && a->kind == TyKind::Array; a = types.unqualified(a->inner))
      if (a->count == 0 && !(c->file && c->file->isImported))
      {
        if (a != types.unqualified(ft) || !zeroLength(m) || !lastDataMember(m) || fieldDecls.empty() || v->bitfield)
          return std::nullopt; // (the code generator's errors)
        out.flexible = true;
      }
    if (Expr* widthExpr = v->bitfield)
    {
      std::optional<int64_t> w = constEval(widthExpr, memberCtx, 0);
      if (!w || *w < 0)
        return std::nullopt;
      const Ty* unit = bitfieldUnit(ft);
      std::optional<FieldBytes> uf = unit ? facts(unit) : std::nullopt;
      if (!uf || ((m->attributes & ATTR_Packed) && !sysvBits))
        return std::nullopt; // (a packed bit field in MSVC's units: the code generator's error)
      if (sysvBits)
      {
        // SysV: the next free bit, unless the field would straddle a boundary of its type's size (or is of width 0: it
        // pads to its type's alignment and holds nothing); bit fields sharing a byte share a storage unit; a named one
        // gives the class its type's alignment. One packed by GCC's attribute or under #pragma pack crosses such
        // boundaries; an alignment written on it is its first bit's too (buildStruct).
        int64_t typeBits = uf->size * 8, alignBits = uf->align * 8;
        int64_t bit = sysvRun ? sysvNextBit : layoutEnd() * 8;
        int64_t width = *w;
        std::optional<int64_t> declared = alignmentOf(v->alignment, memberCtx.scope);
        if (failed || width > typeBits || !declared)
          return std::nullopt;
        int64_t written = v->alignment ? *declared * 8 : 0;
        alignBits = width ? int64_t(bitfieldAlignBits(c, m, uint64_t(alignBits), uint64_t(written))) : std::max(alignBits, written);
        if (width == 0 || (!c->pack && (bit % alignBits) + width > typeBits))
          bit = roundUp(bit, alignBits);
        else if (written && (!c->pack || written <= c->pack * 8))
          bit = roundUp(bit, written);
        sysvRun = true;
        if (width == 0)
        {
          closeUnit();
          sysvNextBit = bit;
          continue;
        }
        int64_t first = bit / 8, end = (bit + width + 7) / 8;
        if (sysvUnit >= 0 && first < sysvUnitEnd)
          sysvUnitEnd = std::max(sysvUnitEnd, end);
        else
        {
          closeUnit();
          padTo(first);
          sysvUnit = int(fieldTypes.size());
          sysvUnitStart = first;
          sysvUnitEnd = end;
          fieldTypes.push_back(types.array(byte, uint32_t(end - first)));
          fieldDecls.push_back(m); // (the first field of the unit stands for the unit)
        }
        fieldIndex[m] = uint32_t(sysvUnit);
        sysvNextBit = bit + width;
        if (!v->name.empty())
          bitFieldAlign = std::max(bitFieldAlign, alignBits / 8);
        continue;
      }
      if (*w == 0)
      {
        // `unsigned : 0;` as MSVC lays it out: right after a bit field it ends that field's unit, and the next field
        // starts at its type's alignment, which the class takes; anywhere else nothing.
        if (bitUnitIndex >= 0)
        {
          zeroWidthAligned.push_back({uint32_t(fieldTypes.size()), uf->align});
          bitFieldAlign = std::max(bitFieldAlign, uf->align);
        }
        bitUnitIndex = -1;
        continue;
      }
      int64_t unitBits = uf->size * 8, width = *w;
      if (bitUnitIndex < 0 || bitUnitBits != unitBits || bitUsed + width > unitBits)
      {
        bitUnitIndex = int(fieldTypes.size());
        bitUnitBits = unitBits;
        bitUsed = 0;
        fieldTypes.push_back(unit);
        fieldDecls.push_back(m);
      }
      fieldIndex[m] = uint32_t(bitUnitIndex);
      bitUsed += width;
      continue;
    }
    bitUnitIndex = -1;
    endRun();
    fieldIndex[m] = uint32_t(fieldTypes.size());
    fieldDecls.push_back(m);
    fieldTypes.push_back(ft);
  }
  endRun(); // (a zero-width bit field last pads the class to its boundary)
  if (failed)
    return std::nullopt;
  // Every field's facts, and a member holding a class with a flexible array member (the last data member may hold one).
  std::vector<FieldBytes> f;
  for (const Ty* x : fieldTypes)
  {
    std::optional<FieldBytes> ff = facts(x);
    if (!ff)
      return std::nullopt;
    f.push_back(*ff);
  }
  for (Decl* m : fieldDecls)
    if (f[fieldIndex[m]].layout && f[fieldIndex[m]].layout->flexible)
    {
      const Ty* held = types.unqualified(fieldTypes[fieldIndex[m]]);
      bool several = held->kind == TyKind::Array;
      while (held->kind == TyKind::Array)
        held = types.unqualified(held->inner);
      if (held->kind != TyKind::Class)
        continue;
      if (several || !lastDataMember(m))
        return std::nullopt; // (the code generator's error)
      out.flexible = true;
    }
  // Empty bases take no storage, unless the first member is of the same class.
  std::vector<bool> zero(fieldTypes.size(), false);
  std::fill_n(zero.begin(), overlappingFields, true);
  const Ty* firstMember = firstMemberClass();
  bool allBasesEmpty = true;
  for (auto& [base, index] : bases)
  {
    bool emptyBase = f[index].layout && f[index].layout->empty;
    allBasesEmpty = allBasesEmpty && emptyBase;
    zero[index] = emptyBase && types.unqualified(types.stripRef(fieldTypes[index])) != firstMember;
  }
  out.empty = !out.polymorphic && fieldDecls.size() == overlapping.size() && allBasesEmpty;
  bool packed = (c->attributes & ATTR_Packed) != 0;
  // alignPadding: members' alignas, GCC's packed, #pragma pack, MSVC's push back after a vtable pointer of its own, the
  // class's alignas, its bit fields' alignment; then the fields' places with the padding written out, and its size and
  // alignment. A packed member (each of a packed class's, one packed by its own attribute) has alignment 1 but for one
  // written on it, which it keeps.
  bool classPacked = packed;
  size_t n = fieldTypes.size();
  std::vector<int64_t> declaredAt(n, 0);
  std::vector<bool> packedField(n, classPacked);
  // On MSVC's target a member that GCC's packed attribute packs (each of a struct's it packs, an imported C struct's
  // too, and a member's own) keeps its type's required alignment (an aligned struct's, an SSE vector's, an array of
  // them), as clang lays it out there (MicrosoftRecordLayoutBuilder, as under #pragma pack); Itanium's layout, windows-gnu's
  // too, packs it to 1. A [[packed]] class's members have 1 on every target.
  std::vector<bool> keepsRequired(n, msvcAbi && packedByGcc(c));
  bool packedMember = false;
  for (Decl* m : members)
    if (isDataMember(m) && fieldIndex.count(m))
    {
      auto* v = static_cast<VariableDecl*>(m);
      uint32_t i = fieldIndex[m];
      if (v->alignment && (!v->bitfield || windowsTarget)) // (off Windows a bit field's unit has its place already)
      {
        std::optional<int64_t> a = alignmentOf(v->alignment, memberCtx.scope);
        if (!a)
          return std::nullopt;
        declaredAt[i] = std::max(declaredAt[i], *a);
      }
      if (v->attributes & ATTR_Packed)
      {
        packedField[i] = true;
        packedMember = true;
        keepsRequired[i] = msvcAbi;
      }
    }
  // (GCC's attribute packs the data members alone: a base keeps its alignment, but on MSVC's target)
  bool alignedBase = false;
  if (packedByGcc(c) && !msvcAbi)
    for (auto& [base, i] : bases)
      if (!zero[i] && f[i].align > 1)
      {
        packedField[i] = false;
        alignedBase = true;
      }
  auto alignmentUnderPack = [&](size_t i)
  {
    int64_t own = std::max(f[i].align, declaredAt[i]);
    int64_t required = msvcAbi ? std::max(f[i].requiredAlign, declaredAt[i]) : 1;
    return std::max(std::min<int64_t>(own, c->pack), required);
  };
  int64_t packedTo = 0;
  if (c->pack)
  {
    for (size_t i = 0; i < n; ++i)
      if (!zero[i] && alignmentUnderPack(i) < std::max(f[i].align, declaredAt[i]))
        packedTo = c->pack;
    packed = packed || packedTo;
  }
  packed = packed || packedMember;
  int64_t natural = 1;
  for (size_t i = 0; i < n; ++i)
    if (!zero[i] && !packed)
      natural = std::max(natural, f[i].llvmAlign);
  out.llvmAlign = natural;
  std::vector<int64_t> place(n, 0); // each field's offset
  bool laidOut = false;
  bool needed = packedTo != 0 || packedMember || alignedBase;
  for (size_t i = 0; i < n; ++i)
    needed = needed || declaredAt[i] > (packed ? 1 : f[i].llvmAlign);
  if (!classPacked) // (a packed class's bit fields keep MSVC's units, at alignment 1)
    for (auto [index, boundary] : zeroWidthAligned)
      if (index < n)
      {
        declaredAt[index] = std::max(declaredAt[index], boundary);
        needed = needed || boundary > f[index].llvmAlign;
      }
  for (size_t i = 0; i < n && !needed; ++i)
    needed = (!zero[i] && !packedField[i] && f[i].overAligned) || (!zero[i] && keepsRequired[i] && f[i].requiredAlign > 1);
  int64_t vptrShift = 0;
  size_t firstAfterVptr = n;
  if (msvcAbi && out.polymorphic && primary < 0 && n > 0 && !classPacked)
  {
    int64_t largest = 1;
    size_t vptrField = 0;
    while (vptrField < n && zero[vptrField])
      ++vptrField;
    for (size_t i = vptrField + 1; i < n; ++i)
      if (!zero[i])
      {
        largest = std::max({largest, f[i].align, declaredAt[i]});
        firstAfterVptr = std::min(firstAfterVptr, i);
      }
    int64_t pointer = vptrField < n ? f[vptrField].size : 8;
    vptrShift = roundUp(pointer, largest);
    if (vptrShift > pointer && firstAfterVptr < n)
      needed = true;
    else
      vptrShift = 0;
  }
  bool unitsPacked = classPacked && !sysvBits; // (MSVC's units in a packed class ask for no alignment)
  int64_t declaredClass = std::max<int64_t>(*classAlignment, unitsPacked ? 1 : bitFieldAlign);
  for (auto& [base, i] : bases)
    if (zero[i]) // (an empty base takes no bytes, but its alignment is the class's too, whatever packs the class)
      declaredClass = std::max(declaredClass, f[i].align);
  if (needed || declaredClass > natural)
  {
    // The fields with the padding before each written out where LLVM would not put it.
    int64_t offset = 0, align = 1;
    for (size_t i = 0; i < n; ++i)
    {
      bool none = zero[i];
      int64_t written = c->pack && !msvcAbi ? std::min<int64_t>(declaredAt[i], c->pack) : declaredAt[i];
      int64_t want = none            ? 1
                     : packedField[i] ? std::max<int64_t>({1, written, keepsRequired[i] ? f[i].requiredAlign : 1})
                     : packedTo       ? alignmentUnderPack(i)
                                      : std::max(f[i].align, declaredAt[i]);
      int64_t at = roundUp(offset, want);
      if (i == firstAfterVptr && vptrShift)
        at = std::max(at, vptrShift);
      place[i] = at;
      offset = at + (none ? 0 : f[i].size);
      align = std::max(align, want);
    }
    if (out.empty)
      offset = std::max<int64_t>(offset, 1); // its byte of its own
    align = std::max(align, declaredClass);
    out.size = std::max<int64_t>(roundUp(offset, align), 1);
    out.align = align;
    out.overAligned = align > natural;
    laidOut = true;
  }
  if (!laidOut)
  {
    // fieldsSize: each field at its alignment (1 in a [[packed]] class), an empty base nowhere.
    int64_t offset = 0, align = 1;
    for (size_t i = 0; i < n; ++i)
    {
      if (zero[i])
      {
        place[i] = offset;
        continue;
      }
      int64_t a = packed ? 1 : f[i].align;
      place[i] = roundUp(offset, a);
      offset = place[i] + f[i].size;
      align = std::max(align, a);
    }
    align = std::max(align, *classAlignment);
    out.size = std::max<int64_t>(roundUp(offset, align), 1);
    out.align = align;
  }
  out.requiredAlign = *classAlignment;
  for (size_t i = 0; i < n; ++i)
    out.requiredAlign = std::max(out.requiredAlign, f[i].requiredAlign);
  for (Decl* m : fieldDecls)
    if (!isAnonymous(m))
      out.members.push_back({m, place[fieldIndex[m]]});
    else
      out.anonymous.push_back({fieldTypes[fieldIndex[m]], place[fieldIndex[m]]});
  for (const auto& [m, index] : fieldIndex)
    if (std::none_of(out.members.begin(), out.members.end(), [&](const auto& p) { return p.first == m; }) && !isAnonymous(const_cast<Decl*>(m)))
      out.members.push_back({m, place[index]}); // (a bit field after the first of its unit: the unit's place)
  for (auto& [base, index] : bases)
    out.bases.push_back({base, place[index]});
  for (size_t i = 0; i < n; ++i)
  {
    const Ty* held = types.unqualified(fieldTypes[i]);
    while (held->kind == TyKind::Array)
      held = types.unqualified(held->inner);
    if (held->kind == TyKind::Class || (held->kind == TyKind::Lambda && held->decl))
      out.held.push_back(fieldTypes[i]);
  }
  return out;
}

auto GlobalScope::Impl::noteFrontLayout(const Ty* t, int64_t size, int64_t align) -> void
{
  std::lock_guard lock(frontLayoutsMutex);
  frontLayouts.emplace(types.unqualified(t), std::pair<int64_t, int64_t>{size, align});
}

auto GlobalScope::Impl::noteFrontOffset(const Ty* t, const Decl* m, int64_t offset) -> void
{
  std::lock_guard lock(frontLayoutsMutex);
  frontOffsets.emplace(std::pair<const Ty*, const Decl*>{types.unqualified(t), m}, offset);
}
