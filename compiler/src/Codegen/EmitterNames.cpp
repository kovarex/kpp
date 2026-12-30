// struct Emitter's members: names and IR types; their declarations in EmitterNames.hpp, part of the
// struct's body in Codegen/Emitter.hpp. A translation unit of its own since 2026-11-05 (codegen.cpp
// split, stage 2), moved without a change.
#include "Emitter.hpp"

auto codegen::Emitter::qualifiedName(Decl* d) -> const std::string&
{
  auto it = qualifiedNames.find(d);
  if (it == qualifiedNames.end())
    it = qualifiedNames.emplace(d, global.qualifiedName(d)).first;
  return it->second;
}

auto codegen::Emitter::shownVariable(VariableDecl* v, const Ty* classTy) -> std::string
{
  std::string shown = classTy ? types.toString(classTy, &symbols) + "::" + sym(v->name.last().symbol) : writtenName(v);
  if (v->templateParams.empty() || v->name.last().hasTemplateArgs || !currentArgs)
    return shown;
  // (the instance of a variable template being defined, under its arguments: `counter<int32>`)
  std::string args;
  for (const auto& [param, type] : currentArgs->pairs)
    if (std::find(v->templateParams.begin(), v->templateParams.end(), param) != v->templateParams.end())
      append(args, args.empty() ? "" : ", ", types.toString(type, &symbols));
  return args.empty() ? shown : shown + "<" + args + ">";
}

auto codegen::Emitter::declaredInFunction(const Decl* d) -> bool
{
  for (const Decl* p = d ? d->parent : nullptr; p; p = p->parent)
    if (p->kind == NodeKind::FunctionDecl)
      return true;
  return false;
}

auto codegen::Emitter::localName(const VariableDecl* v) -> std::string
{
  // The function at file or class level, and the number of the constant there, tell it from any other of its name; the marks of what
  // is around it, as in a local class's name, from its copies in another instance and for another element. Until 2026-12-25 it had its
  // name alone: `constexpr Point at{1, 2};` and `constexpr Point at{3, 4};` of two functions, each read by a lambda that does not
  // capture it, were refused as two definitions of one name, and in a fold's lambda the first element's was read for each, SILENT
  // (specs language/constants_of_one_name_that_lambdas_read_are_apart, templates/constant_that_a_lambda_reads_in_a_fold_is_each_element_s).
  std::string marks;
  const Decl* function = nullptr;
  for (const Decl* d = v; d; d = d->parent)
  {
    if (d->elementMark)
      append(marks, "#e", std::to_string(d->elementMark));
    if (d->kind != NodeKind::FunctionDecl)
      continue;
    function = d;
    if (const uint64_t instance = static_cast<const FunctionDecl*>(d)->instanceMark)
    {
      char text[24];
      snprintf(text, sizeof text, "#%llx", (unsigned long long)instance);
      marks += text;
    }
  }
  return qualifiedName(const_cast<Decl*>(function)) + "::" + (v->name.empty() ? std::string("[bindings]") : sym(v->name.last().symbol)) + marks + "@" +
         numberInFile(v);
}

auto codegen::Emitter::symbolName(Decl* d) -> std::string
{
  if (d->kind == NodeKind::VariableDecl && isAutomaticLocal(d))
    return localName(static_cast<VariableDecl*>(d));
  // Until 2026-12-23 its path alone: str(), isValid() and `values` of the enumerations named Mode that two functions declare were
  // one function and one array for both, the first one's, silently: `Mode::Fast.str()` was "On" or "?" (specs
  // kpp/local_enumerations_of_one_name_are_apart, kpp/local_classes_static_members_of_one_name_are_apart).
  Decl* type = d->kind == NodeKind::EnumDecl ? d : global.owningClass(d);
  if (!type || !declaredInFunction(type))
    return withSpecialisationArgs(qualifiedName(d), d);
  const std::string printed = irString(type->kind == NodeKind::EnumDecl ? types.enumType(type) : types.classType(type, {}));
  if (type == d)
    return printed;
  const std::string& path = qualifiedName(d);
  const size_t pos = path.rfind("::");
  return printed + (pos == std::string::npos ? "::" + path : path.substr(pos));
}

