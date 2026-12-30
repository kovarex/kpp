// struct Emitter's members: functions' names and signatures; their declarations in Functions.hpp,
// part of the struct's body in Codegen/Emitter.hpp. A translation unit of its own since 2026-11-05
// (codegen.cpp split, stage 2), moved without a change.
#include "Emitter.hpp"

auto codegen::Emitter::functionName(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy) -> const std::string&
{
  NameKey key{f, classTy, args.pairs};
  if (auto known = functionNames.find(key); known != functionNames.end())
    if (known->second.checked == sh.debugGeneration || (args.empty() && (!classTy || classTy->args.empty())))
      return known->second.name;
  std::string name = computeFunctionName(f, args, classTy); // (which asks for other names)
  auto [it, isNew] = functionNames.try_emplace(std::move(key)); // (which takes the key only when it is new)
  if (!isNew && it->second.name != name)
  {
    retiredNames.push_back(functionNames.extract(it));
    it = functionNames.try_emplace(std::move(key)).first;
    isNew = true;
  }
  if (isNew)
    it->second.name = std::move(name);
  it->second.checked = sh.debugGeneration;
  return it->second.name;
}

auto codegen::Emitter::withSpecialisationArgs(std::string q, Decl* d) -> std::string
{
  // The arguments of the specialisation d is a member of (`Flag<true>::set` beside `Flag<false>::set`), and of each one around
  // d's class or enumeration: `Box<f32>::Inner::get` beside `Box<f64>::Inner::get`, `Box<T*>::Kind` beside Box's own Kind. Until
  // 2026-12-02 a class nested in a specialisation had the template's name alone, "Box::Inner::get" for both, a function (and a
  // static member's object) defined twice, which clang refused, and one function naming the enumerators of both enumerations.
  size_t end = q.size(); // where the part of the class at this level ends: q is its classes' names, then d's
  for (Decl* around = global.owningClass(d); around && (around->kind == NodeKind::ClassDecl || around->kind == NodeKind::EnumDecl); around = around->parent)
  {
    size_t pos = end == 0 ? std::string::npos : q.rfind("::", end - 1);
    if (pos == std::string::npos)
      break;
    end = pos;
    if (around->kind == NodeKind::ClassDecl && (around->flags & DF_Specialization))
      q.insert(pos, specialisationArgs(static_cast<ClassDecl*>(around)));
  }
  return q;
}

auto codegen::Emitter::specialisationArgs(ClassDecl* spec) -> std::string
{
  if (debuggerNamesNow)
    return spelledSpecialisationArgs(spec);
  {
    std::shared_lock lock(sh.specialisationsMutex);
    if (auto it = sh.specialisations.find(spec); it != sh.specialisations.end())
      return it->second;
  }
  std::string spelled = spelledSpecialisationArgs(spec);
  std::unique_lock lock(sh.specialisationsMutex);
  return sh.specialisations.try_emplace(spec, std::move(spelled)).first->second;
}

