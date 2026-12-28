// struct Emitter's members: instantiation requests, the functions a call uses, inlining and calls;
// their declarations in Calls.hpp, part of the struct's body in Codegen/Emitter.hpp. A translation
// unit of its own since 2026-11-05 (codegen.cpp split, stage 2), moved without a change.
#include <array>
#include <functional>
#include <map>
#include <set>
#include "Emitter.hpp"

auto codegen::Emitter::noteFailedRequests(const std::string& by, std::initializer_list<const std::string*> texts) -> void
{
  for (std::string& name : requestsNow)
    failedRequests.push_back({by, std::move(name)});
  requestsNow.clear();
  // (what its text named until it failed: a constant, a static member, a helper, and in a build from scratch, which notes no request,
  // the functions)
  for (const std::string* text : texts)
    irNamesIn(*text, [&](size_t at, size_t length) { failedRequests.push_back({by, text->substr(at, length)}); });
  if (texts.size())
    for (const Ty* t : layoutsNow)
      failedLayouts.push_back({by, t});
}

auto codegen::Emitter::noteRequest(const std::string& name) -> void
{
  if (sh.rebuilding)
    requestsNow.push_back(name);
  auto [it, first] = levelRequests.try_emplace(name);
  if (dataNow)
  {
    std::string by = dataContext(*dataNow);
    if (first || by < it->second.by)
      it->second = {by, currentDepth + 1, by, nullptr, 0, 0u, nullptr};
    return;
  }
  if (!first && !(currentFunctionName < it->second.by))
    return;
  // Where it was asked, for an error's note: the statement being emitted (asked before the body's first,
  // by a constructor's initializers or a parameter's: the declaration).
  Node* at = requestingStatement;
  ParsedFile* file = requestingFile;
  if (!at && currentFunction && currentFunction->file == currentFile)
    at = currentFunction, file = currentFile;
  uint32_t offset = 0;
  if (at && file && file->tokens && at->token < file->tokens->size())
    offset = (*file->tokens)[at->token].offset;
  else
    file = nullptr;
  it->second = {currentFunctionName, currentDepth + 1, currentContext, file, offset, file ? uint32_t(file->edits.size()) : 0u, currentChain};
}

auto codegen::Emitter::claimInstantiation(const std::string& name) -> bool
{
  noteRequest(name);
  lastUseInstantiates = true;
  return requested.claim(name);
}

auto codegen::Emitter::reportTooDeep(const Instantiation& item) -> void
{
  auto shortened = [](const std::string& s) { return s.size() <= 300 ? s : s.substr(0, 300) + "..."; };
  currentFile = item.f->file;
  error(item.f, "template instantiations nested more than " + std::to_string(maxInstantiationDepth) + " deep: " + shortened(item.name) +
                    " requested by " + shortened(item.requestedBy));
}

auto codegen::Emitter::noteRequestDeclaration(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, const std::string& name) -> void
{
  if (!recordingRequests())
    return;
  const TemplateArgs* savedArgs = currentArgs;
  const Ty* savedClassTy = currentClassTy;
  ParsedFile* savedFile = currentFile;
  std::string declaration;
  withoutFailing([&]
  {
    currentFile = f->file;
    currentArgs = args.empty() ? nullptr : &args;
    currentClassTy = classTy;
    if (!currentClassTy)
      if (Decl* cls = global.owningClass(f))
        currentClassTy = cls->kind == NodeKind::EnumDecl ? types.enumType(cls) : canonicalClass(types.classType(cls, {}), f);
    Signature s = signatureOf(f);
    // (a C header's inline function that takes or returns a struct by value: until 2026-12-23 its declaration had kpp's pointer
    // to a copy, its definition the registers, and each build of several modules ended by the pieces' check)
    if (const Ty* ret = withCurrentArgs(declType(f)->inner); isCFunction(f) && cStructsByValue(s, ret, f))
      s = cDefinitionSignature(s, ret, f);
    declaration = declarationText(s, name);
  });
  currentArgs = savedArgs;
  currentClassTy = savedClassTy;
  currentFile = savedFile;
  if (!declaration.empty())
    recordRequestDeclaration(name, std::move(declaration));
}

auto codegen::Emitter::queueInstantiation(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, const std::string& name, std::string spelled) -> void
{
  noteRequestDeclaration(f, args, classTy, name);
  // In the module its name hashes to: spread evenly, and the same module whoever asks first (the
  // first requester's module piled most of the library's instantiations into one module that
  // clang then took 7 s at -O0 and 224 s at -O2 on, alone).
  unsigned module = moduleCount <= 1 ? 0 : sh.homeModule(name);
  worklist.push_back({f, args, classTy, module, currentFunctionName, name, currentDepth + 1, currentContext, nullptr, std::move(spelled)});
}

auto codegen::Emitter::holdsUnknown(const Ty* t, int depth) -> bool
{
  if (!t || depth > 16)
    return false;
  if (!t->isKnown() || (t->kind == TyKind::Class && t->decl && (t->decl->attributes & ATTR_Draft)))
    return true;
  return holdsUnknown(t->inner, depth + 1) || std::any_of(t->args.begin(), t->args.end(), [&](const Ty* a) { return holdsUnknown(a, depth + 1); });
}

auto codegen::Emitter::unknownArgument(const Ty* t, int depth) -> std::string
{
  if (!t || !t->isKnown() || depth > 16)
    return {};
  // (the innermost class says it: Box's argument, of `Of<Box<held>>`)
  if (std::string inside = unknownArgument(t->inner, depth + 1); !inside.empty())
    return inside;
  for (const Ty* a : t->args)
    if (std::string inside = unknownArgument(a, depth + 1); !inside.empty())
      return inside;
  if (t->kind != TyKind::Class || !t->decl)
    return {};
  Span<Decl*> params = instanceParamsOf(t->decl);
  for (size_t i = 0; i < t->args.size(); ++i)
    if (holdsUnknown(t->args[i]))
    {
      auto* p = i < params.size() ? static_cast<TemplateParamDecl*>(params[i]) : nullptr;
      return (p && p->name != UINT32_MAX ? "the argument for " + sym(p->name) : "argument " + std::to_string(i + 1)) + " of " + writtenName(t->decl) +
             (p && p->isType ? " is a type the compiler could not resolve" : " is a constant the compiler could not evaluate");
    }
  return {};
}

auto codegen::Emitter::noteTaken(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, const std::string& name, std::string spelled) -> void
{
  askedTaken.push_back({f, args, classTy, moduleCount <= 1 ? 0 : sh.homeModule(name), currentFunctionName, name, currentDepth + 1, currentContext,
                        nullptr, std::move(spelled)});
}

auto codegen::Emitter::notAnInstance(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy) -> std::string
{
  // (A constant argument is its value: `ZeroHandling::KeepZeros`, whose enum is a class template's
  // own, names the instance as 0.)
  auto usable = [&](const Ty* t) {
    return t && (t->kind == TyKind::Value ? t->inner && !holdsUnknown(t->inner) : !types.isDependent(t) && !holdsUnknown(t));
  };
  auto boundTo = [&](Decl* p) -> const Ty* {
    for (auto& [d, t] : args.pairs)
      if (d == p)
        return t;
    return nullptr;
  };
  for (Decl* p : f->templateParams)
  {
    const Ty* t = boundTo(p);
    std::string which = sym(static_cast<TemplateParamDecl*>(p)->name);
    if (!static_cast<TemplateParamDecl*>(p)->isPack)
    {
      if (!usable(t))
        return "the function template " + writtenName(f) + " without its argument " + which + (t ? " (" + types.toString(t, &symbols) + ")" : std::string());
      continue;
    }
    // (an element of a pack: until 2026-12-23 `next<i32, held>()` and `next<i32, other>()` of a `template<typename T, auto... Fs>
    // i32 next()` whose body does not use Fs were one instance, silently, where the compiler could evaluate neither constant)
    if (t && t->kind == TyKind::Pack)
      for (size_t i = 0; i < t->args.size(); ++i)
        if (!usable(t->args[i]))
          return "the function template " + writtenName(f) + " without element " + std::to_string(i + 1) + " of its argument " + which +
                 (t->args[i] ? " (" + types.toString(t->args[i], &symbols) + ")" : std::string());
  }
  if (classTy && !usable(classTy))
    return writtenName(f) + " of " + types.toString(classTy, &symbols) + ", a class not instantiated";
  if (!classTy)
    if (Decl* owner = global.owningClass(f); owner && owner->kind == NodeKind::ClassDecl && !(owner->flags & DF_Specialization))
      for (Decl* p : owner->templateParams)
        if (!usable(boundTo(p)))
          return writtenName(f) + " of the class template " + writtenName(owner) + " without its argument " + sym(static_cast<TemplateParamDecl*>(p)->name);
  return {};
}

// Whether a C declaration's type is C's long double or holds it (through a pointer, a reference, an
// array, const, a typedef, a kpp alias or a function pointer's signature): kpp's long double is double,
// so off Windows, where C's is x87's 80 bits in 16 bytes, the two are different types.
static bool namesCLongDouble(const Type* t, int depth = 0)
{
  if (!t || depth > 32)
    return false;
  switch (t->kind)
  {
    case NodeKind::BuiltinType:
      return static_cast<const BuiltinType*>(t)->keyword == Kw::double_ && static_cast<const BuiltinType*>(t)->longCount > 0;
    case NodeKind::PointerType:
      return namesCLongDouble(static_cast<const PointerType*>(t)->pointee, depth + 1);
    case NodeKind::LRefType:
      return namesCLongDouble(static_cast<const LRefType*>(t)->referenced, depth + 1);
    case NodeKind::RRefType:
      return namesCLongDouble(static_cast<const RRefType*>(t)->referenced, depth + 1);
    case NodeKind::ConstType:
      return namesCLongDouble(static_cast<const ConstType*>(t)->inner, depth + 1);
    case NodeKind::ArrayType:
      return namesCLongDouble(static_cast<const ArrayType*>(t)->element, depth + 1);
    case NodeKind::NamedType:
    {
      const Decl* d = static_cast<const NamedType*>(t)->resolved;
      if (d && d->kind == NodeKind::UsingAliasDecl) // (`using real = long double;` in a kpp declaration)
        return d->templateParams.empty() && namesCLongDouble(static_cast<const UsingAliasDecl*>(d)->type, depth + 1);
      return d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef) && namesCLongDouble(static_cast<const VariableDecl*>(d)->type, depth + 1);
    }
    case NodeKind::FunctionType:
    {
      auto* ft = static_cast<const FunctionType*>(t);
      if (namesCLongDouble(ft->result, depth + 1))
        return true;
      for (const Decl* p : ft->params)
        if (p && p->kind == NodeKind::ParamDecl && namesCLongDouble(static_cast<const ParamDecl*>(p)->type, depth + 1))
          return true;
      return false;
    }
    default:
      return false;
  }
}

auto codegen::Emitter::cLongDoubleHere() -> std::string
{
  return std::string("C's long double is ") + (sh.target.arm64() ? "128 bits" : "x87's 80 bits") + " on " + sh.target.name +
         ", kpp's is double (design.md, \"Targets and hosts\")";
}

auto codegen::Emitter::definedInKpp(FunctionDecl* f, const TemplateArgs& args) -> bool
{
  Decl* d = global.definitionOf(f, args);
  return d && d->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(d)->body && !(d->file && d->file->isImported);
}

auto codegen::Emitter::callMayThrow(FunctionDecl* f, const TemplateArgs& args, bool indirect) -> bool
{
  if (global.isExternC(f) && !definedInKpp(f, args))
    return false;
  if (indirect)
    return true;
  // The definition kpp emits for it, with the specifier as emittingNoexcept reads it there: a body of
  // its own (a defaulted function has none: its members' operations throw through it), no destructor
  // (which goes by its class, destructionMayThrow, where it is called), and `noexcept` with no
  // condition: a condition is evaluated for the instance's own copy of the function when that is
  // emitted, and only a specifier both readings must agree on makes a call plain here.
  Decl* d = global.definitionOf(f, args);
  if (!d || d->kind != NodeKind::FunctionDecl || (d->file && d->file->isImported))
    return true;
  auto* definition = static_cast<FunctionDecl*>(d);
  return !(definition->body && !(definition->flags & DF_Destructor) && (definition->flags & DF_Noexcept) && !definition->noexceptCondition);
}

auto codegen::Emitter::cReturnsTwice(const FunctionDecl* f) -> bool
{
  return isCFunction(f) && (f->returnsTwice || returnsTwice(sym(f->name.last().symbol)));
}

auto codegen::Emitter::takesCallersFrame(const FunctionDecl* f) -> bool
{
  return sh.target.windows() && isCFunction(f) && cReturnsTwice(f) && f->params.size() == 1 && !(f->flags & DF_Variadic);
}

auto codegen::Emitter::callersFrame() -> std::string
{
  if (declaredNames.claim("@llvm.frameaddress.p0"))
    decls += "declare ptr @llvm.frameaddress.p0(i32 immarg)\n";
  std::string r = newTemp();
  append(fn, "  ", r, " = call ptr @llvm.frameaddress.p0(i32 0)\n");
  return r;
}

// Until 2026-12-25 `Local::next()` was the function without arguments and `Local().next()` the one with them: two functions, each with
// static locals of its own, silently, and for the class of one element of a pack "codegen does not support this sizeof" (spec
// templates/static_function_of_a_class_that_a_template_s_code_declares_is_one).
auto codegen::Emitter::classOfCode(FunctionDecl* f, TemplateArgs& args) -> const Ty*
{
  if (!(f->flags & DF_Static) || (f->flags & DF_Friend))
    return nullptr;
  Decl* owner = global.owningClass(f);
  if (!owner || owner->kind != NodeKind::ClassDecl || !instanceParamsOf(owner).empty() || !declaredInFunction(owner))
    return nullptr;
  const Ty* t = types.classType(owner, {});
  TemplateArgs all = global.classArgsOf(t);
  if (all.empty())
    return nullptr; // (of a function that is no instance: one name either way)
  for (const auto& p : args.pairs)
    if (std::find(f->templateParams.begin(), f->templateParams.end(), p.first) != f->templateParams.end())
      all.pairs.push_back(p);
  args = std::move(all);
  return t;
}

auto codegen::Emitter::useFunction(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, Node* at) -> std::string
{
  if (!classTy && (f->flags & DF_Static))
    if (TemplateArgs own = args; const Ty* declaring = classOfCode(f, own))
      return useFunction(f, own, declaring, at);
  // A method of an enumeration of a class template is the instance's (`S<long long>::Dir::str`): its
  // type, with the arguments, is the class type a call passes.
  if (f->parent && f->parent->kind == NodeKind::EnumDecl && !enumInstance(classTy))
    for (Decl* o = f->parent; o && (o->kind == NodeKind::ClassDecl || o->kind == NodeKind::EnumDecl); o = o->parent)
      if (!o->templateParams.empty())
        unsupported(at ? at : f, "a method of an enumeration of a class template, called without its instance");
  if (f->builtin == BUILTIN_EnumFromStr)
    return useFunctionOnce(f, args, classTy, at);
  // A C function that takes or returns C's long double, or a pointer to one, off Windows: an imported
  // one, or one a kpp declaration names (`extern "C" long double fabsl(long double x);`) and no kpp
  // body defines, whose definition is C's too. kpp's long double is double, C's there x87's 80 bits
  // (design.md, "Targets and hosts", the type table), so a call would pass and take double's bits
  // where the function has x87's: an error, as its address is (until 2026-11-05 the call was made as
  // double(double), silently: FreeBSD's floorl(2.5) printed garbage; until 2026-11-09 a kpp
  // declaration's too: fabsl(-2.5) gave -2.5 on Linux, the library's strtold 0 for "0.125").
  // (Apple's arm64 has long double as double, as Windows does: nothing to refuse there)
  if (!sh.target.longDoubleIsDouble() && isCFunction(f))
  {
    bool longDouble = namesCLongDouble(f->returnType);
    for (Decl* p : f->params)
      longDouble = longDouble || (p && p->kind == NodeKind::ParamDecl && namesCLongDouble(static_cast<ParamDecl*>(p)->type));
    // (an `extern "C"` function that a kpp body defines is kpp's own, of kpp's long double, whichever
    // of its declarations the use found)
    bool cDefinition = f->file && f->file->isImported;
    if (longDouble && !cDefinition)
      cDefinition = !definedInKpp(f, args);
    if (longDouble && cDefinition)
      fail(at ? at : f, "a C function of long double (" + sym(f->name.last().symbol) + "): " + cLongDoubleHere());
  }
  // On Windows a setjmp takes its caller's frame, which longjmp unwinds to, as a hidden second argument: MSVC's setjmp.h
  // `#define setjmp _setjmp` and `int _setjmp(jmp_buf)`, whose call clang makes _setjmp(buf, frame address)
  // (EmitMSVCRTSetJmp; x86's _setjmp3, arm64's _setjmpex(buf, sponentry), targets kpp has not). A call of a C function of
  // one parameter that returns twice passes it (takesCallersFrame); one of two parameters takes it as the program gives
  // it (MinGW-w64's `int _setjmp(jmp_buf, void*)`, which its setjmp macro calls with __builtin_frame_address (0), and
  // which the import declares setjmp of one parameter for). Any other is an error, and so is the address of one of one
  // parameter: a call through it would pass no frame, and longjmp would unwind to whatever that register held (design.md
  // 5, "setjmp"; until 2026-12-05 every call of one on Windows was an error).
  if (sh.target.windows() && isCFunction(f) && cReturnsTwice(f) && !(f->params.size() == 2 && !(f->flags & DF_Variadic)))
  {
    if (!takesCallersFrame(f))
      fail(at ? at : f, "a call of " + sym(f->name.last().symbol) + " on Windows: a function that returns twice takes its caller's frame there, which kpp "
                        "passes to one of one parameter (MSVC's _setjmp) and leaves to the program in one of two (design.md 5, \"setjmp\")");
    if (!callingDirectly)
      fail(at ? at : f, "the address of " + sym(f->name.last().symbol) + " on Windows: a call through it would not pass its caller's frame, which a "
                        "setjmp takes there as a hidden argument (design.md 5, \"setjmp\")");
  }
  std::string_view key = functionName(f, args, classTy);
  // (in an edit's build a name asked for as another function's than before, an overload that the edit has taken, is asked for anew: noteTaken)
  if (auto mine = usedFunctions.find(key);
      mine != usedFunctions.end() && (mine->second.asked == f || !sh.rebuilding || !mine->second.instantiation))
  {
    std::string name(mine->second.name(key));
    if (mine->second.instantiation)
      noteRequest(name);
    return name;
  }
  // Never a symbol for a template's function that is no instantiation: an error at the use,
  // which the headline counts, not an undefined name at the link.
  if (std::string why = notAnInstance(f, args, classTy); !why.empty())
    unsupported(at ? at : f, "emitting " + why);
  lastUseInstantiates = false;
  std::string name = useFunctionOnce(f, args, classTy, at);
  usedFunctions[key] = UsedFunction{name == key ? nullptr : std::make_unique<const std::string>(name), f, lastUseInstantiates};
  return name;
}

