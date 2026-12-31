// struct Emitter's members: debug information (--debug-info): metadata ids, files, types,
// variables, the classes' composites and the line tables; their declarations in DebugInfo.hpp, part
// of the struct's body in Codegen/Emitter.hpp. A translation unit of its own since 2026-11-05
// (codegen.cpp split, stage 2), moved without a change.
#include "Emitter.hpp"
#include "../tests.hpp"
#include <iterator>

using codegen::append; // (functions outside namespace codegen)

auto codegen::Emitter::debugId(uint32_t local) -> std::string
{
  char text[11] = {'!'}; // (`!` and ten digits, for every node and every use of one: with snprintf 0.6% of the game's debug build's CPU)
  for (int i = 10; i > 0; --i, local /= 10)
    text[i] = char('0' + local % 10);
  return std::string(text, sizeof text);
}

auto codegen::Emitter::programPathOf(const ParsedFile* file) -> const std::string&
{
  auto [it, added] = programPaths.try_emplace(file);
  if (added)
    it->second = programPath(file->path);
  return it->second;
}

auto codegen::Emitter::debugFileOf(const ParsedFile* file) -> const std::string&
{
  std::string& text = debugFiles[file];
  if (text.empty())
  {
    std::error_code ec;
    // (a source the driver generates, `<tests>.kpp`: the copy it wrote, CodegenOptions::generatedSources)
    std::string path = isGeneratedSource(file->path) && !sh.generatedSources.empty() ? generatedSourceFile(sh.generatedSources, file->path)
                                                                                                    : std::filesystem::absolute(file->path, ec).string();
    if (ec)
      path = file->path;
    std::string escaped;
    for (char c : path)
      if (c == '\\' || c == '"' || (unsigned char)c < 0x20)
      {
        char hex[4];
        snprintf(hex, sizeof hex, "\\%02X", (unsigned char)c);
        escaped += hex;
      }
      else
        escaped += c;
    text = "!DIFile(filename: \"" + escaped + "\", directory: \"\")";
  }
  return text;
}

auto codegen::Emitter::metadataString(std::string_view s) -> std::string
{
  std::string out = "\"";
  for (char c : s)
    if (c == '\\' || c == '"' || (unsigned char)c < 0x20)
    {
      char hex[4];
      snprintf(hex, sizeof hex, "\\%02X", (unsigned char)c);
      out += hex;
    }
    else
      out += c;
  return out + "\"";
}

auto codegen::Emitter::debugTypePlaceholder(uint64_t key) -> std::string
{
  char text[24];
  snprintf(text, sizeof text, "!T%016llx", (unsigned long long)key);
  return text;
}

auto codegen::Emitter::debugTypeIdentifier(const std::string& spelling) -> std::string
{
  uint64_t key = 14695981039346656037ull; // (debugType's key)
  for (unsigned char c : spelling)
    key = (key ^ c) * 1099511628211ull;
  char text[24];
  snprintf(text, sizeof text, "\"%016llx\"", (unsigned long long)key);
  return text;
}

auto codegen::Emitter::debugAskedThisGeneration() -> void
{
  if (debugAskedGeneration == sh.debugGeneration)
    return;
  debugAskedGeneration = sh.debugGeneration;
  debugTypesAsked.clear();
  debugObjectPointersAsked.clear();
  debugFilesAsked.clear();
}

auto codegen::Emitter::forgetDebugAsks() -> void
{
  debugTypesAsked = {};
  debugObjectPointersAsked = {};
  debugFilesAsked = {};
  debugAskedGeneration = UINT32_MAX;
}

auto codegen::Emitter::debugType(const Ty* t) -> const std::string&
{
  debugAskedThisGeneration();
  if (auto asked = debugTypesAsked.find(t); asked != debugTypesAsked.end())
    return *asked->second;
  if (const std::string* known = sh.debugTypesAsked.find(t, sh.debugGeneration))
    return *(debugTypesAsked[t] = known);
  auto answer = [&](std::string placeholder) -> const std::string&
  { return *(debugTypesAsked[t] = sh.debugTypesAsked.keep(t, sh.debugGeneration, std::move(placeholder))); };
  std::string spelling = irString(t);
  uint64_t key = 14695981039346656037ull;
  for (unsigned char c : spelling)
    key = (key ^ c) * 1099511628211ull;
  bool isClass = (t->kind == TyKind::Class || t->kind == TyKind::Lambda) && !t->isConst && !t->isVolatile;
  Shared::DebugTypeShard& shard = sh.debugTypeShard(key);
  bool made = false; // (made, or being made: a type that names itself goes through a pointer)
  {
    std::lock_guard lock(shard.mutex);
    auto [it, isNew] = shard.types.try_emplace(key);
    made = !isNew && it->second.generation == sh.debugGeneration;
    it->second.generation = sh.debugGeneration;
    if (isClass && !made)
      shard.classesNamed.push_back(key);
  }
  if (made)
    return answer(debugTypePlaceholder(key));
  std::string text = debugTypeText(t, spelling);
  const Ty* element = t;
  while (element->kind == TyKind::Array)
    element = element->inner;
  {
    std::lock_guard lock(shard.mutex);
    Shared::DebugTypeText& entry = shard.types[key];
    entry.text = std::move(text);
    if (t->kind == TyKind::Array && element->kind == TyKind::Class)
      shard.arrays[key] = t;
    if (const Ty* before = std::exchange(entry.type, isClass ? t : nullptr); before && before != entry.type)
      sh.debugClassRetyped = true;
  }
  return answer(debugTypePlaceholder(key));
}

auto codegen::Emitter::debugSharedNode(const std::string& spelling, const std::function<std::string()>& make) -> std::string
{
  uint64_t key = 14695981039346656037ull;
  for (unsigned char c : spelling)
    key = (key ^ c) * 1099511628211ull;
  std::string placeholder = debugTypePlaceholder(key);
  Shared::DebugTypeShard& shard = sh.debugTypeShard(key);
  {
    std::lock_guard lock(shard.mutex);
    auto [it, isNew] = shard.types.try_emplace(key);
    if (!isNew && it->second.generation == sh.debugGeneration)
      return placeholder; // (made, or being made)
    it->second.generation = sh.debugGeneration;
  }
  std::string text = make();
  std::lock_guard lock(shard.mutex);
  Shared::DebugTypeText& made = shard.types[key];
  made.text = std::move(text);
  made.type = nullptr;
  return placeholder;
}

auto codegen::Emitter::debugFileNode(const ParsedFile* file) -> const std::string&
{
  if (!sh.fullDebugInfo)
    return debugFileOf(file); // (a build of line tables alone appends no shared nodes)
  debugAskedThisGeneration();
  if (auto asked = debugFilesAsked.find(file); asked != debugFilesAsked.end())
    return *asked->second;
  if (const std::string* known = sh.debugFilesAsked.find(file, sh.debugGeneration))
    return *(debugFilesAsked[file] = known);
  const std::string& node = debugFileOf(file);
  return *(debugFilesAsked[file] = sh.debugFilesAsked.keep(file, sh.debugGeneration,
                                                          debugSharedNode("file " + node, [&] { return debugId(0) + " = " + node + "\n"; })));
}

auto codegen::Emitter::debugObjectPointer(const Ty* cls) -> const std::string&
{
  debugAskedThisGeneration();
  if (auto asked = debugObjectPointersAsked.find(cls); asked != debugObjectPointersAsked.end())
    return *asked->second;
  if (const std::string* known = sh.debugObjectPointersAsked.find(cls, sh.debugGeneration))
    return *(debugObjectPointersAsked[cls] = known);
  const std::string& pointee = debugType(cls);
  std::string placeholder = debugSharedNode("object pointer " + irString(cls), [&]
  { return debugId(0) + " = !DIDerivedType(tag: DW_TAG_pointer_type, baseType: " + pointee + ", size: 64, flags: DIFlagArtificial | DIFlagObjectPointer)\n"; });
  return *(debugObjectPointersAsked[cls] = sh.debugObjectPointersAsked.keep(cls, sh.debugGeneration, std::move(placeholder)));
}

auto codegen::Emitter::debuggerTypeName(std::string name) -> std::string
{
  for (size_t i = name.find(">>"); i != std::string::npos; i = name.find(">>", i))
    name.insert(i + 1, " ");
  return name;
}

auto codegen::Emitter::debuggerClassName(const Ty* t) const -> std::string
{
  DebuggerSpelling::Scope spelling(&debuggerNames);
  if (t && t->kind == TyKind::Class && !t->isConst && !t->isVolatile && !t->args.empty())
    if (std::string shown = types.toString(t, &symbols); !shown.empty() && shown.back() == '^')
      return debuggerTypeName(types.toString(t->args[0], &symbols, true)) + "^";
  std::string name = types.toString(t, &symbols, true);
  // A class declared in a class template carries the enclosing template's arguments (then its
  // own), which kpp's name writes after the innermost class, `Outer::Inner<A, B>`: here each
  // class's arguments follow it, `Outer<A>::Inner<B>`, as C++ and MSVC's PDBs name it (the game's
  // natvis rule `IntrusiveListImplementation<*,*,*,*>::List`).
  if (t && t->kind == TyKind::Class && t->decl && t->decl->kind == NodeKind::ClassDecl && !t->args.empty() && !(t->decl->flags & DF_Specialization))
  {
    std::vector<ClassDecl*> chain; // the classes, outermost first
    for (Decl* d = t->decl; d && d->kind == NodeKind::ClassDecl; d = d->parent)
      chain.insert(chain.begin(), static_cast<ClassDecl*>(d));
    size_t total = 0;
    bool outerTemplate = false;
    for (size_t i = 0; i < chain.size(); ++i)
    {
      total += chain[i]->templateParams.size();
      outerTemplate = outerTemplate || (i + 1 < chain.size() && !chain[i]->templateParams.empty());
    }
    size_t open = name.find('<');
    if (outerTemplate && total == t->args.size() && open != std::string::npos && name.back() == '>')
    {
      // The components of `ns::Outer::Inner`, the last chain.size() of them the classes'.
      std::string base = name.substr(0, open);
      std::vector<std::string> parts;
      for (size_t at = 0;;)
      {
        size_t next = base.find("::", at);
        parts.push_back(base.substr(at, next == std::string::npos ? std::string::npos : next - at));
        if (next == std::string::npos)
          break;
        at = next + 2;
      }
      if (parts.size() >= chain.size())
      {
        std::string out;
        size_t first = parts.size() - chain.size(), arg = 0;
        for (size_t i = 0; i < parts.size(); ++i)
        {
          append(out, (i ? "::" : ""), parts[i]);
          if (i < first || chain[i - first]->templateParams.empty())
            continue;
          out += "<";
          for (size_t k = 0; k < chain[i - first]->templateParams.size(); ++k, ++arg)
            append(out, (k ? ", " : ""), types.toString(t->args[arg], &symbols, true));
          out += ">";
        }
        name = out;
      }
    }
  }
  return debuggerTypeName(name);
}

