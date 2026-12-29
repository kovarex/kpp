// FileConverterBodies.inl: FileConverter's members: function bodies: statements and expressions, edits applied.
// Part of convert.cpp, included in struct FileConverter's body in Converter/FileConverter.hpp (a file of its own since 2026-11-05, moved without a change).

    bool terminates(Stmt* s) const
    {
      if (!s)
        return false;
      switch (s->kind)
      {
        case NodeKind::ReturnStmt: case NodeKind::BreakStmt: case NodeKind::ContinueStmt: case NodeKind::GotoStmt:
        case NodeKind::FallthroughStmt:
          return true;
        case NodeKind::ExprStmt:
        {
          Expr* e = static_cast<ExprStmt*>(s)->expr;
          return (e && e->kind == NodeKind::ThrowExpr) || isFallthroughMacroUse(s);
        }
        case NodeKind::BlockStmt:
        {
          auto* b = static_cast<BlockStmt*>(s);
          return !b->stmts.empty() && terminates(b->stmts[b->stmts.size() - 1]);
        }
        case NodeKind::IfStmt:
        {
          auto* i = static_cast<IfStmt*>(s);
          return i->else_ && terminates(i->then) && terminates(i->else_);
        }
        default: return false;
      }
    }

    // Whether the statement is a use of a macro that is C++'s fallthrough attribute, `FALLTHROUGH_INTENDED;` (re2's
    // util.h: `[[clang::fallthrough]]`), which is C++'s `[[fallthrough]];`: the token pass writes it `fallthrough;`.
    bool isFallthroughMacroUse(Stmt* s) const
    {
      if (!s || s->kind != NodeKind::ExprStmt || in.c || s->token + 1 >= toks.size() || toks[s->token].getKind() != TokenKind::Identifier ||
          !toks[s->token + 1].is(P::Semi))
        return false;
      const std::string* macro = objectMacroUseAt(std::string(spelling(s->token)), toks[s->token].offset);
      return macro && isFallthroughAttribute(*macro);
    }

    // A switch whose every case label is a stream's format flag (`switch (flags & std::ios::basefield) { case std::ios::hex:
    // ...`, abseil's int128.cc): C++ switches on fmtflags' integer, which the library's FormatFlags is only by bits(), as
    // kpp switches on no flags type. The condition and each label are written as their bits: `switch ((flags &
    // std::Ios::basefield).bits()) { case std::Ios::hex.bits():`, the same integers C++ compares. A switch with any
    // other label stays as written.
    void switchOnStreamFlags(SwitchStmt* sw)
    {
      static const std::set<std::string_view> formatFlags = {"dec", "hex", "oct", "fixed", "scientific", "left", "right",
        "internal", "boolalpha", "showbase", "showpoint", "showpos", "skipws", "unitbuf", "uppercase", "basefield",
        "adjustfield", "floatfield"};
      if (in.c || sw->init || !sw->body || sw->body->kind != NodeKind::BlockStmt || sw->token + 1 >= toks.size() ||
          !toks[sw->token].is(Kw::switch_) || !toks[sw->token + 1].is(P::LParen))
        return;
      uint32_t close = closingParenToken(sw->token + 1);
      if (close == UINT32_MAX)
        return;
      std::vector<uint32_t> names; // each label's flag's name token
      for (Stmt* st : static_cast<BlockStmt*>(sw->body)->stmts)
      {
        if (st->kind == NodeKind::DefaultStmt)
          continue;
        if (st->kind != NodeKind::CaseStmt)
          continue;
        auto* c = static_cast<CaseStmt*>(st);
        // `case std::ios::NAME:` or `case std::ios_base::NAME:`, alone
        uint32_t k = c->token;
        if (c->rangeEnd || !c->moreValues.empty() || k + 6 >= toks.size() || !toks[k].is(Kw::case_) || spelling(k + 1) != "std" ||
            !toks[k + 2].is(P::ColonColon) || (spelling(k + 3) != "ios" && spelling(k + 3) != "ios_base") ||
            !toks[k + 4].is(P::ColonColon) || !formatFlags.count(spelling(k + 5)) || !toks[k + 6].is(P::Colon))
          return;
        names.push_back(k + 5);
      }
      if (names.empty())
        return;
      insert(endOffset(sw->token + 1), "(");
      insert(toks[close].offset, ").bits()");
      for (uint32_t n : names)
        insert(endOffset(n), ".bits()");
      counts.add("switches on a stream's format flags written on their bits");
    }

    void walkSwitchBody(Stmt* body, Decl* owner)
    {
      if (!body || body->kind != NodeKind::BlockStmt)
      {
        walkStmt(body, owner);
        return;
      }
      auto* b = static_cast<BlockStmt*>(body);
      Stmt* last = nullptr; // last statement since the previous label
      Stmt* beforeLast = nullptr; // and the one before it
      // The body's head, before its first label: whether a label is seen, and whether a statement of the head runs
      // something. Declarations that run nothing (`switch (ty) { using enum Kind; case Motion: ...`, Blender's
      // GHOST_SystemWayland) run on into no label, and kpp has their names in scope through the body, as C++ does: no
      // `fallthrough;` follows them (until 2026-12-14 one did).
      bool labelled = false, headRuns = false;
      // a label with nothing after it so far: in C++ it shares the next label's statements, in kpp it would run none
      Stmt* bareLabel = nullptr;
      bool writtenFallthrough = false; // and whether the label's only statement is C++'s `[[fallthrough]];`
      // such labels and the label after each, joined into one label (or given `fallthrough;`, which the statements
      // they share indent) by shareLabels
      std::vector<SharedLabel> shared;
      for (Stmt* s : b->stmts)
      {
        // A label, or a macro's use that writes one (stb_image's `STBI__CASE(1,2) { ... } break;`, Agui's
        // `HANDLE_CASE(Type::X, member);`, Lua's vmcase): the case before it ends there.
        bool label = s->kind == NodeKind::CaseStmt || s->kind == NodeKind::DefaultStmt;
        bool macroLabel = !label && writesLabel(s);
        if (label || macroLabel)
        {
          if (bareLabel && !last)
            shared.push_back({bareLabel, s, writtenFallthrough});
          bareLabel = label ? s : nullptr;
          writtenFallthrough = false;
          if (last)
            caseEndingStatements.insert(toks[last->token].offset);
          removeTrailingBreak(last, beforeLast);
          moveFallthroughOutOfBlock(last);
          bool quietHead = !labelled && !headRuns;
          labelled = true;
          if (last && !terminates(last) && !quietHead)
          {
            // Indented as the case's last statement (its line's), before the label (which keeps its own).
            uint32_t at = toks[s->token].offset;
            uint32_t lineStart = at;
            while (lineStart > 0 && text[lineStart - 1] != '\n')
              --lineStart;
            std::string labelIndent(text.substr(lineStart, at - lineStart)), indent;
            uint32_t lastLine = toks[last->token].offset;
            while (lastLine > 0 && text[lastLine - 1] != '\n')
              --lastLine;
            for (uint32_t k = lastLine; k < text.size() && (text[k] == ' ' || text[k] == '\t'); ++k)
              indent += text[k];
            // (after a macro's label alone, `IDP_ANY_STRUCT_TYPE_CASE:` before `case IDP_FLOAT:`, a step in from the labels)
            std::string deeper = indent.size() > labelIndent.size() && indent.compare(0, labelIndent.size(), labelIndent) == 0
                                     ? indent.substr(labelIndent.size())
                                 : last->kind == NodeKind::LabelStmt ? std::string("  ")
                                                                     : std::string();
            // A label after other text on its line (a switch written on one line, `switch (x) { case 1: g(1); case 2:
            // g(2); }`, or a macro's use writing the label after another's, `SKIP(Abs, 2) SKIP(Neg, 3)`) gets
            // `fallthrough;` on that line, before the label: the text before it is no indent (written again on the next
            // line, it ran the case's statements twice where it parsed), and a macro's use there was left to a todo
            // that wrote nothing, its case ending at the label.
            bool labelStartsLine = labelIndent.find_first_not_of(" \t") == std::string::npos;
            // (before a macro's use at its line's start: an insertion at the use is inside the use's replacement;
            // after other text, insertBefore's goes before what the replacement writes)
            uint32_t where = macroLabel && labelStartsLine ? lineStart : at;
            if (macroLabel && !labelStartsLine)
              insertBefore(where, "fallthrough; ");
            else if (!labelStartsLine)
              insert(where, "fallthrough; ");
            else
              insert(where, macroLabel ? labelIndent + deeper + "fallthrough;\n" : deeper + "fallthrough;\n" + labelIndent);
            counts.add("fallthrough added");
            // (after a macro's use, `vmcase(4, ...)`, whose expansion the parse does not see: withdrawn when its
            // expansion ends with the case's break, which dropTrailingBreaksInExpansion drops)
            fallthroughAfterUse[toks[last->token].offset] = where;
          }
          last = beforeLast = nullptr;
          if (s->kind == NodeKind::CaseStmt)
            walkExpr(static_cast<CaseStmt*>(s)->value, owner);
          if (label)
            continue;
          // (the use itself: what it writes after its label is its case's, its arguments rewritten as any
          // statement's; it counts as no statement, so `STBI__CASE(1,2) break;` keeps a break that may be a loop's)
          walkStmt(s, owner);
          last = s;
          continue;
        }
        walkStmt(s, owner);
        if (!labelled && !runsNothing(s))
          headRuns = true;
        if ((s->kind == NodeKind::FallthroughStmt || isFallthroughMacroUse(s)) && bareLabel && !last && !writtenFallthrough)
        {
          // (`case A: [[fallthrough]]; case B:` is labels side by side too: joined, the statement goes with the text
          // between them)
          writtenFallthrough = true;
          continue;
        }
        if (s->kind != NodeKind::EmptyStmt) // (`default: { ...; break; };`: the block is its last statement)
        {
          beforeLast = last;
          last = s;
          bareLabel = nullptr;
          writtenFallthrough = false;
          shareLabels(shared, s);
        }
      }
      shareLabels(shared, nullptr);
      if (last)
        caseEndingStatements.insert(toks[last->token].offset);
      removeTrailingBreak(last, beforeLast); // (the last group's)
      declareBeforeLabels(b);
    }

    // The declarations in a case's statements that a later case names. C++'s switch is one scope, `case 0: int count; ...
    // case 1: count = 2;`, and jumps past a declaration that runs nothing; kpp's cases are a scope each, and all see what the
    // body declares before its first label. They are written there (switchDeclarations): a variable without an initializer, a
    // static one of a literal, a type, another name. One stays where it is, the error "'count' is not declared" as until
    // 2026-12-29, where a case before it has the name for something else.
    void declareBeforeLabels(const BlockStmt* b)
    {
      if (!b->endToken || !toks[b->token].is(P::LBrace))
        return;
      const uint32_t begin = endOffset(b->token);
      auto isLabel = [&](Stmt* s) { return s->kind == NodeKind::CaseStmt || s->kind == NodeKind::DefaultStmt || writesLabel(s); };
      size_t first = 0;
      while (first < b->stmts.size() && !isLabel(b->stmts[first]))
        ++first;
      // Whether the tokens [from, to) name what `symbol` is there but for one of the body's own locals declared after `declared`
      auto names = [&](uint32_t symbol, uint32_t from, uint32_t to, uint32_t declared)
      {
        const std::string name(symbols.name(symbol));
        for (uint32_t k = from; k < to; ++k)
        {
          if (toks[k].getKind() != TokenKind::Identifier || toks[k].id != symbol ||
              (k > 0 && (toks[k - 1].is(P::Dot) || toks[k - 1].is(P::Arrow) || toks[k - 1].is(P::ColonColon))))
            continue;
          bool another = false;
          for (const auto* locals : {&localNames, &localTypeNames})
            if (auto l = locals->find(name); l != locals->end())
              for (auto [at, end] : l->second)
                another = another || (at > declared && at <= toks[k].offset && toks[k].offset < end);
          if (!another)
            return true;
        }
        return false;
      };
      std::vector<std::pair<uint32_t, uint32_t>> moved; // (their tokens)
      uint32_t label = UINT32_MAX;                      // (the next one after the statement)
      for (size_t i = b->stmts.size(); i-- > first;)
      {
        if (isLabel(b->stmts[i]))
          label = b->stmts[i]->token;
        std::vector<uint32_t> declared;
        if (label == UINT32_MAX || b->stmts[i]->kind != NodeKind::DeclStmt ||
            !namesDeclaredForAllCases(static_cast<DeclStmt*>(b->stmts[i]), declared))
          continue;
        const uint32_t from = b->stmts[i]->token;
        uint32_t to = b->stmts[i + 1]->token;
        while (to > from && !toks[to - 1].is(P::Semi))
          --to;
        const bool asked = std::any_of(declared.begin(), declared.end(), [&](uint32_t symbol)
        {
          return names(symbol, label, b->endToken, endOffset(to - 1)) ||
                 std::any_of(moved.begin(), moved.end(), [&](const std::pair<uint32_t, uint32_t>& other)
                 {
                   return names(symbol, other.first, other.second, endOffset(to - 1));
                 });
        });
        if (to == from || !asked || std::any_of(declared.begin(), declared.end(), [&](uint32_t symbol)
                                    {
                                      return names(symbol, b->token + 1, from, begin);
                                    }))
          continue;
        moved.push_back({from, to});
      }
      for (size_t i = moved.size(); i-- > 0;)
      {
        switchDeclarations.push_back({begin, toks[b->stmts[first]->token].offset, toks[moved[i].first].offset,
                                      endOffset(moved[i].second - 1)});
        counts.add("declarations of a case that a later one names written before the first label");
      }
    }

    // The names that a declaration in a case's statements declares, false for one that does not go before the first label:
    // what runs there, an initializer or a constructor, would not.
    bool namesDeclaredForAllCases(const DeclStmt* s, std::vector<uint32_t>& names)
    {
      auto isLiteral = [](Expr* value)
      {
        bool literal = true;
        forEachNodeExcept(
            value,
            [&](Node* n)
            {
              auto* name = n->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(n) : nullptr;
              literal = literal && n->kind != NodeKind::CallExpr && n->kind != NodeKind::NewExpr &&
                        n->kind != NodeKind::LambdaExpr && n->kind != NodeKind::FunctionalCastExpr &&
                        (!name || (name->resolved && name->resolved->kind == NodeKind::EnumeratorDecl));
            },
            [](Node*) { return false; });
        return literal;
      };
      for (Decl* d : s->decls)
        if (d->kind == NodeKind::VariableDecl)
        {
          auto* v = static_cast<VariableDecl*>(d);
          if (v->name.empty() || !v->structuredBindings.empty())
            return false;
          if (v->init && !(d->flags & DF_Typedef))
          {
            const Ty* t = d->flags & DF_Static ? global.typeOfDecl(v) : nullptr;
            while (t && t->kind == TyKind::Array)
              t = t->inner;
            if (!t || !t->isScalar() || !isLiteral(v->init))
              return false;
          }
          names.push_back(v->name.last().symbol);
        }
        else if (d->kind == NodeKind::UsingAliasDecl)
          names.push_back(static_cast<UsingAliasDecl*>(d)->name);
        else if (d->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(d)->name.empty())
          names.push_back(static_cast<ClassDecl*>(d)->name.last().symbol);
        else if (d->kind == NodeKind::EnumDecl)
        {
          auto* e = static_cast<EnumDecl*>(d);
          if (!e->name.empty())
            names.push_back(e->name.last().symbol);
          for (Decl* value : e->isClass ? Span<Decl*>() : e->enumerators)
            names.push_back(static_cast<EnumeratorDecl*>(value)->name);
        }
        else if (d->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(d)->isEnum)
          names.push_back(static_cast<UsingNameDecl*>(d)->name.last().symbol);
        else if (d->kind == NodeKind::FunctionDecl)
          names.push_back(static_cast<FunctionDecl*>(d)->name.last().symbol);
        else
          return false;
      return true;
    }

    // A switch without a `default` over an enumeration some of whose enumerators its cases leave out: C++ lets their values
    // fall out of it, where a kpp enum's switch names every value or has a `default` (design.md 8.4), and one of an unscoped
    // enumeration is a likely slip (design.md 7, item 8), so it gets an empty one after its last case. (Until 2026-12-23 it was
    // left, "switch on E does not handle X", 429 of a large program's.) One that names every value gets none: a value outside them stops
    // the program there if the enumeration is a kpp enum, as in kpp's own code.
    void defaultForEnumeratorsLeftOut(SwitchStmt* sw)
    {
      auto* b = sw->body && sw->body->kind == NodeKind::BlockStmt ? static_cast<BlockStmt*>(sw->body) : nullptr;
      if (!b || !b->endToken || b->endToken >= toks.size() || macrosWriteLabels(b))
        return;
      EnumDecl* e = nullptr;
      std::set<const Decl*> named;
      const Stmt* first = nullptr;
      for (Stmt* s : b->stmts)
      {
        if (s->kind != NodeKind::CaseStmt)
        {
          // (labels nested in a statement: what they name, a `default` among it, is not looked for)
          bool label = s->kind == NodeKind::DefaultStmt;
          if (!label)
            forEachNodeExcept(
                s, [&](Node* n) { label = label || n->kind == NodeKind::CaseStmt || n->kind == NodeKind::DefaultStmt; },
                [](Node* n) { return n->kind == NodeKind::SwitchStmt; });
          if (label)
            return;
          continue;
        }
        first = first ? first : s;
        Expr* value = static_cast<CaseStmt*>(s)->value;
        while (value && value->kind == NodeKind::ParenExpr)
          value = static_cast<ParenExpr*>(value)->inner;
        Decl* d = value && value->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(value)->resolved : nullptr;
        if (static_cast<CaseStmt*>(s)->rangeEnd)
          return;
        if (!d || d->kind != NodeKind::EnumeratorDecl || !d->parent || d->parent->kind != NodeKind::EnumDecl)
          continue;
        e = static_cast<EnumDecl*>(d->parent);
        named.insert(d);
      }
      if (!e || !e->file || !e->file->tokens)
        return;
      // (an unscoped enumeration's cases name numbers of another type's switch as well: `switch (int(p)) { case One: … }`)
      if (!e->isClass)
      {
        Node* c = sw->cond;
        while (c && c->kind == NodeKind::ParenExpr)
          c = static_cast<ParenExpr*>(c)->inner;
        const Ty* t = c && uint8_t(c->kind) >= uint8_t(NodeKind::NameExpr) ? static_cast<Expr*>(c)->ty : nullptr;
        t = t && t->isReference() ? t->inner : t;
        if (!t || t->kind != TyKind::Enum || t->decl != e)
          return;
      }
      // (an enumerator is named by a case of its value too, `First = Start` by `case Phase::Start:`)
      std::map<std::string, int64_t> values;
      std::set<int64_t> namedValues;
      std::vector<std::pair<const Decl*, std::optional<int64_t>>> all;
      std::optional<int64_t> next = 0;
      for (Decl* v : e->enumerators)
      {
        if (v->kind != NodeKind::EnumeratorDecl)
          return; // (what a macro writes among them)
        auto* enumerator = static_cast<EnumeratorDecl*>(v);
        if (enumerator->value)
          next = cIntegerConstant(enumerator->value, *e->file->tokens, e->file->text, values);
        all.push_back({v, next});
        if (!next)
          continue;
        values.emplace(std::string(symbols.name(enumerator->name)), *next);
        if (named.count(v))
          namedValues.insert(*next);
        ++*next;
      }
      if (std::all_of(all.begin(), all.end(), [&](const auto& v) { return named.count(v.first) || (v.second && namedValues.count(*v.second)); }))
        return;
      // On a line of its own, indented as the first label, where the closing brace begins its line.
      auto lineStart = [&](uint32_t at)
      {
        while (at > 0 && text[at - 1] != '\n')
          --at;
        return at;
      };
      uint32_t close = toks[b->endToken].offset, line = lineStart(close), label = toks[first->token].offset;
      std::string indent(text.substr(lineStart(label), label - lineStart(label)));
      if (text.substr(line, close - line).find_first_not_of(" \t") == std::string_view::npos && indent.find_first_not_of(" \t") == std::string::npos)
        insert(line, indent + "default:\n");
      else
        insert(close, "default: ");
      counts.add("empty default added to a switch that leaves enumerators out");
    }

    // Whether a macro used in a switch's block, outside of the switches in it, writes labels (`FOREACH_OP(CASE)`, `case
    // EXPRESSION_TOKENS:` whose text goes on with `: case Colon`), by its own text or by that of a macro it uses, or a file
    // included there does.
    bool macrosWriteLabels(const BlockStmt* b)
    {
      auto writes = [&](auto& self, const std::string& name, uint32_t offset, int depth) -> bool
      {
        const LocalMacro* m = localMacroAt(name, offset);
        const std::string* body = m ? &m->body : objectMacroUseAt(name, offset);
        if (!body && in.c && cWrittenOutMacros && cWrittenOutMacros->count("*")) // (C: the file's own, cOwnObjectAt)
          body = cOwnObjectAt(name, offset);
        for (size_t i = 0; body && i < body->size();)
        {
          if (!isIdentChar((*body)[i]))
          {
            ++i;
            continue;
          }
          size_t end = i;
          while (end < body->size() && isIdentChar((*body)[end]))
            ++end;
          std::string word = body->substr(i, end - i);
          if (word == "case" || word == "default" || (depth < 8 && word != name && self(self, word, offset, depth + 1)))
            return true;
          i = end;
        }
        return false;
      };
      std::vector<std::pair<uint32_t, uint32_t>> inner; // (the blocks of the switches in it)
      for (Stmt* s : b->stmts)
        forEachNode(s,
                    [&](Node* n)
                    {
                      if (n->kind != NodeKind::SwitchStmt)
                        return;
                      if (Stmt* body = static_cast<SwitchStmt*>(n)->body; body && body->kind == NodeKind::BlockStmt)
                        inner.push_back({body->token, static_cast<BlockStmt*>(body)->endToken});
                    });
      for (uint32_t k = b->token; k < b->endToken; ++k)
        if (toks[k].getKind() == TokenKind::Identifier && writes(writes, std::string(spelling(k)), toks[k].offset, 0) &&
            std::none_of(inner.begin(), inner.end(), [&](const auto& range) { return range.first <= k && k < range.second; }))
          return true;
      std::string_view between = text.substr(toks[b->token].offset, toks[b->endToken].offset - toks[b->token].offset);
      for (size_t at = between.find('#'); at != std::string_view::npos; at = between.find('#', at + 1))
        if (size_t word = between.find_first_not_of(" \t", at + 1); word != std::string_view::npos && between.substr(word, 7) == "include")
          return true;
      return false;
    }

    // Whether the statement runs nothing: an empty one, or one declaring only names (a using-declaration, `using enum`, a
    // using-directive, an alias, a class or an enumeration, a static_assert), not a variable.
    static bool runsNothing(const Stmt* s)
    {
      if (!s || s->kind == NodeKind::EmptyStmt)
        return true;
      if (s->kind != NodeKind::DeclStmt)
        return false;
      for (const Decl* d : static_cast<const DeclStmt*>(s)->decls)
        if (!d || !(d->kind == NodeKind::UsingNameDecl || d->kind == NodeKind::UsingDirectiveDecl || d->kind == NodeKind::UsingAliasDecl ||
                    d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::StaticAssertDecl ||
                    (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))))
          return false;
      return true;
    }

    // Whether the statement is a macro's use whose expansion starts with a label (`case`, `default`): a function-like
    // macro's, or an object-like one's that the parse reads as a label of its name (Blender's `IDP_ANY_STRUCT_TYPE_CASE:
    // {`, its text `case IDP_CURVE_MAPPING: case IDP_COLOR_BAND: case IDP_CURVE_PROFILE`, written out at the use).
    bool writesLabel(Stmt* s)
    {
      if (!s || s->token + 1 >= toks.size() || toks[s->token].getKind() != TokenKind::Identifier)
        return false;
      if (s->kind == NodeKind::LabelStmt)
      {
        std::string name(spelling(s->token));
        const std::string* body = objectMacroUseAt(name, toks[s->token].offset);
        if (!body && in.c && cWrittenOutMacros && cWrittenOutMacros->count("*")) // (C: the file's own, cOwnObjectAt)
          body = cOwnObjectAt(name, toks[s->token].offset);
        return body && startsWithLabel(*body);
      }
      if (!toks[s->token + 1].is(P::LParen))
        return false;
      const LocalMacro* m = localMacroAt(std::string(spelling(s->token)), toks[s->token].offset);
      return m && startsWithLabel(m->body);
    }
    static bool startsWithLabel(const std::string& body)
    {
      size_t start = body.find_first_not_of(" \t\r\n\\");
      size_t end = start;
      while (end != std::string::npos && end < body.size() && isIdentChar(body[end]))
        ++end;
      std::string first = start == std::string::npos ? std::string() : body.substr(start, end - start);
      return first == "case" || first == "default";
    }

    // Whether a macro's text at its use, whose first token is `first` and whose last is `last`, is labels that
    // joinedMacroLabels joins into one: the use is a label (`IDP_ANY_STRUCT_TYPE_CASE: {`), or the value of one, from which
    // the macro's text goes on (`case EXPRESSION_TOKENS:`, its text `Ampersand: case BitwiseNot: case Colon`).
    bool labelsWrittenBy(const std::string& body, size_t first, size_t last) const
    {
      if (last + 1 >= toks.size() || !toks[last + 1].is(P::Colon))
        return false;
      return startsWithLabel(body) || (first > 0 && toks[first - 1].is(Kw::case_) && continuesCaseLabel(body));
    }

    // An object-like macro's labels written out where it is used as a label (`IDP_ANY_STRUCT_TYPE_CASE: {`, its text
    // `case IDP_CURVE_MAPPING: case IDP_COLOR_BAND: case IDP_CURVE_PROFILE`), side by side, which in C++ share the
    // statements after the last: one label listing their values, `case IDP_CURVE_MAPPING, IDP_COLOR_BAND,
    // IDP_CURVE_PROFILE`, as walkSwitchBody joins a run of the file's own; beside a `default`, the label before it gets
    // `fallthrough;` (kpp's labels side by side share no statements, and a label kpp never jumps to would leave the values
    // to the switch's default). So is a macro's text that goes on from the `case` before its use (labelsWrittenBy).
    std::string joinedMacroLabels(const std::string& e) const
    {
      std::vector<TextToken> ts = textTokens(e);
      std::string out;
      uint32_t copied = 0;
      bool caseLabel = true; // the label whose `:` comes next (at first the one the use is the value of)
      for (size_t k = 0, depth = 0, questions = 0; k < ts.size(); ++k)
      {
        const TextToken& t = ts[k];
        if (t.punct == '(' || t.punct == '[' || t.punct == '{')
          ++depth;
        else if ((t.punct == ')' || t.punct == ']' || t.punct == '}') && depth > 0)
          --depth;
        else if (depth == 0 && t.punct == '?')
          ++questions;
        else if (depth == 0 && t.punct == 'w' && (t.word == "case" || t.word == "default"))
          caseLabel = t.word == "case";
        else if (depth == 0 && t.punct == ':' && questions > 0)
          --questions;
        else if (depth == 0 && t.punct == ':' && k + 1 < ts.size() && ts[k + 1].punct == 'w' &&
                 (ts[k + 1].word == "case" || ts[k + 1].word == "default"))
        {
          out += e.substr(copied, t.begin - copied);
          if (caseLabel && ts[k + 1].word == "case")
          {
            out += ", ";
            copied = ts[k + 1].end;
            while (copied < e.size() && (e[copied] == ' ' || e[copied] == '\t'))
              ++copied;
          }
          else
          {
            out += ": fallthrough; ";
            copied = ts[k + 1].begin;
          }
        }
      }
      return out + e.substr(copied);
    }

    // No implicit fallthrough (design.md): every group of statements after a label ends with a break, so the
    // `break;` C++ ends one with goes, also as the last statement of a block that ends it, and also when it is the
    // group's only statement: `case A: break;` becomes `case A:`, which runs nothing (labels side by side share no
    // statements, kovarex 2026-11-08). A `break;` right before it, which C++ never reaches (Blender's
    // draw_cache_extract_mesh.cc: `created_vbos[i] = extract_edge_factor(mr); break; break;`), ends the case as well and
    // goes with it; `beforeLast` is the statement before `last` in its group (empty statements aside).
    void removeTrailingBreak(Stmt* last, Stmt* beforeLast = nullptr)
    {
      Stmt* end = last;
      Stmt* before = beforeLast;
      while (end && end->kind == NodeKind::BlockStmt && !static_cast<BlockStmt*>(end)->stmts.empty())
      {
        Span<Stmt*> stmts = static_cast<BlockStmt*>(end)->stmts;
        end = stmts[stmts.size() - 1];
        before = nullptr;
        for (size_t i = stmts.size() - 1; i-- > 0;)
          if (stmts[i] && stmts[i]->kind != NodeKind::EmptyStmt)
          {
            before = stmts[i];
            break;
          }
      }
      if (!removeBreakStatement(end))
        return;
      counts.add("trailing break removed");
      if (removeBreakStatement(before))
        counts.add("unreachable break before a case's trailing break removed");
    }

    // Removes the statement when it is a `break;` written so in this file, and says whether it did.
    bool removeBreakStatement(Stmt* s)
    {
      if (!s || s->kind != NodeKind::BreakStmt)
        return false;
      uint32_t t = s->token;
      if (t + 1 >= toks.size() || !toks[t + 1].is(P::Semi) || text.substr(toks[t].offset, toks[t].length) != "break")
        return false; // (not written as `break;` in this file)
      removeStatementText(toks[t].offset, endOffset(t + 1));
      return true;
    }

    // A label directly followed by another (C++'s `case A: case B: build();`, comments between too) shares that
    // label's statements in C++; in kpp a label runs only what follows it (kovarex 2026-11-08), so a run of such
    // `case` labels becomes one label listing their values, `case A, B: build();` (kovarex 2026-11-08, 21:15): the
    // text from a label's `:` to the next one's value is `, `, and the comments in it go on lines of their own above
    // the run's first label, in their order. Where the two cannot be one label, the first gets `fallthrough;` (after
    // its `:` when the next label is on its line, else on a line of its own after the label's, indented as the
    // statements they share, `statement`, the first, if it starts its line, else as the label and two spaces): a
    // `default` on either side (`case A: fallthrough; default:`), a macro's use writing the next label, a range
    // (`case 1 ... 5:`), a preprocessor line between them (an `#if` the conversion may drop with what follows).
    // A label whose only statement is C++'s `[[fallthrough]];` is one of them too: joined, the statement goes with
    // the text between; not joined, it is kpp's `fallthrough;` already.
    struct SharedLabel { Stmt* label; Stmt* next; bool writtenFallthrough; };
    void shareLabels(std::vector<SharedLabel>& labels, Stmt* statement)
    {
      auto lineStartOf = [&](uint32_t at)
      {
        while (at > 0 && text[at - 1] != '\n')
          --at;
        return at;
      };
      auto blank = [&](uint32_t from, uint32_t to) { return text.substr(from, to - from).find_first_not_of(" \t") == std::string_view::npos; };
      auto leadingSpace = [&](uint32_t lineStart)
      {
        uint32_t k = lineStart;
        while (k < text.size() && (text[k] == ' ' || text[k] == '\t'))
          ++k;
        return std::string(text.substr(lineStart, k - lineStart));
      };
      std::string statementIndent;
      if (statement)
      {
        uint32_t at = toks[statement->token].offset, lineStart = lineStartOf(at);
        if (blank(lineStart, at))
          statementIndent = text.substr(lineStart, at - lineStart);
      }
      Stmt* runStart = nullptr; // the first label of the run being joined, and the comments moved above it
      std::vector<std::string> comments;
      auto endRun = [&]()
      {
        if (runStart && !comments.empty())
        {
          uint32_t at = toks[runStart->token].offset, lineStart = lineStartOf(at);
          std::string moved;
          if (blank(lineStart, at))
          {
            // (at the label, after a `fallthrough;` the case before it gets there)
            for (const std::string& c : comments)
              moved += c + "\n" + std::string(text.substr(lineStart, at - lineStart));
            insert(at, moved);
          }
          else
          {
            // (after other text on its line, `{ case A: // x`: as block comments before the label)
            for (const std::string& c : comments)
              moved += (c.compare(0, 2, "//") == 0 && c.find("*/") == std::string::npos ? "/*" + c.substr(2) + " */" : c) + " ";
            insert(at, moved);
          }
          counts.add("comment between labels joined into one moved above the label", int(comments.size()));
        }
        runStart = nullptr;
        comments.clear();
      };
      Stmt* previousNext = nullptr;
      for (auto [label, next, written] : labels)
      {
        if (label != previousNext)
          endRun();
        previousNext = next;
        uint32_t t = label->token + 1;
        for (int depth = 0, questions = 0; t < toks.size(); ++t)
          if (toks[t].is(P::LParen) || toks[t].is(P::LBracket) || toks[t].is(P::LBrace))
            ++depth;
          else if (toks[t].is(P::RParen) || toks[t].is(P::RBracket) || toks[t].is(P::RBrace))
            --depth;
          else if (depth == 0 && toks[t].is(P::Question))
            ++questions;
          else if (depth == 0 && toks[t].is(P::Colon) && questions-- == 0)
            break;
        if (t >= toks.size())
        {
          endRun();
          continue;
        }
        uint32_t colonEnd = endOffset(t), nextAt = toks[next->token].offset;
        bool preprocessorLine = false;
        for (size_t line = text.find('\n', colonEnd); line != std::string_view::npos && line < nextAt; line = text.find('\n', line + 1))
        {
          size_t first = text.find_first_not_of(" \t", line + 1);
          preprocessorLine = preprocessorLine || (first != std::string_view::npos && first < nextAt && text[first] == '#');
        }
        bool join = label->kind == NodeKind::CaseStmt && next->kind == NodeKind::CaseStmt && !static_cast<CaseStmt*>(label)->rangeEnd &&
                    !static_cast<CaseStmt*>(next)->rangeEnd && !preprocessorLine && next->token + 1 < toks.size();
        if (join)
        {
          // (only blanks and comments between the `:` and the next `case`, and a `[[fallthrough]];` that goes)
          for (uint32_t k = colonEnd; k < nextAt;)
            if (text.compare(k, 2, "//") == 0)
            {
              size_t end = std::min<size_t>(text.find('\n', k), nextAt);
              while (end > k && (text[end - 1] == '\r' || text[end - 1] == ' ' || text[end - 1] == '\t'))
                --end;
              comments.push_back(std::string(text.substr(k, end - k)));
              k = uint32_t(end);
            }
            else if (text.compare(k, 2, "/*") == 0)
            {
              size_t close = text.find("*/", k + 2);
              size_t end = close == std::string_view::npos ? nextAt : std::min<size_t>(close + 2, nextAt);
              comments.push_back(std::string(text.substr(k, end - k)));
              k = uint32_t(end);
            }
            else
              ++k;
          if (!runStart)
            runStart = label;
          replace(toks[t].offset, toks[next->token + 1].offset - toks[t].offset, ", ");
          counts.add(written ? "labels joined into one label listing their values, C++'s [[fallthrough]] between them gone"
                             : "labels joined into one label listing their values");
          continue;
        }
        endRun();
        counts.add(next->kind == NodeKind::DefaultStmt || label->kind == NodeKind::DefaultStmt ? "labels not joined: a default"
                   : next->kind != NodeKind::CaseStmt                                        ? "labels not joined: a macro writes the next"
                   : preprocessorLine                                                         ? "labels not joined: a preprocessor line between"
                                                                                              : "labels not joined: a range");
        if (written)
          continue; // (C++'s `[[fallthrough]];` says it: rewritten as `fallthrough;`)
        size_t lineEnd = text.find('\n', colonEnd);
        // (on the label's line also before a preprocessor line, `#if`/`#endif` around the next label, which the
        // conversion may drop with what is inserted at its start: trio's `case QUALIFIER_SIZE_T_UPPER:`)
        size_t nextLine = lineEnd == std::string_view::npos ? lineEnd : text.find_first_not_of(" \t", lineEnd + 1);
        if (lineEnd == std::string_view::npos || lineEnd >= nextAt || (nextLine != std::string_view::npos && text[nextLine] == '#'))
          insert(colonEnd, " fallthrough;");
        else
          insert(uint32_t(lineEnd + 1), (statementIndent.empty() ? leadingSpace(lineStartOf(toks[label->token].offset)) + "  " : statementIndent) +
                                            "fallthrough;\n");
        counts.add("fallthrough added after a label sharing the next one's statements");
      }
      endRun();
      labels.clear();
    }

    // A case's `[[fallthrough]];` as the last statement of the block that ends the case (RepathData's `case
    // State::StopRenamed: { ...; [[fallthrough]]; }`): kpp's `fallthrough;` is the case's own last statement, so
    // it goes after the block's closing brace, on a line of its own indented as the brace.
    void moveFallthroughOutOfBlock(Stmt* last)
    {
      if (!last || last->kind != NodeKind::BlockStmt || !static_cast<BlockStmt*>(last)->endToken)
        return;
      uint32_t close = static_cast<BlockStmt*>(last)->endToken;
      Stmt* end = last;
      while (end && end->kind == NodeKind::BlockStmt && !static_cast<BlockStmt*>(end)->stmts.empty())
        end = static_cast<BlockStmt*>(end)->stmts[static_cast<BlockStmt*>(end)->stmts.size() - 1];
      if (!end || (end->kind != NodeKind::FallthroughStmt && !isFallthroughMacroUse(end)) || close >= toks.size() || !toks[close].is(P::RBrace))
        return;
      uint32_t t = end->token;
      uint32_t endToken = toks[t].is(P::LBracket) ? t + 5 : t + 1; // `[[fallthrough]];`, or `fallthrough;` or a macro's `NAME;`
      if (endToken >= toks.size() || !toks[endToken].is(P::Semi))
        return;
      removeStatementText(toks[t].offset, endOffset(endToken)); // (cancels walkStmt's rewrite of it, inside)
      uint32_t lineStart = toks[close].offset;
      while (lineStart > 0 && (text[lineStart - 1] == ' ' || text[lineStart - 1] == '\t'))
        --lineStart;
      insert(endOffset(close), "\n" + std::string(text.substr(lineStart, toks[close].offset - lineStart)) + "fallthrough;");
      counts.add("fallthrough moved out of the block ending its case");
    }

    // A macro's expansion (or other converted text) as tokens, for the passes that read its statements: words
    // (`w`, numbers too), string and character literals (`L`), `::` (`q`) and single punctuators; comments and
    // line continuations are skipped.
    struct TextToken { uint32_t begin, end; char punct; std::string_view word; };
    std::vector<TextToken> textTokens(const std::string& e) const
    {
      std::vector<TextToken> ts;
      for (uint32_t i = 0; i < e.size();)
      {
        char c = e[i];
        if (isspace((unsigned char)c) || c == '\\')
          ++i;
        else if (c == '/' && i + 1 < e.size() && e[i + 1] == '/')
          while (i < e.size() && e[i] != '\n')
            ++i;
        else if (c == '/' && i + 1 < e.size() && e[i + 1] == '*')
        {
          size_t close = e.find("*/", i + 2);
          i = close == std::string::npos ? uint32_t(e.size()) : uint32_t(close + 2);
        }
        else if (size_t literal = quotedEnd(e, i); literal != std::string::npos)
        {
          ts.push_back({i, uint32_t(literal), 'L', {}});
          i = uint32_t(literal);
        }
        else if (isIdentChar(c))
        {
          uint32_t b = i;
          while (i < e.size() && (isIdentChar(e[i]) || (isdigit((unsigned char)e[b]) && (e[i] == '.' || (e[i] == '\'' && isDigitSeparator(e, i))))))
            ++i;
          ts.push_back({b, i, 'w', std::string_view(e).substr(b, i - b)});
        }
        else if (c == ':' && i + 1 < e.size() && e[i + 1] == ':')
        {
          ts.push_back({i, i + 2, 'q', {}});
          i += 2;
        }
        else
        {
          ts.push_back({i, i + 1, c, {}});
          ++i;
        }
      }
      return ts;
    }

    // A macro's expression wrapped in `switch (0) case 0: default:` (abseil's LOG and CHECK, conditions.h), which runs it
    // once and is there so that the macro's use is one statement that takes no `else` after it: the expression alone,
    // which is one too. Only before text that can be nothing but an expression, one starting with `!` or `(`: an `if`
    // after the wrapper (googletest's GTEST_AMBIGUOUS_ELSE_BLOCKER_) would take the `else` of the `if` around the use, and
    // a declaration would be in scope after it. Not with a `break` in it, which may be the switch's. Where the wrapper
    // declares a variable (abseil's VLOG, `switch (const int level = (3)) case 0: default:`), it goes when its value is an
    // integer literal, which takes the variable's place. Any other wrapper stays, and kpp refuses its labels.
    std::string unwrapSwitchOfEveryValue(std::string e)
    {
      for (bool again = true; again;)
      {
        again = false;
        std::vector<TextToken> ts = textTokens(e);
        auto word = [&](size_t k, std::string_view w) { return k < ts.size() && ts[k].punct == 'w' && ts[k].word == w; };
        auto punct = [&](size_t k, char c) { return k < ts.size() && ts[k].punct == c; };
        for (size_t k = ts.size(); k-- > 0 && !again;)
        {
          if (!word(k, "switch") || !punct(k + 1, '('))
            continue;
          size_t close = k + 2;
          for (int depth = 1; close < ts.size(); ++close)
            if (punct(close, '('))
              ++depth;
            else if (punct(close, ')') && --depth == 0)
              break;
          if (!word(close + 1, "case") || !word(close + 2, "0") || !punct(close + 3, ':') || !word(close + 4, "default") ||
              !punct(close + 5, ':') || !(punct(close + 6, '!') || punct(close + 6, '(')))
            continue;
          size_t rest = close + 6;
          bool breaks = false;
          for (size_t r = rest; r < ts.size(); ++r)
            breaks = breaks || word(r, "break");
          if (breaks)
            continue;
          std::string_view name, value;
          if (!(close == k + 3 && word(k + 2, "0")))
          {
            size_t first = k + 2, last = close;
            if (!word(first, "const") || !(word(first + 1, "int") || word(first + 1, "i32")) || first + 3 >= last || ts[first + 2].punct != 'w' ||
                !punct(first + 3, '='))
              continue;
            name = ts[first + 2].word;
            first += 4;
            while (first + 2 < last && punct(first, '(') && punct(last - 1, ')'))
              ++first, --last;
            if (first + 1 != last || ts[first].punct != 'w' || ts[first].word.size() > 9 ||
                ts[first].word.find_first_not_of("0123456789") != std::string_view::npos)
              continue;
            value = ts[first].word;
          }
          std::string written = e.substr(0, ts[k].begin);
          uint32_t copied = ts[rest].begin;
          if (!name.empty())
            for (size_t r = rest; r < ts.size(); ++r)
              if (ts[r].punct == 'w' && ts[r].word == name)
              {
                written += e.substr(copied, ts[r].begin - copied);
                written += value;
                copied = ts[r].end;
              }
          e = written + e.substr(copied);
          counts.add("macros' expressions written without the switch (0) case 0: default: around them");
          again = true;
        }
      }
      return e;
    }

    // No implicit fallthrough in a macro's expansion (the parse sees the use, not the cases it writes: Lua's
    // `vmcase(l, b) case l: {b} break;`, an X-macro's `case Type::X: ...; break;`, DrawQueue's switch inside a
    // do/while): a `break;` goes when the text proves it ends a case: a label before it at its brace level with
    // only statements between (it follows a `;`, a `}`, the label's `:` or the `{` of a block right after it,
    // never `)`, `else` or `do`, whose statement it would be), and after it at that level a label, the closing
    // brace of a switch's body, or the end of the expansion where the use is followed by a label or its switch's
    // closing brace (`labelAfterUse`). Anything else keeps it: an error under the flag, never a break dropped from
    // a loop. A `case` label right after another is one label with it, `case A: case B:` `case A, B:`, the text
    // from the first's `:` to the second's `case` (comments too) a `,`; beside a `default`, the first gets
    // `fallthrough;` (as walkSwitchBody's shareLabels). And a group of statements that runs on into the label after it,
    // as C's and C++'s cases do, its last statement no jump, no break that ends it and no `fallthrough;` (C++'s
    // `[[fallthrough]];`, which kpp reads as one; GCC's `__attribute__((fallthrough));` is an empty statement), gets
    // `fallthrough;` before the label: OpenSSL's bf_local.h writes `n2ln(c,l1,l2,n)` as `switch (n) { case 8: l2 =
    // ...; case 7: l2 |= ...; ... }`, whose cases kpp's switch ran one each. Not into the jumps rewriteNestedCaseLabels
    // wrote after a switch's last group (`jumpsAt`, where each switch's begin): C's last group ran on into the end of the
    // switch's body.
    // A case's block right after its label ends with the case's break too (InputAction's `case X: { ...; break; }`),
    // and the expansion's last `break` may take its `;` from the use (Agui's `HANDLE_CASE(...);`, whose body ends
    // `break`): `semicolonAfterUse` says the use is followed by one, `takesSemicolon` that the use's `;` goes too.
    // `endsCase`: set when the expansion's last statement was such a break, or is a jump (return, throw, continue,
    // goto, a break kept): the use ends its case, and no `fallthrough;` follows it.
    // `useEndsCase`: the use is the last statement of a group of its switch's body (caseEndingStatements), so the
    // expansion's own statements are the case's, as after a label: a `break;` ending them ends the case (Blender's
    // node_shader_vector_transform.cc: `case WORLD: SWITCH_SPACE_TYPE("world");`, whose expansion is `switch (to) {
    // ... } break;`). Empty statements after a break are its own (`} break;;`, an inner use's `;` after its expansion's
    // `break;`): they go with it, and the group still ends with the break, so no `fallthrough;` follows.
    std::string dropTrailingBreaksInExpansion(const std::string& e, bool labelAfterUse, bool semicolonAfterUse = false, bool* endsCase = nullptr,
                                              bool* takesSemicolon = nullptr, const std::vector<uint32_t>* jumpsAt = nullptr,
                                              bool useEndsCase = false)
    {
      std::vector<TextToken> ts = textTokens(e);
      struct Frame
      {
        bool switchBody = false, caseBlock = false, label = false;
        char prev = 0; // the last token's kind at this level: a punctuator, 'w' a word, ':' a label's end
        // a `break` that ends its case if a label or the switch's end follows: its text [begin, end), and whether it
        // is the expansion's last token without its `;`
        uint32_t candidateBegin = UINT32_MAX, candidateEnd = 0;
        bool bare = false;
        // the last statement at this level is a return, throw, continue, goto or break (or a block standing as a
        // statement whose last one is: `case X: { ...; return nullptr; }`), and whether this level is such a block
        bool jumps = false, statementBlock = false;
        bool saysRunsOn = false; // the last statement at this level is `fallthrough;` or `[[fallthrough]];`
        uint32_t labelEnd = UINT32_MAX, labelColon = 0; // the last label's `:` at this level, its end and its start
        bool labelIsCase = false; // and whether the label is a `case`'s
      };
      std::vector<Frame> frames(1);
      frames[0].label = useEndsCase;
      std::vector<std::pair<uint32_t, uint32_t>> drop;
      // a label's `:` and the next label's `case` it is joined to ([from, to) is `,`), or after a `:` that a `default`
      // follows or that follows a `default` (`fallthrough;` at from, to UINT32_MAX)
      std::vector<std::pair<uint32_t, uint32_t>> joins;
      std::vector<uint32_t> runsOn; // the ends of the groups that run on into the label after them (`fallthrough;` there)
      int parens = 0;
      bool switchHead = false;
      bool droppedBare = false;
      auto statementStart = [](char prev) { return prev == 0 || prev == ';' || prev == '}' || prev == ':' || prev == '{'; };
      auto decide = [&](Frame& f, bool ends)
      {
        if (f.candidateBegin != UINT32_MAX && ends)
        {
          drop.push_back({f.candidateBegin, f.candidateEnd});
          droppedBare = droppedBare || f.bare;
        }
        f.candidateBegin = UINT32_MAX;
        f.bare = false;
      };
      for (size_t k = 0; k < ts.size(); ++k)
      {
        const TextToken& t = ts[k];
        Frame& f = frames.back();
        // (a statement's first token; a label's is none: the group before it ends with the statement before it)
        if (parens == 0 && statementStart(f.prev) && t.punct != '{' && t.punct != '}' && t.word != "case" && t.word != "default")
        {
          f.jumps = t.word == "return" || t.word == "throw" || t.word == "continue" || t.word == "goto" || t.word == "break";
          f.saysRunsOn = t.word == "fallthrough" ||
                         (t.punct == '[' && k + 2 < ts.size() && ts[k + 1].punct == '[' && ts[k + 2].word == "fallthrough");
        }
        if (t.punct == '(' || t.punct == '[')
          ++parens;
        else if (t.punct == ')' || t.punct == ']')
          --parens;
        else if (t.punct == '{')
        {
          decide(f, false);
          bool afterLabel = f.prev == ':' && parens == 0;
          bool standsAlone = statementStart(f.prev) && parens == 0;
          f.jumps = false;
          f.saysRunsOn = false;
          f.prev = '{';
          frames.push_back({});
          frames.back().switchBody = switchHead && parens == 0;
          frames.back().caseBlock = frames.back().label = afterLabel && !frames.back().switchBody;
          frames.back().statementBlock = standsAlone && !frames.back().switchBody;
          switchHead = false;
          continue;
        }
        else if (t.punct == '}')
        {
          Frame closed = f;
          if (closed.caseBlock && frames.size() > 1)
          {
            // (the block's break ends the case when what follows the block does)
            frames.pop_back();
            frames.back().candidateBegin = closed.candidateBegin;
            frames.back().candidateEnd = closed.candidateEnd;
            frames.back().prev = '}';
            frames.back().jumps = closed.jumps;
            continue;
          }
          decide(f, f.switchBody);
          if (frames.size() > 1)
            frames.pop_back();
          frames.back().prev = '}';
          frames.back().jumps = closed.statementBlock && closed.jumps;
          continue;
        }
        if (parens > 0 || (parens == 0 && (t.punct == ')' || t.punct == ']')))
        {
          if (t.punct == ')' || t.punct == ']')
            f.prev = ')';
          continue;
        }
        if (t.word == "switch")
          switchHead = true;
        if (t.word == "case" || (t.word == "default" && k + 1 < ts.size() && ts[k + 1].punct == ':')) // (not `= default;`)
        {
          // the label: up to its `:` (a `?`'s `:` is the conditional's)
          size_t j = k + 1;
          for (int questions = 0, depth = 0; j < ts.size(); ++j)
            if (ts[j].punct == '(' || ts[j].punct == '[')
              ++depth;
            else if (ts[j].punct == ')' || ts[j].punct == ']')
              --depth;
            else if (depth == 0 && ts[j].punct == '?')
              ++questions;
            else if (depth == 0 && ts[j].punct == ':' && questions-- == 0)
              break;
          if (j >= ts.size())
            return e; // (not a label this reads: the expansion as it is)
          if (f.prev == ':' && k > 0 && ts[k - 1].end == f.labelEnd)
            joins.push_back(f.labelIsCase && t.word == "case" ? std::pair<uint32_t, uint32_t>{f.labelColon, t.end}
                                                               : std::pair<uint32_t, uint32_t>{f.labelEnd, UINT32_MAX});
          else if (f.label && k > 0 && f.candidateBegin == UINT32_MAX && !f.jumps && !f.saysRunsOn && f.prev != ':' && f.prev != '{' &&
                   !(jumpsAt && std::any_of(jumpsAt->begin(), jumpsAt->end(),
                                            [&](uint32_t a) { return e.find_first_not_of(" \t\r\n", a) == t.begin; })))
            runsOn.push_back(ts[k - 1].end); // (the group before it runs on into it)
          decide(f, true);
          f.label = true;
          f.labelEnd = ts[j].end;
          f.labelColon = ts[j].begin;
          f.labelIsCase = t.word == "case";
          f.prev = ':';
          f.jumps = false;
          f.saysRunsOn = false;
          k = j;
          continue;
        }
        bool semicolon = k + 1 < ts.size() && ts[k + 1].punct == ';';
        bool bare = k + 1 == ts.size() && frames.size() == 1 && semicolonAfterUse;
        // (also a group's only statement, `case A: break;` and `case A: { break; }`: kpp's `case A:` runs nothing)
        bool afterLabel = (f.prev == ':' && k > 0 && ts[k - 1].end == f.labelEnd) || (f.prev == '{' && f.caseBlock);
        if (t.word == "break" && (semicolon || bare) && f.label && (f.prev == ';' || f.prev == '}' || afterLabel))
        {
          decide(f, false);
          f.candidateBegin = t.begin;
          f.candidateEnd = semicolon ? ts[k + 1].end : t.end;
          f.bare = bare;
          f.prev = ';';
          f.jumps = true;
          k += semicolon ? 1 : 0;
          for (; semicolon && k + 1 < ts.size() && ts[k + 1].punct == ';'; ++k)
            f.candidateEnd = ts[k + 1].end; // (`break;;`)
          continue;
        }
        decide(f, false);
        f.prev = t.punct ? t.punct : 'w';
      }
      size_t dropped = drop.size();
      decide(frames.back(), frames.size() == 1 && labelAfterUse);
      if (endsCase)
        *endsCase = drop.size() > dropped || (frames.size() == 1 && frames.back().jumps);
      if (takesSemicolon)
        *takesSemicolon = droppedBare;
      if (drop.empty() && joins.empty() && runsOn.empty())
        return e;
      // (all in the text's order: a break's removal [from, to), a join's `,` or a `fallthrough;`)
      struct Change { uint32_t from, to; int kind; }; // 0 a break removed, 1 labels joined, 2 a fallthrough, 3 one of a group that runs on
      std::vector<Change> changes;
      for (auto [from, to] : drop)
        changes.push_back({from, to, 0});
      for (auto [from, to] : joins)
        changes.push_back({from, to, to == UINT32_MAX ? 2 : 1});
      for (uint32_t end : runsOn)
        changes.push_back({end, UINT32_MAX, 3});
      std::sort(changes.begin(), changes.end(), [](const Change& a, const Change& b) { return a.from < b.from; });
      std::string out;
      uint32_t at = 0;
      for (auto [from, to, kind] : changes)
      {
        if (kind == 2 || kind == 3)
        {
          out.append(e, at, from - at);
          out += " fallthrough;";
          at = from;
          counts.add(kind == 2 ? "fallthrough added after a label sharing the next one's statements in a macro's expansion"
                               : "fallthrough added where a case of a macro's expansion runs on into the next");
          continue;
        }
        if (kind == 1)
        {
          out.append(e, at, from - at);
          out += ",";
          at = to;
          counts.add("labels joined into one label listing their values in a macro's expansion");
          continue;
        }
        while (from > at && (e[from - 1] == ' ' || e[from - 1] == '\t'))
          --from;
        out.append(e, at, from - at);
        at = to;
        counts.add("trailing break removed in a macro's expansion");
      }
      out.append(e, at, std::string::npos);
      return out;
    }

    // The case or default label that is the whole branch of an if (its else's where it has one) or the whole body of a
    // loop, through the ifs and loops that are such a branch themselves (`if (a) if (b) case X:`), or null.
    static Stmt* labelBranch(Stmt* s)
    {
      for (int depth = 0; s && depth < 64; ++depth)
      {
        if (s->kind == NodeKind::CaseStmt || s->kind == NodeKind::DefaultStmt)
          return depth ? s : nullptr;
        if (s->kind == NodeKind::IfStmt)
          s = static_cast<IfStmt*>(s)->else_ ? static_cast<IfStmt*>(s)->else_ : static_cast<IfStmt*>(s)->then;
        else if (s->kind == NodeKind::WhileStmt)
          s = static_cast<WhileStmt*>(s)->body;
        else if (s->kind == NodeKind::ForStmt)
          s = static_cast<ForStmt*>(s)->body;
        else
          return nullptr;
      }
      return nullptr;
    }

    // A label that is the whole branch of an if or the whole body of a loop in a switch's body (OpenSSL's evp_test.c:
    // `if ((process_mode_in_place = evp_test_process_mode(opt_arg())) == -1) case OPT_DATA_CHUNK: if
    // (!opt_int(opt_arg(), &data_chunk_size)) return 0;`, where an -in_place that names no mode is read as a chunk
    // size): the parser reads a label as a statement of its own, so the branch is the label alone and the statement C's
    // label labels is the block's next one. The braces C's branch has around both are written, `if (...) { case
    // OPT_DATA_CHUNK: if (...) return 0; }`, which makes it a label nested in a statement of its switch, which becomes
    // the function's (rewriteNestedCaseLabels). The closing brace goes on a line of its own, indented as the if or the
    // loop, where the labelled statement ends on another line than the label's (after a comment that ends the line),
    // else after the statement. A label with no statement after it in its block, one whose statement does not end
    // with a `;` or a `}` or is a break (which, its case's last, goes: walkSwitchBody), and labels side by side (`if
    // (c) case A: case B: x();`, the second of which the walk of the switch's body takes for one of its own) stay, an
    // error of kpp's.
    void braceLabelBranches(Stmt* s)
    {
      if (!s)
        return;
      switch (s->kind)
      {
        case NodeKind::BlockStmt:
        {
          auto* b = static_cast<BlockStmt*>(s);
          for (size_t i = 0; i < b->stmts.size(); ++i)
          {
            braceLabelBranches(b->stmts[i]);
            Stmt* label = labelBranch(b->stmts[i]);
            if (!label || label->token == 0 || i + 1 >= b->stmts.size())
              continue;
            Stmt* labelled = b->stmts[i + 1];
            if (labelled->kind == NodeKind::CaseStmt || labelled->kind == NodeKind::DefaultStmt ||
                labelled->kind == NodeKind::BreakStmt)
              continue;
            uint32_t next = i + 2 < b->stmts.size() ? b->stmts[i + 2]->token : b->endToken;
            if (next == 0 || next <= labelled->token || next > toks.size())
              continue;
            uint32_t last = next - 1;
            if (!toks[last].is(P::Semi) && !toks[last].is(P::RBrace))
              continue;
            uint32_t open = endOffset(label->token - 1), close = endOffset(last), labelAt = toks[label->token].offset;
            if (text.substr(labelAt, close - labelAt).find('\n') == std::string_view::npos)
              insertBefore(close, " }");
            else
            {
              // (after a comment that ends the statement's line)
              uint32_t at = close;
              while (at < text.size() && (text[at] == ' ' || text[at] == '\t'))
                ++at;
              if (text.compare(at, 2, "//") == 0)
                while (at < text.size() && text[at] != '\n' && text[at] != '\r')
                  ++at;
              else if (size_t end = text.compare(at, 2, "/*") == 0 ? text.find("*/", at + 2) : std::string_view::npos;
                       end != std::string_view::npos && text.substr(at, end - at).find('\n') == std::string_view::npos)
              {
                uint32_t after = uint32_t(end + 2), k = after;
                while (k < text.size() && (text[k] == ' ' || text[k] == '\t'))
                  ++k;
                at = k >= text.size() || text[k] == '\n' || text[k] == '\r' ? after : close;
              }
              else
                at = close;
              // (indented as the if's or the loop's line)
              uint32_t lineStart = toks[b->stmts[i]->token].offset;
              while (lineStart > 0 && text[lineStart - 1] != '\n')
                --lineStart;
              uint32_t indentEnd = lineStart;
              while (indentEnd < text.size() && (text[indentEnd] == ' ' || text[indentEnd] == '\t'))
                ++indentEnd;
              insertBefore(at, "\n" + std::string(text.substr(lineStart, indentEnd - lineStart)) + "}");
            }
            insertBefore(open, " {");
            counts.add("labels that are an if's branch or a loop's body braced with the statement they label");
          }
          break;
        }
        case NodeKind::IfStmt:
          braceLabelBranches(static_cast<IfStmt*>(s)->then);
          braceLabelBranches(static_cast<IfStmt*>(s)->else_);
          break;
        case NodeKind::WhileStmt: braceLabelBranches(static_cast<WhileStmt*>(s)->body); break;
        case NodeKind::ForStmt: braceLabelBranches(static_cast<ForStmt*>(s)->body); break;
        case NodeKind::DoStmt: braceLabelBranches(static_cast<DoStmt*>(s)->body); break;
        default: break; // (a switch's labels are its own: its walk braces them)
      }
    }

    // A switch whose body has a case or default label nested in another of its statements (SDL_memset4's Duff's device):
    // its text is rewritten once the edits inside it are known (rewriteNestedCaseLabels, in convert()'s last pass).
    void noteNestedCaseLabels(SwitchStmt* sw)
    {
      if (!sw->body || sw->body->kind != NodeKind::BlockStmt || !static_cast<BlockStmt*>(sw->body)->endToken)
        return;
      braceLabelBranches(sw->body);
      bool nested = false;
      for (Stmt* s : static_cast<BlockStmt*>(sw->body)->stmts)
        if (s->kind != NodeKind::CaseStmt && s->kind != NodeKind::DefaultStmt)
          forEachNodeExcept(
              s, [&](Node* n) { nested = nested || n->kind == NodeKind::CaseStmt || n->kind == NodeKind::DefaultStmt; },
              [](Node* n) { return n->kind == NodeKind::SwitchStmt; }); // (a switch's labels are its own)
      if (nested)
        nestedLabelSwitches.push_back({toks[sw->token].offset, endOffset(static_cast<BlockStmt*>(sw->body)->endToken)});
    }

    // A label nested in another statement of its switch's body (Duff's device, SDL's DUFFS_LOOP4: `switch (width & 3)
    // { case 0: do { op; case 3: op; case 2: op; case 1: op; } while (--n > 0); }`): a kpp case label is a statement of
    // its switch's body, which begins a group the next one ends (design.md "No implicit fallthrough" 3), so the label
    // becomes one of the function, `switch1Case3:`, and the switch gets a case that jumps to it after its last group,
    // `case 3: goto switch1Case3;`: C's jump from the switch's head into the loop, as a goto makes it. A switch's number
    // counts such switches of its function, whose labels these are; a label's name has its value's letters and digits
    // (`switch1Default` a default's). `e` is converted text, a macro's expansion or the text of a switch its parse
    // found such a label in (noteNestedCaseLabels), `at` its offset, for its function. A switch it cannot read whole
    // (no braces around a switch's body, a brace closing what the text did not open) stays as it is, an error of kpp's.
    // The jumps go on lines of their own, indented as the switch's labels, where its closing brace begins its line.
    // `jumpsAt` gets the offsets in the text returned where each switch's jumps begin.
    std::string rewriteNestedCaseLabels(const std::string& e, uint32_t at, std::vector<uint32_t>* jumpsAt = nullptr)
    {
      if (e.find("case") == std::string::npos && e.find("default") == std::string::npos)
        return e;
      std::vector<TextToken> ts = textTokens(e);
      struct Label { uint32_t begin, valueBegin, valueEnd, end; };
      struct Switch { uint32_t close = UINT32_MAX, firstLabel = UINT32_MAX; std::vector<Label> nested; };
      std::vector<Switch> switches;
      struct Frame { int switchIndex; int parens; };
      std::vector<Frame> frames; // per open brace: the switch whose body it is (-1: none), and the parentheses open outside
      int parens = 0;
      int headParens = -1; // after `switch`: the parentheses open outside its head, until its body's `{`
      bool bodyNext = false;
      for (size_t k = 0; k < ts.size(); ++k)
      {
        const TextToken& t = ts[k];
        if (bodyNext && t.punct != '{')
          return e; // (a switch whose body is no block: whose labels the braces do not tell)
        if (t.word == "switch")
        {
          if (k + 1 >= ts.size() || ts[k + 1].punct != '(')
            return e;
          headParens = parens;
          continue;
        }
        if (t.punct == '(' || t.punct == '[')
          ++parens;
        else if (t.punct == ')' || t.punct == ']')
        {
          --parens;
          if (headParens >= 0 && parens == headParens)
          {
            bodyNext = true;
            headParens = -1;
          }
        }
        else if (t.punct == '{')
        {
          frames.push_back({bodyNext ? int(switches.size()) : -1, parens});
          if (bodyNext)
            switches.push_back({});
          bodyNext = false;
          parens = 0;
        }
        else if (t.punct == '}')
        {
          if (frames.empty())
            return e;
          if (frames.back().switchIndex >= 0)
            switches[frames.back().switchIndex].close = t.begin;
          parens = frames.back().parens;
          frames.pop_back();
        }
        else if (parens == 0 && (t.word == "case" || (t.word == "default" && k + 1 < ts.size() && ts[k + 1].punct == ':')))
        {
          // the label: up to its `:` (a `?`'s `:` is the conditional's)
          size_t j = k + 1;
          for (int questions = 0, depth = 0; j < ts.size(); ++j)
            if (ts[j].punct == '(' || ts[j].punct == '[')
              ++depth;
            else if (ts[j].punct == ')' || ts[j].punct == ']')
              --depth;
            else if (depth == 0 && ts[j].punct == '?')
              ++questions;
            else if (depth == 0 && ts[j].punct == ':' && questions-- == 0)
              break;
          if (j >= ts.size())
            return e;
          size_t f = frames.size();
          while (f > 0 && frames[f - 1].switchIndex < 0)
            --f;
          if (f > 0)
          {
            Switch& sw = switches[frames[f - 1].switchIndex];
            if (f == frames.size())
              sw.firstLabel = std::min(sw.firstLabel, t.begin);
            else
              sw.nested.push_back({t.begin, t.word == "case" ? ts[k + 1].begin : t.end, ts[j].begin, ts[j].end});
          }
          k = j;
        }
      }
      struct Change { uint32_t from, to; std::string text; bool jumps = false; };
      std::vector<Change> changes;
      const FunctionRange* function = functionRangeAt(at);
      int& count = nestedLabelSwitchCount[function ? function->begin : UINT32_MAX];
      for (const Switch& sw : switches)
      {
        if (sw.nested.empty() || sw.close == UINT32_MAX)
          continue;
        std::string prefix = "switch" + std::to_string(++count);
        // the jumps' lines: as the switch's first label's and its statements', where the closing brace begins its line
        uint32_t closeLine = sw.close;
        while (closeLine > 0 && (e[closeLine - 1] == ' ' || e[closeLine - 1] == '\t'))
          --closeLine;
        bool lines = closeLine == 0 || e[closeLine - 1] == '\n';
        auto indentOf = [&](uint32_t lineStart)
        {
          uint32_t k = lineStart;
          while (k < e.size() && (e[k] == ' ' || e[k] == '\t'))
            ++k;
          return e.substr(lineStart, k - lineStart);
        };
        std::string labelIndent = indentOf(closeLine) + "  ", statementIndent;
        if (uint32_t first = sw.firstLabel; lines && first != UINT32_MAX)
        {
          uint32_t lineStart = first;
          while (lineStart > 0 && e[lineStart - 1] != '\n')
            --lineStart;
          if (e.find_first_not_of(" \t", lineStart) == first)
          {
            labelIndent = indentOf(lineStart);
            size_t next = e.find('\n', first);
            std::string deeper = next == std::string::npos ? std::string() : indentOf(uint32_t(next + 1));
            if (deeper.size() > labelIndent.size() && deeper.compare(0, labelIndent.size(), labelIndent) == 0)
              statementIndent = deeper;
          }
        }
        if (statementIndent.empty())
          statementIndent = labelIndent + "  ";
        std::string jumps;
        std::set<std::string> names;
        for (const Label& label : sw.nested)
        {
          std::string value = e.substr(label.valueBegin, label.valueEnd - label.valueBegin);
          while (!value.empty() && isspace((unsigned char)value.back()))
            value.pop_back();
          std::string name = prefix + (value.empty() ? "Default" : "Case");
          bool separate = false;
          for (char c : value)
            if (isIdentChar(c))
            {
              if (separate && !name.empty() && name.back() != '_')
                name += '_';
              name += c;
              separate = false;
            }
            else
              separate = true;
          std::string base = name;
          for (int n = 2; !names.insert(name).second; ++n) // (`case A+1` beside `case A-1`)
            name = base + "_" + std::to_string(n);
          changes.push_back({label.begin, label.end, name + ":"});
          std::string jumpLabel = value.empty() ? "default:" : "case " + value + ":";
          jumps += lines ? labelIndent + jumpLabel + "\n" + statementIndent + "goto " + name + ";\n"
                         : jumpLabel + " goto " + name + "; ";
          counts.add("labels nested in a statement of their switch made the function's, with a case jumping to each");
        }
        if (lines)
          changes.push_back({closeLine, closeLine, jumps, true});
        else
          changes.push_back({sw.close, sw.close, sw.close > 0 && e[sw.close - 1] != ' ' ? " " + jumps : jumps, true});
      }
      if (changes.empty())
        return e;
      std::stable_sort(changes.begin(), changes.end(), [](const Change& a, const Change& b) { return a.from < b.from; });
      std::string out;
      uint32_t pos = 0;
      for (const Change& c : changes)
      {
        out.append(e, pos, c.from - pos);
        if (c.jumps && jumpsAt)
          jumpsAt->push_back(uint32_t(out.size()));
        out += c.text;
        pos = c.to;
      }
      out.append(e, pos, std::string::npos);
      return out;
    }

    // A macro's use whose expansion ends its case: the `fallthrough;` walkSwitchBody inserted after it goes.
    void withdrawFallthrough(uint32_t useBegin)
    {
      auto inserted = fallthroughAfterUse.find(useBegin);
      if (inserted == fallthroughAfterUse.end())
        return;
      for (Edit& edit : edits)
        if (edit.offset == inserted->second && edit.length == 0 && edit.text.find("fallthrough;") != std::string::npos)
        {
          edit.text.clear();
          counts.add("fallthrough after a macro's use withdrawn: its expansion ends the case");
        }
    }

    // Whether a label or the closing brace of a switch's body follows the text at `at` (after a `;` and comments):
    // a macro use's next statement, for dropTrailingBreaksInExpansion.
    bool labelAfterUse(uint32_t at)
    {
      for (;;)
      {
        while (at < text.size() && (isspace((unsigned char)text[at]) || text[at] == ';' || text[at] == '\\'))
          ++at;
        if (at >= text.size())
          return false;
        if (text.compare(at, 2, "//") == 0 || (text[at] == '#' && (at == 0 || text.find_last_not_of(" \t", at - 1) == std::string::npos ||
                                                                   text[text.find_last_not_of(" \t", at - 1)] == '\n')))
          at = uint32_t(std::min(text.find('\n', at), text.size())); // (a comment, or a line `#undef CALL_DESTRUCTOR`)
        else if (text.compare(at, 2, "/*") == 0)
        {
          size_t close = text.find("*/", at + 2);
          at = close == std::string::npos ? uint32_t(text.size()) : uint32_t(close + 2);
        }
        else
          break;
      }
      uint32_t wordEnd = at;
      while (wordEnd < text.size() && isIdentChar(text[wordEnd]))
        ++wordEnd;
      std::string word(text.substr(at, wordEnd - at));
      if (word == "case" || word == "default")
        return true;
      if (!word.empty())
      {
        // the next use of a macro whose expansion starts with a label (lvm.c's vmcase after vmcase)
        const LocalMacro* next = localMacroAt(word, at);
        if (!next)
          return false;
        size_t start = next->body.find_first_not_of(" \t\r\n\\");
        size_t end = start;
        while (end != std::string::npos && end < next->body.size() && isIdentChar(next->body[end]))
          ++end;
        std::string first = start == std::string::npos ? std::string() : next->body.substr(start, end - start);
        return first == "case" || first == "default";
      }
      if (text[at] != '}')
        return false;
      // the switch's own closing brace: its `{` follows `switch (...)`
      auto close = std::lower_bound(toks.begin(), toks.end(), at, [](const Token& t, uint32_t o) { return t.offset < o; });
      if (close == toks.end() || close->offset != at || !close->is(P::RBrace))
        return false;
      int depth = 0;
      for (auto k = close; k != toks.begin();)
      {
        --k;
        if (k->is(P::RBrace))
          ++depth;
        else if (k->is(P::LBrace) && depth-- == 0)
        {
          if (k == toks.begin() || !(k - 1)->is(P::RParen))
            return false;
          int parens = 0;
          for (auto p = k - 1;; --p)
          {
            if (p->is(P::RParen))
              ++parens;
            else if (p->is(P::LParen) && --parens == 0)
            {
              if (p == toks.begin())
                return false;
              // `switch (...)`, or a macro's that writes it (lvm.c's `vmdispatch(o) switch(o)`)
              std::string head(spelling(uint32_t(p - 1 - toks.begin())));
              if (head == "switch")
                return true;
              const LocalMacro* m = localMacroAt(head, (p - 1)->offset);
              size_t start = m ? m->body.find_first_not_of(" \t\r\n\\") : std::string::npos;
              return start != std::string::npos && m->body.compare(start, 6, "switch") == 0 &&
                     (start + 6 == m->body.size() || !isIdentChar(m->body[start + 6]));
            }
            if (p == toks.begin())
              return false;
          }
        }
      }
      return false;
    }

    // Removes the statement text [from, to): with its line when it stands alone on it, before a comment keeping
    // the comment where the statement was, else with the space before it.
    void removeStatementText(uint32_t from, uint32_t to)
    {
      uint32_t lineStart = from;
      while (lineStart > 0 && (text[lineStart - 1] == ' ' || text[lineStart - 1] == '\t'))
        --lineStart;
      uint32_t lineEnd = to;
      while (lineEnd < text.size() && (text[lineEnd] == ' ' || text[lineEnd] == '\t' || text[lineEnd] == '\r'))
        ++lineEnd;
      bool aloneBefore = lineStart == 0 || text[lineStart - 1] == '\n';
      if (aloneBefore && (lineEnd == text.size() || text[lineEnd] == '\n'))
        remove(lineStart, lineEnd + (lineEnd < text.size() ? 1 : 0) - lineStart); // (the line it stands on alone)
      else if (aloneBefore)
        remove(from, lineEnd - from); // (`break; // why`: the comment stays, indented as the break was)
      else
        remove(lineStart, to - lineStart); // (`case A: x(); break;`, `{ x(); break; }`)
    }

    // Whether the program declares f, a function declared in a body at offset, at the scope of a namespace around the
    // body (of the enclosing function's qualified name, the global namespace last), in any file: namespaceFunctions.
    bool namespaceDeclaresAround(const FunctionDecl* f, uint32_t offset) const
    {
      if (!namespaceFunctions || f->name.parts.size() != 1 || f->name.last().symbol == UINT32_MAX || f->name.last().special != 0)
        return false;
      std::string name(symbols.name(f->name.last().symbol));
      std::string scope;
      if (const std::string* function = functionNameAt(offset))
        scope = *function;
      for (size_t end = scope.rfind("::"); end != std::string::npos && end > 0; end = scope.rfind("::", end - 1))
        if (namespaceFunctions->count(scope.substr(0, end + 2) + name))
          return true;
      return namespaceFunctions->count(name) != 0;
    }

    // A function declared in a body (`int32 UObjectTestOverload(const volatile UObject*);` and `int16
    // UObjectTestOverload(...);` in SharedPointer.h's TSharedFromThis(), for a sizeof's overload resolution): a body
    // declares no function in kpp (design.md 22), so the declaration goes before the outermost declaration around it
    // that is no namespace's or `extern "C"` block's, private in a source file's global scope. True when moved or removed.
    bool hoistLocalFunctionDeclarations(DeclStmt* s)
    {
      if (s->decls.empty())
        return false;
      for (Decl* d : s->decls)
        if (d->kind != NodeKind::FunctionDecl || static_cast<FunctionDecl*>(d)->body || !static_cast<FunctionDecl*>(d)->templateParams.empty())
          return false;
      uint32_t semi = s->token;
      for (int depth = 0; semi < toks.size(); ++semi)
        if (toks[semi].is(P::LParen) || toks[semi].is(P::LBracket) || toks[semi].is(P::LBrace))
          ++depth;
        else if (toks[semi].is(P::RParen) || toks[semi].is(P::RBracket) || toks[semi].is(P::RBrace))
          --depth;
        else if (depth == 0 && toks[semi].is(P::Semi))
          break;
      if (semi >= toks.size())
        return false;
      // An extern one in C++ names the function of that name the program defines (OpenTTD's strings.cpp declares
      // `extern void Win32SetCurrentLocaleName(std::string iso_code);` in a function, win32.cpp defines it), which kpp sees
      // from every body: the declaration goes. Moved, it was a source file's private function that nothing defines,
      // which the call named ("use of undefined value"). (A C file's keeps its move, where no declaration is private.)
      bool externs = !in.c;
      for (Decl* d : s->decls)
        externs = externs && (d->flags & DF_Extern);
      if (externs)
      {
        removeWholeLine(toks[s->token].offset, endOffset(semi));
        counts.add("functions declared extern in a body removed");
        return true;
      }
      // So does one without extern where the program declares the function at a namespace's scope around the body, a file
      // of the program or this one: C++'s declaration in a block names the namespace's function of that name, as an extern
      // one does (Unreal's UObjectArray.cpp declares `void OnDisregardForGCSetDisabled(int32 NumObjects);` in
      // CloseDisregardForGC, GarbageCollection.cpp defines it). Moved, it was a private function beside the global one
      // the program defines, "declared without private here and private there", or, the definition in another file, a
      // private function that nothing defines. Only one the program declares nowhere else moves (SharedPointer.h's
      // UObjectTestOverload, which a sizeof alone names).
      bool declaredAround = !in.c;
      for (Decl* d : s->decls)
        declaredAround = declaredAround && namespaceDeclaresAround(static_cast<FunctionDecl*>(d), toks[s->token].offset);
      if (declaredAround)
      {
        removeWholeLine(toks[s->token].offset, endOffset(semi));
        counts.add("functions declared in a body that a namespace around it declares removed");
        return true;
      }
      // (the braces open at the statement, the outermost that is no namespace's or extern "C" block's)
      std::vector<uint32_t> open;
      for (uint32_t k = 0; k < s->token; ++k)
        if (toks[k].is(P::LBrace))
          open.push_back(k);
        else if (toks[k].is(P::RBrace) && !open.empty())
          open.pop_back();
      size_t outer = 0;
      int namespaces = 0;
      while (outer < open.size())
      {
        uint32_t b = open[outer];
        bool externBlock = b >= 2 && toks[b - 1].getKind() == TokenKind::String && toks[b - 2].is(Kw::extern_);
        bool namespaceBlock = false;
        for (uint32_t k = b; k > 0 && !namespaceBlock;)
        {
          --k;
          if (toks[k].is(Kw::namespace_))
            namespaceBlock = true;
          else if (toks[k].getKind() != TokenKind::Identifier && !toks[k].is(P::ColonColon) && !toks[k].is(Kw::inline_))
            break;
        }
        if (!externBlock && !namespaceBlock)
          break;
        namespaces += namespaceBlock;
        ++outer;
      }
      if (outer >= open.size())
        return false;
      // (the outermost declaration's first token: after the `;`, `{` or `}` before it at its depth)
      uint32_t first = open[outer];
      for (int depth = 0; first > 0; --first)
      {
        const Token& t = toks[first - 1];
        if (depth == 0 && (t.is(P::Semi) || t.is(P::LBrace) || t.is(P::RBrace)))
          break;
        if (t.is(P::RBrace) || t.is(P::RParen) || t.is(P::RBracket))
          ++depth;
        else if (t.is(P::LBrace) || t.is(P::LParen) || t.is(P::LBracket))
          --depth;
      }
      size_t lineStart = text.rfind('\n', toks[first].offset);
      lineStart = lineStart == std::string_view::npos ? 0 : lineStart + 1;
      uint32_t from = toks[s->token].offset;
      std::string declaration(text.substr(from, endOffset(semi) - from));
      bool fileOwn = !in.c && !isHeader() && !includedElsewhere && namespaces == 0;
      insert(uint32_t(lineStart), (fileOwn ? "private " : "") + declaration + "\n");
      removeWholeLine(from, endOffset(semi));
      counts.add("functions declared in a body moved before the declaration around it");
      return true;
    }

    // C++'s expression statement that kpp's grammar reads as a declaration (design.md 22, "Parenthesised declarators"): a
    // call through a qualified or a template name whose argument is `*p` or `&p`, a parenthesised declarator to the
    // grammar, assigned to, subscripted or called, oneTBB's `task_accessor::isolation(*proxy) = ed.isolation;`. Where the
    // resolver of the C++ input found the declaration's type a function's name, C++ reads the call: it is written in
    // parentheses, `(task_accessor::isolation(*proxy)) = ed.isolation;`, which kpp reads as C++ does (kpp refuses the
    // declaration, "'isolation' is a function, not a type"; until 2026-12-08 it declared a local of no type that hid the
    // variable of its name in the rest of the block, silently). True when written so.
    bool parenthesizeCallReadAsDeclaration(DeclStmt* s)
    {
      if (in.c || s->decls.size() != 1 || !s->decls[0] || s->decls[0]->kind != NodeKind::VariableDecl)
        return false;
      Node* base = static_cast<VariableDecl*>(s->decls[0])->type;
      while (base && (base->kind == NodeKind::PointerType || base->kind == NodeKind::LRefType || base->kind == NodeKind::RRefType ||
                      base->kind == NodeKind::FunctionType || base->kind == NodeKind::ArrayType))
        base = base->kind == NodeKind::PointerType    ? static_cast<PointerType*>(base)->pointee
               : base->kind == NodeKind::LRefType     ? static_cast<LRefType*>(base)->referenced
               : base->kind == NodeKind::RRefType     ? static_cast<RRefType*>(base)->referenced
               : base->kind == NodeKind::FunctionType ? static_cast<FunctionType*>(base)->result
                                                      : static_cast<ArrayType*>(base)->element;
      Decl* named = base && base->kind == NodeKind::NamedType ? static_cast<NamedType*>(base)->resolved : nullptr;
      if (!named || named->kind != NodeKind::FunctionDecl || (named->flags & (DF_Constructor | DF_Destructor)))
        return false;
      // (the name's tokens, its template arguments, then the declarator's parentheses: the call's)
      uint32_t i = s->token;
      while (i < toks.size() && (toks[i].getKind() == TokenKind::Identifier || toks[i].is(P::ColonColon) || toks[i].is(Kw::template_)))
      {
        if (++i >= toks.size() || !toks[i].is(P::Less))
          continue;
        for (int depth = 0; i < toks.size(); ++i)
        {
          if (toks[i].is(P::Less) || toks[i].is(P::LParen))
            ++depth;
          else if (toks[i].is(P::Greater) || toks[i].is(P::RParen))
            --depth;
          else if (toks[i].is(P::Shr))
            depth -= 2;
          if (depth <= 0)
          {
            ++i;
            break;
          }
        }
      }
      if (i >= toks.size() || !toks[i].is(P::LParen))
        return false;
      uint32_t close = i;
      for (int depth = 0; close < toks.size(); ++close)
        if (toks[close].is(P::LParen))
          ++depth;
        else if (toks[close].is(P::RParen) && --depth == 0)
          break;
      if (close >= toks.size())
        return false;
      insertBefore(toks[s->token].offset, "(");
      insert(endOffset(close), ")");
      counts.add("calls through a qualified or a template name that kpp's grammar reads as a declaration written in parentheses");
      return true;
    }

    // `typename T::Type(x);` declares x in C++ ([stmt.ambig] 1); kpp reads an expression there, a temporary made from x, as
    // it does `T(x);` (design.md 22): the declared name without its parentheses, `typename T::Type x;`.
    void unwrapDeclaredName(DeclStmt* s)
    {
      auto* v = !in.c && !s->decls.empty() && s->decls[0] && s->decls[0]->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(s->decls[0]) : nullptr;
      if (!v || v->name.parts.size() != 1 || v->name.last().symbol == UINT32_MAX || s->token >= toks.size() || !toks[s->token].is(Kw::typename_))
        return;
      uint32_t i = s->token + 1;
      while (i < toks.size() && (toks[i].getKind() == TokenKind::Identifier || toks[i].is(P::ColonColon) || toks[i].is(P::Less) || toks[i].is(Kw::template_)))
        i = toks[i].is(P::Less) ? uint32_t(::closingAngle(toks, i)) + 1 : i + 1;
      if (i + 2 >= toks.size() || !toks[i].is(P::LParen) || toks[i + 1].getKind() != TokenKind::Identifier || !toks[i + 2].is(P::RParen) ||
          spelling(i + 1) != symbols.name(v->name.last().symbol))
        return;
      replace(toks[i].offset, toks[i].length, isIdentChar(text[toks[i].offset - 1]) || text[toks[i].offset - 1] == '>' ? " " : "");
      remove(toks[i + 2].offset, toks[i + 2].length);
      counts.add("declared names in parentheses unwrapped");
    }

    void walkStmt(Stmt* s, Decl* owner)
    {
      if (!s)
        return;
      switch (s->kind)
      {
        case NodeKind::BlockStmt:
          for (Stmt* inner : static_cast<BlockStmt*>(s)->stmts)
            walkStmt(inner, owner);
          break;
        case NodeKind::ExprStmt:
          declarationReadAsObject(static_cast<ExprStmt*>(s));
          walkExpr(static_cast<ExprStmt*>(s)->expr, owner);
          break;
        case NodeKind::DeclStmt:
          if (hoistLocalFunctionDeclarations(static_cast<DeclStmt*>(s)))
            break;
          if (parenthesizeCallReadAsDeclaration(static_cast<DeclStmt*>(s)))
          {
            walkExpr(static_cast<VariableDecl*>(static_cast<DeclStmt*>(s)->decls[0])->init, owner);
            break;
          }
          unwrapDeclaredName(static_cast<DeclStmt*>(s));
          for (Decl* d : static_cast<DeclStmt*>(s)->decls)
            if (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
              recordVariantDeclaration(d, false); // a block's `typedef std::variant<...> V;`
            else if (d->kind == NodeKind::VariableDecl)
            {
              functionReadAsObject(static_cast<VariableDecl*>(d));
              walkExpr(static_cast<VariableDecl*>(d)->init, owner);
              variantInitializer(static_cast<VariableDecl*>(d));
            }
            else if (d->kind == NodeKind::UsingAliasDecl)
              recordVariantDeclaration(d, false); // a block's `using V = std::variant<...>;`
            else if (d->kind == NodeKind::ClassDecl)
            {
              // A local class of C++ (MainLoop's `struct : ProgressObserver { ... }`, Unreal's FInitStorageVisitor in a
              // lambda): its members as convertDecls converts any class's, `override` added and their bodies walked
              // (a printf format written as pieces, a member used bare written `this->`). Only structAsClass ran here,
              // so MainLoop's Logging::log(LogLevel::Info, "Saving progress: %f%%", ...) printed its format's text.
              // (A C struct has no member functions: its conversion is as it was.)
              auto* c = static_cast<ClassDecl*>(d);
              structAsClass(c);
              packClass(c); // (FileHelper.cpp's BITMAPFILEHEADER, under #pragma pack(push, 1) in CreateBitmap)
              if (c->isDefinition && !in.c)
              {
                deleteMissingDefaultConstructor(c);
                classStack.push_back(c);
                convertDecls(c->members, false, nameText(c->name, symbols) + "::");
                classStack.pop_back();
              }
            }
          break;
        case NodeKind::IfStmt:
        {
          auto* i = static_cast<IfStmt*>(s);
          walkStmt(i->init, owner);
          walkNode(i->cond, owner);
          walkStmt(i->then, owner);
          walkStmt(i->else_, owner);
          // An `if` or an `else` whose statement is an empty one, which kpp takes for a slip (an error, `if (x);`):
          // `{}`, the same nothing, said. curl's http.c has `if(...) /* continue please */; else { ... }` and a chain of
          // `else if(...) ;` for the custom headers it leaves out.
          for (Stmt* branch : {i->then, i->else_})
            if (branch && branch->kind == NodeKind::EmptyStmt && branch->token < toks.size() && toks[branch->token].is(P::Semi))
            {
              replace(toks[branch->token].offset, toks[branch->token].length, "{}");
              counts.add("empty statements of an if or an else written {}");
            }
          break;
        }
        case NodeKind::AssertStmt: walkExpr(static_cast<AssertStmt*>(s)->cond, owner); break;
        case NodeKind::ForStmt:
        {
          auto* f = static_cast<ForStmt*>(s);
          walkStmt(f->init, owner);
          walkNode(f->cond, owner);
          walkExpr(f->step, owner);
          walkStmt(f->body, owner);
          break;
        }
        case NodeKind::RangeForStmt:
        {
          auto* f = static_cast<RangeForStmt*>(s);
          rangeForRanges[f->var] = f->range;
          walkExpr(f->range, owner);
          walkStmt(f->body, owner);
          break;
        }
        case NodeKind::WhileStmt:
          walkNode(static_cast<WhileStmt*>(s)->cond, owner);
          walkStmt(static_cast<WhileStmt*>(s)->body, owner);
          break;
        case NodeKind::DoStmt:
          walkStmt(static_cast<DoStmt*>(s)->body, owner);
          walkExpr(static_cast<DoStmt*>(s)->cond, owner);
          break;
        case NodeKind::SwitchStmt:
        {
          auto* sw = static_cast<SwitchStmt*>(s);
          switchOnStreamFlags(sw);
          walkStmt(sw->init, owner);
          walkNode(sw->cond, owner);
          walkSwitchBody(sw->body, owner);
          defaultForEnumeratorsLeftOut(sw);
          noteNestedCaseLabels(sw);
          break;
        }
        // C++'s `[[fallthrough]];`, the statement kpp writes `fallthrough;`
        case NodeKind::FallthroughStmt:
          if (s->token + 5 < toks.size() && toks[s->token].is(P::LBracket))
          {
            replace(toks[s->token].offset, endOffset(s->token + 5) - toks[s->token].offset, "fallthrough;");
            counts.add("[[fallthrough]] written as fallthrough");
          }
          break;
        case NodeKind::CaseStmt: walkExpr(static_cast<CaseStmt*>(s)->value, owner); break;
        case NodeKind::ReturnStmt: walkExpr(static_cast<ReturnStmt*>(s)->value, owner); break;
        case NodeKind::TryStmt:
        {
          auto* t = static_cast<TryStmt*>(s);
          walkStmt(t->body, owner);
          for (const TryStmt::Handler& h : t->handlers)
            walkStmt(h.body, owner);
          break;
        }
        default: break;
      }
    }

    void walkNode(Node* n, Decl* owner)
    {
      if (!n)
        return;
      if (n->kind == NodeKind::DeclStmt || n->kind == NodeKind::VariableDecl)
      {
        if (n->kind == NodeKind::VariableDecl)
          walkExpr(static_cast<VariableDecl*>(n)->init, owner);
        else
          walkStmt(static_cast<Stmt*>(n), owner);
        return;
      }
      walkExpr(static_cast<Expr*>(n), owner);
    }

    // The first token of an expression: a postfix node's own token is its operator (`.`, `(`, `[`).
    static uint32_t firstTokenOf(Expr* e)
    {
      for (;;)
      {
        if (e->kind == NodeKind::MemberExpr)
          e = static_cast<MemberExpr*>(e)->base;
        else if (e->kind == NodeKind::CallExpr)
          e = static_cast<CallExpr*>(e)->callee;
        else if (e->kind == NodeKind::IndexExpr)
          e = static_cast<IndexExpr*>(e)->base;
        else if (e->kind == NodeKind::UnaryExpr && static_cast<UnaryExpr*>(e)->postfix)
          e = static_cast<UnaryExpr*>(e)->operand;
        else
          return e->token;
      }
    }

    // The last token of a postfix node: a call's `)`, an index's `]`, a member's name, the `++` or `--`; UINT32_MAX for
    // a member whose name is no plain one (an operator's, a destructor's, a template's with its arguments, kpp's `.[m]`).
    uint32_t lastTokenOfPostfix(Expr* e) const
    {
      if (e->kind == NodeKind::UnaryExpr)
        return e->token;
      if (e->kind == NodeKind::CallExpr)
        return closingParenToken(e->token);
      if (e->kind == NodeKind::IndexExpr)
      {
        int depth = 0;
        for (uint32_t k = e->token; k < toks.size() && toks[k].getKind() != TokenKind::End; ++k)
          if (toks[k].is(P::LBracket))
            ++depth;
          else if (toks[k].is(P::RBracket) && --depth == 0)
            return k;
        return UINT32_MAX;
      }
      auto* m = static_cast<MemberExpr*>(e);
      if (m->dynamicMember || m->member.global || m->member.empty())
        return UINT32_MAX;
      uint32_t k = m->token + 1;
      for (size_t p = 0; p < m->member.parts.size(); ++p)
      {
        const NamePart& part = m->member.parts[p];
        if (part.special || part.hasTemplateArgs || part.symbol == UINT32_MAX)
          return UINT32_MAX;
        if (p > 0 && (k >= toks.size() || !toks[k++].is(P::ColonColon)))
          return UINT32_MAX;
        if (k >= toks.size() || toks[k].getKind() != TokenKind::Identifier)
          return UINT32_MAX;
        ++k;
      }
      return k - 1;
    }

    // The leftmost token of an expression: a binary one's left side's, a conditional's condition's, a postfix one's
    // operand's.
    static uint32_t leftmostTokenOf(Expr* e)
    {
      for (;;)
      {
        if (e->kind == NodeKind::BinaryExpr)
          e = static_cast<BinaryExpr*>(e)->lhs;
        else if (e->kind == NodeKind::ConditionalExpr)
          e = static_cast<ConditionalExpr*>(e)->cond;
        else if (e->kind == NodeKind::MemberExpr || e->kind == NodeKind::CallExpr || e->kind == NodeKind::IndexExpr ||
                 (e->kind == NodeKind::UnaryExpr && static_cast<UnaryExpr*>(e)->postfix))
          e = e->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(e)->base
            : e->kind == NodeKind::CallExpr   ? static_cast<CallExpr*>(e)->callee
            : e->kind == NodeKind::IndexExpr  ? static_cast<IndexExpr*>(e)->base
                                              : static_cast<UnaryExpr*>(e)->operand;
        else
          return e->token;
      }
    }

    // The leftmost token of a type as written: of a pointer, a reference, a const or volatile type or an array, the one
    // of the type it holds where that comes first (`Thing *`, `Thing &`, `Thing const`, `const Thing &`).
    static uint32_t leftmostTypeToken(const Type* t)
    {
      uint32_t first = t->token;
      while (t)
      {
        first = std::min(first, t->token);
        t = t->kind == NodeKind::PointerType ? static_cast<const PointerType*>(t)->pointee
          : t->kind == NodeKind::LRefType    ? static_cast<const LRefType*>(t)->referenced
          : t->kind == NodeKind::RRefType    ? static_cast<const RRefType*>(t)->referenced
          : t->kind == NodeKind::ConstType   ? static_cast<const ConstType*>(t)->inner
          : t->kind == NodeKind::ArrayType   ? static_cast<const ArrayType*>(t)->element
                                             : nullptr;
      }
      return first;
    }

    // A conditional whose condition is a `<` comparison and whose operands shift at its level (OpenTTD's landscape.cpp:
    // `return x + y < (int)TILE_SIZE ? (TILE_SIZE - x - y) >> 1 : (1 + x + y - TILE_SIZE) >> 1;`): kpp's parse, which
    // knows no template's name, reads `y<...` to the `>>` as a template-id's arguments, the conditional one of them, and
    // refuses the two readings ("`a < b >> c` reads two ways", design.md 22), a parse error. parenthesizeShiftsAfterLess
    // looks no further than the `?`, where the comparison's right side ends. C++ reads the comparison: it is written in
    // parentheses, which no template-id's argument list closes.
    void parenthesizeLessBeforeShiftingConditional(ConditionalExpr* c)
    {
      if (!c->then || !c->cond || c->cond->kind != NodeKind::BinaryExpr || P(static_cast<BinaryExpr*>(c->cond)->op) != P::Less)
        return;
      uint32_t question = c->token, first = leftmostTokenOf(c->cond);
      if (first == 0 || first >= question || question >= toks.size() || !toks[question].is(P::Question) ||
          toks[first].offset >= toks[question].offset)
        return;
      bool shift = false;
      for (uint32_t k = question + 1, depth = 0; k < toks.size() && !shift; ++k)
      {
        const Token& t = toks[k];
        if (t.getKind() == TokenKind::End || t.getKind() == TokenKind::Directive)
          break;
        if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::LBrace))
          ++depth;
        else if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::RBrace))
        {
          if (depth == 0)
            break;
          --depth;
        }
        else if (depth == 0 && (t.is(P::Semi) || t.is(P::Comma)))
          break;
        else if (depth == 0)
          shift = t.is(P::Shr) || (t.is(P::Greater) && k + 1 < toks.size() && toks[k + 1].is(P::Greater) && toks[k + 1].offset == t.offset + 1);
      }
      if (!shift)
        return;
      // (after the token before the condition, the space kept: no other edit starts there, as one may at its first token,
      // `this->`)
      uint32_t after = endOffset(first - 1);
      if (after < toks[first].offset && text[after] == ' ')
        replace(after, 1, " (");
      else
        insert(toks[first].offset, "(");
      insert(endOffset(question - 1), ")");
      counts.add("comparisons before a conditional that shifts written in parentheses");
    }

    // C++'s comparison of a comparison, `Key != nullptr != bExpected`, which kpp reads only with parentheses (design.md 22):
    // each left one is written in them, as C++ groups it, `(Key != nullptr) != bExpected`. The outermost of a chain
    // (`a == b == c == d`) takes the inner ones with it. Called before (written false) and after the walk of its operands,
    // whose own edits at a comparison's end stay inside.
    void parenthesizeComparedComparisons(BinaryExpr* b, bool written)
    {
      auto level = [](const BinaryExpr* x) // (1 a relational operator, 2 an equality operator)
      {
        const P op = P(x->op);
        return x->isKeyword ? 0 : op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq ? 1 : op == P::EqEq || op == P::NotEq ? 2 : 0;
      };
      if (!level(b) || (!written && comparisonsInChains.count(b)))
        return;
      std::vector<BinaryExpr*> chain{b}; // (each the left operand of the one before it)
      // (`1 + sizeOf<T> * n`: the parse, which knows no declarations, reads a variable template's value as `1 + sizeOf < T > *n`,
      // parenthesizeVariableTemplatesBeforeOperators')
      bool templateArguments = false;
      while (chain.back()->lhs && chain.back()->lhs->kind == NodeKind::BinaryExpr && level(static_cast<BinaryExpr*>(chain.back()->lhs)) == level(b))
      {
        auto* left = static_cast<BinaryExpr*>(chain.back()->lhs);
        templateArguments |= P(chain.back()->op) == P::Greater && P(left->op) == P::Less;
        chain.push_back(left);
      }
      if (chain.size() == 1)
        return;
      if (!written)
      {
        comparisonsInChains.insert(chain.begin() + 1, chain.end());
        return;
      }
      if (templateArguments || comparisonsInChains.count(b))
        return;
      const uint32_t first = leftmostTokenOf(b);
      for (BinaryExpr* x : chain)
        if (first == 0 || first >= x->token || x->token >= toks.size() || !toks[x->token].is(P(x->op)))
          return; // (a macro's text)
      const std::string open(chain.size() - 1, '(');
      // (as parenthesizeLessBeforeShiftingConditional: after the token before it, the space kept)
      const uint32_t after = endOffset(first - 1);
      if (after < toks[first].offset && text[after] == ' ')
        replace(after, 1, " " + open);
      else
        insertBefore(toks[first].offset, open);
      for (size_t i = 0; i + 1 < chain.size(); ++i)
        insert(endOffset(chain[i]->token - 1), ")");
      counts.add("comparisons compared with something written in parentheses");
    }

    // A named cast of an object-like macro whose text brings the parentheses that C++'s grammar asks for there, which the
    // parse reads as a name: Blender's bpy_app.cc `reinterpret_cast<void *> G_FLAG_INTERNET_OVERRIDE_PREF_ANY`, BKE_global.hh's
    // `#define G_FLAG_INTERNET_OVERRIDE_PREF_ANY (G_FLAG_INTERNET_OVERRIDE_PREF_ONLINE | G_FLAG_INTERNET_OVERRIDE_PREF_OFFLINE)`.
    // Where the text is one parenthesized group, which C++ casts whole, the name is written in parentheses; a text of more,
    // `(a)[0]`, whose first group alone C++ casts, is a TODO, written as it was (kpp refuses it).
    void parenthesizeMacroCastOperand(NamedCastExpr* c)
    {
      Expr* operand = c->operand;
      if (!operand || operand->kind != NodeKind::NameExpr || operand->token == 0 || operand->token >= toks.size() ||
          toks[operand->token - 1].is(P::LParen))
        return;
      std::string name(spelling(operand->token));
      uint32_t offset = toks[operand->token].offset;
      // (its text where the cast names it, as preExpandedSpelling finds it: the file's own, a header's it sees, a system
      // header's, a converted header's that the file's #include lines give it there)
      const std::string* body = cOwnObjectAt(name, offset);
      if (!body)
        body = objectMacroUseAt(name, offset);
      if (!body && !ownMacroRanges.count(name))
        if (auto macro = systemObjectMacros.find(name); macro != systemObjectMacros.end())
          body = &macro->second;
      std::optional<std::string> included;
      if (!body && includedObjectTextAt && includedObjectTextAt(in.parsed, name, offset, &included) && included)
        body = &*included;
      std::string value = body ? trimmed(collapsedSpaces(*body)) : std::string();
      size_t close = std::string::npos;
      for (size_t i = 0, depth = 0; i < value.size() && close == std::string::npos; ++i)
        if (value[i] == '(')
          ++depth;
        else if (value[i] == ')' && depth > 0 && --depth == 0)
          close = i;
      if (value.empty() || value[0] != '(' || close + 1 != value.size())
      {
        todo(offset, "a named cast of a macro whose text is not one parenthesized group (C++ casts its first group): written as it was");
        return;
      }
      // (the space after the `>` taken, as parenthesizeLessBeforeShiftingConditional takes one: an edit may start at the name)
      uint32_t after = endOffset(operand->token - 1);
      if (after < offset && text[after] == ' ')
        replace(after, 1, "(");
      else
        insert(offset, "(");
      insert(endOffset(operand->token), ")");
      counts.add("named casts of a macro whose text brings the parentheses written with them");
    }

    // Whether e is a name the front end found a type's declaration for. (C's own, `(size_t)(x).m`, the parse
    // reads as casts of the whole postfix expression, as C++ does.)
    static bool resolvesToType(Expr* e)
    {
      Decl* d = e && e->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(e)->resolved : nullptr;
      return d && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl ||
                   (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)) ||
                   (d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isType));
    }

    // The type's name a parenthesized callee is (`(T)` of `(T)(x)`; the walk of the front end may have made the name
    // itself the callee, the functional cast `T(x)`), or null.
    static Expr* parenthesizedTypeCallee(Expr* callee)
    {
      if (callee && callee->kind == NodeKind::ParenExpr)
        callee = static_cast<ParenExpr*>(callee)->inner;
      return callee && callee->kind == NodeKind::NameExpr && resolvesToType(callee) ? callee : nullptr;
    }

    // C's `(T)(x)` with T a type's name, as the parse has it: a call of the parenthesized name with one argument, the
    // argument no type's name. Or casts one after another, `(T)(U)(x)` (`(u64)(u32)(x)`): the parse has them as calls
    // of calls, `((T)(U))(x)`, which the walk of the front end may have made casts of casts, `(T)((U)(x))`, its calls at
    // the `(` of `(x)`. Either way the call's token is the `(` of `(x)`.
    bool isCastOfParenthesized(Expr* e) const
    {
      if (e->kind != NodeKind::CallExpr || static_cast<CallExpr*>(e)->args.size() != 1)
        return false;
      auto* call = static_cast<CallExpr*>(e);
      std::vector<Expr*> names; // (the types' names, in the text's order)
      Expr* callee = call->callee;
      for (; callee && callee->kind == NodeKind::CallExpr; callee = static_cast<CallExpr*>(callee)->callee) // (the parse's)
      {
        auto* inner = static_cast<CallExpr*>(callee);
        if (inner->args.size() != 1 || !resolvesToType(inner->args[0]))
          return false;
        names.push_back(inner->args[0]);
      }
      Expr* first = parenthesizedTypeCallee(callee);
      if (!first)
        return false;
      names.push_back(first);
      std::reverse(names.begin(), names.end());
      Expr* operand = call->args[0];
      while (operand->kind == NodeKind::CallExpr && operand->token == call->token) // (the walk's)
      {
        auto* inner = static_cast<CallExpr*>(operand);
        Expr* name = parenthesizedTypeCallee(inner->callee);
        if (!name || inner->args.size() != 1)
          return false;
        names.push_back(name);
        operand = inner->args[0];
      }
      if (resolvesToType(operand))
        return false;
      // (as written: each name in parentheses, the next parentheses right after them, `(x)`'s at the call)
      uint32_t next = UINT32_MAX;
      for (Expr* name : names)
      {
        uint32_t at = name->token;
        if (at == 0 || !toks[at - 1].is(P::LParen) || (next != UINT32_MAX && at - 1 != next))
          return false;
        next = closingParenToken(at - 1) + 1;
      }
      return next == call->token;
    }

    // C++'s `(T)(x)->m`, `(T)(x).m`, `(T)(x)[i]`, `(T)(x)(y)` and `(T)(x)++`, with T a type's name, cast the whole
    // postfix expression, which kpp has written out: `(T)((x)->m)` (the error "`(T)(x)` followed by `.`, `->`, `[`, `(`,
    // `++` or `--` is a cast of the whole postfix expression in C++"; Unreal's TraceLog Codec.cpp, from lz4: `(char *)
    // (uptrval)((LZ4_stream_t*)state)->internal_donotuse.dictionary`). So do casts one after another, `(T)(U)(x)->m`,
    // written `(T)(U)((x)->m)` (until 2026-12-02 as they were, which kpp read as `((T)(U)(x))->m`, silently, and then
    // refused). e is a postfix node; the outermost of a chain, which the walk meets first, writes the parentheses around
    // the whole chain.
    void parenthesizeCastOperand(Expr* e)
    {
      for (Expr* inner = e;;)
      {
        inner = inner->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(inner)->base
              : inner->kind == NodeKind::IndexExpr  ? static_cast<IndexExpr*>(inner)->base
              : inner->kind == NodeKind::CallExpr   ? static_cast<CallExpr*>(inner)->callee
              : inner->kind == NodeKind::UnaryExpr && static_cast<UnaryExpr*>(inner)->postfix &&
                  (P(static_cast<UnaryExpr*>(inner)->op) == P::PlusPlus || P(static_cast<UnaryExpr*>(inner)->op) == P::MinusMinus)
                ? static_cast<UnaryExpr*>(inner)->operand
                : nullptr;
        if (!inner)
          return;
        if (!isCastOfParenthesized(inner))
          continue;
        uint32_t last = lastTokenOfPostfix(e);
        if (last == UINT32_MAX || !castOperandsParenthesized.insert(inner).second)
          return;
        insert(toks[inner->token].offset, "(");
        insert(endOffset(last), ")");
        counts.add("C casts of a postfix expression parenthesized, (T)((x)->m)");
        return;
      }
    }
    // `std::array<T, N>({a, b})`: C++ copies the array that the braces make, braces that kpp would have name their type
    // (an argument's), so the converter writes them as the array's own, `std::Array<T, N>{{a, b}}` (the inner braces the
    // elements', the outer the Array's): the same array, std::array being an aggregate whose only constructors are its
    // copy and move. OpenTTD's strings_func.h, MakeParameters: `return std::array<StringParameter, sizeof...(args)>(
    // {std::forward<StringParameter>(args)...});`, which the checker could not name for each of its instances ("the
    // braces of a function argument name their type, here std::Array<StringParameter, 1>{...}, another in another
    // instance, so no fix fits the line"). A list of one list, `std::array<int, 2>({{a, b}})`, has both pairs of braces
    // already and loses its parentheses alone (until 2026-12-28 it got a third pair, `std::Array<i32, 2>{{{a, b}}}`, whose
    // elements' list is the first element's: a queue's elements).
    void arrayOfBracesWrittenAsBraces(CallExpr* call)
    {
      if (!call->callee || call->callee->kind != NodeKind::NameExpr || call->args.size() != 1 || !call->args[0] ||
          call->args[0]->kind != NodeKind::BraceInitExpr)
        return;
      const QualifiedName& n = static_cast<NameExpr*>(call->callee)->name;
      if (n.parts.size() != 2 || n.parts[0].symbol == UINT32_MAX || n.parts[1].symbol == UINT32_MAX || !n.parts[1].hasTemplateArgs ||
          symbols.name(n.parts[0].symbol) != "std" || symbols.name(n.parts[1].symbol) != "array")
        return;
      uint32_t open = call->token, close = open < toks.size() && toks[open].is(P::LParen) ? closingParenToken(open) : UINT32_MAX;
      if (close == UINT32_MAX)
        return;
      const Span<Expr*> listed = static_cast<BraceInitExpr*>(call->args[0])->args;
      const bool elementsListed = listed.size() == 1 && listed[0] && listed[0]->kind == NodeKind::BraceInitExpr;
      replace(toks[open].offset, 1, elementsListed ? "" : "{");
      replace(toks[close].offset, 1, elementsListed ? "" : "}");
      counts.add("std::array<T, N>({...}) written as the array's braces, std::Array<T, N>{{...}}");
    }

    // Whether the body walked is a static member function's (its in-class declaration's `static`, which an out-of-line
    // definition takes): it has no object, so a member it names bare gets no `this->`, a function there being a static one of
    // the name's overloads, which C++ calls without an object. The name's first declaration, which the walk's NameExpr
    // resolves to where the call waits for its instance, may be a non-static overload: Unreal's FLogTemplate::FormatTo,
    // a static member template, calls FormatLocalizedTo, whose const member overload is declared first, and FName's static
    // IsValidXName another of its overloads. Until 2026-11-30 they got `this->` by that declaration: "codegen does not
    // support a member used outside a method" (cppinput/static_member_function_calls_its_static_overload_bare).
    bool inStaticMemberBody = false;

    const Expr* calledNow = nullptr; // the callee being walked (walkExpr)

    // Whether the class names a member of the name by a using-declaration of its own, not a type (`using typename Base::Item;`).
    bool namedByOwnUsing(Decl* cls, uint32_t symbol) const
    {
      const Decl* def = cls ? global.definitionOf(cls) : nullptr;
      if (!def || def->kind != NodeKind::ClassDecl)
        return false;
      auto* c = static_cast<const ClassDecl*>(def);
      return std::any_of(c->members.begin(), c->members.end(), [&](const Decl* m)
      {
        auto* u = static_cast<const UsingNameDecl*>(m);
        if (!m || m->kind != NodeKind::UsingNameDecl || u->isEnum || u->name.empty() || u->name.last().symbol != symbol || inheritsConstructors(u, c))
          return false;
        const std::vector<Token>* tokens = u->file ? u->file->tokens : nullptr;
        return !tokens || u->token + 1 >= tokens->size() || !(*tokens)[u->token + 1].is(Kw::typename_);
      });
    }

    void walkExprs(Span<Expr*> es, Decl* owner)
    {
      for (Expr* e : es)
        walkExpr(e, owner);
    }

    void walkExpr(Expr* e, Decl* owner)
    {
      if (!e)
        return;
      switch (e->kind)
      {
        case NodeKind::NameExpr:
        {
          auto* n = static_cast<NameExpr*>(e);
          Decl* r = n->resolved;
          if (!r && n->name.parts.size() == 1 && !n->name.global && n->name.parts[0].symbol != UINT32_MAX &&
              symbols.name(n->name.parts[0].symbol) == "_" && nameUnderscoreUse(n->token))
            break;
          if (owner && n->name.alone() && n->name.parts[0].special == 0)
          {
            bool member = false;
            if (r)
              member = r->parent && r->parent->kind == NodeKind::ClassDecl &&
                       (r->kind == NodeKind::FunctionDecl || (r->kind == NodeKind::VariableDecl && !(r->flags & DF_Typedef) && isDataMember(r))) &&
                       !(r->flags & (DF_Static | DF_Friend));
            else // (unresolved, but spelled like a member)
              member = memberNames(owner).count(n->name.parts[0].symbol) != 0;
            // (The function that a call finds by a using-declaration of the class, `using Base::derived;`, where the base is one
            // that only an instance knows: kpp takes the bare name for a function outside the class, which another file may have.)
            const bool outside = !r || r->kind == NodeKind::UsingNameDecl ||
                                 (r->kind == NodeKind::FunctionDecl && !(r->parent && r->parent->kind == NodeKind::ClassDecl));
            member = member || (calledNow == n && outside && namedByOwnUsing(owner, n->name.parts[0].symbol));
            // (Not one that a using-declaration in the function hides: OpenImageIO's `using pvt::heapsize;` in
            // ImageCacheImpl::heapsize(), until 2026-12-22 `this->heapsize(m_searchpath)`, and the library's, `using std::swap;`
            // in a member swap, which the parse does not know.)
            member = member && !usingDeclaredInMemberBody(std::string(symbols.name(n->name.parts[0].symbol)), toks[n->token].offset);
            // (A fixture's test body, now parsed as its helper's Run(): the fixture handling writes
            // `this->` there, by text.)
            if (member && !fixtureBodyAt(n->token) && !inStaticMemberBody)
            {
              insert(toks[n->token].offset, "this->");
              counts.add("this-> added");
            }
          }
          break;
        }
        case NodeKind::CallExpr:
        {
          auto* call = static_cast<CallExpr*>(e);
          parenthesizeCastOperand(call);
          arrayOfBracesWrittenAsBraces(call);
          if (variants && call->callee->kind == NodeKind::NameExpr && !call->args.empty())
          {
            // std::get<T>(x), std::visit(f, x)...: which variant x is declared as, for the rewrite in run().
            const QualifiedName& n = static_cast<NameExpr*>(call->callee)->name;
            if (n.parts.size() == 2 && n.parts[0].symbol != UINT32_MAX && n.parts[1].symbol != UINT32_MAX && symbols.name(n.parts[0].symbol) == "std")
            {
              std::string_view f = symbols.name(n.parts[1].symbol);
              Expr* variantArg = f == "visit" && call->args.size() >= 2 ? call->args[1]
                               : (f == "get" || f == "holds_alternative" || f == "get_if") ? call->args[0]
                                                                                            : nullptr;
              bool library = false;
              if (const VariantInfo* info = variantOfExpr(variantArg, &library); info || library)
                callVariant[call->callee->token] = info;
            }
          }
          for (Expr* arg : call->args)
            if (isGuidVariable(arg))
            {
              // `object->SetPrivateData(WKPDID_D3DDebugObjectName, ...)`, `FC->CanConvert(pixelFormat,
              // convertGUID, ...)`: by address, as the class and interface ids are below.
              insert(toks[arg->token].offset, "&");
              counts.add("GUIDs passed by address");
            }
          // `it.operator*()` and `it.operator->()` on an iterator: a std::vector's is a class in the
          // game's library and a pointer in kpp's, which has no member call for them (Agui's
          // visible_iterator), so they are written `(*it)` and `toAddress(it)`, which C++ gives the
          // same meaning for an iterator. Only where the declarations say a std iterator: any other
          // keeps the member call (PrototypeIDWithQualityIterator's `this->idIterator.operator->()`
          // calls PrototypeIDIterator's non-const one, which toAddress's const parameter would
          // not). The opening goes in at the base's first token before the
          // base's own edits there (`this->`); a postfix node's token is its operator, the `.`.
          if (call->args.empty() && call->callee->kind == NodeKind::MemberExpr && static_cast<MemberExpr*>(call->callee)->member.parts.size() == 1)
          {
            auto* m = static_cast<MemberExpr*>(call->callee);
            const NamePart& name = m->member.parts[0];
            bool star = name.opToken == uint32_t(P::Star), arrow = name.opToken == uint32_t(P::Arrow);
            uint32_t dot = m->token;
            if (m->op == P::Dot && name.special == 2 && (star || arrow) && dot + 4 < toks.size() &&
                toks[dot + 3].is(P::LParen) && toks[dot + 4].is(P::RParen) && isStdIteratorType(typeOfExpr(m->base, 0).type, owner))
            {
              insert(toks[firstTokenOf(m->base)].offset, star ? "(*" : "std::toAddress(");
              replace(toks[dot].offset, toks[dot + 4].offset + 1 - toks[dot].offset, ")");
              counts.add(star ? "explicit operator*() calls written *x" : "explicit operator->() calls written toAddress(x)");
            }
          }
          stdListRemoveIf(call);
          // (A printf-style call's 64-bit arguments: widenFormatArguments, by the format; its
          // 64-bit arguments read as 32 bits, by the declarations:)
          stdToString(call);
          stdBind(call);
          pathNativeAsString(call);
          if (!rewritePrintfCall(call))
            narrowFormatArguments(call);
          noteFmtRuntimeArguments(call);
          rewriteFmtCall(call, owner);
          noteMacroArguments(call, owner);
          if (variants && call->callee->kind == NodeKind::NameExpr)
            if (auto v = variants->byDecl.find(static_cast<NameExpr*>(call->callee)->resolved); v != variants->byDecl.end())
              variantConstruction(variants->all[v->second], call->callee->token, call->args);
          calledNow = call->callee;
          walkExpr(call->callee, owner);
          calledNow = nullptr;
          walkExprs(call->args, owner);
          break;
        }
        case NodeKind::IndexExpr:
          parenthesizeCastOperand(e);
          walkExpr(static_cast<IndexExpr*>(e)->base, owner);
          walkExprs(static_cast<IndexExpr*>(e)->args, owner);
          break;
        case NodeKind::MemberExpr:
          parenthesizeCastOperand(e);
          walkExpr(static_cast<MemberExpr*>(e)->base, owner);
          break;
        case NodeKind::UnaryExpr:
          if (static_cast<UnaryExpr*>(e)->postfix)
            parenthesizeCastOperand(e);
          walkExpr(static_cast<UnaryExpr*>(e)->operand, owner);
          break;
        case NodeKind::BinaryExpr:
        {
          auto* binary = static_cast<BinaryExpr*>(e);
          if (P(binary->op) == P::Shl)
            sizeAsSizeT(binary->rhs);
          if (variants && !in.c && P(binary->op) == P::Assign && binary->rhs && binary->rhs->kind == NodeKind::LiteralExpr)
            variantFromValue(variantOfExpr(binary->lhs), binary->rhs);
          // C++'s `text += x` on a std::string: kpp's String appends with `<<` (design.md 14), the right
          // side in parentheses where `<<` would bind otherwise (`text += ok ? "a" : "b"`), and an
          // integer that C++ appends as one char written char(x) (PropertyTreeJson's UTF-8 encoder:
          // `buffer += (unsigned char)(0xc0 | (c >> 6))`).
          if (!in.c && !binary->isKeyword && P(binary->op) == P::PlusAssign && binary->rhs &&
              isStdStringExpr(binary->lhs))
          {
            // (the operator's token: the first `+=` outside brackets after the left side's first token,
            // past an inner one in `(key += '_') += name`)
            uint32_t op = firstTokenOf(binary->lhs);
            for (int depth = 0; op < toks.size() && !(depth == 0 && toks[op].is(P::PlusAssign)); ++op)
              if (toks[op].is(P::LParen) || toks[op].is(P::LBracket) || toks[op].is(P::LBrace))
                ++depth;
              else if (toks[op].is(P::RParen) || toks[op].is(P::RBracket) || toks[op].is(P::RBrace))
                --depth;
            uint32_t rhsFirst = op + 1;
            if (op < toks.size() && toks[op].is(P::PlusAssign))
            {
              // the end of the right side: the `;`, `)` or `,` that ends the expression
              uint32_t end = rhsFirst;
              for (int depth = 0; end < toks.size(); ++end)
              {
                if (toks[end].is(P::LParen) || toks[end].is(P::LBracket) || toks[end].is(P::LBrace))
                  ++depth;
                else if (toks[end].is(P::RParen) || toks[end].is(P::RBracket) || toks[end].is(P::RBrace))
                {
                  if (depth == 0)
                    break;
                  --depth;
                }
                else if (depth == 0 && (toks[end].is(P::Semi) || toks[end].is(P::Comma)))
                  break;
              }
              Expr* rhs = binary->rhs;
              while (rhs->kind == NodeKind::ParenExpr)
                rhs = static_cast<ParenExpr*>(rhs)->inner;
              Type* rhsType = plainTypeOf(rhs);
              bool asChar = isNonCharInteger(rhsType);
              // C text that is no literal or array: a char pointer, or a conditional of literals (`ok ?
              // "yes" : "no"`, whose type the parse may not know), is no piece of a text (design.md 14):
              // StringView(...)
              auto isCharPointer = [&](Type* t)
              {
                while (t && t->kind == NodeKind::ConstType)
                  t = static_cast<ConstType*>(t)->inner;
                if (!t || t->kind != NodeKind::PointerType)
                  return false;
                Type* pointee = static_cast<PointerType*>(t)->pointee;
                while (pointee && pointee->kind == NodeKind::ConstType)
                  pointee = static_cast<ConstType*>(pointee)->inner;
                return pointee && pointee->kind == NodeKind::BuiltinType && static_cast<BuiltinType*>(pointee)->keyword == Kw::char_ &&
                       !static_cast<BuiltinType*>(pointee)->isUnsigned && !static_cast<BuiltinType*>(pointee)->isSigned;
              };
              auto isStringLiteral = [&](Expr* x)
              {
                while (x && x->kind == NodeKind::ParenExpr)
                  x = static_cast<ParenExpr*>(x)->inner;
                return x && x->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(x)->literalKind == TokenKind::String;
              };
              bool cText = !asChar && !isStringLiteral(rhs) &&
                           (isCharPointer(rhsType) ||
                            // (a std::string's c_str(), whose type the parse does not know without the library)
                            (rhs->kind == NodeKind::CallExpr && static_cast<CallExpr*>(rhs)->args.empty() &&
                             static_cast<CallExpr*>(rhs)->callee->kind == NodeKind::MemberExpr &&
                             static_cast<MemberExpr*>(static_cast<CallExpr*>(rhs)->callee)->member.parts.size() == 1 &&
                             static_cast<MemberExpr*>(static_cast<CallExpr*>(rhs)->callee)->member.parts[0].symbol != UINT32_MAX &&
                             (symbols.name(static_cast<MemberExpr*>(static_cast<CallExpr*>(rhs)->callee)->member.parts[0].symbol) == "c_str" ||
                              symbols.name(static_cast<MemberExpr*>(static_cast<CallExpr*>(rhs)->callee)->member.parts[0].symbol) == "what")) ||
                            (rhs->kind == NodeKind::ConditionalExpr && static_cast<ConditionalExpr*>(rhs)->then &&
                             (isStringLiteral(static_cast<ConditionalExpr*>(rhs)->then) || isStringLiteral(static_cast<ConditionalExpr*>(rhs)->else_))));
              bool loose = binary->rhs->kind == NodeKind::ConditionalExpr ||
                           (binary->rhs->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(binary->rhs)->isKeyword &&
                            P(static_cast<BinaryExpr*>(binary->rhs)->op) != P::Plus && P(static_cast<BinaryExpr*>(binary->rhs)->op) != P::Minus &&
                            P(static_cast<BinaryExpr*>(binary->rhs)->op) != P::Star && P(static_cast<BinaryExpr*>(binary->rhs)->op) != P::Slash &&
                            P(static_cast<BinaryExpr*>(binary->rhs)->op) != P::Percent);
              // (the program's own operator<< may take a std::string on its left too: then the library's is called by
              // its name. Until 2026-12-29 `out += text` in such an operator called the operator itself, without end.)
              if (ownAppendFoundAt(toks[op].offset, rhsType))
              {
                const uint32_t before = endOffset(op - 1);
                const std::string_view between = std::string_view(in.text).substr(before, toks[op].offset - before);
                const bool blank = between.find_first_not_of(' ') == std::string_view::npos;
                insertBefore(toks[firstTokenOf(binary->lhs)].offset, "std::operator<<(");
                replace(blank ? before : toks[op].offset, blank ? endOffset(op) - before : toks[op].length, ",");
                if (asChar || cText)
                  insertBefore(toks[end].offset, ")");
                insertBefore(toks[end].offset, ")");
                if (asChar || cText)
                  insertBefore(toks[rhsFirst].offset, asChar ? "char(" : "std::StringView(");
                counts.add("std::string += written std::operator<<(s, x) beside an operator<< of the program's");
                parenthesizeComparedComparisons(binary, false);
                walkExpr(binary->lhs, owner);
                walkExpr(binary->rhs, owner);
                parenthesizeComparedComparisons(binary, true);
                break;
              }
              replace(toks[op].offset, toks[op].length, "<<");
              if (asChar || cText || loose)
              {
                insertBefore(toks[rhsFirst].offset, asChar ? "char(" : cText ? "std::StringView(" : "(");
                insertBefore(toks[end].offset, ")");
              }
              counts.add(asChar  ? "std::string += of an integer written << char(x)"
                         : cText ? "std::string += of C text written << StringView(x)"
                                 : "std::string += written <<");
            }
          }
          parenthesizeComparedComparisons(binary, false);
          walkExpr(binary->lhs, owner);
          walkExpr(binary->rhs, owner);
          parenthesizeComparedComparisons(binary, true);
          break;
        }
        case NodeKind::ConditionalExpr:
          parenthesizeLessBeforeShiftingConditional(static_cast<ConditionalExpr*>(e));
          walkExpr(static_cast<ConditionalExpr*>(e)->cond, owner);
          walkExpr(static_cast<ConditionalExpr*>(e)->then, owner);
          walkExpr(static_cast<ConditionalExpr*>(e)->else_, owner);
          break;
        case NodeKind::CastExpr: walkExpr(static_cast<CastExpr*>(e)->operand, owner); break;
        case NodeKind::NamedCastExpr:
          parenthesizeMacroCastOperand(static_cast<NamedCastExpr*>(e));
          walkExpr(static_cast<NamedCastExpr*>(e)->operand, owner);
          break;
        case NodeKind::SizeofExpr:
        {
          auto* s = static_cast<SizeofExpr*>(e);
          walkExpr(s->operand, owner);
          // `sizeof(_Channels[0])`, `sizeof(Buf)`: a name the parser read as a type, or under subscripts as an array of it,
          // which the walk found a data member (NamedType::sizeofOperand), is named through this as in code, and its
          // indexes are code. Bare, `sizeof(_Channels[0])` stayed an array type for kpp too, whose code generator had no
          // size for an element of a class (imgui_draw.cpp's ImDrawList::ClearFreeMemory, ImVector's operator[]).
          Type* t = s->type;
          for (int levels = 0; t && t->kind == NodeKind::ArrayType && levels < 8; ++levels)
          {
            walkExpr(static_cast<ArrayType*>(t)->size, owner);
            t = static_cast<ArrayType*>(t)->element;
          }
          auto* n = owner && t && t->kind == NodeKind::NamedType ? static_cast<NamedType*>(t) : nullptr;
          Decl* r = n && n->sizeofOperand && n->name.alone() && !n->name.parts[0].hasTemplateArgs ? n->resolved : nullptr;
          // (A static member function has no object, `static int CalcSize() { return sizeof(Start); }`: the name stays, as one
          // outside sizeof does. Until 2026-12-22 `sizeof(this->Start)`, an error, in Unreal's StreamedAudioChunkSeekTable.cpp.)
          if (r && r->kind == NodeKind::VariableDecl && r->parent && r->parent->kind == NodeKind::ClassDecl && !(r->flags & (DF_Typedef | DF_Static)) &&
              isDataMember(r) && !fixtureBodyAt(n->token) && !inStaticMemberBody)
          {
            insert(toks[n->token].offset, "this->");
            counts.add("this-> added");
          }
          break;
        }
        case NodeKind::NameofExpr: walkExpr(static_cast<NameofExpr*>(e)->operand, owner); break;
        case NodeKind::NoexceptExpr: walkExpr(static_cast<NoexceptExpr*>(e)->operand, owner); break;
        case NodeKind::NewExpr:
          // `new (T)`, a type in parentheses with no initializer: `new T`, as kpp's parentheses there hold the place
          if (auto* n = static_cast<NewExpr*>(e); n->type && n->placement.empty())
          {
            uint32_t open = n->token;
            while (open < toks.size() && !toks[open].is(Kw::new_))
              ++open;
            uint32_t close = ++open < toks.size() && toks[open].is(P::LParen) ? closingParenToken(open) : UINT32_MAX;
            if (close < toks.size())
            {
              replace(toks[open].offset, 1, toks[open].offset == endOffset(open - 1) ? " " : "");
              remove(toks[close].offset, 1);
              counts.add("parentheses around the type of a new removed");
            }
          }
          walkExprs(static_cast<NewExpr*>(e)->placement, owner);
          walkExprs(static_cast<NewExpr*>(e)->args, owner);
          break;
        case NodeKind::DeleteExpr: walkExpr(static_cast<DeleteExpr*>(e)->operand, owner); break;
        case NodeKind::LambdaExpr:
        {
          auto* l = static_cast<LambdaExpr*>(e);
          for (const LambdaCapture& c : l->captures)
            walkExpr(c.init, owner);
          walkExpr(l->requiresClause, owner);
          walkStmt(l->body, owner);
          break;
        }
        case NodeKind::BraceInitExpr:
          // (C++ has no array designators, C's `[N] = value`, which the parse reads and clang takes in C++ too: C's are
          // cArrayDesignators')
          for (Expr* index : static_cast<BraceInitExpr*>(e)->indexes)
            if (index && !in.c)
              error(toks[index->token].offset, "an array designator, C's `[N] = value`, which C++ does not have: kpp's braces "
                    "give an array its elements in order, without designators");
          walkExprs(static_cast<BraceInitExpr*>(e)->args, owner);
          break;
        case NodeKind::ThrowExpr: walkExpr(static_cast<ThrowExpr*>(e)->operand, owner); break;
        case NodeKind::FunctionalCastExpr:
        {
          auto* cast = static_cast<FunctionalCastExpr*>(e);
          if (const VariantInfo* info = variants ? variantOfType(cast->type) : nullptr)
            variantConstruction(*info, cast->type->token,
                                cast->braced && cast->args.size() == 1 && cast->args[0]->kind == NodeKind::BraceInitExpr
                                  ? static_cast<BraceInitExpr*>(cast->args[0])->args // (`V{...}`: its braces' elements)
                                  : cast->args);
          walkExprs(cast->args, owner);
          break;
        }
        case NodeKind::FoldExpr:
          walkExpr(static_cast<FoldExpr*>(e)->lhs, owner);
          walkExpr(static_cast<FoldExpr*>(e)->rhs, owner);
          break;
        case NodeKind::ParenExpr: walkExpr(static_cast<ParenExpr*>(e)->inner, owner); break;
        default: break;
      }
    }

    // --- putting it together ---

    // Definitions of overridden functions the parser did not see as functions, found by text:
    // `... name(` at the start of a line with a `{` before the next `;`, through the body's end.
    void removeUnparsedDefinitions()
    {
      if (!overrides)
        return;
      for (const auto& [qualified, count] : overrides->functionCounts)
      {
        if (count != 1 || replacedFunctions.count(qualified))
          continue;
        std::string name = qualified.substr(qualified.rfind(':') == std::string::npos ? 0 : qualified.rfind(':') + 1);
        for (size_t p = text.find(name); p != std::string::npos; p = text.find(name, p + 1))
        {
          if (p > 0 && (isalnum((unsigned char)text[p - 1]) || text[p - 1] == '_' || text[p - 1] == ':' || text[p - 1] == '.'))
            continue;
          size_t q = p + name.size();
          while (q < text.size() && text[q] == ' ')
            ++q;
          if (q >= text.size() || text[q] != '(')
            continue;
          size_t lineStart = text.rfind('\n', p);
          lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
          std::string_view head = text.substr(lineStart, p - lineStart);
          if (head.find_first_not_of(" ") == std::string_view::npos || head.find(';') != std::string_view::npos || head.find("//") != std::string_view::npos)
            continue; // not a declaration line
          size_t brace = text.find('{', q), semi = text.find(';', q);
          if (brace == std::string::npos || (semi != std::string::npos && semi < brace))
            continue; // a prototype
          int depth = 0;
          size_t end = brace;
          for (; end < text.size(); ++end)
          {
            if (text[end] == '{')
              ++depth;
            else if (text[end] == '}' && --depth == 0)
              break;
          }
          if (end >= text.size())
            break;
          ++end;
          while (end < text.size() && (text[end] == ' ' || text[end] == '\r'))
            ++end;
          if (end < text.size() && text[end] == '\n')
            ++end;
          remove(uint32_t(lineStart), uint32_t(end - lineStart));
          counts.add("replaced by the override file (by text)");
          replacedFunctions.insert(qualified);
          break;
        }
      }
      // Variables likewise (a SUITE's `const char* address = "...";`): `... name =` (or `{`, `;`)
      // after a type on the line, through the `;` that ends it.
      for (const std::string& qualified : overrides->variables)
      {
        if (replacedVariables.count(qualified))
          continue;
        std::string name = qualified.substr(qualified.rfind(':') == std::string::npos ? 0 : qualified.rfind(':') + 1);
        for (size_t p = text.find(name); p != std::string::npos; p = text.find(name, p + 1))
        {
          if (p > 0 && (isalnum((unsigned char)text[p - 1]) || text[p - 1] == '_' || text[p - 1] == ':' || text[p - 1] == '.' || text[p - 1] == '>'))
            continue;
          size_t q = p + name.size();
          while (q < text.size() && text[q] == ' ')
            ++q;
          if (q >= text.size() || !(text[q] == '{' || text[q] == ';' || (text[q] == '=' && (q + 1 >= text.size() || text[q + 1] != '='))))
            continue;
          size_t lineStart = text.rfind('\n', p);
          lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
          std::string_view head = text.substr(lineStart, p - lineStart);
          if (head.find_first_not_of(" ") == std::string_view::npos || head.find_first_of(";(=,") != std::string_view::npos || head.find("//") != std::string_view::npos ||
              head.find("return") != std::string_view::npos)
            continue; // not a declaration line
          int depth = 0;
          size_t end = q;
          for (; end < text.size(); ++end)
          {
            if (text[end] == '{' || text[end] == '(')
              ++depth;
            else if (text[end] == '}' || text[end] == ')')
              --depth;
            else if (text[end] == ';' && depth == 0)
              break;
          }
          if (end >= text.size())
            break;
          ++end;
          while (end < text.size() && (text[end] == ' ' || text[end] == '\r'))
            ++end;
          if (end < text.size() && text[end] == '\n')
            ++end;
          remove(uint32_t(lineStart), uint32_t(end - lineStart));
          counts.add("replaced by the override file (by text)");
          replacedVariables.insert(qualified);
          break;
        }
      }
    }

    // text[begin, end) with the edits inside it applied; edits must be sorted as run() sorts them.
    // An insertion at end belongs to what follows, unless end is the end of the file.
    // The text [begin, end) with the edits inside it; an insertion at end goes with the next text,
    // or with this one when it is a macro's argument (keepEnd: what is inserted after its last token). What ends the text
    // before it (insertClosing) always goes with that.
    std::string applyEdits(const std::vector<Edit>& sorted, uint32_t begin, uint32_t end, bool keepEnd = false) const
    {
      std::string out;
      uint32_t pos = begin;
      for (size_t i = 0; i < sorted.size(); ++i)
      {
        const Edit& e = sorted[i];
        if (e.offset < begin || (e.closes && e.offset == begin) || e.offset + e.length > end ||
            (!keepEnd && !e.closes && e.length == 0 && e.offset == end && end < text.size()) || firstDropped(sorted, i))
          continue;
        if (e.offset < pos)
        {
          // Inside an earlier removal or replacement: an insertion is dropped, a longer removal extends.
          if (e.length && e.offset + e.length > pos)
          {
            pos = e.offset + e.length;
            out += e.text;
          }
          continue;
        }
        out.append(text.substr(pos, e.offset - pos));
        out += e.text;
        pos = e.offset + e.length;
      }
      out.append(text.substr(std::min<size_t>(pos, end), end - std::min<size_t>(pos, end)));
      return out;
    }

    // What the configuration took out of the parsed text (blankForParse) gets its replacement:
    // `__try` is try, `__except (filter)` catch (...) (the filter is lost: a todo), the converter's
    // empty macros go, a macro of attributes that lay something out is them (but GCC's packed one after
    // a class that is written [[packed]] instead, cCollectMacroPacked).
    void convertBlanked()
    {
      if (!preprocessed)
        return;
      for (const Preprocessed::Blank& b : preprocessed->blanked)
      {
        replace(b.offset, b.length, cMacroPackedUses.count(b.offset) ? std::string() : b.replacement);
        if (b.replacement == "try")
          counts.add("SEH __try to try");
        else if (b.replacement == "catch (...)")
        {
          todo(b.offset, "SEH filter dropped: " + std::string(text.substr(b.offset, b.length)));
          counts.add("SEH __except to catch (...)");
        }
        else
          counts.add("macro use rewritten");
      }
    }

    // --- C's rules (ConvertInput::c, kpp --c-sources) ---
    // C converts a void* to any object pointer implicitly (`unsigned char* p = malloc(n);`,
    // `b->buffer = ret;`), kpp only with a cast: the converter writes the cast. The types come from
    // the declarations the converted files and their headers make; a C library function that
    // returns void* is known by name, as the converter does not read the C library's headers.

