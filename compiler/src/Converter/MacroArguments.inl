// MacroArguments.inl: the arguments a program gives a scoped library's macro that C's macro has otherwise than the
// function which the library's scope has for it (InterfaceMacros.inl; docs/design.md 16, "A function takes the value of
// each argument, once and before its body").
// Part of convert.cpp, included where it stands.

namespace
{
  // C's preprocessor puts an argument's text wherever the macro names it, a function takes its value, computed once and
  // before its body: `n++` counts once for each place in the one and once in the other, the `*` of `x * 2` takes b alone of
  // an argument `a + b`, and an argument may read what the macro's text before it, or another argument, has changed.
  class MacroArguments
  {
  public:
    bool empty() const { return this->functions.empty(); }

    // A library's macro, as the function template its interface has for it, with that file's tokens and text
    void add(const std::string& library, const FunctionDecl* f, const SymbolTable& symbols, const std::vector<Token>& tokens, const std::string& text)
    {
      std::vector<Parameter>& parameters = this->functions[library][std::string(symbols.name(f->name.last().symbol))];
      std::map<uint32_t, size_t> byName;
      for (Decl* p : f->params)
      {
        const auto* param = static_cast<ParamDecl*>(p);
        byName.emplace(param->name, parameters.size());
        parameters.push_back({std::string(symbols.name(param->name)), param->type->kind == NodeKind::RRefType});
      }
      const Body body(f->body, tokens, text);
      auto forEachParameter = [&](Node* part, const std::function<void(size_t, const Node*)>& each)
      {
        forEachNode(part,
                    [&](Node* n)
                    {
                      auto found = n->kind == NodeKind::NameExpr ? byName.find(static_cast<NameExpr*>(n)->name.last().symbol) : byName.end();
                      if (found != byName.end())
                        each(found->second, n);
                    });
      };
      forEachParameter(f->body,
                       [&](size_t k, const Node* name)
                       {
                         auto times = body.times.find(name);
                         auto binding = body.bindings.find(name);
                         parameters[k].evaluations += times == body.times.end() ? 1 : times->second;
                         parameters[k].binding = std::max(parameters[k].binding, binding == body.bindings.end() ? 0 : binding->second);
                       });
      for (const Body::Step& step : body.steps)
        forEachParameter(step.next,
                         [&](size_t k, const Node*)
                         {
                           Parameter& p = parameters[k];
                           p.callBefore = p.callBefore || holds(step.first, NodeKind::CallExpr);
                           forEachParameter(step.first,
                                            [&](size_t before, const Node* name)
                                            {
                                              if (before != k)
                                                (body.written.count(name) ? p.writtenBefore : p.readBefore).insert(before);
                                            });
                         });
    }

    // The calls of those functions in a program's converted text, by its declarations: what is wrong with one, an error, or
    // a line for review
    void check(Span<Decl*> decls, const SymbolTable& symbols, const std::vector<Token>& tokens, const std::string& text,
               const std::function<void(const std::string&, bool isError)>& report) const
    {
      forEachNode(decls,
                  [&](Node* n)
                  {
                    if (n->kind != NodeKind::CallExpr || static_cast<CallExpr*>(n)->callee->kind != NodeKind::NameExpr)
                      return;
                    const NameExpr* callee = static_cast<NameExpr*>(static_cast<CallExpr*>(n)->callee);
                    const std::vector<Parameter>* parameters = this->find(callee->name, symbols);
                    if (!parameters)
                      return;
                    std::vector<Argument> arguments;
                    for (Expr* e : static_cast<CallExpr*>(n)->args)
                      arguments.emplace_back(e);
                    for (size_t k = 0; k < arguments.size() && k < parameters->size(); ++k)
                      checkArgument(*parameters, arguments, k,
                                    [&](const std::string& what, bool isError) { report(callText(callee->token, tokens, text) + ": " + what, isError); });
                  });
    }

  private:
    struct Parameter
    {
      std::string name;
      bool isArgument = false;        // the argument itself, not its value (`T1&& x`)
      int evaluations = 0;            // more than one for any number of them
      int binding = 0;                // how tightly the argument's own operators have to bind to keep their operands
      std::set<size_t> writtenBefore; // the parameters that the macro writes before it reads this one
      std::set<size_t> readBefore;    // those that it reads before
      bool callBefore = false;        // it calls a function before
    };