// A specialisation's arguments as its primary template's, from those it writes under own (its parameters' arguments),
// in brackets; empty when one is not known. The resolver's work for them outside the debugger's spelling.
static std::string specialisationArgumentsUnder(codegen::Emitter& e, ClassDecl* spec, const TemplateArgs& own)
{
  Decl* primary = nullptr;
  {
    DebuggerSpelling::Scope off(nullptr);
    primary = e.global.primaryTemplateOf(spec);
  }
  if (!primary || spec->name.empty())
    return std::string();
  const NamePart& last = spec->name.last();
  size_t count = primary->templateParams.size();
  auto* lastParam = count ? static_cast<TemplateParamDecl*>(primary->templateParams[count - 1]) : nullptr;
  TemplateArgs earlier; // (the arguments before, which a constant parameter's type may name)
  std::string list;
  for (size_t i = 0; i < last.templateArgs.size(); ++i)
  {
    Decl* param = i < count ? primary->templateParams[i] : lastParam && lastParam->isPack ? lastParam : nullptr;
    const Ty* arg = nullptr;
    {
      DebuggerSpelling::Scope off(nullptr);
      arg = param ? e.global.templateArgumentIn(last.templateArgs[i], param, spec, own, &earlier) : nullptr;
    }
    if (!arg || !arg->isKnown())
      return std::string();
    if (std::string one = e.types.toString(arg, &e.symbols, true); !one.empty()) // (an empty pack: nothing)
      append(list, (list.empty() ? "" : ", "), one);
    if (i < count && !static_cast<TemplateParamDecl*>(param)->isPack)
      earlier.pairs.push_back({param, arg});
  }
  return "<" + list + ">";
}

auto codegen::Emitter::DebuggerNames::specialisationArguments(const Ty* t) const -> std::string
{
  if (auto it = this->shown.find(t); it != this->shown.end())
    return it->second;
  this->shown[t]; // (asked again while it is made: its mark)
  std::string result;
  if (t->decl && t->decl->kind == NodeKind::ClassDecl)
  {
    auto* spec = static_cast<ClassDecl*>(t->decl);
    if (spec->templateParams.size() == t->args.size())
    {
      TemplateArgs own; // (the specialisation's own parameters, as the instance has them)
      for (size_t i = 0; i < t->args.size(); ++i)
        own.pairs.push_back({spec->templateParams[i], t->args[i]});
      result = specialisationArgumentsUnder(this->e, spec, own);
    }
  }
  return this->shown[t] = result;
}

auto codegen::Emitter::DebuggerNames::specialisationWritten(const Decl* d) const -> std::string
{
  if (auto it = this->written.find(d); it != this->written.end())
    return it->second;
  this->written[d];
  std::string result;
  if (d->kind == NodeKind::ClassDecl && d->templateParams.empty()) // (a full specialisation's arguments name no parameter)
    result = specialisationArgumentsUnder(this->e, const_cast<ClassDecl*>(static_cast<const ClassDecl*>(d)), TemplateArgs{});
  return this->written[d] = result;
}

auto codegen::Emitter::debuggerFunctionName(FunctionDecl* f, const TemplateArgs& args, const Ty* classTy) -> std::string
{
  Restore spelling(this->debuggerNamesNow);
  this->debuggerNamesNow = true;
  return this->computeFunctionName(f, args, classTy);
}

// A member function's `&` or `&&` in its DISubroutineType, which CodeView keeps on the `this` pointer's
// record (the other qualifiers are the class `this` points to).
static std::string debugRefQualifier(bool lvalue, bool rvalue)
{
  return lvalue ? "flags: DIFlagLValueReference, " : rvalue ? "flags: DIFlagRValueReference, " : "";
}

