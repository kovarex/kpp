// struct Emitter's members: values and conversions; their declarations in Values.hpp, part of the
// struct's body in Codegen/Emitter.hpp. A translation unit of its own since 2026-11-05 (codegen.cpp
// split, stage 2), moved without a change.
#include "Emitter.hpp"

// design.md 24: which conversion operator a conversion runs is the one rule's (GlobalScope::
// chooseConversion), which the interpreter and the checker follow too; here as codegen's types have
// it (the class declaring it canonical, for callConversion's base address).
auto codegen::Emitter::conversionOf(const Ty* from, const Ty* to, GlobalScope::ConversionKind kind, bool explicitCast, Node* at, const Ty** foundIn,
                                    TemplateArgs* opArgs, ConversionContext context) -> FunctionDecl*
{
  const Ty* in = nullptr;
  FunctionDecl* op = from && isClass(types.stripRef(from)) ? global.chooseConversion(from, to, kind, explicitCast, &in, opArgs, context != ConversionContext::Copy)
                                                           : nullptr;
  // A conversion to bool whose context the caller does not say: a condition's operator (an explicit
  // operator bool) and a copy's (an implicit one) must be the same one (ConversionContext).
  if (op && context == ConversionContext::Unknown && !explicitCast && to && types.unqualified(types.stripRef(to))->kind == TyKind::Bool &&
      (kind == GlobalScope::ConversionKind::ToType || kind == GlobalScope::ConversionKind::ToValue))
  {
    const Ty* copyIn = nullptr;
    TemplateArgs copyArgs;
    FunctionDecl* copied = global.chooseConversion(from, to, kind, false, &copyIn, &copyArgs, false);
    if (copied && (copied != op || copyIn != in))
      unsupported(at, "a conversion of " + types.toString(from, &symbols) + " to bool where a condition (or a direct-initialization) would take " +
                          writtenName(op) + " and a copy-initialization " + writtenName(copied) + ", and codegen does not know which this is");
  }
  if (op && !explicitCast && (op->flags & DF_Implicit) && implicitUsesOn() && currentFile && at)
    noteImplicitUse(op->file, op->token, locationOf(at, currentFile, false)); // (a use of the mark, --implicit-uses)
  if (foundIn)
    *foundIn = op ? canonicalClass(in, at) : nullptr;
  return op;
}

auto codegen::Emitter::conversionObject(const Value& v) -> const Ty*
{
  if (!isClass(v.ty) || v.category == Value::Category::Unknown)
    return v.ty;
  return v.category == Value::Category::Lvalue ? types.lref(v.ty) : types.rref(v.ty);
}

auto codegen::Emitter::conversionObject(Expr* e) -> const Ty*
{
  const Ty* given = argumentType(e, withCurrentArgs(e->ty), types);
  return isClass(given) ? types.rref(given) : given;
}

auto codegen::Emitter::conversionOperator(const Ty* from, const Ty* to, Node* at, const Ty** foundIn, bool explicitCast, TemplateArgs* opArgs,
                                          ConversionContext context) -> FunctionDecl*
{
  return conversionOf(from, to, GlobalScope::ConversionKind::ToType, explicitCast, at, foundIn, opArgs, context);
}

auto codegen::Emitter::contextuallyConverted(const Value& object, GlobalScope::ConversionKind kind, Node* at) -> std::optional<Value>
{
  const Ty* owner = nullptr;
  TemplateArgs opArgs;
  FunctionDecl* op = conversionOf(conversionObject(object), nullptr, kind, false, at, &owner, &opArgs);
  if (!op)
    return std::nullopt;
  return callConversion(op, object.ty, owner, object.text, at, &opArgs);
}

auto codegen::Emitter::dereferencedPointer(const Value& object, Node* at) -> std::optional<Value>
{
  const Ty* pointer = global.dereferencedPointerOf(conversionObject(object));
  if (!pointer)
    return std::nullopt;
  return convert(object, pointer, at, false, ConversionContext::Copy);
}

auto codegen::Emitter::subscriptPointer(const Value& object, IndexExpr* i, Node* at) -> std::optional<Value>
{
  // (`2[scoped]`: no member candidate where the left operand is no class, [over.match.oper] 3.1; nor one that does not take the object)
  if (!i->indexFirst)
    if (FunctionDecl* f = findMemberFunction(object.ty, operatorName(P::LBracket), argTypesOf(i->args), conversionObject(object), at, nullptr, true);
        f && (i->callee || global.takesObject(f, conversionObject(object))))
      return std::nullopt;
  const Ty* pointer = global.subscriptPointerOf(conversionObject(object));
  if (!pointer)
  {
    if (i->indexFirst)
      unsupported(at, "a subscript `i[object]` of " + types.toString(object.ty, &symbols) + ", which converts to no pointer here");
    return std::nullopt;
  }
  // The object, then its conversion, then the index ([expr.sub] 1: E1 before E2), as clang and g++ run them.
  return convert(object, pointer, at, false, ConversionContext::Copy);
}

auto codegen::Emitter::callConversion(FunctionDecl* op, const Ty* objectTy, const Ty* owner, const std::string& addr, Node* at, const TemplateArgs* opArgs,
                                      bool keepReference, const std::string& sret) -> Value
{
  std::string self = addr;
  if (owner != canonicalClass(objectTy, at) && !baseAddress(objectTy, owner, addr, self, at))
    unsupported(at, "a conversion operator of the base " + types.toString(owner, &symbols) + ", which the layout of " +
                        types.toString(objectTy, &symbols) + " does not have");
  // A virtual one is the object's override (ScriptRenderBase's pure `virtual explicit operator
  // bool() const`, which was called directly: a link error, or the base's body for an impure one).
  std::string indirect;
  if (op->templateParams.empty() && isClass(owner) && structFor(owner, at).polymorphic)
    if (int slot = slotOf(owner, op, at); slot >= 0)
      indirect = virtualCallee(self, owner, slot, at);
  Value result = callFunction(op, opArgs && !op->templateParams.empty() ? *opArgs : global.classArgsOf(owner), owner, self, sret, {}, at, indirect);
  return keepReference ? result : callRvalue(result, at); // (keepReference: a reference's address, for a reference to bind)
}

auto codegen::Emitter::scalarZero(const Ty* t, Node* at) -> Value
{
  // (Until 2026-12-01 a pointer to a data member's was 0, one to the first member, silently: `Data()`, `T{}` of one.)
  if (types.unqualified(t)->kind == TyKind::MemberPointer)
    return convert(Value{"null", types.nullptrType()}, t, at);
  // (Until 2026-12-22 a vector's, `__m128d()` of Eigen's `pzero(Packet())`, was "0": LLVM refused the whole module.)
  return {t->kind == TyKind::Float ? "0.0" : t->kind == TyKind::Pointer ? "null" : types.unqualified(t)->kind == TyKind::Vector ? "zeroinitializer" : "0", t};
}

auto codegen::Emitter::zeroIsNoPointer(Node* at) -> bool
{
  if (!currentFile || currentFile->isImported)
    return false;
  if (returnUnknown && at && at->kind == NodeKind::ReturnStmt)
    return false; // (the pointer stands for a result that the checker does not know)
  Node* e = at && at->kind == NodeKind::ReturnStmt ? static_cast<ReturnStmt*>(at)->value : at;
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  // A literal 0 is the walk's to report (Walker::noteZeroNull: an initializer, an assignment, a
  // comparison, an argument, a return, `T*` in a template's own walk), as an error or, under
  // --zero-null-warnings, a warning. Here: a constant that is 0, which no walk sees as a literal.
  if (e && e->kind == NodeKind::ConditionalExpr)
    return false; // (`p ? q : 0`: its literal is the walk's)
  if (e && e->kind == NodeKind::LiteralExpr)
  {
    // What the walk did not see (a brace list's member: `Heap hh = { 0, 0, 0 };`), once.
    ParsedFile* in = static_cast<LiteralExpr*>(e)->file ? static_cast<LiteralExpr*>(e)->file : currentFile;
    if (!in || in->isImported || !firstZeroNull(in, e->token))
      return false;
    if (zeroNullWarningsOn())
    {
      noteZeroNullWarning(locationOf(e, in, true) + ": warning: the literal 0 is no pointer: write nullptr (design.md, \"The core language\")");
      return false;
    }
    fail(e, "the literal 0 is no pointer: write nullptr (design.md, \"The core language\")");
    return true;
  }
  if (zeroNullWarningsOn())
    return false; // (convert.cmd's nullptr pass rewrites literals; a constant is the converter's to write)
  fail(at, "an integer 0 is no pointer: write nullptr (design.md, \"The core language\")");
  return true;
}

auto codegen::Emitter::subscriptIndex(IndexExpr* i, Node* at) -> Value
{
  Value v = rvalue(i->args[0]);
  const Ty* baseTy = i->base->ty ? types.unqualified(types.stripRef(i->base->ty)) : nullptr;
  if (types.unqualified(v.ty)->kind == TyKind::Enum && !scopedEnum(v.ty))
    return operandAs(v, types.intType(64), at);
  if (!scopedEnum(v.ty) || !baseTy || baseTy->kind != TyKind::Array)
    return convert(v, types.intType(64), at);
  Value index = convert(operandAs(v, enumUnderlying(types.unqualified(v.ty)), at), types.intType(64), at);
  if (debug && baseTy->count)
  {
    std::string inside = newTemp(), okL = newLabel("index.ok"), failL = newLabel("index.fail");
    append(fn, "  ", inside, " = icmp ult i64 ", index.text, ", ", decimal(baseTy->count), "\n");
    append(fn, "  br i1 ", inside, ", label %", okL, ", label %", failL, "\n");
    startBlock(failL);
    auto [line, column] = lineColumnOf(at->token);
    callAssertFailed(line, column, cStringConstant("the enum index is outside the array"));
    fn += "  unreachable\n";
    startBlock(okL);
  }
  return index;
}

auto codegen::Emitter::operandAs(Value v, const Ty* to, Node* at) -> Value
{
  const bool outer = operandConversion;
  operandConversion = true;
  v = convert(v, to, at);
  operandConversion = outer;
  return v;
}

// One declaration is one enumeration only when one side's instance is unknown (no arguments, or the pattern's own: an
// enumerator of a class template's member enum named through an instance, `Fast::Enum::True`, is still typed Enum<Tag>), as
// OverloadResolution ranks it: two instances of an enumeration template (NamedBool<SoundTag> and NamedBool<DragTag>) are
// two types (until 2026-11-22 one converted to the other, and compared with it, silently).
auto codegen::Emitter::sameEnumeration(const Ty* a, const Ty* b) -> bool
{
  a = types.unqualified(a);
  b = types.unqualified(b);
  auto unknownInstance = [&](const Ty* t) { return !TypeTable::ofInstance(t) || types.isDependent(t); };
  return a->kind == TyKind::Enum && b->kind == TyKind::Enum && (a == b || (a->decl == b->decl && (unknownInstance(a) || unknownInstance(b))));
}

// The decimal integer literal `text`, of an integer type of fromBits bits (unsigned or not), converted to
// an integer type of toBits bits: extended by its own type's sign, cut to the target's bits, written as
// the target's signed value (LLVM reads a negative literal as its bits). Null if text is no such literal.
static std::optional<std::string> convertedIntegerLiteral(const std::string& text, unsigned fromBits, unsigned toBits, bool fromUnsigned)
{
  if (text.empty() || fromBits == 0 || fromBits > 64 || toBits == 0 || toBits > 64)
    return std::nullopt;
  const size_t first = text[0] == '-' ? 1 : 0;
  if (first == text.size())
    return std::nullopt;
  uint64_t magnitude = 0;
  for (size_t i = first; i < text.size(); ++i)
  {
    if (text[i] < '0' || text[i] > '9')
      return std::nullopt;
    const uint64_t digit = uint64_t(text[i] - '0');
    if (magnitude > (UINT64_MAX - digit) / 10)
      return std::nullopt; // (more than 64 bits: no literal kpp writes)
    magnitude = magnitude * 10 + digit;
  }
  uint64_t bits = first ? uint64_t(0) - magnitude : magnitude; // (its low 64 bits, two's complement)
  auto signExtended = [](uint64_t value, unsigned width) { return width < 64 && (value >> (width - 1) & 1) ? value | ~((uint64_t(1) << width) - 1) : value; };
  if (fromBits < 64)
  {
    bits &= (uint64_t(1) << fromBits) - 1;
    if (!fromUnsigned)
      bits = signExtended(bits, fromBits);
  }
  if (toBits < 64)
    bits = signExtended(bits & ((uint64_t(1) << toBits) - 1), toBits);
  return std::to_string(int64_t(bits));
}

// MMX's __m64, one int64 (GlobalScope's built-in names), and a scalar: a 64-bit integer converts to it and from it, its
// bits, and nothing else does, as clang's casts between a vector and a scalar ("C-style cast from scalar 'int' to vector
// '__m64' of different size", "from 'double' to '__m64' is not allowed"): a splat would be the value widened.
auto codegen::Emitter::oneLaneVectorScalar(const Ty* scalar, const Ty* vector, Node* at) -> void
{
  const Ty* s = types.unqualified(scalar);
  const Ty* integer = s->kind == TyKind::Enum ? enumUnderlying(s) : s;
  if (integer->kind != TyKind::Int || sizeOf(s, at) != sizeOf(vector, at))
    fail(at, "no conversion between " + types.toString(vector, &symbols) + " and " + types.toString(scalar, &symbols) +
                 ": MMX's __m64 converts to and from a 64-bit integer only, its bits, as in C++ (clang)");
}

