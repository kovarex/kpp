// InterfaceMacros.inl: a scoped C library's macros as names of its scope: those of its interface headers that a header's
// own conversion leaves open (FileConverter::macroToKpp), as functions, constants, strings and types, each of the text
// that C's preprocessor makes of the macro (docs/design.md 16, "An interface header's macros are the scope's names").
// Part of convert.cpp, included where it stands.

namespace
{
  using InterfaceMacro = FileConverter::InterfaceMacro;

  // One interface header's macros as its conversion leaves them.
  struct InterfaceHeaderMacros
  {
    InterfaceHeaderMacros(const FileConverter& header)
    {
      std::vector<const std::string*> texts;
      for (const InterfaceMacro& macro : header.interfaceMacros)
      {
        // (what the header leaves defined at its end, as its users see it)
        auto own = header.ownMacroDefinitions.find(macro.name);
        const bool defined = own != header.ownMacroDefinitions.end() && own->second.back().from == macro.offset && own->second.back().to == UINT32_MAX;
        this->macros.push_back({macro, defined});
        if (defined)
          texts.push_back(&macro.body);
      }
      while (!texts.empty())
      {
        const std::string* text = texts.back();
        texts.pop_back();
        for (const MacroToken& token : preprocessingTokens(*text))
        {
          auto function = header.systemMacros.find(token.text);
          auto object = header.systemObjectMacros.find(token.text);
          const bool functionLike = function != header.systemMacros.end();
          if (token.kind != MacroToken::Kind::Name || (!functionLike && object == header.systemObjectMacros.end()) || this->system.count(token.text))
            continue;
          MacroExpansion::Definition& macro = this->system[token.text];
          macro.functionLike = functionLike;
          if (functionLike)
            macro.params = function->second.first;
          macro.text = functionLike ? function->second.second : object->second;
          texts.push_back(&macro.text);
        }
      }
    }

    struct Macro
    {
      InterfaceMacro macro;
      bool defined = true;
    };

    std::vector<Macro> macros;
    std::map<std::string, MacroExpansion::Definition> system; // the system headers' macros that they name, and that these name
  };

  // A macro's text as kpp reads it.
  struct MacroReading
  {
    std::string why;          // why no function or constant can have it
    std::string noValue;      // why it has no value for a function to return or a constant to be
    bool constant = true;     // it calls no function and reads no variable
    bool object = false;      // it is an object, which its use may write or take the address of
    std::set<size_t> used;    // the parameters it names
    std::set<size_t> objects; // those that it writes, is, or has the address, the size or a member of
  };

  // Reads a macro's text with kpp's parser.
  class MacroReader
  {
  public:
    // kindsOf: what a name that is no parameter may be (NameKind)
    MacroReader(const std::vector<MacroToken>& tokens, std::function<uint8_t(const std::string&)> kindsOf)
      : kindsOf(std::move(kindsOf)), macro(macroText(tokens, &this->places)) {}

    bool readsAsType()
    {
      this->code.emplace("using t = ", this->macro, ";");
      const ParsedFile& parsed = this->code->parsed;
      if (!parsed.diagnostics.empty() || parsed.decls.size() != 1 || parsed.decls[0]->kind != NodeKind::UsingAliasDecl)
        return false;
      for (const auto& [at, token] : this->places)
        if (token->kind == MacroToken::Kind::Name && lookupKeyword(token->spelling()) == UINT32_MAX && !(this->kindsOf(token->spelling()) & NameKind::Type))
          return false;
      return true;
    }

    MacroReading read()
    {
      Span<Stmt*> statements = this->statementsAfter("auto f() { return ");
      if (statements.size() == 1 && statements[0]->kind == NodeKind::ReturnStmt)
        this->readValue(static_cast<ReturnStmt*>(statements[0])->value);
      else if (statements = this->statementsAfter("void f() { "); !statements.empty())
        this->readStatements(statements);
      else
        this->out.why = "is no expression and no statement";
      if (this->out.why.empty())
        this->readNames(statements);
      return this->out;
    }

  private:
    // The macro's text among more, parsed
    struct Code
    {
      Code(const std::string& before, const std::string& macro, const std::string& after)
        : text(before + macro + after), begin(before.size()), end(begin + macro.size()), lexed(lex(text, symbols))
      {
        parseOutputText(this->lexed, this->text, this->symbols, this->parsed);
      }

      const std::string text;
      const size_t begin; // the macro's
      const size_t end;
      SymbolTable symbols;
      LexResult lexed;
      ParsedFile parsed;
    };