auto codegen::Emitter::debugTypeText(const Ty* t, const std::string& spelling) -> std::string
{
  auto basic = [](const char* name, uint64_t bits, const char* encoding)
  { return std::string("!DIBasicType(name: \"") + name + "\", size: " + std::to_string(bits) + ", encoding: " + encoding + ")"; };
  auto one = [](const std::string& node) { return debugId(0) + " = " + node + "\n"; };
  // (`T* const`'s qualifier is the pointer's: its unqualified type is the pointer.)
  if (const Ty* bare = types.unqualified(t); bare != t)
    return one(std::string("!DIDerivedType(tag: ") + (t->isConst ? "DW_TAG_const_type" : "DW_TAG_volatile_type") +
               ", baseType: " + debugType(t->isConst && t->isVolatile ? types.qualified(bare, false, true) : bare) + ")");
  switch (t->kind)
  {
    case TyKind::Bool: return one(basic("bool", 8, "DW_ATE_boolean"));
    case TyKind::Char:
      if (t->isWchar()) // (as clang names and encodes it: the debuggers' wchar_t)
        return one(basic("wchar_t", t->bits, t->isUnsigned ? "DW_ATE_unsigned" : "DW_ATE_signed"));
      if (t->bits == 8)
        return one(t->isUnsigned ? basic("char8_t", 8, "DW_ATE_UTF") : basic("char", 8, "DW_ATE_signed_char"));
      return one(basic(t->bits == 16 ? "char16_t" : "char32_t", t->bits, "DW_ATE_UTF"));
    case TyKind::Float: return one(basic(t->bits == 32 ? "float" : "double", t->bits, "DW_ATE_float"));
    case TyKind::Nullptr: return one("!DIBasicType(tag: DW_TAG_unspecified_type, name: \"decltype(nullptr)\")");
    case TyKind::Int:
    {
      if (t->isLong())
        return one(basic(t->isUnsigned ? "unsigned long" : "long", t->bits, t->isUnsigned ? "DW_ATE_unsigned" : "DW_ATE_signed"));
      static const char* const names[2][4] = {{"signed char", "short", "int", "long long"}, {"unsigned char", "unsigned short", "unsigned int", "unsigned long long"}};
      int size = t->bits == 8 ? 0 : t->bits == 16 ? 1 : t->bits == 32 ? 2 : 3;
      const char* encoding = t->isUnsigned ? (size == 0 ? "DW_ATE_unsigned_char" : "DW_ATE_unsigned") : (size == 0 ? "DW_ATE_signed_char" : "DW_ATE_signed");
      return debugId(0) + " = !DIDerivedType(tag: DW_TAG_typedef, name: " + metadataString(spelling) + ", baseType: " + debugId(1) + ")\n" + debugId(1) + " = " +
             basic(names[t->isUnsigned][size], t->bits, encoding) + "\n";
    }
    case TyKind::Pointer:
      return one("!DIDerivedType(tag: DW_TAG_pointer_type, baseType: " + (types.unqualified(t->inner)->kind == TyKind::Void ? std::string("null") : debugType(t->inner)) +
                 ", size: 64)");
    case TyKind::LRef:
    case TyKind::RRef:
      return one(std::string("!DIDerivedType(tag: ") + (t->kind == TyKind::LRef ? "DW_TAG_reference_type" : "DW_TAG_rvalue_reference_type") +
                 ", baseType: " + debugType(t->inner) + ", size: 64)");
    case TyKind::Array:
      if (t->count)
        return one("!DICompositeType(tag: DW_TAG_array_type, baseType: " + debugType(t->inner) + ", size: " + std::to_string(sizeOf(t) * 8) +
                   ", elements: " + debugId(1) + ")") +
               debugId(1) + " = !{ " + debugId(2) + "}\n" + debugId(2) + " = !DISubrange(count: " + std::to_string(t->count) + ")\n";
      break;
    case TyKind::Enum:
      if (t->decl && t->decl->kind == NodeKind::EnumDecl)
      {
        auto* e = static_cast<EnumDecl*>(t->decl);
        Restore<bool> sharedRestore(enumeratorsShared);
        enumeratorsShared = true;
        // An instance's that only pointers name is described too, and is not checked for that (design.md 8.4). Whoever uses it is told of an
        // enumerator that has no value in it, which is left out here with those after it, and of an underlying type that forms none (an
        // int here).
        const Ty* instance = enumInstance(t);
        const Restore describing(TypeTable::described(), std::exchange(TypeTable::described(), instance));
        const Ty* underlying = instance ? global.underlyingOf(instance) : enumUnderlying(t);
        if (!underlying || !underlying->isKnown() || types.isDependent(underlying))
          underlying = types.intType(32);
        std::string elements, enumerators;
        uint32_t next = 2;
        for (Decl* d : e->enumerators)
        {
          if (d->kind != NodeKind::EnumeratorDecl)
            continue;
          auto* en = static_cast<EnumeratorDecl*>(d);
          const std::optional<int64_t> known = instance ? instanceEnumerator(en, instance) : enumeratorValue(en, t);
          if (!known)
            break;
          append(elements, (elements.empty() ? "" : ", "), debugId(next));
          // An unsigned enumeration's value as its type holds it (`Top = ~0ull`, `None = -1`: LLVM
          // rejects an unsigned enumerator with a negative value).
          const int64_t value = *known;
          std::string valueText = std::to_string(value);
          // CodeView's (LLVM 19's lowerTypeEnum) writes every enumerator unsigned, at the width LLVM's parser reads its value
          // with: `value: -1` is one bit, and -1 would be written as 1. On Windows a negative enumerator of a signed enumeration
          // is written as its bits at the enumeration's width, unsigned (-1 of an i32 one: 4294967295), the record clang-cl
          // writes; DWARF takes an enumerator's sign from the enumeration's type, so other targets keep the signed value.
          bool asUnsigned = underlying && (underlying->isUnsigned || (value < 0 && sh.target.windows()));
          if (asUnsigned)
          {
            uint64_t bits = uint64_t(value);
            if (underlying->bits && underlying->bits < 64)
              bits &= (uint64_t(1) << underlying->bits) - 1;
            valueText = std::to_string(bits);
          }
          append(enumerators, debugId(next++), " = !DIEnumerator(name: ", metadataString(sym(en->name)), ", value: ", valueText,
                         (asUnsigned ? ", isUnsigned: true" : ""), ")\n");
        }
        std::string shown; // (its name in the debugger's spelling: an enumeration in a specialisation's instance)
        {
          DebuggerSpelling::Scope scope(&debuggerNames);
          shown = types.toString(t, &symbols, true);
        }
        return one("!DICompositeType(tag: DW_TAG_enumeration_type, name: " + metadataString(debuggerTypeName(shown)) +
                   ", baseType: " + debugType(underlying) + ", size: " + std::to_string(sizeOf(underlying) * 8) +
                   (e->isClass ? ", flags: DIFlagEnumClass" : "") + ", elements: " + debugId(1) + ", identifier: " + debugTypeIdentifier(spelling) + ")") +
               debugId(1) + " = !{ " + elements + "}\n" + enumerators; // (`!{ `: renumberDebugIds takes an id after a blank)
      }
      break;
    case TyKind::Class:
    case TyKind::Lambda:
    {
      // Its declaration, with the definition's tag (debugComposite): the definition is its home's
      // alone (homeDebugClasses), every other module's reference resolved by the identifier.
      auto* cd = t->decl && t->decl->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(t->decl) : nullptr;
      const char* tag = cd && cd->keyword == Kw::union_ ? "DW_TAG_union_type" : cd && cd->keyword == Kw::class_ ? "DW_TAG_class_type" : "DW_TAG_structure_type";
      return one(std::string("!DICompositeType(tag: ") + tag + ", name: " + metadataString(readableGeneratedName(debuggerClassName(t))) + ", flags: DIFlagFwdDecl, identifier: " +
                 debugTypeIdentifier(spelling) + ")");
    }
    case TyKind::Function:
    {
      // Its result and parameters, as clang's: null for a void result and for C's `...`. (noexcept
      // has no place in CodeView or in this node: clang's two types are one too.)
      std::string list = t->inner && t->inner->isKnown() && t->inner->kind != TyKind::Void && !types.isDependent(t->inner) ? debugType(t->inner) : std::string("null");
      for (const Ty* a : t->args)
        append(list, ", ", (a && a->isKnown() && !types.isDependent(a) ? debugType(a) : std::string("null")));
      if (t->variadic)
        list += ", null";
      return debugId(0) + " = !DISubroutineType(types: " + debugId(1) + ")\n" + debugId(1) + " = !{ " + list + " }\n";
    }
    case TyKind::MemberPointer:
      // A pointer to a member function: its class and representation (MSVC's single or multiple
      // inheritance model, memberFunctionPointerAdjusts), which give a debugger its size.
      if (t->inner && t->inner->kind == TyKind::Function && !t->args.empty() && isClass(t->args[0]) && !types.isDependent(t->args[0]))
      {
        bool adjusts = memberFunctionPointerAdjusts(t, nullptr);
        // Its function type as a member function's (clang's): the result, `this` (artificial), the
        // parameters, which CodeView writes as the class's LF_MFUNCTION. Its qualifiers are `this`'s.
        const Ty* ft = t->inner;
        uint8_t qualifiers = ft->memberQualifiers();
        std::string list = ft->inner && ft->inner->isKnown() && ft->inner->kind != TyKind::Void ? debugType(ft->inner) : std::string("null");
        append(list, ", ", debugId(3));
        for (const Ty* a : ft->args)
          append(list, ", ", (a && a->isKnown() ? debugType(a) : std::string("null")));
        if (ft->variadic)
          list += ", null";
        std::string cls = debugType(t->args[0]);
        std::string self = debugType(types.qualified(t->args[0], qualifiers & TypeTable::MemberConst, qualifiers & TypeTable::MemberVolatile));
        return debugId(0) + " = !DIDerivedType(tag: DW_TAG_ptr_to_member_type, baseType: " + debugId(1) + ", size: " + (adjusts ? "128" : "64") +
               ", flags: " + (adjusts ? "DIFlagMultipleInheritance" : "DIFlagSingleInheritance") + ", extraData: " + cls + ")\n" + debugId(1) +
               " = !DISubroutineType(" + debugRefQualifier(qualifiers & TypeTable::MemberLValue, qualifiers & TypeTable::MemberRValue) + "types: " + debugId(2) + ")\n" +
               debugId(2) + " = !{ " + list + " }\n" + debugId(3) +
               " = !DIDerivedType(tag: DW_TAG_pointer_type, baseType: " + self + ", size: 64, flags: DIFlagArtificial | DIFlagObjectPointer)\n";
      }
      // A pointer to a data member: the member's type, its class, and its size (4 bytes in MSVC's ABI,
      // MSVC's single inheritance model), as clang describes one (until 2026-11-06 an unsigned
      // integer of 8 bytes).
      if (t->inner && t->inner->kind != TyKind::Function && t->inner->isKnown() && !types.isDependent(t->inner) && !t->args.empty() &&
          isClass(t->args[0]) && !types.isDependent(t->args[0]))
        return one("!DIDerivedType(tag: DW_TAG_ptr_to_member_type, baseType: " + debugType(t->inner) + ", size: " + std::to_string(sizeOf(t, nullptr) * 8) +
                   (sh.target.msvc() ? ", flags: DIFlagSingleInheritance" : "") + ", extraData: " + debugType(t->args[0]) + ")");
      break;
    default:
      break;
  }
  // What a debugger has no type for (a pointer to a member): an unsigned integer of its size.
  return one(basic("unsigned long long", 64, "DW_ATE_unsigned"));
}

auto codegen::Emitter::debugVariable(std::string name, Node* at, const std::string& address, const Ty* t, uint32_t arg, bool artificial, bool defined,
                                     bool indirect) -> void
{
  if (!sh.fullDebugInfo || !debugFile || debugFile != currentFile || !inlining.empty() || !t || !t->isKnown() || types.isDependent(t))
    return;
  debugVariables.push_back({address, std::move(name), debugType(t), at ? lineOf(at, currentFile) : 0, arg ? 0 : debugBlock, arg, artificial, defined, indirect});
}

auto codegen::Emitter::debugGlobal(const std::string& name, VariableDecl* def, const Ty* t) -> std::string
{
  if (!sh.fullDebugInfo || !def || !def->file || !t || !t->isKnown() || types.isDependent(t))
    return std::string();
  std::string bare = name.rfind("@\"", 0) == 0 ? name.substr(2, name.size() - 3) : name.substr(1);
  uint64_t key = debugGlobalKey(name);
  char placeholder[24];
  snprintf(placeholder, sizeof placeholder, "!G%016llx", (unsigned long long)key);
  std::string text = debugId(0) + " = !DIGlobalVariableExpression(var: " + debugId(1) + ", expr: !DIExpression())\n" + debugId(1) +
                     " = distinct !DIGlobalVariable(name: " + metadataString(debuggerTypeName(bare)) + ", scope: !0, file: " + debugFileNode(def->file) +
                     ", line: " + std::to_string(lineOf(def, def->file)) + ", type: " + debugType(t) + ", isLocal: false, isDefinition: true)\n";
  auto lock = sharedLock();
  std::string& kept = sh.debugGlobals[key];
  if (!kept.empty() && kept != text)
    sh.debugGlobalsRemade.push_back({name, kept});
  kept = std::move(text);
  return std::string(", !dbg ") + placeholder;
}

auto codegen::Emitter::debugName(Decl* d) -> std::string
{
  if (d && d->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(d)->name.empty())
    return sym(static_cast<VariableDecl*>(d)->name.last().symbol);
  if (d && d->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(d)->name != UINT32_MAX)
    return sym(static_cast<ParamDecl*>(d)->name);
  return std::string();
}

auto codegen::Emitter::laidOutClass(const Ty* ct) -> const StructInfo*
{
  // A layout this emitter used, or one published as final (structFor), without the lock: homeDebugClasses asks for every class
  // on every emitter at once, and they waited for the lock about half of their time (the game's debug build).
  StructInfo* known = nullptr;
  if (auto mine = layoutCache.find(ct); mine != layoutCache.end())
    known = mine->second;
  else
    sh.finalLayouts.find(ct, known);
  if (known)
    return known->complete && !known->failed ? known : nullptr;
  std::lock_guard lock(sh.structsMutex); // (the published layouts)
  const StructInfo* info = nullptr;
  if (auto it = sh.structsByType.find(ct); it != sh.structsByType.end())
    info = it->second;
  else if (auto s = sh.structs.find(ct); s != sh.structs.end())
    info = &s->second;
  return info && info->complete && !info->failed ? info : nullptr;
}