auto codegen::Emitter::convert(Value v, const Ty* to, Node* at, bool explicitCast, ConversionContext context) -> Value
{
  const Ty* from = v.ty;
  to = types.stripRef(to);
  if (!to || !to->isKnown())
    unsupported(at, "a conversion to an unknown type");
  if (from == to || types.unqualified(from) == types.unqualified(to))
    return {v.text, to, v.isTemporary};
  // A value whose type the checker did not find is no pointer to compare with null or pass on.
  if (!from->isKnown())
    unsupported(at, "a conversion from a value of unknown type to " + types.toString(to, &symbols));
  // A kpp enum's own conversion operator (`operator bool() const`, kovarex 2026-11-11), called on the value as a class's is on
  // its object: the value in a slot of its own, `this` there.
  // (An explicit type's cast to its underlying type is its value, never its own operator: `u32(this)` in its `implicit
  // operator u32()` would call itself, design.md 33.)
  // Not for what the language makes of the value itself (operandAs): a switch, `a < b` and an index used the number that an own
  // `operator i32()` gives, silently, until 2026-12-28. One not marked implicit converts where the code asks for the type; where
  // nobody says how a value is converted here, an `enum class` is, since it converts in no other way.
  if (from->kind == TyKind::Enum && !operandConversion &&
      !(explicitCast && explicitType(from) && types.unqualified(to) == types.unqualified(enumUnderlying(explicitType(from)))))
    if (FunctionDecl* op = global.enumConversion(from, to, explicitCast || context == ConversionContext::Direct || (context == ConversionContext::Unknown && scopedEnum(from))))
    {
      const Ty* et = types.unqualified(from);
      std::string slot = newObjectSlot(et, at);
      append(fn, "  store ", llType(et, at), " ", v.text, ", ptr ", slot, "\n");
      const Ty* instance = enumInstance(et);
      Value result = callFunction(op, instance ? global.classArgsOf(instance) : TemplateArgs{}, instance, slot, "", {}, at);
      return convert(callRvalue(result, at), to, at);
    }
  // C++'s enumeration conversions ([conv.prom] 3, [expr.static.cast] 10): nothing converts to an
  // enumeration without a cast (an integer, a bool, a floating value, another enumeration), and a
  // scoped one (enum class) converts to nothing; an unscoped one to a number is implicit. Until
  // 2026-11-05 `Color c = 1;`, `int x = Scoped::A;` and `Color c = Scoped::A;` compiled. Imported C
  // keeps C's rule.
  // An explicit bool is a condition's, !'s, &&'s and ||'s bool, as a class's explicit operator bool is (design.md 33).
  if (const Ty* s = explicitType(from); s && context == ConversionContext::Direct && types.unqualified(to)->kind == TyKind::Bool &&
                                       enumUnderlying(s)->kind == TyKind::Bool)
    explicitCast = true;
  if (!explicitCast && !operandConversion && !(currentFile && currentFile->isImported))
  {
    const Ty* uf = types.unqualified(from), *ut = types.unqualified(to);
    auto number = [](const Ty* t) { return t->kind == TyKind::Int || t->kind == TyKind::Char || t->kind == TyKind::Bool || t->kind == TyKind::Float; };
    auto scoped = [](const Ty* t) { return t->decl && t->decl->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(t->decl)->isClass; };
    bool sameEnum = sameEnumeration(uf, ut);
    if (!sameEnum && ut->kind == TyKind::Enum && (uf->kind == TyKind::Enum || number(uf)))
      fail(at, "a value of type " + types.toString(from, &symbols) + " does not convert to the " + (explicitType(ut) ? "explicit type " : "enumeration ") + types.toString(to, &symbols) + " without a cast");
    if (!sameEnum && uf->kind == TyKind::Enum && scoped(uf) && number(ut))
      fail(at, std::string("a value of the ") + (explicitType(uf) ? "explicit type " : "enum class ") + types.toString(from, &symbols) + " does not convert to " + types.toString(to, &symbols) + " without a cast");
  }
  // (`enum class E : bool`: converts as a bool does, `(E)2` to true, and reads as 0 or 1, never -1.)
  auto kindOf = [&](const Ty* t) { return t->kind == TyKind::Enum ? (enumUnderlying(t)->kind == TyKind::Bool ? TyKind::Bool : TyKind::Int) : t->kind; };
  TyKind fk = kindOf(from), tk = kindOf(to);
  auto bitsOf = [&](const Ty* t) -> uint8_t { return t->kind == TyKind::Enum ? uint8_t(enumUnderlying(t)->bits) : t->bits; };
  auto unsignedOf = [&](const Ty* t) { return t->kind == TyKind::Enum ? enumUnderlying(t)->isUnsigned : t->isUnsigned; };
  if (isLambda(from) && tk == TyKind::Pointer && to->inner && to->inner->kind == TyKind::Function)
  {
    if (FunctionDecl* call = to->inner->isNoexcept() ? global.closureCallOperator(types.unqualified(from)) : nullptr; call && !global.isNoexcept(call, {}))
      fail(at, "a lambda that is not noexcept does not convert to " + types.toString(to, &symbols));
    return {lambdaThunk(from, to->inner, at), to}; // a lambda without captures as a pointer to function
  }
  if (isLambda(from) && to->isScalar())
    if (const std::string needed = global.castNeeded(from, to, false); !needed.empty())
      fail(at, needed); // (a bool among them: C++ converts the pointer to its function to one, which is always true)
  if (fk == TyKind::Class && isLambda(to))
  {
    // A class derived from a closure type (the overload-set idiom given lambdas) as that closure:
    // its base subobject, wherever it lies, as for a base class.
    std::string addr;
    if (!baseAddress(from, to, v.text, addr, at))
      unsupported(at, "a conversion of " + types.toString(from, &symbols) + " to the closure type " + types.toString(to, &symbols) + ", no base of it");
    return {addr, to, v.isTemporary && addr == v.text};
  }
  if (fk == TyKind::Class || tk == TyKind::Class)
  {
    if (fk == TyKind::Class && tk == TyKind::Class)
    {
      std::string addr;
      if (baseAddress(from, to, v.text, addr, at))
        return {addr, to, v.isTemporary && addr == v.text};
    }
    if (fk == TyKind::Class)
    {
      const Ty* owner = nullptr;
      TemplateArgs opArgs;
      if (FunctionDecl* op = conversionOperator(conversionObject(v), to, at, &owner, explicitCast, &opArgs, context))
        return convert(callConversion(op, from, owner, v.text, at, &opArgs), to, at);
      bool ambiguous = false;
      global.chooseConversion(conversionObject(v), to, GlobalScope::ConversionKind::ToType, explicitCast, nullptr, nullptr, context != ConversionContext::Copy,
                              &ambiguous);
      if (ambiguous)
        fail(at, "the conversion of " + types.toString(types.unqualified(from), &symbols) + " to " + types.toString(types.unqualified(to), &symbols) +
                   " is ambiguous: more than one of its conversion operators converts to it equally well");
    }
    // (A class without a conversion to bool is no condition: never its address compared with null.)
    unsupported(at, "a conversion from " + types.toString(from, &symbols) + " to " + types.toString(to, &symbols));
  }
  // The result's name, taken when an instruction defines it: a conversion that emits nothing (the
  // same bits, a pointer to a pointer) takes no number. Which of two equivalent types a value
  // carries can differ from run to run (`const Chunk*` through forward<const Chunk*&> or through
  // ChunkSet's own argument), and a number taken for nothing renumbered the rest of the function
  // (Vector<ChunkSet<...>>::emplace_back, one run in four at -j 32).
  std::string r;
  auto result = [&]() -> const std::string& { if (r.empty()) r = newTemp(); return r; };
  // A pointer to a member function is the function (null when none), one to a data member the
  // member's offset, -1 when null (offset 0 is the first member's), as MSVC has them.
  // (The literal 0 is a null pointer constant too: `f(0)` for an `int Base::*` parameter.)
  if (tk == TyKind::MemberPointer && (fk == TyKind::Nullptr || (fk == TyKind::Int && v.text == "0")))
  {
    if (fk == TyKind::Int && !explicitCast)
      zeroIsNoPointer(at);
    return {to->inner && to->inner->kind == TyKind::Function ? (memberFunctionPointerAdjusts(to, at) ? "zeroinitializer" : "null") : "-1", to};
  }
  if (fk == TyKind::MemberPointer && tk == TyKind::Bool)
  {
    bool function = from->inner && from->inner->kind == TyKind::Function;
    std::string tested = function && memberFunctionPointerAdjusts(from, at) ? memberFunctionParts(v.text).first : v.text; // (null: its function is)
    append(fn, "  ", result(), " = icmp ne ", (function ? "ptr " + tested + ", null" : memberOffsetType() + " " + tested + ", -1"), "\n");
    return {r, to};
  }
  // Nothing else is a pointer to a member's value, nor that of a member of another type: `i64 at = &Holder::count;` was its offset,
  // `f32 Holder::* p = &Holder::count;` read the i32's bytes as a f32, `i32 Holder::* p = &Holder::limit;` dropped limit's const,
  // silently until 2026-12-23. (Two of functions: below.)
  if (const bool members = fk == TyKind::MemberPointer && tk == TyKind::MemberPointer;
      !explicitCast && (members ? from->inner != to->inner && from->inner && from->inner->kind != TyKind::Function : fk == TyKind::MemberPointer || tk == TyKind::MemberPointer) &&
      !(currentFile && currentFile->isImported))
    if (const std::string needed = global.castNeeded(from, to, false); !needed.empty())
      fail(at, needed);
  // A pointer to a member function of one class as one of another, a base's as a derived class's
  // (implicitly) or the other way (static_cast): the function stays, the adjustment of `this` grows
  // by the base's offset in the derived class, or shrinks by it (memberFunctionPointerAdjusts). One of
  // the single model (no adjustment) that would need one: a constant gets a thunk moving `this`, a
  // value read at run time must need none (else the program stops: C++ calls only on an object of
  // the derived class, which the value no longer knows). Null stays null.
  // (A value typed with a class template's own parameters, `LuaStruct<T>` or LuaPrototypeTemplate<...>
  // named by `&T::luaIndex` in LuaBinder<T>: the address was taken as the instance's, its bits are
  // the target's already, as the data members' below.)
  const Ty* fromClass = fk == TyKind::MemberPointer && from->inner && from->inner->kind == TyKind::Function && !from->args.empty() && isClass(from->args[0])
                          ? withCurrentArgs(from->args[0]) : nullptr;
  const Ty* toClass = tk == TyKind::MemberPointer && !to->args.empty() && isClass(to->args[0]) ? withCurrentArgs(to->args[0]) : nullptr;
  if (fromClass && tk == TyKind::MemberPointer && !explicitCast && to->inner && !types.isDependent(from) && !types.isDependent(to) && !(currentFile && currentFile->isImported))
  {
    if (to->inner->isNoexcept() && !from->inner->isNoexcept())
      fail(at, "a pointer to a member function (" + types.toString(from, &symbols) + ") does not convert to " + types.toString(to, &symbols) + " without a cast: noexcept goes, it does not come");
    if (to->inner->memberQualifiers() != from->inner->memberQualifiers())
      fail(at, "a pointer to a member function (" + types.toString(from, &symbols) + ") does not convert to " + types.toString(to, &symbols) + " without a cast: their const, volatile and & differ");
    // Nor to one of other parameters or another result, as a pointer to a function does not (impliedPointerConversion): the
    // call through it would pass the arguments its type gives to a function that takes others. Until 2026-12-13 it did,
    // silently: a lambda's parameter `void (Renderer::*)(const f64&)` given `&Renderer::draw` beside a draw(const i32&, i32)
    // declared first took that one, the walk having bound no function of the name to the parameter.
    const Ty* fromFunction = from->inner;
    const Ty* toFunction = to->inner;
    bool sameSignature = toFunction->kind != TyKind::Function ||
                         (fromFunction->inner == toFunction->inner && fromFunction->variadic == toFunction->variadic && fromFunction->args.size() == toFunction->args.size());
    for (uint32_t i = 0; sameSignature && toFunction->kind == TyKind::Function && i < fromFunction->args.size(); ++i)
      sameSignature = fromFunction->args[i] == toFunction->args[i];
    if (!sameSignature)
      fail(at, "a pointer to a member function (" + types.toString(from, &symbols) + ") does not convert to " + types.toString(to, &symbols) + " without a cast: their parameters or results differ");
  }
  if (fromClass && toClass && types.isDependent(fromClass) && !types.isDependent(toClass))
    return {v.text, to};
  if (fromClass && toClass && !types.isDependent(fromClass) && !types.isDependent(toClass) && classKey(fromClass) != classKey(toClass))
  {
    int64_t delta = 0;
    if (std::optional<uint64_t> down = baseOffsetIn(toClass, fromClass, at))
      delta = int64_t(*down); // a base's member as one of the derived class
    else if (std::optional<uint64_t> up = baseOffsetIn(fromClass, toClass, at))
    {
      if (!explicitCast && !(currentFile && currentFile->isImported))
        fail(at, "a pointer to a member of " + types.toString(fromClass, &symbols) + " does not convert to one of " + types.toString(toClass, &symbols) +
                     " without a cast: only a base's member pointer converts to a derived class's");
      delta = -int64_t(*up);
    }
    else if (!(currentFile && currentFile->isImported))
      unsupported(at, "a cast of a pointer to a member function of " + types.toString(fromClass, &symbols) + " to one of " + types.toString(toClass, &symbols) +
                          ", an unrelated class");
    bool fromAdjusts = memberFunctionPointerAdjusts(from, at), toAdjusts = memberFunctionPointerAdjusts(to, at);
    if (!fromAdjusts && !toAdjusts)
    {
      if (delta == 0)
        return {v.text, to};
      // (both of the single model with a base at an offset: memberFunctionPointerAdjusts disagrees
      // with the layout, which is a bug of the compiler's, not the program's)
      unsupported(at, "a pointer to a member function of " + types.toString(fromClass, &symbols) + " as one of " + types.toString(toClass, &symbols) +
                          ", whose base moves by " + std::to_string(delta) + " bytes where neither carries an adjustment");
    }
    auto [function, adjustment] = fromAdjusts ? memberFunctionParts(v.text) : std::pair<std::string, std::string>{v.text, "0"};
    bool constant = (function == "null" || (!function.empty() && function[0] == '@')) && adjustment.find_first_not_of("-0123456789") == std::string::npos;
    if (constant)
    {
      int64_t moved = function == "null" ? 0 : std::stoll(adjustment) + delta;
      if (toAdjusts)
        return {memberFunctionValue(function, std::to_string(moved)), to};
      if (moved == 0 || function == "null")
        return {function, to};
      // A constant of the single model that needs `this` moved: a thunk moving it.
      std::string name = function[1] == '"' ? function.substr(2, function.size() - 3) : function.substr(1);
      return {sharedThunk("@\"pmf.adjust." + std::to_string(moved) + "." + name + "\"", methodSignature(from->inner, at),
                          "inttoptr (i64 " + std::to_string(moved) + " to ptr)", function, -1), to};
    }
    std::string isNull = newTemp(), sum = newTemp(), kept = newTemp();
    append(fn, "  ", isNull, " = icmp eq ptr ", function, ", null\n");
    append(fn, "  ", sum, " = add i32 ", adjustment, ", ", decimal(delta), "\n");
    append(fn, "  ", kept, " = select i1 ", isNull, ", i32 0, i32 ", sum, "\n");
    if (toAdjusts)
      return {memberFunctionValue(function, kept), to};
    // To the single model at run time: only a value that needs no adjustment there is one.
    if (declaredNames.claim("@llvm.trap"))
      decls += "declare void @llvm.trap()\n";
    std::string bad = newTemp(), okL = newLabel("pmf.ok"), badL = newLabel("pmf.unrepresentable");
    append(fn, "  ", bad, " = icmp ne i32 ", kept, ", 0\n");
    append(fn, "  br i1 ", bad, ", label %", badL, ", label %", okL, "\n");
    startBlock(badL);
    fn += "  call void @llvm.trap()\n  unreachable\n";
    blockTerminated = true;
    startBlock(okL);
    return {function, to};
  }
  // `int (Both::*)() const = &Named::getId`: a pointer to a member of a base, as one of a class
  // derived from it. A data member's offset grows by the base's place; a member function gets a
  // thunk moving `this` to the base, for a function known here (a pointer read at run time
  // carries nothing to move by).
  if (fk == TyKind::MemberPointer && tk == TyKind::MemberPointer && !from->args.empty() && !to->args.empty() && isClass(from->args[0]) &&
      isClass(to->args[0]) && classKey(from->args[0]) != classKey(to->args[0]))
  {
    const Ty* base = withCurrentArgs(from->args[0]);
    const Ty* derived = withCurrentArgs(to->args[0]);
    std::vector<std::pair<std::string, uint32_t>> path;
    if (basePath(derived, base, path, at))
    {
      bool moved = false;
      for (auto& [structName, index] : path)
        moved = moved || index != 0;
      if (!moved)
        return {v.text, to};
      if (from->inner && from->inner->kind == TyKind::Function)
      {
        if (v.text.empty() || v.text[0] != '@')
          unsupported(at, "a pointer to a member function of " + types.toString(base, &symbols) + " read at run time, as one of " +
                              types.toString(derived, &symbols) + ", which has that base at an offset");
        std::string function = v.text[1] == '"' ? v.text.substr(2, v.text.size() - 3) : v.text.substr(1);
        return {sharedThunk("@\"pmf." + irString(derived) + "." + function + "\"", methodSignature(from->inner, at), pathAtNull(path), v.text, -1), to};
      }
      std::string offset = newTemp(), sum = newTemp(), isNull = newTemp();
      std::string it = memberOffsetType();
      fn += "  " + offset + " = ptrtoint ptr " + pathAtNull(path) + " to " + it + "\n";
      append(fn, "  ", sum, " = add ", it, " ", v.text, ", ", offset, "\n");
      append(fn, "  ", isNull, " = icmp eq ", it, " ", v.text, ", -1\n");
      append(fn, "  ", result(), " = select i1 ", isNull, ", ", it, " -1, ", it, " ", sum, "\n");
      return {r, to};
    }
    // The other way (a derived class's member as one of its base, or an unrelated class's) is no
    // implicit conversion (C++'s [conv.mem] 2); until 2026-11-05 it kept the bits. A cast to a base
    // at an offset would move the other way, which is not done yet.
    // (A class template's own pattern, `LuaStruct<T>` named by a member pointer its instance takes,
    // is that instance: no base in either direction, the bits are its own.)
    if (!(currentFile && currentFile->isImported) && !types.isDependent(base) && !types.isDependent(derived))
    {
      if (!explicitCast)
        fail(at, "a pointer to a member of " + types.toString(base, &symbols) + " does not convert to one of " + types.toString(derived, &symbols) +
                     " without a cast: only a base's member pointer converts to a derived class's");
      std::vector<std::pair<std::string, uint32_t>> back;
      bool related = basePath(base, derived, back, at);
      bool moved = false;
      for (auto& [structName, index] : back)
        moved = moved || index != 0;
      if (!related || moved)
        unsupported(at, "a cast of a pointer to a member of " + types.toString(base, &symbols) + " to one of " + types.toString(derived, &symbols) +
                            (related ? ", a base at an offset" : ", an unrelated class"));
    }
  }
  std::string fromT = llType(from, at), toT = llType(to, at);
  if (fromT == toT && !(fk == TyKind::Pointer && tk == TyKind::Pointer))
    return {v.text, to, v.isTemporary}; // the same bits: bool to `enum class E : bool`, uint8 to an int8 enum
  // (two class pointers are both `ptr`, yet Derived* -> Base* may move to the base subobject)
  if ((fk == TyKind::Int || fk == TyKind::Char) && (tk == TyKind::Int || tk == TyKind::Char))
  {
    uint8_t fb = bitsOf(from), tb = bitsOf(to);
    if (fb == tb)
      return {v.text, to};
    // A literal is written converted: `size + 1` was `sext i32 1 to i64` and the add (140,909 of the game's
    // 10.7 million instructions converted an integer literal, 2026-11-23; spec
    // language/integer_literal_converted_where_it_is_used).
    if (std::optional<std::string> literal = convertedIntegerLiteral(v.text, fb, tb, unsignedOf(from)))
      return {*literal, to};
    append(fn, "  ", result(), " = ", (fb > tb ? "trunc" : unsignedOf(from) ? "zext" : "sext"), " ", fromT, " ", v.text, " to ", toT, "\n");
    return {r, to};
  }
  if (fk == TyKind::Bool && (tk == TyKind::Int || tk == TyKind::Char))
  {
    append(fn, "  ", result(), " = zext i1 ", v.text, " to ", toT, "\n");
    return {r, to};
  }
  if ((fk == TyKind::Int || fk == TyKind::Char) && tk == TyKind::Bool)
  {
    append(fn, "  ", result(), " = icmp ne ", fromT, " ", v.text, ", 0\n");
    return {r, to};
  }
  if ((fk == TyKind::Pointer || fk == TyKind::Nullptr || fk == TyKind::Function || fk == TyKind::Array) && tk == TyKind::Bool)
  {
    if (fk == TyKind::Nullptr && !explicitCast && context != ConversionContext::Direct) // ([conv.bool]: only `bool(nullptr)`, a direct initialisation)
      fail(at, "nullptr does not convert to bool without a cast");
    append(fn, "  ", result(), " = icmp ne ptr ", v.text, ", null\n");
    return {r, to};
  }
  if (fk == TyKind::Float && tk == TyKind::Bool && to->kind == TyKind::Enum)
  {
    // `(B)0.5` of `enum class B : bool`: [expr.static.cast] 10 converts a floating value to the underlying type by
    // [conv.fpint], which truncates (B(0), as clang's fptoui to i1 gives), not by a bool's own conversion ([conv.bool]:
    // nonzero is true, until 2026-11-16). A value that truncates to neither 0 nor 1 is undefined.
    if (checksUndefined(at))
      checkFloatToInteger(v.text, from, to, at);
    append(fn, "  ", result(), " = fptoui ", fromT, " ", v.text, " to i1\n");
    return {r, to};
  }
  if (fk == TyKind::Float && tk == TyKind::Bool)
  {
    append(fn, "  ", result(), " = fcmp une ", fromT, " ", v.text, ", 0.0\n");
    return {r, to};
  }
  if (fk == TyKind::Float && (tk == TyKind::Int || tk == TyKind::Char))
  {
    if (checksUndefined(at))
      checkFloatToInteger(v.text, from, to, at);
    append(fn, "  ", result(), " = ", (unsignedOf(to) ? "fptoui" : "fptosi"), " ", fromT, " ", v.text, " to ", toT, "\n");
    return {r, to};
  }
  if ((fk == TyKind::Int || fk == TyKind::Char || fk == TyKind::Bool) && tk == TyKind::Float)
  {
    bool u = fk == TyKind::Bool || unsignedOf(from);
    append(fn, "  ", result(), " = ", (u ? "uitofp" : "sitofp"), " ", fromT, " ", v.text, " to ", toT, "\n");
    return {r, to};
  }
  if (fk == TyKind::Float && tk == TyKind::Float)
  {
    append(fn, "  ", result(), " = ", (from->bits > to->bits ? "fptrunc" : "fpext"), " ", fromT, " ", v.text, " to ", toT, "\n");
    return {r, to};
  }
  if (tk == TyKind::Pointer && (fk == TyKind::Pointer || fk == TyKind::Nullptr || fk == TyKind::Function || fk == TyKind::Array))
  {
    // To a base, a closure base too. (One that would drop a const or a volatile is refused below: until 2026-12-23 a `const D*`
    // became a `B*` of its base without a word, through which the const object was then changed.)
    if (fk == TyKind::Pointer && isClass(from->inner) && isAggregate(to->inner) && classKey(from->inner) != classKey(to->inner) &&
        (explicitCast || keepsQualifiers(from->inner, to->inner)))
    {
      std::string addr;
      if (baseAddress(from->inner, to->inner, v.text, addr, at))
        return {keepNull(v.text, addr), to};
    }
    if (!explicitCast && !impliedPointerConversion(from, to, at))
      fail(at, "a pointer (" + types.toString(from, &symbols) + ") does not convert to " + types.toString(to, &symbols) + " without a cast");
    return {fk == TyKind::Nullptr ? "null" : v.text, to};
  }
  if (tk == TyKind::Nullptr && fk == TyKind::Int && v.text == "0") // (a constructor's std::nullptr_t given `(0)`, [conv.ptr] 1)
  {
    if (!explicitCast)
      zeroIsNoPointer(at);
    return {"null", to};
  }
  if (tk == TyKind::Pointer && (fk == TyKind::Int || fk == TyKind::Char))
  {
    // Without a cast only the literal 0 is a pointer, the null one (C++ [conv.ptr]/1); a constant
    // 0 makes the same null pointer. `int* p = n;` is an error, as `int y = &x;` is below.
    // Imported C converts any integer, as its compilers accept with a warning.
    if (!explicitCast && v.text != "0" && !(currentFile && currentFile->isImported))
      fail(at, "an integer (" + types.toString(from, &symbols) + ") does not convert to " + types.toString(to, &symbols) + " without a cast");
    if (!explicitCast && v.text == "0")
      zeroIsNoPointer(at);
    // A signed integer narrower than a pointer is widened as a signed value first, as through
    // intptr_t: `(HANDLE)-1` is all ones (INVALID_HANDLE_VALUE); inttoptr alone zero-extends.
    std::string value = v.text, valueT = fromT;
    if (!unsignedOf(from) && bitsOf(from) < 64)
    {
      value = newTemp();
      append(fn, "  ", value, " = sext ", fromT, " ", v.text, " to i64\n");
      valueT = "i64";
    }
    append(fn, "  ", result(), " = inttoptr ", valueT, " ", value, " to ptr\n");
    return {r, to};
  }
  if (tk == TyKind::Pointer && fk == TyKind::Bool)
  {
    // A cast makes a bool the pointer of its integer, false the null pointer and true the address 1 ([expr.reinterpret.cast]
    // 5: bool is an integral type), as clang's zext and inttoptr: SDL3's SDL_gamepad.c keeps `(const void *)true` in a hash
    // table as a set's value. No conversion otherwise ([conv.ptr] 1: false is no null pointer constant); until 2026-12-01
    // "codegen does not support a conversion from bool to const void* yet". Imported C converts it, as an integer.
    if (!explicitCast && !(currentFile && currentFile->isImported))
      fail(at, "a bool does not convert to " + types.toString(to, &symbols) + " without a cast");
    std::string wide = newTemp();
    append(fn, "  ", wide, " = zext i1 ", v.text, " to i64\n");
    append(fn, "  ", result(), " = inttoptr i64 ", wide, " to ptr\n");
    return {r, to};
  }
  if ((fk == TyKind::Pointer || fk == TyKind::Nullptr) && tk == TyKind::Int)
  {
    // Only a cast turns a pointer into an integer (`(uintptr_t)p`, reinterpret_cast); `int y =
    // &x;` is an error in C++, and was a silently truncated address here. nullptr converts as
    // (void*)0 does ([expr.reinterpret.cast]/4): stb_image's `(size_t)(cond ? NULL : NULL)`.
    if (!explicitCast)
      fail(at, "a pointer (" + types.toString(from, &symbols) + ") does not convert to " + types.toString(to, &symbols) + " without a cast");
    append(fn, "  ", result(), " = ptrtoint ptr ", (fk == TyKind::Nullptr ? std::string("null") : v.text), " to ", toT, "\n");
    return {r, to};
  }
  // An SSE vector converts to a vector of its size, by its bits (clang's lax vector conversion, and its cast), to none of
  // another size, and to or from no scalar, implicitly or by a cast, as clang has it ("cannot initialize a variable of type
  // 'float' with an lvalue of type '__m128'", "C-style cast from '__m128' to 'float' is not allowed"): a scalar given to every
  // lane is an operator's (vectorArithmetic) or a conditional's, and MMX's __m64 and a 64-bit integer convert by their bits
  // (oneLaneVectorScalar). Until 2026-11-30 a vector converted to its lowest lane and a scalar to every lane, implicitly
  // too, so `c ? 2.0f : v` (typed float) gave v's lowest lane in every lane (interop/sse_vector_and_a_scalar_converted_is_error).
  if (fk == TyKind::Vector && tk == TyKind::Vector)
  {
    if (sizeOf(from, at) != sizeOf(to, at))
      fail(at, "a vector (" + types.toString(from, &symbols) + ") does not convert to " + types.toString(to, &symbols) +
                   ", a vector of another size, nor by a cast (clang refuses both): an intrinsic widens or narrows it (_mm256_castps128_ps256, "
                   "_mm256_castps256_ps128 ...)");
    append(fn, "  ", result(), " = bitcast ", fromT, " ", v.text, " to ", toT, "\n");
    return {r, to};
  }
  if (fk == TyKind::Vector && from->count == 1)
  {
    oneLaneVectorScalar(to, from, at); // MMX's __m64 as a 64-bit integer: its one lane
    append(fn, "  ", result(), " = extractelement ", fromT, " ", v.text, ", i32 0\n");
    return {r, to};
  }
  if (tk == TyKind::Vector && to->count == 1)
  {
    oneLaneVectorScalar(from, to, at); // MMX's __m64 of a 64-bit integer, its bits
    append(fn, "  ", result(), " = bitcast ", fromT, " ", v.text, " to ", toT, "\n");
    return {r, to};
  }
  auto number = [](TyKind k) { return k == TyKind::Float || k == TyKind::Int || k == TyKind::Char; };
  if (fk == TyKind::Vector)
    fail(at, "a vector (" + types.toString(from, &symbols) + ") does not convert to " + types.toString(to, &symbols) + ", nor by a cast (clang refuses both)" +
                 (tk == TyKind::Bool ? ": an intrinsic tests its lanes (_mm_movemask_ps, _mm_testz_si128 ...)"
                  : number(tk)       ? ": an intrinsic gives its lowest lane (_mm_cvtss_f32, _mm_cvtsd_f64, _mm_cvtsi128_si32 ...)"
                                     : ""));
  if (tk == TyKind::Vector)
    fail(at, "a value of type " + types.toString(from, &symbols) + " does not convert to a vector (" + types.toString(to, &symbols) + "), nor by a cast (clang refuses both)" +
                 (number(fk) || fk == TyKind::Bool ? ": _mm_set1_ps and the like give every lane a value, a brace list (`" + types.toString(to, &symbols) + "{x}`) the lowest lane"
                                                   : ""));
  unsupported(at, "a conversion from " + types.toString(from, &symbols) + " to " + types.toString(to, &symbols));
}