auto codegen::Emitter::definitionArguments(FunctionDecl* f, FunctionDecl* def, const TemplateArgs& args) -> TemplateArgs
{
  TemplateArgs defArgs = args;
  if (def == f)
    return defArgs;
  Decl* owner = global.owningClass(f);
  // (a nested class's are the enclosing template's, `Outer<K, V>::Inner::load`; a nested class template's those and its own,
  // `template<typename T> template<typename U> U Box<T>::Inner<U>::get() const`, until 2026-12-22 its own alone: "codegen does
  // not support the type U (a template parameter)")
  Span<Decl*> classParams = instanceParamsOf(owner);
  size_t classCount = def->templateParams.size() > f->templateParams.size() ? def->templateParams.size() - f->templateParams.size() : 0;
  if (classCount == classParams.size() && classCount + f->templateParams.size() <= def->templateParams.size())
  {
    std::vector<std::pair<Decl*, const Ty*>> added;
    for (auto& [d, t] : defArgs.pairs)
    {
      for (size_t i = 0; i < classCount; ++i)
        if (d == classParams[i])
          added.push_back({def->templateParams[i], t});
      for (size_t i = 0; i < f->templateParams.size(); ++i)
        if (d == f->templateParams[i])
          d = def->templateParams[classCount + i];
    }
    for (auto& p : added)
      defArgs.pairs.push_back(p);
  }
  return defArgs;
}

auto codegen::Emitter::useFunctionOnce(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, Node* at) -> std::string
{
  if (f->builtin == BUILTIN_EnumFromStr)
  {
    // The generated `E::fromStr(text)` of a kpp enum: the library's enumFromStr<E>(text),
    // which has the same signature (an Optional<E> result slot, the text).
    Decl* lib = global.enumFromStrDecl();
    if (!lib || lib->templateParams.size() != 1 || !f->parent || f->parent->kind != NodeKind::EnumDecl)
      unsupported(f, "E::fromStr without the library's enumFromStr<E>");
    TemplateArgs libArgs;
    libArgs.pairs.push_back({lib->templateParams[0], enumInstance(classTy) ? enumInstance(classTy) : types.enumType(f->parent)});
    return useFunction(static_cast<FunctionDecl*>(lib), libArgs, nullptr);
  }
  std::string name = functionName(f, args, classTy);
  Decl* defDecl = global.definitionOf(f, args);
  FunctionDecl* def = defDecl && defDecl->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(defDecl) : f;
  bool templated = !args.empty();
  if (def->file && def->file->isImported)
    def = f, templated = false; // inline C functions are declared, the library provides them
  // An explicit specialization that is deleted, `template<> i32 width<bool>() = delete;`: no function to call, nor to take the
  // address of. (Until 2026-12-23 the template's own ran, or the error was "no definition of it was found".)
  if (def != f && (def->flags & DF_Delete))
    unsupported(at ? at : f, "a call to the deleted function " + writtenName(f));
  // (the checker's error, reportRuledOut, and this one where it let one through; a virtual function's clause is an error itself)
  if (f->requiresClause && f->templateParams.empty() && !(f->flags & DF_Virtual) && !global.constraintsHold(f, args))
    unsupported(at ? at : f, "a use of " + writtenName(f) + ", whose requires clause does not hold");
  // (`Flow::~Flow() = default;` out of line: the index made the declaration defaulted too, GlobalScope::settleDefaulted)
  if ((f->flags & DF_Default) && !f->body)
  {
    // `= default`: the compiler's memberwise function, defined where first needed (a vtable
    // slot or a function pointer wants a real function; calls inline the body).
    if (claimInstantiation(name))
      queueInstantiation(f, args, classTy, name);
    else if (sh.rebuilding)
      noteTaken(f, args, classTy, name);
    return name;
  }
  if (def->body && templated)
  {
    if (const bool first = claimInstantiation(name); first || sh.rebuilding)
    {
      // (one defined out of its class: its debug name in the debugger's spelling made from the declaration, as name is)
      std::string spelled = def != f && sh.debugInfo && debuggerSpellingDiffers(name) ? debuggerFunctionName(f, args, classTy) : std::string();
      if (first)
        queueInstantiation(def, definitionArguments(f, def, args), classTy, name, std::move(spelled));
      else
        noteTaken(def, definitionArguments(f, def, args), classTy, name, std::move(spelled));
    }
    return name;
  }
  if (def->body && !(def->file && def->file->isImported))
  {
    // Defined by the main pass, except a local class's member, which is emitted when used.
    if (Decl* owner = global.owningClass(def); owner && declaredInFunction(owner))
    {
      if (claimInstantiation(name))
        queueInstantiation(def, args, classTy, name);
      else if (sh.rebuilding)
        noteTaken(def, args, classTy, name);
    }
    return name;
  }
  if (def->body && def->file && def->file->isImported && isCFunction(def) && !(def->flags & DF_Variadic))
  {
    // A C header's inline function (corecrt_math.h's `__inline long double floorl(long double)`),
    // which no library need export: its inline definition, under a name of the program's own,
    // which C lets a call use in place of the external one (C11 6.7.4/7), so that it never
    // clashes with a library's (legacy_stdio_definitions' vsnprintf). A variadic one (the
    // printf family, written with the CRT's own va_start) is the library's.
    std::string own = "@\"kpp.c-inline." + sym(def->name.last().symbol) + "\"";
    if (claimInstantiation(own))
      queueInstantiation(def, args, classTy, own);
    return own;
  }
  // A builtin of C's compilers, which no library has: the calls that kpp builds do not come here (sseCall and the others). (Until
  // 2026-12-23 the check passed over both, and the link missed the name.)
  if (def->file && def->file->isImported && symbols.name(f->name.last().symbol).starts_with("__builtin_"))
  {
    if (at && at->kind == NodeKind::CallExpr)
      unsupported(at, "a call to " + writtenName(f));
    error(at ? at : f, writtenName(f) + " is a function of the compiler's own, which has no address: only a call names it");
  }
  if (!declaredNames.claim(name))
    return name;
  // A C declaration of one of the runtime's functions (the library's `extern "C" void kpp_throw(...)`):
  // the runtime's headers declare it to every module that calls it and the shared text defines it,
  // so a declare line of its own would be a second definition where both land in one module.
  static const NameKeySet runtimeNames = []
  {
    NameKeySet names;
    for (const std::string& header : runtimeHeaders())
    {
      std::string runtimeName;
      sharedDeclarationOf(header, &runtimeName);
      names.insert(runtimeName);
    }
    return names;
  }();
  if (global.isExternC(f) && runtimeNames.count(name))
    return name;
  {
    static bool debugCalls = getenv("KPP_DEBUG_CALLS") != nullptr;
    if (debugCalls)
      fprintf(stderr, "declare %s: def %s, def flags %x, def body %d, f flags %x, f body %d\n", name.c_str(), def == f ? "self" : "other", def->flags,
              def->body != nullptr, f->flags, f->body != nullptr);
  }
  if (f->builtin == BUILTIN_EnumStr || f->builtin == BUILTIN_EnumEnumeratorName || f->builtin == BUILTIN_EnumIsValid)
  {
    emitEnumStr(f, name, classTy);
    return name;
  }
  // A function of the program's own (not C's) with no definition found: only declared, it would
  // be missing from the link with no error. Reported once generation is done (generateLLVM). (A weak one may be missing.)
  if (!global.isExternC(f) && !(f->file && f->file->isImported) && !(f->flags & (DF_Delete | DF_Pure)) && !f->weak)
  {
    // (an explicit specialization for these arguments that is only declared: at its own declaration)
    auto lock = sharedLock();
    sh.undefinedUses.emplace(name, def != f && !def->body && (def->flags & DF_Specialization) ? def : f);
  }
  ArgsScope scope(*this, &args);
  Signature s = signatureOf(f);
  std::string params, returnType = s.returnType;
  if (isCFunction(f))
    std::tie(returnType, params) = cDeclaration(f, s); // (its structs by value as the target's C passes them)
  else
  {
    for (size_t i = 0; i < s.paramTypes.size(); ++i)
      params += (i ? ", " : "") + s.paramTypes[i] + s.attributesOf(i); // (as its definition's header has them)
    if (s.variadic)
      params += params.empty() ? "..." : ", ...";
  }
  // (a narrow result extended by the callee, a C function's as the target's C says and every kpp
  // definition's: narrowExtension; the declaration as the definition has it)
  // setjmp and its relatives return twice, which LLVM must be told (returns_twice): the caller resumes at the call after a
  // longjmp, so it gives no stack slot of a value live across the call to another value, and makes no tail call after
  // it. clang marks them by name (its builtins' `j`) and by GCC's attribute, as here (cReturnsTwice); until 2026-12-02
  // kpp's calls were plain ones. On Windows one of one parameter takes its caller's frame too (takesCallersFrame).
  const char* twice = isCFunction(f) && cReturnsTwice(f) ? " returns_twice" : "";
  if (takesCallersFrame(f))
    params += ", ptr";
  append(decls, "declare", f->weak ? " extern_weak" : "", std::string(s.resultExtension), " ", returnType, " ", name, "(", params, ")", twice, "\n");
  return name;
}

auto codegen::Emitter::enumeratorCount(Decl* e) -> size_t
{
  size_t n = 0;
  for (Decl* d : static_cast<EnumDecl*>(e)->enumerators)
    n += d->kind == NodeKind::EnumeratorDecl;
  return n;
}

auto codegen::Emitter::enumIntrinsic(int which, CallExpr* c) -> Value
{
  const Ty* charPointer = types.pointer(types.qualified(types.charType(8, false), true, false));
  if (which == 2)
  {
    const Ty* e = c->templateArgs().empty() ? nullptr : withCurrentArgs(c->templateArgs()[0]);
    e = e ? types.unqualified(types.stripRef(e)) : nullptr;
    if (!e || e->kind != TyKind::Enum)
      unsupported(c, "kppEnumTypeName of no enumeration");
    return {cStringConstant(types.toString(e, &symbols)), charPointer};
  }
  if (c->args.size() != 1)
    unsupported(c, "kppEnumeratorName with no value");
  Value v = rvalue(c->args[0]);
  const Ty* e = v.ty ? types.unqualified(types.stripRef(withCurrentArgs(v.ty))) : nullptr;
  if (!e || e->kind != TyKind::Enum || !e->decl)
    unsupported(c, "kppEnumeratorName of no enumeration");
  Decl* def = global.definitionOf(e->decl);
  auto* en = static_cast<EnumDecl*>(def ? def : e->decl);
  std::string k = llType(enumUnderlying(e), c);
  std::string name = enumNameFunction(en, e, c);
  std::string r = newTemp();
  emitCall(r + " = ", "ptr " + name + "(" + k + " " + v.text + ")", false);
  return {r, charPointer};
}

auto codegen::Emitter::enumNameFunctionName(EnumDecl* en, const Ty* e) -> std::string
{
  // (An enumeration of a class template's: each instance has its values, and a function of its own. One in a specialisation:
  // the specialisation's arguments, `Box<T*>::Kind` beside Box's own, withSpecialisationArgs.)
  return "@\"kpp.enumName." + symbolName(en) + (e->args.empty() ? "" : "." + irString(e)) + "\"";
}

auto codegen::Emitter::enumNameFunction(EnumDecl* en, const Ty* e, Node* at) -> std::string
{
  std::string k = llType(enumUnderlying(e), at);
  std::string name = enumNameFunctionName(en, e);
  if (declaredNames.claim(name))
  {
    noteEnumFunction(e, name);
    emittingShared = true;
    std::string cases, blocks;
    int i = 0;
    std::set<std::string> seen; // (of enumerators of one value, the first names it)
    for (Decl* d : en->enumerators)
      if (d->kind == NodeKind::EnumeratorDecl)
      {
        auto* x = static_cast<EnumeratorDecl*>(d);
        std::string value = std::to_string(enumeratorValue(x, e));
        if (!seen.insert(value).second)
          continue;
        std::string l = "e" + std::to_string(i++);
        append(cases, "    ", k, " ", value, ", label %", l, "\n");
        append(blocks, l, ":\n  ret ptr ", cStringConstant(sym(x->name)), "\n");
      }
    append(shared, "$", name.substr(1), " = comdat any\n"
              "define linkonce_odr ptr ", name, "(", k, " %v) comdat {\nentry:\n  switch ", k, " %v, label %other [\n", cases,
              "  ]\n", blocks, "other:\n  ret ptr null\n}\n");
    emittingShared = false;
  }
  return name;
}

auto codegen::Emitter::noteEnumFunction(const Ty* e, const std::string& name) -> void
{
  auto lock = sharedLock();
  sh.enumFunctions[types.unqualified(e)].insert(name);
}

auto codegen::Emitter::emitEnumStr(FunctionDecl* f, const std::string& name, const Ty* classTy) -> void
{
  emittingShared = true;
  auto* e = static_cast<EnumDecl*>(f->parent);
  const Ty* et = enumInstance(classTy) ? enumInstance(classTy) : types.enumType(e); // (of a class template's enumeration, the instance's values)
  noteEnumFunction(et, name);
  std::string k = llType(enumUnderlying(et), f), cases, blocks;
  int i = 0;
  std::set<std::string> seen; // (of enumerators of one value, the first names it)
  if (f->builtin == BUILTIN_EnumIsValid)
  {
    // isValid(): true for a value one of the enumerators has (a switch, which LLVM turns into a range check or a
    // bit test), false for any other.
    for (Decl* d : e->enumerators)
      if (d->kind == NodeKind::EnumeratorDecl)
      {
        std::string value = std::to_string(enumeratorValue(static_cast<EnumeratorDecl*>(d), et));
        if (seen.insert(value).second)
          append(cases, "    ", k, " ", value, ", label %valid\n");
      }
    shared += "$" + name.substr(1) + " = comdat any\n"
              "define linkonce_odr" + std::string(narrowExtension(types.boolType())) + " i1 " + name + "(ptr %this) comdat {\nentry:\n  %v = load " + k +
              ", ptr %this\n  switch " + k + " %v, label %other [\n" + cases + "  ]\nvalid:\n  ret i1 true\nother:\n  ret i1 false\n}\n";
    emittingShared = false;
    return;
  }
  for (Decl* d : e->enumerators)
    if (d->kind == NodeKind::EnumeratorDecl)
    {
      auto* en = static_cast<EnumeratorDecl*>(d);
      std::string value = std::to_string(enumeratorValue(en, et));
      if (!seen.insert(value).second)
        continue;
      std::string l = "e" + std::to_string(i++);
      append(cases, "    ", k, " ", value, ", label %", l, "\n");
      append(blocks, l, ":\n  ret ptr ", cStringConstant(sym(en->name)), "\n");
    }
  shared += "$" + name.substr(1) + " = comdat any\n"
            "define linkonce_odr ptr " + name + "(ptr %this) comdat {\nentry:\n  %v = load " + k + ", ptr %this\n  switch " + k +
            " %v, label %other [\n" + cases + "  ]\n" + blocks + "other:\n  ret ptr " +
            (f->builtin == BUILTIN_EnumEnumeratorName ? std::string("null") : cStringConstant("?")) + "\n}\n"; // (enumeratorName(): null for a value that is none)
  emittingShared = false;
}

auto codegen::Emitter::friendOfTemplate(FunctionDecl* f) -> bool
{
  if (!(f->flags & DF_Friend) || !(f->flags & DF_Static))
    return false;
  for (Decl* o = global.owningClass(f); o && (o->kind == NodeKind::ClassDecl || o->kind == NodeKind::EnumDecl); o = o->parent)
    if (!o->templateParams.empty())
      return true; // (its class's, or a class around it: `Union<T>::Point`'s friend)
  return false;
}

auto codegen::Emitter::friendClass(FunctionDecl* f, const std::vector<const Ty*>& argTypes, Node* at) -> const Ty*
{
  if (!friendOfTemplate(f))
    return nullptr;
  const Ty* cls = global.hiddenFriendClass(f, argTypes);
  if (!cls)
    unsupported(at, "a call of " + writtenName(f) + ", a friend function of a class template, whose instance the arguments do not name");
  return canonicalClass(cls, at);
}

auto codegen::Emitter::calleeInstance(CallExpr* c, Node* at) -> const Ty*
{
  if (!c || !c->calleeClass)
    return nullptr;
  const Ty* t = withCurrentArgs(types.unqualified(c->calleeClass));
  if (!t || !isClass(t) || types.isDependent(t))
    unsupported(at, "a call of a function of one of several instances of a class template (" + types.toString(c->calleeClass, &symbols) +
                        "), the instance not known here");
  return canonicalClass(t, at);
}

auto codegen::Emitter::calleeArgs(FunctionDecl* f, const Ty* classTy, CallExpr* call, Node* at) -> TemplateArgs
{
  TemplateArgs args;
  if (const Ty* e = enumInstance(classTy))
    args = global.classArgsOf(e); // (a method of S<long long>::Dir: T is long long)
  else if (classTy)
    args = global.classArgsOf(canonicalClass(classTy, at));
  if (!f->templateParams.empty())
  {
    const Span<const Ty*> deduced = call ? call->templateArgs() : Span<const Ty*>{};
    if (deduced.size() != f->templateParams.size())
      unsupported(at, "a call to " + writtenName(f) + " whose template arguments could not be deduced");
    bool hasUnknown = false;
    for (size_t i = 0; i < f->templateParams.size(); ++i)
    {
      const Ty* ta = deduced[i];
      args.pairs.push_back({f->templateParams[i], ta});
      if (!ta || !ta->isKnown())
        hasUnknown = true;
      else if (ta->kind == TyKind::Pack)
        for (const Ty* e : ta->args)
          if (!e || !e->isKnown())
          { hasUnknown = true; break; }
    }
    if (hasUnknown)
    {
      // The type checker left some template args unresolved (e.g. a pack forwarded into
      // another template). Remove them so deduceArgs can re-add with concrete types.
      auto isUnresolved = [](const Ty* t) -> bool
      {
        if (!t || !t->isKnown()) return true;
        if (t->kind == TyKind::Pack)
          for (const Ty* e : t->args)
            if (!e || !e->isKnown()) return true;
        return false;
      };
      const auto recorded = args.pairs;
      args.pairs.erase(
        std::remove_if(args.pairs.begin(), args.pairs.end(),
          [&](const auto& p) { return isUnresolved(p.second); }),
        args.pairs.end());
      std::vector<const Ty*> argTypes;
      for (Expr* a : call->args)
      {
        if (isPackExpansion(a))
        {
          Expr* pattern = static_cast<UnaryExpr*>(a)->operand;
          forEachPackElement(pattern, at, [&](size_t)
          {
            argTypes.push_back(pattern->ty ? argumentType(pattern, pattern->ty, types) : nullptr);
          });
        }
        else
          argTypes.push_back(a ? argumentType(a, a->ty, types) : nullptr);
      }
      global.deduceArgs(f, argTypes, args);
      // (`next<i32, held>()` with a constant the compiler could not evaluate for a pack that no parameter names: as many
      // elements as were written, one of them not known, the call's error. Until 2026-12-23 none at all, silently.)
      for (auto& [p, t] : args.pairs)
        if (t && t->kind == TyKind::Pack)
          for (const auto& [q, written] : recorded)
            if (q == p && written && written->kind == TyKind::Pack && written->args.size() > t->args.size())
              t = written;
    }
  }
  return args;
}

