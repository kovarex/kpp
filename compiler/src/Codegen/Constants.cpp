// struct Emitter's members: constants; their declarations in Constants.hpp, part of the struct's
// body in Codegen/Emitter.hpp. A translation unit of its own since 2026-11-05 (codegen.cpp split,
// stage 2), moved without a change.
#include "Emitter.hpp"
#include "KeptThreads.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <exception>
#include <filesystem>
#include <numeric>

auto codegen::Emitter::spelling(uint32_t token) const -> std::string_view
{
  const std::vector<Token>& toks = *currentFile->tokens;
  const Token& t = toks[std::min<size_t>(token, toks.size() - 1)];
  return currentFile->text.substr(t.offset, t.length);
}

auto codegen::Emitter::literalSpelling(const LiteralExpr* l, uint32_t token, std::string& buffer) const -> std::string_view
{
  const ParsedFile* f = literalFile(l);
  const std::vector<Token>& toks = *f->tokens;
  const Token& t = toks[std::min<size_t>(token, toks.size() - 1)];
  return tokenSpelling(f->text, t, buffer);
}

auto codegen::Emitter::isParenthesizedTypeName(Expr* e) -> bool
{
  if (!e || e->kind != NodeKind::ParenExpr)
    return false;
  Expr* inner = static_cast<ParenExpr*>(e)->inner;
  if (!inner || inner->kind != NodeKind::NameExpr)
    return false;
  Decl* d = static_cast<NameExpr*>(inner)->resolved;
  return d && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl ||
               (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)));
}

auto codegen::Emitter::valueParamType(Decl* param, Node* arg, Decl* context, const TemplateArgs& args) -> const Ty*
{
  auto* p = param && param->kind == NodeKind::TemplateParamDecl ? static_cast<TemplateParamDecl*>(param) : nullptr;
  Type* written = p && !p->isType ? p->valueType : nullptr;
  while (written && written->kind == NodeKind::ConstType)
    written = static_cast<ConstType*>(written)->inner;
  if (written && (written->kind == NodeKind::AutoType || (written->kind == NodeKind::DecltypeType && static_cast<DecltypeType*>(written)->isAuto)))
  {
    // `sizeOf<u8(3)>` and `sizeOf<i64(3)>` of `template<auto V>`: two instances, each of its argument's type (until
    // 2026-11-29 both an int 3, one object, a silent wrong answer).
    const Ty* a = arg ? global.templateArgumentIn(arg, param, context, args) : nullptr;
    if (a && a->kind == TyKind::Value && !a->decl && a->inner && a->inner->isKnown() && !types.isDependent(a->inner))
      return types.unqualified(a->inner);
    return nullptr;
  }
  if (p && !p->isType && p->valueType)
    if (const Ty* t = global.typeOfAst(p->valueType, p); t && t->isKnown() && !types.isDependent(t))
      return types.unqualified(t);
  return types.intType();
}

auto codegen::Emitter::variableTemplateArgs(NameExpr* n, VariableDecl* v, const Ty* holder, Node* at) -> TemplateArgs
{
  // (Until 2026-12-22 read here apart from the evaluator's, which gives the value: `width<bool(flag)>` had an object beside
  // `width<true>`'s, and a member's default that names the class's parameter one beside that of the argument written, so that
  // the addresses of one variable differed, silently.)
  TemplateArgs none, own;
  bool layoutFailed = false;
  Restore requiredRestore(requiredConstant);
  requiredConstant = true;
  const bool known = global.variableTemplateArgs(n, v, holder, currentFile, constContext ? constContext : typingContext(), currentArgs ? *currentArgs : none,
                                                 foldHooks(at, layoutFailed), own);
  if (!known && layoutFailed)
    throw Unsupported{}; // (the failed layout reported itself)
  if (!known)
    unsupported(at, "the variable template " + writtenName(v) + " of arguments that are not types and constants it takes");
  return own;
}

auto codegen::Emitter::foldArith() -> ConstArith
{
  return ConstArith{types, ConstMode::Fold, nullptr, [this](const Ty* e) { return e->decl ? enumUnderlying(e) : nullptr; }};
}

auto codegen::Emitter::dataHooks(Node* at, bool& layoutFailed) -> ConstHooks
{
  ConstHooks hooks = foldHooks(at, layoutFailed);
  hooks.data = !requiredConstant;
  return hooks;
}

auto codegen::Emitter::foldHooks(Node* at, bool& layoutFailed) -> ConstHooks
{
  ConstHooks hooks;
  hooks.mode = requiredConstant ? ConstMode::Required : ConstMode::Fold;
  hooks.underlying = [this](const Ty* e) { return e->decl ? enumUnderlying(e) : nullptr; };
  // (a global's initializer being evaluated: the types it measures kept with the global, Shared::ConstantGlobal::layouts; not
  // the layouts the code emitted meanwhile uses, a lambda's call operator a constant makes, whose own record has them)
  hooks.layout = [this, at, &layoutFailed](const Ty* t, bool alignment) -> std::optional<int64_t>
  {
    try
    {
      t = types.stripRef(t);
      if (globalLayouts)
        globalLayouts->push_back(t);
      return int64_t(alignment ? alignOf(t, at) : sizeOf(t, at));
    }
    catch (Unsupported&)
    {
      layoutFailed = true; // not thrown through the checker's evaluator
      return std::nullopt;
    }
  };
  hooks.offset = [this, at, &layoutFailed](const Ty* t, Decl* m) -> std::optional<int64_t>
  {
    try
    {
      if (globalLayouts)
        globalLayouts->push_back(types.stripRef(t));
      std::optional<uint64_t> o = memberOffset(t, m, at);
      return o ? std::optional<int64_t>(int64_t(*o)) : std::nullopt;
    }
    catch (Unsupported&)
    {
      layoutFailed = true;
      return std::nullopt;
    }
  };
  // Its body is in the folded value; an instance's errors count, as an emitted function's do (until 2026-12-01 an instance
  // only a folded initializer ran, `Small<i32> g = Small<i32>(7);`, was never emitted, and `: small{y}` narrowing built
  // silently).
  hooks.ran = [this](const FunctionDecl* f)
  {
    if (f->instanceMark) // (an instance's copy)
    {
      useCopy(f);
      noteAround(f);
    }
    else
      noteInlined(f);
  };
  hooks.used = [this](const void* copy) { useCopy(copy); };
  // So is a constant's initializer it read: the folded value changes with an edit of it, which no walk of the code holding the
  // value need have named (`*pointer` of a pointer to it, another constant made of it).
  hooks.read = [this](const Decl* v) { noteInlined(v); };
  // And so is a variable template's value it takes, which an edit of what computing it read can change with no walk of the
  // code reading any of that (a compile server's build looks it up again: Shared::variableValues). Only a server's.
  if (GlobalScope::recordsDependencies())
    hooks.variable = [this](VariableDecl* source, const std::vector<std::pair<Decl*, const Ty*>>& args, const ConstValue& value)
    {
      noteInlined(source);
      std::vector<const void*> key{source};
      for (const auto& [param, type] : args)
      {
        key.push_back(param);
        key.push_back(type);
      }
      if (variableKeyTaken)
        *variableKeyTaken = key;
      std::lock_guard lock(sh.variableValuesMutex);
      sh.variableValues[std::move(key)] = Shared::VariableValue{source, args, value};
    };
  // And so is a built-in trait's value it takes (Shared::traitValues), noted by the classes, enumerations and closures its
  // arguments name (through pointers, references and arrays): what an edit can change it by. Only a server's.
  if (GlobalScope::recordsDependencies())
    hooks.trait = [this](std::string_view name, const std::vector<const Ty*>& args, bool value)
    {
      std::vector<const Decl*> sources;
      for (const Ty* t : args)
      {
        while (t && (t->kind == TyKind::Pointer || t->isReference() || t->kind == TyKind::Array))
          t = t->inner;
        if (t && (t->kind == TyKind::Class || t->kind == TyKind::Enum || t->kind == TyKind::Lambda) && t->decl &&
            std::find(sources.begin(), sources.end(), t->decl) == sources.end())
          sources.push_back(t->decl);
      }
      if (sources.empty())
        return; // (`isSame<i32, u8>`: no edit changes it)
      for (const Decl* d : sources)
        noteInlined(d);
      std::lock_guard lock(sh.variableValuesMutex);
      sh.traitValues[{std::string(name), args}] = Shared::TraitValue{std::move(sources), value};
    };
  return hooks;
}

auto codegen::Emitter::memberOffset(const Ty* t, Decl* m, Node* at, int depth) -> std::optional<uint64_t>
{
  t = types.unqualified(types.stripRef(t));
  if (!isClass(t) || depth > maxClassNesting)
    return std::nullopt;
  if (const Ty* in = depth ? nullptr : fieldInstance(t, m, at))
  {
    const std::optional<uint64_t> base = baseOffsetIn(t, in, at), inner = memberOffset(in, m, at, 1);
    return base && inner ? std::optional<uint64_t>(*base + *inner) : std::nullopt;
  }
  classSizeAndAlign(t, at); // laid out, the fields' sizes known
  auto lock = sharedLock();
  StructInfo& info = structFor(t, at);
  auto start = [&](uint32_t index) { return fieldStart(info, index, at); };
  if (auto it = info.fieldIndex.find(m); it != info.fieldIndex.end())
    return info.isUnion ? 0 : start(it->second);
  // A member of an anonymous struct or union (`union { struct { f32 R, G, B, A; }; f32 RGBA[4]; };`, Unreal's FLinearColor
  // in UHT's `offsetof(FLinearColor, G)`): its place in that member, which is laid out under this class's arguments.
  Span<const Ty*> classArgs = info.anonymous.empty() ? Span<const Ty*>{} : canonicalClass(t, at)->args;
  for (const auto& [anon, index] : info.anonymous)
    if (std::optional<uint64_t> inner = memberOffset(types.classType(anon, classArgs), m, at, depth + 1))
      return (info.isUnion ? 0 : start(index)) + *inner;
  for (const auto& [base, index] : info.bases)
    if (index < info.fieldTypes.size())
      if (std::optional<uint64_t> inner = memberOffset(info.fieldTypes[index], m, at, depth + 1))
        return start(index) + *inner;
  return std::nullopt;
}

auto codegen::Emitter::evalConst(Expr* e, int) -> std::optional<int64_t>
{
  std::optional<ConstValue> v = foldConst(e);
  if (!v || v->kind != ConstValue::Kind::Int)
    return std::nullopt; // a floating value, an object, a pointer: no integer constant
  return v->i;
}

auto codegen::Emitter::requiredInteger(Expr* e) -> std::optional<int64_t>
{
  Restore requiredRestore(requiredConstant);
  requiredConstant = true;
  GlobalScope::clearConstantReason();
  return evalConst(e);
}

auto codegen::Emitter::notConstant(Node* at, const std::string& what) -> void
{
  if (std::string why = GlobalScope::constantReason(); !why.empty())
    fail(at, what + ": " + why);
  unsupported(at, what);
}

auto codegen::Emitter::lengthReason(Type* declared) -> std::string
{
  for (; declared && declared->kind == NodeKind::ArrayType; declared = static_cast<ArrayType*>(declared)->element)
    if (Expr* length = static_cast<ArrayType*>(declared)->size; length && !requiredInteger(length))
      if (std::string why = GlobalScope::constantReason(); !why.empty())
        return ": " + why;
  return {};
}

auto codegen::Emitter::evalCondition(Expr* e) -> std::optional<bool>
{
  Restore requiredRestore(requiredConstant);
  requiredConstant = true;
  std::optional<ConstValue> v = foldConst(e);
  return v && (v->isScalar() || v->isPointer()) ? std::optional<bool>(v->truthy()) : std::nullopt;
}

auto codegen::Emitter::foldAs(std::optional<ConstValue> v, const Ty* t) -> std::optional<ConstValue>
{
  if (!v || !t || !t->isKnown() || types.isDependent(t) || !v->isScalar())
    return v;
  t = types.unqualified(types.stripRef(t));
  return t->isArithmetic() || t->kind == TyKind::Enum ? foldArith().convert(*v, t) : v;
}

auto codegen::Emitter::foldConst(Expr* e) -> std::optional<ConstValue>
{
  if (!e)
    return std::nullopt;
  if (e->kind == NodeKind::LiteralExpr)
  {
    auto* l = static_cast<LiteralExpr*>(e);
    std::string spliced;
    if (l->literalKind == TokenKind::Number || l->literalKind == TokenKind::Char)
      return foldArith().literal(l->literalKind, literalSpelling(l, l->token, spliced)); // from its own file's tokens
  }
  TemplateArgs none;
  bool layoutFailed = false;
  std::optional<ConstValue> v =
    global.evaluate(e, currentFile, constContext ? constContext : typingContext(), currentArgs ? *currentArgs : none, foldHooks(e, layoutFailed));
  if (!v && layoutFailed)
    throw Unsupported{}; // the failed layout reported itself; what needs the constant fails with it
  return v;
}

auto codegen::Emitter::enumeratorNamed(EnumeratorDecl* en, Expr* e) -> int64_t
{
  for (Decl* p = en->parent; p; p = p->parent)
    if (!p->templateParams.empty())
    {
      if (std::optional<int64_t> v = evalConst(e))
        return *v;
      break;
    }
  return enumeratorValue(en, e->ty);
}

auto codegen::Emitter::enumeratorValue(EnumeratorDecl* en, const Ty* type) -> int64_t
{
  // (An enumerator's value is a constant expression: a signed overflow fails it, as the checker's does.)
  Restore<bool> requiredRestore(requiredConstant);
  requiredConstant = true;
  // Of an instance (`Tm<3>::value`): as the interpreter computes it from the instance's arguments.
  if (const Ty* instance = enumInstance(type))
  {
    types.lookInto(instance); // (its value may be known from a description of the enumeration alone: TypeTable::described)
    if (const std::optional<int64_t> value = instanceEnumerator(en, instance))
      return *value;
    // An enumerator's value is a constant expression: a signed overflow is an error, said with its reason.
    std::string why = GlobalScope::constantReason();
    auto* enumeration = static_cast<EnumDecl*>(en->parent);
    Decl* cls = enumeration && enumeration->name.empty() ? enumeration->parent : nullptr;
    std::string of = cls && cls->kind == NodeKind::ClassDecl ? "an unnamed enumeration of " + types.toString(types.classType(cls, instance->args), &symbols)
                                                             : types.toString(instance, &symbols);
    Restore<ParsedFile*> fileRestore(currentFile);
    currentFile = enumeration && enumeration->file ? enumeration->file : currentFile; // (said at the enumerator, whose tokens are its file's)
    if (why.empty())
      unsupported(en, "the enumerator " + sym(en->name) + " of " + of + ", no constant the compiler could evaluate");
    fail(en, "the enumerator " + sym(en->name) + " of " + of + " is no constant the compiler could evaluate: " + why);
  }
  auto it = enumeratorValues.find(en);
  if (it != enumeratorValues.end())
    return it->second;
  auto* e = static_cast<EnumDecl*>(en->parent);
  int64_t next = 0;
  Restore<ParsedFile*> fileRestore(currentFile); // (where one fails too)
  if (e && e->file)
    currentFile = e->file;
  ConstContextScope context(*this, e); // `B = A + 1` names the enumeration's own A
  // An enumeration no template holds is evaluated without the arguments of the code that asked for it first: the evaluator
  // looks their parameters' names up before the enumeration's file does, so `Train = VehicleType::Begin` asked for in an
  // instance of `template<typename VehicleType>` read VehicleType as that instance's class, which has no Begin (OpenTTD's
  // CFollowTrackT), and failed on whichever emitter asked first there; the values are cached by the enumerator alone.
  bool templated = false;
  for (Decl* p = e; p && !templated; p = p->parent)
    templated = !p->templateParams.empty();
  ArgsScope args(*this, templated ? currentArgs : nullptr);
  // (the values stay in this emitter, which a server keeps, and whoever names one of them later reads none of what they are
  // made of: until 2026-12-24 a function's `enum class Size : i32 { Small = small, Large };` kept its Large after an edit of
  // the constant `small` in another file, silently)
  GlobalScope::EnumeratorReads reads(global, e);
  if (e)
    for (Decl* d : e->enumerators)
    {
      if (d->kind != NodeKind::EnumeratorDecl)
        continue;
      auto* cur = static_cast<EnumeratorDecl*>(d);
      if (cur->value)
      {
        GlobalScope::clearConstantReason();
        std::optional<int64_t> v;
        if (templated || !declaredInFunction(e))
          v = evalConst(cur->value);
        else
        {
          // One that a function's body declares, as the interpreter has it, which knows the function's names: a value written
          // before an enumerator is not made of it but of what has its name around. (Until 2026-12-24 `const i32 Count = 9;
          // { enum { First = Count + 1, Count = 7 }; sum += First; }` added 8, and a template argument First was 10, silently.)
          bool layoutFailed = false;
          const std::optional<ConstValue> value = global.evaluateEnumerator(cur, types.enumType(e), foldHooks(cur, layoutFailed));
          if (!value && layoutFailed)
            throw Unsupported{};
          if (value && value->kind == ConstValue::Kind::Int)
            v = value->i;
        }
        if (!v)
        {
          std::string why = GlobalScope::constantReason();
          if (why.empty())
            unsupported(cur, "the enumerator " + sym(cur->name) + ", no constant the compiler could evaluate"); // (never the one before plus one)
          fail(cur, "the enumerator " + sym(cur->name) + " is no constant the compiler could evaluate: " + why);
        }
        next = *v;
      }
      enumeratorValues[cur] = next;
      ++next;
    }
  it = enumeratorValues.find(en);
  return it == enumeratorValues.end() ? 0 : it->second;
}

auto codegen::Emitter::instanceEnumerator(EnumeratorDecl* en, const Ty* instance) -> std::optional<int64_t>
{
  // What takes the value depends on the written values that lead to it and on what evaluating them ran and read: a compile server
  // emits it again once one of them read a change (rebuildModules' edited and rechecked), and generates the program in full when a text
  // written once for the program holds one (Shared::enumeratorsHeld). Until 2026-12-23 the code kept the value it had where its
  // function read nothing of the change, SILENT: `i32(Holds<Item>::Kind::First)` in main, with `First = requires (const T& t) {
  // t.hidden(); } ? 8 : 4` (spec kpp/server_enumerator_of_an_instance_that_reads_a_change_has_its_new_value).
  auto note = [&](const std::vector<const void*>& read)
  {
    for (const void* d : read)
      noteHeld(d);
    if ((emittingShared || enumeratorsShared) && GlobalScope::recordsDependencies())
    {
      std::lock_guard lock(sh.variableValuesMutex);
      sh.enumeratorsHeld.insert(read.begin(), read.end());
    }
  };
  std::pair<Decl*, const Ty*> key{en, instance};
  if (auto known = instanceEnumerators.find(key); known != instanceEnumerators.end())
  {
    note(known->second.read);
    return known->second.value;
  }
  bool layoutFailed = false;
  ConstContextScope context(*this, en->parent);
  GlobalScope::clearConstantReason();
  GlobalScope::EnumeratorReads reads(global, static_cast<EnumDecl*>(en->parent)); // (as enumeratorValue's)
  InstanceEnumerator found;
  for (Decl* d : static_cast<EnumDecl*>(en->parent)->enumerators)
  {
    if (d->kind == NodeKind::EnumeratorDecl && static_cast<EnumeratorDecl*>(d)->value)
      found.read.push_back(d);
    if (d == en)
      break;
  }
  std::optional<ConstValue> v;
  {
    Restore<std::vector<const void*>*> notesRestore(notesKept);
    notesKept = &found.read;
    v = global.evaluateEnumerator(en, instance, foldHooks(en, layoutFailed));
  }
  std::sort(found.read.begin(), found.read.end());
  found.read.erase(std::unique(found.read.begin(), found.read.end()), found.read.end());
  note(found.read);
  if (!v || v->kind != ConstValue::Kind::Int)
    return std::nullopt;
  found.value = v->i;
  return (instanceEnumerators[key] = std::move(found)).value;
}