auto codegen::Emitter::explicitConvert(Value v, const Ty* to, Node* at) -> Value
{
  const Ty* target = types.stripRef(to);
  const Ty* from = v.ty;
  // (a lambda's closure type is a class too, the base of a class derived from it: `static_cast<Holder<F>*>(f)`)
  bool pointers = from && target && from->kind == TyKind::Pointer && target->kind == TyKind::Pointer && isAggregate(from->inner) && isAggregate(target->inner);
  bool objects = isAggregate(from) && isAggregate(target);
  if (pointers || objects)
  {
    const Ty* fromCls = pointers ? from->inner : from;
    const Ty* toCls = pointers ? target->inner : target;
    std::vector<std::pair<std::string, uint32_t>> path;
    if (classKey(fromCls) != classKey(toCls) && basePath(toCls, fromCls, path, at))
    {
      std::string addr = derivedAddress(path, v.text);
      return {pointers ? keepNull(v.text, addr) : addr, pointers ? target : types.unqualified(toCls), false}; // `static_cast<VerticalFlow&>(layout)`
    }
  }
  return convert(v, to, at, true);
}

auto codegen::Emitter::listedScalar(const Ty* t, Expr* value, Node* at) -> Value
{
  Value v = rvalue(value);
  const bool cast = valueMakesEnum(t, value) || isClass(v.ty) || explicitType(t) || explicitType(v.ty);
  return convert(v, t, at, cast, ConversionContext::Direct);
}

auto codegen::Emitter::referenceCast(const Ty* to, Expr* operand, Node* at) -> ReferenceCast
{
  if (!to || !to->isReference() || !operand || !operand->ty)
    return ReferenceCast::Same;
  const Ty* target = types.stripRef(to);
  const Ty* t = withCurrentArgs(types.unqualified(target));
  const Ty* given = argumentType(operand, withCurrentArgs(operand->ty), types);
  const Ty* u = types.unqualified(types.stripRef(given)); // (a text's array, not the pointer that it is typed as)
  if (!t || !u || t == u || !t->isKnown() || !u->isKnown() || types.isDependent(t) || types.isDependent(u) || t->kind == TyKind::Function)
    return ReferenceCast::Same;
  // `u32& r(f)` binds no value converted from f: a static_cast to a reference to a non-const T is x's own object or a part
  // of it ([expr.static.cast] 2 and 4, [dcl.init.ref] 5), where one to const T or an rvalue reference binds a temporary.
  bool bindsNoTemporary = to->kind == TyKind::LRef && !target->isConst;
  if (isClass(u) || (isLambda(u) && isAggregate(t))) // (a closure and a class derived from it: `(Holder<F>&)f`)
  {
    if (isAggregate(t))
    {
      if (classKey(t) == classKey(u))
        return ReferenceCast::Same;
      std::vector<std::pair<std::string, uint32_t>> path;
      if (basePath(u, t, path, at) || basePath(t, u, path, at))
        return ReferenceCast::Converts; // a base's part, or the derived object around a base's: the address moves
    }
    // `operator TrainStop&()` (a reference to non-const T must be one of it, [dcl.init.ref] 5.1.2), `operator u32()`
    const GlobalScope::ObjectFrom from = referenceFromOf(to, given, true, at);
    return from.by == GlobalScope::ObjectFrom::By::Nothing ? ReferenceCast::Reinterprets : ReferenceCast::Converts;
  }
  if (isClass(t)) // (`(const Name&)5`: the temporary that a converting constructor of T makes of x, castToReference)
    return castConstructs(to, operand, at)                                                   ? ReferenceCast::Converts
           : bindsNoTemporary || u->kind == TyKind::Array || given->isReference() ? ReferenceCast::Reinterprets
                                                                                  : ReferenceCast::Same;
  // `(const i32*&)p` of an `i32*`: p itself; `(const i32* const&)array`, `(const bool&)twice`: a temporary, which holds what the array or
  // the function converts to; `(u32&)bytes`, `(const Color&)number`: the operand's own bytes, no value of which converts to the type
  if (types.similar(t, u))
    return ReferenceCast::Same;
  return global.castNamesBytes(to, given) ? ReferenceCast::Reinterprets : ReferenceCast::Converts;
}

auto codegen::Emitter::keepNull(const std::string& original, const std::string& adjusted) -> std::string
{
  if (adjusted == original)
    return adjusted;
  std::string isNull = newTemp(), r = newTemp();
  append(fn, "  ", isNull, " = icmp eq ptr ", original, ", null\n");
  append(fn, "  ", r, " = select i1 ", isNull, ", ptr null, ptr ", adjusted, "\n");
  return r;
}

auto codegen::Emitter::keepsQualifiers(const Ty* source, const Ty* target) -> bool
{
  // (an array's own are its elements')
  while (source->kind == TyKind::Array && source->inner)
    source = source->inner;
  while (target->kind == TyKind::Array && target->inner)
    target = target->inner;
  return (target->isConst || !source->isConst) && (target->isVolatile || !source->isVolatile);
}

auto codegen::Emitter::impliedPointerConversion(const Ty* from, const Ty* to, Node* at) -> bool
{
  if (from->kind == TyKind::Nullptr)
    return true;
  const Ty* target = to->inner;
  const Ty* source = from->kind == TyKind::Function ? from : from->inner;
  if (!target || !source || types.isDependent(target) || types.isDependent(source) || !target->isKnown() || !source->isKnown())
    return true; // (nothing known to judge by)
  if (from->kind == TyKind::Function)
    return types.unqualified(target) == types.withNoexcept(source, target->isNoexcept() && source->isNoexcept());
  const bool qualified = keepsQualifiers(source, target);
  const Ty* t = types.unqualified(target);
  const Ty* f = types.unqualified(source);
  if (t == f || (f->isNoexcept() && t == types.withNoexcept(f, false))) // ([conv.fctptr]: never the other way)
    return qualified;
  if (from->kind == TyKind::Pointer && qualificationConverts(from, to))
    return true; // `DisplayPanel* const*` as a `const DisplayPanel* const*`
  bool imported = currentFile && currentFile->isImported;
  if (t->kind == TyKind::Void && f->kind != TyKind::Function)
    return qualified || imported;
  if (imported && f->kind == TyKind::Void)
    return true;
  std::vector<std::pair<std::string, uint32_t>> path;
  return isClass(t) && isClass(f) && qualified && basePath(f, t, path, at);
}

