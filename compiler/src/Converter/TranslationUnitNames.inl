// TranslationUnitNames.inl: what a source file declares for its translation unit alone, each file's own for the resolver.
// Part of convert.cpp.

// C++ and C compile each source file with the headers that it includes, and no other source file sees what it declares for
// itself:
// - what has internal linkage ([basic.link] 3, 4): a `static` function or variable, an unnamed namespace's members, a constant
//   of C++'s that nothing declares `extern`;
// - what has no linkage, names of the text after it: aliases and typedefs, using-declarations and using-directives, an
//   enumeration without a name;
// - a class, an enumeration, a function or a variable that has external linkage and that no other file declares: two source
//   files may each have a `struct Item` of their own.
// The conversion resolves all files as one program, as kpp does, whose names are every file's. So each of these is marked
// private (Decl::filePrivate, design.md 15) before the resolver indexes the names, and the code of each file finds its own.
// Until 2026-12-29 the first file's was every file's, without a word: of two files with a `struct Item` each, `char code` in one
// and `int code` in the other, `printf("%c", item.code)` wrote a number for the letter, by the other file's type.
// What another file may mean is not marked:
// - what a source file declares before an #include of an input that spells its name, or one of whose own includes does (a
//   header that uses its includer's static function), a using-directive before any;
// - what a source file declares that another file includes, a part of that one's translation unit;
// - what has external linkage, where another file declares the name in the same namespace and does not define it, as a header
//   does, or may: as a friend, as `struct Item` without a declaration, by `extern` in a block, as an argument of a macro at a
//   namespace's scope, or pasted of one by a macro that writes `extern` (`#define DEF_COLOR(id) extern const int id##_color;`).
//   A constant where one of the last three may;
// - a `static` function or variable that a header declares, whose code calls the source file's;
// - operators, which an argument finds in a template's instance of any file.
void markOwnNames(const std::vector<ConvertInput>& inputs, const SymbolTable& symbols)
{
  // (the files by their names alone, which every way to find one ends with: another one of the name costs a mark, no more)
  auto fileName = [](std::string_view path)
  {
    const size_t cut = path.find_last_of("/\\");
    std::string name(path.substr(cut == std::string_view::npos ? 0 : cut + 1));
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(tolower(c)); });
    return name;
  };
  auto readable = [&](size_t k) { return inputs[k].parsed && !inputs[k].parsed->isImported && inputs[k].tokens; };
  std::unordered_map<std::string, std::vector<uint32_t>> files;
  for (size_t k = 0; k < inputs.size(); ++k)
    if (readable(k))
      files[fileName(inputs[k].path.string())].push_back(uint32_t(k));
  struct Include
  {
    uint32_t offset;
    const std::vector<uint32_t>* of;
  };
  std::vector<std::vector<Include>> includes(inputs.size());
  std::vector<char> included(inputs.size());
  for (size_t k = 0; k < inputs.size(); ++k)
  {
    if (!readable(k))
      continue;
    // (from the text: the tokens have no directives)
    const std::string_view text = inputs[k].text;
    constexpr size_t none = std::string_view::npos;
    for (size_t at = text.find("include"); at != none; at = text.find("include", at + 7))
    {
      const size_t hash = at ? text.find_last_not_of(" \t", at - 1) : none;
      const size_t before = hash && hash != none ? text.find_last_not_of(" \t", hash - 1) : none;
      if (hash == none || text[hash] != '#' || (before != none && text[before] != '\n'))
        continue;
      const size_t open = text.find_first_of("<\"\n", at + 7);
      const size_t close = open == none || text[open] == '\n' ? none : text.find_first_of(text[open] == '<' ? ">\n" : "\"\n", open + 1);
      if (close == none || text[close] == '\n')
        continue; // (a macro's)
      if (auto of = files.find(fileName(text.substr(open + 1, close - open - 1))); of != files.end())
      {
        includes[k].push_back({uint32_t(hash), &of->second});
        for (uint32_t f : of->second)
          included[f] = included[f] || f != k;
      }
    }
  }
  auto isUnit = [&](size_t k)
  {
    const std::string extension = inputs[k].path.extension().string();
    return readable(k) && !included[k] && (inputs[k].c ? extension == ".c" : extension == ".cpp" || extension == ".cc" || extension == ".cxx");
  };

  struct Own
  {
    enum Kind : uint8_t { Internal, Constant, External };
    Decl* decl;
    Kind kind;
    uint32_t file;
    std::string key;             // its name with its namespaces', "lib::Item"
    std::string as;              // a function's with its parameters too
    std::vector<uint32_t> names; // what it declares; none: any name may come by it
  };
  std::vector<Own> own;
  // (by symbol: the name of a constant or of something with external linkage, 1, of something before an #include, 2, or of
  // something `static`, 4)
  std::vector<char> wanted(symbols.size());
  std::unordered_set<std::string> declared;       // (Own::key: what a file declares that does not define it)
  std::unordered_set<std::string> declaredStatic; // (Own::as: what a header declares `static`, and does not define)
  std::unordered_set<uint32_t> mayDeclare;        // (what a file may declare, by its name alone)
  auto nameOf = [](const Decl* d) -> const QualifiedName*
  {
    switch (d->kind)
    {
      case NodeKind::FunctionDecl: return &static_cast<const FunctionDecl*>(d)->name;
      case NodeKind::VariableDecl: return &static_cast<const VariableDecl*>(d)->name;
      case NodeKind::ClassDecl: return &static_cast<const ClassDecl*>(d)->name;
      case NodeKind::EnumDecl: return &static_cast<const EnumDecl*>(d)->name;
      default: return nullptr;
    }
  };
  // (the one name that d declares by its declarator or its class key, UINT32_MAX: none, or another scope's, or a specialization)
  auto symbolOf = [&](const Decl* d)
  {
    const QualifiedName* name = nameOf(d);
    return name && name->parts.size() == 1 && !name->global && !name->last().special && !name->last().hasTemplateArgs && !(d->flags & DF_Specialization)
             ? name->last().symbol
             : UINT32_MAX;
  };
  auto addNames = [&](auto& self, const Decl* d, std::vector<uint32_t>& names) -> void
  {
    if (d->kind == NodeKind::NamespaceDecl)
    {
      auto* n = static_cast<const NamespaceDecl*>(d);
      if (n->name == UINT32_MAX && n->nested.empty())
        for (const Decl* m : n->decls)
          self(self, m, names);
      else
        names.push_back(n->nested.empty() ? n->name : n->nested.parts[0].symbol);
      return;
    }
    if (d->kind == NodeKind::UsingAliasDecl)
      names.push_back(static_cast<const UsingAliasDecl*>(d)->name);
    else if (auto* u = static_cast<const UsingNameDecl*>(d); d->kind == NodeKind::UsingNameDecl && !u->isEnum && !u->name.empty())
      names.push_back(u->name.last().symbol);
    else if (uint32_t symbol = symbolOf(d); symbol != UINT32_MAX)
      names.push_back(symbol);
    if (auto* e = static_cast<const EnumDecl*>(d); d->kind == NodeKind::EnumDecl && !e->isClass)
      for (const Decl* v : e->enumerators)
        if (v->kind == NodeKind::EnumeratorDecl)
          names.push_back(static_cast<const EnumeratorDecl*>(v)->name);
  };
  auto isConstant = [](const VariableDecl* v)
  {
    const Type* t = v->type;
    while (t && t->kind == NodeKind::ArrayType)
      t = static_cast<const ArrayType*>(t)->element;
    auto* c = t && t->kind == NodeKind::ConstType ? static_cast<const ConstType*>(t) : nullptr;
    return v->templateParams.empty() && !(v->flags & (DF_Extern | DF_Inline)) && !(c && c->isVolatile) && ((v->flags & DF_Constexpr) || (c && c->isConst));
  };
  // (names that the language or the library looks for, and a program's entry point)
  static const std::set<std::string_view> notOwn = {"swap", "begin", "end", "get", "main", "wmain", "WinMain", "wWinMain", "DllMain"};
  // (an inline namespace's names are those of the namespace around it: by its name, which a later block opens without the word)
  std::unordered_set<uint32_t> inlineNames;
  auto noteInline = [&](auto& self, Span<Decl*> decls) -> void
  {
    for (const Decl* d : decls)
      if (auto* n = static_cast<const NamespaceDecl*>(d); d->kind == NodeKind::NamespaceDecl)
      {
        if (n->isInline && n->name != UINT32_MAX)
          inlineNames.insert(n->name);
        self(self, n->decls);
      }
  };
  for (size_t k = 0; k < inputs.size(); ++k)
    if (readable(k))
      noteInline(noteInline, inputs[k].parsed->decls);
  auto eachIn = [&](auto& self, Span<Decl*> decls, const std::string& path, const std::function<void(Decl*, const std::string&)>& each) -> void
  {
    for (Decl* d : decls)
    {
      auto* n = static_cast<NamespaceDecl*>(d);
      if (d->kind != NodeKind::NamespaceDecl || (n->name == UINT32_MAX && n->nested.empty()))
      {
        each(d, path);
        continue;
      }
      std::string inner = path;
      for (const NamePart& part : n->nested.parts)
        if (!inlineNames.count(part.symbol))
          inner += std::string(symbols.name(part.symbol)) + "::";
      self(self, n->decls, inner, each);
    }
  };

  for (size_t k = 0; k < inputs.size(); ++k)
  {
    if (!isUnit(k))
      continue;
    const bool c = inputs[k].c;
    const size_t first = own.size();
    std::set<std::string> defined;                                   // (with external linkage, a function with its parameters too)
    std::vector<std::pair<std::string, std::string>> notDefined;     // (what it declares: the name, and as in defined)
    std::set<std::string> staticFunctions;                           // (declared `static`: a definition may leave it out)
    eachIn(eachIn, inputs[k].parsed->decls, "", [&](Decl* d, const std::string& path)
    {
      Own o{d, Own::Internal, uint32_t(k), {}, {}, {}};
      addNames(addNames, d, o.names);
      const uint32_t symbol = symbolOf(d);
      o.key = o.as = symbol == UINT32_MAX ? std::string() : path + std::string(symbols.name(symbol));
      if (symbol != UINT32_MAX && d->kind == NodeKind::FunctionDecl)
        o.as += "(" + writtenParameters(static_cast<FunctionDecl*>(d), symbols);
      switch (d->kind)
      {
        case NodeKind::NamespaceDecl: break; // (unnamed)
        case NodeKind::UsingAliasDecl: case NodeKind::UsingDirectiveDecl: break;
        case NodeKind::UsingNameDecl:
          if (o.names.size() == 1 && o.names[0] == UINT32_MAX)
            return; // (an operator's)
          break;
        case NodeKind::EnumDecl:
          if (static_cast<EnumDecl*>(d)->name.empty())
            break;
          [[fallthrough]];
        case NodeKind::ClassDecl:
        {
          if (symbol == UINT32_MAX)
            return;
          const bool definition = d->kind == NodeKind::EnumDecl ? static_cast<EnumDecl*>(d)->isDefinition : static_cast<ClassDecl*>(d)->isDefinition;
          definition ? void(defined.insert(o.as)) : notDefined.push_back({o.key, o.as});
          o.kind = Own::External;
          break;
        }
        case NodeKind::VariableDecl:
          if (symbol == UINT32_MAX)
            return;
          if (d->flags & (DF_Typedef | DF_Static))
            break;
          if (!c && isConstant(static_cast<VariableDecl*>(d)))
            o.kind = Own::Constant;
          else if (d->flags & (DF_Extern | DF_ExternC))
            return void(declared.insert(o.key));
          else
          {
            defined.insert(o.as);
            o.kind = Own::External;
          }
          break;
        case NodeKind::FunctionDecl:
          if (symbol == UINT32_MAX)
            return;
          if (d->flags & DF_Static)
          {
            staticFunctions.insert(o.as);
            break;
          }
          if (staticFunctions.count(o.as))
            break;
          if (d->flags & DF_ExternC || notOwn.count(symbols.name(symbol)))
            return void(declared.insert(o.key));
          static_cast<FunctionDecl*>(d)->body ? void(defined.insert(o.as)) : notDefined.push_back({o.key, o.as});
          o.kind = Own::External;
          break;
        default: return;
      }
      own.push_back(std::move(o));
    });
    for (const auto& [name, as] : notDefined)
      if (!defined.count(as))
        declared.insert(name);
    // (what it includes after them)
    const uint32_t last = includes[k].empty() ? 0 : includes[k].back().offset;
    for (size_t i = first; i < own.size(); ++i)
    {
      const bool before = (*inputs[k].tokens)[own[i].decl->token].offset < last;
      for (uint32_t symbol : own[i].names)
        if (symbol < wanted.size())
          wanted[symbol] = char(wanted[symbol] | (before ? 2 : 0));
      if (own[i].kind != Own::Internal || !own[i].as.empty())
        wanted[own[i].names[0]] = char(wanted[own[i].names[0]] | (own[i].kind == Own::Internal ? 4 : 1));
    }
  }
  if (own.empty())
    return;

  // What the other files declare of these names, or may.
  std::unordered_map<uint32_t, std::vector<uint32_t>> spelledIn; // (by symbol, of what stands before an #include)
  std::vector<std::unordered_set<uint32_t>> definedIn(inputs.size()); // (what a source file has of its own; a header's classes)
  for (const Own& o : own)
    definedIn[o.file].insert(o.names.begin(), o.names.end());
  for (size_t k = 0; k < inputs.size(); ++k)
  {
    if (!readable(k))
      continue;
    // (a header's: what it defines is another thing than what a source file does, which then does not include it)
    if (!isUnit(k))
      eachIn(eachIn, inputs[k].parsed->decls, "", [&](Decl* d, const std::string& path)
      {
        const uint32_t symbol = symbolOf(d);
        if (symbol >= wanted.size() || !(wanted[symbol] & (1 | 4)))
          return;
        const std::string name = path + std::string(symbols.name(symbol));
        const bool isStatic = (d->flags & DF_Static) != 0;
        if (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl)
        {
          if (d->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(d)->isDefinition : static_cast<EnumDecl*>(d)->isDefinition)
            definedIn[k].insert(symbol);
          else
            declared.insert(name);
        }
        else if (d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef))
          (isStatic ? declaredStatic : declared).insert(name);
        else if (d->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(d)->body)
          isStatic ? void(declaredStatic.insert(name + "(" + writtenParameters(static_cast<FunctionDecl*>(d), symbols))) : void(declared.insert(name));
      });
    const std::vector<Token>& tokens = *inputs[k].tokens;
    // (a namespace's or a linkage block's `{`)
    auto opensSpace = [&](size_t i)
    {
      while (i > 0 && (tokens[i - 1].getKind() == TokenKind::Identifier || tokens[i - 1].is(P::ColonColon) || tokens[i - 1].is(Kw::inline_)))
        --i;
      return i > 0 && (tokens[i - 1].is(Kw::namespace_) || (i > 1 && tokens[i - 1].getKind() == TokenKind::String && tokens[i - 2].is(Kw::extern_)));
    };
    size_t code = 0;              // the braces open that are none of these
    size_t parentheses = 0;       // open outside them
    bool isFriend = false, isExtern = false; // (in such a declaration, to its `;` or `{`)
    for (size_t i = 0; i < tokens.size(); ++i)
    {
      const Token& t = tokens[i];
      if (t.is(P::LBrace))
      {
        code += code || !opensSpace(i);
        isFriend = isExtern = false;
      }
      else if (t.is(P::RBrace))
        code -= code > 0;
      else if (t.is(P::Semi))
      {
        isFriend = isExtern = false;
        parentheses = code ? parentheses : 0;
      }
      else if (t.is(P::LParen))
        parentheses += code == 0;
      else if (t.is(P::RParen))
        parentheses -= code == 0 && parentheses > 0;
      else if (t.is(Kw::friend_))
        isFriend = true;
      else if (t.is(Kw::extern_))
        isExtern = true;
      if (t.getKind() != TokenKind::Identifier || t.id >= wanted.size() || !wanted[t.id])
        continue;
      if (wanted[t.id] & 2)
        if (std::vector<uint32_t>& in = spelledIn[t.id]; in.empty() || in.back() != k)
          in.push_back(uint32_t(k));
      if (!(wanted[t.id] & 1) || i == 0)
        continue;
      const Token& before = tokens[i - 1];
      const Token* after = i + 1 < tokens.size() ? &tokens[i + 1] : nullptr;
      // (the type of an `extern` declaration is no name that it declares)
      const bool isType = after && (after->getKind() == TokenKind::Identifier || after->is(P::Star) || after->is(P::Amp) || after->is(P::ColonColon) ||
                                    after->is(P::Less) || after->is(Kw::const_));
      // (`struct Item* next;`; a definition or a declaration of the class is where it stands: a namespace's, above, or a class's or a
      // block's own, but in C, whose structs have no names of their own in them)
      const bool elaborated = (before.is(Kw::struct_) || before.is(Kw::class_) || before.is(Kw::union_) || before.is(Kw::enum_)) &&
                              ((inputs[k].c && code) || !after || !(after->is(P::Semi) || after->is(P::LBrace) || after->is(P::Colon)));
      const bool argument = code == 0 && parentheses > 0 && (before.is(P::LParen) || before.is(P::Comma));
      if ((isExtern && !isType) || ((isFriend || elaborated || argument) && !definedIn[k].count(t.id)))
        mayDeclare.insert(t.id);
    }
  }

  // The texts that a macro which writes `extern`, or names one that does, pastes before or after its argument: a name with one of them is
  // declared where the macro is used, `DEF_COLOR(red)`, `COLOR_LIST(DEF_COLOR)`, and is no word of any file there.
  std::set<std::string_view> pastedBefore, pastedAfter;
  {
    auto isWord = [](char c) { return isalnum((unsigned char)c) || c == '_'; };
    struct Macro
    {
      std::string_view name, parameters, body;
      bool declares = false;
    };
    std::vector<Macro> macros;
    std::unordered_set<std::string_view> declaring; // (the names of those that do)
    auto eachWord = [&](std::string_view text, const auto& each)
    {
      for (size_t at = 0; at < text.size();)
      {
        const size_t begin = at;
        while (at < text.size() && isWord(text[at]))
          ++at;
        if (at > begin)
          each(text.substr(begin, at - begin));
        else
          ++at;
      }
    };
    for (size_t k = 0; k < inputs.size(); ++k)
    {
      if (!readable(k))
        continue;
      const std::string_view text = inputs[k].text;
      constexpr size_t none = std::string_view::npos;
      for (size_t at = text.find("define"); at != none; at = text.find("define", at + 6))
      {
        const size_t hash = at ? text.find_last_not_of(" \t", at - 1) : none;
        size_t name = at + 6;
        while (name < text.size() && (text[name] == ' ' || text[name] == '\t'))
          ++name;
        size_t open = name;
        while (open < text.size() && isWord(text[open]))
          ++open;
        if (hash == none || text[hash] != '#' || name == at + 6 || open == name || open == text.size() || text[open] != '(')
          continue; // (one without parameters pastes no argument)
        const size_t close = text.find(')', open);
        size_t end = close;
        while (end < text.size() && (text[end] != '\n' || text[end - 1] == '\\' || (text[end - 1] == '\r' && text[end - 2] == '\\')))
          ++end;
        if (close != none)
          macros.push_back({text.substr(name, open - name), text.substr(open, close - open), text.substr(close + 1, end - close - 1)});
      }
    }
    for (bool more = true; more;)
    {
      more = false;
      for (Macro& m : macros)
        if (!m.declares)
        {
          eachWord(m.body, [&](std::string_view word) { m.declares = m.declares || word == "extern" || declaring.count(word); });
          more = (m.declares && declaring.insert(m.name).second) || more;
        }
    }
    for (const Macro& m : macros)
      for (size_t at = m.declares ? m.body.find("##") : std::string_view::npos; at != std::string_view::npos; at = m.body.find("##", at + 2))
      {
        auto note = [&](size_t begin, size_t end, std::set<std::string_view>& pasted)
        {
          const std::string_view word = m.body.substr(begin, end - begin);
          bool parameter = word.empty() || word == "__VA_ARGS__";
          eachWord(m.parameters, [&](std::string_view p) { parameter = parameter || p == word; });
          if (!parameter)
            pasted.insert(word);
        };
        size_t before = at, after = at + 2;
        while (before > 0 && isspace((unsigned char)m.body[before - 1]))
          --before;
        size_t begin = before;
        while (begin > 0 && isWord(m.body[begin - 1]))
          --begin;
        while (after < m.body.size() && isspace((unsigned char)m.body[after]))
          ++after;
        size_t end = after;
        while (end < m.body.size() && isWord(m.body[end]))
          ++end;
        // (not the declaration's type, `extern F##id Default##id;`)
        const size_t next = m.body.find_first_not_of(" \t\r\n\\", end);
        if (next != std::string_view::npos && (isWord(m.body[next]) || strchr("*&:<", m.body[next])))
          continue;
        note(begin, before, pastedBefore);
        note(after, end, pastedAfter);
      }
  }
  auto mayBePasted = [&](std::string_view name)
  {
    return std::any_of(pastedBefore.begin(), pastedBefore.end(), [&](std::string_view p) { return name.size() > p.size() && name.starts_with(p); }) ||
           std::any_of(pastedAfter.begin(), pastedAfter.end(), [&](std::string_view p) { return name.size() > p.size() && name.ends_with(p); });
  };

  std::vector<uint32_t> reached(inputs.size(), UINT32_MAX); // (the source file whose later includes got there last)
  std::set<std::pair<uint32_t, std::string>> notMarked;     // (Own::as of a file's)
  std::vector<char> marked(inputs.size());
  for (size_t i = 0; i < own.size();)
  {
    const uint32_t k = own[i].file;
    const std::vector<Token>& tokens = *inputs[k].tokens;
    auto offsetOf = [&](const Own& o) { return tokens[o.decl->token].offset; };
    size_t end = i;
    while (end < own.size() && own[end].file == k)
      ++end;
    const uint32_t last = includes[k].empty() ? 0 : includes[k].back().offset;
    if (offsetOf(own[i]) < last)
    {
      std::vector<uint32_t> next;
      for (const Include& include : includes[k])
        if (include.offset > offsetOf(own[i]))
          next.insert(next.end(), include.of->begin(), include.of->end());
      while (!next.empty())
      {
        const uint32_t f = next.back();
        next.pop_back();
        if (f != k && std::exchange(reached[f], k) != k)
          for (const Include& include : includes[f])
            next.insert(next.end(), include.of->begin(), include.of->end());
      }
    }
    auto isOwn = [&](const Own& o)
    {
      if (o.kind != Own::Internal && (mayDeclare.count(o.names[0]) || (o.decl->kind == NodeKind::VariableDecl && mayBePasted(symbols.name(o.names[0])))))
        return false;
      if (o.kind == Own::External ? declared.count(o.key) : !o.as.empty() && declaredStatic.count(o.as))
        return false;
      if (offsetOf(o) >= last)
        return true;
      return !o.names.empty() && std::none_of(o.names.begin(), o.names.end(), [&](uint32_t symbol)
      {
        auto in = spelledIn.find(symbol);
        return in != spelledIn.end() && std::any_of(in->second.begin(), in->second.end(), [&](uint32_t f) { return reached[f] == k; });
      });
    };
    // (all declarations of one thing or none: a function's and its definition, `typedef struct Item { ... } Item;` as its struct)
    for (size_t o = i; o < end; ++o)
      if (!own[o].as.empty() && !isOwn(own[o]))
        notMarked.insert({k, own[o].as});
    for (; i < end; ++i)
      if (own[i].as.empty() ? isOwn(own[i]) : !notMarked.count({k, own[i].as}))
        marked[k] = own[i].decl->filePrivate = true;
  }
  for (size_t k = 0; k < inputs.size(); ++k)
    if (marked[k])
      privateTemplatesOwnTheirSpecializations(*inputs[k].parsed);
}
