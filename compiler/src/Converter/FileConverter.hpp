// FileConverter.hpp: FileConverter, the conversion of one file.
// Part of convert.cpp, included where it stood in its anonymous namespace (a file of its own since 2026-11-05, moved without a change).

  struct OverrideFile
  {
    std::string text;
    OverrideKeys keys;
    std::map<std::string, MemberOverride> memberClasses;
    std::string appended; // text without the member classes, which go into the converted classes
  };

  // Whether a program's global declaration only redeclares a scoped library's name (design.md 16): a
  // class declared, not defined (`struct unz_file_info64_s;`), or an alias (`using unzFile = void*;`,
  // `using unz_file_info64 = unz_file_info64_s;`) of a name the library has, as C++ code writes them so
  // as not to include the library's header. They are the library's own (C++ allows a typedef again
  // only of the same type), so they go and the uses are qualified (FileConverter::convertDecls). In C
  // (`c`), so do a function's prototype and a variable's extern declaration, with no body and no
  // initializer and not static, which C writes for another file's (stb_dxt's harness for the library's
  // internals that the game's compressor calls, stb__InitDXT, stb__OMatch5): C has one function or
  // object of a name, the library's.
  bool redeclaresScoped(Decl* d, const SymbolTable& symbols, const std::map<std::string, std::string>& names, bool c = false)
  {
    std::string name;
    if (d->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(d)->isDefinition && static_cast<ClassDecl*>(d)->name.parts.size() == 1 &&
        static_cast<ClassDecl*>(d)->name.last().symbol != UINT32_MAX && d->templateParams.empty())
      name = symbols.name(static_cast<ClassDecl*>(d)->name.last().symbol);
    else if (d->kind == NodeKind::UsingAliasDecl && d->templateParams.empty())
      name = symbols.name(static_cast<UsingAliasDecl*>(d)->name);
    else if (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef) && static_cast<VariableDecl*>(d)->name.parts.size() == 1 &&
             static_cast<VariableDecl*>(d)->name.last().symbol != UINT32_MAX)
      name = symbols.name(static_cast<VariableDecl*>(d)->name.last().symbol);
    else if (c && d->kind == NodeKind::FunctionDecl && !(d->flags & DF_Static))
    {
      auto* function = static_cast<FunctionDecl*>(d);
      if (!function->body && function->name.parts.size() == 1 && function->name.last().symbol != UINT32_MAX)
        name = symbols.name(function->name.last().symbol);
    }
    else if (c && d->kind == NodeKind::VariableDecl && (d->flags & DF_Extern) && !(d->flags & DF_Static))
    {
      auto* variable = static_cast<VariableDecl*>(d);
      if (!variable->init && variable->name.parts.size() == 1 && variable->name.last().symbol != UINT32_MAX)
        name = symbols.name(variable->name.last().symbol);
    }
    return !name.empty() && names.count(name);
  }

  // Whether a class has an initializer-list constructor (C++'s: its first parameter a
  // std::initializer_list, by value or reference, the others defaulted): kpp's braces choose it
  // first (design.md: list-initialization), so `T x(3, 4)` is not `T x{3, 4}` for it. A list later
  // among the parameters (UnitTest++'s SuiteModpackAdder(Suite*, initializer_list)) is no such one.
  bool hasListConstructor(const ClassDecl* cls, const SymbolTable& symbols)
  {
    for (Decl* m : cls->members)
    {
      if (m->kind != NodeKind::FunctionDecl || static_cast<FunctionDecl*>(m)->params.empty())
        continue;
      Span<Decl*> params = static_cast<FunctionDecl*>(m)->params;
      bool othersDefaulted = true;
      for (size_t k = 1; k < params.size(); ++k)
        othersDefaulted = othersDefaulted && params[k]->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(params[k])->defaultValue;
      Type* t = params[0]->kind == NodeKind::ParamDecl ? static_cast<ParamDecl*>(params[0])->type : nullptr;
      while (t && (t->kind == NodeKind::ConstType || t->kind == NodeKind::LRefType || t->kind == NodeKind::RRefType))
        t = t->kind == NodeKind::ConstType  ? static_cast<ConstType*>(t)->inner
            : t->kind == NodeKind::LRefType ? static_cast<LRefType*>(t)->referenced
                                            : static_cast<RRefType*>(t)->referenced;
      if (othersDefaulted && t && t->kind == NodeKind::NamedType)
        for (const NamePart& part : static_cast<NamedType*>(t)->name.parts)
          if (part.symbol != UINT32_MAX && symbols.name(part.symbol) == "initializer_list")
            return true;
    }
    return false;
  }

  // The classes a program's types name, by their qualified names, and the last names of the types the resolver
  // left unresolved (convertToKpp; a declaration of a class defined nowhere goes when neither names it).
  // typeNames: the last names of the types it declares or its types name (a class, an alias, a typedef, an
  // enumeration), valueNames of the variables and enumerators it declares and what its expressions name (a function
  // too). freeValueNames: those of valueNames a name finds outside a class, no class's member nor an enumerator of a
  // scoped enumeration or of one in a class: a macro whose body is a name of typeNames and none of freeValueNames is a
  // type's other name (an alias, never a constant: FileConverter's isTypeName). templateNames: the last names of the
  // class templates and alias templates it declares, whose `<` opens their template arguments however it is spaced
  // (parenthesizeShiftsAfterLess).
  struct ProgramNames
  {
    std::set<std::string> classes;
    std::set<uint32_t> unresolved;
    std::set<std::string> typeNames, valueNames, freeValueNames, templateNames;
    // Each enumeration's enumerators by the enumeration's name, every enumeration of the name's together: what a
    // `using enum Kind;` of the name brings (FileConverter::closerEnumerators).
    std::map<std::string, std::set<std::string>> enumerators;
  };

  // A name that the program's functions share with the library's: the namespace that declares them (its ScopeNames key, ""
  // for the global one), whether others do too, or a class as a friend of its own, and how many arguments the library's take.
  struct LibraryNamesake
  {
    std::string space;
    std::vector<std::pair<size_t, size_t>> counts;
    bool several = false;
  };

  struct FileConverter
  {
    // C: a struct each driver of the library completes in its own files, as a file sees it (cDriverTags): its driver's
    // name for it (x11_SDL_WindowData, in cStaticRenames too), its definition, and the file of the definition.
    struct CDriverTag
    {
      std::string renamed;
      ClassDecl* completion = nullptr;
      size_t definer = SIZE_MAX;
    };
    // Whether another converted file includes this one (a source included by another: its macros are that file's too).
    bool includedElsewhere = false;
    // The `>` (or `>>`) that ends the template arguments whose `<` is token k; UINT32_MAX where none does. A `<` after a
    // parenthesis, a bracket, a brace, a number or a `>` compares (`sizeof(A) < sizeof(B)`): no name of a template ends there.
    uint32_t templateArgumentsEnd(uint32_t k) const
    {
      const uint32_t first = k;
      int angle = 0, nested = 0;
      auto compares = [&](uint32_t at)
      {
        const Token& before = toks[at - 1];
        return at > first && (before.is(P::RParen) || before.is(P::RBracket) || before.is(P::RBrace) || before.is(P::Greater) || before.is(P::Shr) ||
                              before.getKind() == TokenKind::Number);
      };
      for (; k < toks.size(); ++k)
      {
        const Token& t = toks[k];
        if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::LBrace))
          ++nested;
        else if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::RBrace))
        {
          if (--nested < 0)
            return UINT32_MAX;
        }
        else if (nested == 0 && t.is(P::Less))
          angle += !compares(k);
        else if (nested == 0 && t.is(P::Greater) && --angle == 0)
          return k;
        else if (nested == 0 && t.is(P::Shr) && (angle -= 2) <= 0)
          return angle < 0 ? UINT32_MAX : k;
        else if (nested == 0 && t.is(P::Semi))
          return UINT32_MAX;
      }
      return UINT32_MAX;
    }
    // The `>` (or `>>`) that ends the template arguments of the qualified name starting at token k (`TVariantSize_V<T>`,
    // `A::B<C<D>>`), its last part's; UINT32_MAX where its last part has none.
    uint32_t templateIdEnd(uint32_t k) const
    {
      uint32_t last = UINT32_MAX;
      if (k < toks.size() && toks[k].is(P::ColonColon))
        ++k;
      while (k < toks.size() && toks[k].getKind() == TokenKind::Identifier)
      {
        last = UINT32_MAX;
        ++k;
        if (k < toks.size() && toks[k].is(P::Less))
        {
          last = templateArgumentsEnd(k);
          if (last == UINT32_MAX)
            return UINT32_MAX;
          k = last + 1;
        }
        if (k < toks.size() && toks[k].is(P::ColonColon))
        {
          ++k;
          continue;
        }
        break;
      }
      return last;
    }
    // The `extern` of the outermost `extern "C" {` block open at offset, where every brace open there is such a block's;
    // UINT32_MAX otherwise.
    uint32_t outermostExternCAt(uint32_t offset) const
    {
      std::vector<uint32_t> open;
      for (uint32_t k = 0; k < toks.size() && toks[k].offset < offset; ++k)
        if (toks[k].is(P::LBrace))
          open.push_back(k);
        else if (toks[k].is(P::RBrace) && !open.empty())
          open.pop_back();
      if (open.empty())
        return UINT32_MAX;
      for (uint32_t k : open)
        if (k < 2 || toks[k - 1].getKind() != TokenKind::String || !toks[k - 2].is(Kw::extern_))
          return UINT32_MAX;
      return open.front() - 2;
    }
    // The offset where the declaration of the top-level function whose body is open at offset starts (its return type,
    // specifiers, template header), when every brace open there is that body's or a block in it; UINT32_MAX otherwise
    // (a namespace, a class, an initializer). Inside `extern "C" {` blocks, where no declaration is private, the offset of
    // the outermost block's `extern` (xxhash's functions).
    uint32_t topLevelFunctionStartAt(uint32_t offset) const
    {
      std::vector<uint32_t> open;
      for (uint32_t k = 0; k < toks.size() && toks[k].offset < offset; ++k)
        if (toks[k].is(P::LBrace))
          open.push_back(k);
        else if (toks[k].is(P::RBrace) && !open.empty())
          open.pop_back();
      size_t blocks = 0;
      while (blocks < open.size() && open[blocks] >= 2 && toks[open[blocks] - 1].getKind() == TokenKind::String &&
             toks[open[blocks] - 2].is(Kw::extern_))
        ++blocks;
      if (blocks == open.size())
        return UINT32_MAX;
      uint32_t outer = open[blocks];
      // back from the body's `{` to what ends the declaration before it, at the top level
      bool call = false;
      int parens = 0;
      uint32_t k = outer;
      while (k > 0)
      {
        const Token& t = toks[k - 1];
        if (t.is(P::RParen))
          ++parens, call = true;
        else if (t.is(P::LParen))
          --parens;
        else if (parens == 0 && (t.is(P::Semi) || t.is(P::RBrace) || t.is(P::LBrace)))
          break;
        else if (parens == 0 && (t.is(Kw::namespace_) || t.is(Kw::class_) || t.is(Kw::struct_) || t.is(Kw::union_) || t.is(Kw::enum_) ||
                                 t.is(P::Assign) || t.getKind() == TokenKind::String))
          return UINT32_MAX;
        --k;
      }
      if (!call || k >= outer)
        return UINT32_MAX;
      return blocks > 0 ? toks[open[0] - 2].offset : toks[k].offset;
    }
    // How many braces are open before offset (0: the file's top level, outside any namespace, class or function).
    int braceDepthAt(uint32_t offset) const
    {
      int depth = 0;
      for (const Token& t : toks)
      {
        if (t.offset >= offset)
          break;
        depth += t.is(P::LBrace) ? 1 : t.is(P::RBrace) ? -1 : 0;
      }
      return depth;
    }
    // The `enum` keyword of the enumeration whose body the `{` at token open begins (`enum E : char {`, `enum class E {`,
    // `typedef enum {`), UINT32_MAX when it begins none.
    uint32_t enumKeywordBefore(uint32_t open) const
    {
      for (uint32_t h = open, steps = 0; h > 0 && steps < 32; --h, ++steps)
      {
        const Token& t = toks[h - 1];
        if (t.is(Kw::enum_))
          return h - 1;
        if (t.is(P::Semi) || t.is(P::LBrace) || t.is(P::RBrace) || t.is(P::RParen) || t.is(P::Assign))
          return UINT32_MAX;
      }
      return UINT32_MAX;
    }
    // The `}` that closes the body of the enumeration whose enumerators are around offset (a `#define` among them),
    // UINT32_MAX when none is.
    uint32_t enumBodyCloseAt(uint32_t offset) const
    {
      uint32_t k = 0;
      while (k < toks.size() && toks[k].offset < offset)
        ++k;
      uint32_t open = UINT32_MAX;
      for (int depth = 0; k-- > 0;)
        if (toks[k].is(P::RBrace))
          ++depth;
        else if (toks[k].is(P::LBrace) && depth-- == 0)
        {
          open = k;
          break;
        }
      if (open == UINT32_MAX || enumKeywordBefore(open) == UINT32_MAX)
        return UINT32_MAX;
      for (uint32_t j = open, depth = 0; j < toks.size(); ++j)
        if (toks[j].is(P::LBrace))
          ++depth;
        else if (toks[j].is(P::RBrace) && --depth == 0)
          return j;
      return UINT32_MAX;
    }
    // The `}` that closes the braced initializer of a declaration around offset (a `#define` among its elements), the
    // outermost one (`= {`, through the braces nested in it, `{ {a, b}, #define ... }`); UINT32_MAX when the braces around
    // offset are no initializer's (a function's body, a lambda's, a namespace's, a class's, a call's argument).
    uint32_t initializerBodyCloseAt(uint32_t offset) const
    {
      uint32_t k = 0;
      while (k < toks.size() && toks[k].offset < offset)
        ++k;
      uint32_t open = UINT32_MAX;
      for (int depth = 0; k-- > 0;)
      {
        if (toks[k].is(P::RBrace))
          ++depth;
        else if (toks[k].is(P::LBrace) && depth > 0)
          --depth;
        else if (toks[k].is(P::LBrace) && k > 0 && toks[k - 1].is(P::Assign))
          open = k;
        else if (toks[k].is(P::LBrace) && !(k > 0 && (toks[k - 1].is(P::Comma) || toks[k - 1].is(P::LBrace))))
          break;
      }
      if (open == UINT32_MAX)
        return UINT32_MAX;
      for (uint32_t j = open, depth = 0; j < toks.size(); ++j)
        if (toks[j].is(P::LBrace))
          ++depth;
        else if (toks[j].is(P::RBrace) && --depth == 0)
          return j;
      return UINT32_MAX;
    }
    // The `{` that the `}` at token close closes.
    uint32_t openingBraceOf(uint32_t close) const
    {
      for (uint32_t j = close, depth = 0; j-- > 0;)
        if (toks[j].is(P::RBrace))
          ++depth;
        else if (toks[j].is(P::LBrace) && depth-- == 0)
          return j;
      return UINT32_MAX;
    }
    // The `}` that closes the `{` at token open, UINT32_MAX when none does.
    uint32_t closingBraceOf(uint32_t open) const
    {
      for (uint32_t j = open, depth = 0; j < toks.size(); ++j)
        if (toks[j].is(P::LBrace))
          ++depth;
        else if (toks[j].is(P::RBrace) && --depth == 0)
          return j;
      return UINT32_MAX;
    }
    // The innermost `{` open at offset, UINT32_MAX at the file's top level.
    uint32_t innermostOpenBraceAt(uint32_t offset) const
    {
      uint32_t k = 0;
      while (k < toks.size() && toks[k].offset < offset)
        ++k;
      for (int depth = 0; k-- > 0;)
        if (toks[k].is(P::RBrace))
          ++depth;
        else if (toks[k].is(P::LBrace) && depth-- == 0)
          return k;
      return UINT32_MAX;
    }
    // The `switch` whose body the `{` at token open begins (`switch (value) {`), UINT32_MAX when it begins none.
    uint32_t switchOfBody(uint32_t open) const
    {
      if (open == UINT32_MAX || open < 3 || !toks[open - 1].is(P::RParen))
        return UINT32_MAX;
      for (uint32_t j = open - 1, depth = 0; j-- > 0;)
        if (toks[j].is(P::RParen))
          ++depth;
        else if (toks[j].is(P::LParen) && depth-- == 0)
          return j > 0 && toks[j - 1].is(Kw::switch_) ? j - 1 : UINT32_MAX;
      return UINT32_MAX;
    }
    // The `enum` keyword of the enumeration whose body the `}` at token close ends (enumBodyCloseAt's).
    uint32_t enumHeadAt(uint32_t close) const
    {
      for (uint32_t j = close, depth = 0; j-- > 0;)
        if (toks[j].is(P::RBrace))
          ++depth;
        else if (toks[j].is(P::LBrace) && depth-- == 0)
          return enumKeywordBefore(j);
      return UINT32_MAX;
    }
    bool isHeader() const
    {
      std::string ext = in.path.extension().string();
      return ext != ".cpp" && ext != ".cc" && ext != ".c";
    }
    // A std::variant declared in this file, which becomes a union enum (run() writes it once the
    // edits inside its alternatives' types are known).
    struct VariantDeclaration
    {
      const VariantInfo* info;
      uint32_t begin, end;                             // the alias declaration, or the member's type
      bool member;                                     // a member: the union goes before it, its type becomes the union
      uint32_t memberStart;                            // where the member's declaration starts (its line)
      std::vector<std::pair<uint32_t, uint32_t>> args; // the alternatives' types, as offsets
      // An anonymous variant's use (Variants::anonymous): its type becomes the union, which the program's first use
      // declares at the end of its file, in the global namespace. A shared member declares none either.
      bool anonymous = false;
      bool declares = true;
    };
    // std::get<T>(x), std::holds_alternative<T>(x), std::get_if<T>(p), std::visit(f, x) on a variant.
    struct VariantUse
    {
      std::string kind;
      uint32_t begin, end, calleeToken;
      std::vector<std::pair<uint32_t, uint32_t>> args; // the call's arguments, as offsets
      std::string typeSpelling;                        // T, normalized
      uint32_t typeBegin = 0, typeEnd = 0;             // T, as offsets
      bool noAlternative = false;                      // T is no variant's alternative (a template's parameter)
    };
    // The file's using-directives of the program's namespaces, by text range: from each to the end
    // of the block or namespace it is written in, the names of the namespace it names are found as
    // if declared in the global namespace, beside the library's. So a library name the converter
    // writes there is ambiguous unless qualified (TestMigrations' `std::set<std::string>` under
    // `using namespace TestMigrationHelpers;`, whose own Set class template it would find: `::Set`),
    // and so is the namespace's own name of the library's (that Set, written `Set`:
    // `TestMigrationHelpers::Set`). A directive of a source file (not a header) outside any function
    // goes, its namespace's names written qualified instead: C++ limits it to its translation unit,
    // kpp has none, and the namespace it is in, the global one or another, is every file's
    // (DeferredTestReporter's `using namespace UnitTest;` put UnitTest's TestReporter beside the
    // tests' own everywhere; Blender's gl_shader_interface.cc's `namespace blender { using namespace
    // blender::gpu::shader; }` put shader_tool's float3 beside blenlib's in all of namespace blender).
    // One in a namespace's block goes on in the file's later blocks of the namespace, and its names
    // are found at the level of the namespace around both it and the one it names ([namespace.udir] 2).
    struct DirectiveRange
    {
      uint32_t begin, end;  // the directive, to the end of its block (or of the file); or a later block of its namespace
      std::string key;      // the namespace's ScopeNames key
      bool removed = false; // a source file's directive outside any function
      std::string at;       // the namespace whose level its names are found at ("" the global one)
      bool filePrivate = false; // a header's at file scope, written private (fileScopeDirectives)
      uint32_t directive = 0;   // where the directive stands, a later block's too
    };
    // Whether the `{` at token i opens a namespace's block (`namespace a::b {`, `namespace {`) or an `extern "C"` one.
    bool namespaceBraceAt(uint32_t i) const
    {
      uint32_t j = i;
      while (j > 0 && (toks[j - 1].getKind() == TokenKind::Identifier || toks[j - 1].is(P::ColonColon)))
        --j;
      if (j > 0 && toks[j - 1].is(Kw::namespace_))
        return true;
      return i > 1 && toks[i - 1].getKind() == TokenKind::String && toks[i - 2].is(Kw::extern_);
    }
    // Whether offset stands in the braces of a function, a class, an enumeration or an initializer, not in namespaces'
    // and linkage blocks' alone.
    bool insideCodeBraces(uint32_t offset) const
    {
      int depth = 0;
      for (uint32_t i = 0; i < toks.size() && toks[i].offset < offset; ++i)
        if (toks[i].is(P::LBrace))
          depth += depth > 0 || !namespaceBraceAt(i);
        else if (toks[i].is(P::RBrace) && depth > 0)
          --depth;
      return depth > 0;
    }
    // Whether the code after the block that the `{` at token i opens finds the names of the block's using-directives and
    // declarations too: an unnamed or an inline namespace's, which a using-directive of the namespace around it names
    // ([namespace.unnamed] 1, [namespace.def.general] 8, [namespace.udir] 4), and an `extern "C"` one, which is no scope.
    // OpenImageIO's formatspec.cpp says `namespace { using namespace pugi; ... }` and names pugi's xml_node after it.
    bool seenAfterItsBlock(uint32_t i) const
    {
      if (!namespaceBraceAt(i))
        return false;
      if (toks[i - 1].getKind() == TokenKind::Identifier)
        return i > 2 && toks[i - 2].is(Kw::namespace_) && toks[i - 3].is(Kw::inline_);
      return true;
    }
    // Where the names that a using-directive or a using-declaration at token i brings end: at the `}` of the innermost
    // block around it (open: the `{` of each) that the code after it does not see into (seenAfterItsBlock), or UINT32_MAX.
    uint32_t endOfBlockAround(uint32_t i, const std::vector<uint32_t>& open) const
    {
      size_t block = open.size();
      for (int depth = 0; i < toks.size(); ++i)
        if (toks[i].is(P::LBrace))
          ++depth;
        else if (toks[i].is(P::RBrace) && depth > 0)
          --depth;
        else if (toks[i].is(P::RBrace) && (block == 0 || !seenAfterItsBlock(open[--block])))
          return toks[i].offset;
      return UINT32_MAX;
    }
    // namespaceAround's namespace, or, for an inline one, the one around it that is none: its later blocks see the names of
    // an inline one's directives too.
    std::string directiveNamespaceAround(uint32_t offset) const
    {
      std::string around = namespaceAround(offset);
      while (inlineNamespaces && inlineNamespaces->count(around))
      {
        size_t cut = around.size() < 3 ? std::string::npos : around.rfind("::", around.size() - 3);
        around = cut == std::string::npos ? std::string() : around.substr(0, cut + 2);
      }
      return around;
    }
    // The ScopeNames key of the innermost namespace block around offset, "" for none.
    std::string namespaceAround(uint32_t offset) const
    {
      std::string around;
      for (const ScopeRange& sr : scopeRanges)
        if (sr.namespaceBlock && sr.begin <= offset && offset < sr.end && sr.key.size() > around.size())
          around = sr.key;
      return around;
    }
    // The ScopeNames key of the namespace that a using-directive's `name`, as written at offset, names (namespaceNominated),
    // through the file's directives before it (directiveRanges, as far as they are collected), the headers' in the namespaces
    // around and those at file scope that the file reads. Of two C++ takes the one that the translation unit declares: one
    // of another file's, which kpp sees too, only where the unit has none. Until 2026-12-22 a directive's name was looked up
    // in the scopes around alone: one that another directive finds stayed as it was written, naming nothing where the
    // first one went (`using namespace UE::Geometry;` and `using namespace IntrinsicCorrespondenceUtils;` of
    // IntrinsicTriangulationMesh.cpp), and `using namespace ::RewindDebugger;` in namespace UE::RewindDebugger was UE's.
    std::string namespaceNamedAt(const std::string& name, uint32_t offset) const
    {
      if (!namespaceFiles || !inlineNamespaces)
        return std::string();
      std::string scope;
      for (const ScopeRange& sr : scopeRanges)
        if (!sr.classBody && sr.begin <= offset && offset < sr.end && sr.key.size() > scope.size())
          scope = sr.key;
      std::vector<std::pair<std::string, std::string>> directives;
      for (const DirectiveRange& r : directiveRanges)
      {
        const std::string from = directiveNamespaceAround(r.begin);
        if (offset < r.end || (r.removed && !from.empty() && scope.compare(0, from.size(), from) == 0)) // (a later block of its namespace)
          directives.push_back({from, r.key});
      }
      if (fileScopeDirectives)
        for (const std::string& key : *fileScopeDirectives)
          directives.push_back({std::string(), key});
      std::vector<const NamespaceDirectives*> nominated;
      if (namespaceDirectives)
        nominated.push_back(namespaceDirectives);
      for (const bool unit : {true, false})
        if (std::string key = namespaceNominated(name, scope, directives, nominated, *inlineNamespaces, [&](const std::string& k)
            {
              auto files = namespaceFiles->find(k);
              if (files == namespaceFiles->end())
                return false;
              // (one of an unnamed namespace is its file's own)
              return (!unit && k.compare(0, 2, "::") != 0) || std::any_of(files->second.begin(), files->second.end(), [&](uint32_t f) { return unitReads(f); });
            }); !key.empty())
          return key;
      return std::string();
    }
    // A namespace's ScopeNames key as it is written before a name at offset, so that kpp finds that namespace: after `::` where a
    // namespace, a class or a template around the code, any file's, declares a namespace or a type of its first name, or a
    // using-directive before the code finds one.
    std::string writtenAt(const std::string& key, uint32_t offset) const
    {
      if (key.compare(0, 2, "::") == 0)
        return key;
      const std::string first = key.substr(0, key.find("::"));
      if (auto l = localTypeNames.find(first); l != localTypeNames.end())
        for (auto [declared, end] : l->second)
          if (declared <= offset && offset < end)
            return "::" + key;
      const ScopeNames& names = scopeTypeNames ? *scopeTypeNames : *scopeNames;
      for (const ScopeRange& r : scopeRanges)
        if (r.begin <= offset && offset < r.end)
          if (auto declared = names.find(r.key); declared != names.end() && declared->second.count(first))
            return "::" + key;
      for (const auto* ranges : {&readRanges, &leakedRanges})
        for (const LeakedRange& r : *ranges)
          if (r.begin <= offset && offset < r.end && namespaceFinds(r.key, first, true))
            return "::" + key;
      return key;
    }
    // The program's other names of namespaces (`namespace fs = std::filesystem;`), by their ScopeNames keys.
    const std::set<std::string>* namespaceAliases = nullptr;
    // Whether key is such a name of a namespace that the conversion does not have, a library's: it knows no name in it.
    bool namesALibrarysNamespace(const std::string& key, int depth = 0) const
    {
      if (!namespaceAliases || !namespaceAliases->count(key) || depth > 8)
        return false;
      if (auto names = scopeNames->find(key); names != scopeNames->end() && !names->second.empty())
        return false;
      if (!namespaceDirectives)
        return true;
      auto named = namespaceDirectives->find(key); // (the namespaces of the program's that it is a name of, another such name among them)
      return named == namespaceDirectives->end() ||
             std::all_of(named->second.begin(), named->second.end(), [&](const std::string& other) { return namesALibrarysNamespace(other, depth + 1); });
    }
    // The using-directives that name a library's namespace (`using namespace std::filesystem;`) in a source file's namespaces or, by
    // std's own name, at a header's file scope: the tokens that they start at. The conversion cannot write the names that they find
    // with the namespace, as it does those of one of the program's, so they stay, and private: C++'s translation units have them.
    // Until 2026-12-29 one by another name that the program gives the namespace went, its names not declared, and one by std's name
    // was every file's.
    std::set<uint32_t> libraryDirectives;
    // Whether the range sr, after offset covered, is code of the namespace `around` (its ScopeNames key) or of one inside it, which
    // finds the names that the using-directives and declarations of the namespace's block before it bring: another block of it, or
    // a function or a class of theirs defined outside their blocks, from its own name on ([basic.lookup.unqual] 6, 7). Until
    // 2026-12-22 a block alone: MotionDelayBuffer.cpp's `namespace MotionDelayClient_Impl { using namespace
    // MotionDelayService_Impl; ... } static void MotionDelayClient_Impl::CalulateDelayTransform(...) {...}` kept the names of
    // MotionDelayService_Impl bare, "'FPoseSample' is not declared", or another file's of that name, silently.
    static bool laterIn(const ScopeRange& sr, const std::string& around, uint32_t covered)
    {
      return sr.begin >= covered && sr.key.compare(0, around.size(), around) == 0;
    }
    void collectDirectiveRanges()
    {
      if (!scopeNames)
        return;
      std::vector<std::vector<size_t>> pending(1); // per open block: the directives written directly in it
      std::vector<bool> namespaceBlocks(1, true);  // per open block: a namespace's (the file's own too)
      std::vector<bool> seenAfter(1, false);       // per open block: seenAfterItsBlock
      for (uint32_t i = 0; i < toks.size(); ++i)
      {
        if (toks[i].is(P::LBrace))
        {
          pending.emplace_back();
          namespaceBlocks.push_back(namespaceBraceAt(i));
          seenAfter.push_back(seenAfterItsBlock(i));
        }
        else if (toks[i].is(P::RBrace) && pending.size() > 1)
        {
          if (seenAfter.back())
            pending[pending.size() - 2].insert(pending[pending.size() - 2].end(), pending.back().begin(), pending.back().end());
          else
            for (size_t d : pending.back())
              directiveRanges[d].end = toks[i].offset;
          pending.pop_back();
          namespaceBlocks.pop_back();
          seenAfter.pop_back();
        }
        else if (toks[i].is(Kw::using_) && i + 2 < toks.size() && toks[i + 1].is(Kw::namespace_))
        {
          std::string name;
          uint32_t j = i + 2;
          for (; j < toks.size() && !toks[j].is(P::Semi); ++j)
            name += spelling(j);
          const std::string_view bare = std::string_view(name).substr(name.compare(0, 2, "::") == 0 ? 2 : 0);
          if (keptNamespaceOfStd(bare) && namespaceBlocks.back() && (!isHeader() || pending.size() == 1))
            libraryDirectives.insert(i);
          if (bare.empty() || bare == "std" || bare.compare(0, 5, "std::") == 0 || j == toks.size())
            continue;
          if (const std::string key = namespaceNamedAt(name, toks[i].offset); namesALibrarysNamespace(key) && namespaceBlocks.back() && !isHeader())
            libraryDirectives.insert(i);
          else if (!key.empty())
          {
            pending.back().push_back(directiveRanges.size());
            bool removed = namespaceBlocks.back() && !isHeader();
            directiveRanges.push_back({toks[i].offset, UINT32_MAX, key, removed, namespaceAroundBoth(namespaceAround(toks[i].offset), key),
                                       isHeader() && pending.size() == 1, toks[i].offset});
          }
          i = j;
        }
      }
      for (const DirectiveRange& r : directiveRanges)
        if (r.removed)
          removedDirectivesIn[namespaceAround(r.begin)].emplace_back(r.begin, r.key);
      // A removed directive in a namespace's block, in the file's later code of that namespace or of one inside it
      // (Blender's files reopen theirs: `namespace blender { ... } namespace blender::ed { ... }`).
      for (size_t d = 0, written = directiveRanges.size(); d < written; ++d)
      {
        if (!directiveRanges[d].removed || directiveRanges[d].end == UINT32_MAX)
          continue;
        std::string around = directiveNamespaceAround(directiveRanges[d].begin);
        uint32_t covered = directiveRanges[d].end;
        for (const ScopeRange& sr : scopeRanges)
          if (laterIn(sr, around, covered))
          {
            DirectiveRange later = directiveRanges[d];
            later.begin = sr.begin;
            later.end = sr.end;
            directiveRanges.push_back(later);
            covered = sr.end;
          }
      }
    }
    // Where this file's `using namespace std;` reaches: to the end of the block it is in (the file's end at file scope),
    // and one in a namespace's block also in the file's later blocks of that namespace or of one inside it, as a removed
    // directive's (collectDirectiveRanges; Mantaflow's sources say it at file scope, before their `namespace Manta {`).
    void collectStdDirectiveRanges()
    {
      std::vector<uint32_t> open; // the `{` of each block open
      for (uint32_t i = 0; i < toks.size(); ++i)
      {
        if (toks[i].is(P::LBrace))
          open.push_back(i);
        else if (toks[i].is(P::RBrace) && !open.empty())
          open.pop_back();
        // (and the program's own block of namespace std at file scope, whose bare names C++ finds in std: Imath's
        // half.h specializes numeric_limits there, its round_style `round_to_nearest`)
        if (open.empty() && toks[i].is(Kw::namespace_) && i + 2 < toks.size() && spelling(i + 1) == "std" && toks[i + 2].is(P::LBrace))
        {
          uint32_t close = closingBrace(i + 2);
          if (close)
          {
            stdDirectiveRanges.push_back({toks[i + 2].offset, toks[close].offset});
            ownStdBlocks.push_back(stdDirectiveRanges.back());
          }
          continue;
        }
        if (!(toks[i].is(Kw::using_) && i + 3 < toks.size() && toks[i + 1].is(Kw::namespace_)))
          continue;
        uint32_t j = toks[i + 2].is(P::ColonColon) ? i + 3 : i + 2;
        if (j + 1 >= toks.size() || spelling(j) != "std" || !toks[j + 1].is(P::Semi))
          continue;
        uint32_t endAt = endOfBlockAround(j + 2, open);
        stdDirectiveRanges.push_back({toks[i].offset, endAt});
        if (endAt == UINT32_MAX || open.empty() || !namespaceBraceAt(open.back()))
          continue;
        std::string around = directiveNamespaceAround(toks[i].offset);
        uint32_t covered = endAt;
        for (const ScopeRange& sr : scopeRanges)
          if (laterIn(sr, around, covered) && !around.empty())
          {
            stdDirectiveRanges.push_back({sr.begin, sr.end});
            covered = sr.end;
          }
      }
    }
    // The blocks of this file that a header's using-directive in a namespace reaches in kpp's one program, where a
    // header's directive is every file's, and C++'s translation units of the file do not (leakedDirectives): the file's
    // blocks of the namespace the directive is written in, or of one inside it, and its functions defined outside them
    // (`void blender::Mesh::f() {...}`), where C++ looks names up through the namespace too.
    void collectLeakedRanges()
    {
      if (!leakedDirectives || !scopeNames)
        return;
      for (const auto& [space, key] : *leakedDirectives)
      {
        std::string at = namespaceAroundBoth(space, key);
        for (const ScopeRange& sr : scopeRanges)
          if (!sr.classBody && sr.key.compare(0, space.size(), space) == 0 &&
              (leakedRanges.empty() || leakedRanges.back().begin != sr.begin || leakedRanges.back().key != key))
            leakedRanges.push_back({sr.begin, sr.end, key, at});
      }
    }
    // The blocks of this file that a header's using-directive in a namespace reaches in C++'s translation units of the
    // file, as in kpp (readDirectives): the file's blocks of the namespace the directive is written in, or of one inside
    // it, and its functions defined outside them, as collectLeakedRanges has them; and the blocks after one of the file's
    // own, which kpp keeps for a header.
    void collectReadRanges()
    {
      if (!scopeNames)
        return;
      if (readDirectives)
        for (const auto& [space, key] : *readDirectives)
        {
          std::string at = namespaceAroundBoth(space, key);
          for (const ScopeRange& sr : scopeRanges)
            if (!sr.classBody && sr.key.compare(0, space.size(), space) == 0 &&
                (readRanges.empty() || readRanges.back().begin != sr.begin || readRanges.back().key != key))
              readRanges.push_back({sr.begin, sr.end, key, at});
        }
      for (const DirectiveRange& d : directiveRanges)
        if (!d.removed)
          readRanges.push_back({d.begin, d.end, d.key, namespaceAroundBoth(namespaceAround(d.begin), d.key)});
    }
    // usingDeclaredNames' ranges: every `using NAME::NAME;` of the file, not `using namespace`, `using enum` or an alias
    // (`using X = ...;`), each declarator of a list (`using a::f, b::g;`); those of a block or a class are
    // blockUsingDeclaredNames' too.
    void collectUsingDeclarations()
    {
      std::vector<uint32_t> open; // the `{` of each block open
      for (uint32_t i = 0; i < toks.size(); ++i)
      {
        if (toks[i].is(P::LBrace))
          open.push_back(i);
        else if (toks[i].is(P::RBrace) && !open.empty())
          open.pop_back();
        if (!toks[i].is(Kw::using_) || i + 1 >= toks.size() || toks[i + 1].is(Kw::namespace_) || toks[i + 1].is(Kw::enum_))
          continue;
        uint32_t semi = i + 1;
        bool alias = false;
        for (int depth = 0; semi < toks.size(); ++semi)
          if (toks[semi].is(P::LParen) || toks[semi].is(P::LBracket) || toks[semi].is(P::LBrace))
            ++depth;
          else if (toks[semi].is(P::RParen) || toks[semi].is(P::RBracket) || toks[semi].is(P::RBrace))
            --depth;
          else if (depth == 0 && toks[semi].is(P::Assign))
            alias = true;
          else if (depth == 0 && toks[semi].is(P::Semi))
            break;
        if (alias || semi >= toks.size())
          continue;
        uint32_t endAt = endOfBlockAround(semi + 1, open);
        std::vector<std::pair<uint32_t, uint32_t>> ranges{{toks[i].offset, endAt}};
        const bool ofNamespace = open.empty() || namespaceBraceAt(open.back());
        if (endAt != UINT32_MAX && !open.empty() && ofNamespace)
        {
          std::string around = directiveNamespaceAround(toks[i].offset);
          uint32_t covered = endAt;
          for (const ScopeRange& sr : scopeRanges)
            if (laterIn(sr, around, covered) && !around.empty())
            {
              ranges.push_back({sr.begin, sr.end});
              covered = sr.end;
            }
        }
        usingDeclarationPlaces[toks[i].offset] = {ranges, directiveNamespaceAround(toks[i].offset), !ofNamespace};
        for (uint32_t k = i + 1; k < semi; ++k)
          if (toks[k].getKind() == TokenKind::Identifier && k > i + 1 && toks[k - 1].is(P::ColonColon) &&
              (toks[k + 1].is(P::Semi) || toks[k + 1].is(P::Comma) || toks[k + 1].is(P::Ellipsis)))
            for (auto range : ranges)
            {
              usingDeclaredNames[std::string(spelling(k))].push_back(range);
              if (!ofNamespace)
                blockUsingDeclaredNames[std::string(spelling(k))].push_back(range);
            }
        i = semi;
      }
    }
    // Whether an unqualified `name` written at offset is a using-declaration's of this file's (usingDeclaredNames) or of a
    // namespace around it inside the level `at` (a ScopeNames key) or at it, any file's (usingDeclarationNames): where C++
    // finds the declaration's, before the names that a directive makes found at `at`.
    bool usingDeclaredAt(const std::string& name, uint32_t offset, const std::string& at) const
    {
      if (auto u = usingDeclaredNames.find(name); u != usingDeclaredNames.end())
        for (auto [declared, end] : u->second)
          if (declared <= offset && offset < end)
            return true;
      if (!usingDeclarationNames)
        return false;
      auto declares = [&](const std::string& key)
      {
        auto it = usingDeclarationNames->find(key.empty() ? std::string("(global)") : key);
        return it != usingDeclarationNames->end() && it->second.count(name);
      };
      if (declares(at))
        return true;
      for (const ScopeRange& r : scopeRanges)
        if (r.begin <= offset && offset < r.end && r.key.size() > at.size() && r.key.compare(0, at.size(), at) == 0 && declares(r.key))
          return true;
      return false;
    }
    // Whether a using-declaration in the body of the member function around offset declares `name` there, before the
    // class's member of the name ([basic.lookup.unqual] 1: the innermost scope first).
    bool usingDeclaredInMemberBody(const std::string& name, uint32_t offset) const
    {
      auto u = usingDeclaredNames.find(name);
      if (u == usingDeclaredNames.end())
        return false;
      const MemberBody* innermost = nullptr;
      for (const MemberBody& b : memberBodies)
        if (b.begin <= offset && offset < b.end && (!innermost || b.end - b.begin < innermost->end - innermost->begin))
          innermost = &b;
      return innermost && std::any_of(u->second.begin(), u->second.end(), [&](auto range)
                                      { return innermost->begin <= range.first && range.first <= offset && offset < range.second; });
    }
    // Whether kpp finds an unqualified `name` written at offset before the level `at` (a ScopeNames key) that a
    // directive's names are found at: a local or a parameter declared before it, or a member of a class or namespace
    // around it inside `at`, any file's, as kpp sees them all.
    bool declaredInside(const std::string& name, uint32_t offset, const std::string& at) const
    {
      for (const auto* locals : {&localNames, &localTypeNames, &closerEnumerators, &localClassMembers, &friendNames})
        if (auto l = locals->find(name); l != locals->end())
          for (auto [declared, end] : l->second)
            if (declared <= offset && offset < end)
              return true;
      for (const ScopeRange& r : scopeRanges)
        if (r.begin <= offset && offset < r.end && r.key.size() > at.size() && r.key.compare(0, at.size(), at) == 0)
          if (auto it = scopeNames->find(r.key); it != scopeNames->end() && it->second.count(name) && !ownAliasOf(offset, r.key, name))
            return true;
      return false;
    }
    // An unqualified `name` written at offset, a name in an expression (a call's, a value's), that kpp finds through a
    // header's using-directive in a namespace that C++'s translation unit does not read (leakedRanges), at the level of
    // the namespace around both ([namespace.udir] 2), where nothing closer declares it: what C++ finds instead, written so
    // that kpp finds it too. That is the first namespace from that level outwards that the translation unit declares the
    // name in (unitDeclares), written before it (`lib::`: [namespace.qual] 2, a qualified name finds a namespace's own
    // declarations before its directives' names), or the global namespace's (`::`), and where the program declares
    // none there, the library's, as a bare <cmath> call is converted (`std::tan`: stdNames). Returns the qualifier to
    // write before the name or the name to write instead of it; "" where kpp finds what C++ finds. A name that another
    // directive finds there, one that the translation unit reads, is left to it. Blender's draw_debug_shared.hh says
    // `namespace blender { using namespace blender::math; }`, and expr_pylike_eval.cc, which never reads it, takes C's
    // `sin` in namespace blender, where kpp found blender::math's `template<typename T> T sin(const T &a)`. Returns "?"
    // where the converter does not know what C++ finds: a using-declaration's (TBB's `using detail::d1::spin_mutex;` in
    // its inline namespace tbb::v1), a declaration of the library's that it does not map; the name stays as it is written.
    std::string leakedDirectiveFinding(const std::string& name, uint32_t offset) const
    {
      const LeakedRange* leaked = nullptr;
      for (const LeakedRange& r : leakedRanges)
        if (r.begin <= offset && offset < r.end && namespaceFinds(r.key, name))
        {
          leaked = &r;
          break;
        }
      if (!leaked || declaredInside(name, offset, leaked->at) || usingDeclaredAt(name, offset, leaked->at) ||
          directiveFinding(name, offset, false, true))
        return std::string();
      if (namespaceDirectives)
      {
        std::string around = namespaceAround(offset);
        for (const auto& [space, keys] : *namespaceDirectives)
          if (around.compare(0, space.size(), space) == 0)
            for (const std::string& key : keys)
              if (std::find(leakedDirectives->begin(), leakedDirectives->end(), std::make_pair(space, key)) == leakedDirectives->end() &&
                  namespaceFinds(key, name, false, true))
                return std::string();
      }
      auto usingDeclares = [&](const std::string& key)
      {
        if (!usingDeclarationNames)
          return false;
        auto u = usingDeclarationNames->find(key);
        return u != usingDeclarationNames->end() && u->second.count(name) != 0;
      };
      for (std::string scope = leaked->at; !scope.empty();)
      {
        if (auto it = scopeNames->find(scope); it != scopeNames->end() && it->second.count(name) && unitDeclares(scope, name))
          return scope;
        if (usingDeclares(scope))
          return "?";
        size_t cut = scope.size() < 3 ? std::string::npos : scope.rfind("::", scope.size() - 3); // ("a::b::" -> "a::" -> "")
        scope = cut == std::string::npos ? std::string() : scope.substr(0, cut + 2);
      }
      if (globalNamed(name) || (namespaceFunctions && namespaceFunctions->count(name)))
        return "::";
      if (usingDeclares("(global)"))
        return "?";
      if (auto mapped = stdNames.find(name);
          mapped != stdNames.end() && (mapped->second.compare(0, 5, "std::") == 0 || mapped->second.compare(0, 2, "::") == 0))
        return mapped->second;
      return "?";
    }
    // An unqualified `name` written at offset that C++ finds through a header's using-directive in a namespace, in the
    // header after it or in a file whose translation units read the header before (readRanges), at the level of the
    // namespace around both it and the one it names ([namespace.udir] 2), where kpp, which sees every file's
    // declarations, finds one of the name before it: another file's, in a namespace around the code inside that level,
    // that C++'s translation unit does not declare (unitDeclares). Returns the namespace to write before the name, so
    // that kpp finds what C++ finds ([namespace.qual] 2); "" where kpp finds it already; "?" where the conversion does not
    // know what C++ finds: two directives' names at the level, a using-declaration of the name around the code (any
    // file's, as kpp sees them). Blender's path_templates.cc declares an `enum class TokenType` in an unnamed namespace of
    // namespace blender, and shader_tool's ast.hh says `namespace blender::gpu::shader::parser { using namespace lexit; }`:
    // token.hh's `TokenType type() const`, which C++ finds as lexit's, was blender's in kpp (206 case labels of lexit's
    // enumerators "a lexit::TokenType, and the switch is on blender::TokenType"), and a function or a value of the name
    // that another file declares there was taken without a word.
    std::string hiddenDirectiveFinding(const std::string& name, uint32_t offset, bool beforeColons) const
    {
      if (readRanges.empty())
        return std::string();
      // (the directives whose names C++ finds the name among, at the innermost level that has any: a level inside
      // another is searched first)
      const LeakedRange* found = nullptr;
      bool two = false;
      for (const LeakedRange& r : readRanges)
        if (r.begin <= offset && offset < r.end && namespaceFinds(r.key, name, beforeColons, true))
        {
          if (!found || r.at.size() > found->at.size())
          {
            two = false;
            found = &r;
          }
          else if (r.at.size() == found->at.size() && r.key != found->key)
            two = true;
        }
      if (!found || declaredCloser(name, offset, found->at, true) || !declaredCloser(name, offset, found->at, false))
        return std::string();
      if (two || usingDeclaredAt(name, offset, found->at))
        return "?";
      return found->key;
    }
    // Whether C++ finds an unqualified `name` written at offset, before a global one, through a header's using-directive in a
    // namespace that this file's translation unit reads (readRanges): at the level of the namespace around both it and the
    // one it names, where no header's `using std::NAME;` stands at that level or inside it. Blender's draw_shader_shared.hh
    // says `namespace blender { using namespace math; }`, and `abs(float2(...))` in blender::eevee is blender::math's:
    // until 2026-12-23 written `std::abs`, or `using std::abs;` was written before it, which hid math's, and of a number the
    // library's was called, silently.
    bool readDirectiveFinding(const std::string& name, uint32_t offset) const
    {
      std::string around; // the innermost namespace around with a header's `using std::NAME;`
      if (headerStdNames && !readRanges.empty())
        for (const std::string here = namespaceAround(offset); const StdNamesFound& found : *headerStdNames)
          if (found.names.count(name) && here.compare(0, found.key.size(), found.key) == 0 && found.key.size() > around.size())
            around = found.key;
      return std::any_of(readRanges.begin(), readRanges.end(), [&](const LeakedRange& r)
                         { return r.begin <= offset && offset < r.end && r.at.size() > around.size() && namespaceFinds(r.key, name, false, true); });
    }
    // Whether the program declares a class, alias or variable of the name in the global namespace.
    bool globalNamed(const std::string& name) const
    {
      auto it = scopeNames->find("(global)");
      return it != scopeNames->end() && it->second.count(name);
    }
    // The namespace (its ScopeNames key) through whose using-directive an unqualified `name`
    // written at offset finds a declaration, and the directive, or none (unit: namespaceFinds'). Of several the one whose
    // names are found at the innermost level ([namespace.udir] 2), which hides the others'. Until 2026-12-28 the first one in the
    // file: `using namespace lib;`, then `namespace app { using namespace app::own; ... pick(1) ... }` was lib::pick, silently.
    const DirectiveRange* directiveFinding(const std::string& name, uint32_t offset, bool beforeColons = false, bool unit = false) const
    {
      const DirectiveRange* innermost = nullptr;
      auto before = [&](const DirectiveRange& r) // (of two at one level one that goes: the other's names are found as they are written)
      { return !innermost || r.at.size() > innermost->at.size() || (r.at.size() == innermost->at.size() && r.removed && !innermost->removed); };
      for (const DirectiveRange& r : directiveRanges)
        if (r.begin <= offset && offset < r.end && before(r) && namespaceFinds(r.key, name, beforeColons, unit))
          innermost = &r;
      return innermost;
    }
    // Whether `name` looked up in the namespace (its ScopeNames key) through a using-directive naming it finds a
    // declaration: one of its own, or of a namespace its own directives nominate, theirs too ([namespace.udir] 4:
    // GeometryCore's `using namespace UE::Geometry;` finds UE::Math's TVector through UE::Geometry's `using namespace
    // UE::Math;`). Written qualified by the first namespace, `UE::Geometry::TVector`, it is found as C++ finds it
    // ([namespace.qual] 2). A name before `::` (beforeColons) is a namespace's or a type's only ([basic.lookup.qual] 1:
    // Unreal's `LowLevelTasks::FScheduler::Get()` after `using namespace LowLevelTasks;` is the namespace's, not its
    // log category LowLevelTasks::LowLevelTasks), the scope's types including those a macro declares (Eigen's MatrixXd
    // of EIGEN_MAKE_TYPEDEFS, in Blender's slim `MatrixXd::Zero(...)`, which the parse's typeNames lack). With unit, what C++ finds: a declaration this file's translation unit
    // does not see is none (unitDeclares); written qualified, the name would be another file's, which kpp sees, where C++
    // found a global one.
    bool namespaceFinds(const std::string& key, const std::string& name, bool beforeColons = false, bool unit = false) const
    {
      std::vector<std::string> pending{key};
      std::set<std::string> seen{key};
      while (!pending.empty())
      {
        std::string scope = std::move(pending.back());
        pending.pop_back();
        if (auto it = scopeNames->find(scope); it != scopeNames->end() && it->second.count(name) &&
                                               (!beforeColons || scopeNames->count(scope + name + "::") ||
                                                (programNames && programNames->typeNames.count(name)) ||
                                                (scopeTypeNames && typeNamedIn(scope, name))) &&
                                               (!unit || unitDeclares(scope, name)))
          return true;
        if (!usingDeclarationSpaces(scope, name, beforeColons, unit).empty())
          return true;
        if (namespaceDirectives)
          if (auto nominated = namespaceDirectives->find(scope); nominated != namespaceDirectives->end())
            for (const std::string& next : nominated->second)
              if ((!unit || unitReadsDirective(scope, next)) && seen.insert(next).second)
                pending.push_back(next);
        for (std::string& next : inlineNamespacesOf(scope))
          if (seen.insert(next).second)
            pending.push_back(std::move(next));
      }
      return false;
    }
    // The namespaces (ScopeNames keys, "(global)" the global one's) whose `name` a using-declaration in the namespace of the key
    // `scope` declares there ([namespace.udecl] 1): `using LowLevelTasks::ETaskPriority;` in UE::Tasks, whose ETaskPriority
    // `using namespace UE::Tasks;` finds. Until 2026-12-22 such a name stayed bare where the directive went. Not the library's
    // (stdFoundBare). beforeColons and unit: namespaceFinds'; without unit, what kpp sees of every file's: a source file's
    // is private to it.
    std::set<std::string> usingDeclarationSpaces(const std::string& scope, const std::string& name, bool beforeColons, bool unit) const
    {
      std::set<std::string> out;
      if (!usingDeclarationTargets)
        return out;
      auto declared = usingDeclarationTargets->find(scope);
      if (declared == usingDeclarationTargets->end())
        return out;
      for (auto [at, end] = declared->second.equal_range(name); at != end; ++at)
      {
        const UsingDeclarationTarget& target = at->second;
        if (unit ? !unitReads(target.file) : target.file != inputIndex && !(usingDeclarationNames && usingDeclarationNames->count(scope) && usingDeclarationNames->at(scope).count(name)))
          continue;
        const std::string space = usingDeclarationSpace(target, name, *scopeNames);
        if (!space.empty() && (!beforeColons || typeNamedIn(space, name) || scopeNames->count((space == "(global)" ? std::string() : space) + name + "::")))
          out.insert(space);
      }
      return out;
    }
    // The inline namespaces of the namespace of the ScopeNames key, and theirs: their names are its own too
    // ([namespace.def.general] 8). OpenImageIO's ImageSpec is OpenImageIO::v3_1's, which `using namespace OIIO;` finds.
    std::vector<std::string> inlineNamespacesOf(const std::string& scope) const
    {
      std::vector<std::string> out;
      if (inlineNamespaces)
        for (auto it = inlineNamespaces->upper_bound(scope); it != inlineNamespaces->end() && it->compare(0, scope.size(), scope) == 0; ++it)
          if (inlineBetween(scope, *it))
            out.push_back(*it);
      return out;
    }
    void noteOperator(uint32_t op, uint32_t token)
    {
      if (token < toks.size())
        operatorsUsed[op].push_back(toks[token].offset);
    }
    // Whether the code that finds the names of the using-directive r writes an operator that calls a function of op's name:
    // op itself, or a comparison that C++20 rewrites to it ([over.match.oper] 3.4).
    bool usesOperatorIn(P op, const DirectiveRange& r) const
    {
      auto used = [&](P written)
      {
        auto at = operatorsUsed.find(uint32_t(written));
        return at != operatorsUsed.end() && std::any_of(at->second.begin(), at->second.end(), [&](uint32_t offset)
        {
          return std::any_of(directiveRanges.begin(), directiveRanges.end(), [&](const DirectiveRange& d)
                             { return d.removed && d.directive == r.directive && d.begin <= offset && offset < d.end; });
        });
      };
      if (op == P::Spaceship)
        return used(op) || used(P::Less) || used(P::Greater) || used(P::LessEq) || used(P::GreaterEq);
      return used(op) || (op == P::EqEq && used(P::NotEq));
    }
    // A ScopeNames key without the names of the inline namespaces in it, whose members are the ones' around them too.
    std::string withoutInlineNamespaces(const std::string& key) const
    {
      std::string out;
      for (size_t at = 0, end; (end = key.find("::", at)) != std::string::npos; at = end + 2)
        if (!inlineNamespaces || !inlineNamespaces->count(key.substr(0, end + 2)))
          out += key.substr(at, end + 2 - at);
      return out;
    }
    // Whether an argument of a parameter of type t brings the functions of the namespace (withoutInlineNamespaces) to a call
    // ([basic.lookup.argdep] 3), where it is of that type: a class or an enumeration there, or an instance of a class template
    // given one, through pointers, references and arrays, or a class derived from one there.
    bool bringsNamespace(const Type* t, const std::string& space, int depth = 0) const
    {
      for (; t && depth < 16; ++depth)
        switch (t->kind)
        {
          case NodeKind::ConstType: t = static_cast<const ConstType*>(t)->inner; break;
          case NodeKind::LRefType: t = static_cast<const LRefType*>(t)->referenced; break;
          case NodeKind::RRefType: t = static_cast<const RRefType*>(t)->referenced; break;
          case NodeKind::PointerType: t = static_cast<const PointerType*>(t)->pointee; break;
          case NodeKind::ArrayType: t = static_cast<const ArrayType*>(t)->element; break;
          case NodeKind::NamedType:
          {
            for (const NamePart& part : static_cast<const NamedType*>(t)->name.parts)
              for (Node* argument : part.templateArgs)
                if (argument && uint8_t(argument->kind) < uint8_t(NodeKind::NameExpr) && bringsNamespace(static_cast<const Type*>(argument), space, depth + 1))
                  return true;
            const Decl* d = namedTypeDecl(t);
            if (!d || (d->kind != NodeKind::ClassDecl && d->kind != NodeKind::EnumDecl))
              return false;
            std::string key;
            for (const std::string& name : namespaceNamesAround(d, symbols))
              key = namespaceKey(key, name);
            if (withoutInlineNamespaces(key) == space)
              return true;
            if (d->kind == NodeKind::ClassDecl)
              for (const ClassDecl::Base& base : static_cast<const ClassDecl*>(d)->bases)
                if (bringsNamespace(base.type, space, depth + 1))
                  return true;
            return false;
          }
          default: return false;
        }
      return false;
    }
    // The namespaces' operators that code after the source file's using-directive r, which goes, finds by it alone
    // ([over.match.oper] 3.2, [namespace.udir]), each as a using-declaration names it (`gpu::shader::operator<<`): one that
    // this file's translation unit declares in the namespace that the directive names, or in one that namespaceFinds looks
    // through from there, that no argument of its parameters' types brings (bringsNamespace), whose operator the code that
    // the directive reaches writes, and that no namespace between it and the one around both hides. A name that the
    // directive finds is written qualified, an operator in an expression cannot be. With them those of the one around both,
    // which the using-declaration would hide. Until 2026-12-24 none: Blender's gpu_codegen.cc, whose `using namespace
    // blender::gpu::shader;` finds the operator<< of a GPUType, printed the enumeration's number, silently.
    std::vector<std::string> operatorsOfDirective(const DirectiveRange& r) const
    {
      std::vector<std::string> out;
      if (!namespaceOperators)
        return out;
      auto declared = [&](const std::string& space, auto&& each)
      {
        if (auto fs = namespaceOperators->find(space); fs != namespaceOperators->end())
          for (const FunctionDecl* f : fs->second)
            if (unitHas(f))
              each(f, P(f->name.last().opToken));
      };
      auto alone = [&](const FunctionDecl* f, const std::string& space)
      {
        return std::none_of(f->params.begin(), f->params.end(), [&](const Decl* p)
                            { return p && p->kind == NodeKind::ParamDecl && bringsNamespace(static_cast<const ParamDecl*>(p)->type, space); });
      };
      auto add = [&](const std::string& space, P op)
      {
        std::string name = writtenAt(space, r.begin) + "operator" + std::string(punctuatorSpelling(op));
        if (std::find(out.begin(), out.end(), name) == out.end())
          out.push_back(std::move(name));
      };
      const std::string around = namespaceAround(r.begin);
      std::vector<std::string> pending{r.key};
      std::set<std::string> seen{r.key};
      while (!pending.empty())
      {
        const std::string scope = std::move(pending.back());
        pending.pop_back();
        const std::string space = withoutInlineNamespaces(scope);
        declared(scope, [&](const FunctionDecl* f, P op)
        {
          // (`!=` is written through the ==, which kpp has alone; a member's operators are none of a namespace's)
          if (op == P::NotEq || op == P::Assign || uint32_t(op) == 0 || uint32_t(op) >= uint32_t(P::Count) || !usesOperatorIn(op, r) || !alone(f, space))
            return;
          bool hidden = false;
          for (std::string nearer = around; nearer.size() > r.at.size() && !hidden; nearer = keyAround(nearer))
            declared(nearer, [&](const FunctionDecl*, P own) { hidden = hidden || own == op; });
          if (hidden)
            return;
          add(space, op);
          if (around != r.at)
            declared(r.at, [&](const FunctionDecl* beside, P own)
            {
              if (own == op && alone(beside, withoutInlineNamespaces(r.at)))
                add(r.at.empty() ? "::" : r.at, op);
            });
        });
        if (namespaceDirectives)
          if (auto nominated = namespaceDirectives->find(scope); nominated != namespaceDirectives->end())
            for (const std::string& next : nominated->second)
              if (seen.insert(next).second)
                pending.push_back(next);
        for (std::string& next : inlineNamespacesOf(scope))
          if (seen.insert(next).second)
            pending.push_back(std::move(next));
      }
      return out;
    }
    // Whether this file's translation unit, the file and the headers it includes, directly or not, declares `name` in
    // the scope of the namespace of the ScopeNames key `space`; true where that is not known. A header's holds the
    // files every translation unit that reads it reads in full before it too (readBeforeInEveryUnit).
    bool unitDeclares(const std::string& space, const std::string& name) const
    {
      if (!namespaceNameFiles || !includedInputs || inputIndex >= includedInputs->size())
        return true;
      auto files = namespaceNameFiles->find(space + name);
      return files == namespaceNameFiles->end() || std::any_of(files->second.begin(), files->second.end(), [&](uint32_t file) { return unitReads(file); });
    }
    // Whether this file's translation unit (unitDeclares) has the input of that index; true where that is not known.
    bool unitReads(uint32_t file) const
    {
      if (!includedInputs || inputIndex >= includedInputs->size())
        return true;
      if (unitFiles.empty())
        unitFiles = unitFilesOf(inputIndex, *includedInputs, readBeforeInEveryUnit);
      return file < unitFiles.size() && unitFiles[file];
    }
    // The names of the namespaces this file opens that it alone declares there, where a scope around the namespace has one of
    // the name too: by the name, each namespace (its ScopeNames key) with where the name's scope begins in the file, at its
    // first declaration, an alias's and a typedef's after it ([basic.scope.pdecl]). (Of a source file, no other file of its
    // translation unit declares the name there; of a header, none of the program.)
    struct LaterName
    {
      std::string space;
      uint32_t from;
    };
    const std::map<std::string, std::vector<LaterName>>& laterNames() const
    {
      if (namesDeclaredLater)
        return *namesDeclaredLater;
      namesDeclaredLater.emplace();
      if (in.c || !in.parsed || !namespaceNameFiles || !scopeNames || !includedInputs || inputIndex >= includedInputs->size())
        return *namesDeclaredLater;
      const bool header = isHeader();
      auto elsewhere = [&](const std::string& space, const std::string& name) // (or not known)
      {
        auto files = namespaceNameFiles->find(space + name);
        return files == namespaceNameFiles->end() ||
               std::any_of(files->second.begin(), files->second.end(), [&](uint32_t file) { return file != inputIndex && (header || unitReads(file)); });
      };
      auto around = [&](const std::string& space, const std::string& name)
      {
        for (std::string scope = space; !scope.empty();)
        {
          size_t cut = scope.size() < 3 ? std::string::npos : scope.rfind("::", scope.size() - 3);
          scope = cut == std::string::npos ? std::string() : scope.substr(0, cut + 2);
          if (scope.empty() ? globalNamed(name) || (globalFunctionFiles && globalFunctionFiles->count(name)) : scopeNamed(scope, name))
            return true;
        }
        return false;
      };
      std::set<std::string> seen; // (a namespace's key and a name)
      auto collect = [&](auto& self, NamespaceDecl* n, const std::string& prefix) -> void
      {
        const std::string own = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
        const std::string space = namespaceKey(prefix, own);
        for (Decl* d : n->decls)
        {
          if (d->kind == NodeKind::NamespaceDecl)
          {
            self(self, static_cast<NamespaceDecl*>(d), space);
            continue;
          }
          ScopeNames names;
          collectScopeNames(Span<Decl*>{&d, 1}, space, symbols, names, nullptr, nullptr, n);
          auto declared = names.find(space);
          if (declared == names.end() || d->token >= toks.size())
            continue;
          const bool alias = d->kind == NodeKind::UsingAliasDecl || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef));
          const uint32_t from = alias && d->endToken > d->token && d->endToken <= toks.size() ? endOffset(d->endToken - 1) : toks[d->token].offset;
          for (const std::string& name : declared->second)
            if (seen.insert(space + name).second && !elsewhere(space, name) && around(space, name))
              (*namesDeclaredLater)[name].push_back({space, from});
        }
      };
      for (Decl* d : in.parsed->decls)
        if (d->kind == NodeKind::NamespaceDecl)
          collect(collect, static_cast<NamespaceDecl*>(d), "");
      return *namesDeclaredLater;
    }
    mutable std::optional<std::map<std::string, std::vector<LaterName>>> namesDeclaredLater;
    // Whether the program declares `name` in the scope of the ScopeNames key.
    bool scopeNamed(const std::string& key, const std::string& name) const
    {
      auto it = scopeNames->find(key);
      return it != scopeNames->end() && it->second.count(name);
    }
    // Whether the namespace of the ScopeNames key declares `name` only after offset, further down in this file, so that C++
    // finds what a scope around the namespace has there ([basic.lookup.unqual] 1), and kpp, whose declarations have no
    // order, the namespace's. Blender's node_shader_tex_checker.cc has its functions use DNA's `struct NodeTexChecker` and
    // then declares a class NodeTexChecker of its own in their namespace.
    bool declaredLaterHere(const std::string& space, const std::string& name, uint32_t offset) const
    {
      const auto& later = laterNames();
      auto it = later.find(name);
      return it != later.end() &&
             std::any_of(it->second.begin(), it->second.end(), [&](const LaterName& l) { return l.space == space && offset < l.from; });
    }
    // The names in the type of a class's or a namespace's alias or typedef that are its own name, `using Handle = Handle;`,
    // `typedef Node::Child Node;`, by the offset of each: there the alias is not declared yet ([basic.scope.pdecl] 3), so that
    // C++ finds what its class inherits, what a using-directive finds or what is declared further out, as kpp does. The scope
    // that declares it (its ScopeNames key). Until 2026-12-22 such a type was written `::Handle`, whatever C++ found: another
    // class, silently, where a global one of the name is beside it. (A block's alias is a local from its end on:
    // localTypeNames, localNames; a local class's has no ScopeNames key.)
    std::unordered_map<uint32_t, std::string> aliasesOfTheirNames;
    std::unordered_set<uint32_t> localClassAliases; // the first tokens of the aliases and typedefs that local classes declare
    void collectAliasOfItsName(const Decl* d)
    {
      const bool alias = d->kind == NodeKind::UsingAliasDecl;
      if (!alias && !(d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef) && !static_cast<const VariableDecl*>(d)->name.empty()))
        return;
      const uint32_t symbol = alias ? static_cast<const UsingAliasDecl*>(d)->name : static_cast<const VariableDecl*>(d)->name.last().symbol;
      Type* type = alias ? static_cast<const UsingAliasDecl*>(d)->type : static_cast<const VariableDecl*>(d)->type;
      if (symbol == UINT32_MAX || !type || d->token >= toks.size() || localClassAliases.count(d->token))
        return;
      const std::string name(symbols.name(symbol));
      forEachNode(type, [&](Node* n)
      {
        const QualifiedName* named = n->kind == NodeKind::NamedType && !static_cast<NamedType*>(n)->elaborated ? &static_cast<NamedType*>(n)->name
                                     : n->kind == NodeKind::NameExpr                                          ? &static_cast<NameExpr*>(n)->name
                                                                                                              : nullptr;
        if (!named || named->empty() || named->global || named->typeQualifier || named->parts[0].symbol != symbol || n->token >= toks.size() ||
            spelling(n->token) != name)
          return;
        const uint32_t offset = toks[n->token].offset, begin = toks[d->token].offset;
        const uint32_t end = d->endToken > d->token && d->endToken <= toks.size() ? endOffset(d->endToken - 1) : begin;
        for (const auto* locals : {&localNames, &localTypeNames})
          if (auto l = locals->find(name); l != locals->end())
            if (std::any_of(l->second.begin(), l->second.end(), [&](const auto& range) { return begin <= range.first && range.first <= end; }))
              return;
        std::string scope;
        for (const ScopeRange& r : scopeRanges)
          if (r.begin <= offset && offset < r.end && r.key.size() > scope.size())
            scope = r.key;
        aliasesOfTheirNames.emplace(offset, std::move(scope));
      });
    }
    // Whether the name at offset is that of the alias in whose type it is, which the scope of the ScopeNames key declares, and
    // that scope has no other declaration of the name: none that a class inherits.
    bool ownAliasOf(uint32_t offset, const std::string& key, const std::string& name) const
    {
      auto own = aliasesOfTheirNames.find(offset);
      return own != aliasesOfTheirNames.end() && own->second == key && !(declaredAndInherited && declaredAndInherited->count(key + name));
    }
    // Whether an unqualified `name` written at offset finds a declaration of the program before a
    // global one: a local or parameter of the function around it declared before, or a member of
    // a namespace or class around it (an out-of-line member's class, `void
    // DeferredTestReporter::f()` with that class UnitTest's through a directive, among them). With
    // unit, as C++ finds it, before the name it would write qualified: a namespace's declaration only
    // where this file's translation unit declares it (unitDeclares), as kpp sees every file's and C++
    // its translation unit's. Blender's path_templates.cc declares a Token in an unnamed namespace of
    // namespace blender, and gpu_shader_preprocessor.cc, which never includes it, finds lexit's Token
    // through `using namespace lexit;` in blender::gpu; animrig's evaluation_internal.hh declares a
    // `blender::Layer` that the grease pencil UI's files never include, whose `using namespace
    // blender::bke::greasepencil;` finds bke's Layer (where one translation unit has both, C++ finds
    // the directive's beside it as ambiguous). Without unit, as kpp finds it, before a name it would
    // write `::`: every file's. With `at`, the level a directive's names are found at, before a global
    // one there: a namespace around that level is no closer (metadata's float3 in blender::gpu::shader,
    // not blender's). Before `::` (beforeColons) only what is a namespace or a type ([basic.lookup.qual] 1): the
    // `metadata::Source &metadata;` of a class of Blender's shader tool names blender::gpu::shader::metadata, which a
    // using-directive finds, and until 2026-12-22 its own member hid the namespace, left as written, a type kpp did not know.
    // With inside, the declarations of the level `at` itself are none.
    bool declaredCloser(const std::string& name, uint32_t offset, const std::string& at = std::string(), bool unit = false, bool beforeColons = false,
                        bool inside = false) const
    {
      for (const auto* locals : {&localNames, &localTypeNames, &closerEnumerators, &localClassMembers, &friendNames})
        if (auto l = locals->find(name); l != locals->end() && (!beforeColons || locals == &localTypeNames || locals == &localClassMembers))
          for (auto [declared, end] : l->second)
            if (declared <= offset && offset < end)
              return true;
      if (!scopeNames)
        return false;
      for (const ScopeRange& r : scopeRanges)
        if (r.begin <= offset && offset < r.end && r.key.compare(0, at.size(), at) == 0 && (!inside || r.key.size() > at.size()))
        {
          auto it = scopeNames->find(r.key);
          if (it != scopeNames->end() && it->second.count(name) && (!unit || unitDeclares(r.key, name)) && (!beforeColons || typeNamedIn(r.key, name)) &&
              !ownAliasOf(offset, r.key, name))
            return true;
          for (const std::string& key : inlineNamespacesOf(r.key))
            if (auto own = scopeNames->find(key); own != scopeNames->end() && own->second.count(name) && (!unit || unitDeclares(key, name)) &&
                                                  (!beforeColons || typeNamedIn(key, name)))
              return true;
          // (Not the class's own name, which its qualified declarator name is written with: the
          // class it names is the directive's namespace's either way. A longer name is not it:
          // `FEdgeSplitInfo`, FDynamicMesh3's alias, in `EMeshResult FDynamicMesh3::SplitEdge(int eab,
          // FEdgeSplitInfo& SplitInfo)`, beside UE::Geometry's own FEdgeSplitInfo, Unreal's GeometryCore.)
          std::string own = name + "::";
          bool ownName = r.key.size() >= own.size() && r.key.compare(r.key.size() - own.size(), own.size(), own) == 0 &&
                         (r.key.size() == own.size() ||
                          (r.key.size() >= own.size() + 2 && r.key.compare(r.key.size() - own.size() - 2, 2, "::") == 0));
          if (it == scopeNames->end() && !ownName)
            for (const DirectiveRange& d : directiveRanges)
              if (d.begin <= offset && offset < d.end)
                if (auto via = scopeNames->find(d.key + r.key); via != scopeNames->end() && via->second.count(name) && (!beforeColons || typeNamedIn(d.key + r.key, name)))
                  return true;
        }
      return false;
    }
    // Whether `name` written at offset names a value, not a type: a local or parameter in scope there, or a name the
    // program declares or uses as a value and never as a type (ProgramNames).
    bool valueNamedAt(const std::string& name, uint32_t offset) const
    {
      if (auto l = localNames.find(name); l != localNames.end())
        for (auto [declared, end] : l->second)
          if (declared <= offset && offset < end)
            return true;
      return programNames && programNames->valueNames.count(name) && !programNames->typeNames.count(name);
    }
    // Whether an unqualified `name` written at offset finds a declaration of the program before the
    // global (library) one: a namespace's or class's member, a member of a namespace a
    // using-directive names (as ambiguous: the library's needs `::` as well), or a local or
    // parameter of the function around it declared before (`Layer::const_iterator next = std::next(current);`, whose
    // initializer sees the variable being declared). unit: declaredCloser's, and a header's directive too (readDirectiveFinding).
    bool shadowedAt(const std::string& name, uint32_t offset, bool unit = false) const
    {
      return declaredCloser(name, offset, std::string(), unit) ||
             (scopeNames && (directiveFinding(name, offset, false, unit) || (unit && readDirectiveFinding(name, offset))));
    }
    // Whether the program declares `name` as a namespace or a type in the scope of the ScopeNames key, as a name before
    // `::` finds ([basic.lookup.qual] 1); true where that is not known.
    bool typeNamedIn(const std::string& key, const std::string& name) const
    {
      if (!scopeTypeNames)
        return true;
      auto it = scopeTypeNames->find(key);
      return it != scopeTypeNames->end() && it->second.count(name);
    }
    // Whether an unqualified `name` of one of this file's renamed aliases (fileAliasRenames), written at offset, finds
    // another declaration first: the innermost class or namespace around it that declares the name is none that the
    // file declares the alias in (fileAliasScopes). There the name is that declaration's, and stays: Unreal's
    // PluginManager.cpp declares `using FDiscoveredPluginMap = TMap<...>;` in its namespace DiscoveredPluginMapUtils,
    // and its member functions of FPluginManager name FPluginManager's own FDiscoveredPluginMap. A class's own name in
    // it is not such a declaration: it is the class that the alias of its name names (lz4.h's `typedef struct
    // LZ4_stream_t_internal LZ4_stream_t_internal;` before the struct's definition, which names itself in it). Nor is a
    // namespace's declaration that this file's translation unit does not see (unitDeclares), nor, before `::`
    // (beforeColons), one that is no namespace or type ([basic.lookup.qual] 1): Blender's object_bake_simulation.cc
    // names its `namespace bake = bke::bake;` of namespace blender in `namespace ed::object::bake_simulation {`, a block
    // of blender::ed::object too, where object_bake_api.cc declares a function bake.
    bool fileAliasHiddenAt(const std::string& name, uint32_t offset, bool beforeColons = false) const
    {
      auto scopes = fileAliasScopes.find(name);
      if (scopes == fileAliasScopes.end() || !scopeNames)
        return false;
      // (a function's own type or a template's type parameter; a local or a parameter too, but not before `::`, where only a
      // namespace or a type is found ([basic.lookup.qual] 1): Blender's MOD_nodes.cc names its `namespace bake = bke::bake;`
      // as `bake::SimulationNodeCache` beside a local `NodesModifierBake &bake`)
      for (const auto* locals : {&localNames, &localTypeNames})
        if (auto l = locals->find(name); l != locals->end() && (locals == &localTypeNames || !beforeColons))
          for (auto [declared, end] : l->second)
            if (declared <= offset && offset < end)
              return true;
      const std::string own = name + "::";
      const ScopeRange* innermost = nullptr;
      for (const ScopeRange& r : scopeRanges)
      {
        bool ownName = r.key.size() >= own.size() && r.key.compare(r.key.size() - own.size(), own.size(), own) == 0 &&
                       (r.key.size() == own.size() ||
                        (r.key.size() >= own.size() + 2 && r.key.compare(r.key.size() - own.size() - 2, 2, "::") == 0));
        if (!ownName && r.begin <= offset && offset < r.end && (!innermost || r.key.size() > innermost->key.size()))
          if (auto it = scopeNames->find(r.key); it != scopeNames->end() && it->second.count(name))
            if (scopes->second.count(r.key) || (unitDeclares(r.key, name) && (!beforeColons || typeNamedIn(r.key, name))))
              innermost = &r;
      }
      return innermost && !scopes->second.count(innermost->key);
    }
    // The new name of the one of this file's renamed aliases (fileAliasRenames) that `name` is behind `qualifier`, a
    // namespace's name as written at offset (namespaceNamedAt; "" for the global one's, `::name`), or null: Unreal's
    // ConsoleSlateDebugger.cpp names its `using TString = TStringBuilder<64>;` of namespace ConsoleSlateDebugger as
    // `ConsoleSlateDebugger::TString`. Until 2026-12-22 it kept its old name there: "not declared", or, silently, the alias
    // of a header that the file does not read.
    const std::string* fileAliasRenamedIn(const std::string& qualifier, const std::string& name, uint32_t offset) const
    {
      auto rename = fileAliasRenames.find(name);
      if (rename == fileAliasRenames.end())
        return nullptr;
      auto scopes = fileAliasScopes.find(name);
      if (scopes == fileAliasScopes.end()) // (a global name)
        return qualifier.empty() ? &rename->second : nullptr;
      // (a namespace that declares none of the name has that of those its using-directives name, [namespace.qual] 2, and an
      // alias of one, `namespace shades = game::tone;`, that of the one it stands for)
      std::vector<std::string> spaces{qualifier.empty() ? "(global)" : namespaceNamedAt(qualifier, offset)};
      for (size_t at = 0; at < spaces.size(); ++at)
      {
        if (scopes->second.count(spaces[at]))
          return &rename->second;
        if (!namespaceDirectives || (namespaceNameFiles && namespaceNameFiles->count(spaces[at] + name)))
          continue;
        if (auto its = namespaceDirectives->find(spaces[at]); its != namespaceDirectives->end())
          for (const std::string& next : its->second)
            if (std::find(spaces.begin(), spaces.end(), next) == spaces.end())
              spaces.push_back(next);
      }
      return nullptr;
    }
    // The namespace's name before the `::` at token colons, as written: "" where it is the global one's, none where what is
    // before it is no plain name (`Holder<int>::`, `decltype(x)::`).
    std::optional<std::string> namespaceWrittenBefore(uint32_t colons) const
    {
      std::string out;
      for (uint32_t k = colons;; k -= 2)
      {
        if (k == 0 || toks[k - 1].getKind() != TokenKind::Identifier)
          return k > 0 && (toks[k - 1].is(P::Greater) || toks[k - 1].is(P::RParen)) ? std::optional<std::string>() : out.empty() ? out : "::" + out;
        out = std::string(spelling(k - 1)) + (out.empty() ? "" : "::") + out;
        if (k < 2 || !toks[k - 2].is(P::ColonColon))
          return out;
      }
    }
    // The function definitions of the file: where each starts and ends, where its body starts, and its qualified name;
    // in C also where its name is (nameFunctionAsWritten).
    struct FunctionRange
    {
      uint32_t begin, end;
      std::string name;
      uint32_t body = 0;
      uint32_t nameOffset = UINT32_MAX;
      // The function's own name, unqualified, as __func__ gives it (ownFunctionName), or none.
      std::optional<std::string> own;
      // A member of a class template, or of a class in one: MSVC's __FUNCTION__ names the instance's arguments
      // (`TestClass<class UnitTestNative>::TestClass`), which the one function of the conversion has none of.
      bool classTemplate = false;
    };
    // Where each lambda's body that a function's holds starts and ends (its braces): a __func__ there is the lambda's
    // call operator's name, not the function's (functionNameText).
    std::vector<std::pair<uint32_t, uint32_t>> lambdaBodies;
    // A template's parameters, each from its own name to the template's end: names closer than a using-directive's
    // and a file's renamed alias (paint_vertex.cc's `template<typename Color, typename Traits> Color vpaint_blend(...)`,
    // whose Traits, its own name included, became the blender::color::Traits that the file's `using namespace
    // blender::color;` finds). A type parameter is a type, a value parameter a variable (localNames).
    void collectTemplateParams(Span<Decl*> decls)
    {
      for (Decl* d : decls)
        if (!d->templateParams.empty() && d->endToken > 0 && d->endToken <= toks.size())
          for (Decl* p : d->templateParams)
            if (auto* tp = static_cast<TemplateParamDecl*>(p); tp->name != UINT32_MAX && p->token < toks.size())
              (tp->isType ? localTypeNames : localNames)[std::string(symbols.name(tp->name))].push_back({toks[p->token].offset, endOffset(d->endToken - 1)});
    }
    // around: the namespace's block or the class whose declarations they are (null at the file's top).
    void collectLocals(Span<Decl*> decls, const std::string& prefix = "", bool classTemplate = false, const Decl* around = nullptr)
    {
      collectTemplateParams(decls);
      for (Decl* d : decls)
        if (d->kind == NodeKind::NamespaceDecl)
        {
          auto* n = static_cast<NamespaceDecl*>(d);
          std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
          collectLocals(n->decls, name.empty() ? prefix : prefix + name + "::", classTemplate, n);
        }
        else if (d->kind == NodeKind::ClassDecl)
        {
          auto* c = static_cast<ClassDecl*>(d);
          collectLocals(c->members, c->name.empty() ? prefix : prefix + nameText(c->name, symbols) + "::",
                        classTemplate || !d->templateParams.empty() || namesTemplateArguments(c->name, c->name.parts.size()), c);
        }
        else if (d->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(d)->body && d->endToken > 0 && d->endToken <= toks.size())
        {
          auto* f = static_cast<FunctionDecl*>(d);
          uint32_t end = endOffset(d->endToken - 1);
          uint32_t body = f->body->token < toks.size() ? toks[f->body->token].offset : toks[d->token].offset;
          // (`Buf Algo::abs(const Buf& a) {...}` outside namespace Algo: until 2026-12-22 `abs` of the namespace around
          // it, and the `abs(result, a)` in it std::abs)
          std::string name = definedOutOfItsBlock(f, around) ? global.qualifiedName(f) : prefix + nameText(f->name, symbols);
          functionRanges.push_back({toks[d->token].offset, end, std::move(name), body});
          functionRanges.back().own = ownFunctionName(f);
          functionRanges.back().classTemplate = classTemplate || namesTemplateArguments(f->name, f->name.parts.size() - 1);
          // (C: the name's token, the first of its name before a parenthesis, which a macro may write otherwise)
          if (in.c && f->name.parts.size() == 1)
            for (uint32_t k = d->token; k + 1 < f->body->token && k + 1 < toks.size(); ++k)
              if (toks[k].getKind() == TokenKind::Identifier && toks[k + 1].is(P::LParen) && spelling(k) == functionRanges.back().name)
              {
                functionRanges.back().nameOffset = toks[k].offset;
                break;
              }
          for (Decl* p : f->params)
            if (auto* pd = static_cast<ParamDecl*>(p); pd->name != UINT32_MAX)
              localNames[std::string(symbols.name(pd->name))].push_back({declaredFrom(pd, std::string(symbols.name(pd->name))), end});
          collectLocalsIn(f->body, end);
          // A lambda's parameters and locals, to the end of its body (`double Area;` in a lambda of Unreal's
          // MeshNormals.cpp, which read UE::Geometry's enumerator Area once a removed using-directive's names were
          // qualified: that `Area` is the local, as in C++).
          forEachNode(f->body, [&](Node* n)
          {
            auto* l = n->kind == NodeKind::LambdaExpr ? static_cast<LambdaExpr*>(n) : nullptr;
            if (!l || !l->body || l->body->token >= toks.size() || !toks[l->body->token].is(P::LBrace))
              return;
            uint32_t close = closingBrace(l->body->token);
            if (close == 0)
              return;
            uint32_t lambdaEnd = endOffset(close);
            lambdaBodies.push_back({toks[l->body->token].offset, lambdaEnd});
            for (Decl* p : l->params)
              if (auto* pd = static_cast<ParamDecl*>(p); pd->name != UINT32_MAX)
                localNames[std::string(symbols.name(pd->name))].push_back({declaredFrom(pd, std::string(symbols.name(pd->name))), lambdaEnd});
            // (an init-capture's variable, `[scale = 2.0f]`, in the body and its own name: a renamed alias of the name stays
            // the capture's, `[eval_log = nmd.runtime->eval_log]` beside `namespace eval_log = nodes::eval_log;`)
            for (const LambdaCapture& c : l->captures)
              if (c.init && c.symbol != UINT32_MAX)
              {
                std::vector<std::pair<uint32_t, uint32_t>>& ranges = localNames[std::string(symbols.name(c.symbol))];
                if (c.decl && c.decl->token < toks.size())
                  ranges.push_back({toks[c.decl->token].offset, endOffset(c.decl->token)});
                ranges.push_back({toks[l->body->token].offset, lambdaEnd});
              }
            collectLocalsIn(l->body, lambdaEnd);
          });
        }
    }
    // Where C++ has a variable, typedef or parameter of a function in scope from: its name on ([basic.scope.pdecl] 1), which
    // a type of the same name comes before, `typedef Plain Plain;`, `Other Other;`, and is not it (until 2026-12-22 such a
    // type was taken for the local, left bare where a removed using-directive finds it). The declaration's start where the
    // name is not found in it (a macro writes it).
    uint32_t declaredFrom(const Decl* d, const std::string& name) const
    {
      int depth = 0; // (a parameter's tokens end at the `)` of its list, which its endToken does not tell)
      for (uint32_t k = d->token; k < toks.size() && (d->endToken == 0 || k < d->endToken) && depth >= 0; ++k)
      {
        if (toks[k].is(P::Assign) || toks[k].is(P::Semi) || toks[k].is(P::LBrace))
          break;
        if (toks[k].getKind() == TokenKind::Identifier && spelling(k) == name && declaredNameAt(k))
          return toks[k].offset;
        depth += toks[k].is(P::LParen) ? 1 : toks[k].is(P::RParen) ? -1 : 0;
      }
      return toks[d->token].offset;
    }
    // A declaration among a statement's parts (`if (auto* x = ...)`, a range-for's variable).
    void collectLocal(Node* n, uint32_t end)
    {
      // (a condition's declaration, `if (auto *log = find(object))`, the parse's DeclStmt: until 2026-12-13 none of its
      // names was a local, and a function of the name that a header's using-directive finds was written for its uses,
      // `std::log->ensure_node_warnings(nmd)`)
      if (n && n->kind == NodeKind::DeclStmt)
      {
        for (Decl* d : static_cast<DeclStmt*>(n)->decls)
          collectLocal(d, end);
        return;
      }
      if (n && n->kind == NodeKind::VariableDecl)
      {
        auto* v = static_cast<VariableDecl*>(n);
        if (v->name.parts.size() == 1 && v->name.parts[0].symbol != UINT32_MAX)
        {
          std::string name(symbols.name(v->name.parts[0].symbol));
          localNames[name].push_back({declaredFrom(v, name), end});
        }
        // (a structured binding's names, `auto [min, max] = bounds;`: until 2026-12-13 none, and a function of the name
        // that a using-directive finds was written for each, `auto [lib::math::min, lib::math::max]`)
        for (Expr* binding : v->structuredBindings)
          if (binding && binding->kind == NodeKind::NameExpr && static_cast<NameExpr*>(binding)->name.parts.size() == 1 &&
              static_cast<NameExpr*>(binding)->name.parts[0].symbol != UINT32_MAX)
            localNames[std::string(symbols.name(static_cast<NameExpr*>(binding)->name.parts[0].symbol))].push_back({toks[v->token].offset, end});
        // A local named `_`, which the parser makes unnamed (`_<offset>`), as kpp does.
        for (uint32_t k = v->token; k < v->endToken && k < toks.size() && !toks[k].is(P::Semi); ++k)
          if (toks[k].getKind() == TokenKind::Identifier && spelling(k) == "_")
          {
            underscoreLocals.push_back({toks[v->token].offset, end, k});
            break;
          }
      }
    }
    // C++'s declaration that kpp's grammar reads as a call (design.md 22, "Parenthesised declarators"): a statement's
    // pointer to an array, or reference to one, after a type's plain name, `uint (*tris)[3] = nullptr;`, `Pair (&row)[2]
    // = grid[1];`, which C++ reads as a declaration ([stmt.ambig] 1), and a grammar that does not know the name's kind,
    // kpp's, as a call indexed or assigned to; the parse of the C++ input reads it so too. So: a call whose callee the
    // resolver found a type's name (a class, an enumeration, an alias, a typedef, a template's type parameter) and whose
    // one argument is `*name` or `&name`, followed by `[` or `=`, each operand of a comma after it another declarator of
    // the declaration (Blender's `EDBMSplitElem (*pair_iter)[2], (*pair_array)[2] = nullptr;`). Its names are locals to
    // the function's end (localNames; until 2026-12-13 none, and a namespace's function of the name that a
    // using-directive finds was written for the local, `uint (*geo::tally)[3]`), and the type's name is written after the
    // qualifier of its declaration (declarationTypeQualifiers, absoluteQualifierOf: `::uint (*tris)[3] = nullptr;`),
    // after which kpp's grammar reads a declaration. A number type's name and a local type's need none: kpp's grammar
    // knows them (`f32 (*rows)[4] = grid;`); a template's type parameter has none, and stays a call (an error).
    void noteDeclarationReadAsCall(ExprStmt* s, uint32_t end)
    {
      if (in.c || !s->expr)
        return;
      std::vector<Expr*> operands; // (the comma's operands, in order)
      std::function<void(Expr*)> flatten = [&](Expr* e)
      {
        auto* b = e && e->kind == NodeKind::BinaryExpr ? static_cast<BinaryExpr*>(e) : nullptr;
        if (b && !b->isKeyword && b->op == uint32_t(P::Comma))
        {
          flatten(b->lhs);
          flatten(b->rhs);
        }
        else
          operands.push_back(e);
      };
      flatten(s->expr);
      // (a declarator: an initializer's `=` and the subscripts stripped, then `*name`, `&name`, in parentheses or not)
      auto declarator = [&](Expr* e, bool& followed) -> Expr*
      {
        followed = false;
        if (e && e->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(e)->isKeyword &&
            static_cast<BinaryExpr*>(e)->op == uint32_t(P::Assign))
        {
          e = static_cast<BinaryExpr*>(e)->lhs;
          followed = true;
        }
        while (e && e->kind == NodeKind::IndexExpr && static_cast<IndexExpr*>(e)->args.size() == 1)
        {
          e = static_cast<IndexExpr*>(e)->base;
          followed = true;
        }
        return e;
      };
      auto declaredName = [&](Expr* e, bool pointer) -> NameExpr*
      {
        bool any = false;
        for (;;)
        {
          if (e && e->kind == NodeKind::ParenExpr)
            e = static_cast<ParenExpr*>(e)->inner;
          else if (auto* u = e && e->kind == NodeKind::UnaryExpr ? static_cast<UnaryExpr*>(e) : nullptr;
                   u && !u->isKeyword && !u->postfix && (u->op == uint32_t(P::Star) || u->op == uint32_t(P::Amp)))
          {
            e = u->operand;
            any = true;
          }
          else
            break;
        }
        auto* n = e && e->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(e) : nullptr;
        if (!n || (pointer && !any) || n->name.parts.size() != 1 || n->name.global || n->name.parts[0].hasTemplateArgs ||
            n->name.parts[0].symbol == UINT32_MAX)
          return nullptr;
        return n;
      };
      bool followed = false;
      auto* call = operands.empty() ? nullptr : declarator(operands[0], followed);
      if (!followed || !call || call->kind != NodeKind::CallExpr || static_cast<CallExpr*>(call)->args.size() != 1)
        return;
      auto* callee = static_cast<CallExpr*>(call)->callee;
      auto* type = callee && callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(callee) : nullptr;
      if (!type || type->name.parts.size() != 1 || type->name.global || type->name.parts[0].hasTemplateArgs || !type->resolved ||
          type->token >= toks.size())
        return;
      Decl* d = global.throughUsing(type->resolved);
      if (d && d->kind == NodeKind::FunctionDecl && (d->flags & DF_Constructor))
        d = d->parent; // (a class's name as a call is its constructor's)
      bool isType = d && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl ||
                          (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)) ||
                          (d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isType));
      if (!isType)
        return;
      std::vector<NameExpr*> names;
      if (NameExpr* first = declaredName(static_cast<CallExpr*>(call)->args[0], true))
        names.push_back(first);
      else
        return;
      for (size_t k = 1; k < operands.size(); ++k)
      {
        bool initialized = false;
        NameExpr* n = declaredName(declarator(operands[k], initialized), false);
        if (!n)
          return; // (no declaration's declarator: C++ reads the statement otherwise, which the conversion leaves)
        names.push_back(n);
      }
      for (NameExpr* n : names)
        if (n->token < toks.size())
          localNames[std::string(symbols.name(n->name.parts[0].symbol))].push_back({toks[n->token].offset, end});
      if (d->kind == NodeKind::TemplateParamDecl)
        return;
      std::string qualifier = absoluteQualifierOf(d);
      if (!qualifier.empty() && qualifier.rfind("::std::", 0) != 0 &&
          !(scopedLibraryNames && scopedLibraryNames->count(std::string(spelling(type->token)))))
        declarationTypeQualifiers[type->token] = qualifier;
    }
    // The qualifier that names a declaration's scope from anywhere, as the conversion writes it: "::" for the global
    // namespace's, "::geo::" for namespace geo's, "::geo::Box::" for a member of class Box; "" for a local one (a
    // function's), a class template's member or an unnamed class's, which have none. An unnamed namespace's names are
    // its enclosing one's, as the conversion writes them.
    std::string absoluteQualifierOf(const Decl* d) const
    {
      std::string qualifier;
      for (const Decl* p = d->parent; p; p = p->parent)
        if (p->kind == NodeKind::NamespaceDecl)
        {
          auto* n = static_cast<const NamespaceDecl*>(p);
          std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
          if (!name.empty())
            qualifier.insert(0, name + "::");
        }
        else if (p->kind == NodeKind::ClassDecl)
        {
          auto* c = static_cast<const ClassDecl*>(p);
          if (c->name.empty() || !p->templateParams.empty() || namesTemplateArguments(c->name, c->name.parts.size()))
            return std::string();
          qualifier.insert(0, nameText(c->name, symbols) + "::");
        }
        else
          return std::string();
      return "::" + qualifier;
    }
    // The locals named `_` (where each declaration starts, where its function ends, its name's
    // token): in kpp `_` is an unnamed variable, so one the code reads after all gets a name.
    struct UnderscoreLocal
    {
      uint32_t declared, end, nameToken;
    };
    // `Filesystem::ErrorCode _; Filesystem::RemoveAll(path, _);` (WriteFileGuard): the `_` the call
    // reads is the latest `_` declared before it in the function; both become `ignored`.
    bool nameUnderscoreUse(uint32_t token)
    {
      uint32_t at = toks[token].offset;
      const UnderscoreLocal* found = nullptr;
      for (const UnderscoreLocal& u : underscoreLocals)
        if (u.declared < at && at < u.end && toks[u.nameToken].offset < at && (!found || u.declared > found->declared))
          found = &u;
      if (!found)
        return false;
      replace(at, toks[token].length, "ignored");
      if (namedUnderscores.insert(found->nameToken).second)
        replace(toks[found->nameToken].offset, toks[found->nameToken].length, "ignored");
      counts.add("read `_` locals named");
      return true;
    }
    // An enumerator in closerEnumerators: from the end of its definition (its point of declaration, [basic.scope.pdecl]
    // 3: `Undef = Undef + 1` is the outer Undef's) to end.
    void addCloserEnumerator(const EnumeratorDecl* e, uint32_t end)
    {
      if (e->name == UINT32_MAX || e->token >= toks.size())
        return;
      uint32_t k = e->token + 1;
      for (int depth = 0; k < toks.size(); ++k)
        if (toks[k].is(P::LParen) || toks[k].is(P::LBracket) || toks[k].is(P::LBrace))
          ++depth;
        else if ((toks[k].is(P::RParen) || toks[k].is(P::RBracket) || toks[k].is(P::RBrace)) && depth-- == 0)
          break;
        else if (toks[k].is(P::Comma) && depth == 0)
          break;
      if (k < toks.size() && toks[k].offset < end)
        closerEnumerators[std::string(symbols.name(e->name))].push_back({toks[k].offset, end});
    }
    // closerEnumerators' scoped enumerations (each enumerator in the enumeration's braces) and `using enum Kind;`
    // declarations (Kind's enumerators, every enumeration's of its name: ProgramNames::enumerators, from the declaration to
    // the end of the braces around it, or of the file); a function body's unscoped enumerations are collectLocalsIn's.
    void collectCloserEnumerators(Node* n)
    {
      if (n->kind == NodeKind::EnumDecl)
      {
        auto* e = static_cast<EnumDecl*>(n);
        if (!e->isClass || e->enumerators.empty())
          return;
        uint32_t open = e->token;
        while (open < toks.size() && !toks[open].is(P::LBrace))
          ++open;
        if (uint32_t close = open < toks.size() ? closingBrace(open) : 0; close != 0)
          for (Decl* v : e->enumerators)
            addCloserEnumerator(static_cast<EnumeratorDecl*>(v), toks[close].offset);
        return;
      }
      auto* u = static_cast<UsingNameDecl*>(n);
      if (n->kind != NodeKind::UsingNameDecl || !u->isEnum || u->name.empty() || u->name.last().symbol == UINT32_MAX || !programNames ||
          u->token >= toks.size())
        return;
      auto named = programNames->enumerators.find(std::string(symbols.name(u->name.last().symbol)));
      if (named == programNames->enumerators.end())
        return;
      uint32_t end = uint32_t(in.text.size());
      if (uint32_t open = openingBraceOf(u->token); open != UINT32_MAX)
        if (uint32_t close = closingBrace(open); close != 0)
          end = toks[close].offset;
      for (const std::string& enumerator : named->second)
        closerEnumerators[enumerator].push_back({toks[u->token].offset, end});
    }
    // A local class's members, each in the whole class (localClassMembers), and its member functions' parameters and
    // locals, as collectLocals has a namespace's class's: a name the class or a member function declares is found there
    // before a library name a using-directive or using-declaration finds. Until 2026-12-20 none was, and the members of
    // Blender's shader_tool `struct ArgCount { int start, size; int last() const { return start + size - 1; } };` in a
    // function under `using namespace std;` were written `i32 start, std::size;` and `this->start + std::size - 1`
    // (cppinput a_local_classs_members_are_found_before_a_std_name; 12 errors of kpp's check of Blender).
    void collectLocalClass(ClassDecl* c)
    {
      if (!c->isDefinition || c->token >= toks.size() || c->endToken == 0 || c->endToken > toks.size())
        return;
      std::pair<uint32_t, uint32_t> whole{toks[c->token].offset, endOffset(c->endToken - 1)};
      for (Decl* m : c->members)
      {
        const QualifiedName* name = m->kind == NodeKind::VariableDecl   ? &static_cast<VariableDecl*>(m)->name
                                    : m->kind == NodeKind::FunctionDecl ? &static_cast<FunctionDecl*>(m)->name
                                                                        : nullptr;
        if (name && name->parts.size() == 1 && name->parts[0].symbol != UINT32_MAX && name->parts[0].special == 0)
          localClassMembers[std::string(symbols.name(name->parts[0].symbol))].push_back(whole);
        if (m->kind == NodeKind::ClassDecl)
          collectLocalClass(static_cast<ClassDecl*>(m));
        if (m->kind == NodeKind::UsingAliasDecl || (m->kind == NodeKind::VariableDecl && (m->flags & DF_Typedef)))
          localClassAliases.insert(m->token);
        auto* f = m->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(m) : nullptr;
        if (!f || !f->body || m->endToken == 0 || m->endToken > toks.size())
          continue;
        uint32_t end = endOffset(m->endToken - 1);
        for (Decl* p : f->params)
          if (auto* pd = static_cast<ParamDecl*>(p); pd->name != UINT32_MAX)
            localNames[std::string(symbols.name(pd->name))].push_back({declaredFrom(pd, std::string(symbols.name(pd->name))), end});
        collectLocalsIn(f->body, end);
      }
    }
    // The locals that statement s declares, those of its own scope to end: to the `}` of a block, and the names that the head of
    // an `if`, a loop or a `switch` declares to that statement's end. Until 2026-12-23 every one of a function was to the
    // function's end, so that after `if (auto pair = first(list)) {...}` a `pair<int, int> made(1, 2);` of `using namespace std;`
    // stayed bare, which kpp does not find.
    void collectLocalsIn(Stmt* s, uint32_t end)
    {
      if (!s)
        return;
      auto startOf = [&](Stmt* next) { return next && next->token < toks.size() ? std::min(end, uint32_t(toks[next->token].offset)) : end; };
      switch (s->kind)
      {
        case NodeKind::BlockStmt:
        {
          // (a local class, enumeration or alias to its block's end: processor.cc's `struct Type { size_t size; size_t
          // alignment; };`, whose function's `Type type_info{16, 16};` is the local class, beside the `Type` that the
          // file's `using namespace metadata;` finds)
          uint32_t blockEnd = end;
          if (s->token < toks.size() && toks[s->token].is(P::LBrace))
            if (uint32_t close = closingBrace(s->token); close != 0)
              blockEnd = std::min(end, endOffset(close));
          const Span<Stmt*> stmts = static_cast<BlockStmt*>(s)->stmts;
          for (size_t i = 0; i < stmts.size(); ++i)
          {
            Stmt* inner = stmts[i];
            if (inner && inner->kind == NodeKind::DeclStmt)
              for (Decl* d : static_cast<DeclStmt*>(inner)->decls)
              {
                const QualifiedName* type = d->kind == NodeKind::ClassDecl  ? &static_cast<ClassDecl*>(d)->name
                                            : d->kind == NodeKind::EnumDecl ? &static_cast<EnumDecl*>(d)->name
                                                                            : nullptr;
                uint32_t symbol = type && type->parts.size() == 1 ? type->parts[0].symbol
                                  : d->kind == NodeKind::UsingAliasDecl ? static_cast<UsingAliasDecl*>(d)->name
                                                                        : UINT32_MAX;
                // (an alias from its end on, after its type ([basic.scope.pdecl] 3): blenlib's `using AngleFraction =
                // AngleFraction<T>;` in a test names the class template that the file's using-directive finds; until
                // 2026-12-22 the type's name was taken for the alias, left bare, and kpp did not find it)
                if (symbol != UINT32_MAX && d->token < toks.size())
                  localTypeNames[std::string(symbols.name(symbol))].push_back(
                    {d->kind == NodeKind::UsingAliasDecl && d->endToken > d->token && d->endToken <= toks.size() ? endOffset(d->endToken - 1) : toks[d->token].offset,
                     blockEnd});
                if (d->kind == NodeKind::EnumDecl && !static_cast<EnumDecl*>(d)->isClass)
                  for (Decl* v : static_cast<EnumDecl*>(d)->enumerators)
                    addCloserEnumerator(static_cast<EnumeratorDecl*>(v), blockEnd);
                if (d->kind == NodeKind::ClassDecl)
                  collectLocalClass(static_cast<ClassDecl*>(d));
              }
            const bool ofBlock = inner && (inner->kind == NodeKind::DeclStmt || inner->kind == NodeKind::ExprStmt);
            collectLocalsIn(inner, std::min(blockEnd, ofBlock || i + 1 == stmts.size() ? blockEnd : startOf(stmts[i + 1])));
          }
          break;
        }
        case NodeKind::DeclStmt:
          for (Decl* d : static_cast<DeclStmt*>(s)->decls)
            collectLocal(d, end);
          break;
        case NodeKind::ExprStmt: noteDeclarationReadAsCall(static_cast<ExprStmt*>(s), end); break;
        case NodeKind::IfStmt:
        {
          auto* i = static_cast<IfStmt*>(s);
          collectLocalsIn(i->init, end);
          collectLocal(i->cond, end);
          collectLocalsIn(i->then, startOf(i->else_));
          collectLocalsIn(i->else_, end);
          break;
        }
        case NodeKind::ForStmt:
        {
          auto* f = static_cast<ForStmt*>(s);
          collectLocalsIn(f->init, end);
          collectLocal(f->cond, end);
          collectLocalsIn(f->body, end);
          break;
        }
        case NodeKind::RangeForStmt:
        {
          auto* f = static_cast<RangeForStmt*>(s);
          collectLocal(f->var, end);
          collectLocalsIn(f->body, end);
          break;
        }
        case NodeKind::WhileStmt:
          collectLocal(static_cast<WhileStmt*>(s)->cond, end);
          collectLocalsIn(static_cast<WhileStmt*>(s)->body, end);
          break;
        case NodeKind::DoStmt: collectLocalsIn(static_cast<DoStmt*>(s)->body, end); break;
        case NodeKind::SwitchStmt:
        {
          auto* sw = static_cast<SwitchStmt*>(s);
          collectLocalsIn(sw->init, end);
          collectLocal(sw->cond, end);
          collectLocalsIn(sw->body, end);
          break;
        }
        case NodeKind::TryStmt:
        {
          auto* t = static_cast<TryStmt*>(s);
          collectLocalsIn(t->body, end);
          for (const TryStmt::Handler& h : t->handlers)
            collectLocalsIn(h.body, end);
          break;
        }
        default: break;
      }
    }
    struct LocalMacro
    {
      std::vector<std::string> params;
      std::string body;
      uint32_t from = 0, to = UINT32_MAX; // the text where this definition holds: from its #define to an #undef or the next #define
      bool system = false;                // (C: a system header's, systemMacros)
      std::string name;                   // its name; another name for a macro (`#define setobj2s setobj`) has that macro's
      std::string aliasOf;                // (and which name that is: the macro that holds where this one is used, localMacroAt)
      // (GoogleTest's: it hands its arguments on to macros of its own, which paste and stringize them with the macros in
      // them written out, C11 6.10.3.1)
      bool handsOn = false;
    };
    // The game's release_assert (Util/ReleaseAssert.hpp), `do { if (!(value)) F(__FILE__, __LINE__,
    // #value); } while (false)`: kpp's own release_assert statement, which takes the file, the line
    // and the expression's text itself (design.md section 2), so its uses stay as written and are no
    // macro expansions. Its definition becomes the hook a failure calls, kpp_assert_failed, calling
    // F as the macro did. Returns F, or nothing when the macro is not of that form (then it is
    // expanded as any other).
    static std::optional<std::string> kppReleaseAssert(const std::string& name, const std::vector<std::string>& params, const std::string& body)
    {
      if (name != "release_assert" || params.size() != 1)
        return std::nullopt;
      std::string text;
      for (char c : body)
        if (!isspace((unsigned char)c) && c != '\\')
          text += c;
      const std::string& value = params[0];
      std::string head = "do{if(!(" + value + "))", tail = "(__FILE__,__LINE__,#" + value + ");}while(";
      if (text.compare(0, head.size(), head) != 0)
        return std::nullopt;
      size_t call = text.find('(', head.size());
      if (call == std::string::npos || call == head.size())
        return std::nullopt;
      std::string failure = text.substr(head.size(), call - head.size());
      for (char c : failure)
        if (!isIdentChar(c) && c != ':')
          return std::nullopt;
      std::string rest = text.substr(call);
      if (rest != tail + "false)" && rest != tail + "0)")
        return std::nullopt;
      return failure;
    }
    bool redeclaresScopedName(Decl* d) const
    {
      return scopedLibraryNames && !scopedLibraryNames->empty() && redeclaresScoped(d, symbols, *scopedLibraryNames, in.c);
    }
    // A macro whose uses in the code write its name: this file's constant, or one an interface header
    // made. (Inside another macro's expansion an interface constant is its value, as the preprocessor
    // rescans: ZSTD_VERSION_STRING stringizes ZSTD_LIB_VERSION's numbers, "1.4.0".)
    bool cNamedConstant(const std::string& name)
    {
      return cOwnConstant(name) || (cScopeConstants && cScopeConstants->count(name) && !isScopeHeader);
    }
    struct SuiteBlock
    {
      std::string name;
      uint32_t open = 0, close = 0;
    };
    // The `}` token closing the `{` token open (0: none).
    uint32_t closingBrace(uint32_t open) const
    {
      int depth = 0;
      for (uint32_t k = open; k < toks.size(); ++k)
        if (toks[k].is(P::LBrace))
          ++depth;
        else if (toks[k].is(P::RBrace) && --depth == 0)
          return k;
      return 0;
    }
    // Whether name is an iterator type's, whose member types (value_type, ...) the library's
    // IteratorTraits gives: an alias of an iterator (`using ListIterator = ...::const_iterator;`; a
    // Vector's iterator is a pointer, which has no members), or, naming no class or alias of the
    // converted files, a template parameter named as std names iterators (RandomIt, InputIt, Iter).
    bool namesIteratorType(const std::string& name) const
    {
      if (classesByName)
        if (auto found = classesByName->find(name); found != classesByName->end() && !found->second.empty())
        {
          for (Decl* d : found->second)
          {
            Type* aliased = d->kind == NodeKind::UsingAliasDecl ? static_cast<UsingAliasDecl*>(d)->type : nullptr;
            if (!aliased || aliased->kind != NodeKind::NamedType || static_cast<NamedType*>(aliased)->name.empty() ||
                static_cast<NamedType*>(aliased)->name.last().symbol == UINT32_MAX)
              return false;
            std::string last(symbols.name(static_cast<NamedType*>(aliased)->name.last().symbol));
            if (last.size() < 8 || last.compare(last.size() - 8, 8, "iterator") != 0)
              return false;
          }
          return true;
        }
      auto endsWith = [&](std::string_view suffix) { return name.size() >= suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0; };
      return endsWith("It") || endsWith("Iter") || endsWith("Iterator");
    }
    // The type parameters of the iterator classes' templates (a class that declares an iterator_category), each
    // with the tokens of its class: the iterator the class wraps, whose member types are IteratorTraits's
    // (namesIteratorType's, by any name: OpenTTD's AlternatingIterator<Titer>, over a std::span's iterators).
    struct IteratorClassParameter
    {
      uint32_t name, from, to;
    };
    std::vector<IteratorClassParameter> iteratorClassParameters;
    void collectIteratorClassParameters()
    {
      forEachNode(in.parsed->decls, [&](Node* n)
      {
        if (n->kind != NodeKind::ClassDecl || static_cast<ClassDecl*>(n)->templateParams.empty())
          return;
        auto* c = static_cast<ClassDecl*>(n);
        bool iterator = false;
        for (Decl* m : c->members)
        {
          uint32_t name = m->kind == NodeKind::UsingAliasDecl ? static_cast<UsingAliasDecl*>(m)->name
                          : m->kind == NodeKind::VariableDecl && (m->flags & DF_Typedef) && !static_cast<VariableDecl*>(m)->name.empty()
                            ? static_cast<VariableDecl*>(m)->name.last().symbol
                            : UINT32_MAX;
          iterator = iterator || (name != UINT32_MAX && symbols.name(name) == "iterator_category");
        }
        if (iterator)
          for (Decl* p : c->templateParams)
            if (static_cast<TemplateParamDecl*>(p)->isType && !static_cast<TemplateParamDecl*>(p)->isPack)
              iteratorClassParameters.push_back({static_cast<TemplateParamDecl*>(p)->name, c->token, c->endToken});
      });
    }
    // Whether the name at token i is a type parameter of the iterator class around it.
    bool iteratorClassParameterAt(uint32_t i) const
    {
      for (const IteratorClassParameter& p : iteratorClassParameters)
        if (p.from < i && i < p.to && p.name != UINT32_MAX && symbols.name(p.name) == spelling(i))
          return true;
      return false;
    }
    // A fixture test's body (UnitTest++'s TEST_FIXTURE, whose expansion ends with the
    // `Fixture##Name##Helper::Run()` of a class deriving from the fixture): the parse does not see it
    // (a macro's use with a block), so the names it uses of the fixture's members get their `this->`
    // here, which kpp requires (TestArithmeticCombinator's `combinator->setParameters(params);`). From
    // its `{` token to its `}`, the fixture's member names, and the locals declared in it (a name, the
    // token declaring it, the end of its block), which hide members of their names.
    struct FixtureBody
    {
      uint32_t open = 0, close = 0;
      std::set<std::string> members;
      std::vector<std::tuple<std::string, uint32_t, uint32_t>> locals;
    };
    const FixtureBody* fixtureBodyAt(uint32_t token) const
    {
      for (const FixtureBody& b : fixtureBodies)
        if (b.open < token && token < b.close)
          return &b;
      return nullptr;
    }
    static bool isFixtureLocal(const FixtureBody& b, const std::string& name, uint32_t token)
    {
      for (const auto& [local, declared, end] : b.locals)
        if (local == name && declared <= token && token < end)
          return true;
      return false;
    }
    // The body of the fixture test whose expansion is text and whose body begins at token open:
    // its fixture's members (through an alias, and the bases'), and its locals by their declarations.
    void noteFixtureBody(const std::string& expansion, uint32_t open)
    {
      std::string text = expansion;
      while (!text.empty() && isspace((unsigned char)text.back()))
        text.pop_back();
      // (--convert-native-tests: `test Name : Fixture`, `test Name : Fixture(Parameter)`; Catch2's
      // TEST_CASE_METHOD `test kpp_catch_test_mark("name") : Fixture`, its fixture after the name's string)
      size_t markEnd = 0;
      if (text.rfind("test kpp_catch_test_mark(", 0) == 0)
      {
        int depth = 0;
        for (; markEnd < text.size(); ++markEnd)
        {
          if (text[markEnd] == '"')
          {
            for (++markEnd; markEnd < text.size() && text[markEnd] != '"'; ++markEnd)
              markEnd += text[markEnd] == '\\';
          }
          else if (text[markEnd] == '(')
            ++depth;
          else if (text[markEnd] == ')' && --depth == 0)
            break;
        }
      }
      if (classesByName && open < toks.size() && toks[open].is(P::LBrace) && text.rfind("test ", 0) == 0 && text.find(" : ", markEnd) != std::string::npos)
      {
        std::string fixture = text.substr(text.find(" : ", markEnd) + 3);
        fixture = fixture.substr(0, fixture.find('('));
        while (!fixture.empty() && isspace((unsigned char)fixture.back()))
          fixture.pop_back();
        noteFixtureBodyOf(fixture.substr(fixture.rfind(':') == std::string::npos ? 0 : fixture.rfind(':') + 1), open);
        return;
      }
      if (!classesByName || open >= toks.size() || !toks[open].is(P::LBrace) || text.size() < 8 || text.compare(text.size() - 7, 7, "::Run()") != 0)
        return;
      size_t nameEnd = text.size() - 7, nameStart = nameEnd;
      while (nameStart > 0 && isIdentChar(text[nameStart - 1]))
        --nameStart;
      std::string helper = text.substr(nameStart, nameEnd - nameStart);
      size_t at = text.find("class " + helper + " : public ");
      if (helper.empty() || at == std::string::npos)
        return;
      size_t baseStart = at + helper.size() + 16, baseEnd = baseStart;
      while (baseEnd < text.size() && text[baseEnd] != ',' && text[baseEnd] != '{')
        ++baseEnd;
      std::string base = text.substr(baseStart, baseEnd - baseStart);
      while (!base.empty() && isspace((unsigned char)base.back()))
        base.pop_back();
      size_t last = base.rfind(':');
      std::string fixture = last == std::string::npos ? base : base.substr(last + 1);
      while (!fixture.empty() && isspace((unsigned char)fixture.front()))
        fixture.erase(fixture.begin());
      noteFixtureBodyOf(fixture, open);
    }
    // The body from token open of a test of fixture class fixture (by its unqualified name).
    void noteFixtureBodyOf(const std::string& fixture, uint32_t open)
    {
      auto found = classesByName->find(fixture);
      if (found == classesByName->end() || found->second.empty())
        return;
      Decl* cls = found->second.front();
      if (cls->kind == NodeKind::UsingAliasDecl)
      {
        const Ty* aliased = global.typeOfAst(static_cast<UsingAliasDecl*>(cls)->type, cls);
        if (!aliased || !aliased->decl)
          return;
        cls = aliased->decl;
      }
      FixtureBody body;
      body.open = open;
      body.close = closingBrace(open);
      if (body.close == 0)
        return;
      // (A class's constructors are among its members by the class's name, which names a type here:
      // TestAchievements' `AchievementFixture fixture("look-at-my-shiny-rare-armor");`.)
      for (uint32_t symbol : memberNames(cls))
        if (std::string name(symbols.name(symbol)); !classesByName->count(name))
          body.members.insert(name);
      // The locals: a name after a type's last token (a name, `>`, `*`, `&`, `&&`, a type word) and
      // before what a declarator ends with, or the names of a structured binding; each until the end
      // of the block it is declared in.
      static const std::set<std::string_view> typeWords = {"auto", "bool", "char", "short", "int", "long", "float", "double", "signed", "unsigned", "void", "const", "volatile"};
      std::vector<uint32_t> blocks; // the `{` of the blocks open at k
      auto blockEnd = [&](uint32_t from)
      {
        int d = 0;
        for (uint32_t k = from; k <= body.close; ++k)
          if (toks[k].is(P::LBrace))
            ++d;
          else if (toks[k].is(P::RBrace) && --d == 0)
            return k;
        return body.close;
      };
      for (uint32_t k = open; k < body.close; ++k)
      {
        if (toks[k].is(P::LBrace))
          blocks.push_back(k);
        else if (toks[k].is(P::RBrace) && !blocks.empty())
          blocks.pop_back();
        uint32_t end = blocks.empty() ? body.close : blockEnd(blocks.back());
        if (toks[k].is(Kw::auto_) || (toks[k].getKind() == TokenKind::Keyword && spelling(k) == "auto"))
        {
          uint32_t b = k + 1;
          while (b < body.close && (toks[b].is(P::Amp) || toks[b].is(P::AndAnd)))
            ++b;
          if (b < body.close && toks[b].is(P::LBracket))
            for (++b; b < body.close && !toks[b].is(P::RBracket); ++b)
              if (toks[b].getKind() == TokenKind::Identifier)
                body.locals.emplace_back(std::string(spelling(b)), b, end);
        }
        if (toks[k].getKind() != TokenKind::Identifier || k == 0)
          continue;
        const Token& before = toks[k - 1];
        const Token& after = toks[k + 1];
        bool typeBefore = before.getKind() == TokenKind::Identifier || before.is(P::Greater) || before.is(P::Star) || before.is(P::Amp) ||
                          before.is(P::AndAnd) || (before.getKind() == TokenKind::Keyword && typeWords.count(spelling(k - 1)));
        bool declaratorAfter = after.is(P::Assign) || after.is(P::Semi) || after.is(P::LParen) || after.is(P::LBrace) || after.is(P::LBracket) ||
                               after.is(P::Comma) || after.is(P::RParen) || after.is(P::Colon);
        bool qualified = k >= 2 && (toks[k - 2].is(P::Dot) || toks[k - 2].is(P::Arrow) || toks[k - 2].is(P::ColonColon));
        if (typeBefore && declaratorAfter && !(before.getKind() == TokenKind::Identifier && qualified))
          body.locals.emplace_back(std::string(spelling(k)), k, end);
      }
      counts.add("fixture test bodies");
      fixtureBodies.push_back(std::move(body));
    }
    // `#pragma pack` in its forms (MSVC's and clang's): `pack(N)`, `pack()`, `pack(push[, LABEL][, N])`,
    // `pack(pop[, LABEL][, N])`, `pack(show)`. N is 1, 2, 4, 8 or 16. A form not understood is an error, never a
    // layout left natural.
    void notePack(const std::string& rest, uint32_t offset)
    {
      size_t p = rest.find_first_not_of(" \t");
      if (p == std::string::npos || rest.compare(p, 4, "pack") != 0)
        return;
      size_t open = rest.find_first_not_of(" \t", p + 4);
      size_t close = open == std::string::npos ? open : rest.find(')', open);
      if (open == std::string::npos || rest[open] != '(' || close == std::string::npos)
      {
        error(offset, "#pragma" + rest + ": a #pragma pack the conversion does not read (pack(N), pack(push, N), pack(pop), "
                      "with labels; a class under it would be laid out otherwise than C++ lays it out)");
        return;
      }
      std::string args = rest.substr(open + 1, close - open - 1);
      std::vector<std::string> parts;
      for (size_t start = 0; start <= args.size();)
      {
        size_t comma = args.find(',', start);
        std::string part = args.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        size_t a = part.find_first_not_of(" \t"), b = part.find_last_not_of(" \t");
        parts.push_back(a == std::string::npos ? std::string() : part.substr(a, b - a + 1));
        if (comma == std::string::npos)
          break;
        start = comma + 1;
      }
      auto refuse = [&] { error(offset, "#pragma pack(" + args + "): a form of #pragma pack the conversion does not read (pack(N), "
                                        "pack(push, N), pack(pop), with labels; N 1, 2, 4, 8 or 16)"); };
      auto number = [](const std::string& part) { return part == "1" || part == "2" || part == "4" || part == "8" || part == "16"; };
      auto label = [](const std::string& part)
      {
        return !part.empty() && (isalpha((unsigned char)part[0]) || part[0] == '_') &&
               part.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") == std::string::npos;
      };
      int before = pack;
      if (parts.size() == 1 && parts[0].empty())
        pack = 0; // pack(): the default
      else if (parts.size() == 1 && parts[0] == "show")
        return;
      else if (parts.size() == 1 && number(parts[0]))
        pack = atoi(parts[0].c_str());
      else if (parts[0] == "push" || parts[0] == "pop")
      {
        // (after push or pop: a label, a value, or a label and then a value)
        std::string name, value;
        if (parts.size() >= 2 && label(parts[1]))
          name = parts[1];
        size_t valueAt = name.empty() ? 1 : 2;
        if (parts.size() > valueAt)
          value = parts[valueAt];
        if (parts.size() > valueAt + 1 || (parts.size() > valueAt && !number(value)))
          return refuse();
        if (parts[0] == "push")
          packStack.push_back({name, pack});
        else if (!name.empty())
        {
          // (pops to the label's push, that one included; a label not pushed pops nothing, as MSVC does)
          auto it = std::find_if(packStack.rbegin(), packStack.rend(), [&](const auto& entry) { return entry.first == name; });
          if (it != packStack.rend())
          {
            pack = it->second;
            packStack.erase(std::prev(it.base()), packStack.end());
          }
        }
        else if (!packStack.empty())
        {
          pack = packStack.back().second;
          packStack.pop_back();
        }
        else
          return error(offset, "#pragma pack(" + args + ") with no push before it in the file: the pack it ends was pushed by "
                               "another file, and C++ packs this file's classes before it, which the conversion does not");
        if (!value.empty())
          pack = atoi(value.c_str());
      }
      else
        return refuse();
      if (pack != before)
      {
        packRanges.push_back({packSince, offset, before});
        packSince = offset;
      }
    }
    // The #pragma pack in force at an offset of the file, 0 for the default.
    int packAt(uint32_t offset) const
    {
      for (auto [from, to, value] : packRanges)
        if (from <= offset && offset < to)
          return value;
      return packSince <= offset ? pack : 0;
    }
    // A class defined under #pragma pack (packAt): [[packed]] under pack(1), [[packed(N)]] under another; and C's class
    // that GCC's packed attribute packs through a macro, as #pragma pack(1) packs it where the macro is nothing
    // (cCollectMacroPacked). At namespace and class scope (convertDecls) and in a function (walkStmt's local classes).
    void packClass(ClassDecl* c)
    {
      int packed = c->isDefinition ? packAt(toks[c->token].offset) : 0;
      if (!c->isDefinition || (packed == 0 && !cMacroPacked.count(c)))
        return;
      // The class keyword, after any `template<...>`.
      uint32_t k = c->token;
      if (toks[k].is(Kw::template_) && k + 1 < toks.size() && toks[k + 1].is(P::Less))
      {
        for (int depth = 0; ++k < toks.size();)
        {
          if (toks[k].is(P::Less))
            ++depth;
          else if (toks[k].is(P::Greater) && --depth == 0)
            break;
          else if (toks[k].is(P::Shr) && (depth -= 2) <= 0)
            break;
        }
        ++k;
      }
      if (k >= toks.size() || !(toks[k].is(Kw::class_) || toks[k].is(Kw::struct_) || toks[k].is(Kw::union_)))
      {
        if (packed != 0)
          error(toks[c->token].offset, "a class under #pragma pack(" + std::to_string(packed) + ") whose class keyword the conversion "
                                       "does not find, to write its pack");
        return;
      }
      // A C++ class under pack(1) is [[packed(1)]] too: [[packed]] keeps an alignment written on a member off Windows,
      // which pack(1) lowers to 1, gives a member of a class with a required alignment 1 on Windows, where pack(1)
      // keeps it, and lays bit fields out in MSVC's units on every target. C's class is [[packed]], one text with the
      // platforms whose GCC attribute packs it, but for one with bit fields, whose attribute the conversion keeps there.
      bool bitFields = std::any_of(c->members.begin(), c->members.end(), [](Decl* m)
                                   { return m->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(m)->bitfield; });
      if (packed > 1 || (packed == 1 && (!in.c || bitFields)))
      {
        insert(endOffset(k), " [[packed(" + std::to_string(packed) + ")]]");
        counts.add("#pragma pack(N) classes [[packed(N)]]");
        return;
      }
      insert(endOffset(k), " [[packed]]");
      counts.add(packed == 1 ? "#pragma pack(push, 1) classes [[packed]]" : "C classes GCC's packed attribute packs through a macro [[packed]]");
    }
    // The text that a header's function-like macro has in this conversion, where it is another than the header's.
    const std::string& replacedMacroBody(const std::string& name, const std::string& body) const
    {
      if (convertNativeTests)
        if (auto n = nativeTestMacroBodies().find(name); n != nativeTestMacroBodies().end())
          return n->second;
      auto r = replacedMacroBodies.find(name);
      return r == replacedMacroBodies.end() ? body : r->second;
    }
    void seedHeaderMacros()
    {
      // A file that includes Catch2's header: its macros as kpp's tests (CatchTests.inl), over a header's of
      // their names.
      using TestMacros = std::map<std::string, std::pair<std::vector<std::string>, std::string>>;
      auto seedTestMacros = [&](const TestMacros& macros, bool handsOn = false)
      {
        for (const auto& [name, macro] : macros)
        {
          LocalMacro m;
          m.params = macro.first;
          m.body = macro.second;
          m.handsOn = handsOn;
          localMacros[name].push_back(m);
        }
      };
      if (!in.c && includesHeader(text, isCatchHeader))
      {
        catchTests = true;
        seedTestMacros(catchMacros());
      }
      else if (googleTests)
        seedTestMacros(googleTestMacros(isHeader()), true);
      if (headerMacros)
        for (const auto& [name, macro] : *headerMacros)
        {
          LocalMacro m;
          m.params = macro.first;
          m.body = macro.second;
          m.name = name;
          localMacros[name].push_back(m);
        }
      // (not one that they give the file by place: convertPreprocessor)
      std::set<std::string> given;
      for (size_t k = 0; givenMacros && k < givenMacros->size(); ++k)
        given.insert((*givenMacros)[k].name);
      for (const auto* macros : includedMacros)
        for (const auto& [name, macro] : *macros)
        {
          if (given.count(name))
            continue;
          // The macros the converter rewrites by name keep their rewrite (convertTokens writes
          // Util/Enums.hpp's ENUM as a readable class, ...); the first header to define a name gives
          // its definition.
          if ((writtenByName(name) && !ownMacro(name)) || localMacros.count(name) ||
              kppReleaseAssert(name, macro.first, macro.second))
            continue;
          LocalMacro m;
          m.params = macro.first;
          m.body = replacedMacroBody(name, macro.second);
          m.name = name;
          localMacros[name].push_back(m);
        }
      // C: the system headers' function-like macros this file reaches, written out where it calls them, as C expands them
      // there (systemMacros); the library's own of the name stands over one, and a later #define of the file's ends it.
      for (const auto& [name, macro] : systemMacros)
        if (!localMacros.count(name))
        {
          LocalMacro m;
          m.params = macro.first;
          m.body = macro.second;
          m.system = true;
          m.name = name;
          localMacros[name].push_back(m);
        }
    }
    const LocalMacro* localMacroAt(const std::string& name, uint32_t offset, int hops = 0) const
    {
      auto it = localMacros.find(name);
      if (it != localMacros.end())
        for (const LocalMacro& m : it->second)
          if (m.from <= offset && offset < m.to)
            return m.aliasOf.empty() || hops == 8 ? &m : localMacroAt(m.aliasOf, offset, hops + 1);
      return nullptr;
    }
    void endLocalMacro(const std::string& name, uint32_t offset)
    {
      auto it = localMacros.find(name);
      if (it != localMacros.end() && !it->second.empty() && it->second.back().to == UINT32_MAX)
        it->second.back().to = offset;
    }
    // A use of an argument macro, expanded in run() once the edits inside its arguments are known.
    struct ArgumentMacroUse
    {
      uint32_t begin, end; // the use, from the name to the closing parenthesis
      std::vector<std::pair<uint32_t, uint32_t>> args; // offsets
      const std::string* replacement;
    };
    // A use of a local macro (this file's, or a header's it includes), expanded in run() once the
    // edits inside its arguments are known, as argument macros are: the arguments' tokens stay in
    // the stream, so the rewrites of code apply in them too (a renamed alias, a chrono literal,
    // this->: TestLatencyCarWhiteBox's `CHECK_EQUAL(State(...), ...)`, TestUDPSocket's
    // `CHECK(wait_for(50ms))`).
    // What goes before a local macro use's expansion, by the use's offset: a cast of the argument it starts
    // (cMathArguments), which an insertion there would not survive (the use's replacement cancels the edits inside it).
    std::map<uint32_t, std::string> cBeforeMacroUse;
    struct LocalMacroUse
    {
      uint32_t begin, end; // the use, from the name to the closing parenthesis
      std::vector<std::pair<uint32_t, uint32_t>> args; // offsets; an empty argument is an empty range
      const LocalMacro* macro;
    };
    void importC(const std::string& header)
    {
      if (std::find(cImports.begin(), cImports.end(), header) == cImports.end())
        cImports.push_back(header);
    }

    FileConverter(const ConvertInput& in, GlobalScope& global, const SymbolTable& symbols)
      : in(in), global(global), symbols(symbols), text(in.text), toks(*in.tokens)
    {
      placedNames.push_back(in.path.filename().string());
      placedLines = placedLinesOf(text, placedNames);
    }

    uint32_t lineOf(uint32_t offset) const
    {
      uint32_t line = 1;
      for (uint32_t i = 0; i < offset && i < text.size(); ++i)
        if (text[i] == '\n')
          ++line;
      return line;
    }

    void todo(uint32_t offset, const std::string& what)
    {
      todos.push_back(std::to_string(lineOf(offset)) + ": " + what);
      counts.add("todo");
    }

    void error(uint32_t offset, const std::string& what)
    {
      errors.push_back(std::to_string(lineOf(offset)) + ": error: " + what);
    }

    void remove(uint32_t offset, uint32_t length) { edits.push_back({offset, length, ""}); }
    void insert(uint32_t offset, const std::string& s) { edits.push_back({offset, 0, s}); }
    // An insertion before whatever a replacement at offset writes there (a macro's text written out, a rename), where
    // insert()'s is inside the replacement and dropped: the opening of what wraps an expression, whose first token
    // may be written otherwise (`s += DIR[0] == '.' ? ...`, `s << (".openttd"[0] == '.' ? ...)`).
    void insertBefore(uint32_t offset, const std::string& s) { edits.push_back({offset, 0, s, true}); }
    // An insertion that ends what stands before offset, the `)` of what an insertBefore opened: before every other edit
    // there (a macro's rewrite of the closing parenthesis of its own use), and with the text before it wherever that text
    // is taken alone (a macro's argument: applyEdits).
    void insertClosing(uint32_t offset, const std::string& s) { edits.push_back({offset, 0, s, false, 0, true}); }
    // An insertion at a declaration's first token (of tokenLength), after the insertBefore's there (the mark of a
    // definition that moves into its class, which it goes with) and before every other edit there: before the namespace
    // that the token pass qualified a removed using-directive's name with (`implicit UE::Geometry::FMesh::FMesh(int
    // Flags)`, not `UE::Geometry::implicit FMesh::FMesh`) and before a rewrite of that token alone (a macro written out:
    // `implicit inline operator btScalar*()` of Bullet's `SIMD_FORCE_INLINE operator btScalar*()`); dropped with an edit
    // there that rewrites more, a removal of the declaration (firstDropped).
    void insertFirst(uint32_t offset, uint32_t tokenLength, const std::string& s)
    {
      edits.push_back({offset, 0, s, true, std::max<uint32_t>(tokenLength, 1)});
    }
    void replace(uint32_t offset, uint32_t length, const std::string& s) { edits.push_back({offset, length, s}); }

    // s with __FILE__ and __LINE__ replaced by the name of the file and the line that C's preprocessor gives them at
    // offset, a macro's use or the name itself (sourcePlace: this file's, or a header's written in place; clang's and
    // GCC's __FILE_NAME__, the name without its directory, SDL3's SDL_FILE, by the name too). In C the line of a
    // function-like macro's use is that of its closing parenthesis, as clang's C has it (its Preprocessor's
    // ExpandBuiltinMacro: the end of the expansion; GCC's is the line of the macro's name): OpenSSL's tests print where
    // a check failed (testutil.h's `#define TEST_info(...) test_info(__FILE__, __LINE__, __VA_ARGS__)`), its C build is
    // clang's, and a check written on several lines printed the line of its name. The macros its body uses have its
    // line, and a use written in an argument has its own (each is a use of localMacroUses, macroUseEnds'). A use
    // written out before the conversion (written-out-macros.txt) has its line's number written already
    // (SourceEdits.inl's cUseWrittenOut).
    std::string withFileAndLine(const std::string& s, uint32_t offset)
    {
      // (whole words outside literals and comments: a stringized argument keeps its text, as C's `#` expands nothing in
      // it, `#define TEXT(x) #x` and `TEXT(__LINE__)` are "__LINE__", and so does a longer name, glued by `##` in one
      // step, `count___LINE__`; until 2026-12-13 the words were replaced in literals and names too, `"" "11"`,
      // `count_11`)
      std::string out;
      out.reserve(s.size());
      for (size_t i = 0; i < s.size();)
      {
        char c = s[i];
        if (size_t literal = quotedEnd(s, i); literal != std::string::npos)
        {
          out.append(s, i, literal - i);
          i = literal;
          continue;
        }
        if (c == '/' && i + 1 < s.size() && (s[i + 1] == '*' || s[i + 1] == '/')) // (a comment, as it stands)
        {
          size_t e = s[i + 1] == '*' ? s.find("*/", i + 2) : s.find('\n', i + 2);
          e = e == std::string::npos ? s.size() : s[i + 1] == '*' ? e + 2 : e;
          out.append(s, i, e - i);
          i = e;
          continue;
        }
        if (!isIdentChar(c))
        {
          out += c;
          ++i;
          continue;
        }
        size_t e = i;
        while (e < s.size() && isIdentChar(s[e]))
          ++e;
        std::string word = s.substr(i, e - i);
        // (a raw string's prefix, `R"x(...)x"`: the literal to its own end)
        if (e < s.size() && s[e] == '"' && (word == "R" || word == "u8R" || word == "uR" || word == "UR" || word == "LR"))
          if (size_t open = s.find('(', e); open != std::string::npos)
            if (size_t close = s.find(")" + s.substr(e + 1, open - e - 1) + "\"", open); close != std::string::npos)
            {
              size_t literalEnd = close + 1 + (open - e - 1) + 1;
              out.append(s, i, literalEnd - i);
              i = literalEnd;
              continue;
            }
        if (word == "__FILE__" || word == "__FILE_NAME__")
          out += "\"" + sourcePlace(offset).first + "\"";
        else if (word == "__LINE__")
        {
          auto use = in.c ? macroUseEnds.find(offset) : macroUseEnds.end();
          out += std::to_string(sourcePlace(use != macroUseEnds.end() ? use->second - 1 : offset).second);
        }
        // __FUNCTION__ and __func__: the name of the function around the use, as the compiler of the platform converted
        // for gives it (functionNameText). Outside a function they stay, and the compiler reports them.
        else if (std::optional<std::string> name =
                   word == "__FUNCTION__" || word == "__func__" ? functionNameText(word, offset) : std::nullopt)
          out += "\"" + *name + "\"";
        else
          out += word;
        i = e;
      }
      return out;
    }
    // The text of __func__ or __FUNCTION__ (macro) at offset, in a function: C++'s __func__ is the function's own
    // name, unqualified (C++ 9.5.1 [dcl.fct.def.general] leaves it to the implementation; Clang, GCC and MSVC give
    // `run` in `void blender::run()`, `show` in a member Box::show, `Box` in its constructor, `operator==`, a template's
    // without its arguments; a conversion function's is `operator` and its type as the code writes it here, `operator const
    // int*`, whose words and spaces they spell in ways of their own), and so is GCC's and Clang's __FUNCTION__, where MSVC's is qualified
    // (`FramebufferOpenGL::generateFramebufferObject`). In a lambda's body Clang and GCC give `operator()`. A text the
    // conversion does not know is an error, and the macro stays: MSVC's in a lambda's body (its own name for the lambda's
    // call operator, `run::<lambda_1>::operator ()`) and in an operator function (its spelling, `operator ()`), and MSVC's
    // __FUNCTION__ in a class template's member (the instance's arguments). None outside a function.
    std::optional<std::string> functionNameText(const std::string& macro, uint32_t offset)
    {
      const FunctionRange* around = functionRangeAt(offset);
      if (!around)
        return std::nullopt;
      bool msvc = convertPlatform == "windows" && !convertPredefines.count("__GNUC__");
      bool inLambda = std::any_of(lambdaBodies.begin(), lambdaBodies.end(), [&](const std::pair<uint32_t, uint32_t>& l)
                                  { return l.first >= around->begin && l.first <= offset && offset < l.second; });
      std::optional<std::string> text;
      if (inLambda)
        text = msvc ? std::nullopt : std::optional<std::string>("operator()");
      else if (msvc && around->own && around->own->compare(0, 8, "operator") == 0)
        text = std::nullopt;
      else if (msvc && macro == "__FUNCTION__")
        text = around->own && !around->classTemplate ? std::optional<std::string>(around->name) : std::nullopt;
      else
        text = around->own;
      if (!text)
        error(offset, macro + (inLambda ? " in a lambda's body" : " of " + shownFunctionName(*around)) +
                        ": the conversion does not know its text there (write the name it should give)");
      return text;
    }
    // A function's qualified name for a message: an operator function's with its operator's characters, where the
    // range's name has the converter's key for it (NameMap.inl's nameText: `operator#13`, `operator-conversion`).
    static std::string shownFunctionName(const FunctionRange& f)
    {
      size_t k = f.name.rfind("operator");
      if (k == std::string::npos || (f.name.compare(k, 9, "operator#") != 0 && f.name.compare(k, 19, "operator-conversion") != 0))
        return f.name;
      if (f.own)
        return f.name.substr(0, k) + *f.own;
      std::string owner = f.name.substr(0, k);
      return owner.size() > 2 ? owner.substr(0, owner.size() - 2) + "'s conversion function" : "a conversion function";
    }
    // The function's own name as __func__ gives it: the last part of its name, a destructor's with its `~`, an operator
    // function's `operator` and its operator's characters (`operator==`, `operator()`), a conversion function's `operator`
    // and its type as written, a template's without its arguments. None for an allocation function's or a literal
    // operator's, whose texts the compilers spell differently.
    std::optional<std::string> ownFunctionName(const FunctionDecl* f) const
    {
      const QualifiedName& name = f->name;
      if (name.parts.size() == 0)
        return std::nullopt;
      const NamePart& p = name.parts[name.parts.size() - 1];
      if (p.special == 1 && p.symbol != UINT32_MAX)
        return "~" + std::string(symbols.name(p.symbol));
      if (p.special == 2)
      {
        if (p.opToken == uint32_t(P::LParen) || p.opToken == uint32_t(P::LBracket))
          return std::string(p.opToken == uint32_t(P::LParen) ? "operator()" : "operator[]");
        return p.opToken ? std::optional<std::string>("operator" + std::string(punctuatorSpelling(P(p.opToken)))) : std::nullopt;
      }
      if (p.special == 3 && p.convType)
      {
        // (from the type's first token to the empty parentheses of the function's parameters)
        uint32_t k = p.convType->token;
        while (k > f->token && k < toks.size() && !toks[k - 1].is(Kw::operator_)) // (a type's own token is its name's: `const int`)
          --k;
        for (uint32_t end = k; end + 1 < toks.size() && end < f->body->token; ++end)
          if (toks[end].is(P::LParen) && (toks[end + 1].is(P::RParen) || (toks[end + 1].is(Kw::void_) && end + 2 < toks.size() && toks[end + 2].is(P::RParen))))
          {
            std::string type(text.substr(toks[k].offset, endOffset(end - 1) - toks[k].offset));
            std::replace_if(type.begin(), type.end(), [](char c) { return c == '\r' || c == '\n'; }, ' ');
            return "operator " + collapsedSpaces(type);
          }
        return std::nullopt;
      }
      if (p.special != 0 || p.symbol == UINT32_MAX)
        return std::nullopt;
      std::string own(symbols.name(p.symbol));
      if (own.compare(0, 8, "operator") == 0 && (own.size() == 8 || !isIdentChar(own[8])))
        return std::nullopt;
      return own;
    }
    // Whether one of the first `count` parts of a name has template arguments (`S<T>::f`'s S<T>).
    static bool namesTemplateArguments(const QualifiedName& name, size_t count)
    {
      for (size_t i = 0; i < count && i < name.parts.size(); ++i)
        if (name.parts[i].hasTemplateArgs)
          return true;
      return false;
    }
    // The name of the file and the line that C's preprocessor gives the text at offset: this file's name and the line
    // of offset, or in a header written in place (placedLines) the header's name and its own line, and after it the
    // includer's own line again.
    std::pair<std::string, uint32_t> sourcePlace(uint32_t offset) const
    {
      if (placedLines.empty())
        return {in.path.filename().string(),
                uint32_t(1 + std::count(text.begin(), text.begin() + std::min<size_t>(offset, text.size()), '\n'))};
      auto after = std::upper_bound(placedLines.begin(), placedLines.end(), offset,
                                    [](uint32_t o, const PlacedLine& line) { return o < line.offset; });
      const PlacedLine& line = *(after - 1); // (the first starts at 0)
      return {placedNames[line.name], line.line};
    }
    // The lines of a text where headers are written in place in it (in-place-includes.txt; SourceEdits.inl writes a
    // comment line before each header's text, which stands on the line of its #include, and one after it, which ends
    // that line): the start of each line, with its file's name (names: the text's own first, then each header's) and
    // its line there, as C's preprocessor has them. Empty where no header is written in place: the lines are the text's
    // own. A header's __FILE__ was its includer's name and its __LINE__ the line in the text, as were the includer's
    // after it: the radix tests' quic_radix.c, which their terp.c is written into, printed `INFO: @ quic_radix.c:1101`
    // for terp.c's line 853.
    struct PlacedLine
    {
      uint32_t offset, line, name;
    };
    static std::vector<PlacedLine> placedLinesOf(std::string_view text, std::vector<std::string>& names)
    {
      static constexpr std::string_view placed = ", written here as the preprocessor reads it (in-place-includes.txt)";
      static constexpr std::string_view placedEnd = "// (the end of ";
      std::vector<PlacedLine> lines;
      if (text.find(placed) == std::string_view::npos)
        return lines;
      std::vector<std::pair<uint32_t, uint32_t>> files{{0, 1}}; // (name, line) of the file, then of each header in it
      for (size_t start = 0; start < text.size();)
      {
        size_t end = std::min(text.find('\n', start), text.size());
        std::string_view line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r')
          line.remove_suffix(1);
        lines.push_back({uint32_t(start), files.back().second, files.back().first});
        if (line.size() > 3 + placed.size() && line.substr(0, 3) == "// " && line.substr(line.size() - placed.size()) == placed)
        {
          names.push_back(std::string(line.substr(3, line.size() - 3 - placed.size())));
          files.push_back({uint32_t(names.size() - 1), 1});
          start = end + 1;
          continue;
        }
        if (files.size() > 1 && line.substr(0, placedEnd.size()) == placedEnd &&
            line.substr(placedEnd.size()) == names[files.back().first] + ")")
        {
          files.pop_back();
          lines.back() = {uint32_t(start), files.back().second, files.back().first};
        }
        ++files.back().second;
        start = end + 1;
      }
      return lines;
    }
    std::vector<PlacedLine> placedLines; // (this file's)
    std::vector<std::string> placedNames;
    // The line that C's preprocessor gives the text at offset, in a text that no FileConverter reads yet
    // (SourceEdits.inl's cUseWrittenOut): sourcePlace's line.
    static uint32_t sourceLine(std::string_view text, size_t offset)
    {
      std::vector<std::string> names{std::string()};
      std::vector<PlacedLine> lines = placedLinesOf(text.substr(0, offset + 1), names); // (the last: offset's)
      if (lines.empty())
        return uint32_t(1 + std::count(text.begin(), text.begin() + std::min(offset, text.size()), '\n'));
      return lines.back().line;
    }
    // C: where each function-like macro's use that localMacroUses holds ends, by where it starts, for the line of
    // __LINE__ in its expansion (withFileAndLine).
    std::unordered_map<uint32_t, uint32_t> macroUseEnds;
    // The qualified name of the innermost function whose definition holds offset, or null.
    const std::string* functionNameAt(uint32_t offset) const
    {
      const FunctionRange* best = functionRangeAt(offset);
      return best ? &best->name : nullptr;
    }
    // C: a function whose definition names it by an object-like macro is the function the macro's expansion names, and
    // its __func__ is that name, as C's preprocessor has it: OpenSSL's test provider, p_test.c's `#define
    // OSSL_provider_init PROVIDER_INIT_FUNCTION_NAME` with its build's -DPROVIDER_INIT_FUNCTION_NAME=p_test_init,
    // records its errors as p_test_init's (`ctx->thisfunc = strdup(OPENSSL_FUNC)`), which were OSSL_provider_init's.
    // expanded is the macro's expansion at offset, a use of it.
    void nameFunctionAsWritten(uint32_t offset, const std::string& expanded)
    {
      for (FunctionRange& f : functionRanges)
        if (f.nameOffset == offset)
        {
          size_t a = expanded.find_first_not_of(" \t"), b = expanded.find_last_not_of(" \t");
          if (a != std::string::npos && isPlainName(expanded.substr(a, b + 1 - a)))
            f.name = *(f.own = expanded.substr(a, b + 1 - a));
          return;
        }
    }
    // Whether offset is in a function's body (not in its declarator, before the body).
    bool inFunctionBody(uint32_t offset) const
    {
      const FunctionRange* around = functionRangeAt(offset);
      return around && offset >= around->body;
    }
    // Whether token i is in an expression that a declaration outside a function body holds: an operand of decltype,
    // noexcept, sizeof or alignof around it (a trailing return type's `decltype(Forward<T>(Callable)())`), or a default
    // argument or an initializer after `=` (before a `,` or `(` that its own parameter or declarator follows). Looked
    // for back to the declaration's start, a `;`, `{` or `}` outside any parentheses.
    bool inDeclarationExpression(size_t i) const
    {
      static const std::set<std::string_view> operandKeywords = {"decltype", "noexcept", "sizeof", "alignof", "alignas", "typeid",
                                                                 "__typeof__", "typeof", "requires"};
      int depth = 0;
      bool own = true; // (no `,` or unclosed `(` passed yet: an `=` here is the initializer that i is in)
      for (size_t j = i; j-- > 0;)
      {
        const Token& b = toks[j];
        if (b.is(P::RParen) || b.is(P::RBracket))
          ++depth;
        else if (b.is(P::LParen) || b.is(P::LBracket))
        {
          if (depth > 0)
          {
            --depth;
            continue;
          }
          if (j > 0 && operandKeywords.count(spelling(j - 1)))
            return true;
          own = false;
        }
        else if (depth > 0)
          continue;
        else if (b.is(P::Semi) || b.is(P::LBrace) || b.is(P::RBrace))
          return false;
        else if (b.is(P::Comma))
          own = false;
        else if (b.is(P::Assign) && own)
          return true;
      }
      return false;
    }
    const FunctionRange* functionRangeAt(uint32_t offset) const
    {
      const FunctionRange* best = nullptr;
      for (const FunctionRange& f : functionRanges)
        if (f.begin <= offset && offset < f.end && (!best || f.begin >= best->begin))
          best = &f;
      return best;
    }

    // The first token at offset or behind it.
    uint32_t tokenFrom(uint32_t offset) const
    {
      return uint32_t(std::lower_bound(toks.begin(), toks.end(), offset, [](const Token& t, uint32_t o) { return t.offset < o; }) - toks.begin());
    }
    // Whether the code from offset `from` up to `to` has the identifier name.
    bool namedBetween(const std::string& name, uint32_t from, uint32_t to) const
    {
      for (uint32_t k = tokenFrom(from); k < toks.size() && toks[k].offset < to; ++k)
        if (toks[k].getKind() == TokenKind::Identifier && spelling(k) == name)
          return true;
      return false;
    }
    // Whether a `goto` of the function's body before offset jumps to a label behind it in the block that offset stands in (or
    // in a block of that one): past what is declared at offset, whose scope the label is in.
    bool gotoPasses(const FunctionRange& function, uint32_t offset) const
    {
      std::set<std::string_view> jumps;
      uint32_t k = tokenFrom(function.body);
      for (; k + 1 < toks.size() && toks[k].offset < offset; ++k)
        if (toks[k].is(Kw::goto_) && toks[k + 1].getKind() == TokenKind::Identifier)
          jumps.insert(spelling(k + 1));
      if (jumps.empty())
        return false;
      for (int depth = 0; k + 1 < toks.size() && toks[k].offset < function.end; ++k)
        if (toks[k].is(P::LBrace))
          ++depth;
        else if (toks[k].is(P::RBrace) && --depth < 0)
          return false;
        else if (toks[k].getKind() == TokenKind::Identifier && toks[k + 1].is(P::Colon) && jumps.count(spelling(k)) &&
                 (toks[k - 1].is(P::Semi) || toks[k - 1].is(P::LBrace) || toks[k - 1].is(P::RBrace) || toks[k - 1].is(P::Colon)))
          return true;
      return false;
    }

    // Whether token is a keyword that a parenthesis after it belongs to, which makes `(NAME)` no
    // cast: a functional cast to a builtin type (`float(M_PI) * x`), sizeof, alignof, decltype, noexcept.
    bool callsWithParenthesis(uint32_t token) const
    {
      static const std::set<std::string_view> keywords = {"bool", "char", "char8_t", "char16_t", "char32_t", "wchar_t", "short", "int", "long", "signed",
                                                          "unsigned", "float", "double", "sizeof", "alignof", "decltype", "noexcept"};
      return toks[token].getKind() == TokenKind::Keyword && keywords.count(this->spelling(token));
    }
    std::string_view spelling(uint32_t token) const
    {
      const Token& t = toks[token];
      return text.substr(t.offset, t.length);
    }
    uint32_t endOffset(uint32_t token) const { return toks[token].offset + toks[token].length; }

    // --- preprocessor lines ---

    struct Lines
    {
      std::vector<std::pair<uint32_t, uint32_t>> lines; // offset, length (without the newline)
    };

    // An interface header's macro (isScopeHeader, design.md 16) is the library's interface: a number
    // is a constant of its scope (macroToKppText), a function-like macro computing a value from its
    // arguments a function (`template<typename T> constexpr auto ZSTD_COMPRESSBOUND(T srcSize)`,
    // whose arithmetic is the macro's on the argument's type), and one that is neither (a stringized
    // version, `ZSTD_LIB_VERSION`'s `1.4.0`) a TODO of the report, never left out silently. A guard,
    // an empty one and a linkage word (ZSTDLIB_API) are no value.
    // A macro's text that is one name of a scoped library (Lua's override_printf.h, `#define sprintf
    // trio_sprintf`), written qualified as the name is where the code spells it: `trio::trio_sprintf`.
    std::string scopedQualified(const std::string& text) const
    {
      if (!scopedLibraryNames || text.empty() || !std::all_of(text.begin(), text.end(), [](char c) { return isIdentChar(c); }))
        return text;
      auto library = scopedLibraryNames->find(text);
      return library == scopedLibraryNames->end() ? text : library->second + "::" + text;
    }

    // Whether a position of the file is at its scope: outside every function's, class's and
    // initializer's braces (a header's `extern "C" {` block is the file's scope), comments, literals
    // and preprocessor lines skipped. A header-only library's implementation defines macros in its
    // functions (stb_image's STBI__COMBO, stb_truetype's STBTT__CSERR): those are no interface names.
    bool atFileScope(uint32_t offset) const
    {
      std::vector<bool> counted; // each open brace: whether it is a scope's (not extern "C"'s)
      int depth = 0;
      bool lineStart = true;
      for (size_t i = 0; i < offset && i < text.size(); ++i)
      {
        char c = text[i];
        if (c == '\n')
        {
          lineStart = true;
          continue;
        }
        if (isspace((unsigned char)c))
          continue;
        if (lineStart && c == '#')
        {
          for (; i < text.size() && text[i] != '\n'; ++i)
            if (text[i] == '\\' && i + 1 < text.size() && (text[i + 1] == '\n' || text[i + 1] == '\r'))
              i += text[i + 1] == '\r' && i + 2 < text.size() && text[i + 2] == '\n' ? 2 : 1;
          lineStart = true;
          continue;
        }
        lineStart = false;
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '/')
        {
          while (i < text.size() && text[i] != '\n')
            ++i;
          lineStart = true;
        }
        else if (c == '/' && i + 1 < text.size() && text[i + 1] == '*')
        {
          size_t e = text.find("*/", i + 2);
          i = e == std::string_view::npos ? text.size() : e + 1;
        }
        else if (size_t literal = quotedEnd(text, i); literal != std::string::npos)
          i = literal - 1;
        else if (c == '{')
        {
          size_t k = i;
          while (k > 0 && isspace((unsigned char)text[k - 1]))
            --k;
          bool externC = k >= 3 && text.substr(k - 3, 3) == "\"C\"";
          counted.push_back(!externC);
          depth += !externC;
        }
        else if (c == '}' && !counted.empty())
        {
          depth -= counted.back();
          counted.pop_back();
        }
      }
      return depth == 0;
    }

    // The name of the class whose body is the innermost brace around offset, or "" where that brace is no class's (a
    // namespace's, a function's, an initializer's) or there is none (classHeadName).
    std::string classNameAround(uint32_t offset)
    {
      if (openBraceBefore.size() != toks.size())
      {
        openBraceBefore.assign(toks.size(), UINT32_MAX);
        std::vector<uint32_t> open;
        for (uint32_t k = 0; k < toks.size(); ++k)
        {
          if (toks[k].is(P::RBrace) && !open.empty())
            open.pop_back();
          openBraceBefore[k] = open.empty() ? UINT32_MAX : open.back();
          if (toks[k].is(P::LBrace))
            open.push_back(k);
        }
      }
      uint32_t k = uint32_t(std::lower_bound(toks.begin(), toks.end(), offset, [](const Token& t, uint32_t o) { return t.offset < o; }) - toks.begin());
      uint32_t brace = k < toks.size() ? openBraceBefore[k] : UINT32_MAX;
      if (brace == UINT32_MAX)
        return std::string();
      std::vector<std::string> head; // (its head's tokens, back to a `;`, `{` or `}`)
      for (uint32_t j = brace; j-- > 0 && !toks[j].is(P::Semi) && !toks[j].is(P::LBrace) && !toks[j].is(P::RBrace);)
        head.insert(head.begin(), std::string(spelling(j)));
      return classHeadName(head);
    }
    std::vector<uint32_t> openBraceBefore; // (each token's innermost brace open before it, UINT32_MAX for none: classNameAround)

    // The class a `{` after the tokens of head opens: the name after its last `class`, `struct` or `union` (no
    // enumeration's), the last before its bases and outside a specialization's arguments (`struct Expr : Node`,
    // `template<> struct Pick<int>`, `struct BLI_EXPORT Mesh`, `struct alignas(16) [[nodiscard]] Cell final`); "" where
    // the head is none (a parenthesis but an attribute's or alignas', or an `=`, after it: `struct S *make() {`, `struct
    // S s = {`).
    static std::string classHeadName(const std::vector<std::string>& head)
    {
      size_t keyword = head.size();
      for (size_t j = head.size(); j-- > 0;)
        if ((head[j] == "class" || head[j] == "struct" || head[j] == "union") && !(j > 0 && head[j - 1] == "enum"))
        {
          keyword = j;
          break;
        }
      if (keyword == head.size())
        return std::string();
      std::string name;
      int angles = 0;
      for (size_t j = keyword + 1; j < head.size(); ++j)
      {
        const std::string& t = head[j];
        if (t == "(" || t == "[")
        {
          bool attribute = t == "[" || (j > 0 && (head[j - 1] == "alignas" || head[j - 1] == "__attribute__" || head[j - 1] == "__declspec"));
          if (!attribute || angles > 0)
            return angles > 0 ? name : std::string();
          int depth = 0;
          for (; j < head.size(); ++j)
          {
            depth += head[j] == "(" || head[j] == "[" ? 1 : head[j] == ")" || head[j] == "]" ? -1 : 0;
            if (depth == 0)
              break;
          }
          continue;
        }
        if (t == "<")
          ++angles;
        else if (t == ">" || t == ">>")
          angles -= t == ">>" ? 2 : 1;
        else if (angles > 0)
          continue;
        else if (t == ":" || t == "=" || t == ";")
          return t == ":" ? name : std::string();
        else if (!t.empty() && (isalpha((unsigned char)t[0]) || t[0] == '_') && t != "final" && t != "__attribute__" &&
                 t != "__declspec" && t != "alignas")
          name = t;
      }
      return name;
    }

    // A macro's expansion as pieces: words and numbers, string and character literals, punctuators (`::`, `->`, `&&`
    // ... as one), without spaces and comments (implicitInClassExpansion, deletedDefaultInClassExpansion).
    struct ExpansionPiece
    {
      size_t begin, end;
      bool word;
    };
    static std::vector<ExpansionPiece> expansionPieces(const std::string& s)
    {
      std::vector<ExpansionPiece> pieces;
      for (size_t i = 0; i < s.size();)
      {
        char c = s[i];
        if (isspace((unsigned char)c))
          ++i;
        else if (s.compare(i, 2, "//") == 0)
          i = std::min(s.find('\n', i), s.size());
        else if (s.compare(i, 2, "/*") == 0)
        {
          size_t e = s.find("*/", i + 2);
          i = e == std::string::npos ? s.size() : e + 2;
        }
        else if (isalpha((unsigned char)c) || c == '_' || isdigit((unsigned char)c))
        {
          size_t e = i;
          while (e < s.size() && (isIdentChar(s[e]) || (isdigit((unsigned char)c) && (s[e] == '.' || (s[e] == '\'' && isDigitSeparator(s, e)) ||
                                                                                       ((s[e] == '+' || s[e] == '-') && e > i && (s[e - 1] == 'e' || s[e - 1] == 'E'))))))
            ++e;
          if (e < s.size() && (s[e] == '"' || s[e] == '\'') && !isdigit((unsigned char)c))
          {
            i = e; // (a literal's prefix: L"...", u8'x')
            continue;
          }
          pieces.push_back({i, e, !isdigit((unsigned char)c)});
          i = e;
        }
        else if (size_t literal = quotedEnd(s, i); literal != std::string::npos)
        {
          pieces.push_back({i, literal, false});
          i = literal;
        }
        else
        {
          static const char* const multiple[] = {"...", "::", "->", "&&", "||", "==", "!=", "<=", ">=", "<<", ">>", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "++", "--"};
          size_t length = 1;
          for (const char* m : multiple)
            if (s.compare(i, strlen(m), m) == 0)
            {
              length = strlen(m);
              break;
            }
          pieces.push_back({i, i + length, false});
          i += length;
        }
      }
      return pieces;
    }

    // A macro's expansion written in a class's body (className, "" for none) with `implicit` before the converting
    // constructors and the conversion operators it declares there, and in the classes it defines, as the parse's are
    // (convertingConstructor): shader_tool's ast.hh writes each node's constructors with `#define NODE_COMMON(Type)
    // ... Type() = default; Type(const Node &node) : Node(...) {}` in its struct (`struct Expr : Node { NODE_COMMON(Expr);
    // };`), and Blender's DNA_DEFINE_CXX_METHODS(Mesh) a Mesh's from a dna::internal::ShallowDataConstRef<Mesh>, which C++
    // takes by a copy-initialization (`Expr e = node;`, `Tex tex = dna::shallow_copy(...)`): until 2026-12-14 left
    // explicit, as kpp's constructors are unless marked, and "copy-initialising Expr from Node by its constructor, which
    // converts only when marked implicit" (257 of Blender's errors). A declaration starts the expansion where the use
    // starts one (atDeclaration), or follows a `;`, a `{`, a `}` or an access specifier's `:` in it, after its specifiers
    // (`constexpr`, `inline`, attributes, a template's head: `template<typename T> implicit Wrap(T value)`). A constructor
    // converts where it takes an argument, the rest of its parameters defaults, and is no copy or move constructor (its
    // first parameter of another type than its class's name, with const and references: `Mesh(const Mesh &other)` is
    // not, `Mesh(const dna::internal::ShallowDataConstRef<Mesh> ref)` is), or a template or a pack takes it. One marked
    // `explicit` loses the word, and `explicit(condition)` is implicit(...) of the condition turned round, as the parse's
    // (writeExplicitByDefault; until 2026-12-14 kept, "constructors are explicit by default: remove `explicit`"). marked
    // counts those marked `implicit`, unmarked those whose `explicit` went.
    static std::string implicitInClassExpansion(const std::string& s, const std::string& className, bool atDeclaration, int& marked, int& unmarked)
    {
      std::vector<ExpansionPiece> pieces = expansionPieces(s);
      auto is = [&](size_t k, const char* t) { return k < pieces.size() && s.compare(pieces[k].begin, pieces[k].end - pieces[k].begin, t) == 0 &&
                                                      strlen(t) == pieces[k].end - pieces[k].begin; };
      auto text = [&](size_t k) { return s.substr(pieces[k].begin, pieces[k].end - pieces[k].begin); };
      // (k's matching close, from an open `(`, `[`, `{` or `<` at k; pieces.size() where none)
      auto closing = [&](size_t k, bool angles)
      {
        int depth = 0;
        for (size_t j = k; j < pieces.size(); ++j)
        {
          if (is(j, "(") || is(j, "[") || is(j, "{") || (angles && is(j, "<")))
            ++depth;
          else if (is(j, ")") || is(j, "]") || is(j, "}") || (angles && is(j, ">")))
            --depth;
          else if (angles && is(j, ">>"))
            depth -= 2;
          if (depth <= 0)
            return j;
        }
        return pieces.size();
      };
      // (k's matching open, from a close `)`, `]` or `>` at k; pieces.size() where none)
      auto opening = [&](size_t k)
      {
        int depth = 0;
        for (size_t j = k + 1; j-- > 0;)
        {
          if (is(j, ")") || is(j, "]") || is(j, "}") || is(j, ">"))
            ++depth;
          else if (is(j, ">>"))
            depth += 2;
          else if (is(j, "(") || is(j, "[") || is(j, "{") || is(j, "<"))
            --depth;
          if (depth <= 0)
            return depth == 0 ? j : pieces.size();
        }
        return pieces.size();
      };
      std::vector<std::string> classes = {className}; // (the class of each open brace, "" for one of no class)
      struct Edit
      {
        size_t begin, end;
        std::string text;
      };
      std::vector<Edit> edits; // (in s, in order: `implicit ` inserted, an `explicit` taken out)
      for (size_t k = 0; k < pieces.size(); ++k)
      {
        if (is(k, "{"))
        {
          std::vector<std::string> head;
          for (size_t j = k; j-- > 0 && !is(j, ";") && !is(j, "{") && !is(j, "}");)
            head.insert(head.begin(), text(j));
          classes.push_back(classHeadName(head));
          continue;
        }
        if (is(k, "}"))
        {
          if (classes.size() > 1)
            classes.pop_back();
          continue;
        }
        const std::string& owner = classes.back();
        bool constructor = !owner.empty() && pieces[k].word && text(k) == owner && is(k + 1, "(");
        bool conversion = !owner.empty() && is(k, "operator") && k + 1 < pieces.size() && (pieces[k + 1].word || is(k + 1, "::")) &&
                          !is(k + 1, "new") && !is(k + 1, "delete") && !is(k + 1, "co_await");
        if (!constructor && !conversion)
          continue;
        // (its specifiers before it, back to where its declaration starts)
        size_t first = k;
        bool isImplicit = false, isTemplate = false, attributesDone = false;
        size_t explicitAt = pieces.size(); // (its `explicit`)
        size_t at = k; // (where `implicit ` goes: after a template's head and attributes, before the other specifiers)
        while (first > 0)
        {
          size_t p = first - 1;
          if (pieces[p].word && (text(p) == "inline" || text(p) == "constexpr" || text(p) == "consteval" || text(p) == "constinit" ||
                                 text(p) == "explicit" || text(p) == "implicit" || (conversion && text(p) == "virtual")))
          {
            isImplicit = isImplicit || text(p) == "implicit";
            explicitAt = text(p) == "explicit" ? p : explicitAt;
            first = p;
            if (!attributesDone)
              at = p;
          }
          else if (is(p, "]") && p > 0 && is(p - 1, "]"))
          {
            size_t open = opening(p);
            if (open == pieces.size())
              break;
            first = open;
            attributesDone = true;
          }
          else if (is(p, ")") && opening(p) != pieces.size() && opening(p) > 0 &&
                   (is(opening(p) - 1, "explicit") || is(opening(p) - 1, "__attribute__")))
          {
            first = opening(p) - 1;
            if (is(first, "explicit"))
              explicitAt = first;
            if (is(first, "explicit") && !attributesDone)
              at = first;
            else if (!is(first, "explicit"))
              attributesDone = true;
          }
          else if ((is(p, ">") || is(p, ">>")) && opening(p) != pieces.size() && opening(p) > 0 && is(opening(p) - 1, "template"))
          {
            isTemplate = true;
            first = opening(p) - 1;
            attributesDone = true;
          }
          else
            break;
        }
        bool declarationStart = first == 0 ? atDeclaration
                                           : is(first - 1, ";") || is(first - 1, "{") || is(first - 1, "}") ||
                                               (is(first - 1, ":") && first >= 2 && (is(first - 2, "public") || is(first - 2, "protected") || is(first - 2, "private")));
        if (!declarationStart || isImplicit)
          continue;
        size_t close = constructor ? closing(k + 1, false) : pieces.size();
        // (not a member that a function returns the class from, `Node (*make)(int);`)
        if (constructor && (close == pieces.size() || is(k + 2, "*") || is(k + 2, "&") || is(close + 1, "(") || is(close + 1, "[")))
          continue;
        // (an `explicit` goes, as kpp's constructors and conversion operators are explicit unless marked; `explicit(condition)`
        // is implicit(...) of the condition turned round: the parse's, writeExplicitByDefault)
        if (explicitAt != pieces.size())
        {
          if (is(explicitAt + 1, "("))
          {
            size_t end = closing(explicitAt + 1, false);
            if (end == pieces.size())
              continue;
            std::string condition = s.substr(pieces[explicitAt + 1].end, pieces[end].begin - pieces[explicitAt + 1].end);
            edits.push_back({pieces[explicitAt].begin, pieces[end].end, "implicit(" + explicitConditionTurned(condition) + ")"});
          }
          else
          {
            size_t end = pieces[explicitAt].end;
            while (end < s.size() && isspace((unsigned char)s[end]))
              ++end;
            edits.push_back({pieces[explicitAt].begin, end, ""});
          }
          ++unmarked;
          continue;
        }
        if (constructor)
        {
          // (its parameters: their pieces, split at the commas outside brackets, a type's angle brackets too)
          std::vector<std::pair<size_t, size_t>> parameters;
          size_t from = k + 2;
          int depth = 0;
          bool inDefault = false;
          for (size_t j = k + 2; j < close; ++j)
          {
            if (is(j, "(") || is(j, "[") || is(j, "{") || (!inDefault && is(j, "<")))
              ++depth;
            else if (is(j, ")") || is(j, "]") || is(j, "}") || (!inDefault && is(j, ">")))
              --depth;
            else if (!inDefault && is(j, ">>"))
              depth -= 2;
            else if (depth == 0 && is(j, "="))
              inDefault = true;
            else if (depth == 0 && is(j, ","))
            {
              parameters.push_back({from, j});
              from = j + 1;
              inDefault = false;
            }
          }
          if (from < close)
            parameters.push_back({from, close});
          if (parameters.empty() || (parameters.size() == 1 && parameters[0].second == parameters[0].first + 1 && is(parameters[0].first, "void")))
            continue;
          auto has = [&](std::pair<size_t, size_t> parameter, const char* t)
          {
            int depth = 0;
            for (size_t j = parameter.first; j < parameter.second; ++j)
            {
              depth += is(j, "(") || is(j, "[") || is(j, "{") ? 1 : is(j, ")") || is(j, "]") || is(j, "}") ? -1 : 0;
              if (depth == 0 && is(j, t))
                return true;
            }
            return false;
          };
          bool converts = true;
          for (size_t p = 1; p < parameters.size() && converts; ++p)
            converts = has(parameters[p], "=") || has(parameters[p], "...");
          if (!converts)
            continue;
          if (!isTemplate && !has(parameters[0], "..."))
          {
            // (the first parameter's type, without its name, default, const and references: the class's own name, or it
            // with arguments, is a copy or move constructor's)
            std::vector<std::string> type;
            for (size_t j = parameters[0].first; j < parameters[0].second && !is(j, "="); ++j)
              type.push_back(text(j));
            if (type.size() >= 2 && pieces[parameters[0].first + type.size() - 1].word &&
                (pieces[parameters[0].first + type.size() - 2].word || type[type.size() - 2] == "&" || type[type.size() - 2] == "&&" ||
                 type[type.size() - 2] == "*" || type[type.size() - 2] == ">"))
              type.pop_back();
            std::vector<std::string> bare;
            for (const std::string& t : type)
              if (t != "const" && t != "volatile" && t != "&" && t != "&&" && t != "typename" && !(bare.empty() && t == "::"))
                bare.push_back(t);
            if (!bare.empty() && bare[0] == owner && (bare.size() == 1 || (bare[1] == "<" && (bare.back() == ">" || bare.back() == ">>"))))
              continue;
          }
        }
        edits.push_back({pieces[at].begin, pieces[at].begin, "implicit "});
        ++marked;
      }
      if (edits.empty())
        return s;
      std::string out = s;
      for (auto it = edits.rbegin(); it != edits.rend(); ++it)
        out.replace(it->begin, it->end - it->begin, it->text);
      return out;
    }

    // A macro's expansion with `T() = delete;` before the first constructor of each class it defines that declares
    // constructors and no default one, as the parse's classes have it (deleteMissingDefaultConstructor): a constructor is
    // one that follows a `;`, a `{`, a `}` or an access specifier's `:` in the class's own braces, after its specifiers
    // and a template's head, and a default one takes no arguments (no parameters but `void`, or each a default or a pack:
    // `=` or `...` outside brackets, and a template's parameters each a default or a pack). A `using X::Y;` in the class
    // may inherit constructors, and a class with one gets nothing. A class around the use is the parse's (a use in it
    // is no member it reads: nothing is written there). deleted counts the lines written.
    static std::string deletedDefaultInClassExpansion(const std::string& s, int& deleted)
    {
      std::vector<ExpansionPiece> pieces = expansionPieces(s);
      auto is = [&](size_t k, const char* t) { return k < pieces.size() && s.compare(pieces[k].begin, pieces[k].end - pieces[k].begin, t) == 0 &&
                                                      strlen(t) == pieces[k].end - pieces[k].begin; };
      auto text = [&](size_t k) { return s.substr(pieces[k].begin, pieces[k].end - pieces[k].begin); };
      // (from an open bracket at k, its close at the same depth; pieces.size() where none. Angles only with angles.)
      auto closing = [&](size_t k, bool angles)
      {
        int depth = 0;
        for (size_t j = k; j < pieces.size(); ++j)
        {
          if (is(j, "(") || is(j, "[") || is(j, "{") || (angles && is(j, "<")))
            ++depth;
          else if (is(j, ")") || is(j, "]") || is(j, "}") || (angles && is(j, ">")))
            --depth;
          else if (angles && is(j, ">>"))
            depth -= 2;
          if (depth <= 0)
            return j;
        }
        return pieces.size();
      };
      auto opening = [&](size_t k)
      {
        int depth = 0;
        for (size_t j = k + 1; j-- > 0;)
        {
          if (is(j, ")") || is(j, "]") || is(j, "}") || is(j, ">"))
            ++depth;
          else if (is(j, ">>"))
            depth += 2;
          else if (is(j, "(") || is(j, "[") || is(j, "{") || is(j, "<"))
            --depth;
          if (depth <= 0)
            return depth == 0 ? j : pieces.size();
        }
        return pieces.size();
      };
      // Whether each piece list in [from, to), split at the commas outside brackets, has a default or is a pack.
      auto eachDefaulted = [&](size_t from, size_t to)
      {
        int depth = 0;
        bool defaulted = false, any = false;
        for (size_t j = from; j < to; ++j)
        {
          any = true;
          if (is(j, "(") || is(j, "[") || is(j, "{") || (!defaulted && is(j, "<")))
            ++depth;
          else if (is(j, ")") || is(j, "]") || is(j, "}") || (!defaulted && is(j, ">")))
            --depth;
          else if (!defaulted && is(j, ">>"))
            depth -= 2;
          else if (depth == 0 && (is(j, "=") || is(j, "...")))
            defaulted = true;
          else if (depth == 0 && is(j, ","))
          {
            if (!defaulted)
              return false;
            defaulted = false;
          }
        }
        return !any || defaulted || (to == from + 1 && is(from, "void"));
      };
      struct Frame
      {
        std::string name; // (the class the brace opens, "" for none)
        size_t firstConstructor = SIZE_MAX;
        bool hasDefault = false, inherits = false;
      };
      std::vector<Frame> frames;
      std::vector<std::pair<size_t, std::string>> inserts; // (offset in s, text)
      for (size_t k = 0; k < pieces.size(); ++k)
      {
        if (is(k, "{"))
        {
          std::vector<std::string> head;
          for (size_t j = k; j-- > 0 && !is(j, ";") && !is(j, "{") && !is(j, "}");)
            head.insert(head.begin(), text(j));
          frames.push_back({classHeadName(head)});
          continue;
        }
        if (is(k, "}"))
        {
          if (frames.empty())
            continue;
          Frame frame = frames.back();
          frames.pop_back();
          if (!frame.name.empty() && frame.firstConstructor != SIZE_MAX && !frame.hasDefault && !frame.inherits)
          {
            inserts.push_back({frame.firstConstructor, frame.name + "() = delete; "});
            ++deleted;
          }
          continue;
        }
        if (frames.empty() || frames.back().name.empty())
          continue;
        Frame& frame = frames.back();
        if (is(k, "using"))
        {
          size_t end = k;
          bool qualified = false, alias = false;
          while (end < pieces.size() && !is(end, ";") && !is(end, "{") && !is(end, "}"))
          {
            qualified = qualified || is(end, "::");
            alias = alias || is(end, "=");
            ++end;
          }
          if (qualified && !alias && !is(k + 1, "namespace"))
            frame.inherits = true;
          continue;
        }
        if (!pieces[k].word || text(k) != frame.name || !is(k + 1, "("))
          continue;
        // (its specifiers before it, back to where its declaration starts)
        size_t first = k, templateOpen = SIZE_MAX, templateClose = SIZE_MAX;
        while (first > 0)
        {
          size_t p = first - 1;
          if (pieces[p].word && (text(p) == "inline" || text(p) == "constexpr" || text(p) == "consteval" || text(p) == "explicit" ||
                                 text(p) == "implicit"))
            first = p;
          else if (is(p, "]") && p > 0 && is(p - 1, "]") && opening(p) != pieces.size())
            first = opening(p);
          else if (is(p, ")") && opening(p) != pieces.size() && opening(p) > 0 &&
                   (is(opening(p) - 1, "explicit") || is(opening(p) - 1, "implicit") || is(opening(p) - 1, "__attribute__")))
            first = opening(p) - 1;
          else if ((is(p, ">") || is(p, ">>")) && opening(p) != pieces.size() && opening(p) > 0 && is(opening(p) - 1, "template"))
          {
            templateOpen = opening(p);
            templateClose = p;
            first = templateOpen - 1;
          }
          else
            break;
        }
        auto startsDeclaration = [&](size_t at)
        {
          return at > 0 && (is(at - 1, ";") || is(at - 1, "{") || is(at - 1, "}") ||
                            (is(at - 1, ":") && at >= 2 && (is(at - 2, "public") || is(at - 2, "protected") || is(at - 2, "private"))));
        };
        bool declarationStart = startsDeclaration(first);
        // (a template's head and a requires clause before it, `template <typename U> requires (...) && C<U> T(U&&)`:
        // back over whole brackets to where the declaration starts, which is the head's `template`)
        if (!declarationStart && templateOpen == SIZE_MAX)
        {
          size_t back = first;
          bool clause = false;
          while (back > 0 && !startsDeclaration(back))
          {
            size_t p = back - 1;
            if (is(p, ")") || is(p, "]") || is(p, "}") || is(p, ">") || is(p, ">>"))
            {
              size_t open = opening(p);
              if (open == pieces.size())
                break;
              back = open;
            }
            else
            {
              clause = clause || is(p, "requires");
              back = p;
            }
          }
          if (clause && startsDeclaration(back) && is(back, "template") && is(back + 1, "<"))
          {
            templateOpen = back + 1;
            templateClose = closing(templateOpen, true);
            first = back;
            declarationStart = templateClose != pieces.size();
          }
        }
        size_t close = closing(k + 1, false);
        // (not a member that a function returns the class from, `Node (*make)(int);`)
        if (!declarationStart || close == pieces.size() || is(k + 2, "*") || is(k + 2, "&") || is(close + 1, "(") || is(close + 1, "["))
          continue;
        if (eachDefaulted(k + 2, close) && (templateOpen == SIZE_MAX || eachDefaulted(templateOpen + 1, templateClose)))
          frame.hasDefault = true;
        if (frame.firstConstructor == SIZE_MAX)
          frame.firstConstructor = pieces[first].begin;
      }
      if (inserts.empty())
        return s;
      // (a nested class closes before the class around it, whose first constructor may come after it)
      std::sort(inserts.begin(), inserts.end());
      std::string out = s;
      for (auto it = inserts.rbegin(); it != inserts.rend(); ++it)
        out.insert(it->first, it->second);
      return out;
    }

#include "FileConverterPreprocessorLines.inl"
#include "FileConverterTokens.inl"
#include "FileConverterFmt.inl"
#include "FileConverterLibraryNames.inl"
#include "FileConverterDeclarations.inl"
#include "FileConverterBodies.inl"
#include "FileConverterC.inl"
    // C++: an integer division whose quotient C++ converts to a floating type implicitly (Blender's versioning_290.cc
    // `float s_x = scene->r.xsch / image_size_x;`), which kpp refuses ("an integer division converted to float: it
    // truncates first"), is written as the conversion C++ makes, `float(scene->r.xsch / image_size_x)`: each the walks
    // noted (GlobalScope::convertedDivisionsOf, FlowChecks' floatContext), with the type converted to (`float`,
    // `double`). The division is the whole value there (through parentheses), so the conversion closes where the value
    // ends. The walks note too a division whose type they do not know, of an integer and a macro's name (`UI_UNIT_Y * 1 /
    // 3`), and a macro's name alone, written out here where its text is a division by an integer (node_intern.hh's
    // `#define NODE_DYS (U.widget_unit / 2)`), where the target is itself floating: C++'s conversion to the type it
    // converts the value to anyway changes no result, whatever the value's type. C's are cIntegerDivisionToFloating's.
    void writeConvertedDivisions()
    {
      std::vector<std::pair<Expr*, std::string>> divisions = global.convertedDivisionsOf(*in.parsed);
      // (an argument of C's math functions where the walk does not know them, a conversion without the library's:
      // Blender's image_gen.cc `floorf(y / checker_size)`, `f` ones float, the others double)
      forEachNode(in.parsed->decls, [&](Node* n)
      {
        auto* call = static_cast<CallExpr*>(n);
        if (n->kind != NodeKind::CallExpr || !call->callee || call->callee->kind != NodeKind::NameExpr ||
            static_cast<NameExpr*>(call->callee)->resolved || static_cast<NameExpr*>(call->callee)->name.parts.size() != 1 ||
            call->callee->token >= toks.size())
          return;
        std::string name(spelling(call->callee->token));
        bool single = name.size() > 1 && name.back() == 'f' && cMathDoubleParameters(name.substr(0, name.size() - 1));
        const std::vector<int>* parameters = single ? cMathDoubleParameters(name.substr(0, name.size() - 1)) : cMathDoubleParameters(name);
        if (!parameters)
          return;
        for (int index : *parameters)
          if (size_t(index) < call->args.size())
            if (Expr* division = integerDivisionOf(call->args[index]))
              divisions.push_back({division, single ? "float" : "double"});
      });
      for (auto& [value, type] : divisions)
      {
        if (value->token >= toks.size())
          continue;
        if (value->kind == NodeKind::NameExpr)
        {
          std::string name(spelling(value->token));
          const std::string* macro = objectMacroUseAt(name, toks[value->token].offset);
          if (!macro || !textDividesByInteger(*macro))
            continue;
          insertBefore(toks[value->token].offset, type + "(");
          insert(endOffset(value->token), ")");
          counts.add("integer divisions converted to a floating type, as C++ converts them");
          continue;
        }
        uint32_t first = cFirstToken(value);
        if (value->kind != NodeKind::BinaryExpr || first >= toks.size() || !toks[value->token].is(P::Slash) || first > value->token)
          continue;
        insertBefore(toks[first].offset, type + "(");
        insert(cExpressionEnd(first), ")");
        counts.add("integer divisions converted to a floating type, as C++ converts them");
      }
    }
    // An integer `/` (through parentheses) as the walk typed it: null for any other.
    static Expr* integerDivisionOf(Expr* e)
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      if (!e || e->kind != NodeKind::BinaryExpr || static_cast<BinaryExpr*>(e)->isKeyword || P(static_cast<BinaryExpr*>(e)->op) != P::Slash ||
          static_cast<BinaryExpr*>(e)->call != OperatorCall::Builtin || !e->ty)
        return nullptr;
      const Ty* t = e->ty->isReference() ? e->ty->inner : e->ty;
      return t && (t->kind == TyKind::Int || t->kind == TyKind::Char || t->kind == TyKind::Bool) ? e : nullptr;
    }
    // Whether a macro's text is a division by an integer literal, as a whole (`(U.widget_unit / 2)`, `a * b / 2`): no
    // operator of lower precedence than `/` outside parentheses, and no floating literal in it.
    static bool textDividesByInteger(std::string_view text)
    {
      while (!text.empty() && isspace((unsigned char)text.front()))
        text.remove_prefix(1);
      while (!text.empty() && isspace((unsigned char)text.back()))
        text.remove_suffix(1);
      if (text.size() >= 2 && text.front() == '(' && text.back() == ')')
      {
        int depth = 0;
        size_t close = 0;
        for (; close < text.size(); ++close)
          if (text[close] == '(')
            ++depth;
          else if (text[close] == ')' && --depth == 0)
            break;
        if (close + 1 == text.size())
          return textDividesByInteger(text.substr(1, text.size() - 2));
      }
      for (size_t i = 0; i < text.size(); ++i)
        if (text[i] == '.' && ((i > 0 && isdigit((unsigned char)text[i - 1])) || (i + 1 < text.size() && isdigit((unsigned char)text[i + 1]))))
          return false; // (a floating literal)
      if (text.find("float") != std::string_view::npos || text.find("double") != std::string_view::npos)
        return false;
      int depth = 0;
      size_t slash = std::string_view::npos;
      for (size_t i = 0; i < text.size(); ++i)
      {
        char c = text[i];
        if (c == '(' || c == '[' || c == '{')
          ++depth;
        else if (c == ')' || c == ']' || c == '}')
          --depth;
        else if (depth > 0)
          continue;
        else if (c == '/')
        {
          if (i + 1 < text.size() && (text[i + 1] == '/' || text[i + 1] == '*' || text[i + 1] == '='))
            return false;
          slash = i;
        }
        else if (std::string_view("+-?:,<>=|&^!~\"'").find(c) != std::string_view::npos)
          return false;
      }
      if (slash == std::string_view::npos)
        return false;
      std::string_view divisor = text.substr(slash + 1);
      while (!divisor.empty() && isspace((unsigned char)divisor.front()))
        divisor.remove_prefix(1);
      if (divisor.empty() || !isdigit((unsigned char)divisor.front()))
        return false;
      for (char c : divisor)
        if (!isdigit((unsigned char)c) && std::string_view("uUlL").find(c) == std::string_view::npos && !isspace((unsigned char)c))
          return false;
      return true;
    }

    // A macro's use at the offset, written out as `written`, between the marks that the merge finds it by (--convert-marks).
    // A mark right after a division's `/` would make `//`, a line comment to all that reads the marked text: the rest of the
    // line would be lost to the merge and to withTopLevelStaticsDropped, silently.
    std::string marked(uint32_t offset, const std::string& written) const
    {
      auto space = [](std::string_view before) { return before.ends_with('/') && !before.ends_with("*/") ? " " : ""; };
      const std::string id = in.path.filename().string() + ":@" + std::to_string(offset);
      return space(text.substr(0, offset)) + ("/*kpp:if " + id) + "*/" + written + space(written) + "/*kpp:endif " + id + "*/";
    }

    std::string run()
    {
      collectScopeRanges(in.parsed->decls, "", toks, symbols, scopeRanges);
      collectLocals(in.parsed->decls);
      collectDirectiveRanges();
      collectStdDirectiveRanges();
      collectOwnStdSpecializations();
      collectLeakedRanges();
      collectReadRanges();
      if (!in.c)
        collectUsingDeclarations();
      std::unordered_set<const Stmt*> switchBodies;
      forEachNode(in.parsed->decls, [&](Node* n)
      {
        if (n->kind == NodeKind::SwitchStmt)
          switchBodies.insert(static_cast<SwitchStmt*>(n)->body);
        else if (auto* b = static_cast<BlockStmt*>(n); n->kind == NodeKind::BlockStmt && !in.c && b->token < toks.size() && toks[b->token].is(P::LBrace) &&
                 b->endToken > b->token && b->endToken < toks.size() && toks[b->endToken].is(P::RBrace) && !b->implicitElse && !switchBodies.count(b))
          bodyBlocks.push_back({toks[b->token].offset, toks[b->endToken].offset, b});
        if (auto* f = static_cast<FunctionDecl*>(n); n->kind == NodeKind::FunctionDecl && f->body && !in.c &&
            f->body->token < toks.size() && f->endToken > 0 && f->endToken <= toks.size())
          if (Decl* cls = (f->flags & DF_Friend) ? nullptr : global.owningClass(f))
            memberBodies.push_back({toks[f->body->token].offset, endOffset(f->endToken - 1), cls});
        if (n->kind == NodeKind::ClassDecl && !in.c)
          for (Decl* m : static_cast<ClassDecl*>(n)->members)
            if (auto* f = static_cast<FunctionDecl*>(m); m && m->kind == NodeKind::FunctionDecl && (m->flags & DF_Friend) && !f->name.empty())
            {
              // (the names in the body of a friend defined in the class are looked up as in a member's, [basic.lookup.unqual])
              if (f->body && f->body->token < toks.size() && f->endToken > 0 && f->endToken <= toks.size())
                memberBodies.push_back({toks[f->body->token].offset, endOffset(f->endToken - 1), static_cast<ClassDecl*>(n)});
              if (uint32_t own = f->name.parts.size() == 1 && f->name.last().special == 0 ? declaratorOwnName(toks, f, f->name) : UINT32_MAX; own != UINT32_MAX)
                friendNames[std::string(spelling(own))].push_back({toks[own].offset, endOffset(own)});
            }
        collectStreamClassRange(n);
        if (n->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(n)->isKeyword)
          noteOperator(static_cast<BinaryExpr*>(n)->op, n->token);
        else if (n->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(n)->isKeyword)
          noteOperator(static_cast<UnaryExpr*>(n)->op, n->token);
        if (!in.c && (n->kind == NodeKind::UsingAliasDecl || n->kind == NodeKind::VariableDecl))
          collectAliasOfItsName(static_cast<Decl*>(n));
        if (!in.c && (n->kind == NodeKind::CallExpr || n->kind == NodeKind::FunctionalCastExpr))
          noteArgumentsAfterTexts(n->kind == NodeKind::CallExpr ? static_cast<CallExpr*>(n)->args : static_cast<FunctionalCastExpr*>(n)->args);
        if (n->kind == NodeKind::NameExpr)
          nameExprTokens.insert(n->token);
        else if (n->kind == NodeKind::LabelStmt)
          labelTokens.insert(n->token);
        else if (n->kind == NodeKind::EnumeratorDecl)
          enumeratorTokens.insert(n->token);
        else if (n->kind == NodeKind::EnumDecl || n->kind == NodeKind::UsingNameDecl)
          collectCloserEnumerators(n);
        else if (auto* call = static_cast<const CallExpr*>(n); n->kind == NodeKind::CallExpr && call->callee &&
                 call->callee->kind == NodeKind::NameExpr && static_cast<const NameExpr*>(call->callee)->name.parts.size() == 1 &&
                 !static_cast<const NameExpr*>(call->callee)->name.global)
          bareCallAt.emplace(call->callee->token, call);
        else if (n->kind == NodeKind::CallExpr && call->callee && call->callee->kind == NodeKind::NameExpr)
          qualifiedCallAt.emplace(call->callee->token, call);
        else if (auto* b = static_cast<BinaryExpr*>(n); n->kind == NodeKind::BinaryExpr && !in.c && !b->isKeyword &&
                 P(b->op) == P::Pipe && b->lhs && b->rhs && b->rhs->kind == NodeKind::NameExpr)
        {
          if (uint32_t name = reverseAdaptorAt(b->token); name != UINT32_MAX)
            reversePipes[name] = {leftmostTokenOf(b->lhs), b->token, name + 4};
        }
        else if (const Type* trailing = n->kind == NodeKind::FunctionDecl ? static_cast<const FunctionDecl*>(n)->trailingReturn
                                        : n->kind == NodeKind::LambdaExpr ? static_cast<const LambdaExpr*>(n)->returnType
                                                                          : nullptr)
        {
          if (uint32_t first = leftmostTypeToken(trailing); first > 0 && first < toks.size() && toks[first - 1].is(P::Arrow))
            trailingReturnTypes.insert(first);
        }
      });
      seedHeaderMacros();
      collectIteratorClassParameters();
      convertPreprocessor();
      if (in.c)
        cCollectMacroPacked(in.parsed->decls);
      convertBlanked();
      collectMacroLocals();
      convertTokens();
      convertDecls(in.parsed->decls, true);
      nameDirectivesOwnFunctions();
      if (!in.c)
        writeConvertedDivisions();
      fmtOwnCallsByTokens();
      dropExplicitInstantiationsWithoutEffect();
      separateCEllipses();
      if (in.c)
      {
        convertC(in.parsed->decls);
        cQualifyStructEnumerators(in.parsed->decls);
        cRenameTags();
        cWestConst();
        cArrayParameters(in.parsed->decls);
        cFunctionTypedefs();
        cCastChains();
      }
      removeUnparsedDefinitions();
      // (the printf rewrite's closings after its arguments: after every other edit there)
      edits.insert(edits.end(), backEdits.begin(), backEdits.end());
      // By offset; at the same offset the longest first, so that a removal cancels the edits inside it (but an
      // insertClosing's insertion first, then an insertBefore's, before the replacement there, and then an insertFirst's).
      auto byOffset = [](const Edit& a, const Edit& b)
      {
        if (a.offset != b.offset)
          return a.offset < b.offset;
        if (a.closes != b.closes)
          return a.closes;
        if (a.before != b.before)
          return a.before;
        if ((a.firstOf != 0) != (b.firstOf != 0))
          return b.firstOf != 0;
        return a.length > b.length;
      };
      std::stable_sort(edits.begin(), edits.end(), byOffset);
      // C: an enumeration stepped by ++ or -- or given a compound assignment (cEnumerationStep), now that the edits inside
      // its operand are known, which is written twice: `i = (step)(i + 1)`. (Before the local macros: a step in a macro's
      // argument goes with it.)
      if (!cEnumerationSteps.empty())
      {
        for (const CEnumerationStep& step : cEnumerationSteps)
        {
          std::string operand = applyEdits(edits, step.operandBegin, step.operandEnd, true);
          std::string type = step.type.empty() ? "decltype(" + operand + ")" : step.type;
          if (!step.compound.empty()) // (`x |= v`: `x = (T)(x | v)`)
          {
            edits.push_back({step.opBegin, step.opEnd - step.opBegin, "= (" + type + ")(" + operand + " " + step.compound});
            edits.push_back({step.valueEnd, 0, ")"});
            continue;
          }
          std::string assignment = " = (" + type + ")(" + operand + (step.increment ? " + 1)" : " - 1)");
          if (step.postfix)
            edits.push_back({step.opBegin, step.opEnd - step.opBegin, assignment});
          else
          {
            edits.push_back({step.opBegin, step.opEnd - step.opBegin, ""});
            edits.push_back({step.operandEnd, 0, assignment});
          }
        }
        std::stable_sort(edits.begin(), edits.end(), byOffset);
      }
      // C: a local whose initialization a goto jumps past (cGotosPastInitializations), declared, then assigned, by its name
      // with the edits in it: `SignalCallback *data; data = ...;`.
      if (!cSplitInitializations.empty())
      {
        for (const CSplitInitialization& split : cSplitInitializations)
          edits.push_back({split.nameEnd, split.assign + 1 - split.nameEnd,
                           "; " + applyEdits(edits, split.nameBegin, split.nameEnd, true) + " ="});
        std::stable_sort(edits.begin(), edits.end(), byOffset);
      }
      // C: a void* given to a pointer to an unnamed struct (cConvertPointer), cast to the type of what it is assigned to,
      // now that the edits inside that are known: `(decltype(item->slots))SDL_calloc(...)`.
      if (!cDecltypeCasts.empty())
      {
        for (const CDecltypeCast& cast : cDecltypeCasts)
        {
          std::string assigned = applyEdits(edits, cast.assignedBegin, cast.assignedEnd, true);
          cWriteCast(cast.value, "decltype(" + assigned + ")", cast.label, true);
        }
        std::stable_sort(edits.begin(), edits.end(), byOffset);
      }
      // printf's `*` widths and precisions, now that the rewrites inside them are known
      applyPrintfStars();
      // {fmt}'s calls whose fields read their arguments out of order, now that the rewrites inside them are known
      applyFmtReordered(byOffset);
      // Local macros, now that their arguments' rewrites are known: each use becomes one replacement,
      // which cancels the edits inside it; the innermost first, as a use inside another's argument
      // is part of that argument. (The uses are in source order: one inside another comes after it.)
      if (!localMacroUses.empty())
      {
        std::vector<int> depth(localMacroUses.size(), 0);
        std::vector<size_t> open;
        int deepest = 0;
        for (size_t u = 0; u < localMacroUses.size(); ++u)
        {
          while (!open.empty() && localMacroUses[open.back()].end <= localMacroUses[u].begin)
            open.pop_back();
          depth[u] = int(open.size());
          deepest = std::max(deepest, depth[u]);
          open.push_back(u);
        }
        for (int level = deepest; level >= 0; --level)
        {
          for (size_t u = 0; u < localMacroUses.size(); ++u)
            if (depth[u] == level)
            {
              const LocalMacroUse& use = localMacroUses[u];
              std::vector<std::string> args, spellings;
              for (auto [b, e] : use.args)
              {
                args.push_back(applyEdits(edits, b, e, true));
                spellings.push_back(std::string(text.substr(b, e - b)));
              }
              noteFmtMacroArguments(use.args, args);
              std::string expansion = rewriteVariantText(rewriteFmtText(rewritePrintfText(expandMacro(*use.macro, args, use.begin, &spellings))));
              // (this file's renamed names renamed in it, as in the file's code: in C++ its aliases, fileRenamesIn)
              expansion = fileRenamesIn(in.c ? cRenameTagsIn(expansion) : expansion, use.begin);
              expansion = unwrapSwitchOfEveryValue(std::move(expansion));
              if (level == 0 && !inFunctionBody(use.begin))
                expansion = unwrapDeclaratorNamesIn(expansion);
              // (C++: its converting constructors and conversion operators in a class's body, and in a class it defines,
              // `implicit` as the parse's are, implicitInClassExpansion)
              if (level == 0 && !in.c && !inFunctionBody(use.begin))
              {
                uint32_t before = uint32_t(std::lower_bound(toks.begin(), toks.end(), use.begin, [](const Token& t, uint32_t o) { return t.offset < o; }) - toks.begin());
                bool atDeclaration = before == 0 || toks[before - 1].is(P::Semi) || toks[before - 1].is(P::LBrace) || toks[before - 1].is(P::RBrace) ||
                                     (toks[before - 1].is(P::Colon) && before >= 2 &&
                                      (toks[before - 2].is(Kw::public_) || toks[before - 2].is(Kw::protected_) || toks[before - 2].is(Kw::private_)));
                int marked = 0, unmarked = 0;
                expansion = implicitInClassExpansion(expansion, classNameAround(use.begin), atDeclaration, marked, unmarked);
                if (marked)
                  counts.add("implicit added to the converting constructors and conversion operators of a macro's expansion", marked);
                if (unmarked)
                  counts.add("explicit removed from the constructors and conversion operators of a macro's expansion", unmarked);
                int deleted = 0;
                expansion = deletedDefaultInClassExpansion(expansion, deleted);
                if (deleted)
                  counts.add("default constructors C++ does not have deleted in the classes a macro's expansion defines", deleted);
              }
              // A statement macro in the do/while form, used as a statement (`blueprintAssert(x);`):
              // its body without the wrapper, which only made the use one statement. The use's `;`
              // goes with it; a body of several statements keeps braces, and so does one before an
              // `else` (`if (a) M(x); else`, where an `if` of its own would take the else). An empty
              // body is nothing, but `{}` where it is an if's, an else's, a loop's or a do's statement
              // (opus's `if (OPUS_CHECK_ARRAY(pcm, n)) OPUS_PRINT_INT(n);`), whose place the statement
              // after it would take; with marks its `;` stays for the merge, which writes that.
              uint32_t end = use.end;
              if (level == 0)
                if (std::optional<std::string> body = doWhileBody(expansion))
                {
                  size_t semicolon = text.find_first_not_of(" \t", use.end);
                  size_t next = semicolon == std::string_view::npos ? semicolon : text.find_first_not_of(" \t\r\n", semicolon + 1);
                  bool elseNext = next != std::string_view::npos && text.compare(next, 4, "else") == 0 &&
                                  (next + 4 == text.size() || !isIdentChar(text[next + 4]));
                  if (semicolon != std::string_view::npos && text[semicolon] == ';')
                  {
                    bool statementOfItsOwn = elseNext || (!convertMarks && !followsStatementOrLabel(use.begin));
                    expansion = body->empty() ? std::string(statementOfItsOwn ? "{}" : "")
                                              : oneStatement(*body) && !elseNext ? *body : "{ " + *body + " }";
                    // (one that is nothing in this configuration, the final build's ASSERT_RENDER_THREAD,
                    // keeps its `;` after the marks: the merge writes the other configurations' text
                    // as `if constexpr (!config::finalRelease) { release_assert(...); }`)
                    if (!body->empty() || !convertMarks || elseNext)
                      end = uint32_t(semicolon + 1);
                    counts.add("do/while statement macros written without the wrapper");
                  }
                }
              if (level == 0)
              {
                // (a switch of the expansion's with a label nested in another statement: SDL's DUFFS_LOOP4, before its
                // breaks are read, which are a loop's there)
                std::vector<uint32_t> jumpsAt;
                expansion = rewriteNestedCaseLabels(expansion, use.begin, &jumpsAt);
                // (labels, where the use is a label or a label's value: joined into one, joinedMacroLabels)
                auto tokenAt = [&](uint32_t at)
                { return size_t(std::lower_bound(toks.begin(), toks.end(), at, [](const Token& t, uint32_t o) { return t.offset < o; }) - toks.begin()); };
                if (size_t after = tokenAt(end); after > 0 && labelsWrittenBy(expansion, tokenAt(use.begin), after - 1))
                {
                  expansion = joinedMacroLabels(expansion);
                  counts.add("label macros written out at their uses as labels");
                }
                bool endsCase = false, takesSemicolon = false;
                size_t next = text.find_first_not_of(" \t\r\n", end);
                bool semicolonAfter = end == use.end && next != std::string_view::npos && text[next] == ';';
                expansion = dropTrailingBreaksInExpansion(expansion, labelAfterUse(end), semicolonAfter, &endsCase, &takesSemicolon, &jumpsAt,
                                                          caseEndingStatements.count(use.begin) != 0);
                if (endsCase)
                  withdrawFallthrough(use.begin);
                if (takesSemicolon)
                  end = uint32_t(next + 1); // (`HANDLE_CASE(...);`: the use's `;` was its break's)
                // (C: the functions a use at file scope declares through their type's alias and defines, or the file or
                // another file does, without that declaration, cFunctionsDeclaredByTypeIn)
                if (in.c && atFileScope(use.begin) && expansion.find(';') != std::string::npos)
                {
                  if (!cFileFunctionsRead)
                  {
                    cFileFunctionsRead = true;
                    for (Decl* d : in.parsed->decls)
                      if (auto* f = static_cast<FunctionDecl*>(d); d->kind == NodeKind::FunctionDecl && f->body &&
                                                                   f->name.parts.size() == 1 && f->name.last().symbol != UINT32_MAX)
                        cFileFunctions.insert(std::string(symbols.name(f->name.last().symbol)));
                  }
                  int declaredByType = 0;
                  expansion = cFunctionsDeclaredByTypeIn(expansion, cFileFunctions, definedFunctions, declaredByType);
                  if (declaredByType)
                    counts.add("C functions a macro's expansion at file scope declares through their type's alias: the "
                               "declarations removed (the function's)", declaredByType);
                }
                // (C: the statics a use at file scope declares, `private` as the parse's are, cPrivateStatics)
                int privateStatics = 0;
                if (in.c && cPrivate && expansion.find("static") != std::string::npos && atFileScope(use.begin))
                  expansion = cPrivateStatics(expansion, cSharedStatics, privateStatics);
                if (privateStatics)
                  counts.add("C statics of a macro's expansion at file scope written private", privateStatics);
              }
              // (marked: the macro may be defined otherwise in the other configuration, Lua's api_check
              // an assert in one and a check that aborts in the other; the use's offset is its id)
              if (convertMarks)
                expansion = marked(use.begin, expansion);
              // (what goes before its expansion, which would cancel it: C's cast of the argument that the use starts,
              // cMathArguments', and C++'s `private` of a declaration whose template header the use writes, writePrivate)
              if (auto before = cBeforeMacroUse.find(use.begin); before != cBeforeMacroUse.end())
                expansion = before->second + expansion;
              edits.push_back({use.begin, end - use.begin, expansion});
            }
          std::stable_sort(edits.begin(), edits.end(), byOffset);
        }
      }
      // C: the uses of macros whose expansion declares (Preprocessed::declarationUses), now that the edits inside the
      // arguments they keep are known (a local macro's use there too): each becomes one replacement, which cancels the
      // edits inside it, and keeps what is inserted at an argument's end (`GUARD_OF(struct guard, inner)`'s tag renamed,
      // cRenameTags) or at the use's start, which a separator's replacement starting there would cancel.
      if (preprocessed && !preprocessed->declarationUses.empty())
      {
        for (const Preprocessed::DeclarationUse& use : preprocessed->declarationUses)
        {
          std::vector<std::string> args;
          for (auto [b, e] : use.args)
            args.push_back(applyEdits(edits, b, e, true));
          // (the expansion's own text with this file's renamed statics renamed, fileRenamesIn, as the arguments' are:
          // OpenSSL's decode_der2key.c's `#define dh_free (free_key_fn *)DH_free` in a use of its MAKE_DECODER; not the
          // part of a word an argument's text is pasted to, `name##_desc`)
          auto renamedPiece = [&](size_t k) -> std::string
          {
            const std::string& piece = use.pieces[k];
            size_t from = 0, to = piece.size();
            if (k > 0 && !args[k - 1].empty() && isIdentChar(args[k - 1].back()))
              while (from < to && isIdentChar(piece[from]))
                ++from;
            if (k < args.size() && !args[k].empty() && isIdentChar(args[k].front()))
              while (to > from && isIdentChar(piece[to - 1]))
                --to;
            return piece.substr(0, from) + fileRenamesIn(piece.substr(from, to - from), use.begin) + piece.substr(to);
          };
          std::string written = applyEdits(edits, use.begin, use.begin, true);
          for (size_t k = 0; k < use.args.size(); ++k)
            written += renamedPiece(k) + args[k];
          edits.push_back({use.begin, use.end - use.begin, written + renamedPiece(use.pieces.size() - 1)});
          counts.add("C declarations through a macro written as its expansion");
        }
        std::stable_sort(edits.begin(), edits.end(), byOffset);
      }
      // Argument macros, now that their arguments' rewrites (this->, renames) are known: each use
      // becomes one replacement, which cancels the edits inside it.
      if (!argumentMacroUses.empty())
      {
        for (const ArgumentMacroUse& use : argumentMacroUses)
        {
          std::vector<std::string> args, spellings;
          for (auto [b, e] : use.args)
          {
            args.push_back(applyEdits(edits, b, e));
            spellings.push_back(std::string(text.substr(b, e - b)));
          }
          bool endsCase = false, takesSemicolon = false;
          size_t next = text.find_first_not_of(" \t\r\n", use.end);
          bool semicolonAfter = next != std::string_view::npos && text[next] == ';';
          noteFmtMacroArguments(use.args, args);
          std::string expansion = dropTrailingBreaksInExpansion(rewriteVariantText(rewriteFmtText(rewritePrintfText(expandArguments(*use.replacement, args, spellings)))),
                                                                labelAfterUse(use.end), semicolonAfter, &endsCase, &takesSemicolon, nullptr,
                                                                caseEndingStatements.count(use.begin) != 0);
          if (endsCase)
            withdrawFallthrough(use.begin);
          edits.push_back({use.begin, (takesSemicolon ? uint32_t(next + 1) : use.end) - use.begin, expansion});
        }
        std::stable_sort(edits.begin(), edits.end(), byOffset);
      }
      // The file's anonymous variants (Variants::anonymous): their uses, and the unions it declares.
      if (variants)
        if (auto anonymous = variants->anonymous.find(&in); anonymous != variants->anonymous.end())
          for (const AnonymousVariantUse& use : anonymous->second)
          {
            VariantDeclaration v;
            v.info = &variants->all[use.info];
            v.member = true;
            v.anonymous = true;
            v.declares = use.declares;
            v.begin = toks[use.start].offset;
            v.end = toks[use.close].is(P::Shr) ? toks[use.close].offset + 1 : endOffset(use.close); // (`>>` closes another too)
            v.memberStart = uint32_t(text.size());
            for (auto [a0, a1] : use.args)
              v.args.push_back({toks[a0].offset, endOffset(a1 - 1)});
            variantDeclarations.push_back(std::move(v));
            counts.add(use.declares ? "anonymous std::variant types to union enum" : "anonymous std::variant types written as their union");
          }
      // std::variant declarations and uses, now that the edits inside their types and arguments are known.
      if (!variantDeclarations.empty() || !variantUses.empty())
      {
        for (const VariantDeclaration& v : variantDeclarations)
        {
          if (!v.declares)
          {
            edits.push_back({v.begin, v.end - v.begin, unionNameAt(*v.info, v.begin)});
            continue;
          }
          size_t lineStart = v.memberStart;
          std::string indent;
          for (size_t p = lineStart; p < text.size() && (text[p] == ' ' || text[p] == '\t'); ++p)
            indent += text[p];
          std::string list;
          for (size_t a = 0; a < v.args.size() && a < v.info->alternatives.size(); ++a)
          {
            std::string type = applyEdits(edits, v.args[a].first, v.args[a].second);
            // A block's union names its blocks' classes as written (they have no qualified name),
            // the others qualified as any union's (an alternative named String hides the type); a local class's member's
            // those of the local classes around it through them (qualifiedAlternativeType).
            if (!v.info->localTypes.count(normalizedSpelling(type)) || !v.info->classesAround.empty())
              type = v.anonymous ? qualifiedAlternativeType(type, *v.info, v.begin, true) : qualifiedAlternativeType(type, *v.info, v.memberStart);
            list += std::string(list.empty() ? "" : ", ") + "{" + v.info->alternatives[a].name + ", " + type + "}";
          }
          // std::variant's ==, the same alternative with equal values; a template, so that as for
          // std::variant an alternative without == matters only where two unions are compared.
          const std::string& u = v.info->unionName;
          std::string equality = indent + "  template<typename Other> requires (std::isSame<Other, " + u + ">)\n" + indent +
                                 "  bool operator==(const Other& other) const\n" + indent + "  {\n" + indent + "    for constexpr (auto a : alternatives(" + u +
                                 "))\n" + indent + "      if (*this == a.tag)\n" + indent + "        return other == a.tag && (*this)[a] == other[a];\n" + indent +
                                 "    return false;\n" + indent + "  }\n";
          // std::get<T>, std::holds_alternative<T> and std::get_if<T> for a T only an instantiation
          // knows (a template's parameter): the alternative of type T, by the union's alternatives.
          std::string loop = "for constexpr (auto a : alternatives(" + u + ")) if constexpr (std::isSame<a.type, T>) ";
          std::string generic = indent + "  template<typename T>\n" + indent + "  T& get() { " + loop + "return (*this)[a]; }\n" + indent +
                                "  template<typename T>\n" + indent + "  const T& get() const { " + loop + "return (*this)[a]; }\n" + indent +
                                "  template<typename T>\n" + indent + "  bool holds() const { " + loop + "return *this == a.tag; return false; }\n" + indent +
                                "  template<typename T>\n" + indent + "  T* getIf() { " + loop + "return *this == a.tag ? &(*this)[a] : nullptr; return nullptr; }\n" +
                                indent + "  template<typename T>\n" + indent + "  const T* getIf() const { " + loop +
                                "return *this == a.tag ? &(*this)[a] : nullptr; return nullptr; }\n" +
                                // std::variant's emplace<T>(args...), built where it stays (`=` would
                                // move it: design.md 8.5), and index(), a size_t as std's (a `%zu`
                                // reads 8 bytes, a << writes them).
                                indent + "  template<typename T, typename... Args>\n" + indent + "  T& emplace(Args&&... args) { " + loop +
                                "{ this->~" + u + "(); new (this) " + u + "(a.tag, T(std::forward<Args>(args)...)); return (*this)[a]; } }\n" + indent +
                                "  size_t index() const { return size_t(this->tag()); }\n";
          // std::variant_size_v and get<I>, the alternative at an index only an instantiation knows, beside index(): what
          // the stdlib's visit, variantSize and get<I> ask of a variant, so that a std::visit the converter could not
          // tell the variant of visits the union as std::visit does ([variant.visit]) and a std::variant_size_v of it
          // is its alternatives' number. (Until 2026-12-02 neither was there, and the stdlib's visit of the union,
          // chosen by its index(), was "the constexpr variable count is no constant": OpenTTD's `std::visit(v,
          // param.data)` over a range-for's `const auto &param`, and three more.)
          std::string byIndex = "for constexpr (auto a : alternatives(" + u + ")) if constexpr (i32(a.tag) == I) ";
          std::string alternative = "std::VariantAlternative<I, " + u + ">";
          generic += indent + "  static constexpr i32 size = " + std::to_string(v.info->alternatives.size()) + ";\n" + indent +
                     "  template<i32 I>\n" + indent + "  " + alternative + "& get() & { " + byIndex + "return (*this)[a]; }\n" + indent +
                     "  template<i32 I>\n" + indent + "  const " + alternative + "& get() const& { " + byIndex + "return (*this)[a]; }\n" + indent +
                     "  template<i32 I>\n" + indent + "  " + alternative + "&& get() && { " + byIndex + "return std::move((*this)[a]); }\n";
          std::string declaration = indent + "union enum " + u + "\n" + indent + "{\n" + indent + "  { " + list + " }\n" + equality + generic + indent + "};";
          if (v.anonymous)
          {
            edits.push_back({v.memberStart, 0, "\n" + declaration + "\n"});
            edits.push_back({v.begin, v.end - v.begin, unionNameAt(*v.info, v.begin)});
          }
          else if (v.member)
          {
            edits.push_back({v.memberStart, 0, declaration + "\n"});
            edits.push_back({v.begin, v.end - v.begin, v.info->unionName});
          }
          else
            edits.push_back({v.begin, v.end - v.begin, declaration});
        }
        for (const VariantUse& use : variantUses)
        {
          auto known = callVariant.find(use.calleeToken);
          const VariantInfo* info = known != callVariant.end() ? known->second : nullptr;
          if (known != callVariant.end() && !info)
            continue; // (the library's std::Variant, whose uses are the library's functions)
          if (use.noAlternative)
          {
            // T is no alternative's spelling: through the union's generic accessors, when the
            // argument is known to be one of the converted variants; left as written otherwise
            // (std::get<T> of something else).
            if (!info || use.args.empty() || use.typeSpelling.empty() || isdigit((unsigned char)use.typeSpelling[0]))
              continue;
            std::string arg = applyEdits(edits, use.args[0].first, use.args[0].second);
            std::string type = applyEdits(edits, use.typeBegin, use.typeEnd);
            std::string replacement = use.kind == "get"                 ? "(" + arg + ").template get<" + type + ">()"
                                    : use.kind == "holds_alternative" ? "(" + arg + ").template holds<" + type + ">()"
                                                                      : "((" + arg + ") ? (" + arg + ")->template getIf<" + type + ">() : nullptr)";
            edits.push_back({use.begin, use.end - use.begin, replacement});
            counts.add("std::" + use.kind + " of a template's type on a union enum");
            continue;
          }
          if (!info && use.kind != "visit")
            for (const VariantInfo& v : variants->all)
              if (alternativeFor(v, use.typeSpelling) && variantSeenHere(v) && !(info && info->qualified == v.qualified)) // (a shared member's is one union)
              {
                if (info)
                {
                  info = nullptr; // several variants have this alternative: the argument's declaration has to tell
                  break;
                }
                info = &v;
              }
          const VariantAlternative* alternative = info && use.kind != "visit" ? alternativeFor(*info, use.typeSpelling) : nullptr;
          if (!info || (use.kind != "visit" && !alternative) || (use.kind == "visit" && use.args.size() != 2))
          {
            todo(use.begin, "std::" + use.kind + " on a variant the converter could not tell: left as written");
            continue;
          }
          std::vector<std::string> args;
          for (auto [b, e] : use.args)
            args.push_back(applyEdits(edits, b, e));
          std::string u = info->qualified + "::";
          std::string replacement;
          if (use.kind == "holds_alternative")
            replacement = "((" + args[0] + ") == " + u + alternative->name + ")";
          else if (use.kind == "get")
            replacement = "(" + args[0] + ")[" + u + alternative->name + "]";
          else if (use.kind == "get_if")
            replacement = "(*(" + args[0] + ") == " + u + alternative->name + " ? &(*(" + args[0] + "))[" + u + alternative->name + "] : nullptr)";
          else
          {
            // std::visit(f, x): f called with the alternative x holds, by a switch over the alternatives, in a generic
            // lambda called with f and x. They are the call's arguments, as std::visit's are, and so live until the end
            // of the full expression around it (`std::visit(Pick{}, slot)`'s Pick), and the lambda returns what f
            // returns, a reference too: `std::visit(pick, slot).Add(4)` adds to the alternative pick returns.
            std::string cases;
            for (const VariantAlternative& a : info->alternatives)
              cases += "case " + u + a.name + ": return visitor(value[" + u + a.name + "]); ";
            replacement = "[](auto&& visitor, auto&& value) -> decltype(auto) { switch (value) { " + cases + "} }(" + args[0] + ", " + args[1] + ")";
          }
          edits.push_back({use.begin, use.end - use.begin, replacement});
          counts.add("std::" + use.kind + " on a union enum");
        }
        std::stable_sort(edits.begin(), edits.end(), byOffset);
      }
      // The default template arguments carried from a declaration in this file (carryTemplateDefault), now that the edits
      // inside the declaration's text of them are known, a macro's use there written out included.
      if (!sameFileTemplateDefaults.empty())
      {
        for (const SameFileTemplateDefault& d : sameFileTemplateDefaults)
          edits.push_back({d.at, 0, " = " + applyEdits(edits, d.begin, d.end, true)});
        std::stable_sort(edits.begin(), edits.end(), byOffset);
      }
      // The declarations of a switch's case that a later case names (declareBeforeLabels), now that the edits inside them are
      // known: each on a line before the first label's, or where that stands on the line of the body's `{`, after this.
      for (const SwitchDeclaration& d : switchDeclarations)
      {
        const std::string written = applyEdits(edits, d.begin, d.end, true);
        size_t line = text.rfind('\n', d.label);
        line = line == std::string_view::npos ? 0 : line + 1;
        const std::string indent(text.substr(line, d.label - line));
        size_t next = text.find('\n', d.body);
        const std::string rest(text.substr(d.body, next == std::string_view::npos ? 0 : next - d.body));
        const size_t comment = rest.find_first_not_of(" \t\r");
        const bool ownLine = indent.find_first_not_of(" \t") == std::string::npos && next != std::string_view::npos &&
                             next < d.label && (comment == std::string::npos || rest.compare(comment, 2, "//") == 0);
        if (ownLine)
          edits.push_back({uint32_t(next + 1), 0, indent + written + "\n", true});
        else
          edits.push_back({d.body, 0, " " + written, true});
        const bool betweenSpaces = d.end < text.size() && text[d.end] == ' ' && d.begin > 0 && text[d.begin - 1] == ' ';
        removeWholeLine(d.begin, d.end + (betweenSpaces ? 1 : 0));
        std::stable_sort(edits.begin(), edits.end(), byOffset);
      }
      // Switches with a label nested in another statement (noteNestedCaseLabels), now that the edits inside them are
      // known: each becomes one replacement, which cancels them, the innermost first.
      for (auto [begin, end] : nestedLabelSwitches)
      {
        std::string written = applyEdits(edits, begin, end);
        std::string rewritten = rewriteNestedCaseLabels(written, begin);
        if (rewritten == written)
          continue;
        edits.push_back({begin, end - begin, rewritten});
        std::stable_sort(edits.begin(), edits.end(), byOffset);
      }
      // (continuation lines keep their alignment where the edits change the length before it: AlignContinuations.inl)
      if (std::vector<Edit> moves = alignmentEdits(std::string(text), edits); !moves.empty())
      {
        counts.add("continuation lines moved to keep their alignment", int(moves.size()));
        edits.insert(edits.end(), moves.begin(), moves.end());
        std::stable_sort(edits.begin(), edits.end(), byOffset);
      }
      if (in.c)
        cHoistNestedDefinitions(byOffset);
      std::string out = applyEdits(edits, 0, uint32_t(text.size()));
      // At most two consecutive blank lines where includes and directives used to be (a raw string literal's are its text).
      std::vector<std::pair<size_t, size_t>> literals;
      if (out.find("R\"") != std::string::npos)
        literals = literalRanges(out);
      size_t literal = 0; // the first of them that does not end before the line
      std::string squeezed;
      squeezed.reserve(out.size());
      int blank = 0;
      size_t lineStart = 0;
      for (size_t i = 0; i <= out.size(); ++i)
      {
        if (i == out.size() || out[i] == '\n')
        {
          std::string_view line(out.data() + lineStart, i - lineStart);
          while (literal < literals.size() && literals[literal].second <= lineStart)
            ++literal;
          bool isText = literal < literals.size() && literals[literal].first < lineStart;
          bool isBlank = !isText && line.find_first_not_of(" \t\r") == std::string_view::npos;
          blank = isBlank ? blank + 1 : 0;
          if (blank <= 2)
          {
            squeezed.append(line);
            if (i < out.size())
              squeezed += '\n';
          }
          lineStart = i + 1;
        }
      }
      // `std::name` in text the parser never tokenized (the other branch of an #if, a macro's
      // expansion, where an X-macro list's `PREFIX TYPE` makes `std:: string`): the same renames
      // by text, outside string and character literals, whose text is the program's (until 2026-12-01
      // `"std::vector<int>"` printed "std::Vector<int>": cppinput std_name_in_a_string_literal).
      {
        std::string renamed;
        renamed.reserve(squeezed.size());
        size_t from = 0;
        for (auto [start, end] : literalRanges(squeezed))
        {
          renamed += stdNamesByText(squeezed.substr(from, start - from));
          renamed.append(squeezed, start, end - start);
          from = end;
        }
        renamed += stdNamesByText(squeezed.substr(from));
        squeezed = std::move(renamed);
      }
      std::string named = in.c ? cMathNames(squeezed) : kppNumberNames(cMathNames(squeezed));
      return alignedAsBefore(squeezed, named);
    }

    // The std names of a piece of a file's text renamed as the token pass renames them (run's last step, on text it did not
    // tokenize).
    std::string stdNamesByText(std::string text)
    {
      for (size_t p = text.find("std::"); p != std::string::npos; p = text.find("std::", p + 1))
      {
        if (p > 0 && (isalnum((unsigned char)text[p - 1]) || text[p - 1] == '_'))
          continue;
        size_t s = p + 5;
        while (s < text.size() && (text[s] == ' ' || text[s] == '\t'))
          ++s;
        size_t e = s;
        while (e < text.size() && (isalnum((unsigned char)text[e]) || text[e] == '_'))
          ++e;
        std::string name = text.substr(s, e - s);
        // (Not a name that is the library's spelling of another std name, which the token pass wrote: `std::conjunction`,
        // what `std::conjunction_v` is, where the class std::conjunction is the library's Conjunction. Where it stands as the
        // class alone does, it is a macro's text: until 2026-12-28 `std::conjunction<A, B>::value` stayed there, a member of a
        // bool, abseil's ABSL_INTERNAL_ANY_INVOCABLE_NOEXCEPT_CONSTRAINT_true: cppinput
        // std_class_of_a_logic_trait_in_a_macros_text.)
        static const std::set<std::string> librarySpellings = []
        {
          std::set<std::string> spellings;
          for (const auto& [from, to] : stdNames)
            if (to.compare(0, 5, "std::") == 0)
              if (auto other = stdNames.find(to.substr(5)); other != stdNames.end() && other->second != to)
                spellings.insert(to.substr(5));
          return spellings;
        }();
        if (librarySpellings.count(name) && !namesTraitClass(text, p, e))
          continue;
        auto it = stdNames.find(name);
        std::string to = it != stdNames.end() ? it->second : std::string();
        // `std::enable_if<...>::type`, `std::is_pointer<T>::value`: the trait's type or value, as the token pass has them
        // (until 2026-12-01 such text kept its `::type`, which the library's EnableIf does not have, so OpenTTD's
        // DECLARE_ENUM_AS_ADDABLE declared operator templates no argument made viable: cppinput
        // trait_member_in_a_macro_expansion)
        auto alias = stdNames.find(name + "_t");
        auto variable = name.compare(0, 3, "is_") == 0 ? stdNames.find(name + "_v") : stdNames.end();
        size_t close = std::string::npos;
        if ((alias != stdNames.end() || variable != stdNames.end()) && e < text.size() && text[e] == '<')
          close = closingAngle(text, e + 1);
        if (close != std::string::npos)
        {
          size_t k = close + 1;
          while (k < text.size() && (text[k] == ' ' || text[k] == '\t'))
            ++k;
          size_t m = k + 2;
          while (text.compare(k, 2, "::") == 0 && m < text.size() && (text[m] == ' ' || text[m] == '\t'))
            ++m;
          auto member = [&](std::string_view word) {
            size_t length = word.size();
            return text.compare(k, 2, "::") == 0 && text.compare(m, length, word) == 0 &&
                   (m + length == text.size() || !isIdentChar(text[m + length]));
          };
          if (alias != stdNames.end() && member("type"))
          {
            text.erase(close + 1, m + 4 - (close + 1));
            to = alias->second;
            counts.add("trait class to its type");
          }
          else if (variable != stdNames.end() && (member("value") || text.compare(k, 2, "()") == 0 || text.compare(k, 2, "{}") == 0))
          {
            text.erase(close + 1, (member("value") ? m + 5 : k + 2) - (close + 1));
            to = variable->second;
            counts.add("trait class to its value");
          }
        }
        // `std::unique_ptr<T[]>`, `std::make_unique<T[]>(n)`: the array form is its own class, as the token pass has it
        // (until 2026-12-22 the uses of OpenImageIO's OIIO_ALLOCATE_STACK_OR_HEAP declared a `std::UniquePtr<u8[]>`)
        if ((name == "unique_ptr" || name == "make_unique" || name == "make_unique_for_overwrite") && e < text.size() && text[e] == '<')
          if (size_t end = closingAngle(text, e + 1); end != std::string::npos)
          {
            size_t bracket = text.find_last_not_of(" \t", end - 1);
            size_t open = bracket != std::string::npos && bracket > e + 1 && text[bracket] == ']' ? text.find_last_not_of(" \t", bracket - 1)
                                                                                                : std::string::npos;
            if (open != std::string::npos && open > e && text[open] == '[')
            {
              text.erase(open, end - open);
              to = name == "unique_ptr" ? "std::UniqueArray" : name == "make_unique" ? "std::makeUniqueArray" : "std::makeUniqueArrayForOverwrite";
              counts.add("unique_ptr<T[]> to UniqueArray");
            }
          }
        // (C's name, which stdNames has not, is bare, as the token pass writes it: until 2026-12-22 `std::fprintf` in a
        // macro's text kept its `std::`, "'std::fprintf' is not declared" at each of OpenImageIO's 166 OIIO_ASSERTs; a
        // using-declaration of one, `using std::ldexp;` in a comment, stays)
        if (to.empty() && cStandardLibraryName(name))
        {
          size_t before = p == 0 ? std::string::npos : text.find_last_not_of(" \t", p - 1);
          bool declared = before != std::string::npos && before + 1 < p && before >= 4 && text.compare(before - 4, 5, "using") == 0 &&
                          (before == 4 || !isIdentChar(text[before - 5]));
          if (!declared)
            to = name;
        }
        if (!to.empty())
        {
          text.replace(p, e - p, to);
          counts.add("std renamed");
        }
      }
      return text;
    }

    // Whether the name of a trait at [at, end) of text, `std::conjunction` with its arguments next, is C++'s class where the
    // library's variable of that name is C++'s conjunction_v: a member is named after its arguments (`std::conjunction<A,
    // B>::value`), an object of it is made (`std::conjunction<A, B>{}`), a class derives from it, or it is an argument of a trait
    // that takes types.
    static bool namesTraitClass(const std::string& text, size_t at, size_t end)
    {
      const size_t close = end < text.size() && text[end] == '<' ? closingAngle(text, end + 1) : std::string::npos;
      if (close == std::string::npos)
        return false;
      if (const std::string made = text.substr(close + 1, 2); made == "{}" || made == "()")
        return true;
      const size_t next = text.find_first_not_of(" \t\r\n", close + 1);
      if (next != std::string::npos && text.compare(next, 2, "::") == 0)
        return true;
      // (read backwards to the name before the `<` that encloses it, which this pass has renamed already, or to the class's head)
      int angles = 0, parens = 0;
      bool colon = false, value = false;
      for (size_t k = at; k-- > 0;)
      {
        const char c = text[k];
        if (c == ';' || c == '{' || c == '}')
          return false;
        if (c == ')' || c == ']')
          ++parens;
        else if ((c == '(' || c == '[') && parens-- == 0)
          return false;
        else if (c == '(' || c == '[' || parens > 0)
          continue;
        else if (c == '>')
          angles += k == 0 || text[k - 1] != '-';
        else if (c == '<' && angles-- == 0)
        {
          size_t start = k;
          while (start > 0 && isIdentChar(text[start - 1]))
            --start;
          std::string name = text.substr(start, k - start);
          if (!name.empty())
            name[0] = char(tolower((unsigned char)name[0]));
          return name == "conjunction" || name == "disjunction" || name == "negation" || name == "conjunction_v" ||
                 name == "disjunction_v" || name == "negation_v" ||
                 (name.compare(0, 2, "is") == 0 && start >= 5 && text.compare(start - 5, 5, "std::") == 0);
        }
        else if (angles > 0)
          continue;
        else if (c == ':' && k > 0 && text[k - 1] == ':')
          --k;
        else if (c == ':')
          colon = true;
        else if (c == '=' || c == '?')
          value = true;
        else if (isIdentChar(c))
        {
          const size_t last = k + 1;
          while (k > 0 && isIdentChar(text[k - 1]))
            --k;
          if (const std::string word = text.substr(k, last - k); word == "struct" || word == "class")
            return colon && !value;
        }
      }
      return false;
    }

    // The string and character literals of a file's text, outside its comments, as [start, end) offsets: a raw string's
    // to its delimiter; a quote whose literal does not end on its line (an apostrophe of an #if's other branch's
    // text) starts none.
    static std::vector<std::pair<size_t, size_t>> literalRanges(const std::string& text)
    {
      std::vector<std::pair<size_t, size_t>> out;
      for (size_t i = 0; i < text.size();)
      {
        char c = text[i];
        if (c == '/' && i + 1 < text.size() && (text[i + 1] == '/' || text[i + 1] == '*'))
        {
          size_t j = text[i + 1] == '/' ? text.find('\n', i) : text.find("*/", i + 2);
          i = j == std::string::npos ? text.size() : text[i + 1] == '/' ? j : j + 2;
          continue;
        }
        if (c == '"' && i > 0 && text[i - 1] == 'R')
        {
          size_t word = i - 1;
          while (word > 0 && isIdentChar(text[word - 1]))
            --word;
          std::string_view prefix(text.data() + word, i - word);
          size_t open = text.find('(', i + 1);
          if ((prefix == "R" || prefix == "u8R" || prefix == "uR" || prefix == "UR" || prefix == "LR") && open != std::string::npos && open - i <= 17)
          {
            size_t close = text.find(")" + text.substr(i + 1, open - i - 1) + "\"", open);
            size_t end = close == std::string::npos ? text.size() : close + (open - i) + 1;
            out.push_back({i, end});
            i = end;
            continue;
          }
        }
        if (c == '"' || (c == '\'' && !isDigitSeparator(text, i)))
        {
          size_t j = i + 1;
          while (j < text.size() && text[j] != c && text[j] != '\n')
            j += text[j] == '\\' ? 2 : 1;
          if (j < text.size() && text[j] == c)
          {
            out.push_back({i, j + 1});
            i = j + 1;
            continue;
          }
        }
        ++i;
      }
      return out;
    }

    // The closing `>` of a template argument list in text, from just past its `<`, or npos: angle brackets count outside
    // parentheses and brackets (`(sizeof(T) < 4)`), an arrow's none, and a `;` or brace ends the search (as 4 KB do).
    static size_t closingAngle(const std::string& text, size_t from)
    {
      int angles = 0, parens = 0;
      for (size_t k = from; k < text.size() && k < from + 4096; ++k)
      {
        char c = text[k];
        if (c == '(' || c == '[')
          ++parens;
        else if (c == ')' || c == ']')
        {
          if (--parens < 0)
            return std::string::npos;
        }
        else if (c == ';' || c == '{' || c == '}')
          return std::string::npos;
        else if (parens > 0)
          continue;
        else if (c == '-' && k + 1 < text.size() && text[k + 1] == '>')
          ++k;
        else if (c == '<')
          ++angles;
        else if (c == '>' && angles-- == 0)
          return k;
      }
      return std::string::npos;
    }

    // Whether the `>` at close of text ends a template's arguments: its `<` stands right after a name, `Box<T> isnan(...)`.
    static bool closesTemplateArguments(const std::string& text, size_t close)
    {
      int angles = 0, parens = 0;
      for (size_t k = close + 1; k-- > 0;)
      {
        const char c = text[k];
        if (c == ')' || c == ']')
          ++parens;
        else if (c == '(' || c == '[')
        {
          if (--parens < 0)
            return false;
        }
        else if (c == ';' || c == '{' || c == '}')
          return false;
        else if (parens > 0)
          continue;
        else if (c == '>' && k > 0 && text[k - 1] == '-')
          --k;
        else if (c == '>')
          ++angles;
        else if (c == '<' && --angles == 0)
          return k > 0 && isIdentChar(text[k - 1]);
        else if ((c == '&' || c == '|') && k > 0 && text[k - 1] == c)
        {
          // (`a < b && c > d` compares, `Box<T&&>` does not)
          const size_t next = text.find_first_not_of(" \t\r\n", k + 1);
          if (c == '|' || next == std::string::npos || (text[next] != '>' && text[next] != ','))
            return false;
          --k;
        }
      }
      return false;
    }

    // C's <math.h> classifications and comparisons, whose bare calls cMathNames writes `std::` before.
    static bool cMathClassification(std::string_view name)
    {
      static const std::set<std::string_view> names = {"isnan", "isinf", "isfinite", "signbit", "isgreater", "isgreaterequal", "isless", "islessequal",
                                                       "islessgreater", "isunordered"};
      return names.count(name) != 0;
    }
    // Keeps the bare call of one at token i as it is written, which finds a function of the program's by the scopes around it
    // or an argument: cMathNames passes over the name after leftBare. Until 2026-12-22 `using std::isnan; return isnan(x);` of
    // a function template was `std::isnan(x)` for ceres' Jet too.
    static constexpr char leftBare = '\x18';
    void keepBare(uint32_t i)
    {
      if (cMathClassification(spelling(i)))
        replace(toks[i].offset, toks[i].length, leftBare + std::string(spelling(i)));
    }
    // C's <math.h> classifications, macros C writes bare (Lua's .c files, converted as C++ too), are the library's
    // functions (std::isnan: core/Math.kpp). C's math functions stay C's, bare: std::sqrt is C++'s overloads, a float
    // one for a float (cMathArgumentsInText).
    std::string cMathNames(const std::string& text)
    {
      std::string out;
      for (size_t i = 0; i < text.size();)
      {
        char c = text[i];
        if (c == leftBare)
        {
          size_t j = i + 1;
          while (j < text.size() && isIdentChar(text[j]))
            ++j;
          out.append(text, i + 1, j - i - 1);
          i = j;
          continue;
        }
        if (size_t literal = quotedEnd(text, i); literal != std::string::npos)
        {
          out.append(text, i, literal - i);
          i = literal;
          continue;
        }
        if (c == '/' && i + 1 < text.size() && (text[i + 1] == '/' || text[i + 1] == '*'))
        {
          size_t j = text[i + 1] == '/' ? text.find('\n', i) : text.find("*/", i + 2);
          j = j == std::string::npos ? text.size() : text[i + 1] == '/' ? j : j + 2;
          out.append(text, i, j - i);
          i = j;
          continue;
        }
        if (!isIdentChar(c))
        {
          out += c;
          ++i;
          continue;
        }
        size_t j = i;
        while (j < text.size() && isIdentChar(text[j]))
          ++j;
        std::string word = text.substr(i, j - i);
        bool member = !out.empty() && (out.back() == '.' || out.back() == ':' || (out.back() == '>' && out.size() > 1 && out[out.size() - 2] == '-'));
        size_t after = text.find_first_not_of(" \t", j);
        // (not a declaration's name, after its type)
        size_t last = out.find_last_not_of(" \t");
        size_t wordStart = last;
        while (wordStart != std::string::npos && wordStart > 0 && isIdentChar(out[wordStart - 1]))
          --wordStart;
        // (after a template's arguments too, `template<typename T> Mask<T> isnan(const Array<T>& x)`: until 2026-12-23 that
        // was `std::isnan`, for Eigen's arrays inside namespace Eigen)
        bool declared = last != std::string::npos &&
                        ((isIdentChar(out[last]) && out.compare(wordStart, last + 1 - wordStart, "return") != 0 &&
                          out.compare(wordStart, last + 1 - wordStart, "else") != 0 && out.compare(wordStart, last + 1 - wordStart, "case") != 0) ||
                         (out[last] == '>' && closesTemplateArguments(out, last)));
        if (!member && !declared && after != std::string::npos && text[after] == '(' && cMathClassification(word))
          out += "std::";
        out += word;
        i = j;
      }
      return out;
    }

    // Whether the name that ends at e in text, the code before it written to out, is the one an alias declares:
    // `typedef TYPE NAME;` (the statement begins with typedef, the name is its last word) or `using NAME =`.
    static bool aliasNameAt(const std::string& out, const std::string& text, size_t e)
    {
      size_t next = text.find_first_not_of(" \t\r\n", e);
      if (next == std::string::npos)
        return false;
      size_t last = out.find_last_not_of(" \t\r\n");
      auto wordBefore = [&](size_t end)
      {
        size_t start = end + 1;
        while (start > 0 && isIdentChar(out[start - 1]))
          --start;
        return std::string_view(out).substr(start, end + 1 - start);
      };
      if (text[next] == '=' && text.compare(next, 2, "==") != 0)
        return last != std::string::npos && isIdentChar(out[last]) && wordBefore(last) == "using";
      if (text[next] != ';')
        return false;
      // (the statement's start: after the last `;`, `{` or `}` of out)
      size_t start = out.find_last_of(";{}");
      start = out.find_first_not_of(" \t\r\n", start == std::string::npos ? 0 : start + 1);
      return start != std::string::npos && out.compare(start, 7, "typedef") == 0 && (start + 7 == out.size() || !isIdentChar(out[start + 7]));
    }

    // kpp's names of the integer and floating types (design.md 13, "What the converter does"):
    // `uint32_t` is `u32`, `int` `i32`, `unsigned char` `u8`, `size_t` `usize`, `double` `f64`. Each is
    // the same type under kpp's name, so nothing else changes. Done on the converted C++ file's text,
    // so that the names the converter writes itself (a printf piece's `uint32_t(x)`) and the macros'
    // expansions get them too; literals and comments keep their text (a check's `#value`). C's names
    // stay inside `extern "C"` declarations and blocks, which meet C, and `long` stays: C's long is
    // a type of its own (32 bits on Windows) that kpp has no other name for. Plain char is the text
    // character, and stays. MSVC's sized types are C's words of their size in a run (`unsigned __int64`
    // is `unsigned long long`, u64, as kpp's parser reads it; imgui.h's `typedef unsigned __int64 ImU64;`,
    // its MSVC branch, was `typedef u32 __int64 ImU64;`): __int64 long long, __int32 int, __int16 short,
    // __int8 char (plain, it stays).
    std::string kppNumberNames(const std::string& text)
    {
      static const std::map<std::string_view, std::string_view> names = {
        {"uint8_t", "u8"},  {"uint16_t", "u16"}, {"uint32_t", "u32"}, {"uint64_t", "u64"}, {"int8_t", "i8"},     {"int16_t", "i16"},
        {"int32_t", "i32"}, {"int64_t", "i64"},  {"size_t", "usize"}, {"ptrdiff_t", "i64"}, {"intptr_t", "i64"}, {"uintptr_t", "u64"},
        {"intmax_t", "i64"}, {"uintmax_t", "u64"}};
      static const std::set<std::string_view> words = {"signed", "unsigned", "short", "long", "int", "char", "float", "double",
                                                       "__int64", "__int32", "__int16", "__int8"};
      auto identStart = [](char c) { return isalpha((unsigned char)c) || c == '_'; };
      std::string out;
      out.reserve(text.size());
      // The last three characters of code written (not of comments): `.` or `->` before a name makes it
      // a member's (a comment ending with a period before a declaration does not).
      char last = 0, beforeLast = 0, third = 0;
      auto code = [&](std::string_view written)
      {
        out.append(written);
        for (char ch : written)
          if (!isspace((unsigned char)ch))
            third = beforeLast, beforeLast = last, last = ch;
      };
      for (size_t i = 0; i < text.size();)
      {
        char c = text[i];
        if (size_t raw = rawStringEnd(text, i); raw != std::string_view::npos)
        {
          code(std::string_view(text).substr(i, raw - i));
          i = raw;
          continue;
        }
        if (c == '"' || (c == '\'' && !isDigitSeparator(text, i)))
        {
          size_t e = i + 1;
          for (; e < text.size() && text[e] != c && text[e] != '\n'; ++e)
            e += text[e] == '\\';
          e = std::min(e + 1, text.size());
          code(std::string_view(text).substr(i, e - i));
          i = e;
          continue;
        }
        if (text.compare(i, 2, "//") == 0)
        {
          size_t e = text.find('\n', i);
          e = e == std::string::npos ? text.size() : e;
          out.append(text, i, e - i);
          i = e;
          continue;
        }
        if (text.compare(i, 2, "/*") == 0)
        {
          size_t e = text.find("*/", i + 2);
          e = e == std::string::npos ? text.size() : e + 2;
          out.append(text, i, e - i);
          i = e;
          continue;
        }
        if (isdigit((unsigned char)c))
        {
          // (a number's suffix is no name: `1ull`, `0x1fu`)
          size_t e = i;
          while (e < text.size() && (isIdentChar(text[e]) || (text[e] == '\'' && isDigitSeparator(text, e)) || text[e] == '.'))
            ++e;
          code(std::string_view(text).substr(i, e - i));
          i = e;
          continue;
        }
        if (!identStart(c))
        {
          code(std::string_view(&text[i], 1));
          ++i;
          continue;
        }
        size_t e = i;
        while (e < text.size() && isIdentChar(text[e]))
          ++e;
        std::string_view word(text.data() + i, e - i);
        if (word == "extern")
        {
          // `extern "C"`: the declaration, or the block, as it is.
          size_t q = e;
          while (q < text.size() && isspace((unsigned char)text[q]))
            ++q;
          if (text.compare(q, 3, "\"C\"") == 0)
          {
            size_t end = q + 3;
            int depth = 0;
            for (; end < text.size(); ++end)
            {
              if (size_t raw = rawStringEnd(text, end); raw != std::string_view::npos)
                end = raw - 1;
              else if (text[end] == '"' || (text[end] == '\'' && !isDigitSeparator(text, end)))
              {
                char quote = text[end];
                for (++end; end < text.size() && text[end] != quote && text[end] != '\n'; ++end)
                  end += text[end] == '\\';
              }
              else if (text.compare(end, 2, "//") == 0)
                end = std::min(text.find('\n', end), text.size()) - 1;
              else if (text.compare(end, 2, "/*") == 0)
                end = std::min(text.find("*/", end + 2), text.size() - 2) + 1;
              else if (text[end] == '{' || text[end] == '(' || text[end] == '[')
                ++depth;
              else if (text[end] == '}' || text[end] == ')' || text[end] == ']')
              {
                if (--depth == 0 && text[end] == '}')
                  break;
              }
              else if (text[end] == ';' && depth == 0)
                break;
            }
            end = std::min(end + 1, text.size());
            code(std::string_view(text).substr(i, end - i));
            i = end;
            continue;
          }
        }
        if (words.count(word))
        {
          // A run of C's type words: `unsigned long long`, `short int`, `signed char`.
          int isSigned = 0, isUnsigned = 0, shorts = 0, longs = 0, ints = 0, chars = 0, floats = 0, doubles = 0;
          size_t runEnd = i, q = i;
          std::string spelled;
          while (q < text.size() && identStart(text[q]))
          {
            size_t we = q;
            while (we < text.size() && isIdentChar(text[we]))
              ++we;
            std::string_view w(text.data() + q, we - q);
            if (!words.count(w))
              break;
            isSigned += w == "signed", isUnsigned += w == "unsigned", shorts += w == "short", longs += w == "long", ints += w == "int";
            chars += w == "char", floats += w == "float", doubles += w == "double";
            longs += w == "__int64" ? 2 : 0, ints += w == "__int32", shorts += w == "__int16", chars += w == "__int8";
            spelled += (spelled.empty() ? "" : " ") + std::string(w);
            runEnd = we;
            q = we;
            while (q < text.size() && (text[q] == ' ' || text[q] == '\t'))
              ++q;
          }
          std::string kpp;
          if (floats == 1 && runEnd == i + 5)
            kpp = "f32";
          else if (doubles == 1 && runEnd == i + 6)
            kpp = "f64";
          else if (floats || doubles || longs == 1)
            kpp = ""; // long, long double: as they are
          else if (chars)
            kpp = isUnsigned ? "u8" : isSigned ? "i8" : "";
          else if (shorts)
            kpp = isUnsigned ? "u16" : "i16";
          else if (longs == 2)
            kpp = isUnsigned ? "u64" : "i64";
          else
            kpp = isUnsigned ? "u32" : "i32";
          if (!kpp.empty())
          {
            counts.add("C type names written as kpp's: " + spelled + " as " + kpp);
            code(kpp);
          }
          else
          {
            if (longs == 1 && !doubles)
              counts.add("C type names kept: " + spelled);
            code(std::string_view(text).substr(i, runEnd - i));
          }
          i = runEnd;
          continue;
        }
        // The alignment C++'s operator new(size_t) gives ([cpp.predefined] 1), a name of the C++ compiler's that the
        // standard defines: kpp's, what its new-expression's block is aligned to on every target (stdlib/core/Sizes.kpp),
        // here so that a macro's expansion has it too. Blender's MEM_CXX_CLASS_ALLOC_FUNCS gives it to its allocator in each
        // class's operator new: until 2026-12-07 it stayed, "not declared" (401 errors of kpp's check of Blender's conversion).
        if (word == "__STDCPP_DEFAULT_NEW_ALIGNMENT__" && last != '.' && !(last == '>' && beforeLast == '-') && !(last == ':' && beforeLast == ':'))
        {
          counts.add("__STDCPP_DEFAULT_NEW_ALIGNMENT__ written as kpp's malloc alignment");
          code("std::mallocAlignment");
          i = e;
          continue;
        }
        auto name = names.find(word);
        char before = last;
        // (`) -> T`, a trailing return type, is no member)
        bool member = before == '.' || (before == '>' && beforeLast == '-' && third != ')');
        // `::` before the name (one colon is an access specifier's, an enum's base, a bit-field's or
        // `?:`'s, after which the name is renamed as anywhere).
        bool qualified = before == ':' && beforeLast == ':';
        if (name != names.end() && !member && !qualified && aliasNameAt(out, text, e))
        {
          // The name an alias declares in a namespace or a class, Eigen's numext `typedef std::uint16_t uint16_t;`
          // (`using uint16_t = std::uint16_t;` too): it keeps its spelling, which the uses that qualify it name
          // (`numext::uint16_t`, which stays), its type being kpp's of the name (`typedef u16 uint16_t;`). Until
          // 2026-12-13 it was renamed too, `typedef ::uint16_t u16;`, a declaration of kpp's built-in name (an error),
          // and numext's uint16_t was declared nowhere (41 errors of Eigen's conversion).
          counts.add("C type names an alias declares kept");
          code(word);
          i = e;
          continue;
        }
        if (name != names.end() && !member)
        {
          if (qualified)
          {
            // `::size_t`: kpp's name is a built-in, which no `::` qualifies; `glm::uint32_t` (a
            // qualified one, another namespace's) stays. (A keyword before the `::` qualifies nothing:
            // `typedef ::uint16_t`, `return ::size_t(n)`.)
            size_t colons = out.find_last_not_of(" \t\r\n");
            size_t prior = colons >= 2 ? out.find_last_not_of(" \t\r\n", colons - 2) : std::string::npos;
            size_t priorWord = prior;
            while (priorWord != std::string::npos && priorWord > 0 && isIdentChar(out[priorWord - 1]))
              --priorWord;
            bool keywordBefore = prior != std::string::npos && isIdentChar(out[prior]) &&
                                 lookupKeyword(std::string_view(out).substr(priorWord, prior + 1 - priorWord)) != UINT32_MAX;
            bool global = colons >= 1 && out[colons - 1] == ':' &&
                          (prior == std::string::npos || keywordBefore || !(isIdentChar(out[prior]) || out[prior] == '>'));
            if (!global)
            {
              code(word);
              i = e;
              continue;
            }
            out.erase(colons - 1);
          }
          counts.add("C type names written as kpp's: " + std::string(word) + " as " + std::string(name->second));
          code(name->second);
          i = e;
          continue;
        }
        code(word);
        i = e;
      }
      return out;
    }

    const ConvertInput& in;
    GlobalScope& global;
    const SymbolTable& symbols;
    const OverrideKeys* overrides = nullptr; // definitions a hand-written file replaces
    std::map<std::string, MemberOverride>* memberOverrides = nullptr; // members a hand-written file adds to classes
    const CarriedDefaults* carriedDefaults = nullptr;
    const DefinitionDefaults* definitionDefaults = nullptr;
    const CarriedTemplateDefaults* carriedTemplateDefaults = nullptr;
    const ScopeNames* scopeNames = nullptr;
    const ScopeNames* scopeTypeNames = nullptr; // each scope's names of namespaces and types (collectScopeNames' types)
    const std::unordered_set<std::string>* declaredAndInherited = nullptr; // addInheritedNames' declaredToo
    // The files that declare each name of a namespace's scope, by the namespace's ScopeNames key and the name, the files
    // each file includes, and this file's index among them (convertToKpp): what its translation unit declares
    // (unitDeclares, which keeps the files it reaches in unitFiles once asked).
    const std::unordered_map<std::string, std::vector<uint32_t>>* namespaceNameFiles = nullptr;
    const NamespaceFiles* namespaceFiles = nullptr; // (those that have a block of each namespace: namespaceNamedAt)
    const std::vector<std::vector<size_t>>* includedInputs = nullptr;
    // Each file's files that every translation unit reading it reads in full before it (convertToKpp): a header's
    // translation unit holds them too.
    const std::vector<std::vector<uint32_t>>* readBeforeInEveryUnit = nullptr;
    size_t inputIndex = SIZE_MAX;
    mutable std::vector<char> unitFiles;
    const NamespaceDirectives* namespaceDirectives = nullptr;
    const NamespaceDirectiveFiles* namespaceDirectiveFiles = nullptr;
    // Whether this file's translation unit reads a using-directive for the namespace of the ScopeNames key named in that of scope. A name
    // of a namespace, `namespace fs = files;`, is taken for one that it reads.
    bool unitReadsDirective(const std::string& scope, const std::string& named) const
    {
      if (!namespaceDirectiveFiles || (namespaceAliases && namespaceAliases->count(scope)))
        return true;
      auto files = namespaceDirectiveFiles->find({scope, named});
      return files == namespaceDirectiveFiles->end() || std::any_of(files->second.begin(), files->second.end(), [&](uint32_t f) { return unitReads(f); });
    }
    // The tokens the parser read as names used in an expression (NameExpr), never a declaration's name: `PerpCW` in
    // `Scalar * PerpCW(V)` and `DistanceSquared` in `Valid && DistanceSquared(A, B) < K`, which declaredNameAt's tokens
    // alone take for `T* f(...)` and `T&& f(...)`.
    std::unordered_set<uint32_t> nameExprTokens;
    // The labels' names (`end:` of a `goto end;`): a label's name is no use of a name, the library's or any other.
    std::unordered_set<uint32_t> labelTokens;
    // Where the names that constructors' member initializers start with are in the text, a macro's among them: Cycles'
    // `: REGISTER_KERNEL(integrator_init_from_camera)` with `#define REGISTER_KERNEL(name) name(KERNEL_FUNCTIONS(name))`,
    // whose expansion starts with the name of the member it initializes (expandMacroOnce).
    std::unordered_set<uint32_t> memberInitializerUses;
    // The bodies of the file's member functions, in their class or out of line, and the class each is a member of
    // (Resolver::owningClass): where an unqualified name finds the class's members before a namespace's, the global one's
    // and those a using-directive brings ([basic.lookup.unqual] 8, classMemberNamedAt).
    struct MemberBody
    {
      uint32_t begin, end;
      Decl* cls;
    };
    std::vector<MemberBody> memberBodies;
    // Whether the unqualified name at offset is a member of the class of the member function whose body holds it: one
    // of its own or of a base, a static one or a type or an enumerator too, or one of an anonymous union's or struct's in
    // it (whose members are the class's). C++ finds it before the library's that a `using namespace std;` brings.
    // ThorVG's tvgRender.cpp defines `void RenderRegion::intersect(...)` at the global namespace, its class in namespace
    // tvg found through its tvgCommon.h's `using namespace tvg;`: its members min and max were written std::min and
    // std::max, and a member function of the class named as one of the library's, called bare there, was the library's,
    // silently (cppinput/bare_names_a_class_declares_are_its_members_beside_using_namespace_std).
    bool classMemberNamedAt(const std::string& name, uint32_t offset) const
    {
      const MemberBody* innermost = nullptr;
      for (const MemberBody& b : memberBodies)
        if (b.begin <= offset && offset < b.end && (!innermost || b.end - b.begin < innermost->end - innermost->begin))
          innermost = &b;
      return innermost && classDeclares(innermost->cls, name, 0, true);
    }
    // (own: the class itself or a template around it, whose dependent bases C++ does not look in; else an instance that it derives from)
    bool classDeclares(Decl* cls, const std::string& name, int depth, bool own) const
    {
      Decl* def = cls ? global.definitionOf(cls) : nullptr;
      if (!def || def->kind != NodeKind::ClassDecl || depth > 8)
        return false;
      auto* c = static_cast<ClassDecl*>(def);
      auto named = [&](const QualifiedName& q)
      {
        return q.parts.size() == 1 && q.parts[0].special == 0 && q.parts[0].symbol != UINT32_MAX && symbols.name(q.parts[0].symbol) == name;
      };
      std::function<bool(Span<Decl*>)> members = [&](Span<Decl*> ms)
      {
        for (Decl* m : ms)
          switch ((m->flags & DF_Friend) ? NodeKind::FriendDecl : m->kind) // (a friend is no member)
          {
            case NodeKind::VariableDecl:
              if (named(static_cast<VariableDecl*>(m)->name))
                return true;
              break;
            case NodeKind::FunctionDecl:
              if (named(static_cast<FunctionDecl*>(m)->name))
                return true;
              break;
            case NodeKind::UsingAliasDecl:
              if (static_cast<UsingAliasDecl*>(m)->name != UINT32_MAX && symbols.name(static_cast<UsingAliasDecl*>(m)->name) == name)
                return true;
              break;
            case NodeKind::UsingNameDecl:
              if (const QualifiedName& q = static_cast<UsingNameDecl*>(m)->name;
                  !q.parts.empty() && q.last().symbol != UINT32_MAX && q.last().special == 0 && symbols.name(q.last().symbol) == name)
                return true;
              break;
            case NodeKind::ClassDecl:
            {
              auto* inner = static_cast<ClassDecl*>(m);
              if (inner->name.parts.empty() ? members(inner->members) : named(inner->name))
                return true;
              break;
            }
            case NodeKind::EnumDecl:
            {
              auto* e = static_cast<EnumDecl*>(m);
              if (named(e->name))
                return true;
              if (!e->isClass)
                for (Decl* v : e->enumerators)
                  if (static_cast<EnumeratorDecl*>(v)->name != UINT32_MAX && symbols.name(static_cast<EnumeratorDecl*>(v)->name) == name)
                    return true;
              break;
            }
            default: break;
          }
        return false;
      };
      if (members(c->members))
        return true;
      for (const ClassDecl::Base& b : c->bases)
        if (b.type && b.type->kind == NodeKind::NamedType)
          if (const Ty* bt = global.typeOfAst(b.type, c); bt && bt->decl && classDeclares(bt->decl, name, depth + 1, own && global.types().isDependent(bt)) &&
                                                          !(own && global.dependentBase(c, b.type)))
            return true;
      return false;
    }
    // The first token of each trailing return type, a function's (`auto name() const -> string`) or a lambda's (`[&](int
    // i) -> string {`), where it follows the `->`: a type's name, which the token pass converts as a name in code, where a
    // name after `->` is otherwise a member's (afterMemberArrow).
    std::unordered_set<uint32_t> trailingReturnTypes;
    // The names of the file's enumerators where each is declared (`enum class Shape { Number, Word };`).
    std::set<uint32_t> enumeratorTokens;
    // The bare calls (`f(x)`, the callee a name of one part) by their callee's token, for the program's functions C++
    // finds by their arguments (argumentFoundFunction).
    std::unordered_map<uint32_t, const CallExpr*> bareCallAt;
    std::unordered_map<uint32_t, const CallExpr*> qualifiedCallAt; // (a qualified name's, by its first token)
    // The operators written in the file's expressions, each with where (operatorsOfDirective).
    std::unordered_map<uint32_t, std::vector<uint32_t>> operatorsUsed;
    // C++'s `range | std::views::reverse` by the `std` token of its std::views::reverse (reverseAdaptorAt): the range's
    // leftmost token, the `|` and the `reverse`, which the token pass writes `std::reverseView(range)`.
    struct ReversePipe
    {
      uint32_t rangeFirst = 0;
      uint32_t pipe = 0;
      uint32_t last = 0;
    };
    std::unordered_map<uint32_t, ReversePipe> reversePipes;
    // The functions the converted C++ files declare at a namespace's scope, by their qualified name (namespaceFunctions),
    // their declarations: argumentFoundFunction's parameters.
    const std::map<std::string, std::vector<const FunctionDecl*>>* namespaceFunctionDecls = nullptr;
    // The operators they declare there, by the namespace's ScopeNames key ("" the global one): operatorsOfDirective.
    const std::map<std::string, std::vector<const FunctionDecl*>>* namespaceOperators = nullptr;
    // Those that function-like macros declare there (cppNamespaceMacroDeclarations), by their qualified name. The conversion
    // does not know what they take, so a call that an argument may find one by is left to its arguments (typeKnownFor).
    const std::set<std::string>* macroNamespaceFunctions = nullptr;
    const std::set<std::string>* libraryTypes = nullptr; // the library's global classes and aliases (libraryTypeNames)
    const ProgramNames* programNames = nullptr; // what the program's types name (convertToKpp)
    // The instances of each class template that the program names, by its definition (overrideOfInstances).
    const std::unordered_map<const Decl*, std::vector<const Ty*>>* classInstances = nullptr;
    const std::set<std::string>* callerLocations = nullptr; // the program's aliases of std::source_location (callerLocationAliases)
    std::set<std::string>* opaqueKept = nullptr; // classes declared and defined nowhere, kept as declarations (once in the program)
    const std::set<std::string>* macroClasses = nullptr; // the classes ENUM and BITFIELD define (collectMacroClasses)
    const std::string* bitfieldMacro = nullptr; // BITFIELD's definition among the inputs (collectBitfieldMacro)
    const std::set<std::string>* braceableClasses = nullptr; // collectBraceableClasses
    const std::set<std::string>* otherTypeNames = nullptr;   // collectBraceableClasses's others
    const std::set<std::string>* polymorphicClasses = nullptr; // collectPolymorphicClasses
    const InlineBodies* inlineBodies = nullptr; // collectInlineBodies
    const SuperAliases* superAliases = nullptr; // collectSuperAliases
    // The files the conversion leaves out: a class defined only in one of them is defined nowhere
    // (GraphicsInterface.hpp's `class ShaderProgram;` stays, as the game's files see it).
    const std::set<const ParsedFile*>* leftOutFiles = nullptr;
    const Variants* variants = nullptr;
    std::vector<VariantDeclaration> variantDeclarations;
    std::vector<VariantUse> variantUses;
    std::map<uint32_t, const VariantInfo*> callVariant; // a use's callee token -> the variant its argument is declared as (null: the library's)
    std::vector<ScopeRange> scopeRanges;
    std::vector<DirectiveRange> directiveRanges;
    // This file's removed using-directives by the namespace each is written in (its ScopeNames key, "" the global one):
    // where each is, and the ScopeNames key of the namespace it names (collectDirectiveRanges).
    std::map<std::string, std::vector<std::pair<uint32_t, std::string>>> removedDirectivesIn;
    // The using-directives of the program's headers in a namespace that no translation unit of this file reads before
    // it (convertToKpp), as the namespace each is written in and the one it names, by their ScopeNames keys, and the
    // file's blocks they reach in kpp (collectLeakedRanges).
    const std::vector<std::pair<std::string, std::string>>* leakedDirectives = nullptr;
    // The namespaces (ScopeNames keys) that the using-directives at file scope of the headers this file's translation
    // units read before it name, and those headers' using-declarations at file scope (`lib::scale`, as written)
    // (convertToKpp): each header's is private to it in kpp, and this file writes it as its own, private, at its start
    // (convertTokens), where C++'s translation unit has it in the header it includes.
    const std::vector<std::string>* fileScopeDirectives = nullptr;
    const std::vector<std::string>* fileScopeUsings = nullptr;
    struct LeakedRange
    {
      uint32_t begin, end;
      std::string key; // the namespace the directive names
      std::string at;  // the namespace whose level its names are found at (namespaceAroundBoth)
    };
    std::vector<LeakedRange> leakedRanges;
    // The using-directives of the program's headers in a namespace that the translation units of this file read before
    // it (convertToKpp), the file's own aside, as leakedDirectives has them, and the file's blocks they reach, the blocks
    // after the file's own kept directives too (collectReadRanges): hiddenDirectiveFinding.
    const std::vector<std::pair<std::string, std::string>>* readDirectives = nullptr;
    std::vector<LeakedRange> readRanges;
    // The names this file's using-declarations declare (`using math::square;` in a function of Blender's
    // ocean_spectrum.cc), each from the declaration to the end of the block it is in (the file's end at file scope), and
    // one in a namespace's block also in the file's later blocks of that namespace or of one inside it; and the names the
    // program's using-declarations declare in each namespace, by its ScopeNames key (convertToKpp): where C++ finds the
    // name through the declaration, closer than a header's using-directive (leakedDirectiveFinding).
    std::map<std::string, std::vector<std::pair<uint32_t, uint32_t>>> usingDeclaredNames;
    const ScopeNames* usingDeclarationNames = nullptr;
    // Those of usingDeclaredNames in a block or a class, which C++ finds before any namespace's; and what the program's
    // using-declarations in namespaces name (convertToKpp): hiddenFunctionFinding.
    std::map<std::string, std::vector<std::pair<uint32_t, uint32_t>>> blockUsingDeclaredNames;
    const UsingDeclarationTargets* usingDeclarationTargets = nullptr;
    // The locals and parameters of the file's functions by name: where each declaration starts and
    // where its function ends (the block it is in ends there or sooner: a `::` too many is harmless).
    std::map<std::string, std::vector<std::pair<uint32_t, uint32_t>>> localNames;
    // The local classes, enumerations and aliases of the file's functions by name: where each is declared and where
    // its block ends (collectLocalsIn).
    std::map<std::string, std::vector<std::pair<uint32_t, uint32_t>>> localTypeNames;
    // The members of the file's local classes by name: where each class starts and ends (collectLocalClass).
    std::map<std::string, std::vector<std::pair<uint32_t, uint32_t>>> localClassMembers;
    // The names of the friend functions that the file's classes declare, `begin` in `friend auto begin(const Names& names)`:
    // where each is declared. There it is the function's own name, no use of the library's or of another declaration.
    std::map<std::string, std::vector<std::pair<uint32_t, uint32_t>>> friendNames;
    // The enumerators C++ finds before a namespace's name of their spelling, by name: where each is found from and where
    // that ends. A scoped enumeration's in its own braces (`enum class DirectiveType { Define = TokenType::Define, If =
    // Define + 5 }`: the second Define the enumeration's, not lexit's, which the file's `using namespace lexit;` finds,
    // in Blender's gpu_shader_preprocessor.cc), an unscoped enumeration's of a function body in its block, and those of
    // a `using enum Kind;` in its block, namespace block or class body ([enum.udecl] 2), each from the end of its
    // definition or the declaration (collectCloserEnumerators). A using-directive's names are qualified only where none
    // of these is the name (declaredCloser, declaredInside): until 2026-12-15 each was qualified, the enumerator's own
    // declaration too (`lexit::Define = lexit::TokenType::Define`, a parse error).
    std::map<std::string, std::vector<std::pair<uint32_t, uint32_t>>> closerEnumerators;
    // The types' names of C++'s declarations that kpp's grammar reads as calls (noteDeclarationReadAsCall), by their
    // token: the qualifier the token pass writes before each.
    std::map<uint32_t, std::string> declarationTypeQualifiers;
    std::vector<FunctionRange> functionRanges;
    std::vector<UnderscoreLocal> underscoreLocals;
    std::set<uint32_t> namedUnderscores;
    // Function-like macros defined in this file, expanded at their uses; a name can be defined,
    // undefined and defined again (`#define INCREMENT(NAME) 1+` then with four parameters).
    std::map<std::string, std::vector<LocalMacro>> localMacros;
    // Function-like macros of the C headers the program imports (Lua's lua_pop and the rest, from the
    // headers expand-macros.txt in the overrides lists), expanded like this file's own: the imported
    // headers give kpp their functions and constants, not their macros.
    const std::map<std::string, std::pair<std::vector<std::string>, std::string>>* headerMacros = nullptr;
    // C: the system headers' function-like macros the file reaches, a header's includers' too (systemFunctionMacros),
    // which the conversion writes out where the code calls them, as C expands them there (OpenSSL's BIO_reset, glibc's
    // FD_SET), before the converter's own writing of a name (FD_SET's Windows one, argumentMacros).
    SystemMacros systemMacros;
    // The imported C headers' object-like macros that are another name (glad's glGenTextures is
    // glad_glGenTextures): a use is written as that name.
    const std::map<std::string, std::string>* headerAliases = nullptr;
    // This .cpp file's namespace-scope aliases that another file declares too, with their own
    // names (`using MyBinder = LuaBinder<LuaRocketSiloControlBehavior>;` is
    // MyBinderOfLuaRocketSiloControlBehavior): file-local in C++, program-wide in kpp.
    std::map<std::string, std::string> fileAliasRenames;
    // The scopes (ScopeNames keys) this file declares each of those aliases in: fileAliasHiddenAt.
    std::map<std::string, std::set<std::string>> fileAliasScopes;
    // The function-like macros of the game's headers this file includes, directly or through other
    // headers, that they leave defined (the X-macro lists a header defines and its .cpp expands), in
    // include order.
    std::vector<const std::map<std::string, std::pair<std::vector<std::string>, std::string>>*> includedMacros;
    // The function-like macros the file sees wherever they are defined, its own too (convertToKpp's visibleObjectMacros,
    // which decides by them which of its object-like macros are written out at their uses; none where unset): a #define
    // line whose text calls one whose text can be no constant is written out at its uses (callsMacroOfNoConstant).
    FunctionMacroLookup functionMacrosSeen;
    // The text of an object-like macro where another file names it, as that file reads to there: its own #define and
    // #undef lines before it and the headers it includes before it (convertToKpp's objectMacrosAt). True, with *text the
    // text (nullopt: undefined there), where those say anything of the name; false where they say nothing of it, or unset.
    // virtualByMacro reads another file's class by it: Bullet's btDbvt.h #undefs DBVT_VIRTUAL at its end, after ICollide's
    // functions, so no file that includes it sees the macro.
    std::function<bool(const ParsedFile*, const std::string&, uint32_t, std::optional<std::string>*)> objectMacroOfFileAt;
    // The text of an object-like macro of any text that a converted header this file includes gives it where its text
    // names it, as C reads the file to there (convertToKpp's includedObjectTextAt): true, with *text the text (nullopt:
    // none there), where the file's #include lines and its own #define and #undef lines before there say anything of the
    // name; false where they say nothing of it, or unset. preExpandedSpelling expands such a macro in an argument passed
    // on to be stringized or pasted, as C does.
    std::function<bool(const ParsedFile*, const std::string&, uint32_t, std::optional<std::string>*)> includedObjectTextAt;
    // The text of an object-like macro that no converted file defines, a system header's that this file reads, or the
    // compiler's or the build's (convertToKpp's systemMacroText): nullopt where the conversion knows none of the name.
    // preExpandedSpelling expands such a macro too. The uses, by their offsets, whose strings C++ makes of the text of one
    // that it does not know (knownSpelling), each an error once.
    std::function<std::optional<std::string>(const std::string&)> systemMacroText;
    std::set<std::pair<uint32_t, std::string>> unknownTextsTold;
    // The includes of this file that name a converted file beside it (siblingIncludes): removed.
    const std::set<std::string>* siblingIncludes = nullptr;
    // The offsets of this file's #include lines that name an input of the conversion, beside it or not.
    const std::set<uint32_t>* inputIncludes = nullptr;
    // And those of its #include lines that name a file which is there, no header by its extension, and no input.
    const std::set<uint32_t>* unreadIncludes = nullptr;
    // C: its includes of an interface header that the import spells otherwise (ConvertToKpp's importSpellings)
    const std::map<std::string, std::string>* cImportSpellings = nullptr;
    // C: the system headers the library's C build finds (system-macros-PLATFORM.txt's): an include of one is imported
    const std::set<std::string>* cSystemIncludes = nullptr;
    const std::set<std::string>* cInterfaceHeaders = nullptr; // overrides/c-headers.txt: included, imported
    // (its lines that give a path, `include/SDL3/SDL_dialog.h`, and those that give the name alone: cInterfaceInclude)
    const std::set<std::string>* cInterfacePaths = nullptr;
    const std::set<std::string>* cInterfaceBareNames = nullptr;
    const std::map<std::string, std::set<size_t>>* cInterfaceNames = nullptr; // the functions those headers declare: their parameter counts
    const std::set<std::string>* cScopeInterfaceNames = nullptr; // the functions a scoped library's interface (interface.txt) declares
    const std::map<std::string, std::string>* cStaticRenames = nullptr; // C: this file's statics another file declares too
    // C: a struct the library's core declares and each of its drivers completes in its own files (SDL3's SDL_WindowData,
    // ConvertToKpp's cDriverTags), as this file sees it (CDriverTag)
    const std::map<std::string, CDriverTag>* cDriverTags = nullptr;
    const std::set<std::string>* cDriverTagAliases = nullptr; // (the core's typedefs of those structs, renamed as they are)
    // and of each such struct the definition each file of the conversion sees (its file; SIZE_MAX: none, the core's), and
    // the file of each declaration of the conversion at file scope or in a struct (where a pointer to it is the core's)
    const std::map<std::string, std::vector<size_t>>* cDriverTagDefiners = nullptr;
    const std::unordered_map<const Decl*, size_t>* cDeclFiles = nullptr;
    // C: the enumerators of two of the library's headers' enumerations this file names after their header's directory
    // (ConvertToKpp's cRenamedEnumerators, in cStaticRenames too), a struct's array bound too
    const std::set<std::string>* cRenamedEnumerators = nullptr;
    // C: the enumerators of an enumeration in a struct, by the struct's name (cQualifyStructEnumerators)
    const std::map<std::string, std::string>* cStructEnumerators = nullptr;
    // C: the library's enumerators whose values its literals give, by name (cArrayDesignators)
    const std::map<std::string, int64_t>* cEnumeratorValues = nullptr;
    // C: the tags a variable or a function of the library also names (cRenameTags)
    const std::set<std::string>* cRenamedTags = nullptr;
    bool cGivenHeader = false; // C: a header given alone, which holds a header-only library's implementation (stb_truetype.h)
    // C: a header given alone that c-headers.txt keeps as C, which the program imports (fontstash.h):
    // its text as the import configures it. What that leaves in is the import's, and goes.
    const std::string* cInterfaceText = nullptr;
    const std::set<std::string>* cPrivateNames = nullptr; // C: the library's private-names.txt (zlib's inflate.h OS)
    // C: the names this .c file (or C header given alone) keeps to itself, written `private`
    // (design.md 15), and the declaration starts that have it already (`typedef struct {...} X;` is
    // two declarations)
    const std::set<std::string>* cPrivate = nullptr;
    std::set<uint32_t> cPrivateAt;
    std::set<uint32_t> sharedAt; // (of these, where writeShared wrote none)
    // C: the classes that GCC's packed attribute packs through a macro of it after their keyword or their closing
    // brace (smb.h's `} PACK;`), written [[packed]], and those macros' uses (their blanked offsets), written as nothing
    // (cCollectMacroPacked)
    std::set<const ClassDecl*> cMacroPacked;
    std::set<uint32_t> cMacroPackedUses;
    // C: this .c file's statics that a header it includes names (vorbisenc.c's _map_nominal in its
    // modes/residue_44.h): the program's names, their `static` gone, as a header's statics' is
    const std::set<std::string>* cSharedStatics = nullptr;
    // C++: the declarations of an `extern "C" {` block written private (xxhash's `static void* XXH_malloc`), which
    // the block closes before and opens again after (a private declaration is no extern "C" one)
    std::set<const Decl*> privateInExternC;
    std::vector<std::pair<uint32_t, uint32_t>> externCBlocks; // (insideExternCBlock: each block's `extern` and its `}`)
    bool externCBlocksFound = false;
    const std::map<std::string, std::string>* cConfiguredImports = nullptr; // and what an include of one imports instead
    const CMacros* cMacros = nullptr; // C: the macros the parse saw through, also inside macro expansions
    const std::set<std::string>* cWrittenOutMacros = nullptr; // C: macro constants written out at their uses, not made constants ("*": all)
    // C: whether the file is one of the library's interface headers, converted into its scope
    // (overrides/interface.txt, design.md 16: zstd's zstd.h), whose number macros are constants of the
    // scope and whose function-like macros of values are functions; and the constants they made, by
    // name, which every file's uses write by name.
    bool isScopeHeader = false;
    std::map<std::string, std::string>* cScopeConstants = nullptr;
    std::vector<std::string> scopeFunctions; // an interface header's functions, in its order
    // The macros an interface header defines at its file's scope, in its order: what InterfaceMacros.inl, the pass over the
    // output's texts, expands the interface's macros by, and writes the names of those left open from.
    struct InterfaceMacro
    {
      std::string name;
      bool functionLike = false;
      std::vector<std::string> params;
      std::string body;       // on one line, without comments
      uint32_t offset = 0;    // its #define line's
      size_t line = 0;
      bool named = false;     // the header's text has its name (a constant, a string, an alias), or C's headers do
      bool open = false;      // the header's text has a mark for it (interfaceMacroMark), which the pass writes
      std::string written;    // and what it writes there where it can give it no name
      size_t todosBefore = 0; // how many TODO lines the header has before the one that says so
    };
    std::vector<InterfaceMacro> interfaceMacros;
    std::vector<std::string> cKppLinkage;    // C: the functions of an interface that keep kpp's linkage, as no C code can call them
    // --convert-library: the scoped libraries this program uses, their names by library (design.md
    // 16): a use of one is written qualified (zstd::ZSTD_compress), and an include of its headers
    // (zstd/zstd.h) imports nothing.
    const std::map<std::string, std::string>* scopedLibraryNames = nullptr; // name -> its library
    const std::set<std::string>* scopedLibraries = nullptr;
    const std::map<std::string, std::string>* scopedHeaders = nullptr; // their interface headers, by scopedLibraryOfHeader
    const std::map<std::string, std::vector<std::string>>* scopedHeaderImports = nullptr; // what their includes import, by library
    // The std names this file brought in with a using-declaration (XmlTestReporter.cpp's `using
    // std::ostream;`), by their kpp names, where the first is written (an offset) and the `}` that ends the block it is in
    // (the file's end at file scope; the farthest, when there are several): the name's unqualified uses between are the
    // library's, but a declaration of it.
    struct UsingDeclarationPlace
    {
      std::vector<std::pair<uint32_t, uint32_t>> ranges; // where it holds, by offsets (collectUsingDeclarations)
      std::string space;                                 // the ScopeNames key of the namespace it is written in, "" for none
      bool inFunction = false;
      bool holdsAt(uint32_t offset) const
      {
        return std::any_of(ranges.begin(), ranges.end(), [&](const auto& r) { return r.first <= offset && offset < r.second; });
      }
    };
    std::map<uint32_t, UsingDeclarationPlace> usingDeclarationPlaces; // this file's using-declarations, by where each is written
    struct StdUsingName
    {
      std::string kppName;
      bool global = false; // a name with no kpp name, its uses written as `std::NAME` is (NAME, or ::NAME where shadowed)
      uint32_t begin = UINT32_MAX;
      uint32_t end = 0;
      uint32_t last = 0; // where the last one read is written
      uint32_t lastEnd = UINT32_MAX; // the offset of the `}` that ends the last one's block
      std::vector<const UsingDeclarationPlace*> places;
      // Whether one holds at offset: in its block, and in the file's later blocks of its namespace, which C++ finds it in too.
      // Until 2026-12-23 a use in such a block stayed bare, "not declared".
      bool holdsAt(uint32_t offset) const
      {
        return std::any_of(places.begin(), places.end(), [&](const UsingDeclarationPlace* p) { return p->holdsAt(offset); });
      }
    };
    std::map<std::string, StdUsingName> stdUsingNames;
    // Whether a class or a namespace around a use of such a name at offset, inside the namespace whose using-declaration holds
    // there, declares the name, which C++ finds first ([basic.lookup.unqual]): `struct string {...}; string text;` in a namespace
    // inside one that has `using std::string;`. Until 2026-12-23 its uses were the library's, silently where the code fits both.
    bool scopeBeforeStdUsing(const std::string& name, const StdUsingName& used, uint32_t offset) const
    {
      const UsingDeclarationPlace* innermost = nullptr;
      for (const UsingDeclarationPlace* p : used.places)
        if (p->holdsAt(offset))
        {
          if (p->inFunction)
            return false;
          if (!innermost || p->space.size() > innermost->space.size())
            innermost = p;
        }
      return innermost && scopeNames && std::any_of(scopeRanges.begin(), scopeRanges.end(), [&](const ScopeRange& r)
                                                    { return r.begin <= offset && offset < r.end && r.key.size() > innermost->space.size() &&
                                                             r.key.compare(0, innermost->space.size(), innermost->space) == 0 && scopeNamed(r.key, name) &&
                                                             unitDeclares(r.key, name) && !declaredLaterHere(r.key, name, offset); });
    }
    // Whether a use of such a name at offset is a local, a parameter or a function's own type, which C++ finds before a
    // using-declaration written before its declaration, or in a block that ended ([basic.lookup.unqual]): abseil's
    // variant.h says `using std::variant;`, and its ConvertVariantTo returns `std::visit(..., std::forward<Variant>(variant))`
    // of its parameter variant. Until 2026-12-22 each use of one was the library's, `std::Variant`. Not the declaration's
    // own type, `string` in `void f(string string)`: the name is declared after it.
    bool localBeforeStdUsing(const std::string& name, const StdUsingName& used, uint32_t offset) const
    {
      if (auto l = localTypeNames.find(name); l != localTypeNames.end())
        for (auto [declared, end] : l->second)
          if (declared <= offset && offset < end && (declared > used.last || offset >= used.lastEnd))
            return true;
      if (auto l = localNames.find(name); l != localNames.end())
        for (auto [declared, end] : l->second)
          if (declared <= offset && offset < end && (declared > used.last || offset >= used.lastEnd))
          {
            auto at = std::ranges::lower_bound(toks, declared, {}, [](const Token& t) { return t.offset; });
            // (a lambda's init-capture, `[vector = 6]`: its name alone, and the lambda's body)
            if (at == toks.end() || at->is(P::LBrace) || end == at->offset + at->length)
              return true;
            // (the block the declaration is in may end before its function, localNames' end)
            if (uint32_t open = openingBraceOf(uint32_t(at - toks.begin())); open != UINT32_MAX)
              if (uint32_t close = closingBrace(open); close != 0 && toks[close].offset < offset)
                continue;
            const bool bindings = at->is(Kw::auto_) || (at->is(Kw::const_) && (at + 1)->is(Kw::auto_));
            for (; at != toks.end() && at->offset <= offset; ++at)
              if (uint32_t k = uint32_t(at - toks.begin()); at->getKind() == TokenKind::Identifier && spelling(k) == name &&
                                                            (declaredNameAt(k) || (bindings && (toks[k - 1].is(P::LBracket) || toks[k - 1].is(P::Comma)))))
                return true;
          }
      return false;
    }
    // Whether a use of such a name at offset is a member of the class whose member function it is in, which C++ finds
    // before a using-declaration outside the function ([basic.lookup.unqual] 8): OpenEXR's ImfDeepCompositing.cpp says
    // `using std::sort;`, and its DeepCompositing::composite_pixel calls the class's own sort. Until 2026-12-20 that call
    // was std::sort's, silently where the arguments fit both.
    bool memberBeforeStdUsing(const std::string& name, const StdUsingName& used, uint32_t offset) const
    {
      auto holds = [](const MemberBody& b, uint32_t at) { return b.begin <= at && at < b.end; };
      return std::ranges::none_of(memberBodies, [&](const MemberBody& b) { return holds(b, used.last) && holds(b, offset); }) &&
             classMemberNamedAt(name, offset);
    }
    // Where this file's own `using namespace std;` reaches, by offsets (collectStdDirectiveRanges), and what the headers
    // it includes bring in (convertToKpp: a header's `using namespace std;` or `using std::NAME;` outside functions and
    // classes, in the namespace it is written in): where C++ finds std's names bare (stdFoundBare).
    std::vector<std::pair<uint32_t, uint32_t>> stdDirectiveRanges;
    // The tokens of this file's classes derived from a stream of the library, and of their member functions defined
    // outside them, from the first to one past the last, where C++ finds `ios_base` bare (streamBaseNameAt).
    std::vector<std::pair<uint32_t, uint32_t>> streamClassRanges;
    std::vector<std::pair<uint32_t, uint32_t>> ownStdBlocks; // (of them, the program's own blocks of namespace std)
    // The specializations of the library's class templates in those blocks and their members' definitions, by tokens
    // (collectOwnStdSpecializations).
    struct OwnStdSpecialization { uint32_t first, end, name; std::string libraryName; };
    std::vector<OwnStdSpecialization> ownStdSpecializations;
    const std::vector<StdNamesFound>* headerStdNames = nullptr;
    // The names that two of the program's namespaces have, or a namespace and a type (convertToKpp): where C++ may find another
    // of them than kpp does (namespaceAsTranslationUnitFinds).
    const std::unordered_set<std::string>* sharedNamespaceNames = nullptr;
    // The token after the block that has a `using namespace std::chrono;` (0: none), where std::chrono's names are
    // found bare.
    uint32_t chronoUsingEnd = 0;
    // The variables that each macro declares by its parameters (macroLocalsOf), and the tokens of the arguments that name
    // them (collectMacroLocals).
    std::map<const LocalMacro*, std::vector<MacroLocal>> macroLocals;
    std::unordered_set<uint32_t> macroDeclaredTokens;
    // Every function-like macro's name (callsFunction): an object-like macro that calls something else
    // is written out at its uses.
    const std::set<std::string>* functionMacroNames = nullptr;
    // The names of the values that may vary (convertToKpp's varyingNames, namesVaryingValue): an object-like macro that
    // names one is written out at its uses.
    const std::set<std::string>* varyingNames = nullptr;
    // C++: this file's object-like macros whose text names what only the code that uses them sees (convertToKpp's
    // namesOfOtherPlaces): written out at their uses.
    const std::set<std::string>* macrosOfOtherPlaces = nullptr;
    // The macros that other files give the file by place, in order, read as lines of its own there (convertPreprocessor),
    // and the names of all such of the program, written out at their uses in every file (SourceConfiguration's givenMacros).
    const std::vector<GivenMacro>* givenMacros = nullptr;
    const std::set<std::string>* macrosByPlace = nullptr;
    // The names of the object-like macros that the converted files give two or more texts (convertToKpp): a header's
    // macro constant in a namespace is written before the namespace where its name has one text.
    const std::set<std::string>* macroNamesOfSeveralTexts = nullptr;
    // And the texts of all of them, the first one's of a name with several (convertToKpp).
    const std::map<std::string, std::string>* objectMacroTexts = nullptr;
    // The names of the object-like macros of the program's headers whose one text is a value of literals (convertToKpp,
    // isValueOfLiterals): constants of the program, which a constant's value may name wherever it goes.
    const std::set<std::string>* literalMacroConstants = nullptr;
    // The names the converted files declare functions by, members' too (convertToKpp): where the program declares
    // one, the macro of that name the conversion knows (knownFunctionMacros, argumentMacros) is not defined, as C++
    // could not declare it otherwise (Unreal's FWindowsPlatformAtomics::InterlockedIncrement, after winnt.h's macro
    // is undefined), and its uses are the program's function.
    const std::set<std::string>* declaredFunctionNames = nullptr;
    bool declaresFunction(const std::string& name) const { return declaredFunctionNames && declaredFunctionNames->count(name); }
    // C: the functions the library calls of its system headers, as kpp's C import declares them (system-macros-PLATFORM.txt's
    // `declare` lines), by name, and the library's own functions and variables, all the declarations of each name: what a
    // call is typed by where the code names no declaration of its file (cTypeOf, cWalkExpr).
    const std::map<std::string, FunctionDecl*>* cSystemDeclarations = nullptr;
    // C: the typedefs, enumerations, structs and unions of its system headers that the library's code names, as kpp's C
    // import declares them (`declare` lines too), by name, an enumeration's by its tag, a struct's or union's by its tag as
    // "struct TAG", and the enumerators, by name: what a type of such a name is where the library's files declare none of
    // it (cNamedTypeDecl: glibc's __rlimit_resource_t is an enumeration, X11's GC a pointer and its CARD8 an unsigned
    // char; cMemberOf: PulseAudio's pa_sample_spec's members).
    const std::map<std::string, Decl*>* cSystemTypes = nullptr;
    const std::map<std::string, EnumDecl*>* cSystemEnumerators = nullptr;
    const std::map<std::string, std::vector<Decl*>>* cLibraryCallees = nullptr;
    // C: the library's typedefs, by name, all the declarations of each: what a macro constant's expansion casts to
    // (cMacroCastType: SDL_egl.h's `#define EGL_NO_CONTEXT EGL_CAST(EGLContext,0)`, a void*).
    const std::map<std::string, std::vector<Decl*>>* cLibraryTypedefs = nullptr;
    // C: the typedefs, variables and functions that the library's function-like macros declare at file scope, as their
    // expansions there parse (convertToKpp's cMacroDeclarations: SDL_x11dyn.h's SDL_X11_SYM, `typedef
    // rc(*SDL_DYNX11FN_##fn) params; extern SDL_DYNX11FN_##fn X11_##fn;`), by name: what a name the code's call or
    // expression names is where no declaration of the program's files is of it (cMacroDeclared).
    const std::map<std::string, Decl*>* cMacroDeclarations = nullptr;
    Decl* cMacroDeclared(const std::string& name) const
    {
      if (!cMacroDeclarations)
        return nullptr;
      auto found = cMacroDeclarations->find(name);
      return found != cMacroDeclarations->end() ? found->second : nullptr;
    }
    // The names among the macros that the conversion writes by name (writtenByName) that are the program's own in this file
    // (OwnMacros.inl: re2's util/logging.h's LOG, LOG_ERROR, ..., a class RGB): converted as its other names are, the
    // conversion's writing of the name standing aside.
    const std::set<std::string>* ownMacroNames = nullptr;
    bool ownMacro(const std::string& name) const { return ownMacroNames && ownMacroNames->count(name) != 0; }
    // C++: the macro constants of this file that its conversion wrote at the file's scope so far, at its top level or
    // before the namespace or the function they were defined in, which a later constant's value may name where it goes
    // there too (convertPreprocessor: ED_transform.hh's `#define P_MIRROR_DUMMY (P_MIRROR | (1 << 1))`).
    std::set<std::string> fileScopeMacroConstants;
    // Whether the line of the file's text that starts at offset line is the directive (`define`, `undef`) of name
    // (`#define NAME`, `#  define NAME(`, `#undef NAME`): a directive, not a comment that names one.
    bool macroDirectiveLine(size_t line, std::string_view directive, const std::string& name) const
    {
      size_t k = line;
      while (k < text.size() && (text[k] == ' ' || text[k] == '\t'))
        ++k;
      if (k >= text.size() || text[k] != '#')
        return false;
      ++k;
      while (k < text.size() && (text[k] == ' ' || text[k] == '\t'))
        ++k;
      if (text.compare(k, directive.size(), directive) != 0)
        return false;
      size_t n = k + directive.size();
      while (n < text.size() && (text[n] == ' ' || text[n] == '\t'))
        ++n;
      return n > k + directive.size() && text.compare(n, name.size(), name) == 0 &&
             (n + name.size() >= text.size() || !isIdentChar(text[n + name.size()]));
    }
    // How many #define lines of the file's text define name.
    size_t macroDefinitionLines(const std::string& name) const
    {
      size_t count = 0;
      for (size_t line = 0; line < text.size();)
      {
        count += macroDirectiveLine(line, "define", name);
        size_t end = text.find('\n', line);
        line = end == std::string::npos ? text.size() : end + 1;
      }
      return count;
    }
    // The offset of the first #undef line of name that starts after offset, the text's size where none does.
    size_t macroUndefinitionAfter(const std::string& name, size_t offset) const
    {
      size_t end = text.find('\n', offset);
      for (size_t line = end == std::string::npos ? text.size() : end + 1; line < text.size();)
      {
        if (macroDirectiveLine(line, "undef", name))
          return line;
        end = text.find('\n', line);
        line = end == std::string::npos ? text.size() : end + 1;
      }
      return text.size();
    }
    // The functions the converted files define at a named namespace's scope with external linkage, by their qualified
    // name (convertToKpp), for a declaration of one through its function type's alias in another file (functionDeclaredByType).
    const std::set<std::string>* definedFunctions = nullptr;
    // C: the functions this file defines at file scope, by name, read at the first use of a macro there
    // (cFunctionsDeclaredByTypeIn)
    std::set<std::string> cFileFunctions;
    bool cFileFunctionsRead = false;
    // The functions the converted C++ files declare at a namespace's scope, by their qualified name (convertToKpp).
    const std::set<std::string>* namespaceFunctions = nullptr;
    // The files that declare each function of the global namespace's, by name (convertToKpp).
    const std::unordered_map<std::string, std::vector<uint32_t>>* globalFunctionFiles = nullptr;
    // The conversion's inputs by their parsed files (convertToKpp): includedInputs' indices.
    const std::unordered_map<const ParsedFile*, size_t>* inputOfParsed = nullptr;
    // Whether a bare call of name at offset finds a function the program declares in a namespace around it, as C++'s
    // unqualified lookup would: one of the namespaces (or classes) the enclosing function's qualified name passes, the
    // global namespace last; outside a function, the global one alone. A function counts only where this file's
    // translation unit declares it (unitDeclares, unitDeclaresGlobalFunction), the global namespace's too: another
    // file's `lib::gpu::abs` is none that `abs(-3)` in lib::gpu calls in C++, nor Mantaflow's global `sort(T&, T&, T&,
    // T&)` one that Freestyle's `sort(faces.begin(), faces.end(), compare)` under `using namespace std;` calls, where
    // kpp, which sees them, would call them bare.
    bool programFunctionFoundAt(const std::string& name, uint32_t offset) const
    {
      if (!namespaceFunctions || namespaceFunctions->empty())
        return false;
      std::string scope;
      if (const std::string* function = functionNameAt(offset))
        scope = *function;
      for (size_t end = scope.rfind("::"); end != std::string::npos; end = end ? scope.rfind("::", end - 1) : std::string::npos)
      {
        if (namespaceFunctions->count(scope.substr(0, end + 2) + name) && unitDeclares(scope.substr(0, end + 2), name))
          return true;
        if (end == 0)
          break;
      }
      return namespaceFunctions->count(name) != 0 && unitDeclaresGlobalFunction(name);
    }
    // Whether this file's translation unit declares a function of the global namespace of the name (unitDeclares' rule).
    bool unitDeclaresGlobalFunction(const std::string& name) const
    {
      if (!globalFunctionFiles || !includedInputs || inputIndex >= includedInputs->size())
        return true;
      auto files = globalFunctionFiles->find(name);
      if (files == globalFunctionFiles->end())
        return true;
      if (unitFiles.empty())
        unitFiles = unitFilesOf(inputIndex, *includedInputs, readBeforeInEveryUnit);
      for (uint32_t file : files->second)
        if (unitFiles[file])
          return true;
      return false;
    }
    // Whether the bare call of name at token i may call a function of the program that C++ finds by an argument
    // ([basic.lookup.argdep]) and can call with it: one of the name that the namespace of an argument's class or
    // enumeration declares (or of a base's), or a friend of the name such a class declares, whose parameter at the
    // argument's place takes that class (by value or reference, or a pointer to it where the argument is one; or a base of
    // it), or is a template parameter. An argument's class is what the declarations say: of a variable, parameter, member
    // or function result it is, of an `auto` local's initializer, of an array's element or a class template's indexed
    // instance's type arguments, or what a cast or an operator of it gives, what std::declval names and std::move and
    // std::forward pass on, and through a using-declaration the class it names. Such a call is the program's in C++ even beside the library's function of the name, which would take the
    // argument only through a conversion; written std:: it took the library's, silently, where the class converts to its
    // parameter (a class with `operator double()` and `exp(Angle)` beside it, `using std::swap; swap(a, b);` of a class
    // whose namespace declares its swap; Blender's sky, whose `exp(-result)` of a sky::float4 calls `sky::exp(float4)`).
    // Bare, kpp finds it by the argument too. One that no such function can take stays the library's: std::swap of two
    // pointers to a class whose namespace declares a swap of another (oneTBB's concurrent_queue), or of two containers of
    // a class whose friend swaps the class (nlohmann::json's array_t).
    // With brought, all the functions of the name that the arguments' classes and enumerations bring, whatever they take.
    struct BroughtFunction
    {
      std::string space; // its namespace, as it is written before the name (`::`, `lib::`), "" for a friend that the class declares
      const FunctionDecl* function;
      bool takes; // whether it can take the argument
    };
    bool argumentFoundFunction(const std::string& name, uint32_t i, std::vector<BroughtFunction>* brought = nullptr) const
    {
      if (in.c || !namespaceFunctionDecls)
        return false;
      auto call = bareCallAt.find(i);
      if (call == bareCallAt.end())
        return false;
      const Span<Expr*>& args = call->second->args;
      auto canonical = [&](Decl* d) -> Decl*
      {
        if (!d)
          return nullptr;
        d = global.throughUsing(d);
        if (Decl* def = global.definitionOf(d))
          d = def;
        return d;
      };
      // A value's class or enumeration (or a template parameter of a function's own), and its pointers (an array's
      // one).
      struct Shape
      {
        Decl* type = nullptr;
        int pointers = 0;
      };
      // The shapes a type gives: itself, or as an element (indexed) the element's, a class template instance's type
      // arguments' (`std::vector<sky::float4>`).
      std::function<void(Type*, bool, int, std::vector<Shape>&)> typeShapes = [&](Type* t, bool element, int depth, std::vector<Shape>& out)
      {
        int pointers = 0;
        Decl* d = nullptr;
        NamedType* named = nullptr;
        for (; t && depth < 16 && !named; ++depth)
          switch (t->kind)
          {
            case NodeKind::ConstType: t = static_cast<ConstType*>(t)->inner; break;
            case NodeKind::LRefType: t = static_cast<LRefType*>(t)->referenced; break;
            case NodeKind::RRefType: t = static_cast<RRefType*>(t)->referenced; break;
            case NodeKind::PointerType: ++pointers, t = static_cast<PointerType*>(t)->pointee; break;
            case NodeKind::ArrayType: ++pointers, t = static_cast<ArrayType*>(t)->element; break;
            case NodeKind::NamedType:
            {
              d = global.throughUsing(static_cast<NamedType*>(t)->resolved); // (a type `using sky::float4;` names)
              if (d && d->kind == NodeKind::UsingAliasDecl)
                t = static_cast<UsingAliasDecl*>(d)->type;
              else if (d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
                t = static_cast<VariableDecl*>(d)->type;
              else
                named = static_cast<NamedType*>(t);
              break;
            }
            default: return;
          }
        if (!named)
          return;
        if (element && pointers == 0)
        {
          for (const NamePart& part : named->name.parts)
            for (Node* argument : part.templateArgs)
              if (argument && (argument->kind == NodeKind::NamedType || argument->kind == NodeKind::ConstType || argument->kind == NodeKind::PointerType))
                typeShapes(static_cast<Type*>(argument), false, depth + 1, out);
          return;
        }
        if (element)
          --pointers;
        if ((d = canonical(d)) && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl))
          out.push_back({d, pointers});
      };
      std::function<void(const Expr*, bool, int, std::vector<Shape>&)> exprShapes;
      auto declShapes = [&](Decl* d, bool element, int depth, std::vector<Shape>& out)
      {
        if (!d)
          return;
        if (d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef))
        {
          // (`const auto extinction = a + b;`: its initializer's)
          auto* v = static_cast<VariableDecl*>(d);
          Type* t = v->type;
          while (t && (t->kind == NodeKind::ConstType || t->kind == NodeKind::LRefType || t->kind == NodeKind::RRefType))
            t = t->kind == NodeKind::ConstType ? static_cast<ConstType*>(t)->inner
              : t->kind == NodeKind::LRefType  ? static_cast<LRefType*>(t)->referenced
                                               : static_cast<RRefType*>(t)->referenced;
          if (t && t->kind == NodeKind::AutoType)
            exprShapes(v->init, element, depth + 1, out);
          else
            typeShapes(v->type, element, 0, out);
        }
        else if (d->kind == NodeKind::ParamDecl)
          typeShapes(static_cast<ParamDecl*>(d)->type, element, 0, out);
        else if (d->kind == NodeKind::EnumeratorDecl && !element && d->parent && d->parent->kind == NodeKind::EnumDecl)
          out.push_back({canonical(d->parent), 0});
      };
      exprShapes = [&](const Expr* e, bool element, int depth, std::vector<Shape>& out)
      {
        if (!e || depth > 16)
          return;
        size_t first = out.size();
        switch (e->kind)
        {
          case NodeKind::ParenExpr: exprShapes(static_cast<const ParenExpr*>(e)->inner, element, depth + 1, out); return;
          case NodeKind::NameExpr: declShapes(static_cast<const NameExpr*>(e)->resolved, element, depth, out); return;
          case NodeKind::MemberExpr: declShapes(static_cast<const MemberExpr*>(e)->resolved, element, depth, out); return;
          case NodeKind::IndexExpr: exprShapes(static_cast<const IndexExpr*>(e)->base, true, depth + 1, out); return;
          case NodeKind::CallExpr:
          {
            const Expr* callee = static_cast<const CallExpr*>(e)->callee;
            Decl* f = callee->kind == NodeKind::NameExpr     ? static_cast<const NameExpr*>(callee)->resolved
                    : callee->kind == NodeKind::MemberExpr ? static_cast<const MemberExpr*>(callee)->resolved
                                                             : nullptr;
            // (by its bare name the resolver finds another file's function where C++ has the library's: `max(a, max(b, c))`)
            if (f && f->kind == NodeKind::FunctionDecl && callee->kind == NodeKind::NameExpr && !unitHas(f))
              f = nullptr;
            if (f && f->kind == NodeKind::FunctionDecl)
              typeShapes(static_cast<FunctionDecl*>(f)->returnType, element, 0, out);
            else if (callee->kind == NodeKind::NameExpr && !static_cast<const NameExpr*>(callee)->name.empty())
            {
              // std's own: the value of the type that `std::declval<Item>()` names, and the argument itself
              const NamePart& named = static_cast<const NameExpr*>(callee)->name.last();
              const std::string_view function = named.symbol == UINT32_MAX ? std::string_view() : symbols.name(named.symbol);
              if (function == "declval" && named.templateArgs.size() == 1 && named.templateArgs[0] && uint8_t(named.templateArgs[0]->kind) < uint8_t(NodeKind::NameExpr))
                typeShapes(static_cast<Type*>(named.templateArgs[0]), element, 0, out);
              else if ((function == "move" || function == "forward" || function == "as_const") && static_cast<const CallExpr*>(e)->args.size() == 1)
                exprShapes(static_cast<const CallExpr*>(e)->args[0], element, depth + 1, out);
            }
            return;
          }
          case NodeKind::UnaryExpr:
          {
            auto* unary = static_cast<const UnaryExpr*>(e);
            if (unary->isKeyword || P(unary->op) == P::Bang)
              return;
            exprShapes(unary->operand, element, depth + 1, out);
            if (!unary->postfix && (P(unary->op) == P::Star || P(unary->op) == P::Amp))
              for (size_t k = first; k < out.size(); ++k)
                out[k].pointers += P(unary->op) == P::Star ? -1 : 1;
            return;
          }
          case NodeKind::BinaryExpr:
          {
            auto* binary = static_cast<const BinaryExpr*>(e);
            if (binary->isKeyword)
              return;
            switch (P(binary->op))
            {
              case P::EqEq: case P::NotEq: case P::Less: case P::Greater: case P::LessEq: case P::GreaterEq: case P::Spaceship:
              case P::AndAnd: case P::OrOr:
                return;
              case P::Comma: exprShapes(binary->rhs, element, depth + 1, out); return;
              case P::Assign: case P::PlusAssign: case P::MinusAssign: case P::StarAssign: case P::SlashAssign: case P::PercentAssign:
              case P::AmpAssign: case P::PipeAssign: case P::CaretAssign: case P::ShlAssign: case P::ShrAssign:
                exprShapes(binary->lhs, element, depth + 1, out);
                return;
              default:
                exprShapes(binary->lhs, element, depth + 1, out);
                exprShapes(binary->rhs, element, depth + 1, out);
                return;
            }
          }
          case NodeKind::ConditionalExpr:
          {
            auto* conditional = static_cast<const ConditionalExpr*>(e);
            exprShapes(conditional->then, element, depth + 1, out);
            exprShapes(conditional->else_, element, depth + 1, out);
            return;
          }
          case NodeKind::CastExpr: typeShapes(static_cast<const CastExpr*>(e)->type, element, 0, out); return;
          case NodeKind::NamedCastExpr: typeShapes(static_cast<const NamedCastExpr*>(e)->type, element, 0, out); return;
          case NodeKind::FunctionalCastExpr: typeShapes(static_cast<const FunctionalCastExpr*>(e)->type, element, 0, out); return;
          default: return;
        }
      };
      // Whether class c is p or derives from it.
      std::function<bool(Decl*, Decl*, int)> isOrDerives = [&](Decl* c, Decl* p, int depth) -> bool
      {
        if (!c || depth > 8)
          return false;
        if (c == p)
          return true;
        if (c->kind != NodeKind::ClassDecl)
          return false;
        for (const ClassDecl::Base& b : static_cast<ClassDecl*>(c)->bases)
          if (b.type && b.type->kind == NodeKind::NamedType && isOrDerives(canonical(static_cast<NamedType*>(b.type)->resolved), p, depth + 1))
            return true;
        return false;
      };
      // Whether f can take the call's arguments, the one at index k of shape s as its class.
      auto takes = [&](const FunctionDecl* f, size_t k, const Shape& s)
      {
        size_t required = 0;
        bool pack = false;
        for (Decl* p : f->params)
          if (p && p->kind == NodeKind::ParamDecl)
          {
            pack = pack || static_cast<ParamDecl*>(p)->isPack;
            required += !static_cast<ParamDecl*>(p)->defaultValue && !static_cast<ParamDecl*>(p)->isPack;
          }
        if (args.size() < required || (args.size() > f->params.size() && !pack) || (k >= f->params.size() && !pack))
          return false;
        if (k >= f->params.size())
          return true; // (a pack's)
        const Decl* p = f->params[k];
        if (!p || p->kind != NodeKind::ParamDecl)
          return false;
        if (static_cast<const ParamDecl*>(p)->isPack)
          return true;
        std::vector<Shape> taken;
        typeShapes(static_cast<const ParamDecl*>(p)->type, false, 0, taken);
        for (const Shape& t : taken)
          if (t.pointers == s.pointers && isOrDerives(s.type, t.type, 0))
            return true;
        // (a template parameter: `template<class T> void swap(T&, T&)`, any class)
        Type* t = static_cast<const ParamDecl*>(p)->type;
        int pointers = 0;
        while (t && (t->kind == NodeKind::ConstType || t->kind == NodeKind::LRefType || t->kind == NodeKind::RRefType || t->kind == NodeKind::PointerType))
        {
          pointers += t->kind == NodeKind::PointerType;
          t = t->kind == NodeKind::ConstType   ? static_cast<ConstType*>(t)->inner
            : t->kind == NodeKind::LRefType    ? static_cast<LRefType*>(t)->referenced
            : t->kind == NodeKind::RRefType    ? static_cast<RRefType*>(t)->referenced
                                               : static_cast<PointerType*>(t)->pointee;
        }
        Decl* r = t && t->kind == NodeKind::NamedType ? static_cast<NamedType*>(t)->resolved : nullptr;
        return r && r->kind == NodeKind::TemplateParamDecl && pointers <= s.pointers;
      };
      // The namespace a declaration is in, as namespaceFunctionDecls spells it (an anonymous namespace's names are its
      // namespace's), and the one around an inline namespace too.
      auto namespacesOf = [&](const Decl* d, std::vector<std::string>& out)
      {
        std::vector<const NamespaceDecl*> chain;
        for (const Decl* p = d->parent; p; p = p->parent)
          if (p->kind == NodeKind::NamespaceDecl)
            chain.push_back(static_cast<const NamespaceDecl*>(p));
        std::string prefix;
        for (size_t k = chain.size(); k-- > 0;)
        {
          const NamespaceDecl* n = chain[k];
          std::string part = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
          if (part.empty())
            continue;
          if (k == 0 && n->isInline)
            out.push_back(prefix);
          prefix += part + "::";
        }
        out.push_back(prefix);
      };
      // Whether a function of the name that associated class or enumeration a (the argument's class, or a base of it)
      // brings can take the argument at index k.
      std::function<bool(Decl*, size_t, const Shape&, int)> brings = [&](Decl* a, size_t k, const Shape& s, int depth) -> bool
      {
        if (!a || depth > 8)
          return false;
        bool can = false;
        auto bring = [&](const std::string& space, const FunctionDecl* f)
        {
          const bool taken = takes(f, k, s);
          if (brought)
            brought->push_back({space, f, taken});
          can = can || taken;
        };
        std::vector<std::string> spaces;
        namespacesOf(a, spaces);
        for (const std::string& space : spaces)
          if (auto fs = namespaceFunctionDecls->find(space + name); fs != namespaceFunctionDecls->end())
            for (const FunctionDecl* f : fs->second)
              bring(space.empty() ? std::string("::") : space, f);
        if (a->kind != NodeKind::ClassDecl || (can && !brought))
          return can;
        auto* c = static_cast<ClassDecl*>(a);
        for (Decl* m : c->members)
          if (m && m->kind == NodeKind::FunctionDecl && (m->flags & DF_Friend) && !static_cast<FunctionDecl*>(m)->name.empty() &&
              static_cast<FunctionDecl*>(m)->name.last().symbol != UINT32_MAX && symbols.name(static_cast<FunctionDecl*>(m)->name.last().symbol) == name)
            bring(std::string(), static_cast<FunctionDecl*>(m));
        for (const ClassDecl::Base& b : c->bases)
          if (b.type && b.type->kind == NodeKind::NamedType && (!can || brought))
            can = brings(canonical(static_cast<NamedType*>(b.type)->resolved), k, s, depth + 1) || can;
        return can;
      };
      bool found = false;
      for (size_t k = 0; k < args.size() && (!found || brought); ++k)
      {
        std::vector<Shape> shapes;
        exprShapes(args[k], false, 0, shapes);
        for (const Shape& s : shapes)
          if (s.pointers >= 0 && (!found || brought))
            found = brings(s.type, k, s, 0) || found;
      }
      return found;
    }
    // Whether a function of the name that the namespaces around a type argument's class or enumeration declare (of which
    // there are, namespaceOfTypeDeclares) could take, at index k, a value of the library's class template given, which has
    // the argument: by a template's parameter, as one of a pack, or as a value of the same template of the library's.
    bool mayTakeLibrarys(const std::string& name, Type* argument, size_t k, const NamedType* given) const
    {
      auto strip = [](Type* t)
      {
        while (t && (t->kind == NodeKind::ConstType || t->kind == NodeKind::PointerType || t->kind == NodeKind::LRefType || t->kind == NodeKind::RRefType))
          t = t->kind == NodeKind::ConstType   ? static_cast<ConstType*>(t)->inner
            : t->kind == NodeKind::PointerType ? static_cast<PointerType*>(t)->pointee
            : t->kind == NodeKind::LRefType    ? static_cast<LRefType*>(t)->referenced
                                               : static_cast<RRefType*>(t)->referenced;
        return t && t->kind == NodeKind::NamedType ? static_cast<NamedType*>(t) : nullptr;
      };
      const NamedType* of = strip(argument);
      const std::string qualified = of ? global.qualifiedName(global.throughUsing(of->resolved)) : std::string();
      for (size_t cut = qualified.rfind("::"); cut != std::string::npos; cut = cut ? qualified.rfind("::", cut - 1) : std::string::npos)
        if (auto functions = namespaceFunctionDecls->find(qualified.substr(0, cut + 2) + name); functions != namespaceFunctionDecls->end())
          for (const FunctionDecl* f : functions->second)
          {
            const Decl* p = f->params.empty() ? nullptr : f->params[std::min(k, f->params.size() - 1)];
            if (!p || p->kind != NodeKind::ParamDecl || (k >= f->params.size() && !static_cast<const ParamDecl*>(p)->isPack))
              continue;
            const NamedType* taken = strip(static_cast<const ParamDecl*>(p)->type);
            if (static_cast<const ParamDecl*>(p)->isPack || (taken && (taken->resolved ? taken->resolved->kind != NodeKind::ClassDecl && taken->resolved->kind != NodeKind::EnumDecl
                                                                                      : taken->name.last().symbol == given->name.last().symbol)))
              return true;
          }
      return false;
    }
    // Whether the converter knows a type in full: a built-in one, a class or an enumeration of the program's, a std one,
    // and pointers, references and arrays of them; no template parameter, placeholder or name the parse did not resolve.
    // For a call of name: nor a class template's instance of an argument whose namespace declares a function of the name,
    // which C++ finds by it ([basic.lookup.argdep] 3.2); nor a std one where std has a function of the name, unless
    // librarysAt, the argument's index, says that the call has that one in any case.
    bool typeKnownFor(const std::string& name, Type* t, int depth = 0, size_t librarysAt = SIZE_MAX) const
    {
      for (; t && depth < 16; ++depth)
        switch (t->kind)
        {
          case NodeKind::ConstType: t = static_cast<ConstType*>(t)->inner; break;
          case NodeKind::LRefType: t = static_cast<LRefType*>(t)->referenced; break;
          case NodeKind::RRefType: t = static_cast<RRefType*>(t)->referenced; break;
          case NodeKind::PointerType: t = static_cast<PointerType*>(t)->pointee; break;
          case NodeKind::ArrayType: t = static_cast<ArrayType*>(t)->element; break;
          case NodeKind::BuiltinType: return true;
          case NodeKind::NamedType:
          {
            auto* named = static_cast<NamedType*>(t);
            Decl* d = global.throughUsing(named->resolved);
            const bool librarys = !d && !named->name.parts.empty() && named->name.parts[0].symbol != UINT32_MAX && symbols.name(named->name.parts[0].symbol) == "std";
            for (const NamePart& part : named->name.parts)
              for (Node* argument : part.templateArgs)
              {
                if (!argument)
                  return false;
                bool isType = argument->kind == NodeKind::NamedType || argument->kind == NodeKind::ConstType || argument->kind == NodeKind::PointerType ||
                              argument->kind == NodeKind::BuiltinType || argument->kind == NodeKind::LRefType || argument->kind == NodeKind::RRefType;
                if (!isType && argument->kind != NodeKind::LiteralExpr)
                  return false;
                if (isType && (!typeKnownFor(name, static_cast<Type*>(argument), depth + 1, librarysAt) ||
                               (namespaceOfTypeDeclares(name, static_cast<Type*>(argument)) &&
                                (!librarys || librarysAt == SIZE_MAX || mayTakeLibrarys(name, static_cast<Type*>(argument), librarysAt, named)))))
                  return false;
              }
            // (std's, whose namespace has a function of a name stdNames has; and C's exact integers)
            if (!d)
              return !exactIntegerName(named).empty() || (librarys && (librarysAt != SIZE_MAX || !stdNames.count(name)));
            if (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl)
              return !macroFunctionBeside(name, d);
            if (d->kind == NodeKind::UsingAliasDecl)
              t = static_cast<UsingAliasDecl*>(d)->type;
            else if (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
              t = static_cast<VariableDecl*>(d)->type;
            else
              return false;
            break;
          }
          default: return false;
        }
      return false;
    }
    // Whether a macro declares a function of the name in a namespace around class or enumeration d.
    bool macroFunctionBeside(const std::string& name, Decl* d) const
    {
      if (!macroNamespaceFunctions || macroNamespaceFunctions->empty())
        return false;
      const std::string qualified = global.qualifiedName(d);
      for (size_t cut = qualified.rfind("::"); cut != std::string::npos; cut = cut ? qualified.rfind("::", cut - 1) : std::string::npos)
        if (macroNamespaceFunctions->count(qualified.substr(0, cut + 2) + name))
          return true;
      return false;
    }
    // Whether the namespace of a type's class or enumeration declares a function of the name.
    bool namespaceOfTypeDeclares(const std::string& name, Type* t) const
    {
      while (t && (t->kind == NodeKind::ConstType || t->kind == NodeKind::PointerType || t->kind == NodeKind::LRefType || t->kind == NodeKind::RRefType))
        t = t->kind == NodeKind::ConstType   ? static_cast<ConstType*>(t)->inner
          : t->kind == NodeKind::PointerType ? static_cast<PointerType*>(t)->pointee
          : t->kind == NodeKind::LRefType    ? static_cast<LRefType*>(t)->referenced
                                             : static_cast<RRefType*>(t)->referenced;
      Decl* d = t && t->kind == NodeKind::NamedType ? global.throughUsing(static_cast<NamedType*>(t)->resolved) : nullptr;
      if (!d || !namespaceFunctionDecls)
        return false;
      if (macroFunctionBeside(name, d))
        return true;
      std::string qualified = global.qualifiedName(d);
      for (size_t cut = qualified.rfind("::"); cut != std::string::npos; cut = cut ? qualified.rfind("::", cut - 1) : std::string::npos)
        if (namespaceFunctionDecls->count(qualified.substr(0, cut + 2) + name))
          return true;
      return false;
    }
    // Whether the converter knows the type of a call of name's argument (typeKnownFor), and so which functions C++ finds
    // by it (argumentFoundFunction).
    bool argumentKnownFor(const std::string& name, Expr* e, int depth = 0, size_t librarysAt = SIZE_MAX)
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      if (!e || depth > 16)
        return false;
      switch (e->kind)
      {
        case NodeKind::LiteralExpr: return true;
        case NodeKind::UnaryExpr:
          if (auto* unary = static_cast<UnaryExpr*>(e); !unary->isKeyword)
            return argumentKnownFor(name, unary->operand, depth + 1, librarysAt);
          return false;
        case NodeKind::BinaryExpr:
          if (auto* binary = static_cast<BinaryExpr*>(e); !binary->isKeyword)
            return argumentKnownFor(name, binary->lhs, depth + 1, librarysAt) && argumentKnownFor(name, binary->rhs, depth + 1, librarysAt);
          return false;
        case NodeKind::ConditionalExpr:
          return argumentKnownFor(name, static_cast<ConditionalExpr*>(e)->then, depth + 1, librarysAt) &&
                 argumentKnownFor(name, static_cast<ConditionalExpr*>(e)->else_, depth + 1, librarysAt);
        case NodeKind::NameExpr:
          if (Decl* d = global.throughUsing(static_cast<NameExpr*>(e)->resolved); d && d->kind == NodeKind::EnumeratorDecl)
            return true;
          [[fallthrough]];
        default: return typeKnownFor(name, plainTypeOf(e), 0, librarysAt);
      }
    }
    // The names of the program's functions that an argument may find ([basic.lookup.argdep]): those a namespace or, as a
    // friend, a class declares with a parameter of a class or an enumeration, with each the namespaces that do, as they are
    // written before it (`::`, `lib::`), and "" for a class (convertToKpp).
    const std::map<std::string, std::set<std::string>>* argumentFunctionNames = nullptr;
    // Whether the bare call of name at token i may find a function of the program by an argument whose type the conversion
    // does not know (argumentKnownFor), one of a template's parameters above all, which each instance looks up anew.
    bool mayFindByArgument(const std::string& name, uint32_t i)
    {
      if (in.c || !argumentFunctionNames || !argumentFunctionNames->count(name))
        return false;
      auto call = bareCallAt.find(i);
      for (size_t k = 0; call != bareCallAt.end() && k < call->second->args.size(); ++k)
        if (!argumentKnownFor(name, call->second->args[k], 0, k))
          return true;
      return false;
    }
    // Whether the bare call of name at token i, which C++ takes for a function of the program that an argument finds
    // (argumentFoundFunction), stands where the class has a member function of the name, which a `using std::NAME;` in the
    // function hides ([basic.lookup.unqual] 1): that one stays then, for kpp to find no member either.
    bool foundBesideMember(const std::string& name, uint32_t i) const
    {
      auto call = bareCallAt.find(i);
      const Decl* callee = call == bareCallAt.end() ? nullptr : static_cast<const NameExpr*>(call->second->callee)->resolved;
      return callee && callee->kind == NodeKind::FunctionDecl && callee->parent && callee->parent->kind == NodeKind::ClassDecl && argumentFoundFunction(name, i);
    }
    // The using-declarations of the library's names that stay in a function's block for such calls: the name, where it is
    // written, and where its block ends.
    struct KeptStdUsing
    {
      std::string name;
      uint32_t begin, end;
    };
    std::vector<KeptStdUsing> keptStdUsings;
    // Whether text has a `using std::NAME`, name being NAME.
    static bool hasStdUsing(std::string_view text, std::string_view name)
    {
      for (size_t at = text.find("using"); at != std::string_view::npos; at = text.find("using", at + 1))
      {
        size_t next = at + 5;
        bool found = at == 0 || !isIdentChar(text[at - 1]);
        for (std::string_view word : {std::string_view("std"), std::string_view("::"), name})
        {
          while (next < text.size() && isspace((unsigned char)text[next]))
            ++next;
          found = found && text.substr(next, word.size()) == word;
          next = std::min(next + word.size(), text.size());
        }
        if (found && (next == text.size() || !isIdentChar(text[next])))
          return true;
      }
      return false;
    }
    // Whether the text that the conversion writes has a `using std::NAME;` before offset in a block around it, name being
    // NAME: one of those kept, or one that a function-like macro's use writes (Eigen's `EIGEN_USING_STD(sqrt);`).
    bool stdUsingHoldsAt(const std::string& name, uint32_t offset)
    {
      if (std::any_of(keptStdUsings.begin(), keptStdUsings.end(), [&](const KeptStdUsing& k) { return k.name == name && k.begin < offset && offset < k.end; }))
        return true;
      for (const LocalMacroUse& use : localMacroUses)
      {
        if (use.begin >= offset)
          break;
        if (use.macro->body.find("using") == std::string::npos)
          continue;
        uint32_t end = UINT32_MAX;
        for (const BodyBlock& b : bodyBlocks)
          if (b.begin < use.begin && use.begin < b.end)
            end = std::min(end, b.end);
        if (end == UINT32_MAX || offset > end)
          continue;
        std::vector<std::string> args;
        for (auto [from, to] : use.args)
          args.emplace_back(text.substr(from, to - from));
        if (hasStdUsing(expandMacro(*use.macro, args, use.begin), name))
          return true;
      }
      return false;
    }
    // What a library function's name in kpp has before it where the name itself stays: `std::` or `::` (hypot, C's alone).
    // Empty where kpp has another name.
    static std::string scopeBefore(std::string_view kppName, std::string_view name)
    {
      for (std::string_view scope : {std::string_view("std::"), std::string_view("::")})
        if (kppName.size() == scope.size() + name.size() && kppName.substr(0, scope.size()) == scope && kppName.substr(scope.size()) == name)
          return std::string(scope);
      return {};
    }
    // Leaves the bare call of name at token i, the library's as far as the conversion knows, to its arguments where one may
    // find a function of the program (mayFindByArgument): C++ takes the better of that and the library's, `using std::sqrt;
    // return sqrt(x);` in a function template ceres' own sqrt of a Jet where x is one. The library's is found beside it by
    // the using-declaration that holds there, else by one that the conversion writes in the call's block (scope: `std::`, or
    // `::` for a function with no name of the library's). False where the call stands in no block, a member's initializer:
    // it is the library's then. (Until 2026-12-22 every such call was written `std::sqrt(x)`: "a call that did not resolve"
    // for such an instance, and, silently, the library's swap where the class's namespace has one of its own.)
    bool leftToArguments(const std::string& name, uint32_t i, const std::string& scope)
    {
      if (!mayFindByArgument(name, i) || !stdUsingWrittenAt(name, toks[i].offset, scope))
        return false;
      counts.add("bare calls of the library's functions left bare, as an argument may find one of the program's");
      keepBare(i);
      return true;
    }
    // Whether a using-declaration of the library's function of the name holds at offset (stdUsingHoldsAt), or one that the
    // conversion writes in the block there now.
    bool stdUsingWrittenAt(const std::string& name, uint32_t offset, const std::string& scope)
    {
      if (stdUsingHoldsAt(name, offset))
        return true;
      const BodyBlock* block = blockForUsing(name, offset);
      if (block)
        hiddenFunctionUsings.push_back({*block, name, scope, HiddenFunctionUsing::Of::Library});
      return block != nullptr;
    }
    // The scopes C++ looks a bare name written at offset up in, from the innermost namespace around it outwards, as
    // ScopeNames keys: a member function's class's namespaces, where its definition stands elsewhere, else those of the
    // namespace blocks and qualified definitions around it (classes among them, which declare no name in a namespace).
    std::vector<std::string> namespacesAround(uint32_t offset) const
    {
      std::string key;
      for (const ScopeRange& r : scopeRanges)
        if (r.begin <= offset && offset < r.end && r.key.size() > key.size())
          key = r.key;
      const MemberBody* innermost = nullptr;
      for (const MemberBody& b : memberBodies)
        if (b.begin <= offset && offset < b.end && (!innermost || b.end - b.begin < innermost->end - innermost->begin))
          innermost = &b;
      if (innermost)
        key = global.qualifiedName(innermost->cls) + "::";
      std::vector<std::string> out;
      while (!key.empty())
      {
        out.push_back(key);
        size_t cut = key.size() < 3 ? std::string::npos : key.rfind("::", key.size() - 3);
        key = cut == std::string::npos ? std::string() : key.substr(0, cut + 2);
      }
      return out;
    }
    // The blocks of the file's functions that begin with a `{` (a switch's body aside, whose statements belong to its
    // labels), an outer one before those in it: where each begins and ends.
    struct BodyBlock
    {
      uint32_t begin, end;
      const BlockStmt* block;
    };
    std::vector<BodyBlock> bodyBlocks;
    // Whether kpp finds a function of a namespace from another file than its own: not one of an unnamed namespace, a static
    // one or one that no other file declares, which are their file's own there too (but for those that a header's template finds),
    // and no specialization, which its template finds.
    bool seenFromOtherFiles(const FunctionDecl* f) const
    {
      if (foundByArgument && foundByArgument->count(f))
        return true;
      if ((f->flags & (DF_Static | DF_Specialization)) != 0 || f->name.last().hasTemplateArgs || (ownFunctions && ownFunctions->count(f)))
        return false;
      for (const Decl* p = f->parent; p; p = p->parent)
        if (p->kind == NodeKind::NamespaceDecl && static_cast<const NamespaceDecl*>(p)->name == UINT32_MAX && static_cast<const NamespaceDecl*>(p)->nested.empty())
          return false;
      return true;
    }
    // Of ofName, the functions of one name in one namespace: one that its file only declares is its definitions', which are the
    // file's own together.
    bool seenFromOtherFiles(const FunctionDecl* f, const std::vector<const FunctionDecl*>& ofName) const
    {
      return seenFromOtherFiles(f) && (f->body || std::none_of(ofName.begin(), ofName.end(), [&](const FunctionDecl* other)
                                                               { return other->file == f->file && ownFunctions && ownFunctions->count(other); }));
    }
    // The functions of <cmath> whose bare calls the token pass writes with `std::`.
    static const std::set<std::string_view>& cMathWrittenStd()
    {
      static const std::set<std::string_view> names = {"abs", "fabs", "floor", "ceil", "round", "trunc", "sqrt", "pow", "fmod", "exp", "log",
                                                       "sin", "cos", "atan2", "lround", "nextafter"};
      return names;
    }
    // What C++ finds of an unqualified name (hiddenNameFinding).
    struct HiddenName
    {
      std::set<std::string> found;  // the namespaces, each as it is written before the name: `::`, `lib::`; none: not known
      bool library = false;         // the library's, by a using-declaration
      std::set<std::string> hiding; // the namespaces of the declarations that only kpp finds, before it or beside it
      bool beside = false;          // (all of them beside it, where both are found: none hides it)
    };
    // Calls each with what every using-declaration of the name in the namespace of the ScopeNames key scope ("" the global one)
    // names, and its namespace, as it is written before the name; empty where it is the library's.
    template<typename Each>
    void usingDeclarationsIn(const std::string& scope, const std::string& name, Each&& each) const
    {
      if (!usingDeclarationTargets)
        return;
      if (auto declared = usingDeclarationTargets->find(scope.empty() ? std::string("(global)") : scope); declared != usingDeclarationTargets->end())
        for (auto [at, end] = declared->second.equal_range(name); at != end; ++at)
        {
          const std::string space = usingDeclarationSpace(at->second, name, *scopeNames);
          each(at->second, space == "(global)" ? std::string("::") : space);
        }
    }
    // Whether every function of the name that C++ sees in the namespace of the ScopeNames key space ("" the global one) from this
    // file's translation unit is one that the file declares only after offset.
    bool functionsDeclaredLater(const std::string& space, const std::string& name, uint32_t offset) const
    {
      auto functions = namespaceFunctionDecls->find(space + name);
      return functions != namespaceFunctionDecls->end() && std::none_of(functions->second.begin(), functions->second.end(), [&](const FunctionDecl* f)
             { return unitHas(f) && (f->file != in.parsed || f->token >= toks.size() || toks[f->token].offset < offset); });
    }
    // The namespaces that C++ finds an unqualified name written at offset in at the level of one around it, scope (its ScopeNames
    // key, "" the global one), each as it is written before the name (`::`, `lib::`): that one, where this file's translation
    // unit declares the name in it before offset, the ones of what the using-declarations in it name, and the ones that the
    // using-directives whose names are found at its level do ([basic.lookup.unqual], [namespace.udir] 2). library: whether a
    // using-declaration names the library's there. typeAlone: namespacesFound's.
    std::set<std::string> namespacesFoundAt(const std::string& scope, const std::string& name, uint32_t offset, bool& library, bool typeAlone = false) const
    {
      std::set<std::string> found;
      auto declares = [&](const std::string& space)
      {
        return namespaceNameFiles->count(space + name) && (!typeAlone || typeNamedIn(space, name)) && unitDeclares(space, name) &&
               !declaredLaterHere(space, name, offset);
      };
      const std::vector<std::string> within = scope.empty() ? std::vector<std::string>() : inlineNamespacesOf(scope); // (whose names are its own)
      if (!scope.empty() && (declares(scope) || std::any_of(within.begin(), within.end(), declares)))
        found.insert(scope);
      if (scope.empty() && !typeAlone && globalFunctionFiles && globalFunctionFiles->count(name) && unitDeclaresGlobalFunction(name) &&
          !functionsDeclaredLater(std::string(), name, offset))
        found.insert("::");
      usingDeclarationsIn(scope, name, [&](const UsingDeclarationTarget& target, const std::string& space)
      {
        if (!unitReads(target.file) || (target.file == inputIndex && target.offset > offset) ||
            (typeAlone && !space.empty() && !typeNamedIn(space == "::" ? std::string("(global)") : space, name)))
          return;
        if (!space.empty())
          found.insert(space);
        else
          library = true;
      });
      for (const LeakedRange& r : readRanges)
        if (r.begin <= offset && offset < r.end && r.at == scope)
          namespacesFound(r.key, name, found, true, typeAlone);
      for (const DirectiveRange& r : directiveRanges)
        if (r.removed && r.begin <= offset && offset < r.end && r.at == scope)
          namespacesFound(r.key, name, found, true, typeAlone);
      if (scope.empty() && fileScopeDirectives)
        for (const std::string& key : *fileScopeDirectives)
          namespacesFound(key, name, found, true, typeAlone);
      return found;
    }
    // Whether this file finds, in kpp, what another one declares of the name in the namespace of the ScopeNames key scope ("" the
    // global one): one that its file writes private, kpp finds in that file (this one's, where the two are one output file).
    bool seenFromOutside(const std::string& scope, const std::string& name) const
    {
      auto functions = namespaceFunctionDecls->find(scope + name);
      if (functions != namespaceFunctionDecls->end())
        return std::any_of(functions->second.begin(), functions->second.end(),
                           [&](const FunctionDecl* f) { return seenFromOtherFiles(f, functions->second) || (f->file != in.parsed && sameOutputFile(f->file, in.parsed)); });
      auto owners = privateNames ? privateNames->end() : PrivateNames::const_iterator();
      if (!privateNames || (owners = privateNames->find(scope + name)) == privateNames->end())
        return true; // (a type or a variable)
      auto files = namespaceNameFiles->find(scope + name);
      return files == namespaceNameFiles->end() || std::any_of(files->second.begin(), files->second.end(), [&](uint32_t file)
      {
        auto own = owners->second.find(file);
        return own == owners->second.end() || sameOutputFile(own->second, in.parsed);
      });
    }
    // The namespaces where kpp finds the name through a using-directive naming the namespace of the ScopeNames key that this file's
    // translation unit reads, and C++ does not: only files that the unit does not read declare it there (typeAlone: namespacesFound's).
    void anothersFound(const std::string& key, const std::string& name, std::set<std::string>& out, bool typeAlone) const
    {
      std::set<std::string> all, own;
      namespacesFound(key, name, all, false, typeAlone);
      if (all.empty())
        return;
      namespacesFound(key, name, own, true, typeAlone);
      for (const std::string& space : all)
        if (!own.count(space) && seenFromOutside(space == "::" ? std::string() : space, name))
          out.insert(space);
    }
    // Whether a using-directive that C++'s translation unit has finds the name at offset, and kpp finds one that only other files
    // declare through another, one that the unit does not read (leakedRanges) or one whose namespace those files are in.
    bool besideAnothersDirective(const std::string& name, uint32_t offset) const
    {
      if (!namespaceNameFiles || !namespaceFunctionDecls || !scopeNames)
        return false;
      bool found = false, another = false;
      auto look = [&](const std::string& key)
      {
        std::set<std::string> others;
        found = found || namespaceFinds(key, name, false, true);
        if (!another)
          anothersFound(key, name, others, false);
        another = another || !others.empty();
      };
      for (const LeakedRange& r : readRanges)
        if (r.begin <= offset && offset < r.end)
          look(r.key);
      if (fileScopeDirectives)
        for (const std::string& key : *fileScopeDirectives)
          look(key);
      if (!found)
        return false;
      return another || std::any_of(leakedRanges.begin(), leakedRanges.end(), [&](const LeakedRange& r)
                                    { return r.begin <= offset && offset < r.end && namespaceFinds(r.key, name); });
    }
    // Whether something closer than every namespace declares the name for a use at offset: a function's own declaration or, with usings, its
    // using-declaration, or a class around it. typeAlone: for a use before `::` or after a class-key.
    bool declaredCloserThanNamespaces(const std::string& name, uint32_t offset, bool usings, bool typeAlone = false) const
    {
      for (const auto* locals : {&localNames, &localTypeNames, &closerEnumerators, &localClassMembers, &blockUsingDeclaredNames})
        if (auto l = locals->find(name); l != locals->end() && !(typeAlone && (locals == &localNames || locals == &closerEnumerators)) &&
                                         (usings || locals != &blockUsingDeclaredNames))
          for (auto [declared, end] : l->second)
            if (declared <= offset && offset < end)
              return true;
      // (a member of a class around it, and in a class's body outside its functions a friend's name too)
      if (classMemberNamedAt(name, offset))
        return true;
      // (a member of a class around that one, or of the class whose member's definition holds it outside its body, `Shape::Shape() : kind(0) {}`)
      for (const ScopeRange& r : scopeRanges)
        if (!r.namespaceBlock && (r.classBody ? r.body : r.begin) <= offset && offset < r.end && !(namespaceFiles && namespaceFiles->count(r.key)) &&
            scopeNamed(r.key, name))
          return true;
      if (std::any_of(memberBodies.begin(), memberBodies.end(), [&](const MemberBody& b) { return b.begin <= offset && offset < b.end; }))
        return false;
      return std::any_of(scopeRanges.begin(), scopeRanges.end(), [&](const ScopeRange& r)
      {
        if (!r.classBody || offset < r.body || offset >= r.end || namespaceNameFiles->count(r.key + name))
          return false;
        auto it = scopeNames->find(r.key);
        return it != scopeNames->end() && it->second.count(name) != 0;
      });
    }
    // What C++ finds of an unqualified name written at offset, where kpp, which sees the whole program, finds before it a
    // declaration of the name in a namespace nearer to it that no file of this one's translation unit has (unitDeclares),
    // or that this file has only further down (declaredLaterHere): that one hides C++'s. Or finds one beside it through a
    // header's using-directive that the translation unit does not read (leakedRanges), or in another file's part of the
    // namespace that one it reads names (anothersFound). Nothing where kpp finds C++'s alone.
    // C++ takes the innermost scope around the name that has it, of the translation unit's: a namespace's own declarations
    // (its inline namespaces' too), what a using-declaration in it names, and what the using-directives whose names are
    // found at its level do ([basic.lookup.unqual], [namespace.udir] 2). typeAlone: namespacesFound's. Until 2026-12-29 what a
    // directive finds in other files' parts of its namespace was left out: a function of a program has two
    // directives and names the variables of a namespace of the file's own, and another file has a namespace of that name within
    // the second directive's; and a function of that kind was called where it took the arguments better, silently.
    std::optional<HiddenName> hiddenNameFinding(const std::string& name, uint32_t offset, bool typeAlone = false)
    {
      if (in.c || !namespaceNameFiles || !namespaceFunctionDecls || !scopeNames || !includedInputs || inputIndex >= includedInputs->size())
        return std::nullopt;
      if (unitFiles.empty())
        unitFiles = unitFilesOf(inputIndex, *includedInputs, readBeforeInEveryUnit);
      auto named = [&](const std::string& space) { return !typeAlone || typeNamedIn(space, name); };
      // The namespaces around the name and the global one, the innermost first, each with its inline namespaces, whose
      // names are its own; and at each the namespaces of what only kpp finds there, by a directive (leaked) or otherwise.
      struct Level
      {
        std::string scope;
        std::vector<std::string> spaces;
        std::set<std::string> others, leaked;
      };
      std::vector<Level> levels;
      bool hidden = false;
      auto addLeaked = [&](Level& level)
      {
        for (const LeakedRange& r : leakedRanges)
          if (r.begin <= offset && offset < r.end && r.at == level.scope)
            namespacesFound(r.key, name, level.leaked, false, typeAlone);
        for (const LeakedRange& r : readRanges)
          if (r.begin <= offset && offset < r.end && r.at == level.scope)
            anothersFound(r.key, name, level.leaked, typeAlone);
        if (level.scope.empty() && fileScopeDirectives)
          for (const std::string& key : *fileScopeDirectives)
            anothersFound(key, name, level.leaked, typeAlone);
        hidden = hidden || !level.others.empty() || !level.leaked.empty();
      };
      for (const std::string& scope : namespacesAround(offset))
      {
        Level level{scope, {scope}, {}, {}};
        if (inlineNamespaces)
          for (const std::string& key : *inlineNamespaces)
            if (key.size() > scope.size() && key.compare(0, scope.size(), scope) == 0 && inlineBetween(scope, key))
              level.spaces.push_back(key);
        for (const std::string& space : level.spaces)
          if (namespaceNameFiles->count(space + name) && named(space) &&
              (unitDeclares(space, name) ? declaredLaterHere(space, name, offset) : seenFromOutside(space, name)))
            level.others.insert(space);
        usingDeclarationsIn(scope, name, [&](const UsingDeclarationTarget& target, const std::string& space)
        {
          if (!unitFiles[target.file] && !space.empty() && named(space == "::" ? std::string("(global)") : space))
            level.others.insert(space);
        });
        addLeaked(level);
        levels.push_back(std::move(level));
      }
      Level outermost;
      if (!typeAlone && globalFunctionFiles && globalFunctionFiles->count(name) && !unitDeclaresGlobalFunction(name) && seenFromOutside(std::string(), name))
        outermost.others.insert("::");
      addLeaked(outermost);
      levels.push_back(std::move(outermost));
      if (!hidden)
        return std::nullopt;
      HiddenName out;
      std::set<std::string>& found = out.found;     // (of the first level with any)
      std::set<std::string> before, beside;         // (the namespaces of what kpp finds before it, and with it)
      for (const Level& level : levels)
      {
        found = namespacesFoundAt(level.scope, name, offset, out.library, typeAlone);
        if (!found.empty() || out.library)
        {
          // (the namespace's own beside another file's are one name of it, which nothing tells apart; what a using-directive
          // finds at the namespace's level is not)
          beside = level.leaked;
          if (!found.count(level.scope.empty() ? std::string("::") : level.scope))
            beside.insert(level.others.begin(), level.others.end());
          break;
        }
        before.insert(level.leaked.begin(), level.leaked.end());
        if (!level.scope.empty()) // (a global function that nothing around the call declares: a header relies on its includers)
          before.insert(level.others.begin(), level.others.end());
      }
      for (const std::string& space : found) // (another file's using-declaration of what C++ finds)
      {
        before.erase(space);
        beside.erase(space);
      }
      out.beside = before.empty();
      before.insert(beside.begin(), beside.end());
      if (before.empty())
        return std::nullopt;
      if (declaredCloserThanNamespaces(name, offset, true, typeAlone))
        return std::nullopt;
      out.hiding = std::move(before);
      const bool program = (globalFunctionFiles && globalFunctionFiles->count(name)) || globalNamed(name);
      // (C's, but for a name that the token pass writes as the library's, `sqrt(x)`, and <math.h>'s macros, which are functions
      // in C++. Until 2026-12-22 one that the library has under the same name was left bare: `cosh(x)` in ceres::internal,
      // beside ceres' own cosh(const Jet<T, N>&) of a header that the file does not read, was "a call that did not resolve".)
      static const std::set<std::string_view> macros = {"isfinite", "isinf", "isnan", "isnormal", "signbit", "isgreater", "isgreaterequal", "isless",
                                                        "islessequal", "islessgreater", "isunordered"};
      auto library = stdNames.find(name);
      if (found.empty() && !out.library && !typeAlone && !program && cStandardLibraryName(name) &&
          (library == stdNames.end() || (library->second == "std::" + name && !cMathWrittenStd().count(name) && !macros.count(name))))
        found.insert("::");
      // (a global class, alias or variable that this file's translation unit declares)
      if (found.empty() && !out.library && globalNamed(name) && named("(global)") && unitDeclares("(global)", name))
        found.insert("::");
      return out;
    }
    // The namespace to write before the bare name at token i, no call's, that a namespace around it declares where C++ does not
    // see it (hiddenNameFinding), only further down in the file (declaredLaterHere: later) or only in a file that its translation
    // unit does not read: the one that C++ finds the name in. "" where there is none, "?" where the conversion does not know it.
    // A class that its class-key names there, and that C++ finds nowhere, is the namespace's ([basic.lookup.elab] 3): `typedef
    // union Stream StreamT;` before that union (the LZ4 which Unreal's trace library holds in a namespace, beside LZ4's own
    // global one in another file). (Until 2026-12-22 the global one, silently where it fits; and until 2026-12-23 a type, a
    // variable or an enumerator of another file stayed what kpp found: `LineSearchDirectionType type{LBFGS};` in a header of
    // ceres::internal is ceres' enumerator, the header's own source file has a class of that name.)
    std::string scopeBeforeHiddenName(uint32_t i, bool& later)
    {
      const std::string name(spelling(i));
      const uint32_t offset = toks[i].offset;
      const auto own = laterNames().find(name);
      later = own != laterNames().end() && std::any_of(own->second.begin(), own->second.end(), [&](const LaterName& l) { return offset < l.from; });
      if (!later && !(namesDeclaredAround && namesDeclaredAround->count(name)) && !besideAnothersDirective(name, offset))
        return std::string();
      // (before `::` and after a class-key C++ looks for types and namespaces alone)
      const bool typeAlone = elaboratedTypeUseAt(i) || (i + 1 < toks.size() && toks[i + 1].is(P::ColonColon));
      const std::optional<HiddenName> hidden = hiddenNameFinding(name, offset, typeAlone);
      later = later && hidden && std::any_of(hidden->hiding.begin(), hidden->hiding.end(),
                                             [&](const std::string& space) { return declaredLaterHere(space, name, offset); });
      if (!hidden || (!later && hidden->library))
        return std::string();
      // (a namespace's name is namespaceAsTranslationUnitFinds')
      auto isNamespace = [&](const std::string& space) { return namespaceFiles && namespaceFiles->count((space == "::" ? std::string() : space) + name + "::"); };
      if (!later && (std::any_of(hidden->found.begin(), hidden->found.end(), isNamespace) ||
                     (!typeAlone && std::all_of(hidden->hiding.begin(), hidden->hiding.end(), isNamespace))))
        return std::string();
      if (hidden->found.empty() && !hidden->library && elaboratedTypeUseAt(i) && !usingEnumNameAt(i))
        return std::string();
      return hidden->found.size() == 1 && !hidden->library ? *hidden->found.begin() : std::string("?");
    }
    // The same for an unqualified name in a macro's text written out at offset, as it is written before the name; "" where kpp finds
    // what C++ does, where the conversion does not know what that is, and where a using-declaration in the block says it
    // (writeHiddenFunctionUsings): a called one's, whose arguments may bring another function or that two namespaces' functions are.
    // typeAlone: before `::`.
    std::string scopeBeforeHiddenNameInText(const std::string& name, uint32_t offset, bool typeAlone, bool called)
    {
      if (!(namesDeclaredAround && namesDeclaredAround->count(name)) && !besideAnothersDirective(name, offset))
        return std::string();
      const std::optional<HiddenName> hidden = hiddenNameFinding(name, offset, typeAlone);
      if (!hidden)
        return std::string();
      const std::set<std::string>& found = hidden->found;
      auto isNamespace = [&](const std::string& space) { return namespaceFiles && namespaceFiles->count((space == "::" ? std::string() : space) + name + "::"); };
      if (std::any_of(found.begin(), found.end(), isNamespace) ||
          (!typeAlone && std::all_of(hidden->hiding.begin(), hidden->hiding.end(), isNamespace)))
        return std::string();
      if (found.size() == 1 && !hidden->library && !(called && anotherByArgument(name, UINT32_MAX, found)))
      {
        counts.add("names in a macro's text that kpp finds in another file's declaration beside C++'s or before it, qualified by the namespace C++ finds them in");
        return writtenAt(*found.begin(), offset);
      }
      const BodyBlock* block = called && !found.empty() && !hidden->library ? blockForUsing(name, offset) : nullptr;
      if (block)
        for (const std::string& space : found)
          hiddenFunctionUsings.push_back({*block, name, writtenAt(space, offset)});
      counts.add(block ? "names in a macro's text that kpp finds in another file's declaration beside C++'s or before it, which a using-declaration in the block of the use names"
                       : "names in a macro's text that kpp finds in another file's declaration beside C++'s or before it, left as written: what C++ finds there the conversion does not know");
      return std::string();
    }
    // Whether this file's translation unit (unitDeclares) has the file a declaration stands in.
    bool unitHas(const Decl* d) const
    {
      if (!inputOfParsed || !includedInputs || inputIndex >= includedInputs->size())
        return true;
      auto file = inputOfParsed->find(d->file);
      if (file == inputOfParsed->end())
        return true;
      if (unitFiles.empty())
        unitFiles = unitFilesOf(inputIndex, *includedInputs, readBeforeInEveryUnit);
      return unitFiles[file->second];
    }
    // The declaration a type's name is, past its aliases, a const and a reference: the definition of a class or an
    // enumeration. Null for another type (a pointer, an array, a built-in one) and for a name the parse did not resolve.
    const Decl* namedTypeDecl(const Type* t) const
    {
      for (int depth = 0; t && depth < 16; ++depth)
        switch (t->kind)
        {
          case NodeKind::ConstType: t = static_cast<const ConstType*>(t)->inner; break;
          case NodeKind::LRefType: t = static_cast<const LRefType*>(t)->referenced; break;
          case NodeKind::RRefType: t = static_cast<const RRefType*>(t)->referenced; break;
          case NodeKind::NamedType:
          {
            Decl* d = global.throughUsing(static_cast<const NamedType*>(t)->resolved);
            if (d && d->kind == NodeKind::UsingAliasDecl)
              t = static_cast<UsingAliasDecl*>(d)->type;
            else if (d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
              t = static_cast<VariableDecl*>(d)->type;
            else
            {
              Decl* definition = d && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl) ? global.definitionOf(d) : nullptr;
              return definition ? definition : d;
            }
            break;
          }
          default: return nullptr;
        }
      return nullptr;
    }
    // The class or enumeration of a call's one argument, where the argument's own declaration says it: a variable's, a
    // parameter's or a member's, or a cast's. Null for another argument (a call's, whose overload the conversion does not
    // choose, an operator's), for a class template's instance and a class in one, and for a call with template arguments.
    const Decl* argumentClass(const CallExpr* call) const
    {
      if (call->args.size() != 1 || (call->callee->kind == NodeKind::NameExpr && static_cast<const NameExpr*>(call->callee)->name.last().hasTemplateArgs))
        return nullptr;
      const Expr* e = call->args[0];
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<const ParenExpr*>(e)->inner;
      const Type* t = nullptr;
      if (e && e->kind == NodeKind::CastExpr)
        t = static_cast<const CastExpr*>(e)->type;
      else if (e && e->kind == NodeKind::NamedCastExpr)
        t = static_cast<const NamedCastExpr*>(e)->type;
      else if (e && e->kind == NodeKind::FunctionalCastExpr)
        t = static_cast<const FunctionalCastExpr*>(e)->type;
      else if (e)
      {
        // (`a.b.c`: a member's of a declared variable's)
        const Decl* d = e->kind == NodeKind::MemberExpr ? static_cast<const MemberExpr*>(e)->resolved : nullptr;
        while (e && e->kind == NodeKind::MemberExpr)
          e = static_cast<const MemberExpr*>(e)->base;
        if (e && e->kind == NodeKind::NameExpr && !d)
          d = global.throughUsing(static_cast<const NameExpr*>(e)->resolved);
        else if (!e || (e->kind != NodeKind::NameExpr && e->kind != NodeKind::ThisExpr))
          d = nullptr;
        if (d && !unitHas(d)) // (another file's of the name, which C++ does not see)
          d = nullptr;
        t = d && d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef) ? static_cast<const VariableDecl*>(d)->type
          : d && d->kind == NodeKind::ParamDecl                                ? static_cast<const ParamDecl*>(d)->type
                                                                               : nullptr;
      }
      const Decl* c = namedTypeDecl(t);
      if (!c || (c->kind != NodeKind::ClassDecl && c->kind != NodeKind::EnumDecl) || !c->ownScope || !unitHas(c))
        return nullptr;
      for (const Decl* p = c; p; p = p->parent)
        if (p->isTemplate || !p->templateParams.empty())
          return nullptr;
      return c;
    }
    // How functions take a call's one argument, a value of the class or enumeration c (argumentClass). C++ calls one that
    // takes it as it is before any that converts it and before a template ([over.match.best.general] 2), so the
    // conversion knows which where none may take it better.
    struct ArgumentFit
    {
      bool asItIs = false; // a function, no template, does: a parameter of c, by value or a const reference
      bool unknown = false; // one may take it better (a reference to what may change, `T &&`), or as well as the conversion knows
    };
    void addFit(ArgumentFit& fit, const std::string& name, const FunctionDecl* f, const Decl* c) const
    {
      auto needed = [](const Decl* p) { return p && p->kind == NodeKind::ParamDecl && !static_cast<const ParamDecl*>(p)->defaultValue && !static_cast<const ParamDecl*>(p)->isPack; };
      if (f->params.empty() || std::any_of(f->params.begin() + 1, f->params.end(), needed) || f->params[0]->kind != NodeKind::ParamDecl)
        return;
      Type* parameter = static_cast<ParamDecl*>(f->params[0])->type;
      // (whether it binds the argument itself, not a const one)
      bool reference = false, constant = false, placeholder = false;
      const Type* t = parameter;
      for (bool more = true; t && more;)
        switch (t->kind)
        {
          case NodeKind::ConstType: constant = true, t = static_cast<const ConstType*>(t)->inner; break;
          case NodeKind::LRefType: reference = true, constant = false, t = static_cast<const LRefType*>(t)->referenced; break;
          case NodeKind::RRefType: reference = true, constant = false, t = static_cast<const RRefType*>(t)->referenced, more = false; break;
          case NodeKind::AutoType: placeholder = true, more = false; break;
          case NodeKind::BuiltinType: case NodeKind::PointerType: case NodeKind::ArrayType: case NodeKind::FunctionType: case NodeKind::MemberPointerType: return;
          default: more = false; break;
        }
      const Decl* d = placeholder ? nullptr : namedTypeDecl(t);
      const bool itself = reference && !constant;
      if (placeholder || (d && d->kind == NodeKind::TemplateParamDecl))
        fit.unknown = fit.unknown || itself;
      else if (d == c)
        (itself ? fit.unknown : f->isTemplate || !f->templateParams.empty() ? fit.unknown : fit.asItIs) = true;
      else if (!d || (d->kind != NodeKind::ClassDecl && d->kind != NodeKind::EnumDecl))
        fit.unknown = fit.unknown || !typeKnownFor(name, parameter);
    }
    // Whether an argument that a function template can take brings it in C++ too, by its class's namespace: one with a
    // parameter of an instance of a class template that the same file declares in the same namespace.
    bool foundByWhatItTakes(const FunctionDecl* f) const
    {
      if (!f->isTemplate && f->templateParams.empty())
        return false;
      return std::any_of(f->params.begin(), f->params.end(), [&](const Decl* p)
      {
        const Decl* d = p && p->kind == NodeKind::ParamDecl ? namedTypeDecl(static_cast<const ParamDecl*>(p)->type) : nullptr;
        return d && d->kind == NodeKind::ClassDecl && (d->isTemplate || !d->templateParams.empty()) && d->file == f->file &&
               namespaceNamesAround(d, symbols) == namespaceNamesAround(f, symbols);
      });
    }
    // What C++ finds of a bare call's name (hiddenFunctionFinding).
    struct HiddenFunction
    {
      // As kpp finds it; beside another file's that takes no argument it does not take in C++ (the call stays as it is
      // written); otherwise, as the conversion does not know; or in another namespace than kpp: scope.
      enum class Found { AsInCpp, BesideIt, Unknown, Elsewhere } found = Found::AsInCpp;
      std::string scope;       // the namespace, as it is written before the name: `::`, `lib::`
      std::vector<std::string> others; // more of them, whose functions are one overload set with that one's
      bool byArgument = false; // an argument may find another function too
      std::string hiding;      // the namespace of the declaration that only kpp finds
    };
    // What C++ finds of the bare call of name at token i, where kpp finds before it a declaration that no file of this
    // one's translation unit has (hiddenNameFinding). Unreal's `LexToString(CasType)` in UE::IoStore calls the global
    // LexToString(EOnDemandInstallCasType); IoStoreOnDemandInternals.cpp defines UE::IoStore's LexToString(const
    // FOnDemandContentHandle&), a friend its header declares in the class alone, where only an argument of the class finds
    // it ([namespace.memdef] 3). The call did not convert its argument there; with a type that does, `widthOf(3)` beside
    // another file's lib::widthOf(double), it called that one, silently (cppinput/a_function_only_another_file_declares_
    // hides_no_global_one).
    // Where C++ finds one namespace's, the call written with the namespace calls what C++ does; where an argument may find
    // another function, a friend its class alone declares or one of another namespace, or has a type the conversion does
    // not know, a using-declaration in the call's block does (writeHiddenFunctionUsings).
    // So too for a call of a function that C++ finds by an argument (argumentFoundFunction): kpp finds that one as well, but
    // beside the other file's, which may take the call better. Where the one argument's declaration says its class, and a
    // function takes that as it is (ArgumentFit), the call is that function's: written with its namespace, or as it stands
    // where the argument finds it and none of the other file's takes the argument as well.
    HiddenFunction hiddenFunctionFinding(const std::string& name, uint32_t i)
    {
      HiddenFunction out;
      auto call = bareCallAt.find(i);
      if (call == bareCallAt.end())
        return out;
      std::optional<HiddenName> hidden = hiddenNameFinding(name, toks[i].offset);
      if (!hidden)
        return out;
      out.hiding = *hidden->hiding.begin();
      out.found = HiddenFunction::Found::Unknown;
      std::set<std::string>& found = hidden->found;
      // (a namespace, as it is written before the name, or an inline one of it)
      auto oneWithIt = [&](const std::string& written, const std::string& s)
      {
        const std::string space = written == "::" ? std::string() : written;
        return s == written || (s.size() > space.size() && s != "::" && s.compare(0, space.size(), space) == 0 && inlineNamespaces && inlineBetween(space, s));
      };
      // The functions of the name in one, those of this file's translation unit or, without unit, what kpp finds of the others.
      auto functionsIn = [&](const std::string& written, bool unit)
      {
        std::vector<const FunctionDecl*> out;
        auto add = [&](const std::string& space)
        {
          if (auto fs = namespaceFunctionDecls->find(space + name); fs != namespaceFunctionDecls->end())
            for (const FunctionDecl* f : fs->second)
              if (const bool later = declaredLaterHere(space, name, toks[i].offset); unit ? unitHas(f) && !later : later || (!unitHas(f) && seenFromOtherFiles(f, fs->second)))
                out.push_back(f);
        };
        add(written == "::" ? std::string() : written);
        if (inlineNamespaces)
          for (const std::string& space : *inlineNamespaces)
            if (space != written && oneWithIt(written, space))
              add(space);
        return out;
      };
      std::vector<const FunctionDecl*> others;
      bool onlyFunctions = true;
      for (const std::string& space : hidden->hiding)
      {
        const std::vector<const FunctionDecl*> fs = functionsIn(space, false);
        onlyFunctions = onlyFunctions && !fs.empty();
        others.insert(others.end(), fs.begin(), fs.end());
      }
      // (beside C++'s, templates alone whose arguments find them in C++ too: Blender's fetch_soa_component of a quaternion)
      if (hidden->beside && onlyFunctions && std::all_of(others.begin(), others.end(), [&](const FunctionDecl* f) { return foundByWhatItTakes(f); }))
      {
        out.found = HiddenFunction::Found::BesideIt;
        return out;
      }
      std::vector<BroughtFunction> brought;
      argumentFoundFunction(name, i, &brought);
      brought.erase(std::remove_if(brought.begin(), brought.end(), [&](const BroughtFunction& b) { return !unitHas(b.function); }), brought.end());
      const bool library = hidden->library || stdFoundBare(i);
      if (const Decl* c = library ? nullptr : argumentClass(call->second))
      {
        ArgumentFit all, byArgument, other;
        std::string taker;
        bool known = true; // (what C++ finds by the name alone are functions, beside which it looks for the argument's)
        for (const std::string& space : found)
        {
          ArgumentFit fit;
          const std::vector<const FunctionDecl*> fs = functionsIn(space, true);
          known = known && !fs.empty();
          for (const FunctionDecl* f : fs)
            addFit(fit, name, f, c);
          if (fit.asItIs)
            taker = space;
          all.unknown = all.unknown || fit.unknown;
        }
        for (const BroughtFunction& b : brought)
          addFit(byArgument, name, b.function, c);
        for (const FunctionDecl* f : others)
          addFit(other, name, f, c);
        if (known && !all.unknown && !byArgument.unknown)
        {
          if (!taker.empty())
          {
            out.found = HiddenFunction::Found::Elsewhere;
            out.scope = taker;
            return out;
          }
          if (byArgument.asItIs && onlyFunctions && !other.asItIs && !other.unknown)
          {
            out.found = HiddenFunction::Found::BesideIt;
            return out;
          }
        }
      }
      // (by an argument alone, as far as the conversion knows: a namespace that an argument brings a function from that takes
      // it; where another brings one too, a using-declaration of the one's leaves the other's to it)
      if (found.empty() && !library)
        if (auto b = std::find_if(brought.begin(), brought.end(), [](const BroughtFunction& b) { return b.takes && !b.space.empty(); }); b != brought.end())
          found.insert(b->space);
      if (found.empty() || library) // (or the library's beside them)
        return out;
      if (found.size() > 1 && !std::all_of(found.begin(), found.end(), [&](const std::string& space) { return !functionsIn(space, true).empty(); }))
        return out;
      out.found = HiddenFunction::Found::Elsewhere;
      out.scope = *found.begin();
      out.others.assign(std::next(found.begin()), found.end());
      out.byArgument = !out.others.empty();
      if (out.byArgument)
        return out;
      // (a type's name, a call that makes a value of the type, is no function: C++ looks for none by an argument there)
      const std::string space = out.scope == "::" ? std::string() : out.scope;
      auto types = scopeTypeNames ? scopeTypeNames->find(space.empty() ? std::string("(global)") : space) : decltype(scopeTypeNames->end()){};
      if (namespaceFunctionDecls->count(space + name) || !scopeTypeNames || types == scopeTypeNames->end() || !types->second.count(name))
      {
        out.byArgument = !std::all_of(brought.begin(), brought.end(), [&](const BroughtFunction& b) { return oneWithIt(out.scope, b.space); });
        for (Expr* argument : call->second->args)
          out.byArgument = out.byArgument || !argumentKnownFor(name, argument);
      }
      return out;
    }
    // The program's functions that have the name of one of the library's which C++'s std has none of (convertToKpp).
    const std::map<std::string, LibraryNamesake>* libraryNamesakes = nullptr;
    // Whether argument-dependent lookup may look in std for an argument of type t ([basic.lookup.argdep] 3): its class is std's,
    // or a base or a template argument of it is. One that the conversion does not know may be, a template's parameter too.
    bool mayBringStd(Type* t, int depth = 0) const
    {
      auto anyOf = [&](const NamePart& part)
      {
        return std::any_of(part.templateArgs.begin(), part.templateArgs.end(), [&](Node* argument)
        {
          return argument && argument->kind <= NodeKind::PackType && mayBringStd(static_cast<Type*>(argument), depth + 1);
        });
      };
      for (; t && depth < 16; ++depth)
        switch (t->kind)
        {
          case NodeKind::ConstType: t = static_cast<ConstType*>(t)->inner; break;
          case NodeKind::LRefType: t = static_cast<LRefType*>(t)->referenced; break;
          case NodeKind::RRefType: t = static_cast<RRefType*>(t)->referenced; break;
          case NodeKind::PointerType: t = static_cast<PointerType*>(t)->pointee; break;
          case NodeKind::ArrayType: t = static_cast<ArrayType*>(t)->element; break;
          case NodeKind::BuiltinType: return false;
          case NodeKind::NamedType:
          {
            auto* named = static_cast<NamedType*>(t);
            Decl* d = global.throughUsing(named->resolved);
            if (!d)
              return exactIntegerName(named).empty();
            if (std::any_of(named->name.parts.begin(), named->name.parts.end(), anyOf))
              return true;
            if (d->kind == NodeKind::UsingAliasDecl)
              t = static_cast<UsingAliasDecl*>(d)->type;
            else if (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
              t = static_cast<VariableDecl*>(d)->type;
            else if (d->kind == NodeKind::ClassDecl)
            {
              Decl* definition = global.definitionOf(d);
              auto* c = static_cast<ClassDecl*>(definition ? definition : d);
              for (const ClassDecl::Base& base : c->bases)
                if (mayBringStd(base.type, depth + 1))
                  return true;
              return std::any_of(c->templateParams.begin(), c->templateParams.end(), [&](Decl* p)
              {
                Node* given = p->kind == NodeKind::TemplateParamDecl ? static_cast<TemplateParamDecl*>(p)->defaultArg : nullptr;
                return given && given->kind <= NodeKind::PackType && mayBringStd(static_cast<Type*>(given), depth + 1);
              });
            }
            else
              return d->kind != NodeKind::EnumDecl;
            break;
          }
          default: return true;
        }
      return true;
    }
    bool mayBringStd(Expr* e, int depth = 0)
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      if (!e || depth > 16)
        return true;
      switch (e->kind)
      {
        case NodeKind::LiteralExpr:
        {
          // (`"text"s` and `5ms` are std's)
          const std::string_view text = spelling(e->token);
          return text.find('"') != std::string_view::npos ? text.back() != '"'
                                                          : isdigit((unsigned char)text[0]) && strchr("snh", text.back());
        }
        case NodeKind::LambdaExpr:
        case NodeKind::SizeofExpr:
        case NodeKind::NoexceptExpr:
        case NodeKind::RequiresExpr: return false;
        case NodeKind::UnaryExpr:
          if (auto* unary = static_cast<UnaryExpr*>(e); !unary->isKeyword)
            return P(unary->op) != P::Bang && mayBringStd(unary->operand, depth + 1);
          break;
        case NodeKind::BinaryExpr:
          if (auto* binary = static_cast<BinaryExpr*>(e); !binary->isKeyword)
            switch (P(binary->op))
            {
              case P::EqEq:
              case P::NotEq:
              case P::Less:
              case P::Greater:
              case P::LessEq:
              case P::GreaterEq:
              case P::AndAnd:
              case P::OrOr: return false;
              case P::Comma: return mayBringStd(binary->rhs, depth + 1);
              default: return mayBringStd(binary->lhs, depth + 1) || mayBringStd(binary->rhs, depth + 1);
            }
          break;
        case NodeKind::ConditionalExpr:
          return mayBringStd(static_cast<ConditionalExpr*>(e)->then, depth + 1) ||
                 mayBringStd(static_cast<ConditionalExpr*>(e)->else_, depth + 1);
        case NodeKind::NameExpr:
          if (Decl* d = global.throughUsing(static_cast<NameExpr*>(e)->resolved); d && d->kind == NodeKind::EnumeratorDecl)
            return false;
          break;
        case NodeKind::CallExpr:
          // A std container's or string's count, and its text: numbers and characters.
          if (Expr* callee = static_cast<CallExpr*>(e)->callee;
              callee->kind == NodeKind::MemberExpr && !static_cast<MemberExpr*>(callee)->resolved)
          {
            static const std::set<std::string_view> plain = {"size", "length", "empty", "count", "capacity", "max_size", "c_str"};
            const QualifiedName& member = static_cast<MemberExpr*>(callee)->member;
            if (member.parts.size() == 1 && member.parts[0].symbol != UINT32_MAX &&
                plain.count(symbols.name(member.parts[0].symbol)))
              return false;
          }
          break;
        default: break;
      }
      return mayBringStd(plainTypeOf(e), depth + 1);
    }
    // The namespace, as it is written before the name, that the bare call of name at token i needs: the one of the program's
    // function that it calls in C++, where kpp finds the library's function of the name too, by an argument of std's
    // ([basic.lookup.argdep]). C++'s std has none of that name. (Until 2026-12-29 the call of a program's own `std::string
    // toString(std::string_view)` with a std::string was the library's `String toString(const String&)`, without a word; one
    // that both take alike, `eraseIf(list, isOdd)`, was ambiguous.) "" for a call that stays bare: one that the library's
    // cannot take, and one whose name several namespaces of the program declare, where an argument may bring another's function
    // than the one that the name alone finds.
    std::string besideLibrarys(const std::string& name, uint32_t i)
    {
      if (in.c || !libraryNamesakes)
        return {};
      auto own = libraryNamesakes->find(name);
      auto call = bareCallAt.find(i);
      if (own == libraryNamesakes->end() || call == bareCallAt.end())
        return {};
      const Decl* callee = global.throughUsing(static_cast<const NameExpr*>(call->second->callee)->resolved);
      if (callee && (callee->kind != NodeKind::FunctionDecl ||
                     (callee->parent && callee->parent->kind != NodeKind::NamespaceDecl)))
        return {}; // (a class's member, a variable, a type)
      const Span<Expr*>& args = call->second->args;
      const bool expands = std::any_of(args.begin(), args.end(), [](const Expr* e)
      {
        return e && e->kind == NodeKind::UnaryExpr && static_cast<const UnaryExpr*>(e)->op == uint32_t(P::Ellipsis);
      });
      const size_t given = args.size() - (expands ? 1 : 0);
      auto takesThem = [&](const std::pair<size_t, size_t>& taken)
      {
        return given <= taken.second && (expands || given >= taken.first);
      };
      if (std::none_of(own->second.counts.begin(), own->second.counts.end(), takesThem) ||
          std::none_of(args.begin(), args.end(), [&](Expr* e) { return mayBringStd(e); }))
        return {};
      std::string space = own->second.space;
      if (own->second.several)
      {
        space.clear();
        if (callee)
          for (const std::string& around : namespaceNamesAround(callee, symbols))
            space += around.empty() ? around : around + "::";
        std::vector<BroughtFunction> brought;
        argumentFoundFunction(name, i, &brought);
        auto isAnothers = [&](const BroughtFunction& b)
        {
          return b.space != (space.empty() ? "::" : space);
        };
        if (!callee || std::any_of(args.begin(), args.end(), [&](Expr* e) { return !argumentKnownFor(name, e); }) ||
            std::any_of(brought.begin(), brought.end(), isAnothers))
        {
          counts.add("bare calls of a function named as one of the library's, which an argument of std's finds too, left as "
                     "written: an argument may bring another namespace's");
          return {};
        }
      }
      return space.empty() ? "::" : writtenAt(space, toks[i].offset);
    }
    // The namespaces whose own declarations of `name` a using-directive naming the namespace of the ScopeNames key finds, as
    // namespaceFinds looks for one (with unit, those of this file's translation unit). One that an inline namespace declares is
    // the one's around it, which finds it (until 2026-12-28 none's). typeAlone: those that declare a namespace or a type of the
    // name, which alone C++ looks for before `::` and after a class-key ([basic.lookup.qual] 1, [basic.lookup.elab]).
    void namespacesFound(const std::string& key, const std::string& name, std::set<std::string>& out, bool unit, bool typeAlone = false) const
    {
      std::vector<std::string> pending{key};
      std::set<std::string> seen{key};
      auto declares = [&](const std::string& scope)
      {
        auto it = scopeNames->find(scope);
        return it != scopeNames->end() && it->second.count(name) && (!typeAlone || typeNamedIn(scope, name)) && (!unit || unitDeclares(scope, name));
      };
      while (!pending.empty())
      {
        std::string scope = std::move(pending.back());
        pending.pop_back();
        const std::vector<std::string> within = inlineNamespacesOf(scope);
        if (declares(scope) || std::any_of(within.begin(), within.end(), declares))
          out.insert(scope);
        for (const std::string& space : usingDeclarationSpaces(scope, name, typeAlone, unit))
          out.insert(space == "(global)" ? std::string("::") : space);
        if (namespaceDirectives)
          if (auto nominated = namespaceDirectives->find(scope); nominated != namespaceDirectives->end())
            for (const std::string& next : nominated->second)
              if ((!unit || unitReadsDirective(scope, next)) && seen.insert(next).second)
                pending.push_back(next);
      }
    }
    // The block a using-declaration of name for the code at offset stands in: the innermost around it that declares nothing
    // of that name itself, which the two would be one name of twice. Null outside a function's body.
    const BodyBlock* blockForUsing(const std::string& name, uint32_t offset) const
    {
      auto declares = [&](const BlockStmt* block)
      {
        auto named = [&](uint32_t symbol) { return symbol != UINT32_MAX && symbols.name(symbol) == name; };
        auto namedAs = [&](const QualifiedName& q) { return !q.empty() && q.last().special == 0 && named(q.last().symbol); };
        for (const Stmt* s : block->stmts)
          if (s && s->kind == NodeKind::DeclStmt)
            for (const Decl* d : static_cast<const DeclStmt*>(s)->decls)
              switch (d->kind)
              {
                case NodeKind::VariableDecl:
                  if (namedAs(static_cast<const VariableDecl*>(d)->name))
                    return true;
                  for (const Expr* binding : static_cast<const VariableDecl*>(d)->structuredBindings)
                    if (binding && binding->kind == NodeKind::NameExpr && namedAs(static_cast<const NameExpr*>(binding)->name))
                      return true;
                  break;
                case NodeKind::FunctionDecl:
                  if (namedAs(static_cast<const FunctionDecl*>(d)->name))
                    return true;
                  break;
                case NodeKind::ClassDecl:
                  if (namedAs(static_cast<const ClassDecl*>(d)->name))
                    return true;
                  break;
                case NodeKind::EnumDecl:
                  if (namedAs(static_cast<const EnumDecl*>(d)->name))
                    return true;
                  break;
                case NodeKind::UsingAliasDecl:
                  if (named(static_cast<const UsingAliasDecl*>(d)->name))
                    return true;
                  break;
                default: break;
              }
        return false;
      };
      const BodyBlock* innermost = nullptr;
      for (const BodyBlock& b : bodyBlocks)
        if (b.begin < offset && offset < b.end && (!innermost || b.begin > innermost->begin) && !declares(b.block))
          innermost = &b;
      return innermost;
    }
    // The using-declarations that bare calls need in their blocks to call what C++ does (hiddenFunctionFinding), those of
    // the library's functions beside one that an argument may find (leftToArguments), and those of the functions that a
    // removed using-directive finds beside others (writeDirectiveFunctions).
    struct HiddenFunctionUsing
    {
      BodyBlock block;
      std::string name, scope;
      enum class Of { Hidden, Library, Directive } of = Of::Hidden;
    };
    std::vector<HiddenFunctionUsing> hiddenFunctionUsings;
    // Writes them, each at its block's start, on a line of its own where the block's first statement has one. A block
    // inside another that has the same one needs none: nothing between them hides it from the call.
    void writeHiddenFunctionUsings()
    {
      std::stable_sort(hiddenFunctionUsings.begin(), hiddenFunctionUsings.end(),
                       [](const HiddenFunctionUsing& a, const HiddenFunctionUsing& b) { return a.block.begin < b.block.begin; });
      std::vector<const HiddenFunctionUsing*> written;
      for (const HiddenFunctionUsing& u : hiddenFunctionUsings)
      {
        if (std::any_of(written.begin(), written.end(), [&](const HiddenFunctionUsing* w)
              { return w->name == u.name && w->scope == u.scope && w->block.begin <= u.block.begin && u.block.end <= w->block.end; }))
          continue;
        written.push_back(&u);
        const std::string declaration = "using " + u.scope + u.name + ";";
        const uint32_t brace = u.block.block->token, after = endOffset(brace), first = brace + 1;
        size_t lineEnd = text.find('\n', after);
        if (lineEnd < toks[first].offset)
        {
          size_t line = text.rfind('\n', toks[first].offset) + 1;
          const std::string indent(text.substr(line, text.find_first_not_of(" \t", line) - line));
          // (after a comment that ends the brace's line)
          std::string_view rest = text.substr(after, lineEnd - after);
          bool commentGoesOn = rest.rfind("/*") != std::string_view::npos && rest.find("*/", rest.rfind("/*")) == std::string_view::npos;
          insert(commentGoesOn ? after : uint32_t(lineEnd), "\n" + indent + declaration);
        }
        else
          insert(after, " " + declaration + (toks[first].offset == after ? " " : ""));
        counts.add(u.of == HiddenFunctionUsing::Of::Library     ? "using-declarations written in blocks, of the library's functions beside one that an argument may find"
                   : u.of == HiddenFunctionUsing::Of::Directive ? "using-declarations written in blocks, of functions that a removed using-directive finds beside others"
                                                                : "using-declarations written in blocks, of functions hidden by a declaration that only another file has");
      }
    }
    // The namespace (its ScopeNames key) that a name which the using-directive via finds is written with: the directive's, or, where that
    // one finds it through a directive of its own that goes too, in this file, the one that declares it.
    std::string namespaceWritten(const DirectiveRange& via, const std::string& name) const
    {
      if (!removedDirectivesIn.count(via.key))
        return via.key;
      std::set<std::string> found;
      namespacesFound(via.key, name, found, true);
      return found.size() == 1 ? *found.begin() : via.key;
    }
    // Whether a namespace, as it is written before a name (`::`, `lib::`), has functions of the name, one of its inline namespaces' or a
    // macro's too.
    bool hasFunctionsIn(const std::string& written, const std::string& name) const
    {
      const std::string space = written == "::" ? std::string() : written;
      auto has = [&](const std::string& s) { return namespaceFunctionDecls->count(s + name) || (macroNamespaceFunctions && macroNamespaceFunctions->count(s + name)); };
      const std::vector<std::string> within = inlineNamespacesOf(space);
      return has(space) || std::any_of(within.begin(), within.end(), has);
    }
    // The functions of the name that this file's translation unit declares before offset in a namespace, as it is written before a name, or in
    // one of its inline ones.
    std::vector<const FunctionDecl*> functionsFoundIn(const std::string& written, const std::string& name, uint32_t offset) const
    {
      std::vector<const FunctionDecl*> out;
      auto add = [&](const std::string& space)
      {
        if (auto functions = namespaceFunctionDecls->find(space + name); functions != namespaceFunctionDecls->end())
          for (const FunctionDecl* f : functions->second)
            if (unitHas(f) && (f->file != in.parsed || f->token >= toks.size() || toks[f->token].offset < offset))
              out.push_back(f);
      };
      const std::string space = written == "::" ? std::string() : written;
      add(space);
      for (const std::string& within : inlineNamespacesOf(space))
        add(within);
      return out;
    }
    // Whether one of the namespaces, each as it is written before a name (`::`, `lib::`), finds the names of space too: it, or one
    // that space is an inline namespace of.
    bool foundInOneOf(const std::set<std::string>& namespaces, const std::string& space) const
    {
      return std::any_of(namespaces.begin(), namespaces.end(), [&](const std::string& s)
      {
        const std::string around = s == "::" ? std::string() : s;
        return s == space || (space.size() > around.size() && space != "::" && space.compare(0, around.size(), around) == 0 && inlineBetween(around, space));
      });
    }
    // A name of functions that a removed using-directive finds and that stays as it is written (staysBare): where, the namespace
    // at whose level C++ finds it (its ScopeNames key), the namespaces whose functions it takes there, each as it is written before
    // the name, whether kpp has no other of the name for it, which only another file declares or this one further down, and
    // whether it is called.
    struct BareFunctionName
    {
      uint32_t offset;
      std::string name, at;
      std::set<std::string> found;
      bool alone, called;
    };
    std::vector<BareFunctionName> bareFunctionNames;
    bool directiveFunctionsWritten = false; // (writeDirectiveFunctions)
    std::unordered_set<uint32_t> directiveNamesQualified; // the offsets of the names that the token pass writes with their directive's namespace
    // Whether a name that C++ finds through the removed using-directive via, and none closer, stays as it is written at offset. Written
    // with the directive's namespace it finds the functions of that one alone, and has none that an argument brings
    // ([basic.lookup.argdep] 1). C++ takes the functions of the name of all the namespaces that it finds at the directive's
    // level as one overload set ([namespace.udir] 6): that level's own (`int pick(int);` beside lib::pick(double)), another
    // directive's, one's that the directive's namespace names by a directive of its own; and beside them those that a call's
    // arguments bring. i: the name's token, UINT32_MAX in a macro's text; called: whether it is a bare call's. Until 2026-12-28
    // every one was qualified, and called another function than in C++, silently, where that one takes the arguments too.
    bool staysBare(const std::string& name, uint32_t offset, uint32_t i, bool called, const DirectiveRange& via)
    {
      if (in.c || !namespaceNameFiles || !namespaceFunctionDecls || !scopeNames || !inlineNamespaces || !includedInputs || inputIndex >= includedInputs->size())
        return false;
      bool library = false;
      std::set<std::string> found = namespacesFoundAt(via.at, name, offset, library);
      for (auto it = found.begin(); it != found.end();) // (an inline namespace's beside those of the one around it, which finds them)
      {
        std::set<std::string> others = found;
        others.erase(*it);
        it = foundInOneOf(others, *it) ? found.erase(it) : std::next(it);
      }
      if (library || found.empty() || !std::all_of(found.begin(), found.end(), [&](const std::string& space) { return hasFunctionsIn(space, name); }))
        return false;
      if (found.size() == 1 && !(called && anotherByArgument(name, i, found)))
        return false;
      if (directiveFunctionsWritten) // (a macro's text, noted before: noteDirectiveFunctionsOfMacros)
      {
        if (std::none_of(bareFunctionNames.begin(), bareFunctionNames.end(), [&](const BareFunctionName& use) { return use.offset == offset && use.name == name; }))
          error(offset, "C++ takes this " + name + " for the functions of " + listedNamespaces(found) + ", or one that an argument finds: the conversion has no place for a "
                        "using-declaration of them here");
        return true;
      }
      // (nor one of the level's own that this file declares further down)
      const bool alone = !hiddenNameFinding(name, offset) && (found.count(via.at.empty() ? std::string("::") : via.at) || !functionsDeclaredLater(via.at, name, offset));
      bareFunctionNames.push_back({offset, name, via.at, std::move(found), alone, called});
      counts.add("names of functions that a removed using-directive finds beside others, or a call's argument may, left as written");
      return true;
    }
    // Whether an argument of a call of name, a bare one's whose callee is token i or one in a macro's text (UINT32_MAX), may bring a
    // function of the name ([basic.lookup.argdep]) that none of the namespaces found has: one that takes it, where the conversion
    // knows its type (argumentFoundFunction), else any that this file's translation unit declares for a class or an
    // enumeration, or with library the library does.
    bool anotherByArgument(const std::string& name, uint32_t i, const std::set<std::string>& found, bool library = true)
    {
      auto call = bareCallAt.find(i);
      bool known = call != bareCallAt.end();
      if (known)
      {
        std::vector<BroughtFunction> brought;
        argumentFoundFunction(name, i, &brought);
        if (std::any_of(brought.begin(), brought.end(), [&](const BroughtFunction& b) { return b.takes && unitHas(b.function) && (b.space.empty() || !foundInOneOf(found, b.space)); }))
          return true;
        for (Expr* argument : call->second->args)
          known = known && argumentKnownFor(name, argument);
      }
      if (known || !argumentFunctionNames)
        return false;
      auto spaces = argumentFunctionNames->find(name);
      return (library && stdNames.count(name)) || (spaces != argumentFunctionNames->end() && std::any_of(spaces->second.begin(), spaces->second.end(), [&](const std::string& space)
             { return space.empty() || (!foundInOneOf(found, space) && (space == "::" ? unitDeclaresGlobalFunction(name) : unitDeclares(space, name))); }));
    }
    // Notes the names of functions that stay as they are written in the texts of the macros used with arguments, which stand in the file
    // only once their arguments' rewrites are known, after its using-declarations (writeDirectiveFunctions).
    void noteDirectiveFunctionsOfMacros()
    {
      if (localMacroUses.empty() || in.c)
        return;
      const auto savedCounts = counts;
      const size_t savedErrors = errors.size(), savedTodos = todos.size();
      const auto savedTold = unknownTextsTold; // (what an error here says is told where the text is written)
      for (const LocalMacroUse& use : localMacroUses)
      {
        std::vector<std::string> args;
        for (auto [begin, end] : use.args)
          args.push_back(std::string(text.substr(begin, end - begin)));
        qualifyDirectiveNames(untagged(rescanMacros(expandMacroOnce(*use.macro, args, &args, use.begin), use.begin, use.macro->name), true), use.begin);
      }
      counts = savedCounts;
      errors.resize(savedErrors);
      todos.resize(savedTodos);
      unknownTextsTold = savedTold;
    }
    // Has kpp find the functions of bareFunctionNames as C++ does: where a removed directive was, a private using-declaration names
    // those that it finds (`private using lib::pick;`), which are the file's candidates beside the namespace's own, and another
    // those that only a directive which stays does. The namespace's own are named too (`private using ::pick;`) where one is the
    // program's, not the file's own: kpp takes it beside the private ones only where none of those is as good (design.md 15), and
    // not where a function's address is asked for; and where the directive is in a namespace inside the one whose level its names
    // are found at, whose private ones hide those. The whole file sees such a declaration: a use that takes others than those, and
    // one that kpp has one more function for, has using-declarations of its own in its block. So has each where one reaches a use
    // that no directive has a part in (one before the directive). One in no block, an initializer outside a function, is an error
    // then.
    void writeDirectiveFunctions()
    {
      directiveFunctionsWritten = true;
      auto placeOf = [&](const BareFunctionName& use) // (the namespace of the directive, of those that find it, whose is the innermost)
      {
        std::string place = use.at;
        for (const DirectiveRange& r : directiveRanges)
          if (r.removed && r.begin <= use.offset && use.offset < r.end && r.at == use.at && namespaceFinds(r.key, use.name, false, true))
            if (std::string around = namespaceAround(r.directive); around.size() > place.size())
              place = around;
        return place;
      };
      std::map<std::pair<std::string, std::string>, std::vector<const BareFunctionName*>> groups; // (by the name and the place)
      std::map<std::string, std::vector<uint32_t>> tokens;                                       // (each such name's, in the file)
      for (const BareFunctionName& use : bareFunctionNames)
      {
        groups[{use.name, placeOf(use)}].push_back(&use);
        tokens[use.name];
      }
      if (!tokens.empty())
        for (uint32_t i = 0; i < toks.size(); ++i)
          if (toks[i].getKind() == TokenKind::Identifier)
            if (auto t = tokens.find(std::string(spelling(i))); t != tokens.end())
              t->second.push_back(i);
      std::map<uint32_t, std::vector<std::string>> written; // (by where the directive is)
      for (const auto& [key, uses] : groups)
      {
        const auto& [name, place] = key;
        // Whether token i is another use, which kpp finds the using-declarations for too: a bare one, or one with the place's own namespace
        // before it (`::pick(1)`), which in C++ finds the functions of that one alone where it has some ([namespace.qual] 2), a library's
        // that is global in kpp (`std::hypot(x, y)`) among them.
        auto reached = [&](uint32_t i)
        {
          const uint32_t offset = toks[i].offset;
          if (i > 0 && toks[i - 1].is(P::ColonColon) && !declaredNameAt(i))
          {
            const std::optional<std::string> before = namespaceWrittenBefore(i - 1);
            if (!before)
              return false;
            if (*before == "std" || *before == "::std")
              return place.empty() && librarysNameOf(name, cRemoveAt(i)).compare(0, 2, "::") == 0;
            return (before->empty() ? place.empty() : !place.empty() && namespaceNamedAt(*before, offset) == place) &&
                   (hasFunctionsIn(place.empty() ? "::" : place, name) || (place.empty() && cStandardLibraryName(name)));
          }
          if (directiveNamesQualified.count(offset) || foundInWrittenScope(i) || memberAccessAt(i) || declaredNameAt(i) || enumeratorTokens.count(i) ||
              std::any_of(uses.begin(), uses.end(), [&](const BareFunctionName* use) { return use->offset == offset; }))
            return false;
          const std::vector<std::string> around = namespacesAround(offset);
          return (place.empty() || std::find(around.begin(), around.end(), place) != around.end()) && !declaredCloser(name, offset, place, false, false, true);
        };
        auto fits = [](const BareFunctionName* use, const std::set<std::string>& found) { return use->alone && use->found == found; }; // (their declarations)
        // (those of the uses in no block, or else of the most)
        const BareFunctionName* named = nullptr;
        const std::vector<uint32_t>& others = tokens[name];
        if (std::none_of(others.begin(), others.end(), reached))
        {
          std::pair<bool, size_t> best;
          for (const BareFunctionName* use : uses)
            if (fits(use, use->found))
              if (std::pair<bool, size_t> alike{!blockForUsing(name, use->offset), std::count_if(uses.begin(), uses.end(), [&](const BareFunctionName* u) { return fits(u, use->found); })};
                  !named || alike > best)
              {
                named = use;
                best = alike;
              }
        }
        if (named)
        {
          std::set<std::string> left = named->found;
          const bool own = place == named->at && left.erase(place.empty() ? std::string("::") : place) != 0;
          uint32_t last = UINT32_MAX;
          auto write = [&](uint32_t directive, const std::string& space) { written[directive].push_back(writtenAt(space, directive) + name); };
          for (const DirectiveRange& r : directiveRanges)
            if (r.removed && r.begin <= named->offset && named->offset < r.end && r.at == named->at && namespaceAround(r.directive) == place)
            {
              last = r.directive;
              std::set<std::string> spaces;
              namespacesFound(r.key, name, spaces, true);
              for (const std::string& space : spaces)
                if (left.erase(space))
                  write(r.directive, space);
            }
          for (const std::string& space : left)
            write(last, space);
          if (own)
            ownFunctionsNamed.push_back({last, name, place});
        }
        for (const BareFunctionName* use : uses)
          if (named && fits(use, named->found))
            continue;
          else if (const BodyBlock* block = blockForUsing(name, use->offset))
            for (const std::string& space : use->found)
              hiddenFunctionUsings.push_back({*block, name, writtenAt(space, use->offset), HiddenFunctionUsing::Of::Directive});
          else
            error(use->offset, "C++ takes this " + name + " for the functions of " + listedNamespaces(use->found) +
                                 ": kpp needs using-declarations of them in the block around it, and it is in none");
      }
      for (const auto& [directive, names] : written)
        for (const std::string& name : names)
          nameWhereDirectiveGoes(directive, name);
    }
    // The names of functions whose private using-declarations stand beside the ones of their own namespace, and where.
    struct OwnFunctionsNamed
    {
      uint32_t directive;
      std::string name, space;
    };
    std::vector<OwnFunctionsNamed> ownFunctionsNamed;
    // Writes the using-declarations of the namespace's own functions beside those of a removed directive's (writeDirectiveFunctions),
    // once it is known which of them the conversion writes private: these are among the file's as they are.
    void nameDirectivesOwnFunctions()
    {
      for (const OwnFunctionsNamed& own : ownFunctionsNamed)
      {
        auto functions = namespaceFunctionDecls->find(own.space + own.name);
        if ((macroNamespaceFunctions && macroNamespaceFunctions->count(own.space + own.name)) ||
            (functions != namespaceFunctionDecls->end() &&
             std::any_of(functions->second.begin(), functions->second.end(), [&](const FunctionDecl* f) { return unitHas(f) && !writtenPrivate(f); })))
          nameWhereDirectiveGoes(own.directive, writtenAt(own.space.empty() ? std::string("::") : own.space, own.directive) + own.name);
      }
    }
    // Whether a function is one of those that writePrivate has written, by its definition.
    bool writtenPrivate(const FunctionDecl* f)
    {
      Decl* definition = f->body ? const_cast<FunctionDecl*>(f) : global.definitionOf(const_cast<FunctionDecl*>(f));
      return definition && definition->file == in.parsed && cPrivateAt.count(privateStart(definition)) && !sharedAt.count(privateStart(definition));
    }
    // Writes a private using-declaration of the name, as it is written there, where the removed using-directive at offset was.
    void nameWhereDirectiveGoes(uint32_t offset, const std::string& name)
    {
      auto removed = std::find_if(removedDirectives.begin(), removedDirectives.end(), [&](const RemovedDirective& d) { return d.begin == offset; });
      auto edit = std::find_if(edits.begin(), edits.end(), [&](const Edit& e)
      { return removed != removedDirectives.end() && e.offset == removed->editBegin && e.length == removed->editLength; });
      if (edit == edits.end())
      {
        error(offset, "the conversion has no place for `private using " + name + ";` where this using-directive goes");
        return;
      }
      std::string& kept = removed->kept;
      kept += (kept.empty() ? std::string() : "\n" + std::string(offset - (text.rfind('\n', offset) + 1), ' ')) +
              (privateStandsAt(offset) ? "private using " : "using ") + name + ";";
      *edit = {removed->begin, removed->end - removed->begin, kept};
      removed->editBegin = edit->offset;
      removed->editLength = edit->length;
      counts.add("functions of a removed using-directive named by a using-declaration");
    }
    // The source file's using-directives that go: where each stands, what stays there instead of it (operatorsOfDirective,
    // writeDirectiveFunctions), and the edit that writes it.
    struct RemovedDirective
    {
      uint32_t begin, end;
      std::string kept;
      uint32_t editBegin, editLength;
    };
    std::vector<RemovedDirective> removedDirectives;
    // Namespaces, each as it is written before a name, as an error's text lists them: `the global namespace and lib`.
    static std::string listedNamespaces(const std::set<std::string>& namespaces)
    {
      std::string out;
      for (auto it = namespaces.begin(); it != namespaces.end(); ++it)
        out += (it == namespaces.begin() ? "" : std::next(it) == namespaces.end() ? " and " : ", ") +
               (*it == "::" ? std::string("the global namespace") : it->substr(0, it->size() - 2));
      return out;
    }
    // The bare calls whose function in C++ the conversion does not know (HiddenFunction::Found::Unknown), by their offsets:
    // counted where nothing else of the token pass writes them otherwise (a `sqrt(x)` written `std::sqrt(x)`).
    std::vector<uint32_t> undecidedCalls;
    void countUndecidedCalls()
    {
      if (undecidedCalls.empty())
        return;
      std::unordered_set<uint32_t> edited;
      for (const Edit& e : edits)
        edited.insert(e.offset);
      for (uint32_t offset : undecidedCalls)
        if (!edited.count(offset))
          counts.add("bare calls beside a declaration of the name that only another file has in a namespace around them, left as written: "
                     "what C++ finds there the conversion does not know");
    }
    // Whether every namespace of key below scope (ScopeNames keys) is an inline one.
    bool inlineBetween(const std::string& scope, const std::string& key) const { return onlyInlineBetween(scope, key, *inlineNamespaces); }
    // The program's inline namespaces, as ScopeNames keys (convertToKpp).
    const std::set<std::string>* inlineNamespaces = nullptr;
    // The names the converted files declare variable templates by (parenthesizeVariableTemplatesBeforeOperators).
    const std::set<std::string>* variableTemplateNames = nullptr;
    // The converted files' classes and aliases by their own name (convertToKpp), for the fixture of a
    // fixture test.
    const std::map<std::string, std::vector<Decl*>>* classesByName = nullptr;
    // The tests the conversion leaves out (overrides/left-out-tests.txt: `Suite/Test` -> why), those
    // found and the suites converted: the block of one goes, a comment in its place says why, and its
    // suite runs its other tests (a stub would stop the suite where the test reaches it). The SUITE
    // blocks seen so far tell a test's suite: the suite's name and its block's `{` and `}` tokens.
    const std::map<std::string, std::string>* leftOutTests = nullptr;
    std::set<std::string>* leftOutTestsFound = nullptr;
    // The `implicit` marks this file goes without (overrides/implicit-dropped.txt, its entries for this
    // file): a converting constructor or conversion operator no build of the game asks about, by
    // implicitKey, and those found.
    const std::set<std::string>* implicitDropped = nullptr;
    std::set<std::string>* implicitDroppedFound = nullptr;
    // A converting constructor's or conversion operator's key in implicit-dropped.txt: `Class::Class(a, b)`,
    // `Class::operator()`, its class's own name and its parameters' names (`_` for one unnamed),
    // which the converted declaration keeps (programs/factorio/implicit-dropped.py reads them there).
    std::string implicitKey(FunctionDecl* f, const FunctionDecl* named)
    {
      Decl* owner = global.owningClass(f);
      if (!owner || owner->kind != NodeKind::ClassDecl || static_cast<ClassDecl*>(owner)->name.empty() ||
          static_cast<ClassDecl*>(owner)->name.last().symbol == UINT32_MAX)
        return std::string();
      std::string cls(symbols.name(static_cast<ClassDecl*>(owner)->name.last().symbol));
      std::string key = cls + "::" + ((f->flags & DF_Conversion) ? std::string("operator") : cls) + "(";
      for (size_t i = 0; i < named->params.size(); ++i)
      {
        const Decl* p = named->params[i];
        uint32_t name = p->kind == NodeKind::ParamDecl ? static_cast<const ParamDecl*>(p)->name : UINT32_MAX;
        key += (i ? ", " : "") + (name == UINT32_MAX ? std::string("_") : std::string(symbols.name(name)));
      }
      return key + ")";
    }
    bool implicitDroppedKey(const std::string& key)
    {
      if (!implicitDropped || key.empty() || !implicitDropped->count(key))
        return false;
      implicitDroppedFound->insert(key);
      counts.add("implicit left out: no build asks about it (implicit-dropped.txt)");
      return true;
    }
    // (A class the converter writes itself: a BITFIELD's.)
    std::string implicitWord(const std::string& key) { return implicitDroppedKey(key) ? std::string() : std::string("implicit "); }
    // (By the parameter names the converted declaration has: its own, or, where the body moves into the
    // class, the definition's. An out-of-line definition that stays one has a mark of its own.)
    bool implicitDroppedFor(FunctionDecl* f)
    {
      if (!implicitDropped)
        return false;
      if (inlineBodies && inlineBodies->declarations.count(f))
      {
        Decl* def = global.definitionOf(f);
        if (def && def != f && def->kind == NodeKind::FunctionDecl)
          return implicitDroppedKey(implicitKey(f, static_cast<FunctionDecl*>(def)));
      }
      return implicitDroppedKey(implicitKey(f, f));
    }
    std::set<std::string>* suitesConverted = nullptr;
    std::vector<SuiteBlock> suiteBlocks;
    std::vector<FixtureBody> fixtureBodies;
    // The C libraries this file's library keeps calling, by include path prefix, imported where it
    // includes them (Lua's override_printf.h includes trio.h, CommonUtil's StringUtil.cpp too; the
    // includes of trio.h elsewhere, which call none of it, go).
    const std::set<std::string>* keptCLibraries = nullptr;
    // The object-like macros of this file and the headers it reaches that are written out at their
    // uses: those whose body is string literals (UTF8_BULLET; constants in the conversion) where
    // C++ concatenates them with a literal (`"\n" UTF8_BULLET " "`, since only literals concatenate),
    // and those whose body is a qualified name everywhere (`#define vkCreateInstance
    // VulkanImpl::CreateInstanceWrapper`: Vulkan through the function pointers the game loads).
    std::map<std::string, std::string> objectMacros;
    // C: the system headers' object-like macros this file reaches, and a header the ones of the files that include it
    // (SourceConfiguration's systemObjectsOf), and the build's (the platform's predefined, the library's defines.txt),
    // which C expands in an argument before a macro it goes to stringizes or pastes it (preExpandedSpelling); and the
    // names those files have otherwise, which a header's one text cannot expand (an error where one is stringized or
    // pasted so).
    std::map<std::string, std::string> systemObjectMacros;
    std::set<std::string> systemObjectMacrosOtherwise;
    // The object-like macros of this file and the headers it reaches whose body is a value (`#define UE_INV_SQRT_2
    // (0.7071f)`, a constant in the conversion): a declaration given one in parentheses is an object.
    std::set<std::string> valueMacros;
    // The functions this source file defines at the global namespace's scope beside a private one of the same name, which
    // no other file names (convertToKpp's privateOverloads): written private too, overloading it as in C++.
    std::set<std::string> privateOverloads;
    // The prefix convertDecls gives the declarations of the unnamed namespace whose braces it took (cUnwrapAnonymousNamespace)
    // in a named namespace's block, "a::::": those are private, as the global namespace's unnamed namespace's ("::") are.
    std::string unwrappedPrefix;
    // The classes and enumerations a source file defines at a namespace's scope that another source file defines too, of
    // their name in their namespace, and no header declares (convertToKpp's ownTypes): each written private, its file's own.
    const std::set<const Decl*>* ownTypes = nullptr;
    // The constants (`const int DECIMALS = 7;`) a source file declares at a namespace's scope, which C++ keeps to its
    // translation unit, whose name a file it does not include spells too (convertToKpp's ownConstants): private.
    const std::set<const Decl*>* ownConstants = nullptr;
    // The functions a source file defines at a namespace's scope that no other file declares, whose name one spells all the
    // same (convertToKpp's, collectOwnFunctions): private.
    const std::set<const Decl*>* ownFunctions = nullptr;
    // The functions that C++ keeps to a source file and that a header's template finds by an argument (convertToKpp's,
    // collectFoundByArgument): global, not private.
    const std::set<const Decl*>* foundByArgument = nullptr;
    // The names that a namespace declares and one around it does too (convertToKpp's, collectNamesDeclaredAround), and which of the
    // files that declare one in a namespace write it private (collectPrivateNames).
    const std::unordered_set<std::string>* namesDeclaredAround = nullptr;
    const PrivateNames* privateNames = nullptr;
    // This source file's own names (its statics at the global namespace's scope, its anonymous namespaces' names) that a
    // header only it includes names and no other file spells (convertToKpp's headerSharedNames): global, not private,
    // so that the header, a file of its own in kpp, sees them as C++ compiles its text in this file.
    std::set<std::string> headerSharedNames;
    // The casts `(T)(x)` whose postfix chain parenthesizeCastOperand wrote in parentheses (once, at its outermost node).
    std::set<Expr*> castOperandsParenthesized;
    // The comparisons that are the left operand of another one of their kind, which the outermost of the chain writes in
    // parentheses (parenthesizeComparedComparisons).
    std::set<const BinaryExpr*> comparisonsInChains;
    // Where this file's own #define of a name holds: from the #define to its #undef (a header's,
    // seen through an include, holds everywhere).
    std::map<std::string, std::pair<uint32_t, uint32_t>> ownMacroRanges;
    // Each of this file's own #defines of a name, in order: where it holds (to its #undef, or to the next #define of the
    // name) and its body (empty for a function-like one). A name defined more than once (OpenTTD's engines.h: `#define S
    // LandscapeType::Tropic`, `#undef S`, later `#define S EngineClass::Steam`) is written at a use with the body of the
    // definition that holds there (objectMacroAt), where ownMacroRanges knows only the last.
    struct OwnMacroDefinition
    {
      uint32_t from = 0, to = UINT32_MAX;
      std::string body;
      bool functionLike = false;
      bool writtenOut = false; // its #define line is "written out at its uses" (macroToKppText), no constant
    };
    std::map<std::string, std::vector<OwnMacroDefinition>> ownMacroDefinitions;
    // C++: the object-like macros that the lines of this file which the configuration keeps define with more than one
    // text, one of them outside a function's body (convertPreprocessor), each #define of them written out at its uses
    // (macroToKppText): a constant of each would be another declaration of the name (Cycles' bvh.h, `#define
    // BVH_FUNCTION_NAME bvh_intersect` and 11 others), or one that the code after a function which redefines the macro
    // does not see.
    std::set<std::string> objectMacrosOfSeveralTexts;
    // C++: a source file's object-like macros whose text is a name and that the file declares something by, itself or
    // through another macro (convertPreprocessor), written out at their uses (macroToKppText).
    std::set<std::string> declaringMacros;
    // C++: the macro constants written where their #define lines stand outside functions, by where the scope around each
    // begins (UINT32_MAX: the file's own) and its name: the same one again is not written (macroToKppText).
    std::map<std::pair<uint32_t, std::string>, std::string> macroConstantsWritten;
    // varyingNames and objectMacrosOfSeveralTexts, which varyingNames points to where the file has such macros: a macro
    // whose text names one of them is no constant either, its value at each use the one that holds there.
    std::set<std::string> varyingNamesAndSeveralTexts;
    // Set by macroToKppText where the #define line it converts is written out at its uses (OwnMacroDefinition::writtenOut).
    bool definitionWrittenOut = false;
    // Which lines the configuration keeps (null: the file's own lines decide, without its includes).
    const Preprocessed* preprocessed = nullptr;
    // `#pragma pack`, from each #pragma pack to the next (notePack): a class defined under pack(1) is [[packed]]
    // (Tile, ImmutableStringTemplate, PropertyTree), one under another pack [[packed(N)]] (packClass).
    std::vector<std::tuple<uint32_t, uint32_t, int>> packRanges; // the parts of the file with a pack, and its value
    std::vector<std::pair<std::string, int>> packStack;            // push's: its label and the pack it saved
    int pack = 0;                                                  // since packSince; 0: the default
    uint32_t packSince = 0;
    std::set<std::string> replacedFunctions;  // qualified names whose definitions were found and removed
    std::set<std::string> replacedVariables;  // the same, of variables
    std::vector<Edit> edits;
    std::vector<ArgumentMacroUse> argumentMacroUses;
    std::vector<LocalMacroUse> localMacroUses;
    // The `fallthrough;` walkSwitchBody inserted before a label (its offset) after the statement at an offset: a
    // macro's use there ends its case when its expansion ends with the case's break (see withdrawFallthrough).
    std::map<uint32_t, uint32_t> fallthroughAfterUse;
    // The offsets of the statements that end a group of a switch's body, its statements (walkSwitchBody): a macro's
    // use there whose expansion ends with a `break;` at its top level ends its case with it (Blender's
    // node_shader_vector_transform.cc: `case WORLD: SWITCH_SPACE_TYPE("world");`, whose expansion ends `} break;`).
    std::set<uint32_t> caseEndingStatements;
    // The declarations in a case's statements that a later case names (declareBeforeLabels), [begin, end), of a switch whose
    // body begins at `body` and has its first label at `label`: a nested switch's before those around it.
    struct SwitchDeclaration
    {
      uint32_t body = 0, label = 0, begin = 0, end = 0;
    };
    std::vector<SwitchDeclaration> switchDeclarations;
    // The switches whose bodies have a label nested in another statement (noteNestedCaseLabels), their text's
    // [begin, end), innermost first; and per function (its range's begin, UINT32_MAX outside one) how many switches
    // rewriteNestedCaseLabels gave labels of the function, for their names.
    std::vector<std::pair<uint32_t, uint32_t>> nestedLabelSwitches;
    std::map<uint32_t, int> nestedLabelSwitchCount;
    // The default template arguments carried from a declaration in this file to its definition (carryTemplateDefault):
    // where each goes, and the declaration's text of it, [begin, end), whose conversion run() writes there.
    struct SameFileTemplateDefault
    {
      uint32_t at = 0, begin = 0, end = 0;
    };
    std::vector<SameFileTemplateDefault> sameFileTemplateDefaults;
    std::vector<ClassDecl*> classStack; // the classes whose members convertDecls is in, outermost first
    // The identifiers of allocator arguments dropped from std container types (convertTokens), by
    // offset: a template parameter used only there goes from its header too (dropAllocatorParameters).
    std::map<uint32_t, std::string> droppedAllocators;
    Counts counts;
    // This file's #if groups (convertMarks): the next one's number, and those open, each with whether
    // its #if line is written out.
    uint32_t nextIfGroup = 0;
    std::vector<std::pair<uint32_t, bool>> openIfGroups;
    // The C headers this file imports, in its include order: written once per library, in its
    // c-imports.kpp (writeLibraryImports), not in the file.
    std::vector<std::string> cImports;
    bool callsToStringAsStd = false; // (stdToString)
    std::vector<std::string> todos; // "line: text"
    std::vector<std::string> errors; // "line: text": what the conversion has no kpp for, each an error of the conversion
    bool catchTests = false; // the file includes Catch2's header: its macros are seeded (seedHeaderMacros)
    bool googleTests = false; // it includes GoogleTest's, itself or through headers of the conversion: the same
    std::string_view text;
    const std::vector<Token>& toks;
  };