auto codegen::Emitter::qualificationConverts(const Ty* from, const Ty* to) -> bool
{
  // (TypeTable's rule, the checker's too, which takes arrays' elements: `int (*)[2]` as a `const int (*)[2]`)
  if (types.qualificationConverts(types.unqualified(from), types.unqualified(to)))
    return true;
  bool constAbove = true;
  for (const Ty *a = from->inner, *b = to->inner; a && b;)
  {
    if ((a->isConst && !b->isConst) || (a->isVolatile && !b->isVolatile))
      return false;
    if ((a->isConst != b->isConst || a->isVolatile != b->isVolatile) && !constAbove)
      return false;
    const Ty* ua = types.unqualified(a);
    const Ty* ub = types.unqualified(b);
    if (ua == ub)
      return true;
    if (ua->kind != TyKind::Pointer || ub->kind != TyKind::Pointer)
      return false;
    constAbove = constAbove && b->isConst;
    a = ua->inner;
    b = ub->inner;
  }
  return false;
}

auto codegen::Emitter::basePath(const Ty* derived, const Ty* base, std::vector<std::pair<std::string, uint32_t>>& path, Node* at) -> bool
{
  // A class only declared (no definition in the program) has no bases and is no class's base
  // (a base must be defined): no path, and no layout asked for (a cast between pointers to it
  // reinterprets the pointer, as a C-style cast does).
  if (declaredOnly(derived) || declaredOnly(base))
    return classKey(derived) == classKey(base);
  if (canonicalClass(derived, at) == canonicalClass(base, at))
    return true;
  StructInfo& info = structFor(derived, at);
  std::string name = info.name;
  std::vector<std::pair<Decl*, uint32_t>> bases = info.bases;
  std::vector<const Ty*> fieldTypes = info.fieldTypes;
  std::vector<std::pair<std::string, uint32_t>> found;
  bool any = false;
  for (auto& [baseDef, index] : bases)
  {
    std::vector<std::pair<std::string, uint32_t>> sub{{name, index}};
    if (!basePath(fieldTypes[index], base, sub, at))
      continue;
    if (any)
      fail(at, "the conversion of " + types.toString(derived, &symbols) + " to its base " + types.toString(base, &symbols) +
                   " is ambiguous: it has that base more than once");
    any = true;
    found = std::move(sub);
  }
  path.insert(path.end(), found.begin(), found.end());
  return any;
}

auto codegen::Emitter::derivedAddress(const std::vector<std::pair<std::string, uint32_t>>& path, const std::string& baseAddr) -> std::string
{
  if (path.empty())
    return baseAddr;
  // Back by the base's offset in bytes, which names no struct type where the layouts on the path have their offsets
  // (StructInfo::fieldOffsets, as gep).
  uint64_t back = 0;
  bool known = true;
  for (auto& [name, index] : path)
  {
    auto layout = layoutByName.find(name);
    known = known && layout != layoutByName.end() && index < layout->second->fieldOffsets.size();
    if (known)
      back += layout->second->fieldOffsets[index];
  }
  if (known)
  {
    std::string r = newTemp();
    append(fn, "  ", r, " = getelementptr i8, ptr ", baseAddr, ", i64 ", (back ? "-" + std::to_string(back) : std::string("0")), "\n");
    return r;
  }
  std::string offset = "ptr null";
  for (auto& [name, index] : path)
    offset = "ptr getelementptr (" + name + ", " + offset + ", i32 0, i32 " + std::to_string(index) + ")";
  std::string off = newTemp(), neg = newTemp(), r = newTemp();
  append(fn, "  ", off, " = ptrtoint ", offset, " to i64\n");
  append(fn, "  ", neg, " = sub i64 0, ", off, "\n");
  append(fn, "  ", r, " = getelementptr i8, ptr ", baseAddr, ", i64 ", neg, "\n");
  return r;
}

auto codegen::Emitter::conditionalObject(Expr* x, const Ty* t, Node* at) -> const Ty*
{
  if (!x || !x->ty)
    return nullptr;
  const Ty* xt = withCurrentArgs(types.unqualified(types.stripRef(x->ty)));
  const Ty* want = withCurrentArgs(types.unqualified(t));
  if (!xt || !want || types.isDependent(xt))
    return nullptr;
  if (conditionalConverts(x, t, at))
    return xt;
  if (!(isLvalueExpression(x) || x->ty->isReference() || isXvalueMember(x)))
    return nullptr;
  std::vector<std::pair<std::string, uint32_t>> path;
  if (isClass(xt) && isClass(want))
    return basePath(xt, want, path, at) ? xt : nullptr;
  return xt == want ? xt : nullptr;
}

auto codegen::Emitter::conditionalConverts(Expr* x, const Ty* t, Node* at) -> bool
{
  const Ty* xt = x && x->ty ? withCurrentArgs(types.unqualified(types.stripRef(x->ty))) : nullptr;
  const Ty* want = withCurrentArgs(types.unqualified(types.stripRef(t)));
  if (!xt || !want || !isClass(xt) || types.isDependent(xt) || !want->isKnown() || types.isDependent(want))
    return false;
  std::vector<std::pair<std::string, uint32_t>> path;
  return !isClass(want) || (!sameClass(xt, want, at) && !basePath(xt, want, path, at));
}

auto codegen::Emitter::conditionalAddress(Expr* x, const Ty* xt, const Ty* t, Node* at) -> std::string
{
  if (conditionalConverts(x, t, at))
  {
    if (std::optional<std::string> bound = boundByConversion(t, x, false, at))
      return *bound;
    unsupported(at, "a conditional's operand of " + types.toString(xt, &symbols) + ", whose conversion gives no " + types.toString(t, &symbols));
  }
  t = types.stripRef(t);
  std::string addr = lvalue(x);
  std::string part = addr;
  if (isClass(xt) && !sameClass(xt, t, at) && !baseAddress(xt, t, addr, part, at))
    unsupported(at, "a conditional operand of a class derived from the result's, without the base");
  return part;
}

auto codegen::Emitter::conditionalPlace(ConditionalExpr* c) -> std::optional<std::string>
{
  if (!c->then || !c->else_ || !c->ty || !(c->ty->isReference() || isLvalueExpression(c)))
    return std::nullopt; // (a value, `first ? std::move(a) : b`)
  const Ty* t = types.stripRef(c->ty);
  const Ty* thenObject = conditionalObject(c->then, t, c);
  const Ty* elseObject = thenObject ? conditionalObject(c->else_, t, c) : nullptr;
  if (!elseObject)
    return std::nullopt;
  Value cond = convert(rvalue(c->cond), types.boolType(), c, false, ConversionContext::Direct);
  coverCondition(c->cond, cond.text);
  std::string tL = newLabel("cond.then"), eL = newLabel("cond.else"), jL = newLabel("cond.end");
  append(fn, "  br i1 ", cond.text, ", label %", tL, ", label %", eL, "\n");
  // (Until 2026-12-22 an operand's temporaries died with it here, as the place of `(first ? make().text : other().text).size`
  // was asked for: they live to the end of the full-expression.)
  size_t temps = statementTemps.size();
  startBlock(tL);
  std::string a = conditionalAddress(c->then, thenObject, c->ty, c);
  keepOperandTemps(temps);
  std::string aEnd = currentBlock;
  emitBranch(jL);
  startBlock(eL);
  std::string b = conditionalAddress(c->else_, elseObject, c->ty, c);
  keepOperandTemps(temps);
  std::string bEnd = currentBlock;
  emitBranch(jL);
  startBlock(jL);
  std::string r = newTemp();
  append(fn, "  ", r, " = phi ptr [ ", a, ", %", aEnd, " ], [ ", b, ", %", bEnd, " ]\n");
  return r;
}

auto codegen::Emitter::baseAddress(const Ty* derived, const Ty* base, const std::string& addr, std::string& out, Node* at) -> bool
{
  std::vector<std::pair<std::string, uint32_t>> path;
  if (!basePath(derived, base, path, at))
    return false;
  out = addr;
  for (auto& [name, index] : path)
    out = gep(name, out, index);
  return true;
}

auto codegen::Emitter::promoted(const Ty* t) -> const Ty*
{
  t = types.unqualified(types.stripRef(t));
  if (t->kind == TyKind::Enum)
    t = enumUnderlying(t); // (then promoted as it: an `enum : uint8_t` is an int, `U200 << 1` 400)
  return types.promoted(t); // (char32_t to unsigned int)
}

auto codegen::Emitter::commonArithmetic(const Ty* a, const Ty* b) -> const Ty*
{
  return types.usualArithmetic(promoted(a), promoted(b));
}

// `a` of `a ?: b` and `a?->b`, evaluated here, once, for the conditional that holds it: an lvalue of a
// scalar type stays one (`(a ?: b) = 3`), any other value is kept. A class's value is its address.
auto codegen::Emitter::holdValue(ParenExpr* p) -> Value
{
  HeldValue held;
  const Ty* t = p->inner->ty ? types.unqualified(types.stripRef(p->inner->ty)) : nullptr;
  bool scalar = t && (t->kind == TyKind::Bool || t->kind == TyKind::Char || t->kind == TyKind::Int || t->kind == TyKind::Float ||
                      t->kind == TyKind::Enum || t->kind == TyKind::Pointer);
  if (scalar && isLvalueExpression(p->inner) && !bindsBitField(p->inner))
  {
    held.address = lvalue(p->inner);
    held.value = load(held.address, t, p);
  }
  else
  {
    held.value = rvalue(p->inner);
    held.value.isTemporary = false; // (the statement's, once, whatever the branches do with it)
  }
  heldValues[p] = held;
  return held.value;
}

auto codegen::Emitter::heldAddress(ParenExpr* p, Node* at) -> std::string
{
  const HeldValue& held = heldValues.at(p);
  if (!held.address.empty())
    return held.address;
  if (isClass(types.stripRef(held.value.ty)))
    return held.value.text;
  std::string slot = newObjectSlot(held.value.ty, at);
  store(held.value, slot, held.value.ty, at);
  return slot;
}

auto codegen::Emitter::load(const std::string& addr, const Ty* ty, Node* at) -> Value
{
  ty = types.stripRef(ty);
  if (ty->kind == TyKind::Array)
  {
    std::string r = newTemp();
    append(fn, "  ", r, " = getelementptr inbounds ", llType(ty, at), ", ptr ", addr, ", i64 0, i64 0\n");
    noteElementAlignment(addr, r, ty->inner, at);
    return {r, types.pointer(ty->inner)};
  }
  if (ty->kind == TyKind::Function)
    return {addr, types.pointer(ty)}; // a function (through a reference, `F&& f`): its address, nothing to load
  if (types.unqualified(ty)->kind == TyKind::Void)
    return {"", types.voidType()}; // a void parameter's (design.md 8.5, void as a value): nothing to load
  if (isAggregate(ty))
    return {addr, types.unqualified(ty)};
  std::string r = newTemp();
  fn += "  " + r + " = load " + (ty->isVolatile ? "volatile " : "") + llType(ty, at) + ", ptr " + addr + alignedAccess(addr, ty, at) + "\n"; // (kept, in its place, by any optimizer: [intro.abstract] 6)
  return {r, types.unqualified(ty)};
}

auto codegen::Emitter::store(Value v, const std::string& addr, const Ty* ty, Node* at) -> void
{
  ty = types.stripRef(ty);
  if (isClass(ty))
    unsupported(at, "storing a class value directly");
  if (ty->kind == TyKind::Array)
  {
    // A scalar stored into an array: zero-init the array, then store the scalar
    // converted to the element type in element 0 (C's `T a[N] = {value}` semantics). Of
    // anything else (an array's decayed address: a copy of an array nothing here makes) an
    // error, never an array left zero.
    auto isNumeric = [](TyKind k) { return k == TyKind::Int || k == TyKind::Bool || k == TyKind::Char || k == TyKind::Float; };
    if (!v.ty || !isNumeric(v.ty->kind))
      unsupported(at, "storing " + (v.ty ? types.toString(v.ty, &symbols) : std::string("a value of unknown type")) + " into an array of " + types.toString(ty, &symbols));
    storeZero(ty, addr, at);
    if (v.ty && ty->inner && isNumeric(v.ty->kind) && isNumeric(ty->inner->kind))
    {
      Value elem = convert(v, ty->inner, at);
      std::string elemAddr = newTemp();
      append(fn, "  ", elemAddr, " = getelementptr inbounds ", llType(ty, at), ", ptr ", addr, ", i64 0, i64 0\n");
      noteElementAlignment(addr, elemAddr, ty->inner, at);
      fn += "  store " + llType(ty->inner, at) + " " + elem.text + ", ptr " + elemAddr + alignedAccess(elemAddr, ty->inner, at) + "\n";
    }
    return;
  }
  Value c = convert(v, ty, at);
  fn += std::string("  store ") + (ty->isVolatile ? "volatile " : "") + llType(ty, at) + " " + c.text + ", ptr " + addr + alignedAccess(addr, ty, at) + "\n";
}

auto codegen::Emitter::thisPointer(Node* at) -> std::string
{
  if (auto self = locals.find(nullptr); self != locals.end() && self->second.addr == "<no object>" && initializerAloneAt)
  {
    // `m.initializer` of a member whose default member initializer names this: there is no object to read it in.
    auto* v = static_cast<VariableDecl*>(initializerAloneOf);
    std::string name = sym(v->name.last().symbol);
    fail(initializerAloneAt, "m.initializer is " + (currentClassTy ? types.toString(types.unqualified(currentClassTy), &symbols) + "::" : std::string()) + name +
                                 "'s default member initializer alone, with no object, and it names this");
  }
  auto it = locals.find(nullptr);
  if (it == locals.end())
    unsupported(at, "a member used outside a method");
  if (!it->second.inlineValue.empty())
    return it->second.inlineValue; // (the function's own parameter, a lambda's read once, or an inlined call's object, inlineCall)
  if (Local& self = it->second; !self.pendingThis.empty())
  {
    // A default member initializer's object (withMemberInitializer): its slot is made here, where the
    // initializer names this, and filled before each read (a first use may be in a branch that a later
    // one is not behind).
    if (self.addr.empty())
    {
      if (self.pendingInlining)
        self.addr = inlineSlot(std::to_string(self.pendingInlining) + ".member", "ptr"); // in a constructor inlined here: one slot for its members' initializers
      else
      {
        self.addr = "%v" + std::to_string(temp++);
        append(allocas, "  ", self.addr, " = alloca ptr\n");
      }
    }
    append(fn, "  store ptr ", self.pendingThis, ", ptr ", self.addr, "\n");
  }
  std::string r = newTemp();
  append(fn, "  ", r, " = load ptr, ptr ", it->second.addr, "\n");
  return r;
}

auto codegen::Emitter::referenceByValue(Local& local, const std::string& value) -> void
{
  if (!local.isRef)
    return;
  local.inlineValue = value;
  local.inlineType = "ptr";
}

auto codegen::Emitter::inlineParameterAddress(const Local& local) -> std::string
{
  if (local.isRef)
    return local.inlineValue;
  if (local.inlineKey.empty())
    return localAddress(local); // (a parameter of the function's own code that it only reads: its slot holds its value)
  std::string slot = inlineSlot(local.inlineKey, local.inlineType);
  append(fn, "  store ", local.inlineType, " ", local.inlineValue, ", ptr ", slot, "\n");
  return slot;
}

auto codegen::Emitter::operatorName(P op) -> std::string
{
  return op == P::LBracket ? "operator[]" : op == P::LParen ? "operator()" : "operator" + std::string(punctuatorSpelling(op));
}

auto codegen::Emitter::resultAddress(const Value& v, Node* at) -> std::string
{
  if (isClass(v.ty) || isLambda(v.ty) || (v.ty && v.ty->isReference()))
    return v.text;
  std::string slot = newObjectSlot(v.ty, at);
  append(fn, "  store ", llType(v.ty, at), " ", v.text, ", ptr ", slot, "\n");
  return slot;
}

auto codegen::Emitter::isConstValue(VariableDecl* v) -> bool
{
  if (v->flags & DF_Constexpr)
    return true; // (a concept too: a constexpr bool without a written type)
  const Ty* t = declType(v);
  return t && !t->isReference() && t->isConst;
}

auto codegen::Emitter::variableTemplateConstant(Expr* e, const Ty* t) -> std::optional<Value>
{
  // A variable template's value for these arguments, a constant (`pi_v<double>` a floating one), of
  // the type the use has; while that is still the template's (`T`), of the type the evaluator gave
  // the value, the declared one for these arguments.
  auto usable = [this](const Ty* x) { return x && x->isKnown() && !types.isDependent(x) ? types.unqualified(types.stripRef(x)) : nullptr; };
  return scalarConstantOf(foldConst(e), usable(e->ty) ? usable(e->ty) : usable(t), e);
}