    // How a function's body has its names, by token
    struct Names
    {
      std::map<uint32_t, uint8_t> needed; // the kinds that the place takes
      std::set<uint32_t> called;
      bool callsPointer = false;          // what is called is no name
      std::set<uint32_t> objects;         // written, or its address, its size or a member of it taken, or all the macro is
      std::set<uint32_t> types;           // where C has a type's name as well: `(name)(x)`, `sizeof(name)`
      std::set<uint32_t> locals;          // the symbols that the body declares
    };

    Span<Stmt*> statementsAfter(const char* before)
    {
      this->code.emplace(before, this->macro, "; }");
      const ParsedFile& parsed = this->code->parsed;
      if (!parsed.diagnostics.empty() || parsed.decls.size() != 1 || parsed.decls[0]->kind != NodeKind::FunctionDecl)
        return {};
      Stmt* body = static_cast<FunctionDecl*>(parsed.decls[0])->body;
      return body && body->kind == NodeKind::BlockStmt ? static_cast<BlockStmt*>(body)->stmts : Span<Stmt*>();
    }

    static void forEach(Span<Stmt*> statements, const std::function<void(Node*)>& each)
    {
      for (Stmt* s : statements)
        forEachNode(s, each);
    }

    static Expr* withoutParentheses(Expr* e)
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      return e;
    }

    static bool isAssignment(P op)
    {
      return op == P::Assign || op == P::PlusAssign || op == P::MinusAssign || op == P::StarAssign || op == P::SlashAssign || op == P::PercentAssign ||
             op == P::AmpAssign || op == P::PipeAssign || op == P::CaretAssign || op == P::ShlAssign || op == P::ShrAssign;
    }

    // Where the last part of a node's name is among the lexer's tokens
    uint32_t nameToken(const Node* n) const
    {
      const std::vector<Token>& tokens = this->code->lexed.tokens;
      uint32_t k = n->token;
      while (k + 1 < tokens.size() && (tokens[k].getKind() != TokenKind::Identifier || tokens[k + 1].is(P::ColonColon)))
        ++k;
      return k;
    }

    // The macro's token at one of the lexer's
    const MacroToken* macroToken(uint32_t k) const
    {
      auto place = this->places.find(this->code->lexed.tokens[k].offset - this->code->begin);
      return place == this->places.end() ? nullptr : place->second;
    }

    // One whose operator stands outside parentheses has its operands taken by those around the macro's use, where a function's
    // call or a constant's name keeps them; a comma's or an assignment's use is a statement of its own.
    void readValue(Expr* e)
    {
      if (!e || e->kind == NodeKind::BraceInitExpr)
        this->out.why = "is a list";
      else if (e->kind != NodeKind::BinaryExpr && e->kind != NodeKind::ConditionalExpr)
        this->out.object = this->isObject(e);
      else if (e->kind == NodeKind::BinaryExpr && P(static_cast<BinaryExpr*>(e)->op) == P::Comma)
        this->out.noValue = "is a list";
      else if (e->kind == NodeKind::BinaryExpr && isAssignment(P(static_cast<BinaryExpr*>(e)->op)))
        this->out.noValue = "is an assignment";
      else
        this->out.why = "has an operator outside parentheses";
    }

    // As C has it: what a pointer points at, a member or an element of an object, a variable, an argument that is one
    bool isObject(Expr* e) const
    {
      e = withoutParentheses(e);
      if (e->kind == NodeKind::MemberExpr)
        return static_cast<MemberExpr*>(e)->op == P::Arrow || this->isObject(static_cast<MemberExpr*>(e)->base);
      if (e->kind == NodeKind::UnaryExpr)
        return !static_cast<UnaryExpr*>(e)->isKeyword && P(static_cast<UnaryExpr*>(e)->op) == P::Star;
      const MacroToken* name = e->kind == NodeKind::NameExpr ? this->macroToken(this->nameToken(e)) : nullptr;
      if (name)
        return name->parameter != SIZE_MAX || (this->kindsOf(name->spelling()) & (NameKind::Variable | NameKind::Constant)) == NameKind::Variable;
      return e->kind == NodeKind::IndexExpr;
    }