auto codegen::Emitter::llType(const Ty* t, Node* at) -> std::string
{
  if (!t)
    unsupported(at, "an expression without a type");
  switch (t->kind)
  {
    case TyKind::Void: return "void";
    case TyKind::Bool: return "i1";
    case TyKind::Char: case TyKind::Int: return "i" + std::to_string(t->bits);
    case TyKind::Float: return t->bits == 32 ? "float" : "double";
    case TyKind::Nullptr: case TyKind::Pointer: case TyKind::LRef: case TyKind::RRef: case TyKind::Function:
      return "ptr";
    // A function (`{ ptr, i32 }` with the adjustment of `this` where the class has a base at an
    // offset: memberFunctionPointerAdjusts), or a data member's offset within its class (an i32 in
    // MSVC's ABI, an i64 in Itanium's: memberOffsetType).
    case TyKind::MemberPointer:
      return t->inner && t->inner->kind == TyKind::Function ? (memberFunctionPointerAdjusts(t, at) ? "{ ptr, i32 }" : "ptr") : memberOffsetType();
    case TyKind::Lambda: return t->decl ? closureStructName(t) : "ptr";
    case TyKind::Array:
      return "[" + std::to_string(t->count) + " x " + llType(t->inner, at) + "]";
    case TyKind::Vector:
      return "<" + std::to_string(t->count) + " x " + llType(t->inner, at) + ">";
    case TyKind::Class: return structFor(t, at).name;
    case TyKind::Enum: return llType(enumUnderlying(t), at);
    default:
      // `ParamTypeHelper<Owner, PassByValue>::ParamType` with PassByValue no constant the checker could evaluate: which of
      // the template's classes has the member is not known (the resolver's convertType), never the primary's.
      for (const Ty* q = t; q && q->kind == TyKind::DependentMember; q = q->inner)
        if (const Ty* c = q->inner; c && c->kind == TyKind::Class && c->decl && (c->decl->attributes & ATTR_Specialized))
          for (size_t i = 0; i < c->args.size(); ++i)
            if (!c->args[i] || !c->args[i]->isKnown())
            {
              Span<Decl*> params = c->decl->templateParams;
              auto* p = i < params.size() ? static_cast<TemplateParamDecl*>(params[i]) : nullptr;
              std::string which = p && p->name != UINT32_MAX ? "the argument for " + sym(p->name) : "argument " + std::to_string(i + 1);
              std::string name = c->decl->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(c->decl)->name.empty() ? sym(static_cast<ClassDecl*>(c->decl)->name.last().symbol) : "?";
              // (said by the checker already where a function's signature names it: Walker::checkUndecidedMember)
              bool shown = !(at && at->kind == NodeKind::FunctionDecl && global.checkerErrorIn(static_cast<FunctionDecl*>(at)));
              fail(at, "the type " + types.toString(t, &symbols) + ": " + which + ", which picks among " + name + "'s specializations, is " +
                           (p && p->isType ? "a type the compiler could not resolve" : "a constant the compiler could not evaluate"), shown);
            }
      // (an `auto` result is not known where the checker reported an error in the function)
      unsupported(at, "the type " + types.toString(t, &symbols) + (t->kind == TyKind::Pack ? " (a parameter pack)" : t->kind == TyKind::Param ? " (a template parameter)" : "") +
                        (at ? std::string(" of ") + nodeKindName(at->kind) : std::string()),
                  !followsUndeclared(t) && !(t->kind == TyKind::Auto && at && at->kind == NodeKind::FunctionDecl && global.checkerErrorIn(static_cast<FunctionDecl*>(at))));
  }
}

auto codegen::Emitter::enumUnderlying(const Ty* t) -> const Ty*
{
  // Of the instance it is read as (`template<class T> struct S { enum : T { a }; };`), the one this
  // template's code is emitted for when it is named by its parameters.
  t = withCurrentArgs(types.unqualified(t));
  const Ty* u = global.underlyingOf(t);
  if (u && u->isKnown() && !types.isDependent(u))
    return u; // (written, or off Windows wider than int: `enum { big = 0x100000000 };`)
  Decl* def = global.definitionOf(t->decl);
  auto* e = static_cast<EnumDecl*>(def ? def : t->decl);
  if (e->underlying)
    unsupported(e, "an enumeration whose underlying type is a template parameter, outside an instance"); // (never int: its size and range are the argument's)
  return types.intType(32);
}