auto codegen::Emitter::scalarConstantOf(std::optional<ConstValue> value, const Ty* vt, Node* at) -> std::optional<Value>
{
  auto usable = [this](const Ty* x) { return x && x->isKnown() && !types.isDependent(x) ? types.unqualified(types.stripRef(x)) : nullptr; };
  std::optional<ConstValue> c = foldAs(std::move(value), vt);
  // The address of a function or an object (`template<typename T> constexpr i32 (*sizeFor)() = &sizeOf<T>;`), which until
  // 2026-12-22 was "a variable template whose value is not a constant".
  if (c && (c->isAddress() || c->isPointer()))
  {
    const Ty* pt = vt ? types.unqualified(vt) : usable(c->type);
    std::optional<std::string> text = pt && pt->kind == TyKind::Pointer ? constantText(*c, pt, at) : std::nullopt;
    return text ? std::optional<Value>(Value{*text, pt}) : std::nullopt;
  }
  if (!c || !c->isScalar())
    return std::nullopt;
  const Ty* ct = vt ? vt : usable(c->type);
  // `template<typename T> constexpr T* none = nullptr;`: a null pointer. Until 2026-12-22 the number 0, which clang refuses
  // for a pointer, and which is the first member for a pointer to a data member, silently.
  if (ct && !c->isFloat() && c->i == 0 && (ct->kind == TyKind::Pointer || ct->kind == TyKind::MemberPointer))
    return scalarZero(ct, at);
  if (c->isFloat() || (ct && ct->kind == TyKind::Float))
  {
    const Ty* ft = ct && ct->kind == TyKind::Float ? ct : types.floatType(64);
    return Value{floatConstant(c->isFloat() ? c->f : double(c->i), ft->bits), ft};
  }
  return Value{ct && ct->kind == TyKind::Bool ? (c->i ? "true" : "false") : std::to_string(c->i), ct ? ct : types.intType()};
}

auto codegen::Emitter::variableInstance(NameExpr* n, VariableDecl* v, Node* at) -> VariableInstance
{
  const Ty* holder = staticMemberClass(v, n, at, nullptr);
  return variableInstance(v, variableTemplateArgs(n, v, holder, at), holder);
}

auto codegen::Emitter::variableInstance(VariableDecl* v, TemplateArgs own, const Ty* holder) -> VariableInstance
{
  VariableInstance of;
  of.own = std::move(own);
  of.holder = holder;
  of.source = global.variableTemplateFor(v, of.own, of.holder, of.args);
  if (!of.source)
  {
    of.source = v;
    of.args = of.own;
  }
  ArgsScope scope(*this, &of.args);
  const Ty* declared = declType(of.source);
  of.isConst = isConstValue(of.source) && !(declared && declared->isReference());
  return of;
}

auto codegen::Emitter::variableTemplateObject(NameExpr* n, VariableDecl* v, Node* at) -> std::string
{
  return variableInstanceObject(v, variableInstance(n, v, at), withCurrentArgs(types.unqualified(types.stripRef(n->ty))), at);
}

auto codegen::Emitter::variableInstanceObject(VariableDecl* v, const VariableInstance& of, const Ty* t, Node* at) -> std::string
{
  const VariableGlobal object = variableInstanceGlobal(v, of, t, at);
  if (!object.own)
    return object.name;
  // One that an initializer names is built before that (noteStartupRead: C++ leaves the order of a template's instances open,
  // [basic.start.dynamic] 1).
  if (startupReads)
    startupReads->push_back(object.name);
  std::string place = object.name;
  if (of.source->flags & DF_ThreadLocal)
  {
    buildThreadLocal(object.name);
    place = threadLocalAddress(object.name); // (this thread's)
  }
  if (!object.pointer)
    return place;
  std::string target = newTemp();
  append(fn, "  ", target, " = load ptr, ptr ", place, "\n");
  return target;
}

auto codegen::Emitter::variableInstanceGlobal(VariableDecl* v, const VariableInstance& of, const Ty* t, Node* at) -> VariableGlobal
{
  const ErrorsSoFar before = errorsSoFar();
  try
  {
    return defineVariableInstance(v, of, t, at);
  }
  catch (Unsupported&)
  {
    // No object stands, or one that goes with this build (Shared::erroredGlobals): the error is who asked for it's, who asks again once it
    // is emitted again. Until 2026-12-30 it was nobody's, and a compile server's next build wrote all code again (spec
    // kpp/server_error_in_a_global_s_initializer_keeps_the_rest_of_the_program).
    if (unattributedErrors && !before.unattributed)
    {
      unattributedErrors = false;
      attributeError(errors.size() > before.errors);
    }
    throw;
  }
}

auto codegen::Emitter::defineVariableInstance(VariableDecl* v, const VariableInstance& of, const Ty* t, Node* at) -> VariableGlobal
{
  if (!t || !t->isKnown() || types.isDependent(t))
    unsupported(at, "a variable template whose type the checker could not tell (" + writtenName(v) + ")");
  const TemplateArgs* args = of.args.empty() ? nullptr : &of.args; // (a full specialization's: none)
  const Ty* declared = nullptr;
  {
    ArgsScope scope(*this, args);
    declared = declType(of.source);
  }
  if (!declared || !declared->isKnown() || types.isDependent(declared))
    declared = t;
  const bool reference = declared->isReference();
  const bool threadLocal = (of.source->flags & DF_ThreadLocal) != 0;
  std::string spelled;
  std::vector<const Ty*> named; // (the types its name holds: Shared::VariableObject)
  for (const auto& pair : of.own.pairs)
  {
    append(spelled, (spelled.empty() ? "" : ", "), irString(pair.second));
    named.push_back(pair.second);
  }
  // A member variable template of a class template: an object for each instance of the class too, named by the instance
  // as a static member of one is (globalForOnce). Until 2026-12-01 `Wrapper<1>::val<2>` and `Wrapper<2>::val<2>` were one
  // object, "Wrapper::val<2>", holding the value of whichever module named it first: `*&Wrapper<2>::val<2>` read 3 for 4.
  if (of.holder)
    named.push_back(of.holder);
  const std::string name = "@\"" + (of.holder ? irString(of.holder) + "::" + sym(v->name.last().symbol) : symbolName(v)) + "<" + spelled + ">\"";
  // Being defined here: a constant that holds its own address (`template<typename T> constexpr Node ring{&ring<T>};`) was
  // defined inside its definition without end, a crash, until 2026-12-23. Or built at startup, or by each thread, and defined
  // for good by an earlier use of this emitter's or of another's, as globalFor knows a global.
  const std::pair<Decl*, const Ty*> instance{v, types.pack(Span<const Ty*>{named.data(), uint32_t(named.size())})};
  for (const InstanceDefining& defining : instancesDefining)
    if (defining.key == instance)
      return {name, true, defining.pointer};
  // (in an edit's build, one that it keeps may be of another variable template or specialization than the one asked for, or of
  // another type: Shared::objectsOfOthers)
  auto ofAnother = [&](const Ty* type)
  {
    if (!sh.rebuilding)
      return;
    std::lock_guard lock(sh.variableValuesMutex);
    if (auto kept = sh.variableObjects.find(name);
        kept != sh.variableObjects.end() && (kept->second.source != of.source || (type && kept->second.type != type)))
      sh.objectsOfOthers.push_back(name);
  };
  if (globalCache.count(instance))
  {
    ofAnother(nullptr);
    return {name, true, reference};
  }
  if (GlobalAnswer known; sh.finalGlobals.find(instance, known))
  {
    ofAnother(nullptr);
    threadLocalCache.emplace(known.name, known.threadLocalInit);
    globalCache.emplace(instance, name);
    return {name, true, reference};
  }
  const uint32_t tempBefore = temp;
  const size_t fnBefore = fn.size(), allocasBefore = allocas.size(), inlinedBefore = inlinedNow.size();
  instancesDefining.push_back({instance, false});
  struct Defined
  {
    ~Defined() { list.pop_back(); }

    std::vector<InstanceDefining>& list;
  } defined{instancesDefining};
  const Shared::ErroredGlobal self{of.source, of.holder, name};
  const DataDefining dataHere{self, at, dataNow};
  Restore<const DataDefining*> dataRestore(dataNow);
  dataNow = &dataHere;
  // Its literals too (`template<typename T> constexpr Named named{"name"};`): until 2026-12-22 they were the declarations' of
  // the module that names it first, and LLVM's back end rejected the others that carry the object, "use of undefined value".
  Restore sharedRestore(emittingShared);
  emittingShared = true;
  // Its definition goes to the shared declarations once, with the value its first use folds, which an edit can change with no
  // walk of the code naming it reading what changed (`@"isSmall<Holder>"` of a data member added to Holder): a compile
  // server's build makes it again (rebuildModules), from this record, by the key of the value the fold took (the hooks'
  // variable, the object's own the last: one it reads is taken inside it).
  std::vector<const void*> key;
  Restore keyRestore(variableKeyTaken);
  variableKeyTaken = &key;
  auto define = [&](const Ty* type, bool constant, const std::string& text, uint64_t alignment, const Ty* valueType)
  {
    std::string before = name + " = linkonce_odr " + (threadLocal ? "thread_local " : "") + (constant ? "constant " : "global ") + llType(type, at) + " ";
    std::string after = ", comdat" + alignSuffix(type, alignment, at) + "\n";
    if (!declaredNames.claim(name))
    {
      ofAnother(type);
      return false;
    }
    append(decls, "$", name.substr(1), " = comdat any\n");
    append(decls, before, text, after);
    if (GlobalScope::recordsDependencies())
    {
      std::lock_guard lock(sh.variableValuesMutex);
      sh.variableObjects[name] = Shared::VariableObject{v, of.source, valueType ? key : std::vector<const void*>{}, type, valueType, named, std::move(before), std::move(after)};
    }
    return true;
  };
  const Ty* const held = reference ? types.pointer(types.voidType()) : t; // (one bound at startup: the address)
  auto zero = [&] { return reference ? std::string("null") : zeroImage(t, at); };
  const InstanceNesting nesting(true);
  if (nesting.tooDeep)
  {
    // (an error, so nothing runs: its object is zero, and names no further one)
    Restore<const Shared::ErroredGlobal*> definingRestore(definingNow);
    definingNow = &self;
    error(of.source, "variable templates' instances nested more than " + std::to_string(maxNestedInstanceGlobals) + " deep (each one's initializer naming "
                     "the next one's, as a template recursion with no end does): " + writtenName(v) + "<" + shownArguments(of.own) + "> is not built");
    define(held, false, zero(), 0, nullptr);
    return {name, true, reference};
  }
  Restore<bool> requiredRestore(requiredConstant);
  requiredConstant = GlobalScope::constantRequired(of.source, of.source, declared);
  GlobalScope::clearConstantReason();
  bool isConst = of.isConst;
  bool holdsObject = true;
  if (reference)
  {
    // (until 2026-12-22 a constexpr one was an object that held a copy: `&second<T> == &numbers[1]` was false of `constexpr
    // const i32 &second = numbers[1];`, silently)
    ArgsScope scope(*this, args);
    Restore<ParsedFile*> file(currentFile);
    currentFile = of.source->file;
    if (threadLocal || !of.source->init)
      unsupported(at, std::string("a variable template that is a ") + (threadLocal ? "thread_local reference" : "reference without an initializer") + " (" + writtenName(v) + ")");
    Expr* init = instanceInitializer(of.source, of.args); // (typed for these arguments: `const T &shared = make<T>();`)
    if (std::optional<std::string> target = referenceConstant(declared, init, of.source, of.args, at))
    {
      noteInlined(of.source);
      return {*target, false, false};
    }
    // (`constexpr const i32 &size = i32(sizeof(T));`: the temporary that it keeps is the object, of the reference's name)
    holdsObject = keepsTemporary(declared, init, of.source, at);
    isConst = types.stripRef(declared)->isConst;
  }
  // `template<class T> T value = T(3);`: one object for each arguments, whichever module names it first, from a constant
  // initializer, its value the evaluator's: a class object too (`template<i32 N> constexpr Point diagonal{N, N * 2};`, Unreal's
  // `template <uint32 Index> inline constexpr TGetElementByIndex<Index> GetElementByIndex;`), until 2026-12-01 "a variable
  // template whose value is not a constant", and an array or a class object of a template that is not const (blenlib's
  // `template<typename T> inline AnyTypeInfo info_for_inline = {...};`, a table of functions for each T), until 2026-12-22.
  const bool parts = isClass(t) || t->kind == TyKind::Array;
  // (`template<typename T> Counter counters[2];` of a class with a constructor: until 2026-12-23 left zero, silently)
  const bool initialized = of.source->init || isClass(t) || needsConstruction(t, at);
  Restore<bool> vptrRestore(constantHasVptr);
  constantHasVptr = false;
  std::optional<ConstValue> c;
  if (holdsObject && initialized)
  {
    bool layoutFailed = false;
    c = global.variableTemplateValueFor(of.source, of.args.pairs, foldHooks(at, layoutFailed));
    if (!c && layoutFailed)
      throw Unsupported{}; // (the failed layout reported itself)
  }
  notConstantWhy = c ? std::string() : GlobalScope::constantReason();
  std::optional<Value> scalar = parts ? std::nullopt : scalarConstantOf(c, t, at);
  std::optional<std::string> text;
  if (scalar)
    text = scalar->text;
  else if (parts && c && c->isObject())
    text = constantText(*c, t, at);
  else if (holdsObject && !initialized)
    text = zeroImage(t, at);
  // A constexpr one needs its constant, as a constexpr global does (globalForOnce), and so does a const number that its class
  // initializes: never one built at startup, which a global built before it reads as zero. (A value that no LLVM constant
  // expresses, a typed union's, is one all the same.)
  const bool evaluated = c && (text || notConstantWhy.empty());
  if (!text && !evaluated && requiredConstant)
  {
    std::string what = "a variable template whose value is not a constant (" + writtenName(v) + (parts ? ", an object of " + types.toString(t, &symbols) : "") + ")";
    if (!notConstantWhy.empty())
      fail(at, what + ": " + notConstantWhy);
    unsupported(at, what);
  }
  // (as globalForOnce has a static member's: its `alignas`, which until 2026-12-22 a number's ignored, silently, and a const
  // object that something may write, a destructor or a mutable member's user, no constant data)
  uint64_t alignment = 0;
  {
    ArgsScope scope(*this, args);
    alignment = variableAlignment(of.source, t, of.source, at);
  }
  const bool destroyed = holdsObject && needsDestruction(t, at);
  if (text && !(threadLocal && destroyed))
  {
    if (define(t, isConst && !destroyed && !hasMutableMember(t, at), *text, alignment, scalar ? scalar->ty : c ? t : nullptr) && destroyed)
    {
      // (until 2026-12-22 a const one's destructor never ran, silently)
      Restore<const Ty*> classRestore(currentClassTy);
      currentClassTy = of.holder;
      ArgsScope scope(*this, args);
      emitGlobalConstructor(of.source, name, reference ? t : declared, nullptr, at, false, of.source, Shared::GlobalBuild::ExitOnly);
    }
    return {name, true, false};
  }
  // Built at startup, or by each thread at its first use there: zero until then, defined and its function emitted by one
  // emitter, for which another's use waits, and which fails for every use alike (globalFor). Until 2026-12-23 refused, "a
  // variable template built at startup", and a thread_local one was one object for all threads, silently.
  const bool first = evaluated && constantHasVptr && !threadLocal; // (a constant whose vtable pointers no constant data gives: globalForOnce)
  const bool outermost = sharedDepth == 0 && globalsDefining == 0;
  instancesDefining.back().pointer = reference;
  std::optional<GlobalClaim> claim;
  if (claimGlobal(instance) == GlobalClaimed::Mine)
    claim.emplace(sh, instance);
  {
    auto lock = sharedLock();
    if (auto failed = sh.failedGlobals.find(instance); failed != sh.failedGlobals.end())
    {
      Restore<bool> goesRestore(failingAtLayout); // (the object goes with this build: globalFor)
      failingAtLayout = true;
      fail(at, failed->second.first, failed->second.second);
    }
  }
  const ErrorsSoFar before = errorsSoFar();
  try
  {
    if (claim && define(held, false, zero(), reference ? 0 : alignment, nullptr))
    {
      struct DefiningGlobal
      {
        explicit DefiningGlobal(int& n) : n(n) { ++n; }
        ~DefiningGlobal() { --n; }

        int& n;
      } definingGlobal{globalsDefining};
      Restore<const Ty*> classRestore(currentClassTy);
      currentClassTy = of.holder;
      ArgsScope scope(*this, args);
      variableKeyTaken = nullptr;
      Expr* init = instanceInitializer(of.source, of.args);
      Restore<std::optional<Shared::Startup>> placeRestore(startupAt);
      startupAt.reset();
      if (first)
      {
        startupAt = Shared::Startup{0, nullptr, nullptr, std::string()};
        emitGlobalConstructor(of.source, name, declared, init, at, false, of.source, Shared::GlobalBuild::BuildOnly);
        startupAt.reset();
      }
      if (!first || destroyed)
        emitGlobalConstructor(of.source, name, declared, init, at, threadLocal, of.source,
                              first ? Shared::GlobalBuild::ExitOnly : Shared::GlobalBuild::BuildAndExit);
    }
  }
  catch (Unsupported&)
  {
    std::string why = "a use of the variable template " + writtenName(v) + "<" + shownArguments(of.own) + ">, whose definition failed (" + lastFailure + ")";
    const VariableDecl* text = of.source; // (an error that the checker reported in its text is one error: globalFor)
    const bool shown = lastFailureAsked && !(text->file && text->endToken > text->token && global.checkerErrorWithin(text->file, text->token, text->endToken - 1));
    const std::vector<Shared::ErroredGlobal> inside(erroredGlobals.begin() + before.erroredGlobals, erroredGlobals.end());
    takeErrorsBack(before);
    {
      auto lock = sharedLock();
      sh.erroredGlobals.insert(inside.begin(), inside.end());
      sh.failedGlobals[instance] = {why, shown};
      sh.erroredGlobals.insert({of.source, nullptr, name});
    }
    Restore<bool> goesRestore(failingAtLayout);
    failingAtLayout = true;
    fail(at, why, shown);
  }
  if (fn.size() == fnBefore && allocas.size() == allocasBefore)
    temp = tempBefore; // (which use comes first depends on the threads: globalFor)
  if (inlinedNow.size() > inlinedBefore)
    inlinedNow.resize(inlinedBefore); // (nothing of it is this function's)
  if (outermost)
  {
    auto lock = sharedLock();
    auto init = threadLocalInits.find(name);
    GlobalAnswer answer{name, init == threadLocalInits.end() ? std::string() : init->second};
    threadLocalCache.emplace(name, answer.threadLocalInit);
    sh.finalGlobals.publish(instance, answer);
  }
  globalCache.emplace(instance, name);
  return {name, true, reference};
}