auto codegen::Emitter::spelledSpecialisationArgs(ClassDecl* spec) -> std::string
{
  // The specialisation's arguments in brackets, each as an instantiation takes it through the primary template's parameter: a
  // type, or a constant's value as an instance's name has it (`Traits<Kind::A>` is `Traits<(Kind)0>`, `Sum<1 + 2>` is
  // `Sum<3>`). Until 2026-12-05 a constant was spelled as the parser read it, an enumerator as its enumeration (`Traits<Kind>`)
  // and anything else by its first token (`Num<->` for Num<-1> and Num<-2>, `Sum<1>`), so that two specialisations' members
  // had one name: their static members and member functions were defined twice, which clang refused, and a member template's
  // instance, or the function of an enumeration's names, of one served both, silently (OpenTTD's CommandTraits<Commands::...>).
  // An argument not taken so is spelled as before, and the specialisation's number follows the brackets, as the type table
  // names its class (`Flag<int>/spec6c1f0e2a_7`): two specialisations' names are never one.
  const NamePart& last = spec->name.last();
  Decl* primary = global.primaryTemplateOf(spec);
  size_t count = primary ? primary->templateParams.size() : 0;
  auto* lastParam = count ? static_cast<TemplateParamDecl*>(primary->templateParams[count - 1]) : nullptr;
  TemplateArgs none, earlier; // (earlier: the arguments before, which a constant parameter's type may name)
  std::string spelled;
  bool numbered = false;
  for (size_t i = 0; i < last.templateArgs.size(); ++i)
  {
    Node* a = last.templateArgs[i];
    Decl* param = i < count ? primary->templateParams[i] : lastParam && lastParam->isPack ? lastParam : nullptr;
    const Ty* t = param ? global.templateArgumentIn(a, param, spec, none, &earlier) : nullptr;
    std::string one;
    if (t && t->isKnown())
    {
      one = irString(t);
      if (i < count && !static_cast<TemplateParamDecl*>(param)->isPack)
        earlier.pairs.push_back({param, t});
    }
    else
    {
      numbered = true;
      const Ty* written = nullptr;
      switch (a->kind)
      {
        case NodeKind::NamedType: case NodeKind::PointerType: case NodeKind::LRefType: case NodeKind::RRefType:
        case NodeKind::ConstType: case NodeKind::ArrayType: case NodeKind::FunctionType: case NodeKind::BuiltinType:
        case NodeKind::DecltypeType: case NodeKind::AutoType: case NodeKind::MemberPointerType:
          written = global.typeOfAst(static_cast<Type*>(a), spec);
          break;
        default: break;
      }
      if (written && written->isKnown())
        one = irString(written);
      else if (spec->file && spec->file->tokens && a->token < spec->file->tokens->size())
      {
        const Token& tok = (*spec->file->tokens)[a->token];
        one = std::string(spec->file->text.substr(tok.offset, tok.length));
      }
    }
    append(spelled, (spelled.empty() ? "" : ", "), one);
  }
  return "<" + spelled + ">" + (numbered ? "/spec" + numberInFile(spec) : std::string());
}