auto codegen::Emitter::literalUnits(LiteralExpr* l) -> StringLiteralUnits
{
  const ParsedFile* f = literalFile(l);
  std::string why;
  std::optional<StringLiteralUnits> units = ::stringLiteralUnits(types, f->text, *f->tokens, l->token, &why);
  if (!units)
    fail(l, "a string literal: " + why); // (the checker said so before: Walker::typeOfLiteral)
  return std::move(*units);
}

auto codegen::Emitter::stringConstant(LiteralExpr* l) -> std::string
{
  // (L"..." is in the target's wchar_t: UTF-16 on Windows, UTF-32 elsewhere)
  StringLiteralUnits units = literalUnits(l);
  return units.unit->bits == 8 ? cStringConstant(std::move(units.narrow)) : wideStringConstant(units.wide, units.unit->bits);
}

auto codegen::Emitter::stringLiteralUnits(LiteralExpr* l, uint32_t& unitBytes) -> size_t
{
  const StringLiteralUnits units = literalUnits(l);
  unitBytes = units.unit->bits / 8;
  return units.size();
}

auto codegen::Emitter::wideStringConstant(const std::vector<uint32_t>& units, int bits) -> std::string
{
  std::string unit = bits == 16 ? "i16" : "i32", elements;
  for (uint32_t u : units)
    append(elements, unit, " ", decimal(u), ", ");
  append(elements, unit, " 0");
  std::string contents = "[" + std::to_string(units.size() + 1) + " x " + unit + "] [" + elements + "]";
  auto [name, isNew] = constantName("@.wstr.", contents);
  if (isNew)
    (emittingShared ? decls : moduleDecls[currentModule]) += literalDefinition(name, contents);
  return name;
}

auto codegen::Emitter::constantName(const char* prefix, const std::string& contents) -> std::pair<std::string, bool>
{
  std::string key = (emittingShared ? std::string("*") : std::to_string(currentModule)) + "|" + prefix + "|" + contents;
  if (auto mine = constantCache.find(key); mine != constantCache.end())
    return {mine->second, false};
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : contents)
    h = (h ^ c) * 1099511628211ull;
  char hex[17];
  snprintf(hex, sizeof hex, "%016llx", (unsigned long long)h);
  std::string base = std::string(prefix) + hex, name = base;
  bool isNew = false;
  for (int n = 2;; ++n)
  {
    Shared::LiteralShard& s = sh.literalShard(name);
    std::lock_guard lock(s.mutex);
    auto [it, inserted] = s.contents.try_emplace(name, contents);
    if (inserted || it->second == contents)
    {
      isNew = emittingShared ? s.shared.insert(name).second : !s.shared.count(name) && s.modules[currentModule].insert(name).second;
      break;
    }
    name = base + "." + std::to_string(n); // two contents with one hash (which takes the suffix is the emission order's)
  }
  constantCache.emplace(std::move(key), name);
  return {name, isNew};
}

auto codegen::Emitter::literalDefinition(const std::string& name, const std::string& contents) -> std::string
{
  return "$" + name.substr(1) + " = comdat any\n" + name + " = linkonce_odr unnamed_addr constant " + contents + ", comdat\n";
}

auto codegen::Emitter::irTypeName(const char* prefix, const Ty* t) -> std::string
{
  std::string printed = irString(t);
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : printed)
    h = (h ^ c) * 1099511628211ull;
  char hex[17];
  snprintf(hex, sizeof hex, "%016llx", (unsigned long long)h);
  std::string base = std::string(prefix) + hex;
  std::string name = base;
  std::lock_guard lock(sh.irTypeNamesMutex); // (the names alone: no layout is read here)
  for (int n = 2;; ++n)
  {
    auto [it, inserted] = irTypeNames.emplace(name, t);
    if (inserted || it->second == t)
      return name;
    if (sh.rebuilding && sh.closureOfOther.empty() && isLambda(t) && isLambda(it->second) && it->second->value == t->value && it->second->count == t->count)
      sh.closureOfOther = printed;
    name = base + "." + std::to_string(n);
  }
}

auto codegen::Emitter::cStringConstant(std::string bytes) -> std::string
{
  bytes += '\0';
  std::string escaped;
  for (unsigned char c : bytes)
  {
    if (c >= 0x20 && c < 0x7f && c != '"' && c != '\\')
      escaped += char(c);
    else
    {
      char buf[8];
      snprintf(buf, sizeof buf, "\\%02X", c);
      escaped += buf;
    }
  }
  std::string contents = "[" + std::to_string(bytes.size()) + " x i8] c\"" + escaped + "\"";
  auto [name, isNew] = constantName("@.str.", contents);
  if (isNew)
    (emittingShared ? decls : moduleDecls[currentModule]) += literalDefinition(name, contents);
  return name;
}

auto codegen::Emitter::parameterNamesConstant(FunctionDecl* function) -> std::string
{
  std::string contents = "[" + std::to_string(function->params.size() + 1) + " x ptr] [";
  for (Decl* d : function->params)
  {
    auto* p = static_cast<ParamDecl*>(d);
    append(contents, "ptr ", cStringConstant(p->name == UINT32_MAX ? std::string() : sym(p->name)), ", ");
  }
  contents += "ptr null]";
  auto [name, isNew] = constantName("@.params.", contents);
  if (isNew)
    (emittingShared ? decls : moduleDecls[currentModule]) += literalDefinition(name, contents);
  return name;
}

auto codegen::Emitter::useVtable(const StructInfo& info) -> void
{
  if (info.vtableText.empty()) // (a published layout's, which does not change)
    return;
  {
    auto tables = tablesLock();
    noteTableUser(info.vtableName);
    if (!vtablesIn[currentModule].insert(info.vtableName).second)
      return;
    moduleDecls[currentModule] += info.vtableText;
  }
  useDescriptor(info, false);
}

auto codegen::Emitter::noteTableUser(const std::string& table) -> void
{
  const std::string& user = owner.empty() ? currentFunctionName : owner; // (as an owned entry's: addOwnedEntry)
  uint64_t hash = NameHash::hash(user.data(), user.size());
  // (a function that asks again, each object it constructs, is its last asker already; one listed twice otherwise is taken
  // out twice: no search here, which a class constructed all over a module would make long)
  std::vector<uint64_t>& users = sh.tableUsers[currentModule][table];
  if (users.empty() || users.back() != hash)
    users.push_back(hash);
}

auto codegen::Emitter::typeNameConstant(const std::string& name, const std::string& printed, const std::string& irName) -> std::string
{
  const std::string bytes = printed + '\0' + (irName == printed ? std::string() : irName + '\0');
  std::string escaped;
  for (unsigned char c : bytes)
    if (c >= 0x20 && c < 0x7f && c != '"' && c != '\\')
      escaped += char(c);
    else
    {
      char hex[8];
      snprintf(hex, sizeof hex, "\\%02X", c);
      escaped += hex;
    }
  return "$" + name.substr(1) + " = comdat any\n" + name + " = linkonce_odr unnamed_addr constant [" + std::to_string(bytes.size()) + " x i8] c\"" + escaped +
         "\", comdat\n";
}

auto codegen::Emitter::typeIdentity(const Ty* type) -> std::string
{
  const std::string key = irString(type);
  std::string name = "@\"kpp.typeid." + key + "\"";
  auto tables = tablesLock(); // (vtablesIn, tableUsers: a table of the module's, as a descriptor is)
  noteTableUser(name);
  if (!vtablesIn[currentModule].insert(name).second)
    return name;
  const std::string nameConstant = "@\"kpp.typeid." + key + ".name\"";
  moduleDecls[currentModule] += "$" + name.substr(1) + " = comdat any\n" + name + " = linkonce_odr constant { ptr, ptr } { ptr " + nameConstant + ", ptr " +
                                name + " }, comdat\n" + typeNameConstant(nameConstant, types.toString(type, &symbols), key);
  return name;
}

auto codegen::Emitter::dynamicCast(NamedCastExpr* c, Expr* e) -> std::optional<Value>
{
  const Ty* target = types.stripRef(e->ty);
  if (!target || !target->isKnown())
    return std::nullopt;
  bool pointer = target->kind == TyKind::Pointer;
  const Ty* tcls = pointer ? target->inner : target;
  if (pointer && tcls && tcls->kind == TyKind::Void)
  {
    // `dynamic_cast<void*>(p)` ([expr.dynamic.cast] 7): the most derived object's address, the
    // subobject's own less its offset in that object (its vtable's offset to the top), null for
    // null. A conversion of the pointer alone gave a base's address that is not the first: `pb`
    // itself for a B* into `class C : A, B` (thread A's survey, 2026-11-06).
    Value p = rvalue(c->operand);
    const Ty* pointee = p.ty && p.ty->kind == TyKind::Pointer ? p.ty->inner : nullptr;
    if (!pointee || !isClass(pointee) || !structFor(pointee, e).polymorphic)
      return explicitConvert(p, e->ty, e); // (a pointer to a class that is not polymorphic: C++'s error, the checker's)
    auto lock = sharedLock();
    if (declaredNames.claim("@kpp.mostderived"))
    {
      decls += "$kpp.mostderived = comdat any\n"
               "define linkonce_odr ptr @kpp.mostderived(ptr %obj) comdat {\n"
               "entry:\n  %isnull = icmp eq ptr %obj, null\n  br i1 %isnull, label %null, label %start\n"
               "start:\n  %vt = load ptr, ptr %obj\n  %tp = getelementptr inbounds ptr, ptr %vt, i64 -2\n  %top = load ptr, ptr %tp\n"
               "  %topi = ptrtoint ptr %top to i64\n  %neg = sub i64 0, %topi\n  %r = getelementptr i8, ptr %obj, i64 %neg\n  ret ptr %r\n"
               "null:\n  ret ptr null\n}\n";
    }
    std::string r = newTemp();
    append(fn, "  ", r, " = call ptr @kpp.mostderived(ptr ", p.text, ")", bundle(), "\n");
    return Value{r, target, false};
  }
  if (!isClass(tcls))
    return std::nullopt;
  Value o = rvalue(c->operand);
  const Ty* scls = o.ty && o.ty->kind == TyKind::Pointer ? o.ty->inner : types.stripRef(o.ty);
  // The static conversion of the value made (the same class or a base of it, or a class that is not
  // polymorphic, the checker's error), never nullopt: the caller's conversion would emit the
  // operand again, and `dynamic_cast<Base*>(next())` called next() twice (until 2026-11-06).
  if (!isClass(scls) || !structFor(scls, e).polymorphic)
    return explicitConvert(o, e->ty, e);
  std::vector<std::pair<std::string, uint32_t>> path;
  if (classKey(scls) == classKey(tcls) || basePath(scls, tcls, path, e))
    return explicitConvert(o, e->ty, e);
  std::string descriptor = descriptorFor(tcls, e), source = descriptorFor(scls, e);
  useDescriptor(structFor(tcls, e));
  useDescriptor(structFor(scls, e));
  auto lock = sharedLock();
  if (!dyncastEmitted)
  {
    dyncastEmitted = true;
    decls += dynamicCastFunctions();
  }
  std::string r = newTemp();
  append(fn, "  ", r, " = call ptr @kpp.dyncast(ptr ", o.text, ", ptr ", source, ", ptr ", descriptor, ")", bundle(), "\n");
  if (pointer)
    return Value{r, e->ty, false};
  // `dynamic_cast<const T&>(x)`: the T object itself (its members are called on it); an x that
  // is no T throws BadCast.
  std::string bad = newTemp(), okL = newLabel("dyncast.ok"), badL = newLabel("dyncast.bad");
  append(fn, "  ", bad, " = icmp eq ptr ", r, ", null\n");
  append(fn, "  br i1 ", bad, ", label %", badL, ", label %", okL, "\n");
  startBlock(badL);
  throwFromLibrary("throwBadCast", e, "dynamic_cast to a reference of an object that is none");
  blockTerminated = true;
  startBlock(okL);
  return Value{r, target, false};
}

auto codegen::Emitter::dynamicCastFunctions() -> std::string
{
  // [expr.dynamic.cast] 8. A descriptor of a class with every base public and none twice (plain,
  // nearly all) needs a search for the target alone (@kpp.basesearch, first hit). Else
  // @kpp.dyncast.walk visits every subobject of the whole object and fills %st: { the target
  // subobject the operand is a public base of, or -1; the number of target subobjects; the last
  // one's place; whether it is public; whether the operand is a public base of the whole object }.
  return "$kpp.dyncast = comdat any\n"
         "define linkonce_odr ptr @kpp.dyncast(ptr %obj, ptr %source, ptr %target) comdat {\n"
         "entry:\n  %st = alloca [5 x i64]\n  %isnull = icmp eq ptr %obj, null\n  br i1 %isnull, label %fail, label %start\n"
         "start:\n  %vt = load ptr, ptr %obj\n  %tp = getelementptr inbounds ptr, ptr %vt, i64 -2\n  %top = load ptr, ptr %tp\n"
         "  %topi = ptrtoint ptr %top to i64\n  %dp = getelementptr inbounds ptr, ptr %vt, i64 -1\n  %d = load ptr, ptr %dp\n"
         "  %plainp = getelementptr inbounds i8, ptr %d, i64 24\n  %plain = load i64, ptr %plainp\n  %isPlain = icmp ne i64 %plain, 0\n"
         "  br i1 %isPlain, label %search, label %walk\n"
         "search:\n  %off = call i64 @kpp.basesearch(ptr %d, ptr %target)\n  %found = icmp sge i64 %off, 0\n  br i1 %found, label %ok, label %fail\n"
         "walk:\n  store i64 -1, ptr %st\n  %count = getelementptr inbounds i8, ptr %st, i64 8\n  store i64 0, ptr %count\n"
         "  %place = getelementptr inbounds i8, ptr %st, i64 16\n  %public = getelementptr inbounds i8, ptr %st, i64 24\n  store i64 0, ptr %public\n"
         "  %sourcePublic = getelementptr inbounds i8, ptr %st, i64 32\n  store i64 0, ptr %sourcePublic\n"
         "  %whole = call i1 @kpp.dyncast.walk(ptr %d, i64 0, i1 true, ptr %source, i64 %topi, ptr %target, ptr %st)\n"
         "  %down = load i64, ptr %st\n  %isDown = icmp sge i64 %down, 0\n  br i1 %isDown, label %ok, label %cross\n"
         "cross:\n  %n = load i64, ptr %count\n  %one = icmp eq i64 %n, 1\n  %p = load i64, ptr %public\n  %isPublic = icmp ne i64 %p, 0\n"
         "  %s = load i64, ptr %sourcePublic\n  %fromPublic = icmp ne i64 %s, 0\n  %both = and i1 %isPublic, %fromPublic\n  %may = and i1 %one, %both\n"
         "  %at = load i64, ptr %place\n  br i1 %may, label %ok, label %fail\n"
         "ok:\n  %result = phi i64 [ %off, %search ], [ %down, %walk ], [ %at, %cross ]\n  %delta = sub i64 %result, %topi\n"
         "  %r = getelementptr i8, ptr %obj, i64 %delta\n  ret ptr %r\n"
         "fail:\n  ret ptr null\n}\n"
         "$kpp.dyncast.walk = comdat any\n"
         "define linkonce_odr i1 @kpp.dyncast.walk(ptr %d, i64 %at, i1 %pub, ptr %source, i64 %sourceAt, ptr %target, ptr %st) comdat {\n"
         "entry:\n  %isClass = icmp eq ptr %d, %source\n  %isPlace = icmp eq i64 %at, %sourceAt\n  %isSource = and i1 %isClass, %isPlace\n"
         "  %np = getelementptr inbounds i8, ptr %d, i64 16\n  %n = load i64, ptr %np\n  br label %loop\n"
         "loop:\n  %i = phi i64 [ 0, %entry ], [ %i1, %body ]\n  %has = phi i1 [ %isSource, %entry ], [ %has1, %body ]\n"
         "  %more = icmp slt i64 %i, %n\n  br i1 %more, label %body, label %done\n"
         "body:\n  %skip = mul i64 %i, 24\n  %first = getelementptr inbounds i8, ptr %d, i64 32\n  %e = getelementptr inbounds i8, ptr %first, i64 %skip\n"
         "  %b = load ptr, ptr %e\n  %op = getelementptr inbounds i8, ptr %e, i64 8\n  %o = load i64, ptr %op\n"
         "  %fp = getelementptr inbounds i8, ptr %e, i64 16\n  %f = load i64, ptr %fp\n  %isPublic = icmp ne i64 %f, 0\n"
         "  %sub = add i64 %at, %o\n  %subPublic = and i1 %pub, %isPublic\n"
         "  %inside = call i1 @kpp.dyncast.walk(ptr %b, i64 %sub, i1 %subPublic, ptr %source, i64 %sourceAt, ptr %target, ptr %st)\n"
         "  %kept = and i1 %inside, %isPublic\n  %has1 = or i1 %has, %kept\n  %i1 = add i64 %i, 1\n  br label %loop\n"
         "done:\n  %wholeSource = and i1 %isSource, %pub\n  br i1 %wholeSource, label %noteSource, label %check\n"
         "noteSource:\n  %sp = getelementptr inbounds i8, ptr %st, i64 32\n  store i64 1, ptr %sp\n  br label %check\n"
         "check:\n  %isTarget = icmp eq ptr %d, %target\n  br i1 %isTarget, label %noteTarget, label %end\n"
         "noteTarget:\n  %cp = getelementptr inbounds i8, ptr %st, i64 8\n  %c = load i64, ptr %cp\n  %c1 = add i64 %c, 1\n  store i64 %c1, ptr %cp\n"
         "  %lp = getelementptr inbounds i8, ptr %st, i64 16\n  store i64 %at, ptr %lp\n  %pp = getelementptr inbounds i8, ptr %st, i64 24\n"
         "  %pz = zext i1 %pub to i64\n  store i64 %pz, ptr %pp\n  br i1 %has, label %noteDown, label %end\n"
         "noteDown:\n  store i64 %at, ptr %st\n  br label %end\n"
         "end:\n  ret i1 %has\n}\n"
         "$kpp.basesearch = comdat any\n"
         "define linkonce_odr i64 @kpp.basesearch(ptr %d, ptr %target) comdat {\n"
         "entry:\n  %same = icmp eq ptr %d, %target\n  br i1 %same, label %yes, label %scan\n"
         "scan:\n  %np = getelementptr inbounds i8, ptr %d, i64 16\n  %n = load i64, ptr %np\n  br label %loop\n"
         "loop:\n  %i = phi i64 [ 0, %scan ], [ %i1, %next ]\n  %more = icmp slt i64 %i, %n\n  br i1 %more, label %body, label %no\n"
         "body:\n  %at = mul i64 %i, 24\n  %at1 = add i64 %at, 32\n  %e = getelementptr inbounds i8, ptr %d, i64 %at1\n  %b = load ptr, ptr %e\n"
         "  %op = getelementptr inbounds i8, ptr %e, i64 8\n  %o = load i64, ptr %op\n  %r = call i64 @kpp.basesearch(ptr %b, ptr %target)\n"
         "  %hit = icmp sge i64 %r, 0\n  br i1 %hit, label %found, label %next\n"
         "found:\n  %sum = add i64 %r, %o\n  ret i64 %sum\n"
         "next:\n  %i1 = add i64 %i, 1\n  br label %loop\n"
         "yes:\n  ret i64 0\nno:\n  ret i64 -1\n}\n";
}