auto codegen::Emitter::atomicBuiltin(FunctionDecl* f, Span<Expr*> callArgs, Node* at) -> std::optional<Value>
{
  std::string name = sym(f->name.last().symbol);
  if (name.rfind("kpp_atomic_", 0) != 0)
    return std::nullopt;
  // The operation, then the width in bits: kpp_atomic_load8, kpp_atomic_cas64; an _explicit one takes its memory
  // orders last (kpp_atomic_load_explicit32(p, order)), the fences only theirs (kpp_atomic_fence(order)).
  std::string op = name.substr(11);
  size_t digits = op.find_first_of("0123456789");
  std::string width = digits == std::string::npos ? "" : op.substr(digits);
  op = op.substr(0, digits);
  bool fence = op == "fence" || op == "signal_fence";
  bool explicitOrder = fence || op.ends_with("_explicit");
  if (op.ends_with("_explicit"))
    op.resize(op.size() - 9);
  static const std::map<std::string, std::string> rmw = {{"add", "add"}, {"exchange", "xchg"}, {"and", "and"}, {"or", "or"}, {"xor", "xor"}};
  size_t values = op == "load" ? 0 : op == "cas" ? 2 : 1, orders = op == "cas" ? 2 : 1;
  if (fence)
    values = 0;
  else if (op != "load" && op != "store" && op != "cas" && !rmw.contains(op))
    unsupported(at, "the atomic builtin " + name);
  else if (width != "8" && width != "16" && width != "32" && width != "64")
    unsupported(at, "the atomic builtin " + name + " (widths are 8, 16, 32 and 64)");
  size_t places = fence ? 0 : 1;
  if (callArgs.size() != places + values + (explicitOrder ? orders : 0))
    unsupported(at, "the atomic builtin " + name + " with " + std::to_string(callArgs.size()) + " arguments");
  int bits = fence ? 0 : std::stoi(width);
  std::string ty = "i" + width;
  std::string align = ", align " + std::to_string(bits / 8);
  std::string p = fence ? "" : convert(rvalue(callArgs[0]), types.pointer(types.voidType()), at, true).text; // (the place, whatever its type)
  const Ty* valueTy = fence ? types.voidType() : types.intType(bits, false);
  std::vector<std::string> operands;
  for (size_t i = 0; i < values; ++i)
    operands.push_back(convert(rvalue(callArgs[places + i]), valueTy, at).text);

  // Each order as LLVM names it in this operation (MemoryOrder's relaxed 0 to seq_cst 5; consume is acquire, a relaxed
  // fence is none); nullptr where C++ gives the operation no such order: a load's release or acq_rel, a store's acquire,
  // consume or acq_rel, a failed compare-exchange's release or acq_rel.
  using Names = std::array<const char*, 6>;
  static const Names loadNames = {"monotonic", "acquire", "acquire", nullptr, nullptr, "seq_cst"};
  static const Names storeNames = {"monotonic", nullptr, nullptr, "release", nullptr, "seq_cst"};
  static const Names rmwNames = {"monotonic", "acquire", "acquire", "release", "acq_rel", "seq_cst"};
  static const Names fenceNames = {"", "acquire", "acquire", "release", "acq_rel", "seq_cst"};
  std::vector<const Names*> tables;
  if (fence)
    tables = {&fenceNames};
  else if (op == "cas")
    tables = {&rmwNames, &loadNames};
  else
    tables = {op == "load" ? &loadNames : op == "store" ? &storeNames : &rmwNames};
  static const char* const spelled[] = {"relaxed", "consume", "acquire", "release", "acq_rel", "seq_cst"};
  // An order that is a constant chooses its instruction; one that is not chooses among them at run time, as clang
  // does, and one no constant names that the operation has none of is seq_cst, which is at least what it asks.
  std::vector<std::optional<int64_t>> known(tables.size());
  std::vector<std::string> runtime(tables.size());
  for (size_t k = 0; k < tables.size(); ++k)
  {
    if (!explicitOrder)
    {
      known[k] = 5;
      continue;
    }
    Expr* e = callArgs[places + values + k];
    known[k] = evalConst(e, 0);
    if (!known[k])
    {
      runtime[k] = convert(rvalue(e), types.intType(32, false), at).text;
      continue;
    }
    if (*known[k] < 0 || *known[k] > 5)
      fail(e, name + " with the memory order " + std::to_string(*known[k]) + ", none of relaxed (0) to seq_cst (5)");
    if (!(*tables[k])[*known[k]])
      fail(e, name + std::string(op == "cas" ? (k == 0 ? " succeeding" : " failing") : "") + " in the memory order " + spelled[*known[k]] +
                ", which C++ does not give it");
  }

  auto emit = [&](const std::vector<std::string>& o) -> std::string
  {
    if (fence)
    {
      if (!o[0].empty())
        append(fn, std::string("  fence "), (op == "signal_fence" ? "syncscope(\"singlethread\") " : ""), o[0], "\n");
      return "";
    }
    std::string r = newTemp();
    if (op == "load")
      append(fn, "  ", r, " = load atomic ", ty, ", ptr ", p, " ", o[0], align, "\n");
    else if (op == "store")
    {
      append(fn, "  store atomic ", ty, " ", operands[0], ", ptr ", p, " ", o[0], align, "\n");
      return "";
    }
    else if (op == "cas")
    {
      std::string pair = newTemp();
      append(fn, "  ", pair, " = cmpxchg ptr ", p, ", ", ty, " ", operands[1], ", ", ty, " ", operands[0], " ", o[0], " ", o[1], align, "\n");
      append(fn, "  ", r, " = extractvalue { ", ty, ", i1 } ", pair, ", 0\n");
    }
    else
      append(fn, "  ", r, " = atomicrmw ", rmw.at(op), " ptr ", p, ", ", ty, " ", operands[0], " ", o[0], align, "\n");
    return r;
  };

  bool anyRuntime = std::any_of(known.begin(), known.end(), [](const std::optional<int64_t>& k) { return !k; });
  std::string endL = anyRuntime ? newLabel("atomic.end") : "";
  std::vector<std::pair<std::string, std::string>> results; // (the value, its block)
  std::vector<std::string> chosen;
  std::function<void(size_t)> walk = [&](size_t k)
  {
    if (k == tables.size())
    {
      std::string v = emit(chosen);
      results.push_back({v, currentBlock});
      if (anyRuntime)
        append(fn, "  br label %", endL, "\n");
      return;
    }
    const Names& names = *tables[k];
    if (known[k])
    {
      chosen.push_back(names[*known[k]]);
      walk(k + 1);
      chosen.pop_back();
      return;
    }
    // One block per instruction the orders give, in the orders' sequence; seq_cst's takes the rest.
    std::vector<std::pair<std::string, std::string>> blocks; // (LLVM's order, its label)
    std::string cases;
    for (int v = 0; v < 6; ++v)
    {
      std::string llvm = names[v] ? names[v] : "seq_cst";
      auto found = std::find_if(blocks.begin(), blocks.end(), [&](const auto& b) { return b.first == llvm; });
      if (found == blocks.end())
      {
        blocks.push_back({llvm, newLabel("atomic.order")});
        found = blocks.end() - 1;
      }
      append(cases, " i32 ", decimal(v), ", label %", found->second);
    }
    auto seqCst = std::find_if(blocks.begin(), blocks.end(), [](const auto& b) { return b.first == "seq_cst"; });
    append(fn, "  switch i32 ", runtime[k], ", label %", seqCst->second, " [", cases, " ]\n");
    for (const auto& [llvm, label] : blocks)
    {
      startBlock(label);
      chosen.push_back(llvm);
      walk(k + 1);
      chosen.pop_back();
    }
  };
  walk(0);
  if (results[0].first.empty())
  {
    if (anyRuntime)
      startBlock(endL);
    return Value{"", types.voidType()};
  }
  if (!anyRuntime)
    return Value{results[0].first, valueTy};
  startBlock(endL);
  std::string r = newTemp(), incoming;
  for (const auto& [v, block] : results)
    append(incoming, std::string(incoming.empty() ? "" : ", "), "[ ", v, ", %", block, " ]");
  append(fn, "  ", r, " = phi ", ty, " ", incoming, "\n");
  return Value{r, valueTy};
}

auto codegen::Emitter::inlinedIdentity(FunctionDecl* f, const TemplateArgs& args, Span<Expr*> callArgs, Node* at) -> std::optional<Value>
{
  // (the library's move, forward and asConst, by declaration: GlobalScope::callIntrinsicOf)
  if (callArgs.size() != 1 || !callArgs[0] || isPackExpansion(callArgs[0]) || global.callIntrinsicOf(f) == GlobalScope::CallIntrinsic::None)
    return std::nullopt;
  std::string_view name = symbols.name(f->name.last().symbol);
  Signature s;
  const Ty* ret;
  {
    ArgsScope scope(*this, &args);
    s = signatureOf(f);
    ret = declType(f)->inner;
  }
  if (s.hasThis || s.hasSret || s.paramTys.size() != 1 || !s.paramTys[0] || !s.paramTys[0]->isReference() || !ret || !ret->isReference())
    return std::nullopt;
  std::string text = argumentText(s.paramTys[0], callArgs[0], at);
  if (text.rfind("ptr ", 0) != 0)
    unsupported(at, "an inlined " + std::string(name) + " given no address (" + text + ")"); // (a reference argument is always one)
  return Value{text.substr(4), ret, false};
}

auto codegen::Emitter::inlineScalar(const Ty* t) -> bool
{
  if (!t || !t->isKnown() || types.isDependent(t))
    return false;
  if (t->isReference())
    return types.stripRef(t)->isKnown();
  return t->isArithmetic() || t->kind == TyKind::Enum || t->kind == TyKind::Pointer || t->kind == TyKind::Nullptr;
}

auto codegen::Emitter::namesParameter(Expr* x) -> bool
{
  while (x && x->kind == NodeKind::ParenExpr)
    x = static_cast<ParenExpr*>(x)->inner;
  if (!x)
    return false;
  if (Expr* operand = referenceCastOperand(x))
    return namesParameter(operand);
  if (x->kind == NodeKind::ConditionalExpr)
    return namesParameter(static_cast<ConditionalExpr*>(x)->then) || namesParameter(static_cast<ConditionalExpr*>(x)->else_);
  Decl* d = x->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(x)->resolved : nullptr;
  return d && d->kind == NodeKind::ParamDecl;
}

auto codegen::Emitter::trivialExpression(Expr* e, FunctionDecl* def, int depth) -> bool
{
  if (!e || depth > 16 || !e->ty || !e->ty->isKnown() || types.isDependent(e->ty))
    return false;
  auto scalar = [&](Expr* x) { return x && x->ty && inlineScalar(types.unqualified(types.stripRef(x->ty))); };
  // (`static_cast<const Text&>(n)`: a temporary, which ends with the function's statement)
  if (Expr* operand = referenceCastOperand(e); operand && referenceCast(e->ty, operand, e) == ReferenceCast::Converts)
    return false;
  switch (e->kind)
  {
    case NodeKind::ParenExpr:
      return trivialExpression(static_cast<ParenExpr*>(e)->inner, def, depth + 1);
    case NodeKind::LiteralExpr:
    case NodeKind::ThisExpr:
      return true;
    case NodeKind::NameExpr:
    {
      Decl* d = static_cast<NameExpr*>(e)->resolved;
      if (!d)
        return false;
      if (d->kind == NodeKind::ParamDecl)
        return std::find(def->params.begin(), def->params.end(), d) != def->params.end() && !static_cast<ParamDecl*>(d)->isPack;
      if (d->kind == NodeKind::EnumeratorDecl)
        return true;
      return d->kind == NodeKind::VariableDecl && !(d->flags & (DF_Static | DF_Typedef)) && global.owningClass(d) &&
             static_cast<VariableDecl*>(d)->structuredBindings.empty(); // `items`: this->items
    }
    case NodeKind::MemberExpr:
    {
      auto* m = static_cast<MemberExpr*>(e);
      if (m->dynamicMember || !m->resolved || m->resolved->kind != NodeKind::VariableDecl || (m->resolved->flags & (DF_Static | DF_Typedef)) ||
          m->member.parts.size() != 1)
        return false;
      if ((m->op == P::Arrow || m->op == P::SafeArrow) &&
          (m->op == P::SafeArrow || !m->base->ty || types.unqualified(types.stripRef(m->base->ty))->kind != TyKind::Pointer))
        return false; // `->` of a class (its operator->), or `?->`
      return trivialExpression(m->base, def, depth + 1);
    }
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<UnaryExpr*>(e);
      if (u->isKeyword || !scalar(u->operand))
        return false;
      P op = P(u->op);
      if (op == P::PlusPlus || op == P::MinusMinus)
        return !namesParameter(u->operand) && trivialExpression(u->operand, def, depth + 1); // `++this->count`
      if (op == P::Amp)
        return !namesParameter(u->operand) && trivialExpression(u->operand, def, depth + 1); // `&this->items[i]`
      if (op != P::Bang && op != P::Minus && op != P::Plus && op != P::Tilde && op != P::Star)
        return false;
      return trivialExpression(u->operand, def, depth + 1);
    }
    case NodeKind::BinaryExpr:
    {
      auto* b = static_cast<BinaryExpr*>(e);
      if (b->isKeyword || !scalar(b->lhs) || !scalar(b->rhs))
        return false;
      P op = P(b->op);
      if (op == P::DotStar || op == P::ArrowStar || op == P::Comma)
        return false;
      if (isAssignment(op) && namesParameter(b->lhs))
        return false; // a parameter is only read
      return trivialExpression(b->lhs, def, depth + 1) && trivialExpression(b->rhs, def, depth + 1);
    }
    case NodeKind::IndexExpr:
    {
      auto* x = static_cast<IndexExpr*>(e);
      if (x->args.size() != 1 || !x->base->ty || !scalar(x->args[0]))
        return false;
      const Ty* bt = types.unqualified(types.stripRef(x->base->ty));
      if (bt->kind != TyKind::Pointer && bt->kind != TyKind::Array)
        return false; // a class's operator[]
      return trivialExpression(x->base, def, depth + 1) && trivialExpression(x->args[0], def, depth + 1);
    }
    case NodeKind::ConditionalExpr:
    {
      auto* c = static_cast<ConditionalExpr*>(e);
      return c->then && scalar(c->cond) && scalar(c->then) && scalar(c->else_) && trivialExpression(c->cond, def, depth + 1) &&
             trivialExpression(c->then, def, depth + 1) && trivialExpression(c->else_, def, depth + 1);
    }
    case NodeKind::CastExpr:
    case NodeKind::NamedCastExpr:
    {
      Expr* operand = e->kind == NodeKind::CastExpr ? static_cast<CastExpr*>(e)->operand : static_cast<NamedCastExpr*>(e)->operand;
      if (e->kind == NodeKind::NamedCastExpr && static_cast<NamedCastExpr*>(e)->castKind == Kw::dynamic_cast_)
        return false;
      return inlineScalar(types.unqualified(e->ty)) && scalar(operand) && trivialExpression(operand, def, depth + 1);
    }
    case NodeKind::CallExpr:
    {
      // `u32(this.value)`, `Index(slot)`: a functional cast of one scalar to a scalar type (callValue's explicitConvert), as
      // `static_cast<u32>(this.value)` is. A number type's name resolves to nothing, and the callee is typed as the type
      // itself; an alias names it. (Not an enumeration, which a kpp enum's constructor may build.)
      auto* c = static_cast<CallExpr*>(e);
      if (c->args.size() != 1 || !c->callee || c->callee->kind != NodeKind::NameExpr || !scalar(c->args[0]))
        return false;
      const Ty* t = types.unqualified(e->ty);
      if (!inlineScalar(t) || t->kind == TyKind::Enum)
        return false;
      Decl* d = static_cast<NameExpr*>(c->callee)->resolved;
      bool typeName = d ? d->kind == NodeKind::UsingAliasDecl || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
                        : c->callee->ty && types.unqualified(types.stripRef(c->callee->ty)) == t;
      return typeName && trivialExpression(c->args[0], def, depth + 1);
    }
    default:
      return false;
  }
}

auto codegen::Emitter::trivialDefinition(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, FunctionDecl** written) -> FunctionDecl*
{
  if ((f->flags & (DF_Constructor | DF_Destructor | DF_Variadic | DF_Default | DF_Delete)) || (f->attributes & ATTR_NoInline) ||
      f->builtin || global.isExternC(f))
    return nullptr;
  // (an argument that is not known: the call's error, useFunctionOnce's. Until 2026-12-23 the template's body stood for the
  // call, silently, an explicit specialization's for the argument too.)
  if (!f->templateParams.empty() && !notAnInstance(f, args, classTy).empty())
    return nullptr;
  // The definition the call would emit (useFunctionOnce): an explicit specialisation for these
  // arguments (`template<> const char* name<bool>()`), an out-of-line definition, the instance
  // of either under its own parameters.
  Decl* defined = global.definitionOf(f, args);
  auto* chosen = defined && defined->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(defined) : f;
  if (written)
    *written = chosen;
  // (nor one whose target attribute gives it instruction sets of its own, which its caller may have not)
  if (!chosen->body || (chosen->file && chosen->file->isImported) || chosen->target != UINT32_MAX)
    return nullptr;
  FunctionDecl* def = args.empty() ? chosen : global.instanceBody(chosen, definitionArguments(f, chosen, args), classTy);
  if (!def || !def->body || def->body->kind != NodeKind::BlockStmt || inlining.count(def) || retypedPerElement(def))
    return nullptr;
  if (auto it = trivialDefinitions.find(def); it != trivialDefinitions.end())
    return it->second;
  FunctionDecl* result = nullptr;
  auto* block = static_cast<BlockStmt*>(def->body);
  Expr* e = nullptr;
  if (block->stmts.size() == 1 && block->stmts[0]->kind == NodeKind::ReturnStmt)
    e = static_cast<ReturnStmt*>(block->stmts[0])->value;
  else if (block->stmts.size() == 1 && block->stmts[0]->kind == NodeKind::ExprStmt)
    e = static_cast<ExprStmt*>(block->stmts[0])->expr;
  if (e && def->params.size() == f->params.size() && trivialExpression(e, def))
  {
    ArgsScope scope(*this, &args);
    Signature s = signatureOf(f);
    const Ty* ret = declType(f)->inner;
    // (One that returns a value and whose statement is no return gives none: an error, which the checker reports, "control can reach the
    // end". Until 2026-12-24 its call was the statement's value, no value at all: `Board& board = builder;` through an `operator Board&()`
    // of `this.picked = 1;` alone ended kpp without a message; spec
    // classes/conversion_operator_to_a_reference_that_has_no_return_is_an_error.)
    const bool returns = block->stmts[0]->kind == NodeKind::ReturnStmt;
    bool ok = !s.hasSret && !s.variadic && ret && (ret->kind == TyKind::Void || (returns && inlineScalar(ret)));
    if (ok && returns && ret->kind != TyKind::Void && ret->isReference())
    {
      // A reference result: the lvalue E is, of the referred type itself (no base adjustment).
      const Ty* want = types.unqualified(types.stripRef(ret));
      const Ty* got = types.unqualified(types.stripRef(e->ty));
      ok = want == got || (isClass(want) && isClass(got) && classKey(want) == classKey(got));
    }
    for (size_t i = 0, slot = (s.hasThis ? 1 : 0); ok && i < f->params.size(); ++i, ++slot)
      ok = slot < s.paramTys.size() && inlineScalar(s.paramTys[slot]) && !static_cast<ParamDecl*>(def->params[i])->isPack;
    if (ok)
      result = def;
  }
  trivialDefinitions.emplace(def, result);
  return result;
}