    // What a call gives a macro
    struct Argument
    {
      Argument(Expr* e)
        : binding(bindingOf(e)), isName(nameOf(e) != nullptr), calls(holds(e, NodeKind::CallExpr))
      {
        std::set<const Node*> callees;
        forEachNode(e,
                    [&](Node* n)
                    {
                      if (n->kind == NodeKind::CallExpr)
                        callees.insert(static_cast<CallExpr*>(n)->callee);
                      else if (n->kind == NodeKind::NameExpr && !callees.count(n))
                        this->names.insert(static_cast<NameExpr*>(n)->name.last().symbol);
                      const Expr* object = changedBy(n);
                      this->changes = this->changes || object;
                      if (object && object->kind == NodeKind::NameExpr)
                        this->changed.insert(static_cast<const NameExpr*>(object)->name.last().symbol);
                    });
      }

      bool shares(const Argument& other) const { return intersect(this->names, other.names); }
      // Whether one of the two changes what the other names
      bool changesWith(const Argument& other) const { return intersect(this->changed, other.names) || intersect(this->names, other.changed); }

      int binding;
      bool isName; // a variable, or a member of one
      bool calls;
      bool changes = false;
      std::set<uint32_t> names;
      std::set<uint32_t> changed;

    private:
      static bool intersect(const std::set<uint32_t>& a, const std::set<uint32_t>& b)
      {
        return std::any_of(a.begin(), a.end(), [&](uint32_t name) { return b.count(name) != 0; });
      }

      static const Expr* nameOf(const Expr* e)
      {
        while (e->kind == NodeKind::ParenExpr || (e->kind == NodeKind::MemberExpr && static_cast<const MemberExpr*>(e)->op == P::Dot))
          e = e->kind == NodeKind::ParenExpr ? static_cast<const ParenExpr*>(e)->inner : static_cast<const MemberExpr*>(e)->base;
        return e->kind == NodeKind::NameExpr ? e : nullptr;
      }
    };

    static void checkArgument(const std::vector<Parameter>& parameters, const std::vector<Argument>& arguments, size_t k,
                              const std::function<void(const std::string&, bool isError)>& report)
    {
      const Parameter& p = parameters[k];
      const Argument& argument = arguments[k];
      const std::string notOnce = "C's macro does not evaluate its argument " + p.name + " exactly once, as the function does: ";
      const bool callsNotOnce = p.evaluations != 1 && argument.calls;
      if (p.evaluations != 1 && argument.changes)
        report(notOnce + "change the variable before or after the call", true);
      else if (callsNotOnce)
        report(notOnce + "is one call right here?", false);
      if (argument.binding < p.binding)
        report("in C's macro an operator beside its argument " + p.name + " takes a part of this one, in the function all of it: write what is " +
                 "meant in parentheses", true);
      if (p.isArgument && argument.isName)
        return; // (the function, too, has it as it is where it reads it)
      bool afterCall = false;
      for (size_t other = 0; other < std::min(arguments.size(), parameters.size()); ++other)
      {
        const bool shares = other != k && argument.shares(arguments[other]);
        if (p.writtenBefore.count(other) && shares)
          report("C's macro reads its argument " + p.name + " after it has written " + parameters[other].name +
                   ", which this one names, the function reads it before: give it a variable with the value that is meant", true);
        else if (p.readBefore.count(other) && argument.changesWith(arguments[other]))
          report("C's macro evaluates its argument " + parameters[other].name + " before " + p.name +
                   ", the function in any order: change the variable before or after the call", true);
        const bool calls = argument.calls || arguments[other].calls;
        afterCall = afterCall || (p.callBefore && (shares || argument.calls)) ||
                    (p.readBefore.count(other) && calls && (shares || argument.calls == arguments[other].calls));
      }
      if (afterCall && !callsNotOnce)
        report("C's macro evaluates its argument " + p.name + " after a call, the function may do so before it: is its value the same?", false);
    }

    static constexpr int anyNumber = 2;
    // How tightly operators bind: the comma 0, the ones between two operands up to multiplication's 12
    static constexpr int assignment = 1, conditional = 2, prefix = 13, primary = 14;

    // A macro's text, the function's body
    struct Body
    {
      Body(Stmt* body, const std::vector<Token>& tokens, const std::string& text)
        : tokens(tokens), text(text)
      {
        forEachNode(body, [&](Node* n) { this->read(n); });
      }