auto codegen::Emitter::baseSearchFunction(const std::string& name, const std::string& nullDescriptor) -> std::string
{
  // What a thrown type's descriptor lists is all it converts to (typeinfoFor): no search below it.
  std::string markers;
  if (!nullDescriptor.empty())
    markers = "entry:\n  %tn = getelementptr inbounds i8, ptr %target, i64 8\n  %tcount = load i64, ptr %tn\n"
              "  %marked = icmp slt i64 %tcount, 0\n  br i1 %marked, label %marker, label %plain\n"
              "marker:\n  %rp = getelementptr inbounds i8, ptr %target, i64 16\n  %real = load ptr, ptr %rp\n"
              "  %isExact = icmp eq i64 %tcount, -1\n  br i1 %isExact, label %exact, label %convert\n"
              "exact:\n  %exactSame = icmp eq ptr %d, %real\n  %exactResult = select i1 %exactSame, i64 0, i64 -1\n  ret i64 %exactResult\n"
              "convert:\n  %isNull = icmp eq ptr %d, " + nullDescriptor + "\n  br i1 %isNull, label %yes, label %convertSearch\n"
              "convertSearch:\n  %c = call i64 " + name + "(ptr %d, ptr %real)\n  ret i64 %c\n"
              "plain:\n";
  return "$" + name.substr(1) + " = comdat any\n" + baseSearchHeader(name) + "\n" + (markers.empty() ? "entry:\n" : markers) +
         "  %same = icmp eq ptr %d, %target\n  br i1 %same, label %yes, label %scan\n"
         "scan:\n  %np = getelementptr inbounds i8, ptr %d, i64 8\n  %n = load i64, ptr %np\n  br label %loop\n"
         "loop:\n  %i = phi i64 [ 0, %scan ], [ %i1, %next ]\n  %more = icmp slt i64 %i, %n\n  br i1 %more, label %body, label %no\n"
         "body:\n  %at = mul i64 %i, 16\n  %at1 = add i64 %at, 16\n  %e = getelementptr inbounds i8, ptr %d, i64 %at1\n  %b = load ptr, ptr %e\n"
         "  %op = getelementptr inbounds i8, ptr %e, i64 8\n  %o = load i64, ptr %op\n"
         "  %hit = icmp eq ptr %b, %target\n  br i1 %hit, label %found, label %next\n"
         "found:\n  ret i64 %o\n"
         "next:\n  %i1 = add i64 %i, 1\n  br label %loop\n"
         "yes:\n  ret i64 0\nno:\n  ret i64 -1\n}\n";
}

auto codegen::Emitter::floatConstant(double value, uint8_t bits) -> std::string
{
  double exact = bits == 32 ? double(float(value)) : value;
  uint64_t raw;
  memcpy(&raw, &exact, sizeof raw);
  char buf[32];
  snprintf(buf, sizeof buf, "0x%016llX", (unsigned long long)raw);
  return buf;
}

auto codegen::Emitter::lineOperand(uint32_t line) -> std::string
{
  if (!sh.patchableLines || !currentFile)
    return std::to_string(line);
  std::string& section = lineSections[currentFile];
  if (section.empty())
  {
    std::error_code ec;
    std::string path = std::filesystem::absolute(currentFile->path, ec).string(); // (as debugFileOf, a LineMap, names it)
    section = lineSlotSection(ec ? currentFile->path : path);
  }
  std::string function = currentFunctionName;
  if (function.rfind("@\"", 0) == 0)
    function = function.substr(2, function.size() - 3);
  else if (!function.empty() && function[0] == '@')
    function = function.substr(1);
  // (named by the emission's count, not the line: the function's code is the same wherever its asserts are)
  std::string name = "@\"" + function + ".line." + std::to_string(lineSlots++) + "\"";
  addOwnedEntry(name + " = private constant i32 " + std::to_string(line) + ", section \"" + section + "\", align 4\n");
  std::string value = newTemp();
  append(fn, "  ", value, " = load i32, ptr ", name, "\n");
  return value;
}

auto codegen::Emitter::endReached(Stmt* body) -> void
{
  uint32_t token = body ? body->token : 0;
  if (body && body->kind == NodeKind::BlockStmt && static_cast<BlockStmt*>(body)->endToken)
    token = static_cast<BlockStmt*>(body)->endToken;
  auto [line, column] = lineColumnOf(token);
  callAssertFailed(line, column, cStringConstant("control reached the end of a function that returns a value"));
}

auto codegen::Emitter::callAssertFailed(uint32_t line, uint32_t column, const std::string& text) -> void
{
  emitCall("", "void @kpp_assert_failed(ptr " + cStringConstant(programPathOf(currentFile)) + ", i32 " + lineOperand(line) + ", i32 " +
                   std::to_string(column) + ", ptr " + text + ")");
  usesAssert = true;
}

auto codegen::Emitter::checksUndefined(Node* at) const -> bool
{
  // (kpp's code and the library's; imported C keeps C's behaviour)
  return sh.sanitizeUndefined && at && currentFile && !currentFile->isImported;
}

auto codegen::Emitter::checksOverflow(Node* at) const -> bool
{
  return sh.sanitizeOverflow && at && currentFile && !currentFile->isImported;
}

auto codegen::Emitter::undefinedCheck(const std::string& failed, const std::string& what, Node* at) -> void
{
  std::string bad = newLabel("ub.fail"), ok = newLabel("ub.ok");
  append(fn, "  br i1 ", failed, ", label %", bad, ", label %", ok, "\n");
  startBlock(bad);
  auto [line, column] = lineColumnOf(at->token);
  callAssertFailed(line, column, cStringConstant(what));
  emitBranch(ok);
  startBlock(ok);
}

auto codegen::Emitter::checkFloatToInteger(const std::string& value, const Ty* from, const Ty* to, Node* at) -> void
{
  // Compared as a double: a float widens exactly. In range: above the lowest value minus one (the
  // conversion truncates toward zero) and below the highest plus one, both powers of two or exact
  // below 2^53; a NaN is neither. For 64 bits the lowest minus one is no double: at or above it.
  // (an enumeration of bool's: 0 or 1 once truncated, -1 < value < 2)
  bool toBool = to->kind == TyKind::Bool || (to->kind == TyKind::Enum && enumUnderlying(to)->kind == TyKind::Bool);
  unsigned bits = toBool ? 1 : unsigned(sizeOf(to, at) * 8);
  bool isUnsigned = toBool || to->isUnsigned;
  std::string v = value;
  if (sizeOf(from, at) == 4)
  {
    v = newTemp();
    append(fn, "  ", v, " = fpext float ", value, " to double\n");
  }
  double high = std::ldexp(1.0, int(isUnsigned ? bits : bits - 1));
  double low = isUnsigned ? -1.0 : -std::ldexp(1.0, int(bits - 1)) - (bits <= 52 ? 1.0 : 0.0);
  std::string above = newTemp(), below = newTemp(), inRange = newTemp(), out = newTemp();
  append(fn, "  ", above, " = fcmp ", (!isUnsigned && bits > 52 ? "oge" : "ogt"), " double ", v, ", ", floatConstant(low, 64), "\n");
  append(fn, "  ", below, " = fcmp olt double ", v, ", ", floatConstant(high, 64), "\n");
  append(fn, "  ", inRange, " = and i1 ", above, ", ", below, "\n");
  append(fn, "  ", out, " = xor i1 ", inRange, ", true\n");
  undefinedCheck(out, std::string("a floating value out of the range of ") + (toBool ? std::string("bool") : (isUnsigned ? "uint" : "int") + std::to_string(bits)), at);
}

auto codegen::Emitter::lineColumnOf(uint32_t token) -> std::pair<uint32_t, uint32_t>
{
  const std::vector<Token>& toks = *currentFile->tokens;
  const Token& t = toks[std::min<size_t>(token, toks.size() - 1)];
  // (the file's line starts, once: each position counted its lines from the file's start)
  const LineStarts& starts = linesOf(currentFile);
  uint32_t line = uint32_t(starts.line(t.offset)), column = uint32_t(starts.column(t.offset));
  // A position the code holds: an edit that moves it emits the function again (Shared::Definition::positions).
  if (moduleCount > 1)
    positionsNow.push_back({currentFile, line});
  return {line, column};
}

auto codegen::Emitter::sourceText(uint32_t fromToken, uint32_t toToken) -> std::string
{
  const std::vector<Token>& toks = *currentFile->tokens;
  if (fromToken >= toks.size() || toToken <= fromToken)
    return "";
  const Token& first = toks[fromToken];
  const Token& last = toks[std::min<size_t>(toToken - 1, toks.size() - 1)];
  return std::string(currentFile->text.substr(first.offset, last.offset + last.length - first.offset));
}

auto codegen::Emitter::functionWrittenIn() const -> FunctionDecl*
{
  if (!lambdaBody)
    return currentFunction;
  Decl* d = lambdaBody->ownFunction ? lambdaBody->ownFunction->parent : lambdaBody->closure ? lambdaBody->closure->parent : nullptr;
  // (one in the body of a lambda written outside any function, or in the copy of a generic one for an instance, is in the function
  // that stands for that lambda, which nobody writes)
  while (d && (d->kind != NodeKind::FunctionDecl || static_cast<const FunctionDecl*>(d)->lambda))
    d = d->parent;
  return static_cast<FunctionDecl*>(d);
}

auto codegen::Emitter::callerSiteLocation(const Ty* pt) -> std::string
{
  Restore<ParsedFile*> fileRestore(currentFile);
  currentFile = callerSiteFile;
  Node* at = callerSiteAt;
  const Ty* t = types.stripRef(pt);
  if (!t || !isClass(t))
    unsupported(at, "a caller location parameter whose type is not a class");
  StructInfo& info = structFor(t, at);
  if (info.fieldTypes.size() < 4)
    unsupported(at, "a caller location class without its four fields (file, line, column, function)");
  std::string addr = newObjectSlot(t, at);
  uint32_t token = at->kind == NodeKind::CallExpr ? static_cast<CallExpr*>(at)->callee->token : at->token; // the callee's name
  auto [line, column] = lineColumnOf(token);
  // The function that the call is written in (functionWrittenIn). Until 2026-12-25 a call in a lambda that no function holds named
  // the one that emitted the lambda first, which varied with the threads' order, one in a lambda in such a lambda that one's
  // closure, and the default argument of a lambda's parameter the function that the lambda is written in, not the lambda's caller,
  // all silently (spec language/caller_in_a_lambda_names_the_function_the_call_is_written_in).
  std::string function = callerSiteIn ? writtenName(callerSiteIn) : std::string();
  append(fn, "  store ptr ", cStringConstant(programPathOf(currentFile)), ", ptr ", gep(info.name, addr, 0), "\n");
  std::string lineValue = lineOperand(line); // (its load first)
  append(fn, "  store i32 ", lineValue, ", ptr ", gep(info.name, addr, 1), "\n");
  append(fn, "  store i32 ", decimal(column), ", ptr ", gep(info.name, addr, 2), "\n");
  append(fn, "  store ptr ", cStringConstant(function), ", ptr ", gep(info.name, addr, 3), "\n");
  return addr;
}

auto codegen::Emitter::conditionHolds(FunctionDecl* f) -> bool
{
  if (!f->condition)
    return true;
  std::optional<int64_t> v;
  {
    Restore<ParsedFile*> fileRestore(currentFile);
    currentFile = f->file;
    ConstContextScope context(*this, f);
    v = requiredInteger(f->condition);
  }
  if (!v)
    notConstant(f, "a conditional(...) whose condition is not a compile-time constant");
  return *v != 0;
}

auto codegen::Emitter::attributeText(Decl* d) -> std::string
{
  std::string s;
  if (d->attributes & ATTR_NoInline)
    s += "noinline ";
  if (d->attributes & ATTR_ForceInline)
    s += "alwaysinline ";
  return s;
}

auto codegen::Emitter::addDefinition(const std::string& name, const std::string& text, bool ownItself, bool counted) -> void
{
  if (moduleCount <= 1)
  {
    body += text;
    std::lock_guard lock(sh.definitionsMutex);
    definedIn[name] = 0; // (what generateLLVM's check of the functions used without a definition reads)
    return;
  }
  std::string declare = declareFromHeader(text);
  Shared::Definition definition = Shared::definitionOf(text);
  if (!sh.definitionTexts)
    Shared::outlineText(definition, sh.fullDebugInfo);
  definition.name = name;
  definition.owner = ownItself || owner.empty() ? name : owner;
  definition.counted = counted;
  bool onDemand = !onDemandNow.name.empty() && name == onDemandNow.name;
  // (a call operator a constant made, emitOwnCallOperator: no function's emission makes it again, so it has no record of one;
  // rebuildLLVM emits it again on its own when a layout it used, a body it inlined or a position it holds changes)
  bool ownOperator = onDemand && !onDemandNow.writer;
  // (a global's constructor, emitGlobalConstructor, its own owner as the lambdas its initializer writes are its: no record of an
  // emission either, rebuildLLVM emits it again through Shared::globalInits when a layout it used or a body it inlined changes)
  bool globalInit = ownItself && name == owner;
  if (onDemand)
  {
    definition.closure = onDemandNow.closure;
    definition.callType = onDemandNow.callType;
  }
  if ((!ownItself || globalInit) && (name == owner || onDemand) && !layoutsNow.empty())
  {
    // The layouts it and its lambdas used (a call operator emitted on demand: what its
    // emission used, its writer's so far included; emitted again with its writer).
    // (copied at its size: the session keeps every definition, and the buffer, grown by every use, is reused)
    std::sort(layoutsNow.begin(), layoutsNow.end());
    definition.layouts.assign(layoutsNow.begin(), std::unique(layoutsNow.begin(), layoutsNow.end()));
    for (const Ty* t : definition.layouts)
      definition.layoutBits |= types.unqualified(t) == t ? Shared::listBit(t) : ~uint64_t(0);
    layoutsNow.clear();
  }
  if ((name == owner || onDemand) && !positionsNow.empty())
  {
    // The positions it and its lambdas hold (a global's constructor: its own; an operator emitted on demand: its own, emitted
    // again with its writer).
    std::sort(positionsNow.begin(), positionsNow.end());
    definition.positions.assign(positionsNow.begin(), std::unique(positionsNow.begin(), positionsNow.end()));
    positionsNow.clear();
  }
  if ((!ownItself || globalInit) && (name == owner || onDemand) && !inlinedNow.empty())
  {
    // The function's own definition, its emission done: what it and its lambdas inlined. (What
    // an operator emitted on demand inlined emits its writer again, and the operator with it.)
    std::sort(inlinedNow.begin(), inlinedNow.end());
    definition.inlined.assign(inlinedNow.begin(), std::unique(inlinedNow.begin(), inlinedNow.end()));
    definition.inlinedBits = Shared::listBits(definition.inlined);
    inlinedNow.clear();
    if (!ownOperator && !globalInit)
      definition.emitted = std::make_unique<Instantiation>(
        onDemand ? Instantiation{onDemandNow.writer, {}, nullptr, currentModule, "", "", 0} : emittingNow);
  }
  else if (!ownItself && name == owner && !onDemand &&
           (!emittingNow.args.empty() || emittingNow.classTy || !definition.layouts.empty() || declaredInFunction(emittingNow.f)))
    // An instance, or a user of layouts: emitted again when they change. And a member function of a class that a function
    // declares, which goes with that function's body (rebuildModules, goneDecl). Until 2026-12-22 a static one that used no
    // class had no record, and stayed: an edit of its body changed nothing, silently (spec
    // kpp/server_static_member_function_of_a_local_class_follows_its_edit).
    definition.emitted = std::make_unique<Instantiation>(emittingNow);
  else if (onDemand && !ownOperator && !definition.layouts.empty())
    definition.emitted = std::make_unique<Instantiation>(Instantiation{onDemandNow.writer, {}, nullptr, currentModule, "", "", 0});
  if (!ownItself && !ownOperator && !definition.emitted && !definition.positions.empty())
    definition.emitted = std::make_unique<Instantiation>(onDemand ? Instantiation{onDemandNow.writer, {}, nullptr, currentModule, "", "", 0} : emittingNow);
  std::lock_guard lock(sh.definitionsMutex);
  sh.definitions[currentModule].push_back(std::move(definition));
  definedIn[name] = currentModule;
  declareLines[name] = std::move(declare);
}

auto codegen::Emitter::forgetLayoutAnswers() -> void
{
  layoutCache.clear();
  layoutByName.clear();
  packedLayoutSeen = false;
  sizeCache.clear();
  destructionCache.clear();
  destructionCallCounts.clear();
  memberwiseCallCounts.clear();
  objectCopies.clear();
  objectsFrom.clear();
  referencesFrom.clear();
  bindingCache.clear();
  boxedAlternatives.clear();
  throwingDestructionCache.clear();
  bitwiseRelocation.clear();
  bitwiseAssignment.clear();
  lvalueBitfield = {nullptr, nullptr}; // (a place in a layout that may go)
  droppedLayouts.clear();              // (nothing points into them once the answers above go)
}

auto codegen::Emitter::forgetDeclarationAnswers() -> void
{
  // Until 2026-12-14 they outlived the build that took them, in an emitter the session keeps: `Nest n{{.x = 3}};` went on
  // building its Nest from a B after an edit made A the aggregate naming x and B no aggregate, silently
  // (kpp/server_constructor_a_brace_list_picks_follows_an_edit_of_its_classes); a pointer to a member function of a class
  // whose empty first base had a data member added was refused, its second base still taken to be at the start
  // (kpp/server_pointer_to_a_member_function_follows_a_member_added_to_an_empty_base); an object whose member was made a
  // pointer to a data member was zeroed without its -1
  // (kpp/server_zeroed_object_holding_a_pointer_to_a_data_member_follows_its_member_s_type).
  // And until 2026-12-23 which alternatives of a typed union are boxed, the definitions that a type's values need, and the
  // enumerators' values. And until 2026-12-24 what makes an object of another class's object or what a reference is bound to for it,
  // and whether an object may refer to temporaries that live as long as it: `Holder holder{level, Item(level + 1)};` destroyed the Item
  // at once, SILENT, after an edit had made Holder's item a reference (spec
  // kpp/server_object_that_refers_to_a_temporary_since_an_edit_keeps_it).
  constructors.clear();
  dataMemberPointerHolders.clear();
  baseAtOffsetCache.clear();
  objectCopies.clear();
  objectsFrom.clear();
  referencesFrom.clear();
  bindingCache.clear();
  bindingPending.clear(); // (this and the next three: an emission that failed may have left them)
  bindingGuessed = false;
  conversionChoice = {};
  boxedAlternatives.clear();
  definitionsCache.clear();
  enumeratorValues.clear();
  instanceEnumerators.clear();
}

auto codegen::Emitter::noteLayout(const Ty* classTy) -> void
{
  if (memberwiseLayouts)
    memberwiseLayouts->push_back(classTy); // (a member-wise count being computed: noted again where it is asked)
  if (moduleCount > 1 && !owner.empty())
    layoutsNow.push_back(classTy);
}

auto codegen::Emitter::addOwnedEntry(const std::string& text) -> void
{
  if (moduleCount <= 1)
  {
    moduleDecls[currentModule] += text;
    return;
  }
  auto lock = sharedLock();
  sh.ownedEntries[currentModule].push_back({owner.empty() ? currentFunctionName : owner, text});
}