auto codegen::Emitter::trivialConstructor(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, Node* at, FunctionDecl** written) -> FunctionDecl*
{
  if (!(f->flags & DF_Constructor) || (f->flags & (DF_Variadic | DF_Default | DF_Delete)) || (f->attributes & ATTR_NoInline) || f->builtin ||
      !classTy || !isClass(classTy))
    return nullptr;
  Decl* owner = global.owningClass(f);
  ClassDecl* cls = classDef(classTy->decl, at);
  if (!owner || global.definitionOf(owner) != cls || cls->isTypedUnion)
    return nullptr;
  Decl* defined = global.definitionOf(f, args);
  auto* chosen = defined && defined->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(defined) : f;
  if (written)
    *written = chosen;
  if (!chosen->body || (chosen->file && chosen->file->isImported) || chosen->target != UINT32_MAX)
    return nullptr;
  FunctionDecl* def = args.empty() ? chosen : global.instanceBody(chosen, definitionArguments(f, chosen, args), classTy);
  if (!def || !def->body || def->body->kind != NodeKind::BlockStmt || !static_cast<BlockStmt*>(def->body)->stmts.empty() || inlining.count(def) ||
      retypedPerElement(def) || def->params.size() != f->params.size())
    return nullptr;
  if (auto it = trivialDefinitions.find(def); it != trivialDefinitions.end())
    return it->second;
  const StructInfo& info = structFor(classTy, at);
  bool ok = info.bases.empty() && !info.polymorphic && !info.isUnion && info.anonymous.empty() && info.bitfields.empty();
  auto initialized = [&](VariableDecl* v)
  {
    for (const FunctionDecl::CtorInit& init : def->ctorInits)
      if (!init.member.empty() && init.member.last().symbol == v->name.last().symbol)
        return true;
    return false;
  };
  TemplateArgs classArgs = global.classArgsOf(canonicalClass(classTy, at));
  for (Decl* d : info.fieldDecls)
  {
    if (!ok)
      break;
    auto* v = d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d) : nullptr;
    const Ty* declared = v ? global.typeOfDecl(v) : nullptr;
    const Ty* ft = info.fieldTypes[fieldIndexOf(info, d)];
    ok = v && !v->name.empty() && !ft->isReference() && !(declared && declared->isReference()) && inlineScalar(ft);
    if (ok && v->init && !initialized(v))
    {
      Expr* init = instanceInitializer(v, classArgs);
      ok = init && trivialExpression(init, def);
    }
  }
  for (const FunctionDecl::CtorInit& init : def->ctorInits)
  {
    if (!ok)
      break;
    bool member = false;
    if (init.member.parts.size() == 1 && !init.member.last().hasTemplateArgs && !init.isPack)
      for (Decl* d : info.fieldDecls)
        member = member || (d->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(d)->name.empty() &&
                            static_cast<VariableDecl*>(d)->name.last().symbol == init.member.last().symbol);
    ok = member && init.args.size() <= 1 && (init.args.empty() || trivialExpression(init.args[0], def));
  }
  if (ok)
  {
    ArgsScope scope(*this, &args);
    Signature s = signatureOf(f);
    ok = s.hasThis && !s.hasSret && !s.variadic;
    for (size_t i = 0, slot = 1; ok && i < f->params.size(); ++i, ++slot)
      ok = slot < s.paramTys.size() && inlineScalar(s.paramTys[slot]) && !static_cast<ParamDecl*>(def->params[i])->isPack;
  }
  FunctionDecl* result = ok ? def : nullptr;
  trivialDefinitions.emplace(def, result);
  return result;
}

auto codegen::Emitter::inlineSlot(const std::string& key, const std::string& type) -> std::string
{
  std::string& slot = inlineSlots[key + " " + type];
  if (slot.empty())
  {
    slot = "%inl" + std::to_string(temp++);
    append(allocas, "  ", slot, " = alloca ", type, "\n");
  }
  return slot;
}

auto codegen::Emitter::inlinedBody(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, const std::string& thisArg, const std::string& sret, Span<Expr*> callArgs, Node* at) -> std::optional<Value>
{
  if (!sret.empty() || callArgs.size() != f->params.size())
    return std::nullopt;
  for (Expr* a : callArgs)
    if (!a || isPackExpansion(a) || a->kind == NodeKind::BraceInitExpr)
      return std::nullopt;
  FunctionDecl* written = nullptr;
  FunctionDecl* def = trivialDefinition(f, args, classTy, &written);
  if (!def)
    return std::nullopt;
  Signature s;
  const Ty* ret;
  {
    ArgsScope scope(*this, &args);
    s = signatureOf(f);
    ret = declType(f)->inner;
  }
  if (s.hasThis && thisArg.empty())
    return std::nullopt;
  Value result{"", types.voidType(), false};
  std::vector<std::string> bound;
  inlineCall(def, written, args, classTy, s, thisArg, callArgs, at, [&]
  {
    auto* statement = static_cast<BlockStmt*>(def->body)->stmts[0];
    if (statement->kind == NodeKind::ExprStmt)
      rvalue(static_cast<ExprStmt*>(statement)->expr);
    else
    {
      Expr* e = static_cast<ReturnStmt*>(statement)->value;
      if (ret->kind == TyKind::Void)
        rvalue(e);
      else if (ret->isReference())
      {
        e = boundInitializer(e, ret, e); // (`return {x};`)
        requireBinding(ret, e, false, "the result", e); // (`template<class T> T&& g(T&& x) { return x; }`, inlined: never emitted itself)
        result = {isAggregate(types.stripRef(ret)) ? rvalue(e).text : lvalue(e), ret, false};
      }
      else
        result = {convert(rvalue(e), ret, e, false, ConversionContext::Copy).text, ret, false}; // (a return copy-initializes its result)
    }
  }, &bound);
  // An address the call was given, returned (`return this;`, a reference parameter): named anew, as the callee's own
  // load of it named it, so that the result is not, by its name, the object the caller made (code generation tells
  // objects apart by their addresses' names: a temporary's is its own).
  if ((ret->isReference() || types.unqualified(ret)->kind == TyKind::Pointer) && std::find(bound.begin(), bound.end(), result.text) != bound.end())
  {
    std::string fresh = newTemp();
    append(fn, "  ", fresh, " = getelementptr i8, ptr ", result.text, ", i64 0\n");
    result.text = fresh;
  }
  return result;
}

auto codegen::Emitter::inlinedConstructor(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, const std::string& thisArg, const std::string& sret, Span<Expr*> callArgs, Node* at) -> std::optional<Value>
{
  if (!(f->flags & DF_Constructor) || thisArg.empty() || !sret.empty() || callArgs.size() != f->params.size())
    return std::nullopt;
  for (Expr* a : callArgs)
    if (!a || isPackExpansion(a) || a->kind == NodeKind::BraceInitExpr)
      return std::nullopt;
  FunctionDecl* written = nullptr;
  FunctionDecl* def = trivialConstructor(f, args, classTy, at, &written);
  if (!def)
    return std::nullopt;
  Signature s;
  {
    ArgsScope scope(*this, &args);
    s = signatureOf(f);
  }
  inlineCall(def, written, args, classTy, s, thisArg, callArgs, at, [&]
  {
    // The member initializers make no temporary (trivialConstructor), so nothing is destroyed
    // after them as the constructor itself destroys its own: the caller's live on.
    size_t temps = statementTemps.size();
    initializeMembers(thisArg, classTy, def->ctorInits, def);
    if (statementTemps.size() != temps)
      unsupported(def, "an inlined constructor whose member initializers made a temporary");
  });
  return Value{"", types.voidType(), false};
}

// A call in test code of a test function (design.md 8.7): the runner keeps this call's location for
// the frame the callee's body opens, its "called from" line.
auto codegen::Emitter::noteTestCall(FunctionDecl* f, const TemplateArgs& args, Node* at) -> void
{
  const FunctionDecl* caller = functionWrittenIn();
  if (!caller)
    caller = currentFunction; // (in a lambda that no function holds)
  if (!caller || !caller->testCode)
    return;
  Decl* definition = global.definitionOf(f, args); // (the frame is the body's, which may be out of the class)
  if (!definition || definition->kind != NodeKind::FunctionDecl || static_cast<FunctionDecl*>(definition)->testCode != 2)
    return;
  auto [line, column] = lineColumnOf(at->kind == NodeKind::CallExpr ? static_cast<CallExpr*>(at)->callee->token : at->token);
  emitCall("", "void @kpp_test_call(ptr " + cStringConstant(programPathOf(currentFile)) + ", i32 " + lineOperand(line) + ", i32 " +
                   std::to_string(column) + ")", false);
}

// What runs between a noted call and the frame that takes it (design.md 8.7), so that a noted site
// never reaches another function's frame. A constructor's member initializers run first and may
// throw: its site waits in a slot of its own until they are done.
auto codegen::Emitter::holdTestCall(const FunctionDecl* f) -> std::string
{
  if (f->testCode != 2)
    return {};
  std::string held = newTemp();
  append(allocas, "  ", held, " = alloca { ptr, i32, i32 }\n");
  emitCall("", "void @kpp_test_hold(ptr " + held + ")", false);
  return held;
}

auto codegen::Emitter::releaseTestCall(const std::string& held) -> void
{
  if (!held.empty())
    emitCall("", "void @kpp_test_release(ptr " + held + ")", false);
}

// A virtual call goes by the function it names: the overrider it reaches may open no frame.
auto codegen::Emitter::forgetTestCall(FunctionDecl* f) -> void
{
  if (f->testCode == 2 || (f->flags & (DF_Static | DF_Constructor)) || !currentClassTy || !isClass(currentClassTy))
    return;
  const StructInfo& info = structFor(currentClassTy, f);
  if (info.vtables.empty() || std::none_of(info.vtables[0].slots.begin(), info.vtables[0].slots.end(), [](const VtableSlot& s) { return s.overridesTest; }))
    return;
  if (int slot = slotOf(currentClassTy, f, f); slot >= 0 && info.vtables[0].slots[slot].overridesTest)
    emitCall("", "void @kpp_test_forget()", false);
}

// A failed check of a call shows the call's arguments, as the function took them (design.md 8.7): the
// values are already there when it fails, so a check that passes runs nothing for them. But for a
// class by value, which the callee owns and may change: a copy of its bytes, or, when the callee
// destroys it, no value.
auto codegen::Emitter::checkedCallOf(const AssertStmt* a) -> Node*
{
  if (!a->checksCall)
    return nullptr;
  Expr* e = a->cond;
  if (e->kind == NodeKind::BinaryExpr)
    e = static_cast<BinaryExpr*>(e)->lhs; // (`cond || __kppMessage(...)`: the parser's)
  return e->kind == NodeKind::UnaryExpr ? static_cast<UnaryExpr*>(e)->operand : e;
}

// (at the call itself: a conversion of one of its arguments, or of what it returns, goes by the same node. One without arguments
// has none to show: a call as any other)
auto codegen::Emitter::isCheckedCall(Span<Expr*> callArgs, Node* at) const -> bool
{
  return !callArgs.empty() && at == checkedCall && callArgs.begin() == static_cast<CallExpr*>(checkedCall)->args.begin();
}

auto codegen::Emitter::keepCheckedArguments(const std::vector<std::pair<const Ty*, std::string>>& list, size_t leading, Node* at) -> void
{
  for (size_t i = leading; i < list.size(); ++i)
  {
    const auto& [t, text] = list[i];
    size_t space = text.rfind(' ');
    CheckedArgument kept;
    if (t && space != std::string::npos && !isInitializerListType(types.unqualified(types.stripRef(t)))) // (a list has no text)
    {
      kept.type = types.unqualified(types.stripRef(t));
      kept.value = text.substr(space + 1);
      std::string passedAs = text.substr(0, space);
      if (!t->isReference() && isClass(kept.type) && passedAs == "ptr")
      {
        if (needsDestruction(kept.type, at))
          kept.type = nullptr;
        else
        {
          std::string copy = newObjectSlot(kept.type, at);
          copyBytes(copy, kept.value, kept.type, at);
          kept.value = copy;
        }
      }
      else if (!t->isReference())
        kept.scalar = std::move(passedAs);
    }
    checkedArguments.push_back(std::move(kept));
  }
}

auto codegen::Emitter::showCheckedArguments(const std::string& cond, Node* at) -> void
{
  if (checkedArguments.empty())
    return;
  std::string showL = newLabel("check.values"), goL = newLabel("check.go");
  append(fn, "  br i1 ", cond, ", label %", goL, ", label %", showL, "\n");
  startBlock(showL);
  for (const CheckedArgument& kept : checkedArguments)
  {
    FunctionDecl* show = kept.type ? global.findFreeFunction("__kppCallValue", {kept.type}, nullptr) : global.findFreeFunction("__kppCallValue", {}, nullptr);
    if (!show)
      unsupported(at, "a check of a call outside a test build");
    TemplateArgs args;
    if (!show->templateParams.empty())
      args.pairs.push_back({show->templateParams[0], kept.type});
    std::string value = kept.value;
    if (!kept.scalar.empty())
    {
      value = newTemp();
      append(allocas, "  ", value, " = alloca ", kept.scalar, "\n");
      append(fn, "  store ", kept.scalar, " ", kept.value, ", ptr ", value, "\n");
    }
    emitCall("", "void " + useFunction(show, args, nullptr, at) + "(" + (kept.type ? "ptr " + value : std::string()) + ")", true);
  }
  checkedArguments.clear();
  emitBranch(goL);
  startBlock(goL);
}

