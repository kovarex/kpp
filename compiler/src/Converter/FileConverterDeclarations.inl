// FileConverterDeclarations.inl: FileConverter's members: declarations: classes, functions, variables, variants, std types.
// Part of convert.cpp, included in struct FileConverter's body in Converter/FileConverter.hpp (a file of its own since 2026-11-05, moved without a change).

    static bool isDefinition(FunctionDecl* f) { return f->body != nullptr || (f->flags & (DF_Default | DF_Delete)); }

    // Whether a hand-written override replaces this namespace-scope definition.
    bool overridden(Decl* d, const std::string& prefix)
    {
      if (!overrides)
        return false;
      if (d->kind == NodeKind::FunctionDecl)
      {
        auto* f = static_cast<FunctionDecl*>(d);
        if (!isFunctionDefinition(f))
          return false;
        std::string q = prefix + nameText(f->name, symbols);
        std::string resolved = global.qualifiedName(f); // the namespace the resolver put it in
        size_t cut = resolved.rfind("::");
        std::string alt = (cut == std::string::npos ? std::string() : resolved.substr(0, cut + 2)) + nameText(f->name, symbols);
        for (const std::string& key : {q, alt})
          if (overrides->functions.count(key + "/" + std::to_string(f->params.size())) || overrides->functions.count(key + "/*"))
          {
            replacedFunctions.insert(key);
            return true;
          }
        for (const std::string& c : overrides->classes)
          if (q.size() > c.size() + 2 && q.compare(0, c.size(), c) == 0 && q.compare(c.size(), 2, "::") == 0)
            return true; // a member of a replaced class, defined out of line
        return false;
      }
      if (d->kind == NodeKind::ClassDecl)
      {
        auto* c = static_cast<ClassDecl*>(d);
        return c->isDefinition && !c->name.empty() && overrides->classes.count(prefix + nameText(c->name, symbols));
      }
      if (d->kind == NodeKind::VariableDecl)
      {
        std::string q = prefix + nameText(static_cast<VariableDecl*>(d)->name, symbols);
        if (!overrides->variables.count(q))
          return false;
        replacedVariables.insert(q);
        return true;
      }
      return false;
    }

    // The declaration of d, a function's through its type's alias (functionDeclaredByType), to its `;`, once for the
    // names it declares when each is such a function (SDL3's `static k_handler_fn k_self, k_fn, ...;`); one beside
    // another kind of name stays, a todo. (removeDecl took the name alone: the `;` stayed, and C's `private` with it.)
    std::set<uint32_t> removedTypeDeclarations;
    void removeFunctionsDeclaredByType(Decl* d, Span<Decl*> decls)
    {
      uint32_t start = declStart(d);
      if (removedTypeDeclarations.count(start))
        return;
      uint32_t semi = d->token;
      for (int depth = 0; semi < toks.size(); ++semi)
        if (toks[semi].is(P::LParen) || toks[semi].is(P::LBrace) || toks[semi].is(P::LBracket))
          ++depth;
        else if (toks[semi].is(P::RParen) || toks[semi].is(P::RBrace) || toks[semi].is(P::RBracket))
          --depth;
        else if (depth == 0 && toks[semi].is(P::Semi))
          break;
      if (semi >= toks.size())
        return;
      for (Decl* other : decls)
        if (other != d && other->token > d->token && other->token < semi && !functionDeclaredByType(other, decls))
        {
          todo(toks[d->token].offset,
               "a declaration of functions through their type's alias beside another name: written as it was");
          return;
        }
      removedTypeDeclarations.insert(start);
      remove(start, lineEndAfter(endOffset(semi)) - start);
      removeAttributesBefore(start);
    }

    // Whether d declares a function through a function type's alias (`typedef void AesFunc(const uint8* Key);`
    // then `static AesFunc AesEncryptSW;`, which C++ reads as a function's declaration, not a variable's)
    // that one of decls defines with a body, or, for a declaration with external linkage, that any converted file
    // defines (definedFunctions: OpenTTD's airport_cmd.h declares `CommandCallback CcBuildAirport;`, airport_gui.cpp
    // defines it). C++ declares no variable of a function's name in the function's scope, so beside the function's
    // definition in decls the declaration is the function's also through a type the converter does not see through
    // (vehicle_gui.cpp's `static BaseVehicleListWindow::VehicleIndividualSortFunction VehicleNumberSorter;`: an alias of
    // a class template's member alias, GUIList's SortFunction, which is a std::conditional_t of two function types).
    bool functionDeclaredByType(Decl* d, Span<Decl*> decls)
    {
      if (d->kind != NodeKind::VariableDecl || (d->flags & (DF_Typedef | DF_ExternC)))
        return false;
      auto* v = static_cast<VariableDecl*>(d);
      if (v->init || v->name.parts.size() != 1 || v->name.last().symbol == UINT32_MAX)
        return false;
      Type* t = v->type;
      for (int depth = 0; t && t->kind == NodeKind::NamedType && depth < 8; ++depth)
      {
        Decl* alias = static_cast<NamedType*>(t)->resolved;
        if (!alias)
          break; // (a type the converter does not see through)
        if (alias->kind == NodeKind::UsingAliasDecl)
          t = static_cast<UsingAliasDecl*>(alias)->type;
        else if (alias->kind == NodeKind::VariableDecl && (alias->flags & DF_Typedef))
          t = static_cast<VariableDecl*>(alias)->type;
        else
          return false; // a class, an enum, a template's parameter
      }
      bool functionType = t && t->kind == NodeKind::FunctionType;
      if (!functionType && (!t || t->kind != NodeKind::NamedType))
        return false;
      // (in C the name may be a macro of the file whose body is the names, each such a function: SDL3's `static
      // k_handler_fn K_HANDLERS;`, K_HANDLERS `k_self, k_fn, ...`, which the conversion wrote out there)
      std::vector<std::string> names{std::string(symbols.name(v->name.last().symbol))};
      if (const std::string* body = in.c && d->token < toks.size() ? cOwnObjectAt(names[0], toks[d->token].offset) : nullptr)
      {
        std::string expanded = cExpandedObject(*body, toks[d->token].offset);
        names.clear();
        for (size_t a = 0; a <= expanded.size();)
        {
          size_t b = std::min(expanded.find(',', a), expanded.size());
          std::string name = expanded.substr(a, b - a);
          name.erase(0, std::min(name.find_first_not_of(" \t\r\n"), name.size()));
          name.erase(name.find_last_not_of(" \t\r\n") + 1);
          if (name.empty() || isdigit((unsigned char)name[0]) || !std::all_of(name.begin(), name.end(), isIdentChar))
            return false;
          names.push_back(name);
          a = b + 1;
        }
      }
      bool here = true; // (each name a function this file's scope defines)
      for (const std::string& name : names)
      {
        bool defined = false;
        for (Decl* other : decls)
          if (other->kind == NodeKind::FunctionDecl)
          {
            auto* f = static_cast<FunctionDecl*>(other);
            if (f->body && f->name.parts.size() == 1 && f->name.last().symbol != UINT32_MAX &&
                symbols.name(f->name.last().symbol) == name)
              defined = true;
          }
        here = here && defined;
      }
      if (here)
        return true;
      // (C: through an alias of a function type that the converter sees, a function's declaration wherever the function is
      // defined, as C has no object of a function type: OpenSSL's provider_predefined.c `OSSL_provider_init_fn
      // ossl_legacy_provider_init;`, which legacyprov.c defines as `int OSSL_provider_init(...)` under its `#define
      // OSSL_provider_init ossl_legacy_provider_init`, a name the parse does not see, was a variable, "declared twice". A
      // function the program defines nowhere has no use either, or C's link fails: kpp's says "not declared".)
      if (in.c && functionType && names.size() == 1)
        return true;
      // (or the one name of a function another file defines at a named namespace's scope with external linkage; in C also
      // through a type the converter does not see, a macro's typedef: OpenSSL's core_dispatch.h makes its function types
      // with OSSL_CORE_MAKE_FUNC, and provider_core.c declares `OSSL_FUNC_BIO_new_file_fn ossl_core_bio_new_file;`, which
      // ossl_core_bio.c defines. A C program that links has no object of a function's name, so the type is a function's.)
      if (names.size() != 1 || !(functionType || in.c) || (d->flags & DF_Static) || !definedFunctions)
        return false;
      for (Decl* p = d->parent; p; p = p->parent)
        if (p->kind == NodeKind::NamespaceDecl && static_cast<NamespaceDecl*>(p)->name == UINT32_MAX)
          return false; // (an anonymous namespace's: its file's own)
      return definedFunctions->count(global.qualifiedName(d)) != 0;
    }

    // The name a C++ source file's using-declaration at the global namespace's scope or in a named namespace's block
    // declares, which the file keeps to itself (convertDecls): none for std's (the token pass removes them, and those of
    // another namespace's `using std::NAME;`), an operator's or an enumeration's.
    std::string privateUsingName(const UsingNameDecl* u) const
    {
      const QualifiedName& name = u->name;
      size_t first = !name.parts.empty() && name.parts[0].symbol == UINT32_MAX ? 1 : 0; // (after a leading `::`)
      if (u->isEnum || u->isPack || name.parts.size() < first + 2 || name.parts[first].symbol == UINT32_MAX ||
          symbols.name(name.parts[first].symbol) == "std" || name.last().special != 0 || name.last().symbol == UINT32_MAX ||
          stdNameOfUsing(u->token) != UINT32_MAX)
        return {};
      return std::string(symbols.name(name.last().symbol));
    }

    void convertDecls(Span<Decl*> decls, bool namespaceScope, const std::string& prefix = "")
    {
      if (!in.c)
        for (Decl* d : decls)
        {
          size_t formatIndex = 0, least = 0;
          if (isFormatFunction(d))
            convertFormatFunction(static_cast<FunctionDecl*>(d));
          else if (fmtFormatFunctionShape(d, symbols, formatIndex, least))
            convertFmtFormatFunction(static_cast<FunctionDecl*>(d), formatIndex);
        }
      // (a named namespace's block, the innermost namespace around the declarations named: its prefix "a::b::"; one of
      // an unnamed namespace ends "::::"; and an unnamed namespace's declarations whose braces went, cUnwrapAnonymousNamespace:
      // at the global namespace's scope "::", in a named namespace's block that one's "a::::"; a named namespace's in
      // it is "a::::b::", its declarations the file's own too)
      bool namedNamespace = namespaceScope && !prefix.empty() && prefix != "::" && !prefix.ends_with("::::");
      bool unwrapped = namespaceScope && !unwrappedPrefix.empty() && (prefix == unwrappedPrefix || (namedNamespace && prefix.starts_with(unwrappedPrefix)));
      size_t position = 0;
      for (Decl* d : decls)
      {
        size_t index = position++;
        if (namespaceScope && prefix.empty() && redeclaresScopedName(d))
        {
          // (ZipPackage.hpp's `struct unz_file_info64_s;` and `using unz_file_info64 = ...;`, written
          // so as not to include unzip.h: they declare minizip's own, now minizip::unz_file_info64)
          removeDecl(d);
          counts.add("forward declarations and aliases of a scoped library's names removed (the library's)");
          continue;
        }
        if (namespaceScope && overridden(d, prefix))
        {
          removeDefinition(d);
          counts.add("replaced by the override file");
          continue;
        }
        if (repeatsDoubles(d, decls))
        {
          removeDecl(d);
          counts.add("declarations for long double beside double's removed (one type in kpp)");
          continue;
        }
        if (kppNumberSelfAlias(d, symbols))
        {
          // `typedef uint8_t u8;` (Monocypher's): kpp's u8 is built in, and nothing may declare it (design.md 13)
          removeDecl(d);
          counts.add("aliases of a kpp number type by its own name removed (`typedef uint8_t u8;`)");
          continue;
        }
        if (d == fmtEnumerationsFormatter && d->endToken > d->token && d->endToken <= toks.size())
        {
          // `template <typename E, typename Char> requires std::is_enum_v<E> struct fmt::formatter<E, Char> : ...`
          // (OpenTTD's core/format.hpp), which writes an enumeration as its underlying type's value: what a field of a
          // value whose type the fmt rewrite does not know calls (fmtPiece), an enumeration's number. A value of a concept
          // whose formatter writes a member function's value (fmtTextConcepts: ConvertibleThroughBase's base()) is the
          // fmtText of that value, as {fmt} wrote it through the formatter of its type: a number, which a field's
          // presentation takes (`{:02x}` is std::hex(fmtText(value), 2): until 2026-12-03 the value as it is, a class).
          uint32_t start = declStart(d);
          uint32_t last = d->endToken < toks.size() && toks[d->endToken].is(P::Semi) ? d->endToken : d->endToken - 1; // (its `;`)
          std::string text = "// {fmt}'s formatter of every enumeration: a field of a value whose type the conversion did not know is\n"
                             "// fmtText(value), an enumeration's number, as the formatter wrote it, any other value as it is.\n";
          std::string others;
          if (fmtTextConcepts)
            for (const auto& [name, member] : *fmtTextConcepts)
            {
              text += "// (a value of " + name + ": the fmtText of its " + member + "(), as its formatter wrote it)\n";
              others += " && !" + name + "<T>";
            }
          text += "template <typename T> requires (std::isEnum<T>)\n"
                  "std::UnderlyingType<T> fmtText(T value) { return static_cast<std::UnderlyingType<T>>(value); }\n";
          if (fmtTextConcepts)
            for (const auto& [name, member] : *fmtTextConcepts)
              text += "template <typename T> requires (!std::isEnum<T> && " + name + "<T>)\n"
                      "auto fmtText(const T &value) { return fmtText(value." + member + "()); }\n";
          text += "template <typename T> requires (!std::isEnum<T>" + others + ")\n"
                  "const T &fmtText(const T &value) { return value; }";
          replace(start, endOffset(last) - start, text);
          counts.add("{fmt}'s formatter of every enumeration written fmtText, which a field of a value of unknown type calls");
          continue;
        }
        if (fmtFormatters && fmtFormatters->count(d))
        {
          // `struct fmt::formatter<T, Char> : fmt::formatter<typename T::BaseType> { ... };` (OpenTTD's core/format.hpp):
          // the types it formats have its text as their appendTo (fmtTextMembers), an enumeration's field the rewrite's
          // number (fmtKindOf)
          removeDecl(d);
          counts.add("{fmt} formatters of the program's types removed (each type's appendTo writes its text; an enumeration's field, its number)");
          continue;
        }
        if ((d->flags & DF_Friend) && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::FunctionDecl))
        {
          // kpp keeps friend (design.md "struct and class", kovarex 2026-11-01): a friend class or
          // function as the C++ declares it, and a hidden friend, defined in its class, as C++ has it
          // (found by argument-dependent lookup, through a nested enum or class too).
          bool hidden = d->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(d)->body;
          counts.add(hidden ? "hidden friends kept" : "friend declarations kept");
          if (!hidden)
            continue;
        }
        if (d->kind == NodeKind::DeductionGuideDecl)
        {
          // kpp deduces a class's arguments by its guides as C++ does (design.md, class template argument deduction): kept
          // as written, its types renamed as any. (Until 2026-11-30 removed, so `Text t("hi")` beside
          // `Text(const char*) -> Text<std::string>;` was a Text<const char*>, silently, and Unreal's
          // `TStringView(CharRangeType&&) -> TStringView<TElementType_T<CharRangeType>>` deduced no view of a range.)
          counts.add("deduction guides kept");
          continue;
        }
        if (namespaceScope && functionDeclaredByType(d, decls))
        {
          // `static AesFunc AesEncryptSW;` (a typedef of a function type): a function's forward declaration,
          // defined further on (AES.cpp) or in another file, which goes as one written with its parameters does
          removeFunctionsDeclaredByType(d, decls);
          counts.add("forward declarations removed");
          continue;
        }
        // C++: a source file's names of its own, a `static` at the global namespace's scope or a named namespace's and
        // what an anonymous namespace there declares, are `private` (design.md 15: a file's names; not in a header,
        // which other files include). (Until 2026-12-13 not in a named namespace, where private was no kpp: its
        // `static` went, and the name was the program's, "defined twice" beside another file's: 1,081 of Blender's
        // functions, 173 `static CLG_LogRef LOG`s.) One that a header only this file includes names stays global, its
        // `static` gone (headerSharedNames), and so does a function that a header's template finds by an argument
        // (foundByArgument).
        // (a `static` that a macro writes too: stb_truetype's STBTT_DEF, staticByMacro)
        // An operator function too, which has no name of its own: a candidate for its file's operators only, as C++
        // has it in its translation unit only (until 2026-12-02 its `static` stayed, which kpp's top level does not
        // take, so it was global: OpenTTD's script_priorityqueue.cpp's `static bool operator==(const
        // ScriptPriorityQueue::PriorityItem &lhs, const HSQOBJECT &rhs)` was a candidate for window.cpp's `WindowNumber
        // == WindowNumber`, through WindowNumber's conversion template, and made it ambiguous).
        // (Not an operator in a named namespace, which kpp keeps from private: its `static` goes, and it is the program's.)
        bool operatorFunction = d->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(d)->name.empty() &&
                                static_cast<FunctionDecl*>(d)->name.last().special == 2;
        if (!in.c && namespaceScope && !isHeader() && ((d->flags & DF_Static) || staticByMacro(d)) &&
            (prefix.empty() || (namedNamespace && !operatorFunction)) &&
            (d->kind == NodeKind::VariableDecl || d->kind == NodeKind::FunctionDecl) && (cDeclName(d).size() || operatorFunction) &&
            !(d->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(d)->name.parts.size() > 1))
        {
          if (!operatorFunction && (headerSharedNames.count(cDeclName(d)) || (foundByArgument && foundByArgument->count(d))))
            writeShared(d);
          else
            writePrivate(d, &decls, index);
        }
        // (and a function beside it of the same name that no other file names, which C++ overloads with it, privateOverloads)
        else if (!in.c && namespaceScope && !isHeader() && prefix.empty() && d->kind == NodeKind::FunctionDecl &&
                 static_cast<FunctionDecl*>(d)->body && static_cast<FunctionDecl*>(d)->name.parts.size() == 1 &&
                 privateOverloads.count(cDeclName(d)) && !definedOutOfItsBlock(d, nullptr))
        {
          writePrivate(d, &decls, index);
          counts.add("C++ functions overloading a private one of their file written private");
        }
        if (!in.c && namespaceScope && !isHeader() && unwrapped &&
            (d->kind == NodeKind::FunctionDecl || d->kind == NodeKind::VariableDecl || d->kind == NodeKind::ClassDecl ||
             d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl) &&
            !(d->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(d)->name.parts.size() > 1) &&
            !(prefix != "::" && operatorFunction))
        {
          auto* alias = static_cast<UsingAliasDecl*>(d);
          std::string name = d->kind != NodeKind::UsingAliasDecl ? cDeclName(d)
                             : alias->name != UINT32_MAX     ? std::string(symbols.name(alias->name))
                                                             : std::string();
          if (!name.empty() && headerSharedNames.count(name))
            writeShared(d);
          else
            writePrivate(d);
        }
        // (and a class or enumeration of its own another source file defines too, of its name in its namespace, or one of
        // whose enumerators another file declares, or one that hides another file's name, ownTypes; not one a typedef declares, `typedef struct Head { ... } Head;`,
        // whose alias the file's name renames, and the class with it: fileAliasRenames)
        else if (!in.c && namespaceScope && !isHeader() && ownTypes && ownTypes->count(d) && !declaredByTypedef(d))
        {
          writePrivate(d);
          counts.add("C++ classes and enumerations whose name, or an enumerator, another file has too written private");
        }
        // (and a function of its own, which no other file declares, whose name another file spells, ownFunctions)
        else if (!in.c && namespaceScope && !isHeader() && ownFunctions && ownFunctions->count(d))
        {
          writePrivate(d, &decls, index);
          counts.add("C++ functions of a source file that no other file declares, whose name another spells, written private");
        }
        // (and a constant of its own, which has internal linkage without `static`, whose name another file spells, ownConstants)
        else if (!in.c && namespaceScope && !isHeader() && ownConstants && ownConstants->count(d))
        {
          writePrivate(d, &decls, index);
          counts.add("C++ constants of a source file another file names too written private");
        }
        // A source file's using-declaration there (`using libmv::Marker;`) holds in its translation unit only, as its
        // own names do; kpp's top-level one is the program's, and clashed with another file's of the name: private too
        // (Blender's libmv: intern/autotrack.cc's `using mv::Marker;` beside intern/reconstruction.cc's `using
        // libmv::Marker;`, freestyle's `using blender::float3;` beside intern/sky's `struct float3`, frame_accessor.cc's
        // `using mv::Region;` in an anonymous namespace beside X11's Region). Not std's, which the token pass removes,
        // nor an operator's or an enumeration's, which stay the program's. A header's at file scope is private too, and
        // the files that read the header get it as their own (fileScopeUsings: the token pass writes it at their start).
        // One in a named namespace's block of a source file as well (until 2026-12-22 the program's: Blender's
        // grease_pencil_io_import_svg.cc says `using bke::greasepencil::Layer;` in namespace blender, and the Layer of
        // anim_channels_edit.cc's `using namespace blender::animrig;` was that one).
        if (!in.c && namespaceScope && (!isHeader() || prefix.empty()) && (prefix.empty() || unwrapped || namedNamespace) &&
            d->kind == NodeKind::UsingNameDecl && !(d->flags & DF_ExternC))
          if (std::string name = privateUsingName(static_cast<UsingNameDecl*>(d)); !name.empty())
          {
            if (headerSharedNames.count(name))
              writeShared(d);
            else
            {
              writePrivate(d);
              counts.add(isHeader() ? "C++ using-declarations of a header at file scope written private, and in the files that read it"
                                    : "C++ using-declarations of a source file written private");
            }
          }
        bool sharedStatic = in.c && namespaceScope && cSharedStatics && cSharedStatics->count(cDeclName(d)); // (vorbisenc.c's _map_nominal)
        if (namespaceScope && (d->flags & DF_Static) && (d->kind == NodeKind::VariableDecl || d->kind == NodeKind::FunctionDecl) &&
            ((isHeader() && !cGivenHeader) || sharedStatic))
        {
          // `static` at namespace scope in a header gives every C++ file that includes it a copy
          // of its own; in kpp a header and its source are one file and a `static` name stays in
          // it, so the other files would not find it (EMPTY_CARGO_STATION_ID): the `static` goes.
          // (Not in a C header given alone: it is the implementation's one file, and its statics
          // are its own, stb_truetype.h's fallback stbrp_init_target and stbrp_pack_rects beside
          // the game's stb_rect_pack.)
          uint32_t start = declStart(d);
          uint32_t first = declFirstToken(d);
          while (first > 0 && toks[first - 1].offset >= start)
            --first;
          for (uint32_t k = first; k < toks.size(); ++k)
          {
            if (toks[k].is(P::LParen) || toks[k].is(P::Assign) || toks[k].is(P::LBrace) || toks[k].is(P::Semi))
              break;
            if (toks[k].is(Kw::static_))
            {
              uint32_t end = endOffset(k);
              while (end < text.size() && (text[end] == ' ' || text[end] == '\t'))
                ++end;
              remove(toks[k].offset, end - toks[k].offset);
              counts.add(sharedStatic ? "C statics a header the file includes names, the program's (static dropped)" : "static dropped from a header declaration");
              break;
            }
          }
        }
        if (isGenericVariantCode(d))
        {
          // Code for any std::variant<T...> (index recursion over variant_size_v): a std::variant
          // becomes a typed union, which takes no such code; the game's generic save and load of
          // them are hand-written with alternatives(U) (overrides, `[[members]]` classes).
          removeDecl(d);
          counts.add("generic std::variant code removed");
          continue;
        }
        for (const std::map<const Decl*, std::string>* members : {fmtTextMembers, fmtFormatAsMembers})
        {
          if (!members || d->endToken <= d->token || d->endToken > toks.size())
            continue;
          auto line = members->find(d);
          if (line == members->end())
            continue;
          // {fmt}'s formatter of this function's class (convertToKpp's pass, fmtFormatterShape): its text, the value of
          // this function's call written as kpp's text writes it, is the class's appendTo, on the line after it; and the
          // program's format_as of the class (fmtFormatAsMembers), after the member the pass chose
          uint32_t at = endOffset(d->endToken - 1);
          while (at < text.size() && text[at] != '\n')
            ++at;
          uint32_t lineStart = declStart(d);
          while (lineStart > 0 && text[lineStart - 1] != '\n')
            --lineStart;
          uint32_t indentEnd = lineStart;
          while (indentEnd < text.size() && (text[indentEnd] == ' ' || text[indentEnd] == '\t'))
            ++indentEnd;
          std::string written = std::string(text.substr(lineStart, indentEnd - lineStart)) + line->second;
          if (at < text.size())
            insertBefore(at + 1, written + "\n");
          else
            insertBefore(at, "\n" + written);
          counts.add(members == fmtFormatAsMembers ? "appendTo written from the program's format_as of its class (`out << format_as(*this)`)"
                                                   : "appendTo written from the program's {fmt} formatter of its class (`out << this->base()`)");
        }
        dropAllocatorParameters(d);
        switch (d->kind)
        {
          case NodeKind::NamespaceDecl:
          {
            auto* n = static_cast<NamespaceDecl*>(d);
            std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
            // The program's own namespace std (kpp's std is the library's, which a program does not add to: "'std' is the
            // name of the library std", design.md 16) when it holds stand-ins for the library's functions alone: gone,
            // and the library's stand.
            if (!in.c && prefix.empty() && name == "std" && !n->decls.empty() &&
                std::all_of(n->decls.begin(), n->decls.end(), [&](Decl* m) { return standsInForLibraryFunction(m); }))
            {
              removeDecl(n);
              counts.add("namespace std blocks of stand-ins for the library's functions removed (the library's stand)");
              break;
            }
            // And when it holds specializations of the library's class templates (and such stand-ins): each a
            // specialization of the library's class, outside the block, its name qualified as the library's (Imath's
            // half.h, `namespace std { template <> class numeric_limits<half> {...}; }`: `template <> class
            // std::Limits<half>`). The names its body finds in std bare are the library's (stdDirectiveRanges).
            if (!in.c && prefix.empty() && name == "std" && !n->decls.empty() && unwrapStdSpecializations(n))
              break;
            if (!in.c && name.empty() && (prefix.empty() || namedNamespace) && !isHeader() && !n->isInline && cUnwrapAnonymousNamespace(n))
            {
              // its declarations private, each (convertDecls with the prefix "::", or the named namespace's and "::")
              std::string saved = unwrappedPrefix;
              unwrappedPrefix = prefix.empty() ? std::string("::") : prefix + "::";
              convertDecls(n->decls, true, unwrappedPrefix);
              unwrappedPrefix = saved;
              break;
            }
            convertDecls(n->decls, true, prefix + name + "::");
            break;
          }
          case NodeKind::ClassDecl:
          {
            auto* c = static_cast<ClassDecl*>(d);
            // `static struct FForceInitAtBootFStats2 : TForceInitAtBoot<...> {} FForceInitAtBootFStats2;` (Unreal's
            // StatsSystemTypes.cpp): a class and its one object of one name, the object's hiding the class's after it,
            // one name twice in kpp: the class goes unnamed (`struct : TForceInitAtBoot<...> {} FForceInitAtBootFStats2;`),
            // when nothing in it names it (no constructor, no destructor). The object is the class's declaration's (no
            // `;` after its `}`), not one declared after it (curl's vtls.h, `struct Curl_ssl { ... };` and `extern const
            // struct Curl_ssl *Curl_ssl;`, whose struct went unnamed and its members unknown); a C tag that another
            // name of the library has too is renamed instead (cRenameTags).
            auto declaresItsObject = [&]
            {
              uint32_t open = c->token;
              while (open < toks.size() && !toks[open].is(P::LBrace) && !toks[open].is(P::Semi))
                ++open;
              uint32_t close = open < toks.size() && toks[open].is(P::LBrace) ? closingBrace(open) : 0;
              return close && close + 1 < toks.size() && !toks[close + 1].is(P::Semi);
            };
            if (c->isDefinition && namespaceScope && c->name.parts.size() == 1 && c->name.last().symbol != UINT32_MAX && index + 1 < decls.size() &&
                decls[index + 1]->kind == NodeKind::VariableDecl && !(decls[index + 1]->flags & DF_Typedef) &&
                static_cast<VariableDecl*>(decls[index + 1])->name.parts.size() == 1 &&
                static_cast<VariableDecl*>(decls[index + 1])->name.last().symbol == c->name.last().symbol &&
                std::none_of(c->members.begin(), c->members.end(),
                             [](Decl* m) { return m->kind == NodeKind::FunctionDecl && (m->flags & (DF_Constructor | DF_Destructor)); }) &&
                !(in.c && cRenamedTags && cRenamedTags->count(std::string(symbols.name(c->name.last().symbol)))) && declaresItsObject())
            {
              uint32_t k = c->token;
              while (k < toks.size() && !toks[k].is(P::LBrace) && !toks[k].is(P::Colon) &&
                     !(toks[k].getKind() == TokenKind::Identifier && toks[k].id == c->name.last().symbol))
                ++k;
              if (k < toks.size() && toks[k].getKind() == TokenKind::Identifier && k > 0)
              {
                remove(endOffset(k - 1), endOffset(k) - endOffset(k - 1));
                counts.add("classes named as their one object written unnamed");
              }
            }
            nameTypeMemberAsLibrary(c);
            packClass(c);
            if (!c->isDefinition)
            {
              Decl* def = global.definitionOf(c);
              // A class template whose primary is only declared, defined through its partial
              // specializations (`template<typename...> struct IndexInTemplateList;`): the
              // declaration is the primary template, which the specializations need.
              bool specializedOnly = def && def != c && def->kind == NodeKind::ClassDecl && !c->templateParams.empty() &&
                                     !static_cast<ClassDecl*>(def)->name.empty() && static_cast<ClassDecl*>(def)->name.last().hasTemplateArgs;
              bool definedInLeftOutFile = def && leftOutFiles && leftOutFiles->count(def->file);
              // (the declaration kept as the class's primary takes the defaults its other declarations give, which go:
              // ConvertToKpp's primaryDeclarations)
              auto carryKeptTemplateDefaults = [&]
              {
                if (carriedTemplateDefaults)
                  if (auto cd = carriedTemplateDefaults->find(c); cd != carriedTemplateDefaults->end())
                    for (const CarriedTemplateDefault& carried : cd->second)
                      carryTemplateDefault(c->templateParams, carried);
              };
              // (a class ENUM or BITFIELD defines has a definition the resolver does not see: its
              // declaration goes as any other's)
              bool macroDefined = !def && macroClasses && macroClasses->count(global.qualifiedName(c));
              // (a class defined nowhere that no type of the program names, `class Region;` of a class the game
              // removed long ago, goes: by the resolver's names, a word elsewhere is no use of it)
              bool namedNowhere = programNames && (!def || def == c) && !macroDefined && c->templateParams.empty() && !c->name.empty() &&
                                  c->name.last().symbol != UINT32_MAX && !programNames->classes.count(global.qualifiedName(c)) &&
                                  !programNames->unresolved.count(c->name.last().symbol);
              if (namespaceScope && namedNowhere)
              {
                removeDecl(d);
                counts.add("declarations of classes defined nowhere and named by no type removed");
              }
              // (one in a source file's anonymous namespace is the file's own, `private`, its specializations its own unmarked:
              // abseil's charconv.cc, `template <typename FloatType> struct FloatTraits;` and `template <> struct
              // FloatTraits<double> { ... };`, which the resolver gives no definition. Kept once in each file that declares one
              // of the name, not once in the program)
              else if (!in.c && namespaceScope && unwrapped && !isHeader() && opaqueKept && !c->templateParams.empty() && !macroDefined &&
                       (!def || def == c || specializedOnly) && c->name.parts.size() == 1 && !headerSharedNames.count(cDeclName(c)))
              {
                if (opaqueKept->insert(in.path.string() + "\n" + global.qualifiedName(c)).second)
                {
                  carryKeptTemplateDefaults();
                  uint32_t start = declStart(c);
                  while (start < text.size() && (text[start] == ' ' || text[start] == '\t'))
                    ++start;
                  if (cPrivateAt.insert(start).second)
                    cInsertBefore(start, "private ");
                  counts.add("primary templates only specialized kept, private to their file");
                }
                else
                  removeDecl(d);
              }
              else if (namespaceScope && opaqueKept && !macroDefined && (!def || def == c || specializedOnly || definedInLeftOutFile) &&
                  opaqueKept->insert(global.qualifiedName(c)).second)
              {
                // No definition anywhere (`namespace TaskBar { class Interface; }`, used only through
                // pointers; the tags only template arguments name, `class ElectricityTag;`): the
                // declaration is the class, an opaque type; kept once in the program. At global scope
                // the name may also be a C library's type (SDL_Cursor, which the C import defines too)
                // or a class a macro defines (BITFIELD): a declaration next to a definition is fine.
                carryKeptTemplateDefaults();
                counts.add(specializedOnly ? "primary templates only specialized kept" : "declarations of classes defined nowhere kept");
              }
              else if (namespaceScope)
              {
                removeDecl(d);
                counts.add("forward declarations removed");
              }
              break;
            }
            structAsClass(c);
            deleteMissingDefaultConstructor(c);
            if (carriedTemplateDefaults)
              if (auto cd = carriedTemplateDefaults->find(c); cd != carriedTemplateDefaults->end())
                for (const CarriedTemplateDefault& carried : cd->second)
                  carryTemplateDefault(c->templateParams, carried);
            if (memberOverrides)
              if (auto mo = memberOverrides->find(prefix + nameText(c->name, symbols)); mo != memberOverrides->end() && !mo->second.replaces.empty())
                for (Decl* member : c->members)
                  if (std::string name = replaceableName(member, symbols); !name.empty() && mo->second.replaces.count(name))
                  {
                    removeDecl(member);
                    counts.add("members replaced by hand-written ones");
                  }
            classStack.push_back(c);
            convertDecls(c->members, false, prefix + nameText(c->name, symbols) + "::");
            classStack.pop_back();
            if (memberOverrides)
              if (auto mo = memberOverrides->find(prefix + nameText(c->name, symbols)); mo != memberOverrides->end())
              {
                // An override file's `class [[members]] Name { ... }`: its members join this class,
                // before the closing brace.
                uint32_t close = d->endToken;
                while (close > d->token && !toks[close - 1].is(P::RBrace))
                  --close;
                if (close > d->token)
                {
                  insert(toks[close - 1].offset, "\n  // --- Hand-written members, from the override file ---\n" + mo->second.members + "\n");
                  mo->second.used = true;
                  counts.add("hand-written members added");
                }
              }
            break;
          }
          case NodeKind::EnumDecl:
          {
            auto* e = static_cast<EnumDecl*>(d);
            if (!e->isDefinition && namespaceScope)
            {
              // An opaque enumeration that no file defines (Unreal's Shader.h `enum class ERayTracingPayloadType :
              // uint32;`, whose definition is in a module the program leaves out) is a complete type of its underlying
              // type in C++, and in kpp: the declaration is the enumeration, kept once in the program. Until 2026-12-20
              // it was removed as a forward declaration, and each use of it was "not declared".
              Decl* def = global.definitionOf(e);
              bool definedInLeftOutFile = def && leftOutFiles && leftOutFiles->count(def->file);
              bool macroDefined = !def && macroClasses && macroClasses->count(global.qualifiedName(e));
              if (opaqueKept && !macroDefined && (!def || def == e || definedInLeftOutFile) && opaqueKept->insert(global.qualifiedName(e)).second)
              {
                counts.add("declarations of enumerations defined nowhere kept");
                break;
              }
              removeDecl(d);
              counts.add("forward declarations removed");
            }
            break;
          }
          case NodeKind::FunctionDecl:
          {
            auto* f = static_cast<FunctionDecl*>(d);
            if (objectOfMacroArguments(f))
              break;
            // A member function defined outside its class, whose class's `using super = X;` names
            // another class than its first base: its super is X (renameSuper).
            if (f->name.parts.size() > 1 && f->endToken > f->token)
              if (const SuperAlias* other = superNamesOther(global.owningClass(f)))
              {
                uint32_t first = declFirstToken(f), start = declStart(f);
                while (first > 0 && toks[first - 1].offset >= start)
                  --first;
                renameSuper(*other, first, f->endToken, {});
              }
            // (before markInlineBody: `override` goes before the mark on the declaration's `;`, which must
            // stay right before it for the body to move in)
            if (!(f->flags & (DF_Override | DF_Final | DF_Static | DF_Constructor | DF_Destructor | DF_Conversion)) && f->templateParams.empty())
              if (Decl* owner = global.owningClass(f); owner && owner->kind == NodeKind::ClassDecl)
              {
                bool open = false;
                std::string text = overridesBaseVirtual(f, owner, open) ? " override" : open ? overrideOfInstances(f, owner) : std::string();
                if (uint32_t at = text.empty() ? UINT32_MAX : overrideToken(f); at != UINT32_MAX)
                {
                  if (!overrideByMacro(f, at))
                  {
                    insert(endOffset(at - 1), text);
                    counts.add(text == " override" ? "override added" : "override(condition) added, for a function that overrides in some instances alone");
                  }
                }
                else if (!text.empty())
                  todo(toks[f->token].offset, "a function that overrides a virtual one, whose place for override was not found");
              }
            markInlineBody(f);
            // (a definition whose declaration says [[noreturn]], unless its body moves into that declaration)
            if (inlineBodies && inlineBodies->noreturn.count(f) && !inlineBodies->definitions.count(f))
              carryAttribute(f, "[[noreturn]]", "[[noreturn]]");
            // (and one that GCC's constructor attribute of its declaration runs at startup: collectStartup)
            if (inlineBodies)
              if (auto startup = inlineBodies->startup.find(f); startup != inlineBodies->startup.end())
                carryAttribute(f, startup->second, "GCC's constructor or destructor attribute");
            // (an interface header's function, defined in the library's files: listed in its file,
            // the interface's own record of it once the declaration goes)
            if (isScopeHeader && namespaceScope && !f->body && f->name.parts.size() == 1 && f->name.last().symbol != UINT32_MAX)
              scopeFunctions.push_back(std::string(symbols.name(f->name.last().symbol)));
            // (not a member: `V<T>(T x, T y);` in V's class is its constructor named with the class's arguments, Unreal's TVector2)
            if (f->templateParams.empty() && !f->body && !f->name.empty() && f->name.last().hasTemplateArgs && !(f->flags & DF_Specialization) &&
                !(f->parent && f->parent->kind == NodeKind::ClassDecl))
            {
              removeDecl(d); // an explicit instantiation: templates compile from source in kpp
              counts.add("explicit instantiations removed");
              break;
            }
            // (one in an `extern "C" {` block too where it is static in a C++ source file: its C linkage changes
            // nothing, as it has none outside the file. stb_truetype's prototypes in imgui_draw.cpp, STBTT_DEF
            // under STBTT_STATIC: kept, they were C functions of fontstash's names, the game's stb_truetype)
            // (not two macros' uses that the parse reads as one, `TABLES` and then `IMPLEMENT_SHAPE(square, 4)`: a
            // function IMPLEMENT_SHAPE of type TABLES, which went with all that the two write)
            if (!isDefinition(f) && namespaceScope && !namedByMacroUse(f) &&
                (!(f->flags & DF_ExternC) || (!in.c && !isHeader() && ((f->flags & DF_Static) || staticByMacro(f)))))
            {
              Decl* def = global.definitionOf(f);
              // A function template only declared, which explicit specializations define (`template<ENameCase S>
              // FNameHash HashName(FNameStringView);` beside `template<> FNameHash HashName<ENameCase::IgnoreCase>(...)
              // {...}`, Unreal's UnrealNames.cpp): the declaration is the template they specialize, kept (it went, and
              // `HashName<Sensitivity>(InName)` was a call of no template).
              bool specializedOnly = def && def != f && !f->templateParams.empty() && (def->flags & DF_Specialization) && def->templateParams.empty();
              // One of its file's alone too, static or in an unnamed namespace, that its translation unit does not define,
              // whatever defines one of its name and type elsewhere (`template<typename T> static T math_abs(const T v);` beside
              // `template<> double math_abs(const double v) {...}` in Blender's test of delaunay_2d.cc, which has a template of
              // its own of the name). Until 2026-12-22 it went, and the specialization was the other file's template's (until
              // 2026-12-29 that of an unnamed namespace). Such a template finds no other file's definition (markOwnNames).
              const bool ofItsFile = unwrapped || (f->flags & DF_Static) || staticByMacro(f);
              std::string space = prefix;
              if (unwrapped)
                space.erase(unwrappedPrefix.size() - 2, 2); // (an unnamed namespace's are told as those of the one around it)
              if (!specializedOnly && (!def || def == f || def->file != f->file) && !f->templateParams.empty() && !isHeader() && inputOfParsed &&
                  namespaceFunctionDecls && ofItsFile)
                if (auto named = namespaceFunctionDecls->find(space + nameText(f->name, symbols));
                    named != namespaceFunctionDecls->end())
                  specializedOnly = std::none_of(named->second.begin(), named->second.end(), [&](const FunctionDecl* g)
                  {
                    auto of = inputOfParsed->find(g->file);
                    return g->body && !(g->flags & DF_Specialization) && g->templateParams.size() == f->templateParams.size() &&
                           g->params.size() == f->params.size() && of != inputOfParsed->end() && unitReads(uint32_t(of->second));
                  });
              if (specializedOnly)
              {
                counts.add("function templates only specialized kept");
                // (its file's alone where C++ has it static or in an unnamed namespace, as a definition is. Until 2026-12-29 it
                // was the program's: its specializations and those of another file's template of its name were each other's,
                // defined twice: `math_abs<double>` of Blender's delaunay_2d.cc and of its test)
                if (!in.c && !isHeader() && ofItsFile && !headerSharedNames.count(cDeclName(d)))
                  writePrivate(d, &decls, index, true);
              }
              else if (def && def != f && def->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(def)->body)
              {
                removeDecl(d);
                counts.add("forward declarations removed");
                break;
              }
              // A source file's own declaration of a function that the program defines nowhere with its parameters, and
              // that the file never names after it: C++ sees it in that translation unit only, after it, where nothing
              // calls it (a call would not link), and in kpp every file would see it, beside the program's function of its
              // name, the file's calls before it too. (OpenTTD's dedicated_v.cpp declares `extern bool SafeLoad(..., struct
              // LoadFilter *lf = nullptr);`, which openttd.cpp defines with a std::shared_ptr<LoadFilter>: openttd.cpp's
              // two calls were ambiguous between the two. Blender's makesrna writes a declaration of each function its
              // generated file calls after the calls, "Repeated prototypes to detect errors": rna_action_gen.cc calls
              // rna_action.cc's `static ActionSlot *rna_ActionSlot_duplicate(ID *action_id, const ActionSlot *self)`,
              // which it includes, and then declares `ActionSlot *rna_ActionSlot_duplicate(ID *_selfid, ActionSlot
              // *_self);`, which the calls took better in kpp. Until 2026-12-13 a name before it kept it too, and one in a
              // comment or a string after it: rna_ui_gen.cc's `func->identifier = "template_modifiers"_ustr;`.)
              else if ((!def || def == f) && !isHeader() && f->templateParams.empty() && f->name.parts.size() == 1 &&
                       f->name.last().symbol != UINT32_MAX && f->name.last().special == 0 &&
                       !namedInCodeAfter(symbols.name(f->name.last().symbol), endOffset(d->endToken - 1)))
              {
                removeDecl(d);
                counts.add("declarations in a source file of functions defined nowhere with their parameters, never named after them in the file, removed");
                break;
              }
            }
            if (namespaceScope)
              writeWeak(f);
            if (f->body && carriedTemplateDefaults)
              if (auto cd = carriedTemplateDefaults->find(f); cd != carriedTemplateDefaults->end())
                for (const CarriedTemplateDefault& carried : cd->second)
                  carryTemplateDefault(f->templateParams, carried);
            if (f->body && carriedDefaults)
              if (auto cd = carriedDefaults->find(f); cd != carriedDefaults->end())
                for (auto& [index, value] : cd->second)
                  if (index < f->params.size())
                    if (uint32_t end = parameterEndIn(toks, f->params[index]->token); end != UINT32_MAX)
                    {
                      insert(toks[end].offset, " = " + carriedDefault(value, toks[end].offset));
                      counts.add("default arguments carried from declarations");
                    }
            if (definitionDefaults)
            {
              if (auto dd = definitionDefaults->declarations.find(f); dd != definitionDefaults->declarations.end())
                for (auto& [index, value] : dd->second)
                  if (uint32_t end = parameterEndIn(toks, f->params[index]->token); end != UINT32_MAX)
                  {
                    insert(toks[end].offset, " = " + value);
                    counts.add("default arguments that a definition in another file gives written at the class's declaration");
                  }
              for (Decl* p : f->params)
                if (definitionDefaults->taken.count(p))
                  if (auto [assign, end] = writtenDefaultIn(toks, p); assign != UINT32_MAX)
                    remove(endOffset(assign - 1), endOffset(end - 1) - endOffset(assign - 1));
            }
            if ((f->flags & DF_Constructor) && !(f->flags & (DF_Explicit | DF_Implicit)) && convertingConstructor(f) && !implicitDroppedFor(f))
            {
              const uint32_t at = specifiersStart(f);
              insertFirst(toks[at].offset, toks[at].length, "implicit ");
              counts.add("implicit added");
            }
            if ((f->flags & DF_Conversion) && !(f->flags & (DF_Explicit | DF_Implicit)) && !implicitDroppedFor(f))
            {
              const uint32_t at = specifiersStart(f);
              insertFirst(toks[at].offset, toks[at].length, "implicit ");
              counts.add("implicit added");
            }
            if ((f->flags & (DF_Constructor | DF_Conversion)) && ((f->flags & DF_Explicit) || f->explicitCondition) && f->name.parts.size() == 1)
              writeExplicitByDefault(f);
            if (f->body)
            {
              Decl* owner = global.owningClass(f);
              bool aroundStatic = inStaticMemberBody; // (a local class's members in a static member function have their object)
              inStaticMemberBody = owner && (f->flags & DF_Static);
              walkStmt(f->body, owner);
              inStaticMemberBody = aroundStatic;
            }
            noteMemberInitializerUses(f);
            for (const FunctionDecl::CtorInit& init : f->ctorInits)
              for (Expr* a : init.args)
                walkExpr(a, global.owningClass(f));
            break;
          }
          case NodeKind::VariableDecl:
          {
            auto* v = static_cast<VariableDecl*>(d);
            if (removeSuperAlias(v))
              break;
            if (namespaceScope)
              writeWeak(v);
            recordVariantDeclaration(d, true);
            walkExpr(v->init, nullptr);
            variantInitializer(v);
            directInitialization(v);
            break;
          }
          case NodeKind::UsingAliasDecl:
          {
            recordVariantDeclaration(d, false);
            auto* a = static_cast<UsingAliasDecl*>(d);
            Type* t = a->type;
            if (removeSuperAlias(a))
              break;
            bool ownName = t && t->token + 1 < toks.size() && toks[t->token].getKind() == TokenKind::Identifier &&
                           spelling(t->token) == symbols.name(a->name) && toks[t->token + 1].is(P::Semi) &&
                           !(t->token > 0 && toks[t->token - 1].is(P::ColonColon));
            // Unless the scope declared a class or enum of that name before it (InfinityPipeSettings's
            // `class Filter { ... }; using Filter = Filter;`): the alias then names that member,
            // which MSVC takes as a redeclaration, so it goes (there is no outer one to qualify).
            bool memberOfThatName = false;
            for (Decl* other : decls)
            {
              if (other == d)
                break;
              const QualifiedName* n = other->kind == NodeKind::ClassDecl  ? &static_cast<ClassDecl*>(other)->name
                                       : other->kind == NodeKind::EnumDecl ? &static_cast<EnumDecl*>(other)->name
                                                                           : nullptr;
              if (n && !n->empty() && n->last().symbol == a->name)
                memberOfThatName = true;
            }
            if (ownName && memberOfThatName && t->token >= 3 && spelling(t->token - 3) == "using")
            {
              uint32_t from = toks[t->token - 3].offset, to = endOffset(t->token + 1);
              while (from > 0 && (text[from - 1] == ' ' || text[from - 1] == '\t'))
                --from;
              if (to < text.size() && text[to] == '\r')
                ++to;
              if (to < text.size() && text[to] == '\n')
                ++to;
              remove(from, to - from);
              counts.add("alias of a member of its own name removed");
            }
            break;
          }
          default: break;
        }
      }
      // (the `extern "C" {` blocks writePrivate closed before a run of private declarations, opened again after it)
      // (the block's last declaration: its `}` goes instead, which would close nothing)
      for (size_t i = 0; i < decls.size(); ++i)
        if (privateInExternC.count(decls[i]) && decls[i]->endToken > decls[i]->token &&
            !(i + 1 < decls.size() && privateInExternC.count(decls[i + 1]) && !braceBetween(decls[i], decls[i + 1])))
        {
          uint32_t after = decls[i]->endToken;
          if (after < toks.size() && toks[after].is(P::RBrace))
            removeWholeLine(toks[after].offset, endOffset(after));
          else
            insert(endOffset(after - 1), "\n\nextern \"C\" {");
        }
    }

    // A namespace- or class-scope object initialized by parentheses, `Widget w(Size(x));`: at those
    // scopes kpp reads `T f(...)` as a function always (design.md 22, most vexing parse), so the
    // object is written with braces, `Widget w{Size(x)};`, or, where braces would choose another
    // constructor or say something else, with `=`:
    // - a class of the program without an InitializerList constructor (an enumeration too): braces;
    // - a pointer, a reference or a built-in type, one argument: `T* p = x;`, `i32 n = x;`;
    // - anything else (a class with an InitializerList constructor, whose list kpp's braces would
    //   choose, as Vector's, a library class, an alias, a template parameter): `T x = T(args);`.
    // The `:` before a constructor's member initializers, UINT32_MAX where it is not found.
    uint32_t initializersColon(const FunctionDecl* f) const
    {
      int depth = 0;
      for (uint32_t k = f->body->token; k-- > f->token;)
        if (toks[k].is(P::RParen) || toks[k].is(P::RBrace) || toks[k].is(P::RBracket))
          ++depth;
        else if (toks[k].is(P::LParen) || toks[k].is(P::LBrace) || toks[k].is(P::LBracket))
          --depth;
        else if (depth == 0 && toks[k].is(P::Colon))
          return k;
      return UINT32_MAX;
    }

    // The names that a constructor's member initializers start with, a macro's use among them (memberInitializerUses).
    void noteMemberInitializerUses(const FunctionDecl* f)
    {
      uint32_t before = f->ctorInits.empty() || !f->body ? UINT32_MAX : initializersColon(f);
      if (before == UINT32_MAX)
        return;
      int depth = 0;
      for (uint32_t k = before + 1; k < f->body->token; ++k)
      {
        const Token& t = toks[k];
        if (t.getKind() == TokenKind::Directive)
          continue;
        if (t.is(P::LParen) || t.is(P::LBrace) || t.is(P::LBracket))
          ++depth;
        else if (t.is(P::RParen) || t.is(P::RBrace) || t.is(P::RBracket))
          --depth;
        else if (depth == 0 && t.getKind() == TokenKind::Identifier && (toks[before].is(P::Colon) || toks[before].is(P::Comma)))
          memberInitializerUses.insert(t.offset);
        before = k;
      }
    }

    // A member function whose body goes inside its class (collectInlineBodies): its declaration's
    // `;` and its out-of-class definition marked for resolveInlineBodies, which moves the body (with
    // a constructor's initializers) to the declaration once the whole output file is written.
    void markInlineBody(FunctionDecl* f)
    {
      if (!inlineBodies || f->endToken == 0 || f->endToken > toks.size())
        return;
      if (auto it = inlineBodies->declarations.find(f); it != inlineBodies->declarations.end())
      {
        if (toks[f->endToken - 1].is(P::Semi))
        {
          insert(toks[f->endToken - 1].offset, "/*kpp:inline:" + std::to_string(it->second) + "*/");
          // (its parameters named as the definition names them, which the body it gets uses;
          // collectInlineBodies checked each can be)
          Decl* defDecl = global.definitionOf(f);
          auto* def = defDecl && defDecl->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(defDecl) : nullptr;
          for (size_t i = 0; def && i < f->params.size() && i < def->params.size(); ++i)
          {
            auto* a = static_cast<ParamDecl*>(f->params[i]);
            auto* b = static_cast<ParamDecl*>(def->params[i]);
            if (a->name == b->name)
              continue;
            ParamNamePlace place = paramNamePlace(a, symbols);
            // (marked, `/*kpp:p:ID:NEW*/OLD/*kpp:p*/`: resolveInlineBodies writes NEW where the body
            // moves and OLD where it stays, a definition in an #if group, which may differ per platform)
            std::string open = "/*kpp:p:" + std::to_string(it->second) + ":";
            if (b->name == UINT32_MAX)
            {
              // (unnamed in the definition, as an empty body's or an unused parameter's: unnamed here
              // too, `upgradeModules(ItemStack&, ItemCounts&, InventoryBuffer&) {}`)
              if (place.nameToken != UINT32_MAX && place.nameToken > a->token)
              {
                uint32_t from = endOffset(place.nameToken - 1), to = endOffset(place.nameToken);
                replace(from, to - from, open + "*/" + std::string(text.substr(from, to - from)) + "/*kpp:p*/");
              }
              continue;
            }
            std::string name(symbols.name(b->name));
            if (place.nameToken != UINT32_MAX)
              replace(toks[place.nameToken].offset, toks[place.nameToken].length,
                      open + name + "*/" + std::string(spelling(place.nameToken)) + "/*kpp:p*/");
            else if (place.insertBefore != UINT32_MAX)
              insert(endOffset(place.insertBefore - 1), open + " " + name + "*//*kpp:p*/"); // (after the type's last token)
          }
          // (and the default arguments the definition gives, which a definition outside the class adds to the class's
          // declaration's, [dcl.fct.default] 6: marked `/*kpp:dp:ID:I*/` at the parameter's end, where resolveInlineBodies
          // writes the definition's, which markInlineDefaults marked, when the body moves. Until 2026-12-12 they went with
          // the definition's head: Blender's `StringRefBase::substr(const int64_t start, const int64_t max_size =
          // INT64_MAX)`, declared in the class without the default, and 46 calls of one argument refused.)
          for (size_t i = 0; def && def->file && def->file->tokens && i < f->params.size() && i < def->params.size(); ++i)
            if (writtenDefaultIn(toks, f->params[i]).first == UINT32_MAX && writtenDefaultIn(*def->file->tokens, def->params[i]).first != UINT32_MAX)
              if (uint32_t end = parameterEndIn(toks, f->params[i]->token); end != UINT32_MAX)
                insert(toks[end].offset, "/*kpp:dp:" + std::to_string(it->second) + ":" + std::to_string(i) + "*/");
        }
        return;
      }
      auto it = inlineBodies->definitions.find(f);
      if (it == inlineBodies->definitions.end() || !f->body || f->body->token >= toks.size())
        return;
      // (the body's start: its `{`, or a constructor's `:` before its initializers; the text moved
      // starts where the declarator ends, its line break included)
      uint32_t start = f->ctorInits.empty() ? f->body->token : initializersColon(f);
      if (start == UINT32_MAX)
        return; // (not found: the definition stays where it is)
      if (start == 0)
        return;
      // (a definition a macro's use makes, InputAction.cpp's CALL_ON_EVERY_INPUT_ACTION_TYPE: its
      // tokens are the use's, several definitions' alike; it stays where the use is)
      if (f->name.empty())
        return;
      const NamePart& last = f->name.last();
      std::string spelled = last.special == 2 || last.special == 3 ? "::operator"
                            : last.symbol == UINT32_MAX          ? std::string()
                            : (last.special == 1 ? "::~" : "::") + std::string(symbols.name(last.symbol));
      std::string_view written = text.substr(declStart(f), toks[start].offset - declStart(f));
      if (spelled.empty() || written.find(spelled) == std::string_view::npos)
        return;
      std::string id = std::to_string(it->second);
      // (before anything else inserted there, which is the definition's and goes with it: the namespace its return
      // type is qualified with, `FUVSpaceAllocator& FUVSpaceAllocator::operator=` after `using namespace UE::Geometry;`
      // in Unreal's UVSpaceAllocator.cpp, and a constructor's `implicit `, which stayed behind)
      insertBefore(declStart(f), "/*kpp:def:" + id + "{*/");
      insert(endOffset(start - 1), "/*kpp:body:" + id + "*/");
      insert(endOffset(f->endToken - 1), "/*}kpp:def:" + id + "*/");
      markInlineDefaults(f, id);
    }

    // The default arguments of a definition whose body moves into its class (markInlineBody), each as the token pass
    // writes it after its `=`: `/*kpp:dv:ID:I*/TEXT/*kpp:dv*/` (no brace: resolveInlineBodies moves no definition whose
    // declarator holds one), which resolveInlineBodies writes at the declaration's parameter I when the body moves.
    void markInlineDefaults(FunctionDecl* f, const std::string& id)
    {
      for (size_t i = 0; i < f->params.size(); ++i)
        if (auto [assign, end] = writtenDefaultIn(toks, f->params[i]); assign != UINT32_MAX && assign + 1 < end)
        {
          insert(endOffset(assign), "/*kpp:dv:" + id + ":" + std::to_string(i) + "*/");
          insert(toks[end].offset, "/*kpp:dv*/");
        }
    }

    // Whether an explicit instantiation of the class has an effect in kpp, where the whole program is compiled
    // together and what is used is instantiated: the instance's own static data members that run code at
    // startup are built (design.md, codegen's collectInstanceStartupGlobals, which reads no base class). Told
    // as it does, but for a member with no initializer, whose type's construction is codegen's to know: it stays.
    bool instanceRunsAtStartup(const Ty* cls)
    {
      Decl* d = global.definitionOf(cls->decl);
      if (!d || d->kind != NodeKind::ClassDecl)
        return true;
      return classRunsAtStartup(static_cast<ClassDecl*>(d));
    }

    // (the classes nested in the instance's are instantiated with it)
    bool classRunsAtStartup(ClassDecl* c)
    {
      for (Decl* m : c->members)
      {
        if (ClassDecl* nested = global.nestedClassOf(c, m); nested && classRunsAtStartup(nested))
          return true;
        if (m->kind != NodeKind::VariableDecl || !(m->flags & DF_Static) || (m->flags & (DF_Typedef | DF_Constexpr | DF_ThreadLocal)) || m->isTemplate)
          continue;
        Decl* definition = global.definitionOf(m);
        auto* v = definition && definition->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(definition) : static_cast<VariableDecl*>(m);
        if ((v->flags & (DF_Constexpr | DF_ThreadLocal)) || (v->init && v->init->kind == NodeKind::LiteralExpr))
          continue;
        return true;
      }
      return false;
    }

    // `template class X<int>;` lines that do nothing go (kovarex 2026-11-09); one whose class is not known to the
    // converter stays, as does a line a macro's use writes (its tokens are not a line of their own).
    void dropExplicitInstantiationsWithoutEffect()
    {
      if (in.c || !in.parsed)
        return;
      std::map<uint32_t, const Ty*> known;
      for (const GlobalScope::ExplicitInstantiation& written : global.explicitInstantiationsOf(*in.parsed))
        if (!written.member)
          known[written.decl->type->token] = written.cls;
      std::vector<ExplicitInstantiationDecl*> classes;
      forEachNode(in.parsed->decls, [&](Node* n)
      {
        if (n->kind == NodeKind::ExplicitInstantiationDecl && static_cast<ExplicitInstantiationDecl*>(n)->type && !static_cast<ExplicitInstantiationDecl*>(n)->variable)
          classes.push_back(static_cast<ExplicitInstantiationDecl*>(n));
      });
      for (const ExplicitInstantiationDecl* d : classes)
      {
        uint32_t keyword = d->type->token; // (`class` or `struct`)
        auto cls = known.find(keyword);
        if (keyword < 1 || keyword >= toks.size() || !(toks[keyword].is(Kw::class_) || toks[keyword].is(Kw::struct_)) || !toks[keyword - 1].is(Kw::template_) ||
            (keyword >= 2 && toks[keyword - 2].is(Kw::extern_)))
          continue;
        uint32_t end = keyword;
        while (end < toks.size() && !toks[end].is(P::Semi) && !toks[end].is(P::LBrace) && toks[end].getKind() != TokenKind::End)
          ++end;
        if (end >= toks.size() || !toks[end].is(P::Semi))
          continue;
        if (cls == known.end() || instanceRunsAtStartup(cls->second))
        {
          counts.add("explicit instantiations of classes kept: a static data member runs code at startup, or the class is not known here");
          continue;
        }
        removeWholeLine(toks[keyword - 1].offset, endOffset(end));
        counts.add("explicit instantiations of classes removed: no effect in kpp");
      }
    }

    // C's ellipsis is written with its comma, `void log(const i8*, ...)`: C++ takes it without one after a type or a parameter's name too
    // (`const char*...`, `int count...`, [dcl.fct] 3), where kpp's `...` expands the parameter packs that the type names (design.md 3).
    void separateCEllipses()
    {
      if (in.c || !in.parsed)
        return;
      std::unordered_set<uint32_t> packs; // (the names of the file's: a pack is named in its declaration alone)
      std::vector<const ParamDecl*> params;
      forEachNode(in.parsed->decls, [&](Node* n)
      {
        if (n->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(n)->isPack)
          packs.insert(static_cast<TemplateParamDecl*>(n)->name);
        else if (n->kind == NodeKind::ParamDecl)
          params.push_back(static_cast<ParamDecl*>(n));
      });
      for (const ParamDecl* p : params)
        if (p->isPack)
          packs.insert(p->name);
      for (const ParamDecl* p : params)
      {
        uint32_t end = p->token;
        for (int depth = 0, angles = 0; end < toks.size(); ++end)
        {
          if (depth == 0 && (toks[end].is(P::RParen) || (angles <= 0 && toks[end].is(P::Comma))))
            break;
          depth += int(toks[end].is(P::LParen) || toks[end].is(P::LBracket) || toks[end].is(P::LBrace));
          depth -= int(toks[end].is(P::RParen) || toks[end].is(P::RBracket) || toks[end].is(P::RBrace));
          angles += int(toks[end].is(P::Less)) - int(toks[end].is(P::Greater)) - 2 * int(toks[end].is(P::Shr));
        }
        if (end >= toks.size() || end < p->token + 2 || !toks[end].is(P::RParen) || !toks[end - 1].is(P::Ellipsis))
          continue;
        bool expands = false;
        if (p->isPack && p->type)
          forEachNode(p->type, [&](Node* n)
          {
            const QualifiedName* name = n->kind == NodeKind::NamedType  ? &static_cast<NamedType*>(n)->name
                                        : n->kind == NodeKind::NameExpr ? &static_cast<NameExpr*>(n)->name
                                                                        : nullptr;
            expands = expands || n->kind == NodeKind::AutoType || (name && !name->empty() && packs.count(name->parts[0].symbol));
          });
        if (expands)
          continue;
        insert(endOffset(end - 2), endOffset(end - 2) == toks[end - 1].offset ? ", " : ",");
        counts.add("C ellipses given the comma that C++ leaves out");
      }
    }

    // Whether a name names a type, for what its parentheses hold (functionReadAsObject): the program's by what it resolves
    // to, std's by its kpp name (std::string's String, std::move's move), another that resolves to nothing by its spelling.
    bool nameIsType(const NameExpr* n)
    {
      if (n->name.empty() || n->name.last().special != 0 || n->name.last().symbol == UINT32_MAX)
        return false;
      // (a name of a template's parameter, `Dims::count`, is a value without `typename`, [temp.res])
      if (Decl* d = n->resolved; d && d->kind == NodeKind::TemplateParamDecl && n->name.parts.size() > 1)
        return false;
      if (Decl* d = n->resolved)
        return d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl ||
               (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)) ||
               (d->kind == NodeKind::FunctionDecl && (d->flags & DF_Constructor)) ||
               (d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isType);
      std::string name(symbols.name(n->name.last().symbol));
      if (n->name.parts.size() > 1 && n->name.parts[0].symbol != UINT32_MAX && symbols.name(n->name.parts[0].symbol) == "std")
        if (auto known = stdNames.find(name); known != stdNames.end())
          return isupper((unsigned char)lastComponent(known->second)[0]);
      return isTypeName(name) || (name.size() > 2 && name.ends_with("_t"));
    }
    // Whether an expression reads as a parameter too, which C++ then takes it for ([dcl.ambig.res], [stmt.ambig]): a type
    // and parentheses around a name (`It(x)` is `It x`), a type in them (`It(X)`, a function of X), nothing (`It()`) or
    // several of these; a type alone; each with a default argument.
    bool readsAsParameter(Expr* e, int depth = 0)
    {
      if (!e || depth > 16)
        return false;
      if (e->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(e)->isKeyword && P(static_cast<BinaryExpr*>(e)->op) == P::Assign)
        return readsAsParameter(static_cast<BinaryExpr*>(e)->lhs, depth + 1);
      if (e->kind == NodeKind::NameExpr)
        return nameIsType(static_cast<NameExpr*>(e));
      Span<Expr*> args;
      if (e->kind == NodeKind::FunctionalCastExpr && !static_cast<FunctionalCastExpr*>(e)->braced)
        args = static_cast<FunctionalCastExpr*>(e)->args;
      else if (e->kind == NodeKind::CallExpr && static_cast<CallExpr*>(e)->callee->kind == NodeKind::NameExpr &&
               nameIsType(static_cast<NameExpr*>(static_cast<CallExpr*>(e)->callee)))
        args = static_cast<CallExpr*>(e)->args;
      else
        return false;
      return (args.size() == 1 && readsAsDeclarator(args[0], depth + 1)) ||
             std::all_of(args.begin(), args.end(), [&](Expr* a) { return readsAsParameter(a, depth + 1); });
    }
    // Whether an expression reads as a declarator: a name alone, with `*` or `&` before it, bounds, parameters or
    // parentheses (`x`, `*p`, `x[3]`, `(x)`, `make()`). A name the program does not declare is a macro's (Bullet's
    // `btVector3 aabbMax(btScalar(BT_LARGE_FLOAT), ...);`, `float3 cen(float(M_SQRT1_3));`), whose text C++ reads: a value.
    // (One that is nothing at all is "not declared" in the kpp written, an error too.)
    bool readsAsDeclarator(Expr* e, int depth)
    {
      if (!e || depth > 16)
        return false;
      switch (e->kind)
      {
        case NodeKind::NameExpr:
        {
          auto* n = static_cast<NameExpr*>(e);
          const QualifiedName& name = n->name;
          return (n->resolved || nameIsType(n)) && name.parts.size() == 1 && !name.global && !name.parts[0].hasTemplateArgs && name.parts[0].special == 0;
        }
        case NodeKind::ParenExpr: return readsAsDeclarator(static_cast<ParenExpr*>(e)->inner, depth + 1);
        case NodeKind::IndexExpr: return readsAsDeclarator(static_cast<IndexExpr*>(e)->base, depth + 1);
        case NodeKind::UnaryExpr:
        {
          auto* u = static_cast<UnaryExpr*>(e);
          return !u->isKeyword && !u->postfix && (P(u->op) == P::Star || P(u->op) == P::Amp || P(u->op) == P::AndAnd) &&
                 readsAsDeclarator(u->operand, depth + 1);
        }
        case NodeKind::CallExpr:
        {
          auto* c = static_cast<CallExpr*>(e);
          return readsAsDeclarator(c->callee, depth + 1) &&
                 std::all_of(c->args.begin(), c->args.end(), [&](Expr* a) { return readsAsParameter(a, depth + 1); });
        }
        default: return false;
      }
    }
    // `Guard guard(Lock(mutex));`: C++ declares a function there, guard, of a parameter `Lock mutex`, and makes no object (the
    // most vexing parse), where kpp, and the parse of the C++ here, make one (design.md 22). What the C++ does is nothing,
    // and hardly what it was written for: an error of the conversion, at the declaration, never a silent object.
    void functionReadAsObject(VariableDecl* v)
    {
      if (in.c || !v->init || v->init->kind != NodeKind::FunctionalCastExpr || !v->type || (v->flags & DF_Typedef) || v->name.empty())
        return;
      auto* c = static_cast<FunctionalCastExpr*>(v->init);
      if (c->braced || c->type != v->type || c->args.empty() || v->token >= toks.size() ||
          !std::all_of(c->args.begin(), c->args.end(), [&](Expr* a) { return readsAsParameter(a); }))
        return;
      std::string name = v->name.last().symbol != UINT32_MAX ? std::string(symbols.name(v->name.last().symbol)) : std::string("it");
      error(toks[v->token].offset, "C++ declares a function " + name + " here and makes no object: what its parentheses hold reads as parameters "
                                   "(the most vexing parse). kpp would make the object: write the C++ with braces, `T " + name +
                                   "{...}`, where it is meant, or remove the declaration");
    }

    // `std::unique_lock<std::mutex>(mutex);`: a statement that can be a declaration is one in C++ ([stmt.ambig] 1), of a
    // new variable, mutex, which hides the one meant, where kpp, and the parse of the C++ here, make an object of mutex and
    // drop it (design.md 22). So are `T(x) = value;`, `T(x)(7);`, `T(x)[2];` and `T(x), y;`. An error of the conversion,
    // never another meaning in silence.
    void declarationReadAsObject(ExprStmt* s)
    {
      if (in.c || !s->expr || s->token >= toks.size())
        return;
      Expr* e = s->expr;
      for (bool peeled = true; peeled && e;) // (to the first declarator, without its initializer, its bounds, its parameters)
      {
        peeled = false;
        if (e->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(e)->isKeyword &&
            (P(static_cast<BinaryExpr*>(e)->op) == P::Comma || P(static_cast<BinaryExpr*>(e)->op) == P::Assign))
          e = static_cast<BinaryExpr*>(e)->lhs, peeled = true;
        else if (e->kind == NodeKind::IndexExpr)
          e = static_cast<IndexExpr*>(e)->base, peeled = true;
        else if (e->kind == NodeKind::CallExpr && static_cast<CallExpr*>(e)->callee &&
                 (static_cast<CallExpr*>(e)->callee->kind == NodeKind::CallExpr || static_cast<CallExpr*>(e)->callee->kind == NodeKind::FunctionalCastExpr))
          e = static_cast<CallExpr*>(e)->callee, peeled = true;
      }
      Span<Expr*> args;
      if (e && e->kind == NodeKind::FunctionalCastExpr && !static_cast<FunctionalCastExpr*>(e)->braced)
        args = static_cast<FunctionalCastExpr*>(e)->args;
      else if (e && e->kind == NodeKind::CallExpr && static_cast<CallExpr*>(e)->callee && static_cast<CallExpr*>(e)->callee->kind == NodeKind::NameExpr)
      {
        // (a name that resolves to nothing is a macro's as soon as a type's)
        auto* callee = static_cast<NameExpr*>(static_cast<CallExpr*>(e)->callee);
        if ((callee->resolved || callee->name.parts.size() > 1) && nameIsType(callee))
          args = static_cast<CallExpr*>(e)->args;
      }
      if (args.size() != 1)
        return;
      Expr* named = args[0];
      while (named && named->kind == NodeKind::ParenExpr)
        named = static_cast<ParenExpr*>(named)->inner;
      if (!named || named->kind != NodeKind::NameExpr)
        return;
      const QualifiedName& name = static_cast<NameExpr*>(named)->name;
      if (name.parts.size() != 1 || name.global || name.parts[0].hasTemplateArgs || name.parts[0].special != 0 || name.parts[0].symbol == UINT32_MAX)
        return;
      // (`AngleCartesian(M_PI_2);`, Blender's test of its rotations: a number there, once C++ has replaced the macro)
      if (macrosValueAt(named))
        return;
      std::string declared(symbols.name(name.parts[0].symbol));
      error(toks[s->token].offset, "C++ declares a variable " + declared + " here: a statement that can be a declaration is one. kpp would make an object of " +
                                   declared + " and drop it: write the C++ as `T " + declared + ";` where the variable is meant, or `(void)T(" + declared +
                                   ");` for the object");
    }

    void directInitialization(VariableDecl* v)
    {
      // (C has no `T x(args)` object: its parentheses after a name are a function's, `double
      // trio_nzero(void)`)
      if (in.c || !v->init || v->init->kind != NodeKind::FunctionalCastExpr || !v->type)
        return;
      auto* c = static_cast<FunctionalCastExpr*>(v->init);
      if (c->braced || c->type != v->type || c->token >= toks.size() || v->name.empty())
        return;
      // (the resolver's object from a declaration the parser read as a function, `Color color(Color::Green);`
      // with only names in the parentheses: its initializer starts at the declaration; the
      // parenthesis is the one after the name)
      functionReadAsObject(v);
      directInitialization(v, v->type, v->name, v->token, v->endToken, c->token, c->args);
    }

    // A declaration the parser read as a function with unnamed parameters, `const ApplicationVersion
    // ApplicationVersion::currentVersion(VERSION_STRING, BUILD_VERSION, PLATFORM);`, whose names are
    // macros the conversion writes out (string or number macros: values, no types): C++ preprocessed
    // it into an object, and so is it written.
    bool objectOfMacroArguments(FunctionDecl* f)
    {
      if (in.c || f->objectArgs.empty() || f->body || !f->returnType || f->name.empty())
        return false;
      // (one value is enough: a literal is no parameter's type; the other names, BUILD_VERSION, are then values too)
      if (std::none_of(f->objectArgs.begin(), f->objectArgs.end(), [&](Expr* a) { return macrosValueAt(a); }))
        return false;
      directInitialization(f, f->returnType, f->name, f->token, f->endToken, f->token, f->objectArgs);
      return true;
    }

    // Whether an expression is a macro's name alone whose text is a value: no parameter's type and no variable's name.
    bool macrosValueAt(Expr* e) const
    {
      if (!e || e->kind != NodeKind::NameExpr || e->token >= toks.size())
        return false;
      // (the C library's value macros too, which kpp's library declares as constants, clib/CLimits.kpp and CMath.kpp:
      // OpenTTD's `static const OverflowSafeInt64 INVALID_DATAPOINT(INT64_MAX);`, until 2026-12-02 "'INT64_MAX' is a
      // variable, not a type"; and <math.h>'s constants)
      static const std::set<std::string> libraryValueMacros = {
        "INT8_MIN",  "INT8_MAX",  "UINT8_MAX", "INT16_MIN", "INT16_MAX", "UINT16_MAX", "INT32_MIN", "INT32_MAX", "UINT32_MAX",
        "INT64_MIN", "INT64_MAX", "UINT64_MAX", "SIZE_MAX", "INT_MIN",   "INT_MAX",    "UINT_MAX",  "LLONG_MIN", "LLONG_MAX",
        "ULLONG_MAX", "CHAR_BIT", "INFINITY",  "HUGE_VAL",  "HUGE_VALF", "HUGE_VALL", "NAN"};
      // (a macro that names a type is a parameter's type: `#define NUMBER int`, `int twice(NUMBER);`, which was
      // written `i32 twice = i32;` until 2026-11-29)
      auto namesType = [&](const std::string& body)
      {
        static const std::set<std::string> typeWords = {"void",     "bool",    "char",  "char8_t", "char16_t", "char32_t", "wchar_t",
                                                        "short",    "int",     "long",  "signed",  "unsigned", "float",    "double",
                                                        "auto",     "const",   "volatile", "struct", "class",  "enum",     "union",
                                                        "typename", "decltype"};
        size_t end = body.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_");
        return typeWords.count(body.substr(0, end)) || isTypeName(body);
      };
      const std::string name(spelling(e->token));
      const std::string* macro = objectMacroUseAt(name, toks[e->token].offset);
      if (macro && !isQualifiedName(*macro) && !isAliasMacro(name, *macro) && !namesType(*macro))
        return true;
      // (a macro whose body is a value, which the conversion makes a constant: Unreal's `const FVector2f
      // FVector2f::Unit45Deg(UE_INV_SQRT_2, UE_INV_SQRT_2);`)
      if (valueMacros.count(name) && macroHoldsAt(name, toks[e->token].offset))
        return true;
      return !macro && !isTypeName(name) &&
             (libraryValueMacros.count(name) || (mathHeaderConstants.count(name) && !ownMacro(name)));
    }

    // Whether the arguments of an object's parentheses hold a floating number for which a constructor that takes them has an
    // integer: braces refuse to narrow it ([dcl.init.list] 7), where C++'s parentheses convert it (Unreal's `static
    // TAutoConsoleVariable<int32> CVarMaxTraceDistance(TEXT("..."), 1000.0, TEXT("..."), ECVF_RenderThreadSafe);`). A
    // parameter's type that is not known here counts as an integer.
    bool bracesNarrow(ClassDecl* cls, Type* type, Decl* declaration, const Span<Expr*>& args)
    {
      std::vector<uint32_t> numbers;
      for (uint32_t i = 0; i < args.size(); ++i)
      {
        Expr* a = args[i];
        while (a && (a->kind == NodeKind::ParenExpr || (a->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(a)->isKeyword &&
                                                        (P(static_cast<UnaryExpr*>(a)->op) == P::Minus || P(static_cast<UnaryExpr*>(a)->op) == P::Plus))))
          a = a->kind == NodeKind::ParenExpr ? static_cast<ParenExpr*>(a)->inner : static_cast<UnaryExpr*>(a)->operand;
        if (!a || a->kind != NodeKind::LiteralExpr || static_cast<LiteralExpr*>(a)->literalKind != TokenKind::Number || a->token >= toks.size())
          continue;
        std::string_view number = spelling(a->token);
        bool hexadecimal = number.size() > 1 && (number[1] == 'x' || number[1] == 'X');
        if (number.find_first_of(hexadecimal ? ".pP" : ".eEfF") != std::string_view::npos)
          numbers.push_back(i);
      }
      if (numbers.empty())
        return false;
      const Ty* object = global.typeOfAst(type, declaration);
      auto narrows = [&](Decl* parameter)
      {
        TypeTable& types = global.types();
        const Ty* to = global.typeOfDecl(parameter);
        to = to ? types.unqualified(types.stripRef(to)) : nullptr;
        if (to && to->kind == TyKind::Param && object && object->kind == TyKind::Class) // (the class template's: the object's type says)
          for (uint32_t k = 0; k < cls->templateParams.size() && k < object->args.size(); ++k)
            if (cls->templateParams[k] == to->decl)
              to = object->args[k];
        return !to || !to->isKnown() || to->isIntegral() || to->kind == TyKind::Param || to->kind == TyKind::DependentMember;
      };
      for (Decl* m : cls->members)
        if (auto* f = static_cast<FunctionDecl*>(m); m->kind == NodeKind::FunctionDecl && !(f->flags & DF_Friend) && !f->returnType && !f->name.empty() &&
                                                     f->name.last().special == 0 && f->name.last().symbol == cls->name.last().symbol)
          if (auto [least, most] = argumentCounts({f}); args.size() >= least && args.size() <= most)
            for (uint32_t i : numbers)
              if (i < f->params.size() && !static_cast<ParamDecl*>(f->params[i])->isPack && narrows(f->params[i]))
                return true;
      return false;
    }

    void directInitialization(Decl* declaration, Type* type, const QualifiedName& declName, uint32_t declToken, uint32_t declEnd, uint32_t open,
                              const Span<Expr*>& args)
    {
      const size_t argCount = args.size();
      if (!toks[open].is(P::LParen))
      {
        uint32_t name = declName.last().symbol;
        uint32_t at = open;
        open = UINT32_MAX;
        for (uint32_t k = declToken; k + 1 < declEnd && k + 1 < toks.size(); ++k)
          if (toks[k].getKind() == TokenKind::Identifier && toks[k].id == name && toks[k + 1].is(P::LParen))
          {
            open = k + 1;
            break;
          }
        if (open == UINT32_MAX)
        {
          todo(toks[at].offset, "a namespace- or class-scope object initialized by parentheses whose parenthesis was not found: written as it was");
          return;
        }
      }
      uint32_t close = open;
      for (int depth = 0; close < toks.size(); ++close)
        if (toks[close].is(P::LParen))
          ++depth;
        else if (toks[close].is(P::RParen) && --depth == 0)
          break;
      if (close >= toks.size())
        return;
      Type* t = type;
      while (t->kind == NodeKind::ConstType)
        t = static_cast<ConstType*>(t)->inner;
      auto braces = [&](const char* what)
      {
        replace(toks[open].offset, 1, "{");
        replace(toks[close].offset, 1, "}");
        counts.add(std::string("namespace- and class-scope objects initialized by parentheses written with braces: ") + what);
      };
      if (t->kind == NodeKind::PointerType || t->kind == NodeKind::LRefType || t->kind == NodeKind::RRefType ||
          t->kind == NodeKind::BuiltinType || t->kind == NodeKind::MemberPointerType)
      {
        if (argCount == 1)
        {
          replace(toks[open].offset, 1, " = ");
          remove(toks[close].offset, 1);
          counts.add("namespace- and class-scope objects initialized by parentheses written with =: a pointer, reference or built-in type");
        }
        else
          todo(toks[open].offset, "an object of a pointer, reference or built-in type initialized by parentheses with other than one argument");
        return;
      }
      if (t->kind == NodeKind::NamedType)
      {
        Decl* resolved = static_cast<NamedType*>(t)->resolved;
        if (resolved && resolved->kind == NodeKind::EnumDecl)
          return braces("an enumeration");
        if (resolved && resolved->kind == NodeKind::ClassDecl)
        {
          Decl* def = global.definitionOf(resolved);
          auto* cls = static_cast<ClassDecl*>(def && def->kind == NodeKind::ClassDecl ? def : resolved);
          bool listConstructor = hasListConstructor(cls, symbols);
          if (!listConstructor && cls->isDefinition && !bracesNarrow(cls, t, declaration, args))
            return braces("a class of the program");
        }
      }
      // One brace list, which names no type, is the object's own list, as `T x = {...}` takes it, and so is it written:
      // in C++ the list makes T there, by its list constructor or a copy of a T built from it (where a constructor takes
      // the list as another class, `= {...}` is refused, no other constructor chosen), and in kpp the braces of an
      // argument name their type (`std::Array<f32, 3>({0.5f, 1.0f, 1.5f})` is an error). Blender's grease_pencil_add.cc
      // `static constexpr std::array<float, 175> stroke_radii({0.038f, ...});`, which until 2026-12-14 the parse took
      // for a function.
      uint32_t listEnd = toks[open + 1].is(P::LBrace) ? open + 1 : close;
      for (int depth = 0; listEnd < close; ++listEnd)
        if (toks[listEnd].is(P::LBrace))
          ++depth;
        else if (toks[listEnd].is(P::RBrace) && --depth == 0)
          break;
      if (argCount == 1 && listEnd + 1 == close && listEnd > open + 2)
      {
        replace(toks[open].offset, 1, " = ");
        remove(toks[close].offset, 1);
        counts.add("namespace- and class-scope objects initialized by a brace list in parentheses written `= {...}`");
        return;
      }
      // `T x = T(args)`: the type written again (its C++ text, mapped as the token pass maps it, its names that a
      // using-directive or a using-declaration of std finds qualified as there: qualifyDirectiveNames), without the
      // declaration's own const. (Until 2026-12-15 written as C++ spelled it: freestyle's AppConfig.h `static const string
      // APPLICATION_NAME("APPNAME");` under `using namespace std;` was `const std::String APPLICATION_NAME =
      // string("APPNAME");`, "'string' is not declared", 14 times in Blender's conversion, gflags' `argv0` too.) And an
      // alias that another file declares too under the name this file's declaration of it is given (fileRenamesIn), as the
      // declaration's own mention is: Unreal's Statistics.cpp `FCounterAtomicInt GCachePutCount(TEXT("..."), ...);` was
      // `FCounterAtomicIntOfStatistics GCachePutCount = FCounterAtomicInt(...)`, "not declared", until 2026-12-22.
      uint32_t nameStart = open;
      if (nameStart > 0 && toks[nameStart - 1].getKind() == TokenKind::Identifier)
        --nameStart;
      // (a member of a class template too, `const T Filter<T>::Null(Max<T>());`: until 2026-12-22 the class went into the
      // type, `= T Filter<T>::(Max<T>())`, Unreal's RenderGraphDefinitions.h)
      while (nameStart >= 2 && toks[nameStart - 1].is(P::ColonColon))
      {
        uint32_t qualifier = nameStart - 2;
        if (toks[qualifier].is(P::Greater) || toks[qualifier].is(P::Shr))
        {
          int depth = 0;
          for (;; --qualifier)
          {
            depth += toks[qualifier].is(P::Greater) ? 1 : toks[qualifier].is(P::Shr) ? 2 : toks[qualifier].is(P::Less) ? -1 : 0;
            if (depth <= 0 || qualifier == 0)
              break;
          }
          qualifier -= qualifier > 0;
        }
        if (toks[qualifier].getKind() != TokenKind::Identifier)
          break;
        nameStart = qualifier;
      }
      uint32_t typeStart = t->token;
      std::string typeText = typeStart < nameStart ? std::string(text.substr(toks[typeStart].offset, endOffset(nameStart - 1) - toks[typeStart].offset)) : "";
      while (!typeText.empty() && isspace((unsigned char)typeText.back()))
        typeText.pop_back();
      if (typeText.size() > 6 && typeText.compare(typeText.size() - 6, 6, " const") == 0)
        typeText.resize(typeText.size() - 6);
      // (a pointer, a reference or a function of its own is no type written so, one among its template's arguments is:
      // Blender's text_format_*.cc `static const Span<const char *> words(words_data, ARRAY_SIZE(words_data));`, a Span,
      // which has an InitializerList constructor, of pointers, which until 2026-12-14 stayed as C++ wrote it)
      int angles = 0;
      bool ownDeclarator = false;
      for (char ch : typeText)
        if (ch == '<')
          ++angles;
        else if (ch == '>')
          --angles;
        else if (angles == 0 && (ch == '&' || ch == '*' || ch == '('))
          ownDeclarator = true;
      if (typeText.empty() || ownDeclarator)
      {
        todo(toks[open].offset, "a namespace- or class-scope object initialized by parentheses whose type could not be written again: written as it was");
        return;
      }
      insert(toks[open].offset, " = " + mapStdText(qualifyDirectiveNames(fileRenamesIn(typeText, toks[typeStart].offset), toks[typeStart].offset)));
      counts.add("namespace- and class-scope objects initialized by parentheses written `= T(args)` (a library class, an alias, a class with an InitializerList constructor, a floating number for an integer)");
    }

    // A std::variant alias or member of this file (one of `variants`): what run() turns into a union enum.
    void recordVariantDeclaration(Decl* d, bool member)
    {
      if (!variants || d->endToken <= d->token)
        return;
      auto it = variants->byDecl.find(d);
      if (it == variants->byDecl.end())
        return;
      member = member && !(d->flags & DF_Typedef); // (a typedef is written over as an alias is)
      Type* type = d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d)->type : static_cast<UsingAliasDecl*>(d)->type;
      uint32_t variantStart = 0, variantClose = 0;
      auto args = variantArgumentTokens(toks, text, type->token, d->endToken, variantStart, variantClose);
      if (args.empty())
        return;
      VariantDeclaration v;
      v.info = &variants->all[it->second];
      v.member = member;
      v.declares = !(member && v.info->shared); // (a shared member's union is an anonymous variant's)
      v.memberStart = declStart(d);
      if (member)
      {
        v.begin = toks[variantStart].offset;
        v.end = endOffset(variantClose);
      }
      else
      {
        v.begin = declStart(d);
        uint32_t last = d->endToken - 1;
        if (!toks[last].is(P::Semi) && last + 1 < toks.size() && toks[last + 1].is(P::Semi))
          ++last;
        v.end = endOffset(last);
      }
      for (auto [a0, a1] : args)
        v.args.push_back({toks[a0].offset, endOffset(a1 - 1)});
      variantDeclarations.push_back(std::move(v));
      counts.add("std::variant to union enum");
    }

    // A std::variant's construction `V(...)` or `V{...}` as the typed union's from a tag (design.md 8.5,
    // `U(U::Tag, args...)`): `V(std::in_place_index<I>, args...)` names the I-th alternative,
    // `V(std::in_place_type<T>, args...)` T's; and the C++ converting constructions the union's
    // from-a-value does not make, where std::variant selects an alternative by conversion
    // (convertedAlternative). Any other construction stays as written (from a value of
    // one alternative's type; kpp rejects one it cannot decide).
    // (A cast `V(...)` or, in a function body, a call of the alias's name: the parse takes a name
    // it does not know as a type for a function.)
    void variantConstruction(const VariantInfo& info, uint32_t typeToken, Span<Expr*> args)
    {
      if (args.empty())
        return;
      uint32_t open = typeToken;
      while (open < toks.size() && !toks[open].is(P::LParen) && !toks[open].is(P::LBrace))
        ++open;
      if (open >= toks.size())
        return;
      std::vector<std::pair<uint32_t, uint32_t>> ranges = argumentRanges(open + 1);
      if (ranges.size() != args.size())
        return;
      auto [first, end] = ranges[0];
      // `std::in_place_index<I>` / `std::in_place_type<T>` (the `std::` optional).
      uint32_t k = first;
      if (k + 2 < end && spelling(k) == "std" && toks[k + 1].is(P::ColonColon))
        k += 2;
      std::string_view marker = k < end ? spelling(k) : std::string_view();
      if ((marker == "in_place_index" || marker == "in_place_type") && k + 2 < end && toks[k + 1].is(P::Less) && toks[end - 1].is(P::Greater))
      {
        std::string argument = normalizedSpelling(text.substr(toks[k + 2].offset, toks[end - 1].offset - toks[k + 2].offset));
        const VariantAlternative* chosen = nullptr;
        if (marker == "in_place_index")
        {
          size_t index = size_t(atoi(argument.c_str()));
          chosen = index < info.alternatives.size() ? &info.alternatives[index] : nullptr;
        }
        else
        {
          int matches = 0;
          for (const VariantAlternative& a : info.alternatives)
            if (a.spelling == argument)
            {
              chosen = &a;
              ++matches;
            }
          if (matches != 1)
            chosen = nullptr;
        }
        if (chosen)
        {
          replace(toks[first].offset, endOffset(end - 1) - toks[first].offset, info.qualified + "::" + chosen->name);
          counts.add("std::variant constructions in an alternative written U(U::Tag, ...)");
        }
        return;
      }
      if (args.size() != 1)
        return;
      const VariantAlternative* chosen = convertedAlternative(info, args[0]);
      if (!chosen)
        return;
      // In place of the call's `(`: an insert at the argument would be taken by the argument's own
      // rewrite starting there (`std::nullopt`).
      replace(toks[open].offset, toks[open].length, std::string(spelling(open)) + info.qualified + "::" + chosen->name + ", ");
      counts.add("std::variant converting constructions written U(U::Tag, value)");
    }

    // The alternative that a std::variant holds after its construction or assignment from value, where value is of no
    // alternative's type and a conversion selects one ([variant.ctor] 14): a string literal's is the std::string one,
    // std::nullopt's the std::optional one, and nullptr's the pointer, whose null pointer conversion is better than a
    // std::shared_ptr's constructor ([over.ics.rank] 2). None where two are of that kind, which is no C++ but for one of
    // them that this does not see (an alias), and for any other value.
    const VariantAlternative* convertedAlternative(const VariantInfo& info, Expr* value) const
    {
      const bool literal = value->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(value)->literalKind == TokenKind::String;
      const bool null = value->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(value)->literalKind == TokenKind::Keyword &&
                        static_cast<LiteralExpr*>(value)->keyword == Kw::nullptr_;
      const uint32_t name = value->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(value)->name.last().symbol : UINT32_MAX;
      const bool nullopt = name != UINT32_MAX && symbols.name(name) == "nullopt";
      if (!literal && !null && !nullopt)
        return nullptr;
      const VariantAlternative* chosen = nullptr;
      int matches = 0;
      for (const VariantAlternative& a : info.alternatives)
        if (literal ? a.spelling == "std::string" || a.spelling == "String"
            : nullopt ? a.spelling.rfind("std::optional<", 0) == 0
                      : !a.spelling.empty() && a.spelling.back() == '*')
        {
          chosen = &a;
          ++matches;
        }
      return matches == 1 ? chosen : nullptr;
    }

    // A variable or member of a std::variant type with the initializer `= value`.
    void variantInitializer(VariableDecl* v)
    {
      if (!variants || in.c || !v->init || v->init->kind != NodeKind::LiteralExpr || !v->type || v->init->token == 0 ||
          !toks[v->init->token - 1].is(P::Assign))
        return;
      auto it = variants->byDecl.find(v); // (a member of a std::variant written there)
      variantFromValue(it != variants->byDecl.end() ? &variants->all[it->second] : variantOfType(v->type), v->init);
    }
    // `std::variant<void *, Writer> data = nullptr;` and `data = nullptr;`: what convertedAlternative tells, built from its
    // tag (`Data(::Data::Void, nullptr)`); any other value stays as written.
    void variantFromValue(const VariantInfo* info, Expr* value)
    {
      const VariantAlternative* chosen = info && value ? convertedAlternative(*info, value) : nullptr;
      if (!chosen || value->kind != NodeKind::LiteralExpr || value->token >= toks.size())
        return;
      uint32_t last = value->token; // (`"a" "b"` is one literal)
      while (last + 1 < toks.size() && toks[last].getKind() == TokenKind::String && toks[last + 1].getKind() == TokenKind::String)
        ++last;
      insert(toks[value->token].offset, unionNameAt(*info, toks[value->token].offset) + "(" + info->qualified + "::" + chosen->name + ", ");
      insert(endOffset(last), ")");
      counts.add("std::variant converting constructions written U(U::Tag, value)");
    }

    // This file's using-directives as the anonymous variants' collection has them (variantDirectives), null where it has
    // none.
    const std::vector<VariantDirective>* variantDirectivesHere() const
    {
      if (!variants)
        return nullptr;
      auto it = variants->directives.find(in.parsed);
      return it == variants->directives.end() ? nullptr : &it->second;
    }

    // Where this file's anonymous variants' names are looked up (variantNameScope), as their collection has it.
    VariantScopes variantScopesHere() const
    {
      VariantScopes scopes;
      scopes.ranges = &scopeRanges;
      scopes.directives = variantDirectivesHere();
      scopes.headerDirectives = variants ? variants->headerDirectives : nullptr;
      scopes.leaked = leakedDirectives;
      scopes.scopeNames = scopeNames;
      scopes.usingTargets = variants ? variants->usingTargets : nullptr;
      if (includedInputs && inputIndex < includedInputs->size())
      {
        if (unitFiles.empty())
          unitFiles = unitFilesOf(inputIndex, *includedInputs, readBeforeInEveryUnit);
        scopes.file = uint32_t(inputIndex);
        scopes.unitFiles = &unitFiles;
        scopes.namespaceNameFiles = namespaceNameFiles;
      }
      return scopes;
    }

    // The variant an expression is declared as: a variable, parameter or member whose type is one of
    // the variant aliases (or a variant member itself), or a call of a function returning one.
    // file: the one t is written in (its tokens are that file's), this one when none is given. library: set where the type
    // is a std::variant that has no union, the library's std::Variant (collectAnonymousVariants).
    const VariantInfo* variantOfType(Type* t, const ParsedFile* file = nullptr, bool* library = nullptr)
    {
      while (t && (t->kind == NodeKind::LRefType || t->kind == NodeKind::RRefType || t->kind == NodeKind::ConstType))
        t = t->kind == NodeKind::LRefType ? static_cast<LRefType*>(t)->referenced
          : t->kind == NodeKind::RRefType ? static_cast<RRefType*>(t)->referenced
                                          : static_cast<ConstType*>(t)->inner;
      if (t && isStdVariant(t, symbols))
      {
        // An anonymous variant's union: where it is written (Variants::byToken), or for one in this file's function
        // bodies, which have none of their own, by what its alternatives name there (Variants::byKey).
        if (!file)
          file = in.parsed;
        if (auto it = variants->byToken.find({file, t->token}); it != variants->byToken.end())
          return &variants->all[it->second];
        if (library)
          *library = true;
        if (file != in.parsed)
          return nullptr;
        uint32_t variantStart = UINT32_MAX, variantClose = 0;
        std::vector<std::pair<uint32_t, uint32_t>> args = variantArgumentTokens(toks, text, t->token, uint32_t(toks.size()), variantStart, variantClose);
        if (args.empty() || variantStart > t->token + 1) // (the type's own tokens: `std` or the `::` before it)
          return nullptr;
        auto it = variants->byKey.find(anonymousVariantKey(args, toks, text, variantScopesHere(), toks[t->token].offset));
        if (it == variants->byKey.end())
          return nullptr;
        if (library)
          *library = false;
        return &variants->all[it->second];
      }
      if (!t || t->kind != NodeKind::NamedType || !static_cast<NamedType*>(t)->resolved)
        return nullptr;
      auto it = variants->byDecl.find(static_cast<NamedType*>(t)->resolved);
      return it == variants->byDecl.end() ? nullptr : &variants->all[it->second];
    }
    // An anonymous variant's union where a use writes it: its name, or where a scope around it declares that name its
    // qualified one (as an alias's union always is).
    std::string unionNameAt(const VariantInfo& info, uint32_t offset) const
    {
      if (info.qualified != "::" + info.unionName)
        return info.qualified;
      for (const ScopeRange& r : scopeRanges)
        if (r.begin <= offset && offset < r.end && scopeNames)
          if (auto it = scopeNames->find(r.key); it != scopeNames->end() && it->second.count(info.unionName))
            return info.qualified;
      return info.unionName;
    }
    // An argument that is a variable of a GUID type (GUID, IID, CLSID, WIC's pixel format GUID), by
    // name: C++ passes it to a REFGUID-like parameter, a reference, which C's (and so the import's
    // and the COM classes') is a pointer to it.
    bool isGuidVariable(Expr* e) const
    {
      Decl* d = e && e->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(e)->resolved : nullptr;
      Type* t = !d ? nullptr : d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d)->type
              : d->kind == NodeKind::ParamDecl                   ? static_cast<ParamDecl*>(d)->type
                                                                 : nullptr;
      while (t && t->kind == NodeKind::ConstType)
        t = static_cast<ConstType*>(t)->inner;
      if (!t || t->kind != NodeKind::NamedType || static_cast<NamedType*>(t)->name.parts.size() != 1)
        return false;
      uint32_t symbol = static_cast<NamedType*>(t)->name.parts[0].symbol;
      if (symbol == UINT32_MAX)
        return false;
      std::string_view name = symbols.name(symbol);
      if (name != "GUID" && name != "IID" && name != "CLSID" && name != "WICPixelFormatGUID")
        return false;
      // (an IID_ or CLSID_ name is passed by address by its name, with the SDK's ids: one the program declares, its
      // `&` written twice, `&&IID_IThing`)
      const QualifiedName& spelled = static_cast<NameExpr*>(e)->name;
      std::string_view variable = spelled.parts.size() && spelled.parts[spelled.parts.size() - 1].symbol != UINT32_MAX ? symbols.name(spelled.parts[spelled.parts.size() - 1].symbol) : "";
      return variable.rfind("IID_", 0) != 0 && variable.rfind("CLSID_", 0) != 0;
    }
    // `output << this->tagsByTagNumber.size()`: a std container's size() is a size_t in C++ and an
    // int in kpp (docs/stdlib/common.md), which a serialiser's operator<< writes in 4 bytes instead
    // of 8: the game's complete-mode saves (its CRCs, desync reports) came out other than the C++
    // build's (TagManager::save, 4 bytes short per force). Written `size_t(...)` where it is the
    // right operand of a <<, the place where C++ code sends a size on by its type (a printf-style
    // argument is widenFormatArguments's, by its format; the game's
    // saveContainerSize and saveSpaceOptimized take it as a FullType). length() and count(k) alike,
    // and wherever the declarations say the container's type (typeOfExpr): CustomGui::save's
    // `item.second.size()` of a map's std::set put the heuristic CRC 4 bytes short per mod.
    // A std container, written so or through an alias of one, or a class derived from one
    // (ScheduleRecords : std::vector<ScheduleRecord>): whose size() is the library's int.
    static const std::set<std::string_view>& stdContainerNames()
    {
      static const std::set<std::string_view> containers = {
        "vector", "deque", "list", "map", "multimap", "set", "multiset", "unordered_map", "unordered_multimap", "unordered_set",
        "unordered_multiset", "string", "wstring", "u16string", "u32string", "string_view", "wstring_view", "array", "bitset", "span",
        "queue", "stack", "priority_queue"};
      return containers;
    }
    bool isStdContainerType(Type* type)
    {
      NamedType* named = stdTemplateOf(type, 0);
      return named && stdContainerNames().count(stdTemplateName(named)) != 0;
    }
    // Whether a type is written as one of std's: `std::string`, or one of names bare, `string`, that nothing of the program
    // declares but a `using std::string;`: std's, found through that or a `using namespace std;` where it is written, as
    // the token pass names it (stdFoundAt).
    bool namesStdType(const NamedType* named, const std::set<std::string_view>& names) const
    {
      auto ofStd = [&](const QualifiedName& n)
      {
        return n.parts.size() == 2 && n.parts[0].symbol != UINT32_MAX && n.parts[1].symbol != UINT32_MAX &&
               symbols.name(n.parts[0].symbol) == "std" && names.count(symbols.name(n.parts[1].symbol));
      };
      if (ofStd(named->name))
        return true;
      const Decl* d = named->resolved;
      return named->name.parts.size() == 1 && named->name.parts[0].symbol != UINT32_MAX && names.count(symbols.name(named->name.parts[0].symbol)) &&
             (!d || (d->kind == NodeKind::UsingNameDecl && !static_cast<const UsingNameDecl*>(d)->isEnum &&
                     ofStd(static_cast<const UsingNameDecl*>(d)->name)));
    }
    // The std container (or std::pair) a type names, written so, through aliases or as a base class:
    // the NamedType whose last part carries its template arguments. Null for any other type.
    NamedType* stdTemplateOf(Type* type, int depth)
    {
      while (type && (type->kind == NodeKind::ConstType || type->kind == NodeKind::LRefType || type->kind == NodeKind::RRefType))
        type = type->kind == NodeKind::ConstType ? static_cast<ConstType*>(type)->inner
             : type->kind == NodeKind::LRefType  ? static_cast<LRefType*>(type)->referenced
                                                 : static_cast<RRefType*>(type)->referenced;
      if (!type || type->kind != NodeKind::NamedType || depth > 8)
        return nullptr;
      auto* named = static_cast<NamedType*>(type);
      const QualifiedName& name = named->name;
      if (name.parts.size() == 2 && name.parts[0].symbol != UINT32_MAX && name.parts[1].symbol != UINT32_MAX &&
          symbols.name(name.parts[0].symbol) == "std")
        return named;
      static const std::set<std::string_view> pair = {"pair"};
      if (namesStdType(named, stdContainerNames()) || namesStdType(named, pair)) // (`vector<string>` bare)
        return named;
      Decl* d = named->resolved;
      if (!d)
        return nullptr;
      if (d->kind == NodeKind::UsingAliasDecl)
        return stdTemplateOf(static_cast<UsingAliasDecl*>(d)->type, depth + 1);
      if (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
        return stdTemplateOf(static_cast<VariableDecl*>(d)->type, depth + 1);
      if (d->kind == NodeKind::ClassDecl)
        for (const ClassDecl::Base& b : static_cast<ClassDecl*>(d)->bases)
          if (NamedType* base = stdTemplateOf(b.type, depth + 1))
            return base;
      return nullptr;
    }
    std::string_view stdTemplateName(NamedType* named) { return symbols.name(named->name.last().symbol); }
    Type* stdTemplateArg(NamedType* named, uint32_t i)
    {
      const NamePart& part = named->name.last();
      Node* arg = i < part.templateArgs.size() ? part.templateArgs[i] : nullptr;
      return arg && arg->kind <= NodeKind::PackType ? static_cast<Type*>(arg) : nullptr;
    }
    // What an expression is, as far as the declarations say: a type, or a std::pair's (a map element's)
    // two types; an iterator's element (begin(), find()) is the same with `iterator` set. The type of
    // an auto variable is its initialiser's or, for a range-for's, its range's element.
    struct SeenType
    {
      bool known() const { return type || first; }

      Type* type = nullptr;
      Type* first = nullptr;
      Type* second = nullptr;
      bool iterator = false;
      const ParsedFile* file = nullptr; // the file the types are written in: their tokens are its
    };
    std::map<Decl*, Expr*> rangeForRanges; // a range-for's variable: its range
    // A std container's element: a map's key and value pair, an array's or a sequence's T.
    SeenType elementOf(const SeenType& of)
    {
      SeenType element;
      element.file = of.file;
      if (!of.type)
        return element;
      Type* t = of.type;
      while (t && (t->kind == NodeKind::ConstType || t->kind == NodeKind::LRefType))
        t = t->kind == NodeKind::ConstType ? static_cast<ConstType*>(t)->inner : static_cast<LRefType*>(t)->referenced;
      if (t && t->kind == NodeKind::ArrayType)
      {
        element.type = static_cast<ArrayType*>(t)->element;
        return element;
      }
      NamedType* named = stdTemplateOf(t, 0);
      if (!named)
        return element;
      std::string_view name = stdTemplateName(named);
      if (name == "map" || name == "multimap" || name == "unordered_map" || name == "unordered_multimap")
      {
        element.first = stdTemplateArg(named, 0);
        element.second = stdTemplateArg(named, 1);
      }
      else if (name == "vector" || name == "deque" || name == "list" || name == "set" || name == "multiset" || name == "unordered_set" ||
               name == "unordered_multiset" || name == "array" || name == "span")
        element.type = stdTemplateArg(named, 0);
      return element;
    }
    SeenType typeOfDecl(Decl* d, int depth)
    {
      SeenType seen;
      if (!d || depth > 16)
        return seen;
      Type* type = d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d)->type
                 : d->kind == NodeKind::ParamDecl    ? static_cast<ParamDecl*>(d)->type
                                                     : nullptr;
      Type* t = type;
      while (t && (t->kind == NodeKind::ConstType || t->kind == NodeKind::LRefType || t->kind == NodeKind::RRefType))
        t = t->kind == NodeKind::ConstType ? static_cast<ConstType*>(t)->inner
          : t->kind == NodeKind::LRefType  ? static_cast<LRefType*>(t)->referenced
                                           : static_cast<RRefType*>(t)->referenced;
      if (!t || t->kind != NodeKind::AutoType)
      {
        seen.type = type;
        seen.file = d->file;
        return seen;
      }
      if (auto it = rangeForRanges.find(d); it != rangeForRanges.end())
        return elementOf(typeOfExpr(it->second, depth + 1));
      if (d->kind == NodeKind::VariableDecl)
        if (Expr* init = static_cast<VariableDecl*>(d)->init)
          return typeOfExpr(init, depth + 1);
      return seen;
    }
    SeenType typeOfExpr(Expr* e, int depth)
    {
      SeenType seen;
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      if (!e || depth > 16)
        return seen;
      switch (e->kind)
      {
        case NodeKind::NameExpr: return typeOfDecl(static_cast<NameExpr*>(e)->resolved, depth + 1);
        case NodeKind::MemberExpr:
        {
          auto* member = static_cast<MemberExpr*>(e);
          if (member->resolved)
            return typeOfDecl(member->resolved, depth + 1);
          if (member->member.parts.size() != 1 || member->member.parts[0].symbol == UINT32_MAX)
            return seen;
          // `item.second` of a map element, `it->first` of a map iterator, `pair.first` of a std::pair.
          SeenType base = typeOfExpr(member->base, depth + 1);
          if ((member->op == P::Arrow) != base.iterator)
            return seen;
          if (!base.first && base.type)
            if (NamedType* named = stdTemplateOf(base.type, 0); named && stdTemplateName(named) == "pair")
            {
              base.first = stdTemplateArg(named, 0);
              base.second = stdTemplateArg(named, 1);
            }
          std::string_view name = symbols.name(member->member.parts[0].symbol);
          seen.type = name == "first" ? base.first : name == "second" ? base.second : nullptr;
          seen.file = base.file;
          return seen;
        }
        case NodeKind::IndexExpr:
        {
          auto* index = static_cast<IndexExpr*>(e);
          SeenType base = typeOfExpr(index->base, depth + 1);
          SeenType element = elementOf(base);
          if (element.first) // a map's [] is its value
          {
            seen.type = element.second;
            seen.file = element.file;
          }
          else
            seen = element;
          return seen;
        }
        case NodeKind::UnaryExpr:
        {
          auto* unary = static_cast<UnaryExpr*>(e);
          if (P(unary->op) != P::Star)
            return seen;
          SeenType operand = typeOfExpr(unary->operand, depth + 1);
          if (!operand.iterator)
          {
            // A pointer's object: `*path` of a `std::string* path` is a std::string (OpenTTD's fios.cpp, `*_fios_path +=
            // item->name`, whose += was left as it is until 2026-12-02: "std::String has no operator+=").
            Type* pointer = operand.type;
            while (pointer && pointer->kind == NodeKind::ConstType)
              pointer = static_cast<ConstType*>(pointer)->inner;
            if (!pointer || pointer->kind != NodeKind::PointerType)
              return seen;
            seen.type = static_cast<PointerType*>(pointer)->pointee;
            seen.file = operand.file;
            return seen;
          }
          operand.iterator = false;
          return operand;
        }
        case NodeKind::CallExpr:
        {
          // A std container's front() / back() / at(i): its element; begin() / find(k): an iterator to one.
          auto* call = static_cast<CallExpr*>(e);
          if (call->callee->kind != NodeKind::MemberExpr)
            return seen;
          auto* member = static_cast<MemberExpr*>(call->callee);
          if (member->op == P::Arrow || member->member.parts.size() != 1 || member->member.parts[0].symbol == UINT32_MAX)
            return seen;
          std::string_view name = symbols.name(member->member.parts[0].symbol);
          bool access = name == "front" || name == "back" || name == "at";
          bool iterator = name == "begin" || name == "cbegin" || name == "find" || name == "lower_bound" || name == "upper_bound";
          if (!access && !iterator)
            return seen;
          SeenType base = typeOfExpr(member->base, depth + 1);
          if (!base.type || base.iterator || !stdTemplateOf(base.type, 0))
            return seen;
          seen = elementOf(base);
          if (name == "at" && seen.first)
            seen = SeenType{seen.second, nullptr, nullptr, false, seen.file};
          seen.iterator = iterator;
          return seen;
        }
        default: return seen;
      }
    }
    // A class's member type alias (`using size_type = ...`, `typedef ... size_type`) named symbol.
    Type* memberAlias(ClassDecl* c, uint32_t symbol)
    {
      for (Decl* m : c->members)
        if (m->kind == NodeKind::UsingAliasDecl && static_cast<UsingAliasDecl*>(m)->name == symbol)
          return static_cast<UsingAliasDecl*>(m)->type;
        else if (m->kind == NodeKind::VariableDecl && (m->flags & DF_Typedef) && static_cast<VariableDecl*>(m)->name.parts.size() == 1 &&
                 static_cast<VariableDecl*>(m)->name.parts[0].symbol == symbol)
          return static_cast<VariableDecl*>(m)->type;
      return nullptr;
    }
    // A std container's size_type, as class c names it: `std::vector<T>::size_type`,
    // `container_type::size_type` of a member alias of one, or a member alias of either (FlatSet's
    // `using size_type = typename container_type::size_type;`).
    bool isStdSizeType(Type* type, ClassDecl* c, int depth)
    {
      if (!type || type->kind != NodeKind::NamedType || depth > 8)
        return false;
      const QualifiedName& name = static_cast<NamedType*>(type)->name;
      for (const NamePart& part : name.parts)
        if (part.symbol == UINT32_MAX)
          return false;
      if (name.parts.size() == 1)
        return isStdSizeType(memberAlias(c, name.parts[0].symbol), c, depth + 1);
      if (symbols.name(name.last().symbol) != "size_type")
        return false;
      if (name.parts.size() == 3 && symbols.name(name.parts[0].symbol) == "std")
        return stdContainerNames().count(symbols.name(name.parts[1].symbol)) != 0;
      return name.parts.size() == 2 && isStdContainerType(memberAlias(c, name.parts[0].symbol));
    }
    // The game's class whose size() (or length(), count()) returns its std container's size_type: a
    // size_t in C++, the library's int in kpp, as a std container's own.
    bool returnsStdSizeType(Type* type, std::string_view function)
    {
      while (type && (type->kind == NodeKind::ConstType || type->kind == NodeKind::LRefType))
        type = type->kind == NodeKind::ConstType ? static_cast<ConstType*>(type)->inner : static_cast<LRefType*>(type)->referenced;
      Decl* d = type && type->kind == NodeKind::NamedType ? static_cast<NamedType*>(type)->resolved : nullptr;
      for (int depth = 0; d && d->kind == NodeKind::UsingAliasDecl && depth < 8; ++depth)
      {
        Type* aliased = static_cast<UsingAliasDecl*>(d)->type;
        d = aliased && aliased->kind == NodeKind::NamedType ? static_cast<NamedType*>(aliased)->resolved : nullptr;
      }
      if (!d || d->kind != NodeKind::ClassDecl)
        return false;
      auto* c = static_cast<ClassDecl*>(d);
      for (Decl* m : c->members)
        if (m->kind == NodeKind::FunctionDecl)
        {
          auto* f = static_cast<FunctionDecl*>(m);
          if (f->name.parts.size() == 1 && f->name.parts[0].symbol != UINT32_MAX && symbols.name(f->name.parts[0].symbol) == function)
            return isStdSizeType(f->returnType, c, 0);
        }
      return false;
    }
    // An expression's type for the std::string rewrites: a cast's own type (`std::string(name) += '_'`),
    // a call's function's return type, else what the declarations say.
    Type* plainTypeOf(Expr* e)
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      if (!e)
        return nullptr;
      if (e->kind == NodeKind::CastExpr)
        return static_cast<CastExpr*>(e)->type;
      if (e->kind == NodeKind::NamedCastExpr)
        return static_cast<NamedCastExpr*>(e)->type;
      if (e->kind == NodeKind::FunctionalCastExpr)
        return static_cast<FunctionalCastExpr*>(e)->type;
      if (e->kind == NodeKind::CallExpr)
      {
        Expr* callee = static_cast<CallExpr*>(e)->callee;
        Decl* f = callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(callee)->resolved
                : callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(callee)->resolved
                                                       : nullptr;
        if (f && f->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(f)->returnType)
          return static_cast<FunctionDecl*>(f)->returnType;
      }
      return typeOfExpr(e, 0).type;
    }
    // Whether a type is C++'s std::string (or wstring, u16string, u32string, basic_string, or an alias of
    // one): kpp's String and WString, which append with `<<` (design.md 14: String has no +=).
    bool isStdStringType(Type* type, int depth = 0)
    {
      while (type && (type->kind == NodeKind::ConstType || type->kind == NodeKind::LRefType || type->kind == NodeKind::RRefType))
        type = type->kind == NodeKind::ConstType ? static_cast<ConstType*>(type)->inner
             : type->kind == NodeKind::LRefType  ? static_cast<LRefType*>(type)->referenced
                                                 : static_cast<RRefType*>(type)->referenced;
      if (!type || depth > 8 || type->kind != NodeKind::NamedType)
        return false;
      auto* named = static_cast<NamedType*>(type);
      const QualifiedName& name = named->name;
      for (const NamePart& part : name.parts)
        if (part.symbol == UINT32_MAX)
          return false;
      static const std::set<std::string_view> strings = {"string", "wstring", "u16string", "u32string", "basic_string"};
      if (namesStdType(named, strings))
        return true;
      Decl* d = named->resolved;
      if (d && d->kind == NodeKind::UsingAliasDecl)
        return isStdStringType(static_cast<UsingAliasDecl*>(d)->type, depth + 1);
      if (d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
        return isStdStringType(static_cast<VariableDecl*>(d)->type, depth + 1);
      return false;
    }
    // Whether an expression is a std::string: of such a type, a temporary made by naming the type
    // (`std::string(name) += '_'`, a call of the class or an alias of it), a `+=` on one, which
    // returns it (`(key += '_') += name`), or the one a pointer points to (re2's `*t += StringPrintf(...)` of a
    // `std::string* t`).
    bool isStdStringExpr(Expr* e)
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      if (!e)
        return false;
      if (e->kind == NodeKind::UnaryExpr && P(static_cast<UnaryExpr*>(e)->op) == P::Star && !static_cast<UnaryExpr*>(e)->isKeyword &&
          !static_cast<UnaryExpr*>(e)->postfix)
      {
        Type* pointer = plainTypeOf(static_cast<UnaryExpr*>(e)->operand);
        while (pointer && (pointer->kind == NodeKind::ConstType || pointer->kind == NodeKind::LRefType || pointer->kind == NodeKind::RRefType))
          pointer = pointer->kind == NodeKind::ConstType ? static_cast<ConstType*>(pointer)->inner
                  : pointer->kind == NodeKind::LRefType  ? static_cast<LRefType*>(pointer)->referenced
                                                         : static_cast<RRefType*>(pointer)->referenced;
        if (pointer && pointer->kind == NodeKind::PointerType && isStdStringType(static_cast<PointerType*>(pointer)->pointee))
          return true;
      }
      if (e->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(e)->isKeyword &&
          P(static_cast<BinaryExpr*>(e)->op) == P::PlusAssign)
        return isStdStringExpr(static_cast<BinaryExpr*>(e)->lhs);
      // (`std::string("curl_multi_perform failed - ") + curl_multi_strerror(code)`)
      if (e->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(e)->isKeyword && P(static_cast<BinaryExpr*>(e)->op) == P::Plus)
        return isStdStringExpr(static_cast<BinaryExpr*>(e)->lhs) || isStdStringExpr(static_cast<BinaryExpr*>(e)->rhs);
      if (e->kind == NodeKind::CallExpr && static_cast<CallExpr*>(e)->callee->kind == NodeKind::NameExpr)
      {
        auto* callee = static_cast<NameExpr*>(static_cast<CallExpr*>(e)->callee);
        if (!callee->resolved || callee->resolved->kind != NodeKind::FunctionDecl)
        {
          NamedType named{};
          named.kind = NodeKind::NamedType;
          named.name = callee->name;
          named.resolved = callee->resolved;
          if (isStdStringType(&named))
            return true;
        }
      }
      return isStdStringType(plainTypeOf(e));
    }
    // Whether `text << right`, as `text += right` of a std::string at offset is written, may call an operator<< of the
    // program's: one of a namespace around it, one that a using-directive there finds, or one of the right side's class or its
    // namespace, which takes a std::string on its left, by a template's parameter too, and the right side or what that
    // converts to. The library's takes a Text, whose pieces come after every conversion (design.md 14).
    bool ownAppendFoundAt(uint32_t offset, Type* right)
    {
      if (!namespaceOperators)
        return false;
      const Decl* given = namedTypeDecl(right);
      if (given && given->kind != NodeKind::ClassDecl)
        given = nullptr;
      // (the class of the right side's type, or one of its bases)
      std::function<bool(const Decl*, const Decl*, int)> derives = [&](const Decl* from, const Decl* to, int depth)
      {
        if (!from || from->kind != NodeKind::ClassDecl || depth > 8)
          return false;
        const Span<ClassDecl::Base>& bases = static_cast<const ClassDecl*>(from)->bases;
        return from == to || std::any_of(bases.begin(), bases.end(), [&](const ClassDecl::Base& base)
                             {
                               return derives(namedTypeDecl(base.type), to, depth + 1);
                             });
      };
      auto converts = [&](const Decl* to)
      {
        const Span<Decl*>& members = static_cast<const ClassDecl*>(to)->members;
        return std::any_of(members.begin(), members.end(), [&](Decl* m)
        {
          return m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor) && !(m->flags & DF_Explicit) &&
                 convertingConstructor(static_cast<FunctionDecl*>(m));
        });
      };
      auto takes = [&](const FunctionDecl* f)
      {
        if (f->name.empty() || f->name.last().special != 2 || P(f->name.last().opToken) != P::Shl || f->params.size() != 2 ||
            f->params[0]->kind != NodeKind::ParamDecl || f->params[1]->kind != NodeKind::ParamDecl)
          return false;
        Type* left = static_cast<ParamDecl*>(f->params[0])->type;
        const Decl* leftDecl = namedTypeDecl(left);
        if (!isStdStringType(left) && !(leftDecl && leftDecl->kind == NodeKind::TemplateParamDecl))
          return false;
        const Decl* taken = namedTypeDecl(static_cast<ParamDecl*>(f->params[1])->type);
        return !taken || (taken->kind != NodeKind::ClassDecl && taken->kind != NodeKind::EnumDecl) ||
               (taken->kind == NodeKind::ClassDecl && (derives(given, taken, 0) || converts(taken)));
      };
      std::vector<std::string> pending;
      std::set<std::string> seen;
      auto look = [&](const std::string& space)
      {
        if (seen.insert(space).second)
          pending.push_back(space);
      };
      for (std::string space = namespaceAround(offset); !space.empty(); space = keyAround(space))
        look(space);
      look("");
      for (const DirectiveRange& r : directiveRanges)
        if (r.begin <= offset && offset < r.end)
          look(r.key);
      if (given)
      {
        std::string space;
        for (const std::string& name : namespaceNamesAround(given, symbols))
          space = namespaceKey(space, name);
        look(space);
        for (const Decl* m : static_cast<const ClassDecl*>(given)->members)
          if ((m->flags & DF_Friend) && m->kind == NodeKind::FunctionDecl && takes(static_cast<const FunctionDecl*>(m)))
            return true;
      }
      while (!pending.empty())
      {
        const std::string space = std::move(pending.back());
        pending.pop_back();
        if (auto own = namespaceOperators->find(space);
            own != namespaceOperators->end() && std::any_of(own->second.begin(), own->second.end(), takes))
          return true;
        if (namespaceDirectives)
          if (auto nominated = namespaceDirectives->find(space); nominated != namespaceDirectives->end())
            for (const std::string& next : nominated->second)
              look(next);
        for (const std::string& next : inlineNamespacesOf(space))
          look(next);
      }
      return false;
    }
    // Whether a type is an integer other than char, which C++ appends to a std::string as one char and
    // kpp's `<<` as its digits (unsigned char, uint8_t, int...).
    bool isNonCharInteger(Type* type, int depth = 0)
    {
      while (type && type->kind == NodeKind::ConstType)
        type = static_cast<ConstType*>(type)->inner;
      if (!type || depth > 8)
        return false;
      if (type->kind == NodeKind::BuiltinType)
      {
        auto* b = static_cast<BuiltinType*>(type);
        if (b->keyword == Kw::char_)
          return b->isUnsigned || b->isSigned;
        return b->keyword == Kw::int_ || b->keyword == Kw::short_ || b->keyword == Kw::long_ || b->keyword == Kw::unsigned_ ||
               b->keyword == Kw::signed_ || b->keyword == Kw::bool_;
      }
      if (type->kind != NodeKind::NamedType)
        return false;
      auto* named = static_cast<NamedType*>(type);
      if (!named->name.parts.empty() && named->name.last().symbol != UINT32_MAX)
      {
        static const std::set<std::string_view> integers = {"uint8_t", "int8_t", "uint16_t", "int16_t", "uint32_t", "int32_t", "uint64_t",
                                                            "int64_t", "size_t", "intmax_t", "uintmax_t", "u8", "i8", "u16", "i16", "u32", "i32", "u64",
                                                            "i64"};
        if (integers.count(symbols.name(named->name.last().symbol)))
          return true;
      }
      Decl* d = named->resolved;
      if (d && d->kind == NodeKind::UsingAliasDecl)
        return isNonCharInteger(static_cast<UsingAliasDecl*>(d)->type, depth + 1);
      if (d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
        return isNonCharInteger(static_cast<VariableDecl*>(d)->type, depth + 1);
      return false;
    }
    // A std container's iterator type, as the code at owner names it: `std::vector<T>::iterator`, or
    // `WidgetArray::iterator` where WidgetArray is an alias of one in owner or a class or namespace
    // around it (Agui's visible_iterator). Its operator* and operator-> are a pointer's in kpp.
    bool isStdIteratorType(Type* type, Decl* owner)
    {
      while (type && type->kind == NodeKind::ConstType)
        type = static_cast<ConstType*>(type)->inner;
      if (!type || type->kind != NodeKind::NamedType)
        return false;
      const QualifiedName& name = static_cast<NamedType*>(type)->name;
      for (const NamePart& part : name.parts)
        if (part.symbol == UINT32_MAX)
          return false;
      std::string_view last = symbols.name(name.last().symbol);
      if (last != "iterator" && last != "const_iterator" && last != "reverse_iterator" && last != "const_reverse_iterator")
        return false;
      if (name.parts.size() == 3 && symbols.name(name.parts[0].symbol) == "std")
        return stdContainerNames().count(symbols.name(name.parts[1].symbol)) != 0;
      if (name.parts.size() != 2)
        return false;
      for (Decl* d = owner; d; d = d->parent)
        if (d->kind == NodeKind::ClassDecl)
        {
          if (Type* alias = memberAlias(static_cast<ClassDecl*>(d), name.parts[0].symbol))
            return isStdContainerType(alias);
        }
        else if (d->kind == NodeKind::NamespaceDecl)
          for (Decl* member : static_cast<NamespaceDecl*>(d)->decls)
            if (member->kind == NodeKind::UsingAliasDecl && static_cast<UsingAliasDecl*>(member)->name == name.parts[0].symbol)
              return isStdContainerType(static_cast<UsingAliasDecl*>(member)->type);
      return false;
    }
    // Whether e is `x.size()`, `x.length()` or `x.count(k)` of a std container: a size_t in C++
    // (64 bits), whatever the library's ContainerSize is.
    bool isStdSizeCall(Expr* e)
    {
      if (!e || e->kind != NodeKind::CallExpr)
        return false;
      auto* call = static_cast<CallExpr*>(e);
      if (call->callee->kind != NodeKind::MemberExpr)
        return false;
      auto* member = static_cast<MemberExpr*>(call->callee);
      if (member->member.parts.size() != 1 || member->member.parts[0].symbol == UINT32_MAX)
        return false;
      std::string_view name = symbols.name(member->member.parts[0].symbol);
      if (!(call->args.size() == 0 && (name == "size" || name == "length")) && !(call->args.size() == 1 && name == "count"))
        return false;
      Expr* base = member->base;
      while (base && base->kind == NodeKind::ParenExpr)
        base = static_cast<ParenExpr*>(base)->inner;
      SeenType type = typeOfExpr(base, 0);
      return (member->op == P::Arrow) == type.iterator && (isStdContainerType(type.type) || returnsStdSizeType(type.type, name));
    }
    // `output << x.size()`, `x.length()`, `x.count(k)` of a std container: written size_t(...).
    void sizeAsSizeT(Expr* e)
    {
      if (!isStdSizeCall(e))
        return;
      auto* call = static_cast<CallExpr*>(e);
      Expr* base = static_cast<MemberExpr*>(call->callee)->base;
      while (base && base->kind == NodeKind::ParenExpr)
        base = static_cast<ParenExpr*>(base)->inner;
      // The call's first token is its base's leftmost one (a CallExpr's own token is its parenthesis),
      // its last the `)` that closes that parenthesis.
      Expr* leftmost = base;
      while (leftmost)
        if (leftmost->kind == NodeKind::MemberExpr)
          leftmost = static_cast<MemberExpr*>(leftmost)->base;
        else if (leftmost->kind == NodeKind::IndexExpr)
          leftmost = static_cast<IndexExpr*>(leftmost)->base;
        else if (leftmost->kind == NodeKind::CallExpr)
          leftmost = static_cast<CallExpr*>(leftmost)->callee;
        else
          break;
      if (!leftmost)
        return;
      uint32_t first = leftmost->token;
      uint32_t close = call->token;
      if (close >= toks.size() || !toks[close].is(P::LParen))
        return;
      for (int depth = 0; close < toks.size(); ++close)
        if (toks[close].is(P::LParen))
          ++depth;
        else if (toks[close].is(P::RParen) && --depth == 0)
          break;
      if (close >= toks.size())
        return;
      // The closing one replaces the call's own `)`: an insert after it would fall where a macro's
      // rewrite replaces the macro's `)` (`LOG_INFO("%zu", v.size())`), which takes it.
      insert(toks[first].offset, "size_t(");
      replace(toks[close].offset, toks[close].length, "))");
      counts.add("std container sizes written size_t");
    }
    // (library: as variantOfType's)
    const VariantInfo* variantOfExpr(Expr* e, bool* library = nullptr)
    {
      if (!variants || !e)
        return nullptr;
      while (e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      if (e->kind == NodeKind::UnaryExpr && P(static_cast<UnaryExpr*>(e)->op) == P::Amp)
        return variantOfExpr(static_cast<UnaryExpr*>(e)->operand, library); // get_if<T>(&x)
      Decl* d = e->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(e)->resolved
              : e->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(e)->resolved
                                                : nullptr;
      if (e->kind == NodeKind::CallExpr)
      {
        Expr* callee = static_cast<CallExpr*>(e)->callee;
        Decl* f = callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(callee)->resolved
                : callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(callee)->resolved
                                                       : nullptr;
        if (f && f->kind == NodeKind::FunctionDecl)
          return variantOfType(static_cast<FunctionDecl*>(f)->returnType, f->file, library);
      }
      if (d)
        if (auto it = variants->byDecl.find(d); it != variants->byDecl.end())
          return &variants->all[it->second]; // a member declared as std::variant<...>
      // A variable or parameter by its declared type; a range-for's `auto` one, an element (`table[i]`) or a std
      // container's front() by its container's (OpenTTD's `for (const auto &cl : _default_climate_cargo[l])` of a
      // `std::variant<CargoLabel, int>` array's row).
      SeenType seen = typeOfExpr(e, 0);
      return seen.type && !seen.first && !seen.iterator ? variantOfType(seen.type, seen.file, library) : nullptr;
    }

    // `std::get<T>(x)` and its relatives at token i (`std`): recorded with the call's arguments; run()
    // rewrites it when it knows the variant. std::get<0>(tuple) and the like are no variant uses.
    void recordVariantUse(const std::string& name, uint32_t i)
    {
      VariantUse use;
      use.kind = name;
      use.begin = toks[i].offset;
      use.calleeToken = i;
      uint32_t open = i + 3;
      if (name != "visit")
      {
        if (!toks[open].is(P::Less))
          return;
        uint32_t close = open + 1;
        for (int depth = 0; close < toks.size(); ++close)
        {
          if (toks[close].is(P::Less))
            ++depth;
          else if (toks[close].is(P::Greater) || toks[close].is(P::Shr))
          {
            if (depth == 0)
              break;
            depth -= toks[close].is(P::Shr) ? 2 : 1;
            if (depth < 0)
              break;
          }
          else if (toks[close].is(P::Semi))
            return;
        }
        if (close >= toks.size() || close == open + 1)
          return;
        use.typeSpelling = normalizedSpelling(text.substr(toks[open + 1].offset, endOffset(close - 1) - toks[open + 1].offset));
        use.typeBegin = toks[open + 1].offset;
        use.typeEnd = endOffset(close - 1);
        bool anyAlternative = false;
        for (const VariantInfo& v : variants->all)
          anyAlternative = anyAlternative || (alternativeFor(v, use.typeSpelling) && variantSeenHere(v));
        // `std::get<IDType>(this->extraData)` in a template: no alternative is spelled IDType, and
        // the union's generic accessors serve it once the argument's variant is known (run()).
        use.noAlternative = !anyAlternative;
        open = close + 1;
      }
      if (open >= toks.size() || !toks[open].is(P::LParen))
        return;
      const std::vector<std::pair<uint32_t, uint32_t>> ranges = argumentRanges(open + 1);
      if (ranges.empty() || ranges.back().second >= toks.size() || !toks[ranges.back().second].is(P::RParen) || ranges.back().first == ranges.back().second)
        return;
      for (const auto& [first, end] : ranges)
        use.args.push_back({toks[first].offset, endOffset(end - 1)});
      use.end = endOffset(ranges.back().second);
      variantUses.push_back(std::move(use));
    }

    // An alternative's type as the union enum lists it. Inside the union, its alternatives' names
    // come first, so a name in the type spelled like one of them (`Patrolling` next to the
    // alternative Patrolling, `EntityWithQualityID` in `Pair<EntityWithQualityID, ...>`) is written
    // qualified: by the scope C++ finds it in at offset (variantNameScope), or as global. global: the union is
    // declared in the global namespace (an anonymous variant's), so is every name a scope around offset
    // declares (`IndustryTileSpec`'s own types, a namespace's), or a namespace a using-directive there names: a header's
    // `using namespace b;` in namespace outer::a has `std::variant<Thing, char>` there of outer::b's Thing, where a
    // global Thing is not hidden. (Until 2026-12-14 only the scopes' own: written Thing, the union held the global one.)
    std::string qualifiedAlternativeType(const std::string& type, const VariantInfo& info, uint32_t offset, bool global = false) const
    {
      std::string out;
      for (size_t i = 0; i < type.size();)
      {
        if (!isalpha((unsigned char)type[i]) && type[i] != '_')
        {
          out += type[i++];
          continue;
        }
        size_t e = i;
        while (e < type.size() && isIdentChar(type[e]))
          ++e;
        std::string id = type.substr(i, e - i);
        size_t p = out.size();
        while (p > 0 && out[p - 1] == ' ')
          --p;
        bool laterPart = p >= 2 && out[p - 1] == ':' && out[p - 2] == ':'; // `A::id`: qualified already
        bool collides = false;
        for (const VariantAlternative& a : info.alternatives)
          collides = collides || (!laterPart && a.name == id);
        // (a local class's member's union: a name that a local class around it declares is written through the innermost
        // that does, one that a class of the function's body is, as written: neither has a qualified name. Until
        // 2026-12-15 the first was found as a namespace's: Blender's geometry_fields.cc's local `struct AddResult { struct
        // Single {...}; struct Array {...}; std::variant<Single, Array> new_data; }` had `{Single, ::Single}, {Array,
        // ::blender::Array}`, and where a namespace has a class of the name, the union held it, without an error.)
        if (collides && !info.classesAround.empty())
        {
          auto around = std::find_if(info.classesAround.rbegin(), info.classesAround.rend(), [&](const auto& c) { return c.second.count(id) != 0; });
          if (around != info.classesAround.rend() || info.localTypes.count(id))
          {
            out += (around != info.classesAround.rend() ? around->first : std::string()) + id;
            i = e;
            continue;
          }
        }
        std::string scope;
        if ((collides || (global && !laterPart)) && scopeNames)
          scope = variantNameScope(id, offset, variantScopesHere());
        if (collides || !scope.empty())
          out += scope == "::" ? scope : "::" + scope; // ("::", an unnamed namespace's at the top: the global one's)
        out += id;
        i = e;
      }
      return out;
    }

    // variantConstruction's `std::in_place_type<T>` and `std::in_place_index<I>` in a macro's expansion, where there are
    // no expressions (OpenTTD's table/settings.h: `#define NSD(type, ...) SettingVariant { std::in_place_type<type##
    // SettingDesc>, __VA_ARGS__ }`, its 427 uses): by the text, as the first argument of `V(...)` or `V{...}` where V is
    // one converted variant's union as written (qualified or not) and T one of its alternatives' types as the
    // variant's declaration spells it. Anything else stays as written, an error ("'std::in_place_type' is not declared").
    std::string rewriteVariantText(const std::string& t)
    {
      if (!variants || variants->all.empty() || t.find("in_place_") == std::string::npos)
        return t;
      std::string out;
      size_t from = 0;
      for (size_t i = 0; i < t.size(); ++i)
      {
        if (size_t end = commentEnd(t, i); end != std::string::npos)
        {
          i = end - 1; // (a comment is no code, and a quote in it opens no literal)
          continue;
        }
        if (t[i] == '"' || (t[i] == '\'' && !isDigitSeparator(t, i)))
        {
          // (a literal is no code: past its end, a raw one's at its delimiter)
          size_t end = t[i] == '"' ? rawStringEnd(t, i) : std::string::npos;
          if (end == std::string::npos)
          {
            for (end = i + 1; end < t.size() && t[end] != t[i];)
              end += t[end] == '\\' ? 2 : 1;
            ++end;
          }
          i = std::min(end, t.size()) - 1;
          continue;
        }
        bool index = t.compare(i, 15, "in_place_index<") == 0, type = t.compare(i, 14, "in_place_type<") == 0;
        if (!index && !type)
          continue;
        size_t start = i >= 5 && t.compare(i - 5, 5, "std::") == 0 ? i - 5 : i;
        if (start > 0 && (isIdentChar(t[start - 1]) || t[start - 1] == ':'))
          continue;
        // the template argument, to its `>`
        size_t argument = i + (index ? 15 : 14), close = argument;
        bool closed = false;
        for (int depth = 0; close < t.size() && !closed; ++close)
          if (t[close] == '<' || t[close] == '(')
            ++depth;
          else if (t[close] == '>' || t[close] == ')')
            closed = depth-- == 0;
          else if (t[close] == ';' || t[close] == '{' || t[close] == '}' || t[close] == '"')
            break;
        if (!closed || t[--close] != '>')
          continue;
        // the first argument of `V(...)` or `V{...}`
        size_t after = t.find_first_not_of(" \t\r\n", close + 1);
        size_t opener = start == 0 ? std::string::npos : t.find_last_not_of(" \t\r\n", start - 1);
        if (after == std::string::npos || (t[after] != ',' && t[after] != ')' && t[after] != '}') || opener == std::string::npos ||
            opener == 0 || (t[opener] != '(' && t[opener] != '{'))
          continue;
        size_t nameEnd = t.find_last_not_of(" \t\r\n", opener - 1), nameStart = nameEnd + 1;
        if (nameEnd == std::string::npos)
          continue;
        while (nameStart > 0 && (isIdentChar(t[nameStart - 1]) || t[nameStart - 1] == ':'))
          --nameStart;
        std::string name = t.substr(nameStart, nameEnd + 1 - nameStart);
        if (name.empty() || !isIdentChar(name.back()))
          continue;
        if (name.rfind("::", 0) != 0)
          name = "::" + name;
        // one union of that name (its qualified name ends in what is written)
        const VariantInfo* info = nullptr;
        int matches = 0;
        for (const VariantInfo& v : variants->all)
          if (v.qualified.ends_with(name) && !(info && info->qualified == v.qualified)) // (a shared member's is one union)
          {
            info = &v;
            ++matches;
          }
        if (matches != 1)
          continue;
        std::string written = normalizedSpelling(t.substr(argument, close - argument));
        const VariantAlternative* chosen = nullptr;
        if (index)
        {
          if (!written.empty() && written.size() < 6 && written.find_first_not_of("0123456789") == std::string::npos)
            if (size_t n = size_t(std::stoul(written)); n < info->alternatives.size())
              chosen = &info->alternatives[n];
        }
        else
        {
          matches = 0;
          for (const VariantAlternative& a : info->alternatives)
            if (a.spelling == written)
            {
              chosen = &a;
              ++matches;
            }
          if (matches != 1)
            chosen = nullptr;
        }
        if (!chosen)
          continue;
        out += t.substr(from, start - from) + info->qualified + "::" + chosen->name;
        from = close + 1;
        i = close;
        counts.add("std::variant constructions in an alternative written U(U::Tag, ...) in a macro's expansion");
      }
      return from == 0 ? t : out + t.substr(from);
    }

    // Whether this file's code may read a value of the union's variant, for a std::get, std::get_if or
    // std::holds_alternative whose argument's variant the converter cannot tell: a union that only other files' function
    // bodies name, an anonymous variant's (collectAnonymousVariants) or a block's alias's (collectLocalVariants), is the
    // type of nothing outside those bodies. (Until 2026-12-14 every union was a candidate, and once the variants in
    // bodies had unions, Blender's interface_handlers.cc's `std::variant<bool, int, float, std::string, PointerRNA>` in a
    // function's body made context.cc's `std::holds_alternative<PointerRNA>(entry->value)` and
    // `std::get<PointerRNA>(entry->value)`, of BKE_context.hh's bContextStoreEntry::value through an `auto` iterator,
    // ambiguous: left as written, TODOs.)
    bool variantSeenHere(const VariantInfo& v) const
    {
      if (v.decl)
        return v.qualified.rfind("::", 0) == 0 || v.decl->file == in.parsed; // (a block's union is named unqualified)
      return v.outsideBodies || v.bodyFiles.count(&in);
    }

    // Whether a name is a converted std::variant's union, as written (`SettingVariant`, `V` of `ns::V`).
    bool isVariantUnionName(std::string_view name) const
    {
      if (variants)
        for (const VariantInfo& v : variants->all)
          if (v.unionName == name)
            return true;
      return false;
    }

    // The alternative of a variant that a written type names (exactly, or by its last component).
    static const VariantAlternative* alternativeFor(const VariantInfo& info, const std::string& spelling)
    {
      for (const VariantAlternative& a : info.alternatives)
        if (a.spelling == spelling)
          return &a;
      const VariantAlternative* found = nullptr;
      for (const VariantAlternative& a : info.alternatives)
        if (lastComponent(a.spelling) == lastComponent(spelling))
        {
          if (found)
            return nullptr; // two alternatives end in the same name
          found = &a;
        }
      return found;
    }

    static bool containsWord(std::string_view text, std::string_view word)
    {
      for (size_t p = text.find(word); p != std::string_view::npos; p = text.find(word, p + 1))
        if ((p == 0 || !isIdentChar(text[p - 1])) && (p + word.size() == text.size() || !isIdentChar(text[p + word.size()])))
          return true;
      return false;
    }

    // Whether C++ default-constructs a class by its constructor f ([class.default.ctor] 1): every parameter that is no pack
    // has a default argument (none at all, C's `T(...)` too). A constructor template is called with no arguments where
    // each of its template parameters that is no pack has a default (`template<class U = int> T(U u = 0)`;
    // `template<class U> T(U u = U())` deduces no U, and clang's is_default_constructible is false).
    static bool defaultConstructor(const FunctionDecl* f)
    {
      for (Decl* p : f->params)
        if (!static_cast<ParamDecl*>(p)->defaultValue && !static_cast<ParamDecl*>(p)->isPack)
          return false;
      for (Decl* p : f->templateParams)
        if (p->kind == NodeKind::TemplateParamDecl && !static_cast<TemplateParamDecl*>(p)->defaultArg &&
            !static_cast<TemplateParamDecl*>(p)->isPack)
          return false;
      return true;
    }

    // A class that declares constructors and no default one has none in C++ ([class.default.ctor] 1: a user-declared
    // constructor of any kind, a copy or move constructor or a template too, keeps the implicit one from being declared);
    // kpp keeps the implicit one beside them (design.md 29), so `std::isDefaultConstructible<T>`, a requires clause or an
    // `if constexpr` on `T()` would answer otherwise than C++, with no error. The conversion writes `T() = delete;` before
    // its first constructor, in their access section (kovarex 2026-12-21, Lyra's IsImplicitlyConstructibleTests). Nothing
    // where kpp has none either or C++ has one after all:
    // - a constructor that takes no arguments (defaultConstructor), or a deleted or defaulted `T()`;
    // - `using Base::Base;`: inherited constructors are not the class's own, and a base's that takes no arguments
    //   default-constructs it in C++ (clang: `struct D : B { using B::B; D(char*); }` is default-constructible by B's
    //   `B(int = 0)` or `B()`);
    // - a reference data member, or a const one of a scalar type, without a default member initializer: kpp deletes the
    //   implicit constructor itself, as C++ does ([class.default.ctor] 2). A member or base of a class with no default
    //   constructor deletes it too, but which classes those are is the resolver's to say: the line is written there, and it
    //   answers as kpp would without it;
    // - a macro's use the parse kept whole among the members (MacroDecl), or a member it could not read (ErrorDecl), or a
    //   local macro's use among them that names the class: each may declare a constructor.
    void deleteMissingDefaultConstructor(ClassDecl* c)
    {
      if (in.c || !c->isDefinition || c->name.empty() || c->name.last().symbol == UINT32_MAX)
        return;
      FunctionDecl* first = nullptr;
      for (Decl* m : c->members)
        switch (m->kind)
        {
          case NodeKind::FunctionDecl:
          {
            auto* f = static_cast<FunctionDecl*>(m);
            if (!(f->flags & DF_Constructor) || (f->flags & DF_Friend))
              break;
            if (defaultConstructor(f))
              return;
            if (!first || f->token < first->token)
              first = f;
            break;
          }
          case NodeKind::UsingNameDecl:
            if (inheritsConstructors(static_cast<UsingNameDecl*>(m), c))
              return;
            break;
          case NodeKind::VariableDecl:
          {
            auto* v = static_cast<VariableDecl*>(m);
            if ((v->flags & (DF_Static | DF_Typedef)) || v->init || !v->type)
              break;
            Type* t = v->type;
            if (t->kind == NodeKind::LRefType || t->kind == NodeKind::RRefType)
              return;
            if (t->kind == NodeKind::ConstType && static_cast<ConstType*>(t)->isConst)
              if (Type* inner = static_cast<ConstType*>(t)->inner;
                  inner && (inner->kind == NodeKind::BuiltinType || inner->kind == NodeKind::PointerType))
                return;
            break;
          }
          case NodeKind::MacroDecl:
          case NodeKind::ErrorDecl:
            return;
          default:
            break;
        }
      if (!first)
        return;
      std::string name(symbols.name(c->name.last().symbol));
      // (a macro's use among the members, which the parse does not read, that may declare a constructor: one whose text or
      // definition names the class, `WITH_DEFAULT(Labelled)` of `#define WITH_DEFAULT(Name) Name() = default; ...`; not
      // Blender's MEM_CXX_CLASS_ALLOC_FUNCS("name") beside them)
      uint32_t open = c->token;
      while (open < c->endToken && open < toks.size() && !toks[open].is(P::LBrace))
        ++open;
      if (open >= c->endToken || open >= toks.size())
        return;
      uint32_t bodyBegin = toks[open].offset, bodyEnd = toks[c->endToken - 1].offset;
      for (auto use = std::lower_bound(localMacroUses.begin(), localMacroUses.end(), bodyBegin,
                                       [](const LocalMacroUse& u, uint32_t offset) { return u.begin <= offset; });
           use != localMacroUses.end() && use->begin < bodyEnd; ++use)
      {
        bool inMember = std::any_of(c->members.begin(), c->members.end(), [&](Decl* m)
                                    {
                                      // (from its first word after the uses of declaration macros before it, which the parse
                                      // reads as its own words: `WITH_DEFAULT(Labelled) Labelled(int length)`)
                                      return m->endToken > m->token && toks[declFirstToken(m)].offset <= use->begin &&
                                             use->begin < endOffset(m->endToken - 1);
                                    });
        if (!inMember && (containsWord(text.substr(use->begin, use->end - use->begin), name) || containsWord(use->macro->body, name)))
          return;
      }
      // (the class's name as the conversion writes it: where an object-like macro spells the constructor's name, its
      // body, as each use of the name is written out; Eigen's ReturnByValue.h `#define Unusable YOU_ARE_TRYING_TO_...`
      // before `class Unusable { Unusable(const Unusable&) {} ... };`, whose deleted line named the macro)
      // (and where windows.h's macro names the class otherwise, `struct GetMessage { explicit GetMessage(int); }`, that name)
      std::string written = name;
      if (auto known = knownMacros.find(name); known != knownMacros.end() && !ownMacro(name) && isPlainName(known->second))
        written = known->second;
      for (uint32_t k = first->token; k < first->endToken && k + 1 < toks.size(); ++k)
      {
        if (!toks[k + 1].is(P::LParen) || spelling(k) != name)
          continue;
        if (const std::string* body = objectMacroUseAt(name, toks[k].offset))
        {
          std::string expansion = fileRenamesIn(*body, toks[k].offset);
          size_t b = expansion.find_first_not_of(" \t\r\n"), e = expansion.find_last_not_of(" \t\r\n");
          std::string word = b == std::string::npos ? std::string() : expansion.substr(b, e - b + 1);
          if (!word.empty() && !isdigit((unsigned char)word[0]) &&
              std::all_of(word.begin(), word.end(), [](char ch) { return isalnum((unsigned char)ch) || ch == '_'; }))
            written = word;
        }
        break;
      }
      std::string line = written + "() = delete;";
      // Before the declaration's first word, which follows the member before it (or the class's `{`) and the access
      // specifiers and stray `;` after that: so its template header and attributes stay with it, a header of several
      // lines with a requires clause too (Unreal's UE_REQUIRES written out: `template <\n typename U\n > requires
      // (...)\n TStringPointer(U&&)`, where the line went between the header and the constructor), and the line is in
      // the constructor's section.
      uint32_t from = open + 1;
      for (Decl* m : c->members)
        if (m != first && m->endToken <= first->token && m->endToken > from)
          from = m->endToken;
      while (from < first->token)
      {
        if (toks[from].is(P::Semi))
          ++from;
        else if ((toks[from].is(Kw::public_) || toks[from].is(Kw::protected_) || toks[from].is(Kw::private_)) && from + 1 < toks.size() &&
                 toks[from + 1].is(P::Colon))
          from += 2;
        else
          break;
      }
      uint32_t at = toks[from].offset, lineStart = at;
      while (lineStart > 0 && (text[lineStart - 1] == ' ' || text[lineStart - 1] == '\t'))
        --lineStart;
      if (lineStart == 0 || text[lineStart - 1] == '\n')
      {
        // (above the `//` lines right above it, which are the constructor's, not after the member before it)
        uint32_t floor = from > open + 1 ? endOffset(from - 1) : endOffset(open), place = lineStart;
        while (place > floor + 1)
        {
          uint32_t previous = place - 1; // (the `\n` ending the line above)
          while (previous > floor && text[previous - 1] != '\n')
            --previous;
          size_t word = previous;
          while (word < place && (text[word] == ' ' || text[word] == '\t'))
            ++word;
          if (previous <= floor || text.compare(word, 2, "//") != 0)
            break;
          place = previous;
        }
        insertBefore(place, std::string(text.substr(lineStart, at - lineStart)) + line + "\n"); // (before an `implicit ` there)
      }
      else
        insertBefore(at, line + " ");
      counts.add("default constructors C++ does not have deleted (`T() = delete;` beside the class's other constructors)");
    }

    bool convertingConstructor(FunctionDecl* f)
    {
      if (f->params.empty())
        return false;
      // (a pack takes one argument too: OutputInventories(Args&&...) converted the inventory it was given
      // in C++, `return {inventory};`)
      auto* first = static_cast<ParamDecl*>(f->params[0]);
      if (first->isPack)
        return true;
      for (size_t i = 1; i < f->params.size(); ++i)
        if (!static_cast<ParamDecl*>(f->params[i])->defaultValue && !static_cast<ParamDecl*>(f->params[i])->isPack)
          return false;
      // A template is never a copy or move constructor ([class.copy.ctor] 1): FixedPointNumberTemplate's
      // from another precision's value, BasicWireEnd's from another targeter's, convert.
      if (!f->templateParams.empty())
        return true;
      // Copy and move constructors are not conversions: `T(const T&)` takes the class itself. Another
      // class of the same name is a conversion (the game's Color(const agui::Color&)), so the name decides
      // only when the type is not resolved.
      Type* t = first->type;
      while (t && (t->kind == NodeKind::LRefType || t->kind == NodeKind::RRefType || t->kind == NodeKind::ConstType))
        t = t->kind == NodeKind::LRefType ? static_cast<LRefType*>(t)->referenced
          : t->kind == NodeKind::RRefType ? static_cast<RRefType*>(t)->referenced
                                          : static_cast<ConstType*>(t)->inner;
      if (t && t->kind == NodeKind::NamedType && !f->name.empty() && f->name.parts.size() >= 1)
      {
        auto* named = static_cast<NamedType*>(t);
        Decl* owner = global.owningClass(f);
        // In a class template, the class with arguments other than its own parameters (BasicWireEnd's
        // `BasicWireEnd(const BasicWireEnd<Targeter<Entity>>&)`) is another instance: a conversion in all
        // but that one.
        if (owner && !owner->templateParams.empty() && !named->name.empty() && named->name.last().hasTemplateArgs &&
            named->name.last().symbol == f->name.last().symbol)
        {
          const Span<Node*>& args = named->name.last().templateArgs;
          bool own = args.size() == owner->templateParams.size();
          for (size_t i = 0; own && i < args.size(); ++i)
          {
            auto* p = static_cast<TemplateParamDecl*>(owner->templateParams[i]);
            auto* a = static_cast<NamedType*>(args[i]);
            own = args[i] && args[i]->kind == NodeKind::NamedType && a->name.parts.size() == 1 && !a->name.last().hasTemplateArgs &&
                  a->name.last().symbol == p->name;
          }
          return !own;
        }
        if (named->resolved && owner && named->resolved->kind == NodeKind::ClassDecl)
          return global.definitionOf(named->resolved) != global.definitionOf(owner);
        const QualifiedName& n = named->name;
        if (!n.empty() && n.last().symbol == f->name.last().symbol)
          return false;
      }
      return true;
    }

    // Removes a whole definition (a function with its body, a class, a global): from the end of
    // whatever declaration precedes it, so that a return type or `template<...>` on an earlier
    // line goes with it.
    void removeDefinition(Decl* d)
    {
      uint32_t start = toks[d->token].offset;
      while (start > 0 && text[start - 1] != ';' && text[start - 1] != '{' && text[start - 1] != '}')
        --start;
      while (start < text.size() && (text[start] == '\n' || text[start] == '\r'))
        ++start;
      uint32_t end = d->endToken > d->token && d->endToken <= toks.size() ? endOffset(d->endToken - 1) : endOffset(d->token);
      // The rest of the line too when nothing else is on it (a `}` closing a namespace stays).
      uint32_t lineEnd = end;
      while (lineEnd < text.size() && (text[lineEnd] == ' ' || text[lineEnd] == '\t' || text[lineEnd] == '\r' || text[lineEnd] == ';'))
        ++lineEnd;
      if (lineEnd < text.size() && text[lineEnd] == '\n')
        end = lineEnd + 1;
      remove(start, end - start);
    }

    // The `)` that closes the `(` at token open, or UINT32_MAX.
    uint32_t closingParenToken(uint32_t open) const
    {
      int depth = 0;
      for (uint32_t k = open; k < toks.size(); ++k)
      {
        if (toks[k].is(P::LParen))
          ++depth;
        else if (toks[k].is(P::RParen) && --depth == 0)
          return k;
        else if (toks[k].getKind() == TokenKind::End)
          break;
      }
      return UINT32_MAX;
    }

    // The `,` or `>` that ends the template parameter starting at token `from`, or UINT32_MAX.
    uint32_t templateParameterEnd(uint32_t from) const
    {
      int depth = 0;
      for (uint32_t k = from; k < toks.size(); ++k)
      {
        const Token& tk = toks[k];
        if (tk.is(P::Less) || tk.is(P::LParen) || tk.is(P::LBracket))
          ++depth;
        else if (tk.is(P::RParen) || tk.is(P::RBracket))
          --depth;
        else if (tk.is(P::Greater) || tk.is(P::Shr))
        {
          if (depth == 0)
            return k;
          depth -= tk.is(P::Shr) ? 2 : 1;
          if (depth < 0)
            return k;
        }
        else if (tk.is(P::Comma) && depth == 0)
          return k;
        else if (tk.is(P::Semi) || tk.is(P::LBrace))
          return UINT32_MAX;
      }
      return UINT32_MAX;
    }

    // The text of a default argument that a declaration gives, written at its definition, at offset: its macros written out
    // there, as the token pass writes them in code (Blender's `int safety = BORDERPADDING`, `#define BORDERPADDING
    // (U.border_width * UI_SCALE_FAC + 3.0f * UI_SCALE_FAC)`, stayed that name, "'BORDERPADDING' is not declared").
    std::string carriedDefault(const std::string& value, uint32_t offset)
    {
      if (in.c)
        return value;
      bool macros = false;
      identifiersIn(value, 0, value.size(), false, [&](const std::string& name, size_t)
      {
        macros = macros || (objectMacroUseAt(name, offset) && !cNamedConstant(name)) || localMacroAt(name, offset);
      });
      return macros ? fileRenamesIn(cppWrittenOutObject(value, offset, {}), offset) : value;
    }

    // A default template argument that a declaration that goes gives, written at its definition's parameter (the
    // index's in params, the definition's). Where the declaration is in this file its text is the token pass's
    // conversion of it, taken once every edit inside it is known (run(), sameFileTemplateDefaults): a function-like
    // macro written out at its uses there (fast_float's `typename = FASTFLOAT_ENABLE_IF(is_supported_float_type<T>::value)`,
    // `typename std::enable_if<(__VA_ARGS__), int>::type`, on the declarations of its two from_chars overloads before their
    // definitions) and the library's names in it (std::EnableIf, std::isFloatingPoint) are as the declaration's own
    // conversion writes them. Until 2026-12-20 the carried text was the declaration's as written, the macro's name
    // left unexpanded, "'FASTFLOAT_ENABLE_IF' is not declared", and each call of from_chars ambiguous between the two
    // overloads. Another file's declaration gives its text with std:: names mapped (mapStdText).
    // Its names are looked up where the declaration is, as C++ does, and where the definition stands outside of the
    // namespace that has one, it is written with it: `template <Mode M = Mode::Fast> int speed(int n);` in namespace
    // geo::mesh, defined as `template <geo::Mode M> int mesh::speed(int n)` after a source file's `using namespace geo;`
    // (as a large converted program has it). Until 2026-12-22 the bare name, "not declared", or a global one of the name,
    // silently.
    void carryTemplateDefault(Span<Decl*> params, const CarriedTemplateDefault& carried)
    {
      if (carried.index >= params.size())
        return;
      uint32_t end = templateParameterEnd(params[carried.index]->token);
      if (end == UINT32_MAX)
        return;
      const uint32_t at = toks[params[carried.index]->token].offset;
      const bool sameFile = carried.file && carried.file == in.parsed && carried.begin < carried.end && carried.end <= text.size();
      std::vector<ScopeRange> ranges;
      std::vector<char> units;
      VariantScopes scopes = variantScopesHere();
      if (!sameFile && carried.file && carried.file->tokens && !carried.names.empty())
      {
        collectScopeRanges(carried.file->decls, "", *carried.file->tokens, symbols, ranges);
        scopes.ranges = &ranges;
        auto directives = variants ? variants->directives.find(carried.file) : decltype(variants->directives.end()){};
        scopes.directives = !variants || directives == variants->directives.end() ? nullptr : &directives->second;
        if (includedInputs && carried.input < includedInputs->size())
        {
          units = unitFilesOf(carried.input, *includedInputs, readBeforeInEveryUnit);
          scopes.file = uint32_t(carried.input);
          scopes.unitFiles = &units;
        }
      }
      std::string written = carried.text;
      for (size_t n = carried.names.size(); n-- > 0;)
      {
        const CarriedTemplateDefault::Name& name = carried.names[n];
        const std::string scope = variantNameScope(name.name, name.offset, scopes);
        if (scope.empty() || !namespaceFiles || !namespaceFiles->count(scope) ||
            std::any_of(scopeRanges.begin(), scopeRanges.end(), [&](const ScopeRange& r) { return r.begin <= at && at < r.end && r.key == scope; }))
          continue;
        counts.add("names in carried default template arguments qualified by their namespace");
        if (!sameFile)
          written.insert(name.at, writtenAt(scope, at));
        else if (std::none_of(edits.begin(), edits.end(), [&](const Edit& e) { return e.offset == name.offset && !e.text.empty(); }))
          insert(name.offset, writtenAt(scope, at)); // (the declaration goes, and its text with it)
      }
      if (sameFile)
        sameFileTemplateDefaults.push_back({endOffset(end - 1), carried.begin, carried.end});
      else
        insert(endOffset(end - 1), " = " + written);
      counts.add("default template arguments carried from forward declarations");
    }

    // Whether d is a template written for any std::variant<T...>: its signature (template header,
    // requires clause, parameters, a partial specialization's arguments) names `std::variant<T...>`
    // with a pack, variant_size_v or variant_alternative_t, or a function's requires clause asks
    // for is_std_variant (not negated).
    bool isGenericVariantCode(Decl* d)
    {
      if (!d->isTemplate || d->templateParams.empty() || (d->kind != NodeKind::FunctionDecl && d->kind != NodeKind::ClassDecl) ||
          d->endToken <= d->token || d->endToken > toks.size())
        return false;
      uint32_t from = d->templateParams[0]->token;
      while (from > 0 && !toks[from].is(Kw::template_) && !toks[from].is(P::Semi) && !toks[from].is(P::RBrace))
        --from;
      uint32_t to = d->endToken;
      for (uint32_t k = d->token; k < d->endToken; ++k)
        if (toks[k].is(P::LBrace) || toks[k].is(P::Semi))
        {
          to = k; // the body (a function's, a class's) or the end of a declaration
          break;
        }
      if (d->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(d)->body)
        to = std::min(to, static_cast<FunctionDecl*>(d)->body->token);
      for (uint32_t k = from; k < to; ++k)
      {
        if (toks[k].getKind() != TokenKind::Identifier)
          continue;
        std::string_view s = spelling(k);
        if (s == "variant_size_v" || s == "variant_alternative_t")
          return true;
        if (s == "is_std_variant" && d->kind == NodeKind::FunctionDecl && !(k > 0 && toks[k - 1].is(P::Bang)))
          return true;
        if (s == "variant" && k >= 2 && toks[k - 1].is(P::ColonColon) && spelling(k - 2) == "std" && k + 1 < to && toks[k + 1].is(P::Less))
          for (uint32_t j = k + 2; j < to && !toks[j].is(P::Greater) && !toks[j].is(P::Shr); ++j)
            if (toks[j].is(P::Ellipsis))
              return true;
      }
      return false;
    }

    // A template parameter that the declaration used only in allocator arguments, which convertTokens
    // dropped (`template<typename T, typename Allocate> void eraseIf(std::vector<T, Allocate>& v,
    // Pred pred)`), goes from the header too: nothing could deduce it any more.
    void dropAllocatorParameters(Decl* d)
    {
      size_t n = d->templateParams.size();
      if (droppedAllocators.empty() || n == 0 || d->endToken <= d->token || d->endToken > toks.size())
        return;
      uint32_t headerEnd = templateParameterEnd(d->templateParams[n - 1]->token); // the header's `>`
      if (headerEnd == UINT32_MAX)
        return;
      auto first = droppedAllocators.lower_bound(toks[headerEnd].offset);
      if (first == droppedAllocators.end() || first->first >= endOffset(d->endToken - 1))
        return;
      std::vector<bool> drop(n, false);
      size_t dropped = 0;
      for (size_t p = 0; p < n; ++p)
      {
        auto* tp = static_cast<TemplateParamDecl*>(d->templateParams[p]);
        if (tp->name == UINT32_MAX)
          continue;
        std::string_view name = symbols.name(tp->name);
        bool inAllocator = false, elsewhere = false;
        for (uint32_t k = headerEnd + 1; k < d->endToken && !elsewhere; ++k)
          if (toks[k].getKind() == TokenKind::Identifier && spelling(k) == name)
            (droppedAllocators.count(toks[k].offset) ? inAllocator : elsewhere) = true;
        if (inAllocator && !elsewhere)
        {
          drop[p] = true;
          ++dropped;
        }
      }
      if (dropped == 0)
        return;
      // (all of them: the declaration is no template any more, its `template<...>` goes. OpenImageIO's span,
      // `template<class Allocator> constexpr span(std::vector<T, Allocator>& v)`; until 2026-12-22 a todo, and no vector
      // converted to a span)
      uint32_t firstParam = d->templateParams[0]->token;
      if (dropped == n && firstParam >= 2 && toks[firstParam - 1].is(P::Less) && toks[firstParam - 2].is(Kw::template_) && headerEnd + 1 < d->endToken)
      {
        uint32_t start = toks[firstParam - 2].offset, end = toks[headerEnd + 1].offset;
        if (text.substr(endOffset(headerEnd), end - endOffset(headerEnd)).find_first_not_of(" \t\r\n") != std::string_view::npos)
          end = endOffset(headerEnd); // (a comment after the header stays)
        remove(start, end - start);
        counts.add("template headers of allocator parameters dropped");
        return;
      }
      if (dropped == n)
      {
        todo(toks[d->token].offset, "every template parameter was used only in dropped allocator arguments");
        return;
      }
      // A parameter goes with the comma after it; the ones after the last kept go with the comma
      // before them, from the end of the last kept one.
      size_t lastKept = n - 1;
      while (drop[lastKept])
        --lastKept;
      auto paramEnd = [&](size_t p) { return endOffset(templateParameterEnd(d->templateParams[p]->token) - 1); };
      for (size_t p = 0; p < lastKept; ++p)
        if (drop[p])
          remove(toks[d->templateParams[p]->token].offset, toks[d->templateParams[p + 1]->token].offset - toks[d->templateParams[p]->token].offset);
      if (lastKept + 1 < n)
        remove(paramEnd(lastKept), paramEnd(n - 1) - paramEnd(lastKept));
      counts.add("allocator template parameters dropped", (int)dropped);
    }

    // The class's own `using super = X;` or `typedef X super;` when d is that alias (collectSuperAliases).
    const SuperAlias* superAliasOf(const Decl* d) const
    {
      if (!superAliases || !d || !d->parent)
        return nullptr;
      uint32_t name = UINT32_MAX;
      if (d->kind == NodeKind::UsingAliasDecl)
        name = static_cast<const UsingAliasDecl*>(d)->name;
      else if (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef) && !static_cast<const VariableDecl*>(d)->name.empty())
        name = static_cast<const VariableDecl*>(d)->name.last().symbol;
      if (name == UINT32_MAX || symbols.name(name) != "super")
        return nullptr;
      auto it = superAliases->find(d->parent);
      return it == superAliases->end() ? nullptr : &it->second;
    }

    // The class's own `using super = X;` when X is not its first base: kpp's super would be another class.
    const SuperAlias* superNamesOther(const Decl* cls) const
    {
      if (!superAliases || !cls)
        return nullptr;
      auto it = superAliases->find(cls);
      return it == superAliases->end() || it->second.firstBase ? nullptr : &it->second;
    }

    // Takes out the class's `using super = X;` or `typedef X super;`, where d is that (superAliasOf). kpp has a built-in super,
    // the class's first base, which nothing may declare (design.md 23f, kovarex 2026-11-10). Naming the first base, the alias
    // goes; naming another class (a second base, a grandparent), it goes and the class's uses of super name that class
    // (renameSuper).
    bool removeSuperAlias(const Decl* d)
    {
      const SuperAlias* sa = superAliasOf(d);
      uint32_t semi = d->token;
      while (sa && semi < toks.size() && !toks[semi].is(P::Semi))
        ++semi;
      if (!sa || semi >= toks.size())
        return false;
      removeWholeLine(toks[d->token].offset, endOffset(semi));
      if (sa->firstBase)
      {
        counts.add("using super = FirstBase; removed (kpp's built-in super)");
        return true;
      }
      // The class's own body, its nested classes' and the alias itself left out (each nested class has its own super).
      auto* owner = static_cast<ClassDecl*>(d->parent);
      std::vector<std::pair<uint32_t, uint32_t>> skip{{d->token, semi + 1}};
      for (Decl* m : owner->members)
        if (m->kind == NodeKind::ClassDecl && m->endToken > m->token)
          skip.push_back({m->token, m->endToken});
      renameSuper(*sa, owner->token, owner->endToken, skip);
      counts.add("using super = X; of another class than the first base removed, its uses naming X");
      return true;
    }

    // Each `super` of tokens [from, to) but those in skip, written as what the class's alias named
    // (`super::f()` as `MainGuiWindow::f()`, `super(v)` as `MainGuiWindow(v)`), and the inheriting
    // constructors' `using super::super;` as `using X::Name;`, Name X's last name.
    void renameSuper(const SuperAlias& alias, uint32_t from, uint32_t to, const std::vector<std::pair<uint32_t, uint32_t>>& skip)
    {
      for (uint32_t k = from; k < to && k < toks.size(); ++k)
      {
        bool skipped = false;
        for (auto [s, e] : skip)
          skipped = skipped || (k >= s && k < e);
        if (skipped || toks[k].getKind() != TokenKind::Identifier || spelling(k) != "super")
          continue;
        bool afterScope = k > 0 && toks[k - 1].is(P::ColonColon);
        replace(toks[k].offset, toks[k].length, afterScope ? alias.last : alias.written);
      }
    }

    // A function template of the program's that stands in for the library's, in its own namespace std (OpenTTD's
    // bitmath_func.hpp: `namespace std { template <typename T> constexpr enable_if_t<is_integral_v<T>, T> byteswap(T x)
    // noexcept {...} }`, "Custom implementation of std::byteswap; remove once we build with C++23"): a name the library
    // has (stdNames), and parameters of the template's own types or built-in ones, through const, references and
    // pointers, so no overload for a type of the program's (`void swap(Box<T>& a, Box<T>& b)`).
    // The token of the name of d, a specialization of a library class template the program writes in its own namespace
    // std (`template <> class numeric_limits<half>`, `template <class T> struct hash<Box<T>>`, declared or defined): its
    // class keyword's next name, written bare with template arguments, which the library has under a kpp name of a class
    // (stdNames, `std::Limits`). And of the definition of such a specialization's member after it (`template <class T>
    // size_t hash<Box<T>>::operator()(const Box<T> &box) const {...}`, `int hash<half>::calls = 0;`): the class's name
    // before the member's. UINT32_MAX for any other declaration.
    uint32_t librarySpecializationName(Decl* d) const
    {
      const QualifiedName* written = d->kind == NodeKind::ClassDecl      ? &static_cast<ClassDecl*>(d)->name
                                     : d->kind == NodeKind::FunctionDecl ? &static_cast<FunctionDecl*>(d)->name
                                     : d->kind == NodeKind::VariableDecl ? &static_cast<VariableDecl*>(d)->name
                                                                         : nullptr;
      if (!written || written->global || written->parts.size() != (d->kind == NodeKind::ClassDecl ? 1u : 2u))
        return UINT32_MAX;
      const NamePart& specialized = written->parts[0];
      if (!specialized.hasTemplateArgs || specialized.symbol == UINT32_MAX)
        return UINT32_MAX;
      std::string name(symbols.name(specialized.symbol));
      auto mapped = stdNames.find(name);
      if (mapped == stdNames.end() || mapped->second.compare(0, 5, "std::") != 0 || mapped->second.find("::", 5) != std::string::npos ||
          mapped->second.size() < 6 || !isupper((unsigned char)mapped->second[5]))
        return UINT32_MAX;
      if (d->kind != NodeKind::ClassDecl)
      {
        // (the member's name follows the class's: `hash<Box<T>>::result_type hash<Box<T>>::operator()(...)` starts with a
        // type's that does not name the member)
        const NamePart& member = written->last();
        for (uint32_t k = d->token; k < d->endToken && k + 1 < toks.size(); ++k)
          if (toks[k].getKind() == TokenKind::Identifier && toks[k].id == specialized.symbol && toks[k + 1].is(P::Less))
            if (uint32_t close = ::closingAngle(toks, k + 1);
                close != UINT32_MAX && close + 2 < toks.size() && toks[close + 1].is(P::ColonColon))
              if (const Token& next = toks[close + 2];
                  member.special == 1   ? next.is(P::Tilde)
                  : member.special != 0 ? next.is(Kw::operator_)
                                        : next.getKind() == TokenKind::Identifier && next.id == member.symbol)
                return k;
        return UINT32_MAX;
      }
      auto* c = static_cast<ClassDecl*>(d);
      // (the class keyword, after any `template <...>`, then the name)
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
      if (k + 2 >= toks.size() || !(toks[k].is(Kw::class_) || toks[k].is(Kw::struct_)) || toks[k + 1].getKind() != TokenKind::Identifier ||
          spelling(k + 1) != name || !toks[k + 2].is(P::Less))
        return UINT32_MAX;
      return k + 1;
    }
    // The type that a program's specialization of std::common_type or std::tuple_element gives, `using type = ...;` or a
    // typedef, is its Type, as the library's templates have it (CommonTypeOf, TupleElement), which CommonType and
    // TupleElementType read: ceres's jet.h, `struct std::common_type<ceres::Jet<T, N>, U> { using type = ...; };`. And a
    // tuple_element's `std::size_t N` is an i32, as TupleElement's.
    void nameTypeMemberAsLibrary(ClassDecl* c)
    {
      if (!c->isDefinition || c->name.empty() || !c->name.last().hasTemplateArgs || c->name.last().symbol == UINT32_MAX)
        return;
      const std::string_view name = symbols.name(c->name.last().symbol);
      if (name != "common_type" && name != "tuple_element")
        return;
      // (std's: `std::` before the name as it is written, or in the program's own namespace std)
      uint32_t k = c->token;
      while (k < c->endToken && k < toks.size() && !toks[k].is(P::LBrace) && !(toks[k].getKind() == TokenKind::Identifier && toks[k].id == c->name.last().symbol))
        ++k;
      if (k >= toks.size() || toks[k].getKind() != TokenKind::Identifier)
        return;
      const uint32_t at = toks[k].offset;
      if (k > 1 && toks[k - 1].is(P::ColonColon)
              ? spelling(k - 2) != "std" || (k > 3 && toks[k - 3].is(P::ColonColon) && toks[k - 4].getKind() == TokenKind::Identifier)
              : std::none_of(ownStdBlocks.begin(), ownStdBlocks.end(), [&](const auto& b) { return b.first <= at && at < b.second; }))
        return;
      // (the library's elements have i32 numbers, `template<i32 I, typename E> struct TupleElement`: a specialization for
      // `std::size_t N` is one for none of them, [temp.deduct.type] 20)
      if (name == "tuple_element" && k + 2 < toks.size() && toks[k + 1].is(P::Less) && toks[k + 2].getKind() == TokenKind::Identifier)
        for (Decl* p : c->templateParams)
        {
          uint32_t last = p->token;
          while (last < k && (toks[last].is(P::ColonColon) || spelling(last) == "std"))
            ++last;
          if (last + 1 < k && spelling(last) == "size_t" && toks[last + 1].getKind() == TokenKind::Identifier && toks[last + 1].id == toks[k + 2].id)
          {
            // (with its name, so that the token pass's `usize` for the type is inside this replacement)
            replace(toks[p->token].offset, endOffset(last + 1) - toks[p->token].offset, "i32 " + std::string(spelling(last + 1)));
            counts.add("element numbers of the program's specializations of std::tuple_element made i32, as the library's");
          }
        }
      for (Decl* m : c->members)
      {
        const bool alias = m->kind == NodeKind::UsingAliasDecl && symbols.name(static_cast<UsingAliasDecl*>(m)->name) == "type";
        const bool typeDefinition = m->kind == NodeKind::VariableDecl && (m->flags & DF_Typedef) &&
                                    static_cast<VariableDecl*>(m)->name.parts.size() == 1 &&
                                    symbols.name(static_cast<VariableDecl*>(m)->name.last().symbol) == "type";
        if (!alias && !typeDefinition)
          continue;
        // (the alias's name stands after `using`, the typedef's last)
        uint32_t member = UINT32_MAX;
        for (uint32_t i = m->token; i < m->endToken && i < toks.size(); ++i)
          if (toks[i].getKind() == TokenKind::Identifier && spelling(i) == "type" && (typeDefinition || (i > 0 && toks[i - 1].is(Kw::using_))))
            member = i;
        if (member != UINT32_MAX)
        {
          replace(toks[member].offset, toks[member].length, "Type");
          counts.add("types of the program's specializations of std::common_type and std::tuple_element named Type, as the library's");
        }
      }
    }
    // The specializations of the library's class templates in the program's own blocks of namespace std, and the
    // definitions of their members (librarySpecializationName): the tokens after each one's name to its end, the name, and
    // the library's, without its `std::` (ownStdClassNameAt).
    void collectOwnStdSpecializations()
    {
      if (ownStdBlocks.empty())
        return;
      for (Decl* d : in.parsed->decls)
        if (auto* n = static_cast<NamespaceDecl*>(d);
            d->kind == NodeKind::NamespaceDecl && n->name != UINT32_MAX && symbols.name(n->name) == "std")
          for (Decl* m : n->decls)
            if (uint32_t at = librarySpecializationName(m); at != UINT32_MAX)
              ownStdSpecializations.push_back(
                {at + 1, m->endToken, toks[at].id, stdNames.at(std::string(spelling(at))).substr(5)});
    }
    // The program's namespace std n (at file scope) when it holds only specializations of the library's class templates,
    // definitions of their members and stand-ins for its functions: the block's braces gone, the stand-ins with them, each
    // specialization's name written as the library's (`template <> class std::Limits<half>`). kpp's std is the library's, which a
    // program
    // does not add to, but specializes: Imath's half.h specializes numeric_limits for its half ("'std' is the name of
    // the library std" until 2026-12-19, and its float_round_style, round_to_nearest, float_denorm_style and
    // denorm_present not declared). False, with nothing written, for a block that holds anything else.
    bool unwrapStdSpecializations(NamespaceDecl* n)
    {
      if (n->isInline || n->nested.parts.size() > 1 || !toks[n->token].is(Kw::namespace_))
        return false;
      std::vector<std::pair<Decl*, uint32_t>> specializations;
      for (Decl* m : n->decls)
      {
        uint32_t at = librarySpecializationName(m);
        if (at != UINT32_MAX)
          specializations.push_back({m, at});
        else if (!standsInForLibraryFunction(m))
          return false;
      }
      if (specializations.empty())
        return false;
      uint32_t open = n->token;
      while (open < toks.size() && !toks[open].is(P::LBrace))
        ++open;
      uint32_t close = n->endToken;
      while (close > open && !toks[close - 1].is(P::RBrace))
        --close;
      if (open >= toks.size() || close <= open + 1)
        return false;
      for (Decl* m : n->decls)
        if (standsInForLibraryFunction(m))
        {
          removeDecl(m);
          counts.add("namespace std stand-ins for the library's functions removed (the library's stand)");
        }
      std::vector<Decl*> definitions;
      for (auto [m, at] : specializations)
      {
        replace(toks[at].offset, toks[at].length, stdNames.at(std::string(spelling(at))));
        counts.add("specializations of the library's class templates in the program's namespace std written as the library's");
        // (the library's class templates its bases and body name bare are the token pass's: stdFoundAt, ownStdBlocks)
        definitions.push_back(m);
      }
      // (each as any class or definition of a member: a struct with private members a class, its members converted. Until
      // 2026-12-29 they stayed as the C++ has them, gmpxx.h's common_type a struct with `private:`, which kpp refuses)
      convertDecls({definitions.data(), uint32_t(definitions.size())}, true, "std::");
      removeWholeLine(toks[n->token].offset, endOffset(open));
      // (the closing brace's line with a comment after it, `} // namespace std`)
      uint32_t from = toks[close - 1].offset, to = endOffset(close - 1);
      while (to < text.size() && (text[to] == ' ' || text[to] == '\t'))
        ++to;
      if (text.compare(to, 2, "//") == 0)
        while (to < text.size() && text[to] != '\n' && text[to] != '\r')
          ++to;
      removeWholeLine(from, to);
      return true;
    }
    bool standsInForLibraryFunction(Decl* d) const
    {
      if (d->kind != NodeKind::FunctionDecl || d->templateParams.empty())
        return false;
      auto* f = static_cast<FunctionDecl*>(d);
      if (f->params.empty() || f->name.parts.size() != 1 || f->name.parts[0].symbol == UINT32_MAX || f->name.parts[0].special != 0)
        return false;
      auto mapped = stdNames.find(std::string(symbols.name(f->name.parts[0].symbol)));
      if (mapped == stdNames.end() || mapped->second.compare(0, 5, "std::") != 0)
        return false;
      for (Decl* p : f->params)
      {
        Type* t = static_cast<ParamDecl*>(p)->type;
        while (t && (t->kind == NodeKind::ConstType || t->kind == NodeKind::LRefType || t->kind == NodeKind::RRefType || t->kind == NodeKind::PointerType))
          t = t->kind == NodeKind::ConstType ? static_cast<ConstType*>(t)->inner
            : t->kind == NodeKind::LRefType  ? static_cast<LRefType*>(t)->referenced
            : t->kind == NodeKind::RRefType  ? static_cast<RRefType*>(t)->referenced
                                             : static_cast<PointerType*>(t)->pointee;
        if (t && t->kind == NodeKind::BuiltinType)
          continue;
        if (!t || t->kind != NodeKind::NamedType)
          return false;
        const QualifiedName& n = static_cast<NamedType*>(t)->name;
        if (n.parts.size() != 1 || n.parts[0].hasTemplateArgs || n.parts[0].symbol == UINT32_MAX ||
            std::none_of(f->templateParams.begin(), f->templateParams.end(),
                         [&](Decl* tp) { return static_cast<TemplateParamDecl*>(tp)->name == n.parts[0].symbol; }))
          return false;
      }
      return true;
    }

    // Whether the file's text after from spells name as a word in code or a macro's body, not in a comment or a string or
    // character literal, which names no function.
    bool namedInCodeAfter(std::string_view name, uint32_t from) const
    {
      for (size_t p = from; p < text.size();)
      {
        char c = text[p];
        if (c == '/' && p + 1 < text.size() && (text[p + 1] == '/' || text[p + 1] == '*'))
        {
          bool line = text[p + 1] == '/';
          size_t e = line ? text.find('\n', p) : text.find("*/", p + 2);
          if (e == std::string_view::npos)
            return false;
          p = e + (line ? 1 : 2);
          continue;
        }
        if (c == '"' || (c == '\'' && !isDigitSeparator(text, p)))
        {
          if (size_t raw = c == '"' ? rawStringEnd(text, p) : std::string_view::npos; raw != std::string_view::npos)
          {
            p = raw;
            continue;
          }
          size_t e = p + 1;
          while (e < text.size() && text[e] != c && text[e] != '\n')
            e += text[e] == '\\' ? 2 : 1;
          p = e + 1;
          continue;
        }
        if (isIdentChar(c))
        {
          size_t e = p;
          while (e < text.size() && isIdentChar(text[e]))
            ++e;
          if (std::string_view(text).substr(p, e - p) == name)
            return true;
          p = e;
          continue;
        }
        ++p;
      }
      return false;
    }

    std::optional<bool> longDoubles; // whether the file writes `long double` (repeatsDoubles)
    bool longDoubleAt(uint32_t k) const { return k + 1 < toks.size() && toks[k].is(Kw::long_) && toks[k + 1].is(Kw::double_); }

    // The name that d declares, as the file writes it: its template arguments with it, `long double` in them (longDouble) the
    // `double` that it is in kpp. "" where the tokens do not have it.
    std::string nameForOneDouble(const Decl* d, const QualifiedName& name, bool& longDouble) const
    {
      const uint32_t end = std::min<uint32_t>(d->endToken, uint32_t(toks.size()));
      for (uint32_t k = d->token; k < end && !toks[k].is(P::LBrace) && !toks[k].is(P::Semi); ++k)
      {
        std::string out;
        bool writes = false;
        uint32_t at = k;
        for (size_t i = 0; i < name.parts.size() && at < end; ++i)
        {
          const NamePart& part = name.parts[i];
          if (part.special ? !toks[at].is(Kw::operator_) && !toks[at].is(P::Tilde) : toks[at].getKind() != TokenKind::Identifier || toks[at].id != part.symbol)
            break;
          out += spelling(at++);
          if (part.special)
          {
            longDouble = writes;
            return out + std::to_string(part.special) + (part.special == 2 ? "#" + std::to_string(part.opToken) : "");
          }
          if (part.hasTemplateArgs)
          {
            const uint32_t close = at < end && toks[at].is(P::Less) ? templateArgumentsEnd(at) : UINT32_MAX;
            if (close == UINT32_MAX)
              break;
            for (; at <= close; ++at)
              if (longDoubleAt(at))
                writes = true;
              else
                out += " " + std::string(spelling(at));
          }
          if (i + 1 == name.parts.size())
          {
            longDouble = writes;
            return out;
          }
          if (at >= end || !toks[at].is(P::ColonColon))
            break;
          out += spelling(at++);
        }
      }
      return std::string();
    }

    // Whether the signature of f, up to its body or its initializers, writes `long double`.
    bool signatureWritesLongDouble(const FunctionDecl* f) const
    {
      int depth = 0;
      for (uint32_t k = f->token; k < f->endToken && k < toks.size(); ++k)
      {
        if (longDoubleAt(k))
          return true;
        if (toks[k].is(P::LParen) || toks[k].is(P::LBracket))
          ++depth;
        else if (toks[k].is(P::RParen) || toks[k].is(P::RBracket))
          --depth;
        else if (depth == 0 && (toks[k].is(P::LBrace) || toks[k].is(P::Semi) || toks[k].is(P::Colon)))
          return false;
      }
      return false;
    }

    // Whether d declares for C++'s `long double` what another declaration of its scope declares for `double`: an explicit or
    // partial specialization, an overload, a conversion function, in its class or outside it (Eigen's `NumTraits<long double>` and
    // `long double mini(const long double&, const long double&)`, abseil's `uint128::operator long double() const`). The two
    // are one type in kpp, so that the second would declare the first again. Until 2026-12-22 both were written: kpp took one of
    // two specializations without a word, or LLVM refused the functions ("invalid redefinition of function"). And whether d
    // specializes for `long double` a template that is defined for `double` without it, whose place it would take: Eigen's
    // `template <> struct random_float_impl<long double> : random_longdouble_impl<> {};`, whose run() calls
    // random_float_impl<double>::run(), was until 2026-12-29 a function that calls itself without an end.
    bool repeatsDoubles(Decl* d, Span<Decl*> decls)
    {
      auto nameOf = [](const Decl* of) -> const QualifiedName*
      {
        return of->kind == NodeKind::FunctionDecl ? &static_cast<const FunctionDecl*>(of)->name
             : of->kind == NodeKind::ClassDecl    ? &static_cast<const ClassDecl*>(of)->name
             : of->kind == NodeKind::VariableDecl ? &static_cast<const VariableDecl*>(of)->name
                                                  : nullptr;
      };
      const QualifiedName* name = nameOf(d);
      if (in.c || !name || name->empty())
        return false;
      if (!longDoubles)
      {
        longDoubles = false;
        for (uint32_t k = 0; k < toks.size() && !*longDoubles; ++k)
          longDoubles = longDoubleAt(k);
      }
      if (!*longDoubles)
        return false;
      auto* f = d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d) : nullptr;
      bool longDouble = false;
      const std::string written = nameForOneDouble(d, *name, longDouble);
      if (written.empty() || (f ? !longDouble && !signatureWritesLongDouble(f) : !longDouble))
        return false;
      for (Decl* other : f && !f->templateParams.empty() ? Span<Decl*>() : decls)
      {
        const uint32_t compared = DF_Const | DF_Volatile | DF_Specialization | DF_Constructor | DF_Destructor | DF_Conversion | DF_Typedef;
        if (other == d || other->kind != d->kind || (other->flags & compared) != (d->flags & compared) || other->templateParams.size() != d->templateParams.size())
          continue;
        bool also = false;
        if (nameForOneDouble(other, *nameOf(other), also) != written || also)
          continue;
        if (f)
        {
          auto* g = static_cast<FunctionDecl*>(other);
          if (g->refQualifier == f->refQualifier && !signatureWritesLongDouble(g) && global.typeOfDecl(g) == global.typeOfDecl(f))
            return true;
          continue;
        }
        bool same = true;
        for (size_t i = 0; same && i < d->templateParams.size(); ++i)
        {
          auto* a = static_cast<TemplateParamDecl*>(d->templateParams[i]);
          auto* b = static_cast<TemplateParamDecl*>(other->templateParams[i]);
          same = a->isType == b->isType && a->name == b->name && a->isPack == b->isPack;
        }
        if (same)
          return true;
      }
      return (longDouble || (d->flags & DF_Specialization)) && global.definedWithout(d);
    }

    void removeDecl(Decl* d)
    {
      uint32_t start = declStart(d);
      uint32_t end = d->endToken > d->token && d->endToken <= toks.size() ? endOffset(d->endToken - 1) : start;
      remove(start, lineEndAfter(end) - start);
      removeAttributesBefore(start);
    }

    // The attributes before the declaration from start (declStart's) that the parse gives it, apart from it by a line
    // the configuration blanks or a comment (`#ifdef __clang__ __attribute__((noreturn)) #endif static void fail(void);`):
    // they go with it, as those on the lines just above it do (declStart), or they would be the next declaration's.
    void removeAttributesBefore(uint32_t start)
    {
      auto at = std::lower_bound(toks.begin(), toks.end(), start, [](const Token& t, uint32_t o) { return t.offset < o; });
      for (uint32_t k = uint32_t(at - toks.begin()); k > 0;)
      {
        uint32_t open = k - 1;
        if (!toks[open].is(P::RParen) && !toks[open].is(P::RBracket))
          return;
        for (int depth = 0;; --open)
        {
          if (toks[open].is(P::RParen) || toks[open].is(P::RBracket))
            ++depth;
          else if ((toks[open].is(P::LParen) || toks[open].is(P::LBracket)) && --depth == 0)
            break;
          if (open == 0)
            return;
        }
        bool square = toks[open].is(P::LBracket) && open + 1 < k && toks[open + 1].is(P::LBracket) && toks[k - 2].is(P::RBracket);
        bool gnu = open > 0 && toks[open].is(P::LParen) &&
                   (spelling(open - 1) == "__attribute__" || spelling(open - 1) == "__declspec");
        if (!square && !gnu)
          return;
        uint32_t first = square ? open : open - 1;
        removeWholeLine(toks[first].offset, endOffset(k - 1));
        counts.add("attributes removed with the declaration they were written for, apart from it");
        k = first;
      }
    }

    // From `from` to `end` and the rest of its line, when nothing else is on it; then its indentation goes too, which
    // would otherwise stay in front of the next line (`  template class X<int>;`, `    using namespace std::chrono_literals;`).
    void removeWholeLine(uint32_t from, uint32_t end)
    {
      uint32_t to = lineEndAfter(end);
      if (to != end)
      {
        uint32_t s = from;
        while (s > 0 && (text[s - 1] == ' ' || text[s - 1] == '\t'))
          --s;
        if (s == 0 || text[s - 1] == '\n')
          from = s;
      }
      remove(from, to - from);
    }

    // After offset, the rest of its line when nothing else is on it (to the newline included).
    uint32_t lineEndAfter(uint32_t offset) const
    {
      uint32_t lineEnd = offset;
      while (lineEnd < text.size() && (text[lineEnd] == ' ' || text[lineEnd] == '\t' || text[lineEnd] == '\r'))
        ++lineEnd;
      return lineEnd < text.size() && text[lineEnd] == '\n' ? lineEnd + 1 : offset;
    }

    // Whether a macro's expansion is a declaration of its own, ending in its `;` or `}`: its body's, or that of the
    // local macro its body ends calling, as used at useOffset. OpenTTD's airport.cpp has `#define AIRPORT(name, ...)
    // AIRPORT_GENERIC(name, ...)`, AIRPORT_GENERIC's body `static const AirportFTAClass _airportfta_ ## name(...);`.
    bool declarationMacro(const LocalMacro& m, uint32_t useOffset, int depth = 0) const
    {
      const std::string& body = m.body;
      size_t end = body.size();
      while (end > 0 && (isspace((unsigned char)body[end - 1]) || body[end - 1] == '\\'))
        --end;
      if (end > 0 && (body[end - 1] == ';' || body[end - 1] == '}'))
        return true;
      if (end == 0 || body[end - 1] != ')' || depth > 16)
        return false;
      // The `(` the last `)` closes, outside literals; then the name before it.
      std::vector<size_t> open;
      size_t call = std::string::npos;
      for (size_t k = 0; k < end; ++k)
        if (size_t comment = commentEnd(body, k); comment != std::string::npos)
          k = comment - 1; // (a comment: no parentheses, no literals)
        else if (size_t literal = quotedEnd(body, k); literal != std::string::npos)
          k = literal - 1;
        else if (body[k] == '(')
          open.push_back(k);
        else if (body[k] == ')' && !open.empty())
        {
          call = open.back();
          open.pop_back();
        }
      if (call == std::string::npos || !open.empty())
        return false;
      size_t nameEnd = call;
      while (nameEnd > 0 && isspace((unsigned char)body[nameEnd - 1]))
        --nameEnd;
      size_t nameStart = nameEnd;
      while (nameStart > 0 && isIdentChar(body[nameStart - 1]))
        --nameStart;
      if (nameStart == nameEnd || (nameStart > 0 && body[nameStart - 1] == '#'))
        return false;
      const LocalMacro* inner = localMacroAt(body.substr(nameStart, nameEnd - nameStart), useOffset);
      return inner && inner != &m && declarationMacro(*inner, useOffset, depth + 1);
    }

    // A declaration's first token: d->token, but not the uses of a macro before it whose expansion is a declaration of
    // its own, which the parser reads as its specifiers (skipMacroSpecifier). OpenTTD's command headers have lines of
    // `DEF_CMD_TRAIT(Commands::RenameDepot, CmdRenameDepot, {}, CommandType::OtherManagement)`, each `template <> struct
    // CommandTraits<...> { ... };`, before a callback's forward declaration (depot_cmd.h's `void CcCloneVehicle(...);`),
    // whose removal took 44 of the 146 along; newgrf_storage.cpp has a static after INSTANTIATE_POOL_METHODS(...).
    uint32_t declFirstToken(Decl* d) const
    {
      uint32_t first = d->token;
      while (first + 1 < d->endToken && first < toks.size())
      {
        const LocalMacroUse* use = macroUseAt(toks[first].offset);
        if (!use || !declarationMacro(*use->macro, use->begin))
          break;
        uint32_t next = first;
        while (next < d->endToken && toks[next].offset < use->end)
          ++next;
        if (next >= d->endToken)
          break;
        first = next;
      }
      return first;
    }

    // Whether what the parse took for a function's name is the use of one of the file's function-like macros.
    bool namedByMacroUse(FunctionDecl* f) const
    {
      if (f->name.empty() || f->name.last().symbol == UINT32_MAX)
        return false;
      const uint32_t name = declaratorOwnName(toks, f, f->name);
      return name != UINT32_MAX && macroUseAt(toks[name].offset);
    }

    // The name in the macro's use that ends at token last and writes a template's header and nothing else, or UINT32_MAX.
    uint32_t templateHeadMacroUse(uint32_t last) const
    {
      uint32_t name = last;
      if (toks[last].is(P::RParen))
      {
        for (int depth = 1; depth > 0;)
        {
          if (name == 0 || toks[name - 1].is(P::Semi) || toks[name - 1].is(P::LBrace) || toks[name - 1].is(P::RBrace))
            return UINT32_MAX;
          --name;
          depth += toks[name].is(P::RParen) ? 1 : toks[name].is(P::LParen) ? -1 : 0;
        }
        if (name-- == 0)
          return UINT32_MAX;
      }
      if (toks[name].getKind() != TokenKind::Identifier)
        return UINT32_MAX;
      const std::string word(spelling(name));
      const LocalMacro* called = name == last ? nullptr : localMacroAt(word, toks[name].offset);
      const std::string* body = called ? &called->body : name == last ? objectMacroUseAt(word, toks[name].offset) : nullptr;
      const size_t head = body ? body->find_first_not_of(" \t") : std::string::npos;
      if (head == std::string::npos || body->compare(head, 8, "template") != 0 || body->find_first_of(";{}") != std::string::npos)
        return UINT32_MAX;
      const size_t open = body->find_first_not_of(" \t", head + 8), end = body->find_last_not_of(" \t");
      const bool whole = open != std::string::npos && (*body)[open] == '<' &&
                         ((*body)[end] == '>' || containsWord(*body, "requires"));
      return whole ? name : UINT32_MAX;
    }

    // Where the line starts of a `template<...>` header whose closing `>` is the last token before offset, with only white
    // space between them, and whose `template` starts its line: a header over several lines (UINT32_MAX: none such). One
    // with a requires clause too, whatever the clause ends in: Unreal's UE_REQUIRES written out ends in a concept's `>`,
    // whose `<` is no header's (the forward declarations of WeakFieldPtr.h's operator== left their headers to the class
    // after them, "TWeakFieldPtr takes 7 template arguments"). And the use of a macro that writes such a header, alone on its
    // line (toml++'s `TOML_CONSTRAINED_TEMPLATE(C, bool C = IsConst)`).
    uint32_t templateHeaderLineBefore(uint32_t offset) const
    {
      auto at = std::lower_bound(toks.begin(), toks.end(), offset, [](const Token& t, uint32_t o) { return t.offset < o; });
      if (at == toks.begin())
        return UINT32_MAX;
      uint32_t close = uint32_t(at - toks.begin()) - 1;
      for (uint32_t c = toks[close].offset + toks[close].length; c < offset; ++c)
        if (!isspace((unsigned char)text[c]))
          return UINT32_MAX;
      auto lineOf = [&](uint32_t head) -> uint32_t
      {
        uint32_t lineStart = toks[head].offset;
        while (lineStart > 0 && text[lineStart - 1] != '\n')
          --lineStart;
        for (uint32_t c = lineStart; c < toks[head].offset; ++c)
          if (!isspace((unsigned char)text[c]))
            return UINT32_MAX;
        return lineStart;
      };
      if (uint32_t head = constrainedTemplateHead(toks, close + 1); head != UINT32_MAX)
        return lineOf(head);
      if (uint32_t use = templateHeadMacroUse(close); use != UINT32_MAX)
        return lineOf(use);
      if (!toks[close].is(P::Greater) && !toks[close].is(P::Shr))
        return UINT32_MAX;
      uint32_t k = close;
      for (int depth = toks[close].is(P::Shr) ? 2 : 1; depth > 0;)
      {
        if (k == 0)
          return UINT32_MAX;
        --k;
        if (toks[k].is(P::RParen)) // (a default argument's parentheses, `(a > b)`)
          for (int parens = 1; parens > 0;)
          {
            if (k == 0)
              return UINT32_MAX;
            --k;
            parens += toks[k].is(P::RParen) ? 1 : toks[k].is(P::LParen) ? -1 : 0;
          }
        else if (toks[k].is(P::Greater) || toks[k].is(P::Shr))
          depth += toks[k].is(P::Shr) ? 2 : 1;
        else if (toks[k].is(P::Less))
          --depth;
        else if (toks[k].is(P::Semi) || toks[k].is(P::LBrace) || toks[k].is(P::RBrace))
          return UINT32_MAX;
      }
      if (k == 0 || !toks[k - 1].is(Kw::template_))
        return UINT32_MAX;
      return lineOf(k - 1);
    }

    // Whether the line [lineStart, lineEnd) is specifiers of the declaration below it and nothing else: words of storage,
    // linkage and inlining (`constexpr`, `inline`, `static`), macros of the C++ read whose every text is such words or
    // nothing (ParsedFile::specifierMacros) and attributes, after a template's or an explicit specialization's header or
    // not. fast_float.h has its macro of `constexpr` alone on the line between a template's header and the return type
    // (`template <typename T>` / `FASTFLOAT_CONSTEXPR20` / `typename std::enable_if<...>::type` / `integer_times_pow10(...)
    // noexcept;`), glog's logging.h `template <> GOOGLE_GLOG_DLL_DECL` (a macro of nothing) above an explicit
    // specialization's `void MakeCheckOpValueString(std::ostream* os, const char& v);`.
    bool specifierLine(uint32_t lineStart, uint32_t lineEnd) const
    {
      static const std::set<std::string_view> words = {"constexpr", "consteval",    "constinit",     "inline",
                                                       "static",    "extern",       "virtual",       "explicit",
                                                       "friend",    "thread_local", "__forceinline", "__inline",
                                                       "__inline__"};
      auto at = std::lower_bound(toks.begin(), toks.end(), lineStart, [](const Token& t, uint32_t o) { return t.offset < o; });
      uint32_t k = uint32_t(at - toks.begin());
      auto onLine = [&](uint32_t i) { return i < toks.size() && toks[i].offset < lineEnd; };
      // (the parentheses that close at the line's token k: an attribute's)
      auto skipParens = [&](uint32_t open)
      {
        for (int depth = 0; onLine(open); ++open)
          if (toks[open].is(P::LParen))
            ++depth;
          else if (toks[open].is(P::RParen) && --depth == 0)
            return open + 1;
        return UINT32_MAX;
      };
      if (onLine(k) && toks[k].is(Kw::template_) && onLine(k + 1) && toks[k + 1].is(P::Less))
      {
        int angles = 0;
        for (++k; onLine(k);)
        {
          if (toks[k].is(P::LParen))
          {
            k = skipParens(k);
            if (k == UINT32_MAX)
              return false;
            continue;
          }
          angles += toks[k].is(P::Less) ? 1 : toks[k].is(P::Greater) ? -1 : toks[k].is(P::Shr) ? -2 : 0;
          ++k;
          if (angles <= 0)
            break;
        }
        if (angles != 0)
          return false;
      }
      bool any = false;
      while (onLine(k))
      {
        std::string_view word = spelling(k);
        if (toks[k].is(P::LBracket) && onLine(k + 1) && toks[k + 1].is(P::LBracket))
        {
          uint32_t close = k + 2;
          while (onLine(close + 1) && !(toks[close].is(P::RBracket) && toks[close + 1].is(P::RBracket)))
            ++close;
          if (!onLine(close + 1))
            return false;
          k = close + 2;
        }
        else if ((word == "__attribute__" || word == "__declspec" || word == "alignas") && onLine(k + 1) &&
                 toks[k + 1].is(P::LParen))
        {
          k = skipParens(k + 1);
          if (k == UINT32_MAX)
            return false;
        }
        else if (toks[k].getKind() == TokenKind::Identifier || toks[k].getKind() == TokenKind::Keyword)
        {
          if (!words.count(word) && !(in.parsed && in.parsed->isMacroOf(in.parsed->specifierMacros, word, toks[k].offset)))
            return false;
          ++k;
        }
        else
          return false;
        any = true;
      }
      return any;
    }

    // Where a declaration starts: its first token is its name; the type and specifiers before it on
    // the same line belong to it as well (forward declarations are one line).
    // A class a typedef declares, `typedef struct Head { ... } Head;`.
    bool declaredByTypedef(Decl* d) const
    {
      uint32_t first = declFirstToken(d);
      for (uint32_t k = first + 1; k-- > 0 && toks[k].offset >= declStart(d);)
        if (toks[k].is(Kw::typedef_))
          return true;
      return false;
    }
    // Whether line, trimmed in front and starting at offset lineStart, is a requires clause right below a template header.
    bool requiresClauseLine(std::string_view line, uint32_t lineStart) const
    {
      return (line.starts_with("requires ") || line.starts_with("requires(")) && templateHeaderLineBefore(lineStart) != UINT32_MAX;
    }
    uint32_t declStart(Decl* d) const
    {
      uint32_t start = toks[declFirstToken(d)].offset;
      if (uint32_t header = templateHeaderLineBefore(start); header != UINT32_MAX)
        start = header; // (`int Alignment> struct MatView;`, the header's last line)
      else
        while (start > 0 && text[start - 1] != '\n' && text[start - 1] != ';' && text[start - 1] != '{' && text[start - 1] != '}')
          --start;
      // A `template<...>` header or `[[attributes]]` alone on the lines above belong to it too
      // (`template<size_t N2> friend class ImmutableString;` written on two lines).
      for (;;)
      {
        if (start == 0 || text[start - 1] != '\n')
          break;
        // (a header over several lines too, from the line its `template` starts: Blender's BLI_math_matrix_types.hh
        // declares `template<typename T,` ... `int Alignment>` above `struct MatView;`, whose removal left the header, and
        // the next class, MatBase, took it as headers of its own, until 2026-12-08: "MatBase takes 19 to 20 template
        // arguments", 183 errors of kpp's check of Blender's conversion)
        if (uint32_t header = templateHeaderLineBefore(start); header != UINT32_MAX)
        {
          start = header;
          continue;
        }
        uint32_t prevEnd = start - 1;
        uint32_t prevStart = prevEnd;
        while (prevStart > 0 && text[prevStart - 1] != '\n')
          --prevStart;
        std::string_view prev = text.substr(prevStart, prevEnd - prevStart);
        while (!prev.empty() && isspace((unsigned char)prev.front()))
          prev.remove_prefix(1);
        while (!prev.empty() && isspace((unsigned char)prev.back()))
          prev.remove_suffix(1);
        bool header = prev.size() > 8 && prev.substr(0, 8) == "template" && prev.back() == '>';
        // (and a line of its specifiers alone, a header before them or not: until 2026-12-14 the removal of fast_float's
        // forward declaration of a function template left `template <typename T>` / `constexpr` in front of the next
        // declaration, which took them, and glog's left `template <>` three times before `namespace base {`, which the
        // parse passed over)
        bool specifiers = !header && specifierLine(prevStart, prevEnd);
        bool attribute = prev.size() > 4 && prev.substr(0, 2) == "[[" && prev.substr(prev.size() - 2) == "]]";
        // (`__declspec(noinline) // To help profiling`, Unreal's FORCENOINLINE, with or without a comment after it; GCC's
        // `__attribute__((noinline))`, SDL3's, which stayed before the next declaration when this one was removed)
        std::string_view spec = prev.substr(0, prev.find("//"));
        size_t word = spec.starts_with("__declspec") ? 10 : spec.starts_with("__attribute__") ? 13 : 0;
        size_t open = word ? spec.find_first_not_of(" \t", word) : std::string_view::npos;
        if (open != std::string_view::npos && spec[open] == '(')
        {
          while (!spec.empty() && isspace((unsigned char)spec.back()))
            spec.remove_suffix(1);
          attribute = attribute || (spec.back() == ')' && spec.find(';') == std::string_view::npos && spec.find('{') == std::string_view::npos);
        }
        // (and a requires clause on a line of its own between the header and the declaration, Unreal's StructuredLog.cpp
        // `template <UE::CCharType FormatCharType>` / `requires ...` / `static void BasicLogV(...)`: a file's own function
        // written there took `private` after the clause, a parse error)
        bool clause = !header && requiresClauseLine(prev, prevStart);
        // (and blank lines between such a clause and the declaration: the macro on the line between them in Unreal's
        // `requires ...` / `UE_AUTORTFM_ALWAYS_OPEN` / `static void BasicLogV(...)` is left a blank line)
        bool blankBelowClause = false;
        if (prev.empty())
        {
          uint32_t above = prevStart;
          while (above > 0 && text[above - 1] == '\n')
          {
            uint32_t lineEnd = above - 1;
            uint32_t lineStart = lineEnd;
            while (lineStart > 0 && text[lineStart - 1] != '\n')
              --lineStart;
            std::string_view line = text.substr(lineStart, lineEnd - lineStart);
            size_t first = line.find_first_not_of(" \t\r");
            if (first != std::string_view::npos)
            {
              blankBelowClause = requiresClauseLine(line.substr(first), lineStart);
              break;
            }
            above = lineStart;
          }
        }
        if (!header && !attribute && !specifiers && !clause && !blankBelowClause)
          break;
        start = prevStart;
      }
      return start;
    }

    // An attribute that a function's declaration elsewhere has, which the conversion drops, and its definition f does not:
    // before the definition, after its `static`, which goes and whose `private ` comes before it. (Before whatever else the
    // definition begins with is written as; dropped with the whole definition's removal. Until 2026-12-22 one whose first
    // token is written otherwise, a `static` or an `int`, lost it: `[[noreturn]] static void fail();`, "the end of a
    // function that returns a value is reached" where one called it.)
    void carryAttribute(FunctionDecl* f, const std::string& attribute, const std::string& what)
    {
      uint32_t first = declFirstToken(f), start = declStart(f);
      while (first > 0 && toks[first - 1].offset >= start)
        --first;
      if (spelling(first) == "template")
      {
        todo(toks[f->token].offset, "a template whose declaration says " + what + ", written without it");
        return;
      }
      if (toks[first].is(Kw::static_))
        ++first;
      insertFirst(toks[first].offset, toks[f->body->token].offset - toks[first].offset, attribute + " ");
      counts.add(what + " carried from a declaration to the definition");
    }

    // GCC's weak attribute written before a declaration or definition (InlineBodies::weak), after its `extern "C"`.
    void writeWeak(Decl* d)
    {
      if (!inlineBodies || !inlineBodies->weak.count(d))
        return;
      uint32_t first = declFirstToken(d), start = declStart(d);
      while (first > 0 && toks[first - 1].offset >= start)
        --first;
      if (toks[first].is(Kw::extern_) && toks[first + 1].getKind() == TokenKind::String)
        first += 2;
      insertFirst(toks[first].offset, toks[first].length, "__attribute__((weak)) ");
      counts.add("declarations that #pragma weak, or another declaration, makes weak written with the attribute");
    }

    // --- bodies: this-> and fallthrough ---

    // Whether variable v, whose parent is a class, is one of the class's data members. A local of
    // a lambda in a constructor's member initializers has the class as its parent too (the
    // initializers are parsed in class scope) and is no member: `: ScopedTypeMigration([&] {
    // PropertyTree result; ...; return result; }(), ...)` keeps `result` as it is.
    std::map<Decl*, std::set<Decl*>> dataMemberCache;
    bool isDataMember(Decl* v)
    {
      auto it = dataMemberCache.find(v->parent);
      if (it == dataMemberCache.end())
      {
        std::set<Decl*> members;
        for (Decl* m : static_cast<ClassDecl*>(v->parent)->members)
          if (m->kind == NodeKind::VariableDecl)
            members.insert(m);
        it = dataMemberCache.emplace(v->parent, std::move(members)).first;
      }
      return it->second.count(v) != 0;
    }

    // The non-static data members and methods that C++ finds for a bare name in a class: its own, but no friend that it declares, and
    // those of its bases, but for a base that the arguments of a template around it decide, whose names a using-declaration of the
    // class brings (`using Base<T>::size;`). Until 2026-12-30 `pick(t)` in a `struct Box : Base<T>` was `this->pick(t)` where Base has a
    // pick, that one, silently, in the place of the one in t's namespace, and a friend's name in a template or a lambda an error.
    std::map<Decl*, std::set<uint32_t>> memberNameCache;
    const std::set<uint32_t>& memberNames(Decl* cls)
    {
      auto it = memberNameCache.find(cls);
      if (it != memberNameCache.end())
        return it->second;
      std::set<uint32_t>& names = memberNameCache[cls];
      std::set<uint32_t> ofDependent; // (the dependent bases')
      // (own: the class itself or a template around it, whose dependent bases C++ does not look in; else an instance that it derives from)
      std::function<void(Decl*, int, bool, std::set<uint32_t>&)> collect = [&](Decl* d, int depth, bool own, std::set<uint32_t>& into)
      {
        Decl* def = global.definitionOf(d);
        if (!def || def->kind != NodeKind::ClassDecl || depth > 8)
          return;
        auto* c = static_cast<ClassDecl*>(def);
        for (Decl* m : c->members)
        {
          if (m->flags & (DF_Static | DF_Friend))
            continue;
          if (m->kind == NodeKind::VariableDecl && !(m->flags & DF_Typedef) && static_cast<VariableDecl*>(m)->name.parts.size() == 1)
            into.insert(static_cast<VariableDecl*>(m)->name.parts[0].symbol);
          else if (m->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(m)->name.parts.size() == 1 &&
                   static_cast<FunctionDecl*>(m)->name.parts[0].special == 0)
            into.insert(static_cast<FunctionDecl*>(m)->name.parts[0].symbol);
        }
        for (const ClassDecl::Base& b : c->bases)
          if (b.type && b.type->kind == NodeKind::NamedType)
            if (const Ty* bt = global.typeOfAst(b.type, c); bt && bt->decl)
            {
              const bool dependent = own && global.dependentBase(c, b.type);
              collect(bt->decl, depth + 1, own && !dependent && global.types().isDependent(bt), dependent ? ofDependent : into);
            }
        if (own)
          for (Decl* m : c->members)
            if (m->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(m)->name.empty() && ofDependent.count(static_cast<UsingNameDecl*>(m)->name.last().symbol))
              into.insert(static_cast<UsingNameDecl*>(m)->name.last().symbol);
      };
      collect(cls, 0, true, names);
      return names;
    }

    // Whether a macro's text is specifiers of a declaration and nothing else, or nothing at all: words of storage, linkage and
    // inlining, GNU's and Microsoft's attributes, and macros of such texts.
    bool writesSpecifiersAlone(const std::string& body, uint32_t offset, int depth = 0) const
    {
      static const std::set<std::string_view> words = {"constexpr", "consteval", "constinit",    "inline",   "static",
                                                       "extern",    "virtual",   "explicit",     "friend",   "thread_local",
                                                       "__inline",  "__inline__", "__forceinline"};
      for (size_t i = 0; i < body.size();)
      {
        if (isspace((unsigned char)body[i]))
        {
          ++i;
          continue;
        }
        size_t end = i;
        while (end < body.size() && isIdentChar(body[end]))
          ++end;
        const std::string word = body.substr(i, end - i);
        if (word.empty() || depth > 8)
          return false;
        i = end;
        const size_t open = body.find_first_not_of(" \t", end);
        const size_t close = open != std::string::npos && body[open] == '(' ? closingParenthesis(body, open) : std::string::npos;
        if (words.count(word))
          continue;
        const LocalMacro* called = close == std::string::npos ? nullptr : localMacroAt(word, offset);
        const std::string* text = called ? &called->body : objectMacroUseAt(word, offset);
        if (word != "__attribute__" && word != "__declspec" && !(text && writesSpecifiersAlone(*text, offset, depth + 1)))
          return false;
        if (called || !text)
          i = close == std::string::npos ? end : close + 1;
      }
      return true;
    }

    // The place of `implicit` among the specifiers of f, a constructor or a conversion function: before them, but past what
    // macros write there that is none, a template's head (`CONSTRAINED_TEMPLATE(C, bool C = IsConst) Iterator(const
    // Iterator<false>& other)`), `[[nodiscard]]`, which kpp takes before `implicit` alone, or another member; also one of the
    // converter's own table whose text there is an attribute (`ALWAYS_INLINE`, `[[forceinline]]`), and a function-like one,
    // whose expansion takes the place of what is inserted at its use.
    uint32_t specifiersStart(const FunctionDecl* f) const
    {
      const uint32_t own = f->name.last().symbol;
      uint32_t start = f->token;
      for (uint32_t k = f->token; k + 1 < toks.size();)
      {
        if (toks[k].is(P::LBracket) && toks[k + 1].is(P::LBracket))
        {
          uint32_t end = k + 2;
          while (end + 1 < toks.size() && !(toks[end].is(P::RBracket) && toks[end + 1].is(P::RBracket)))
            ++end;
          k = start = end + 2;
          continue;
        }
        if (toks[k].getKind() == TokenKind::Punctuator) // (past the function's own name, which a macro writes)
          return f->token;
        // (a name before the function's own, or `operator`, that qualifies nothing is a macro's)
        if (toks[k].getKind() != TokenKind::Identifier || (own != UINT32_MAX && toks[k].id == own) ||
            toks[k + 1].is(P::ColonColon) || toks[k + 1].is(P::Less))
          return start;
        const uint32_t close = toks[k + 1].is(P::LParen) ? closingParenToken(k + 1) : k;
        if (close == UINT32_MAX)
          return f->token;
        const std::string name(spelling(k));
        const LocalMacro* called = close == k ? nullptr : localMacroAt(name, toks[k].offset);
        const std::string* body = called ? &called->body : objectMacroUseAt(name, toks[k].offset);
        const auto known = ownMacro(name) ? knownMacros.end() : knownMacros.find(name);
        k = close + 1;
        if (called || (known != knownMacros.end() ? known->second.starts_with("[[")
                                                  : body && !writesSpecifiersAlone(*body, toks[k].offset)))
          start = k;
      }
      return f->token;
    }

    // The `explicit` among f's specifiers, or UINT32_MAX: back from its name, past an `explicit(cond)`'s
    // parentheses, to the end of what precedes the declaration.
    uint32_t explicitToken(FunctionDecl* f)
    {
      // (forward from the declaration's first token to its name or `operator`)
      const uint32_t first = specifiersStart(f);
      for (uint32_t k = first; k < toks.size() && k < first + 16; ++k)
      {
        if (toks[k].is(Kw::explicit_))
          return k;
        if (toks[k].is(P::LParen) && k > first && toks[k - 1].id != f->name.last().symbol && closingParenToken(k) != UINT32_MAX)
          k = closingParenToken(k); // (a macro's arguments)
        else if (toks[k].is(Kw::operator_) || toks[k].is(P::LParen) || toks[k].is(P::Semi) || toks[k].is(P::LBrace))
          break;
      }
      for (uint32_t k = f->token; k > 0 && f->token - k < 64;)
      {
        --k;
        const Token& t = toks[k];
        if (t.is(Kw::explicit_))
          return k;
        if (t.is(P::RParen))
        {
          for (int depth = 0;; --k)
          {
            if (toks[k].is(P::RParen))
              ++depth;
            else if (toks[k].is(P::LParen) && --depth == 0)
              break;
            if (k == 0)
              return UINT32_MAX;
          }
          continue;
        }
        if (t.is(P::Semi) || t.is(P::LBrace) || t.is(P::RBrace) || t.is(P::Colon) || t.is(P::Greater) || t.is(P::Shr))
          return UINT32_MAX;
      }
      return UINT32_MAX;
    }

    // Explicit by default (design.md, kovarex 2026-11-07): kpp has no `explicit`. The plain word goes, as an
    // unmarked constructor or conversion operator is what it said; `explicit(cond)` is `implicit(...)` of
    // the condition turned round, as the compiler's fix writes it: a negation's operand, else `!cond`.
    void writeExplicitByDefault(FunctionDecl* f)
    {
      uint32_t at = explicitToken(f);
      if (at == UINT32_MAX || at + 1 >= toks.size())
      {
        todo(toks[f->token].offset, "an explicit constructor or conversion whose `explicit` was not found");
        return;
      }
      if (!toks[at + 1].is(P::LParen))
      {
        remove(toks[at].offset, toks[at + 1].offset - toks[at].offset);
        counts.add("explicit removed");
        return;
      }
      uint32_t close = closingParenToken(at + 1);
      if (close == UINT32_MAX)
      {
        todo(toks[at].offset, "an explicit(condition) whose `)` was not found");
        return;
      }
      std::string condition(text.substr(endOffset(at + 1), toks[close].offset - endOffset(at + 1)));
      replace(toks[at].offset, endOffset(close) - toks[at].offset, "implicit(" + explicitConditionTurned(condition) + ")");
      counts.add("explicit(condition) written as implicit(!condition)");
    }

    // An `explicit(condition)`'s condition turned round, for kpp's implicit(...): a negation's operand, else `!condition`,
    // `!(condition)` where it is no operand.
    static std::string explicitConditionTurned(std::string condition)
    {
      while (!condition.empty() && isspace((unsigned char)condition.front()))
        condition.erase(0, 1);
      while (!condition.empty() && isspace((unsigned char)condition.back()))
        condition.pop_back();
      // (an operand: no space, operator or `?` outside brackets, `isSame<A, B>` and `f(x)` included)
      auto operand = [](std::string_view s)
      {
        if (s.empty())
          return false;
        int depth = 0;
        for (char c : s)
        {
          if (c == '(' || c == '[' || c == '<')
            ++depth;
          else if (c == ')' || c == ']' || c == '>')
            --depth;
          else if (depth == 0 && !isIdentChar(c) && c != ':')
            return false;
        }
        return depth == 0;
      };
      return condition.size() > 1 && condition[0] == '!' && operand(std::string_view(condition).substr(1)) ? condition.substr(1)
           : operand(condition)                                                                     ? "!" + condition
                                                                                                     : "!(" + condition + ")";
    }

    // Whether a function is virtual by an object macro among its specifiers, which the parse passed over (skipMacroSpecifier)
    // and the conversion writes out at its uses (isSplicedMacroBody): Bullet's btDbvt.h, `#define DBVT_VIRTUAL virtual`
    // where its build makes ICollide's functions virtual (nothing where its policies are template parameters), before each
    // of them. Until 2026-12-14 such a macro stayed a name, an error at each use, and the functions that override one said
    // no `override`, nor were their structs classes. The macro's text is the one that holds at the declaration: of this
    // file's, objectMacroUseAt's; of another file's, the one that file reads there (objectMacroOfFileAt), for btDbvt.h
    // #undefs DBVT_VIRTUAL at its end, and the files that include it see none (until 2026-12-14 the structs that derive
    // from ICollide in seven files, btDbvtBroadphase.cpp's btDbvtTreeCollider, btSoftBodyInternals.h's ClusterBase, ...,
    // which took the text those files see, stayed structs without `override`, kpp's errors); where that file says nothing
    // of the name, the one the headers this file reaches give.
    bool virtualByMacro(const Decl* d) const
    {
      if (in.c || d->kind != NodeKind::FunctionDecl || (d->flags & DF_Constructor) || !d->file || !d->file->tokens)
        return false;
      auto* f = static_cast<const FunctionDecl*>(d);
      const std::vector<Token>& ts = *d->file->tokens;
      for (uint32_t k = d->token; k < ts.size() && k < d->endToken; ++k)
      {
        // (the specifiers end at the return type, at a destructor's `~` and at `operator`)
        if ((f->returnType && k >= f->returnType->token) || ts[k].is(P::Tilde) || ts[k].is(Kw::operator_))
          return false;
        if (ts[k].getKind() != TokenKind::Identifier)
          continue;
        std::string name(symbols.name(ts[k].id));
        const std::string* text = nullptr;
        std::optional<std::string> there;
        if (d->file == in.parsed)
          text = objectMacroUseAt(name, ts[k].offset);
        else if (objectMacroOfFileAt && objectMacroOfFileAt(d->file, name, ts[k].offset, &there))
          text = there ? &*there : nullptr;
        else if (auto o = objectMacros.find(name); o != objectMacros.end())
          text = &o->second;
        if (text && isSplicedMacroBody(*text) && containsWord(*text, "virtual"))
          return true;
      }
      return false;
    }

    // Whether f says override by an object macro after its parameters, written out at its uses as virtualByMacro's: Bullet's
    // btThreads.h, `#define BT_OVERRIDE override` with MSVC, `virtual int getNumThreads() const BT_OVERRIDE`, or a macro of
    // `final`. The conversion adds no `override` beside it (kpp took `override override` until 2026-12-14, and refuses it now).
    bool overrideByMacro(const FunctionDecl* f, uint32_t at) const
    {
      for (uint32_t k = f->token; k < at && k < toks.size(); ++k)
        if (toks[k].getKind() == TokenKind::Identifier)
          if (const std::string* text = objectMacroUseAt(std::string(spelling(k)), toks[k].offset);
              text && isSplicedMacroBody(*text) && (containsWord(*text, "override") || containsWord(*text, "final")))
            return true;
      return false;
    }

    // Whether a base of cls, or one of theirs, declares f's name virtual with the same parameter types and
    // constness: kpp requires `override` there (design.md 23b) and C++ libraries leave it out
    // (cxxopts). A wrong answer is loud either way: `override` of nothing, or an unmarked override, is
    // the compiler's error. A base that is an instance of a class template declares its functions with the
    // template's parameters (re2's `class Compiler : public Regexp::Walker<Frag>`, whose Walker has `virtual T
    // PreVisit(Regexp* re, T parent_arg, bool* stop)`): its parameter types are compared as the base clause's
    // arguments make them, each type parameter written as its argument is (writtenTemplateArguments). open: whether it is
    // false and a base on the way is none this knows, one a template's parameter names or chooses (overrideOfInstances).
    bool overridesBaseVirtual(FunctionDecl* f, Decl* cls, bool& open)
    {
      // (a name or an operator's: freestyle's `int operator()(Interface0DIterator &iter);` in each class derived from
      // UnaryFunction0D<T>, whose operator() is virtual, was left without override until 2026-12-15, "this operator
      // overrides a virtual function", 79 errors of kpp's check of Blender's conversion)
      if (f->name.parts.size() != 1 || (f->name.parts[0].special != 0 && f->name.parts[0].special != 2))
        return false;
      const NamePart& own = f->name.parts[0];
      uint32_t name = own.symbol;
      std::function<bool(Decl*, int)> inBases = [&](Decl* d, int depth)
      {
        Decl* def = global.definitionOf(d);
        if (!def || def->kind != NodeKind::ClassDecl || depth > 8)
          return false;
        auto* c = static_cast<ClassDecl*>(def);
        for (const ClassDecl::Base& b : c->bases)
        {
          const Ty* bt = b.type && b.type->kind == NodeKind::NamedType ? global.typeOfAst(b.type, c) : nullptr;
          open = open || !bt || !bt->decl || bt->decl->kind != NodeKind::ClassDecl;
          if (!b.type || b.type->kind != NodeKind::NamedType)
            continue;
          if (!bt || !bt->decl)
          {
            // (std::exception and its family, which the conversion's resolve does not know: their
            // virtual function is `what() const`, the stdlib's Exception's)
            static const std::set<std::string> exceptions = {"exception", "logic_error", "runtime_error", "out_of_range", "invalid_argument",
                                                             "length_error", "domain_error", "range_error", "overflow_error", "underflow_error", "bad_alloc"};
            const QualifiedName& bn = static_cast<NamedType*>(b.type)->name;
            if (bn.parts.size() == 2 && symbols.name(bn.parts[0].symbol) == "std" && exceptions.count(std::string(symbols.name(bn.parts[1].symbol))) &&
                own.special == 0 && symbols.name(name) == "what" && f->params.empty() && (f->flags & DF_Const))
              return true;
            continue;
          }
          Decl* baseDef = global.definitionOf(bt->decl);
          if (baseDef && baseDef->kind == NodeKind::ClassDecl)
          {
            std::map<uint32_t, std::string> arguments = writtenTemplateArguments(static_cast<NamedType*>(b.type), baseDef, c->file);
            for (Decl* m : static_cast<ClassDecl*>(baseDef)->members)
              if (m->kind == NodeKind::FunctionDecl && ((m->flags & (DF_Virtual | DF_Override)) || virtualByMacro(m)))
              {
                auto* v = static_cast<FunctionDecl*>(m);
                if (v->name.parts.size() == 1 && v->name.parts[0].special == own.special && v->name.parts[0].symbol == name &&
                    v->name.parts[0].opToken == own.opToken &&
                    v->params.size() == f->params.size() && (v->flags & DF_Const) == (f->flags & DF_Const) &&
                    sameParameters(v, f, arguments.empty() ? nullptr : &arguments))
                  return true;
              }
          }
          if (inBases(bt->decl, depth + 1))
            return true;
        }
        return false;
      };
      return inBases(cls, 0);
    }

    // Class c's name as f's declaration writes it: its namespaces' and classes' before it, and from the global scope where a
    // closer declaration hides the first of them; empty for a class of a function or one without a name.
    std::string classNameIn(const ClassDecl* c, FunctionDecl* f)
    {
      const std::string qualifier = absoluteQualifierOf(c);
      if (qualifier.empty() || c->name.empty())
        return std::string();
      std::vector<NamePart> parts(c->name.parts.begin(), c->name.parts.end());
      for (const Decl* p = c->parent; p; p = p->parent)
        if (const QualifiedName* around = p->kind == NodeKind::ClassDecl ? &static_cast<const ClassDecl*>(p)->name : &static_cast<const NamespaceDecl*>(p)->nested;
            !around->empty())
          parts.insert(parts.begin(), around->parts.begin(), around->parts.end());
        else if (p->kind == NodeKind::NamespaceDecl && static_cast<const NamespaceDecl*>(p)->name != UINT32_MAX)
          parts.insert(parts.begin(), NamePart{.symbol = static_cast<const NamespaceDecl*>(p)->name});
      NamedType written{};
      written.kind = NodeKind::NamedType;
      written.token = f->token;
      written.name.parts = {parts.data(), uint32_t(parts.size())};
      const Ty* found = global.typeOfAst(&written, f);
      const bool finds = found && found->decl && global.definitionOf(found->decl) == c;
      return (finds ? qualifier.substr(2) : qualifier) + nameText(c->name, symbols);
    }

    // The override that f, a member of a class template with a base that a parameter names or chooses, needs in the instances that
    // the program names: ` override` where it overrides a virtual function in each of them, and where in some alone the classes
    // that declare those functions, ` override(std::isBaseOf<Collector, This>)`. C++ says nothing either way, and kpp asks each
    // instance (design.md 23b): Unreal's SListView<ItemType>, one of whose bases the item's traits choose, has two functions of
    // FGCObject's where they choose that one. None where no such classes tell the instances apart, as an instance of a class
    // template does not: then it is the compiler's error, which names the instance.
    std::string overrideOfInstances(FunctionDecl* f, Decl* owner)
    {
      Decl* def = global.definitionOf(owner);
      auto known = classInstances && def ? classInstances->find(def) : decltype(classInstances->end())();
      if (!classInstances || !def || known == classInstances->end())
        return std::string();
      std::vector<ClassDecl*> introducedBy;
      GlobalScope::Overrides overrides = global.overridesInInstances(f, known->second, introducedBy);
      if (overrides == GlobalScope::Overrides::Yes)
        return " override";
      if (overrides == GlobalScope::Overrides::No || introducedBy.empty())
        return std::string();
      std::vector<std::string> names;
      for (const ClassDecl* c : introducedBy)
        if (std::string name = classNameIn(c, f); !name.empty())
          names.push_back("std::isBaseOf<" + name + ", This>");
        else
          return std::string();
      std::sort(names.begin(), names.end()); // (no order of the instances, which the threads make)
      std::string condition;
      for (const std::string& name : names)
        condition += (condition.empty() ? "" : " || ") + name;
      return " override(" + condition + ")";
    }

    // What each type parameter of a class template stands for in an instance that a base clause names, as the
    // clause writes its arguments, tokens one space apart as writtenParameterType writes a type: in re2's
    // `public Regexp::Walker<Frag>`, Walker's T is `Frag`; in `Walker<Regexp*>`, `Regexp *`. The arguments are the
    // tokens of the base's last `<...>` (an argument's node starts at its operator, a pointer's at its `*`). Empty
    // when the base names no instance of templ, or its arguments are not at hand (a `>>` closing two lists, more
    // arguments than parameters). A pack or a constant parameter has no entry: a type written with it matches no
    // other.
    std::map<uint32_t, std::string> writtenTemplateArguments(const NamedType* base, Decl* templ, const ParsedFile* file)
    {
      const NamePart& last = base->name.last();
      if (!last.hasTemplateArgs || templ->templateParams.empty() || last.templateArgs.size() > templ->templateParams.size() || !file ||
          !file->tokens)
        return {};
      const std::vector<Token>& ts = *file->tokens;
      // (the last `<` outside brackets before the `,` or `{` after the base)
      uint32_t open = UINT32_MAX;
      int depth = 0;
      for (uint32_t k = base->token;; ++k)
      {
        if (k >= ts.size() || ts[k].getKind() == TokenKind::End || ts[k].is(P::Semi) || ts[k].is(P::Shr))
          return {};
        const Token& t = ts[k];
        if (depth == 0 && (t.is(P::Comma) || t.is(P::LBrace)))
          break;
        if (t.is(P::Less) && depth == 0)
          open = k;
        if (t.is(P::Less) || t.is(P::LParen) || t.is(P::LBracket))
          ++depth;
        else if ((t.is(P::Greater) || t.is(P::RParen) || t.is(P::RBracket)) && --depth < 0)
          return {};
      }
      if (open == UINT32_MAX)
        return {};
      std::vector<std::string> texts(1);
      depth = 0;
      for (uint32_t k = open + 1;; ++k)
      {
        const Token& t = ts[k];
        if (depth == 0 && t.is(P::Greater))
          break;
        if (depth == 0 && t.is(P::Comma))
        {
          texts.emplace_back();
          continue;
        }
        if (t.is(P::Less) || t.is(P::LParen) || t.is(P::LBracket))
          ++depth;
        else if (t.is(P::Greater) || t.is(P::RParen) || t.is(P::RBracket))
          --depth;
        texts.back() += (texts.back().empty() ? "" : " ") + std::string(file->text.substr(t.offset, t.length));
      }
      if (texts.size() != last.templateArgs.size())
        return {};
      std::map<uint32_t, std::string> out;
      for (size_t i = 0; i < texts.size(); ++i)
      {
        Decl* d = templ->templateParams[i];
        if (texts[i].empty() || !d || d->kind != NodeKind::TemplateParamDecl)
          return {};
        auto* p = static_cast<TemplateParamDecl*>(d);
        if (p->isType && !p->isPack && p->name != UINT32_MAX)
          out[p->name] = texts[i];
      }
      return out;
    }

    // A parameter's type as its file writes it, one space between tokens, without its name or default
    // value: the tokens between the `(` or `,` before it and the `,`, `=` or `)` after it. Empty when its
    // tokens are not at hand. With arguments (writtenTemplateArguments), a template's parameter is written as
    // its argument is.
    static std::string writtenParameterType(const ParamDecl* p, const std::map<uint32_t, std::string>* arguments = nullptr)
    {
      if (!p->file || !p->file->tokens || p->token >= p->file->tokens->size())
        return {};
      const std::vector<Token>& ts = *p->file->tokens;
      uint32_t start = p->token;
      for (int depth = 0; start > 0; --start)
      {
        const Token& t = ts[start - 1];
        if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::Greater))
          ++depth;
        else if ((t.is(P::LParen) || t.is(P::LBracket) || t.is(P::Less)) && depth > 0)
          --depth;
        else if (depth == 0 && (t.is(P::LParen) || t.is(P::Comma)))
          break;
        else if (t.is(P::Semi) || t.is(P::LBrace) || t.is(P::RBrace))
          return {};
      }
      std::string out;
      int depth = 0;
      for (uint32_t k = start; k < ts.size(); ++k)
      {
        const Token& t = ts[k];
        if (depth == 0 && (t.is(P::Assign) || t.is(P::Comma) || t.is(P::RParen)))
          break;
        if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::Less))
          ++depth;
        else if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::Greater))
          --depth;
        else if (t.is(P::Semi) || t.is(P::LBrace) || t.getKind() == TokenKind::End)
          return {};
        if (t.getKind() == TokenKind::Identifier && t.id == p->name)
          continue;
        std::string piece(p->file->text.substr(t.offset, t.length));
        if (arguments && t.getKind() == TokenKind::Identifier)
          if (auto a = arguments->find(t.id); a != arguments->end())
            piece = a->second;
        out += (out.empty() ? "" : " ") + piece;
      }
      return out;
    }

    // Whether two functions take the same parameter types (an overload of another type overrides
    // nothing): the same resolved type, or the same type as written (std::string in cxxopts' class
    // template and in its base resolve to two types in the conversion), a's with aArguments in place of its
    // class template's parameters. A wrong yes is the compiler's error, `override` of nothing.
    bool sameParameters(FunctionDecl* a, FunctionDecl* b, const std::map<uint32_t, std::string>* aArguments = nullptr)
    {
      if (a->params.size() != b->params.size() || ((a->flags ^ b->flags) & DF_Variadic))
        return false;
      const Ty* ta = global.typeOfDecl(a);
      const Ty* tb = global.typeOfDecl(b);
      bool typed = ta && tb && ta->kind == TyKind::Function && tb->kind == TyKind::Function && ta->args.size() == a->params.size() &&
                   tb->args.size() == b->params.size();
      for (size_t i = 0; i < a->params.size(); ++i)
      {
        if (typed && ta->args[i] && tb->args[i] && ta->args[i]->isKnown() && ta->args[i] == tb->args[i])
          continue;
        std::string wa = writtenParameterType(static_cast<ParamDecl*>(a->params[i]), aArguments);
        if (wa.empty() || wa != writtenParameterType(static_cast<ParamDecl*>(b->params[i])))
          return false;
      }
      return true;
    }

    // Where `override` goes in f's declaration: before the `{`, `;` or `=` that follows its parameters,
    // qualifiers and trailing return type; UINT32_MAX when the parameters' `(` is not found.
    uint32_t overrideToken(FunctionDecl* f)
    {
      uint32_t name = f->name.last().symbol;
      bool op = f->name.last().special == 2;
      uint32_t end = std::min<uint32_t>(f->endToken, uint32_t(toks.size()));
      for (uint32_t k = f->token; k + 1 < end; ++k)
      {
        uint32_t open = UINT32_MAX;
        if (!op && toks[k].getKind() == TokenKind::Identifier && toks[k].id == name && toks[k + 1].is(P::LParen))
          open = k + 1;
        // (an operator's parameters, after its punctuation: `operator()(`, `operator*(`, `operator[](`)
        else if (op && toks[k].is(Kw::operator_))
        {
          open = k + 1 + (k + 2 < end && toks[k + 1].is(P::LParen) && toks[k + 2].is(P::RParen) ? 2 : 0);
          while (open < end && !toks[open].is(P::LParen))
            ++open;
          if (open >= end)
            return UINT32_MAX;
        }
        if (open != UINT32_MAX)
        {
          uint32_t close = closingParenToken(open);
          if (close == UINT32_MAX)
            return UINT32_MAX;
          int depth = 0;
          for (uint32_t at = close + 1; at < end; ++at)
          {
            const Token& tk = toks[at];
            if (tk.is(P::LParen))
              ++depth;
            else if (tk.is(P::RParen))
              --depth;
            else if (depth == 0 && (tk.is(P::LBrace) || tk.is(P::Semi) || tk.is(P::Assign)))
              return at;
          }
          return end < toks.size() && toks[end].is(P::Semi) ? end : UINT32_MAX;
        }
      }
      return UINT32_MAX;
    }