auto codegen::Emitter::sharedDeclarationOf(const std::string& header, std::string* name) -> std::string
{
  std::string declaration = declareFromHeader(header);
  if (declaration.starts_with("declare linkonce_odr "))
    declaration.erase(8, 13);
  if (name)
  {
    size_t at = header.find(" @");
    size_t end = header[at + 2] == '"' ? header.find('"', at + 3) + 1 : header.find('(', at);
    *name = header.substr(at + 1, end - at - 1);
  }
  return declaration;
}

auto codegen::Emitter::runtimeHeaders() -> std::vector<std::string>
{
  return {kppThrowHeader,     kppEhRethrowHeader,    kppEhPushHeader,       kppEhBeginHeader, kppEhEndHeader,
          kppEhFilterAnyHeader, kppEhFilterNoexceptHeader, kppEhUnhandledHeader, kppAssertFailedHeader, kppMissingHeader, baseSearchHeader("@kpp_eh_offset"),
          kppEhEnterHeader,   kppEhTerminateHeader, kppThreadAtExitHeader, kppAtExitHeader, kppCurrentExceptionHeader, kppFailureDialogHeader};
}

auto codegen::Emitter::declareFromHeader(const std::string& text) -> std::string
{
  size_t at = text.find(" @");
  size_t nameEnd = text[at + 2] == '"' ? text.find('"', at + 3) + 1 : text.find('(', at);
  size_t open = text.find('(', nameEnd);
  // The parameter list's own `)`: a parameter's attributes have parentheses of their own (`dereferenceable(16)`, a
  // kpp function's result slot and argument copies), and a quoted name may hold any.
  size_t close = open + 1;
  for (int depth = 1; close < text.size(); ++close)
    if (text[close] == '"')
      close = std::min(text.find('"', close + 1), text.size() - 1);
    else if (text[close] == '(')
      ++depth;
    else if (text[close] == ')' && --depth == 0)
      break;
  std::string params;
  size_t p = open + 1;
  while (p < close)
  {
    size_t comma = text.find(", ", p);
    if (comma == std::string::npos || comma > close)
      comma = close;
    std::string one = text.substr(p, comma - p);
    size_t pct = one.rfind(" %");
    if (pct != std::string::npos)
      one = one.substr(0, pct);
    append(params, (params.empty() ? "" : ", "), one);
    p = comma + 2;
  }
  std::string head = text.substr(7, nameEnd - 7);
  if (head.starts_with("weak_odr "))
    head.erase(0, 9); // a C header's inline function (a declaration has no linkage)
  else if (head.starts_with("weak "))
    head.erase(0, 5); // (one with GCC's weak attribute)
  return "declare " + head + "(" + params + ")";
}

auto codegen::Emitter::stubDefinition(const std::string& name, const std::string& ret, const std::string& params) -> std::string
{
  auto it = sh.stubMessages.find(name);
  return stubText(name, ret, params, it != sh.stubMessages.end() ? it->second : name);
}

auto codegen::Emitter::finishStubRuntime() -> void
{
  if (!sh.stubMissing || !declaredNames.claim("@kpp_missing"))
    return;
  emittingShared = true;
  std::string format = cStringConstant("kpp left this function out (it did not compile; see the compile's errors): %s\n");
  std::string line = sh.target.windows() ? cStringConstant("kpp left this function out (it did not compile; see the compile's errors): %s") : "";
  emittingShared = false;
  if (declaredNames.claim("@fprintf"))
    decls += "declare i32 @fprintf(ptr, ptr, ...)\n";
  std::string err = stderrStream();
  if (declaredNames.claim("@fflush"))
    decls += "declare i32 @fflush(ptr)\n";
  if (declaredNames.claim("@abort"))
    decls += "declare void @abort()\n";
  // (Windows: the report in a windowed program's error dialog too, without its line's end)
  std::string dialog = sh.target.windows() ? failureDialogText(line, "ptr %what") + failureDialog() : "";
  append(shared, sharedComdat("@kpp_missing"),
            std::string(kppMissingHeader), "\nentry:\n", failureDialogBuffer(),
            "  %f = call i32 @fflush(ptr null)\n", // (every stream first: the program's own output comes before the message)
            err, "  %r = call i32 (ptr, ptr, ...) @fprintf(ptr %err, ptr ", format, ", ptr %what)\n"
            "  %f2 = call i32 @fflush(ptr %err)\n", dialog, "  call void @abort()\n  unreachable\n}\n");
}

auto codegen::Emitter::declaredFunction(std::string_view line) -> std::string_view
{
  size_t at = line.find('@');
  if (at == std::string_view::npos || at + 1 >= line.size())
    return {};
  size_t end = line[at + 1] == '"' ? line.find('"', at + 2) : line.find('(', at);
  return end == std::string_view::npos ? std::string_view() : line.substr(at, end + (line[at + 1] == '"') - at);
}

auto codegen::Emitter::declaredName(std::string_view line) -> std::string_view
{
  if (line.starts_with("declare "))
    return declaredFunction(line);
  size_t equals = line.starts_with('@') ? line.find(" = ") : std::string_view::npos;
  if (equals == std::string_view::npos)
    return {};
  std::string_view linkage = line.substr(equals + 3);
  return linkage.starts_with("external ") || linkage.starts_with("extern_weak ") ? line.substr(0, equals) : std::string_view();
}

auto codegen::Emitter::declarationLeftOut(unsigned k, std::string_view line, const NameViewKeySet* programNames, std::string& out) -> bool
{
  if (line.rfind("declare ", 0) != 0)
    return false;
  std::string name(declaredFunction(line));
  if (name.empty())
    return false;
  size_t at = line.find('@'), nameEnd = at + name.size();
  const unsigned* in = sh.moduleDefining(name);
  if (in && *in == k && !(programNames && programNames->count(name)))
    return true;
  // --stub-missing: a function of the program used without a definition is defined
  // here as a stub (in every module: linkonce_odr), from its declaration.
  if (sh.stubMissing && sh.undefinedUses.count(name) && !definedIn.count(name))
  {
    out += stubDefinition(name, std::string(line.substr(8, at - 8)), std::string(line.substr(nameEnd)));
    return true;
  }
  return false;
}

auto codegen::Emitter::declsFor(unsigned k, bool types, const NameViewKeySet* programNames) -> std::string
{
  std::string out;
  const std::string& decls = this->decls.text;
  out.reserve(decls.size()); // (it grew from nothing to nearly all of it in every module, each step a copy)
  auto forEachLine = [&](auto&& f)
  {
    for (size_t pos = 0; pos < decls.size();)
    {
      size_t end = decls.find('\n', pos);
      if (end == std::string::npos)
        end = decls.size();
      f(std::string_view(decls.data() + pos, end - pos));
      pos = end + 1;
    }
  };
  auto write = [&](std::string_view line)
  {
    out.append(line);
    out += '\n';
  };
  // The types first, as in moduleText: LLVM reads a constant of a struct only after the struct's type line, and the sorted
  // declarations have a literal's (`$.data.X = comdat any`) before the types. Until 2026-12-21 a program written as one
  // module (--emit-llvm, --modules 1) with a constant list of structs was refused, "initializer with struct type has wrong
  // # elements" (OpenTTD's NWidgetPart lists).
  if (types)
    forEachLine([&](std::string_view line)
    {
      if (isTypeLine(line))
        write(line);
    });
  forEachLine([&](std::string_view line)
  {
    if (!isTypeLine(line) && !declarationLeftOut(k, line, programNames, out))
      write(line);
  });
  return out;
}

auto codegen::Emitter::typeLengthIn(std::string_view text) -> size_t
{
  if (text.empty())
    return 0;
  if (text[0] != '[' && text[0] != '{' && text[0] != '<')
    return std::min(text.find(' '), text.size());
  int open = 0;
  for (size_t i = 0; i < text.size(); ++i)
  {
    char c = text[i];
    if (c == '[' || c == '{' || c == '<')
      ++open;
    else if (c == ']' || c == '}' || c == '>')
      if (--open == 0)
        return i + 1;
  }
  return text.size();
}

auto codegen::Emitter::externalDeclarationOf(std::string_view line, std::string_view& name) -> std::string
{
  static constexpr std::string_view mark = " = linkonce_odr ";
  if (!line.starts_with('@'))
    return {};
  // (from the line's end, where both stand after the initializer: a table's is megabytes long, and was read through for each)
  const size_t comdat = line.rfind(", comdat");
  if (comdat == std::string_view::npos)
    return {};
  if (size_t debug = line.find(", !dbg !G", comdat); debug != std::string_view::npos)
    line = line.substr(0, debug); // (--debug-info's attachment is the definition's: Emitter::debugGlobal)
  size_t eq = line.find(mark);
  if (eq == std::string_view::npos)
    return {};
  name = line.substr(0, eq);
  std::string_view rest = line.substr(eq + mark.size());
  if (rest.starts_with("unnamed_addr "))
    rest.remove_prefix(13);
  bool tls = rest.starts_with("thread_local ");
  if (tls)
    rest.remove_prefix(13);
  std::string_view kind = rest.starts_with("global ") ? "global" : rest.starts_with("constant ") ? "constant" : "";
  if (kind.empty())
    return {};
  rest.remove_prefix(kind.size() + 1);
  size_t typeLength = typeLengthIn(rest);
  std::string declaration = std::string(name) + " = external " + (tls ? "thread_local " : "") + std::string(kind) + " " + std::string(rest.substr(0, typeLength));
  if (size_t align = line.rfind(", align "); align != std::string_view::npos && align > eq &&
      line.find_first_not_of("0123456789", align + 8) == std::string_view::npos)
    declaration += line.substr(align);
  return declaration;
}

auto codegen::Emitter::homeOf(std::string_view name, unsigned modules) -> unsigned
{
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : name)
    h = (h ^ c) * 1099511628211ull;
  return unsigned(h % modules);
}

auto codegen::Emitter::definedBy(std::string_view line) -> std::string_view
{
  size_t at = line.starts_with("declare ") || line.starts_with("define ") ? line.find('@') : line.starts_with("@") || line.starts_with("$") ? 0 : std::string_view::npos;
  if (at == std::string_view::npos || at + 1 >= line.size())
    return {};
  size_t end = line[at + 1] == '"' ? line.find('"', at + 2) + 1 : line.find_first_of(" (", at + 1);
  return end == std::string_view::npos || end <= at + 1 ? std::string_view() : line.substr(at + 1, end - at - 1);
}

auto codegen::Emitter::localLine(std::string_view line) -> bool
{
  return (line[0] == '@' && (line.find(" = private ") != std::string_view::npos || line.find(" = internal ") != std::string_view::npos)) ||
         line.starts_with("define private ") || line.starts_with("define internal ");
}

// A unit of the shared texts a release build's module carries only where its texts reach it (Shared::reachShared): a
// global's definition or declaration, a comdat, a function's definition or declaration. Never one of LLVM's own globals,
// nor one placed in a section by name or appended to: what the linker keeps whether a name reaches it or not. (Until
// 2026-12-22 every module had all the declarations of functions and variables defined elsewhere: the program's first call
// of a C function changed all of the modules' texts, and each was compiled again.)
static bool reachableUnit(std::string_view unit)
{
  if (unit.find(" section \"") != std::string_view::npos || unit.find(" appending ") != std::string_view::npos)
    return false;
  if (unit.starts_with("define ") || unit.starts_with("declare "))
    return true;
  if (unit.starts_with("$"))
    return unit.find(" = comdat ") != std::string_view::npos;
  return unit.starts_with("@") && unit.find(" = ") != std::string_view::npos && !unit.starts_with("@llvm.") && !unit.starts_with("@\"llvm.");
}

// A part of the shared declarations' text, so many whole lines, with what prepareModuleTexts reads in them, each list in their
// order.
struct codegen::Emitter::ScannedDeclarations
{
  struct Homed
  {
    std::string_view name; // with its `@`
    unsigned home;
    std::string declaration;
  };
  std::string_view text;
  std::vector<std::string_view> types;     // the type lines
  std::vector<std::string_view> functions; // those with a `declare` line
  std::vector<std::string_view> named;     // the program's functions that the lines name, where the globals are not homed
  // Where they are:
  std::vector<Homed> homed;
  std::vector<std::pair<unsigned, std::string_view>> homeNames; // the names that the homed globals' initializers use, each with its global's home
  std::vector<std::string_view> namedByShared;                  // those that the lines use which every module keeps
  std::vector<std::string_view> declared;                       // the functions and external variables declared
  std::vector<Shared::DeclUnit> units;
  size_t copied = 0;
};

auto codegen::Emitter::prepareModuleTexts() -> void
{
  // A debug build's homed globals (Shared::homeGlobals), with debug info too: its line tables
  // (DICompileUnit's LineTablesOnly) put no metadata on a global's line. (A release build's ThinLTO
  // imports constants into the modules that read them: not changed here.)
  sh.homeGlobals = moduleCount > 1 && sh.importableModules == 0;
  // (Again after a server's layout edit rewrote type lines in decls: the views below are into it.)
  sh.homedGlobals.clear();
  sh.homedComdats.clear();
  sh.namedByShared.clear();
  sh.homeNames.clear();
  sh.declUnits.clear();
  sh.declUnitsCopied = 0;
  sh.declUnitNames.clear();
  sh.homeNameGlobals.clear();
  sh.homeNameDeclared.clear();
  sh.namedBySharedGlobals.clear();
  sh.namedBySharedDeclared.clear();
  sh.sharedReferences.clear();
  // The shared declarations' lines, `decls`' text, finished before, are read in parts, on every emitter's thread: the types they
  // define, the functions they declare and name, and the homed globals. What was found is put into the tables in the parts'
  // order, each table on a thread of its own, beside the debug classes' definitions here, which take the emitters' threads. What
  // asks the finished tables is read in parts again. (On a thread for the types and one for the globals, this was 30 ms of the
  // game's debug build, and of each edit that lays a class out anew: 27 MB of text.)
  std::vector<ScannedDeclarations> parts;
  for (std::string_view text = decls.text; !text.empty();)
  {
    constexpr size_t bytes = 256 * 1024;
    const size_t end = text.size() > bytes ? text.find('\n', bytes) : std::string_view::npos;
    parts.emplace_back().text = text.substr(0, end == std::string_view::npos ? text.size() : end + 1);
    text.remove_prefix(parts.back().text.size());
  }
  onEmittersInChunks(parts.size(), [&](Emitter& em, size_t p) { em.scanDeclarations(parts[p]); }, 1);
  // An exception of a table's thread is thrown here once all are joined, after this thread's own.
  std::exception_ptr fillFailed[3];
  struct Joined
  {
    ~Joined()
    {
      for (std::thread& t : threads)
        if (t.joinable())
          t.join();
    }

    std::vector<std::thread> threads;
  } fills;
  auto filling = [&](std::exception_ptr& failed, auto fill)
  {
    if (parts.size() < 2)
      return fill(); // (little text: no thread for it)
    fills.threads.emplace_back([&failed, fill]
    {
      try
      {
        fill();
      }
      catch (...)
      {
        failed = std::current_exception();
      }
    });
  };
  auto found = [&](auto list)
  {
    size_t n = 0;
    for (const ScannedDeclarations& part : parts)
      n += (part.*list).size();
    return n;
  };
  filling(fillFailed[0], [&, this]
  {
    for (const ScannedDeclarations& part : parts)
      for (std::string_view name : part.functions)
        sharedDeclared.insert(std::string(name));
    for (const ScannedDeclarations& part : parts)
      for (std::string_view name : part.named)
        if (!sharedDeclared.count(name))
          sh.sharedReferences.emplace(name);
    const size_t types = sh.typeLines.size() + found(&ScannedDeclarations::types);
    sh.typeLines.reserve(types);
    sh.typeIndex.reserve(types);
    for (const ScannedDeclarations& part : parts)
      for (std::string_view line : part.types)
      {
        sh.typeIndex.emplace(line.substr(0, line.find(" = type ")), uint32_t(sh.typeLines.size()));
        sh.typeLines.push_back({line, {}});
      }
  });
  if (sh.homeGlobals)
  {
    filling(fillFailed[1], [&, this]
    {
      sh.homedGlobals.reserve(found(&ScannedDeclarations::homed));
      for (ScannedDeclarations& part : parts)
        for (ScannedDeclarations::Homed& g : part.homed)
          sh.homedGlobals.emplace(g.name, Shared::HomedGlobal{g.home, std::move(g.declaration)});
    });
    filling(fillFailed[2], [&, this]
    {
      sh.homedComdats.reserve(found(&ScannedDeclarations::homed));
      for (const ScannedDeclarations& part : parts)
        for (const ScannedDeclarations::Homed& g : part.homed)
          sh.homedComdats.emplace(g.name.substr(1), g.home); // (its `$` line names it without the `@`)
      sh.homeNames.assign(moduleCount, {});
      for (const ScannedDeclarations& part : parts)
      {
        for (const auto& [home, name] : part.homeNames)
          sh.homeNames[home].push_back(name);
        sh.namedByShared.insert(sh.namedByShared.end(), part.namedByShared.begin(), part.namedByShared.end());
        for (std::string_view name : part.declared)
          sh.declUnitNames.emplace(name, uint32_t(sh.declUnitNames.size()));
      }
    });
  }
  // A release build's shared units by the names that define them and the names they use (Shared::reachShared), and the
  // names the lines every module keeps use.
  sh.reachShared = moduleCount > 1 && sh.importableModules != 0;
  sh.reachUnitNames.clear();
  sh.reachUnitAt.clear();
  sh.reachUnitsDefining.clear();
  sh.reachRoots.clear();
  if (sh.reachShared)
    for (std::string_view all : {std::string_view(sh.decls.text), std::string_view(sh.shared.text)})
      forEachLine(all, [&](std::string_view unit)
      {
        std::vector<std::string_view> names;
        irNamesIn(unit, [&](size_t at, size_t length) { names.push_back(unit.substr(at + 1, length - 1)); });
        // (a global in another's comdat: `comdat($"??_7...")`)
        for (size_t at = unit.find("comdat($"); at != std::string_view::npos; at = unit.find("comdat($", at + 8))
          if (size_t end = unit.find(')', at + 8); end != std::string_view::npos)
            names.push_back(unit.substr(at + 8, end - at - 8));
        if (!reachableUnit(unit))
        {
          if (!isTypeLine(unit))
            sh.reachRoots.insert(sh.reachRoots.end(), names.begin(), names.end());
          return;
        }
        auto index = uint32_t(sh.reachUnitNames.size());
        sh.reachUnitAt.emplace(unit.data(), index);
        sh.reachUnitsDefining[definedBy(unit)].push_back(index);
        sh.reachUnitNames.push_back(std::move(names));
      });
  // (--stub-missing: a stub, written where a module uses a function left out (declsFor, declareUndefined after the
  // assembly), calls kpp_missing, which no module's own text names)
  if (sh.reachShared && sh.stubMissing)
    sh.reachRoots.push_back("kpp_missing");
  if (sh.fullDebugInfo)
    homeDebugClasses();
  findDebugValueClasses(); // (every build: the driver checks their debugValue)
  for (std::thread& t : fills.threads)
    t.join();
  for (const std::exception_ptr& failed : fillFailed)
    if (failed)
      std::rethrow_exception(failed);
  onEmittersInChunks(sh.typeLines.size(), [&](Emitter&, size_t i)
  {
    Shared::TypeLine& t = sh.typeLines[i];
    typeNamesIn(t.line.substr(t.line.find(" = type ")), [&](std::string_view name)
    {
      if (auto it = sh.typeIndex.find(name); it != sh.typeIndex.end())
        t.uses.push_back(it->second);
    });
  });
  if (sh.homeGlobals)
    homeDeclUnits(parts);
}