auto codegen::Emitter::callFunction(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy, const std::string& thisArg, const std::string& sret, Span<Expr*> callArgs, Node* at,
                                    const std::string& indirect, const std::vector<std::string>& leading, std::vector<std::string>* emitted) -> Value
{
  const std::function<void()>* before = std::exchange(beforeCall, nullptr);
  if (!classTy && (f->flags & DF_Static))
    if (TemplateArgs own = args; const Ty* declaring = classOfCode(f, own))
      return callFunction(f, own, declaring, thisArg, sret, callArgs, at, indirect, leading, emitted);
  // A closure's call operator (the resolver's closureCallOperator) is called as its lambda
  // (memberCall: `o(41)` through a class derived from closures); any other call of it (`o.operator()(41)`)
  // is not followed yet, never a call of a function of its name.
  if (global.closureOfCallOperator(f))
    unsupported(at, "a call of a lambda's call operator by its name, through a class derived from its closure");
  if ((f->flags & DF_Delete) && global.definitionOf(f, args) == f) // a deleted template's explicit specialisation is no deleted function
    unsupported(at, "a call to the deleted function " + writtenName(f));
  if (global.isExternC(f))
    if (std::optional<Value> v = atomicBuiltin(f, callArgs, at))
      return *v;
  if (f->flags & DF_Default)
    return defaultedCall(f, classTy, thisArg, callArgs, at);
  if (!conditionHolds(f))
  {
    if (before)
      (*before)();
    return {"", types.voidType(), false}; // conditional(false): no call, arguments not evaluated
  }
  // More arguments than parameters (no C `...`, no pack) is never a call that drops some: the checker's error, and this one
  // where it let one through (until 2026-11-10 a trivial function's inlined body took the first ones, silently).
  // Hidden when an argument holds the checker's error (a Text's arguments left unpacked: one is no piece of a Text).
  if (!(f->flags & DF_Variadic) && leading.size() + callArgs.size() > f->params.size() &&
      std::none_of(f->params.begin(), f->params.end(), [](Decl* p) { return static_cast<ParamDecl*>(p)->isPack; }) &&
      std::none_of(callArgs.begin(), callArgs.end(), [&](Expr* e) { return isPackExpansion(e); }))
    unsupported(at, "a call to " + writtenName(f) + " with " + std::to_string(leading.size() + callArgs.size()) + " arguments, which takes " +
                      std::to_string(f->params.size()) + " (and the overload resolution let it through)",
                std::none_of(callArgs.begin(), callArgs.end(), [&](Expr* e) { return e && holdsCheckerError(e); }));
  // A call whose arguments the checker matched by type (design.md 32) holds a DefaultArgumentExpr for each default
  // before the last argument given: emitted here as a default left out at the end is, so never inlined as written.
  bool defaultsBetween = std::any_of(callArgs.begin(), callArgs.end(), [](Expr* e)
                                     { return e && (e->kind == NodeKind::DefaultArgumentExpr || e->kind == NodeKind::PackElementExpr); });
  const bool made = madeArgument.argument && std::find(callArgs.begin(), callArgs.end(), madeArgument.argument) != callArgs.end();
  if (indirect.empty() && sh.inlineTrivial && leading.empty() && !emitted && !isCheckedCall(callArgs, at) && !defaultsBetween &&
      !made && !before)
  {
    if (std::optional<Value> v = inlinedIdentity(f, args, callArgs, at))
      return *v;
    if (std::optional<Value> v = inlinedBody(f, args, classTy, thisArg, sret, callArgs, at))
      return *v;
    if (std::optional<Value> v = inlinedConstructor(f, args, classTy, thisArg, sret, callArgs, at))
      return *v;
  }
  std::string name = indirect;
  if (name.empty())
  {
    struct Direct { bool& flag; bool saved; ~Direct() { flag = saved; } } direct{callingDirectly, std::exchange(callingDirectly, true)};
    name = useFunction(f, args, classTy, at);
  }
  Signature s;
  const Ty* ret;
  {
    ArgsScope scope(*this, &args);
    s = signatureOf(f);
    ret = declType(f)->inner;
  }
  std::string argText;
  size_t slot = 0;
  if (s.hasThis)
  {
    if (thisArg.empty())
      unsupported(at, "a method call without an object");
    append(argText, "ptr ", thisArg);
    ++slot;
  }
  std::string resultAddr = sret;
  bool resultTemp = false; // a temporary for the result, owned by the statement once the call returned it
  // A C function's struct result that comes back in registers (cPassing): no slot argument; the
  // registers are stored into the slot after the call.
  bool cFunction = isCFunction(f);
  CPassing cResult;
  if (s.hasSret && cFunction)
    cResult = cPassing(ret, at);
  if (s.hasSret)
  {
    if (resultAddr.empty())
    {
      resultAddr = newObjectSlot(ret, at);
      resultTemp = true;
    }
    if (cResult.inMemory)
      append(argText, std::string(argText.empty() ? "" : ", "), cSlotArgument(cFunction ? ret : nullptr, at), resultAddr);
    ++slot;
  }
  // The arguments with their types (a variadic one's its own), each as argumentText gives it; a C
  // function's structs by value lowered after (lowerCArguments).
  std::vector<std::pair<const Ty*, std::string>> argList;
  size_t position = slot;
  // A parameter's default argument, evaluated at the call site (the expression's literals belong to the callee's file; a
  // `caller` location to this one). A template's are the ones of the callee's own instantiation, typed under its
  // arguments (`ScrollBar(const Style* s = &Policy::defaultStyle)` with Policy = VerticalPolicy).
  FunctionDecl* instance = nullptr;
  auto defaultArgument = [&](size_t i, const Ty* pt) -> std::string
  {
    auto* pd = static_cast<ParamDecl*>(f->params[i]);
    if (!pd->defaultValue)
      unsupported(at, "a call to " + writtenName(f) + " without an argument for its parameter " +
                        (pd->name != UINT32_MAX ? sym(pd->name) : std::to_string(i + 1)) + " (and the overload resolution let it through)");
    if (!instance)
      instance = args.empty() ? f : global.instanceBody(f, args, classTy);
    OwnNodes own(*this);
    const CodeArguments argsHere(global, f, args);
    const Span<Decl*> params = i < instance->params.size() ? parametersOfDefault(instance, i, *argsHere.args, classTy) : Span<Decl*>{};
    Expr* value = i < params.size() ? static_cast<ParamDecl*>(params[i])->defaultValue : nullptr;
    if (!value)
      unsupported(at, "the default argument of " + writtenName(f) + " missing from its instantiation");
    if (instance != f)
      useCopy(instance->params[i]); // (its errors, which the instance's walk found, count)
    // Emitted from the callee's declaration: its own node (and file) for what it reports,
    // not the caller's token read in the callee's file.
    DefaultArgumentScope scope(*this, at, f->file);
    if (value->kind == NodeKind::CallerExpr)
      return "ptr " + callerSiteLocation(pt);
    noteDefault(pd);
    // Names in it are the callee's (`Limits<ModifierValueType>::max()` with the class's
    // `using ModifierValueType = double;`), not those of the caller's scope.
    Restore<Decl*> contextRestore(initializerOf);
    initializerOf = instance;
    // (CharacterModifier<double>'s ModifierValueType)
    ArgsScope calleeArgs(*this, argsHere.args->empty() && !retyped.called ? currentArgs : argsHere.args);
    // A bare static member is the callee's class instance's (`int scaled(int n = scale)` in Box<T>
    // called as Box<int>().scaled(): Box<int>::scale), not the caller's class's, nor the
    // template's own object (until 2026-11-10 a call from main read a global made for Box itself,
    // holding the initializer: E's battery a2).
    Restore<const Ty*> classRestore(currentClassTy);
    if (classTy)
      currentClassTy = classTy;
    UnevaluatedPacks packs(*this, params);
    return argumentText(pt, value, value);
  };
  for (const std::string& text : leading)
  {
    argList.push_back({position < s.paramTys.size() ? s.paramTys[position] : nullptr, text});
    ++position;
  }
  for (Expr* arg : callArgs)
  {
    if (isPackExpansion(arg))
    {
      Expr* pattern = static_cast<UnaryExpr*>(arg)->operand;
      forEachPackElement(pattern, at, [&](size_t)
      {
        const Ty* pt = position < s.paramTys.size() ? s.paramTys[position] : nullptr;
        std::string text = argumentText(pt, pattern, at);
        argList.push_back({pt, std::move(text)});
        ++position;
      });
      continue;
    }
    const Ty* pt = position < s.paramTys.size() ? s.paramTys[position] : nullptr;
    std::string text;
    if (arg && arg->kind == NodeKind::DefaultArgumentExpr)
      text = defaultArgument(static_cast<DefaultArgumentExpr*>(arg)->param, pt);
    else if (arg && arg->kind == NodeKind::PackElementExpr)
    {
      // One element of a pack expansion the checker moved apart (design.md 32): its pattern for that element alone.
      auto* element = static_cast<PackElementExpr*>(arg);
      bool found = false;
      forEachPackElement(element->pattern, at, [&](size_t i)
      {
        if (i != element->index)
          return;
        text = argumentText(pt, element->pattern, at);
        found = true;
      });
      if (!found)
        unsupported(at, "element " + std::to_string(element->index + 1) + " of a pack expansion the pack has not");
    }
    else
      text = argumentText(pt, arg, at);
    if (emitted)
      emitted->push_back(text);
    argList.push_back({pt ? pt : arg->ty ? withCurrentArgs(types.unqualified(types.stripRef(arg->ty))) : nullptr, std::move(text)});
    ++position;
  }
  if (isCheckedCall(callArgs, at))
    keepCheckedArguments(argList, leading.size(), at);
  std::vector<std::string> passed; // (as argumentText gave them, before a C call's lowering: handOverArguments)
  for (auto& [t, text] : argList)
    passed.push_back(text);
  if (cFunction)
    lowerCArguments(argList, s.hasSret && cResult.inMemory, at);
  for (auto& [t, text] : argList)
    append(argText, std::string(argText.empty() ? "" : ", "), text);
  if (cFunction && indirect.empty() && takesCallersFrame(f))
    append(argText, ", ptr ", callersFrame()); // (a setjmp on Windows: useFunction's comment)
  size_t provided = position - slot; // argument values emitted (pack expansions counted element by element)
  // Parameters the call left out take their default arguments (defaultArgument), at their places among the instance's
  // parameters, where a pack has one per element: a pack before other parameters may have any number (`d(5)` of
  // `template<typename... A> d(A... a, i32 x = 7)` none, `d<i32, i32>(1, 2)` two before x's default). Until 2026-11-30 a
  // parameter's place was taken to be its declaration's: `d(5)` had x without an argument, and `d<i32, i32>(1, 2)` x
  // never given its default.
  size_t packs = 0, single = 0;
  for (Decl* p : f->params)
    ++(static_cast<ParamDecl*>(p)->isPack ? packs : single);
  size_t instanceParams = s.paramTys.size() - slot;
  size_t width = packs == 1 && !s.variadic && instanceParams >= single ? instanceParams - single : 0; // (the pack's elements)
  for (size_t i = 0, at = 0; i < f->params.size(); ++i)
  {
    bool pack = static_cast<ParamDecl*>(f->params[i])->isPack;
    if (pack && packs > 1)
      break; // (after several packs, no parameter is left out)
    if (!pack && at >= provided)
    {
      const Ty* pt = position < s.paramTys.size() ? s.paramTys[position] : nullptr;
      std::string text = defaultArgument(i, pt);
      append(argText, std::string(argText.empty() ? "" : ", "), text);
      passed.push_back(text);
      ++position;
    }
    at += pack ? width : 1;
  }
  checkArgumentCount(at, position - slot, s.paramTys.size() - slot, s.variadic);
  if (before)
    (*before)();
  handOverArguments(passed);
  // (whether the function called has AVX, which avxCall compares with the caller's: a virtual call's override may differ)
  int avx = indirect.empty() ? int(x86Level(f->target) >= 7) : -1;
  std::string sig = (s.variadic || !indirect.empty()) ? signatureText(s) + " " : s.returnType + " ";
  if (cFunction)
  {
    auto [returnType, params] = cDeclaration(f, s);
    sig = (s.variadic || !indirect.empty()) ? returnType + " (" + withoutParameterAttributes(params) + ") " : returnType + " ";
    if (!cResult.inMemory)
    {
      // The result in registers, stored into the slot part by part.
      std::string r = newTemp();
      calleeAvx = avx;
      emitCall(r + " = ", sig + name + "(" + argText + ")", false);
      for (size_t i = 0; i < cResult.parts.size(); ++i)
      {
        std::string part = r;
        if (cResult.parts.size() > 1)
        {
          part = newTemp();
          append(fn, "  ", part, " = extractvalue ", returnType, " ", r, ", ", decimal(i), "\n");
        }
        // (each part's type covers exactly the struct's bytes it holds: i32 for the last four; AAPCS64's
        // wider ones are stored narrowed)
        storeCPart(resultAddr, cResult.offsets[i], cResult.parts[i], part, cResult.size - cResult.offsets[i], true);
      }
      if (resultTemp)
        statementTemps.push_back({resultAddr, ret});
      return {resultAddr, ret, sret.empty()};
    }
  }
  noteTestCall(f, args, at);
  // C functions throw no kpp exception: a call to one is a plain call. An `extern "C"` function that a
  // kpp body defines is kpp's own, whichever declaration the call names, and may throw as any does
  // (the game's Lua: lua_error throws Lua's error; until 2026-11-15 its callers' cleanups and handlers
  // never ran, spec language/extern_c_function_defined_in_kpp_throws_to_its_callers).
  // And a function whose definition is noexcept throws nothing to its caller (callMayThrow).
  bool mayThrow = callMayThrow(f, args, !indirect.empty());
  calleeAvx = avx;
  if (s.returnType == "void")
  {
    emitCall("", sig + name + "(" + argText + ")", mayThrow);
    if (resultTemp)
      statementTemps.push_back({resultAddr, ret}); // not before: a call that throws built no result to destroy
    if (s.hasSret)
      return {resultAddr, ret, sret.empty()};
    return {"", types.voidType(), false};
  }
  std::string r = newTemp();
  emitCall(r + " = ", sig + name + "(" + argText + ")" + (cFunction && cReturnsTwice(f) ? " returns_twice" : ""), mayThrow);
  return {r, ret, false};
}

auto codegen::Emitter::defaultedCall(FunctionDecl* f, const Ty* classTy, const std::string& thisArg, Span<Expr*> args, Node* at) -> Value
{
  if (!classTy && thisArg.empty() && args.empty() && (f->flags & DF_Constructor) && f->parent && f->parent->kind == NodeKind::EnumDecl)
  {
    // `E() = default;` of a kpp enum, called as `E()`: the implicit default constructor written out, the zero value
    // (design.md 8.4, 29; kovarex 2026-11-21, the game's RailLayer).
    const Ty* e = at && static_cast<Expr*>(at)->ty ? types.unqualified(types.stripRef(static_cast<Expr*>(at)->ty)) : types.enumType(f->parent);
    return {"0", e};
  }
  if (!classTy || thisArg.empty())
    unsupported(at, "a defaulted function without its object");
  const Ty* t = types.unqualified(types.stripRef(classTy));
  std::string src;
  if (!args.empty())
  {
    if (args.size() != 1)
      unsupported(at, "a defaulted function with " + std::to_string(args.size()) + " arguments");
    if (args[0] == madeArgument.argument)
      return defaultedOperation(f, t, thisArg, madeArgument.text.substr(4), at); // (`ptr` and its address)
    // A value of another type, neither t nor a class derived from it, for an assignment or a
    // comparison (`n = "abc"`, `m = String("def")` through Name's implicit constructors,
    // `fixedPoint == 0`): made a temporary of t first, the value evaluated once.
    const Ty* argTy = args[0]->ty ? withCurrentArgs(types.unqualified(types.stripRef(args[0]->ty))) : nullptr;
    std::vector<std::pair<std::string, uint32_t>> path;
    bool related = argTy && isClass(argTy) && !types.isDependent(argTy) &&
                   (canonicalClass(argTy, at) == canonicalClass(t, at) || basePath(argTy, t, path, at));
    // (`data.previewIcons = {Signal(4), Signal(5)}` through a defaulted `operator=(Icons&&)`:
    // the list makes the temporary, as list-initialization of t.)
    bool list = args[0]->kind == NodeKind::BraceInitExpr && !static_cast<BraceInitExpr*>(args[0])->text; // (a Text's packed arguments are no list)
    if (((argTy && argTy->isKnown() && !related) || list) && !(f->flags & (DF_Constructor | DF_Destructor)) && isClass(t))
    {
      if (!list && isClass(argTy) && !types.isDependent(argTy) && f->params.size() == 1)
      {
        // (what a conversion function refers to is assigned from, or compared with, where it is: `text = wrapper;`)
        const TemplateArgs classArgs = global.classArgsOf(t);
        const Ty* parameter = nullptr;
        {
          ArgsScope scope(*this, &classArgs);
          parameter = declType(f->params[0]);
        }
        if (parameter && parameter->isReference())
          if (std::optional<std::string> bound = boundByConversion(parameter, args[0], false, at))
            return defaultedOperation(f, t, thisArg, *bound, at);
      }
      return defaultedOperation(f, t, thisArg, convertedTemporary(t, args[0], at), at);
    }
    Value v = rvalue(args[0]);
    if (!isClass(v.ty))
    {
      // A vector the checker could not type (an SSE operation clang's intrin.h has as a macro,
      // _mm_shuffle_ps) given to a defaulted copy or move of a class that wraps it (float32x4
      // wrapping __m128): the class made of it by its constructor, as a typed one is above
      // (constructFromVector), the object itself or, for an assignment, a temporary assigned from.
      if (v.ty && v.ty->kind == TyKind::Vector && isClass(t))
      {
        if (f->flags & DF_Constructor)
        {
          constructFromVector(thisArg, t, v, false, at);
          return {"", types.voidType(), false};
        }
        std::string tmp = newObjectSlot(t, at);
        constructFromVector(tmp, t, v, true, at);
        if (needsDestruction(t, at))
          statementTemps.push_back({tmp, t}); // destroyed with the statement's other temporaries
        return defaultedOperation(f, t, thisArg, tmp, at);
      }
      // For defaulted comparisons (operator==, operator<=>), convert the scalar to
      // a temporary of the class type through its converting constructor, e.g. `fixedPoint == 0`.
      if (!(f->flags & (DF_Constructor | DF_Destructor)) && isClass(t))
        src = convertedTemporary(t, args[0], at);
      else
        unsupported(at, "a defaulted function given a non-class");
    }
    if (src.empty())
    {
      src = v.text;
      if (classKey(v.ty) != classKey(t) && !baseAddress(v.ty, t, v.text, src, at))
        unsupported(at, "a defaulted function given an unrelated class");
    }
  }
  return defaultedOperation(f, t, thisArg, src, at);
}

auto codegen::Emitter::defaultedOperation(FunctionDecl* f, const Ty* t, const std::string& thisArg, const std::string& src, Node* at) -> Value
{
  Given given = Given::ConstLvalue;
  if (!f->params.empty())
  {
    TemplateArgs cargs = global.classArgsOf(canonicalClass(t, at));
    ArgsScope scope(*this, &cargs);
    if (const Ty* pt = declType(f->params[0]))
      given = GlobalScope::givenAs(pt);
  }
  if (f->flags & DF_Constructor)
  {
    if (src.empty())
    {
      storeZero(t, thisArg, at);
      initializeMembers(thisArg, t, {}, at, false, true);
      return {"", types.voidType(), false};
    }
    memberwiseConstruct(thisArg, src, t, at, given);
    return {"", types.voidType(), false};
  }
  if (f->flags & DF_Destructor)
  {
    destroyMembers(thisArg, t, at);
    return {"", types.voidType(), false};
  }
  if (!f->name.empty() && f->name.last().special == 2 && !src.empty())
  {
    P op = P(f->name.last().opToken);
    if (op == P::Assign)
    {
      memberwiseAssign(thisArg, src, t, at, given);
      return {thisArg, types.lref(t), false};
    }
    const bool changeable = given == Given::Lvalue || given == Given::Ending; // (of the copies that it takes by value)
    if (op == P::EqEq || op == P::NotEq)
    {
      Value eq = memberwiseEqual(thisArg, src, t, changeable, at);
      if (op == P::EqEq)
        return eq;
      std::string r = newTemp();
      append(fn, "  ", r, " = xor i1 ", eq.text, ", true\n");
      return {r, types.boolType(), false};
    }
    if (op == P::Spaceship)
    {
      // `operator<=>(const T&) const = default`: the order of the bases and members as the
      // value of `a <=> b` (inlined at a call; emitFunction moves it to the result slot).
      return orderingObject(memberwiseOrder(thisArg, src, t, f, at), at);
    }
  }
  unsupported(at, "the defaulted function " + writtenName(f));
}

auto codegen::Emitter::memberwiseEqual(const std::string& a, const std::string& b, const Ty* t, bool changeable, Node* at) -> Value
{
  const StructInfo& info = structFor(t, at);
  ClassDecl* const of = classDef(t->decl, at);
  std::string result = "true", slot, done;
  auto combine = [&](const std::string& v)
  {
    if (result == "true")
    {
      result = v;
      return;
    }
    std::string r = newTemp();
    append(fn, "  ", r, " = and i1 ", result, ", ", v, "\n");
    result = r;
  };
  // The first part that differs decides ([class.compare.default] 8): the code that compares part pt runs where those before it
  // are equal alone. What only loads and compares is combined with them, without a branch.
  auto part = [&](const std::string& pa, const std::string& pb, const Ty* pt, bool changes)
  {
    if (result != "true" && !comparedInPlace(pt, of, changes, at))
    {
      if (done.empty())
      {
        slot = "%equal" + std::to_string(temp++);
        done = newLabel("equal.done");
        append(allocas, "  ", slot, " = alloca i1\n");
      }
      std::string next = newLabel("equal.next");
      append(fn, "  store i1 ", result, ", ptr ", slot, "\n");
      append(fn, "  br i1 ", result, ", label %", next, ", label %", done, "\n");
      blockTerminated = true;
      startBlock(next);
      result = "true";
    }
    combine(partsEqual(pa, pb, pt, of, changes, at).text);
  };
  for (auto& [baseDef, index] : info.bases)
    part(gep(info.name, a, index), gep(info.name, b, index), info.fieldTypes[index], changeable);
  for (Decl* d : info.fieldDecls)
  {
    uint32_t index = fieldIndexOf(info, d);
    const Ty* ft = info.fieldTypes[index];
    std::string fa = gep(info.name, a, index), fb = gep(info.name, b, index);
    if (d->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(d)->bitfield)
    {
      for (auto [field, bits, fieldTy] : bitfieldsOfUnit(t, d, at)) // (never the unit's other bits)
        combine(compare(P::EqEq, loadBitfield(fa, *bits, fieldTy, at), loadBitfield(fb, *bits, fieldTy, at), at).text);
      continue;
    }
    part(fa, fb, ft, changeable || (d->flags & DF_Mutable));
  }
  if (done.empty())
    return {result, types.boolType(), false};
  append(fn, "  store i1 ", result, ", ptr ", slot, "\n");
  emitBranch(done);
  startBlock(done);
  return load(slot, types.boolType(), at);
}

