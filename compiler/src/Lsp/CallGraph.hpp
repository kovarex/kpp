#pragma once
// Part of kpp --lsp: lsp.cpp includes it where it was, after Server and before Queries, whose effects, callees, path, reach
// and graph walk with it: what one function's code calls, reads and writes, under the rules a query gives (docs/code-queries.md,
// "What can run").

// What an expression is known to be under the assumptions of a query.
struct Known
{
  enum Truth : uint8_t { Unknown, False, True }; // False: false, null, zero
  Truth truth = Unknown;
  Decl* enumerator = nullptr; // the enumerator it is, when it is known to be one

  bool any() const { return this->truth != Unknown || this->enumerator; }
  bool operator==(const Known& other) const { return this->truth == other.truth && this->enumerator == other.enumerator; }
  static Known of(bool b) { return {b ? True : False, nullptr}; }
  Known negated() const { return this->truth == Unknown ? Known{} : of(this->truth == False); }
};

// `--assume`: a chain of names (`CausalGroups::running->owner->platformPass`, the declarations it goes through, the last one
// a variable, a data member or a function called), and what it is taken to be. A chain that starts at a data member or a
// member function is that of any object.
struct Assumption
{
  std::string text;
  std::vector<Decl*> chain;
  Known value;
  bool differs = false; // `mode != Mode::Idle`: it is not the enumerator, whatever else
  size_t met = 0;       // how many expressions it decided
};

// What a walk over the calls takes into account.
struct WalkRules
{
  std::vector<Assumption> assumptions;
  Decl* as = nullptr;                                          // --as: the class of the object the function runs on
  std::vector<ClassDecl*> types;                               // --types: the classes of the objects there are
  std::vector<ClassDecl*> typesUnder;                          // --types-under: of calls on these classes' objects alone
  bool typed = false;
  bool lambdas = false;                                        // --lambdas: a lambda is a node of its own
  std::unordered_set<const Decl*> withoutLambdasTo;            // --without-lambdas-passed-to
  std::vector<std::pair<std::string, std::string>> instantiation; // --instantiation T=Inserter
  bool sites = false;                                          // each call and access, not a function's first alone

  bool prunes() const { return !this->assumptions.empty(); }
};

struct CallGraph
{
  // Where the object of a call or an access comes from: what the first name of its path is.
  enum class Root : uint8_t { None, This, Parameter, Local, Global, ThreadLocal, Result, Other };

  static const char* rootWord(Root r)
  {
    static const char* const words[] = {"", "this", "parameter", "local", "global", "thread_local", "result", "other"};
    return words[size_t(r)];
  }

  struct Path
  {
    Path() : root(Root::None) {}
    Path(std::string text, Root root) : text(std::move(text)), root(root) {}

    std::string text;
    Root root;
  };

  static constexpr uint32_t NO_LAMBDA = UINT32_MAX;

  // What is walked: a function's code, or a lambda's in it (the lambda's token), run on an object of class `as` (null: not
  // known), and one instance's copy of it (null: every instance's).
  struct Unit
  {
    Decl* function = nullptr;
    uint32_t lambda = NO_LAMBDA;
    Decl* as = nullptr;
    const FunctionDecl* code = nullptr;

    bool operator==(const Unit&) const = default;
  };

  struct UnitHash
  {
    size_t operator()(const Unit& u) const
    {
      size_t h = std::hash<const void*>()(u.function);
      for (size_t x : {size_t(u.lambda), std::hash<const void*>()(u.as), std::hash<const void*>()(u.code)})
        h = h * 1099511628211ull ^ (x + 0x9E3779B97F4A7C15ull + (h >> 7));
      return h;
    }
  };

  enum class How : uint8_t { Call, Operator, Construction, Conversion, Destruction, Lambda, Stored, Named };

  static const char* howWord(How h)
  {
    static const char* const words[] = {"call", "operator", "construction", "conversion", "destruction", "lambda", "stored", "named"};
    return words[size_t(h)];
  }

  struct Call
  {
    Unit unit; // what runs
    const ParsedFile* file = nullptr;
    uint32_t token = 0;
    How how = How::Call;
    Decl* overrides = nullptr;  // the virtual function called, when the unit is an override that call may run instead
    Decl* deletes = nullptr;    // the class whose pointer a delete was given, when the destructor is a derived class's
    Decl* receiver = nullptr;   // the static class of the object
    Path object;                // and its path
    std::string goes;           // a lambda: where it goes
  };

  struct Access
  {
    Decl* variable = nullptr;
    const ParsedFile* file = nullptr;
    uint32_t token = 0;
    bool write = false;
    Path path;
  };

  struct Unfollowed
  {
    const ParsedFile* file = nullptr;
    uint32_t token = 0;
    bool noType = false; // a virtual call that no object of the classes given can receive
  };

  struct Found
  {
    bool body = false;
    std::vector<Call> calls;
    std::vector<Access> accesses;
    std::vector<Unfollowed> unfollowed;
    size_t lambdasLeftOut = 0;
  };

  using Instance = GlobalScope::FunctionInstance;

  Server& server;
  const KeptProgram& program;
  GlobalScope& global;
  TypeTable& types;
  WalkRules rules;

  CallGraph(Server& server, const KeptProgram& program, WalkRules given = {})
    : server(server), program(program), global(*program.global), types(program.global->types()), rules(std::move(given))
  {
    this->global.forEachFunctionInstance([&](const Instance& i)
    {
      if (!i.source || i.source->kind != NodeKind::FunctionDecl)
        return;
      if (i.lambda)
      {
        if (i.source->file)
          this->lambdaCopies[{i.source->file, i.lambda->token}].push_back(i.lambda);
      }
      else if (i.body && i.body->body && hasTokens(i.body))
        this->instances[this->canonical(const_cast<Decl*>(i.source))].push_back(i);
    });
  }