auto codegen::Emitter::enumUnderlying(Decl* d) -> const Ty*
{
  return enumUnderlying(types.enumType(d));
}

auto codegen::Emitter::storeZero(const Ty* t, const std::string& addr, Node* at) -> void
{
  // A kpp enum with constructors: a value kpp would make zero, its default constructor makes (kovarex, 2026-11-11: `Dir d;`,
  // a member, an element, `new Dir`, a typed union's alternative).
  if (t->kind == TyKind::Enum && global.enumWithConstructors(t))
  {
    constructEnum(addr, t, {}, at);
    return;
  }
  // An empty class has no state to clear, and as a base it may have no bytes of its own (laid
  // out with no size: its byte would be the next member's, or past the object).
  if (isClass(t) && structFor(t, at).empty)
    return;
  // A pointer to a data member is -1 when null (MSVC's, as Values.cpp's convert makes one from nullptr): zero bytes
  // are one to the first member. So value-initialization stores -1 there, and in an object holding one after its zero
  // bytes (storeNullMemberPointers). Until 2026-12-01 `Data d{};`, `Data()`, a member left to its zero, `Holder{}`
  // and the elements after an array's initializers pointed at the first member, silently.
  if (isDataMemberPointer(t))
  {
    append(fn, "  store ", memberOffsetType(), " -1, ptr ", addr, "\n");
    return;
  }
  std::string ty = llType(t, at);
  if (ty[0] == '%' || ty[0] == '[' || ty.compare(0, 2, "<{") == 0)
  {
    zeroBytes(addr, sizeOf(t, at));
    if (holdsDataMemberPointer(t, at))
      storeNullMemberPointers(t, addr, at);
    return;
  }
  fn += "  store " + ty + " zeroinitializer, ptr " + addr + alignedAccess(addr, t, at) + "\n";
}

auto codegen::Emitter::zeroBytes(const std::string& addr, uint64_t size) -> void
{
  // (align 1: what addr is aligned to is not known here, and x86-64 and arm64 store to any address as fast)
  if (!sh.optimize && size <= 32)
  {
    uint64_t at = 0;
    for (uint64_t piece = 8; piece; piece /= 2)
      for (; size - at >= piece; at += piece)
      {
        std::string to = at ? newTemp() : addr;
        if (at)
          append(fn, "  ", to, " = getelementptr inbounds i8, ptr ", addr, ", i64 ", decimal(at), "\n");
        append(fn, "  store i", decimal(piece * 8), " 0, ptr ", to, ", align 1\n");
      }
    return;
  }
  if (declaredNames.claim("@llvm.memset.p0.i64"))
    decls += "declare void @llvm.memset.p0.i64(ptr, i8, i64, i1)\n";
  append(fn, "  call void @llvm.memset.p0.i64(ptr ", addr, ", i8 0, i64 ", decimal(size), ", i1 false)\n");
}

auto codegen::Emitter::isDataMemberPointer(const Ty* t) -> bool
{
  t = t ? types.unqualified(t) : nullptr;
  return t && t->kind == TyKind::MemberPointer && !(t->inner && t->inner->kind == TyKind::Function);
}

auto codegen::Emitter::holdsDataMemberPointer(const Ty* t, Node* at) -> bool
{
  t = t ? types.unqualified(t) : nullptr;
  if (!t)
    return false;
  if (isDataMemberPointer(t))
    return true;
  if (t->kind == TyKind::Array)
    return t->count && t->inner && holdsDataMemberPointer(t->inner, at);
  if (!isClass(t))
    return false;
  if (auto known = dataMemberPointerHolders.find(t); known != dataMemberPointerHolders.end())
    return known->second;
  dataMemberPointerHolders[t] = false; // (no class holds itself)
  bool holds = false;
  for (const Ty* part : zeroedParts(t, at))
    holds = holds || holdsDataMemberPointer(part, at);
  dataMemberPointerHolders[t] = holds;
  return holds;
}