auto codegen::Emitter::scanDeclarations(ScannedDeclarations& part) -> void
{
  const std::string_view text = part.text;
  // The program functions the shared declarations name (a function's address in a shared global's
  // constant data), which every module but the defining one declares (moduleText): a kpp function's
  // quoted name and a C function's bare one alike. Until 2026-11-05 only the quoted names were
  // looked for, so `@"regs" = weak_odr global [...] [... ptr @specAddOne ...]` named an extern "C"
  // function no other module declared ("use of undefined value '@specAddOne'", thread D's find).
  // Where globals are homed, a module declares those of the globals it defines alone (HeadNames::homeReferences).
  if (!sh.homeGlobals)
    irNamesIn(text, [&](size_t at, size_t length)
    {
      if (length < 2 || text[at + 1] == '.')
        return; // (`@.str`, `@.data.`: the constants, never a function)
      if (const std::string_view name = text.substr(at, length); definedIn.count(name))
        part.named.push_back(name);
    });
  for (size_t pos = 0; pos < text.size();)
  {
    size_t end = text.find('\n', pos);
    if (end == std::string_view::npos)
      end = text.size();
    const std::string_view line = text.substr(pos, end - pos);
    pos = end + 1;
    if (isTypeLine(line))
    {
      part.types.push_back(line);
      continue;
    }
    const std::string_view declared = declaredName(line);
    if (!declared.empty() && line[0] != '@')
      part.functions.push_back(declared);
    if (!sh.homeGlobals)
      continue;
    std::string_view name;
    if (!declared.empty())
      part.declared.push_back(declared); // (a declaration names itself alone)
    else if (std::string declaration = externalDeclarationOf(line, name); !declaration.empty())
    {
      const unsigned home = homeOf(name, moduleCount);
      part.homed.push_back({name, home, std::move(declaration)});
      const std::string_view initializer = line.substr(name.size());
      irNamesIn(initializer, [&](size_t at, size_t length) { part.homeNames.push_back({home, initializer.substr(at, length)}); });
    }
    else if (!line.empty() && line[0] != '$' && line[0] != '%')
      irNamesIn(line, [&](size_t at, size_t length) { part.namedByShared.push_back(line.substr(at, length)); });
  }
}

auto codegen::Emitter::homeDeclUnits(std::vector<ScannedDeclarations>& parts) -> void
{
  onEmittersInChunks(parts.size(), [&](Emitter& em, size_t p) { em.homeDeclUnitsOf(parts[p]); }, 1);
  size_t count = 0;
  for (const ScannedDeclarations& part : parts)
    count += part.units.size();
  sh.declUnits.reserve(count);
  for (const ScannedDeclarations& part : parts)
  {
    sh.declUnitsCopied += part.copied;
    auto from = part.units.begin();
    // (the lines that every module copies are one unit across the parts' border too)
    if (from != part.units.end() && from->kind == Shared::DeclUnit::Kind::Copy && !sh.declUnits.empty() && sh.declUnits.back().kind == Shared::DeclUnit::Kind::Copy)
    {
      std::string_view& before = sh.declUnits.back().text;
      before = std::string_view(before.data(), size_t(from->text.data() + from->text.size() - before.data()));
      ++from;
    }
    sh.declUnits.insert(sh.declUnits.end(), from, part.units.end());
  }
  auto placesOf = [&](const std::vector<std::string_view>& names, std::vector<uint32_t>& globals, std::vector<uint32_t>& others)
  {
    for (std::string_view name : names)
      if (auto it = sh.homedGlobals.find(name); it != sh.homedGlobals.end())
        globals.push_back(uint32_t(it - sh.homedGlobals.begin()));
      else if (auto declared = sh.declUnitNames.find(name); declared != sh.declUnitNames.end())
        others.push_back(declared->second);
  };
  sh.homeNameGlobals.assign(sh.homeNames.size(), {});
  sh.homeNameDeclared.assign(sh.homeNames.size(), {});
  onEmittersInChunks(sh.homeNames.size() + 1, [&](Emitter&, size_t k)
  {
    if (k < sh.homeNames.size())
      placesOf(sh.homeNames[k], sh.homeNameGlobals[k], sh.homeNameDeclared[k]);
    else
      placesOf(sh.namedByShared, sh.namedBySharedGlobals, sh.namedBySharedDeclared);
  }, parts.size() < 2 ? sh.homeNames.size() + 1 : 1);
}

auto codegen::Emitter::homeDeclUnitsOf(ScannedDeclarations& part) -> void
{
  using Kind = Shared::DeclUnit::Kind;
  const std::string_view text = part.text;
  std::vector<Shared::DeclUnit>& units = part.units;
  for (size_t pos = 0; pos < text.size();)
  {
    size_t end = text.find('\n', pos);
    if (end == std::string_view::npos)
      end = text.size();
    std::string_view line = text.substr(pos, end - pos);
    pos = end + 1;
    Shared::DeclUnit unit{line, Kind::Copy, 0};
    if (isTypeLine(line))
      unit.kind = Kind::Type;
    else if (std::string_view name = declaredName(line); !name.empty())
      unit = {line, Kind::Declare, sh.declUnitNames.find(name)->second};
    else if (!line.empty() && line[0] == '$')
    {
      // `$name = comdat any`: the homed global's comdat only where it is defined
      size_t eq = line.find(" = comdat ");
      if (eq != std::string_view::npos)
        if (auto it = sh.homedComdats.find(line.substr(1, eq - 1)); it != sh.homedComdats.end())
          unit = {line, Kind::Comdat, it->second};
    }
    else if (!line.empty() && line[0] == '@')
    {
      size_t eq = line.find(" = ");
      if (eq != std::string_view::npos)
        if (auto it = sh.homedGlobals.find(line.substr(0, eq)); it != sh.homedGlobals.end())
          unit = {line, Kind::Global, uint32_t(it - sh.homedGlobals.begin())};
    }
    if (unit.kind == Kind::Copy)
    {
      part.copied += line.size() + 1;
      // (one unit with the Copy line before it: the lines between them, theirs, and its line's end, with the text)
      if (!units.empty() && units.back().kind == Kind::Copy &&
          units.back().text.data() + units.back().text.size() + 1 == line.data())
      {
        units.back().text = std::string_view(units.back().text.data(), units.back().text.size() + 1 + line.size());
        continue;
      }
    }
    units.push_back(unit);
  }
}

auto codegen::Emitter::homedDeclsFor(unsigned k, const NameViewKeySet* programNames, const std::vector<char>& named, std::vector<char> declared)
  -> std::string
{
  using Kind = Shared::DeclUnit::Kind;
  std::vector<char> needed(sh.homedGlobals.size(), 0);
  auto need = [&](uint32_t g)
  {
    if (sh.homedGlobals.begin()[g].second.home != k)
      needed[g] = 1;
  };
  for (uint32_t g = 0; g < named.size(); ++g)
    if (named[g])
      need(g);
  for (uint32_t g : sh.homeNameGlobals[k])
    need(g);
  for (uint32_t g : sh.namedBySharedGlobals)
    need(g);
  for (const std::vector<uint32_t>* places : {&sh.homeNameDeclared[k], &sh.namedBySharedDeclared})
    for (uint32_t d : *places)
      declared[d] = 1;
  // (room for the lines every module has and those this one chooses, without growing: the declarations and comdats counted
  // in whole, the globals as this module writes them)
  size_t room = sh.declUnitsCopied;
  for (const Shared::DeclUnit& unit : sh.declUnits)
    if (unit.kind == Kind::Declare ? declared[unit.which] != 0 : unit.kind == Kind::Comdat)
      room += unit.text.size() + 1;
    else if (unit.kind == Kind::Global)
    {
      const Shared::HomedGlobal& g = sh.homedGlobals.begin()[unit.which].second;
      room += g.home == k ? unit.text.size() + 1 : needed[unit.which] ? g.declaration.size() + 1 : 0;
    }
  std::string out;
  out.reserve(room);
  // declsFor's lines (no type definitions: moduleText writes those the module uses); a stub declsFor makes goes in as it is.
  for (const Shared::DeclUnit& unit : sh.declUnits)
  {
    std::string_view line = unit.text;
    switch (unit.kind)
    {
      case Kind::Type:
        continue;
      case Kind::Declare:
        // (--stub-missing: every module has the stubs, the program piece that calls one was handed over with its declaration)
        if ((!declared[unit.which] && !sh.stubMissing) || declarationLeftOut(k, line, programNames, out) || !declared[unit.which])
          continue;
        break;
      case Kind::Comdat:
        if (unit.which != k)
          continue;
        break;
      case Kind::Global:
      {
        const Shared::HomedGlobal& g = sh.homedGlobals.begin()[unit.which].second;
        if (g.home == k)
        {
          // The one definition: weak_odr, not linkonce_odr, which an optimizer drops where its
          // own module does not read it (a debug build with --optimize: the other modules'
          // declarations were then left undefined), as the destructor helpers' homes are.
          static constexpr std::string_view linkonce = " = linkonce_odr ";
          size_t eq = line.find(" = ");
          out.append(line.substr(0, eq));
          out += " = weak_odr ";
          out.append(line.substr(eq + linkonce.size()));
        }
        else if (needed[unit.which])
          out += g.declaration;
        else
          continue;
        out += '\n';
        continue;
      }
      case Kind::Copy:
        break;
    }
    out.append(line);
    out += '\n';
  }
  return out;
}

auto codegen::Emitter::reachedSharedUnits(std::vector<std::string_view> names) -> std::vector<char>
{
  std::vector<char> reached(sh.reachUnitNames.size(), 0);
  NameViewKeySet done;
  while (!names.empty())
  {
    std::string_view name = names.back();
    names.pop_back();
    if (!done.insert(name).second)
      continue;
    auto it = sh.reachUnitsDefining.find(name);
    if (it == sh.reachUnitsDefining.end())
      continue;
    for (uint32_t u : it->second)
      if (!reached[u])
      {
        reached[u] = 1;
        names.insert(names.end(), sh.reachUnitNames[u].begin(), sh.reachUnitNames[u].end());
      }
  }
  return reached;
}

auto codegen::Emitter::withReachedUnits(std::string_view text, const std::vector<char>& reached) -> std::string
{
  std::string out;
  out.reserve(text.size() / 8);
  forEachLine(text, [&](std::string_view unit)
  {
    if (auto it = sh.reachUnitAt.find(unit.data()); it != sh.reachUnitAt.end() && !reached[it->second])
      return;
    out.append(unit);
    out += '\n';
  });
  return out;
}

auto codegen::Emitter::reachedDeclsFor(unsigned k, const NameViewKeySet* programNames, const std::vector<char>& reached)
  -> std::string
{
  std::string out;
  out.reserve(decls.text.size() / 8);
  forEachLine(decls.text, [&](std::string_view unit)
  {
    if (auto it = sh.reachUnitAt.find(unit.data()); it != sh.reachUnitAt.end() && !reached[it->second])
      return;
    if (isTypeLine(unit) || declarationLeftOut(k, unit, programNames, out))
      return;
    out.append(unit);
    out += '\n';
  });
  return out;
}

namespace
{
  // A name with its hash, taken once for all the tables that the placement looks for it in.
  struct HashedName
  {
    std::string_view text;
    uint64_t hash = 0;

    HashedName() = default;
    explicit HashedName(std::string_view name) : text(name), hash(NameHash::hash(name.data(), name.size())) {}
    HashedName(std::string_view name, uint64_t itsHash) : text(name), hash(itsHash) {}
    bool operator==(const HashedName& other) const { return hash == other.hash && text == other.text; }

    struct Hash
    {
      size_t operator()(const HashedName& name) const { return size_t(name.hash); }
    };
  };

  // One module's part of the placement (Emitter::placeShortDefinitions), made on one thread.
  struct PlacingModule
  {
    static constexpr uint32_t none = ~0u;

    // A line of its declarations, or a definition there (a thunk's) whole.
    struct Line
    {
      std::string_view text;
      uint32_t name;        // the name it is for: its place in names
      uint32_t next = none; // the next line for the same name (a global and its comdat)
      bool local = false;   // the name is private to the module (Emitter::localLine)
      bool thunk = false;
    };
    struct Name
    {
      uint32_t first = none, last = none; // the lines for it
      uint32_t node = none;               // a name private to the module: its node, after the definitions'
    };
    std::vector<Line> lines;
    FlatMap<HashedName, Name, HashedName::Hash> names; // those that the lines are for and the private ones (none is erased: a place stays)
    std::vector<std::string_view> defined;             // per definition: the name it defines, in its text
    std::vector<char> leftOut;                         // per definition: folding left it out
    std::vector<uint64_t> used;                        // the hashes of the names each of the others uses (Definition::names), in turn

    // Its units: per definition, its own (none: it stays, or is left out); per unit its definitions, the lines it takes with it,
    // the lines of its code and, by their numbers among all modules' units, the units it calls. (Unit u's part of a list is from
    // [u] to [u + 1].)
    std::vector<uint32_t> unitOf, sizes;
    std::vector<uint32_t> definitions, definitionsFrom, taken, takenFrom, callees, calleesFrom;
    std::vector<std::pair<HashedName, uint32_t>> named; // the names its units define, by the shard of the names' table
    std::vector<uint32_t> namedFrom;
    uint32_t first = 0; // its first unit's number among all modules'
    std::vector<std::pair<std::string_view, unsigned>> placed; // the names it adds to Shared::placedIn

    uint32_t units() const { return uint32_t(sizes.size()); }
    static Span<const uint32_t> partOf(const std::vector<uint32_t>& list, const std::vector<uint32_t>& from, uint32_t u)
    {
      return {list.data() + from[u], from[u + 1] - from[u]};
    }
  };

  // A unit that several modules call, in the order of the lists of them.
  struct CalledUnit
  {
    static constexpr size_t listed = 8, digits = 3;
    uint64_t callers[listed / 4] = {}; // the first modules that call it, from 1 (0: no more), sixteen bits each
    uint32_t module = 0, unit = 0;     // its number among all modules' units
    uint32_t size = 0, hash = 0;

    bool operator<(const CalledUnit& other) const
    {
      return callers[0] != other.callers[0] ? callers[0] < other.callers[0] : callers[1] != other.callers[1] ? callers[1] < other.callers[1] : unit < other.unit;
    }
    // Its list's entry at depth, and after the list its hash's digits.
    uint32_t at(size_t depth) const
    {
      return depth < listed ? uint32_t(callers[depth / 4] >> (48 - 16 * (depth % 4))) & 0xFFFF : hash >> (4 * (digits - 1 - (depth - listed))) & 15;
    }
  };
}