auto codegen::Emitter::computeFunctionName(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy) -> std::string
{
  // (a C header's asm label, FunctionDecl::asmLabel: the symbol itself, which LLVM's \01 keeps from
  // the target's prefix, as clang writes it: `__asm("_freopen")` links _freopen on macOS)
  if (global.isExternC(f) && f->asmLabel != UINT32_MAX)
    return "@\"\\01" + sym(f->asmLabel) + "\"";
  if (global.isExternC(f))
    return "@" + cSymbol(sym(f->name.last().symbol));
  // The global main (wmain): called by the generated @main (@wmain), which reports uncaught
  // exceptions. A namespace's main is a function like any other (tool::main), as in C++.
  if (f->name.parts.size() == 1 && !f->parent && (sym(f->name.parts[0].symbol) == "main" || sym(f->name.parts[0].symbol) == "wmain") && !global.owningClass(f))
    return "@kpp." + sym(f->name.parts[0].symbol);
  ArgsScope scope(*this, &args);
  const Ty* ft = declType(f);
  std::string q;
  // A conversion operator's own name is the type it converts to, as the IR names every type. Until 2026-12-23 it was the type's short name,
  // so `operator a::X` and `operator b::X` of one class were one function, `Both::operator X`: a class template's instance called whichever
  // was written first for both, with no message, and so did a release build; a debug build was "invalid redefinition of function" (spec
  // classes/conversion_operators_to_types_of_one_name_are_apart).
  std::string converts;
  if (Decl* owner = global.owningClass(f); owner && f->name.last().special == 3 && ft && ft->kind == TyKind::Function && ft->inner)
    converts = "::operator " + irString(ft->inner);
  if (classTy && !classTy->args.empty())
  {
    // Class path with the instantiation's arguments, then the member's own name.
    std::string full = qualifiedName(f);
    q = irString(classTy);
    size_t pos = full.rfind("::");
    q += !converts.empty() ? converts : pos == std::string::npos ? "::" + full : full.substr(pos);
  }
  else
  {
    q = converts.empty() ? qualifiedName(f) : qualifiedName(global.owningClass(f)) + "::operator";
    if (f->name.parts.size() > 1 && !global.owningClass(f))
    {
      // `int M::twice(int) {}` outside its namespace: the name the declaration in M has.
      std::string prefix;
      for (size_t i = 0; i + 1 < f->name.parts.size(); ++i)
        if (f->name.parts[i].symbol != UINT32_MAX)
          append(prefix, sym(f->name.parts[i].symbol), "::");
      size_t pos = q.rfind("::");
      std::string head = pos == std::string::npos ? "" : q.substr(0, pos + 2), tail = pos == std::string::npos ? q : q.substr(pos + 2);
      if (!prefix.empty() && head.find(prefix) == std::string::npos)
        q = head + prefix + tail;
    }
    q = withSpecialisationArgs(q, f);
    if (!converts.empty())
      q.replace(q.rfind("::"), std::string::npos, converts);
    if (Decl* owner = global.owningClass(f);
        owner && (owner->kind == NodeKind::ClassDecl || owner->kind == NodeKind::EnumDecl) && declaredInFunction(owner))
    {
      // A local class's member: the class as types print it (its function and place), with
      // the arguments of the function template instance it is in, then the member's own name;
      // two local classes named Visitor are two classes, and so is one in two instances.
      // A local enumeration's likewise (until 2026-12-23 not: symbolName).
      std::string instance;
      std::vector<std::string> printed;
      for (auto& [d, ty] : args.pairs)
        if (d && d->kind == NodeKind::TemplateParamDecl)
          printed.push_back(sym(static_cast<TemplateParamDecl*>(d)->name) + "=" + (ty ? irString(ty) : std::string("?")));
      std::sort(printed.begin(), printed.end());
      for (const std::string& p : printed)
        append(instance, (instance.empty() ? "<" : ", "), p);
      if (!instance.empty())
        instance += ">";
      size_t pos = q.rfind("::");
      const Ty* self = classTy ? classTy : owner->kind == NodeKind::EnumDecl ? types.enumType(owner) : types.classType(owner, {});
      q = irString(self) + instance + (!converts.empty() ? converts : pos == std::string::npos ? "::" + q : q.substr(pos));
    }
  }
  if (!f->templateParams.empty())
  {
    q += "<";
    for (size_t i = 0, written = 0; i < f->templateParams.size(); ++i)
    {
      const Ty* t = nullptr;
      for (auto& [d, ty] : args.pairs)
        if (d == f->templateParams[i])
          t = ty;
      std::string one = t ? irString(t) : std::string("?");
      if (one.empty() && debuggerNamesNow)
        continue; // (a debugger's name, debuggerFunctionName: an empty pack is nothing, with no comma before it)
      append(q, (written++ ? ", " : ""), one);
    }
    q += ">";
    if (!debuggerNamesNow)
      q += signatureMark(f);
  }
  else if ((f->flags & DF_Specialization) && f->isTemplate)
  {
    // `template<> Vector<String> splitWords(StringView)`: the explicit arguments, or the return
    // type when the parameter appears only there, tell the specialisations of one template apart.
    std::string spelled;
    for (Node* a : f->name.last().templateArgs)
    {
      const Ty* t = uint8_t(a->kind) <= uint8_t(NodeKind::PackType) ? global.typeOfAst(static_cast<Type*>(a), f) : nullptr;
      append(spelled, (spelled.empty() ? "" : ", "), (t && t->isKnown() ? irString(t) : std::string("?")));
    }
    if (spelled.empty() && ft && ft->kind == TyKind::Function && ft->inner)
      spelled = irString(ft->inner);
    append(q, "<", spelled, ">");
  }
  std::string params;
  for (size_t i = 0; ft && i < ft->args.size(); ++i)
    append(params, (i ? ", " : ""), irString(ft->args[i]));
  if (ft && ft->variadic)
    params += params.empty() ? "..." : ", ...";
  // A const method is a different function from its non-const overload, and one qualified && from its overload qualified &
  // (`which() &` beside `which() &&`), and one qualified & from one without, which their requires clauses tell apart.
  // (a literal operator's name, `operator""_km`, has quotes, which an LLVM name escapes)
  for (size_t at = 0; (at = q.find('"', at)) != std::string::npos; at += 3)
    q.replace(at, 1, "\\22");
  // A friend that its class defines is none of its members: one of them may have its name and its parameters, a static function or one whose
  // object the parameters do not show, as `Vec operator-(const Vec& other)` beside `friend Vec operator-(const Vec& a)`. (Until 2026-12-30 both
  // had one symbol: in a class template both calls ran the one that was emitted first, silently.)
  const bool hiddenFriend = (f->flags & DF_Friend) && (f->flags & DF_Static) && !debuggerNamesNow;
  return "@\"" + q + "(" + params + ")" + qualifiersOf(f) + (hiddenFriend ? " friend" : "") + "\"";
}