    // Whether statements do in a function's body what they do at the macro's use
    void readStatements(Span<Stmt*> statements)
    {
      this->out.noValue = "is a statement";
      std::set<const Node*> insideLoops;
      forEach(statements,
              [&](Node* n)
              {
                Stmt* body = n->kind == NodeKind::WhileStmt ? static_cast<WhileStmt*>(n)->body
                             : n->kind == NodeKind::DoStmt  ? static_cast<DoStmt*>(n)->body
                             : n->kind == NodeKind::ForStmt ? static_cast<ForStmt*>(n)->body
                                                            : nullptr;
                if (body)
                  forEachNode(body, [&](Node* inside) { insideLoops.insert(inside); });
              });
      for (Stmt* s : statements)
        if (s->kind == NodeKind::DeclStmt)
          this->out.why = "declares names at its use";
      forEach(statements,
              [&](Node* n)
              {
                const bool jump = n->kind == NodeKind::BreakStmt || n->kind == NodeKind::ContinueStmt;
                if (n->kind == NodeKind::ReturnStmt || n->kind == NodeKind::GotoStmt || n->kind == NodeKind::LabelStmt || (jump && !insideLoops.count(n)))
                  this->out.why = "leaves the code of its use";
                else if (n->kind == NodeKind::SwitchStmt || n->kind == NodeKind::AsmStmt)
                  this->out.why = "has a switch or assembly";
                else if (n->kind == NodeKind::EmptyStmt && this->code->lexed.tokens[n->token].offset >= this->code->end &&
                         std::find(statements.begin(), statements.end(), n) == statements.end())
                  this->out.why = "is a statement's beginning";
              });
    }

    Names namesOf(Span<Stmt*> statements) const
    {
      Names out;
      auto nameOf = [&](Expr* e) -> std::optional<uint32_t>
      {
        e = withoutParentheses(e);
        return e && e->kind == NodeKind::NameExpr ? std::optional<uint32_t>(this->nameToken(e)) : std::nullopt;
      };
      auto add = [](std::set<uint32_t>& names, std::optional<uint32_t> name)
      {
        if (name)
          names.insert(*name);
      };
      // (what C reads as a type's name in parentheses, a cast, and kpp's parser, which knows no types, as a value's)
      auto addType = [&](Expr* e)
      {
        if (std::optional<uint32_t> name = e->kind == NodeKind::ParenExpr ? nameOf(e) : std::nullopt)
        {
          out.needed[*name] |= NameKind::Type;
          return name;
        }
        return std::optional<uint32_t>();
      };
      forEach(statements,
              [&](Node* n)
              {
                if (n->kind == NodeKind::NameExpr)
                  out.needed[this->nameToken(n)] |= NameKind::Function | NameKind::Variable | NameKind::Constant;
                else if (n->kind == NodeKind::NamedType)
                  out.needed[this->nameToken(n)] |= static_cast<NamedType*>(n)->sizeofOperand ? NameKind::Any : NameKind::Type;
                else if (n->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(n)->name.empty())
                  out.locals.insert(static_cast<VariableDecl*>(n)->name.last().symbol);
                else if (n->kind == NodeKind::CallExpr)
                {
                  auto* call = static_cast<CallExpr*>(n);
                  if (std::optional<uint32_t> name = nameOf(call->callee))
                    out.called.insert(*name);
                  else
                    out.callsPointer = true;
                  if (call->args.size() == 1)
                    add(out.types, addType(call->callee));
                }
                else if (n->kind == NodeKind::BinaryExpr)
                {
                  auto* binary = static_cast<BinaryExpr*>(n);
                  const P op = P(binary->op);
                  if (op == P::Plus || op == P::Minus || op == P::Star || op == P::Amp)
                    addType(binary->lhs);
                  if (isAssignment(op))
                    add(out.objects, nameOf(binary->lhs));
                }
                else if (n->kind == NodeKind::UnaryExpr)
                {
                  auto* unary = static_cast<UnaryExpr*>(n);
                  if (!unary->isKeyword && (P(unary->op) == P::Amp || P(unary->op) == P::PlusPlus || P(unary->op) == P::MinusMinus))
                    add(out.objects, nameOf(unary->operand));
                }
                else if (n->kind == NodeKind::MemberExpr && static_cast<MemberExpr*>(n)->op == P::Dot)
                  add(out.objects, nameOf(static_cast<MemberExpr*>(n)->base));
                else if (n->kind == NodeKind::ReturnStmt)
                  add(out.objects, nameOf(static_cast<ReturnStmt*>(n)->value));
                else if (n->kind == NodeKind::SizeofExpr)
                {
                  auto* size = static_cast<SizeofExpr*>(n);
                  std::optional<uint32_t> name = nameOf(size->operand);
                  if (size->type && size->type->kind == NodeKind::NamedType)
                    name = this->nameToken(size->type);
                  if (name)
                    out.needed[*name] |= NameKind::Type;
                  add(out.objects, name);
                  add(out.types, name);
                }
              });
      return out;
    }

