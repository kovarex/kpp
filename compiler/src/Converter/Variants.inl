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
    // A local class's member's union (collectLocalVariants): the local classes around the member, outermost first, each
    // as its function's body names it (`AddResult::`, `Outer::Inner::`) with the names that its members declare. An
    // alternative's name that one of them declares is written through the innermost (qualifiedAlternativeType).
    std::vector<std::pair<std::string, std::set<std::string>>> classesAround;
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
  // A file's using-directive of a namespace of the program's (`using namespace one;`): from it to the end of the block it
  // is written in (of the file, at the top), and in the file's later blocks of the namespace it is in, the names of the
  // namespace it names (key: as ScopeNames has it) are found as if declared in the namespace around both it and scope,
  // the namespace the directive is written in ("" the global one; variantNameScope).
  struct VariantDirective
  {
    uint32_t begin, end;
    std::string key;
    std::string scope;
  };
  struct Variants
  {
    std::vector<VariantInfo> all;
    std::map<Decl*, size_t> byDecl;
    std::map<std::string, size_t> byKey;                                // an anonymous variant's alternatives (anonymousVariantKey) -> its union
    std::map<const void*, std::vector<AnonymousVariantUse>> anonymous; // by input: its ConvertInput
    std::map<std::pair<const void*, uint32_t>, size_t> byToken;       // an anonymous variant's union by its file (ParsedFile) and token
    std::map<const void*, std::vector<VariantDirective>> directives;  // the files' (ParsedFile), where they have any (anonymousVariantKey)
    const NamespaceDirectives* headerDirectives = nullptr;            // the headers' in namespaces (resolveNamespaceDirectives)
    const UsingDeclarationTargets* usingTargets = nullptr;            // the program's outside functions and classes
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

  // Whether a written type is `std::in_place_type_t<...>`, also by another name of it: a namespace's that a
  // using-declaration gives it (abseil's absl/utility.h, `using std::in_place_type_t;`, and its `explicit
  // AnyInvocable(absl::in_place_type_t<T>, Args&&... args)`), or the bare name after `using namespace std;`. Until
  // 2026-12-20 only `std::in_place_type_t` was, and a call of a class taking `absl::in_place_type_t<T>` was written as a
  // construction of its alternative, SILENTLY: `Box typed(absl::in_place_type<i64>, 2)` was `Box typed(i64(2))`.
  bool isStdInPlaceTypeTag(Type* t, const SymbolTable& symbols)
  {
    if (!t || t->kind != NodeKind::NamedType)
      return false;
    const QualifiedName& n = static_cast<NamedType*>(t)->name;
    return !n.parts.empty() && n.last().symbol != UINT32_MAX && n.last().special == 0 && symbols.name(n.last().symbol) == "in_place_type_t" &&
           n.last().hasTemplateArgs;
  }

  // What a function-like macro's text declares with std::in_place_type_t as its first parameter, unnamed or named, by its
  // name, a constructor's its class's: abseil's any_invocable.h defines its class template Impl by a macro, `explicit
  // Impl(absl::in_place_type_t<T>, Args&&... args) \`, which is no declaration that the parser sees, and until 2026-12-22 the
  // `Impl(absl::in_place_type<T>, ilist, ...)` of another file was a construction of the alternative T.
  void collectInPlaceTakersOfMacro(std::string_view text, std::set<std::string>& out)
  {
    constexpr std::string_view tag = "in_place_type_t";
    auto space = [&](size_t at) { return text[at] == ' ' || text[at] == '\t' || text[at] == '\\' || text[at] == '\r' || text[at] == '\n'; };
    for (size_t at = text.find(tag); at != std::string_view::npos; at = text.find(tag, at + 1))
    {
      // (its qualifier, `absl::` or `std::`, then the `(` it is the first argument of and the name before that)
      size_t from = at, to = at + tag.size();
      while (from > 0 && (isIdentChar(text[from - 1]) || text[from - 1] == ':'))
        --from;
      while (from > 0 && space(from - 1))
        --from;
      if (from == 0 || text[from - 1] != '(' || to >= text.size() || text[to] != '<')
        continue;
      size_t end = from - 1, start = end;
      while (start > 0 && isIdentChar(text[start - 1]))
        --start;
      // (a parameter's type, not the value `std::in_place_type_t<T>()` that a call passes)
      for (int depth = 0; to < text.size(); ++to)
        if (text[to] == '<')
          ++depth;
        else if (text[to] == '>' && --depth == 0)
          break;
      ++to;
      while (to < text.size() && space(to))
        ++to;
      if (start < end && to < text.size() && text[to] != '(' && text[to] != '{')
        out.insert(std::string(text.substr(start, end - start)));
    }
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

  // The using-directives of a file (tk, its tokens; ranges, its scopes) that name a namespace of the program's.
  std::vector<VariantDirective> variantDirectives(const std::vector<Token>& tk, std::string_view text, const std::vector<ScopeRange>& ranges,
                                                  const ScopeNames& scopeNames)
  {
    std::vector<VariantDirective> out;
    std::vector<std::string> inside; // the namespace each of out is written in, where that is its block ("" the file's)
    // The blocks open at a token (the file's first): their directives, and whether each is a namespace's (or an
    // `extern "C"` one's) block.
    std::vector<std::vector<size_t>> open(1);
    std::vector<bool> namespaceBlock(1, true);
    for (uint32_t k = 0; k < tk.size(); ++k)
    {
      if (tk[k].is(P::LBrace))
      {
        uint32_t j = k;
        while (j > 0 && (tk[j - 1].getKind() == TokenKind::Identifier || tk[j - 1].is(P::ColonColon)))
          --j;
        open.emplace_back();
        namespaceBlock.push_back((j > 0 && tk[j - 1].is(Kw::namespace_)) || (k > 1 && tk[k - 1].getKind() == TokenKind::String && tk[k - 2].is(Kw::extern_)));
      }
      else if (tk[k].is(P::RBrace) && open.size() > 1)
      {
        for (size_t d : open.back())
          out[d].end = tk[k].offset;
        open.pop_back();
        namespaceBlock.pop_back();
      }
      if (!tk[k].is(Kw::using_) || k + 1 >= tk.size() || !tk[k + 1].is(Kw::namespace_))
        continue;
      uint32_t j = k + 2;
      bool global = j < tk.size() && tk[j].is(P::ColonColon);
      j += global ? 1 : 0;
      std::string written;
      while (j < tk.size() && tk[j].getKind() == TokenKind::Identifier)
      {
        written += std::string(text.substr(tk[j].offset, tk[j].length)) + "::";
        if (++j >= tk.size() || !tk[j].is(P::ColonColon))
          break;
        ++j;
      }
      if (written.empty() || j >= tk.size() || !tk[j].is(P::Semi))
        continue;
      // (the namespace it names, from the one it is in outwards, as C++ finds it: `using namespace b;` in namespace a
      // names a::b where there is one)
      std::string around;
      for (const ScopeRange& r : ranges)
        if (r.namespaceBlock && r.begin <= tk[k].offset && tk[k].offset < r.end && r.key.size() > around.size())
          around = r.key;
      std::string scope = global ? "" : around;
      while (!scopeNames.count(scope + written) && !scope.empty())
      {
        size_t cut = scope.size() > 2 ? scope.rfind("::", scope.size() - 3) : std::string::npos;
        scope = cut == std::string::npos ? std::string() : scope.substr(0, cut + 2);
      }
      if (!scopeNames.count(scope + written))
        continue; // (a library's namespace: no names of the program's)
      open.back().push_back(out.size());
      out.push_back({tk[k].offset, uint32_t(text.size()), scope + written, around});
      inside.push_back(namespaceBlock.back() ? around : "");
    }
    for (size_t d = 0, written = out.size(); d < written; ++d)
      if (!inside[d].empty())
        for (const ScopeRange& r : ranges)
          if (r.namespaceBlock && r.key == inside[d] && r.begin > out[d].end)
            out.push_back({r.begin, r.end, out[d].key, out[d].scope});
    return out;
  }

  // Where a file's anonymous variants' names are looked up (variantNameScope): its scopes, its using-directives, the
  // program's headers' using-directives in namespaces (resolveNamespaceDirectives) but those that the file's translation
  // units do not read (leaked: FileConverter::leakedDirectives), what each scope declares, the using-declarations
  // outside functions and classes, and to tell what the file's translation units read (file, its input; unitFiles,
  // unitFilesOf's; namespaceNameFiles, the files that declare each name of a namespace's).
  struct VariantScopes
  {
    const std::vector<ScopeRange>* ranges = nullptr;
    const std::vector<VariantDirective>* directives = nullptr;
    const NamespaceDirectives* headerDirectives = nullptr;
    const std::vector<std::pair<std::string, std::string>>* leaked = nullptr;
    const ScopeNames* scopeNames = nullptr;
    const UsingDeclarationTargets* usingTargets = nullptr;
    uint32_t file = UINT32_MAX;
    const std::vector<char>* unitFiles = nullptr;
    const std::unordered_map<std::string, std::vector<uint32_t>>* namespaceNameFiles = nullptr;
  };

  // The scope whose declaration of name C++ finds at offset of a file (scopes), as a ScopeNames key: the innermost scope
  // around offset that declares it, where a using-directive in force there (the file's own; a header's, written in a
  // namespace around offset) has the names of the namespace it names found as if declared in the namespace around both
  // ([namespace.udir] 2), and those that one's directives name too (4): `using namespace b;` in a header's namespace
  // outer::a has outer::b's Thing found in outer, before a global Thing. A using-declaration declares its name where it
  // is written, as the scope its qualifier names declares it ([namespace.udecl] 1): `using index_mask::IndexMaskSegment;`
  // in namespace blender has blender::index_mask's IndexMaskSegment found in blender::multi_eval. A namespace's
  // declarations count where the file's translation units read them (a file's own using-declaration from where it is
  // written), and where they read none, the program's (they read it through what the converter does not see). "" where
  // only the global namespace has it, or none of the program's scopes.
  std::string variantNameScope(const std::string& name, uint32_t offset, const VariantScopes& scopes)
  {
    if (!scopes.scopeNames || !scopes.ranges)
      return std::string();
    const ScopeNames& scopeNames = *scopes.scopeNames;
    const NamespaceDirectives* headerDirectives = scopes.headerDirectives;
    bool unit = scopes.unitFiles != nullptr; // (false: the program's declarations, every file's)
    auto reads = [&](uint32_t file) { return !unit || (file < scopes.unitFiles->size() && (*scopes.unitFiles)[file]); };
    auto declares = [&](const std::string& key)
    {
      auto it = scopeNames.find(key);
      if (it == scopeNames.end() || it->second.count(name) == 0)
        return false;
      if (!unit || !scopes.namespaceNameFiles)
        return true;
      auto files = scopes.namespaceNameFiles->find(key + name);
      if (files == scopes.namespaceNameFiles->end())
        return true; // (a class's member, or one the converter does not place)
      for (uint32_t file : files->second)
        if (reads(file))
          return true;
      return false;
    };
    // What C++ finds for name in the scope key (a ScopeNames key): its declaration there, as that key ("" the global
    // namespace's), or the scope the qualifier of a using-declaration there names (that key where the program has no
    // such scope); none where the scope declares no such name.
    std::function<std::optional<std::string>(const std::string&, int)> foundIn = [&](const std::string& key, int depth)
      -> std::optional<std::string>
    {
      if (declares(key))
        return key == "(global)" ? std::string() : key;
      if (!scopes.usingTargets || depth > 8)
        return std::nullopt;
      auto in = scopes.usingTargets->find(key);
      if (in == scopes.usingTargets->end())
        return std::nullopt;
      for (auto [u, end] = in->second.equal_range(name); u != end; ++u)
      {
        const UsingDeclarationTarget& target = u->second;
        if (target.file == scopes.file ? target.offset >= offset : !reads(target.file))
          continue;
        if (std::string space = usingDeclarationSpace(target, name, scopeNames); !space.empty())
          if (std::optional<std::string> found = foundIn(space, depth + 1))
            return found;
        return key == "(global)" ? std::string() : key;
      }
      return std::nullopt;
    };
    auto read = [&](const std::string& space, const std::string& key)
    {
      return !scopes.leaked || std::find(scopes.leaked->begin(), scopes.leaked->end(), std::make_pair(space, key)) == scopes.leaked->end();
    };
    std::vector<const ScopeRange*> around; // (outermost first)
    for (const ScopeRange& r : *scopes.ranges)
      if (r.begin <= offset && offset < r.end)
        around.push_back(&r);
    std::vector<std::pair<std::string, std::string>> nominated; // (where its names are found, the namespace)
    std::set<std::pair<std::string, std::string>> seen;
    auto nominate = [&](const std::string& from, const std::string& key)
    {
      std::vector<std::string> pending{key};
      while (!pending.empty())
      {
        std::string next = std::move(pending.back());
        pending.pop_back();
        if (!seen.insert({from, next}).second)
          continue;
        nominated.push_back({namespaceAroundBoth(from, next), next});
        if (headerDirectives)
          if (auto more = headerDirectives->find(next); more != headerDirectives->end())
            for (const std::string& further : more->second)
              if (read(next, further))
                pending.push_back(further);
      }
    };
    if (headerDirectives)
      for (const ScopeRange* r : around)
        if (auto it = headerDirectives->find(r->key); it != headerDirectives->end())
          for (const std::string& key : it->second)
            if (read(r->key, key))
              nominate(r->key, key);
    if (scopes.directives)
      for (const VariantDirective& d : *scopes.directives)
        if (d.begin <= offset && offset < d.end)
          nominate(d.scope, d.key);
    auto foundAt = [&](const std::string& level) -> std::optional<std::string>
    {
      for (const auto& [at, key] : nominated)
        if (at == level)
          if (std::optional<std::string> found = foundIn(key, 0))
            return found;
      return std::nullopt;
    };
    for (int pass = 0; pass < 2; ++pass, unit = false)
    {
      for (size_t i = around.size(); i-- > 0;)
      {
        if (std::optional<std::string> found = foundIn(around[i]->key, 0))
          return *found;
        if (std::optional<std::string> found = foundAt(around[i]->key))
          return *found;
      }
      if (std::optional<std::string> found = foundIn("(global)", 0))
        return *found;
      if (std::optional<std::string> found = foundAt(""))
        return *found;
      if (!unit)
        break;
    }
    return std::string();
  }

  // What tells two anonymous variants apart (Variants::byKey), one written at offset of a file whose tokens are tk, its
  // alternatives args: the types they name, in order, each name that no `::` qualifies written with the scope C++ finds
  // it in there (variantNameScope: the union's declaration writes it so, qualifiedAlternativeType), a class's own name
  // inside it as the class (`Outer::Outer` is Outer), no `::` before a name's first part. `std::variant<Item, char>` in
  // namespace geo is `geo::Item,char`, one in the global namespace `Item,char`, and `std::variant<geo::Item, char>` there
  // `geo::Item,char` again. A template's own variant, whose alternatives name its parameters (params), has each of them
  // written after variantParameterMark (instanceOfVariantKey).
  constexpr std::string_view variantParameterMark = "__kpp_parameter_";
  std::string anonymousVariantKey(const std::vector<std::pair<uint32_t, uint32_t>>& args, const std::vector<Token>& tk, std::string_view text,
                                  const VariantScopes& scopes, uint32_t offset, const std::set<std::string>* params = nullptr)
  {
    std::string key;
    for (auto [a0, a1] : args)
    {
      std::vector<std::string> parts; // the names and `::`s of each name in turn, and the other tokens
      std::string type;
      auto flush = [&]()
      {
        // (`X::X`: X's injected name)
        for (size_t i = 2; i < parts.size();)
          if (parts[i - 1] == "::" && parts[i] == parts[i - 2] && isIdentChar(parts[i][0]))
            parts.erase(parts.begin() + long(i - 1), parts.begin() + long(i + 1));
          else
            ++i;
        for (const std::string& part : parts)
        {
          if (!type.empty() && isIdentChar(type.back()) && isIdentChar(part[0]))
            type += ' ';
          type += part;
        }
        parts.clear();
      };
      for (uint32_t k = a0; k < a1; ++k)
      {
        std::string spelled(text.substr(tk[k].offset, tk[k].length));
        bool name = tk[k].getKind() == TokenKind::Identifier;
        bool afterColons = k > a0 && tk[k - 1].is(P::ColonColon);
        if (tk[k].is(P::ColonColon))
        {
          // (one before a name's first part names the global namespace: dropped, as unqualified names are written)
          if (k > a0 && (tk[k - 1].getKind() == TokenKind::Identifier || tk[k - 1].is(P::Greater)))
            parts.push_back(spelled);
          continue;
        }
        if (!name || !afterColons)
          flush();
        if (name && !afterColons && params && params->count(spelled))
          spelled.insert(0, variantParameterMark);
        else if (name && !afterColons)
        {
          std::string scope = variantNameScope(spelled, offset, scopes);
          // (a scope key's parts: `geo::Outer::` -> geo, ::, Outer, ::; an unnamed namespace's at the top, "::", none)
          for (size_t at = 0; at < scope.size();)
          {
            size_t colon = scope.find("::", at);
            if (colon > at)
              parts.push_back(scope.substr(at, colon - at)), parts.push_back("::");
            at = colon + 2;
          }
        }
        parts.push_back(spelled);
      }
      flush();
      key += (key.empty() ? "" : ",") + type;
    }
    return key;
  }

  // Whether key, a variant's alternatives, are an instance of pattern, those of a template's variant (anonymousVariantKey
  // of each): each parameter in pattern stands for one text, its brackets paired, everywhere (bound: those found so far).
  bool instanceOfVariantKey(std::string_view pattern, std::string_view key, std::map<std::string, std::string>& bound)
  {
    size_t at = pattern.find(variantParameterMark);
    if (at == std::string_view::npos)
      return pattern == key;
    if (key.substr(0, at) != pattern.substr(0, at))
      return false;
    size_t end = at;
    while (end < pattern.size() && isIdentChar(pattern[end]))
      ++end;
    std::string parameter(pattern.substr(at, end - at));
    pattern.remove_prefix(end);
    key.remove_prefix(at);
    if (auto known = bound.find(parameter); known != bound.end())
      return key.substr(0, known->second.size()) == known->second && instanceOfVariantKey(pattern, key.substr(known->second.size()), bound);
    int depth = 0;
    for (size_t n = 0; n < key.size(); ++n)
    {
      if (key[n] == '<' || key[n] == '(' || key[n] == '[')
        ++depth;
      else if (key[n] == '>' || key[n] == ')' || key[n] == ']')
        --depth;
      if (depth < 0 || (depth == 0 && key[n] == ','))
        return false;
      if (depth > 0)
        continue;
      std::map<std::string, std::string> further = bound;
      further[parameter] = std::string(key.substr(0, n + 1));
      if (instanceOfVariantKey(pattern, key.substr(n + 1), further))
        return true;
    }
    return false;
  }

  // The local classes around a member of one (collectLocalVariants), outermost first: each as its function's body names
  // it (`Outer::Inner::`), with the names that its members declare (classes, enumerations, aliases and typedefs).
  std::vector<std::pair<std::string, std::set<std::string>>> localClassesAround(const Decl* d, const SymbolTable& symbols)
  {
    std::vector<const ClassDecl*> classes; // (innermost first)
    for (const Decl* p = d ? d->parent : nullptr; p && p->kind == NodeKind::ClassDecl && !static_cast<const ClassDecl*>(p)->name.empty(); p = p->parent)
      classes.push_back(static_cast<const ClassDecl*>(p));
    std::vector<std::pair<std::string, std::set<std::string>>> out;
    std::string path;
    for (size_t c = classes.size(); c-- > 0;)
    {
      path += nameText(classes[c]->name, symbols) + "::";
      std::set<std::string> names;
      for (const Decl* m : classes[c]->members)
      {
        uint32_t name = UINT32_MAX;
        if (m->kind == NodeKind::ClassDecl && !static_cast<const ClassDecl*>(m)->name.empty())
          name = static_cast<const ClassDecl*>(m)->name.last().symbol;
        else if (m->kind == NodeKind::EnumDecl && !static_cast<const EnumDecl*>(m)->name.empty())
          name = static_cast<const EnumDecl*>(m)->name.last().symbol;
        else if (m->kind == NodeKind::UsingAliasDecl)
          name = static_cast<const UsingAliasDecl*>(m)->name;
        else if (m->kind == NodeKind::VariableDecl && (m->flags & DF_Typedef) && !static_cast<const VariableDecl*>(m)->name.empty())
          name = static_cast<const VariableDecl*>(m)->name.last().symbol;
        if (name != UINT32_MAX)
          names.insert(std::string(symbols.name(name)));
      }
      out.push_back({path, std::move(names)});
    }
    return out;
  }

  void collectVariants(Span<Decl*> decls, const std::string& prefix, const std::vector<Token>& tk, std::string_view text,
                       const SymbolTable& symbols, Variants& out, const std::set<std::string>& templateNames = {});
  // A function body's block-local aliases (`using VariantType = std::variant<...>;` in a test):
  // the union is declared in the block, named as written, unqualified; and its local classes' members, whose unions are
  // named through the classes (`AddResult::New_dataVariant`). (templateNames: the parameters of the templates around the
  // body, collectVariants')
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
          // (a block's alias's union is named by its name, a local class's member's through the local classes around it,
          // `AddResult::New_dataVariant`, as the body names them. Until 2026-12-15 a member's by its name too, which
          // nothing declares where the class is used: "'New_dataVariant' is not declared".)
          VariantInfo& info = out.all[i];
          if (info.qualified.rfind("::", 0) == 0)
            info.qualified = info.qualified.substr(2);
          info.localTypes = localClasses;
          info.classesAround = localClassesAround(info.decl, symbols);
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
        // (not the name of a class around it, which would be the union's inside that class: Blender's `struct ElemVariant {
        // std::variant<BoolElem, ...> elem;`, whose own functions named the union where they mean the struct)
        std::string base = unionName;
        for (int n = 2; ("::" + prefix).find("::" + unionName + "::") != std::string::npos; ++n)
          unionName = base + std::to_string(n);
      }
      if (!type || d->endToken <= d->token)
        continue;
      uint32_t variantStart = 0, variantClose = 0;
      auto args = variantArgumentTokens(tk, text, type->token, d->endToken, variantStart, variantClose);
      // (A pack's, `std::variant<Titer...> iter;` (OpenTTD's TileIteratorWrapper): its alternatives have no names to list,
      // and it is the library's std::Variant, not a union whose alternative is `{Titer, ::Titer...}`, a parse error, which
      // stops every check after the checker.)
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
  // by the names of their parameters (a variant of one is the library's), and in functions' bodies (bodies, from the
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
  // any. An anonymous variant there whose alternatives name one is the library's std::Variant.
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
  // them, or the union of an alias of the program's with the same alternatives. A member declared as a variant of
  // such alternatives (engine_type.h's cargo_label, given to `GetActiveCargoLabel(const std::variant<CargoLabel,
  // MixedCargoType> &label)`) has that union as its type and declares none (shared). Alternatives are the same where
  // they name the same types, from where each is written (anonymousVariantKey): `std::variant<Item, char>` in namespace
  // geo and in the global namespace are two, where geo declares an Item of its own, and so are two where using-directives
  // (headerDirectives: the headers' in namespaces; leaked: by input, those its translation units do not read) or
  // using-declarations (usingTargets) have their names find other types; a namespace's declarations count where the
  // file's translation units read them (namespaceNameFiles; includedInputs and readBeforeInEveryUnit: unitFilesOf).
  // (Until 2026-12-14 the same as written: the two were one union, its Item the first use's, and the other's values were
  // built of that Item, where it was only default-constructed without an error.) The library's std::Variant, a class of
  // its alternatives, is one that no union can be declared for: one in a template whose alternatives name its parameters
  // (Blender's `Vector<std::variant<IndexRange, Span<T>>, N> &r_segments`), or are a pack, one in a function body whose
  // alternatives name what the body declares (bodyDeclaredNames), and one inside another. So is one whose alternatives
  // are an instance of such a template's (`Vector<std::variant<IndexRange, Span<int64_t>>> segments`, which is passed to
  // it): it is that template's type.
  void collectAnonymousVariants(const std::vector<ConvertInput>& inputs, const SymbolTable& symbols, const ScopeNames& scopeNames,
                                const NamespaceDirectives& headerDirectives,
                                const std::map<const ConvertInput*, std::vector<std::pair<std::string, std::string>>>& leaked,
                                const UsingDeclarationTargets& usingTargets,
                                const std::unordered_map<std::string, std::vector<uint32_t>>& namespaceNameFiles,
                                const std::vector<std::vector<size_t>>& includedInputs,
                                const std::vector<std::vector<uint32_t>>& readBeforeInEveryUnit, Variants& out)
  {
    out.headerDirectives = &headerDirectives;
    out.usingTargets = &usingTargets;
    // The inputs' scopes, and which input each parsed file is.
    std::vector<std::vector<ScopeRange>> ranges(inputs.size());
    std::map<const ParsedFile*, size_t> inputOf;
    for (size_t i = 0; i < inputs.size(); ++i)
      if (inputs[i].parsed && !inputs[i].parsed->isImported && !inputs[i].c && inputs[i].tokens)
      {
        collectScopeRanges(inputs[i].parsed->decls, "", *inputs[i].tokens, symbols, ranges[i]);
        inputOf.emplace(inputs[i].parsed, i);
        if (std::vector<VariantDirective> found = variantDirectives(*inputs[i].tokens, inputs[i].text, ranges[i], scopeNames); !found.empty())
          out.directives[inputs[i].parsed] = std::move(found);
      }
    std::map<size_t, std::vector<char>> unitFiles; // (unitFilesOf, of the inputs asked)
    auto scopesOf = [&](size_t i)
    {
      VariantScopes scopes;
      scopes.ranges = &ranges[i];
      if (auto it = out.directives.find(inputs[i].parsed); it != out.directives.end())
        scopes.directives = &it->second;
      scopes.headerDirectives = &headerDirectives;
      if (auto it = leaked.find(&inputs[i]); it != leaked.end())
        scopes.leaked = &it->second;
      scopes.scopeNames = &scopeNames;
      scopes.usingTargets = &usingTargets;
      if (i < includedInputs.size())
      {
        auto unit = unitFiles.find(i);
        if (unit == unitFiles.end())
          unit = unitFiles.emplace(i, unitFilesOf(i, includedInputs, &readBeforeInEveryUnit)).first;
        scopes.file = uint32_t(i);
        scopes.unitFiles = &unit->second;
        scopes.namespaceNameFiles = &namespaceNameFiles;
      }
      return scopes;
    };
    // An alias's, a typedef's or a member's alternatives as an anonymous variant's of the same types would have them
    // (anonymousVariantKey, where it is declared); "" where they are not found.
    auto declaredKey = [&](const VariantInfo& v) -> std::string
    {
      const Decl* d = v.decl;
      Type* type = d->kind == NodeKind::UsingAliasDecl ? static_cast<const UsingAliasDecl*>(d)->type
                   : d->kind == NodeKind::VariableDecl ? static_cast<const VariableDecl*>(d)->type
                                                       : nullptr;
      auto input = inputOf.find(d->file);
      if (!type || input == inputOf.end())
        return "";
      const ConvertInput& in = inputs[input->second];
      uint32_t variantStart = 0, variantClose = 0;
      std::vector<std::pair<uint32_t, uint32_t>> args = variantArgumentTokens(*in.tokens, in.text, type->token, d->endToken, variantStart, variantClose);
      return args.empty() ? "" : anonymousVariantKey(args, *in.tokens, in.text, scopesOf(input->second), (*in.tokens)[type->token].offset);
    };
    std::map<std::string, size_t> aliases; // the program's aliases and typedefs of variants by their alternatives (declaredKey)
    for (size_t i = 0; i < out.all.size(); ++i)
      if (const Decl* d = out.all[i].decl; d && (d->kind != NodeKind::VariableDecl || (d->flags & DF_Typedef)) && out.all[i].qualified.rfind("::", 0) == 0)
        if (std::string key = declaredKey(out.all[i]); !key.empty())
          aliases.emplace(key, i); // (not a block's, unqualified)
    std::set<std::string> taken; // the global namespace's names, and the unions' there
    if (auto g = scopeNames.find("(global)"); g != scopeNames.end())
      taken = g->second;
    for (const VariantInfo& v : out.all)
      if (v.qualified == "::" + v.unionName)
        taken.insert(v.unionName);
    // The alternatives of the templates' variants (anonymousVariantKey with their parameters). Not where each alternative
    // is a parameter alone (`std::variant<A, B>`), of which every variant of as many would be an instance, or of a pack.
    std::set<std::string> ofTemplates;
    std::map<const ConvertInput*, VariantScan> scans;
    for (const ConvertInput& in : inputs)
    {
      if (!in.parsed || in.parsed->isImported || in.c || !in.tokens || in.text.find("variant") == std::string_view::npos)
        continue;
      VariantScan& scan = scans[&in];
      scanVariantRanges(in.parsed->decls, symbols, out, scan);
      const std::vector<Token>& tk = *in.tokens;
      auto spelled = [&](uint32_t k) { return in.text.substr(tk[k].offset, tk[k].length); };
      for (const auto& [range, names] : scan.templates)
        for (uint32_t k = range.first; k + 3 < range.second; ++k)
        {
          if (spelled(k) != "std" || !tk[k + 1].is(P::ColonColon) || spelled(k + 2) != "variant" || !tk[k + 3].is(P::Less))
            continue;
          std::set<std::string> params;
          for (const auto& [around, more] : scan.templates)
            if (around.first <= k && k < around.second)
              params.insert(more.begin(), more.end());
          uint32_t variantStart = 0, close = 0;
          std::vector<std::pair<uint32_t, uint32_t>> args = variantArgumentTokens(tk, in.text, k, range.second, variantStart, close);
          bool declares = false; // (an alias's, a typedef's or a member's: a union of its own)
          for (auto [from, to] : scan.skipped)
            declares = declares || (from <= k && k < to);
          bool named = false, pack = false, ofParameters = false;
          for (auto [from, to] : args)
          {
            named = named || to - from != 1 || !params.count(std::string(spelled(from)));
            for (uint32_t j = from; j < to; ++j)
            {
              pack = pack || tk[j].is(P::Ellipsis);
              ofParameters = ofParameters || (tk[j].getKind() == TokenKind::Identifier && params.count(std::string(spelled(j))));
            }
          }
          if (variantStart == k && !declares && named && ofParameters && !pack)
            ofTemplates.insert(anonymousVariantKey(args, tk, in.text, scopesOf(size_t(&in - inputs.data())), tk[k].offset, &params));
        }
    }
    for (const ConvertInput& in : inputs)
    {
      if (!in.parsed || in.parsed->isImported || in.c || !in.tokens)
        continue;
      const std::vector<Token>& tk = *in.tokens;
      auto scanned = scans.find(&in);
      if (scanned == scans.end())
        continue; // (no variant)
      const VariantScopes scopes = scopesOf(size_t(&in - inputs.data()));
      VariantScan& scan = scanned->second;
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
        std::string key = anonymousVariantKey(args, tk, in.text, scopes, tk[k].offset);
        if (std::any_of(ofTemplates.begin(), ofTemplates.end(),
                        [&](const std::string& pattern)
                        {
                          std::map<std::string, std::string> bound;
                          return instanceOfVariantKey(pattern, key, bound);
                        }))
        {
          k = close;
          continue;
        }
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
      auto anonymous = out.byKey.find(declaredKey(member));
      if (anonymous == out.byKey.end() || out.all[anonymous->second].decl)
        continue; // (an alias's union is the alias's)
      member.unionName = out.all[anonymous->second].unionName;
      member.qualified = out.all[anonymous->second].qualified;
      member.shared = true;
    }
  }

  bool isFunctionDefinition(FunctionDecl* f) { return f->body != nullptr || (f->flags & (DF_Default | DF_Delete)); }