auto codegen::Emitter::shownArguments(const TemplateArgs& args) -> std::string
{
  std::string shown;
  for (const auto& [param, type] : args.pairs)
    append(shown, shown.empty() ? "" : ", ", types.toString(type, &symbols));
  return shown;
}

auto codegen::Emitter::variableObjectLine(const Shared::VariableObject& o, const std::optional<ConstValue>& value, Node* at) -> std::string
{
  Restore sharedRestore(emittingShared); // (its literals' definitions, as the object's own)
  emittingShared = true;
  std::optional<std::string> text;
  if (isClass(o.type) || o.type->kind == TyKind::Array)
    text = value && value->isObject() ? constantText(*value, o.type, at) : std::nullopt;
  else if (std::optional<Value> scalar = scalarConstantOf(value, o.valueType, at))
    text = scalar->text;
  return text ? o.before + *text + o.after : std::string();
}

auto codegen::Emitter::lvalue(Expr* e) -> std::string
{
  std::optional<Value> kept = extendingObjects.empty() ? std::nullopt : extendedTemporary(e);
  return kept ? kept->text : lvalueOf(e);
}

auto codegen::Emitter::lvalueOf(Expr* e) -> std::string
{
  if (++recursionDepth > maxExpressionNesting)
  {
    recursionDepth = 0;
    fail(e, "expression nested too deeply");
  }
  struct DepthGuard { ~DepthGuard() { --d; } int& d; } dg{recursionDepth};
  switch (e->kind)
  {
    case NodeKind::NameExpr:
    {
      auto* n = static_cast<NameExpr*>(e);
      Decl* d = n->resolved;
      if (!d && (n->name.parts.size() == 1 || (n->name.parts.size() == 2 && sym(n->name.parts[0].symbol) == "std")) && n->name.last().hasTemplateArgs && e->ty && e->ty->kind == TyKind::Bool)
        break; // a builtin trait (`isSame<int, int>`, left unresolved, typed bool) bound to a reference: its value goes to a temporary (below)
      if (!d)
        unsupported(e, "an unresolved name (" + sym(n->name.last().symbol) + ")", !(n->name.parts.size() == 1 && global.undeclaredReported(sym(n->name.last().symbol))));
      // A structured binding a lambda captured on its own (its closure holds that binding, not the
      // object it is a part of): its field.
      if (d->kind == NodeKind::VariableDecl && !bindingCaptures.empty() && !n->name.empty() && bindingCaptures.count({d, n->name.last().symbol}))
        return bindingPlace(static_cast<VariableDecl*>(d), n->name.last().symbol, e);
      if (d->kind == NodeKind::VariableDecl)
        if (std::string bound; bindingAddress(static_cast<VariableDecl*>(d), e, bound))
          return bound;
      auto it = locals.find(d);
      if (it != locals.end())
      {
        if (!it->second.inlineValue.empty())
          return inlineParameterAddress(it->second);
        if (it->second.addr.empty())
          refuseOutsideItsFunction(d, e); // (a pack's element in a default argument: UnevaluatedPacks)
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
          const BitfieldInfo* bits = nullptr;
          const Ty* objectTy = currentClassTy;
          std::string object = thisPointer(e);
          if (const Ty* qualifier = implicitThisQualifier(n, e)) // `Right::pad`: this->Right::pad
            moveToQualifier(objectTy, object, d, qualifier, e);
          std::string addr = memberObject(objectTy, d, object, e, &bits); // `r = v` with r a reference member
          lvalueBitfield = {e, bits};
          return addr;
        }
        if (!d->templateParams.empty())
          return variableTemplateObject(n, static_cast<VariableDecl*>(d), e);
        return globalAddress(static_cast<VariableDecl*>(d), e, qualifierClass(e, e));
      }
      if (d->kind == NodeKind::EnumeratorDecl)
        break; // an enumerator bound to a reference: its value goes to a temporary (below)
      if (d->kind == NodeKind::TemplateParamDecl && !static_cast<TemplateParamDecl*>(d)->isType)
      {
        if (std::string object = templateParameterObject(d, e); !object.empty())
          return object; // `template<Fixed F>`: the template parameter object, a constant of its value
        if (const Ty* object = templateParameterReferred(d)) // `template<const Filter &F>`: the object it names
          return globalAddress(static_cast<VariableDecl*>(object->decl), e, object->functionInstance());
        break; // a constant template parameter bound to a reference (`take(K)`): the same
      }
      if (d->kind == NodeKind::FunctionDecl && !(global.owningClass(d) && !(d->flags & DF_Static)))
      {
        // A function bound to a reference (`call(add, 2, 3)` with `F&& f`): the function itself,
        // whose address the reference holds, as `&add` gives it.
        auto* f = static_cast<FunctionDecl*>(d);
        // A function template, or a static member of a class template (`sortWith(all,
        // depthOrder)` in Tech<AmmoTag>'s member): the instance, as its address names it.
        if (!f->templateParams.empty() || global.isTemplateContext(f))
          return rvalue(e).text;
        refuseCAddress(f, e);
        return useFunction(f, {}, nullptr, e);
      }
      if (d->kind == NodeKind::ParamDecl && !packLocals.count(d))
        refuseOutsideItsFunction(d, e); // (its own function's are its locals)
      unsupported(e, "taking the address of " + sym(n->name.last().symbol));
    }
    case NodeKind::MemberExpr:
    {
      auto* m = static_cast<MemberExpr*>(e);
      Decl* d = m->resolved;
      if (d && d->kind == NodeKind::EnumeratorDecl)
        break; // `s.E` bound to a reference: its value goes to a temporary (below)
      // A reflection descriptor's m.name, m.offset, a.tag, a.boxed bound to a reference (`length(a.name)` with
      // `const T&`): its value goes to a temporary too, as any constant's (until 2026-11-17 "a template parameter whose
      // value is not known here", the descriptor itself asked for its place: InputActionTestMaker).
      if (const Ty* bt = m->base->ty ? types.stripRef(m->base->ty) : nullptr; bt && bt->kind == TyKind::Member && !m->dynamicMember)
        break;
      if (!m->dynamicMember && reflectionSubject(m->base))
        break; // (`members(T).size` bound to a reference: a constant as well)
      std::string object;
      const Ty* baseTy;
      if (m->op == P::Arrow)
      {
        Value p = arrowOperand(rvalue(m->base), e);
        if (p.ty->kind != TyKind::Pointer)
          unsupported(e, "-> on something that is not a pointer");
        object = p.text;
        baseTy = p.ty->inner;
      }
      else
      {
        Value o = rvalue(m->base);
        if (!isClass(o.ty))
          unsupported(e, "a member access on a non-class object");
        object = o.text;
        baseTy = o.ty;
      }
      baseTy = types.stripRef(baseTy);
      if (!baseTy || !isClass(baseTy))
        unsupported(e, "a member access on a non-class object");
      if (!d || d->kind != NodeKind::VariableDecl)
      {
        // (an operator's part has no symbol: `this.Base::operator[](0)` crashed here naming it, 2026-12-01)
        std::string name;
        if (const NamePart* part = m->member.empty() ? nullptr : &m->member.last())
          name = part->special == 2 && part->opToken < uint32_t(P::Count) ? operatorName(P(part->opToken)) : sym(part->symbol);
        if (m->resolved && m->resolved->kind == NodeKind::FunctionDecl && (m->resolved->flags & DF_Static))
        {
          // `object.f` of a static member function, not called (Unreal's `Invoke(Accessors.AsType, Field)`): the function, an
          // lvalue ([expr.ref] 6.3.1) as `Class::f` is, its object evaluated above for what it does; of a class template's
          // instance or a base's, that instance's, as a call through the object takes it (Operators.cpp).
          auto* f = static_cast<FunctionDecl*>(m->resolved);
          if (!f->templateParams.empty())
            unsupported(e, "a static member function template named through an object without a call (" + name + ")");
          const Ty* objectTy = canonicalClass(baseTy, e);
          Decl* owner = global.owningClass(f);
          // (Of several of the name, the walk gave the first: one the target type does not choose, so none is taken.)
          if (ClassDecl* def = owner && !f->name.empty() ? classDef(owner, e) : nullptr)
          {
            int named = 0;
            for (Decl* member : def->members)
              if (member->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(member)->name.empty() &&
                  static_cast<FunctionDecl*>(member)->name.last().symbol == f->name.last().symbol)
                ++named;
            if (named > 1)
              unsupported(e, "an overloaded static member function named through an object without a call (" + name + ")");
          }
          // (The qualifier's instance of the function's class, another instance of the object's own class template too:
          // `this.TBase::depth` in Icon<Icon<Base, true>>, until 2026-12-06 the object's own instance's, as a call took it.)
          const Ty* qualifier = owner ? memberQualifier(m, objectTy, e) : nullptr;
          if (const Ty* base = qualifier ? instantiationIn(qualifier, owner, e) : nullptr)
            objectTy = base;
          else if (owner && classDef(owner, e) != static_cast<ClassDecl*>(objectTy->decl))
          {
            const Ty* base = declaringClass(objectTy, f, e);
            if (!base) // (one of each of two bases)
              unsupported(e, "an overloaded static member function named through an object without a call (" + name + ")");
            objectTy = base;
          }
          refuseCAddress(f, e);
          return useFunction(f, calleeArgs(f, objectTy, nullptr, e), objectTy, e);
        }
        if (m->resolved && m->resolved->kind == NodeKind::FunctionDecl)
          fail(e, "'" + name + "' of " + types.toString(baseTy, &symbols) + " is a member function, not a value: call it", !followsUndeclared(baseTy));
        fail(e, "'" + name + "' of " + types.toString(baseTy, &symbols) + " is no data member", !followsUndeclared(baseTy) && !holdsCheckerError(e, 1));
      }
      if (d->flags & DF_Static)
      {
        // `m.Pair<2, short>::count` with the bases Pair<2, char> and Pair<2, short>: the instance the qualifier is
        // or derives from (the object's class gave its first base of that template, Pair<2, char>'s count, silently).
        const Ty* qualifier = memberQualifier(m, baseTy, e);
        return globalAddress(static_cast<VariableDecl*>(d), e, qualifier ? qualifier : baseTy);
      }
      const Ty* qualifier = memberQualifier(m, baseTy, e);
      // (`both.[m]` with m of `members(Base<i64>)`: that base's, of two instances that Both has as bases)
      if (const Ty* named = m->dynamicMember && m->dynamicMember->ty ? withCurrentArgs(types.unqualified(types.stripRef(m->dynamicMember->ty))) : nullptr;
          named && named->kind == TyKind::Member && !named->args.empty() && isClass(named->args[0]))
        qualifier = canonicalClass(named->args[0], e);
      if (qualifier)
      {
        // `this->Hook<Robot, TagB>::id`: the field of the instance of its class that the
        // qualifier is or derives from (the first base holding a field of that declaration was
        // another instance of Hook). The field's own class, not the qualifier: `b.Left::id`
        // with id in a virtual base is the one shared subobject's.
        // The qualifier's subobject first: `b.Right::id` with Base under both Left and Right is
        // the id of Right's Base, not of the first Base among the bases.
        moveToQualifier(baseTy, object, d, qualifier, e);
      }
      const BitfieldInfo* bits = nullptr;
      std::string addr = memberObject(baseTy, d, object, e, &bits);
      lvalueBitfield = {e, bits};
      return addr;
    }
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<UnaryExpr*>(e);
      if (!u->isKeyword && P(u->op) == P::Star)
      {
        // (a free operator*'s result: what the reference it returns refers to, or a temporary of its value. Until 2026-12-22
        // `take(*g)`, `*g += 2` and `&*g` were "G has no operator*", which only a value's `*g` called.)
        if (freeDereference(u) || enumerationOperator(u))
        {
          Value v;
          if (std::optional<std::string> place = operatorPlace(e, v))
            return *place;
        }
        Value p = rvalue(u->operand);
        if (isClass(p.ty))
        {
          // No operator* of its own: the class's conversion to a pointer (`&*context.undoFiller`).
          const Ty* foundIn = nullptr;
          if (!findMemberFunction(p.ty, operatorName(P::Star), {}, p.ty, e, &foundIn, true))
            if (std::optional<Value> pointer = dereferencedPointer(p, e))
              return pointer->text;
          return resultAddress(operatorCall(p, operatorName(P::Star), {}, e, true), e);
        }
        if (p.ty->kind != TyKind::Pointer)
          unsupported(e, "* on something that is not a pointer");
        return p.text;
      }
      if (!u->isKeyword && !u->postfix && (P(u->op) == P::PlusPlus || P(u->op) == P::MinusMinus))
      {
        // (the operand once, as rvalue evaluated it: `++f()` bound to a reference calls f once)
        prefixTarget.clear();
        Value v;
        if (std::optional<std::string> place = operatorPlace(e, v))
          return *place;
        return !prefixTarget.empty() ? prefixTarget : lvalue(u->operand);
      }
      break;
    }
    case NodeKind::IndexExpr:
    {
      auto* i = static_cast<IndexExpr*>(e);
      if (i->args.size() != 1)
        unsupported(e, "multi-argument indexing");
      Value written = i->indexFirst ? subscriptIndex(i, e) : Value{}; // (`2[a]`: from the left)
      Value base = withCheckedConst(rvalue(i->base), i->base);
      if (ClassDecl* c = typedUnionOf(base.ty, e))
        return alternativeLvalue(c, base, i, e, true); // p[Integer]: the alternative, if held
      if (isClass(base.ty))
      {
        std::optional<Value> pointer = subscriptPointer(base, i, e); // (`scoped[i]` of a class with no operator[])
        if (!pointer)
          return resultAddress(operatorCall(base, operatorName(P::LBracket), i->args, e, true), e);
        base = *pointer;
      }
      Value index = i->indexFirst ? written : subscriptIndex(i, e);
      if (base.ty->kind != TyKind::Pointer)
        unsupported(e, "indexing a non-pointer");
      std::string r = newTemp();
      append(fn, "  ", r, " = getelementptr inbounds ", llType(base.ty->inner, e), ", ptr ", base.text, ", i64 ", index.text, "\n");
      noteElementAlignment(base.text, r, base.ty->inner, e);
      return r;
    }
    case NodeKind::ParenExpr:
      if (auto* p = static_cast<ParenExpr*>(e); p->holds)
      {
        holdValue(p);
        return heldAddress(p, e);
      }
      return lvalue(static_cast<ParenExpr*>(e)->inner);
    case NodeKind::HeldExpr: return heldAddress(static_cast<HeldExpr*>(e)->holder, e);
    case NodeKind::CastExpr:
    {
      // `(T&&)value` in forward, `(u32&)f`: a cast to a reference names the operand itself (or its bytes as a T); a copy in a
      // temporary would be a dangling reference once returned. A base's or a derived object's part, a conversion operator's
      // result and a value converted for a reference to const are the cast's value (below), as static_cast's are: the
      // operand's own address was a B& to the first base of a D (`&(B&)d` read D's A, `(D&)b` a D at B's address) and the
      // float's bits for `(const u32&)f` (1065353216 for C++'s 1), until 2026-11-30.
      if (e->ty && e->ty->isReference())
        if (std::optional<std::string> address = namedByCast(e, static_cast<CastExpr*>(e)->operand))
          return *address;
      break;
    }
    case NodeKind::FunctionalCastExpr:
      if (Expr* operand = castByName(e)) // `decltype((x))(y)`
        if (std::optional<std::string> address = namedByCast(e, operand))
          return *address;
      if (Expr* list = listByName(e))
        return namedByList(e, list);
      break;
    case NodeKind::NamedCastExpr:
    {
      auto* c = static_cast<NamedCastExpr*>(e);
      // A reference to the operand's own type, or a reinterpret_cast or const_cast: the operand's
      // address. Another class (a base or a derived one, or one the operand converts to with
      // `operator TrainStop&()`) is the cast's value, as explicitConvert makes it.
      const Ty* from = c->operand && c->operand->ty ? types.unqualified(types.stripRef(c->operand->ty)) : nullptr;
      const Ty* to = e->ty ? types.unqualified(types.stripRef(e->ty)) : nullptr;
      // (until 2026-12-23 `static_cast<const f64&>(count)` was count's own bytes, read as a double)
      if (std::optional<std::string> address = c->castKind == Kw::static_cast_ ? castToReference(e, c->operand) : std::nullopt)
        return *address;
      if (e->ty && e->ty->isReference() && c->castKind != Kw::dynamic_cast_ &&
          (c->castKind == Kw::reinterpret_cast_ || c->castKind == Kw::const_cast_ || !from || !to || !isAggregate(from) || !isAggregate(to) ||
           classKey(from) == classKey(to)))
        return bytesOf(c->operand);
      break;
    }
    case NodeKind::FoldExpr: // `int& r = (x += ... += a);`: x, once
      if (auto* f = static_cast<FoldExpr*>(e); isAssignment(P(f->op)))
      {
        Value v = rvalue(e);
        if (isClass(v.ty))
          return v.text;
        if (foldAssignedAt == f)
          return foldAssignedPlace;
        unsupported(e, "a fold of assignments used as an lvalue whose place was not recorded");
      }
      break;
    case NodeKind::BinaryExpr:
    {
      auto* b = static_cast<BinaryExpr*>(e);
      if (!b->isKeyword && (P(b->op) == P::DotStar || P(b->op) == P::ArrowStar) &&
          !(P(b->op) == P::ArrowStar && b->lhs->ty && isClass(types.stripRef(b->lhs->ty)))) // (a class's operator->*: its call)
        return memberPointerAddress(b);
      if (!b->isKeyword && isAssignment(P(b->op)))
      {
        Value v;
        if (std::optional<std::string> place = operatorPlace(e, v))
          return *place;
        if (isAggregate(v.ty))
          return v.text;
        if (assignedAt == b)
          return assignedPlace; // (its left operand evaluated once)
        if (fixedPlace(b->lhs))
          return lvalue(b->lhs); // (evaluating it again changes nothing)
        unsupported(e, "a scalar assignment used as an lvalue whose place was not recorded");
      }
      if (builtinComma(b))
      {
        rvalue(b->lhs);
        return lvalue(b->rhs);
      }
      break;
    }
    case NodeKind::CallExpr:
      if (Expr* operand = castByName(e)) // `T(x)`, T naming a reference type: no call (until 2026-12-23 `(IntRef(count)) = 5;` wrote to a copy)
        if (std::optional<std::string> address = namedByCast(e, operand))
          return *address;
      return resultAddress(callValue(static_cast<CallExpr*>(e), ""), e);
    case NodeKind::ConditionalExpr:
    {
      auto* c = static_cast<ConditionalExpr*>(e);
      if (bindsBitField(c)) // (no address: a write through one, until 2026-12-22, changed the field's neighbours too)
        unsupported(e, "a conditional of bit-fields as an lvalue, `(first ? a.bits : b.bits) = 1`");
      if (Expr* beside = enterBranchBesideThrow(c))
        return lvalue(beside); // (`(c ? throw x : a) = 1`)
      if (std::optional<std::string> place = conditionalPlace(c))
        return *place; // `first ? a : b` with two lvalues is an lvalue: the address of the chosen one.
      break;
    }
    case NodeKind::CallerExpr:
      if (!callerSiteAt)
        unsupported(e, "`caller` outside a parameter's default argument");
      return callerSiteLocation(e->ty); // (`caller.line()`: the call site's CallerLocation, an object in a slot)
    case NodeKind::ThisExpr:
    {
      // In an enum's method `this` is the value at the place the method was called on (Operators.cpp's call: the
      // object's for a method that is not const), which an assignment changes (until 2026-11-11 a copy of it).
      const Ty* t = e->ty ? types.stripRef(e->ty) : nullptr;
      if (t && t->kind == TyKind::Enum)
        return thisPointer(e);
      break;
    }
    default:
      break;
  }
  Value v;
  if (e->kind != NodeKind::UnaryExpr && e->kind != NodeKind::BinaryExpr)
    v = rvalue(e);
  else if (std::optional<std::string> place = operatorPlace(e, v))
    return *place;
  if (isClass(v.ty) || isLambda(v.ty))
    return v.text; // an object in memory already (a closure too: `auto&& add = [&](int x) {...};`)
  // An array's value is its first element's address, which is its own (`const f32 (&rows)[4] = first ? a.row : constant.row;`,
  // two arrays that differ in const: conditionalPlace).
  if (e->ty && types.unqualified(types.stripRef(withCurrentArgs(e->ty)))->kind == TyKind::Array && v.ty && v.ty->kind == TyKind::Pointer)
    return v.text;
  std::string slot = newObjectSlot(v.ty, e);
  append(fn, "  store ", llType(v.ty, e), " ", v.text, ", ptr ", slot, "\n");
  return slot;
}