auto codegen::Emitter::staticConstant(VariableDecl* v, const Ty* t, const TemplateArgs& args, std::vector<const Decl*>& read) -> std::string
{
  // (`static constexpr int X = 8;`, and `static const int X = 8;`, which C++ makes a constant expression too)
  if (!((v->flags & DF_Constexpr) || (t->isConst && v->init)) || !(t->kind == TyKind::Int || t->kind == TyKind::Char || t->kind == TyKind::Enum))
    return {};
  VariableDecl* def = variableDefinition(v);
  Expr* init = def ? global.instanceInitializer(def, args) : nullptr; // (no use of it: not checked in the instance)
  if (!init)
    return {};
  // No layouts, and no function run: a value that needs neither is the same in every build of the
  // class (an incremental build's too, which re-emits a class only when its own text changes, or a
  // constant its value read: Shared::debugConstantReaders).
  bool ran = false;
  std::vector<const Decl*> constants;
  ConstHooks hooks;
  hooks.ran = [&](const FunctionDecl*) { ran = true; };
  hooks.read = [&](const Decl* c) { constants.push_back(c); };
  std::optional<ConstValue> value = global.evaluate(init, def->file, def, args, hooks);
  GlobalScope::clearConstantReason();
  uint64_t bits = sizeOf(t, nullptr) * 8;
  if (ran || !value || value->kind != ConstValue::Kind::Int || bits == 0 || bits > 64)
    return {};
  read.insert(read.end(), constants.begin(), constants.end());
  int64_t n = value->i;
  if (bits < 64)
    n = int64_t(uint64_t(n) << (64 - bits)) >> (64 - bits); // as the width's signed value, which LLVM reads
  return ", extraData: i" + std::to_string(bits) + " " + std::to_string(n);
}

// The key of a member function's declaration: its class's IR spelling and its place among the class's members.
static uint64_t debugMethodKey(const std::string& classSpelling, size_t index)
{
  uint64_t key = 14695981039346656037ull;
  for (unsigned char ch : "method " + classSpelling + "#" + std::to_string(index))
    key = (key ^ ch) * 1099511628211ull;
  return key;
}

auto codegen::Emitter::debugMethod(const Ty* cls, ClassDecl* c, FunctionDecl* m, size_t index, const TemplateArgs& args, bool definition) -> std::string
{
  // (A class whose layout or vtable fails here is no member function the debugger gets: not the
  // build's error, which only debug information asked for.)
  const ErrorsSoFar before = errorsSoFar();
  try
  {
    return debugMethodText(cls, c, m, index, args, definition);
  }
  catch (Unsupported&)
  {
    takeErrorsBack(before);
    return {};
  }
}

auto codegen::Emitter::debugMethodText(const Ty* cls, ClassDecl* c, FunctionDecl* m, size_t index, const TemplateArgs& args, bool definition) -> std::string
{
  if (!cls || !c || !m->templateParams.empty() || (m->flags & (DF_Constructor | DF_Destructor | DF_Friend)) || m->builtin || m->name.parts.size() != 1 ||
      m->name.last().special || m->name.last().symbol == UINT32_MAX)
    return {};
  const Ty* ft = global.typeOfDeclIn(m, args);
  if (!ft || ft->kind != TyKind::Function || !ft->isKnown() || types.isDependent(ft))
    return {};
  bool isStatic = (m->flags & DF_Static) != 0;
  bool isVirtual = !isStatic && (m->flags & (DF_Virtual | DF_Override)) != 0;
  int slot = isVirtual ? slotOf(cls, m, m) : -1;
  isVirtual = isVirtual && (slot >= 0 || saysVirtual(m)); // (`override(condition)` alone: where it overrides)
  if (isVirtual && slot < 0)
    return {}; // (a virtual function without a slot in the primary vtable: no call the debugger could make right)
  // As clang describes one: the class that introduced the function (the deepest base whose primary
  // vtable has its key, first in declaration order), its slot there, and that base's offset in cls
  // (thisAdjustment): the debugger calls through that subobject's vtable pointer, which reaches the
  // object's override (kpp's secondary vtables mirror the base's). Introduced here when no base has it.
  const Ty* introducer = cls;
  uint64_t adjustment = 0;
  if (isVirtual)
  {
    std::string key = methodKey(m);
    // (a base's slot of another result is not this function's: a covariant override with a slot of its own)
    const Ty* result = structFor(cls, nullptr).vtables[0].slots[slot].result;
    std::function<const Ty*(const Ty*, int)> deepest = [&](const Ty* t, int depth) -> const Ty*
    {
      if (depth > 32)
        return nullptr;
      ClassDecl* tc = t->decl ? classDef(t->decl, nullptr) : nullptr;
      if (!tc)
        return nullptr;
      for (const Ty* b : basesOf(tc, global.classArgsOf(canonicalClass(t, nullptr)), nullptr))
        if (int inBase = b && isClass(b) && structFor(b, nullptr).polymorphic ? slotKeyed(structFor(b, nullptr), key) : -1;
            inBase >= 0 && structFor(b, nullptr).vtables[0].slots[inBase].result == result)
        {
          const Ty* below = deepest(b, depth + 1);
          return below ? below : b;
        }
      return nullptr;
    };
    if (const Ty* base = deepest(cls, 0))
      if (std::optional<uint64_t> offset = baseOffsetIn(cls, base, nullptr))
      {
        introducer = base;
        adjustment = *offset;
        slot = slotKeyed(structFor(base, nullptr), key);
      }
    // An override of a function a base at an offset introduced is not listed: Visual Studio calls
    // such a one (thisAdjustment) wrongly, clang's too (a garbage result); without it the debugger
    // takes the base's, which it calls right through that base's vtable pointer.
    if (slot < 0 || adjustment)
      return {};
  }
  uint64_t key = debugMethodKey(irString(cls), index);
  std::string placeholder = debugTypePlaceholder(key);
  Shared::DebugTypeShard& shard = sh.debugTypeShard(key);
  {
    std::lock_guard lock(shard.mutex);
    auto [it, isNew] = shard.types.try_emplace(key);
    if (definition)
      it->second.hasCode = true; // (its class lists it: debugMethodWithCode)
    if (!isNew && it->second.generation == sh.debugGeneration)
      return placeholder;
    it->second.generation = sh.debugGeneration;
  }
  std::string classType, list;
  try
  {
    classType = debugType(cls);
    list = ft->inner && ft->inner->isKnown() && ft->inner->kind != TyKind::Void ? debugType(ft->inner) : std::string("null");
    if (!isStatic)
      append(list, ", ", debugObjectPointer(types.qualified(cls, m->flags & DF_Const, m->flags & DF_Volatile)));
    for (const Ty* a : ft->args)
      append(list, ", ", (a && a->isKnown() && !types.isDependent(a) ? debugType(a) : std::string("null")));
  }
  catch (Unsupported&)
  {
    std::lock_guard lock(shard.mutex);
    shard.types[key].generation = UINT32_MAX; // (not made: debugMethod leaves the function out)
    shard.types[key].hasCode = false;
    throw;
  }
  std::string access = m->access == Access::Public ? " | DIFlagPublic" : m->access == Access::Protected ? " | DIFlagProtected" :
                       m->access == Access::Private ? " | DIFlagPrivate" : "";
  std::string text = debugId(0) + " = !DISubprogram(name: " + metadataString(sym(m->name.last().symbol)) + ", scope: " + classType +
                     ", type: " + debugId(1) + ", flags: DIFlagPrototyped" + access + (isStatic ? " | DIFlagStaticMember" : "") +
                     (isVirtual && introducer == cls ? " | DIFlagIntroducedVirtual" : "") + ", spFlags: " + (isVirtual ? "DISPFlagVirtual" : "0") +
                     (isVirtual ? ", virtualIndex: " + std::to_string(slot) + (adjustment ? ", thisAdjustment: " + std::to_string(adjustment) : std::string()) +
                                      ", containingType: " + classType : std::string()) + ")\n" +
                     debugId(1) + " = !DISubroutineType(" +
                     debugRefQualifier(m->refQualifier == FunctionDecl::RefQualifier::LValue, m->refQualifier == FunctionDecl::RefQualifier::RValue) +
                     "types: " + debugId(2) + ")\n" + debugId(2) + " = !{ " + list + " }\n";
  std::lock_guard lock(shard.mutex);
  Shared::DebugTypeText& made = shard.types[key];
  const bool changed = sh.debugGeneration > 0 && !made.text.empty() && made.text != text;
  const std::vector<uint64_t> before = changed ? made.text.typeKeys() : std::vector<uint64_t>();
  made.text = std::move(text);
  made.type = nullptr;
  // (Its class's definition and its own code name it by its key, so neither tells that its access or its type is another now. Until
  // 2026-12-25 the objects of a debug build for Windows kept the declaration they had: spec
  // kpp/server_member_functions_are_described_to_the_debugger_as_declared_now.)
  if (changed)
  {
    shard.methodsChanged.push_back(key);
    std::set_difference(before.begin(), before.end(), made.text.typeKeys().begin(), made.text.typeKeys().end(), std::back_inserter(shard.typesUnnamed));
  }
  return placeholder;
}

auto codegen::Emitter::debugMethodWithCode(const std::string& classSpelling, size_t index) -> std::string
{
  uint64_t key = debugMethodKey(classSpelling, index);
  Shared::DebugTypeShard& shard = sh.debugTypeShard(key);
  std::lock_guard lock(shard.mutex);
  auto it = shard.types.find(key);
  return it != shard.types.end() && it->second.hasCode && !it->second.text.empty() ? debugTypePlaceholder(key) : std::string();
}