auto codegen::Emitter::placeShortDefinitions(unsigned threads) -> void
{
  constexpr uint32_t none = PlacingModule::none;
  for (unsigned k = 0; k < moduleCount; ++k)
  {
    sh.placedHere[k].clear();
    sh.placedDecls[k].clear();
    sh.movedOut[k].clear();
    sh.placedAway[k].clear();
  }
  unsigned importable = sh.importableModules;
  if (!importable)
  {
    sh.placedIn.clear();
    return;
  }
  // f(k) for every module, on the threads (what each module's part writes is its own; the parts
  // are joined in module order after). A step that joins them does little: until DATE most of this was one thread's.
  auto forModules = [&](const auto& f) { forEachOnThreads(threads, moduleCount, [&](size_t k) { f(unsigned(k)); }); };
  std::vector<PlacingModule> parts(moduleCount);
  // The table of the units' names, each in the shard its hash says.
  constexpr size_t shards = 64;
  // The units that may move: per module after the importable ones, its short definitions
  // joined with the local names they share (each unit moves whole or not at all). The instances folding left out
  // (Shared::folded, folded before they are placed) are in no module: none is placed or calls, and a call of one is a call of
  // the one kept, whose module defines it as an alias of that one (moduleText).
  forModules([&](unsigned k)
  {
    PlacingModule& p = parts[k];
    const std::vector<Shared::Definition>& defs = sh.definitions[k];
    const uint32_t count = uint32_t(defs.size());
    // The module's declarations by the name each line is for (a global and its comdat).
    forEachLine(moduleDecls[k].text, [&](std::string_view line)
    {
      const std::string_view name = definedBy(line);
      if (name.empty())
        return;
      const uint32_t l = uint32_t(p.lines.size());
      auto place = p.names.try_emplace(HashedName(name)).first;
      PlacingModule::Name& lines = place->second;
      (lines.first == none ? lines.first : p.lines[lines.last].next) = l;
      lines.last = l;
      p.lines.push_back({line, uint32_t(place - p.names.begin()), none, localLine(line), line.starts_with("define ")});
    });
    p.leftOut.assign(count, 0);
    p.unitOf.assign(count, none);
    p.defined.resize(count);
    p.definitionsFrom.assign(1, 0);
    p.takenFrom.assign(1, 0);
    p.calleesFrom.assign(1, 0);
    p.namedFrom.assign(shards + 1, 0);
    std::vector<char> definesLocal(count, 0);
    size_t uses = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
      const std::string_view header = std::string_view(defs[i].text).substr(0, defs[i].text.find('\n'));
      p.defined[i] = definedBy(header);
      definesLocal[i] = !p.defined[i].empty() && localLine(header);
      p.leftOut[i] = !sh.folded.empty() && sh.folded.count(defs[i].name) != 0;
      uses += p.leftOut[i] ? 0 : defs[i].names.size();
    }
    p.used.reserve(uses);
    for (uint32_t i = 0; i < count; ++i)
      if (!p.leftOut[i])
        for (auto [at, length] : defs[i].names)
          p.used.push_back(NameHash::hash(defs[i].text.data() + at + 1, length - 1));
    if (k < importable)
      return;
    // A local name moves with every definition that names it, and the local names its line
    // names with it: the definitions and local names joined that way move together or stay
    // together. A group stays when one of its definitions is long, or a line that stays (one
    // not local) names one of its local names.
    uint32_t nodes = count;
    auto local = [&](PlacingModule::Name& name)
    {
      if (name.node == none)
        name.node = nodes++;
      return name.node;
    };
    for (const PlacingModule::Line& line : p.lines)
      if (line.local)
        local(p.names.begin()[line.name].second);
    std::vector<uint32_t> ownNode(count, none);
    for (uint32_t i = 0; i < count; ++i)
      if (definesLocal[i])
        ownNode[i] = local(p.names.try_emplace(HashedName(p.defined[i])).first->second);
    const auto* named = p.names.begin(); // (all are there now)
    std::vector<uint32_t> parent(nodes);
    std::iota(parent.begin(), parent.end(), 0u);
    auto find = [&](uint32_t x)
    {
      while (parent[x] != x)
        x = parent[x] = parent[parent[x]];
      return x;
    };
    auto join = [&](uint32_t a, uint32_t b) { parent[find(a)] = find(b); };
    std::vector<char> stays(nodes, 0);
    // What each definition and each line names of the module's names, by their places.
    std::vector<uint32_t> namedBy, namedByFrom{0}, lineNames, lineNamesFrom{0};
    size_t use = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
      if (!p.leftOut[i])
      {
        if (ownNode[i] != none)
          join(i, ownNode[i]);
        for (auto [at, length] : defs[i].names)
          if (auto it = p.names.find(HashedName(std::string_view(defs[i].text).substr(at + 1, length - 1), p.used[use++])); it != p.names.end())
          {
            namedBy.push_back(uint32_t(it - named));
            if (it->second.node != none)
              join(i, it->second.node);
          }
      }
      namedByFrom.push_back(uint32_t(namedBy.size()));
    }
    for (const PlacingModule::Line& line : p.lines)
    {
      irNamesIn(line.text, [&](size_t at, size_t length)
      {
        auto it = p.names.find(HashedName(line.text.substr(at + 1, length - 1)));
        if (it == p.names.end())
          return;
        lineNames.push_back(uint32_t(it - named));
        if (it->second.node == none)
          return;
        if (line.local)
          join(named[line.name].second.node, it->second.node);
        else
          stays[it->second.node] = 1;
      });
      lineNamesFrom.push_back(uint32_t(lineNames.size()));
    }
    for (uint32_t x = 0; x < nodes; ++x)
      if (stays[x])
        stays[find(x)] = 1;
    // (a definition's own lines, not its --debug-info metadata, `!N = ...` after them: with them counted,
    // a release build with debug information placed other definitions than one without, and ThinLTO
    // made other code of the game, 49 KB more, thread E 2026-11-07)
    std::vector<uint32_t> sizes(count, 0);
    for (uint32_t i = 0; i < count; ++i)
      if (!p.leftOut[i])
      {
        sizes[i] = defs[i].text.codeLines();
        if (p.defined[i].empty() || sizes[i] > shortLines)
          stays[find(i)] = 1;
      }
    // What each definition names from the module's declarations, and what those name in turn:
    // copied with it, or (a local name of its group) moved with it. A local name of another
    // group reached through a copied line keeps the definition's group where it is.
    std::vector<uint32_t> reached, reachedFrom(count, 0), reachedEnd(count, 0), seen(p.names.size(), none), work;
    for (uint32_t i = 0; i < count; ++i)
    {
      const uint32_t group = find(i);
      if (p.leftOut[i] || stays[group])
        continue;
      reachedFrom[i] = uint32_t(reached.size());
      work.assign(namedBy.begin() + namedByFrom[i], namedBy.begin() + namedByFrom[i + 1]);
      while (!work.empty())
      {
        const uint32_t n = work.back();
        work.pop_back();
        if (seen[n] == i)
          continue;
        seen[n] = i;
        if (const uint32_t node = named[n].second.node; node != none && find(node) != group)
        {
          stays[group] = 1;
          break;
        }
        for (uint32_t l = named[n].second.first; l != none; l = p.lines[l].next)
        {
          reached.push_back(l);
          work.insert(work.end(), lineNames.begin() + lineNamesFrom[l], lineNames.begin() + lineNamesFrom[l + 1]);
        }
      }
      reachedEnd[i] = uint32_t(reached.size());
    }
    // The groups that move are the units, in the order of their first definitions.
    std::vector<uint32_t> unitOfGroup(nodes, none);
    for (uint32_t i = 0; i < count; ++i)
    {
      const uint32_t group = find(i);
      if (p.leftOut[i] || stays[group])
        continue;
      uint32_t& u = unitOfGroup[group];
      if (u == none)
      {
        u = p.units();
        p.sizes.push_back(0);
        p.definitionsFrom.push_back(0);
        p.takenFrom.push_back(0);
      }
      p.unitOf[i] = u;
      p.sizes[u] += sizes[i];
      ++p.definitionsFrom[u + 1];
      p.takenFrom[u + 1] += reachedEnd[i] - reachedFrom[i];
    }
    std::partial_sum(p.definitionsFrom.begin(), p.definitionsFrom.end(), p.definitionsFrom.begin());
    std::partial_sum(p.takenFrom.begin(), p.takenFrom.end(), p.takenFrom.begin());
    p.definitions.resize(p.definitionsFrom.back());
    p.taken.resize(p.takenFrom.back());
    std::vector<uint32_t> nextDefinition = p.definitionsFrom, nextTaken = p.takenFrom;
    std::vector<std::pair<HashedName, uint32_t>> names; // (an instance left out is called as the one kept)
    for (uint32_t i = 0; i < count; ++i)
    {
      const uint32_t u = p.unitOf[i];
      if (u == none)
        continue;
      p.definitions[nextDefinition[u]++] = i;
      std::copy(reached.begin() + reachedFrom[i], reached.begin() + reachedEnd[i], p.taken.begin() + nextTaken[u]);
      nextTaken[u] += reachedEnd[i] - reachedFrom[i];
      names.push_back({HashedName(p.defined[i]), u});
      if (auto kept = sh.foldedInto.find(defs[i].name); kept != sh.foldedInto.end())
        for (const std::string& alias : kept->second)
          names.push_back({HashedName(std::string_view(alias).substr(1)), u});
    }
    for (const auto& [name, u] : names)
      ++p.namedFrom[name.hash % shards + 1];
    std::partial_sum(p.namedFrom.begin(), p.namedFrom.end(), p.namedFrom.begin());
    std::vector<uint32_t> nextNamed = p.namedFrom;
    p.named.resize(names.size());
    for (const auto& entry : names)
      p.named[nextNamed[entry.first.hash % shards]++] = entry;
  });
  uint32_t units = 0;
  for (PlacingModule& p : parts)
  {
    p.first = units;
    units += p.units();
  }
  std::vector<FlatMap<HashedName, uint32_t, HashedName::Hash>> unitNames(shards); // the name of a unit's definition -> the unit
  forEachOnThreads(threads, shards, [&](size_t s)
  {
    size_t count = 0;
    for (const PlacingModule& p : parts)
      count += p.namedFrom[s + 1] - p.namedFrom[s];
    unitNames[s].reserve(count);
    for (const PlacingModule& p : parts)
      for (uint32_t n = p.namedFrom[s]; n < p.namedFrom[s + 1]; ++n)
        unitNames[s].try_emplace(p.named[n].first, p.first + p.named[n].second);
  });
  auto unitNamed = [&](const HashedName& name)
  {
    const auto& shard = unitNames[name.hash % shards];
    auto it = shard.find(name);
    return it == shard.end() ? none : it->second;
  };
  // The modules each unit's definitions are called from: those of the definitions that stay
  // (or the module's declarations' thunks) naming one directly, and those a unit naming one is
  // called from. A bit per module. (A vtable or another constant names functions and calls none: ThinLTO imports it without
  // them. Counted as calls, a popular constructor's vtable had every module call all its class's functions, and what those call:
  // one importable module then held a quarter of the code that several modules call.)
  const size_t words = (moduleCount + 63) / 64;
  std::vector<std::atomic<uint64_t>> callers(units * words);
  std::vector<Span<const uint32_t>> calleesOf(units);
  auto calledFrom = [&](uint32_t unit, unsigned k)
  {
    std::atomic<uint64_t>& word = callers[unit * words + k / 64];
    if (const uint64_t bit = uint64_t(1) << (k % 64); !(word.load(std::memory_order_relaxed) & bit))
      word.fetch_or(bit, std::memory_order_relaxed);
  };
  forModules([&](unsigned k)
  {
    PlacingModule& p = parts[k];
    const std::vector<Shared::Definition>& defs = sh.definitions[k];
    std::vector<std::pair<uint32_t, uint32_t>> calls; // a unit of the module's -> a unit it calls
    size_t use = 0;
    for (uint32_t i = 0; i < defs.size(); ++i)
      if (!p.leftOut[i])
        for (auto [at, length] : defs[i].names)
          if (const uint32_t callee = unitNamed(HashedName(std::string_view(defs[i].text).substr(at + 1, length - 1), p.used[use++])); callee != none)
          {
            if (p.unitOf[i] == none)
              calledFrom(callee, k);
            else if (callee != p.first + p.unitOf[i])
              calls.push_back({p.unitOf[i], callee});
          }
    std::vector<std::pair<uint32_t, uint32_t>> thunkCalls; // a thunk's line -> a unit it calls (by line)
    for (uint32_t l = 0; l < p.lines.size(); ++l)
      if (const std::string_view line = p.lines[l].text; p.lines[l].thunk)
        irNamesIn(line, [&](size_t at, size_t length)
        {
          if (const uint32_t callee = unitNamed(HashedName(line.substr(at + 1, length - 1))); callee != none)
          {
            thunkCalls.push_back({l, callee});
            calledFrom(callee, k);
          }
        });
    // What a thunk that a unit takes with it calls is called from wherever the unit is.
    if (!thunkCalls.empty())
      for (uint32_t u = 0; u < p.units(); ++u)
        for (uint32_t l : PlacingModule::partOf(p.taken, p.takenFrom, u))
          if (p.lines[l].thunk && !p.lines[l].local)
            for (auto it = std::lower_bound(thunkCalls.begin(), thunkCalls.end(), std::pair<uint32_t, uint32_t>(l, 0)); it != thunkCalls.end() && it->first == l; ++it)
              if (it->second != p.first + u)
                calls.push_back({u, it->second});
    p.calleesFrom.assign(p.units() + 1, 0);
    for (auto [from, to] : calls)
      ++p.calleesFrom[from + 1];
    std::partial_sum(p.calleesFrom.begin(), p.calleesFrom.end(), p.calleesFrom.begin());
    std::vector<uint32_t> next = p.calleesFrom;
    p.callees.resize(calls.size());
    for (auto [from, to] : calls)
      p.callees[next[from]++] = to;
    for (uint32_t u = 0; u < p.units(); ++u)
      calleesOf[p.first + u] = PlacingModule::partOf(p.callees, p.calleesFrom, u);
  });
  // Unit u's callers call what it calls too, and so on. (On all threads at once: the thread that adds a caller to a unit hands it
  // on to what that one calls, so all are handed on once every thread is done, in whichever order.)
  auto handOn = [&](uint32_t u, std::vector<uint32_t>& work)
  {
    work.assign(1, u);
    while (!work.empty())
    {
      u = work.back();
      work.pop_back();
      for (uint32_t c : calleesOf[u])
      {
        bool grew = false;
        for (size_t w = 0; w < words; ++w)
          if (const uint64_t bits = callers[u * words + w].load(std::memory_order_relaxed); bits & ~callers[c * words + w].load(std::memory_order_relaxed))
            grew = (bits & ~callers[c * words + w].fetch_or(bits, std::memory_order_relaxed)) != 0 || grew;
        if (grew)
          work.push_back(c);
      }
    }
  };
  forModules([&](unsigned k)
  {
    std::vector<uint32_t> work;
    for (uint32_t u = 0; u < parts[k].units(); ++u)
      handOn(parts[k].first + u, work);
  });
  // A unit nothing calls (a virtual function, one whose address is taken) stays where it was
  // emitted, and calls from there.
  std::vector<char> uncalled(units, 0);
  forModules([&](unsigned k)
  {
    for (uint32_t u = parts[k].first; u < parts[k].first + parts[k].units(); ++u)
      uncalled[u] = std::all_of(&callers[u * words], &callers[u * words] + words, [](const std::atomic<uint64_t>& w) { return w.load(std::memory_order_relaxed) == 0; });
  });
  forModules([&](unsigned k)
  {
    std::vector<uint32_t> work;
    for (uint32_t u = parts[k].first; u < parts[k].first + parts[k].units(); ++u)
      if (uncalled[u])
      {
        calledFrom(u, k);
        handOn(u, work);
      }
  });
  // The importable module of each unit that several modules call. The units are in the order of the modules that call them,
  // each its list of them, so that those the same modules call, and what they call in turn, are together, and the order is
  // cut into the importable modules by size. It is cut between groups (the units whose lists begin alike, of as many modules
  // as make a group small): an edit that changes a function's size moves the cuts by its few lines, and none passes a group.
  // Those that the same modules call, more than a small group (what every module calls), are in the order of a hash of what
  // their names have in common (Shared::homeKey), whose first digits go on with their lists.
  std::vector<unsigned> goesTo(units, 0); // the module that each unit is placed in: its importable one first
  {
    std::vector<std::vector<CalledUnit>> called(moduleCount);
    forModules([&](unsigned k)
    {
      for (uint32_t u = parts[k].first; u < parts[k].first + parts[k].units(); ++u)
      {
        CalledUnit c;
        size_t n = 0;
        for (size_t w = 0; w < words; ++w)
          for (uint64_t bits = callers[u * words + w].load(std::memory_order_relaxed); bits != 0 && n < CalledUnit::listed; bits &= bits - 1, ++n)
            c.callers[n / 4] |= std::min<uint64_t>(w * 64 + std::countr_zero(bits) + 1, 0xFFFF) << (48 - 16 * (n % 4));
        if (n < 2)
          continue;
        c.module = k;
        c.unit = u;
        c.size = parts[k].sizes[u - parts[k].first];
        called[k].push_back(c);
      }
      std::sort(called[k].begin(), called[k].end());
    });
    // The modules' lists, each sorted, merged two by two.
    std::vector<CalledUnit> order, merged;
    std::vector<size_t> runs{0};
    size_t total = 0;
    for (const std::vector<CalledUnit>& list : called)
    {
      order.insert(order.end(), list.begin(), list.end());
      runs.push_back(order.size());
      for (const CalledUnit& c : list)
        total += c.size;
    }
    merged.resize(order.size());
    while (runs.size() > 2)
    {
      std::vector<size_t> longer{0};
      for (size_t r = 2; r < runs.size() + 1; r += 2)
        longer.push_back(runs[std::min(r, runs.size() - 1)]);
      forEachOnThreads(threads, longer.size() - 1, [&](size_t m)
      {
        auto from = order.begin() + runs[2 * m], middle = order.begin() + runs[2 * m + 1], end = order.begin() + longer[m + 1];
        std::merge(from, middle, middle, end, merged.begin() + runs[2 * m]);
      });
      order.swap(merged);
      runs.swap(longer);
    }
    const size_t small = total / (size_t(importable) * 8);
    size_t before = 0; // the lines of the groups already placed
    auto place = [&](auto& self, size_t from, size_t end, size_t depth) -> void
    {
      size_t size = 0;
      for (size_t i = from; i < end; ++i)
        size += order[i].size;
      if (size <= small || depth == CalledUnit::listed + CalledUnit::digits)
      {
        unsigned to = unsigned(std::min<size_t>(importable - 1, (before + size / 2) * importable / std::max<size_t>(total, 1)));
        for (size_t i = from; i < end; ++i)
          goesTo[order[i].unit] = to;
        before += size;
        return;
      }
      if (depth == CalledUnit::listed)
      {
        for (size_t i = from; i < end; ++i)
        {
          const PlacingModule& p = parts[order[i].module];
          const std::string_view name = p.defined[p.definitions[p.definitionsFrom[order[i].unit - p.first]]];
          order[i].hash = uint32_t(uint64_t(std::hash<std::string_view>()(Shared::homeKey(name))) >> (64 - 4 * CalledUnit::digits));
        }
        std::sort(order.begin() + from, order.begin() + end, [](const CalledUnit& a, const CalledUnit& b) { return a.hash != b.hash ? a.hash < b.hash : a.unit < b.unit; });
      }
      for (size_t i = from, next; i < end; i = next)
      {
        for (next = i; next < end && order[next].at(depth) == order[i].at(depth);)
          ++next;
        self(self, i, next, depth + 1);
      }
    };
    place(place, 0, order.size(), 0);
  }
  // Where each unit goes, then what it takes with it.
  forModules([&](unsigned k)
  {
    const PlacingModule& p = parts[k];
    for (uint32_t u = 0; u < p.units(); ++u)
    {
      unsigned count = 0, only = 0;
      for (size_t w = 0; w < words; ++w)
        if (const uint64_t bits = callers[(p.first + u) * words + w].load(std::memory_order_relaxed))
        {
          count += unsigned(std::popcount(bits));
          only = unsigned(w * 64 + std::countr_zero(bits));
        }
      unsigned& to = goesTo[p.first + u];
      to = count == 0 ? k : count == 1 ? only : to;
      if (to == k)
        continue;
      for (uint32_t l : PlacingModule::partOf(p.taken, p.takenFrom, u)) // (a local name the module it would go to has a line of its own for)
        if (p.lines[l].local)
          if (auto there = parts[to].names.find(p.names.begin()[p.lines[l].name].first); there != parts[to].names.end() && there->second.first != none)
          {
            to = k;
            break;
          }
    }
  });
  std::vector<std::vector<std::pair<unsigned, uint32_t>>> arriving(moduleCount); // per module: the units placed in it, each its module and which there
  for (unsigned k = 0; k < moduleCount; ++k)
    for (uint32_t u = 0; u < parts[k].units(); ++u)
      if (const unsigned to = goesTo[parts[k].first + u]; to != k)
        arriving[to].push_back({k, u});
  // placedIn has nearly all of them already where an edit's build places again.
  const NameKeyMap<unsigned>& placedBefore = sh.placedIn;
  std::vector<char> stands(placedBefore.size(), 0);
  forModules([&](unsigned k)
  {
    PlacingModule& p = parts[k];
    std::vector<char>& away = sh.placedAway[k];
    std::vector<std::string_view>& moved = sh.movedOut[k];
    for (uint32_t u = 0; u < p.units(); ++u)
    {
      const unsigned to = goesTo[p.first + u];
      if (to == k)
        continue;
      away.resize(p.defined.size(), 0);
      for (uint32_t i : PlacingModule::partOf(p.definitions, p.definitionsFrom, u))
      {
        away[i] = 1;
        const std::string_view name(p.defined[i].data() - 1, p.defined[i].size() + 1); // (with its `@`)
        if (auto it = placedBefore.find(name); it != placedBefore.end() && it->second == to)
          stands[it - placedBefore.begin()] = 1;
        else
          p.placed.push_back({name, to});
      }
      for (uint32_t l : PlacingModule::partOf(p.taken, p.takenFrom, u))
        if (p.lines[l].local)
          moved.push_back(p.lines[l].text); // (its module has it no longer)
    }
    std::sort(moved.begin(), moved.end(), [](std::string_view a, std::string_view b) { return a.data() < b.data(); });
    moved.erase(std::unique(moved.begin(), moved.end(), [](std::string_view a, std::string_view b) { return a.data() == b.data(); }), moved.end());
  });
  std::vector<std::string> placedNoMore;
  for (size_t n = 0; n < stands.size(); ++n)
    if (!stands[n])
      placedNoMore.push_back(placedBefore.begin()[n].first);
  for (const std::string& name : placedNoMore)
    sh.placedIn.erase(name);
  size_t added = 0;
  for (const PlacingModule& p : parts)
    added += p.placed.size();
  sh.placedIn.reserve(sh.placedIn.size() + added);
  for (const PlacingModule& p : parts)
    for (auto [name, to] : p.placed)
      sh.placedIn[name] = to;
  forModules([&](unsigned to)
  {
    // The lines that the units bring, one of each kind for a name: of a comdat, a global, a function.
    struct Brought
    {
      std::string_view name;
      std::array<std::string_view, 3> lines;
    };
    std::vector<Brought> brought;
    FlatMap<HashedName, uint32_t, HashedName::Hash> broughtFor;
    const auto& own = parts[to].names; // what the module's declarations define or declare
    size_t size = 0;
    for (auto [k, u] : arriving[to])
    {
      const PlacingModule& p = parts[k];
      for (uint32_t i : PlacingModule::partOf(p.definitions, p.definitionsFrom, u))
        sh.placedHere[to].push_back(&sh.definitions[k][i]);
      for (uint32_t l : PlacingModule::partOf(p.taken, p.takenFrom, u))
      {
        const PlacingModule::Line& line = p.lines[l];
        const HashedName& name = p.names.begin()[line.name].first;
        if (!line.local)
          if (auto it = own.find(name); it != own.end() && it->second.first != none)
            continue;
        auto [place, isNew] = broughtFor.try_emplace(name, uint32_t(brought.size()));
        if (isNew)
          brought.push_back({name.text, {}});
        std::string_view& text = brought[place->second].lines[line.text[0] == '$' ? 0 : line.text[0] == '@' ? 1 : 2];
        if (!line.local && !text.empty())
          continue;
        size += line.text.size() + 1;
        text = line.text;
      }
    }
    std::sort(brought.begin(), brought.end(), [](const Brought& a, const Brought& b) { return a.name < b.name; });
    std::string& decls = sh.placedDecls[to];
    decls.reserve(size);
    for (size_t kind = 0; kind < 3; ++kind)
      for (const Brought& b : brought)
      {
        const std::string_view line = b.lines[kind];
        if (line.empty())
          continue;
        if (line.starts_with("declare ")) // (not a declaration of what is now defined here)
        {
          const std::string_view name = definedBy(line);
          if (const unsigned* in = sh.moduleDefining(std::string_view(name.data() - 1, name.size() + 1)); in && *in == to)
            continue;
        }
        decls += line;
        decls += '\n';
      }
  });
  forModules([&](unsigned k) { parts[k] = PlacingModule(); }); // (freed on the threads)
}