    // The names a function written for a macro has of its own beside its parameters
    static bool isOwnName(const std::string& name)
    {
      return name.size() > 1 && name[0] == 'T' && std::all_of(name.begin() + 1, name.end(), [](char c) { return isdigit((unsigned char)c); });
    }

    // Each name is what its place takes, a parameter one of a value.
    void readNames(Span<Stmt*> statements)
    {
      const Names names = this->namesOf(statements);
      this->out.constant = !names.callsPointer;
      std::map<std::string, size_t> values; // the parameters, and how often each is where only a value can be
      for (const auto& [at, token] : this->places)
        if (token->parameter != SIZE_MAX)
          values.emplace(token->spelling(), 0);
      const std::vector<Token>& tokens = this->code->lexed.tokens;
      for (uint32_t k = 1; k < tokens.size() && this->out.why.empty(); ++k)
      {
        const Token& t = tokens[k];
        if (t.getKind() != TokenKind::Identifier || t.offset < this->code->begin || t.offset >= this->code->end)
          continue;
        const std::string name(this->code->symbols.name(t.id));
        const MacroToken* token = this->macroToken(k);
        const bool member = tokens[k - 1].is(P::Dot) || tokens[k - 1].is(P::Arrow);
        if (token && tokens[k + 1].is(P::ColonColon))
          k += 2; // (a used library's name)
        auto place = names.needed.find(k);
        const uint8_t needed = place == names.needed.end() ? 0 : place->second;
        if (token && token->parameter != SIZE_MAX)
        {
          if (member || !(needed & NameKind::Variable))
            this->out.why = "takes a type or a name as its argument " + token->text;
          this->out.used.insert(token->parameter);
          if (names.objects.count(k))
            this->out.objects.insert(token->parameter);
          if (names.called.count(k))
            this->out.constant = false;
          values[name] += !names.types.count(k);
          continue;
        }
        if (member)
          continue;
        if (values.count(name) || isOwnName(name))
          this->out.why = "names " + name + " beside its argument of that name";
        if (names.locals.count(t.id))
          continue;
        if (!token || token->written.rfind("caller", 0) == 0) // (errno's accessor has more names than its token)
        {
          this->out.constant = false;
          continue;
        }
        const uint8_t kinds = this->kindsOf(token->spelling());
        if (!(kinds & needed))
          this->out.why = kinds ? "has " + token->text + " where kpp takes no such name" : "names " + token->text + ", which the library has not";
        if ((kinds & NameKind::Variable) || (names.called.count(k) && !(kinds & NameKind::Type)))
          this->out.constant = false;
      }
      for (const auto& [parameter, uses] : values)
        if (uses == 0 && this->out.why.empty())
          this->out.why = "takes a type or a name as its argument " + parameter;
    }