auto codegen::Emitter::debugComposite(const Ty* ct, const StructInfo& info, uint32_t self, const std::string* spelling, std::string& nodes, uint32_t& next, int depth) -> void
{
  auto* c = static_cast<ClassDecl*>(ct->decl);
  TemplateArgs args = global.classArgsOf(ct);
  // Each field's offset, as memberOffset computes it (an empty base's: no storage).
  std::vector<uint64_t> offsets(info.fieldTypes.size(), 0);
  uint64_t at = 0;
  for (size_t i = 0; i < info.fieldTypes.size() && !info.isUnion; ++i)
  {
    if (i < info.zeroSize.size() && info.zeroSize[i])
    {
      offsets[i] = at;
      continue;
    }
    uint64_t a = info.packed ? 1 : alignOf(info.fieldTypes[i], nullptr);
    at = (at + a - 1) / a * a;
    offsets[i] = at;
    at += sizeOf(info.fieldTypes[i], nullptr);
  }
  std::string elements;
  auto element = [&](uint32_t id) { append(elements, (elements.empty() ? "" : ", "), debugId(id)); };
  // A member's access as written (`public:` in a class, `private:` in a struct); none for the
  // default, which the tag gives (a class's members private, a struct's public).
  auto access = [](Access a) -> std::string
  {
    return a == Access::Public ? "DIFlagPublic" : a == Access::Protected ? "DIFlagProtected" : a == Access::Private ? "DIFlagPrivate" : "";
  };
  auto flagsOf = [](std::initializer_list<std::string> flags)
  {
    std::string text;
    for (const std::string& f : flags)
      if (!f.empty())
        append(text, (text.empty() ? ", flags: " : " | "), f);
    return text;
  };
  auto member = [&](const std::string& name, const std::string& type, uint64_t bits, uint64_t offset, const std::string& flags, const std::string& extra = "")
  {
    uint32_t id = next++;
    append(nodes, debugId(id), " = !DIDerivedType(tag: DW_TAG_member", (name.empty() ? std::string() : ", name: " + metadataString(name)),
             ", scope: ", debugId(self), ", baseType: ", type, ", size: ", decimal(bits), ", offset: ", decimal(offset), flags, extra, ")\n");
    element(id);
  };
  if (info.polymorphic && !info.primaryBase && !info.isUnion && !info.fieldTypes.empty())
  {
    // Its own vtable pointer: a pointer to the vtable's shape (CodeView's LF_VTSHAPE, one entry a slot).
    uint64_t slots = info.vtables.empty() ? 1 : std::max<uint64_t>(1, info.vtables[0].slots.size());
    uint32_t shape = next++, pointer = next++;
    append(nodes, debugId(shape), " = !DIDerivedType(tag: DW_TAG_pointer_type, name: \"__vtbl_ptr_type\", baseType: null, size: ", decimal(slots * 64), ")\n");
    append(nodes, debugId(pointer), " = !DIDerivedType(tag: DW_TAG_pointer_type, baseType: ", debugId(shape), ", size: 64)\n");
    member("_vptr$" + (c->name.empty() ? std::string("?") : sym(c->name.last().symbol)), debugId(pointer), 64, 0, flagsOf({"DIFlagArtificial"}));
  }
  // The bases in the order written, their access too where the layout's are the written ones.
  for (size_t b = 0; b < info.bases.size(); ++b)
    if (uint32_t index = info.bases[b].second; index < info.fieldTypes.size())
    {
      uint32_t id = next++;
      append(nodes, debugId(id), " = !DIDerivedType(tag: DW_TAG_inheritance, scope: ", debugId(self), ", baseType: ", debugType(info.fieldTypes[index]),
               ", offset: ", decimal(offsets[index] * 8), flagsOf({info.bases.size() == c->bases.size() ? access(c->bases[b].access) : ""}),
               ", extraData: i32 0)\n");
      element(id);
    }
  for (Decl* m : info.fieldDecls)
  {
    auto found = info.fieldIndex.find(m);
    if (found == info.fieldIndex.end())
      continue;
    uint32_t index = found->second;
    uint64_t offset = info.isUnion || index >= offsets.size() ? 0 : offsets[index];
    if (m->kind == NodeKind::ClassDecl)
    {
      // An anonymous struct or union: its own composite here, with no name, an unnamed member.
      const Ty* inner = types.classType(m, ct->args);
      const StructInfo* innerInfo = depth < 8 ? laidOutClass(inner) : nullptr;
      if (!innerInfo)
        continue;
      uint32_t composite = next++;
      debugComposite(inner, *innerInfo, composite, nullptr, nodes, next, depth + 1);
      member("", debugId(composite), sizeOf(inner, nullptr) * 8, offset * 8, flagsOf({access(m->access)}));
      continue;
    }
    auto* v = static_cast<VariableDecl*>(m);
    std::string name = v->name.empty() ? std::string() : sym(v->name.last().symbol);
    if (info.bitfields.count(m))
    {
      // The first bit field of a storage unit stands for the unit in fieldDecls: each bit field of
      // the unit, in declaration order (until 2026-11-06 only the first: PropertyTree's flags after
      // its type were missing in the debugger).
      for (Decl* d : c->members)
      {
        auto bits = info.bitfields.find(d);
        if (bits == info.bitfields.end() || info.fieldIndex.at(d) != index)
          continue;
        auto* bv = static_cast<VariableDecl*>(d);
        const Ty* declared = global.typeOfDeclIn(d, args);
        if (declared && declared->isKnown() && !types.isDependent(declared))
          member(bv->name.empty() ? std::string() : sym(bv->name.last().symbol), debugType(declared), bits->second.width,
                 offset * 8 + bits->second.shift, flagsOf({"DIFlagBitField", access(d->access)}), ", extraData: i64 " + std::to_string(offset * 8));
      }
      continue;
    }
    const Ty* mt = info.isUnion ? global.typeOfDeclIn(m, args) : info.fieldTypes[index];
    if (!mt || !mt->isKnown() || types.isDependent(mt))
      continue;
    member(name, debugType(mt), sizeOf(mt, nullptr) * 8, offset * 8, flagsOf({access(m->access)}));
  }
  // Its static data members (CodeView's LF_STMEMBER): their storage is a global of the program,
  // named Class::member (debugGlobal), where the debugger reads their values.
  std::vector<const Decl*> constantsRead; // (by their values: Shared::debugConstantReaders)
  // (The layout holds nothing of them. In a compile server what their types and values read joins the record of what the layout read, so
  // that an edit that changes one of them, an instance's `static inline typename T::Count shared;` once T has another Count, lays the
  // class out and defines it again; spec kpp/server_class_instance_s_definition_follows_its_static_members_types.)
  std::optional<GlobalScope::LayoutRecord> record;
  for (Decl* m : c->members)
  {
    if (m->kind != NodeKind::VariableDecl || !(m->flags & DF_Static) || (m->flags & (DF_Typedef | DF_Friend)) || m->builtin)
      continue;
    if (!record && spelling && GlobalScope::recordsDependencies())
      record.emplace(global, canonicalClass(ct, nullptr), true);
    auto* v = static_cast<VariableDecl*>(m);
    const Ty* st = v->name.empty() ? nullptr : global.typeOfDeclIn(m, args);
    if (!st || !st->isKnown() || types.isDependent(st))
      continue;
    uint32_t id = next++;
    append(nodes, debugId(id), " = !DIDerivedType(tag: DW_TAG_member, name: ", metadataString(sym(v->name.last().symbol)), ", scope: ", debugId(self),
             ", baseType: ", debugType(st), flagsOf({"DIFlagStaticMember", access(m->access)}), staticConstant(v, st, args, constantsRead), ")\n");
    element(id);
  }
  record.reset();
  if (!constantsRead.empty())
  {
    std::lock_guard lock(sh.debugConstantReadersMutex);
    for (const Decl* constant : constantsRead)
      sh.debugConstantReaders[constant].insert(ct);
  }
  // Its member functions that a watch can call. One that has code (debugMethodWithCode): the node its
  // definition made for its `declaration:`. A virtual one whatever defines it (debugMethod): the debugger
  // calls it through the object's vtable pointer, a pure one too. A static one as well: its definition is
  // a free function's, which names no declaration. Any other is not listed: a member function of a class
  // template's instance that nobody calls is never emitted, and most of what the game's classes listed
  // was that, each three nodes and a type worked out for nothing, with the classes those types alone
  // named.
  if (spelling && sh.target.windows())
    for (size_t i = 0; i < c->members.size(); ++i)
      if (c->members[i]->kind == NodeKind::FunctionDecl)
      {
        auto* m = static_cast<FunctionDecl*>(c->members[i]);
        bool always = (m->flags & DF_Static) || saysVirtual(m);
        std::string method = always ? std::string() : debugMethodWithCode(*spelling, i);
        // (one with code in a class that an edit changed: its declaration made again, though its code may be what it was)
        if (always || (!method.empty() && sh.classesDescribedAgain.count(c)))
          method = debugMethod(ct, c, m, i, args);
        if (!method.empty())
          append(elements, (elements.empty() ? "" : ", "), method);
      }
  std::string tag = info.isUnion || c->keyword == Kw::union_ ? "DW_TAG_union_type" : c->keyword == Kw::class_ ? "DW_TAG_class_type" : "DW_TAG_structure_type";
  uint32_t list = next++;
  append(nodes, debugId(list), " = !{ ", elements, "}\n");
  nodes += debugId(self) + " = distinct !DICompositeType(tag: " + tag + (spelling ? ", name: " + metadataString(readableGeneratedName(debuggerClassName(ct))) : std::string()) +
           ", size: " + std::to_string(sizeOf(ct, nullptr) * 8) + ", elements: " + debugId(list) +
           (spelling && info.polymorphic && !info.primaryBase ? ", vtableHolder: " + debugId(self) : std::string()) +
           (spelling ? ", identifier: " + debugTypeIdentifier(*spelling) : std::string()) + ")\n";
}

