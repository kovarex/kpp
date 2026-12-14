// Variants.inl: std::variant as typed unions.
// Part of convert.cpp, included where it stood in its anonymous namespace (a file of its own since 2026-11-05, moved without a change).

  // A std::variant the program declares. An alias (`using AIState = std::variant<A, B>;`) names
  // its union; a member declared as a std::variant gets a union named after it (`data` ->
  // DataVariant), declared just before it.
  struct VariantAlternative
  {
    std::string spelling; // the C++ type as written, without spaces and a leading `::`
    std::string name;     // the alternative's name in the union
  };
  struct VariantInfo
  {
    Decl* decl = nullptr;  // the UsingAliasDecl, or the member's VariableDecl; none for an anonymous variant's union
    std::string unionName; // AIState, DataVariant
    std::string qualified; // ::SegmentedUnitAI::AIState
    std::vector<VariantAlternative> alternatives;
    std::set<std::string> localTypes; // a block's union: the classes declared in its blocks, which it names as written
    // A member's whose alternatives an anonymous variant has too: that union is its type, and it declares none
    // (collectAnonymousVariants).
    bool shared = false;
    // An anonymous variant's union: whether a use outside functions' bodies names it, and the files (ConvertInput) whose
    // bodies name it (collectAnonymousVariants). One that only other files' bodies name is the type of nothing that a
    // file's code reads (variantSeenHere).
    bool outsideBodies = false;
    std::set<const void*> bodyFiles;
  };
  // A `std::variant<...>` written as a type of no alias, typedef or member of its own (OpenTTD's `const
  // std::variant<PixelColour, PaletteID> &colour`, a parameter's): collectAnonymousVariants.
  struct AnonymousVariantUse
  {
    uint32_t start, close;                           // its tokens: `std` (or the `::` before it) to its closing `>`
    std::vector<std::pair<uint32_t, uint32_t>> args; // its alternatives' token ranges [first, last)
    size_t info = 0;                                 // its union, in Variants::all
    bool declares = false;                           // the program's first use of its alternatives: its file declares the union
  };
  struct Variants
  {
    std::vector<VariantInfo> all;
    std::map<Decl*, size_t> byDecl;
    std::map<std::string, size_t> byKey;                                // an anonymous variant's alternatives (variantKey) -> its union
    std::map<const void*, std::vector<AnonymousVariantUse>> anonymous; // by input: its ConvertInput
    std::map<std::pair<const void*, uint32_t>, size_t> byToken;       // an anonymous variant's union by its file (ParsedFile) and token
    // The classes and functions that take std::in_place_type_t themselves, as a first parameter (a constructor's, the
    // class's: Blender's BLI_any.hh, `template<typename T, typename... Args> explicit Any(std::in_place_type_t<T> /*tag*/,
    // Args &&...args)`), by their names, and the aliases of the classes (BLI_task.hh's `using ReduceValue = Any<void, 64,
    // alignof(std::max_align_t)>;`): a call of one keeps its tag, which is no variant's alternative there
    // (FileConverter's in_place_type).
    std::set<std::string> inPlaceClasses;
    // The aliases and typedefs of a named type, each with the last name of its type, until the classes above are known
    // (resolveInPlaceAliases).
    std::vector<std::pair<std::string, std::string>> aliasedNames;
  };

  // Whether a written type is `std::in_place_type_t<...>`.
  bool isStdInPlaceTypeTag(Type* t, const SymbolTable& symbols)
  {
    if (!t || t->kind != NodeKind::NamedType)
      return false;
    const QualifiedName& n = static_cast<NamedType*>(t)->name;
    return n.parts.size() == 2 && n.parts[0].symbol != UINT32_MAX && n.parts[1].symbol != UINT32_MAX &&
           symbols.name(n.parts[0].symbol) == "std" && symbols.name(n.parts[1].symbol) == "in_place_type_t" && n.parts[1].hasTemplateArgs;
  }

  // The aliases of the classes that take std::in_place_type_t (Variants::inPlaceClasses), and those of them, once every
  // file's are collected.
  void resolveInPlaceAliases(Variants& out)
  {
    for (bool added = !out.inPlaceClasses.empty(); added;)
    {
      added = false;
      for (const auto& [alias, target] : out.aliasedNames)
        if (out.inPlaceClasses.count(target) && out.inPlaceClasses.insert(alias).second)
          added = true;
    }
  }

  // Whether a written type is `std::variant<...>`.
  bool isStdVariant(Type* t, const SymbolTable& symbols)
  {
    if (!t || t->kind != NodeKind::NamedType)
      return false;
    const QualifiedName& n = static_cast<NamedType*>(t)->name;
    return n.parts.size() == 2 && n.parts[0].symbol != UINT32_MAX && n.parts[1].symbol != UINT32_MAX &&
           symbols.name(n.parts[0].symbol) == "std" && symbols.name(n.parts[1].symbol) == "variant" && n.parts[1].hasTemplateArgs;
  }

  // Whether a declaration is `typedef std::variant<...> Name;`, which names its union as an alias does.
  bool isVariantTypedef(Decl* d, const SymbolTable& symbols)
  {
    if (d->kind != NodeKind::VariableDecl || !(d->flags & DF_Typedef))
      return false;
    auto* v = static_cast<VariableDecl*>(d);
    return v->name.parts.size() == 1 && v->name.last().symbol != UINT32_MAX && isStdVariant(v->type, symbols);
  }

  // The token ranges [first, last) of the arguments of the first `std::variant<...>` in tokens
  // [from, to), and in variantClose the index of its closing `>`.
  std::vector<std::pair<uint32_t, uint32_t>> variantArgumentTokens(const std::vector<Token>& tk, std::string_view text, uint32_t from, uint32_t to,
                                                                   uint32_t& variantStart, uint32_t& variantClose)
  {
    std::vector<std::pair<uint32_t, uint32_t>> args;
    for (uint32_t k = from; k + 3 < to; ++k)
    {
      if (text.substr(tk[k].offset, tk[k].length) != "std" || !tk[k + 1].is(P::ColonColon) ||
          text.substr(tk[k + 2].offset, tk[k + 2].length) != "variant" || !tk[k + 3].is(P::Less))
        continue;
      int depth = 0;
      uint32_t start = k + 4;
      for (uint32_t j = k + 4; j < to; ++j)
      {
        if (tk[j].is(P::Less) || tk[j].is(P::LParen))
          ++depth;
        else if (tk[j].is(P::RParen))
          --depth;
        else if (tk[j].is(P::Greater) || tk[j].is(P::Shr))
        {
          if (depth == 0)
          {
            args.push_back({start, j});
            variantStart = k;
            variantClose = j;
            return args;
          }
          depth -= tk[j].is(P::Shr) ? 2 : 1;
        }
        else if (tk[j].is(P::Comma) && depth == 0)
        {
          args.push_back({start, j});
          start = j + 1;
        }
      }
      return {};
    }
    return {};
  }

  // A type as written, for comparing: no whitespace, no leading `::`.
  std::string normalizedSpelling(std::string_view text)
  {
    std::string s;
    for (char c : text)
      if (!isspace((unsigned char)c))
        s += c;
    if (s.rfind("::", 0) == 0)
      s.erase(0, 2);
    return s;
  }

  // The last component of a spelled type's name, outside template arguments
  // (`SegmentedUnitAI::Patrolling` -> `Patrolling`, `ID<A::B>` -> `ID<A::B>`).
  std::string lastComponent(const std::string& spelling)
  {
    int depth = 0;
    size_t cut = 0;
    for (size_t i = 0; i + 1 < spelling.size(); ++i)
    {
      if (spelling[i] == '<')
        ++depth;
      else if (spelling[i] == '>')
        --depth;
      else if (depth == 0 && spelling[i] == ':' && spelling[i + 1] == ':')
        cut = i + 2;
    }
    return spelling.substr(cut);
  }

  // An alternative's name from its type: the identifiers of the type's last component and its
  // template arguments, the first letter upper case (`IDWithQuality<FluidID>` -> IDWithQualityFluidID,
  // `int` -> Int, `std::string` -> String).
  std::string alternativeName(const std::string& spelling)
  {
    std::string last = lastComponent(spelling), name;
    for (size_t i = 0; i < last.size();)
    {
      if (isalpha((unsigned char)last[i]) || last[i] == '_')
      {
        size_t j = i;
        while (j < last.size() && isIdentChar(last[j]))
          ++j;
        std::string word = last.substr(i, j - i);
        auto mapped = stdNames.find(word);
        if (word != "std" && word != "const")
          name += (i >= 5 && last.compare(i - 5, 5, "std::") == 0 && mapped != stdNames.end()) ? lastComponent(mapped->second) : word;
        i = j;
      }
      else
        ++i;
    }
    if (!name.empty())
      name[0] = (char)toupper((unsigned char)name[0]);
    return name;
  }

  // A variant's alternatives as written by the token ranges of its arguments: their spellings, and names from them (the
  // second of a name `Int2`, an unnamed one `Alternative`).
  std::vector<VariantAlternative> variantAlternatives(const std::vector<std::pair<uint32_t, uint32_t>>& args, const std::vector<Token>& tk,
                                                      std::string_view text)
  {
    std::vector<VariantAlternative> alternatives;
    std::set<std::string> used;
    for (auto [a0, a1] : args)
    {
      VariantAlternative alternative;
      alternative.spelling = normalizedSpelling(text.substr(tk[a0].offset, tk[a1 - 1].offset + tk[a1 - 1].length - tk[a0].offset));
      alternative.name = alternativeName(alternative.spelling);
      if (alternative.name.empty())
        alternative.name = "Alternative";
      std::string base = alternative.name;
      for (int n = 2; !used.insert(alternative.name).second; ++n)
        alternative.name = base + std::to_string(n);
      alternatives.push_back(alternative);
    }
    return alternatives;
  }

  // What tells two variants' alternatives apart: their spellings, in order (`TileIndex,VehicleID`).
  std::string variantKey(const std::vector<VariantAlternative>& alternatives)
  {
    std::string key;
    for (const VariantAlternative& a : alternatives)
      key += (key.empty() ? "" : ",") + a.spelling;
    return key;
  }

  void collectVariants(Span<Decl*> decls, const std::string& prefix, const std::vector<Token>& tk, std::string_view text,
                       const SymbolTable& symbols, Variants& out, const std::set<std::string>& templateNames = {});
  // A function body's block-local aliases (`using VariantType = std::variant<...>;` in a test):
  // the union is declared in the block, named as written, unqualified. (templateNames: the parameters of the templates
  // around the body, collectVariants')
  void collectLocalVariants(Stmt* s, const std::vector<Token>& tk, std::string_view text, const SymbolTable& symbols, Variants& out,
                            std::set<std::string> localClasses, const std::set<std::string>& templateNames)
  {
    if (!s)
      return;
    switch (s->kind)
    {
      case NodeKind::BlockStmt:
        for (Stmt* inner : static_cast<BlockStmt*>(s)->stmts)
        {
          // A class declared in the block is in scope for what follows it there.
          if (inner->kind == NodeKind::DeclStmt)
            for (Decl* d : static_cast<DeclStmt*>(inner)->decls)
              if (d->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(d)->name.empty())
                localClasses.insert(nameText(static_cast<ClassDecl*>(d)->name, symbols));
          collectLocalVariants(inner, tk, text, symbols, out, localClasses, templateNames);
        }
        break;
      case NodeKind::DeclStmt:
      {
        size_t before = out.all.size();
        collectVariants(static_cast<DeclStmt*>(s)->decls, "", tk, text, symbols, out, templateNames);
        for (size_t i = before; i < out.all.size(); ++i)
        {
          out.all[i].qualified = out.all[i].unionName;
          out.all[i].localTypes = localClasses;
        }
        break;
      }
      case NodeKind::IfStmt:
        collectLocalVariants(static_cast<IfStmt*>(s)->then, tk, text, symbols, out, localClasses, templateNames);
        collectLocalVariants(static_cast<IfStmt*>(s)->else_, tk, text, symbols, out, localClasses, templateNames);
        break;
      case NodeKind::ForStmt: collectLocalVariants(static_cast<ForStmt*>(s)->body, tk, text, symbols, out, localClasses, templateNames); break;
      case NodeKind::RangeForStmt: collectLocalVariants(static_cast<RangeForStmt*>(s)->body, tk, text, symbols, out, localClasses, templateNames); break;
      case NodeKind::WhileStmt: collectLocalVariants(static_cast<WhileStmt*>(s)->body, tk, text, symbols, out, localClasses, templateNames); break;
      case NodeKind::DoStmt: collectLocalVariants(static_cast<DoStmt*>(s)->body, tk, text, symbols, out, localClasses, templateNames); break;
      case NodeKind::SwitchStmt: collectLocalVariants(static_cast<SwitchStmt*>(s)->body, tk, text, symbols, out, localClasses, templateNames); break;
      default: break;
    }
  }

  // A declaration's template parameters' names beside those of the templates around it (collectVariants' templateNames).
  std::set<std::string> withTemplateNames(const std::set<std::string>& around, const Decl* d, const SymbolTable& symbols)
  {
    std::set<std::string> names = around;
    for (Decl* p : d->templateParams)
      if (p && p->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(p)->name != UINT32_MAX)
        names.insert(std::string(symbols.name(static_cast<TemplateParamDecl*>(p)->name)));
    return names;
  }

  // Records the program's std::variant aliases and members (prefix: the enclosing scopes and `::`),
  // and the block-local aliases of its functions' bodies. templateNames: the parameters of the templates around decls.
  void collectVariants(Span<Decl*> decls, const std::string& prefix, const std::vector<Token>& tk, std::string_view text,
                       const SymbolTable& symbols, Variants& out, const std::set<std::string>& templateNames)
  {
    for (Decl* d : decls)
    {
      Type* type = nullptr;
      std::string unionName;
      // (a function whose first parameter is std::in_place_type_t's, a constructor's the class's: it takes the tag itself)
      if (d->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(d)->params.empty() && !static_cast<FunctionDecl*>(d)->name.empty() &&
          static_cast<FunctionDecl*>(d)->name.last().symbol != UINT32_MAX &&
          isStdInPlaceTypeTag(static_cast<ParamDecl*>(static_cast<FunctionDecl*>(d)->params[0])->type, symbols))
        out.inPlaceClasses.insert(std::string(symbols.name(static_cast<FunctionDecl*>(d)->name.last().symbol)));
      if (d->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(d)->body)
      {
        collectLocalVariants(static_cast<FunctionDecl*>(d)->body, tk, text, symbols, out, {}, withTemplateNames(templateNames, d, symbols));
        continue;
      }
      if (d->kind == NodeKind::NamespaceDecl)
      {
        auto* n = static_cast<NamespaceDecl*>(d);
        std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
        // (an unnamed namespace's union is named through the namespace around it, as kpp names its classes: `::lib::
        // Holder::ShapeVariant`, and one at the top, whose classes are their file's private ones, `::Holder::ShapeVariant`)
        collectVariants(n->decls, name.empty() ? prefix : prefix + name + "::", tk, text, symbols, out, templateNames);
        continue;
      }
      if (d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->isDefinition && !static_cast<ClassDecl*>(d)->name.empty())
      {
        collectVariants(static_cast<ClassDecl*>(d)->members, prefix + nameText(static_cast<ClassDecl*>(d)->name, symbols) + "::", tk, text, symbols, out,
                        withTemplateNames(templateNames, d, symbols));
        continue;
      }
      // (an alias or a typedef of a named type: one of a class that takes std::in_place_type_t takes it too)
      Type* aliased = d->kind == NodeKind::UsingAliasDecl ? static_cast<UsingAliasDecl*>(d)->type
                      : d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef) && static_cast<VariableDecl*>(d)->name.parts.size() == 1
                        ? static_cast<VariableDecl*>(d)->type
                        : nullptr;
      if (aliased && aliased->kind == NodeKind::NamedType && !static_cast<NamedType*>(aliased)->name.empty() &&
          static_cast<NamedType*>(aliased)->name.last().symbol != UINT32_MAX)
      {
        uint32_t alias = d->kind == NodeKind::UsingAliasDecl ? static_cast<UsingAliasDecl*>(d)->name : static_cast<VariableDecl*>(d)->name.last().symbol;
        if (alias != UINT32_MAX)
          out.aliasedNames.emplace_back(std::string(symbols.name(alias)), std::string(symbols.name(static_cast<NamedType*>(aliased)->name.last().symbol)));
      }
      if (d->kind == NodeKind::UsingAliasDecl && isStdVariant(static_cast<UsingAliasDecl*>(d)->type, symbols))
      {
        type = static_cast<UsingAliasDecl*>(d)->type;
        unionName = std::string(symbols.name(static_cast<UsingAliasDecl*>(d)->name));
      }
      else if (isVariantTypedef(d, symbols))
      {
        // `typedef std::variant<A, B> V;` (OpenTTD's SettingVariant): an alias as `using V = ...;` is.
        type = static_cast<VariableDecl*>(d)->type;
        unionName = std::string(symbols.name(static_cast<VariableDecl*>(d)->name.last().symbol));
      }
      else if (d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef) && isStdVariant(static_cast<VariableDecl*>(d)->type, symbols) &&
               static_cast<VariableDecl*>(d)->name.parts.size() == 1 && d->parent && d->parent->kind == NodeKind::ClassDecl)
      {
        type = static_cast<VariableDecl*>(d)->type;
        unionName = std::string(symbols.name(static_cast<VariableDecl*>(d)->name.last().symbol));
        unionName[0] = (char)toupper((unsigned char)unionName[0]);
        unionName += "Variant";
      }
      if (!type || d->endToken <= d->token)
        continue;
      uint32_t variantStart = 0, variantClose = 0;
      auto args = variantArgumentTokens(tk, text, type->token, d->endToken, variantStart, variantClose);
      // (A pack's, `std::variant<Titer...> iter;` (OpenTTD's TileIteratorWrapper): its alternatives have no names to list,
      // and it is left as written, "'std::Variant' is not declared", not a union whose alternative is `{Titer,
      // ::Titer...}`, a parse error, which stops every check after the checker.)
      bool pack = false;
      for (auto [a0, a1] : args)
        for (uint32_t k = a0; k < a1 && !pack; ++k)
          pack = tk[k].is(P::Ellipsis);
      if (args.empty() || pack)
        continue;
      VariantInfo info;
      info.decl = d;
      info.unionName = unionName;
      info.qualified = "::" + prefix + unionName;
      info.alternatives = variantAlternatives(args, tk, text);
      // An alternative named as a parameter of a template around it (`std::variant<Titer1, Titer2> iter;` in a class
      // template, OpenTTD's TileIteratorWrapper of two iterator types) has `Alternative` after the name: inside the union
      // its alternatives' names come first, and a template parameter has no qualified name, so its type would name the
      // alternative (it was written `::Titer1`, a global that does not exist: "'Titer1' is not declared").
      for (VariantAlternative& a : info.alternatives)
        if (templateNames.count(a.name))
        {
          std::string base = a.name + "Alternative";
          a.name = base;
          for (int n = 2; std::count_if(info.alternatives.begin(), info.alternatives.end(), [&](const VariantAlternative& o) { return o.name == a.name; }) > 1; ++n)
            a.name = base + std::to_string(n);
        }
      out.byDecl[d] = out.all.size();
      out.all.push_back(std::move(info));
    }
  }

  // Where a file's anonymous variants are not looked for: the declarations collectVariants records (skipped), templates,
  // by the names of their parameters (a variant of one is left as written), and in functions' bodies (bodies, from the
  // body's `{` to the function's end), by the names the body declares (bodyDeclaredNames).
  struct VariantScan
  {
    std::vector<std::pair<uint32_t, uint32_t>> skipped;
    std::vector<std::pair<std::pair<uint32_t, uint32_t>, std::set<std::string>>> templates;
    std::vector<std::pair<uint32_t, uint32_t>> bodies;
  };
  void scanVariantRanges(Span<Decl*> decls, const SymbolTable& symbols, const Variants& variants, VariantScan& out)
  {
    for (Decl* d : decls)
    {
      if (!d || d->endToken <= d->token)
        continue;
      if (!d->templateParams.empty())
      {
        std::set<std::string> names;
        for (Decl* p : d->templateParams)
          if (p && p->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(p)->name != UINT32_MAX)
            names.insert(std::string(symbols.name(static_cast<TemplateParamDecl*>(p)->name)));
        out.templates.push_back({{d->token, d->endToken}, names});
      }
      if (variants.byDecl.count(d))
        out.skipped.push_back({d->token, d->endToken});
      else if (d->kind == NodeKind::NamespaceDecl)
        scanVariantRanges(static_cast<NamespaceDecl*>(d)->decls, symbols, variants, out);
      else if (d->kind == NodeKind::ClassDecl)
        scanVariantRanges(static_cast<ClassDecl*>(d)->members, symbols, variants, out);
      else if (d->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(d)->body)
        out.bodies.push_back({static_cast<FunctionDecl*>(d)->body->token, d->endToken});
    }
  }

  // The names that a function body's tokens from..to declare, which the global namespace, where an anonymous variant's
  // union is declared, does not see: its classes', enumerations' and unions' (an elaborated `struct Name *p` too), its
  // aliases' and typedefs', and what its using-declarations name; "*" where it has a using-directive, whose names are
  // any. An anonymous variant there whose alternatives name one is left as written.
  std::set<std::string> bodyDeclaredNames(const std::vector<Token>& tk, std::string_view text, uint32_t from, uint32_t to)
  {
    std::set<std::string> names;
    auto spelled = [&](uint32_t k) { return std::string(text.substr(tk[k].offset, tk[k].length)); };
    auto isName = [&](uint32_t k) { return k < to && tk[k].getKind() == TokenKind::Identifier; };
    // (the last name before the statement's `;` that no `::` or `<` follows: a typedef's or a using-declaration's)
    auto lastName = [&](uint32_t k)
    {
      uint32_t last = UINT32_MAX;
      for (; k < to && !tk[k].is(P::Semi); ++k)
        if (isName(k) && !(k + 1 < to && (tk[k + 1].is(P::ColonColon) || tk[k + 1].is(P::Less))))
        {
          last = k;
          if (k >= 2 && tk[k - 1].is(P::Star) && tk[k - 2].is(P::LParen))
            names.insert(spelled(k)); // (a typedef of a function pointer's `(*Name)`)
        }
      if (last != UINT32_MAX)
        names.insert(spelled(last));
    };
    for (uint32_t k = from; k < to; ++k)
      if (tk[k].is(Kw::struct_) || tk[k].is(Kw::class_) || tk[k].is(Kw::union_) || tk[k].is(Kw::enum_))
      {
        uint32_t n = k + 1;
        if (tk[k].is(Kw::enum_) && n < to && (tk[n].is(Kw::class_) || tk[n].is(Kw::struct_)))
          ++n;
        if (isName(n))
          names.insert(spelled(n));
      }
      else if (tk[k].is(Kw::using_) && k + 1 < to && tk[k + 1].is(Kw::namespace_))
        names.insert("*");
      else if (tk[k].is(Kw::using_) && isName(k + 1) && k + 2 < to && tk[k + 2].is(P::Assign))
        names.insert(spelled(k + 1));
      else if (tk[k].is(Kw::using_) || tk[k].is(Kw::typedef_))
        lastName(k + 1);
    return names;
  }

  // The anonymous std::variant types: `std::variant<...>` written as the type of a parameter, a global, an array's
  // element (OpenTTD's `const std::variant<PixelColour, PaletteID> &colour`, `std::array<std::variant<CargoLabel,
  // MixedCargoType>, N> accepts_cargo_label`), of no alias, typedef or member of its own. C++ has one type for each
  // list of alternatives, and so does kpp: a union named after them (PixelColourOrPaletteID), declared in the global
  // namespace at the end of the file of the first use (by the inputs' order), its alternatives as that use writes
  // them, or the union of an alias of the program's with the same alternatives as written. A member declared as a
  // variant of such alternatives (engine_type.h's cargo_label, given to `GetActiveCargoLabel(const
  // std::variant<CargoLabel, MixedCargoType> &label)`) has that union as its type and declares none (shared). Left
  // as written ("'std::Variant' is not declared"): one in a template whose alternatives name its parameters, one in a
  // function body whose alternatives name what the body declares (bodyDeclaredNames), of a pack, and one inside another.
  void collectAnonymousVariants(const std::vector<ConvertInput>& inputs, const SymbolTable& symbols, const ScopeNames& scopeNames, Variants& out)
  {
    std::map<std::string, size_t> aliases; // the program's aliases and typedefs of variants by their alternatives
    for (size_t i = 0; i < out.all.size(); ++i)
      if (const Decl* d = out.all[i].decl; d && (d->kind != NodeKind::VariableDecl || (d->flags & DF_Typedef)) && out.all[i].qualified.rfind("::", 0) == 0)
        aliases.emplace(variantKey(out.all[i].alternatives), i); // (not a block's, unqualified)
    std::set<std::string> taken; // the global namespace's names, and the unions' there
    if (auto g = scopeNames.find("(global)"); g != scopeNames.end())
      taken = g->second;
    for (const VariantInfo& v : out.all)
      if (v.qualified == "::" + v.unionName)
        taken.insert(v.unionName);
    for (const ConvertInput& in : inputs)
    {
      if (!in.parsed || in.parsed->isImported || in.c || !in.tokens)
        continue;
      const std::vector<Token>& tk = *in.tokens;
      VariantScan scan;
      scanVariantRanges(in.parsed->decls, symbols, out, scan);
      // (the aliases and typedefs of variants that a body declares, which have unions of their own: collectLocalVariants)
      for (const auto& [d, index] : out.byDecl)
        if (d && d->file == in.parsed)
          scan.skipped.push_back({d->token, d->endToken});
      std::map<size_t, std::set<std::string>> bodyNames; // by the body's index in scan.bodies, once asked
      auto spelled = [&](uint32_t k) { return in.text.substr(tk[k].offset, tk[k].length); };
      for (uint32_t k = 0; k + 3 < tk.size(); ++k)
      {
        if (spelled(k) != "std" || !tk[k + 1].is(P::ColonColon) || spelled(k + 2) != "variant" || !tk[k + 3].is(P::Less))
          continue;
        uint32_t start = k;
        if (k > 0 && tk[k - 1].is(P::ColonColon))
        {
          if (k > 1 && (tk[k - 2].getKind() == TokenKind::Identifier || tk[k - 2].is(P::Greater)))
            continue; // `a::std::variant`: no std's
          start = k - 1;
        }
        uint32_t variantStart = 0, close = 0;
        std::vector<std::pair<uint32_t, uint32_t>> args = variantArgumentTokens(tk, in.text, k, uint32_t(tk.size()), variantStart, close);
        if (args.empty() || variantStart != k)
          continue;
        bool leave = false;
        for (auto [from, to] : scan.skipped)
          leave = leave || (from <= k && k < to);
        std::set<std::string> params;
        for (const auto& [range, names] : scan.templates)
          if (range.first <= k && k < range.second)
            params.insert(names.begin(), names.end());
        // One in a function's body is the file's anonymous variant, as one of a parameter is, unless its alternatives
        // name what the body declares (a local class, an alias: the global namespace, where the union is declared, does
        // not see them), or a name a using-directive in the body may find, or ask decltype or auto of the body's code.
        // (Until 2026-12-14 every variant in a body was left as written, "'std::Variant' is not declared": Blender's
        // `Vector<std::variant<IndexRange, Span<int64_t>>> segments;`, `for (const std::variant<VkImageView,
        // VkBufferView> &view : ...)`, `std::variant<const void *, GVArray>(data_src)`, 33 of its 41 such errors.)
        const std::set<std::string>* declared = nullptr;
        for (size_t b = 0; b < scan.bodies.size() && !leave && !declared; ++b)
          if (scan.bodies[b].first <= k && k < scan.bodies[b].second)
          {
            auto it = bodyNames.find(b);
            if (it == bodyNames.end())
              it = bodyNames.emplace(b, bodyDeclaredNames(tk, in.text, scan.bodies[b].first, scan.bodies[b].second)).first;
            declared = &it->second;
            leave = declared->count("*") > 0;
          }
        for (uint32_t j = k + 4; j < close && !leave; ++j)
          leave = tk[j].is(P::Ellipsis) || (tk[j].getKind() == TokenKind::Identifier && params.count(std::string(spelled(j)))) ||
                  (spelled(j) == "variant" && j >= 2 && tk[j - 1].is(P::ColonColon) && spelled(j - 2) == "std") ||
                  (declared && (tk[j].is(Kw::decltype_) || tk[j].is(Kw::auto_) ||
                                (tk[j].getKind() == TokenKind::Identifier && declared->count(std::string(spelled(j))))));
        if (leave)
        {
          k = close;
          continue;
        }
        std::vector<VariantAlternative> alternatives = variantAlternatives(args, tk, in.text);
        std::string key = variantKey(alternatives);
        AnonymousVariantUse use;
        use.start = start;
        use.close = close;
        use.args = args;
        if (auto known = out.byKey.find(key); known != out.byKey.end())
          use.info = known->second;
        else if (auto alias = aliases.find(key); alias != aliases.end())
          use.info = out.byKey[key] = alias->second;
        else
        {
          VariantInfo info;
          for (const VariantAlternative& a : alternatives)
            info.unionName += (info.unionName.empty() ? "" : "Or") + a.name;
          std::string base = info.unionName;
          for (int n = 2; taken.count(info.unionName); ++n)
            info.unionName = base + "Variant" + (n > 2 ? std::to_string(n - 1) : "");
          taken.insert(info.unionName);
          info.qualified = "::" + info.unionName;
          info.alternatives = alternatives;
          use.info = out.byKey[key] = out.all.size();
          use.declares = true;
          out.all.push_back(std::move(info));
        }
        if (declared)
          out.all[use.info].bodyFiles.insert(&in);
        else
          out.all[use.info].outsideBodies = true;
        out.byToken[{in.parsed, k}] = out.byToken[{in.parsed, start}] = use.info;
        out.anonymous[&in].push_back(std::move(use));
        k = close;
      }
    }
    // A member of the same alternatives has the anonymous variants' union.
    for (auto& [d, i] : out.byDecl)
    {
      VariantInfo& member = out.all[i];
      if (d->kind != NodeKind::VariableDecl || (d->flags & DF_Typedef) || member.qualified.rfind("::", 0) != 0)
        continue;
      auto anonymous = out.byKey.find(variantKey(member.alternatives));
      if (anonymous == out.byKey.end() || out.all[anonymous->second].decl)
        continue; // (an alias's union is the alias's)
      member.unionName = out.all[anonymous->second].unionName;
      member.qualified = out.all[anonymous->second].qualified;
      member.shared = true;
    }
  }

  bool isFunctionDefinition(FunctionDecl* f) { return f->body != nullptr || (f->flags & (DF_Default | DF_Delete)); }