auto codegen::Emitter::comparedInPlace(const Ty* t, ClassDecl* of, bool changeable, Node* at) -> bool
{
  if (t->kind == TyKind::Array)
    return false;
  using By = GlobalScope::PartComparison::By;
  const GlobalScope::PartComparison c = global.partComparison(uint32_t(P::EqEq), t, of, changeable);
  if (c.by == By::Alternatives)
    return typedUnionKeyed(typedUnionOf(t, at), t, false, at).has_value();
  const Ty* parts = c.by == By::Parts ? c.type : c.by == By::Function && (c.function->flags & DF_Default) ? c.in : nullptr;
  if (!parts)
    return c.by == By::BuiltIn;
  const StructInfo& info = structFor(parts, at);
  ClassDecl* const def = classDef(parts->decl, at);
  const bool copies = c.by == By::Function && global.comparesCopies(c.function, parts);
  return std::all_of(info.bases.begin(), info.bases.end(), [&](auto& base) { return comparedInPlace(info.fieldTypes[base.second], def, copies, at); }) &&
         std::all_of(info.fieldDecls.begin(), info.fieldDecls.end(),
                     [&](Decl* d) { return comparedInPlace(info.fieldTypes[fieldIndexOf(info, d)], def, copies || (d->flags & DF_Mutable), at); });
}

auto codegen::Emitter::comparedObjects(const GlobalScope::PartComparison& c, const std::string& a, const std::string& b, const Ty* t, Node* at)
  -> std::pair<std::string, std::string>
{
  std::string l = a, r = b;
  if (canonicalClass(t, at) != canonicalClass(c.in, at) && !(baseAddress(t, c.in, a, l, at) && baseAddress(t, c.in, b, r, at)))
    unsupported(at, "a defaulted comparison of a class that has its base twice");
  return {l, r};
}

auto codegen::Emitter::bitfieldsOfUnit(const Ty* t, Decl* first, Node* at) -> std::vector<UnitField>
{
  const StructInfo& info = structFor(t, at);
  // (each field's declared type, as the layout reads it: the unit's own is no field's, a byte array
  // off Windows, `uint8[2]`, and on Windows the first field's, an int beside `unsigned b : 4`)
  TemplateArgs classArgs = global.classArgsOf(canonicalClass(t, at));
  std::vector<UnitField> out;
  for (Decl* m : unitMembers(info, classDef(t->decl, at), first))
  {
    const BitfieldInfo* bits = bitfieldIn(info, m);
    if (!bits || static_cast<VariableDecl*>(m)->name.empty())
      continue;
    const Ty* declared = global.typeOfDeclIn(m, classArgs);
    if (!declared || !declared->isKnown())
      unsupported(at, "a bit field of unknown type in a defaulted comparison");
    out.push_back({m, bits, types.unqualified(types.stripRef(declared))});
  }
  return out;
}

auto codegen::Emitter::partsEqual(const std::string& a, const std::string& b, const Ty* t, ClassDecl* of, bool changeable, Node* at) -> Value
{
  if (t->kind == TyKind::Array)
    return arraysEqual(a, b, t, of, changeable, at);
  using By = GlobalScope::PartComparison::By;
  const GlobalScope::PartComparison c = global.partComparison(uint32_t(P::EqEq), t, of, changeable);
  switch (c.by)
  {
    case By::BuiltIn:
      return compare(P::EqEq, load(a, t, at), load(b, t, at), at);
    case By::Alternatives:
      return typedUnionEqual(typedUnionOf(t, at), a, b, t, at); // the alternative held, then its values (design.md 8.5)
    case By::Parts:
      return memberwiseEqual(a, b, t, false, at);
    case By::Function:
      if (c.function->flags & DF_Default)
      {
        auto [l, r] = comparedObjects(c, a, b, t, at);
        return memberwiseEqual(l, r, c.in, global.comparesCopies(c.function, c.in), at);
      }
      break;
    case By::Ambiguous:
      fail(at, "two operator== take a " + types.toString(t, &symbols) + " equally well");
    case By::Converted: case By::Separately: case By::Nothing: break; // (Nothing: "has no operator==")
  }
  const size_t mark = statementTemps.size();
  Value equal = convert(comparedAt(P::EqEq, a, b, t, c, changeable, at), types.boolType(), at, false, ConversionContext::Direct);
  destroyTempsFrom(mark);
  return equal;
}

auto codegen::Emitter::arraysEqual(const std::string& a, const std::string& b, const Ty* t, ClassDecl* of, bool changeable, Node* at) -> Value
{
  if (!t->count || !t->inner)
    unsupported(at, "a defaulted comparison of an array member without its length");
  std::string slot = "%equal" + std::to_string(temp++), index = "%index" + std::to_string(temp++);
  append(allocas, "  ", slot, " = alloca i1\n  ", index, " = alloca i64\n");
  append(fn, "  store i1 true, ptr ", slot, "\n  store i64 0, ptr ", index, "\n");
  std::string arrayType = llType(t, at);
  std::string cond = newLabel("arrayequal.cond"), body = newLabel("arrayequal.body"), next = newLabel("arrayequal.next"), done = newLabel("arrayequal.done");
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
  Value same = partsEqual(ea, eb, t->inner, of, changeable && !t->isConst, at);
  append(fn, "  store i1 ", same.text, ", ptr ", slot, "\n");
  append(fn, "  br i1 ", same.text, ", label %", next, ", label %", done, "\n");
  blockTerminated = true;
  startBlock(next);
  std::string i2 = newTemp();
  append(fn, "  ", i2, " = add i64 ", i, ", 1\n  store i64 ", i2, ", ptr ", index, "\n");
  emitBranch(cond);
  startBlock(done);
  return load(slot, types.boolType(), at);
}

auto codegen::Emitter::comparedAt(P op, const std::string& a, const std::string& b, const Ty* t, const GlobalScope::PartComparison& c, bool changeable, Node* at) -> Value
{
  if (c.by != GlobalScope::PartComparison::By::Converted)
    return comparedAt(op, a, t, b, t, !changeable, at, c.function, c.member);
  // The built-in operator on what the two objects convert to: no operator of their class's takes them.
  const Ty* object = changeable ? t : types.qualified(t, true, false);
  const Value l = convert(Value{a, object, false, Value::Category::Lvalue}, c.converted, at, false, ConversionContext::Copy);
  const Value r = convert(Value{b, object, false, Value::Category::Lvalue}, c.converted, at, false, ConversionContext::Copy);
  return op == P::Spaceship ? orderingObject(orderOfScalars(l, r, at), at) : compare(op, l, r, at);
}

auto codegen::Emitter::comparedAt(P op, const std::string& a, const Ty* ta, const std::string& b, const Ty* tb, bool asConst, Node* at, FunctionDecl* chosen,
                                  bool member) -> Value
{
  VariableDecl& va = comparedVariables.emplace_back();
  VariableDecl& vb = comparedVariables.emplace_back();
  NameExpr& na = comparedNames.emplace_back();
  NameExpr& nb = comparedNames.emplace_back();
  BinaryExpr& cmp = comparisons.emplace_back();
  for (VariableDecl* v : {&va, &vb})
  {
    v->kind = NodeKind::VariableDecl;
    v->token = at ? at->token : 0;
    v->file = currentFile;
  }
  for (auto [n, v, t] : {std::tuple{&na, &va, ta}, std::tuple{&nb, &vb, tb}})
  {
    n->kind = NodeKind::NameExpr;
    n->token = at ? at->token : 0;
    n->resolved = v;
    n->ty = types.lref(asConst ? types.qualified(t, true, false) : t);
  }
  cmp.kind = NodeKind::BinaryExpr;
  cmp.token = at ? at->token : 0;
  cmp.lhs = &na;
  cmp.rhs = &nb;
  cmp.op = uint32_t(op);
  cmp.isKeyword = false;
  cmp.ty = op == P::Spaceship ? orderingType() : types.boolType();
  Restore restoreRecorded(choicesRecorded);
  if (chosen)
  {
    cmp.call = OperatorCall::Function;
    cmp.callee = chosen;
    cmp.calleeMember = member;
    choicesRecorded = true;
  }
  locals[&va] = Local{a, ta, false};
  locals[&vb] = Local{b, tb, false};
  struct Forget
  {
    ~Forget()
    {
      locals.erase(x);
      locals.erase(y);
    }

    std::unordered_map<Decl*, Local>& locals;
    Decl* x;
    Decl* y;
  } forget{locals, &va, &vb};
  return rvalue(&cmp);
}

auto codegen::Emitter::vectorFromList(Span<Expr*> values, const Ty* t, Node* at) -> Value
{
  t = types.unqualified(types.stripRef(t));
  // (until 2026-11-29 one value was converted as the vector, a splat: `__m128 v = {x};` was (x, x, x, x),
  // where C++ has (x, 0, 0, 0); more values were unsupported)
  if (values.size() == 1 && values[0]->kind != NodeKind::BraceInitExpr && values[0]->ty && values[0]->ty->isKnown())
  {
    const Ty* given = types.unqualified(types.stripRef(values[0]->ty));
    if (given->kind == TyKind::Vector || isClass(given))
      return convert(rvalue(values[0]), t, at, true);
  }
  for (Expr* value : values)
    if (isPackExpansion(value))
      unsupported(at, "a pack expansion in the brace list of " + types.toString(t, &symbols));
  if (!t->inner || values.size() > t->count)
    fail(at, "a brace list of " + std::to_string(values.size()) + " values for " + types.toString(t, &symbols) + ", which has " +
                 std::to_string(t->count) + " lanes");
  std::string vector = "zeroinitializer";
  for (size_t i = 0; i < values.size(); ++i)
  {
    Value lane = values[i]->kind == NodeKind::BraceInitExpr ? braceScalar(static_cast<BraceInitExpr*>(values[i]), t->inner, at)
                                                            : convert(rvalue(values[i]), t->inner, at);
    std::string next = newTemp();
    append(fn, "  ", next, " = insertelement ", llType(t, at), " ", vector, ", ", llType(t->inner, at), " ", lane.text, ", i32 ",
          decimal(i), "\n");
    vector = next;
  }
  return {vector, t};
}

auto codegen::Emitter::braceScalar(BraceInitExpr* list, const Ty* t, Node* at) -> Value
{
  t = types.unqualified(types.stripRef(t));
  if (!t->isKnown() || isAggregate(t))
    unsupported(at, "a brace list as a value of " + types.toString(t, &symbols));
  if (t->kind == TyKind::Vector && list->designators.empty())
    return vectorFromList(list->args, t, at);
  if (list->designators.empty() && enumConstructs(t, list->args))
    return constructedEnum(t, list->args, at); // `return {};`, `f({})`, `d = {}`: a kpp enum's constructor (kovarex, 2026-11-11)
  if (list->args.empty())
  {
    if (t->kind == TyKind::Pointer || t->kind == TyKind::Nullptr)
      return {"null", t};
    if (t->kind == TyKind::MemberPointer)
      return convert(Value{"null", types.nullptrType()}, t, at);
    return {t->kind == TyKind::Float ? floatConstant(0, t->bits) : t->kind == TyKind::Vector ? "zeroinitializer" : "0", t};
  }
  if (list->args.size() == 1 && list->designators.empty())
  {
    Value v = rvalue(list->args[0]);
    return convert(v, t, at, false, isClass(v.ty) ? ConversionContext::Copy : ConversionContext::Unknown);
  }
  unsupported(at, "a brace list of " + std::to_string(list->args.size()) + " values as a value of " + types.toString(t, &symbols));
}

auto codegen::Emitter::nullPointerConstant(Expr* e) -> bool
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  if (!e || e->kind != NodeKind::LiteralExpr || static_cast<LiteralExpr*>(e)->literalKind != TokenKind::Number)
    return false;
  auto* l = static_cast<LiteralExpr*>(e);
  if (!l->file || !l->file->tokens || l->token >= l->file->tokens->size())
    return false;
  const Token& tok = (*l->file->tokens)[l->token];
  std::string_view text = l->file->text.substr(tok.offset, tok.length);
  return isZeroLiteral(text);
}

auto codegen::Emitter::handOverArguments(const std::vector<std::string>& texts) -> void
{
  for (const std::string& text : texts)
  {
    if (argumentObjects.empty())
      return;
    if (text.compare(0, 4, "ptr ") != 0)
      continue;
    std::string addr = text.substr(4);
    auto it = std::find(argumentObjects.begin(), argumentObjects.end(), addr);
    if (it == argumentObjects.end())
      continue;
    argumentObjects.erase(it);
    for (size_t i = statementTemps.size(); i-- > 0;)
      if (statementTemps[i].addr == addr && statementTemps[i].unwindOnly)
      {
        statementTemps.erase(statementTemps.begin() + i);
        break;
      }
  }
}

auto codegen::Emitter::argumentsNeverPassed() -> void
{
  for (const std::string& addr : argumentObjects)
    for (size_t i = statementTemps.size(); i-- > 0;)
      if (statementTemps[i].addr == addr && statementTemps[i].unwindOnly)
      {
        statementTemps[i].unwindOnly = false;
        break;
      }
}

auto codegen::Emitter::argumentCopy(const Ty* pt, const std::string& addr, Node* at, Given given) -> std::string
{
  if (!pt || pt->isReference() || !isClass(types.unqualified(pt)))
    return addr;
  const Ty* t = types.unqualified(pt);
  std::string copy = newObjectSlot(t, at);
  constructFrom(copy, addr, t, given, at);
  return copy;
}