auto codegen::Emitter::signatureMark(FunctionDecl* f) -> const std::string&
{
  Shared::SignatureMarkShard& shard = sh.signatureMarkShards[(reinterpret_cast<uintptr_t>(f) * 0x9E3779B97F4A7C15ull) >> 60];
  {
    std::shared_lock lock(shard.mutex);
    if (auto it = shard.marks.find(f); it != shard.marks.end() && it->second.of == sh.debugGeneration)
      return it->second.text;
  }
  char buf[24] = "";
  if (const uint64_t mark = global.signatureMark(f))
    snprintf(buf, sizeof buf, "#%llx", (unsigned long long)mark);
  std::unique_lock lock(shard.mutex);
  Shared::SignatureMark& kept = shard.marks[f];
  if (kept.of != sh.debugGeneration) // (else another emitter told it meanwhile: the same)
    kept = {sh.debugGeneration, buf};
  return kept.text;
}

auto codegen::Emitter::qualifiersOf(const FunctionDecl* f) -> std::string
{
  if (f->flags & DF_Static)
    return {};
  std::string q = (f->flags & DF_Const) ? " const" : "";
  if (f->flags & DF_Volatile)
    q += " volatile";
  if (f->refQualifier != FunctionDecl::RefQualifier::None)
    q += f->refQualifier == FunctionDecl::RefQualifier::RValue ? " &&" : " &";
  return q;
}

auto codegen::Emitter::cSymbol(const std::string& name) -> std::string
{
  if (!sh.target.mac())
    return name;
  // macOS's headers give some C functions another symbol (an asm label): with 64-bit inodes on x86-64,
  // the struct stat and dirent functions' `$INODE64` ones (the plain ones fill the old, smaller
  // structs: a silent wrong layout), and on both the conforming `$DARWIN_EXTSN` fopen, fdopen, popen and
  // realpath (sys/cdefs.h's __DARWIN_INODE64, __DARWIN_ALIAS_I, __DARWIN_EXTSN). A name named wrongly
  // here is an undefined symbol at the link, never another function. (M6 imports the SDK's labels.)
  static const char* const inode64[] = {"stat", "lstat", "fstat", "fstatat", "statfs", "fstatfs", "getfsstat", "opendir", "fdopendir", "readdir",
                                        "readdir_r", "rewinddir", "seekdir", "telldir", "scandir", "alphasort", "glob", "globfree"};
  static const char* const extension[] = {"fopen", "fdopen", "popen", "realpath"};
  for (const char* e : extension)
    if (name == e)
      return name + "$DARWIN_EXTSN";
  if (!sh.target.arm64())
    for (const char* i : inode64)
      if (name == i)
        return name + "$INODE64";
  return name;
}