thread_local std::vector<codegen::Shared::GlobalInit>* codegen::Emitter::constructorsWanted = nullptr;

auto codegen::Emitter::emitGlobalConstructor(VariableDecl* v, const std::string& name, const Ty* t, Expr* init, Node* at, bool perThread, VariableDecl* definition,
                                             Shared::GlobalBuild build) -> void
{
  if (constructorsWanted)
  {
    constructorsWanted->push_back(Shared::GlobalInit{v, name, t, init, at, perThread, definition, startupAt, build, currentClassTy});
    return;
  }
  OwnNodes own(*this); // (before the state is saved, which is put back first)
  FunctionState saved = saveState();
  std::string savedOverride = funcletOverride;
  FunctionDecl* savedFunction = currentFunction;
  ParsedFile* savedFile = currentFile;
  bool savedShared = emittingShared;
  funcletOverride.clear();
  resetFunctionState();
  currentFunction = nullptr;
  // The initializer's nodes were typed for this global alone, and their walk recorded its choices
  // (design.md 24): a global's own by its file's walk, a class template's static member's or a
  // variable template's by its instance's copy (GlobalScope::instanceInitializer, globalForOnce).
  choicesRecorded = true;
  VariableDecl* def = definition ? definition : variableDefinition(v);
  currentFile = def->file;
  // Names in the initializer are typed from the declaration it belongs to (a member alias of
  // the class: `Limits<IDType::IndexType>::max()`), not from the root scope.
  Restore<Decl*> initializerRestore(initializerOf);
  initializerOf = def;
  emittingShared = false;
  std::string fnName = std::string(perThread ? "@\"kpp.tlsinit." : build == Shared::GlobalBuild::ExitOnly ? "@\"kpp.atexit." : "@\"kpp.init.") + name.substr(2, name.size() - 3) + "\""; // per instantiation for class template members
  std::string guard = name.substr(0, name.size() - 1) + ".tlsguard\"";
  {
    std::lock_guard lock(sh.definitionsMutex);
    if (sh.globalInits.emplace(fnName, Shared::GlobalInit{v, name, t, init, at, perThread, definition, startupAt, build, currentClassTy,
                                                          !v->templateParams.empty() && currentArgs ? currentArgs->pairs : decltype(currentArgs->pairs){}}).second)
    {
      sh.globalInitsOf[v].push_back(fnName);
      if (def != v)
        sh.globalInitsOf[def].push_back(fnName);
    }
  }
  // In the module its name hashes to, whoever uses the global first (the same in every run),
  // and its errors are its own, not of the function that happened to use it first.
  Restore<unsigned> moduleRestore(currentModule);
  currentModule = moduleCount <= 1 ? 0 : sh.emissionModule(std::hash<std::string>()(fnName));
  // What it adds (its static InitializerList arrays) belongs to it, not to its first user.
  Restore<std::string> ownerRestore(owner);
  owner = fnName;
  // The static members of class templates' instances it names, whose startup functions run before it (noteStartupRead).
  std::vector<std::string> reads;
  Restore<std::vector<std::string>*> readsRestore(startupReads);
  startupReads = !perThread && build != Shared::GlobalBuild::ExitOnly ? &reads : nullptr;
  // Nor is what it inlines its first user's, nor the layouts it uses: its own, its lambdas' with them (Shared::Definition::
  // inlined, layouts: an edit of one emits it again, rebuildLLVM). Until 2026-12-07 neither was recorded, and a lambda its
  // initializer writes (OpenTTD's SlVehicleEffect::description, `+[] (const void *b, usize) -> const auto * { return
  // std::addressOf(static_cast<const Vehicle *>(b)->x_pos); }`) kept the field it read before a data member was added before it.
  struct InlinedRestore
  {
    ~InlinedRestore() { now = std::move(saved); }

    std::vector<const void*>& now;
    std::vector<const void*> saved;
  } inlinedRestore{inlinedNow, std::move(inlinedNow)};
  inlinedNow.clear();
  // (What the evaluation of a static member of a class template's instance ran and read until it failed, too: once one of those is
  // edited, the member may be constant data, and is made anew, rebuildModules' memberGoes.)
  if (currentClassTy && globalRan)
    inlinedNow = *globalRan;
  if (init && currentArgs)
    instanceInitializer(def, *currentArgs); // (what is wrong in it counts while this constructor stays)
  // The positions its code holds are its own (Shared::Definition::positions: an edit that moves one emits it again).
  Restore positionsRestore(positionsNow, std::move(positionsNow));
  positionsNow.clear();
  Restore layoutsRestore(layoutsNow, std::move(layoutsNow));
  layoutsNow.clear();
  struct NameRestore
  {
    ~NameRestore() { name = savedName, requestedBy = savedRequestedBy; }

    std::string& name;
    std::string& requestedBy;
    std::string savedName, savedRequestedBy;
  } nameRestore{currentFunctionName, currentRequestedBy, currentFunctionName, currentRequestedBy};
  currentFunctionName = fnName;
  currentRequestedBy.clear();
  // (as an error names it: the global, not its initializer's LLVM name)
  struct ContextNameRestore { ~ContextNameRestore() { name = std::move(saved); } std::string& name; std::string saved; }
    contextRestore{currentContext, currentContext}, requesterContextRestore{currentRequestedByContext, currentRequestedByContext};
  currentContext = "the initializer of " + shownVariable(v, currentClassTy);
  currentRequestedByContext.clear();
  Restore chainRestore(currentChain);
  currentChain.reset();
  const Shared::ErroredGlobal self{v, currentClassTy, name};
  Restore<const Shared::ErroredGlobal*> definingRestore(definingNow);
  definingNow = &self;
  Restore<const DataDefining*> dataRestore(dataNow);
  dataNow = nullptr;
  try
  {
    staticTemporaries.clear();
    bool builds = build != Shared::GlobalBuild::ExitOnly;
    static const TemplateArgs none;
    if (builds)
      init = nodesOfInitializer(def, init, currentArgs ? *currentArgs : none);
    std::string object = name; // (a thread_local one's: this thread's, threadLocalAddress)
    if (perThread)
    {
      {
        auto lock = sharedLock();
        if (declaredNames.claim(guard))
          append(decls, "$", guard.substr(1), " = comdat any\n", guard, " = linkonce_odr thread_local global i1 false, comdat\n");
      }
      std::string guardHere = threadLocalAddress(guard);
      append(fn, "  %tls.built = load i1, ptr ", guardHere, "\n  br i1 %tls.built, label %tls.done, label %tls.build\ntls.build:\n");
      append(fn, "  store i1 true, ptr ", guardHere, "\n");
      object = threadLocalAddress(name);
    }
    pushScope();
    if (builds && t->isReference() && init)
    {
      // (temporaries of static storage, never destroyed: staticReferenceTarget)
      append(fn, "  store ptr ", staticReferenceTarget(v, name, t, init, at, perThread), ", ptr ", object, "\n");
    }
    else if (builds && init && (isAggregate(t) || (t->kind == TyKind::Array && init->kind == NodeKind::BraceInitExpr)))
      initializeExtending(object, t, v, init, name, perThread, initializationContext(def->bracedInit));
    else if (builds && init)
      initializeVariable(object, t, def, init, at);
    else if (builds && isClass(t))
      defaultConstructVariable(object, t, at, name, perThread);
    else if (builds && global.enumWithConstructors(t))
      constructEnum(object, t, {}, at); // `Dir d;` of static storage: a kpp enum's default constructor (kovarex, 2026-11-11)
    else if (builds && t->kind == TyKind::Array)
      defaultConstructVariable(object, t, at, name, perThread); // `static Style styles[3];`
    destroyTemps();
    if (perThread)
      registerThreadExits(object, t->isReference() ? types.voidType() : t, at); // destroyed when the thread ends ([basic.stc.thread] 2)
    else if (build != Shared::GlobalBuild::BuildOnly)
      registerProgramExits(name, t->isReference() ? types.voidType() : t, at); // destroyed at the program's end ([basic.start.term] 3)
    popScope();
    if (perThread)
      fn += "  br label %tls.done\ntls.done:\n";
    fn += "  ret void\n";
    addDefinition(fnName, functionText("define void " + fnName + "() {\nentry:\n"), true); // the global's, not its first user's
    std::sort(reads.begin(), reads.end());
    reads.erase(std::unique(reads.begin(), reads.end()), reads.end());
    auto lock = sharedLock();
    if (perThread)
      threadLocalInits[name] = fnName;
    else if (sh.startupFunctions.insert(fnName).second) // (once: a server's build emits it again)
    {
      startups.push_back(startupAt ? Shared::Startup{startupAt->file, startupAt->at, def, fnName}
                                   : Shared::Startup{def->file, def, nullptr, fnName});
      startups.back().after = std::move(reads);
    }
    else
      for (Shared::Startup& s : startups)
        if (s.function == fnName)
          s.after = reads; // (emitted again: what its initializer names now)
  }
  catch (Unsupported&)
  {
    noteFailedRequests(fnName, {&allocas, &fn});
    failedStartups.push_back(fnName);
    restoreState(saved);
    funcletOverride = savedOverride;
    currentFunction = savedFunction;
    currentFile = savedFile;
    emittingShared = savedShared;
    throw;
  }
  restoreState(saved);
  funcletOverride = savedOverride;
  currentFunction = savedFunction;
  currentFile = savedFile;
  emittingShared = savedShared;
}

auto codegen::Emitter::ctorsText(unsigned k) -> std::string
{
  if (k != 0)
    return "";
  std::string table = coverageTableText(); // (--coverage: module 0 lists every function's probes too)
  if (startups.empty())
    return table;
  std::vector<Shared::Startup> order = startups;
  std::sort(order.begin(), order.end(), [](const Shared::Startup& a, const Shared::Startup& b) {
    return std::tuple(a.filePlace(), a.place(), a.memberPlace(), std::string_view(a.function)) <
           std::tuple(b.filePlace(), b.place(), b.memberPlace(), std::string_view(b.function));
  });
  // A static member of a class template's instance built at startup runs before the startup functions whose initializers
  // name it (Startup::after, noteStartupRead), those it names before it, and so on; the rest keep the order above.
  std::unordered_map<std::string_view, size_t> indexOf;
  for (size_t i = 0; i < order.size(); ++i)
    indexOf.emplace(order[i].function, i);
  std::vector<uint8_t> placedYet(order.size(), 0);
  std::vector<size_t> placed;
  placed.reserve(order.size());
  auto place = [&](auto& self, size_t i) -> void
  {
    if (placedYet[i])
      return; // (placed, or being placed: of a cycle, A<1>::value naming A<2>'s naming A<1>'s, the one reached first is built last)
    placedYet[i] = 1;
    std::vector<size_t> first;
    for (const std::string& global : order[i].after)
      if (global.size() > 3 && global.compare(0, 2, "@\"") == 0)
        if (auto it = indexOf.find("@\"kpp.init." + global.substr(2, global.size() - 3) + "\""); it != indexOf.end())
          first.push_back(it->second);
    std::sort(first.begin(), first.end());
    for (size_t j : first)
      self(self, j);
    placed.push_back(i);
  };
  for (size_t i = 0; i < order.size(); ++i)
    place(place, i);
  // AddressSanitizer's pass writes into every function the list names, which must be the module's own: clang crashed on
  // those another module defines, which this one declares. The list names one function there, which calls them in order.
  if (sh.sanitizeAddress && moduleCount > 1)
  {
    std::string startup = "define internal void @kpp.startup() {\nentry:\n";
    for (size_t i : placed)
      append(startup, "  call void ", order[i].function, "()\n");
    return table + startup + "  ret void\n}\n@llvm.global_ctors = appending global [1 x { i32, ptr, ptr }] [{ i32, ptr, ptr } { i32 65535, ptr @kpp.startup, ptr null }]\n";
  }
  std::string s = "@llvm.global_ctors = appending global [" + std::to_string(order.size()) + " x { i32, ptr, ptr }] [";
  for (size_t i = 0; i < placed.size(); ++i)
    append(s, std::string(i ? ", " : ""), "{ i32, ptr, ptr } { i32 65535, ptr ", order[placed[i]].function, ", ptr null }");
  return table + s + "]\n";
}