auto codegen::Emitter::argumentText(const Ty* pt, Expr* arg, Node* at) -> std::string
{
  if (arg && arg == madeArgument.argument)
    return madeArgument.text;
  if (pt && types.unqualified(pt)->kind == TyKind::Void)
  {
    // A void parameter (design.md 8.5, void as a value): the argument evaluated, the value LLVM's empty struct.
    rvalue(arg);
    return "{} zeroinitializer";
  }
  if (arg->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(arg)->text)
    return "ptr " + textTemporary(static_cast<BraceInitExpr*>(arg), at); // a Text parameter's packed arguments (design.md 14)
  arg = boundListElement(arg, pt, at); // `Label l{{name}, 5};` with a `const Text& text`: name itself, not a copy of it
  if (pt && pt->isReference())
  {
    // A temporary binds a const lvalue reference or an rvalue reference, never a `T&` ([dcl.init.ref]
    // 5): the function would change the temporary and leave the argument as it was. (Until
    // 2026-11-05 made all the same: `bump(box)` with `bump(Holder&)` bumped a Holder made of box.)
    const Ty* element = types.stripRef(pt);
    while (element && element->kind == TyKind::Array)
      element = element->inner; // (`const int (&)[2]` refers to const: an array's const is its elements')
    bool takesTemporary = pt->kind == TyKind::RRef || types.stripRef(pt)->isConst || (element && element->isConst);
    // An rvalue reference binds no lvalue of its type (C++'s [dcl.init.ref] 5.4.4: `move(a)` says so;
    // one of another type converts to a temporary, which it binds). Until 2026-11-05 it bound the
    // variable itself: `take(a)` with `take(S&&)` left a moved from.
    if (pt->kind == TyKind::RRef && isLvalueExpression(arg) && arg->ty && arg->ty->isKnown() && !types.isDependent(arg->ty))
    {
      const Ty* given = types.unqualified(types.stripRef(arg->ty)), *bound = types.unqualified(types.stripRef(pt));
      std::vector<std::pair<std::string, uint32_t>> path; // (a derived class's lvalue no more than the class's own)
      if (given->kind != TyKind::Function && // (a function lvalue it binds: 5.3.1)
          (given == bound || (isClass(given) && isClass(bound) && (classKey(given) == classKey(bound) || basePath(given, bound, path, at)))))
        fail(at, "a " + types.toString(pt, &symbols) + " parameter given an lvalue of its type: an rvalue reference binds only a temporary or what move() gives, never the object itself");
    }
    auto refuseTemporary = [&](const char* made)
    {
      if (!takesTemporary)
        fail(at, "a " + types.toString(pt, &symbols) + " parameter given " + made +
                     ": a non-const lvalue reference binds only an object of its type, never a temporary made for it, which the function would change instead");
    };
    // `f("abc")` with `f(const char (&)[4])`, or `const T&` with T = char[4]: the literal's own
    // chars (the checker types it as the pointer it decays to, which is their address).
    if (types.unqualified(types.stripRef(pt))->kind == TyKind::Array && stringLiteralArray(arg, arg->ty, types))
      return "ptr " + rvalue(arg).text;
    // `sum(Three{1, 2, 3})` (`using Three = const int[3]`), `sum({1, 2, 3})`, with `sum(const int (&)[3])`:
    // a temporary array the list initializes, the elements it leaves out value-initialized
    // ([dcl.init.list] 3.10), destroyed with the statement's temporaries; a non-const reference binds
    // none. (Until 2026-11-05 "does not support the expression kind BraceInitExpr", once D's 94b4c0f7
    // made overload resolution choose such a candidate; the named form until 2026-11-08.)
    if (const Ty* array = types.unqualified(types.stripRef(pt)); array->kind == TyKind::Array && isArrayBraces(arg))
    {
      refuseTemporary(arg->kind == NodeKind::BraceInitExpr ? "a braced list" : "a temporary array");
      return "ptr " + arrayTemporary(arg, array, at);
    }
    if (isAggregate(types.stripRef(pt)))
    {
      const Ty* cls = types.stripRef(pt);
      if (arg->kind == NodeKind::BraceInitExpr && isInitializerListType(cls))
      {
        refuseTemporary("a braced list");
        return "ptr " + initializerListTemporary(cls, static_cast<BraceInitExpr*>(arg), at); // `max({a, b, c})`
      }
      if (arg->kind == NodeKind::BraceInitExpr && isClass(cls))
      {
        refuseTemporary("a braced list");
        return "ptr " + convertedTemporary(cls, arg, at); // `f({a, b, c})` with `f(const Rect&)`
      }
      if (arg->kind == NodeKind::BraceInitExpr && isLambda(cls))
      {
        refuseTemporary("a braced list");
        return "ptr " + constructClosure(cls, Span<Expr*>{&arg, 1}, "", at).text; // `f({})` with `f(const decltype(compare)&)`
      }
      const Ty* argTy = arg->ty && arg->ty->isKnown() && types.stripRef(arg->ty)->isKnown() && !types.isDependent(arg->ty) ? types.stripRef(arg->ty) : nullptr;
      if (argTy && isClass(cls) && !isClass(argTy))
      {
        refuseTemporary(("an argument of type " + types.toString(argTy, &symbols)).c_str());
        return "ptr " + convertedTemporary(cls, arg, at); // `f("text")` with `f(const String&)`, a lambda with `f(const Function<void()>&)`
      }
      if (argTy && isClass(cls) && isClass(argTy) && classKey(argTy) != classKey(cls) && !isOrDerivesFrom(argTy, cls, at))
      {
        // `f(view)` with `f(const String&)`, `f(lowercase)` through `operator const String&()`
        if (std::optional<std::string> bound = boundByConversion(pt, arg, false, at))
          return "ptr " + *bound;
        refuseTemporary(("an argument of type " + types.toString(argTy, &symbols)).c_str());
        if (typedUnionOf(cls, at))
          return "ptr " + convertedTemporary(cls, arg, at); // `report(Patrolling{3})` with `report(const AIState&)`
      }
      Value o = rvalue(arg);
      if (o.ty && o.ty->kind == TyKind::Vector && isClass(cls) && (cls->isConst || pt->kind == TyKind::RRef))
      {
        // A vector the checker could not type (an SSE operation clang's intrin.h has as a macro)
        // for a `const T&` or `T&&` of a class that wraps it: a temporary made of it by the
        // class's constructor (constructFromVector), destroyed with the statement's.
        const Ty* made = types.unqualified(cls);
        std::string tmp = newObjectSlot(made, at);
        constructFromVector(tmp, made, o, true, at);
        if (needsDestruction(made, at))
          statementTemps.push_back({tmp, made});
        return "ptr " + tmp;
      }
      if (!isAggregate(o.ty))
        unsupported(at, "binding a non-class to a class reference");
      std::string addr = o.text;
      if (isClass(o.ty) && classKey(o.ty) != classKey(pt))
      {
        if (baseAddress(o.ty, types.stripRef(pt), o.text, addr, at))
          return "ptr " + addr;
        // (an object whose class the checker left open)
        std::optional<std::string> bound;
        withObjectAt(o.text, o.ty, o.isTemporary || (arg->ty && arg->ty->kind == TyKind::RRef), at, [&](Expr* object) { bound = boundByConversion(pt, object, false, at); });
        if (bound)
          return "ptr " + *bound;
        unsupported(at, "binding an unrelated class to a reference (" + types.toString(o.ty, &symbols) + " to " + types.toString(pt, &symbols) + ")");
      }
      requireSameClosure(o.ty, cls, true, at); // (`take(l2)` with `take(const decltype(l1)&)`)
      return "ptr " + addr;
    }
    const Ty* referenced = types.stripRef(pt);
    if (arg->kind == NodeKind::BraceInitExpr && types.unqualified(referenced)->kind != TyKind::Function)
    {
      // `t = {};`, `t = {5};` where the operator chosen takes a reference to a scalar, `operator=(U&&)` with U an i32: a
      // temporary that the list initializes ([dcl.init.list] 3.10). Until 2026-12-23 "does not support the expression kind
      // BraceInitExpr". (The braces of a call's argument name their type: design.md "Explicit by default".)
      refuseTemporary("a braced list");
      Value v = braceScalar(static_cast<BraceInitExpr*>(arg), referenced, at);
      std::string slot = "%v" + std::to_string(temp++);
      append(allocas, "  ", slot, " = alloca ", llType(v.ty, at), "\n");
      append(fn, "  store ", llType(v.ty, at), " ", v.text, ", ptr ", slot, "\n");
      return "ptr " + slot;
    }
    if (referenced->kind == TyKind::Pointer && referenced->inner && referenced->inner->kind == TyKind::Function && arg->ty &&
        isLambda(types.stripRef(arg->ty)))
    {
      // `Pair(key, lambda)` with `Pair(const K&, const Fn*&)`: the function pointer, in a slot
      // the reference can bind to.
      Value fp = convert(rvalue(arg), referenced, at);
      std::string slot = "%v" + std::to_string(temp++);
      append(allocas, "  ", slot, " = alloca ptr\n");
      append(fn, "  store ptr ", fp.text, ", ptr ", slot, "\n");
      return "ptr " + slot;
    }
    if (std::optional<std::string> bound = boundByConversion(pt, arg, false, at))
      return "ptr " + *bound; // (an object of a class: what a conversion function of it gives)
    // `const double&` given an int (`Constant(const double&)` built from 2): the reference
    // binds a temporary of its own type holding the converted value, never the int itself.
    // A bit-field (UnitTest's `const Actual&` given TreeData's `progress : 4`) the same: it has no
    // address of its own, and its storage unit's address read the neighbouring fields with it.
    const Ty* argTy = arg->ty && arg->ty->isKnown() && !types.isDependent(arg->ty) ? types.unqualified(types.stripRef(arg->ty)) : nullptr;
    if (argTy && argTy->isKnown() && (referenced->isConst || pt->kind == TyKind::RRef) && types.unqualified(referenced)->isKnown() &&
        !types.isDependent(referenced) && (bindsBitField(arg) || (argTy != types.unqualified(referenced) && !refersToOperand(referenced, arg))) &&
        arg->kind != NodeKind::BraceInitExpr)
    {
      const Ty* to = types.unqualified(referenced);
      Value v = convert(rvalue(arg), to, at);
      std::string slot = "%v" + std::to_string(temp++);
      append(allocas, "  ", slot, " = alloca ", llType(to, at), "\n");
      append(fn, "  store ", llType(to, at), " ", v.text, ", ptr ", slot, "\n");
      return "ptr " + slot;
    }
    if (argTy && argTy->kind == TyKind::Function && types.unqualified(referenced)->kind == TyKind::Function)
      return "ptr " + convert(rvalue(arg), types.pointer(types.unqualified(referenced)), at).text; // (`void (&)()` given a noexcept one)
    // A `T&` given another type's object (an int for a `double&`), or a bit-field: no object of T to
    // bind (C++ rejects it). Until 2026-11-05 its address was passed: a double written into an int.
    if (!takesTemporary && argTy && argTy->isKnown() && types.unqualified(referenced)->isKnown() && !types.isDependent(referenced) &&
        arg->kind != NodeKind::BraceInitExpr && ((argTy != types.unqualified(referenced) && !refersToOperand(referenced, arg)) || bindsBitField(arg)))
      fail(at, "a " + types.toString(pt, &symbols) + " parameter given " + (bindsBitField(arg) ? std::string("a bit-field") : "an argument of type " + types.toString(argTy, &symbols)) +
                   ": a non-const lvalue reference binds only an object of its type");
    return "ptr " + lvalue(arg);
  }
  if (pt && isAggregate(pt))
  {
    // The parameter object built here is the caller's until the call takes it: until then an exception (a later
    // argument's evaluation that throws) destroys it, as C++ destroys the parameter objects of a call that does
    // not happen; the call hands it over (handOverArguments), and the callee destroys its parameters from then on.
    // (Until 2026-11-27 nothing destroyed it then: `f(Owned(1), boom())` left Owned alive.)
    auto parameter = [&](const std::string& addr) -> std::string
    {
      if (needsDestruction(pt, at))
      {
        Object o{addr, types.unqualified(pt)};
        o.unwindOnly = true;
        statementTemps.push_back(o);
        argumentObjects.push_back(addr);
      }
      return "ptr " + addr;
    };
    // A temporary that is the parameter: its entry among the statement's temporaries becomes the parameter's.
    auto temporaryParameter = [&](const std::string& addr) -> std::string
    {
      for (size_t i = statementTemps.size(); i-- > 0;)
        if (statementTemps[i].addr == addr)
        {
          if (needsDestruction(pt, at))
          {
            statementTemps[i].unwindOnly = true;
            argumentObjects.push_back(addr);
          }
          else
            statementTemps.erase(statementTemps.begin() + i);
          break;
        }
      return "ptr " + addr;
    };
    if (arg->kind == NodeKind::BraceInitExpr && isInitializerListType(pt))
      return "ptr " + initializerListTemporary(pt, static_cast<BraceInitExpr*>(arg), at); // `max({a, b, c})`
    if (arg->kind == NodeKind::BraceInitExpr && isClass(pt))
    {
      // `f({a, b, c})`; the callee destroys it. The list as a whole, as a variable's: an
      // InitializerList constructor first (`take({Caps::Color, Caps::Light})`), then the fields.
      std::string copy = newObjectSlot(pt, at);
      Expr* one = arg;
      constructInto(copy, pt, Span<Expr*>{&one, 1}, at, false, true); // (a copy-initialization, as one from the value itself)
      return parameter(copy);
    }
    const Ty* argTy = arg->ty && arg->ty->isKnown() && !types.isDependent(arg->ty) ? types.stripRef(arg->ty) : nullptr;
    if (argTy && isClass(pt) && (!isClass(argTy) || classKey(argTy) != classKey(pt) || constructorTakesObject(pt, arg, at, true)))
    {
      // A value of another type, or an object of the class that a constructor template takes better than the copy or move
      // constructor (`take(a)` with a forwarding `template<typename T> implicit W(T&&)`, of a non-const a): the parameter is
      // initialized as `W c = a;` is (a typed union: from an alternative's value). The callee destroys it.
      std::string copy = newObjectSlot(pt, at);
      initializeFrom(copy, pt, arg, at, ConversionContext::Copy);
      return parameter(copy);
    }
    // (`{}` for a parameter of a lambda's type, `Query<T, decltype([](T) {})>(radius, {})`: its closure)
    const bool closureListed = arg->kind == NodeKind::BraceInitExpr && isLambda(pt);
    Value v = closureListed ? constructClosure(pt, Span<Expr*>{&arg, 1}, "", at) : rvalue(arg);
    if (arg->ty && arg->ty->isReference())
      v.isTemporary = false; // (`take(static_cast<const T&>(make()))`: an lvalue, which the parameter is a copy of)
    if (!isAggregate(v.ty))
    {
      // A vector the checker could not type (an SSE operation clang's intrin.h has as a macro,
      // _mm_shuffle_ps) for a class parameter that wraps it (float32x4 taking __m128): made into
      // the class by its constructor (constructFromVector), as a typed one is above; the callee
      // destroys the parameter. (Until 2026-11-05 this loaded the vector from its value as if
      // that were an address, invalid IR that clang rejected, and stored it into the class's
      // first field.)
      if (v.ty && v.ty->kind == TyKind::Vector && isClass(pt))
      {
        std::string copy = newObjectSlot(pt, at);
        constructFromVector(copy, pt, v, true, at);
        return parameter(copy);
      }
      unsupported(at, "passing a non-class to a class parameter");
    }
    if (isClass(v.ty) && isClass(pt) && classKey(v.ty) != classKey(pt))
      v = convert(v, types.unqualified(pt), at); // (of a type the checker left open)
    if (isLambda(pt) && !isClass(v.ty))
      requireSameClosure(v.ty, pt, false, at); // (`take(l2)` with `take(decltype(l1))`: an error, never l2's bytes as l1's)
    if (isLambda(pt) && !isClass(v.ty) && v.isTemporary)
      return temporaryParameter(v.text); // the closure the lambda expression built is the parameter (the callee destroys it)
    std::string copy = newObjectSlot(pt, at);
    // `byValue(Tracker(5))`, `f(makeT())`: the temporary is the parameter, not moved (C++17
    // builds the prvalue in the parameter); the callee destroys it.
    if (v.isTemporary && isClass(pt))
      return temporaryParameter(v.text);
    constructFromValue(copy, v, arg, pt, at); // `f(move(ptr))` with `f(UniquePtr<T> ptr)`; a class derived from a closure's type
    return parameter(copy);
  }
  if (arg->kind == NodeKind::BraceInitExpr && pt)
  {
    Value a = braceScalar(static_cast<BraceInitExpr*>(arg), pt, at); // `deduceSelectedEntity(surface, position, allow, {}, {})`
    return llType(a.ty, at) + " " + a.text;
  }
  if (pt && pt->kind == TyKind::Pointer && nullPointerConstant(arg))
    return "ptr null"; // `Entity* secondaryEntity = 0`
  // `first(Three{1, 2, 3})` with `first(const int*)` (`using Three = const int[3]`): the temporary array
  // the braces make (the array-to-pointer conversion materializes it, [conv.array]), its first
  // element's address passed, the array destroyed with the statement's temporaries ([class.temporary]
  // 4). (Until 2026-11-08 "a temporary array ... other than for a reference to an array".)
  Value a = pt && types.unqualified(pt)->kind == TyKind::Pointer && arg->kind == NodeKind::FunctionalCastExpr && isArrayBraces(arg)
              ? load(arrayTemporary(arg, types.stripRef(arg->ty), at), types.stripRef(arg->ty), at)
              : rvalue(arg);
  // (an argument copy-initializes its parameter: no explicit operator bool, `f(object)` for an f(bool) takes `operator long()`)
  if (isClass(a.ty) && pt && !isAggregate(pt) && conversionOperator(conversionObject(a), types.unqualified(pt), at, nullptr, false, nullptr, ConversionContext::Copy))
    a = convert(a, types.unqualified(pt), at, false, ConversionContext::Copy); // `draw(image)` with `operator const Image*()`
  if (isLambda(a.ty) && pt && pt->kind == TyKind::Pointer && pt->inner && pt->inner->kind == TyKind::Function)
    a = convert(a, pt, at); // a lambda without captures as a pointer to function
  if (isAggregate(a.ty) && !pt)
  {
    // Variadic C argument with no declared type: try the class's implicit conversion operator
    // to a scalar (e.g. String's operator const char*() for lua_pushstring(L, str)).
    FunctionDecl* conv = conversionOperator(conversionObject(a), types.intType(32), at);
    if (conv)
    {
      const Ty* ft = declType(conv);
      const Ty* ret = types.unqualified(types.stripRef(ft->inner));
      a = convert(a, ret, at);
    }
  }
  if (isAggregate(a.ty) && !pt && isClass(a.ty))
  {
    // A class through C's `...` with no conversion to a scalar, as MSVC passes one: a copy, of 1,
    // 2, 4 or 8 bytes as an integer of its size, of any other size by its address
    // (PlatformBackdropCloud's `ssprintf("\"%s\" is unknown ...", input)` with a StringView:
    // a wrong argument on the game's error path, which MSVC compiles).
    std::string copy = newObjectSlot(a.ty, at);
    constructFromValue(copy, a, arg, a.ty, at);
    if (needsDestruction(a.ty, at))
      statementTemps.push_back({copy, a.ty});
    // (Off Windows the copy goes to lowerCArguments, which passes it as the target's C does.)
    uint64_t size = sizeOf(a.ty, at);
    if (sh.target.windows() && (size == 1 || size == 2 || size == 4 || size == 8))
    {
      std::string bits = newTemp(), ty = "i" + std::to_string(size * 8);
      append(fn, "  ", bits, " = load ", ty, ", ptr ", copy, "\n");
      return ty + " " + bits;
    }
    return "ptr " + copy;
  }
  if (isAggregate(a.ty))
    unsupported(at, "passing a class (" + types.toString(a.ty, &symbols) + ") where a scalar is expected");
  if (pt && a.ty->kind == TyKind::Pointer && (pt->kind == TyKind::Int || pt->kind == TyKind::Char || pt->kind == TyKind::Enum))
    unsupported(at, "passing a pointer (" + types.toString(a.ty, &symbols) + ") where " + types.toString(pt, &symbols) + " is expected");
  // (a constant 0 is convert's, whose error says to write nullptr, and which makes a null pointer under --zero-null-warnings)
  if (pt && pt->kind == TyKind::Pointer && ((a.ty->kind == TyKind::Int && a.text != "0") || a.ty->kind == TyKind::Char || a.ty->kind == TyKind::Enum))
    unsupported(at, "passing " + types.toString(a.ty, &symbols) + " where a pointer is expected");
  if (pt)
    a = convert(a, pt, at);
  else if (a.ty->kind == TyKind::Float && a.ty->bits == 32)
    a = convert(a, types.floatType(64), at);
  else if ((a.ty->kind == TyKind::Int || a.ty->kind == TyKind::Char) && a.ty->bits < 32)
    a = convert(a, types.intType(32), at);
  else if (a.ty->kind == TyKind::Bool)
    a = convert(a, types.intType(32), at);
  // An unscoped enumeration is promoted as its underlying type is ([expr.call] 12, [conv.prom] 4): an
  // `enum : unsigned char` is an int there (until 2026-11-16 an i8, whose register's other bytes printf
  // read: spec interop/c_variadic_argument_of_a_small_enum_is_promoted). A scoped one is not promoted,
  // as clang passes it.
  else if (a.ty->kind == TyKind::Enum && !scopedEnum(a.ty))
    a = operandAs(a, promoted(a.ty), at);
  return llType(a.ty, at) + " " + a.text;
}

auto codegen::Emitter::designated(Expr* e) -> Expr*
{
  for (;;) // `(x.f)`, `++x.f`, `x.f = v`, `(a, x.f)`
    if (e && e->kind == NodeKind::ParenExpr)
      e = static_cast<ParenExpr*>(e)->inner;
    else if (auto* u = e && e->kind == NodeKind::UnaryExpr ? static_cast<UnaryExpr*>(e) : nullptr;
             u && !u->isKeyword && !u->postfix && u->call != OperatorCall::Function && (P(u->op) == P::PlusPlus || P(u->op) == P::MinusMinus))
      e = u->operand;
    else if (auto* b = e && e->kind == NodeKind::BinaryExpr ? static_cast<BinaryExpr*>(e) : nullptr;
             b && !b->isKeyword && b->call != OperatorCall::Function && (isAssignment(P(b->op)) || P(b->op) == P::Comma))
      e = P(b->op) == P::Comma ? b->rhs : b->lhs;
    else
      return e;
}

auto codegen::Emitter::bitFieldDesignator(Expr* e) -> Expr*
{
  e = designated(e);
  Decl* d = !e ? nullptr : e->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(e)->resolved
                         : e->kind == NodeKind::NameExpr    ? static_cast<NameExpr*>(e)->resolved
                                                            : nullptr;
  return d && d->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(d)->bitfield ? e : nullptr;
}

auto codegen::Emitter::bindingDesignator(Expr* e) -> Expr*
{
  e = designated(e);
  return e && e->kind == NodeKind::NameExpr ? e : nullptr;
}

auto codegen::Emitter::bindsBitField(Expr* e) -> bool
{
  e = designated(e);
  if (e && e->kind == NodeKind::HeldExpr)
    return bindsBitField(static_cast<HeldExpr*>(e)->holder->inner); // (`x.f ?: other`)
  if (e && e->kind == NodeKind::ConditionalExpr)
  {
    // Until 2026-12-22 no bit-field: `const u32& r = first ? x.f : y.f;` read the unit that holds the field and its neighbours.
    auto* c = static_cast<ConditionalExpr*>(e);
    if (Expr* beside = branchBesideThrow(c))
      return bindsBitField(beside);
    return c->ty && (c->ty->isReference() || isLvalueExpression(c)) && (bindsBitField(c->then ? c->then : c->cond) || bindsBitField(c->else_));
  }
  return bitFieldDesignator(e) || bindingBitfield(bindingDesignator(e));
}

auto codegen::Emitter::listedObject(Expr* init) -> Expr*
{
  auto* list = init && init->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(init) : nullptr;
  Expr* only = list && !list->text && list->args.size() == 1 && list->designators.empty() ? list->args[0] : nullptr;
  const Ty* t = only && only->kind != NodeKind::BraceInitExpr && only->ty && only->ty->isKnown() ? withCurrentArgs(types.unqualified(types.stripRef(only->ty))) : nullptr;
  return t && isClass(t) && !types.isDependent(t) ? only : nullptr;
}

