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
  bool given = false;         // an assumption says so: only that leaves code out, never what the code alone seems to say

  bool any() const { return this->truth != Unknown || this->enumerator; }
  bool operator==(const Known& other) const = default;
  static Known of(bool b, bool given = false) { return {b ? True : False, nullptr, given}; }
  Known negated() const { return this->truth == Unknown ? Known{} : of(this->truth == False, this->given); }
  Known ifGiven() const { return this->given ? *this : Known{}; }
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
  // known), and one instance's copy of it (null: every instance's). A class template's function written `= default` has no
  // copy: its instance is the class's (object).
  struct Unit
  {
    Decl* function = nullptr;
    uint32_t lambda = NO_LAMBDA;
    Decl* as = nullptr;
    const FunctionDecl* code = nullptr;
    const Ty* object = nullptr;

    bool operator==(const Unit&) const = default;
  };

  struct UnitHash
  {
    size_t operator()(const Unit& u) const
    {
      size_t h = std::hash<const void*>()(u.function);
      for (size_t x : {size_t(u.lambda), std::hash<const void*>()(u.as), std::hash<const void*>()(u.code), std::hash<const void*>()(u.object)})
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
    bool dispatched = false;    // a virtual call's: which function runs is its object's class's
    bool writes = false;        // a function named that writes a piece of a text: what takes the text runs it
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
    enum Why : uint8_t { Value, NoType, Untyped };
    Why why = Value; // through a function's value; a virtual call no object of the classes given receives; the types not known
  };

  static const char* whyWord(Unfollowed::Why w) { return w == Unfollowed::Value ? "function value" : w == Unfollowed::NoType ? "no type" : "untyped"; }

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
    uint32_t at = 0;             // where it is written
  };

  // A variable that holds a function's value: its place, and its type in the instance whose code names it, which says which
  // instance's variable it is (null: not known, any of them).
  struct Holder
  {
    Place place;
    const Ty* type = nullptr;

    bool operator==(const Holder&) const = default;
  };

  struct HolderHash
  {
    size_t operator()(const Holder& h) const { return PlaceHash()(h.place) * 1099511628211ull ^ std::hash<const void*>()(h.type); }
  };

  // The places that name a function template, or a class template's member, and run an explicit specialization of it.
  struct SpecializedUses
  {
    std::unordered_map<Decl*, std::vector<std::pair<const ParsedFile*, uint32_t>>> of; // by specialization, by file and place
    std::set<std::pair<const ParsedFile*, uint32_t>> only; // those where the template's own code never runs
  };

  // What every thread reading the program asks, made once: the graphs made of one (CallGraph(CallGraph&)) share it.
  struct Shared
  {
    struct Instances
    {
      std::vector<Instance> list; // as the resolver gives them, and never changed: other threads read it at any time
      std::once_flag ordered;
      std::vector<const Instance*> inOrder; // the same by their arguments, made when they are first asked (instancesOf)
    };
    std::unordered_map<Decl*, Instances> instances; // by the template's or the class template's member's declaration
    // A class template's instances that have a function of their own.
    std::unordered_map<const ClassDecl*, std::vector<const Ty*>> objects;
    std::unordered_map<Place, std::vector<LambdaExpr*>, PlaceHash> lambdaCopies;
    std::unordered_map<Decl*, Decl*> localOriginals; // the functions of the local classes of a template's instances, by those written
    // A template's static local is one variable in an answer, whichever instance's a thread meets first: by place and name (an
    // enum's `count` and `values` start at one token).
    std::mutex staticsLock;
    std::map<std::pair<Place, uint32_t>, Decl*> statics;
    std::once_flag storesKnown;
    std::unordered_map<Place, std::vector<std::pair<const Ty*, Holder>>, PlaceHash> storesFrom; // a variable's, as its type there: those whose values go into it
    std::unordered_map<Place, std::vector<std::pair<const Ty*, Stored>>, PlaceHash> storedIn;
    std::unordered_set<uint32_t> specializedNames; // of the functions with an explicit specialization
    std::once_flag specializedKnown;
    SpecializedUses specialized;
  };
  std::shared_ptr<Shared> shared;

  // Another graph of the same program and rules, for a thread of its own: what it finds out on its way is its own.
  explicit CallGraph(const CallGraph& other)
    : server(other.server), program(other.program), global(other.global), types(other.types), rules(other.rules), shared(other.shared), wantsPaths(other.wantsPaths)
  {
    for (Assumption& a : this->rules.assumptions)
      a.met = 0;
  }

  CallGraph(Server& server, const KeptProgram& program, WalkRules given = {})
    : server(server), program(program), global(*program.global), types(program.global->types()), rules(std::move(given))
  {
    if (this->server.cache.callGraph)
    {
      this->shared = std::static_pointer_cast<Shared>(this->server.cache.callGraph);
      return;
    }
    this->shared = std::make_shared<Shared>();
    this->server.cache.callGraph = this->shared;
    std::function<void(Span<Decl*>)> names = [&](Span<Decl*> decls)
    {
      for (Decl* d : decls)
        if (d->kind == NodeKind::FunctionDecl)
        {
          if ((d->flags & DF_Specialization) && d->templateParams.empty())
            this->shared->specializedNames.insert(symbolOf(d));
        }
        else
          names(childrenOf(d));
    };
    for (const ParsedFile* file : this->program.files)
      names(file->decls);
    std::unordered_set<const Ty*> objectsSeen;
    std::unordered_map<Place, std::vector<std::pair<std::string, LambdaExpr*>>, PlaceHash> lambdas;
    // A class written in a template function is another one in each instance: its functions are the written ones' instances.
    this->server.knowLocals(this->program);
    std::vector<Instance> locals;
    this->global.forEachFunctionInstance([&](const Instance& i)
    {
      auto written = i.lambda || !i.source || !i.body || !i.body->body ? this->server.cache.localFunctions.end() : this->server.cache.localFunctions.find(i.source);
      if (written == this->server.cache.localFunctions.end())
        return;
      const std::vector<FunctionDecl*> copies = Server::localFunctionsOf(i.body);
      for (size_t k = 0; k < copies.size() && copies.size() == written->second.size(); ++k)
        if (copies[k] != written->second[k])
        {
          this->shared->localOriginals[copies[k]] = written->second[k];
          ClassDecl* c = this->ownerOf(copies[k]);
          Instance own{copies[k], nullptr, written->second[k], c && instanceParamsOf(c).empty() ? this->types.classType(c, {}) : nullptr, i.args};
          if (copies[k]->templateParams.empty() && copies[k]->body)
            locals.push_back(std::move(own));
        }
    });
    auto add = [&](const Instance& i)
    {
      if (i.lambda) // (a generic lambda's own instance is of its closure, one in a template of the function)
      {
        if (const ParsedFile* file = i.source && i.source->file ? i.source->file : i.lambda->closure ? i.lambda->closure->file : nullptr)
          // (its closure's mark says which instance of the code around it, whose arguments it does not have)
          lambdas[{file, i.lambda->token}].push_back({this->argumentsText(i) + " " + (i.lambda->ty ? std::to_string(i.lambda->ty->value) + " " + std::to_string(i.lambda->ty->count) : std::string()), i.lambda});
        return;
      }
      if (!i.source || i.source->kind != NodeKind::FunctionDecl)
        return;
      if (i.body && i.body->body && hasTokens(i.body))
      {
        Instance& known = this->shared->instances[this->canonical(const_cast<Decl*>(i.source))].list.emplace_back(i);
        if (known.thisType && known.thisType->kind == TyKind::Pointer)
          known.thisType = known.thisType->inner;
        if (!known.thisType)
          known.thisType = this->objectOf(this->ownerOf(const_cast<Decl*>(i.source)), i.args);
        if (const Ty* t = known.thisType ? this->types.unqualified(strippedOf(known.thisType)) : nullptr)
          if (ClassDecl* c = this->classOf(t); c && objectsSeen.insert(t).second)
            this->shared->objects[c].push_back(t);
      }
    };
    this->global.forEachFunctionInstance(add);
    for (const Instance& i : locals)
      add(i);
    // (by their arguments as printed, as instancesOf has a function's)
    for (auto& [place, copies] : lambdas)
    {
      std::stable_sort(copies.begin(), copies.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      for (const auto& [text, lambda] : copies)
        this->shared->lambdaCopies[place].push_back(lambda);
    }
  }

  // The class of a class template's instance with these arguments, null where they do not give all of them.
  const Ty* objectOf(ClassDecl* c, const TemplateArgs& args)
  {
    if (!c)
      return nullptr;
    std::vector<const Ty*> own;
    for (Decl* p : instanceParamsOf(c))
      for (const auto& [param, type] : args.pairs)
        if (param == p)
          own.push_back(type);
    return !own.empty() && own.size() == instanceParamsOf(c).size() ? this->types.classType(c, Span<const Ty*>{own.data(), uint32_t(own.size())}) : nullptr;
  }

  // A template's instances, by their arguments as printed: the resolver's table has them in the order of addresses, which
  // no answer shows. (Until 2026-12-30 the list itself was put in order here, while findStores and specializedUses read it
  // on other threads: `kpp query callers NAME --runs` crashed at times, or could miss a call through a stored function.)
  const std::vector<const Instance*>& instancesOf(Decl* function)
  {
    static const std::vector<const Instance*> none;
    auto found = this->shared->instances.find(function);
    if (found == this->shared->instances.end())
      return none;
    const std::vector<Instance>& list = found->second.list;
    std::vector<const Instance*>& inOrder = found->second.inOrder;
    std::call_once(found->second.ordered, [&]
    {
      std::vector<std::pair<std::string, const Instance*>> named;
      for (const Instance& i : list)
        named.push_back({list.size() > 1 ? this->argumentsText(i) : std::string(), &i});
      std::stable_sort(named.begin(), named.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      for (const auto& [text, i] : named)
        inOrder.push_back(i);
    });
    return inOrder;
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

  // ---- explicit specializations ----

  // The arguments that a class instance, or a type that leads to one (a reference, a pointer, an owning pointer's object, a
  // class derived from it), gives the parameters of a class template.
  TemplateArgs classArguments(const Ty* t, ClassDecl* declaring)
  {
    if (!declaring || instanceParamsOf(declaring).empty())
      return {};
    auto bare = [&](const Ty* x) { return x ? this->types.unqualified(strippedOf(x)) : nullptr; };
    t = bare(t);
    for (int depth = 0; t && depth < 4; ++depth)
    {
      if (t->kind == TyKind::Pointer)
        t = bare(t->inner);
      ClassDecl* c = this->classOf(t);
      if (!c)
        return {};
      if (const Ty* in = c == declaring ? t : this->baseDeclaring(c, t, declaring))
        return this->argumentsOf(bare(in), declaring);
      t = t->args.empty() ? nullptr : bare(t->args[0]);
    }
    return {};
  }

  const TemplateArgs argumentsOf(const Ty* t, ClassDecl* c)
  {
    TemplateArgs out;
    Span<Decl*> params = instanceParamsOf(c);
    if (t && params.size() == t->args.size())
      for (size_t i = 0; i < params.size(); ++i)
        out.pairs.push_back({params[i], t->args[i]});
    else if (t && params.size() > 0) // (a pack of none or of several)
      return this->global.classArgsOf(t);
    return out;
  }

  // The base of a class (t: its instance, null of a class that is no template) that is an instance of another, as the
  // bases between them name it: `std::UniquePtr<Entity>`.
  const Ty* baseDeclaring(ClassDecl* c, const Ty* t, ClassDecl* declaring, int depth = 0)
  {
    TemplateArgs own = this->argumentsOf(t, c);
    if (depth > 12 || (own.empty() && !instanceParamsOf(c).empty()))
      return nullptr;
    for (const ClassDecl::Base& b : c->bases)
      if (const Ty* type = !b.type ? nullptr : own.empty() ? this->global.typeOfAst(b.type, c) : this->global.typeOfAstIn(b.type, c, own))
        if (ClassDecl* base = this->classOf(type))
        {
          if (base == declaring)
            return type;
          if (const Ty* further = this->baseDeclaring(base, type, declaring, depth + 1))
            return further;
        }
    return nullptr;
  }

  static void withArguments(Decl* f, const std::vector<const Ty*>& own, TemplateArgs& args)
  {
    for (size_t i = 0; i < f->templateParams.size() && i < own.size(); ++i)
      if (own[i] && std::none_of(args.pairs.begin(), args.pairs.end(), [&](const auto& p) { return p.first == f->templateParams[i]; }))
        args.pairs.push_back({f->templateParams[i], own[i]});
  }

  // The explicit specializations a call of a function runs in its place (GlobalScope::specializationsOf: decided). given: the
  // template's arguments by its parameters' order, null where not known; in: the type that says its class's instance.
  std::vector<Decl*> specializationsOf(Decl* function, const std::vector<const Ty*>& given, const Ty* in, bool& decided)
  {
    decided = true;
    if (function->kind != NodeKind::FunctionDecl || !this->shared->specializedNames.count(symbolOf(function)))
      return {};
    TemplateArgs args = this->classArguments(in, this->ownerOf(function));
    withArguments(function, given, args);
    std::vector<Decl*> out;
    for (FunctionDecl* f : this->global.specializationsOf(static_cast<FunctionDecl*>(function), args, decided))
      out.push_back(this->canonical(f));
    return out;
  }

  std::vector<Decl*> everySpecializationOf(Decl* function)
  {
    bool decided = true;
    return this->specializationsOf(function, {}, nullptr, decided);
  }

  static bool isSpecialization(const Decl* d) { return d->kind == NodeKind::FunctionDecl && (d->flags & DF_Specialization) && d->templateParams.empty(); }

  // One pass over the program's code, made when the first question about a specialization's uses asks.
  const SpecializedUses& specializedUses()
  {
    std::call_once(this->shared->specializedKnown, [&]
    {
      struct Part
      {
        const ParsedFile* file;
        Node* root = nullptr; // (null: the file's declarations)
        const TemplateArgs* args = nullptr;
        ClassDecl* owner = nullptr;
      };
      std::vector<Part> parts;
      if (!this->shared->specializedNames.empty())
      {
        for (const ParsedFile* file : this->program.files)
          if (file->tokens && !file->tokens->empty())
            parts.push_back({file});
        for (const auto& [function, instances] : this->shared->instances)
          for (const Instance& i : instances.list)
            parts.push_back({i.body->file, i.body, &i.args, this->ownerOf(function)});
        for (const auto& [place, lambdas] : this->shared->lambdaCopies)
          for (LambdaExpr* l : lambdas)
            parts.push_back({place.first, l});
      }
      struct Use
      {
        uint32_t token;
        Decl* runs; // (null: the template's own code)
        bool decided;
      };
      std::vector<std::vector<Use>> found(parts.size());
      this->forEach(parts.size(), [&](size_t i, CallGraph& g)
      {
        const Part& part = parts[i];
        std::unordered_map<const Node*, CallExpr*> calls;
        auto visit = [&](Node* n)
        {
          if (n->kind == NodeKind::CallExpr)
            if (Expr* callee = unparenthesized(static_cast<CallExpr*>(n)->callee))
              calls.emplace(callee, static_cast<CallExpr*>(n));
          if (n->kind != NodeKind::NameExpr && n->kind != NodeKind::MemberExpr)
            return;
          Decl* d = resolvedOf(n);
          if (!d || d->kind != NodeKind::FunctionDecl || !this->shared->specializedNames.count(symbolOf(d)))
            return;
          d = g.canonical(d);
          auto call = calls.find(n);
          CallExpr* c = call == calls.end() ? nullptr : call->second;
          const QualifiedName& name = n->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(n)->name : static_cast<MemberExpr*>(n)->member;
          Decl* around = part.root && part.root->kind == NodeKind::FunctionDecl ? static_cast<Decl*>(part.root) : enclosingFunction(part.file->decls, n->token);
          std::vector<const Ty*> given;
          if (c)
            given = deducedArguments(c, d);
          else
            given = g.writtenArguments(name, around, part.args);
          const Ty* in = c && c->calleeClass ? c->calleeClass : n->kind == NodeKind::MemberExpr && static_cast<MemberExpr*>(n)->base ? static_cast<MemberExpr*>(n)->base->ty : nullptr;
          if (!in && n->kind == NodeKind::NameExpr)
            in = g.writtenClass(name, n->token, around, part.args);
          if (!in && part.args && part.owner && part.owner == g.ownerOf(d))
            in = g.objectOf(part.owner, *part.args);
          bool decided = true;
          std::vector<Decl*> runs = g.specializationsOf(d, given, in, decided);
          const uint32_t token = nameTokenOf(part.file, n);
          for (Decl* one : runs)
            found[i].push_back({token, one, decided});
          if (runs.empty() || !decided)
            found[i].push_back({token, nullptr, decided});
        };
        if (part.root)
          forEachNode(part.root, visit);
        else
          for (Decl* d : part.file->decls)
            forEachNodeExcept(d, visit, isTemplated);
      });
      // (a place where one instance's code says what runs says it for those that do not)
      std::map<std::pair<uint32_t, uint32_t>, std::pair<const ParsedFile*, std::vector<Use>>> places; // by the files' order
      for (size_t i = 0; i < parts.size(); ++i)
        for (const Use& u : found[i])
        {
          auto& at = places[{parts[i].file->index, u.token}];
          at.first = parts[i].file;
          at.second.push_back(u);
        }
      SpecializedUses& uses = this->shared->specialized;
      for (auto& [key, place] : places)
      {
        auto& [file, list] = place;
        if (std::any_of(list.begin(), list.end(), [](const Use& u) { return u.decided; }))
          std::erase_if(list, [](const Use& u) { return !u.decided; });
        std::vector<Decl*> listed;
        for (const Use& u : list)
          if (std::find(listed.begin(), listed.end(), u.runs) == listed.end())
          {
            listed.push_back(u.runs);
            if (u.runs)
              uses.of[u.runs].push_back({file, key.second});
          }
        if (std::find(listed.begin(), listed.end(), nullptr) == listed.end())
          uses.only.insert({file, key.second});
      }
    });
    return this->shared->specialized;
  }

  // A function whose code is each of its instances', not what is written.
  static bool isTemplated(Node* n)
  {
    if (n->kind != NodeKind::FunctionDecl)
      return false;
    auto* f = static_cast<FunctionDecl*>(n);
    return !f->templateParams.empty() || (f->parent && f->parent->kind == NodeKind::ClassDecl && !instanceParamsOf(static_cast<ClassDecl*>(f->parent)).empty());
  }

  // The template arguments a name is written with (`&This::callInPlace<F>`), as the code of an instance has them (args), or
  // that of a function that is no template (args null).
  std::vector<const Ty*> writtenArguments(const QualifiedName& name, Decl* in, const TemplateArgs* args)
  {
    std::vector<const Ty*> out;
    if (!name.empty())
      for (Node* a : name.last().templateArgs)
      {
        const Ty* t = !a || a->kind > NodeKind::PackType || !in ? nullptr : args ? this->global.typeOfAstIn(static_cast<Type*>(a), in, *args) : this->global.typeOfAst(static_cast<Type*>(a), in);
        out.push_back(t && t->isKnown() && t->kind != TyKind::Pack && !this->types.isDependent(t) ? t : nullptr);
      }
    return out;
  }

  // The class instance a name is written in (`Strip<Grade>::most`, `This::most`), as writtenArguments has its arguments.
  const Ty* writtenClass(const QualifiedName& name, uint32_t token, Decl* in, const TemplateArgs* args)
  {
    if (name.parts.size() < 2 || !in)
      return nullptr;
    NamedType qualifier{};
    qualifier.kind = NodeKind::NamedType;
    qualifier.token = token;
    qualifier.name = name;
    qualifier.name.parts.count -= 1;
    const Ty* t = args ? this->global.typeOfAstIn(&qualifier, in, *args) : this->global.typeOfAst(&qualifier, in);
    return t && t->isKnown() && t->kind == TyKind::Class && !this->types.isDependent(t) ? t : nullptr;
  }

  static bool hasTokens(const Decl* d) { return d->file && d->file->tokens && !d->file->tokens->empty() && !d->file->path.empty() && d->file->path[0] != '<'; }

  Decl* canonical(Decl* d)
  {
    auto [it, fresh] = this->canonicals.emplace(d, nullptr);
    if (fresh)
    {
      Decl* one = d;
      if (this->copyRead)
        if (auto of = this->copyRead->originals.find(one); of != this->copyRead->originals.end())
          one = of->second;
      if (auto of = this->shared->localOriginals.find(one); of != this->shared->localOriginals.end())
        one = of->second;
      one = this->server.canonical(this->global, one);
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
    if (!fresh)
      return it->second;
    std::vector<ClassDecl*> list = this->server.derivedOf(this->program, this->canonical(c));
    // (a class template whose base is its parameter derives from the class where an instance of it does: those known
    // by a function of theirs)
    for (ClassDecl* x : this->server.cache.dependentBases)
    {
      auto known = this->shared->objects.find(x);
      if (known == this->shared->objects.end() || x == c || std::find(list.begin(), list.end(), x) != list.end())
        continue;
      bool derives = false;
      for (const Ty* t : known->second)
      {
        TemplateArgs args = this->global.classArgsOf(t);
        for (const ClassDecl::Base& b : x->bases)
          if (const Ty* type = b.type ? this->global.typeOfAstIn(b.type, x, args) : nullptr)
            if (ClassDecl* base = this->classOf(type))
              derives = derives || base == c || std::find(list.begin(), list.end(), base) != list.end();
      }
      if (derives)
      {
        list.push_back(x);
        for (ClassDecl* further : this->server.derivedOf(this->program, this->canonical(x)))
          if (std::find(list.begin(), list.end(), further) == list.end())
            list.push_back(further);
      }
    }
    return this->derived[c] = std::move(list);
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
  Decl* finalOverrider(ClassDecl* c, FunctionDecl* f)
  {
    ClassDecl* owner = this->ownerOf(f);
    std::vector<ClassDecl*> pending{c}; // (the next one last)
    std::unordered_set<ClassDecl*> seen; // (each once: class templates may derive from one another)
    while (!pending.empty())
    {
      c = pending.back();
      pending.pop_back();
      if (!c || !seen.insert(c).second)
        continue;
      for (Decl* m : c->members)
        if (m->kind == NodeKind::FunctionDecl && !(m->flags & DF_Static) &&
            (this->canonical(m) == f || this->server.sameVirtualFunction(this->global, f, static_cast<FunctionDecl*>(m))))
          return this->canonical(m);
      for (size_t i = c->bases.size(); i-- > 0;)
        if (Type* b = c->bases[i].type; b && b->kind == NodeKind::NamedType)
          if (ClassDecl* base = this->definedClass(static_cast<NamedType*>(b)->resolved); base && this->isOrDerives(base, owner))
            pending.push_back(base);
    }
    return nullptr;
  }

  // Whether the classes given (--types) say which objects a call on one of static class c can receive.
  bool typesDecide(ClassDecl* c)
  {
    const std::vector<ClassDecl*>& under = this->rules.typesUnder;
    return this->rules.typed && (under.empty() || std::any_of(under.begin(), under.end(), [&](ClassDecl* base) { return this->isOrDerives(c, base); }));
  }

  // Whether a class is one the classes given leave out: an object of it would be one of --types-under's, and is none of them.
  // (A call on another base of such a class is not decided by them, but its objects of that class are.)
  bool leftOutByTypes(ClassDecl* c)
  {
    const std::vector<ClassDecl*>& under = this->rules.typesUnder;
    return this->rules.typed && !under.empty() && std::any_of(under.begin(), under.end(), [&](ClassDecl* base) { return this->isOrDerives(c, base); }) &&
           std::find(this->rules.types.begin(), this->rules.types.end(), c) == this->rules.types.end();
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
      const bool some = this->rules.typed && !this->rules.typesUnder.empty();
      for (ClassDecl* x : this->derivedOf(c))
        if (!some || !this->typesDecide(x)) // (those of the classes given: what their objects run, below)
          for (Decl* m : x->members)
            if (m->kind == NodeKind::FunctionDecl && this->server.sameVirtualFunction(this->global, f, static_cast<FunctionDecl*>(m)))
              add(this->canonical(m));
      if (some)
        for (ClassDecl* t : this->rules.types)
          if (this->typesDecide(t) && this->isOrDerives(t, c))
            add(this->finalOverrider(t, f));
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
    for (const Instance* i : this->instancesOf(function))
      out.push_back(i->body);
    if (out.empty())
      if (FunctionDecl* defined = this->bodyOf(function))
        out.push_back(defined);
    return out;
  }

  // Every code a call of a function may run, its explicit specializations' too.
  std::vector<const FunctionDecl*> codesRun(Decl* function)
  {
    std::vector<const FunctionDecl*> out = this->codesOf(function, nullptr);
    for (Decl* specialization : this->everySpecializationOf(function))
      for (const FunctionDecl* f : this->codesOf(specialization, nullptr))
        out.push_back(f);
    return out;
  }

  const Instance* instanceOf(Decl* function, const FunctionDecl* code)
  {
    for (const Instance* i : this->instancesOf(function))
      if (i->body == code)
        return i;
    return nullptr;
  }

  // A copy of a function's code that is typed again for each element of its loops and expansions, kept until the program
  // changes.
  FunctionDecl* copyOf(const FunctionDecl* code, const Instance* instance, std::unique_lock<std::mutex>& reading)
  {
    Server::Cache::ElementCopy* kept = nullptr;
    {
      std::lock_guard lock(this->server.elementCopiesMutex);
      std::unique_ptr<Server::Cache::ElementCopy>& slot = this->server.cache.elementCopies[code];
      if (!slot)
        slot = std::make_unique<Server::Cache::ElementCopy>();
      kept = slot.get();
    }
    reading = std::unique_lock(kept->reading); // (its types are written as it is read)
    if (!std::exchange(kept->made, true))
    {
      auto* source = const_cast<FunctionDecl*>(instance ? static_cast<const FunctionDecl*>(instance->source) : code);
      const Ty* object = instance && instance->thisType ? this->types.unqualified(strippedOf(instance->thisType)) : nullptr;
      FunctionDecl* copy = this->global.privateInstance(source, instance ? instance->args : TemplateArgs{}, object);
      kept->code = copy != code && copy && copy->body ? copy : nullptr;
      if (kept->code)
      {
        const std::vector<FunctionDecl*> own = Server::localFunctionsOf(copy), of = Server::localFunctionsOf(const_cast<FunctionDecl*>(code));
        for (size_t k = 0; k < own.size() && own.size() == of.size(); ++k)
          kept->originals[own[k]] = of[k];
      }
    }
    this->copyRead = kept->code ? kept : nullptr;
    return kept->code;
  }

  // What is known of one body: which names are written, which locals keep their first value, and what cannot run.
  struct Code
  {
    WriteFinder writes;
    std::unordered_set<const Decl*> changed;                 // variables written after their declaration
    std::unordered_map<const Decl*, Expr*> ranges;           // a range for's variable and its range
    std::unordered_set<const Node*> dead;                    // what cannot run, each part's outermost node
    bool labels = false;                                     // it has a label: nothing in it is left out
    bool elements = false;                                   // a part of it is code for each element of a list or a pack
    enum : uint8_t { New, Working, Done } state = New;
    Known result;                                            // what each return that can run gives, when they agree
    bool returns = true;                                     // whether a call of it can come back
    bool cyclic = false;                                     // it calls itself through others: neither is said of it
    std::vector<size_t> met;                                 // how many expressions each assumption decided in it and in what it calls
  };

  // A class or an enum written in a function: its functions' code is theirs.
  static bool isLocalType(Node* n) { return n->kind == NodeKind::EnumDecl || (n->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(n)->lambda); }

  // What a pack expansion or a fold repeats for each element, where that is more than naming or forwarding it; else null.
  static Expr* patternOf(Node* n)
  {
    Expr* pattern = nullptr;
    if (n->kind == NodeKind::FoldExpr)
      pattern = foldedSide(static_cast<FoldExpr*>(n));
    else if (n->kind == NodeKind::UnaryExpr)
      if (const Expr* e = expansionPattern(static_cast<Expr*>(n)); e != n)
        pattern = const_cast<Expr*>(e);
    if (!pattern)
      return nullptr;
    // (a fold's own operator, and the conversions of its operands, are each element's)
    bool more = n->kind == NodeKind::FoldExpr;
    forEachNode(pattern, [&](Node* x)
    {
      switch (x->kind)
      {
        case NodeKind::CallExpr:
        {
          Decl* f = resolvedOf(unparenthesized(static_cast<CallExpr*>(x)->callee));
          more = more || !(f && f->kind == NodeKind::FunctionDecl && f->file && f->file->isLibrary && static_cast<CallExpr*>(x)->args.size() == 1 &&
                           !f->templateParams.empty() && static_cast<FunctionDecl*>(f)->returnType && isForwarding(static_cast<FunctionDecl*>(f)));
          return;
        }
        case NodeKind::FunctionalCastExpr: case NodeKind::NewExpr: case NodeKind::BinaryExpr: case NodeKind::IndexExpr: case NodeKind::LambdaExpr:
        case NodeKind::MemberExpr: case NodeKind::CastExpr: case NodeKind::NamedCastExpr: case NodeKind::ConditionalExpr: case NodeKind::BraceInitExpr:
        case NodeKind::FoldExpr: more = true; return;
        case NodeKind::UnaryExpr: more = more || expansionPattern(static_cast<Expr*>(x)) == x; return;
        default: return;
      }
    });
    return more ? pattern : nullptr;
  }

  // The side of a fold that is repeated: the one there is, or the one that names a pack (`(out << ... << args)`).
  static Expr* foldedSide(FoldExpr* f)
  {
    if (!f->lhs || !f->rhs)
      return f->lhs ? f->lhs : f->rhs;
    bool left = false;
    forEachNode(f->lhs, [&](Node* x) { left = left || packParameter(x); });
    return left ? f->lhs : f->rhs;
  }

  // std::forward, std::move: a call that only names what it is given.
  static bool isForwarding(const FunctionDecl* f)
  {
    const Stmt* body = f->body;
    if (!body || body->kind != NodeKind::BlockStmt || static_cast<const BlockStmt*>(body)->stmts.size() != 1)
      return false;
    const Stmt* only = static_cast<const BlockStmt*>(body)->stmts[0];
    if (only->kind != NodeKind::ReturnStmt)
      return false;
    Expr* value = unparenthesized(static_cast<const ReturnStmt*>(only)->value);
    if (value && value->kind == NodeKind::NamedCastExpr)
      value = unparenthesized(static_cast<NamedCastExpr*>(value)->operand);
    else if (value && value->kind == NodeKind::CastExpr)
      value = unparenthesized(static_cast<CastExpr*>(value)->operand);
    Decl* d = value && value->kind == NodeKind::NameExpr ? resolvedOf(value) : nullptr;
    return d && d->kind == NodeKind::ParamDecl;
  }

  // The parameter pack, of a template or of a function, that a name names; null for none.
  static Decl* packParameter(Node* n)
  {
    Decl* d = n->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(n)->resolved : n->kind == NodeKind::NamedType ? static_cast<NamedType*>(n)->resolved : nullptr;
    const bool pack = d && ((d->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(d)->isPack) ||
                            (d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isPack));
    return pack ? d : nullptr;
  }

  // The template arguments that the checker deduced for a call of f, one for each of its template parameters (null: not known).
  static std::vector<const Ty*> deducedArguments(const CallExpr* c, const Decl* f)
  {
    const Span<const Ty*> deduced = c->templateArgs();
    std::vector<const Ty*> out(deduced.begin(), deduced.begin() + std::min(deduced.size(), f->templateParams.size()));
    out.resize(f->templateParams.size());
    return out;
  }

  Code& codeOf(const FunctionDecl* f)
  {
    std::unique_ptr<Code>& slot = this->codes[f];
    if (slot)
      return *slot;
    slot = std::make_unique<Code>();
    Code& code = *slot;
    code.writes.symbols = this->program.symbols;
    // A local named where a reference to it may be taken and kept or written through, which WriteFinder calls a read: it
    // does not keep its first value.
    auto leaves = [&](Node* e)
    {
      if (e)
        forEachNode(e, [&](Node* x)
        {
          if (x->kind == NodeKind::NameExpr)
            if (Decl* d = static_cast<NameExpr*>(x)->resolved; d && (d->kind == NodeKind::VariableDecl || d->kind == NodeKind::ParamDecl))
              code.changed.insert(d);
        });
    };
    auto byValue = [](const Decl* p)
    {
      const Type* t = p && p->kind == NodeKind::ParamDecl ? static_cast<const ParamDecl*>(p)->type : nullptr;
      return t && t->kind != NodeKind::RRefType && (t->kind != NodeKind::LRefType || isConstType(static_cast<const LRefType*>(t)->referenced));
    };
    auto scalar = [](const Ty* t)
    {
      return t && (t->isArithmetic() || t->kind == TyKind::Enum || t->kind == TyKind::Pointer || t->kind == TyKind::Nullptr);
    };
    auto visit = [&](Node* n)
    {
      code.writes.visit(n);
      switch (n->kind)
      {
        case NodeKind::CallExpr:
        {
          auto* c = static_cast<CallExpr*>(n);
          Expr* callee = unparenthesized(c->callee);
          Decl* d = callee ? resolvedOf(callee) : nullptr;
          auto* called = d && d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d) : nullptr;
          for (size_t i = 0; i < c->args.size(); ++i)
            if (!called || !byValue(i < called->params.size() ? called->params[i] : called->params.empty() ? nullptr : called->params[called->params.size() - 1]))
              leaves(c->args[i]);
          break;
        }
        case NodeKind::FunctionalCastExpr:
          if (auto* c = static_cast<FunctionalCastExpr*>(n); !scalar(c->ty))
            for (Expr* a : c->args)
              leaves(a);
          break;
        case NodeKind::NewExpr:
          for (Expr* a : static_cast<NewExpr*>(n)->args)
            leaves(a);
          break;
        case NodeKind::BraceInitExpr:
          for (Expr* a : static_cast<BraceInitExpr*>(n)->args)
            leaves(a);
          break;
        case NodeKind::LambdaExpr:
          for (const LambdaCapture& c : static_cast<LambdaExpr*>(n)->captures)
            if (c.byRef)
              leaves(c.init);
          break;
        case NodeKind::NamedCastExpr:
          if (static_cast<NamedCastExpr*>(n)->castKind == Kw::const_cast_)
            leaves(static_cast<NamedCastExpr*>(n)->operand);
          break;
        case NodeKind::VariableDecl:
          if (auto* v = static_cast<VariableDecl*>(n); v->type && (v->type->kind == NodeKind::LRefType || v->type->kind == NodeKind::RRefType))
            leaves(v->init);
          break;
        default: break;
      }
      if (n->kind == NodeKind::LabelStmt)
        code.labels = true;
      else if (n->kind == NodeKind::RangeForStmt)
        code.ranges[static_cast<RangeForStmt*>(n)->var] = static_cast<RangeForStmt*>(n)->range;
    };
    forEachNode(const_cast<FunctionDecl*>(f), visit);
    forEachNodeExcept(f->body, [&](Node* n) { code.elements = code.elements || n->kind == NodeKind::ForConstexprStmt || patternOf(n); }, isLocalType);
    for (const FunctionDecl::CtorInit& init : f->ctorInits)
      for (Expr* e : init.args)
        forEachNode(e, [&](Node* n) { code.elements = code.elements || patternOf(n); });
    if (!this->shared->lambdaCopies.empty())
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
    auto found = this->shared->lambdaCopies.find({file, lambda->token});
    if (found == this->shared->lambdaCopies.end())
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
  bool chainOf(Code& code, Expr* e, std::vector<Decl*>& out, int depth = 0, bool object = false)
  {
    if (!e || depth > 16)
      return false;
    switch (e->kind)
    {
      case NodeKind::ParenExpr: return this->chainOf(code, static_cast<ParenExpr*>(e)->inner, out, depth + 1, object);
      case NodeKind::HeldExpr: return this->chainOf(code, static_cast<HeldExpr*>(e)->holder->inner, out, depth + 1, object);
      case NodeKind::ThisExpr: return true;
      case NodeKind::UnaryExpr:
      {
        auto* u = static_cast<UnaryExpr*>(e);
        // (`(*p).x` is p's x; `*p` and `&x` themselves are other values than p and x)
        if (u->implicitThis || (object && !u->isKeyword && !u->postfix && u->call != OperatorCall::Function && (P(u->op) == P::Star || P(u->op) == P::Amp)))
          return this->chainOf(code, u->operand, out, depth + 1, object);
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
          if (this->chainOf(code, first, chain, depth + 1, object) && !chain.empty())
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
        if (!(m->resolved->flags & DF_Static) && !this->chainOf(code, m->base, out, depth + 1, true))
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
        if (callee->kind != NodeKind::MemberExpr || (f->flags & DF_Static) || !this->chainOf(code, static_cast<MemberExpr*>(callee)->base, out, depth + 1, true))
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
    return v->structuredBindings.empty() && !v->bracedInit && v->init && isScalar(v->init->ty) ? v->init : nullptr;
  }

  // A value with no conversion function between it and a test of it.
  static bool isScalar(const Ty* t)
  {
    if (t && t->isReference())
      t = t->inner;
    return t && (t->isArithmetic() || t->kind == TyKind::Enum || t->kind == TyKind::Pointer || t->kind == TyKind::Nullptr);
  }

  // Two names of one value (`Last = West`) are one enumerator.
  static Decl* enumeratorMeant(Decl* d)
  {
    for (int depth = 0; d && d->kind == NodeKind::EnumeratorDecl && depth < 8; ++depth)
    {
      Expr* value = unparenthesized(static_cast<EnumeratorDecl*>(d)->value);
      Decl* other = value && (value->kind == NodeKind::NameExpr || value->kind == NodeKind::MemberExpr) ? resolvedOf(value) : nullptr;
      if (!other || other->kind != NodeKind::EnumeratorDecl)
        break;
      d = other;
    }
    return d;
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
        Known value = a.value;
        value.enumerator = enumeratorMeant(value.enumerator);
        value.given = true;
        return value;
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
      if (a.differs && enumeratorMeant(a.value.enumerator) == enumeratorMeant(enumerator) && a.chain.size() <= chain.size() && std::equal(a.chain.rbegin(), a.chain.rend(), chain.rbegin()))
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
      {
        auto* v = static_cast<VariableDecl*>(n);
        return v->structuredBindings.empty() && v->init && isScalar(v->init->ty) ? this->known(code, v->init, depth + 1) : Known{};
      }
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
          return {Known::Unknown, enumeratorMeant(d)};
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
              return Known::of(false, (l.truth == Known::False && l.given) || (r.truth == Known::False && r.given));
            return l.truth == Known::True && r.truth == Known::True ? Known::of(true, l.given || r.given) : Known{};
          }
          case P::OrOr:
          {
            Known l = this->known(code, b->lhs, depth + 1), r = this->known(code, b->rhs, depth + 1);
            if (l.truth == Known::True || r.truth == Known::True)
              return Known::of(true, (l.truth == Known::True && l.given) || (r.truth == Known::True && r.given));
            return l.truth == Known::False && r.truth == Known::False ? Known::of(false, l.given || r.given) : Known{};
          }
          case P::Assign: return this->known(code, b->rhs, depth + 1);
          case P::EqEq:
          case P::NotEq:
          {
            bool equal = P(b->op) == P::EqEq;
            Known l = this->known(code, b->lhs, depth + 1), r = this->known(code, b->rhs, depth + 1);
            bool given = l.given || r.given;
            if (l.enumerator && r.enumerator)
              return Known::of((l.enumerator == r.enumerator) == equal, given);
            if ((r.enumerator && this->assumedOther(code, b->lhs, r.enumerator)) || (l.enumerator && this->assumedOther(code, b->rhs, l.enumerator)))
              return Known::of(!equal, true);
            // (two that are set need not be equal: only a bool's two values are all there are)
            if (l.truth == Known::Unknown || r.truth == Known::Unknown)
              return {};
            if (l.truth == Known::False && r.truth == Known::False)
              return Known::of(equal, given);
            if (l.truth != r.truth)
              return Known::of(!equal, given);
            return this->isBool(b->lhs) && this->isBool(b->rhs) ? Known::of(equal, given) : Known{};
          }
          default: return {};
        }
      }
      case NodeKind::ConditionalExpr:
      {
        auto* c = static_cast<ConditionalExpr*>(n);
        Known cond = this->known(code, c->cond, depth + 1);
        auto under = [&](Known k) { k.given = k.any() && (k.given || cond.given); return k; };
        if (cond.truth == Known::True)
          return c->then ? under(this->known(code, c->then, depth + 1)) : cond;
        Known other = this->known(code, c->else_, depth + 1);
        if (cond.truth == Known::False)
          return under(other);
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
        return isVirtual(f) || !isScalar(c->ty) ? Known{} : this->resultOf(f);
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
    for (const FunctionDecl* f : this->codesRun(function))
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
    std::vector<const FunctionDecl*> codes = this->codesRun(function);
    for (const FunctionDecl* f : codes)
      if (Code& code = this->reached(f); code.state != Code::Done || code.returns)
        return true;
    return codes.empty();
  }

  // A body with what cannot run in it found.
  Code& reached(const FunctionDecl* f)
  {
    Code& code = this->codeOf(f);
    if (code.state == Code::Working)
      for (size_t i = this->working.size(); i-- > 0;)
      {
        this->working[i]->cyclic = true;
        if (this->working[i] == &code)
          break;
      }
    if (code.state != Code::New || !this->rules.prunes())
    {
      // (found out for an earlier walk of this graph: what the assumptions decided in it counts for this one too)
      for (size_t k = 0; k < code.met.size() && code.state == Code::Done; ++k)
        this->rules.assumptions[k].met += code.met[k];
      return code;
    }
    if (++this->nested > 500)
    {
      --this->nested;
      for (Code* around : this->working)
        around->cyclic = true;
      return code; // (asked again when it is reached with fewer calls around it)
    }
    code.state = Code::Working;
    this->working.push_back(&code);
    std::vector<size_t> before;
    for (const Assumption& a : this->rules.assumptions)
      before.push_back(a.met);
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
    // (what its returns give is given by the assumptions where they left one of its returns out)
    code.result.given = code.result.any() && (code.result.given || flow.left);
    code.returns = ends || flow.anyReturn;
    if (code.cyclic)
      code.result = {}, code.returns = true;
    for (size_t k = 0; k < before.size(); ++k)
      code.met.push_back(this->rules.assumptions[k].met - before[k]);
    code.state = Code::Done;
    this->working.pop_back();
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
    bool left = false;   // something was left out

    void kill(Node* n)
    {
      if (n)
        this->code.dead.insert(n), this->left = true;
    }

    // What an assumption says of a condition.
    Known given(Node* n) { return this->g.known(this->code, n).ifGiven(); }

    // The returns of statements that are not followed one by one: the function can return there, with any value.
    void returnsIn(Stmt* s)
    {
      forEachNodeExcept(s, [&](Node* n) { if (n->kind == NodeKind::ReturnStmt) this->anyReturn = true, this->agree = false; },
                        [](Node* n) { return n->kind == NodeKind::LambdaExpr || n->kind == NodeKind::ClassDecl; });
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
          Known l = this->given(b->lhs);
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
          Known k = this->given(c->cond);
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
          Known k = this->given(i->cond);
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
          Known k = this->given(cond);
          // (`cond || message(...)`: the message is made only when it fails)
          if (a->hasMessage && cond && cond->kind == NodeKind::BinaryExpr)
            k = this->given(static_cast<BinaryExpr*>(cond)->lhs);
          this->expr(cond);
          // (an assert that is no release_assert is no code outside a debug configuration)
          bool compiled = a->release || a->testKind || this->g.global.isDebug();
          return !compiled || a->testKind == 1 || k.truth != Known::False;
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
          Known k = f->cond ? this->given(f->cond) : Known::of(true);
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
          Known k = this->given(w->cond);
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
          return left || this->given(d->cond).truth != Known::True;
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
          this->returnsIn(s);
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
        {
          this->returnsIn(s->body);
          return true; // (a label inside a statement: nothing is left out)
        }
      Known k = this->given(s->cond);
      Expr* cond = s->cond && s->cond->kind >= NodeKind::NameExpr ? static_cast<Expr*>(s->cond) : nullptr;
      auto taken = [&](Expr* value) -> Known
      {
        Decl* d = value ? resolvedOf(unparenthesized(value)) : nullptr;
        if (!d || d->kind != NodeKind::EnumeratorDecl)
          return {};
        if (k.enumerator)
          return Known::of(enumeratorMeant(d) == k.enumerator);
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
      bool broke = std::exchange(this->breaks, around);
      ended = ended || runs || broke;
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

  // The innermost variable or data member whose declaration holds a token outside any function.
  static Decl* variableAround(Span<Decl*> decls, uint32_t token)
  {
    for (Decl* d : decls)
    {
      if (token < d->token || (d->endToken && token >= d->endToken))
        continue;
      if (d->kind == NodeKind::VariableDecl)
        return d;
      if (Decl* inner = variableAround(childrenOf(d), token))
        return inner;
    }
    return nullptr;
  }

  // What a stored function's value runs: the function, or the lambda in the function or variable it is written in.
  Unit unitOf(const Stored& s)
  {
    if (s.function)
      return Unit{this->canonical(s.function)};
    Decl* in = enclosingFunction(s.file->decls, s.lambda);
    if (auto own = in ? this->server.cache.localFunctions.find(in) : this->server.cache.localFunctions.end(); own != this->server.cache.localFunctions.end())
      for (FunctionDecl* f : own->second) // (a local class's function holds it: the innermost, which is last)
        if (f->token <= s.lambda && s.lambda < f->endToken)
          in = f;
    if (!in)
      in = variableAround(s.file->decls, s.lambda);
    return in ? Unit{this->canonical(in), s.lambda} : Unit{};
  }

  // Which variables' function values go where: a lambda given to a parameter, the parameter to a data member, a list of
  // functions to a range for's variable. One pass over the program, made when the first call through a value asks.
  void knowStores()
  {
    std::call_once(this->shared->storesKnown, [&] { this->findStores(); });
  }

  void findStores()
  {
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
      std::vector<std::pair<Holder, Holder>> between; // to, from
      std::vector<std::pair<Holder, Stored>> values;
    };
    // A template's code as it is written is no instance's: its copies are read, each with its instance's types, which keep one
    // instance's values out of another's variables. (One with no instance is read as written: nothing calls it.)
    std::unordered_map<const Node*, StoreContext> copies;
    std::unordered_set<Place, PlaceHash> instantiated;
    for (const auto& [function, instances] : this->shared->instances)
      for (const Instance& i : instances.list)
      {
        copies[i.body] = {i.args, i.source && i.source->parent && i.source->parent->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(i.source->parent) : nullptr};
        if (i.source)
          instantiated.insert(placeOf(i.source));
      }
    auto asWritten = [&](Node* n)
    {
      if (n->kind != NodeKind::FunctionDecl)
        return false;
      auto* f = static_cast<FunctionDecl*>(n);
      return isTemplated(f) && instantiated.count(placeOf(f)) != 0;
    };
    this->server.knowStatics(); // (made before the threads that ask it)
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
          const StoreContext* in = nullptr;
          auto visit = [&](Node* n)
          {
            if (in || !asWritten(n))
              this->storesAt(file, n, in, edges.between, edges.values);
          };
          for (Decl* d : file->decls)
            forEachNodeExcept(d, visit, asWritten);
          for (Node* copy : parts[i].second)
          {
            auto known = copies.find(copy);
            in = known == copies.end() ? nullptr : &known->second;
            forEachNode(copy, visit);
            in = nullptr;
          }
        }
      });
    for (std::thread& t : threads)
      t.join();
    for (Edges& e : found)
    {
      for (auto& [to, from] : e.between)
        this->shared->storesFrom[to.place].push_back({to.type, from});
      for (auto& [to, value] : e.values)
        this->shared->storedIn[to.place].push_back({to.type, value});
    }
  }

  // The instance whose copy of a function's code is read for the values it stores: its arguments, and the class it is a
  // member of.
  struct StoreContext
  {
    TemplateArgs args;
    ClassDecl* owner = nullptr;
  };

  // A variable's type as it says whose variable it is: without its reference and qualifiers, null where it is not known.
  const Ty* heldType(const Ty* t)
  {
    return t && t->isKnown() && t->kind != TyKind::Pack && !this->types.isDependent(t) ? this->types.unqualified(strippedOf(t)) : nullptr;
  }

  const Ty* typeHere(Decl* d, const StoreContext* in) { return this->typeIn(d, in ? &in->args : nullptr); }

  // A called function's type with the arguments its call gives its template and its class, null where they are not known.
  const Ty* calledType(FunctionDecl* f, CallExpr* c, Expr* callee, const StoreContext* in)
  {
    const Ty* ft = this->global.typeOfDecl(f);
    if (ft && ft->kind == TyKind::Function && !this->types.isDependent(ft))
      return ft;
    TemplateArgs args;
    if (ClassDecl* owner = f->parent && f->parent->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(f->parent) : nullptr; owner && !instanceParamsOf(owner).empty())
    {
      Expr* base = callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(callee)->base : nullptr;
      const Ty* object = base ? strippedOf(base->ty) : nullptr;
      if (object && object->kind == TyKind::Pointer)
        object = object->inner;
      object = this->heldType(object);
      if (object && object->kind == TyKind::Class && object->decl == owner)
        args = this->global.classArgsOf(object);
      else if (!base && c->calleeClass && c->calleeClass->decl == owner)
        args = this->global.classArgsOf(c->calleeClass);
      else if (!base && in && in->owner == owner && callee->kind == NodeKind::NameExpr && static_cast<NameExpr*>(callee)->name.alone())
        args = in->args; // (a call on this object, or of its class's own)
      else
        return nullptr;
    }
    const std::vector<const Ty*> given = deducedArguments(c, f);
    for (size_t i = 0; i < given.size(); ++i)
      if (given[i])
        args.pairs.push_back({f->templateParams[i], given[i]});
    if (args.empty())
      return nullptr;
    ft = this->global.typeOfDeclIn(f, args);
    return ft && ft->kind == TyKind::Function && ft->args.size() == f->params.size() ? ft : nullptr;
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

  // The variable an expression's value is or is in (with the expression that names it), else the lambda or function it is.
  static void valueOf(const ParsedFile* file, Expr* e, const std::function<void(Decl*, Expr*)>& variable, const std::function<void(Stored)>& value, int depth = 0)
  {
    if (!e || depth > 12)
      return;
    auto again = [&](Expr* x) { valueOf(file, x, variable, value, depth + 1); };
    switch (e->kind)
    {
      case NodeKind::LambdaExpr: value({file, e->token, nullptr, e->token}); return;
      case NodeKind::NameExpr:
      case NodeKind::MemberExpr:
        if (Decl* d = resolvedOf(e); d && (d->kind == NodeKind::VariableDecl || d->kind == NodeKind::ParamDecl))
          variable(d, e);
        else if (d && d->kind == NodeKind::FunctionDecl)
          value({file, NO_LAMBDA, d, e->token});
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

  // (A static data member defined outside its class is one variable. Asked from several threads: `canonical` keeps what it
  // finds, the server's does not.)
  Place placeOfVariable(const Decl* d) { return placeOf(isLocal(d) ? d : this->server.canonical(this->global, const_cast<Decl*>(d))); }

  // The elements of a brace list: an array's and a container's go to its variable, a struct's to its data members.
  void listed(BraceInitExpr* list, const Ty* t, Decl* to, const std::function<void(Expr*, Decl*, const Ty*)>& flows, int depth = 0)
  {
    const Ty* whole = t;
    t = t && t->isKnown() ? this->types.unqualified(strippedOf(t)) : nullptr;
    ClassDecl* c = t && t->kind == TyKind::Class ? this->classOf(t) : nullptr;
    const bool library = c && c->file && c->file->isLibrary;
    size_t k = 0;
    auto element = [&](const Ty* type, Decl* target)
    {
      Expr* e = list->args[k++];
      if (!e || depth > 8)
        return;
      if (e->kind == NodeKind::BraceInitExpr)
        this->listed(static_cast<BraceInitExpr*>(e), type, target, flows, depth + 1);
      else
        flows(e, target, type);
    };
    if (c && !library)
    {
      const TemplateArgs own = instanceParamsOf(c).empty() ? TemplateArgs{} : this->global.classArgsOf(t);
      for (Decl* m : c->members)
        if (m->kind == NodeKind::VariableDecl && !(m->flags & DF_Static) && k < list->args.size())
          element(this->typeIn(m, &own), m);
      return;
    }
    const Ty* inner = t && t->kind == TyKind::Array ? t->inner : library && t->args.size() > 0 && this->nameOf(c).find("Map") == std::string::npos ? t->args[0] : nullptr;
    // (a container's elements are in its variable: the type that says whose it is is the container's)
    while (k < list->args.size())
      if (Expr* e = list->args[k++]; e && depth <= 8)
      {
        if (e->kind == NodeKind::BraceInitExpr)
          this->listed(static_cast<BraceInitExpr*>(e), inner, to, [&](Expr* from, Decl* target, const Ty* type) { flows(from, target, target == to ? whole : type); }, depth + 1);
        else
          flows(e, to, whole);
      }
  }

  // The arguments a class's constructor is given.
  void storesInConstruction(const Ty* t, Span<Expr*> args, const std::function<void(Expr*, Decl*, const Ty*)>& flows)
  {
    t = t && t->isKnown() ? this->types.unqualified(strippedOf(t)) : nullptr;
    ClassDecl* c = t && t->kind == TyKind::Class && !this->types.isDependent(t) ? this->classOf(t) : nullptr;
    if (!c || (c->file && c->file->isLibrary) || std::none_of(args.begin(), args.end(), [&](Expr* a) { return a && (a->kind == NodeKind::LambdaExpr || holdsFunction(a->ty)); }))
      return;
    std::vector<const Ty*> given;
    for (Expr* a : args)
      given.push_back(a && a->ty && a->ty->isKnown() ? argumentType(a, a->ty, this->types) : nullptr);
    if (std::any_of(given.begin(), given.end(), [](const Ty* a) { return a == nullptr; }))
      return;
    TemplateArgs own = instanceParamsOf(c).empty() ? TemplateArgs{} : this->global.classArgsOf(t);
    if (FunctionDecl* f = this->global.chooseConstructor(t, given))
    {
      // (its parameters' types in this class's instance, and with what its own template takes from the arguments)
      const Ty* ft = this->global.typeOfDecl(f);
      if (ft && this->types.isDependent(ft))
      {
        if (!f->templateParams.empty())
          this->global.deduceArgs(f, given, own);
        ft = own.empty() ? nullptr : this->global.typeOfDeclIn(f, own);
      }
      if (!ft || ft->kind != TyKind::Function || ft->args.size() != f->params.size())
        ft = nullptr;
      for (size_t i = 0; i < args.size() && i < f->params.size(); ++i)
        flows(args[i], f->params[i], ft ? ft->args[i] : nullptr);
      return;
    }
    size_t k = 0;
    for (Decl* m : c->members)
      if (m->kind == NodeKind::VariableDecl && !(m->flags & DF_Static) && k < args.size())
        flows(args[k++], m, this->typeIn(m, &own));
  }

  // in: the instance whose copy the node is in, null for code as it is written. type (flows): the type of the variable the
  // value goes to, there.
  void storesAt(const ParsedFile* file, Node* n, const StoreContext* in, std::vector<std::pair<Holder, Holder>>& between, std::vector<std::pair<Holder, Stored>>& values)
  {
    std::function<void(Expr*, Decl*, const Ty*)> flows = [&](Expr* from, Decl* to, const Ty* type)
    {
      if (from && to && from->kind == NodeKind::BraceInitExpr)
      {
        this->listed(static_cast<BraceInitExpr*>(from), type ? type : this->global.typeOfDecl(to), to, flows);
        return;
      }
      if (!from || !to || (!holdsFunction(from->ty) && from->kind != NodeKind::LambdaExpr))
        return;
      const Holder into{this->placeOfVariable(to), this->heldType(type)};
      valueOf(file, from, [&](Decl* d, Expr* named) { if (Holder h{this->placeOfVariable(d), this->heldType(named->ty)}; h.place != into.place) between.push_back({into, h}); },
              [&](Stored s) { values.push_back({into, s}); });
    };
    auto into = [&](Expr* from, Expr* to) { valueOf(file, to, [&](Decl* d, Expr* named) { flows(from, d, named->ty); }, [](Stored) {}); };
    switch (n->kind)
    {
      case NodeKind::VariableDecl: return flows(static_cast<VariableDecl*>(n)->init, static_cast<Decl*>(n), this->typeHere(static_cast<Decl*>(n), in));
      case NodeKind::RangeForStmt: return flows(static_cast<RangeForStmt*>(n)->range, static_cast<RangeForStmt*>(n)->var, this->typeHere(static_cast<RangeForStmt*>(n)->var, in));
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
          if (init.args.size() >= 1 && !init.member.empty())
            for (Decl* c = f->parent; c && c->kind == NodeKind::ClassDecl; c = nullptr)
              for (Decl* m : static_cast<ClassDecl*>(c)->members)
                if (m->kind == NodeKind::VariableDecl && symbolOf(m) == init.member.last().symbol)
                {
                  const Ty* type = this->typeHere(m, in);
                  if (init.args.size() == 1)
                    flows(init.args[0], m, type);
                  this->storesInConstruction(type, init.args, flows); // (a member of a class that takes them)
                }
        return;
      }
      case NodeKind::FunctionalCastExpr:
      {
        auto* c = static_cast<FunctionalCastExpr*>(n);
        this->storesInConstruction(c->ty, c->args, flows);
        return;
      }
      case NodeKind::NewExpr:
        if (auto* e = static_cast<NewExpr*>(n); e->ty && e->ty->kind == TyKind::Pointer)
          this->storesInConstruction(e->ty->inner, e->args, flows);
        return;
      case NodeKind::CallExpr:
      {
        auto* c = static_cast<CallExpr*>(n);
        Expr* callee = unparenthesized(c->callee);
        Decl* d = callee ? resolvedOf(callee) : nullptr;
        if (d && d->kind != NodeKind::FunctionDecl && d->kind != NodeKind::VariableDecl && d->kind != NodeKind::ParamDecl)
          this->storesInConstruction(c->ty, c->args, flows);
        if (!d || d->kind != NodeKind::FunctionDecl)
          return;
        auto* f = static_cast<FunctionDecl*>(d);
        bool library = f->file && f->file->isLibrary;
        const Ty* ft = this->calledType(f, c, callee, in);
        for (size_t i = 0; i < c->args.size(); ++i)
        {
          if (i < f->params.size())
            flows(c->args[i], f->params[i], ft && i < ft->args.size() ? ft->args[i] : nullptr);
          // (a list that takes it: `callbacks.push_back(callback)`)
          if (library && callee->kind == NodeKind::MemberExpr)
            into(c->args[i], static_cast<MemberExpr*>(callee)->base);
        }
        return;
      }
      default: return;
    }
  }

  // The lambdas and functions the program puts into a variable, through any number of others, by place; type: the
  // variable's in the instance asked, which takes those of that instance's variable alone.
  std::vector<Stored> valuesIn(const Decl* variable, const Ty* type)
  {
    this->knowStores();
    std::vector<Stored> out;
    std::unordered_set<Holder, HolderHash> seen{Holder{this->placeOfVariable(variable), this->heldType(type)}};
    std::vector<Holder> pending(seen.begin(), seen.end());
    while (!pending.empty())
    {
      Holder at = pending.back();
      pending.pop_back();
      auto same = [&](const Ty* there) { return !there || !at.type || there == at.type; };
      if (auto found = this->shared->storedIn.find(at.place); found != this->shared->storedIn.end())
        for (const auto& [there, s] : found->second)
          if (same(there) && std::none_of(out.begin(), out.end(), [&](const Stored& o) { return o.lambda == s.lambda && o.function == s.function && (s.function || o.file == s.file); }))
            out.push_back(s);
      if (auto found = this->shared->storesFrom.find(at.place); found != this->shared->storesFrom.end())
        for (const auto& [there, from] : found->second)
          if (same(there) && seen.insert(from).second)
            pending.push_back(from);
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
    if (!fresh || depth > 64)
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
          case NodeKind::CastExpr: e = static_cast<CastExpr*>(e)->operand; break;
          case NodeKind::NamedCastExpr: e = static_cast<NamedCastExpr*>(e)->operand; break;
          case NodeKind::NameExpr:
          {
            Decl* d = static_cast<NameExpr*>(e)->resolved;
            if (!d || d->kind != NodeKind::VariableDecl)
              return;
            // (a local reference is what it was given)
            if (auto* v = static_cast<VariableDecl*>(d); isLocal(d) && v->init && isMutableReference(v->type) && !(d->flags & DF_Static))
            {
              e = v->init;
              break;
            }
            add(d);
            return;
          }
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
              for (Decl* d : this->returnedThrough(this->canonical(f), depth + 1))
                add(d);
            return;
          }
          default: return;
        }
    };
    for (const FunctionDecl* f : this->codesRun(function))
      forEachNodeExcept(f->body, [&](Node* n) { if (n->kind == NodeKind::ReturnStmt) value(static_cast<ReturnStmt*>(n)->value); },
                        [](Node* n) { return n->kind == NodeKind::LambdaExpr || n->kind == NodeKind::ClassDecl; });
    return this->returned[function] = std::move(out);
  }

  // The same of a call: a virtual function's overrides give theirs too.
  std::vector<Decl*> returnedThrough(Decl* function, int depth = 0)
  {
    std::vector<Decl*> out = this->returnedVariables(function, depth);
    if (function->kind == NodeKind::FunctionDecl && isVirtual(function))
      if (ClassDecl* owner = this->ownerOf(function))
        for (Decl* target : std::vector<Decl*>(this->targetsOf(static_cast<FunctionDecl*>(function), owner)))
          if (target != function)
            for (Decl* d : std::vector<Decl*>(this->returnedVariables(target, depth)))
              if (std::find(out.begin(), out.end(), d) == out.end())
                out.push_back(d);
    return out;
  }

  // One body's walk: a unit's code, one instance's.
  struct Reader
  {
    CallGraph& g;
    const Unit& unit;
    const FunctionDecl* f;
    Code& code;
    Found& out;
    const ParsedFile* file = nullptr; // the one the code read is written in
    const TemplateArgs* args = nullptr;
    const Ty* thisType = nullptr;
    ClassDecl* owner = nullptr;
    Decl* as = nullptr; // the class of `this`'s object, when known
    bool otherObject = false; // reading another class's data member's initializer: its `this` is another object
    std::unordered_set<const Node*> writtenElsewhere; // the writes in expressions read from other declarations
    std::unordered_map<const Node*, CallExpr*> callees;
    std::unordered_map<const Node*, std::string> goes;
    std::unordered_set<const Node*> leftOut;
    std::unordered_set<const Node*> returnedValues;
    // The types whose destructor is listed, and the classes a delete's derived ones are; at each place where sites are asked.
    std::set<std::pair<const void*, uint32_t>> destroyed;
    std::unordered_map<const Node*, const Ty*> returns; // the lambdas' return statements, with the type each gives
    std::unordered_set<const Node*> made;               // the initializers a variable's declaration makes its object of
    std::unordered_set<const Decl*> firstUses;
    // What is listed already, at each place where sites are asked: what is done, to which type, from which.
    enum class Done : uint8_t { Construct, CopyInit, Assign, Compare, Take, Default };
    std::set<std::tuple<Done, const void*, const void*, uint32_t>> listedOnce;
    bool again(Done what, const void* t, const void* from, uint32_t token) { return !this->listedOnce.insert({what, t, from, this->g.rules.sites ? token : 0u}).second; }
    int nesting = 0;
    std::vector<Call> destructions;
    // The copy of the function's code that is read where a part of it is code for each element of a list or a pack: typed
    // again for each. Null where no part is, or for code that has no such copy (a generic lambda's).
    FunctionDecl* own = nullptr;
    const TemplateArgs* instanceArgs = nullptr;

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

    const Ty* baseDeclaring(ClassDecl* c, const Ty* t, ClassDecl* declaring) { return this->g.baseDeclaring(c, t, declaring); }

    // Every base of a class that is an instance of the declaring template: a class of two (`Cell<A>, Cell<B>`) has a call
    // of that template's function on either.
    void basesDeclaring(ClassDecl* c, const Ty* t, ClassDecl* declaring, std::vector<const Ty*>& out, int depth = 0)
    {
      TemplateArgs own = this->argumentsOf(t, c);
      if (depth > 12 || (own.empty() && !instanceParamsOf(c).empty()))
        return;
      for (const ClassDecl::Base& b : c->bases)
        if (const Ty* type = !b.type ? nullptr : own.empty() ? this->g.global.typeOfAst(b.type, c) : this->g.global.typeOfAstIn(b.type, c, own))
          if (ClassDecl* base = this->g.classOf(type))
          {
            if (base == declaring)
              out.push_back(type);
            else
              this->basesDeclaring(base, type, declaring, out, depth + 1);
          }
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
      const std::vector<const Instance*>& list = this->g.instancesOf(callee);
      if (list.empty())
        return {nullptr};
      if (list.size() == 1)
        return {list[0]->body};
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
      std::vector<const Ty*> others; // (the other bases that are instances of the callee's class)
      if (ClassDecl* declaring = this->g.ownerOf(callee); declaring && !(callee->flags & DF_Static))
        if (ClassDecl* c = onThis ? this->owner : this->g.classOf(cls); c && c != declaring)
        {
          this->basesDeclaring(c, cls, declaring, others);
          for (const Ty*& other : others)
            other = plain(other);
          const Ty* base = this->baseDeclaring(c, cls, declaring);
          if (!base && cls && cls->kind == TyKind::Class && !cls->args.empty()) // (an owning pointer's object: `box->grow()` of a Box^)
            if (ClassDecl* pointee = this->g.classOf(cls->args[0]))
              base = pointee == declaring ? cls->args[0] : this->baseDeclaring(pointee, cls->args[0], declaring);
          cls = base ? plain(base) : cls;
        }
      Span<Decl*> params = callee->templateParams;
      if (FunctionDecl* defined = params.empty() ? nullptr : this->g.bodyOf(callee))
      {
        const auto& pairs = list[0]->args.pairs;
        if (defined->templateParams.size() == params.size() &&
            std::any_of(pairs.begin(), pairs.end(), [&](const auto& p) { return p.first == defined->templateParams[0]; }))
          params = defined->templateParams;
      }
      bool byArguments = std::any_of(given.begin(), given.end(), [](const Ty* t) { return t != nullptr; });
      auto ofClass = [&](const Instance* i)
      {
        const Ty* of = plain(i->thisType);
        return cls && (of == cls || std::find(others.begin(), others.end(), of) != others.end());
      };
      bool byClass = std::any_of(list.begin(), list.end(), ofClass);
      if (!byArguments && !byClass)
        return {nullptr};
      for (const Instance* i : list)
      {
        if (byClass && !ofClass(i))
          continue;
        bool fits = true;
        if (byArguments)
          for (size_t k = 0; k < params.size() && k < given.size(); ++k)
            for (const auto& [param, type] : i->args.pairs)
              if (given[k] && param == params[k] && type != given[k])
                fits = false;
        if (fits)
          out.push_back(i->body);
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
        given = deducedArguments(call, callee);
      bool onObject = sameObject && !(callee->flags & DF_Static) && this->unit.as && !this->otherObject;
      const Ty* of = nullptr;
      if (callee->flags & DF_Default)
        if (const Ty* t = this->bare(sameObject ? this->thisType : objectType); t && this->usable(t))
          if (ClassDecl* c = this->g.classOf(t); c && c == this->g.ownerOf(callee) && !instanceParamsOf(c).empty())
            of = t;
      auto runs = [&](Decl* function, const std::vector<const Ty*>& arguments, const Ty* ofObject)
      {
        for (const FunctionDecl* instance : this->instancesFor(function, arguments, objectType, sameObject))
          (how == How::Destruction ? this->destructions : this->out.calls)
            .push_back({Unit{function, NO_LAMBDA, onObject ? this->unit.as : nullptr, instance, ofObject}, file ? file : this->file, token, how, overrides, deletes, receiver, object, {}});
      };
      bool decided = true;
      const std::vector<Decl*> specializations = this->g.specializationsOf(callee, given, call && call->calleeClass ? call->calleeClass : sameObject ? this->thisType : objectType, decided);
      if (specializations.empty() || !decided)
        runs(callee, given, of);
      for (Decl* specialization : specializations)
        runs(specialization, {}, nullptr);
    }

    std::vector<const Ty*> writtenArguments(const QualifiedName& name) { return this->g.writtenArguments(name, const_cast<FunctionDecl*>(this->f), this->args); }

    // A call of a member function or a free one: what it runs, by what is known of its object.
    void called(Decl* function, uint32_t token, How how, CallExpr* call, Expr* object, bool qualified, bool implicitThis, const std::vector<const Ty*>& given = {},
                const QualifiedName* written = nullptr)
    {
      auto* f = static_cast<FunctionDecl*>(this->g.canonical(function));
      ClassDecl* declaring = this->g.ownerOf(f);
      if (!declaring || (f->flags & DF_Static))
      {
        // (one of the class instance the name is written in, `Strip<Grade>::make()`, else of its own class's)
        const Ty* in = declaring && written && !instanceParamsOf(declaring).empty() ? this->g.writtenClass(*written, token, const_cast<FunctionDecl*>(this->f), this->args) : nullptr;
        this->add(f, token, how, call, {}, nullptr, in ? in : declaring && declaring == this->owner ? this->thisType : nullptr, nullptr, nullptr, false, nullptr, given);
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
      const size_t first = this->out.calls.size();
      if (sameObject && this->as && !this->otherObject)
      {
        Decl* one = this->g.finalOverrider(static_cast<ClassDecl*>(this->as), f);
        one = one ? one : f;
        this->add(one, token, how, call, path, receiver, type, one == f ? nullptr : f, nullptr, true);
      }
      else
      {
        std::vector<Decl*> targets = this->g.targetsOf(f, c);
        if (targets.empty())
          this->out.unfollowed.push_back({this->file, token, Unfollowed::NoType});
        for (Decl* t : targets)
          this->add(t, token, how, call, path, receiver, type, t == f ? nullptr : f, nullptr, sameObject);
      }
      for (size_t i = first; i < this->out.calls.size(); ++i)
        this->out.calls[i].dispatched = true;
    }

    // ---- destructors ----

    const TemplateArgs argumentsOf(const Ty* t, ClassDecl* c) { return this->g.argumentsOf(t, c); }

    // The destructors that destroying an object of a class runs first: the one it writes, else (it writes none) those of its
    // data members and bases. A std::UniquePtr's (a `T^`'s) also what deleting its object runs.
    void destroys(const Ty* t, uint32_t token, int depth = 0, Decl* deletes = nullptr)
    {
      while (t && t->kind == TyKind::Array)
        t = t->inner;
      if (t && t->kind == TyKind::Lambda && depth <= 16)
      {
        if (auto held = this->g.global.closureValueParts(t))
          for (const GlobalScope::ClosurePart& p : *held)
            this->destroys(p.type, token, depth + 1, deletes);
        return;
      }
      ClassDecl* c = t && !t->isReference() ? this->g.classOf(t) : nullptr;
      if (!c || depth > 16 || !this->destroyed.insert({this->g.types.unqualified(t), this->g.rules.sites ? token : 0u}).second)
        return;
      if (!t->args.empty() && t->args[0] && this->g.isUniquePointer(c))
        this->deletes(t->args[0], token, depth + 1);
      for (Decl* m : c->members)
        // (a class template's `= default` one: as if it wrote none, for its instance is known here)
        if (m->kind == NodeKind::FunctionDecl && isDestructor(m) && (!(m->flags & DF_Default) || instanceParamsOf(c).empty()))
        {
          this->add(m, token, How::Destruction, nullptr, {}, c, t, nullptr, deletes);
          return;
        }
      this->destroysMembers(c, t, token, depth, deletes);
    }

    // What a parameter given by value holds, at the function's end.
    void destroysParameter(Decl* p)
    {
      const Ty* t = this->g.typeIn(p, this->args);
      if (t && t->kind == TyKind::Pack)
        for (const Ty* each : t->args)
          this->destroys(each, p->token);
      else
        this->destroys(t, p->token);
    }

    void destroysMembers(ClassDecl* c, const Ty* t, uint32_t token, int depth, Decl* deletes = nullptr)
    {
      if (c->keyword == Kw::union_ && !c->isTypedUnion)
        return;
      this->parts(c, t, [&](const Ty* type, Decl*) { this->destroys(type, token, depth + 1, deletes); });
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
        return this->destroys(t ? this->g.types.unqualified(t) : nullptr, token, depth); // (a lambda's object)
      bool polymorphic = this->isPolymorphic(c), decided = polymorphic && this->g.typesDecide(c);
      if (!decided)
        this->destroys(t, token, depth);
      if (!polymorphic)
        return;
      for (ClassDecl* x : decided ? this->g.rules.types : this->g.derivedOf(c))
        if (decided ? this->g.isOrDerives(x, c) : !this->g.leftOutByTypes(x))
          if (this->destroyed.insert({x, this->g.rules.sites ? token : 0u}).second)
          {
            // (a class template's members are its instances': those known by a function of theirs; where none is, the
            // place is one whose types are not known)
            if (!instanceParamsOf(x).empty())
            {
              auto known = this->g.shared->objects.find(x);
              if (known == this->g.shared->objects.end())
                this->untyped(token);
              else
              {
                std::map<std::string, const Ty*> named; // (by name: they are kept in the order of addresses)
                for (const Ty* instance : known->second)
                  named.emplace(this->g.types.toString(instance, this->g.program.symbols), instance);
                for (const auto& [name, instance] : named)
                  this->destroys(instance, token, depth + 1, x == c ? nullptr : c);
                continue;
              }
            }
            bool written = false;
            for (Decl* m : x->members)
              if (m->kind == NodeKind::FunctionDecl && isDestructor(m))
                this->add(m, token, How::Destruction, nullptr, {}, c, nullptr, nullptr, x == c ? nullptr : c), written = true;
            if (!written)
              this->destroysMembers(x, nullptr, token, depth, x == c ? nullptr : c);
          }
    }

    // A returned value, which initializes the function's result: a local is moved out, or made there.
    void gives(const Ty* to, Expr* value)
    {
      Expr* e = unparenthesized(value);
      Decl* d = e && e->kind == NodeKind::NameExpr ? resolvedOf(e) : nullptr;
      if (d && (d->kind == NodeKind::VariableDecl || d->kind == NodeKind::ParamDecl) && isLocal(d) && !(d->flags & DF_Static) && to && !to->isReference())
        if (const Ty* t = this->g.typeIn(d, this->args); this->usable(t) && t->kind != TyKind::LRef)
        {
          // (a const local cannot be moved from: it is copied)
          const Ty* object = strippedOf(t);
          this->takes(to, object && object->isConst ? this->g.types.lref(object) : this->g.types.rref(this->bare(t)), value->token);
          return;
        }
      this->initialized(to, value, value->token);
      if (const Ty* from = to ? this->typeOf(value) : nullptr; from && !from->isReference() && !from->isBraceList() && this->bare(from) != this->bare(to))
        this->destroys(this->bare(from), value->token); // (what the result is made from is a temporary)
    }

    // ---- what code runs without naming it: constructions, copies, assignments, conversions ----

    using Types = std::vector<const Ty*>;

    bool usable(const Ty* t) const { return t && t->isKnown() && t->kind != TyKind::Pack && !this->g.types.isDependent(t); }

    const Ty* bare(const Ty* t) const { return t ? this->g.types.unqualified(strippedOf(t)) : nullptr; }

    static const Ty* elementOf(const Ty* t)
    {
      while (t && t->kind == TyKind::Array)
        t = t->inner;
      return t;
    }

    // An expression's type as overload resolution takes it (an lvalue as a reference), null where it is not known.
    const Ty* typeOf(Expr* e)
    {
      if (e && e->kind == NodeKind::BraceInitExpr && !static_cast<BraceInitExpr*>(e)->text)
        return braceListType(e, this->g.global.braceListDecl(), this->g.types);
      return e && this->usable(e->ty) ? argumentType(e, e->ty, this->g.types) : nullptr;
    }

    // Whether an object of one type is, or derives from, one of another: two instances of one template are not each other.
    bool isOrDerives(const Ty* from, const Ty* to)
    {
      ClassDecl* a = this->g.classOf(from);
      ClassDecl* b = this->g.classOf(to);
      return a && b && (a == b ? this->bare(from) == this->bare(to) || this->hasBase(a, this->bare(from), this->bare(to)) : this->g.isOrDerives(a, b));
    }

    // Whether a class instance has another instance among its bases: a template that derives from an instance of itself
    // (`Tuple<H, T...> : Tuple<T...>`).
    bool hasBase(ClassDecl* c, const Ty* t, const Ty* base)
    {
      std::vector<std::pair<ClassDecl*, const Ty*>> pending{{c, t}}; // (each once: a program with an error may have a class that is its own base)
      std::unordered_set<const Ty*> met{t};
      for (size_t i = 0; i < pending.size() && pending.size() < 1024; ++i)
      {
        std::tie(c, t) = pending[i];
        const TemplateArgs arguments = this->argumentsOf(t, c);
        if (arguments.empty() && !instanceParamsOf(c).empty())
          continue;
        for (const ClassDecl::Base& b : c->bases)
          if (const Ty* type = this->baseType(b, c, arguments))
          {
            type = this->bare(type);
            if (type == base)
              return true;
            if (ClassDecl* x = this->g.classOf(type); x && met.insert(type).second)
              pending.push_back({x, type});
          }
      }
      return false;
    }

    // The conversion operator an enumeration or an explicit type writes; contextual: a condition or a cast, which takes one
    // that is not implicit. to: null for any implicit one of an explicit type.
    FunctionDecl* enumConversion(const Ty* from, const Ty* to, bool contextual)
    {
      from = this->bare(from);
      if (!from || from->kind != TyKind::Enum || !from->decl)
        return nullptr;
      Decl* defined = this->g.global.definitionOf(from->decl);
      auto* e = static_cast<EnumDecl*>(defined && defined->kind == NodeKind::EnumDecl ? defined : from->decl);
      FunctionDecl* other = nullptr;
      for (Decl* m : e->members)
        if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Conversion) && (contextual || (m->flags & DF_Implicit)))
        {
          const Ty* ft = this->g.typeIn(m, this->args);
          if (ft && ft->kind == TyKind::Function && to && this->bare(ft->inner) == this->bare(to))
            return static_cast<FunctionDecl*>(m);
          if ((m->flags & DF_Implicit) && e->isExplicitType)
            other = static_cast<FunctionDecl*>(m);
        }
      return other;
    }

    // The types of arguments, a pack's expansion element by element; false where one is not known.
    bool typesOf(Span<Expr*> list, Types& out)
    {
      for (Expr* a : list)
      {
        const Ty* pack = a && a->ty && a->ty->kind == TyKind::Pack ? a->ty : nullptr;
        const Expr* pattern = a ? expansionPattern(a) : nullptr;
        if (!pack && pattern && pattern != a && pattern->ty && pattern->ty->kind == TyKind::Pack)
          pack = pattern->ty;
        if (!pack)
        {
          const Ty* t = this->typeOf(a);
          if (!t)
            return false;
          out.push_back(t);
          continue;
        }
        for (const Ty* t : pack->args)
        {
          if (!this->usable(t))
            return false;
          out.push_back(argumentType(pattern, t, this->g.types));
        }
      }
      return true;
    }

    // A place where a call may be made that the types known here do not say.
    // (A template's code without an instance never runs.)
    void untyped(uint32_t token)
    {
      if (this->args || (this->f->templateParams.empty() && (!this->owner || instanceParamsOf(this->owner).empty())))
        this->out.unfollowed.push_back({this->file, token, Unfollowed::Untyped});
    }

    const Ty* baseType(const ClassDecl::Base& b, ClassDecl* c, const TemplateArgs& own)
    {
      return !b.type ? nullptr : own.empty() ? this->g.global.typeOfAst(b.type, c) : this->g.global.typeOfAstIn(b.type, c, own);
    }

    // What a class's objects are made of: its bases, then its data members (a tagged union's: its alternatives); part(type,
    // the data member's declaration or null).
    template<class Part>
    void parts(ClassDecl* c, const Ty* t, Part&& part)
    {
      TemplateArgs own = this->argumentsOf(t, c);
      if (own.empty() && !instanceParamsOf(c).empty())
        return; // (a template's members have their types in its instances)
      for (const ClassDecl::Base& b : c->bases)
        if (const Ty* type = this->baseType(b, c, own))
          part(type, nullptr);
      if (c->isTypedUnion)
      {
        for (Decl* a : c->alternatives)
          if (a)
            part(this->g.typeIn(a, &own), a);
      }
      for (Decl* m : c->members)
        if (m->kind == NodeKind::VariableDecl && !(m->flags & DF_Static) && std::find(c->alternatives.begin(), c->alternatives.end(), m) == c->alternatives.end())
          part(this->g.typeIn(m, &own), m);
    }

    // A class's member function of a name that takes arguments, or its nearest base's; in: the type it was found in.
    FunctionDecl* memberTaking(const Ty* t, std::string_view name, const Types& given, const Ty*& in, int depth = 0)
    {
      // (a const object's call takes the const overload)
      const Ty* object = strippedOf(t);
      const bool isConst = object && object->isConst;
      t = this->bare(t);
      ClassDecl* c = this->g.classOf(t);
      if (!c || depth > 12)
        return nullptr;
      std::vector<FunctionDecl*> candidates;
      for (Decl* m : c->members)
        if (m->kind == NodeKind::FunctionDecl && this->g.nameOf(m) == name)
          candidates.push_back(static_cast<FunctionDecl*>(m));
      TemplateArgs own = this->argumentsOf(t, c);
      if (!candidates.empty())
        if (FunctionDecl* chosen = this->g.global.chooseOverload(candidates, given, own, this->g.types.lref(isConst ? this->g.types.qualified(t, true, false) : t)))
        {
          in = t;
          return chosen;
        }
      for (const ClassDecl::Base& b : c->bases)
        if (const Ty* type = this->baseType(b, c, own))
          if (FunctionDecl* chosen = this->memberTaking(isConst ? this->g.types.qualified(type, true, false) : type, name, given, in, depth + 1))
            return chosen;
      return nullptr;
    }

    // The same of the class alone: its implicit operator= hides its bases'.
    FunctionDecl* ownTaking(const Ty* t, std::string_view name, const Types& given, const Ty*& in)
    {
      FunctionDecl* f = this->memberTaking(t, name, given, in);
      return f && in == this->bare(t) ? f : nullptr;
    }

    // A call the code makes of a member function without a written one, on an object of type in.
    const Ty* runs(FunctionDecl* f, const Ty* in, const Types& given, How how, uint32_t token)
    {
      TemplateArgs args = in ? this->argumentsOf(this->bare(in), this->g.classOf(in)) : TemplateArgs{};
      Types own = this->deduced(f, given, args);
      ClassDecl* c = in ? this->g.classOf(in) : nullptr;
      std::vector<Decl*> targets = c && isVirtual(f) ? this->g.targetsOf(static_cast<FunctionDecl*>(this->g.canonical(f)), c) : std::vector<Decl*>{f};
      for (Decl* target : targets)
        this->add(target, token, how, nullptr, {}, c, in ? this->bare(in) : nullptr, target == f || targets.size() == 1 ? nullptr : f, nullptr, false, this->file, own);
      withArguments(f, own, args);
      this->passes(f, args, given, token);
      const Ty* ft = this->functionType(f, args);
      return ft ? ft->inner : nullptr;
    }

    const Ty* functionType(Decl* f, const TemplateArgs& args)
    {
      const Ty* ft = args.empty() ? this->g.global.typeOfDecl(f) : this->g.global.typeOfDeclIn(f, args);
      return ft && ft->kind == TyKind::Function ? ft : nullptr;
    }

    // What giving a function its arguments runs: their conversions and copies into its parameters, and the default arguments
    // of those left out, which the caller evaluates.
    void passes(Decl* callee, const TemplateArgs& args, const Types& given, uint32_t token)
    {
      auto* f = static_cast<FunctionDecl*>(callee);
      if (const Ty* ft = this->functionType(f, args))
        for (size_t i = 0; i < ft->args.size() && i < given.size(); ++i)
        {
          this->takes(ft->args[i], given[i], token);
          for (size_t k = i + 1; k < ft->args.size(); ++k)
            if (this->makesNew(ft->args[k], k < given.size() ? given[k] : nullptr))
            {
              this->destroys(ft->args[i], token); // (when that one's throws, else in the function)
              break;
            }
        }
      for (size_t i = given.size(); i < f->params.size(); ++i)
        this->defaults(f, i, token, args);
    }

    // (token: the call's; args: the function's)
    void defaults(FunctionDecl* f, size_t i, uint32_t token, const TemplateArgs& args)
    {
      if (i < f->params.size() && f->params[i] && f->params[i]->kind == NodeKind::ParamDecl && f->file)
        if (auto* p = static_cast<ParamDecl*>(f->params[i]); p->defaultValue)
        {
          // (once for each type the parameter has: a template's instances have defaults of their own)
          const Ty* to = args.empty() ? this->g.typeIn(p, this->args) : this->g.global.typeOfDeclIn(p, args);
          if (this->again(Done::Default, p, to, 0))
            return;
          this->elsewhere(p->defaultValue, f->file);
          if (const Ty* from = this->typeOf(p->defaultValue))
            this->takes(to, from, token);
          else if (Expr* value = unparenthesized(p->defaultValue); value && value->kind == NodeKind::FunctionalCastExpr && static_cast<FunctionalCastExpr*>(value)->args.empty() && this->usable(to))
            this->constructs(this->bare(to), {}, false, token); // (`T value = T()`, whose type the template's text does not say)
          else if (!args.empty())
            this->untyped(token);
          if (i + 1 < f->params.size())
            this->destroys(to, token);
        }
    }

    // Whether giving a parameter its argument makes an object of a class.
    bool makesNew(const Ty* to, const Ty* from) { return this->g.classOf(this->bare(to)) && (!to->isReference() || !from || this->bare(to) != this->bare(from)); }

    // Whether evaluating an expression may run a function, which may throw.
    static bool mayRun(Expr* e)
    {
      bool runs = false;
      if (e)
        forEachNode(e, [&](Node* n)
        {
          runs = runs || n->kind == NodeKind::CallExpr || n->kind == NodeKind::NewExpr || n->kind == NodeKind::FunctionalCastExpr || n->kind == NodeKind::BraceInitExpr ||
                 n->kind == NodeKind::LambdaExpr || (n->kind == NodeKind::BinaryExpr && static_cast<BinaryExpr*>(n)->callee) || n->kind == NodeKind::DefaultArgumentExpr ||
                 (n->kind == NodeKind::UnaryExpr && static_cast<UnaryExpr*>(n)->callee) || (n->kind == NodeKind::IndexExpr && static_cast<IndexExpr*>(n)->callee);
        });
      return runs;
    }

    // An expression written in another place (a default argument, a data member's initializer) that this code evaluates.
    void elsewhere(Expr* e, const ParsedFile* in)
    {
      if (!in || !in->tokens || this->nesting > 12)
        return;
      ++this->nesting;
      const ParsedFile* here = std::exchange(this->file, in);
      this->writesOf(e);
      this->read(e);
      this->file = here;
      --this->nesting;
    }

    // (Code::writes is of the function's own nodes)
    void writesOf(Expr* e)
    {
      if (!e)
        return;
      WriteFinder writes;
      writes.symbols = this->g.program.symbols;
      forEachNode(e, [&](Node* n) { writes.visit(n); });
      writes.finish();
      this->writtenElsewhere.insert(writes.written.begin(), writes.written.end());
    }

    // What an object or a reference of type to runs when a value of type from (an lvalue as a reference) initializes it.
    // direct: not a copy-initialization (`T(x)`), which an explicit constructor takes too.
    void takes(const Ty* to, const Ty* from, uint32_t token, bool direct = false)
    {
      if (!this->usable(to) || !from || !from->isKnown() || this->g.types.isDependent(from) || this->nesting > 12)
        return;
      const Ty* target = this->bare(to);
      const Ty* source = this->bare(from);
      if (source->isBraceList() && source->inner && target->kind == TyKind::Class && target->args.size() == 1 && target->decl == this->g.global.braceListDecl())
      {
        for (const Ty* t : source->inner->args)
          this->takes(target->args[0], t, token);
        this->destroys(target->args[0], token); // (the list's elements)
        return;
      }
      if (source->isBraceList())
      {
        const Types elements = source->inner ? Types(source->inner->args.begin(), source->inner->args.end()) : Types();
        const Ty* element = nullptr;
        if (Decl* chosen = this->g.classOf(target) ? this->g.global.chooseListConstructor(target, source, nullptr, nullptr, &element) : nullptr)
        {
          this->add(chosen, token, How::Construction, nullptr, {}, this->g.classOf(target), target, nullptr, nullptr, false, this->file);
          for (const Ty* t : elements)
            this->takes(element, t, token);
          this->destroys(element, token); // (the list's elements)
        }
        else if (target->kind == TyKind::Array)
        {
          for (const Ty* t : elements)
            this->takes(target->inner, t, token);
          if (elements.size() < target->count)
            this->constructs(target, {}, false, token);
        }
        else
          this->constructs(target, elements, !direct && elements.size() == 1, token);
        if (to->isReference())
          this->destroys(target, token);
        return;
      }
      if (target == source || elementOf(target) == elementOf(source))
      {
        if (!to->isReference() && from->isReference())
          this->constructs(target, {from}, !direct, token);
        return;
      }
      ClassDecl* into = this->g.classOf(target);
      ClassDecl* of = this->g.classOf(source);
      if (into && of && this->isOrDerives(source, target))
      {
        if (!to->isReference())
          this->constructs(target, {from}, !direct, token);
        return;
      }
      if (into && of && direct && to->isReference() && this->isOrDerives(target, source))
        return; // (a cast down to a reference: the object that is there)
      using Kind = GlobalScope::ConversionKind;
      auto converted = [&](Kind kind)
      {
        const Ty* in = nullptr;
        if (source->kind == TyKind::Enum && (into || target->kind != TyKind::Enum))
          if (FunctionDecl* f = this->enumConversion(source, target, direct))
          {
            this->runs(f, nullptr, {}, How::Conversion, token);
            return true;
          }
        FunctionDecl* f = of ? this->g.global.chooseConversion(from, kind == Kind::ToLvalue ? strippedOf(to) : target, kind, direct, &in, nullptr, direct) : nullptr;
        if (f)
        {
          const Ty* result = this->runs(f, in ? in : source, {}, How::Conversion, token);
          if (result && result->isReference() && !to->isReference() && into)
            this->constructs(target, {result}, !direct, token);
        }
        return f != nullptr;
      };
      if (to->kind == TyKind::LRef && !to->inner->isConst)
      {
        converted(Kind::ToLvalue);
        return;
      }
      if (!into)
      {
        if (!converted(Kind::ToType))
          this->constructs(target, {from}, !direct, token); // (an enum's constructor)
        return;
      }
      // (a constructor that takes it only by its conversion, as String's copy: the conversion is what runs)
      FunctionDecl* chosen = this->g.global.chooseConstructor(target, {from}, nullptr, nullptr, !direct);
      if (chosen && !(of && this->needsConversion(chosen, target, from)))
        this->constructs(target, {from}, !direct, token);
      else if (!converted(Kind::ToType))
        this->constructs(target, {from}, !direct, token);
      if (to->isReference())
        this->destroys(target, token);
    }

    // The same of an expression.
    void initialized(const Ty* to, Expr* e, uint32_t token, bool direct = false)
    {
      if (!e || !to)
        return;
      if (e->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(e)->text)
        return; // (a Text's pieces: textPieces)
      const Ty* from = this->typeOf(e);
      if (!from)
      {
        if (this->usable(to) && this->g.classOf(this->bare(to)) && !(e->ty && e->ty->kind == TyKind::Pack))
          this->untyped(token);
        return;
      }
      if (!to->isReference() && !from->isReference() && this->bare(to) == this->bare(from))
        this->returnedValues.insert(unparenthesized(e)); // (it is made there: no temporary)
      this->takes(to, from, token, direct);
    }

    // An object made with the arguments written: `T(a, b)`, `T{a, b}`, `new T(a)`, `T x(a)`, a constructor's initializer.
    // An argument a constructor of the class can take by a reference that is not const is written: the object may keep
    // the reference and write through it later (any constructor of as many parameters: which one is chosen from types).
    void boundByConstructor(ClassDecl* c, Span<Expr*> list)
    {
      if (!c)
        return;
      WriteFinder writes;
      for (Decl* m : c->members)
        if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor))
        {
          auto* constructor = static_cast<FunctionDecl*>(m);
          for (size_t i = 0; i < list.size() && i < constructor->params.size(); ++i)
            if (Decl* p = constructor->params[i]; p && p->kind == NodeKind::ParamDecl && list[i] && isMutableReference(static_cast<ParamDecl*>(p)->type) && !isConstValue(list[i]))
              writes.markWritten(list[i]);
        }
      this->writtenElsewhere.insert(writes.written.begin(), writes.written.end());
    }

    void makes(const Ty* t, Span<Expr*> list, bool braced, uint32_t token)
    {
      // (what is left out stands in the list as a default: its member's or parameter's own is read where it is written)
      size_t written = list.size();
      while (written > 0 && list[written - 1] && list[written - 1]->kind == NodeKind::DefaultArgumentExpr)
        --written;
      if (written < list.size())
        list = Span<Expr*>{list.begin(), uint32_t(written)};
      if (!this->usable(t))
        return;
      if (t->isReference()) // (it is bound to what is there)
      {
        if (list.size() == 1)
          this->initialized(t, list[0], token, true);
        return;
      }
      t = this->bare(t);
      this->boundByConstructor(this->g.classOf(t), list);
      if (braced && list.size() == 1 && list[0] && list[0]->kind == NodeKind::BraceInitExpr)
      {
        if (static_cast<BraceInitExpr*>(list[0])->text)
          return;
        this->initialized(t, list[0], token, true);
        return;
      }
      if (!braced && list.size() == 1 && list[0] && list[0]->kind == NodeKind::BraceInitExpr && !static_cast<BraceInitExpr*>(list[0])->text && this->g.classOf(t))
      {
        if (const Ty* from = this->typeOf(list[0])) // (`T({a, b})`: what a constructor takes)
          this->constructs(t, {from}, false, token);
        return;
      }
      if (t->kind == TyKind::Array)
      {
        for (Expr* e : list)
          this->initialized(t->inner, e, token);
        if (list.size() < t->count)
          this->constructs(t, {}, false, token);
        return;
      }
      if (ClassDecl* c = this->g.classOf(t); c && c->isTypedUnion && list.size() > 0 && c->tagEnum)
        if (Decl* tag = list[0] ? resolvedOf(unparenthesized(list[0])) : nullptr; tag && tag->kind == NodeKind::EnumeratorDecl)
        {
          // `U(U::Tag::Move, args...)`, as its creators make it
          TemplateArgs own = this->argumentsOf(t, c);
          const auto& tags = static_cast<EnumDecl*>(c->tagEnum)->enumerators;
          Expr** rest = list.size() > 1 ? &list[1] : nullptr;
          for (size_t i = 0; i < tags.size() && i < c->alternatives.size(); ++i)
            if (c->alternatives[i] && symbolOf(tags[i]) == symbolOf(tag))
              this->makes(this->g.typeIn(c->alternatives[i], &own), Span<Expr*>{rest, uint32_t(list.size() - 1)}, false, token);
          // (the data members beside the alternatives)
          this->parts(c, t, [&](const Ty* type, Decl* member)
          {
            if (member && std::find(c->alternatives.begin(), c->alternatives.end(), member) == c->alternatives.end())
              this->makesMember(static_cast<VariableDecl*>(member), type, c->file, token);
          });
          return;
        }
      if (list.size() == 1 && !expansionOf(list[0]))
      {
        this->initialized(t, list[0], token, true);
        return;
      }
      Types given;
      if (this->typesOf(list, given))
        this->constructs(t, given, false, token);
      else if (this->g.classOf(t))
        this->untyped(token);
    }

    // A data member as an object is made without a value for it.
    void makesMember(VariableDecl* v, const Ty* type, const ParsedFile* in, uint32_t token)
    {
      if (v->init)
        this->memberDefault(v, type, in);
      else if (type && !type->isReference())
        this->constructs(type, {}, false, token);
    }

    static bool expansionOf(const Expr* e) { return e && ((e->ty && e->ty->kind == TyKind::Pack) || (expansionPattern(e) && expansionPattern(e) != e)); }

    // An object of a class made from arguments of these types: the constructor chosen, else (the class writes none that
    // takes them) what making its data members and bases runs. One written `= default` makes those too.
    void constructs(const Ty* t, const Types& given, bool copyInit, uint32_t token)
    {
      t = this->bare(elementOf(strippedOf(t)));
      if (!t || !this->usable(t) || this->nesting > 12)
        return;
      if (given.size() < 2 && this->again(copyInit ? Done::CopyInit : Done::Construct, t, given.empty() ? nullptr : given[0], token))
        return;
      const Ty* from = given.size() == 1 && given[0] ? this->bare(elementOf(strippedOf(given[0]))) : nullptr;
      const bool moved = from && (!given[0]->isReference() || given[0]->kind == TyKind::RRef);
      // (a part of an object copied or moved, as its constructor is given it)
      auto partOf = [&](const Ty* whole)
      { const Ty* type = elementOf(whole); return moved ? this->g.types.rref(this->bare(type)) : this->g.types.lref(this->g.types.qualified(this->bare(type), given[0]->inner->isConst, false)); };
      ++this->nesting;
      if (t->kind == TyKind::Enum && from != t && this->g.global.enumWithConstructors(t))
        if (FunctionDecl* f = this->g.global.chooseConstructor(t, given, nullptr, nullptr, copyInit); f && !(f->flags & (DF_Delete | DF_Default)))
        {
          this->add(f, token, How::Construction, nullptr, {}, nullptr, t, nullptr, nullptr, false, this->file);
          this->passes(f, {}, given, token);
        }
      if (t->kind == TyKind::Lambda)
      {
        if (from == t)
          if (auto held = this->g.global.closureValueParts(t))
            for (const GlobalScope::ClosurePart& p : *held)
              if (this->usable(p.type))
                this->constructs(p.type, {partOf(p.type)}, false, token);
        --this->nesting;
        return;
      }
      ClassDecl* c = this->g.classOf(t);
      const bool copied = c && from && this->isOrDerives(from, t);
      if (c)
        this->constructsClass(c, t, given, copied, copyInit, token, partOf);
      --this->nesting;
    }

    // Whether the class's own copy, which it does not write, is taken before a constructor template: always for its own type,
    // but where the template takes any reference (`T&&`) and is given an lvalue that is not const.
    bool copiesBetter(FunctionDecl* f, const Ty* t, const Ty* from)
    {
      if (f->templateParams.empty() || this->bare(from) != this->bare(t))
        return false;
      const Ty* ft = this->g.global.typeOfDecl(f);
      const bool any = ft && ft->kind == TyKind::Function && ft->args.size() > 0 && ft->args[0]->kind == TyKind::RRef && ft->args[0]->inner->kind == TyKind::Param;
      return !(any && from->kind == TyKind::LRef && !from->inner->isConst);
    }

    // Whether a constructor takes an object of the class only by converting it to something else.
    bool needsConversion(FunctionDecl* f, const Ty* t, const Ty* from)
    {
      if (!f->templateParams.empty() || f->params.size() == 0)
        return false;
      const Ty* ft = this->functionType(f, this->argumentsOf(t, this->g.classOf(t)));
      return ft && ft->args.size() > 0 && this->usable(ft->args[0]) && !this->isOrDerives(this->bare(from), ft->args[0]);
    }

    template<class PartOf>
    void constructsClass(ClassDecl* c, const Ty* t, const Types& given, bool copied, bool copyInit, uint32_t token, PartOf&& partOf)
    {
      if (c == this->g.global.braceListDecl())
        return; // (an InitializerList is what a list is, not made by a function)
      const Ty* inherited = nullptr;
      if (FunctionDecl* chosen = this->g.global.chooseConstructor(t, given, nullptr, &inherited, copyInit); chosen && !(chosen->flags & DF_Delete) &&
          !(copied && (this->needsConversion(chosen, t, given[0]) || this->copiesBetter(chosen, t, given[0]))))
      {
        const Ty* in = inherited ? inherited : t;
        TemplateArgs args = this->argumentsOf(this->bare(in), this->g.classOf(in));
        Types own = this->deduced(chosen, given, args);
        this->add(chosen, token, How::Construction, nullptr, {}, c, in, nullptr, nullptr, false, this->file, own);
        if (!(chosen->flags & DF_Default))
        {
          withArguments(chosen, own, args);
          this->passes(chosen, args, given, token);
          if (inherited && this->bare(inherited) != t) // (a base's, `using super::super;`: the rest of the class is made as without one)
            this->parts(c, t, [&](const Ty* type, Decl* member)
            {
              if (member)
                this->makesMember(static_cast<VariableDecl*>(member), type, c->file, token);
              else if (type && this->bare(type) != this->bare(inherited))
                this->constructs(type, {}, false, token);
            });
          return;
        }
      }
      if (c->keyword == Kw::union_ && !c->isTypedUnion)
        return;
      const size_t before = this->out.calls.size();
      size_t k = 0;
      this->parts(c, t, [&](const Ty* type, Decl* member)
      {
        auto* v = static_cast<VariableDecl*>(member);
        if (c->isTypedUnion && !copied && std::find(c->alternatives.begin(), c->alternatives.end(), member) != c->alternatives.end())
        {
          if (member == c->alternatives[0]) // (the one it holds without a tag)
            this->constructs(type, {}, false, token);
          return;
        }
        if (copied)
        {
          if (type && !type->isReference())
            this->constructs(type, {partOf(type)}, false, token);
        }
        else if (k < given.size() && (member || given.size() > 1 || this->g.classOf(type) == this->g.classOf(this->bare(given[0]))))
          this->takes(type, given[k++], token);
        else if (member)
          this->makesMember(v, type, c->file, token);
        else if (type && !type->isReference())
          this->constructs(type, {}, false, token);
      });
      if (this->out.calls.size() > before) // (one that throws: the parts made before it)
        this->destroysMembers(c, t, token, 0);
    }

    // A data member's own initializer, which every constructor that leaves the member out runs.
    void memberDefault(VariableDecl* v, const Ty* type, const ParsedFile* in)
    {
      if (this->nesting > 12 || this->again(Done::Default, v, type, 0))
        return;
      const ParsedFile* here = std::exchange(this->file, in);
      const bool other = std::exchange(this->otherObject, this->otherObject || (v->parent && v->parent->kind == NodeKind::ClassDecl && v->parent != this->owner));
      ++this->nesting;
      this->writesOf(v->init);
      this->read(v->init);
      // (a class template's initializer is read as written: what depends on its parameters is not known here)
      if (v->init && v->parent && v->parent->kind == NodeKind::ClassDecl && !instanceParamsOf(static_cast<ClassDecl*>(v->parent)).empty() &&
          (!v->init->ty || !v->init->ty->isKnown() || this->g.types.isDependent(v->init->ty)))
        this->untyped(v->token);
      this->variable(v, type);
      --this->nesting;
      this->otherObject = other;
      this->file = here;
    }

    // What a variable's or data member's initializer makes of it.
    void variable(VariableDecl* v, const Ty* t)
    {
      if (!v->init || !this->usable(t))
        return;
      if (v->init->kind == NodeKind::FunctionalCastExpr && static_cast<FunctionalCastExpr*>(v->init)->type == v->type)
      {
        auto* c = static_cast<FunctionalCastExpr*>(v->init); // `T x(a)`
        this->made.insert(c);
        this->makes(t, c->args, c->braced, v->token);
      }
      else
        this->initialized(t, v->init, v->token, v->bracedInit);
    }

    // `a = b` of class objects without an operator= of the class's own that takes b: the bases and data members assigned.
    void assigns(const Ty* t, const Ty* from, uint32_t token)
    {
      t = this->bare(elementOf(strippedOf(t)));
      if (!t || !from || !this->usable(t) || !this->usable(from) || this->nesting > 12)
        return;
      ClassDecl* c = this->g.classOf(t);
      if (!c || this->again(Done::Assign, t, from, token))
        return;
      ++this->nesting;
      const Ty* source = this->bare(elementOf(strippedOf(from)));
      const Ty* in = nullptr;
      FunctionDecl* f = this->memberTaking(t, "operator=", {from}, in);
      const bool same = this->isOrDerives(source, t);
      if (f && same && (in != t || this->g.global.implicitAssignmentBeats(f, this->argumentsOf(in, this->g.classOf(in)), t, from)))
        f = nullptr;
      if (f)
        this->runs(f, in, {from}, How::Operator, token);
      if (!f || (f->flags & DF_Default))
      {
        if (same)
        {
          const bool moved = !from->isReference() || from->kind == TyKind::RRef;
          this->parts(c, t, [&](const Ty* type, Decl*)
          {
            if (!type || type->isReference())
              return;
            const Ty* one = this->bare(elementOf(this->bare(type)));
            const Ty* part = moved ? this->g.types.rref(one) : this->g.types.lref(this->g.types.qualified(one, true, false));
            this->assigns(type, part, token);
            if (c->isTypedUnion) // (another alternative than the one held: that destroyed, this made)
            {
              this->destroys(type, token);
              this->constructs(type, {part}, false, token);
            }
          });
        }
        else
        {
          this->takes(t, from, token);
          this->assigns(t, this->g.types.rref(t), token);
          this->destroys(t, token);
        }
      }
      --this->nesting;
    }

    // `a == b`, `a <=> b` of a class that writes none, or `= default`: those of its bases and data members.
    void compares(const Ty* t, const char* name, P punctuator, uint32_t token)
    {
      t = this->bare(elementOf(strippedOf(t)));
      ClassDecl* c = this->g.classOf(t);
      if (!c || !this->usable(t) || this->nesting > 12 || this->again(Done::Compare, t, name, token))
        return;
      ++this->nesting;
      this->parts(c, t, [&](const Ty* type, Decl*)
      {
        const Ty* part = this->bare(elementOf(strippedOf(type)));
        if (!this->usable(part) || part->kind == TyKind::Pointer)
          return;
        const Ty* operand = this->g.types.lref(this->g.types.qualified(part, true, false));
        if (!this->compared(operand, operand, name, punctuator, token, true) && this->g.classOf(part))
          this->toBuiltin(operand, this->g.types.intType(32, false), token);
      });
      --this->nesting;
    }

    // Whether a function's parameter is of the argument's own type.
    bool isExact(FunctionDecl* f, const Ty* in, size_t i, const Ty* given)
    {
      if (!f->templateParams.empty())
        return true;
      const Ty* ft = this->functionType(f, in ? this->argumentsOf(this->bare(in), this->g.classOf(in)) : TemplateArgs{});
      return ft && i < ft->args.size() && this->usable(ft->args[i]) && this->bare(ft->args[i]) == this->bare(given);
    }

    // One comparison: a member's, a free function's, either with the operands turned round, else the implicit one of a
    // struct; whether there is one. part: of an order made of its parts', where `<` and `==` give what a missing `<=>` would.
    bool compared(const Ty* left, const Ty* right, const char* name, P punctuator, uint32_t token, bool part = false)
    {
      if (!left || !right)
        return false;
      const bool one = this->bare(left) == this->bare(right);
      const Ty* sides[] = {left, right};
      auto hasOperators = [&](const Ty* t) { return this->g.classOf(this->bare(t)) || this->bare(t)->kind == TyKind::Enum; };
      // (one that takes the other operand as it is, before one it is converted for)
      for (const bool exact : {true, false})
        for (size_t i = 0; i < (one ? 1 : 2); ++i)
        {
          const Ty* a = sides[i];
          const Ty* b = sides[1 - i];
          const Ty* in = nullptr;
          if (FunctionDecl* f = hasOperators(a) ? this->memberTaking(a, name, {b}, in) : nullptr)
            if (!exact || this->isExact(f, in, 0, b))
            {
              this->runs(f, in, {b}, How::Operator, token);
              if (f->flags & DF_Default)
                this->compares(a, name, punctuator, token);
              return true;
            }
          if (hasOperators(a) || hasOperators(b))
            if (FunctionDecl* f = this->g.global.findFreeOperator(uint32_t(punctuator), a, b, const_cast<FunctionDecl*>(this->f)))
              if (!exact || (this->isExact(f, nullptr, 0, a) && this->isExact(f, nullptr, 1, b)))
              {
                this->runs(f, nullptr, {a, b}, How::Operator, token);
                return true;
              }
        }
      if (punctuator == P::Spaceship && part)
      {
        const bool less = this->compared(left, right, "operator<", P::Less, token);
        return this->compared(left, right, "operator==", P::EqEq, token) || less;
      }
      if (one && this->g.classOf(this->bare(left)) && punctuator == P::EqEq && (this->g.classOf(this->bare(left))->isTypedUnion || this->g.global.hasImplicitEquality(this->bare(left))))
      {
        this->compares(left, name, punctuator, token);
        return true;
      }
      return false;
    }

    // The operator an iteration step calls (`*it`, `++it`, `it == end`): a member, else a free function; its result's type.
    const Ty* steps(const Ty* iterator, const char* name, P punctuator, const Types& given, uint32_t token)
    {
      const Ty* in = nullptr;
      if (FunctionDecl* f = this->memberTaking(iterator, name, given, in))
        return this->runs(f, in, given, How::Operator, token);
      const Ty* object = this->g.types.lref(this->bare(iterator));
      if (FunctionDecl* f = this->g.global.findFreeOperator(uint32_t(punctuator), object, given.empty() ? nullptr : given[0], const_cast<FunctionDecl*>(this->f)))
      {
        Types both{object};
        both.insert(both.end(), given.begin(), given.end());
        return this->runs(f, nullptr, both, How::Operator, token);
      }
      return nullptr;
    }

    // `for (T x : range)` over a class: what the loop does with the iterators begin and end give, and with each element.
    void iterates(RangeForStmt* r)
    {
      const Ty* range = this->typeOf(r->range);
      if (!range)
        return;
      auto* v = static_cast<VariableDecl*>(r->var);
      const Ty* element = nullptr;
      auto typeOfRangeFunction = [&](FunctionDecl* f) -> const Ty*
      {
        TemplateArgs args;
        if (ClassDecl* c = r->rangeMembers ? this->g.classOf(range) : nullptr)
        {
          ClassDecl* declaring = this->g.ownerOf(f);
          const Ty* in = c == declaring ? this->bare(range) : declaring ? this->baseDeclaring(c, this->bare(range), declaring) : nullptr;
          args = in ? this->argumentsOf(this->bare(in), declaring) : TemplateArgs{};
        }
        else
          withArguments(f, this->deduced(f, {range}, {}), args);
        return this->functionType(f, args);
      };
      if (r->begin)
      {
        const Ty* ft = typeOfRangeFunction(r->begin);
        const Ty* iterator = ft && this->usable(ft->inner) ? this->bare(ft->inner) : nullptr;
        if (!iterator)
        {
          this->untyped(r->token);
          return;
        }
        if (iterator->kind == TyKind::Pointer)
          element = this->g.types.lref(iterator->inner);
        else if (this->g.classOf(iterator))
        {
          if (ft->inner->isReference())
            this->constructs(iterator, {ft->inner}, true, r->token);
          const Ty* ends = r->end ? typeOfRangeFunction(r->end) : nullptr;
          const Ty* other = this->g.types.lref(ends && this->usable(ends->inner) ? this->bare(ends->inner) : iterator);
          if (this->bare(other) != iterator)
            this->destroys(this->bare(other), r->token);
          element = this->steps(iterator, "operator*", P::Star, {}, r->token);
          this->steps(iterator, "operator++", P::PlusPlus, {}, r->token);
          this->compared(this->g.types.lref(iterator), other, "operator==", P::EqEq, r->token); // (a struct's own, where it writes none)
          this->destroys(iterator, r->token);
        }
      }
      else if (range->isBraceList() && range->inner)
      {
        element = this->bare(range->args[0]);
        for (const Ty* t : range->inner->args)
          this->takes(element, t, r->token);
        this->destroys(element, r->token);
        element = this->g.types.lref(element);
      }
      else if (const Ty* array = this->bare(range); array->kind == TyKind::Array)
        element = this->g.types.lref(array->inner);
      if (element && v && v->kind == NodeKind::VariableDecl)
        if (const Ty* t = this->g.typeIn(v, this->args))
        {
          this->takes(t, element, v->token);
          // (the value `*it` gives lives for the turn when the variable refers to it, and until the variable is made from it by a conversion)
          if (!element->isReference() && (t->isReference() || this->bare(t) != this->bare(element)))
            this->destroys(element, v->token);
        }
    }

    // `p->member` of a class object: its operator->, and that of what this gives.
    void arrow(MemberExpr* m)
    {
      const Ty* t = m->base ? m->base->ty : nullptr;
      for (int depth = 0; depth < 8 && this->usable(t) && this->g.classOf(this->bare(t)); ++depth)
      {
        const Ty* in = nullptr;
        const Types none;
        FunctionDecl* f = this->memberTaking(this->withConst(t, m->base), "operator->", none, in);
        if (!f)
          return;
        t = this->runs(f, in, none, How::Operator, m->token);
      }
    }

    const Ty* withConst(const Ty* t, const Expr*) { return t; }

    // Whether a class object in a condition is set: its operator bool, or another it converts to a bool by.
    void condition(Node* c)
    {
      const Ty* t = nullptr;
      if (c && c->kind == NodeKind::DeclStmt)
      {
        auto* d = static_cast<DeclStmt*>(c);
        if (d->decls.size() == 1 && d->decls[0]->kind == NodeKind::VariableDecl)
          t = this->g.typeIn(d->decls[0], this->args);
      }
      else if (c && c->kind >= NodeKind::NameExpr)
        t = static_cast<Expr*>(c)->ty;
      if (this->usable(t) && (this->g.classOf(this->bare(t)) || this->bare(t)->kind == TyKind::Enum))
        this->takes(this->g.types.boolType(), this->g.types.lref(strippedOf(t)), c->token, true);
    }

    // The class arguments of a member function that a call names, by its object or the class around the code.
    TemplateArgs memberArguments(Decl* f, Expr* callee, const Ty* calleeClass)
    {
      ClassDecl* declaring = this->g.ownerOf(f);
      if (!declaring)
        return {};
      const Ty* t = calleeClass;
      if (!t && callee->kind == NodeKind::MemberExpr)
      {
        Expr* base = static_cast<MemberExpr*>(callee)->base;
        t = isThis(base) ? this->thisType : base ? base->ty : nullptr;
      }
      else if (!t)
        t = this->thisType;
      t = this->bare(t);
      for (int depth = 0; t && depth < 4; ++depth)
      {
        if (t->kind == TyKind::Pointer)
          t = this->bare(t->inner);
        ClassDecl* c = this->g.classOf(t);
        if (!c)
          return {};
        if (c == declaring)
          return this->argumentsOf(t, c);
        if (const Ty* in = this->baseDeclaring(c, t, declaring))
          return this->argumentsOf(this->bare(in), declaring);
        t = t->args.empty() ? nullptr : this->bare(t->args[0]); // (an owning pointer's object)
      }
      return {};
    }

    // A written call's arguments, given to what it calls.
    void arguments(CallExpr* c, Expr* callee, Decl* f)
    {
      for (Expr* a : c->args)
        if (a && a->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(a)->text)
          this->textPieces(static_cast<BraceInitExpr*>(a));
      const bool builtin = !f && !c->callOperator && callee && callee->kind == NodeKind::NameExpr; // `f32(x)`
      if (builtin || (f && f->kind != NodeKind::FunctionDecl && f->kind != NodeKind::VariableDecl && f->kind != NodeKind::ParamDecl))
      {
        this->makes(c->ty, c->args, false, c->token); // (a class, an alias of one or a template's parameter)
        return;
      }
      TemplateArgs args;
      const Ty* ft = nullptr;
      FunctionDecl* called = c->callOperator ? c->callOperator : f && f->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(f) : nullptr;
      const Ty* value = callee ? this->bare(callee->ty) : nullptr;
      if (called && !(value && value->kind == TyKind::Lambda))
      {
        if (c->callOperator)
        {
          if (ClassDecl* of = this->g.classOf(value))
            if (ClassDecl* declaring = this->g.ownerOf(called))
              if (const Ty* in = of == declaring ? value : this->baseDeclaring(of, value, declaring))
                args = this->argumentsOf(this->bare(in), declaring);
        }
        else
          args = this->memberArguments(called, callee, c->calleeClass);
        withArguments(called, deducedArguments(c, called), args);
        ft = this->functionType(called, args);
      }
      else
      {
        called = nullptr;
        ft = value && value->kind == TyKind::Pointer ? this->bare(value->inner) : value;
        if (ft && ft->kind != TyKind::Function && ft->kind != TyKind::Lambda)
          ft = nullptr;
      }
      Types given;
      const bool known = this->typesOf(c->args, given);
      if (value && value->kind == TyKind::Lambda && value->decl && value->decl->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(value->decl)->lambda && known)
      {
        // (`auto` ones, whose types only its instances have: made of what they are given)
        const auto& params = static_cast<ClassDecl*>(value->decl)->lambda->params;
        for (size_t i = 0; i < params.size() && i < given.size(); ++i)
          if (auto* p = params[i] && params[i]->kind == NodeKind::ParamDecl ? static_cast<ParamDecl*>(params[i]) : nullptr;
              p && p->type && p->type->kind == NodeKind::AutoType && !p->isPack && given[i]->isReference())
            this->constructs(this->bare(given[i]), {given[i]}, true, c->token);
      }
      for (size_t i = 0; ft && i < ft->args.size() && i < (known ? given.size() : size_t(c->args.size())); ++i)
        if (known && (given.size() != c->args.size() || expansionOf(c->args[i])))
          this->takes(ft->args[i], given[i], c->token);
        else if (c->args[i] && c->args[i]->kind == NodeKind::DefaultArgumentExpr)
        {
          if (called)
            this->defaults(called, static_cast<DefaultArgumentExpr*>(c->args[i])->param, c->token, args);
        }
        else if (Expr* a = c->args[i])
        {
          this->initialized(ft->args[i], a, a->token);
          for (size_t k = i + 1; k < c->args.size(); ++k)
            if (mayRun(c->args[k]) || (k < ft->args.size() && known && this->makesNew(ft->args[k], given[k])))
            {
              this->destroys(ft->args[i], a->token); // (when that one's throws, else in the function)
              break;
            }
        }
      if (called)
        for (size_t i = known ? given.size() : size_t(c->args.size()); i < called->params.size(); ++i)
          this->defaults(called, i, c->token, args);
    }

    // The pieces a call gives a Text parameter: each names the library's function that writes it when the text is asked.
    void textPieces(BraceInitExpr* text)
    {
      for (Expr* e : text->args)
      {
        const Ty* pack = e && e->ty && e->ty->kind == TyKind::Pack ? e->ty : nullptr;
        Types types;
        if (pack)
          types.assign(pack->args.begin(), pack->args.end());
        else if (e)
          types.push_back(e->ty);
        for (const Ty* t : types)
          if (TextPieceKind piece = this->g.global.textPieceOf(pack ? expansionPattern(e) : e, t); piece.thunk)
          {
            const size_t first = this->out.calls.size();
            this->add(piece.thunk, e->token, How::Named, nullptr, {}, nullptr, nullptr, nullptr, nullptr, false, this->file, piece.type ? Types{piece.type} : Types{});
            for (size_t i = first; i < this->out.calls.size(); ++i)
              this->out.calls[i].writes = true;
          }
      }
    }

    // A thread's first use of a thread_local variable makes it.
    void firstUse(VariableDecl* v, uint32_t token)
    {
      if (auto* defined = static_cast<VariableDecl*>(this->g.global.definitionOf(v)); defined && hasTokens(defined))
        v = defined;
      if (!this->firstUses.insert(v).second || !hasTokens(v))
        return;
      const Ty* t = this->g.typeIn(v, nullptr);
      if (v->init)
        this->memberDefault(v, t, v->file);
      else if (t)
        this->constructs(t, {}, false, token);
    }

    // What a function written `= default` runs.
    void defaulted(FunctionDecl* f, const Ty* t)
    {
      const Ty* ft = this->g.typeIn(f, this->args);
      const Ty* from = ft && ft->kind == TyKind::Function && ft->args.size() == 1 ? ft->args[0] : nullptr;
      const std::string name = this->g.nameOf(f);
      if (isDestructor(f))
        this->destroysMembers(this->owner, t, f->token, 0);
      else if (name == "operator==")
        this->compares(t, "operator==", P::EqEq, f->token);
      else if (name == "operator<=>")
        this->compares(t, "operator<=>", P::Spaceship, f->token);
      else
        this->parts(this->owner, t, [&](const Ty* type, Decl* member)
        {
          if (!type || type->isReference())
            return;
          const Ty* part = !from ? nullptr : from->kind == TyKind::RRef ? this->g.types.rref(this->bare(type)) : this->g.types.lref(this->g.types.qualified(this->bare(type), true, false));
          auto* v = static_cast<VariableDecl*>(member);
          if (name == "operator=")
            this->assigns(type, part, f->token);
          else if (part)
            this->constructs(type, {part}, false, f->token);
          else if (member && v->init)
            this->memberDefault(v, type, this->owner->file);
          else
            this->constructs(type, {}, false, f->token);
        });
    }

    // A constructor's own work beside its body: the bases and data members made, by its initializers or their own.
    void constructor(const FunctionDecl* f)
    {
      if (!this->owner)
        return;
      const Ty* self = this->thisType ? this->bare(this->thisType) : instanceParamsOf(this->owner).empty() ? this->g.types.classType(this->owner, {}) : nullptr;
      auto namedBy = [&](uint32_t symbol) -> const FunctionDecl::CtorInit*
      {
        for (const FunctionDecl::CtorInit& init : f->ctorInits)
          if (!init.member.empty() && symbol != UINT32_MAX && init.member.last().symbol == symbol)
            return &init;
        return nullptr;
      };
      auto from = [&](const FunctionDecl::CtorInit* init, const Ty* type)
      {
        uint32_t token = nameToken(*this->file->tokens, init->member, f->token, f->body ? f->body->token : f->endToken);
        this->makes(type, init->args, init->braced, token == UINT32_MAX ? f->token : token);
      };
      const FunctionDecl::CtorInit* init = namedBy(symbolOf(this->owner));
      const bool ofBase = init && init->member.parts.size() > 1 &&
                          std::any_of(this->owner->bases.begin(), this->owner->bases.end(), [&](const ClassDecl::Base& b)
                                      { return b.type && b.type->kind == NodeKind::NamedType && static_cast<NamedType*>(b.type)->name.last().symbol == symbolOf(this->owner); });
      if (init && !ofBase)
      {
        if (self)
        {
          from(init, self); // (it gives the work to another constructor; when the body throws after it, the object is destroyed)
          this->destroys(self, f->token);
        }
        return;
      }
      TemplateArgs own = this->args ? *this->args : TemplateArgs{};
      const FunctionDecl::CtorInit* superInit = nullptr;
      for (const FunctionDecl::CtorInit& init : f->ctorInits)
        if (!init.member.empty() && init.member.last().symbol != UINT32_MAX && this->g.program.symbols->name(init.member.last().symbol) == "super")
          superInit = &init;
      bool first = true;
      for (const ClassDecl::Base& b : this->owner->bases)
        if (const Ty* type = this->baseType(b, this->owner, own))
        {
          const FunctionDecl::CtorInit* init = first ? superInit : nullptr;
          first = false;
          if (!init && b.type->kind == NodeKind::NamedType)
            init = namedBy(static_cast<NamedType*>(b.type)->name.last().symbol);
          if (!init && this->g.classOf(type))
            init = namedBy(symbolOf(this->g.classOf(type)));
          if (init)
            from(init, type);
          else
            this->constructs(type, {}, false, f->token);
        }
      if (this->owner->isTypedUnion && this->owner->alternatives.size() > 0 && this->owner->alternatives[0])
        this->constructs(this->g.typeIn(this->owner->alternatives[0], this->args), {}, false, f->token);
      for (Decl* m : this->owner->members)
        if (m->kind == NodeKind::VariableDecl && !(m->flags & DF_Static) && std::find(this->owner->alternatives.begin(), this->owner->alternatives.end(), m) == this->owner->alternatives.end())
        {
          const Ty* type = this->g.typeIn(m, this->args);
          if (const FunctionDecl::CtorInit* init = namedBy(symbolOf(m)))
            from(init, type);
          else if (auto* v = static_cast<VariableDecl*>(m); v->init)
            this->memberDefault(v, type, this->owner->file);
          else if (type && !type->isReference())
            this->constructs(type, {}, false, f->token);
        }
      this->unwinds = !this->g.global.isNoexcept(const_cast<FunctionDecl*>(f), own);
      this->unwound = self;
    }

    // When a member's making, an initializer or the body throws: what was made is destroyed.
    bool unwinds = false;
    const Ty* unwound = nullptr;
    void unwind(const FunctionDecl* f)
    {
      if (this->unwinds && !this->out.calls.empty())
        this->destroysMembers(this->owner, this->unwound, f->token, 0);
    }

    // ---- code for each element of a list or a pack ----

    // The code read for one element: its types, its branches.
    template<class Body>
    void element(const TemplateArgs& bound, bool pack, const std::vector<Stmt*>& path, Body&& body)
    {
      this->g.global.retypeFor(this->own, bound, this->thisType ? this->bare(this->thisType) : nullptr, pack, path.empty() ? nullptr : &path, this->rewrites);
      const TemplateArgs* around = std::exchange(this->args, &bound);
      std::unordered_set<const Node*> dead = this->code.dead;
      body();
      this->code.dead = std::move(dead);
      this->args = around;
    }

    // While the body of a `for constexpr` is read for one element: what typing it rewrites of its nodes, put back after it.
    Rewrites* rewrites = nullptr;

    // `for constexpr (auto m : members(T))`: its body for each.
    void eachElement(ForConstexprStmt* loop, const std::function<void(Stmt*)>& read)
    {
      const Ty* held = nullptr; // (`u[]`'s switch goes over the alternatives of the variable it binds)
      if (loop->list && loop->list->kind == NodeKind::CallExpr)
        if (auto* c = static_cast<CallExpr*>(loop->list); c->args.size() == 1 && c->args[0] && c->args[0]->kind == NodeKind::NameExpr)
          if (Decl* d = resolvedOf(c->args[0]); d && d->kind == NodeKind::VariableDecl)
            held = this->bare(this->g.typeIn(d, this->args));
      std::vector<const Ty*> elements;
      const TemplateArgs around = this->args ? *this->args : TemplateArgs{};
      if (!this->own || !this->g.global.forConstexprElementsIn(loop, this->own, around, held, elements) ||
          (!loop->elementBodies.empty() && loop->elementBodies.size() != elements.size()))
      {
        this->untyped(loop->token);
        read(loop->body);
        return;
      }
      std::vector<Stmt*> path;
      if (!this->own->body || !statementPath(this->own->body, loop, path))
        path.clear();
      Stmt* shared = loop->body;
      for (size_t i = 0; i < elements.size(); ++i)
      {
        if (!loop->elementBodies.empty())
          loop->body = loop->elementBodies[i];
        TemplateArgs bound = around;
        std::erase_if(bound.pairs, [&](const auto& p) { return p.first == loop->var; });
        bound.pairs.push_back({loop->var, elements[i]});
        ElementRewrites ofElement;
        Restore rewritesRestore(this->rewrites);
        this->rewrites = &ofElement;
        this->element(bound, false, path, [&] { read(loop->body); });
      }
      loop->body = shared;
    }

    // `f<Ts>(args)...`, `(f(args), ...)`: the pattern for each element of the packs it names.
    void eachElement(Expr* pattern, const std::function<void()>& read)
    {
      std::vector<Decl*> packs;
      auto add = [&](Decl* d)
      {
        if (std::find(packs.begin(), packs.end(), d) == packs.end())
          packs.push_back(d);
      };
      forEachNodeExcept(pattern, [&](Node* n)
      {
        const QualifiedName* name = n->kind == NodeKind::NameExpr ? &static_cast<NameExpr*>(n)->name : n->kind == NodeKind::NamedType ? &static_cast<NamedType*>(n)->name : nullptr;
        if (name && name->parts.size() > 1 && this->args) // (`Ts::name()`)
          for (const auto& [param, type] : this->args->pairs)
            if (type && type->kind == TyKind::Pack && symbolOf(param) == name->parts[0].symbol)
              add(param);
        Decl* d = packParameter(n);
        if (!d)
          return;
        if (d->kind == NodeKind::TemplateParamDecl)
          add(d);
        else if (this->args)
          for (Decl* p : this->g.global.packsNamedIn(static_cast<ParamDecl*>(d)->type, *this->args))
            add(p);
      }, [&](Node* n) { return n != pattern && (n->kind == NodeKind::PackType || n->kind == NodeKind::FoldExpr || (n->kind == NodeKind::UnaryExpr && expansionPattern(static_cast<Expr*>(n)) != n)); });
      size_t count = SIZE_MAX;
      bool known = this->own && this->args && !packs.empty();
      for (Decl* p : packs)
      {
        const Ty* bound = nullptr;
        for (const auto& [param, type] : this->args ? this->args->pairs : decltype(TemplateArgs::pairs){})
          if (param == p)
            bound = type;
        known = known && bound && bound->kind == TyKind::Pack && (count == SIZE_MAX || count == bound->args.size());
        if (known)
          count = bound->args.size();
      }
      if (!known)
      {
        if (this->args)
          this->untyped(pattern->token);
        read();
        return;
      }
      // (the outermost statement around it, which is typed again whole; none in a constructor's initializers)
      std::vector<Stmt*> path;
      if (Stmt* body = this->own->body; body && body->kind == NodeKind::BlockStmt)
        for (Stmt* s : static_cast<BlockStmt*>(body)->stmts)
          if (path.empty())
            forEachNode(s, [&](Node* n)
            {
              if (n == pattern && path.empty())
                path = {body, s};
            });
      const TemplateArgs around = *this->args;
      for (size_t i = 0; i < count; ++i)
      {
        TemplateArgs bound = around;
        if (around.elementPattern)
          bound.patternsAround.push_back({around.elementPattern, around.elementPacks, around.elementIndex});
        bound.elementPacks = packs;
        bound.elementIndex = uint32_t(i);
        bound.elementPattern = pattern;
        ElementRewrites ofElement;
        Restore rewritesRestore(this->rewrites);
        this->rewrites = &ofElement;
        this->element(bound, true, path, read);
      }
      this->g.global.retypeFor(this->own, around, this->thisType ? this->bare(this->thisType) : nullptr, !around.elementPacks.empty(),
                               path.empty() ? nullptr : &path, this->rewrites);
    }

    // `(init << ... << args)`: the operators its steps call, from the left or from the right.
    void folds(FoldExpr* f)
    {
      Expr* pattern = foldedSide(f);
      if (P(f->op) == P::AndAnd || P(f->op) == P::OrOr)
      {
        if (pattern)
          this->eachOf(pattern, [&] { this->condition(pattern); });
        return;
      }
      // (the built-in operator of class operands: each is converted to what the fold gives)
      if (f->call == OperatorCall::Builtin && pattern && P(f->op) != P::Comma && this->usable(f->ty))
        this->eachOf(pattern, [&]
        {
          if (const Ty* e = this->typeOf(pattern); this->usable(e) && this->g.classOf(this->bare(e)))
            this->takes(this->bare(f->ty), this->g.types.lref(strippedOf(e)), f->token);
        });
      if (f->call == OperatorCall::Builtin || P(f->op) == P::Comma || !pattern)
        return;
      const bool fromLeft = pattern == f->rhs;
      Expr* init = fromLeft ? f->lhs : f->rhs;
      const Ty* value = init ? this->typeOf(init) : nullptr;
      const std::string name = "operator" + std::string(punctuatorSpelling(P(f->op)));
      this->eachOf(pattern, [&]
      {
        const Ty* e = this->typeOf(pattern);
        if (!value || !e)
        {
          value = e;
          return;
        }
        const Ty* left = fromLeft ? value : e;
        const Ty* right = fromLeft ? e : value;
        const Ty* in = nullptr;
        if (FunctionDecl* o = this->memberTaking(left, name, {right}, in))
          value = this->runs(o, in, {right}, How::Operator, f->token);
        else if (FunctionDecl* o = this->g.global.findFreeOperator(uint32_t(f->op), left, right, const_cast<FunctionDecl*>(this->f)))
          value = this->runs(o, nullptr, {left, right}, How::Operator, f->token);
      });
    }

    void eachOf(Expr* pattern, const std::function<void()>& read)
    {
      if (this->own)
        this->eachElement(pattern, read);
      else
        read();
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
      const ParsedFile* file = this->file;
      switch (n->kind)
      {
        case NodeKind::NameExpr:
        case NodeKind::MemberExpr:
        {
          Decl* d = resolvedOf(n);
          if (n->kind == NodeKind::MemberExpr)
            if (auto* m = static_cast<MemberExpr*>(n); m->op == P::Arrow || m->op == P::SafeArrow)
              this->arrow(m);
          if (!d)
            return;
          if (d->kind == NodeKind::FunctionDecl)
          {
            auto call = this->callees.find(n);
            bool isCall = call != this->callees.end();
            const QualifiedName& name = n->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(n)->name : static_cast<MemberExpr*>(n)->member;
            this->called(d, nameTokenOf(file, n), isCall ? How::Call : How::Named, isCall ? call->second : nullptr,
                         n->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(n)->base : nullptr, isCall && name.parts.size() > 1,
                         n->kind == NodeKind::NameExpr && isCall, isCall ? std::vector<const Ty*>() : this->writtenArguments(name),
                         n->kind == NodeKind::NameExpr ? &name : nullptr);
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
              std::lock_guard<std::mutex> lock(this->g.shared->staticsLock);
              one = this->g.shared->statics.emplace(std::pair{placeOf(one), symbolOf(one)}, one).first->second;
            }
            else if (one->flags & DF_ThreadLocal)
              this->firstUse(static_cast<VariableDecl*>(one), nameTokenOf(file, n));
            this->out.accesses.push_back({one, file, nameTokenOf(file, n), (this->code.writes.written.count(n) != 0 || this->writtenElsewhere.count(n) != 0) && !this->isConstant(one),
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
            for (Decl* d : this->g.returnedThrough(one))
              this->out.accesses.push_back({d, file, nameTokenOf(file, callee), true, this->g.wantsPaths ? this->g.pathOf(this->code, c) : Path{}});
          // `slots[i].~T()` of a template's parameter
          auto* destroyed = !function && callee && callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(callee) : nullptr;
          if (destroyed && (destroyed->member.empty() || destroyed->member.last().special != 1))
            destroyed = nullptr;
          if (!function && callee && !destroyed && !(f && f->kind == NodeKind::ClassDecl))
            this->throughValue(callee);
          if (!function && callee && c->args.size() == 1 && !c->callOperator && (callee->kind == NodeKind::NameExpr || callee->kind == NodeKind::MemberExpr))
          {
            const QualifiedName& name = callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(callee)->name : static_cast<MemberExpr*>(callee)->member;
            if (!name.empty() && name.last().special == 2 && P(name.last().opToken) == P::Assign)
            {
              // (`Base::operator=(other)` of one that writes none)
              if (const Ty* from = this->typeOf(c->args[0]); from && this->usable(c->ty))
                this->assigns(c->ty, from, c->token);
              else
                this->untyped(c->token);
              return;
            }
          }
          this->arguments(c, callee, f);
          if (auto* m = destroyed)
            if (m->base && this->usable(m->base->ty))
            {
              const Ty* object = this->bare(m->base->ty);
              if (m->op == P::Arrow)
                object = object->kind == TyKind::Pointer ? object->inner : nullptr;
              this->destroys(object, c->token);
              return;
            }
          this->destroys(this->resultOf(c, c->callOperator ? c->callOperator : f), c->token);
          return;
        }
        case NodeKind::ForConstexprStmt:
          this->eachElement(static_cast<ForConstexprStmt*>(n), [&](Stmt* body) { this->read(body); });
          return;
        case NodeKind::FoldExpr:
          this->folds(static_cast<FoldExpr*>(n));
          if (Expr* pattern = patternOf(n))
          {
            this->eachElement(pattern, [&] { this->read(pattern); });
            auto* f = static_cast<FoldExpr*>(n);
            this->read(pattern == f->lhs ? f->rhs : f->lhs);
          }
          return;
        case NodeKind::ReturnStmt:
          if (Expr* value = static_cast<ReturnStmt*>(n)->value)
          {
            this->returnedValues.insert(value);
            this->lambdaGoes(value, "returned");
            auto ofLambda = this->returns.find(n);
            const Ty* ft = ofLambda == this->returns.end() ? this->g.typeIn(const_cast<FunctionDecl*>(this->f), this->args) : nullptr;
            this->gives(ofLambda != this->returns.end() ? ofLambda->second : ft && ft->kind == TyKind::Function ? ft->inner : nullptr, value);
          }
          return;
        case NodeKind::VariableDecl:
        {
          auto* v = static_cast<VariableDecl*>(n);
          for (Expr* name : v->structuredBindings) // (`auto [a, b] = pair;`: each a hidden `auto&& a = get<0>(pair)`)
            if (Decl* d = name ? resolvedOf(name) : nullptr; d && d->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(d)->tupleBinding)
            {
              this->read(static_cast<VariableDecl*>(d)->init);
              this->variable(static_cast<VariableDecl*>(d), this->g.typeIn(d, this->args));
            }
          this->lambdaGoes(v->init, "stored in " + this->g.nameOf(v));
          const Ty* t = v->templateParams.empty() ? this->g.typeIn(v, this->args) : nullptr;
          if (v->init)
            this->variable(v, t);
          else if (t && !t->isReference() && !this->g.isRangeVariable(this->code, v))
            this->constructs(t, {}, false, v->token);
          if (!(v->flags & DF_Static))
            this->destroys(t, v->token);
          return;
        }
        case NodeKind::IfStmt:
          this->condition(static_cast<IfStmt*>(n)->isConstexpr ? nullptr : static_cast<IfStmt*>(n)->cond);
          // (its names are resolved where they do not depend on the template's arguments)
          if (auto* i = static_cast<IfStmt*>(n); i->isConstexpr)
            if (Known k = takenBranch(i); k.truth != Known::Unknown)
              if (Stmt* other = k.truth == Known::True ? i->else_ : i->then)
                this->code.dead.insert(other);
          return;
        case NodeKind::ThrowExpr:
          if (Expr* e = static_cast<ThrowExpr*>(n)->operand; e && this->usable(e->ty)) // (what catches it destroys it)
            this->initialized(this->bare(e->ty), e, n->token);
          return;
        case NodeKind::WhileStmt: return this->condition(static_cast<WhileStmt*>(n)->cond);
        case NodeKind::DoStmt: return this->condition(static_cast<DoStmt*>(n)->cond);
        case NodeKind::ForStmt: return this->condition(static_cast<ForStmt*>(n)->cond);
        case NodeKind::AssertStmt: return this->condition(static_cast<AssertStmt*>(n)->cond);
        case NodeKind::SwitchStmt:
          if (Node* c = static_cast<SwitchStmt*>(n)->cond; c && c->kind >= NodeKind::NameExpr)
            if (const Ty* t = static_cast<Expr*>(c)->ty; this->usable(t) && this->g.classOf(this->bare(t)))
              if (const Ty* in = nullptr; FunctionDecl* f = this->g.global.chooseConversion(this->bare(t), nullptr, GlobalScope::ConversionKind::ToIntegral, false, &in))
                this->runs(f, in ? in : t, {}, How::Conversion, c->token);
          return;
        case NodeKind::ConditionalExpr:
        {
          auto* c = static_cast<ConditionalExpr*>(n);
          this->condition(c->cond);
          for (Expr* arm : {c->then, c->else_})
            if (arm && this->usable(c->ty) && (this->g.classOf(this->bare(c->ty)) || (arm->ty && this->g.classOf(this->bare(arm->ty)))))
              this->initialized(c->ty, arm, arm->token);
          if (this->usable(c->ty) && !c->ty->isReference() && !this->returnedValues.count(c))
            this->destroys(c->ty, c->token);
          return;
        }
        case NodeKind::CastExpr: return this->initialized(static_cast<Expr*>(n)->ty, static_cast<CastExpr*>(n)->operand, n->token, true);
        case NodeKind::NamedCastExpr:
          if (static_cast<NamedCastExpr*>(n)->castKind == Kw::static_cast_)
            this->initialized(static_cast<Expr*>(n)->ty, static_cast<NamedCastExpr*>(n)->operand, n->token, true);
          return;
        case NodeKind::TryStmt:
          for (const TryStmt::Handler& h : static_cast<TryStmt*>(n)->handlers)
            if (const Ty* t = h.param ? this->g.typeIn(h.param, this->args) : nullptr; this->usable(t) && !t->isReference())
            {
              this->constructs(t, {this->g.types.lref(t)}, true, h.param->token);
              this->destroys(t, h.param->token);
            }
          return;
        case NodeKind::RangeForStmt:
        {
          auto* r = static_cast<RangeForStmt*>(n);
          this->iterates(r);
          for (FunctionDecl* end : {r->begin, r->end})
            if (end)
              this->called(end, r->token, How::Operator, nullptr, r->rangeMembers ? r->range : nullptr, false, false,
                           r->rangeMembers ? std::vector<const Ty*>() : this->deducedFrom(end, {r->range}, nullptr));
          return;
        }
        case NodeKind::NewExpr:
        {
          auto* e = static_cast<NewExpr*>(n);
          if (this->usable(e->ty) && e->ty->kind == TyKind::Pointer)
            this->makes(e->ty->inner, e->args, e->braced, e->token);
          if (e->deallocator)
            this->add(e->deallocator, e->token, How::Operator);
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
          if (!this->made.count(n) || !this->usable(static_cast<Expr*>(n)->ty))
            this->makes(static_cast<Expr*>(n)->ty, static_cast<FunctionalCastExpr*>(n)->args, static_cast<FunctionalCastExpr*>(n)->braced, n->token);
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
            this->operands(b->callee, b->calleeMember ? left : nullptr, b->calleeMember ? std::vector<Expr*>{right} : std::vector<Expr*>{left, right}, b->token);
            if (b->callee->flags & DF_Default) // (its object's class says which: read here)
              this->builtin(b);
            if (b->call == OperatorCall::Function)
              this->destroys(this->resultOf(b, b->callee), b->token);
          }
          else if (!b->isKeyword)
            this->builtin(b);
          return;
        }
        case NodeKind::UnaryExpr:
          if (Expr* pattern = patternOf(n))
            return this->eachElement(pattern, [&] { this->read(pattern); });
          if (auto* u = static_cast<UnaryExpr*>(n); u->call == OperatorCall::Function && u->callee)
          {
            this->called(u->callee, u->token, How::Operator, nullptr, u->calleeMember ? u->operand : nullptr, false, false,
                         u->calleeMember ? std::vector<const Ty*>() : this->deducedFrom(u->callee, {u->operand}, nullptr));
            this->operands(u->callee, u->calleeMember ? u->operand : nullptr, u->calleeMember ? std::vector<Expr*>{} : std::vector<Expr*>{u->operand}, u->token);
            this->destroys(this->resultOf(u, u->callee), u->token);
          }
          else if (!u->isKeyword && P(u->op) == P::Bang)
            this->condition(u->operand);
          else if (!u->isKeyword && u->operand && P(u->op) != P::Amp && P(u->op) != P::Ellipsis && this->usable(u->operand->ty) && this->g.classOf(this->bare(u->operand->ty)))
            this->toBuiltin(u->operand, P(u->op) == P::Star ? nullptr : this->g.types.intType(32, false), u->token);
          return;
        case NodeKind::IndexExpr:
          if (auto* i = static_cast<IndexExpr*>(n); i->callee)
          {
            this->called(i->callee, i->token, How::Operator, nullptr, i->base, false, false);
            this->operands(i->callee, i->base, std::vector<Expr*>(i->args.begin(), i->args.end()), i->token);
            this->destroys(this->resultOf(i, i->callee), i->token);
          }
          return;
        case NodeKind::LambdaExpr:
        {
          auto* l = static_cast<LambdaExpr*>(n);
          this->returnsOf(l);
          if (const Ty* t = l->ty; this->usable(t) && t->kind == TyKind::Lambda)
          {
            if (auto held = this->g.global.closureValueParts(t))
              for (const GlobalScope::ClosurePart& p : *held)
              {
                if (p.init)
                  this->initialized(p.type, p.init, l->token);
                else if (this->usable(p.type) && !p.type->isReference())
                  this->constructs(p.type, {this->g.types.lref(p.type)}, true, l->token);
              }
            if (!this->returnedValues.count(l))
              this->destroys(t, l->token);
          }
          if (this->leftOut.count(l))
          {
            ++this->out.lambdasLeftOut;
            this->captures(l);
          }
          else if (this->g.rules.lambdas)
          {
            auto where = this->goes.find(l);
            Unit written = l->ownFunction ? this->g.unitOf({file, l->token, nullptr}) : Unit{this->unit.function, l->token, this->unit.as, this->unit.code};
            this->out.calls.push_back({written, file, l->token, How::Lambda, nullptr, nullptr, nullptr, {},
                                       where == this->goes.end() ? std::string() : where->second});
            this->captures(l);
          }
          else
          {
            if (this->as != this->unit.as)
            {
              // (written in a constructor or a destructor: it may run later, on the object of whatever class it is then)
              for (const LambdaCapture& c : l->captures)
                this->read(c.init);
              Decl* during = std::exchange(this->as, this->unit.as);
              this->read(l->body);
              this->as = during;
            }
            FunctionDecl* written = std::exchange(this->own, nullptr); // (a generic lambda's copies are nodes of their own)
            for (LambdaExpr* copy : this->g.copiesOf(file, l))
            {
              this->returnsOf(copy);
              this->read(copy->body);
            }
            this->own = written;
          }
          return;
        }
        default: return;
      }
    }

    // What the operands of an operator's function run when it is given them.
    void operands(Decl* callee, Expr* object, const std::vector<Expr*>& given, uint32_t token)
    {
      TemplateArgs args;
      if (object)
        if (ClassDecl* declaring = this->g.ownerOf(callee))
          if (const Ty* t = this->bare(object->ty))
            if (ClassDecl* c = this->g.classOf(t))
              if (const Ty* in = c == declaring ? t : this->baseDeclaring(c, t, declaring))
                args = this->argumentsOf(this->bare(in), declaring);
      Types types;
      for (Expr* e : given)
        types.push_back(this->typeOf(e));
      if (std::none_of(types.begin(), types.end(), [](const Ty* t) { return t == nullptr; }))
        withArguments(callee, this->deduced(callee, types, args), args);
      if (const Ty* ft = this->functionType(callee, args))
        for (size_t i = 0; i < given.size() && i < ft->args.size(); ++i)
        {
          this->initialized(ft->args[i], given[i], token);
          if (i + 1 < given.size() && mayRun(given[i + 1]))
            this->destroys(ft->args[i], token);
        }
      for (size_t i = given.size(); i < static_cast<FunctionDecl*>(callee)->params.size(); ++i)
        this->defaults(static_cast<FunctionDecl*>(callee), i, token, args);
    }

    // A class object as a built-in operator's operand: its conversion (to: null, a pointer).
    void toBuiltin(Expr* e, const Ty* to, uint32_t token)
    {
      if (const Ty* from = this->typeOf(e))
        this->toBuiltin(from, to, token);
    }

    void toBuiltin(const Ty* from, const Ty* to, uint32_t token)
    {
      const Ty* t = this->bare(from);
      const Ty* in = nullptr;
      using Kind = GlobalScope::ConversionKind;
      const bool pointer = to && to->kind == TyKind::Pointer;
      FunctionDecl* f = to ? this->g.global.chooseConversion(from, to, Kind::ToType, false, &in) : nullptr;
      for (Kind kind : pointer ? std::vector<Kind>{Kind::ToPointer} : std::vector<Kind>{Kind::ToIntegral, Kind::ToPointer})
        if (!f && (!to || pointer || kind != Kind::ToPointer))
          f = this->g.global.chooseConversion(from, nullptr, kind, false, &in);
      if (!f)
        f = this->anyConversion(t, in); // (an enum's value, a number of another size: the operator converts that)
      if (f)
        this->runs(f, in ? in : t, {}, How::Conversion, token);
    }

    // The implicit conversion of a class, or of a base, to a type that has built-in operators; in: the class that has it.
    FunctionDecl* anyConversion(const Ty* t, const Ty*& in, int depth = 0)
    {
      ClassDecl* c = this->g.classOf(t);
      if (!c || depth > 12)
        return nullptr;
      const TemplateArgs own = this->argumentsOf(t, c);
      for (Decl* m : c->members)
        if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Conversion) && (m->flags & DF_Implicit) && m->templateParams.empty())
          if (const Ty* ft = this->functionType(m, own); ft && ft->inner && !this->g.classOf(this->bare(ft->inner)))
          {
            in = t;
            return static_cast<FunctionDecl*>(m);
          }
      for (const ClassDecl::Base& b : c->bases)
        if (const Ty* type = this->baseType(b, c, own))
          if (FunctionDecl* f = this->anyConversion(this->bare(type), in, depth + 1))
            return f;
      return nullptr;
    }

    // A binary operator that no function of its own does.
    void builtin(BinaryExpr* b)
    {
      P op = P(b->op);
      if (op == P::AndAnd || op == P::OrOr)
      {
        this->condition(b->lhs);
        this->condition(b->rhs);
        return;
      }
      if (!b->lhs || !b->rhs || op == P::Comma || !this->usable(b->lhs->ty))
        return;
      const Ty* left = this->bare(b->lhs->ty);
      ClassDecl* l = this->g.classOf(left);
      if (op == P::Assign)
      {
        if (Expr* target = unparenthesized(b->lhs); target && target->kind == NodeKind::IndexExpr)
          if (const Ty* u = this->typeOf(static_cast<IndexExpr*>(target)->base))
            if (ClassDecl* c = this->g.classOf(u); c && c->isTypedUnion)
            {
              // `u[tag] = value`: the alternative held is destroyed, the one of the tag made
              this->destroysMembers(c, this->bare(u), b->token, 0);
              if (l)
                this->initialized(left, b->rhs, b->token, true);
            }
        if (!l)
          this->initialized(left, b->rhs, b->token);
        else if (const Ty* from = this->typeOf(b->rhs); from && !this->bare(from)->isBraceList())
          this->assigns(left, from, b->token);
        else if (const Ty* in = nullptr; FunctionDecl* f = from ? this->ownTaking(left, "operator=", {from}, in) : nullptr)
          this->runs(f, in, {from}, How::Operator, b->token);
        else if (from)
        {
          this->takes(left, from, b->token);
          this->assigns(left, this->g.types.rref(left), b->token);
          this->destroys(left, b->token);
        }
        else
          this->untyped(b->token);
        return;
      }
      if (!this->usable(b->rhs->ty))
        return;
      const Ty* right = this->bare(b->rhs->ty);
      ClassDecl* r = this->g.classOf(right);
      const bool equal = op == P::EqEq || op == P::NotEq;
      const bool comparison = equal || op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq || op == P::Spaceship;
      if ((l || r) && comparison)
        if (this->compared(this->typeOf(b->lhs), this->typeOf(b->rhs), equal ? "operator==" : "operator<=>", equal ? P::EqEq : P::Spaceship, b->token))
          return;
      // An explicit type beside another type compares as what its implicit conversion gives (design.md 33). An enumeration's
      // value is its number to every built-in operator: no conversion function of its own runs.
      if (left != right && comparison)
        for (const Ty* t : {left, right})
          if (FunctionDecl* f = this->enumConversion(t, nullptr, false))
            this->runs(f, nullptr, {}, How::Conversion, b->token);
      if (l)
        this->toBuiltin(b->lhs, r ? this->g.types.intType(32, false) : right, b->token);
      if (r)
        this->toBuiltin(b->rhs, l ? this->g.types.intType(32, false) : left, b->token);
    }

    void returnsOf(LambdaExpr* l)
    {
      const Ty* t = l->ty && l->ty->kind == TyKind::Lambda ? l->ty->inner : nullptr;
      forEachNodeExcept(l->body, [&](Node* n) { if (n->kind == NodeKind::ReturnStmt) this->returns.emplace(n, t); },
                        [](Node* n) { return n->kind == NodeKind::LambdaExpr || n->kind == NodeKind::ClassDecl; });
    }

    // What a lambda captures by an initializer of its own is evaluated where the lambda is written.
    void captures(LambdaExpr* l)
    {
      for (const LambdaCapture& c : l->captures)
        if (c.init)
          this->read(c.init);
    }

    // `(object->*method)(x)`, `function(x)` where the name is a template's parameter: the function its argument is.
    bool throughArgument(Expr* callee)
    {
      Expr* e = unparenthesized(callee);
      Expr* object = nullptr;
      if (e && e->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(e)->isKeyword &&
          (P(static_cast<BinaryExpr*>(e)->op) == P::ArrowStar || P(static_cast<BinaryExpr*>(e)->op) == P::DotStar))
      {
        object = static_cast<BinaryExpr*>(e)->lhs;
        e = unparenthesized(static_cast<BinaryExpr*>(e)->rhs);
      }
      Decl* param = e ? resolvedOf(e) : nullptr;
      if (!param || param->kind != NodeKind::TemplateParamDecl || !this->args)
        return false;
      for (const auto& [p, t] : this->args->pairs)
        if (p == param && t && t->decl && t->decl->kind == NodeKind::FunctionDecl)
        {
          this->called(t->decl, nameTokenOf(this->file, e), How::Call, nullptr, object, false, false);
          return true;
        }
      return false;
    }

    // A call through a function's value: the lambdas known to be put there, and that there may be others.
    void throughValue(Expr* callee)
    {
      const Ty* t = strippedOf(callee->ty);
      ClassDecl* c = this->g.classOf(t);
      if (!c && t && t->kind == TyKind::Lambda && t->decl && t->decl->kind == NodeKind::ClassDecl)
        c = static_cast<ClassDecl*>(t->decl); // (a template's parameter that is a lambda's type in this instance)
      if (c && c->isClosure)
      {
        if (this->g.rules.lambdas && c->lambda && c->file)
          this->stored({c->file, c->lambda->token, nullptr}, callee);
        return; // (a lambda's own: its code is read where it is written)
      }
      if (this->throughArgument(callee))
        return;
      // (each variable the callee can be: `(which ? this.onA : this.onB)()`)
      std::vector<std::pair<Decl*, const Ty*>> values;
      valueOf(this->file, callee, [&](Decl* d, Expr* named)
      {
        if (std::none_of(values.begin(), values.end(), [&](const auto& v) { return v.first == d; }))
          values.push_back({d, named->ty});
      }, [](Stored) {});
      Decl* value = values.empty() ? nullptr : values[0].first;
      if (!this->g.isFunctionValue(t) && !(value && this->g.isFunctionValue(this->g.typeIn(value, this->args))))
        return;
      uint32_t token = nameTokenOf(this->file, callee);
      this->out.unfollowed.push_back({this->file, token});
      // (Without lambdas of their own, one written in a function is that function's code, and a function named in one its callee.)
      for (const auto& [one, type] : values)
        for (const Stored& s : this->g.valuesIn(one, type))
          if (this->g.rules.lambdas || !enclosingFunction(s.file->decls, s.at))
            this->stored(s, callee);
    }

    void stored(const Stored& s, Expr* callee)
    {
      uint32_t token = nameTokenOf(this->file, callee);
      Path path = this->g.pathOf(this->code, callee);
      if (Unit runs = this->g.unitOf(s); runs.function)
      {
        this->out.calls.push_back({runs, this->file, token, How::Stored, nullptr, nullptr, nullptr, path, {}});
        // (which of them its value is of is not kept)
        for (Decl* specialization : s.function ? this->g.everySpecializationOf(runs.function) : std::vector<Decl*>())
          this->out.calls.push_back({Unit{specialization}, this->file, token, How::Stored, nullptr, nullptr, nullptr, path, {}});
      }
    }

    // The lambda written at a token, for each element of the loops and expansions around it: read(the lambda).
    void lambdasAt(Node* root, uint32_t token, const std::function<void(LambdaExpr*)>& read)
    {
      forEachNodeExcept(root, [&](Node* n)
      {
        if (n->kind == NodeKind::LambdaExpr && n->token == token)
          read(static_cast<LambdaExpr*>(n));
        else if (n->kind == NodeKind::ForConstexprStmt)
          this->eachElement(static_cast<ForConstexprStmt*>(n), [&](Stmt* body) { this->lambdasAt(body, token, read); });
        else if (Expr* pattern = patternOf(n))
        {
          this->eachElement(pattern, [&] { this->lambdasAt(pattern, token, read); });
          if (n->kind == NodeKind::FoldExpr)
            if (Expr* other = pattern == static_cast<FoldExpr*>(n)->lhs ? static_cast<FoldExpr*>(n)->rhs : static_cast<FoldExpr*>(n)->lhs)
              this->lambdasAt(other, token, read);
        }
      }, [&](Node* n) { return n->kind == NodeKind::ForConstexprStmt || patternOf(n) || (n->kind == NodeKind::LambdaExpr && n->token == token); });
    }

    void read(Node* root)
    {
      if (!root)
        return;
      forEachNodeExcept(root, [&](Node* n)
      {
        if (!this->code.dead.count(n))
          this->visit(n);
      }, [&](Node* n)
      {
        return this->code.dead.count(n) || isLocalType(n) || n->kind == NodeKind::SizeofExpr || n->kind == NodeKind::DecltypeType || n->kind == NodeKind::NoexceptExpr ||
               n->kind == NodeKind::RequiresExpr || n->kind == NodeKind::ForConstexprStmt || patternOf(n) ||
               (n->kind == NodeKind::LambdaExpr && (this->g.rules.lambdas || this->leftOut.count(n) || this->as != this->unit.as));
      });
    }
  };

  // body(i, the graph to read with) for each of count, on as many threads as there are, each with a graph of its own.
  template<class Body>
  void forEach(size_t count, Body&& body)
  {
    const size_t threads = std::min<size_t>(std::max(1u, std::thread::hardware_concurrency()), count / 4);
    if (threads < 2)
    {
      for (size_t i = 0; i < count; ++i)
        body(i, *this);
      return;
    }
    // (what the threads ask of the server is made before them)
    this->server.knowStatics();
    this->server.knowDerived(this->program);
    while (this->workers.size() < threads)
      this->workers.push_back(std::make_unique<CallGraph>(*this));
    std::atomic<size_t> next{0};
    parallelFor(threads, unsigned(threads), [&](size_t t)
    {
      for (size_t i; (i = next.fetch_add(1, std::memory_order_relaxed)) < count;)
        body(i, *this->workers[t]);
    });
    for (std::unique_ptr<CallGraph>& w : this->workers)
      for (size_t k = 0; k < this->rules.assumptions.size(); ++k)
        this->rules.assumptions[k].met += std::exchange(w->rules.assumptions[k].met, 0);
  }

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
    // (a lambda in a variable's initializer, outside any function)
    if (unit.function->kind != NodeKind::FunctionDecl && unit.lambda != NO_LAMBDA)
    {
      Decl* defined = this->global.definitionOf(unit.function);
      defined = defined && hasTokens(defined) ? defined : unit.function;
      std::vector<LambdaExpr*> lambdas;
      forEachNode(defined, [&](Node* n)
      {
        if (n->kind == NodeKind::LambdaExpr && n->token == unit.lambda)
        {
          lambdas.push_back(static_cast<LambdaExpr*>(n));
          for (LambdaExpr* copy : this->copiesOf(defined->file, static_cast<LambdaExpr*>(n)))
            lambdas.push_back(copy);
        }
      });
      // (a lambda written in another has the function of the outermost, whose code it is part of)
      auto ownOf = [&](LambdaExpr* l)
      {
        auto* own = static_cast<FunctionDecl*>(l->ownFunction);
        if (!own)
          forEachNode(defined, [&](Node* n)
          {
            if (auto* outer = n->kind == NodeKind::LambdaExpr ? static_cast<LambdaExpr*>(n) : nullptr; outer && outer->ownFunction && outer != l && !own)
              forEachNode(outer->body, [&](Node* x) { own = x == l ? static_cast<FunctionDecl*>(outer->ownFunction) : own; });
          });
        return own;
      };
      for (LambdaExpr* l : lambdas)
        if (FunctionDecl* own = ownOf(l))
        {
          out.body = true;
          Reader reader{*this, unit, own, this->reached(own), out, defined->file};
          reader.owner = this->ownerOf(unit.function);
          for (Decl* p : l->params)
            if (p && p->kind == NodeKind::ParamDecl)
              reader.destroys(this->typeIn(p, nullptr), p->token);
          reader.returnsOf(l);
          reader.read(l->body);
          std::move(reader.destructions.begin(), reader.destructions.end(), std::back_inserter(out.calls));
        }
    }
    for (const FunctionDecl* f : unit.function->kind == NodeKind::FunctionDecl ? this->codesOf(unit.function, unit.code) : std::vector<const FunctionDecl*>())
    {
      out.body = true;
      const Instance* instance = this->instanceOf(unit.function, f);
      std::unique_lock<std::mutex> reading;
      this->copyRead = nullptr;
      ClassDecl* localClass = instance && this->shared->localOriginals.count(const_cast<FunctionDecl*>(f)) ? this->ownerOf(const_cast<FunctionDecl*>(f)) : nullptr;
      FunctionDecl* own = this->codeOf(f).elements ? this->copyOf(f, instance, reading) : nullptr;
      f = own ? own : f;
      Code& code = this->reached(f);
      Reader reader{*this, unit, f, code, out, f->file};
      reader.own = own;
      reader.args = instance ? &instance->args : nullptr;
      reader.thisType = instance ? instance->thisType : nullptr;
      reader.owner = localClass ? localClass : this->ownerOf(unit.function);
      // (a constructor's and a destructor's object is of their own class while they run)
      const bool ofItsClass = f->flags & (DF_Constructor | DF_Destructor);
      reader.as = unit.lambda == NO_LAMBDA && ofItsClass ? reader.owner : unit.as;
      if (unit.lambda != NO_LAMBDA)
      {
        auto lambda = [&](LambdaExpr* l)
        {
          for (Decl* p : l->params)
            if (p && p->kind == NodeKind::ParamDecl)
              reader.destroysParameter(p);
          reader.returnsOf(l);
          reader.read(l->body);
        };
        bool copies = false;
        reader.lambdasAt(const_cast<FunctionDecl*>(f), unit.lambda, [&](LambdaExpr* l)
        {
          lambda(l);
          if (!std::exchange(copies, true))
          {
            reader.own = nullptr;
            for (LambdaExpr* copy : this->copiesOf(f->file, l))
              lambda(copy);
            reader.own = own;
          }
        });
        // (one written in a generic lambda is typed in that lambda's copies alone, one for each of its instances)
        std::vector<LambdaExpr*> generic;
        forEachNode(const_cast<FunctionDecl*>(f), [&](Node* n)
        {
          if (n->kind == NodeKind::LambdaExpr && n->token != unit.lambda)
            for (LambdaExpr* copy : this->copiesOf(f->file, static_cast<LambdaExpr*>(n)))
              generic.push_back(copy);
        });
        reader.own = nullptr;
        for (LambdaExpr* outer : generic)
          reader.lambdasAt(outer->body, unit.lambda, [&](LambdaExpr* l) { lambda(l); });
        reader.own = own;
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
            reader.destroysParameter(p);
        if (f->flags & DF_Constructor)
          reader.constructor(f); // (first: it says which initializers make the members themselves)
        for (const FunctionDecl::CtorInit& init : f->ctorInits)
          for (Expr* e : init.args)
            reader.read(e);
        reader.read(f->body);
        if (f->flags & DF_Constructor)
          reader.unwind(f);
      }
      std::move(reader.destructions.begin(), reader.destructions.end(), std::back_inserter(out.calls));
    }
    // A function written `= default` does to the bases and data members what it does to the object. (A class template's is
    // read where it is called, which says the instance.)
    if (auto* f = static_cast<FunctionDecl*>(unit.function); f->kind == NodeKind::FunctionDecl && !out.body && (f->flags & DF_Default) && hasTokens(f))
    {
      Code none;
      Reader reader{*this, unit, f, none, out, f->file};
      reader.owner = this->ownerOf(f);
      out.body = reader.owner != nullptr;
      if (const Ty* t = reader.owner && instanceParamsOf(reader.owner).empty() ? this->types.classType(reader.owner, {}) : nullptr)
        reader.defaulted(f, t);
      else if (unit.object)
      {
        TemplateArgs own = reader.argumentsOf(unit.object, reader.owner);
        reader.args = &own;
        reader.thisType = unit.object;
        reader.defaulted(f, unit.object);
        reader.args = nullptr;
      }
      else if (auto known = reader.owner ? this->shared->objects.find(reader.owner) : this->shared->objects.end(); known != this->shared->objects.end())
      {
        // (by name: they are kept in the order of addresses, which no answer shows)
        std::map<std::string, const Ty*> named;
        for (const Ty* t : known->second)
          named.emplace(this->types.toString(t, this->program.symbols), t);
        for (const auto& [name, t] : named)
        {
          TemplateArgs own = reader.argumentsOf(t, reader.owner);
          reader.args = &own;
          reader.thisType = t;
          reader.defaulted(f, t);
          reader.args = nullptr;
        }
      }
      std::move(reader.destructions.begin(), reader.destructions.end(), std::back_inserter(out.calls));
    }
    auto group = [](const Call& c) { return c.how == How::Destruction ? 2 : c.how == How::Construction || c.how == How::Conversion || c.how == How::Operator ? 1 : 0; };
    auto place = [](const ParsedFile* f, uint32_t token) { return std::make_pair(f ? f->index : 0u, token); };
    std::stable_sort(out.calls.begin(), out.calls.end(), [&](const Call& a, const Call& b)
                     { return std::make_pair(group(a), place(a.file, a.token)) < std::make_pair(group(b), place(b.file, b.token)); });
    std::stable_sort(out.accesses.begin(), out.accesses.end(), [&](const Access& a, const Access& b) { return place(a.file, a.token) < place(b.file, b.token); });
    // (what two instances' copies do alike is once)
    auto sameCall = [](const Call& a, const Call& b)
    {
      return a.unit == b.unit && a.file == b.file && a.token == b.token && a.how == b.how && a.receiver == b.receiver && a.object.text == b.object.text;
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

private:
  std::unordered_map<const Decl*, bool> functionClasses, uniquePointers;
  std::unordered_map<Decl*, Decl*> canonicals;
  std::unordered_map<Decl*, bool> locals;
  std::unordered_map<const ClassDecl*, std::vector<ClassDecl*>> derived;
  std::unordered_map<const ClassDecl*, std::unordered_set<ClassDecl*>> derivedSets;
  std::map<std::pair<const Decl*, const ClassDecl*>, std::vector<Decl*>> targets;
  std::unordered_map<Decl*, std::vector<Decl*>> returned;
  std::unordered_map<const FunctionDecl*, std::unique_ptr<Code>> codes;
  std::vector<std::unique_ptr<CallGraph>> workers; // (forEach's)
  Server::Cache::ElementCopy* copyRead = nullptr;  // the copy whose code is read now (copyOf)
  int nested = 0;
  std::vector<Code*> working; // the bodies being followed, outermost first
};