auto codegen::Emitter::modulePieces(unsigned k, const std::string& prefix, bool instancePiece, std::string* errors, Shared::PieceTrace* trace) -> ModulePieces
{
  if (trace)
  {
    *trace = {};
    trace->complete = true;
  }
  // The names the module's texts use as numbers (Shared::HeadNames, made for this assembly: what each is, asked once a build),
  // the module's marks of them in an array of its own.
  using HeadNames = Shared::HeadNames;
  const HeadNames& numbers = sh.headNames;
  if (!numbers.madeFor(sh))
    throw std::logic_error("codegen: module " + std::to_string(k) +
                           " assembled without its build's name numbers (prepareAssembly)");
  constexpr uint32_t none = HeadNames::none;
  enum : uint8_t
  {
    Seen = 1,     // (considered)
    Reached = 2,  // (by an instance piece's own declarations' closure)
    HasUnit = 4,  // (one of those declarations is its)
    Already = 8,  // (a declaration of it is in the module's own)
    Aliased = 16, // (an instance left out whose alias this module defines)
    Program = 32  // (an instance piece's: its program piece defines it)
  };
  std::vector<uint8_t> marks(numbers.count(), 0);
  // The definitions emitted in it, each asked once whether its program piece takes it (an instance piece's), whether folding
  // left it out (Shared::folded: its definition is left out, and declared where a text names it) and whether it is placed in
  // another module.
  const std::vector<Shared::Definition>& emitted = sh.definitions[k];
  enum : uint8_t
  {
    ProgramOwned = 1,
    LeftOut = 2,
    PlacedAway = 4
  };
  std::vector<uint8_t> state(emitted.size(), 0);
  for (size_t i = 0; i < emitted.size(); ++i)
  {
    const Shared::Definition& d = emitted[i];
    if (instancePiece && sh.programOwned(d.owner))
      state[i] |= ProgramOwned;
    if (!sh.folded.empty() && sh.folded.count(d.name))
      state[i] |= LeftOut;
    if (!sh.placedAway[k].empty() && sh.placedAway[k][i])
      state[i] |= PlacedAway;
  }
  NameViewKeySet programNames, programPrivate; // (an instance piece's: what its program piece defines)
  if (instancePiece)
  {
    for (size_t i = 0; i < emitted.size(); ++i)
      if (state[i] & ProgramOwned)
      {
        programNames.insert(emitted[i].name);
        if (uint32_t n = numbers.numberOf(sh, emitted[i].name); n != none)
          marks[n] |= Program;
      }
    for (const Shared::OwnedEntry& o : sh.ownedEntries[k])
      if (sh.programOwned(o.owner))
        forEachLine(o.text, [&](std::string_view line)
        {
          if (!definedBy(line).empty() && localLine(line))
            programPrivate.insert(line.substr(0, line.find(" = ")));
        });
  }
  std::string ctors = ctorsText(k); // module 0 runs the startup functions of every module
  std::string decls; // (the shared declarations as k carries them: declsFor's, or homedDeclsFor's below)
  // The module's own declarations, without the lines placed in another module.
  std::string_view ownDecls = moduleDecls[k].text;
  std::string kept;
  if (!sh.movedOut[k].empty())
  {
    const std::vector<std::string_view>& cut = sh.movedOut[k]; // (sorted by where they are)
    const char* at = ownDecls.data();
    const char* end = ownDecls.data() + ownDecls.size();
    for (std::string_view line : cut)
    {
      kept.append(at, line.data());
      at = std::min(end, line.data() + line.size() + 1);
    }
    kept.append(at, end);
    ownDecls = kept;
  }
  // Its definitions: those emitted in it and not placed in another, then those placed in it; the numbers of the names each
  // uses (Definition::names, found when it was made) taken once here for all that reads them.
  std::vector<const Shared::Definition*> definitions;
  for (size_t i = 0; i < emitted.size(); ++i)
    if (!state[i])
      definitions.push_back(&emitted[i]);
  const size_t emittedHere = definitions.size();
  definitions.insert(definitions.end(), sh.placedHere[k].begin(), sh.placedHere[k].end());
  std::vector<uint32_t> nameNumbers; // (each definition's names' in turn)
  for (const Shared::Definition* d : definitions)
    for (auto [at, length] : d->names)
      nameNumbers.push_back(numbers.numberOf(sh, std::string_view(d->text).substr(at, length)));
  // An instance piece: only the module's own declarations its texts reach (its definitions, the
  // shared definitions and declarations it carries, the startup list), closed over what those name;
  // the program piece has copies of those its own definitions name. Each unit (a line, a thunk's
  // definition) where it was.
  std::string reached;
  if (instancePiece)
  {
    NameViewKeyMap<std::vector<std::string_view>> units;
    forEachLine(ownDecls, [&](std::string_view unit)
    {
      if (std::string_view name = definedBy(unit); !name.empty())
        units[name].push_back(unit);
    });
    // (the units of a name that has a number, by its number)
    FlatMap<uint32_t, const std::vector<std::string_view>*> unitsOf;
    std::string sigiled;
    for (const auto& [name, list] : units)
    {
      sigiled = "@";
      sigiled += name;
      if (uint32_t n = numbers.numberOf(sh, sigiled); n != none)
      {
        marks[n] |= HasUnit;
        unitsOf.emplace(n, &list);
      }
    }
    std::vector<std::pair<std::string_view, uint32_t>> work; // (names with the sigil, each with its number, or unknown)
    constexpr uint32_t unknown = none - 1;
    auto uses = [&](std::string_view text)
    {
      irNamesIn(text, [&](size_t at, size_t length) { work.push_back({text.substr(at, length), unknown}); });
    };
    for (size_t i = 0, j = 0; i < emittedHere; ++i)
      for (auto [at, length] : definitions[i]->names)
        work.push_back({std::string_view(definitions[i]->text).substr(at, length), nameNumbers[j++]});
    for (const HeadNames::Use& use : numbers.sharedUses)
      work.push_back({use.name, use.number});
    uses(ctors);
    if (!sh.homeNames.empty())
      for (std::string_view name : sh.homeNames[k])
        work.push_back({name, unknown});
    for (const auto& [name, n] : numbers.namedByShared)
      work.push_back({name, n});
    NameViewKeySet seen; // (the names without a number, without the sigil)
    std::unordered_set<const char*> keep; // the units reached, by where they start
    while (!work.empty())
    {
      auto [name, n] = work.back();
      work.pop_back();
      if (n == unknown)
        n = numbers.numberOf(sh, name);
      const std::vector<std::string_view>* list = nullptr;
      if (n != none)
      {
        if (marks[n] & Reached)
          continue;
        marks[n] |= Reached;
        if (!(marks[n] & HasUnit))
          continue;
        list = unitsOf.find(n)->second;
      }
      else
      {
        if (!seen.insert(name.substr(1)).second)
          continue;
        auto it = units.find(name.substr(1));
        if (it == units.end())
          continue;
        list = &it->second;
      }
      for (std::string_view unit : *list)
        if (keep.insert(unit.data()).second)
          uses(unit);
    }
    reached.reserve(ownDecls.size());
    forEachLine(ownDecls, [&](std::string_view unit)
    {
      if (keep.count(unit.data()))
      {
        reached.append(unit);
        reached += '\n';
      }
    });
    ownDecls = reached;
  }
  // The declarations the module carries (shared, or its own).
  auto already = [&](std::string_view name)
  {
    if (uint32_t n = numbers.numberOf(sh, name); n != none)
      marks[n] |= Already;
  };
  forEachDeclared(ownDecls, already);
  forEachDeclared(sh.placedDecls[k], already);
  std::string declares;
  auto declare = [&](uint32_t n)
  {
    const std::string* line = numbers.declareLineOf(sh, n);
    if (trace)
      trace->declarations.push_back({std::string(numbers.nameOf(sh, n)), line ? takenTextHash(*line) : 0});
    if (line)
    {
      declares += *line;
      declares += '\n';
    }
  };
  std::vector<char> named(sh.homeGlobals ? sh.homedGlobals.size() : 0, 0); // (the homed globals the texts name: homedDeclsFor)
  std::vector<char> declared(sh.homeGlobals ? sh.declUnitNames.size() : 0, 0); // (and of the names the shared declarations declare)
  NameViewKeySet reported; // (the names without a number that errors reported)
  // The names the module's texts use, in the order they appear (its declarations, its
  // definitions as sorted, the shared definitions, the startup list): each function's names were
  // found when it was emitted; the other texts are scanned here. A name's number, or unknown.
  auto consider = [&](std::string_view name, uint32_t n, uint32_t homed)
  {
    HeadNames::Facts facts;
    if (n != none)
    {
      if (marks[n] & Seen)
        return;
      marks[n] |= Seen;
      facts = numbers.of(sh, n);
      if ((facts.module != k || (marks[n] & Program) || (facts.flags & HeadNames::Folded)) && !(facts.flags & HeadNames::SharedDeclared) &&
          !(marks[n] & (Already | Aliased)))
        declare(n); // not when a declaration is in the module's text already
      homed = facts.homed;
    }
    else if (homed == HeadNames::unknown)
      homed = numbers.homedOf(sh, name);
    if (homed != none && homed < named.size())
      named[homed] = 1;
    else if (!declared.empty() && (n == none || (facts.flags & HeadNames::SharedDeclared)))
      if (auto it = sh.declUnitNames.find(name); it != sh.declUnitNames.end())
        declared[it->second] = 1;
    if (errors && !programPrivate.empty() && programPrivate.count(name) && (n != none || reported.insert(name).second))
      *errors += "codegen: module " + std::to_string(k) + "'s instance piece names " + std::string(name) + ", private to its program piece (step 4's pieces)\n";
  };
  // The texts besides the definitions, with a check that none takes the address of an instance left out: folding leaves out
  // none whose address a text takes (foldInstances reads them all), since C++ gives each function an address of its own.
  auto foldedAddress = [&](std::string_view name)
  {
    *errors += "codegen: module " + std::to_string(k) + " takes the address of " + std::string(name) + ", which folding left out\n";
  };
  auto scan = [&](std::string_view text)
  {
    irNamesIn(text, [&](size_t at, size_t length)
    {
      std::string_view name = text.substr(at, length);
      uint32_t n = numbers.numberOf(sh, name);
      consider(name, n, HeadNames::unknown);
      if (errors && !sh.folded.empty() && (at + length >= text.size() || text[at + length] != '(') &&
          (n != none && !numbers.facts.empty() ? (numbers.facts[n].flags & HeadNames::Folded) != 0 : sh.folded.count(name) != 0))
        foldedAddress(name);
    });
  };
  std::string aliases; // (each instance left out whose code one of these definitions is, an alias of it)
  if (!sh.foldedInto.empty())
    for (const Shared::Definition* d : definitions)
      if (auto it = sh.foldedInto.find(d->name); it != sh.foldedInto.end())
        for (const std::string& name : it->second)
        {
          if (uint32_t n = numbers.numberOf(sh, name); n != none)
            marks[n] |= Aliased;
          append(aliases, name, " = alias i8, ptr ", d->name, "\n");
        }
  scan(ownDecls);
  scan(sh.placedDecls[k]);
  for (size_t i = 0, j = 0; i < definitions.size(); ++i)
    for (auto [at, length] : definitions[i]->names)
      consider(std::string_view(definitions[i]->text).substr(at, length), nameNumbers[j++], HeadNames::unknown);
  // A release build: the shared units the module's texts reach, the others left out (Shared::reachShared).
  bool reaching = sh.reachShared && !instancePiece;
  std::vector<char> reachedUnits;
  std::string reachedShared;
  if (reaching)
  {
    std::vector<std::string_view> names(sh.reachRoots);
    auto add = [&](std::string_view text) { irNamesIn(text, [&](size_t at, size_t length) { names.push_back(text.substr(at + 1, length - 1)); }); };
    add(ownDecls);
    add(sh.placedDecls[k]);
    add(ctors);
    for (const Shared::Definition* d : definitions)
      for (auto [at, length] : d->names)
        names.push_back(std::string_view(d->text).substr(at + 1, length - 1));
    reachedUnits = reachedSharedUnits(std::move(names));
    reachedShared = withReachedUnits(shared.text, reachedUnits);
  }
  std::string_view sharedText = reaching ? std::string_view(reachedShared) : std::string_view(shared.text);
  if (reaching)
    scan(sharedText);
  else
    for (const HeadNames::Use& use : numbers.sharedUses) // (shared.text's names, as scan finds them: the same in every module)
    {
      consider(use.name, use.number, use.homed);
      if (errors && use.foldedAddress)
        foldedAddress(use.name);
    }
  scan(ctors);
  // The functions the shared declarations the module carries name: it declares those it does not define.
  auto declareReferences = [&](const std::vector<uint32_t>& functions)
  {
    for (uint32_t n : functions)
      if (!(marks[n] & (Already | Seen)))
        if (const HeadNames::Facts facts = numbers.of(sh, n); facts.module != k || (marks[n] & Program))
        {
          marks[n] |= Seen;
          if (facts.homed != none && facts.homed < named.size())
            named[facts.homed] = 1;
          declare(n);
        }
  };
  declareReferences(numbers.sharedReferences);
  if (k < numbers.homeReferences.size())
    declareReferences(numbers.homeReferences[k]);
  decls = sh.homeGlobals ? homedDeclsFor(k, instancePiece ? &programNames : nullptr, named, std::move(declared))
          : reaching      ? reachedDeclsFor(k, nullptr, reachedUnits)
                          : declsFor(k, false, instancePiece ? &programNames : nullptr);
  // The type definitions the module names, and those they name in turn (every module had all of
  // the game's 24 k), in the shared declarations' order.
  std::vector<char> used(sh.typeLines.size(), 0);
  std::vector<uint32_t> work;
  auto mark = [&](uint32_t t)
  {
    if (!used[t])
    {
      used[t] = 1;
      work.push_back(t);
    }
  };
  auto markName = [&](std::string_view name)
  {
    if (auto it = sh.typeIndex.find(name); it != sh.typeIndex.end())
      mark(it->second);
  };
  typeNamesIn(ownDecls, markName);
  typeNamesIn(sh.placedDecls[k], markName);
  for (const Shared::Definition* d : definitions)
    for (auto [at, length] : d->types)
      markName(std::string_view(d->text).substr(at, length));
  typeNamesIn(sharedText, markName);
  typeNamesIn(ctors, markName);
  typeNamesIn(decls, markName);
  typeNamesIn(declares, markName);
  while (!work.empty())
  {
    uint32_t t = work.back();
    work.pop_back();
    for (uint32_t u : sh.typeLines[t].uses)
      mark(u);
  }
  std::string types;
  for (size_t t = 0; t < sh.typeLines.size(); ++t)
    if (used[t])
    {
      types.append(sh.typeLines[t].line);
      types += '\n';
      if (trace)
        trace->types.push_back({uint32_t(t), takenTypeLineHash(sh, t)});
    }
  size_t size = prefix.size() + types.size() + decls.size() + ownDecls.size() + sh.placedDecls[k].size() + ctors.size() + 1 +
                sharedText.size() + declares.size() + 1 + aliases.size();
  for (const Shared::Definition* d : definitions)
    size += d->text.size();
  std::string out;
  out.reserve(size + debugMetadataRoom(sh, size));
  out += prefix;
  out += types;
  out += decls;
  out += ownDecls;
  out += sh.placedDecls[k];
  out += ctors;
  out += '\n';
  out += sharedText;
  out += declares;
  out += '\n';
  std::vector<KeptText> texts;
  texts.reserve(definitions.size());
  for (const Shared::Definition* d : definitions)
    if (sh.debugInfo && !sh.foldedInto.empty() && sh.foldedInto.count(d->name))
      texts.push_back(KeptText(foldedDebugText(d->text, d->name, !sh.target.windows()))); // (an instance kept, whose code its aliases share: named as none of them)
    else
      texts.push_back(d->text);
  return modulePiecesOf(sh, std::move(out), std::move(texts), std::move(aliases),
                        sh.fullDebugInfo && (!sh.splitPieces || instancePiece) && k < sh.debugHomes.size() ? &sh.debugHomes[k] : nullptr, trace);
}

auto codegen::Emitter::stderrStream() -> std::string
{
  if (sh.target.windows())
  {
    if (declaredNames.claim("@__acrt_iob_func"))
      decls += "declare ptr @__acrt_iob_func(i32)\n";
    return "  %err = call ptr @__acrt_iob_func(i32 2)\n";
  }
  // (quoted, as a C variable the program declares is named: one declaration for both)
  std::string stream = sh.target.os == Target::Os::FreeBSD || sh.target.mac() ? "@\"__stderrp\"" : "@\"stderr\""; // (FreeBSD's and macOS's)
  if (declaredNames.claim(stream))
    append(decls, stream, " = external global ptr\n");
  return "  %err = load ptr, ptr " + stream + "\n";
}

auto codegen::Emitter::staticExits(const char* function, const std::string& addr, const Ty* t, Node* at) -> bool
{
  // The variable registered last, so that it is destroyed first, then its temporaries, built before it.
  std::vector<Object> objects = std::move(staticTemporaries);
  staticTemporaries.clear();
  if (needsDestruction(t, at))
    objects.push_back({addr, t});
  bool registered = false;
  for (const Object& o : objects)
    if (std::string dtor = destructorThunk(o.ty, at); dtor != "null")
    {
      registered = true;
      std::string endL;
      if (!o.builtFlag.empty())
      {
        std::string ran = newTemp(), builtL = newLabel("temp.built");
        endL = newLabel("temp.end");
        append(fn, "  ", ran, " = load i1, ptr ", o.builtFlag, "\n");
        append(fn, "  br i1 ", ran, ", label %", builtL, ", label %", endL, "\n");
        blockTerminated = true;
        startBlock(builtL);
      }
      append(fn, "  call void ", function, "(ptr ", dtor, ", ptr ", o.addr, ")", bundle(), "\n");
      if (!endL.empty())
      {
        emitBranch(endL);
        startBlock(endL);
      }
    }
  return registered;
}

auto codegen::Emitter::registerThreadExits(const std::string& addr, const Ty* t, Node* at) -> void
{
  usesThreadExit = staticExits("@kpp_thread_atexit", addr, t, at) || usesThreadExit;
}

auto codegen::Emitter::registerProgramExits(const std::string& addr, const Ty* t, Node* at) -> void
{
  usesProgramExit = staticExits("@kpp_atexit", addr, t, at) || usesProgramExit;
}