      // Two parts, the one of which it evaluates before the other
      struct Step
      {
        Node* first;
        Node* next;
      };

      std::map<const Node*, int> times;    // how often a part runs, of those that may not run once
      std::map<const Node*, int> bindings; // the operands', by their operators
      std::set<const Node*> written;       // the names of what it writes
      std::vector<Step> steps;

    private:
      void read(Node* n)
      {
        if (const Expr* object = changedBy(n))
          this->written.insert(object);
        if (n->kind == NodeKind::BlockStmt)
        {
          const Span<Stmt*> statements = static_cast<BlockStmt*>(n)->stmts;
          for (size_t i = 1; i < statements.size(); ++i)
            for (size_t k = 0; k < i; ++k)
              this->steps.push_back({statements[k], statements[i]});
        }
        else if (n->kind == NodeKind::IfStmt)
          this->branches(static_cast<IfStmt*>(n)->cond, static_cast<IfStmt*>(n)->then, static_cast<IfStmt*>(n)->else_);
        else if (n->kind == NodeKind::DoStmt)
          this->loop(n, static_cast<DoStmt*>(n)->cond, 1);
        else if (n->kind == NodeKind::WhileStmt)
          this->loop(n, static_cast<WhileStmt*>(n)->cond, 0);
        else if (n->kind == NodeKind::ForStmt)
          this->loop(n, static_cast<ForStmt*>(n)->cond, anyNumber);
        else if (n->kind == NodeKind::SizeofExpr)
          this->runs(static_cast<SizeofExpr*>(n)->operand, 0);
        else if (n->kind == NodeKind::ConditionalExpr)
        {
          auto* choice = static_cast<ConditionalExpr*>(n);
          this->branches(choice->cond, choice->then, choice->else_);
          this->bindings[choice->cond] = conditional + 1;
          this->bindings[choice->else_] = conditional;
        }
        else if (n->kind == NodeKind::BinaryExpr)
        {
          auto* binary = static_cast<BinaryExpr*>(n);
          const int binding = bindingOf(n);
          const P op = P(binary->op);
          if (op == P::AndAnd || op == P::OrOr)
            this->runs(binary->rhs, anyNumber);
          if (op == P::AndAnd || op == P::OrOr || op == P::Comma)
            this->steps.push_back({binary->lhs, binary->rhs});
          this->bindings[binary->lhs] = binding == assignment ? prefix : binding;
          this->bindings[binary->rhs] = binding == assignment ? binding : binding + 1;
        }
        else if (n->kind == NodeKind::UnaryExpr)
          this->bindings[static_cast<UnaryExpr*>(n)->operand] = bindingOf(n);
        else if (n->kind == NodeKind::CastExpr)
          this->bindings[static_cast<CastExpr*>(n)->operand] = prefix;
        else if (n->kind == NodeKind::MemberExpr)
          this->bindings[static_cast<MemberExpr*>(n)->base] = primary;
        else if (n->kind == NodeKind::IndexExpr)
          this->bindings[static_cast<IndexExpr*>(n)->base] = primary;
        else if (n->kind == NodeKind::CallExpr)
          this->bindings[static_cast<CallExpr*>(n)->callee] = primary;
      }

      void runs(Node* part, int count)
      {
        if (part && count != 1)
          forEachNode(part,
                      [&](Node* n)
                      {
                        int& times = this->times.emplace(n, 1).first->second;
                        times = std::min(times * count, anyNumber);
                      });
      }

      // (a number's value is known: OpenSSL's `(1 ? a : b)`, `if (0) f(x)`, `do { } while (0)`)
      std::optional<bool> valueOf(Node* condition) const
      {
        while (condition && condition->kind == NodeKind::ParenExpr)
          condition = static_cast<ParenExpr*>(condition)->inner;
        if (!condition || condition->kind != NodeKind::LiteralExpr || static_cast<LiteralExpr*>(condition)->literalKind != TokenKind::Number)
          return std::nullopt;
        const Token& number = this->tokens[condition->token];
        return !isZeroLiteral(std::string_view(this->text).substr(number.offset, number.length));
      }

      void branches(Node* condition, Node* then, Node* otherwise)
      {
        const std::optional<bool> value = this->valueOf(condition);
        this->runs(then, value ? int(*value) : anyNumber);
        this->runs(otherwise, value ? int(!*value) : anyNumber);
        this->steps.push_back({condition, then});
        if (otherwise)
          this->steps.push_back({condition, otherwise});
      }