auto codegen::Emitter::zeroedParts(const Ty* t, Node* at) -> std::vector<const Ty*>
{
  // A union's first member is the one its zero-initialization makes ([dcl.init] 6.4), at its start.
  StructInfo& info = structFor(t, at);
  if (info.isUnion)
  {
    const Ty* first = info.fieldDecls.empty() ? nullptr : declType(info.fieldDecls[0]);
    return first && first->isKnown() && !types.isDependent(first) ? std::vector<const Ty*>{first} : std::vector<const Ty*>{};
  }
  std::vector<const Ty*> parts(info.fieldTypes.size(), nullptr);
  for (size_t i = 0; i < parts.size(); ++i)
    if (!(i < info.zeroSize.size() && info.zeroSize[i]))
      parts[i] = info.fieldTypes[i]; // (an empty base has no storage)
  return parts;
}

auto codegen::Emitter::storeNullMemberPointers(const Ty* t, const std::string& addr, Node* at) -> void
{
  t = types.unqualified(t);
  if (isDataMemberPointer(t))
  {
    append(fn, "  store ", memberOffsetType(), " -1, ptr ", addr, "\n");
    return;
  }
  if (t->kind == TyKind::Array)
  {
    std::string element = llType(t->inner, at);
    auto clearElement = [&](const std::string& index) {
      std::string e = newTemp();
      append(fn, "  ", e, " = getelementptr inbounds ", element, ", ptr ", addr, ", i64 ", index, "\n");
      storeNullMemberPointers(t->inner, e, at);
    };
    if (t->count <= 8)
    {
      for (uint32_t i = 0; i < t->count; ++i)
        clearElement(std::to_string(i));
      return;
    }
    std::string slot = "%v" + std::to_string(temp++);
    append(allocas, "  ", slot, " = alloca i64\n");
    append(fn, "  store i64 0, ptr ", slot, "\n");
    std::string loopL = newLabel("nullmembers.loop"), bodyL = newLabel("nullmembers.body"), endL = newLabel("nullmembers.end");
    emitBranch(loopL);
    startBlock(loopL);
    std::string index = newTemp(), done = newTemp();
    append(fn, "  ", index, " = load i64, ptr ", slot, "\n");
    append(fn, "  ", done, " = icmp eq i64 ", index, ", ", decimal(t->count), "\n");
    append(fn, "  br i1 ", done, ", label %", endL, ", label %", bodyL, "\n");
    startBlock(bodyL);
    clearElement(index);
    std::string next = newTemp();
    append(fn, "  ", next, " = add i64 ", index, ", 1\n");
    append(fn, "  store i64 ", next, ", ptr ", slot, "\n");
    emitBranch(loopL);
    startBlock(endL);
    return;
  }
  if (!isClass(t))
    return;
  std::vector<const Ty*> parts = zeroedParts(t, at);
  std::string name = structFor(t, at).name;
  bool isUnion = structFor(t, at).isUnion;
  for (size_t i = 0; i < parts.size(); ++i)
    if (parts[i] && holdsDataMemberPointer(parts[i], at))
      storeNullMemberPointers(parts[i], isUnion ? addr : gep(name, addr, uint32_t(i)), at);
}

auto codegen::Emitter::copyBytes(const std::string& dst, const std::string& src, const Ty* t, Node* at) -> void
{
  std::string ty = llType(t, at);
  if (ty[0] == '%' || ty[0] == '[' || ty.compare(0, 2, "<{") == 0)
  {
    if (declaredNames.claim("@llvm.memcpy.p0.p0.i64"))
      decls += "declare void @llvm.memcpy.p0.p0.i64(ptr, ptr, i64, i1)\n";
    append(fn, "  call void @llvm.memcpy.p0.p0.i64(ptr ", dst, ", ptr ", src, ", i64 ", decimal(sizeOf(t, at)), ", i1 false)\n");
    return;
  }
  std::string v = newTemp();
  append(fn, "  ", v, " = load ", ty, ", ptr ", src, "\n");
  append(fn, "  store ", ty, " ", v, ", ptr ", dst, "\n");
}