auto codegen::Emitter::refersToOperand(const Ty* referenced, Expr* e) -> bool
{
  return e->ty && e->ty->isKnown() && !types.isDependent(e->ty) && (isLvalueExpression(e) || e->ty->isReference() || isXvalueMember(e)) && !bindsBitField(e) &&
         types.referenceCompatible(types.stripRef(e->ty), referenced);
}

auto codegen::Emitter::scalarReferenceTarget(const Ty* refTy, Expr* value, Node* at, bool direct, bool kept) -> std::string
{
  if (std::optional<std::string> bound = boundByConversion(refTy, value, direct, at, nullptr, kept))
    return *bound; // (an object of a class: what a conversion function of it gives)
  const Ty* referenced = types.stripRef(refTy);
  const Ty* want = types.unqualified(referenced);
  const Ty* have = value->ty && value->ty->isKnown() && !types.isDependent(value->ty) ? types.unqualified(types.stripRef(value->ty)) : nullptr;
  if (value->kind == NodeKind::BraceInitExpr && want->isKnown() && !types.isDependent(want) && want->isScalar() && (refTy->kind == TyKind::RRef || referenced->isConst))
  {
    // `const i32& r{};`, `Bound b{{}};`: the temporary that the list initializes ([dcl.init.list] 3.10)
    const std::string slot = temporarySlot(want, kept, at);
    initializeFrom(slot, want, value, at);
    return slot;
  }
  requireSameClosure(have, want, true, at); // (`const decltype(l1)& r = l2;`: an error, never l2 bound as l1)
  // A temporary of the referenced type holding the value, converted.
  auto temporary = [&]
  {
    Value converted = convert(rvalue(value), want, at, direct && have && isClass(have));
    std::string slot = temporarySlot(want, kept, at);
    append(fn, "  store ", llType(want, at), " ", converted.text, ", ptr ", slot, "\n");
    return slot;
  };
  // `const uint8_t& bound = data.progress;`: a temporary holding the bit-field's value, as C++
  // binds it (the field has no address; its storage unit's holds its neighbours too).
  if (bindsBitField(value) && want->isKnown() && !types.isDependent(want) && want->isScalar())
  {
    // (a non-const lvalue reference binds no bit-field, [dcl.init.ref] 5: until 2026-12-21 `u16& r = e.bits; r = 7;` changed
    // a temporary, silently)
    if (refTy->kind == TyKind::LRef && !referenced->isConst)
      fail(at, "the reference of type " + types.toString(refTy, &symbols) + " given a bit-field: a non-const lvalue reference binds no bit-field (C++ refuses it, "
                   "[dcl.init.ref] 5), and it would change a temporary of its value");
    return temporary();
  }
  // `int (&r)(double) = twice;`: the function a pointer to it would be given. A reference to a noexcept
  // function binds only a noexcept one, as such a pointer takes only one.
  if (have && want->kind == TyKind::Function && have->kind == TyKind::Function)
    return convert(rvalue(value), types.pointer(want), at).text;
  // `int* const& p = array;`, `int (*const& f)(int) = g;`, `f = lambda;`, `const bool& any = array;`: the array, the function or the
  // closure converts, and a temporary holds the pointer or the bool. (Until 2026-12-23 the reference bound the closure, and for a
  // bool the array or the function itself, and a read through it took their first bytes for the value.)
  if (have && want->isScalar() && (have->kind == TyKind::Array || have->kind == TyKind::Function || isLambda(have)))
  {
    if (refTy->kind == TyKind::LRef && !referenced->isConst)
      fail(at, "the reference of type " + types.toString(refTy, &symbols) + " given a value of type " + types.toString(have, &symbols) +
                   ": its pointer is a temporary, which only a const or an rvalue reference binds");
    return temporary();
  }
  if (have && isClass(have) && want->isKnown() && !types.isDependent(want) && !isLambda(want))
  {
    // (an enumeration's own constructor may take the object)
    if (global.enumWithConstructors(want) && (refTy->kind == TyKind::RRef || referenced->isConst))
      return temporary();
    // A class object no conversion function binds a reference to a scalar through is no such object (`int& r(object);`
    // with no `operator int&()` it takes): an error, never the reference bound to the object itself (until 2026-11-08
    // `int& x(a);` with an explicit `operator int&()` bound x to a, the bytes of its first member read as the int).
    fail(at, "the reference of type " + types.toString(refTy, &symbols) + " given an object of " + types.toString(have, &symbols) +
                 ": none of its conversion functions gives what the reference binds");
  }
  // `const char (&r)[6] = "hello";`: the literal's characters, whose address its value (a pointer to the first) is. Until
  // 2026-11-22 the reference bound a temporary holding that pointer, and `r[1]` read the pointer's bytes, silently.
  if (have && have->kind == TyKind::Pointer && want->kind == TyKind::Array && stringLiteralArray(value, value->ty, types))
    return rvalue(value).text;
  // A value that is no object (`static const i32& r = 5;`): its temporary outlives this function, or would.
  if (kept && (!extendingStatic.empty() || extendingInConstructor) && have == want && !isAggregate(want) && want->kind != TyKind::Array &&
      !isLvalueExpression(value) && !value->ty->isReference() && !isXvalueMember(value) && boundObjects(value).empty())
    return temporary();
  if (!have || have == want || !have->isKnown() || !want->isKnown() || types.isDependent(want) || !want->isScalar() || !have->isScalar() ||
      refersToOperand(referenced, value))
    return boundPlace(value, kept); // (`const i32* const& r = p;` of an `i32* p`: p itself)
  if (refTy->kind == TyKind::LRef && !referenced->isConst)
  {
    // (C++ binds no other type to a non-const lvalue reference; `long&` to an int is one
    // representation.)
    if (llType(have, at) != llType(want, at) || have->kind == TyKind::Pointer || have->kind == TyKind::MemberPointer)
      unsupported(at, "binding " + types.toString(refTy, &symbols) + " to a value of type " + types.toString(have, &symbols));
    return boundPlace(value, kept);
  }
  return temporary();
}

auto codegen::Emitter::boundByConversion(const Ty* t, Expr* e, bool direct, Node* at, Value* whole, bool kept) -> std::optional<std::string>
{
  using By = GlobalScope::ObjectFrom::By;
  const Ty* cls = types.unqualified(types.stripRef(t));
  const bool toClass = isClass(cls);
  Value object;
  auto temporary = [&](const Ty* made)
  {
    object = {temporarySlot(made, kept, at), made, true};
    return object.text;
  };
  auto number = [&](const Value& given)
  {
    const Value value = convert(given, cls, at, direct);
    append(fn, "  store ", llType(cls, at), " ", value.text, ", ptr ", temporary(cls), "\n");
  };
  if (!toClass)
  {
    // `const i32& r{wrapper};`: a temporary, which the list initializes, whatever the function refers to ([dcl.init.list] 3.10).
    Expr* listed = listedObject(e);
    const Ty* have = listed ? listed->ty : e->ty;
    have = have && have->isKnown() ? withCurrentArgs(types.unqualified(types.stripRef(have))) : nullptr;
    if (!have || !isClass(have) || types.isDependent(have) || !cls->isKnown() || types.isDependent(cls) || isLambda(cls))
      return std::nullopt;
    if (listed && (t->kind == TyKind::RRef || types.stripRef(t)->isConst))
    {
      number(rvalue(listed));
      if (whole)
        *whole = object;
      return object.text;
    }
    e = listed ? listed : e;
  }
  const GlobalScope::ObjectFrom from = referenceFromOf(t, argumentType(e, withCurrentArgs(e->ty), types), direct, at);
  if (from.by == By::Nothing)
    return std::nullopt;
  if (from.by == By::Ambiguous && !toClass)
    fail(at, "the conversion of " + types.toString(types.unqualified(types.stripRef(e->ty)), &symbols) + " to " + types.toString(cls, &symbols) +
                 " is ambiguous: more than one of its conversion operators converts to it equally well");
  if (from.by != By::Conversion)
  {
    constructBy(temporary(cls), cls, e, from, at, true);
    ownTemporary(object.text, object.ty, kept, at);
  }
  else
  {
    if (!direct && (from.function->flags & DF_Implicit) && implicitUsesOn() && currentFile && at)
      noteImplicitUse(from.function->file, from.function->token, locationOf(at, currentFile, false));
    const Value source = rvalue(e);
    const Ty* owner = canonicalClass(from.in, at);
    if (const bool refers = GlobalScope::refersTo(t, from.result, types); refers || !toClass)
    {
      const Value given = callConversion(from.function, source.ty, owner, source.text, at, &from.args, refers && !toClass);
      if (refers)
        object = {given.text, toClass ? given.ty : cls};
      else
        number(given);
    }
    else if (const Ty* made = types.unqualified(from.result); returnsInMemory(made))
    {
      const std::string slot = temporary(made);
      if (callConversion(from.function, source.ty, owner, source.text, at, &from.args, false, slot).text != slot)
        unsupported(at, "a conversion function's " + types.toString(made, &symbols) + " result built somewhere else than the temporary a reference binds");
      ownTemporary(object.text, object.ty, kept, at);
    }
    else
    {
      const Value value = callConversion(from.function, source.ty, owner, source.text, at, &from.args);
      moveTemporary(temporary(made), value, made, at);
      ownTemporary(object.text, object.ty, kept, at);
    }
  }
  std::string address = object.text;
  if (toClass && classKey(object.ty) != classKey(cls) && !baseAddress(object.ty, cls, object.text, address, at))
    unsupported(at, "a conversion function's " + types.toString(object.ty, &symbols) + " result without the base " + types.toString(cls, &symbols));
  if (whole)
    *whole = object;
  return address;
}

auto codegen::Emitter::castToReference(Expr* cast, Expr* operand) -> std::optional<std::string>
{
  const Ty* t = cast->ty && cast->ty->isReference() ? types.unqualified(types.stripRef(cast->ty)) : nullptr;
  const Ty* given = operand->ty ? argumentType(operand, withCurrentArgs(operand->ty), types) : nullptr;
  const Ty* from = given ? types.unqualified(types.stripRef(given)) : nullptr;
  if (!t || !from || !t->isKnown() || !from->isKnown() || types.isDependent(t) || types.isDependent(from) || isLambda(t))
    return std::nullopt;
  requireBinding(cast->ty, operand, true, "the cast", cast, cast);
  const bool kept = std::find(extendingObjects.begin(), extendingObjects.end(), cast) != extendingObjects.end();
  if (isClass(from))
  {
    if (isClass(t) && (isOrDerivesFrom(from, t, cast) || isOrDerivesFrom(t, from, cast)))
      return std::nullopt;
    std::optional<std::string> address;
    {
      Restore objects(extendingObjects);
      extendingObjects.clear(); // (the object converted is the statement's)
      address = boundByConversion(cast->ty, operand, true, cast, nullptr, kept);
    }
    if (!address && !isClass(t) && cast->kind == NodeKind::NamedCastExpr)
      return scalarReferenceTarget(cast->ty, operand, cast, true, kept); // (its error, or an enumeration's constructor)
    return address;
  }
  if (isClass(t))
    return castConstructs(cast->ty, operand, cast) ? std::optional<std::string>(convertedTemporary(t, operand, cast, kept)) : std::nullopt;
  const bool decays = from->kind == TyKind::Array || from->kind == TyKind::Function || isLambda(from);
  if (!t->isScalar() || !(from->isScalar() || decays))
    return std::nullopt;
  if (decays && cast->kind == NodeKind::NamedCastExpr) // `static_cast<const i32* const&>(array)`: what the array converts to
    return scalarReferenceTarget(cast->ty, operand, cast, true, kept);
  const bool named = cast->kind == NodeKind::NamedCastExpr, similar = types.similar(from, t);
  // `(const i32*&)p` of an `i32*`: a const_cast, p itself ([expr.cast] 4)
  if (!named && !decays && from != t && similar && !bindsBitField(operand) &&
      (isLvalueExpression(operand) || operand->ty->isReference() || isXvalueMember(operand)))
    return boundPlace(operand, kept);
  // `(const f64&)count`: a temporary of what the cast makes of its operand, a const dropped besides (`(Second* const&)constant`)
  if (!named && (decays || (from != t && !similar)))
  {
    const Value converted = explicitConvert(rvalue(operand), t, cast);
    const std::string slot = temporarySlot(t, kept, cast);
    store(converted, slot, t, cast);
    return slot;
  }
  // `static_cast<const f64&>(count)`: what `const f64& r(count);` is bound to ([expr.static.cast] 4), and `static_cast<T&&>(x)` of
  // a T, x itself (3).
  return refersToOperand(types.stripRef(cast->ty), operand) ? boundPlace(operand, kept) : scalarReferenceTarget(cast->ty, operand, cast, true, kept);
}

auto codegen::Emitter::namedByCast(Expr* cast, Expr* operand) -> std::optional<std::string>
{
  if (isPackExpansion(operand))
  {
    // `T(forward<Args>(args)...)`: the pack's one element
    Expr* pattern = static_cast<UnaryExpr*>(operand)->operand;
    if (const size_t count = packElementCount(pattern, cast); count != 1)
      fail(cast, "a " + types.toString(cast->ty, &symbols) + " made of a pack of " + std::to_string(count) + " elements: a reference is bound to one object");
    std::optional<std::string> address;
    forEachPackElement(pattern, cast, [&](size_t) { address = namedByCast(cast, pattern); });
    return address;
  }
  // (Until 2026-12-29 a number's temporary was the function's where the cast had its type, or converted it, whatever the
  // reference was that it was bound to: `const f64& SCALE = (const f64&)measure();` outside a function read what stood there
  // later, silently.)
  const ReferenceCast meaning = referenceCast(cast->ty, operand, cast);
  if (meaning != ReferenceCast::Reinterprets)
    if (std::optional<std::string> address = castToReference(cast, operand); address || meaning == ReferenceCast::Converts)
      return address;
  requireBinding(cast->ty, operand, true, "the cast", cast, cast);
  return bytesOf(operand);
}

auto codegen::Emitter::bytesOf(Expr* e) -> std::string
{
  return e->ty && e->ty->kind == TyKind::Pointer && stringLiteralArray(e, e->ty, types) ? rvalue(e).text : lvalue(e);
}

auto codegen::Emitter::valueByCast(Expr* cast, Expr* operand) -> Value
{
  if (isPackExpansion(operand))
  {
    Expr* pattern = static_cast<UnaryExpr*>(operand)->operand;
    if (const size_t count = packElementCount(pattern, cast); count != 1)
      fail(cast, "a " + types.toString(cast->ty, &symbols) + " made of a pack of " + std::to_string(count) + " elements: a reference is bound to one object");
    Value value;
    forEachPackElement(pattern, cast, [&](size_t) { value = valueByCast(cast, pattern); });
    return value;
  }
  const Ty* t = types.stripRef(cast->ty);
  if (types.unqualified(t)->kind == TyKind::Array)
    return load(lvalue(cast), cast->ty, cast); // `(A&&)a` of an array: the array the operand names, as static_cast's
  if (referenceCast(cast->ty, operand, cast) == ReferenceCast::Reinterprets)
  {
    requireBinding(cast->ty, operand, true, "the cast", cast, cast);
    // `(u32&)f`: f's bytes read as a u32, as reinterpret_cast<u32&>(f), where no static_cast makes the reference
    // ([expr.cast] 4); `((Item&)storage).~Item()`: the Item in raw bytes. The operand's value converted was 1 for a float's
    // 1065353216, silently, and raw bytes were "a conversion from TAlignedBytes<104, 8> to ...", until 2026-11-30.
    std::string addr = bytesOf(operand);
    return isAggregate(t) ? Value{addr, t} : load(addr, t, cast);
  }
  const Ty* given = operand->ty ? types.stripRef(argumentType(operand, withCurrentArgs(operand->ty), types)) : nullptr;
  if (types.unqualified(t)->isScalar() && given && types.unqualified(given)->isScalar())
    requireBinding(cast->ty, operand, true, "the cast", cast, cast); // (a number's value, for which no temporary is made)
  else if (std::optional<std::string> address = castToReference(cast, operand))
    return isAggregate(t) ? Value{*address, types.unqualified(t)} : load(*address, t, cast);
  return explicitConvert(rvalue(operand), cast->ty, cast);
}

auto codegen::Emitter::namedByList(Expr* cast, Expr* list) -> std::string
{
  const bool kept = std::find(extendingObjects.begin(), extendingObjects.end(), cast) != extendingObjects.end();
  Expr* init = boundInitializer(list, cast->ty, cast);
  Restore objects(extendingObjects);
  extendingObjects.clear(); // (referenceTarget's own, of the element)
  return referenceTarget(cast->ty, init, true, kept, cast, "variable");
}

auto codegen::Emitter::castConstructs(const Ty* to, Expr* operand, Node* at) -> bool
{
  const Ty* referenced = types.stripRef(to);
  const Ty* t = types.unqualified(referenced);
  if ((to->kind != TyKind::RRef && !referenced->isConst) || !isClass(t) || types.isDependent(t) || declaredOnly(t) ||
      !operand->ty || !operand->ty->isKnown())
    return false;
  if (typedUnionOf(t, at))
    return true;
  using By = GlobalScope::ObjectFrom::By;
  const Ty* given = argumentType(operand, operand->ty, types);
  const By by = objectFromOf(t, given, true, at).by;
  if (by == By::Ambiguous) // (until 2026-12-29 `(const T&)number` read the number's bytes as a T then, silently)
    fail(at, "the construction of " + types.toString(t, &symbols) + " from (" + types.toString(given, &symbols) + ") " +
               std::string(ambiguousConstruction));
  return by == By::Constructor;
}

auto codegen::Emitter::convertedTemporary(const Ty* cls, Expr* arg, Node* at, bool kept) -> std::string
{
  const Ty* source = arg->ty ? types.stripRef(arg->ty) : nullptr;
  if (arg->kind != NodeKind::BraceInitExpr && (!source || !source->isKnown()))
    unsupported(at, "converting a value of unknown type to " + types.toString(cls, &symbols)); // (not the copy constructor, again and again)
  Expr* one = arg;
  // The resolver already enforces explicit-ness during overload resolution; codegen trusts it.
  std::string tmp = temporarySlot(cls, kept, at);
  if (typedUnionOf(cls, at) && arg->kind != NodeKind::BraceInitExpr)
    initializeFrom(tmp, cls, arg, at, ConversionContext::Copy); // a typed union from an alternative's value (design.md 8.5)
  else
    constructInto(tmp, cls, Span<Expr*>{&one, 1}, at, false, true); // (a copy-initialization: `f(2.5)` for an f(C&&) takes
  // `implicit C(int)` over `C(double)`; until 2026-11-08 the best of every constructor)
  ownTemporary(tmp, cls, kept, at);
  return tmp;
}