auto codegen::Emitter::homeDebugClasses() -> void
{
  // Level by level: the classes not defined this generation yet, each level's in key order, until a
  // level has none (only a class's definition names new types).
  for (;;)
  {
    // This level's classes, each defined once a generation, on every emitter at once (Shared::
    // onEmitters; on one thread until 2026-11-07, 2.5 s of the game's debug build with every core
    // but one idle): a definition depends on its class alone (its nodes numbered from its own 0,
    // every other type by placeholder), so it is the same whichever emitter makes it and in
    // whatever order, and the types the definitions name are the next level's. The definitions are
    // taken in key order after, as one thread took them, and the first that failed is thrown there.
    // (The classes this generation named since the last level, each shard's classesNamed: those of every
    // entry that a scan of them all took.)
    std::vector<std::pair<uint64_t, Shared::DebugTypeText*>> classes;
    for (Shared::DebugTypeShard& shard : sh.debugTypeShards)
    {
      std::lock_guard lock(shard.mutex);
      for (uint64_t key : shard.classesNamed)
        if (auto it = shard.types.find(key); it != shard.types.end())
          if (Shared::DebugTypeText& entry = it->second;
              entry.type && entry.generation == sh.debugGeneration && entry.definitionGeneration != sh.debugGeneration)
            classes.push_back({key, &entry}); // (an element stays where it is as others are added)
      shard.classesNamed.clear();
    }
    if (classes.empty())
      break;
    std::sort(classes.begin(), classes.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    classes.erase(std::unique(classes.begin(), classes.end(), [](const auto& a, const auto& b) { return a.first == b.first; }), classes.end());
    for (auto& [key, entry] : classes)
      entry->definitionGeneration = sh.debugGeneration;
    struct Made
    {
      DebugText definition; // (its text read here, on the emitter's thread: on this one that was 17 ms of the game's debug build)
      std::exception_ptr failed;
      std::vector<std::string> errors; // (what its emitter recorded as it failed)
    };
    std::vector<Made> made(classes.size());
    std::atomic<size_t> nextClass{0};
    auto define = [&](Emitter& em)
    {
      for (size_t i; (i = nextClass++) < classes.size();)
      {
        size_t errorsBefore = em.errors.size();
        try
        {
          const Ty* type = classes[i].second->type;
          if (const StructInfo* info = em.laidOutClass(type))
          {
            std::string spelling = em.irString(type), definition;
            uint32_t next = 1;
            em.debugComposite(type, *info, 0, &spelling, definition, next); // (the types its members name join Shared::debugTypeShards)
            made[i].definition = std::move(definition);
          }
        }
        catch (...)
        {
          made[i].failed = std::current_exception();
          made[i].errors.assign(em.errors.begin() + errorsBefore, em.errors.end());
          em.errors.resize(errorsBefore);
        }
      }
    };
    if (sh.onEmitters && classes.size() >= 64) // (a few: not worth the threads)
      sh.onEmitters(define);
    else
      define(*this);
    for (size_t i = 0; i < classes.size(); ++i)
    {
      auto& [key, entry] = classes[i];
      if (made[i].failed)
      {
        errors.insert(errors.end(), made[i].errors.begin(), made[i].errors.end());
        std::rethrow_exception(made[i].failed);
      }
      // (A compile server's build, rebuildLLVM's generation, assembles the modules it changed: a
      // class's new definition is its home's change too.)
      if (sh.debugGeneration > 0 && made[i].definition != entry->definition && sh.moduleCount)
      {
        sh.unassembled.resize(sh.moduleCount);
        sh.unassembled[key % sh.moduleCount] = true;
      }
      const std::vector<uint64_t> before = sh.debugGeneration > 0 ? entry->definition.typeKeys() : std::vector<uint64_t>();
      entry->definition = std::move(made[i].definition);
      std::set_difference(before.begin(), before.end(), entry->definition.typeKeys().begin(), entry->definition.typeKeys().end(),
                          std::back_inserter(sh.debugTypesUnnamed));
      sh.defineDebugClass(key, !entry->definition.empty());
    }
  }
  if (sh.debugClasses && sh.debugHomesChanged.empty() && !sh.debugClassRetyped)
    return; // (each has the home and the name it had)
  // Every class defined (this generation or kept from an earlier one), in key order.
  std::vector<std::pair<uint64_t, const Shared::DebugTypeText*>> defined;
  defined.reserve(sh.debugClassesDefined.size());
  for (uint64_t key : sh.debugClassesDefined)
    defined.push_back({key, sh.findDebugType(key)});
  std::sort(defined.begin(), defined.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  sh.debugHomes.assign(std::max(1u, sh.moduleCount), {});
  // (the classes themselves for the natvis alone, which a build for Windows writes: elsewhere their names and the names' sort
  // were 7 ms of the game's debug build)
  auto classes = std::make_shared<std::vector<DebugClass>>();
  for (const auto& [key, entry] : defined)
  {
    sh.debugHomes[key % sh.debugHomes.size()].push_back(key);
    if (entry->type && sh.target.windows())
      classes->push_back({entry->type, {}});
  }
  // Their names in the debugger's spelling, each its type's alone, on the emitters at once (on this thread they were about
  // 20 ms of the game's debug build with every other core idle).
  onEmittersInChunks(classes->size(), [&](Emitter& em, size_t i) { (*classes)[i].name = em.debuggerClassName((*classes)[i].type); });
  std::sort(classes->begin(), classes->end(), [](const DebugClass& a, const DebugClass& b) { return a.name < b.name; });
  sh.debugClasses = classes;
  sh.debugHomesChanged.clear();
  sh.debugClassRetyped = false;
  sh.result.debugClasses = std::move(classes); // (a build from scratch's result; a compile server's rebuild takes them in rebuildLLVM)
}

auto codegen::Emitter::findDebugValueClasses() -> bool
{
  // The complete layouts of the program's classes, the table's buckets gone through on the emitters at once: whether each class
  // has a debugValue, and its name. Those of the build before are the ones still while no declaration was indexed or taken out since
  // and no layout made or dropped. (Until 2026-12-30 every build looked for them, 2 of the 130 ms that an edit of one function's body
  // took in a program of 4,600 files. With KPP_CHECK_BARRIER, the specification's runs, it still does, and compares.)
  const std::pair<uint64_t, uint64_t> now{global.indexVersion() + 1, sh.layoutsChanged};
  const bool same = now == sh.debugValueClassesAt;
  if (same && !sh.checkBarrier)
    return true;
  sh.debugValueClassesAt = now;
  const std::vector<DebugClass> before = same ? sh.debugValueClasses : std::vector<DebugClass>();
  sh.debugValueClasses.clear();
  std::mutex found;
  onEmittersInChunks(sh.structs.bucket_count(), [&](Emitter& em, size_t bucket)
  {
    for (auto it = sh.structs.cbegin(bucket); it != sh.structs.cend(bucket); ++it)
    {
      const Ty* type = it->first;
      if (!type || type->kind != TyKind::Class || !type->decl || type->decl->kind != NodeKind::ClassDecl || !it->second.complete ||
          it->second.failed)
        continue;
      Decl* defined = em.global.definitionOf(type->decl);
      if (!defined || defined->kind != NodeKind::ClassDecl || !defined->file || defined->file->isImported)
        continue;
      bool shown = !static_cast<ClassDecl*>(defined)->flagBits.empty(); // (a set of flags, design.md 27: its rows, natvis.cpp)
      for (size_t k = 0; !shown && k < static_cast<ClassDecl*>(defined)->members.size(); ++k)
      {
        Decl* m = static_cast<ClassDecl*>(defined)->members[k];
        shown = m->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(m)->name.parts.size() == 1 &&
                static_cast<FunctionDecl*>(m)->name.last().symbol != UINT32_MAX &&
                (em.sym(static_cast<FunctionDecl*>(m)->name.last().symbol) == "debugValue" ||
                 em.sym(static_cast<FunctionDecl*>(m)->name.last().symbol) == "debugItems");
      }
      if (!shown)
        continue;
      std::string name = em.debuggerClassName(type);
      std::lock_guard lock(found);
      sh.debugValueClasses.push_back({type, std::move(name)});
    }
  });
  std::sort(sh.debugValueClasses.begin(), sh.debugValueClasses.end(), [](const DebugClass& a, const DebugClass& b) { return a.name < b.name; });
  sh.result.debugValueClasses = sh.debugValueClasses; // (a build from scratch's result; rebuildLLVM takes them for a rebuild)
  return !same || std::equal(before.begin(), before.end(), sh.debugValueClasses.begin(), sh.debugValueClasses.end(),
                             [](const DebugClass& a, const DebugClass& b) { return a.type == b.type && a.name == b.name; });
}

auto codegen::Emitter::onEmittersInChunks(size_t count, const std::function<void(Emitter&, size_t)>& work, size_t chunk) -> void
{
  // Each chunk is taken by the next free emitter; the first chunk's exception (by its place) thrown here, as a loop on one
  // thread threw the first item's.
  const size_t chunks = (count + chunk - 1) / chunk;
  std::vector<std::exception_ptr> failed(chunks);
  std::atomic<size_t> next{0};
  auto run = [&](Emitter& em)
  {
    for (size_t c; (c = next++) < chunks;)
      try
      {
        for (size_t i = c * chunk; i < std::min(count, (c + 1) * chunk); ++i)
          work(em, i);
      }
      catch (...)
      {
        failed[c] = std::current_exception();
      }
  };
  if (sh.onEmitters && chunks > 1)
    sh.onEmitters(run);
  else
    run(*this);
  for (const std::exception_ptr& e : failed)
    if (e)
      std::rethrow_exception(e);
}

auto codegen::Emitter::debugLines(std::string header, size_t declLine) -> const std::string&
{
  size_t name = header.find('@');
  size_t nameEnd = header[name + 1] == '"' ? header.find('"', name + 2) + 1 : header.find('(', name);
  std::string spName = header[name + 1] == '"' ? header.substr(name + 2, nameEnd - name - 3) : header.substr(name + 1, nameEnd - name - 1);
  // (its name in the debugger's spelling, where that is another: FunctionBody::spelledName, made for this function)
  bool respelled = !spelledName.empty() && spelledName.size() > 3 && std::string_view(header).substr(name, nameEnd - name) == currentFunctionName;
  if (respelled)
    spName = spelledName.substr(2, spelledName.size() - 3);
  header.insert(header.rfind("{\nentry:"), "!dbg " + debugId(0) + " ");
  std::string out = takeDefinitionText();
  out.reserve(header.size() + (allocas.size() + fn.size() + ehBlocks.size()) * 5 / 4);
  out += header;
  bool variables = !debugBlocks.empty() || !debugVariables.empty();
  const uint32_t blocksBase = 1, variablesBase = 2 + uint32_t(debugBlocks.size()); // (1 unused: the file's node was there)
  const uint32_t firstLocation = variables ? variablesBase + uint32_t(debugVariables.size()) : 1;
  auto scope = [&](uint32_t block) { return debugId(block ? blocksBase + block : 0); };
  std::vector<std::pair<size_t, uint32_t>> locations; // id - firstLocation -> its line and block
  FlatMap<uint64_t, uint32_t> ids;                    // (by the line and, in the low half, the block)
  locations.reserve(16);
  ids.reserve(16);
  std::pair<size_t, uint32_t> current{declLine, 0};
  auto idFor = [&](std::pair<size_t, uint32_t> location)
  {
    auto [it, isNew] = ids.try_emplace(uint64_t(location.first) << 32 | location.second, firstLocation + uint32_t(ids.size()));
    if (isNew)
      locations.push_back(location);
    return it->second;
  };
  std::string currentRef = ", !dbg " + debugId(idFor(current));
  const size_t refId = currentRef.size() - debugId(0).size();
  // A variable's declaration, located at its own line and in its block: after the allocas, or for
  // one whose address an instruction of the body computes (a capture's field), before the
  // instruction after that one (a record goes before an instruction).
  auto declare = [&](size_t i)
  {
    const DebugVariable& v = debugVariables[i];
    append(out, "    #dbg_declare(ptr ", v.address, ", ", debugId(variablesBase + uint32_t(i)), ", !DIExpression(", v.indirect ? "DW_OP_deref" : "");
    if (v.offset)
      append(out, v.indirect ? ", " : "", "DW_OP_plus_uconst, ", decimal(v.offset));
    append(out, "), ", debugId(idFor({v.line ? v.line : declLine, v.block})), ")\n");
  };
  std::vector<size_t> defined, pending;
  for (size_t i = 0; i < debugVariables.size(); ++i)
    if (debugVariables[i].defined)
      defined.push_back(i);
  for (const std::string* part : {&allocas, &fn, &ehBlocks})
  {
    std::string_view text = *part;
    for (size_t pos = 0; pos < text.size();)
    {
      size_t end = text.find('\n', pos);
      if (end == std::string_view::npos)
        end = text.size();
      std::string_view l = text.substr(pos, end - pos);
      pos = end + 1;
      if (l.starts_with("  ;@"))
      {
        std::pair<size_t, uint32_t> location{0, 0};
        const char* const last = l.data() + l.size();
        if (const char* rest = std::from_chars(l.data() + 4, last, location.first).ptr; rest < last && *rest == ':')
          std::from_chars(rest + 1, last, location.second);
        if (location != current)
        {
          current = location;
          currentRef.replace(refId, std::string::npos, debugId(idFor(location)));
        }
        continue;
      }
      bool instruction = l.starts_with("  ") && !l.starts_with("    ") && !l.starts_with("  ;");
      if (instruction && !pending.empty())
      {
        for (size_t i : pending)
          declare(i);
        pending.clear();
      }
      out.append(l);
      if (instruction && !l.ends_with("["))
        out += currentRef;
      out += '\n';
      if (instruction)
        for (size_t i : defined)
          if (l.size() > debugVariables[i].address.size() + 5 && l.substr(2, debugVariables[i].address.size()) == debugVariables[i].address &&
              l.substr(2 + debugVariables[i].address.size(), 3) == " = ")
            pending.push_back(i);
    }
    if (part == &allocas)
      for (size_t i = 0; i < debugVariables.size(); ++i)
        if (!debugVariables[i].defined)
          declare(i);
  }
  out += "}\n";
  const std::string& file = debugFileNode(debugFile);
  // A member function (one with `this`, its artificial first parameter) is its class's, as clang
  // declares one for CodeView: its scope the class's composite, its name without the class's, its type
  // a DISubroutineType whose first parameter is the object pointer (DIFlagArtificial |
  // DIFlagObjectPointer). The PDB then has it as a member function (LF_MFUNC_ID, LF_MFUNCTION), and
  // Visual Studio evaluates `this` and `this->member` in it; as a free function it said "'this' may
  // only be used inside a nonstatic member function" (F's find, 2026-11-05). DWARF keeps the file.
  std::string spName0 = spName, spScope = file, spType = "!2", typeNodes, spDeclaration;
  const DebugVariable* self = nullptr;
  for (const DebugVariable& v : debugVariables)
    if (v.artificial && v.arg == 1 && v.name == "this")
      self = &v;
  if (self && sh.target.windows() && currentClassTy && currentClassTy->isKnown() && !types.isDependent(currentClassTy))
  {
    // (The function's name spells its class as the IR does, `Box<Box<int32>>::get()`; the PDB's
    // name is then the class's debugger name and the rest, `Box<Box<int32> >::get()`.)
    const Ty* cls = types.unqualified(currentClassTy);
    size_t prefix = 0;
    std::string spelled; // (the class as the name in the debugger's spelling has it)
    if (respelled)
    {
      Restore spelling(debuggerNamesNow);
      debuggerNamesNow = true;
      spelled = irString(cls);
    }
    for (const std::string& owner : {irString(cls), debuggerClassName(cls), spelled})
      if (!prefix && !owner.empty() && spName.size() > owner.size() + 2 && spName.compare(0, owner.size(), owner) == 0 &&
          spName.compare(owner.size(), 2, "::") == 0)
        prefix = owner.size() + 2;
    if (prefix)
    {
      uint32_t extra = firstLocation + uint32_t(locations.size());
      std::string classType = debugType(cls);
      std::string list = currentReturn && currentReturn->isKnown() && currentReturn->kind != TyKind::Void ? debugType(currentReturn) : std::string("null");
      append(list, ", ", debugObjectPointer(cls));
      std::vector<const DebugVariable*> params;
      for (const DebugVariable& v : debugVariables)
        if (v.arg > 1)
          params.push_back(&v);
      std::stable_sort(params.begin(), params.end(), [](const DebugVariable* a, const DebugVariable* b) { return a->arg < b->arg; });
      for (const DebugVariable* p : params)
        append(list, ", ", p->type);
      typeNodes = debugId(extra) + " = !DISubroutineType(types: " + debugId(extra + 1) + ")\n" + debugId(extra + 1) + " = !{ " + list + "}\n";
      spName0 = spName.substr(prefix);
      spScope = classType;
      spType = debugId(extra);
      // The declaration in the class's debug information (debugMethod), which the debugger calls.
      if (currentFunction)
      {
        // (an instance's member function is emitted from a copy, which no class has for a member: the
        // function as written is one. Until 2026-11-25 the copy was looked for, so an instance's member
        // function named no declaration and kept its parameters in its name, and a watch could call none.)
        FunctionDecl* written = debugWritten ? debugWritten : currentFunction;
        FunctionDecl* declared = global.declarationOf(written);
        if (!declared)
          declared = written;
        // (a class's: an enumeration's member function, `Direction::isVertical()` of a real enum,
        // has no class declaration to name, and its type no class layout to ask for)
        if (ClassDecl* c = isClass(cls) && cls->decl ? classDef(cls->decl, nullptr) : nullptr)
          for (size_t i = 0; i < c->members.size(); ++i)
            if (c->members[i] == declared)
              if (std::string method = debugMethod(cls, c, declared, i, global.classArgsOf(canonicalClass(cls, nullptr)), true); !method.empty())
              {
                // (named as the declaration, `area`, as clang's: the debugger finds the function
                // a watch calls by its class and name; `area() const` was no name it looks for)
                spDeclaration = ", declaration: " + method;
                spName0 = sym(declared->name.last().symbol);
              }
      }
    }
  }
  spName0 = readableGeneratedName(spName0); // (a test's: its name, `Suite::Name()`)
  append(out, debugId(0), " = distinct !DISubprogram(name: \"", spName0, "\", scope: ", spScope, ", file: ", file, ", line: ",
         decimal(declLine), ", type: ", spType, ", scopeLine: ", decimal(declLine), ", spFlags: DISPFlagDefinition, unit: !0", spDeclaration,
         ")\n");
  out += typeNodes;
  if (variables)
  {
    for (uint32_t b = 1; b <= debugBlocks.size(); ++b)
      append(out, debugId(blocksBase + b), " = distinct !DILexicalBlock(scope: ", scope(debugBlocks[b - 1].parent), ", file: ", file,
             ", line: ", decimal(debugBlocks[b - 1].line ? debugBlocks[b - 1].line : declLine), ")\n");
    for (size_t i = 0; i < debugVariables.size(); ++i)
    {
      const DebugVariable& v = debugVariables[i];
      append(out, debugId(variablesBase + uint32_t(i)), " = !DILocalVariable(name: ", metadataString(v.name),
             (v.arg ? ", arg: " + std::to_string(v.arg) : std::string()), ", scope: ", scope(v.block), ", file: ", file,
             ", line: ", decimal(v.line ? v.line : declLine), ", type: ", v.type,
             (v.artificial ? ", flags: DIFlagArtificial | DIFlagObjectPointer" : ""), ")\n");
    }
  }
  for (size_t k = 0; k < locations.size(); ++k)
    append(out, debugId(firstLocation + uint32_t(k)), " = !DILocation(line: ", decimal(locations[k].first), ", scope: ", scope(locations[k].second), ")\n");
  out += '\n';
  return definitionText = std::move(out);
}

auto codegen::Emitter::generatedDestructorLine(const Ty* t, ClassDecl** written) -> size_t
{
  Decl* def = t && isClass(t) && t->decl ? global.definitionOf(t->decl) : nullptr;
  if (!def || def->kind != NodeKind::ClassDecl || !def->file || def->file->isImported)
    return 0;
  if (written)
    *written = static_cast<ClassDecl*>(def);
  return lineOf(def, def->file);
}

auto codegen::Emitter::generatedDestructorDebug(const Ty* t, std::string& code) -> std::string
{
  const Ty* cls = types.unqualified(types.stripRef(t));
  ClassDecl* c = nullptr;
  size_t line = generatedDestructorLine(cls, &c);
  if (!line || c->name.empty() || c->name.last().symbol == UINT32_MAX)
    return {};
  std::string name;
  {
    Restore spelling(debuggerNamesNow);
    debuggerNamesNow = true;
    name = irString(cls);
  }
  name = readableGeneratedName(name + "::~" + sym(c->name.last().symbol) + "()");
  const std::string_view location = ", !dbg !0000000001";
  std::string located;
  located.reserve(code.size() + code.size() / 2);
  for (size_t from = 0; from < code.size();)
  {
    size_t end = std::min(code.find('\n', from), code.size());
    std::string_view l = std::string_view(code).substr(from, end - from);
    located.append(l);
    if (l.starts_with("  ") && !l.starts_with("    ") && !l.starts_with("  ;") && !l.ends_with("["))
      located += location;
    located += '\n';
    from = end + 1;
  }
  code = std::move(located);
  return generatedDestructorMetadata(metadataString(name), line, debugFileOf(c->file));
}

// (the subprogram's line, the last thing before its type: a line moved is found from the end of the text)
#define KPP_DESTRUCTOR_HEAD "!0000000000 = distinct !DISubprogram(name: "
#define KPP_DESTRUCTOR_SCOPE ", scope: !0000000002, file: !0000000002, line: "
#define KPP_DESTRUCTOR_TYPE ", type: !2, scopeLine: "
#define KPP_DESTRUCTOR_FLAGS ", flags: DIFlagArtificial, spFlags: DISPFlagDefinition, unit: !0)\n!0000000001 = !DILocation(line: "
#define KPP_DESTRUCTOR_FILE ", scope: !0000000000)\n!0000000002 = "

auto codegen::generatedDestructorMetadata(std::string_view name, size_t line, std::string_view file) -> std::string
{
  const std::string lineText = std::to_string(line);
  std::string out;
  out.reserve(name.size() + file.size() + 320);
  out.append(KPP_DESTRUCTOR_HEAD).append(name).append(KPP_DESTRUCTOR_SCOPE).append(lineText).append(KPP_DESTRUCTOR_TYPE).append(lineText);
  out.append(KPP_DESTRUCTOR_FLAGS).append(lineText).append(KPP_DESTRUCTOR_FILE).append(file).append("\n");
  return out;
}

auto codegen::generatedDestructorAtLine(std::string_view text, size_t line) -> std::string
{
  size_t head = text.rfind("\n" KPP_DESTRUCTOR_HEAD);
  size_t file = text.rfind(KPP_DESTRUCTOR_FILE);
  size_t flags = file == std::string_view::npos ? file : text.rfind(KPP_DESTRUCTOR_FLAGS, file);
  size_t type = flags == std::string_view::npos ? flags : text.rfind(KPP_DESTRUCTOR_TYPE, flags);
  size_t scope = type == std::string_view::npos ? type : text.rfind(KPP_DESTRUCTOR_SCOPE, type);
  if (head == std::string_view::npos || scope == std::string_view::npos || scope < head)
    return std::string(text);
  size_t nameAt = head + 1 + std::string_view(KPP_DESTRUCTOR_HEAD).size(), fileAt = file + std::string_view(KPP_DESTRUCTOR_FILE).size();
  std::string_view fileNode = text.substr(fileAt);
  if (fileNode.ends_with('\n'))
    fileNode.remove_suffix(1);
  return std::string(text.substr(0, head + 1)) + generatedDestructorMetadata(text.substr(nameAt, scope - nameAt), line, fileNode);
}

#undef KPP_DESTRUCTOR_HEAD
#undef KPP_DESTRUCTOR_SCOPE
#undef KPP_DESTRUCTOR_TYPE
#undef KPP_DESTRUCTOR_FLAGS
#undef KPP_DESTRUCTOR_FILE

auto codegen::foldedDebugName(std::string_view irName) -> std::string
{
  std::string_view name = irName;
  if (name.starts_with('@'))
    name.remove_prefix(1);
  if (name.size() >= 2 && name.front() == '"' && name.back() == '"')
    name = name.substr(1, name.size() - 2);
  // Its parameters left out, and a member's qualifiers after them (computeFunctionName's order).
  for (std::string_view qualifier : {" &&", " &", " volatile", " const"})
    if (name.ends_with(qualifier))
      name.remove_suffix(qualifier.size());
  if (name.ends_with(')'))
  {
    for (size_t i = name.size(), depth = 0; i-- > 0;)
      if (name[i] == ')')
        ++depth;
      else if (name[i] == '(' && --depth == 0)
      {
        name = name.substr(0, i);
        break;
      }
  }
  auto word = [](char c) { return isalnum((unsigned char)c) || c == '_'; };
  auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
  std::string out;
  out.reserve(name.size() + 16);
  for (size_t i = 0; i < name.size();)
  {
    // An operator's own < and > (`operator<<`, `operator<=>`, `operator->`), before any template arguments of its own: the
    // longest token that leaves them a list (`operator<<<int32>` is operator<<'s, `operator<<int32>` operator<'s).
    if (name.compare(i, 8, "operator") == 0 && (i == 0 || !word(name[i - 1])) && i + 8 < name.size() && strchr("<>-", name[i + 8]))
    {
      size_t at = i + 8, length = 1;
      for (std::string_view token : {"<=>", "<<=", ">>=", "->*", "<<", ">>", "<=", ">=", "->", "<", ">"})
        if (name.compare(at, token.size(), token) == 0)
        {
          size_t after = at + token.size();
          if (after == name.size() || name[after] == '<' || name[after] == ':' || token.size() == 1)
          {
            length = token.size();
            break;
          }
        }
      out.append(name.substr(i, 8 + length));
      i = at + length;
      continue;
    }
    if (name[i] == '<')
    {
      size_t depth = 0, close = std::string_view::npos;
      for (size_t j = i; j < name.size() && close == std::string_view::npos; ++j)
        if (name[j] == '<')
          ++depth;
        else if (name[j] == '>' && --depth == 0)
          close = j;
      if (close == std::string_view::npos)
      {
        out.append(name.substr(i)); // (unbalanced: written as it is)
        break;
      }
      out += "<...>";
      i = close + 1;
      continue;
    }
    // A specialisation's mark (`/spec6c1f0e2a_7`, TypeTable::toString): its arguments' place, elided as a template's.
    if (name.compare(i, 5, "/spec") == 0)
    {
      size_t end = i + 5;
      while (end < name.size() && (hex(name[end]) || name[end] == '_'))
        ++end;
      if (!out.ends_with("<...>"))
        out += "<...>";
      i = end;
      continue;
    }
    // An instance's mark, a lambda's or a local class's in a function template instance (`#1f3a`), or a `for constexpr`
    // element's (`#e3`): which instance it is, which the name no longer tells.
    if (name[i] == '#')
    {
      size_t end = i + 1;
      while (end < name.size() && (hex(name[end]) || name[end] == 'e'))
        ++end;
      i = end;
      continue;
    }
    out += name[i++];
  }
  return readableGeneratedName(out) + " [folded]";
}

auto codegen::foldedDebugText(std::string_view text, std::string_view irName, bool linkageName) -> std::string
{
  constexpr std::string_view head = "\n!0000000000 = distinct !DISubprogram(name: \"";
  size_t at = text.find(head);
  if (at == std::string_view::npos)
    return std::string(text);
  size_t start = at + 1, end = text.find('\n', start);
  end = end == std::string_view::npos ? text.size() : end;
  std::string_view line = text.substr(start, end - start);
  auto field = [&](std::string_view key, std::string_view next) -> std::string_view
  {
    size_t from = line.find(key);
    size_t to = from == std::string_view::npos ? from : line.find(next, from + key.size());
    return to == std::string_view::npos ? std::string_view() : line.substr(from + key.size(), to - from - key.size());
  };
  std::string_view file = field(", file: ", ", line: "), declared = field(", line: ", ", type: "), body = field(", scopeLine: ", ", spFlags: ");
  if (file.empty() || declared.empty() || body.empty())
    return std::string(text);
  std::string out;
  out.reserve(text.size() + 32);
  out.append(text.substr(0, start));
  std::string name = foldedDebugName(irName);
  out.append("!0000000000 = distinct !DISubprogram(name: \"").append(name);
  if (linkageName)
    out.append("\", linkageName: \"").append(name);
  out.append("\", scope: ").append(file);
  out.append(", file: ").append(file).append(", line: ").append(declared).append(", type: !2, scopeLine: ").append(body);
  out.append(", spFlags: DISPFlagDefinition, unit: !0)");
  out.append(text.substr(end));
  return out;
}