auto codegen::Emitter::finishProgramExitRuntime() -> void
{
  if (!usesProgramExit || !declaredNames.claim("@kpp_atexit"))
    return;
  emittingShared = true;
  if (!sh.target.windows())
  {
    if (declaredNames.claim("@__cxa_atexit"))
      decls += "declare i32 @__cxa_atexit(ptr, ptr, ptr)\n";
    if (declaredNames.claim("@__dso_handle"))
      decls += "@__dso_handle = external hidden global i8\n";
    append(shared, sharedComdat("@kpp_atexit"), std::string(kppAtExitHeader), "\nentry:\n  %r = call i32 @__cxa_atexit(ptr %dtor, ptr %object, ptr @__dso_handle)\n  ret void\n}\n");
    emittingShared = false;
    return;
  }
  ensureMalloc();
  if (declaredNames.claim("@atexit"))
    decls += "declare i32 @atexit(ptr)\n";
  // (kpp_exit_one's own, as markEH declares a function's: until 2026-12-29 only that did, and a program without the standard library, none
  // of whose functions catches or cleans up, did not compile: "use of undefined value '@__C_specific_handler'")
  if (declaredNames.claim(personality()))
    append(decls, "declare i32 ", personality(), "(...)\n");
  append(shared, sharedComdat("@kpp.exit.list"), "@kpp.exit.list = linkonce_odr global ptr null, comdat\n");
  append(shared, sharedComdat("@kpp_exit_one"),
            "define linkonce_odr void @kpp_exit_one() comdat personality ptr ", personality(), " {\nentry:\n  br label %pop\n"
            "pop:\n  %node = load atomic ptr, ptr @kpp.exit.list acquire, align 8\n  %none = icmp eq ptr %node, null\n  br i1 %none, label %end, label %take\n"
            "take:\n  %rest = load ptr, ptr %node\n  %pair = cmpxchg ptr @kpp.exit.list, ptr %node, ptr %rest acq_rel acquire, align 8\n"
            "  %won = extractvalue { ptr, i1 } %pair, 1\n  br i1 %won, label %run, label %pop\n"
            "run:\n  %dp = getelementptr inbounds i8, ptr %node, i64 8\n  %dtor = load ptr, ptr %dp\n"
            "  %op = getelementptr inbounds i8, ptr %node, i64 16\n  %object = load ptr, ptr %op\n"
            "  call void @free(ptr %node)\n  invoke void %dtor(ptr %object) to label %end unwind label %dispatch\n"
            "end:\n  ret void\n"
            // (a destructor that throws ends the program, as out of a noexcept function; the C library has no frame that would)
            // (through kpp's C++ back end, the Itanium model's pad of a noexcept function: the empty filter),
            (sh.target.seh() ? std::string("dispatch:\n  %cs = catchswitch within none [label %handler] unwind to caller\n"
                                             "handler:\n  %pad = catchpad within %cs [ptr @kpp.eh.filter.noexcept]\n  unreachable\n}\n")
                               : std::string("dispatch:\n  %lp = landingpad { ptr, i32 } filter [0 x ptr] zeroinitializer\n  unreachable\n}\n")));
  usesNoexceptFilter = usesNoexceptFilter || sh.target.seh();
  append(shared, sharedComdat("@kpp_atexit"), std::string(kppAtExitHeader),
            "\nentry:\n  %node = call ptr @malloc(i64 24)\n  %dp = getelementptr inbounds i8, ptr %node, i64 8\n  store ptr %dtor, ptr %dp\n"
            "  %op = getelementptr inbounds i8, ptr %node, i64 16\n  store ptr %object, ptr %op\n  br label %push\n"
            "push:\n  %head = load atomic ptr, ptr @kpp.exit.list acquire, align 8\n  store ptr %head, ptr %node\n"
            "  %pair = cmpxchg ptr @kpp.exit.list, ptr %head, ptr %node acq_rel acquire, align 8\n"
            "  %won = extractvalue { ptr, i1 } %pair, 1\n  br i1 %won, label %done, label %push\n"
            "done:\n  %r = call i32 @atexit(ptr @kpp_exit_one)\n  ret void\n}\n");
  emittingShared = false;
}

auto codegen::Emitter::finishThreadExitRuntime() -> void
{
  if (!usesThreadExit || !declaredNames.claim("@kpp_thread_atexit"))
    return;
  emittingShared = true;
  if (sh.target.mac())
  {
    // macOS's: libSystem's _tlv_atexit, which runs a thread's destructors as its thread_locals go.
    if (declaredNames.claim("@_tlv_atexit"))
      decls += "declare void @_tlv_atexit(ptr, ptr)\n";
    append(shared, sharedComdat("@kpp_thread_atexit"), std::string(kppThreadAtExitHeader), "\nentry:\n  call void @_tlv_atexit(ptr %dtor, ptr %object)\n  ret void\n}\n");
    emittingShared = false;
    return;
  }
  if (!sh.target.windows())
  {
    // The C library's: glibc's __cxa_thread_atexit_impl, FreeBSD's __cxa_thread_atexit, given the
    // program's __dso_handle.
    std::string impl = sh.target.os == Target::Os::FreeBSD ? "@__cxa_thread_atexit" : "@__cxa_thread_atexit_impl";
    if (declaredNames.claim(impl))
      append(decls, "declare i32 ", impl, "(ptr, ptr, ptr)\n");
    if (declaredNames.claim("@__dso_handle"))
      decls += "@__dso_handle = external hidden global i8\n"; // (crtbegin's: glibc finds the program's link map by it; null crashed a static program)
    append(shared, sharedComdat("@kpp_thread_atexit"), std::string(kppThreadAtExitHeader), "\nentry:\n  %r = call i32 ", impl,
              "(ptr %dtor, ptr %object, ptr @__dso_handle)\n  ret void\n}\n");
    emittingShared = false;
    return;
  }
  // Windows: this thread's list of what to destroy (a node: next, dtor, object), and one fiber-local
  // slot whose callback runs the list when a thread that set the slot ends.
  ensureMalloc();
  if (declaredNames.claim("@llvm.threadlocal.address.p0"))
    decls += "declare ptr @llvm.threadlocal.address.p0(ptr)\n"; // (kpp.thread.exits: this thread's)
  if (sh.target.msvc())
  {
    // The Visual C++ runtime's list of a thread's destructors, which exit() runs first of all, as
    // C++ needs ([basic.start.term] 2), and a thread's end too. A fiber-local slot's callback ran
    // on the main thread only after the statics were gone.
    if (declaredNames.claim("@__tlregdtor"))
      decls += "declare i32 @__tlregdtor(ptr)\n";
    append(shared, sharedComdat("@kpp.thread.exits"), "@kpp.thread.exits = linkonce_odr thread_local global ptr null, comdat\n");
    append(shared, sharedComdat("@kpp_thread_exit"),
              "define linkonce_odr void @kpp_thread_exit() comdat {\nentry:\n  %exits = call ptr @llvm.threadlocal.address.p0(ptr @kpp.thread.exits)\n  br label %next\n"
              "next:\n  %node = load ptr, ptr %exits\n  %done = icmp eq ptr %node, null\n  br i1 %done, label %end, label %run\n"
              "run:\n  %rest = load ptr, ptr %node\n  store ptr %rest, ptr %exits\n"
              "  %dp = getelementptr inbounds i8, ptr %node, i64 8\n  %dtor = load ptr, ptr %dp\n"
              "  %op = getelementptr inbounds i8, ptr %node, i64 16\n  %object = load ptr, ptr %op\n"
              "  call void @free(ptr %node)\n  call void %dtor(ptr %object)\n  br label %next\n"
              "end:\n  ret void\n}\n");
    append(shared, sharedComdat("@kpp_thread_atexit"), std::string(kppThreadAtExitHeader),
              "\nentry:\n  %exits = call ptr @llvm.threadlocal.address.p0(ptr @kpp.thread.exits)\n  %head = load ptr, ptr %exits\n  %first = icmp eq ptr %head, null\n  br i1 %first, label %register, label %push\n"
              "register:\n  %r = call i32 @__tlregdtor(ptr @kpp_thread_exit)\n  br label %push\n"
              "push:\n  %node = call ptr @malloc(i64 24)\n  store ptr %head, ptr %node\n"
              "  %dp = getelementptr inbounds i8, ptr %node, i64 8\n  store ptr %dtor, ptr %dp\n"
              "  %op = getelementptr inbounds i8, ptr %node, i64 16\n  store ptr %object, ptr %op\n"
              "  store ptr %node, ptr %exits\n  ret void\n}\n");
    emittingShared = false;
    return;
  }
  if (declaredNames.claim("@FlsAlloc"))
    decls += "declare dllimport i32 @FlsAlloc(ptr)\n";
  if (declaredNames.claim("@FlsFree"))
    decls += "declare dllimport i32 @FlsFree(i32)\n";
  if (declaredNames.claim("@FlsSetValue"))
    decls += "declare dllimport i32 @FlsSetValue(i32, ptr)\n";
  append(shared, sharedComdat("@kpp.thread.slot"), "@kpp.thread.slot = linkonce_odr global i32 -1, comdat\n");
  append(shared, sharedComdat("@kpp.thread.exits"), "@kpp.thread.exits = linkonce_odr thread_local global ptr null, comdat\n");
  append(shared, sharedComdat("@kpp_thread_exit"),
            "define linkonce_odr void @kpp_thread_exit(ptr %unused) comdat {\nentry:\n  %exits = call ptr @llvm.threadlocal.address.p0(ptr @kpp.thread.exits)\n  br label %next\n"
            "next:\n  %node = load ptr, ptr %exits\n  %done = icmp eq ptr %node, null\n  br i1 %done, label %end, label %run\n"
            "run:\n  %rest = load ptr, ptr %node\n  store ptr %rest, ptr %exits\n"
            "  %dp = getelementptr inbounds i8, ptr %node, i64 8\n  %dtor = load ptr, ptr %dp\n"
            "  %op = getelementptr inbounds i8, ptr %node, i64 16\n  %object = load ptr, ptr %op\n"
            "  call void @free(ptr %node)\n  call void %dtor(ptr %object)\n  br label %next\n"
            "end:\n  ret void\n}\n");
  append(shared, sharedComdat("@kpp_thread_atexit"), std::string(kppThreadAtExitHeader),
            "\nentry:\n  %slot = load atomic i32, ptr @kpp.thread.slot acquire, align 4\n  %none = icmp eq i32 %slot, -1\n"
            "  br i1 %none, label %alloc, label %push\n"
            "alloc:\n  %new = call i32 @FlsAlloc(ptr @kpp_thread_exit)\n"
            "  %pair = cmpxchg ptr @kpp.thread.slot, i32 -1, i32 %new acq_rel acquire, align 4\n"
            "  %won = extractvalue { i32, i1 } %pair, 1\n  %other = extractvalue { i32, i1 } %pair, 0\n"
            "  br i1 %won, label %push, label %lost\n"
            "lost:\n  %freed = call i32 @FlsFree(i32 %new)\n  br label %push\n"
            "push:\n  %index = phi i32 [ %slot, %entry ], [ %new, %alloc ], [ %other, %lost ]\n"
            "  %node = call ptr @malloc(i64 24)\n  %head = load ptr, ptr @kpp.thread.exits\n  store ptr %head, ptr %node\n"
            "  %dp = getelementptr inbounds i8, ptr %node, i64 8\n  store ptr %dtor, ptr %dp\n"
            "  %op = getelementptr inbounds i8, ptr %node, i64 16\n  store ptr %object, ptr %op\n"
            "  store ptr %node, ptr @kpp.thread.exits\n"
            "  %set = call i32 @FlsSetValue(i32 %index, ptr inttoptr (i64 1 to ptr))\n  ret void\n}\n");
  emittingShared = false;
}

auto codegen::Emitter::finishAssertRuntime() -> void
{
  if (!usesAssert || !declaredNames.claim("@kpp_assert_failed"))
    return;
  emittingShared = true;
  std::string format = cStringConstant("%s:%u:%u: assertion failed: %s\n");
  if (declaredNames.claim("@fprintf"))
    decls += "declare i32 @fprintf(ptr, ptr, ...)\n";
  std::string err = stderrStream();
  if (declaredNames.claim("@abort"))
    decls += "declare void @abort()\n";
  // (Windows: the report in a windowed program's error dialog too, without its line's end)
  std::string dialog = sh.target.windows() ? failureDialogText(cStringConstant("%s:%u:%u: assertion failed: %s"),
                                                               "ptr %file, i32 %line, i32 %column, ptr %expression") + failureDialog()
                                           : "";
  append(shared, "$kpp_assert_failed = comdat any\n", std::string(kppAssertFailedHeader), "\nentry:\n", failureDialogBuffer(),
          err,
          "  %0 = call i32 (ptr, ptr, ...) @fprintf(ptr %err, ptr ", format, ", ptr %file, i32 %line, i32 %column, ptr %expression)\n", dialog,
          "  call void @abort()\n  unreachable\n}\n");
  emittingShared = false;
}

auto codegen::Emitter::failureDialogBuffer() const -> std::string
{
  return sh.target.windows() ? "  %dialog = alloca [" + std::to_string(failureDialogSize) + " x i8]\n" : "";
}

auto codegen::Emitter::failureDialogText(const std::string& format, const std::string& arguments, bool measured) -> std::string
{
  if (!sh.target.windows())
    return "";
  if (declaredNames.claim("@snprintf"))
    decls += "declare i32 @snprintf(ptr, i64, ptr, ...)\n";
  std::string size = std::to_string(failureDialogSize), last = std::to_string(failureDialogSize - 1);
  std::string text = "  %written = call i32 (ptr, i64, ptr, ...) @snprintf(ptr %dialog, i64 " + size + ", ptr " + format +
                     (arguments.empty() ? "" : ", " + arguments) + ")\n";
  if (measured) // (snprintf's count is what the whole text would take; negative on an encoding error)
    append(text, "  %writtenNone = icmp slt i32 %written, 0\n  %writtenSome = select i1 %writtenNone, i32 0, i32 %written\n"
            "  %writtenLong = icmp sgt i32 %writtenSome, ", last, "\n  %writtenKept = select i1 %writtenLong, i32 ", last, ", i32 %writtenSome\n"
            "  %used = zext i32 %writtenKept to i64\n");
  return text;
}

auto codegen::Emitter::failureDialog() -> std::string
{
  if (!sh.target.windows())
    return "";
  if (declaredNames.claim("@kpp_failure_dialog"))
  {
    bool wasShared = emittingShared;
    emittingShared = true;
    std::string user32 = cStringConstant("user32.dll"), messageBox = cStringConstant("MessageBoxW");
    emittingShared = wasShared;
    for (std::string declaration : {"declare dllimport ptr @GetModuleHandleW(ptr)", "declare dllimport ptr @GetStdHandle(i32)",
                                    "declare dllimport i32 @GetFileType(ptr)", "declare dllimport i32 @MultiByteToWideChar(i32, i32, ptr, i32, ptr, i32)",
                                    "declare dllimport i32 @GetModuleFileNameW(ptr, ptr, i32)", "declare dllimport ptr @LoadLibraryExA(ptr, ptr, i32)",
                                    "declare dllimport ptr @GetProcAddress(ptr, ptr)"})
    {
      size_t at = declaration.find('@');
      if (declaredNames.claim(declaration.substr(at, declaration.find('(') - at)))
        append(decls, declaration, "\n");
    }
    std::string size = std::to_string(failureDialogSize);
    append(shared, sharedComdat("@kpp_failure_dialog"), std::string(kppFailureDialogHeader), "\nentry:\n"
              "  %wide = alloca [", size, " x i16]\n  %path = alloca [1024 x i16]\n"
              // A windowed program: its own PE header's subsystem (e_lfanew at 0x3C, the optional header's
              // Subsystem 0x5C after the signature) is 2, IMAGE_SUBSYSTEM_WINDOWS_GUI.
              "  %image = call ptr @GetModuleHandleW(ptr null)\n  %headerAt = getelementptr inbounds i8, ptr %image, i64 60\n"
              "  %header = load i32, ptr %headerAt\n  %headerOffset = sext i32 %header to i64\n  %subsystemOffset = add i64 %headerOffset, 92\n"
              "  %subsystemAt = getelementptr inbounds i8, ptr %image, i64 %subsystemOffset\n  %subsystem = load i16, ptr %subsystemAt\n"
              "  %windowed = icmp eq i16 %subsystem, 2\n  br i1 %windowed, label %errors, label %done\n"
              // Its standard error (STD_ERROR_HANDLE, -12): none, or a console or the NUL device, which nobody reads
              // after the program; a file or a pipe (FILE_TYPE_DISK 1, FILE_TYPE_PIPE 3) is its maker's to read.
              "errors:\n  %handle = call ptr @GetStdHandle(i32 -12)\n  %null = icmp eq ptr %handle, null\n"
              "  %invalid = icmp eq ptr %handle, inttoptr (i64 -1 to ptr)\n  %nowhere = or i1 %null, %invalid\n"
              "  br i1 %nowhere, label %show, label %kind\n"
              "kind:\n  %type = call i32 @GetFileType(ptr %handle)\n  %disk = icmp eq i32 %type, 1\n  %pipe = icmp eq i32 %type, 3\n"
              "  %kept = or i1 %disk, %pipe\n  br i1 %kept, label %done, label %show\n"
              // The text as UTF-16 (CP_UTF8, 65001; its NUL too), and the caption the program's file name, after
              // the last backslash of its path.
              "show:\n  %converted = call i32 @MultiByteToWideChar(i32 65001, i32 0, ptr %text, i32 -1, ptr %wide, i32 ", size, ")\n"
              "  %unconverted = icmp eq i32 %converted, 0\n  br i1 %unconverted, label %done, label %named\n"
              "named:\n  store i16 0, ptr %path\n  %length = call i32 @GetModuleFileNameW(ptr null, ptr %path, i32 1024)\n  br label %scan\n"
              "scan:\n  %i = phi i32 [ 0, %named ], [ %next, %step ]\n  %start = phi i32 [ 0, %named ], [ %nextStart, %step ]\n"
              "  %more = icmp ult i32 %i, %length\n  br i1 %more, label %step, label %scanned\n"
              "step:\n  %charAt = getelementptr inbounds i16, ptr %path, i32 %i\n  %char = load i16, ptr %charAt\n  %next = add i32 %i, 1\n"
              "  %slash = icmp eq i16 %char, 92\n  %nextStart = select i1 %slash, i32 %next, i32 %start\n  br label %scan\n"
              "scanned:\n  %caption = getelementptr inbounds i16, ptr %path, i32 %start\n"
              // user32 from the system's folder (LOAD_LIBRARY_SEARCH_SYSTEM32, 0x800), loaded only now.
              "  %user32 = call ptr @LoadLibraryExA(ptr ", user32, ", ptr null, i32 2048)\n  %noUser32 = icmp eq ptr %user32, null\n"
              "  br i1 %noUser32, label %done, label %find\n"
              "find:\n  %messageBox = call ptr @GetProcAddress(ptr %user32, ptr ", messageBox, ")\n"
              "  %noMessageBox = icmp eq ptr %messageBox, null\n  br i1 %noMessageBox, label %done, label %ask\n"
              // MB_OK | MB_ICONERROR (0x10) | MB_TASKMODAL (0x2000: the thread's windows take no input while it is
              // shown) | MB_SETFOREGROUND (0x10000) | MB_TOPMOST (0x40000, over a full-screen game).
              "ask:\n  %pressed = call i32 %messageBox(ptr null, ptr %wide, ptr %caption, i32 335888)\n  br label %done\n"
              "done:\n  ret void\n}\n");
  }
  return "  call void @kpp_failure_dialog(ptr %dialog)\n";
}