auto codegen::Emitter::variableDefinition(VariableDecl* v) -> VariableDecl*
{
  Decl* d = global.definitionOf(v);
  return d && d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d) : v;
}

auto codegen::Emitter::variableDefinition(VariableDecl* v, const Ty* classTy) -> VariableDecl*
{
  if (!classTy)
    return variableDefinition(v);
  Decl* d = global.definitionOf(v, global.classArgsOf(classTy));
  return d && d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d) : v;
}

auto codegen::Emitter::qualifierOf(NameExpr* n) -> const Ty*
{
  TemplateArgs none;
  if (n->name.parts.size() == 1 && n->name.typeQualifier)
    return global.typeOfAstIn(n->name.typeQualifier, typingContext(), currentArgs ? *currentArgs : none);
  if (n->name.parts.size() <= 1)
    return nullptr;
  NamedType tmp{};
  tmp.kind = NodeKind::NamedType;
  tmp.token = n->token;
  tmp.name = n->name;
  tmp.name.parts.count -= 1;
  const Ty* q = global.typeOfAstIn(&tmp, typingContext(), currentArgs ? *currentArgs : none);
  if (!q || !q->isKnown() || types.isDependent(q))
    if (const Ty* bound = boundParameter(tmp.name))
      return bound;
  return q;
}

auto codegen::Emitter::boundParameter(const QualifiedName& q) -> const Ty*
{
  if (!currentArgs || q.parts.size() != 1 || q.parts[0].hasTemplateArgs || q.parts[0].symbol == UINT32_MAX)
    return nullptr;
  for (const auto& [param, all] : currentArgs->pairs)
    if (param && param->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(param)->name == q.parts[0].symbol)
      if (const Ty* type = currentArgs->argumentOf(param); type && type->isKnown() && !types.isDependent(type))
        return type;
  return nullptr;
}

auto codegen::Emitter::implicitAssignment(const std::string& addr, const Ty* objectTy, const Ty* target, Expr* arg, Node* at) -> Value
{
  std::string dst = addr;
  if (canonicalClass(target, at) != canonicalClass(objectTy, at) && !baseAddress(objectTy, target, addr, dst, at))
    unsupported(at, "operator= of " + types.toString(target, &symbols) + ", which is no base of " + types.toString(objectTy, &symbols));
  const AssignedObject source = assignedObject(target, arg, at);
  assignObject(dst, source.address, target, at, source.given);
  return {dst, types.lref(target)};
}

// Until 2026-12-24 the name was looked up around the expression alone, where the resolver takes the member that the object's class names
// (`using Below = Low;` in class Car, beside a `using Below = High;` around it): `car.Below::value()` ran Low's function on car's High,
// and `car.Below::number = 3` set a member of car's own, silently (spec classes/member_access_qualifier_is_the_object_s_part).
auto codegen::Emitter::memberQualifier(MemberExpr* m, const Ty* objectTy, Node* at) -> const Ty*
{
  if (m->member.parts.size() < 2)
    return nullptr;
  NamedType written{};
  written.kind = NodeKind::NamedType;
  written.token = m->token;
  written.name = m->member;
  written.name.parts.count -= 1;
  TemplateArgs none;
  const Ty* q = global.memberQualifierIn(&written, objectTy, typingContext(), currentArgs ? *currentArgs : none);
  return q && isClass(q) ? canonicalClass(q, at) : nullptr;
}

auto codegen::Emitter::destructorQualifier(MemberExpr* m, const Ty* objectTy, Node* at) -> const Ty*
{
  const Ty* q = memberQualifier(m, objectTy, at);
  if (!q && m->member.parts.size() > 1)
    unsupported(at, "a destructor's name whose qualifier names no class");
  return q;
}

auto codegen::Emitter::implicitThisQualifier(NameExpr* n, Node* at) -> const Ty*
{
  const Ty* q = qualifierType(n, at);
  // (`Box::x` in a class of Box<int>: the injected name, no instance of its own to move to.)
  return q && !(q->args.empty() && !classDef(q->decl, at)->templateParams.empty()) ? q : nullptr;
}

auto codegen::Emitter::moveToQualifier(const Ty*& objectTy, std::string& object, Decl* member, const Ty* qualifier, Node* at) -> void
{
  const Ty* instance = memberInstance(qualifier, member, at);
  if (!instance)
    return;
  auto moveTo = [&](const Ty* base)
  {
    std::string addr;
    if (!baseAddress(objectTy, base, object, addr, at))
      unsupported(at, "a member of " + types.toString(base, &symbols) + ", which is no base of " + types.toString(objectTy, &symbols));
    object = addr;
    objectTy = base;
  };
  if (qualifier != canonicalClass(objectTy, at) && qualifier != instance)
    moveTo(qualifier);
  if (instance != canonicalClass(objectTy, at))
    moveTo(instance);
}

auto codegen::Emitter::qualifierClass(Node* e, Node* at) -> const Ty*
{
  if (!e || e->kind != NodeKind::NameExpr)
    return nullptr;
  const Ty* q = qualifierOf(static_cast<NameExpr*>(e));
  q = q ? types.unqualified(types.stripRef(q)) : nullptr;
  return q && isClass(q) && TypeTable::ofInstance(q) ? canonicalClass(q, at) : nullptr;
}

auto codegen::Emitter::staticMemberClass(VariableDecl* v, Node* e, Node* at, const Ty* classTy) -> const Ty*
{
  if (v->builtin == BUILTIN_EnumValues && !classTy && e && (e->kind == NodeKind::NameExpr || e->kind == NodeKind::MemberExpr) && static_cast<Expr*>(e)->ty)
  {
    // `S<short>::Dir::values`: the array of that instance's enumerators, as its type says.
    const Ty* array = types.unqualified(types.stripRef(static_cast<Expr*>(e)->ty));
    const Ty* element = array->kind == TyKind::Array ? withCurrentArgs(types.unqualified(array->inner)) : nullptr;
    return element && element->kind == TyKind::Enum && TypeTable::ofInstance(element) ? element : nullptr;
  }
  Decl* owner = global.owningClass(v);
  // A class template's member, or one of a class nested in a template (`Outer<N>::Inner::count`): an object per instance, as
  // the class's member functions are one per instance. Until 2026-12-02 a nested class's was one object, "Outer::Inner::count",
  // for every instance of Outer, silently: `Outer<1>::Inner::count += 5` was read back from `Outer<2>::Inner::count`.
  if (!owner || !global.isTemplateContext(owner))
    return nullptr;
  if (classTy)
  {
    // `IsPointerLike<int*>::value` with value declared in IsPointerLike<T*>'s base Yes
    // (Constant<bool, true>): the base's instantiation.
    const Ty* c = canonicalClass(classTy, at);
    if (const Ty* found = memberInstance(c, v, at))
      return found;
    return c;
  }
  if (const Ty* q = qualifierType(e, at))
    if (const Ty* found = memberInstance(q, v, at))
      return found;
  if (currentClassTy)
  {
    if (const Ty* found = memberInstance(currentClassTy, v, at))
      return found;
    if (const Ty* found = enclosingInstantiationIn(currentClassTy, owner, at))
      return found;
  }
  if (const Ty* q = qualifierClass(e, at))
    return q;
  return nullptr; // no instantiation in sight (an alias used as the qualifier): one shared object, as for a plain class
}

auto codegen::Emitter::qualifierType(Node* e, Node* at) -> const Ty*
{
  if (!e || e->kind != NodeKind::NameExpr)
    return nullptr;
  const Ty* q = qualifierOf(static_cast<NameExpr*>(e));
  q = q ? types.unqualified(types.stripRef(q)) : nullptr;
  return q && isClass(q) && !types.isDependent(q) ? canonicalClass(q, at) : nullptr;
}

auto codegen::Emitter::instantiationIn(const Ty* cls, Decl* owner, Node* at, int depth) -> const Ty*
{
  if (!cls || !isClass(cls) || depth > maxClassNesting)
    return nullptr;
  const Ty* c = canonicalClass(cls, at);
  ClassDecl* def = classDef(c->decl, at);
  if (def == classDef(owner, at))
    return c;
  TemplateArgs args = global.classArgsOf(c);
  for (const Ty* bt : basesOf(def, args, at))
    if (bt && isClass(bt) && !types.isDependent(bt))
      if (const Ty* found = instantiationIn(bt, owner, at, depth + 1))
        return found;
  return nullptr;
}

auto codegen::Emitter::instantiationsIn(const Ty* cls, Decl* owner, Node* at, std::vector<const Ty*>& found, int depth) -> void
{
  if (!cls || !isClass(cls) || depth > maxClassNesting)
    return;
  const Ty* c = canonicalClass(cls, at);
  ClassDecl* def = classDef(c->decl, at);
  if (def == classDef(owner, at))
  {
    if (std::find(found.begin(), found.end(), c) == found.end())
      found.push_back(c);
    return;
  }
  const TemplateArgs args = global.classArgsOf(c);
  for (const Ty* bt : basesOf(def, args, at))
    if (bt && isClass(bt) && !types.isDependent(bt))
      instantiationsIn(bt, owner, at, found, depth + 1);
}

auto codegen::Emitter::memberInstance(const Ty* cls, Decl* member, Node* at) -> const Ty*
{
  std::vector<const Ty*> found;
  for (Decl* owner = global.owningClass(member); owner && found.empty(); owner = global.owningClass(owner))
  {
    instantiationsIn(cls, owner, at, found);
    if (owner->kind != NodeKind::ClassDecl || !static_cast<ClassDecl*>(owner)->name.empty())
      break; // (a member of an anonymous struct or union is one of the class around it)
  }
  if (found.size() < 2)
    return found.empty() ? nullptr : found[0];
  // (of a function that is two bases', the one that the walk chose for its target: the name's type)
  const Ty* type = member->kind == NodeKind::FunctionDecl && at && at->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(at)->ty : nullptr;
  const Ty* named = global.memberInstance(canonicalClass(cls, at), member, type ? withCurrentArgs(types.unqualified(types.stripRef(type))) : nullptr);
  if (!named && member->kind == NodeKind::FunctionDecl)
    unsupported(at, "a function that two bases of " + types.toString(cls, &symbols) + " have, named where nothing tells which is meant");
  return named ? canonicalClass(named, at) : found[0];
}

auto codegen::Emitter::enclosingInstantiationIn(const Ty* cls, Decl* owner, Node* at) -> const Ty*
{
  if (!cls || !isClass(cls))
    return nullptr;
  const Ty* c = canonicalClass(cls, at);
  Span<Decl*> params = instanceParamsOf(c->decl);
  int depth = 0;
  for (Decl* d = c->decl->parent; d && d->kind == NodeKind::ClassDecl && depth <= maxClassNesting; d = d->parent, ++depth)
  {
    // The enclosing class's instance: its parameters are the first of the nested class's (a nested
    // class that is no template has exactly the enclosing template's).
    Span<Decl*> outer = instanceParamsOf(d);
    std::vector<const Ty*> args;
    if (outer.data == params.data && outer.size() == params.size())
      args.assign(c->args.begin(), c->args.end());
    else
    {
      bool pack = false;
      for (Decl* p : outer)
        pack = pack || static_cast<TemplateParamDecl*>(p)->isPack;
      if (pack || outer.size() > c->args.size())
      {
        if (classDef(d, at) != classDef(owner, at))
          continue;
        unsupported(at, "a member of " + types.toString(types.classType(d, {}), &symbols) + " named in " + types.toString(c, &symbols) +
                          ", a class nested in it whose arguments do not show its instance");
      }
      args.assign(c->args.begin(), c->args.begin() + outer.size());
    }
    if (const Ty* found = instantiationIn(types.classType(d, Span<const Ty*>{args.data(), uint32_t(args.size())}), owner, at))
      return found;
  }
  return nullptr;
}

auto codegen::Emitter::inheritsAnyConstructors(ClassDecl* c) -> bool
{
  for (Decl* m : c->members)
    if (m->kind == NodeKind::UsingNameDecl && inheritsConstructors(static_cast<UsingNameDecl*>(m), c))
      return true;
  return false;
}

auto codegen::Emitter::baseInitializer(const Ty* base, Span<Expr*> args) -> FunctionDecl::CtorInit
{
  FunctionDecl::CtorInit init{};
  init.member = static_cast<ClassDecl*>(base->decl)->name;
  init.base = base;
  init.args = args;
  return init;
}

auto codegen::Emitter::inheritedConstructor(const Ty* t, Span<Expr*> args, Node* at, bool copyInit)
  -> std::optional<InheritedConstructor>
{
  if (!inheritsAnyConstructors(classDef(t->decl, at)))
    return std::nullopt;
  std::vector<bool> nulls;
  bool anyNull = false, pack = false;
  for (Expr* a : args)
  {
    pack = pack || (a && isPackExpansion(a));
    nulls.push_back(a && !pack && nullPointerConstant(a));
    anyNull = anyNull || nulls.back();
  }
  InheritedConstructor chosen{nullptr, nullptr, args, argTypesOf(args)};
  const std::vector<bool>* literals = anyNull && !pack ? &nulls : nullptr;
  chosen.function =
    global.chooseConstructor(canonicalClass(t, at), chosen.argTypes, literals, &chosen.in, copyInit, &chosen.ambiguous);
  if (!chosen.function || !chosen.in)
    return std::nullopt;
  // (a use of the mark, --implicit-uses)
  if (copyInit && (chosen.function->flags & DF_Implicit) && implicitUsesOn() && currentFile && at)
    noteImplicitUse(chosen.function->file, chosen.function->token, locationOf(at, currentFile, false));
  return chosen;
}

auto codegen::Emitter::constructInherited(const std::string& addr, const Ty* t, const InheritedConstructor& chosen, Node* at)
  -> void
{
  const Ty* cls = canonicalClass(t, at);
  if (cls == canonicalClass(chosen.in, at))
  {
    TemplateArgs args = global.classArgsOf(cls);
    if (!chosen.function->templateParams.empty())
      global.deduceArgs(chosen.function, chosen.argTypes, args);
    beforeCall = chosen.before;
    callFunction(chosen.function, args, cls, addr, "", chosen.args, at);
    return;
  }
  // (the base it comes through, that one or one that inherits it in turn. Until 2026-12-29 that base was made of the arguments by
  // a choice of its own, silently: by an unmarked constructor where the class's copy-initialization takes a marked one, what the
  // arguments made destroyed before the object was used, and the bases before it made before the arguments were evaluated)
  const Ty* through = global.inheritingBase(cls, chosen.in);
  if (!through)
    unsupported(at, "constructing " + types.toString(t, &symbols) +
                      " by a constructor it inherits through no using-declaration found");
  FunctionDecl::CtorInit init = baseInitializer(through, chosen.args);
  initializeMembers(addr, t, Span<FunctionDecl::CtorInit>{&init, 1}, at, false, false, &chosen);
}

auto codegen::Emitter::threadLocalAddress(const std::string& global, bool atStart) -> std::string
{
  if (declaredNames.claim("@llvm.threadlocal.address.p0"))
    decls += "declare ptr @llvm.threadlocal.address.p0(ptr)\n";
  std::string address = newTemp();
  append(atStart ? allocas : fn, "  ", address, " = call ptr @llvm.threadlocal.address.p0(ptr ", global, ")\n");
  return address;
}

auto codegen::Emitter::isThreadLocalVariable(VariableDecl* v) -> bool
{
  if (v->flags & DF_ThreadLocal)
    return true;
  Decl* defined = global.definitionOf(v);
  return defined && (defined->flags & DF_ThreadLocal);
}

auto codegen::Emitter::globalAddress(VariableDecl* v, Node* at, const Ty* classTy) -> std::string
{
  std::string g;
  if (isStaticLocal(v))
  {
    g = staticLocalElsewhere(v, at); // (its function's emission has it among its locals)
    classTy = nullptr;
  }
  else
  {
    // A local of another function: only a constant of it, whose constant data every function reads
    // alike (globalForOnce refuses one built at startup); a variable lives in its function's frame.
    if (isAutomaticLocal(v))
    {
      v = global.sharedLocalOf(v);
      if (const Ty* t = global.typeOfDecl(v); !t || t->isReference() || !types.stripRef(t)->isConst || (v->flags & DF_Volatile))
        refuseOutsideItsFunction(v, at);
    }
    classTy = staticMemberClass(v, at, at, classTy);
    g = globalFor(v, at, classTy);
    if (sh.rebuilding)
      requestsNow.push_back(g); // (should the emission fail before a text names it)
  }
  if (isThreadLocalVariable(v))
    g = threadLocalAddress(g); // (this thread's)
  const Ty* t = classTy ? global.typeOfDeclIn(v, global.classArgsOf(classTy)) : global.typeOfDecl(v);
  if (!t || !t->isReference())
    return g;
  std::string p = newTemp();
  append(fn, "  ", p, " = load ptr, ptr ", g, "\n");
  return p;
}