auto codegen::Emitter::displayFunctionName(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy) -> std::string
{
  ArgsScope scope(*this, &args);
  auto spell = [&](const Ty* t) { return t ? types.toString(t, &symbols) : std::string("?"); };
  std::string q;
  Decl* owner = global.owningClass(f);
  if (global.isExternC(f))
    q = sym(f->name.last().symbol);
  else if (owner && owner->kind == NodeKind::ClassDecl)
  {
    // A member: its class as types print it (an instance's arguments, a local class's place),
    // then the member's own name.
    std::string full = qualifiedName(f);
    size_t pos = full.rfind("::");
    q = spell(classTy ? classTy : types.classType(owner, {})) + (pos == std::string::npos ? "::" + full : full.substr(pos));
  }
  else
  {
    q = writtenName(f);
    if (f->name.parts.size() > 1)
    {
      // `int M::twice(int) {}` outside its namespace: the name the declaration in M has.
      std::string prefix;
      for (size_t i = 0; i + 1 < f->name.parts.size(); ++i)
        if (f->name.parts[i].symbol != UINT32_MAX)
          append(prefix, sym(f->name.parts[i].symbol), "::");
      size_t pos = q.rfind("::");
      std::string head = pos == std::string::npos ? "" : q.substr(0, pos + 2), tail = pos == std::string::npos ? q : q.substr(pos + 2);
      if (!prefix.empty() && head.find(prefix) == std::string::npos)
        q = head + prefix + tail;
    }
    q = withSpecialisationArgs(q, f);
  }
  if (!f->templateParams.empty())
  {
    q += "<";
    for (size_t i = 0; i < f->templateParams.size(); ++i)
    {
      const Ty* t = nullptr;
      for (auto& [d, ty] : args.pairs)
        if (d == f->templateParams[i])
          t = ty;
      append(q, (i ? ", " : ""), spell(t));
    }
    q += ">";
  }
  else if ((f->flags & DF_Specialization) && f->isTemplate)
  {
    // (an explicit specialisation's arguments, as computeFunctionName tells them apart)
    std::string spelled;
    for (Node* a : f->name.last().templateArgs)
    {
      const Ty* t = uint8_t(a->kind) <= uint8_t(NodeKind::PackType) ? global.typeOfAst(static_cast<Type*>(a), f) : nullptr;
      append(spelled, (spelled.empty() ? "" : ", "), (t && t->isKnown() ? spell(t) : std::string("?")));
    }
    if (spelled.empty())
      if (const Ty* ft = declType(f); ft && ft->kind == TyKind::Function && ft->inner)
        spelled = spell(ft->inner);
    append(q, "<", spelled, ">");
  }
  const Ty* ft = declType(f);
  std::string params;
  for (size_t i = 0; ft && i < ft->args.size(); ++i)
    append(params, (i ? ", " : ""), spell(ft->args[i]));
  return q + "(" + params + ")" + qualifiersOf(f);
}

auto codegen::Emitter::lambdaSignatureOf(const Ty* callTy, Node* at) -> Signature
{
  Signature s;
  const Ty* ret = callTy->inner ? callTy->inner : types.voidType();
  if (!ret->isKnown())
    ret = types.pointer(types.voidType());
  s.hasThis = true;
  s.paramTypes.push_back("ptr");
  s.paramTys.push_back(nullptr);
  if (returnsInMemory(ret))
  {
    s.hasSret = true;
    s.paramTypes.push_back("ptr");
    s.paramTys.push_back(nullptr);
  }
  for (const Ty* pt : callTy->args)
  {
    s.paramTypes.push_back(parameterType(pt, at));
    s.paramTys.push_back(pt);
  }
  s.returnType = s.hasSret ? "void" : ret->isReference() ? "ptr" : llType(ret, at);
  withObjectAttributes(s, ret, at);
  return s;
}

auto codegen::Emitter::withObjectAttributes(Signature& s, const Ty* ret, Node* at) -> void
{
  s.attributes.assign(s.paramTypes.size(), std::string());
  bool any = false;
  for (size_t i = 0; i < s.paramTypes.size(); ++i)
  {
    bool slot = s.hasSret && i == (s.hasThis ? 1u : 0u);
    s.attributes[i] = slot ? objectParameterAttributes(ret, false, at) : objectParameterAttributes(s.paramTys[i], true, at);
    any = any || !s.attributes[i].empty();
  }
  if (!any)
    s.attributes.clear();
}

auto codegen::Emitter::declarationText(const Signature& s, const std::string& name) -> std::string
{
  std::string text = "declare" + std::string(s.resultExtension) + " " + s.returnType + " " + name + "(";
  for (size_t i = 0; i < s.paramTypes.size(); ++i)
    text += (i ? ", " : "") + s.paramTypes[i] + s.attributesOf(i);
  if (s.variadic)
    text += s.paramTypes.empty() ? "..." : ", ...";
  return text + ")";
}

auto codegen::Emitter::recordRequestDeclaration(const std::string& name, std::string declaration) -> void
{
  std::lock_guard lock(sh.definitionsMutex);
  sh.requestDeclarations.emplace(name, std::move(declaration));
}