      void loop(Node* n, Node* condition, int timesWithoutCondition)
      {
        const bool repeats = this->valueOf(condition) != false;
        this->runs(n, repeats ? anyNumber : timesWithoutCondition);
        if (repeats)
          this->steps.push_back({n, n}); // (its next round)
      }

      const std::vector<Token>& tokens;
      const std::string& text;
    };

    static int bindingOf(const Node* n)
    {
      if (n->kind == NodeKind::ConditionalExpr)
        return conditional;
      if (n->kind == NodeKind::CastExpr || n->kind == NodeKind::SizeofExpr)
        return prefix;
      if (n->kind == NodeKind::UnaryExpr)
        return static_cast<const UnaryExpr*>(n)->postfix ? primary : prefix;
      if (n->kind != NodeKind::BinaryExpr)
        return primary;
      switch (P(static_cast<const BinaryExpr*>(n)->op))
      {
        case P::Comma:
          return 0;
        case P::OrOr:
          return 3;
        case P::AndAnd:
          return 4;
        case P::Pipe:
          return 5;
        case P::Caret:
          return 6;
        case P::Amp:
          return 7;
        case P::EqEq:
        case P::NotEq:
          return 8;
        case P::Less:
        case P::Greater:
        case P::LessEq:
        case P::GreaterEq:
          return 9;
        case P::Shl:
        case P::Shr:
          return 10;
        case P::Plus:
        case P::Minus:
          return 11;
        case P::Star:
        case P::Slash:
        case P::Percent:
          return 12;
        default:
          return assignment;
      }
    }

    // What an assignment, `++` or `--` changes, by the name it starts from; nullptr for any other node
    static const Expr* changedBy(const Node* n)
    {
      const Expr* e = nullptr;
      if (n->kind == NodeKind::BinaryExpr && bindingOf(n) == assignment)
        e = static_cast<const BinaryExpr*>(n)->lhs;
      else if (n->kind == NodeKind::UnaryExpr && !static_cast<const UnaryExpr*>(n)->isKeyword)
        if (const P op = P(static_cast<const UnaryExpr*>(n)->op); op == P::PlusPlus || op == P::MinusMinus)
          e = static_cast<const UnaryExpr*>(n)->operand;
      for (const Expr* whole = nullptr; e != whole;)
      {
        whole = e;
        if (e->kind == NodeKind::ParenExpr)
          e = static_cast<const ParenExpr*>(e)->inner;
        else if (e->kind == NodeKind::MemberExpr)
          e = static_cast<const MemberExpr*>(e)->base;
        else if (e->kind == NodeKind::IndexExpr)
          e = static_cast<const IndexExpr*>(e)->base;
        else if (e->kind == NodeKind::UnaryExpr)
          e = static_cast<const UnaryExpr*>(e)->operand;
        else if (e->kind == NodeKind::CastExpr)
          e = static_cast<const CastExpr*>(e)->operand;
      }
      return e;
    }

    static bool holds(Node* part, NodeKind kind)
    {
      bool found = false;
      forEachNode(part, [&](Node* n) { found = found || n->kind == kind; });
      return found;
    }

    const std::vector<Parameter>* find(const QualifiedName& name, const SymbolTable& symbols) const
    {
      if (name.parts.size() != 2)
        return nullptr;
      auto library = this->functions.find(std::string(symbols.name(name.parts[0].symbol)));
      if (library == this->functions.end())
        return nullptr;
      auto function = library->second.find(std::string(symbols.name(name.parts[1].symbol)));
      return function == library->second.end() ? nullptr : &function->second;
    }

    // A call's text on one line, from its function's name to its closing parenthesis
    static std::string callText(uint32_t first, const std::vector<Token>& tokens, const std::string& text)
    {
      uint32_t last = first;
      for (int depth = 0; last + 1 < tokens.size(); ++last)
      {
        depth += tokens[last].is(P::LParen) - tokens[last].is(P::RParen);
        if (depth == 0 && tokens[last].is(P::RParen))
          break;
      }
      return collapsedSpaces(continuationsAsSpaces(text.substr(tokens[first].offset, tokens[last].offset + tokens[last].length - tokens[first].offset)));
    }

    std::map<std::string, std::map<std::string, std::vector<Parameter>>> functions; // by library and name
  };
}