  // A template's instances, by their arguments as printed: the resolver's table has them in the order of addresses, which
  // no answer shows.
  const std::vector<Instance>& instancesOf(Decl* function)
  {
    static const std::vector<Instance> none;
    auto found = this->instances.find(function);
    if (found == this->instances.end())
      return none;
    if (found->second.size() > 1 && this->ordered.insert(function).second)
    {
      std::vector<std::pair<std::string, Instance>> named;
      for (Instance& i : found->second)
        named.push_back({this->argumentsText(i), std::move(i)});
      std::stable_sort(named.begin(), named.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      found->second.clear();
      for (auto& [text, i] : named)
        found->second.push_back(std::move(i));
    }
    return found->second;
  }

  // `T = Inserter, N = 3`: an instance's arguments, its class's too.
  std::string argumentsText(const Instance& i)
  {
    std::vector<std::string> parts;
    for (const auto& [param, type] : i.args.pairs)
      parts.push_back(this->nameOf(param) + " = " + this->types.toString(type, this->program.symbols, true));
    std::sort(parts.begin(), parts.end());
    std::string out;
    for (const std::string& p : parts)
      out += (out.empty() ? "" : ", ") + p;
    return out;
  }

  static bool hasTokens(const Decl* d) { return d->file && d->file->tokens && !d->file->tokens->empty() && !d->file->path.empty() && d->file->path[0] != '<'; }

  Decl* canonical(Decl* d)
  {
    auto [it, fresh] = this->canonicals.emplace(d, nullptr);
    if (fresh)
    {
      Decl* one = this->server.canonical(this->global, d);
      this->canonicals[d] = one;
      return one;
    }
    return it->second;
  }

  std::string nameOf(const Decl* d) const { return declarationName(d, *this->program.symbols); }

  // ---- classes ----

  ClassDecl* definedClass(Decl* d)
  {
    if (!d)
      return nullptr;
    Decl* defined = this->global.definitionOf(d);
    d = defined ? defined : d;
    return d->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(d) : nullptr;
  }

  ClassDecl* classOf(const Ty* t)
  {
    while (t && (t->kind == TyKind::Array || t->isReference()))
      t = t->inner;
    if (!t || t->kind != TyKind::Class || t->isBraceList() || !t->decl)
      return nullptr;
    return this->definedClass(t->decl);
  }

  ClassDecl* ownerOf(Decl* function)
  {
    Decl* owner = this->global.owningClass(function);
    return owner ? this->definedClass(owner) : nullptr;
  }

  const std::vector<ClassDecl*>& derivedOf(ClassDecl* c)
  {
    auto [it, fresh] = this->derived.try_emplace(c);
    if (fresh)
      it->second = this->server.derivedOf(this->program, this->canonical(c));
    return it->second;
  }

  // Whether a class is another one or derives from it.
  bool isOrDerives(ClassDecl* c, ClassDecl* base)
  {
    if (!c || !base)
      return false;
    if (c == base)
      return true;
    std::unordered_set<ClassDecl*>& set = this->derivedSets[base];
    if (set.empty())
    {
      const std::vector<ClassDecl*>& list = this->derivedOf(base);
      set.insert(list.begin(), list.end());
      set.insert(base);
    }
    return set.count(c) != 0;
  }

  static bool isVirtual(const Decl* f) { return (f->flags & (DF_Virtual | DF_Override | DF_Pure)) != 0; }

  static bool isDestructor(const Decl* f) { return (f->flags & DF_Destructor) != 0; }

  // The function that a virtual call of f runs on an object whose class is c: the one c declares, else the nearest base's
  // that overrides it; null when c has none.
  Decl* finalOverrider(ClassDecl* c, FunctionDecl* f, int depth = 0)
  {
    if (!c || depth > 32)
      return nullptr;
    for (Decl* m : c->members)
      if (m->kind == NodeKind::FunctionDecl && !(m->flags & DF_Static) &&
          (this->canonical(m) == f || this->server.sameVirtualFunction(this->global, f, static_cast<FunctionDecl*>(m))))
        return this->canonical(m);
    ClassDecl* owner = this->ownerOf(f);
    for (const ClassDecl::Base& b : c->bases)
      if (ClassDecl* base = b.type && b.type->kind == NodeKind::NamedType ? this->definedClass(static_cast<NamedType*>(b.type)->resolved) : nullptr;
          base && this->isOrDerives(base, owner))
        if (Decl* found = this->finalOverrider(base, f, depth + 1))
          return found;
    return nullptr;
  }

  // Whether the classes given (--types) say which objects a call on one of static class c can receive.
  bool typesDecide(ClassDecl* c)
  {
    const std::vector<ClassDecl*>& under = this->rules.typesUnder;
    return this->rules.typed && (under.empty() || std::any_of(under.begin(), under.end(), [&](ClassDecl* base) { return this->isOrDerives(c, base); }));
  }

  // What a virtual call of f on an object of static class c can run: f, then the overrides of the classes derived from c.
  const std::vector<Decl*>& targetsOf(FunctionDecl* f, ClassDecl* c)
  {
    auto [it, fresh] = this->targets.try_emplace({f, c});
    if (!fresh)
      return it->second;
    std::vector<Decl*> found;
    auto add = [&](Decl* d)
    {
      if (d && std::find(found.begin(), found.end(), d) == found.end())
        found.push_back(d);
    };
    if (this->typesDecide(c))
    {
      for (ClassDecl* t : this->rules.types)
        if (this->isOrDerives(t, c))
          add(this->finalOverrider(t, f));
    }
    else
    {
      add(f);
      for (ClassDecl* x : this->derivedOf(c))
        for (Decl* m : x->members)
          if (m->kind == NodeKind::FunctionDecl && this->server.sameVirtualFunction(this->global, f, static_cast<FunctionDecl*>(m)))
            add(this->canonical(m));
    }
    return this->targets[{f, c}] = std::move(found);
  }

  // ---- code ----

  // A function's definition with its body, null when it has none here.
  FunctionDecl* bodyOf(Decl* function)
  {
    Decl* defined = this->global.definitionOf(function);
    if (!defined || !hasTokens(defined))
      defined = function;
    if (defined->kind != NodeKind::FunctionDecl || !static_cast<FunctionDecl*>(defined)->body || !hasTokens(defined))
      return nullptr;
    return static_cast<FunctionDecl*>(defined);
  }

  // A function's code: one instance's copy, every instance's of a template's, else the definition.
  std::vector<const FunctionDecl*> codesOf(Decl* function, const FunctionDecl* only)
  {
    if (only)
      return {only};
    std::vector<const FunctionDecl*> out;
    for (const Instance& i : this->instancesOf(function))
      out.push_back(i.body);
    if (out.empty())
      if (FunctionDecl* defined = this->bodyOf(function))
        out.push_back(defined);
    return out;
  }

  const Instance* instanceOf(Decl* function, const FunctionDecl* code)
  {
    for (const Instance& i : this->instancesOf(function))
      if (i.body == code)
        return &i;
    return nullptr;
  }

  // What is known of one body: which names are written, which locals keep their first value, and what cannot run.
  struct Code
  {
    WriteFinder writes;
    std::unordered_set<const Decl*> changed;                 // variables written after their declaration
    std::unordered_map<const Decl*, Expr*> ranges;           // a range for's variable and its range
    std::unordered_set<const Node*> dead;                    // what cannot run, each part's outermost node
    bool labels = false;                                     // it has a label: nothing in it is left out
    enum : uint8_t { New, Working, Done } state = New;
    Known result;                                            // what each return that can run gives, when they agree
    bool returns = true;                                     // whether a call of it can come back
  };

  Code& codeOf(const FunctionDecl* f)
  {
    std::unique_ptr<Code>& slot = this->codes[f];
    if (slot)
      return *slot;
    slot = std::make_unique<Code>();
    Code& code = *slot;
    code.writes.symbols = this->program.symbols;
    auto visit = [&](Node* n)
    {
      code.writes.visit(n);
      if (n->kind == NodeKind::LabelStmt)
        code.labels = true;
      else if (n->kind == NodeKind::RangeForStmt)
        code.ranges[static_cast<RangeForStmt*>(n)->var] = static_cast<RangeForStmt*>(n)->range;
    };
    forEachNode(const_cast<FunctionDecl*>(f), visit);
    if (!this->lambdaCopies.empty())
      forEachNode(const_cast<FunctionDecl*>(f), [&](Node* n)
      {
        if (n->kind == NodeKind::LambdaExpr)
          for (LambdaExpr* copy : this->copiesOf(f->file, static_cast<LambdaExpr*>(n)))
            forEachNode(copy, visit);
      });
    code.writes.finish();
    for (const Node* n : code.writes.written)
      if (n->kind == NodeKind::NameExpr)
        if (Decl* d = static_cast<const NameExpr*>(n)->resolved)
          code.changed.insert(d);
    return code;
  }

  std::vector<LambdaExpr*> copiesOf(const ParsedFile* file, const LambdaExpr* lambda)
  {
    auto found = this->lambdaCopies.find({file, lambda->token});
    if (found == this->lambdaCopies.end())
      return {};
    std::vector<LambdaExpr*> out;
    for (LambdaExpr* copy : found->second)
      if (copy != lambda)
        out.push_back(copy);
    return out;
  }

  // ---- what is known under the assumptions ----

  // The declarations an expression's names go through, from the first (`this` left out); false for one that is no chain of
  // names. A local that keeps its first value is that value.
  bool chainOf(Code& code, Expr* e, std::vector<Decl*>& out, int depth = 0)
  {
    if (!e || depth > 16)
      return false;
    switch (e->kind)
    {
      case NodeKind::ParenExpr: return this->chainOf(code, static_cast<ParenExpr*>(e)->inner, out, depth + 1);
      case NodeKind::HeldExpr: return this->chainOf(code, static_cast<HeldExpr*>(e)->holder->inner, out, depth + 1);
      case NodeKind::ThisExpr: return true;
      case NodeKind::UnaryExpr:
      {
        auto* u = static_cast<UnaryExpr*>(e);
        if (u->implicitThis || (!u->isKeyword && !u->postfix && u->call != OperatorCall::Function && (P(u->op) == P::Star || P(u->op) == P::Amp)))
          return this->chainOf(code, u->operand, out, depth + 1);
        return false;
      }
      case NodeKind::NameExpr:
      {
        Decl* d = static_cast<NameExpr*>(e)->resolved;
        if (!d || (d->kind != NodeKind::VariableDecl && d->kind != NodeKind::ParamDecl))
          return false;
        if (Expr* first = this->keptValue(code, d))
        {
          std::vector<Decl*> chain;
          if (this->chainOf(code, first, chain, depth + 1) && !chain.empty())
          {
            out.insert(out.end(), chain.begin(), chain.end());
            return true;
          }
        }
        out.push_back(this->canonical(d));
        return true;
      }
      case NodeKind::MemberExpr:
      {
        auto* m = static_cast<MemberExpr*>(e);
        if (!m->resolved || m->resolved->kind != NodeKind::VariableDecl)
          return false;
        if (!(m->resolved->flags & DF_Static) && !this->chainOf(code, m->base, out, depth + 1))
          out.clear(); // (of some object)
        else if (m->resolved->flags & DF_Static)
          out.clear();
        out.push_back(this->canonical(m->resolved));
        return true;
      }
      case NodeKind::CallExpr:
      {
        auto* c = static_cast<CallExpr*>(e);
        Expr* callee = unparenthesized(c->callee);
        Decl* f = callee ? resolvedOf(callee) : nullptr;
        if (!f || f->kind != NodeKind::FunctionDecl)
          return false;
        if (callee->kind != NodeKind::MemberExpr || (f->flags & DF_Static) || !this->chainOf(code, static_cast<MemberExpr*>(callee)->base, out, depth + 1))
          out.clear();
        out.push_back(this->canonical(f));
        return true;
      }
      default: return false;
    }
  }

  // A local's initializer, when nothing writes the local after it; null for any other variable.
  Expr* keptValue(Code& code, const Decl* d)
  {
    if (d->kind != NodeKind::VariableDecl || !isLocal(d) || (d->flags & DF_Static) || code.changed.count(d))
      return nullptr;
    auto* v = static_cast<const VariableDecl*>(d);
    return v->structuredBindings.empty() && !v->bracedInit ? v->init : nullptr;
  }

  // (a namespace's and a class's variables are no locals; a block's have the function as their parent)
  static bool isLocal(const Decl* d)
  {
    if (d->kind == NodeKind::ParamDecl)
      return true;
    if (!d->parent)
      return d->file && enclosingFunction(d->file->decls, d->token) != nullptr;
    if (d->parent->kind == NodeKind::ClassDecl)
      return false;
    if (d->parent->kind != NodeKind::NamespaceDecl)
      return true;
    return enclosingFunction(d->file->decls, d->token) != nullptr;
  }

  Known assumed(Code& code, Expr* e)
  {
    std::vector<Decl*> chain;
    if (!this->chainOf(code, e, chain) || chain.empty())
      return {};
    for (Assumption& a : this->rules.assumptions)
      if (!a.differs && a.chain.size() <= chain.size() && std::equal(a.chain.rbegin(), a.chain.rend(), chain.rbegin()))
      {
        ++a.met;
        return a.value;
      }
    return {};
  }

  // Whether an assumption says that an expression is not an enumerator.
  bool assumedOther(Code& code, Expr* e, Decl* enumerator)
  {
    std::vector<Decl*> chain;
    if (!this->chainOf(code, e, chain) || chain.empty())
      return false;
    for (Assumption& a : this->rules.assumptions)
      if (a.differs && a.value.enumerator == enumerator && a.chain.size() <= chain.size() && std::equal(a.chain.rbegin(), a.chain.rend(), chain.rbegin()))
      {
        ++a.met;
        return true;
      }
    return false;
  }

  Known known(Code& code, Node* n, int depth = 0)
  {
    if (!n || depth > 32)
      return {};
    switch (n->kind)
    {
      case NodeKind::DeclStmt:
      {
        // (`if (Group* group = current)`)
        Span<Decl*> decls = static_cast<DeclStmt*>(n)->decls;
        return decls.size() == 1 ? this->known(code, decls[0], depth + 1) : Known{};
      }
      case NodeKind::VariableDecl:
        return static_cast<VariableDecl*>(n)->structuredBindings.empty() ? this->known(code, static_cast<VariableDecl*>(n)->init, depth + 1) : Known{};
      case NodeKind::ParenExpr: return this->known(code, static_cast<ParenExpr*>(n)->inner, depth + 1);
      case NodeKind::HeldExpr: return this->known(code, static_cast<HeldExpr*>(n)->holder->inner, depth + 1);
      case NodeKind::LiteralExpr:
      {
        auto* l = static_cast<LiteralExpr*>(n);
        if (l->keyword == Kw::true_ || l->keyword == Kw::false_)
          return Known::of(l->keyword == Kw::true_);
        return l->keyword == Kw::nullptr_ ? Known::of(false) : Known{};
      }
      case NodeKind::NameExpr:
      case NodeKind::MemberExpr:
      {
        Decl* d = resolvedOf(n);
        if (!d)
          return {};
        if (d->kind == NodeKind::EnumeratorDecl)
          return {Known::Unknown, d};
        if (Known k = this->assumed(code, static_cast<Expr*>(n)); k.any())
          return k;
        if (Expr* first = this->keptValue(code, d))
          return this->known(code, first, depth + 1);
        return {};
      }
      case NodeKind::UnaryExpr:
      {
        auto* u = static_cast<UnaryExpr*>(n);
        if (u->implicitThis || u->isKeyword || u->call == OperatorCall::Function)
          return {};
        if (P(u->op) == P::Bang)
          return this->known(code, u->operand, depth + 1).negated();
        return P(u->op) == P::Amp && !u->postfix ? Known::of(true) : Known{};
      }
      case NodeKind::BinaryExpr:
      {
        auto* b = static_cast<BinaryExpr*>(n);
        if (b->isKeyword || b->call == OperatorCall::Function)
          return {};
        switch (P(b->op))
        {
          case P::AndAnd:
          {
            Known l = this->known(code, b->lhs, depth + 1), r = this->known(code, b->rhs, depth + 1);
            if (l.truth == Known::False || r.truth == Known::False)
              return Known::of(false);
            return l.truth == Known::True && r.truth == Known::True ? Known::of(true) : Known{};
          }
          case P::OrOr:
          {
            Known l = this->known(code, b->lhs, depth + 1), r = this->known(code, b->rhs, depth + 1);
            if (l.truth == Known::True || r.truth == Known::True)
              return Known::of(true);
            return l.truth == Known::False && r.truth == Known::False ? Known::of(false) : Known{};
          }
          case P::Assign: return this->known(code, b->rhs, depth + 1);
          case P::EqEq:
          case P::NotEq:
          {
            bool equal = P(b->op) == P::EqEq;
            Known l = this->known(code, b->lhs, depth + 1), r = this->known(code, b->rhs, depth + 1);
            if (l.enumerator && r.enumerator)
              return Known::of((l.enumerator == r.enumerator) == equal);
            if ((r.enumerator && this->assumedOther(code, b->lhs, r.enumerator)) || (l.enumerator && this->assumedOther(code, b->rhs, l.enumerator)))
              return Known::of(!equal);
            // (two that are set need not be equal: only a bool's two values are all there are)
            if (l.truth == Known::Unknown || r.truth == Known::Unknown)
              return {};
            if (l.truth == Known::False && r.truth == Known::False)
              return Known::of(equal);
            if (l.truth != r.truth)
              return Known::of(!equal);
            return this->isBool(b->lhs) && this->isBool(b->rhs) ? Known::of(equal) : Known{};
          }
          default: return {};
        }
      }
      case NodeKind::ConditionalExpr:
      {
        auto* c = static_cast<ConditionalExpr*>(n);
        Known cond = this->known(code, c->cond, depth + 1);
        if (cond.truth == Known::True)
          return c->then ? this->known(code, c->then, depth + 1) : cond;
        Known other = this->known(code, c->else_, depth + 1);
        if (cond.truth == Known::False)
          return other;
        return c->then && this->known(code, c->then, depth + 1) == other ? other : Known{};
      }
      case NodeKind::CastExpr: return this->known(code, static_cast<CastExpr*>(n)->operand, depth + 1);
      case NodeKind::NamedCastExpr:
        // (a dynamic_cast of what is set may give null)
        return static_cast<NamedCastExpr*>(n)->castKind == Kw::dynamic_cast_ ? Known{} : this->known(code, static_cast<NamedCastExpr*>(n)->operand, depth + 1);
      case NodeKind::FunctionalCastExpr:
      {
        auto* c = static_cast<FunctionalCastExpr*>(n);
        return c->args.size() == 1 && this->isBool(c) ? this->known(code, c->args[0], depth + 1) : Known{};
      }
      case NodeKind::CallExpr:
      {
        auto* c = static_cast<CallExpr*>(n);
        if (Known k = this->assumed(code, c); k.any())
          return k;
        Expr* callee = unparenthesized(c->callee);
        Decl* f = callee ? resolvedOf(callee) : nullptr;
        if (!f || f->kind != NodeKind::FunctionDecl)
          return {};
        f = this->canonical(f);
        return isVirtual(f) ? Known{} : this->resultOf(f);
      }
      default: return {};
    }
  }

  bool isBool(const Expr* e) const
  {
    const Ty* t = e ? e->ty : nullptr;
    if (t && t->isReference())
      t = t->inner;
    return t && t->kind == TyKind::Bool;
  }

  // What a function gives whatever its arguments are, when each of its instances agrees.
  Known resultOf(Decl* function)
  {
    if (!this->rules.prunes())
      return {};
    Known result;
    bool first = true;
    for (const FunctionDecl* f : this->codesOf(function, nullptr))
    {
      Code& code = this->reached(f);
      if (code.state != Code::Done || !(first || code.result == result))
        return {};
      result = code.result;
      first = false;
    }
    return first ? Known{} : result;
  }

  // Whether a call of a function can come back.
  bool comesBack(Decl* function)
  {
    if (function->attributes & ATTR_NoReturn)
      return false;
    if (isVirtual(function))
      return true;
    std::vector<const FunctionDecl*> codes = this->codesOf(function, nullptr);
    for (const FunctionDecl* f : codes)
      if (Code& code = this->reached(f); code.state != Code::Done || code.returns)
        return true;
    return codes.empty();
  }

  // A body with what cannot run in it found.
  Code& reached(const FunctionDecl* f)
  {
    Code& code = this->codeOf(f);
    if (code.state != Code::New || !this->rules.prunes())
      return code;
    if (++this->nested > 500)
    {
      --this->nested;
      return code; // (asked again when it is reached with fewer calls around it)
    }
    code.state = Code::Working;
    Flow flow{*this, code};
    for (Decl* p : f->params)
      if (p->kind == NodeKind::ParamDecl)
        flow.expr(static_cast<ParamDecl*>(p)->defaultValue);
    for (const FunctionDecl::CtorInit& init : f->ctorInits)
      for (Expr* e : init.args)
        flow.expr(e);
    bool ends = flow.stmt(f->body);
    if (code.labels)
      code.dead.clear(), flow.result = {}, ends = true;
    code.result = !ends && flow.anyReturn && flow.agree ? flow.result : Known{};
    code.returns = ends || flow.anyReturn;
    code.state = Code::Done;
    --this->nested;
    return code;
  }

  // The branch of an `if constexpr` a walk took, for every element of the loops around it.
  static Known takenBranch(const IfStmt* i) { return i->constexprSeen == 1 ? Known::of(true) : i->constexprSeen == 2 ? Known::of(false) : Known{}; }

  // One pass over a body in the order it runs: what no execution reaches under the assumptions goes into Code::dead.
  struct Flow
  {
    CallGraph& g;
    Code& code;
    Known result;
    bool anyReturn = false, agree = true;
    bool breaks = false; // a break of the innermost loop or switch can run
    bool falls = false;  // a fallthrough can run

    void kill(Node* n)
    {
      if (n)
        this->code.dead.insert(n);
    }

    void children(Node* n, std::vector<Node*>& out)
    {
      forEachNodeExcept(n, [&](Node* x) { if (x != n) out.push_back(x); }, [&](Node* x) { return x != n; });
    }

    // Whether what follows the expression can run.
    bool expr(Node* n)
    {
      if (!n)
        return true;
      switch (n->kind)
      {
        case NodeKind::BinaryExpr:
        {
          auto* b = static_cast<BinaryExpr*>(n);
          if (b->isKeyword || b->call == OperatorCall::Function || (P(b->op) != P::AndAnd && P(b->op) != P::OrOr))
            break;
          if (!this->expr(b->lhs))
          {
            this->kill(b->rhs);
            return false;
          }
          Known l = this->g.known(this->code, b->lhs);
          if (l.truth == (P(b->op) == P::AndAnd ? Known::False : Known::True))
          {
            this->kill(b->rhs);
            return true;
          }
          bool after = this->expr(b->rhs);
          return l.truth == Known::Unknown || after;
        }
        case NodeKind::ConditionalExpr:
        {
          auto* c = static_cast<ConditionalExpr*>(n);
          if (!this->expr(c->cond))
          {
            this->kill(c->then);
            this->kill(c->else_);
            return false;
          }
          Known k = this->g.known(this->code, c->cond);
          if (k.truth == Known::True)
          {
            this->kill(c->else_);
            return this->expr(c->then);
          }
          if (k.truth == Known::False)
          {
            this->kill(c->then);
            return this->expr(c->else_);
          }
          bool a = this->expr(c->then), b = this->expr(c->else_);
          return a || b;
        }
        case NodeKind::LambdaExpr:
        {
          auto* l = static_cast<LambdaExpr*>(n);
          for (const LambdaCapture& c : l->captures)
            this->expr(c.init);
          Flow inner{this->g, this->code};
          inner.stmt(l->body);
          return true;
        }
        case NodeKind::ThrowExpr:
          this->expr(static_cast<ThrowExpr*>(n)->operand);
          return false;
        case NodeKind::SizeofExpr:
        case NodeKind::NoexceptExpr:
        case NodeKind::RequiresExpr:
          return true;
        default: break;
      }
      std::vector<Node*> parts;
      this->children(n, parts);
      bool goesOn = true;
      for (Node* p : parts)
        goesOn = this->part(p) && goesOn;
      if (n->kind == NodeKind::CallExpr && goesOn)
      {
        Expr* callee = unparenthesized(static_cast<CallExpr*>(n)->callee);
        Decl* f = callee ? resolvedOf(callee) : nullptr;
        if (f && f->kind == NodeKind::FunctionDecl && !this->g.comesBack(this->g.canonical(f)))
          return false;
      }
      return goesOn;
    }

    // A part of an expression, a statement or a declaration that is none of those with a rule of their own.
    bool part(Node* n)
    {
      if (n->kind <= NodeKind::PackType)
        return true;
      if (isDeclarationNode(n))
        return n->kind == NodeKind::VariableDecl ? this->expr(static_cast<VariableDecl*>(n)->init) : true;
      return n->kind <= NodeKind::MacroStmt ? this->stmt(static_cast<Stmt*>(n)) : this->expr(n);
    }

    // The statements of a block; from the first that cannot run on, none does.
    bool block(Span<Stmt*> stmts)
    {
      bool runs = true;
      for (Stmt* s : stmts)
        if (!runs)
          this->kill(s);
        else
          runs = this->stmt(s);
      return runs;
    }

    bool stmt(Stmt* s)
    {
      if (!s)
        return true;
      switch (s->kind)
      {
        case NodeKind::BlockStmt: return this->block(static_cast<BlockStmt*>(s)->stmts);
        case NodeKind::ExprStmt: return this->expr(static_cast<ExprStmt*>(s)->expr);
        case NodeKind::DeclStmt:
        {
          bool runs = true;
          for (Decl* d : static_cast<DeclStmt*>(s)->decls)
            runs = this->part(d) && runs;
          return runs;
        }
        case NodeKind::IfStmt:
        {
          auto* i = static_cast<IfStmt*>(s);
          if (!this->stmt(i->init) || (i->cond && !this->part(i->cond)))
          {
            this->kill(i->then);
            this->kill(i->else_);
            return false;
          }
          Known k = this->g.known(this->code, i->cond);
          if (i->ifConsteval)
            k = Known::of(i->ifConsteval == 2); // (`if consteval`: its first branch is no part of the program)
          else if (i->isConstexpr)
            k = takenBranch(i);
          if (k.truth == Known::True)
          {
            this->kill(i->else_);
            return this->stmt(i->then);
          }
          if (k.truth == Known::False)
          {
            this->kill(i->then);
            return this->stmt(i->else_);
          }
          bool a = this->stmt(i->then), b = this->stmt(i->else_);
          return a || b;
        }
        case NodeKind::AssertStmt:
        {
          auto* a = static_cast<AssertStmt*>(s);
          Expr* cond = a->cond;
          Known k = this->g.known(this->code, cond);
          // (`cond || message(...)`: the message is made only when it fails)
          if (a->hasMessage && cond && cond->kind == NodeKind::BinaryExpr)
            k = this->g.known(this->code, static_cast<BinaryExpr*>(cond)->lhs);
          this->expr(cond);
          return a->testKind == 1 || k.truth != Known::False;
        }
        case NodeKind::ForStmt:
        {
          auto* f = static_cast<ForStmt*>(s);
          if (!this->stmt(f->init) || (f->cond && !this->part(f->cond)))
          {
            this->kill(f->step);
            this->kill(f->body);
            return false;
          }
          Known k = f->cond ? this->g.known(this->code, f->cond) : Known::of(true);
          if (k.truth == Known::False)
          {
            this->kill(f->step);
            this->kill(f->body);
            return true;
          }
          bool left = this->loop(f->body);
          this->expr(f->step);
          return left || k.truth != Known::True;
        }
        case NodeKind::WhileStmt:
        {
          auto* w = static_cast<WhileStmt*>(s);
          if (!this->part(w->cond))
          {
            this->kill(w->body);
            return false;
          }
          Known k = this->g.known(this->code, w->cond);
          if (k.truth == Known::False)
          {
            this->kill(w->body);
            return true;
          }
          bool left = this->loop(w->body);
          return left || k.truth != Known::True;
        }
        case NodeKind::DoStmt:
        {
          auto* d = static_cast<DoStmt*>(s);
          bool left = this->loop(d->body);
          this->expr(d->cond);
          return left || this->g.known(this->code, d->cond).truth != Known::True;
        }
        case NodeKind::RangeForStmt:
        {
          auto* r = static_cast<RangeForStmt*>(s);
          if (!this->expr(r->range))
          {
            this->kill(r->body);
            return false;
          }
          this->loop(r->body);
          return true;
        }
        case NodeKind::ForConstexprStmt:
          return true; // (one body for each element: what one element's leaves out is another's)
        case NodeKind::SwitchStmt: return this->switched(static_cast<SwitchStmt*>(s));
        case NodeKind::ReturnStmt:
        {
          auto* r = static_cast<ReturnStmt*>(s);
          if (!this->expr(r->value))
            return false;
          Known k = this->g.known(this->code, r->value);
          this->agree = this->agree && (!this->anyReturn || k == this->result);
          this->result = k;
          this->anyReturn = true;
          return false;
        }
        case NodeKind::BreakStmt: this->breaks = true; return false;
        case NodeKind::ContinueStmt: return false;
        case NodeKind::GotoStmt: return false;
        case NodeKind::FallthroughStmt: this->falls = true; return false;
        case NodeKind::TryStmt:
        {
          auto* t = static_cast<TryStmt*>(s);
          bool runs = this->stmt(t->body);
          for (const TryStmt::Handler& h : t->handlers)
            runs = this->stmt(h.body) || runs;
          return runs;
        }
        default: return true;
      }
    }

    // A loop's body: whether a break leaves it.
    bool loop(Stmt* body)
    {
      bool around = std::exchange(this->breaks, false);
      this->stmt(body);
      return std::exchange(this->breaks, around);
    }

    static bool hasLabel(Stmt* s)
    {
      bool found = false;
      forEachNodeExcept(s, [&](Node* n) { found = found || n->kind == NodeKind::CaseStmt || n->kind == NodeKind::DefaultStmt; },
                        [](Node* n) { return n->kind == NodeKind::SwitchStmt || n->kind == NodeKind::LambdaExpr || n->kind == NodeKind::ClassDecl; });
      return found;
    }

    bool switched(SwitchStmt* s)
    {
      if (!this->stmt(s->init) || (s->cond && !this->part(s->cond)))
      {
        this->kill(s->body);
        return false;
      }
      if (!s->body || s->body->kind != NodeKind::BlockStmt)
        return true;
      Span<Stmt*> stmts = static_cast<BlockStmt*>(s->body)->stmts;
      for (Stmt* x : stmts)
        if (x->kind != NodeKind::CaseStmt && x->kind != NodeKind::DefaultStmt && hasLabel(x))
          return true; // (a label inside a statement: nothing is left out)
      Known k = this->g.known(this->code, s->cond);
      Expr* cond = s->cond && s->cond->kind >= NodeKind::NameExpr ? static_cast<Expr*>(s->cond) : nullptr;
      auto taken = [&](Expr* value) -> Known
      {
        Decl* d = value ? resolvedOf(unparenthesized(value)) : nullptr;
        if (!d || d->kind != NodeKind::EnumeratorDecl)
          return {};
        if (k.enumerator)
          return Known::of(d == k.enumerator);
        return cond && this->g.assumedOther(this->code, cond, d) ? Known::of(false) : Known{};
      };
      auto takenCase = [&](CaseStmt* c) -> Known
      {
        if (c->rangeEnd)
          return {};
        Known all = taken(c->value);
        for (Expr* v : c->moreValues)
        {
          Known one = taken(v);
          all = all.truth == Known::True || one.truth == Known::True ? Known::of(true) : all.truth == Known::False && one.truth == Known::False ? all : Known{};
        }
        return all;
      };
      bool matched = false, hasDefault = false, named = false;
      for (Stmt* x : stmts)
        if (x->kind == NodeKind::CaseStmt)
          matched = matched || takenCase(static_cast<CaseStmt*>(x)).truth == Known::True, named = true;
        else if (x->kind == NodeKind::DefaultStmt)
          hasDefault = true;
      bool around = std::exchange(this->breaks, false), fell = std::exchange(this->falls, false);
      bool runs = false, ended = false;
      for (Stmt* x : stmts)
      {
        if (x->kind == NodeKind::CaseStmt || x->kind == NodeKind::DefaultStmt)
        {
          bool label = x->kind == NodeKind::DefaultStmt ? !matched : takenCase(static_cast<CaseStmt*>(x)).truth != Known::False;
          ended = ended || (runs && !s->cRules);
          runs = label || (runs && s->cRules) || std::exchange(this->falls, false);
          continue;
        }
        if (runs)
          runs = this->stmt(x);
        else
          this->kill(x);
      }
      ended = ended || runs || std::exchange(this->breaks, around);
      this->falls = fell;
      return ended || !named || (!hasDefault && !matched);
    }
  };

  // ---- paths ----

  const Ty* typeIn(Decl* d, const TemplateArgs* args)
  {
    const Ty* t = this->global.typeOfDecl(d);
    return args && !args->empty() && (!t || !t->isKnown() || this->types.isDependent(t)) ? this->global.typeOfDeclIn(d, *args) : t;
  }

  static const Ty* strippedOf(const Ty* t)
  {
    while (t && t->isReference())
      t = t->inner;
    return t;
  }

  // An expression's path from what it starts at: `this.fluidBox.segment->buffer`. A local reference or pointer that keeps
  // what it was given is that, a range for's variable an element of its range (`[]`).
  Path pathOf(Code& code, Expr* e, int depth = 0)
  {
    if (!e || depth > 24)
      return {"?", Root::Other};
    auto after = [](Path p, const std::string& more)
    {
      if (p.text.size() + more.size() < 240)
        p.text += more;
      else if (!p.text.ends_with("..."))
        p.text += "...";
      return p;
    };
    switch (e->kind)
    {
      case NodeKind::ParenExpr: return this->pathOf(code, static_cast<ParenExpr*>(e)->inner, depth + 1);
      case NodeKind::HeldExpr: return this->pathOf(code, static_cast<HeldExpr*>(e)->holder->inner, depth + 1);
      case NodeKind::ThisExpr: return {"this", Root::This};
      case NodeKind::UnaryExpr:
      {
        auto* u = static_cast<UnaryExpr*>(e);
        if (u->implicitThis || (!u->isKeyword && (P(u->op) == P::Star || P(u->op) == P::Amp || P(u->op) == P::PlusPlus || P(u->op) == P::MinusMinus)))
          return this->pathOf(code, u->operand, depth + 1);
        return {"?", Root::Other};
      }
      case NodeKind::NameExpr:
      {
        Decl* d = static_cast<NameExpr*>(e)->resolved;
        if (!d)
          return {"?", Root::Other};
        std::string name = this->nameOf(d);
        if (d->kind == NodeKind::ParamDecl)
          return {name, Root::Parameter};
        if (d->kind != NodeKind::VariableDecl)
          return {name, Root::Other};
        if (isLocal(d))
        {
          if (d->flags & DF_ThreadLocal)
            return {name, Root::ThreadLocal};
          if (d->flags & DF_Static)
            return {name, Root::Global};
          const Ty* t = this->global.typeOfDecl(d);
          bool refers = t && (t->isReference() || t->kind == TyKind::Pointer);
          if (auto range = code.ranges.find(d); range != code.ranges.end() && refers)
            return after(this->pathOf(code, range->second, depth + 1), "[]");
          auto* v = static_cast<VariableDecl*>(d);
          if (refers && v->init && v->structuredBindings.empty() && (t->isReference() || !code.changed.count(d)) &&
              v->init->kind != NodeKind::BraceInitExpr && v->init->kind != NodeKind::NewExpr)
            if (Path p = this->pathOf(code, v->init, depth + 1); p.root != Root::Other)
              return p;
          return {name, Root::Local};
        }
        return this->pathOfVariable(d);
      }
      case NodeKind::MemberExpr:
      {
        auto* m = static_cast<MemberExpr*>(e);
        if (!m->resolved)
          return {"?", Root::Other};
        if (m->resolved->flags & DF_Static)
          return this->pathOfVariable(m->resolved);
        return after(this->pathOf(code, m->base, depth + 1), (m->op == P::Dot ? "." : "->") + this->nameOf(m->resolved));
      }
      case NodeKind::IndexExpr: return after(this->pathOf(code, static_cast<IndexExpr*>(e)->base, depth + 1), "[]");
      case NodeKind::CastExpr: return this->pathOf(code, static_cast<CastExpr*>(e)->operand, depth + 1);
      case NodeKind::NamedCastExpr: return this->pathOf(code, static_cast<NamedCastExpr*>(e)->operand, depth + 1);
      case NodeKind::NewExpr: return {"new", Root::Local};
      case NodeKind::ConditionalExpr:
      {
        auto* c = static_cast<ConditionalExpr*>(e);
        Path a = this->pathOf(code, c->then ? c->then : c->cond, depth + 1), b = this->pathOf(code, c->else_, depth + 1);
        return a.text == b.text ? a : Path{"(" + a.text + " or " + b.text + ")", a.root == b.root ? a.root : Root::Other};
      }
      case NodeKind::CallExpr:
      {
        auto* c = static_cast<CallExpr*>(e);
        Expr* callee = unparenthesized(c->callee);
        Decl* f = callee ? resolvedOf(callee) : nullptr;
        if (!f)
          return {"?", Root::Other};
        if (f->kind == NodeKind::FunctionDecl && c->args.size() == 1 && code.writes.isStd(static_cast<FunctionDecl*>(f), "move"))
          return this->pathOf(code, c->args[0], depth + 1);
        if (callee->kind == NodeKind::MemberExpr && !(f->flags & DF_Static))
          return after(this->pathOf(code, static_cast<MemberExpr*>(callee)->base, depth + 1),
                       (static_cast<MemberExpr*>(callee)->op == P::Dot ? "." : "->") + this->nameOf(f) + "()");
        return {this->server.qualifiedNameShown(this->program, f) + "()", Root::Result};
      }
      default: return {"?", Root::Other};
    }
  }

  Path pathOfVariable(Decl* d)
  {
    return {this->server.qualifiedNameShown(this->program, d), (d->flags & DF_ThreadLocal) ? Root::ThreadLocal : Root::Global};
  }

  // ---- places ----

  // The token of the last part of the name a node uses (addUse's), else the node's own.
  static uint32_t nameTokenOf(const ParsedFile* f, Node* n)
  {
    const std::vector<Token>& tokens = *f->tokens;
    uint32_t t = UINT32_MAX;
    if (n->kind == NodeKind::MemberExpr)
    {
      auto* m = static_cast<MemberExpr*>(n);
      uint32_t after = m->token;
      if (m->base)
        forEachNode(m->base, [&](Node* b) { after = std::max(after, b->token); });
      t = nameToken(tokens, m->member, after + 1, after + 64);
    }
    else if (n->kind == NodeKind::NameExpr)
      t = nameToken(tokens, static_cast<NameExpr*>(n)->name, n->token, n->token + 64);
    return t == UINT32_MAX ? std::min<uint32_t>(n->token, uint32_t(tokens.size() - 1)) : t;
  }

  // The tokens a node and what is under it are written with, first and last.
  static std::pair<uint32_t, uint32_t> extentOf(const ParsedFile* f, Node* root)
  {
    uint32_t low = UINT32_MAX, high = 0;
    forEachNode(root, [&](Node* n)
    {
      low = std::min(low, n->token);
      high = std::max(high, n->token);
      if (n->kind == NodeKind::BlockStmt)
        high = std::max(high, static_cast<BlockStmt*>(n)->endToken);
      else if (n->kind == NodeKind::NameExpr || n->kind == NodeKind::MemberExpr)
        high = std::max(high, nameTokenOf(f, n));
      else if (n->kind == NodeKind::NamedType)
      {
        if (uint32_t t = nameToken(*f->tokens, static_cast<NamedType*>(n)->name, n->token, n->token + 64); t != UINT32_MAX)
          high = std::max(high, t);
      }
      else if (n->kind == NodeKind::VariableDecl)
        if (uint32_t t = declarationNameToken(static_cast<Decl*>(n)); t != UINT32_MAX)
          high = std::max(high, t);
    });
    return {low, high};
  }

  // ---- lambdas ----

  // The lambda an expression is, through parentheses, casts to a function type and std::move.
  LambdaExpr* lambdaOf(Code& code, Expr* e)
  {
    for (int depth = 0; e && depth < 8; ++depth)
      switch (e->kind)
      {
        case NodeKind::LambdaExpr: return static_cast<LambdaExpr*>(e);
        case NodeKind::ParenExpr: e = static_cast<ParenExpr*>(e)->inner; break;
        case NodeKind::CastExpr: e = static_cast<CastExpr*>(e)->operand; break;
        case NodeKind::NamedCastExpr: e = static_cast<NamedCastExpr*>(e)->operand; break;
        case NodeKind::FunctionalCastExpr:
          if (static_cast<FunctionalCastExpr*>(e)->args.size() != 1)
            return nullptr;
          e = static_cast<FunctionalCastExpr*>(e)->args[0];
          break;
        case NodeKind::CallExpr:
        {
          auto* c = static_cast<CallExpr*>(e);
          Expr* callee = unparenthesized(c->callee);
          Decl* f = callee ? resolvedOf(callee) : nullptr;
          if (c->args.size() != 1 || !f || f->kind != NodeKind::FunctionDecl || !code.writes.isStd(static_cast<FunctionDecl*>(f), "move"))
            return nullptr;
          e = c->args[0];
          break;
        }
        default: return nullptr;
      }
    return nullptr;
  }

  // Whether a type is one a call goes through without naming a function: a function pointer, a member function pointer or a
  // std::Function.
  bool isFunctionValue(const Ty* t)
  {
    for (int depth = 0; t && depth < 8 && (t->kind == TyKind::LRef || t->kind == TyKind::RRef || t->kind == TyKind::Pointer); ++depth)
    {
      if (t->kind == TyKind::Pointer && t->inner && t->inner->kind == TyKind::Function)
        return true;
      t = t->inner;
    }
    if (!t)
      return false;
    return t->kind == TyKind::Function || t->kind == TyKind::MemberPointer ||
           (t->kind == TyKind::Class && t->decl && t->decl->file && t->decl->file->isLibrary &&
            this->startsQualified(t->decl, "std::Function", this->functionClasses));
  }

  bool isUniquePointer(Decl* c) { return c->file && c->file->isLibrary && this->startsQualified(c, "std::UniquePtr", this->uniquePointers); }

  bool startsQualified(Decl* d, const char* name, std::unordered_map<const Decl*, bool>& asked)
  {
    auto [it, fresh] = asked.emplace(d, false);
    if (fresh)
      it->second = this->server.qualifiedNameShown(this->program, d).starts_with(name);
    return it->second;
  }

  // What stands for a declaration in every copy of it: its place.
  using Place = std::pair<const ParsedFile*, uint32_t>;
  struct PlaceHash
  {
    size_t operator()(const Place& p) const { return std::hash<const void*>()(p.first) * 31 + p.second; }
  };
  static Place placeOf(const Decl* d) { return {d->file, d->token}; }

  // A lambda or a function whose value the program puts into a variable.
  struct Stored
  {
    const ParsedFile* file = nullptr;
    uint32_t lambda = NO_LAMBDA; // the lambda's token, else
    Decl* function = nullptr;    // the function named
  };

  // Which variables' function values go where: a lambda given to a parameter, the parameter to a data member, a list of
  // functions to a range for's variable. One pass over the program, made when the first call through a value asks.
  void knowStores()
  {
    if (this->storesKnown)
      return;
    this->storesKnown = true;
    std::vector<std::pair<const ParsedFile*, std::vector<Node*>>> parts;
    std::unordered_map<const ParsedFile*, size_t> at;
    for (const ParsedFile* f : this->program.files)
      if (f->tokens)
      {
        at[f] = parts.size();
        parts.push_back({f, {}});
      }
    this->global.forEachInstanceCopy([&](Node* copy, const Decl*, const ParsedFile& f)
    {
      if (auto found = at.find(&f); found != at.end())
        parts[found->second].second.push_back(copy);
    });
    struct Edges
    {
      std::vector<std::pair<Place, Place>> between; // to, from
      std::vector<std::pair<Place, Stored>> values;
    };
    std::vector<Edges> found(parts.size());
    std::atomic<size_t> next{0};
    std::vector<std::thread> threads;
    for (unsigned t = 0; t < std::max(1u, std::thread::hardware_concurrency()); ++t)
      threads.emplace_back([&]
      {
        for (size_t i; (i = next++) < parts.size();)
        {
          const ParsedFile* file = parts[i].first;
          Edges& edges = found[i];
          auto visit = [&](Node* n) { this->storesAt(file, n, edges.between, edges.values); };
          forEachNode(file->decls, visit);
          for (Node* copy : parts[i].second)
            forEachNode(copy, visit);
        }
      });
    for (std::thread& t : threads)
      t.join();
    for (Edges& e : found)
    {
      for (auto& [to, from] : e.between)
        this->storesFrom[to].push_back(from);
      for (auto& [to, value] : e.values)
        this->storedIn[to].push_back(value);
    }
  }

  // Whether a type is a function's value or holds one (`std::Vector<std::Function<void()>>`).
  bool holdsFunction(const Ty* t, int depth = 0) const
  {
    if (!t || depth > 6)
      return false;
    switch (t->kind)
    {
      case TyKind::Function:
      case TyKind::MemberPointer: return true;
      case TyKind::Pointer:
      case TyKind::LRef:
      case TyKind::RRef:
      case TyKind::Array: return holdsFunction(t->inner, depth + 1);
      case TyKind::Class:
        // (std::Function is an alias of the library's FunctionImpl)
        if (t->decl && t->decl->file && t->decl->file->isLibrary && this->nameOf(t->decl).starts_with("Function"))
          return true;
        for (const Ty* a : t->args)
          if (holdsFunction(a, depth + 1))
            return true;
        return t->decl && t->decl->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(t->decl)->isClosure;
      default: return false;
    }
  }

  // The variable an expression's value is or is in, else the lambda or function it is.
  static void valueOf(const ParsedFile* file, Expr* e, const std::function<void(Decl*)>& variable, const std::function<void(Stored)>& value, int depth = 0)
  {
    if (!e || depth > 12)
      return;
    auto again = [&](Expr* x) { valueOf(file, x, variable, value, depth + 1); };
    switch (e->kind)
    {
      case NodeKind::LambdaExpr: value({file, e->token, nullptr}); return;
      case NodeKind::NameExpr:
      case NodeKind::MemberExpr:
        if (Decl* d = resolvedOf(e); d && (d->kind == NodeKind::VariableDecl || d->kind == NodeKind::ParamDecl))
          variable(d);
        else if (d && d->kind == NodeKind::FunctionDecl)
          value({nullptr, NO_LAMBDA, d});
        return;
      case NodeKind::ParenExpr: return again(static_cast<ParenExpr*>(e)->inner);
      case NodeKind::HeldExpr: return again(static_cast<HeldExpr*>(e)->holder->inner);
      case NodeKind::CastExpr: return again(static_cast<CastExpr*>(e)->operand);
      case NodeKind::NamedCastExpr: return again(static_cast<NamedCastExpr*>(e)->operand);
      case NodeKind::IndexExpr: return again(static_cast<IndexExpr*>(e)->base);
      case NodeKind::UnaryExpr: return again(static_cast<UnaryExpr*>(e)->operand);
      case NodeKind::ConditionalExpr:
        again(static_cast<ConditionalExpr*>(e)->then);
        return again(static_cast<ConditionalExpr*>(e)->else_);
      case NodeKind::FunctionalCastExpr:
        if (static_cast<FunctionalCastExpr*>(e)->args.size() == 1)
          again(static_cast<FunctionalCastExpr*>(e)->args[0]);
        return;
      case NodeKind::CallExpr:
      {
        // (std::move, std::forward, and what a list gives of its elements: `callbacks.back()`)
        auto* c = static_cast<CallExpr*>(e);
        Expr* callee = unparenthesized(c->callee);
        Decl* f = callee ? resolvedOf(callee) : nullptr;
        if (!f || f->kind != NodeKind::FunctionDecl)
          return;
        if (callee->kind == NodeKind::MemberExpr && c->args.size() == 0)
          return again(static_cast<MemberExpr*>(callee)->base);
        if (c->args.size() == 1 && f->parent && f->parent->kind == NodeKind::NamespaceDecl)
          again(c->args[0]);
        return;
      }
      default: return;
    }
  }

  void storesAt(const ParsedFile* file, Node* n, std::vector<std::pair<Place, Place>>& between, std::vector<std::pair<Place, Stored>>& values)
  {
    auto flows = [&](Expr* from, Decl* to)
    {
      if (!from || !to || (!holdsFunction(from->ty) && from->kind != NodeKind::LambdaExpr))
        return;
      valueOf(file, from, [&](Decl* d) { if (placeOf(d) != placeOf(to)) between.push_back({placeOf(to), placeOf(d)}); },
              [&](Stored s) { values.push_back({placeOf(to), s}); });
    };
    auto into = [&](Expr* from, Expr* to) { valueOf(file, to, [&](Decl* d) { flows(from, d); }, [](Stored) {}); };
    switch (n->kind)
    {
      case NodeKind::VariableDecl: return flows(static_cast<VariableDecl*>(n)->init, static_cast<Decl*>(n));
      case NodeKind::RangeForStmt: return flows(static_cast<RangeForStmt*>(n)->range, static_cast<RangeForStmt*>(n)->var);
      case NodeKind::BinaryExpr:
        if (auto* b = static_cast<BinaryExpr*>(n); !b->isKeyword && P(b->op) == P::Assign)
          into(b->rhs, b->lhs);
        return;
      case NodeKind::FunctionDecl:
      {
        auto* f = static_cast<FunctionDecl*>(n);
        if (f->ctorInits.empty())
          return;
        for (const FunctionDecl::CtorInit& init : f->ctorInits)
          if (init.args.size() == 1 && !init.member.empty())
            for (Decl* c = f->parent; c && c->kind == NodeKind::ClassDecl; c = nullptr)
              for (Decl* m : static_cast<ClassDecl*>(c)->members)
                if (m->kind == NodeKind::VariableDecl && symbolOf(m) == init.member.last().symbol)
                  flows(init.args[0], m);
        return;
      }
      case NodeKind::FunctionalCastExpr:
      {
        // (a struct built member by member: `Action{lambda}`)
        auto* c = static_cast<FunctionalCastExpr*>(n);
        const Ty* t = strippedOf(c->ty);
        if (!t || t->kind != TyKind::Class || !t->decl || t->decl->kind != NodeKind::ClassDecl)
          return;
        size_t k = 0;
        for (Decl* m : static_cast<ClassDecl*>(t->decl)->members)
          if (m->kind == NodeKind::VariableDecl && !(m->flags & DF_Static) && k < c->args.size())
            flows(c->args[k++], m);
        return;
      }
      case NodeKind::CallExpr:
      {
        auto* c = static_cast<CallExpr*>(n);
        Expr* callee = unparenthesized(c->callee);
        Decl* d = callee ? resolvedOf(callee) : nullptr;
        if (!d || d->kind != NodeKind::FunctionDecl)
          return;
        auto* f = static_cast<FunctionDecl*>(d);
        bool library = f->file && f->file->isLibrary;
        for (size_t i = 0; i < c->args.size(); ++i)
        {
          if (i < f->params.size())
            flows(c->args[i], f->params[i]);
          // (a list that takes it: `callbacks.push_back(callback)`)
          if (library && callee->kind == NodeKind::MemberExpr)
            into(c->args[i], static_cast<MemberExpr*>(callee)->base);
        }
        return;
      }
      default: return;
    }
  }

  // The lambdas and functions the program puts into a variable, through any number of others, by place.
  std::vector<Stored> valuesIn(const Decl* variable)
  {
    this->knowStores();
    std::vector<Stored> out;
    std::unordered_set<Place, PlaceHash> seen{placeOf(variable)};
    std::vector<Place> pending{placeOf(variable)};
    while (!pending.empty())
    {
      Place at = pending.back();
      pending.pop_back();
      if (auto found = this->storedIn.find(at); found != this->storedIn.end())
        for (const Stored& s : found->second)
          if (std::none_of(out.begin(), out.end(), [&](const Stored& o) { return o.file == s.file && o.lambda == s.lambda && o.function == s.function; }))
            out.push_back(s);
      if (auto found = this->storesFrom.find(at); found != this->storesFrom.end())
        for (const Place& p : found->second)
          if (seen.insert(p).second)
            pending.push_back(p);
    }
    auto key = [](const Stored& s)
    {
      const ParsedFile* f = s.function ? s.function->file : s.file;
      return std::make_tuple(f ? f->index : 0u, s.function ? s.function->token : s.lambda);
    };
    std::sort(out.begin(), out.end(), [&](const Stored& a, const Stored& b) { return key(a) < key(b); });
    return out;
  }

  // ---- one unit ----

  // What the reference a function returns is to: the data members and globals its returns name.
  const std::vector<Decl*>& returnedVariables(Decl* function, int depth = 0)
  {
    auto [it, fresh] = this->returned.try_emplace(function);
    if (!fresh || depth > 6)
      return it->second;
    std::vector<Decl*> out;
    auto add = [&](Decl* d)
    {
      d = this->canonical(d);
      if (!isLocal(d) && std::find(out.begin(), out.end(), d) == out.end())
        out.push_back(d);
    };
    std::function<void(Expr*)> value = [&](Expr* e)
    {
      for (int k = 0; e && k < 32; ++k)
        switch (e->kind)
        {
          case NodeKind::ParenExpr: e = static_cast<ParenExpr*>(e)->inner; break;
          case NodeKind::NameExpr:
            if (Decl* d = static_cast<NameExpr*>(e)->resolved; d && d->kind == NodeKind::VariableDecl)
              add(d);
            return;
          case NodeKind::MemberExpr:
          {
            auto* m = static_cast<MemberExpr*>(e);
            if (m->resolved && m->resolved->kind == NodeKind::VariableDecl)
              add(m->resolved);
            if (m->op != P::Dot)
              return;
            e = m->base;
            break;
          }
          case NodeKind::IndexExpr:
          {
            const Ty* t = strippedOf(static_cast<IndexExpr*>(e)->base ? static_cast<IndexExpr*>(e)->base->ty : nullptr);
            if (!t || t->kind == TyKind::Pointer)
              return;
            e = static_cast<IndexExpr*>(e)->base;
            break;
          }
          case NodeKind::ConditionalExpr:
            value(static_cast<ConditionalExpr*>(e)->then);
            e = static_cast<ConditionalExpr*>(e)->else_;
            break;
          case NodeKind::CallExpr:
          {
            Expr* callee = unparenthesized(static_cast<CallExpr*>(e)->callee);
            if (Decl* f = callee ? resolvedOf(callee) : nullptr; f && f->kind == NodeKind::FunctionDecl && isMutableReference(static_cast<FunctionDecl*>(f)->returnType))
              for (Decl* d : std::vector<Decl*>(this->returnedVariables(this->canonical(f), depth + 1)))
                add(d);
            return;
          }
          default: return;
        }
    };
    for (const FunctionDecl* f : this->codesOf(function, nullptr))
      forEachNodeExcept(f->body, [&](Node* n) { if (n->kind == NodeKind::ReturnStmt) value(static_cast<ReturnStmt*>(n)->value); },
                        [](Node* n) { return n->kind == NodeKind::LambdaExpr || n->kind == NodeKind::ClassDecl; });
    return this->returned[function] = std::move(out);
  }

  // One body's walk: a unit's code, one instance's.
  struct Reader
  {
    CallGraph& g;
    const Unit& unit;
    const FunctionDecl* f;
    Code& code;
    Found& out;
    const TemplateArgs* args = nullptr;
    const Ty* thisType = nullptr;
    ClassDecl* owner = nullptr;
    Decl* as = nullptr; // the class of `this`'s object, when known
    std::unordered_map<const Node*, CallExpr*> callees;
    std::unordered_map<const Node*, std::string> goes;
    std::unordered_set<const Node*> leftOut;
    std::unordered_set<const Node*> returnedValues;
    // The types whose destructor is listed, and the classes a delete's derived ones are; at each place where sites are asked.
    std::set<std::pair<const void*, uint32_t>> destroyed;
    std::vector<std::pair<uint32_t, uint32_t>> notHere; // the tokens of what is not this unit's code
    std::vector<Call> destructions;

    bool here(uint32_t token) const
    {
      return std::none_of(this->notHere.begin(), this->notHere.end(), [&](const auto& r) { return r.first <= token && token <= r.second; });
    }

    // (the address of a constant table is taken to read it)
    bool isConstant(Decl* d)
    {
      const Ty* t = (d->flags & (DF_Constexpr | DF_Mutable)) == 0 ? this->g.global.typeOfDecl(d) : nullptr;
      return (d->flags & DF_Constexpr) || (t && t->isConst && (d->flags & DF_Static));
    }

    static bool isThis(const Expr* e)
    {
      while (e && (e->kind == NodeKind::ParenExpr || (e->kind == NodeKind::UnaryExpr && static_cast<const UnaryExpr*>(e)->implicitThis)))
        e = e->kind == NodeKind::ParenExpr ? static_cast<const ParenExpr*>(e)->inner : static_cast<const UnaryExpr*>(e)->operand;
      return e && e->kind == NodeKind::ThisExpr;
    }

    // The base of a class (t: its instance, null of a class that is no template) that is an instance of another, as the
    // bases between them name it: `std::UniquePtr<Entity>`.
    const Ty* baseDeclaring(ClassDecl* c, const Ty* t, ClassDecl* declaring, int depth = 0)
    {
      TemplateArgs own = this->argumentsOf(t, c);
      if (depth > 12 || (own.empty() && !instanceParamsOf(c).empty()))
        return nullptr;
      for (const ClassDecl::Base& b : c->bases)
        if (const Ty* type = !b.type ? nullptr : own.empty() ? this->g.global.typeOfAst(b.type, c) : this->g.global.typeOfAstIn(b.type, c, own))
          if (ClassDecl* base = this->g.classOf(type))
          {
            if (base == declaring)
              return type;
            if (const Ty* further = this->baseDeclaring(base, type, declaring, depth + 1))
              return further;
          }
      return nullptr;
    }

    // The template arguments a function takes from its arguments' types, by its parameters' order, null where not known.
    // classArgs: those of the class it is a member of.
    std::vector<const Ty*> deduced(Decl* function, const std::vector<const Ty*>& types, TemplateArgs classArgs)
    {
      std::vector<const Ty*> out;
      if (function->templateParams.empty())
        return out;
      this->g.global.deduceArgs(static_cast<FunctionDecl*>(function), types, classArgs);
      for (Decl* p : function->templateParams)
      {
        auto found = std::find_if(classArgs.pairs.begin(), classArgs.pairs.end(), [&](const auto& pair) { return pair.first == p; });
        out.push_back(found == classArgs.pairs.end() || !found->second || found->second->kind == TyKind::Pack || !found->second->isKnown() ? nullptr : found->second);
      }
      return out;
    }

    // The same of an operator's function, from its operands: an object's own is no argument of a member's.
    std::vector<const Ty*> deducedFrom(Decl* function, std::initializer_list<Expr*> operands, Expr* object)
    {
      if (function->templateParams.empty())
        return {};
      std::vector<const Ty*> types;
      for (Expr* e : operands)
      {
        if (!e || !e->ty || !e->ty->isKnown() || e->ty->kind == TyKind::Pack || this->g.types.isDependent(e->ty))
          return {};
        types.push_back(argumentType(e, e->ty, this->g.types));
      }
      TemplateArgs classArgs;
      if (ClassDecl* declaring = object ? this->g.ownerOf(function) : nullptr)
        if (const Ty* t = strippedOf(object->ty))
          if (ClassDecl* c = this->g.classOf(t))
            if (const Ty* type = c == declaring ? t : this->baseDeclaring(c, t, declaring))
              classArgs = this->argumentsOf(type, declaring);
      return this->deduced(function, types, std::move(classArgs));
    }

    // The instances of a template a call can run: the one its arguments and its object's class say, else every one (null).
    // given: the template's arguments by its parameters' order, null where they are not known.
    std::vector<const FunctionDecl*> instancesFor(Decl* callee, const std::vector<const Ty*>& given, const Ty* object, bool onThis)
    {
      const std::vector<Instance>& list = this->g.instancesOf(callee);
      if (list.empty())
        return {nullptr};
      if (list.size() == 1)
        return {list[0].body};
      std::vector<const FunctionDecl*> out;
      const Ty* wanted = onThis ? this->thisType : object;
      auto plain = [&](const Ty* t)
      {
        t = strippedOf(t);
        if (t && t->kind == TyKind::Pointer)
          t = t->inner;
        return t ? this->g.types.unqualified(t) : nullptr;
      };
      const Ty* cls = plain(wanted);
      if (ClassDecl* declaring = this->g.ownerOf(callee); declaring && !(callee->flags & DF_Static))
        if (ClassDecl* c = onThis ? this->owner : this->g.classOf(cls); c && c != declaring)
        {
          const Ty* base = this->baseDeclaring(c, cls, declaring);
          if (!base && cls && cls->kind == TyKind::Class && !cls->args.empty()) // (an owning pointer's object: `box->grow()` of a Box^)
            if (ClassDecl* pointee = this->g.classOf(cls->args[0]))
              base = pointee == declaring ? cls->args[0] : this->baseDeclaring(pointee, cls->args[0], declaring);
          cls = base ? plain(base) : cls;
        }
      Span<Decl*> params = callee->templateParams;
      if (FunctionDecl* defined = params.empty() ? nullptr : this->g.bodyOf(callee))
        params = defined->templateParams.size() == params.size() && !list.empty() &&
                     std::any_of(list[0].args.pairs.begin(), list[0].args.pairs.end(), [&](const auto& p) { return p.first == defined->templateParams[0]; })
                   ? defined->templateParams
                   : params;
      bool byArguments = std::any_of(given.begin(), given.end(), [](const Ty* t) { return t != nullptr; });
      bool byClass = std::any_of(list.begin(), list.end(), [&](const Instance& i) { return cls && plain(i.thisType) == cls; });
      if (!byArguments && !byClass)
        return {nullptr};
      for (const Instance& i : list)
      {
        if (byClass && plain(i.thisType) != cls)
          continue;
        bool fits = true;
        if (byArguments)
          for (size_t k = 0; k < params.size() && k < given.size(); ++k)
            for (const auto& [param, type] : i.args.pairs)
              if (given[k] && param == params[k] && type != given[k])
                fits = false;
        if (fits)
          out.push_back(i.body);
      }
      if (out.empty() || out.size() == list.size())
        return {nullptr};
      return out;
    }

    void add(Decl* callee, uint32_t token, How how, CallExpr* call = nullptr, const Path& object = {}, Decl* receiver = nullptr, const Ty* objectType = nullptr,
             Decl* overrides = nullptr, Decl* deletes = nullptr, bool sameObject = false, const ParsedFile* file = nullptr, std::vector<const Ty*> given = {})
    {
      if (!callee || callee->kind != NodeKind::FunctionDecl)
        return;
      callee = this->g.canonical(callee);
      if (call && !callee->templateParams.empty())
        given.assign(call->templateArgs, call->templateArgs + std::min<size_t>(callee->templateParams.size(), std::size(call->templateArgs)));
      bool onObject = sameObject && !(callee->flags & DF_Static) && this->as;
      for (const FunctionDecl* instance : this->instancesFor(callee, given, objectType, sameObject))
        (how == How::Destruction ? this->destructions : this->out.calls)
          .push_back({Unit{callee, NO_LAMBDA, onObject ? this->as : nullptr, instance}, file ? file : this->f->file, token, how, overrides, deletes, receiver, object, {}});
    }

    // The template arguments a name is written with (`&This::callInPlace<F>`), as this instance has them.
    std::vector<const Ty*> writtenArguments(const QualifiedName& name)
    {
      std::vector<const Ty*> out;
      if (!name.empty())
        for (Node* a : name.last().templateArgs)
        {
          const Ty* t = a && a->kind <= NodeKind::PackType && this->args ? this->g.global.typeOfAstIn(static_cast<Type*>(a), const_cast<FunctionDecl*>(this->f), *this->args) : nullptr;
          out.push_back(t && t->isKnown() && t->kind != TyKind::Pack && !this->g.types.isDependent(t) ? t : nullptr);
        }
      return out;
    }

    // A call of a member function or a free one: what it runs, by what is known of its object.
    void called(Decl* function, uint32_t token, How how, CallExpr* call, Expr* object, bool qualified, bool implicitThis, const std::vector<const Ty*>& given = {})
    {
      auto* f = static_cast<FunctionDecl*>(this->g.canonical(function));
      ClassDecl* declaring = this->g.ownerOf(f);
      if (!declaring || (f->flags & DF_Static))
      {
        // (one of the class instance's own, `This::make()`)
        this->add(f, token, how, call, {}, nullptr, declaring && declaring == this->owner ? this->thisType : nullptr, nullptr, nullptr, false, nullptr, given);
        return;
      }
      bool sameObject = object ? isThis(object) : implicitThis;
      Path path = !this->g.wantsPaths ? Path{} : object ? this->g.pathOf(this->code, object) : implicitThis ? Path{"this", Root::This} : Path{};
      const Ty* type = object ? strippedOf(object->ty) : nullptr;
      if (type && type->kind == TyKind::Pointer)
        type = type->inner;
      ClassDecl* c = sameObject ? this->owner : this->g.classOf(type);
      if (!this->g.isOrDerives(c, declaring))
      {
        // (an owning pointer's object: `box->grow()` of a Box^)
        ClassDecl* pointee = type && type->kind == TyKind::Class && type->args.size() >= 1 ? this->g.classOf(type->args[0]) : nullptr;
        c = this->g.isOrDerives(pointee, declaring) ? pointee : declaring;
      }
      Decl* receiver = c;
      if (qualified || !isVirtual(f))
      {
        this->add(f, token, how, call, path, receiver, type, nullptr, nullptr, sameObject, nullptr, given);
        return;
      }
      if (sameObject && this->as)
      {
        Decl* one = this->g.finalOverrider(static_cast<ClassDecl*>(this->as), f);
        one = one ? one : f;
        this->add(one, token, how, call, path, receiver, type, one == f ? nullptr : f, nullptr, true);
        return;
      }
      std::vector<Decl*> targets = this->g.targetsOf(f, c);
      if (targets.empty())
        this->out.unfollowed.push_back({this->f->file, token, true});
      for (Decl* t : targets)
        this->add(t, token, how, call, path, receiver, type, t == f ? nullptr : f, nullptr, sameObject);
    }

    // ---- destructors ----

    const TemplateArgs argumentsOf(const Ty* t, ClassDecl* c)
    {
      TemplateArgs out;
      Span<Decl*> params = instanceParamsOf(c);
      if (t && params.size() == t->args.size())
        for (size_t i = 0; i < params.size(); ++i)
          out.pairs.push_back({params[i], t->args[i]});
      return out;
    }

    // The destructors that destroying an object of a class runs first: the one it writes, else (it writes none) those of its
    // data members and bases. A std::UniquePtr's (a `T^`'s) also what deleting its object runs.
    void destroys(const Ty* t, uint32_t token, int depth = 0, Decl* deletes = nullptr)
    {
      while (t && t->kind == TyKind::Array)
        t = t->inner;
      ClassDecl* c = t && !t->isReference() ? this->g.classOf(t) : nullptr;
      if (!c || depth > 16 || !this->destroyed.insert({this->g.types.unqualified(t), this->g.rules.sites ? token : 0u}).second)
        return;
      if (!t->args.empty() && t->args[0] && this->g.isUniquePointer(c))
        this->deletes(t->args[0], token, depth + 1);
      for (Decl* m : c->members)
        if (m->kind == NodeKind::FunctionDecl && isDestructor(m) && !(m->flags & DF_Default)) // (`= default`: as if it wrote none)
        {
          this->add(m, token, How::Destruction, nullptr, {}, c, t, nullptr, deletes);
          return;
        }
      this->destroysMembers(c, t, token, depth, deletes);
    }

    void destroysMembers(ClassDecl* c, const Ty* t, uint32_t token, int depth, Decl* deletes = nullptr)
    {
      TemplateArgs own = this->argumentsOf(t, c);
      if (own.empty() && !instanceParamsOf(c).empty())
        return; // (a template's members have their types in its instances)
      for (Decl* m : c->members)
        if (m->kind == NodeKind::VariableDecl && !(m->flags & DF_Static))
          this->destroys(this->g.typeIn(m, &own), token, depth + 1, deletes);
      for (const ClassDecl::Base& b : c->bases)
        if (b.type)
          this->destroys(own.empty() ? this->g.global.typeOfAst(b.type, c) : this->g.global.typeOfAstIn(b.type, c, own), token, depth + 1, deletes);
    }

    bool isPolymorphic(ClassDecl* c)
    {
      std::vector<ClassDecl*> chain;
      this->g.server.classesOf(this->g.global, c, chain);
      for (ClassDecl* x : chain)
        for (Decl* m : x->members)
          if (m->kind == NodeKind::FunctionDecl && isVirtual(m))
            return true;
      return false;
    }

    // `delete p` of a pointer to t: its class's destructors, and, where they are virtual, those of the classes derived from
    // it, any of which the object may be.
    void deletes(const Ty* t, uint32_t token, int depth = 0)
    {
      ClassDecl* c = this->g.classOf(t);
      if (!c)
        return;
      bool polymorphic = this->isPolymorphic(c), decided = polymorphic && this->g.typesDecide(c);
      if (!decided)
        this->destroys(t, token, depth);
      if (!polymorphic)
        return;
      for (ClassDecl* x : decided ? this->g.rules.types : this->g.derivedOf(c))
        if (!decided || this->g.isOrDerives(x, c))
          if (this->destroyed.insert({x, this->g.rules.sites ? token : 0u}).second)
          {
            bool written = false;
            for (Decl* m : x->members)
              if (m->kind == NodeKind::FunctionDecl && isDestructor(m))
                this->add(m, token, How::Destruction, nullptr, {}, c, nullptr, nullptr, x == c ? nullptr : c), written = true;
            if (!written)
              this->destroysMembers(x, nullptr, token, depth, x == c ? nullptr : c);
          }
    }

    // ---- constructions ----

    // An object of a class made from arguments of these types: the constructor chosen, else (the class writes none that
    // takes them) what making its data members and bases runs.
    void constructs(const Ty* t, const std::vector<const Ty*>& given, bool copyInit, uint32_t token, std::unordered_set<const Decl*>& seen, int depth = 0)
    {
      t = strippedOf(t);
      while (t && t->kind == TyKind::Array)
        t = t->inner;
      ClassDecl* c = this->g.classOf(t);
      if (!c || !t->isKnown() || this->g.types.isDependent(t) || depth > 12)
        return;
      if (Decl* chosen = this->g.global.chooseConstructor(this->g.types.unqualified(t), given, nullptr, nullptr, copyInit))
      {
        this->add(chosen, token, How::Construction, nullptr, {}, c, t, nullptr, nullptr, false, nullptr, this->deduced(chosen, given, this->argumentsOf(t, c)));
        return;
      }
      if (c->isTypedUnion || c->keyword == Kw::union_ || !c->file || c->file->isLibrary || !seen.insert(c).second)
        return;
      const Ty* copied = given.size() == 1 && this->g.classOf(given[0]) == c ? given[0] : nullptr;
      TemplateArgs own = this->argumentsOf(t, c);
      auto part = [&](const Ty* type)
      {
        if (!type || !this->g.classOf(type) || type->isReference())
          return;
        std::vector<const Ty*> from;
        if (copied)
          from.push_back(!copied->isReference() || copied->kind == TyKind::RRef ? this->g.types.rref(type)
                                                                                : this->g.types.lref(this->g.types.qualified(type, copied->inner->isConst, false)));
        this->constructs(type, from, false, token, seen, depth + 1);
      };
      size_t k = 0;
      for (Decl* m : c->members)
      {
        if (m->kind != NodeKind::VariableDecl || (m->flags & DF_Static))
          continue;
        if (!copied && k++ < given.size())
          continue; // (it is made from the argument)
        if (auto* v = static_cast<VariableDecl*>(m); !copied && v->init)
          this->initializes(v->init, c->file);
        else
          part(this->g.typeIn(m, &own));
      }
      for (const ClassDecl::Base& b : c->bases)
        if (b.type)
          part(own.empty() ? this->g.global.typeOfAst(b.type, c) : this->g.global.typeOfAstIn(b.type, c, own));
    }

    // A data member's own initializer, which every constructor that leaves the member out runs: its calls.
    void initializes(Expr* init, const ParsedFile* file)
    {
      forEachNodeExcept(init, [&](Node* n)
      {
        if (n->kind != NodeKind::NameExpr && n->kind != NodeKind::MemberExpr)
          return;
        if (Decl* d = resolvedOf(n); d && d->kind == NodeKind::FunctionDecl)
          this->add(d, nameTokenOf(file, n), How::Call, nullptr, {}, nullptr, nullptr, nullptr, nullptr, false, file);
      }, [](Node* n) { return n->kind == NodeKind::LambdaExpr || n->kind == NodeKind::SizeofExpr; });
    }

    // What the initializers of a class template's constructor make (scanConstructions has any other's).
    void initializesMembers()
    {
      if (!this->owner || !this->args || instanceParamsOf(this->owner).empty())
        return;
      std::unordered_set<const Decl*> seen;
      for (const FunctionDecl::CtorInit& init : this->f->ctorInits)
      {
        std::vector<const Ty*> given;
        bool typed = !init.member.empty();
        for (Expr* e : init.args)
          if (!e || !e->ty || !e->ty->isKnown() || e->ty->kind == TyKind::Pack || this->g.types.isDependent(e->ty))
            typed = false;
          else
            given.push_back(argumentType(e, e->ty, this->g.types));
        if (!typed)
          continue;
        for (Decl* m : this->owner->members)
          if (m->kind == NodeKind::VariableDecl && symbolOf(m) == init.member.last().symbol)
            this->constructs(this->g.typeIn(m, this->args), given, false, this->f->token, seen);
        for (const ClassDecl::Base& b : this->owner->bases)
          if (b.type && b.type->kind == NodeKind::NamedType && static_cast<NamedType*>(b.type)->name.last().symbol == init.member.last().symbol)
            this->constructs(this->g.global.typeOfAstIn(b.type, this->owner, *this->args), given, false, this->f->token, seen);
        seen.clear();
      }
    }

    // What a constructor runs beside what it writes: the data members and bases its initializers leave out.
    void completesConstructor()
    {
      if (!this->owner)
        return;
      for (const FunctionDecl::CtorInit& init : this->f->ctorInits)
        if (!init.member.empty() && init.member.last().symbol == symbolOf(this->owner))
          return; // (it gives the work to another constructor)
      auto named = [&](uint32_t symbol)
      {
        return symbol != UINT32_MAX && std::any_of(this->f->ctorInits.begin(), this->f->ctorInits.end(),
                                                   [&](const FunctionDecl::CtorInit& i) { return !i.member.empty() && i.member.last().symbol == symbol; });
      };
      std::unordered_set<const Decl*> seen;
      uint32_t at = this->f->token;
      for (const ClassDecl::Base& b : this->owner->bases)
        if (b.type && b.type->kind == NodeKind::NamedType && !named(static_cast<NamedType*>(b.type)->name.last().symbol))
          this->constructs(this->args && !this->args->empty() ? this->g.global.typeOfAstIn(b.type, this->owner, *this->args) : this->g.global.typeOfAst(b.type, this->owner),
                           {}, false, at, seen);
      for (Decl* m : this->owner->members)
        if (m->kind == NodeKind::VariableDecl && !(m->flags & DF_Static) && !named(symbolOf(m)))
        {
          if (auto* v = static_cast<VariableDecl*>(m); v->init)
            this->initializes(v->init, this->owner->file);
          else
            this->constructs(this->g.typeIn(m, this->args), {}, false, at, seen);
        }
    }

    // ---- the tree ----

    const Ty* resultOf(Expr* e, Decl* callee)
    {
      if (this->returnedValues.count(e))
        return nullptr; // (a returned value is the caller's to destroy)
      if (callee && callee->kind == NodeKind::FunctionDecl && callee->templateParams.empty())
        if (const Ty* ft = this->g.global.typeOfDecl(callee); ft && ft->kind == TyKind::Function && !this->g.types.isDependent(ft->inner))
          return ft->inner;
      return e->ty;
    }

    void lambdaGoes(Expr* e, const std::string& where)
    {
      if (LambdaExpr* l = this->g.lambdaOf(this->code, e))
        this->goes.emplace(l, where);
    }

    void visit(Node* n)
    {
      const ParsedFile* file = this->f->file;
      switch (n->kind)
      {
        case NodeKind::NameExpr:
        case NodeKind::MemberExpr:
        {
          Decl* d = resolvedOf(n);
          if (!d)
            return;
          if (d->kind == NodeKind::FunctionDecl)
          {
            auto call = this->callees.find(n);
            bool isCall = call != this->callees.end();
            const QualifiedName& name = n->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(n)->name : static_cast<MemberExpr*>(n)->member;
            this->called(d, nameTokenOf(file, n), isCall ? How::Call : How::Named, isCall ? call->second : nullptr,
                         n->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(n)->base : nullptr, isCall && name.parts.size() > 1,
                         n->kind == NodeKind::NameExpr && isCall, isCall ? std::vector<const Ty*>() : this->writtenArguments(name));
            return;
          }
          if (d->kind == NodeKind::VariableDecl || d->kind == NodeKind::ParamDecl)
          {
            Decl* one = this->g.canonical(d);
            if (this->g.isLocalCached(one))
            {
              // (a function's static or thread_local one outlives the call; its instances' copies are one)
              if (!(one->flags & (DF_Static | DF_ThreadLocal)))
                return;
              one = this->g.statics.emplace(placeOf(one), one).first->second;
            }
            this->out.accesses.push_back({one, file, nameTokenOf(file, n), this->code.writes.written.count(n) != 0 && !this->isConstant(one),
                                          this->g.wantsPaths ? this->g.pathOf(this->code, static_cast<Expr*>(n)) : Path{}});
          }
          return;
        }
        case NodeKind::CallExpr:
        {
          auto* c = static_cast<CallExpr*>(n);
          Expr* callee = unparenthesized(c->callee);
          Decl* f = callee ? resolvedOf(callee) : nullptr;
          if (callee)
            this->callees.emplace(callee, c);
          bool function = f && f->kind == NodeKind::FunctionDecl;
          Decl* one = function ? this->g.canonical(f) : nullptr;
          bool drops = one && this->g.rules.withoutLambdasTo.count(one);
          for (size_t i = 0; i < c->args.size(); ++i)
            if (LambdaExpr* l = this->g.lambdaOf(this->code, c->args[i]))
            {
              this->goes.emplace(l, one ? "passed to " + this->g.server.qualifiedNameShown(this->g.program, one) + " (argument " + std::to_string(i + 1) + ")" : "passed to a function's value");
              if (drops)
                this->leftOut.insert(l);
            }
          if (callee)
            this->lambdaGoes(callee, "called here");
          if (c->callOperator)
          {
            std::vector<const Ty*> types;
            for (Expr* a : c->args)
              types.push_back(a && a->ty && a->ty->isKnown() && a->ty->kind != TyKind::Pack && !this->g.types.isDependent(a->ty) ? argumentType(a, a->ty, this->g.types) : nullptr);
            TemplateArgs classArgs;
            if (const Ty* t = callee ? strippedOf(callee->ty) : nullptr)
              if (ClassDecl* of = this->g.classOf(t); of && of == this->g.ownerOf(c->callOperator))
                classArgs = this->argumentsOf(t, of);
            bool all = std::none_of(types.begin(), types.end(), [](const Ty* t) { return t == nullptr; });
            this->called(c->callOperator, c->token, How::Operator, nullptr, callee, false, false,
                         all ? this->deduced(c->callOperator, types, std::move(classArgs)) : std::vector<const Ty*>());
          }
          if (one && this->code.writes.throughCalls.count(c))
            for (Decl* d : this->g.returnedVariables(one))
              this->out.accesses.push_back({d, file, nameTokenOf(file, callee), true, this->g.wantsPaths ? this->g.pathOf(this->code, c) : Path{}});
          if (!function && callee && !(f && f->kind == NodeKind::ClassDecl))
            this->throughValue(callee);
          this->destroys(this->resultOf(c, c->callOperator ? c->callOperator : f), c->token);
          return;
        }
        case NodeKind::ReturnStmt:
          if (Expr* value = static_cast<ReturnStmt*>(n)->value)
          {
            this->returnedValues.insert(value);
            this->lambdaGoes(value, "returned");
          }
          return;
        case NodeKind::VariableDecl:
        {
          auto* v = static_cast<VariableDecl*>(n);
          this->lambdaGoes(v->init, "stored in " + this->g.nameOf(v));
          if (v->flags & DF_Static)
            return;
          const Ty* t = v->templateParams.empty() ? this->g.typeIn(v, this->args) : nullptr;
          if (t && !v->init && !this->g.isRangeVariable(this->code, v))
          {
            std::unordered_set<const Decl*> seen;
            this->constructs(t, {}, false, v->token, seen);
          }
          this->destroys(t, v->token);
          return;
        }
        case NodeKind::IfStmt:
          // (its names are resolved where they do not depend on the template's arguments)
          if (auto* i = static_cast<IfStmt*>(n); i->isConstexpr)
            if (Known k = takenBranch(i); k.truth != Known::Unknown)
              if (Stmt* other = k.truth == Known::True ? i->else_ : i->then)
                this->code.dead.insert(other);
          return;
        case NodeKind::RangeForStmt:
        {
          auto* r = static_cast<RangeForStmt*>(n);
          for (FunctionDecl* end : {r->begin, r->end})
            if (end)
              this->called(end, r->token, How::Operator, nullptr, r->rangeMembers ? r->range : nullptr, false, false,
                           r->rangeMembers ? std::vector<const Ty*>() : this->deducedFrom(end, {r->range}, nullptr));
          return;
        }
        case NodeKind::NewExpr:
        {
          auto* e = static_cast<NewExpr*>(n);
          if (e->allocator)
            this->add(e->allocator, e->token, How::Operator);
          return;
        }
        case NodeKind::DeleteExpr:
        {
          auto* e = static_cast<DeleteExpr*>(n);
          if (e->deallocator)
            this->add(e->deallocator, e->token, How::Operator);
          if (e->operand && e->operand->ty)
            if (const Ty* pointer = strippedOf(e->operand->ty); pointer && pointer->kind == TyKind::Pointer)
              this->deletes(pointer->inner, e->token);
          return;
        }
        case NodeKind::FunctionalCastExpr:
          if (!this->returnedValues.count(n))
            this->destroys(static_cast<Expr*>(n)->ty, n->token);
          return;
        case NodeKind::BinaryExpr:
        {
          auto* b = static_cast<BinaryExpr*>(n);
          if (!b->isKeyword && P(b->op) == P::Assign && this->g.rules.lambdas)
            if (this->g.lambdaOf(this->code, b->rhs))
              this->lambdaGoes(b->rhs, "stored in " + this->g.pathOf(this->code, b->lhs).text);
          if (b->callee && (b->call == OperatorCall::Function || b->call == OperatorCall::Rewritten))
          {
            Expr* left = b->rewrittenReversed ? b->rhs : b->lhs;
            Expr* right = b->rewrittenReversed ? b->lhs : b->rhs;
            this->called(b->callee, b->token, How::Operator, nullptr, b->calleeMember ? left : nullptr, false, false,
                         b->calleeMember ? this->deducedFrom(b->callee, {right}, left) : this->deducedFrom(b->callee, {left, right}, nullptr));
            if (b->call == OperatorCall::Function)
              this->destroys(this->resultOf(b, b->callee), b->token);
          }
          return;
        }
        case NodeKind::UnaryExpr:
          if (auto* u = static_cast<UnaryExpr*>(n); u->call == OperatorCall::Function && u->callee)
          {
            this->called(u->callee, u->token, How::Operator, nullptr, u->calleeMember ? u->operand : nullptr, false, false,
                         u->calleeMember ? std::vector<const Ty*>() : this->deducedFrom(u->callee, {u->operand}, nullptr));
            this->destroys(this->resultOf(u, u->callee), u->token);
          }
          return;
        case NodeKind::IndexExpr:
          if (auto* i = static_cast<IndexExpr*>(n); i->callee)
          {
            this->called(i->callee, i->token, How::Operator, nullptr, i->base, false, false);
            this->destroys(this->resultOf(i, i->callee), i->token);
          }
          return;
        case NodeKind::LambdaExpr:
        {
          auto* l = static_cast<LambdaExpr*>(n);
          if (this->leftOut.count(l))
          {
            ++this->out.lambdasLeftOut;
            this->notHere.push_back(extentOf(file, l));
            this->captures(l);
          }
          else if (this->g.rules.lambdas)
          {
            auto where = this->goes.find(l);
            this->out.calls.push_back({Unit{this->unit.function, l->token, this->unit.as, this->unit.code}, file, l->token, How::Lambda, nullptr, nullptr, nullptr, {},
                                       where == this->goes.end() ? std::string() : where->second});
            this->notHere.push_back(extentOf(file, l));
            this->captures(l);
          }
          else
            for (LambdaExpr* copy : this->g.copiesOf(file, l))
            {
              this->read(copy->body);
              this->readMade(copy->body);
            }
          return;
        }
        default: return;
      }
    }

    // What a lambda captures by an initializer of its own is evaluated where the lambda is written.
    void captures(LambdaExpr* l)
    {
      for (const LambdaCapture& c : l->captures)
        if (c.init)
          this->read(c.init);
    }

    // A call through a function's value: the lambdas known to be put there, and that there may be others.
    void throughValue(Expr* callee)
    {
      const Ty* t = strippedOf(callee->ty);
      ClassDecl* c = this->g.classOf(t);
      if (c && c->isClosure)
      {
        if (this->g.rules.lambdas && c->lambda && c->file)
          this->stored({c->file, c->lambda->token, nullptr}, callee);
        return; // (a lambda's own: its code is read where it is written)
      }
      Decl* value = nullptr;
      valueOf(this->f->file, callee, [&](Decl* d) { value = value ? value : d; }, [](Stored) {});
      if (!this->g.isFunctionValue(t) && !(value && this->g.isFunctionValue(this->g.typeIn(value, this->args))))
        return;
      uint32_t token = nameTokenOf(this->f->file, callee);
      this->out.unfollowed.push_back({this->f->file, token});
      if (this->g.rules.lambdas && value)
        for (const Stored& s : this->g.valuesIn(value))
          this->stored(s, callee);
    }

    void stored(const Stored& s, Expr* callee)
    {
      uint32_t token = nameTokenOf(this->f->file, callee);
      Path path = this->g.pathOf(this->code, callee);
      if (s.function)
      {
        this->out.calls.push_back({Unit{this->g.canonical(s.function)}, this->f->file, token, How::Stored, nullptr, nullptr, nullptr, path, {}});
        return;
      }
      Decl* in = enclosingFunction(s.file->decls, s.lambda);
      if (in)
        this->out.calls.push_back({Unit{this->g.canonical(in), s.lambda}, this->f->file, token, How::Stored, nullptr, nullptr, nullptr, path, {}});
    }

    void read(Node* root)
    {
      if (!root)
        return;
      forEachNodeExcept(root, [&](Node* n)
      {
        if (this->code.dead.count(n))
          this->notHere.push_back(extentOf(this->f->file, n));
        else
          this->visit(n);
      }, [&](Node* n)
      {
        return this->code.dead.count(n) || n->kind == NodeKind::SizeofExpr || n->kind == NodeKind::DecltypeType || n->kind == NodeKind::NoexceptExpr ||
               n->kind == NodeKind::RequiresExpr || n->kind == NodeKind::TypeidExpr ||
               (n->kind == NodeKind::LambdaExpr && (this->g.rules.lambdas || this->leftOut.count(n)));
      });
    }

    // The constructions and conversions written in a part of the code.
    void readMade(Node* root)
    {
      Server::Scanned made;
      Server::scanConstructions(this->g.global, made, *this->f->file, root, {}, nullptr, UINT32_MAX, true, this->args);
      std::unordered_set<uint32_t> moved; // the returned locals: moved out, or made in place
      for (const Node* n : this->returnedValues)
        if (n->kind == NodeKind::NameExpr)
          if (Decl* d = resolvedOf(const_cast<Expr*>(static_cast<const Expr*>(n))); d && (d->kind == NodeKind::VariableDecl || d->kind == NodeKind::ParamDecl) && isLocal(d) && !(d->flags & DF_Static))
            if (const Ty* t = this->g.typeIn(d, this->args); t && !t->isReference())
              moved.insert(n->token);
      std::unordered_set<const Decl*> seen;
      for (const Server::Cache::Construction& c : made.constructions)
        if (c.file == this->f->file && this->here(c.token))
        {
          std::vector<const Ty*> given = c.args;
          if (given.size() == 1 && given[0] && moved.count(c.token))
            given[0] = this->g.types.rref(strippedOf(given[0]));
          seen.clear(), this->constructs(c.cls, given, c.copyInit, c.token, seen);
        }
      for (const Server::Cache::Conversion& c : made.conversions)
        if (c.file == this->f->file && this->here(c.token))
          this->add(this->g.global.chooseConversion(c.from, c.to, GlobalScope::ConversionKind::ToType, false, nullptr, nullptr, c.contextualBool), c.token, How::Conversion,
                    nullptr, {}, this->g.classOf(c.from), c.from);
    }
  };

  bool isRangeVariable(const Code& code, const Decl* d) const { return code.ranges.count(d) != 0; }

  bool isLocalCached(Decl* d)
  {
    auto [it, fresh] = this->locals.emplace(d, false);
    if (fresh)
      it->second = isLocal(d);
    return it->second;
  }

  // What a unit's code calls, reads and writes: its calls by place, those its text names first, then what it runs unnamed.
  Found read(const Unit& unit)
  {
    Found out;
    for (const FunctionDecl* f : this->codesOf(unit.function, unit.code))
    {
      out.body = true;
      Code& code = this->reached(f);
      const Instance* instance = this->instanceOf(unit.function, f);
      Reader reader{*this, unit, f, code, out};
      reader.args = instance ? &instance->args : nullptr;
      reader.thisType = instance ? instance->thisType : nullptr;
      reader.owner = this->ownerOf(unit.function);
      // (a constructor's and a destructor's object is of their own class while they run)
      bool own = f->flags & (DF_Constructor | DF_Destructor);
      reader.as = unit.lambda == NO_LAMBDA && own ? reader.owner : unit.as;
      if (unit.lambda != NO_LAMBDA)
      {
        std::vector<LambdaExpr*> lambdas;
        forEachNode(const_cast<FunctionDecl*>(f), [&](Node* n)
        {
          if (n->kind == NodeKind::LambdaExpr && n->token == unit.lambda)
          {
            lambdas.push_back(static_cast<LambdaExpr*>(n));
            for (LambdaExpr* copy : this->copiesOf(f->file, static_cast<LambdaExpr*>(n)))
              lambdas.push_back(copy);
          }
        });
        for (LambdaExpr* l : lambdas)
        {
          for (Decl* p : l->params)
            if (p && p->kind == NodeKind::ParamDecl)
              reader.destroys(this->typeIn(p, reader.args), p->token);
          reader.read(l->body);
          reader.readMade(l->body);
        }
      }
      else
      {
        std::vector<Occurrence> initialized;
        memberInitializers(initialized, *f->file->tokens, const_cast<FunctionDecl*>(f), this->global);
        for (const Occurrence& o : initialized)
          if (o.write)
            out.accesses.push_back({this->canonical(o.decl), f->file, o.token, true, {"this." + this->nameOf(o.decl), Root::This}});
        if (isDestructor(f) && reader.owner)
          reader.destroysMembers(reader.owner, reader.thisType ? strippedOf(reader.thisType) : nullptr, f->token, 0);
        for (Decl* p : f->params)
          if (p && p->kind == NodeKind::ParamDecl)
          {
            reader.read(static_cast<ParamDecl*>(p)->defaultValue);
            reader.destroys(this->typeIn(p, reader.args), p->token);
          }
        for (const FunctionDecl::CtorInit& init : f->ctorInits)
          for (Expr* e : init.args)
            reader.read(e);
        reader.initializesMembers();
        reader.read(f->body);
        reader.readMade(const_cast<FunctionDecl*>(f));
        if (f->flags & DF_Constructor)
          reader.completesConstructor();
      }
      std::move(reader.destructions.begin(), reader.destructions.end(), std::back_inserter(out.calls));
    }
    // A destructor written `= default` runs those of the data members and bases.
    if (Decl* f = unit.function; !out.body && (f->flags & DF_Default) && isDestructor(f) && hasTokens(f))
    {
      Code none;
      Reader reader{*this, unit, static_cast<FunctionDecl*>(f), none, out};
      reader.owner = this->ownerOf(f);
      if (reader.owner)
        reader.destroysMembers(reader.owner, nullptr, f->token, 0);
      std::move(reader.destructions.begin(), reader.destructions.end(), std::back_inserter(out.calls));
      out.body = true;
    }
    auto group = [](const Call& c) { return c.how == How::Destruction ? 2 : c.how == How::Construction || c.how == How::Conversion || c.how == How::Operator ? 1 : 0; };
    auto place = [](const ParsedFile* f, uint32_t token) { return std::make_pair(f ? f->index : 0u, token); };
    std::stable_sort(out.calls.begin(), out.calls.end(), [&](const Call& a, const Call& b)
                     { return std::make_pair(group(a), place(a.file, a.token)) < std::make_pair(group(b), place(b.file, b.token)); });
    std::stable_sort(out.accesses.begin(), out.accesses.end(), [&](const Access& a, const Access& b) { return place(a.file, a.token) < place(b.file, b.token); });
    // (what two instances' copies do alike is once)
    auto sameCall = [](const Call& a, const Call& b)
    {
      return a.unit == b.unit && a.file == b.file && a.token == b.token && a.how == b.how && a.object.text == b.object.text;
    };
    out.calls.erase(std::unique(out.calls.begin(), out.calls.end(), sameCall), out.calls.end());
    auto sameAccess = [](const Access& a, const Access& b)
    {
      return a.variable == b.variable && a.file == b.file && a.token == b.token && a.write == b.write && a.path.text == b.path.text;
    };
    out.accesses.erase(std::unique(out.accesses.begin(), out.accesses.end(), sameAccess), out.accesses.end());
    return out;
  }

  bool wantsPaths = false; // whether an answer shows the accesses' paths
  std::unordered_map<Decl*, std::vector<Instance>> instances; // by the template's or the class template's member's declaration

private:
  std::unordered_set<const Decl*> ordered; // the templates whose instances instancesOf has put in order
  std::unordered_map<Place, Decl*, PlaceHash> statics;
  std::unordered_map<const Decl*, bool> functionClasses, uniquePointers;
  std::unordered_map<Decl*, Decl*> canonicals;
  std::unordered_map<Decl*, bool> locals;
  std::unordered_map<const ClassDecl*, std::vector<ClassDecl*>> derived;
  std::unordered_map<const ClassDecl*, std::unordered_set<ClassDecl*>> derivedSets;
  std::map<std::pair<const Decl*, const ClassDecl*>, std::vector<Decl*>> targets;
  std::unordered_map<Decl*, std::vector<Decl*>> returned;
  std::unordered_map<const FunctionDecl*, std::unique_ptr<Code>> codes;
  std::unordered_map<Place, std::vector<LambdaExpr*>, PlaceHash> lambdaCopies;
  std::unordered_map<Place, std::vector<Place>, PlaceHash> storesFrom; // a variable's: those whose values go into it
  std::unordered_map<Place, std::vector<Stored>, PlaceHash> storedIn;
  bool storesKnown = false;
  int nested = 0;
};