    std::function<uint8_t(const std::string&)> kindsOf;
    std::map<size_t, const MacroToken*> places; // by where they stand in the text
    const std::string macro;                    // the text
    std::optional<Code> code;
    MacroReading out;
  };

  // The macros of a library's interface headers, written once all its files are converted.
  class InterfaceMacros
  {
  public:
    // A name of C's headers
    void addCName(const std::string& name, uint8_t kinds) { this->names[name] |= kinds; }

    // Those that every C program's headers have
    void addCNames()
    {
      static const std::set<std::string> variables = {"stdin", "stdout", "stderr", "errno", "environ", "_environ", "_wenviron", "sys_errlist", "_sys_errlist",
                                                      "sys_nerr", "_sys_nerr", "_doserrno", "_pgmptr", "_wpgmptr", "_fmode", "_commode", "MB_CUR_MAX"};
      for (const std::string& name : variables)
        this->addCName(name, NameKind::Variable);
      for (const auto& [header, names] : paddingHeaderNames())
        for (const std::string& name : names)
          if (!variables.count(name))
          {
            const bool type = name == "FILE" || (name.size() > 2 && name.compare(name.size() - 2, 2, "_t") == 0);
            const bool constant = std::none_of(name.begin(), name.end(), [](char c) { return islower((unsigned char)c); });
            this->addCName(name, type ? NameKind::Type : constant ? NameKind::Constant : NameKind::Function);
          }
      for (const char* name : {"INT8_MIN", "INT8_MAX", "UINT8_MAX", "INT16_MIN", "INT16_MAX", "UINT16_MAX", "INT32_MIN", "INT32_MAX", "UINT32_MAX", "INT64_MIN",
                               "INT64_MAX", "UINT64_MAX", "SIZE_MAX", "INT_MIN", "INT_MAX", "UINT_MAX", "LLONG_MIN", "LLONG_MAX", "ULLONG_MAX", "CHAR_BIT"})
        this->addCName(name, NameKind::Constant);
      for (const char* name : {"size_t", "ssize_t", "ptrdiff_t", "intptr_t", "uintptr_t", "intmax_t", "uintmax_t", "int8_t", "uint8_t", "int16_t", "uint16_t",
                               "int32_t", "uint32_t", "int64_t", "uint64_t", "time_t", "clock_t", "off_t", "va_list"})
        this->addCName(name, NameKind::Type);
    }

    // A name of a scoped library that this one uses
    void addLibraryName(const std::string& name, const std::string& library, uint8_t kinds)
    {
      this->names[library + "::" + name] |= kinds;
      this->libraries.emplace(name, library);
    }

    // The names that an output file's text gives the library's other files; a function only declared is another library's
    // or missing
    void addNames(const std::string& text)
    {
      SymbolTable symbols;
      LexResult lexed = lex(text, symbols);
      ParsedFile parsed;
      parseOutputText(lexed, text, symbols, parsed);
      forEachPublicName(parsed.decls, symbols,
                        [&](const std::string& name, uint8_t kind, Decl* d)
                        {
                          if (d->kind != NodeKind::FunctionDecl || static_cast<FunctionDecl*>(d)->body)
                            this->declared[name] |= kind;
                        });
    }

    // An interface header, by its file's name: its macros, its output file's text, its TODO lines and its counts
    void addHeader(const std::string& file, const InterfaceHeaderMacros& macros, std::string& text, std::vector<std::string>& todos, Counts& counts)
    {
      this->headers.push_back({file, &macros, &text, &todos, &counts});
    }

    void write(Counts& total)
    {
      this->define();
      // The constants, strings and types first, of texts that name none of them, so that every macro's text may keep their
      // names
      std::map<const InterfaceMacro*, Written> objects;
      for (const Header& header : this->headers)
        for (const InterfaceHeaderMacros::Macro& m : header.macros->macros)
          if (m.defined && !m.macro.functionLike && this->writes(m.macro))
            objects.emplace(&m.macro, this->object(m.macro));
      for (const auto& [macro, written] : objects)
      {
        if (written.kinds)
          this->named[macro->name] = written.kinds;
        if (written.isText)
          this->texts.insert(macro->name);
      }
      for (const Header& header : this->headers)
        this->write(header, objects, total);
    }

  private:
    struct Header
    {
      std::string file;
      const InterfaceHeaderMacros* macros;
      std::string* text;
      std::vector<std::string>* todos;
      Counts* counts;
    };

    // What a macro is written as
    struct Written
    {
      std::string text;    // its declaration, empty for none
      std::string what;    // how the report counts it
      std::string why;     // why it has none
      uint8_t kinds = 0;   // what its name is then to the other macros' texts (NameKind), 0 where they expand it
      bool isText = false; // a string's literals
    };

    // What C's preprocessor has for the macros at the headers' end, where their users' code is
    void define()
    {
      for (const Header& header : this->headers)
        for (const auto& [macro, defined] : header.macros->macros)
        {
          if (!defined)
            continue;
          MacroExpansion::Definition definition{macro.functionLike, macro.params, macro.body, preprocessingTokens(macro.body)};
          auto [at, added] = this->definitions.emplace(macro.name, definition);
          if (!added && !(at->second == definition))
            this->otherwise.insert(macro.name);
          const InterfaceMacro*& writer = this->writers[macro.name];
          if (!writer || (macro.named && !writer->named))
            writer = &macro;
          if (macro.named)
            this->named[macro.name] = kindsIn(this->declared, macro.name) & NameKind::Type ? NameKind::Type : NameKind::Constant;
          if (macro.named && !macro.body.empty() && macro.body[0] == '"')
            this->texts.insert(macro.name);
        }
      std::set<std::string> own;
      for (const auto& [name, definition] : this->definitions)
        own.insert(name);
      for (const Header& header : this->headers)
        for (const auto& [name, macro] : header.macros->system)
        {
          if (own.count(name))
            continue;
          auto [at, added] = this->definitions.emplace(name, macro);
          if (added)
            at->second.tokens = preprocessingTokens(macro.text);
          else if (!(at->second == macro))
            this->otherwise.insert(name);
        }
    }

    static uint8_t kindsIn(const std::map<std::string, uint8_t>& names, const std::string& name)
    {
      auto found = names.find(name);
      return found == names.end() ? 0 : found->second;
    }

    // What a name as kpp spells it is in the interface's file: that of a macro which is written, the library's, C's or, with
    // its library before it, a used library's
    uint8_t kindsOf(const std::string& name) const
    {
      for (const auto* names : {&this->named, &this->declared, &this->names})
        if (const uint8_t kinds = kindsIn(*names, name))
          return this->otherwise.count(name) ? 0 : kinds;
      return 0;
    }

    // C's name as kpp spells it: a keyword of C++'s alone with a `_` after it, a used library's name qualified
    std::string kppName(const std::string& name) const
    {
      if (const uint32_t keyword = lookupKeyword(name); keyword != UINT32_MAX && cppOnlyKeyword(Kw(keyword)))
        return name + "_";
      auto library = this->libraries.find(name);
      return library == this->libraries.end() || kindsIn(this->named, name) || kindsIn(this->declared, name) ? name : library->second + "::" + name;
    }

    // C's own macros that the conversion writes in kpp's way (knownMacros)
    static const std::string* cSpelling(const std::string& name)
    {
      auto known = name == "NULL" || name == "errno" ? knownMacros.find(name) : knownMacros.end();
      return known == knownMacros.end() ? nullptr : &known->second;
    }

    // Whether this #define line is the one that gives the macro its name, of an interface's that has none yet
    bool writes(const InterfaceMacro& macro) const
    {
      return macro.open && this->writers.at(macro.name) == &macro && !this->otherwise.count(macro.name) && !kindsIn(this->declared, macro.name);
    }

    // The macro's use as a function's body has it, its arguments the function's parameters: expanded, but for the names that
    // the scope and C's headers have (kept: unless one of them is why it cannot be)
    std::vector<MacroToken> expanded(const std::string& name, const std::vector<std::string>* params, bool kept, std::string& why) const
    {
      MacroExpansion expansion(this->definitions,
                               [&](const std::string& macro)
                               {
                                 // (a function beside a macro of its name is what `(name)(...)` calls in C, too)
                                 if (this->definitions.at(macro).functionLike)
                                   return (kindsIn(this->declared, macro) & NameKind::Function) != 0;
                                 return this->otherwise.count(macro) || cSpelling(macro) || (kept && macro != name && this->kindsOf(this->kppName(macro)));
                               });
      std::vector<MacroToken> use = preprocessingTokens(name);
      if (params)
      {
        use.push_back({MacroToken::Kind::Other, "("});
        for (size_t k = 0; k < params->size(); ++k)
        {
          if (k > 0)
            use.push_back({MacroToken::Kind::Other, ","});
          use.push_back({MacroToken::Kind::Name, (*params)[k]});
          use.back().parameter = k;
        }
        use.push_back({MacroToken::Kind::Other, ")"});
      }
      std::vector<MacroToken> tokens = expansion.expanded(std::move(use));
      why = expansion.spelled ? "spells a constant's name out" : expansion.failure;
      for (MacroToken& token : tokens)
        this->writeInKpp(token);
      if (!tokens.empty())
        tokens.front().spaced = false;
      return tokens;
    }

    // The place of the macro's use, C's __FILE__ in the text, is what the function's caller gives it (callSites)
    void writeInKpp(MacroToken& token) const
    {
      static const std::map<std::string, std::string> sites = {
        {"__FILE__", "callerFile"}, {"__LINE__", "callerLine"}, {"__func__", "callerFunction"}, {"__FUNCTION__", "callerFunction"}};
      if (token.kind != MacroToken::Kind::Name)
        return;
      auto site = sites.find(token.text);
      const std::string* spelling = cSpelling(token.text);
      const std::string written = token.parameter != SIZE_MAX ? parameterName(token.text)
                                  : spelling                  ? *spelling
                                  : site != sites.end()       ? site->second
                                                              : this->kppName(token.text);
      if (written != token.text)
        token.written = written;
    }

    static std::string parameterName(const std::string& name)
    {
      const uint32_t keyword = lookupKeyword(name);
      return keyword != UINT32_MAX && cppOnlyKeyword(Kw(keyword)) ? name + "_" : name;
    }

    // Whether the text has words of declarations alone, linkage and attributes, which kpp needs none of
    static bool isOfDeclarations(const std::vector<MacroToken>& tokens)
    {
      static const std::set<std::string> words = {"extern", "static", "inline", "__inline", "__inline__", "__forceinline", "_Noreturn", "__extension__"};
      static const std::set<std::string> attributes = {"__attribute__", "__attribute", "__declspec"};
      for (size_t i = 0; i < tokens.size(); ++i)
        if (attributes.count(tokens[i].text))
          for (int depth = 0; ++i < tokens.size();)
          {
            depth += (tokens[i].text == "(") - (tokens[i].text == ")");
            if (depth == 0)
              break;
          }
        else if (!words.count(tokens[i].text) && !(i > 0 && tokens[i - 1].text == "extern" && tokens[i].kind == MacroToken::Kind::Literal))
          return false;
      return true;
    }

    MacroReader reader(const std::vector<MacroToken>& tokens) const
    {
      return MacroReader(tokens, [this](const std::string& name) { return this->kindsOf(name); });
    }

    // A macro called with arguments, as a function of the scope: each parameter a value of its argument's type (the argument
    // itself where the text writes it, or has its address, its size or a member of it), the text what it returns or does
    Written function(const std::string& name, const std::string& macro, const std::vector<std::string>& params) const
    {
      if (!params.empty() && params.back() == "...")
        return {"", "", "takes any number of arguments"};
      Written out;
      for (const bool kept : {true, false})
      {
        std::vector<MacroToken> tokens = this->expanded(macro, &params, kept, out.why);
        while (!tokens.empty() && tokens.back().text == ";")
          tokens.pop_back();
        if (!out.why.empty())
          continue;
        if (isOfDeclarations(tokens))
          return {"", noValue};
        const MacroReading reading = this->reader(tokens).read();
        out.why = reading.why;
        if (!out.why.empty())
          continue;
        const char* returned = !reading.noValue.empty() ? "void " : reading.object ? "auto& " : "auto ";
        const std::string text = macroText(tokens);
        out.text = templateOf(params.size()) + (reading.constant ? "constexpr " : "") + returned + name + "(" + parametersOf(params, reading, tokens) + ") { " +
                   (reading.noValue.empty() ? "return " : "") + text + (text.back() == '}' ? " }" : "; }");
        out.what = "C function-like macros of the interface written functions of the library's scope";
        return out;
      }
      return out;
    }

    static std::string templateOf(size_t parameters)
    {
      std::string out;
      for (size_t k = 1; k <= parameters; ++k)
        out += (k > 1 ? ", typename T" : "typename T") + std::to_string(k);
      return out.empty() ? out : "template<" + out + "> ";
    }

    static std::string parametersOf(const std::vector<std::string>& params, const MacroReading& reading, const std::vector<MacroToken>& tokens)
    {
      std::vector<std::string> parameters;
      for (size_t k = 0; k < params.size(); ++k)
        parameters.push_back((reading.used.count(k) ? "T" : "[[maybe_unused]] T") + std::to_string(k + 1) + (reading.objects.count(k) ? "&& " : " ") +
                             parameterName(params[k]));
      static const std::pair<const char*, const char*> callSites[] = {{"callerFile", "const char* callerFile = caller.file_name()"},
                                                                      {"callerLine", "int callerLine = caller.line()"},
                                                                      {"callerFunction", "const char* callerFunction = caller.function_name()"}};
      for (const auto& [site, parameter] : callSites)
        if (std::any_of(tokens.begin(), tokens.end(), [&](const MacroToken& t) { return t.written == site; }))
          parameters.push_back(parameter);
      std::string out;
      for (const std::string& parameter : parameters)
        out += (out.empty() ? "" : ", ") + parameter;
      return out;
    }

    // A macro without arguments as a name of the scope: a string, a constant, another name of a type or of a function
    Written object(const InterfaceMacro& macro) const
    {
      Written out;
      for (const bool kept : {true, false})
      {
        std::vector<MacroToken> tokens = this->expanded(macro.name, nullptr, kept, out.why);
        if (!out.why.empty())
          continue;
        if (isOfDeclarations(tokens))
          return {"", noValue};
        const std::string text = macroText(tokens);
        if (std::all_of(tokens.begin(), tokens.end(), [](const MacroToken& t) { return t.kind == MacroToken::Kind::Literal && t.text[0] == '"'; }))
          return {"const char " + macro.name + "[] = " + text + ";", "C string macros of the interface written constants of the library's scope", "",
                  NameKind::Constant, true};
        if (tokens.size() == 1 && tokens[0].kind == MacroToken::Kind::Name)
        {
          if (kept && this->texts.count(tokens[0].text))
            continue; // (the string itself, of whose size the literal is)
          const bool isFunction = this->kindsOf(tokens[0].spelling()) & NameKind::Function;
          if (auto function = this->definitions.find(tokens[0].text); !isFunction && function != this->definitions.end() && function->second.functionLike)
            return this->function(macro.name, function->first, function->second.params);
          if (isFunction)
            return {"const auto " + macro.name + " = " + text + ";", "C macros of the interface that name a function written constants of the library's scope"};
        }
        if (this->reader(tokens).readsAsType())
          return {"using " + macro.name + " = " + text + ";", "C type macros of the interface written aliases of the library's scope", "", NameKind::Type};
        const MacroReading reading = this->reader(tokens).read();
        out.why = !reading.why.empty() ? reading.why : !reading.noValue.empty() ? reading.noValue : reading.constant ? "" : "is a value of its use, no constant";
        if (out.why.empty())
          return {"const auto " + macro.name + " = " + text + ";", "C macro constants of the interface written constants of the library's scope", "",
                  NameKind::Constant};
      }
      return out;
    }

    void write(const Header& header, const std::map<const InterfaceMacro*, Written>& objects, Counts& total)
    {
      auto count = [&](const std::string& what)
      {
        header.counts->add(what);
        total.add(what);
      };
      std::vector<std::pair<size_t, std::string>> todos; // by the header's number of TODO lines before each
      for (const auto& [macro, defined] : header.macros->macros)
      {
        if (!macro.open)
          continue;
        Written written;
        if (defined && this->writes(macro))
        {
          written = macro.functionLike ? this->function(macro.name, macro.name, macro.params) : this->object(macro);
          if (written.text.empty() && !macro.functionLike)
            written = objects.at(&macro); // (which the other macros' texts may name)
        }
        else if (defined && this->otherwise.count(macro.name))
          written.why = "is another in another of the headers";
        else if (defined && kindsIn(this->declared, macro.name) & NameKind::Function)
          written.what = "C function-like macros of the interface beside its function of one name (the function stands)";
        else if (defined)
          written.what = "C macros of the interface whose name another declaration of it has";
        if (!written.why.empty())
        {
          written.what = "C macros of the interface not expressed in kpp";
          count("todo");
          todos.push_back({macro.todosBefore, std::to_string(macro.line) + ": macro of the library's interface not expressed in kpp, its users have no " +
                                                macro.name + ", as it " + written.why + ": #define " + macro.name + (macro.functionLike ? "(...) " : " ") + macro.body});
        }
        if (!written.what.empty())
          count(written.what);
        this->writeAt(header, macro, written.text);
      }
      for (size_t k = todos.size(); k-- > 0;)
        header.todos->insert(header.todos->begin() + todos[k].first, todos[k].second);
    }

    // A macro's declaration, or none, in the place of its mark in the header's text
    static void writeAt(const Header& header, const InterfaceMacro& macro, const std::string& declaration)
    {
      std::string& text = *header.text;
      const std::string id = header.file + ":@" + std::to_string(macro.offset);
      const std::string mark = "/*kpp:interface " + id + "*/";
      const size_t at = text.find(mark);
      if (at == std::string::npos)
        return;
      // (the mark's line is its own, but behind another macro's text that took the end of its line: OpenSSL's conf.h,
      // `DEFINE_LHASH_OF_INTERNAL(CONF_VALUE);` before a #define)
      const size_t lineStart = text.rfind('\n', at) + 1;
      const size_t indentEnd = text.find_first_not_of(" \t", lineStart);
      const std::string indent = text.substr(lineStart, indentEnd - lineStart);
      const size_t begin = indentEnd == at ? lineStart : at, end = at + mark.size() + (text[at + mark.size()] == '\n');
      std::string lines = indentEnd == at ? "" : "\n";
      auto addLine = [&](const std::string& line) { lines += line.empty() ? "" : indent + line + "\n"; };
      addLine(convertMarks ? "/*kpp:if " + id + "*/" : "");
      addLine(macro.functionLike || declaration.empty() ? macro.written : "");
      addLine(declaration);
      addLine(convertMarks ? "/*kpp:endif " + id + "*/" : "");
      text.replace(begin, end - begin, lines);
    }

    static constexpr const char* noValue = "C macros of the interface that are no value (guards, linkage words)";
    std::map<std::string, uint8_t> names;                          // C's names and, qualified, the used libraries'
    std::map<std::string, uint8_t> declared;                       // the library's own files'
    std::map<std::string, uint8_t> named;                          // the macros' that the headers' conversions and this pass write
    std::set<std::string> texts;                                   // those of them that are strings
    std::map<std::string, std::string> libraries;                  // a used library's name -> the library
    std::map<std::string, MacroExpansion::Definition> definitions;
    std::map<std::string, const InterfaceMacro*> writers;          // the one #define line that gives a macro its name
    std::set<std::string> otherwise;                               // the macros that two of the headers have otherwise
    std::vector<Header> headers;
  };
}
