#pragma once
// Part of kpp --lsp: lsp.cpp includes it after Queries: the queries that walk the calls (effects, callees, path, reach, graph;
// CallGraph has the walk), what owns a class (owners), what changed (changed), and the answers as records, one JSON object a
// line (format jsonl). docs/code-queries.md, "What can run" and "Records".

struct CallQueries
{
  using Unit = CallGraph::Unit;
  using How = CallGraph::How;

  // A function, or a lambda in one: what an answer lists once.
  struct Node
  {
    Decl* function = nullptr;
    uint32_t lambda = CallGraph::NO_LAMBDA;

    bool operator==(const Node&) const = default;
  };

  struct NodeHash
  {
    size_t operator()(const Node& n) const { return std::hash<const void*>()(n.function) * 31 + n.lambda; }
  };

  static Node nodeOf(const Unit& u) { return {u.function, u.lambda}; }

  // How a walk first reached a node.
  struct Step
  {
    Node by;                       // whose code calls it (function null: one of those named)
    CallGraph::Call call;          // and the call
    int64_t depth = 0;
    bool body = true;
    bool cut = false;              // not entered (--cut)
  };

  struct Walk
  {
    std::unordered_map<Node, Step, NodeHash> steps;
    std::vector<Node> order; // as reached, breadth first: those named, then what they call
    size_t beyond = 0;
    std::vector<std::pair<Node, CallGraph::Unfollowed>> unfollowed;
    size_t lambdasLeftOut = 0;
    std::map<std::string, std::string> assumedWritten; // an assumption, and a place that writes what it is of
    // For a walk to some functions: the unit and the call that reached each unit first (a function's instances and its
    // object's classes apart, so that a chain is of calls that follow one another), and the unit of theirs reached.
    std::unordered_map<Unit, std::pair<Unit, CallGraph::Call>, CallGraph::UnitHash> cameBy;
    Unit hit;
    std::unordered_map<Node, std::vector<Unit>, NodeHash> readAs; // the units read of each node: a template's instances
  };

  // What a query asks beside the names: its parameters.
  struct Asked
  {
    int64_t depth = -1;
    size_t limit = 200;
    bool walks = true; // whether the query walks calls: `as` is then their object's class
    bool reads = false, functions = false, effects = false, records = false;
    std::vector<std::string> cuts; // names, name patterns and paths
  };

  Queries& q;
  Server& server;
  const KeptProgram& program;
  Asked asked;
  WalkRules rules;
  std::string out;      // the records written
  std::string of;       // the name a record answers, when the query has several
  std::unordered_set<Decl*> cutFunctions;
  std::vector<std::string> cutPatterns, cutPaths;
  std::unordered_map<const void*, std::string> instanceTexts;

  // Which functions a rule about one caller's calls names: those of a name, a pattern's (`*`), or a path's (`/`).
  struct Named
  {
    std::string text;
    std::unordered_set<Decl*> functions;
  };

  // `--cut-call "CALLER -> CALLEE"`: the caller's calls of the callee are left out, which other callers' are not.
  // `--types-at "CALLER -> BASE::FUNCTION = CLASS,CLASS"`: the caller's virtual calls of the function run those classes'
  // functions alone.
  struct CallRule
  {
    std::string text;
    Named caller, callee;
    bool types = false;
    std::vector<ClassDecl*> receivers;
    size_t met = 0; // how many calls it was about
  };
  std::vector<CallRule> callRules;

  explicit CallQueries(Queries& q) : q(q), server(q.server), program(q.program) {}

  // The graph a walk reads with: the request's, made by its first name (every name's rules are the request's).
  CallGraph& walkGraph()
  {
    if (!this->q.walkGraph)
      this->q.walkGraph = std::make_shared<CallGraph>(this->server, this->program, this->rules);
    for (Assumption& a : this->q.walkGraph->rules.assumptions)
      a.met = 0;
    return *this->q.walkGraph;
  }

  // ---- names, places, records ----

  std::string qualified(Decl* d) { return this->q.qualified(d); }

  // The paths, ids and names of records, kept: a walk's records say each many times.
  std::unordered_map<const ParsedFile*, std::string> paths;
  std::unordered_map<Decl*, std::string> ids, names;
  std::unordered_map<const ParsedFile*, const LineStarts*> starts;

  const LineStarts& startsKept(const ParsedFile* f)
  {
    const LineStarts*& kept = this->starts[f];
    if (!kept)
      kept = &this->server.startsOf(f);
    return *kept;
  }

  const std::string& pathKept(const ParsedFile* f)
  {
    auto [it, fresh] = this->paths.try_emplace(f);
    if (fresh)
      it->second = this->q.pathOf(f);
    return it->second;
  }

  const std::string& idKept(Decl* d)
  {
    auto [it, fresh] = this->ids.try_emplace(d);
    if (fresh)
      it->second = this->q.idOf(d);
    return it->second;
  }

  const std::string& nameKept(Decl* d)
  {
    auto [it, fresh] = this->names.try_emplace(d);
    if (fresh)
      it->second = this->qualified(d);
    return it->second;
  }

  // The tokens of the lambdas in a function's code, in their order: a lambda's number is its place in them.
  size_t lambdaNumber(const Node& n)
  {
    std::vector<uint32_t> tokens;
    Decl* defined = this->q.global().definitionOf(n.function);
    if (!defined || !Queries::hasTokens(defined))
      defined = n.function;
    forEachNode(defined, [&](::Node* x) { if (x->kind == NodeKind::LambdaExpr) tokens.push_back(x->token); });
    std::sort(tokens.begin(), tokens.end());
    return size_t(std::lower_bound(tokens.begin(), tokens.end(), n.lambda) - tokens.begin()) + 1;
  }

  const ParsedFile* codeFile(Decl* function)
  {
    Decl* defined = this->q.global().definitionOf(function);
    return defined && Queries::hasTokens(defined) ? defined->file : function->file;
  }

  std::string title(const Node& n)
  {
    if (n.lambda == CallGraph::NO_LAMBDA)
      return this->qualified(n.function);
    return this->qualified(n.function) + "::lambda#" + std::to_string(this->lambdaNumber(n));
  }

  std::string placeOf(const Node& n)
  {
    if (n.lambda == CallGraph::NO_LAMBDA)
      return this->q.place(n.function);
    const ParsedFile* f = this->codeFile(n.function);
    return this->q.pathOf(f) + ":" + std::to_string(this->q.lineOf(f, n.lambda));
  }

  std::string idOf(const Node& n)
  {
    std::string id = this->idKept(n.function);
    return n.lambda == CallGraph::NO_LAMBDA ? id : id + "::lambda#" + std::to_string(this->lambdaNumber(n));
  }

  size_t columnOf(const ParsedFile* f, uint32_t token) { return (*f->tokens)[token].offset - this->server.startsOf(f)[this->q.lineOf(f, token) - 1] + 1; }

  // A place in the code: its line, its column too where every one is listed.
  std::string at(const ParsedFile* f, uint32_t token)
  {
    return this->q.pathOf(f) + ":" + std::to_string(this->q.lineOf(f, token)) + (this->rules.sites ? ":" + std::to_string(this->columnOf(f, token)) : std::string());
  }

  Json record(const char* kind)
  {
    Json r = Json::object();
    r.set("record", kind);
    if (!this->of.empty())
      r.set("of", this->of);
    return r;
  }

  void put(const Json& r)
  {
    write(r, this->out);
    this->out += '\n';
  }

  void setPlace(Json& r, const ParsedFile* f, uint32_t token)
  {
    const LineStarts& starts = this->startsKept(f);
    const size_t offset = (*f->tokens)[token].offset, line = starts.line(offset);
    r.set("file", this->pathKept(f)).set("line", line).set("column", offset - starts[line - 1] + 1);
  }

  // A declaration's id, name, kind, file and lines.
  void setDeclaration(Json& r, Decl* d)
  {
    r.set("id", this->idKept(d)).set("name", this->nameKept(d)).set("kind", this->server.kindWord(d));
    Decl* defined = this->q.global().definitionOf(d);
    Decl* shown = defined && Queries::hasTokens(defined) ? defined : d;
    if (!Queries::hasTokens(shown))
    {
      r.set("builtin", true);
      return;
    }
    size_t first = 0, last = 0;
    this->q.linesOf(shown, first, last);
    r.set("file", this->q.pathOf(shown->file)).set("line", first).set("endLine", last);
  }

  void setNode(Json& r, const Node& n)
  {
    if (n.lambda == CallGraph::NO_LAMBDA)
      return this->setDeclaration(r, n.function);
    const ParsedFile* f = this->codeFile(n.function);
    r.set("id", this->idOf(n)).set("name", this->title(n)).set("kind", "lambda").set("in", this->q.idOf(n.function));
    this->setPlace(r, f, n.lambda);
  }

  static const char* storageOf(const Decl* d)
  {
    if (d->flags & DF_ThreadLocal)
      return "thread_local";
    if (d->parent && d->parent->kind == NodeKind::ClassDecl)
      return (d->flags & DF_Static) ? "static" : "member";
    return (d->flags & DF_Static) && CallGraph::isLocal(d) ? "static" : "global";
  }

  // ---- the rules ----

  // The one variable, data member or function a name of an assumption or an option means; every overload of a function.
  std::vector<Decl*> meant(const char* what, const std::string& name, bool classes, std::string& error)
  {
    std::vector<Decl*> found = this->q.lookup(name, error);
    if (!error.empty())
    {
      error = std::string(what) + ": " + error;
      return {};
    }
    std::vector<Decl*> kept;
    for (Decl* d : found)
      if (classes ? d->kind == NodeKind::ClassDecl : d->kind != NodeKind::ClassDecl && d->kind != NodeKind::NamespaceDecl && d->kind != NodeKind::UsingAliasDecl)
        kept.push_back(d);
    std::set<std::string> names;
    for (Decl* d : kept)
      names.insert(this->qualified(d));
    // (the whole name of one of them picks it: `Item` beside `Widths::Item`)
    if (const std::string whole = name.starts_with("::") ? name.substr(2) : name; names.size() > 1 && names.count(whole))
    {
      std::erase_if(kept, [&](Decl* d) { return this->qualified(d) != whole; });
      names = {whole};
    }
    if (kept.empty())
      error = std::string(what) + ": " + name + " is " + (classes ? "no class" : "no variable, data member, function or enumerator") + " but " + this->q.title(found[0]) + "  " +
              this->q.place(found[0]);
    else if (names.size() > 1 || (classes && kept.size() > 1))
    {
      error = std::string(what) + ": several are named " + name + ": a longer name picks one";
      for (Decl* d : kept)
        error += "\n  " + this->q.title(d) + "  " + this->q.place(d);
      kept.clear();
    }
    return kept;
  }

  static std::string trimmed(std::string s)
  {
    size_t from = s.find_first_not_of(" \t\r\n");
    if (from == std::string::npos)
      return std::string();
    return s.substr(from, s.find_last_not_of(" \t\r\n") - from + 1);
  }

  // The place of a text outside any parentheses, npos when it is not there.
  static size_t outside(const std::string& s, const std::string& what)
  {
    int open = 0;
    for (size_t i = 0; i + what.size() <= s.size(); ++i)
    {
      if (open == 0 && s.compare(i, what.size(), what) == 0)
        return i;
      open += s[i] == '(' || s[i] == '[' ? 1 : s[i] == ')' || s[i] == ']' ? -1 : 0;
    }
    return std::string::npos;
  }

  // The class an object of a type has members of: through references and pointers, an owning pointer's object too.
  std::vector<ClassDecl*> membersOf(const Ty* t)
  {
    std::vector<ClassDecl*> out;
    for (int depth = 0; t && depth < 6; ++depth)
    {
      while (t && (t->isReference() || t->kind == TyKind::Pointer))
        t = t->inner;
      if (!t || t->kind != TyKind::Class || !t->decl)
        break;
      this->server.classesOf(this->q.global(), t->decl, out);
      t = t->args.empty() ? nullptr : t->args[0];
    }
    return out;
  }

  // `CausalGroups::running->owner->platformPass` as the declarations it goes through (several: a function's overloads).
  bool chainOf(const std::string& written, std::vector<std::vector<Decl*>>& chains, std::string& error)
  {
    std::vector<std::string> parts;
    std::string rest = written;
    if (rest.starts_with("this."))
      rest = rest.substr(5);
    while (true)
    {
      size_t arrow = outside(rest, "->"), dot = outside(rest, ".");
      size_t end = std::min(arrow, dot);
      parts.push_back(trimmed(rest.substr(0, end)));
      if (end == std::string::npos)
        break;
      rest = rest.substr(end + (end == arrow ? 2 : 1));
    }
    chains = {{}};
    const Ty* type = nullptr;
    for (size_t k = 0; k < parts.size(); ++k)
    {
      std::string name = parts[k];
      bool call = !name.empty() && name.back() == ')';
      if (call)
        name = trimmed(name.substr(0, name.find('(')));
      std::vector<Decl*> found;
      if (k == 0)
        found = this->meant("assume", name, false, error);
      else
        for (ClassDecl* c : this->membersOf(type))
        {
          for (Decl* m : c->members)
            if ((m->kind == NodeKind::VariableDecl || m->kind == NodeKind::FunctionDecl) && declarationName(m, *this->program.symbols) == name)
              found.push_back(this->server.canonical(this->q.global(), m));
          if (!found.empty())
            break;
        }
      std::erase_if(found, [&](Decl* d) { return (d->kind == NodeKind::FunctionDecl) != call; });
      if (found.empty())
      {
        if (error.empty())
          error = "assume: " + name + " is no " + (call ? "function" : "variable or data member (a call is written `" + name + "()`)") +
                  (k ? " of what comes before it in `" + written + "`" : "");
        return false;
      }
      std::vector<std::vector<Decl*>> longer;
      for (const std::vector<Decl*>& chain : chains)
        for (Decl* d : found)
        {
          longer.push_back(chain);
          longer.back().push_back(d);
        }
      chains = std::move(longer);
      type = this->q.global().typeOfDecl(found[0]);
      if (type && type->kind == TyKind::Function)
        type = type->inner;
    }
    return true;
  }

  // `EXPRESSION` of --assume into the rules: names joined by `->` and `.`, `!`, a comparison with nullptr, true, false or an
  // enumerator, and several of those joined by `&&`.
  bool assume(std::string text, bool holds, std::string& error)
  {
    text = trimmed(text);
    if (size_t both = outside(text, "&&"), either = outside(text, "||"); both != std::string::npos || either != std::string::npos)
    {
      if ((holds ? either : both) != std::string::npos)
      {
        error = "assume: `" + text + "` says that one of several holds, not which: assume each on its own";
        return false;
      }
      size_t at = holds ? both : either;
      return this->assume(text.substr(0, at), holds, error) && this->assume(text.substr(at + 2), holds, error);
    }
    if (text.starts_with("!") && !text.starts_with("!="))
      return this->assume(text.substr(1), !holds, error);
    if (text.starts_with("("))
      if (int open = 0; true)
        for (size_t i = 0; i < text.size(); ++i)
          if (open += text[i] == '(' ? 1 : text[i] == ')' ? -1 : 0; open == 0)
          {
            if (i + 1 == text.size())
              return this->assume(text.substr(1, i - 1), holds, error);
            break;
          }
    Assumption a;
    a.text = (holds ? "" : "!") + text;
    size_t equal = outside(text, "=="), unequal = outside(text, "!=");
    std::string left = text;
    a.value = Known::of(holds);
    if (size_t at = std::min(equal, unequal); at != std::string::npos)
    {
      bool same = (equal == at) == holds;
      left = trimmed(text.substr(0, at));
      std::string right = trimmed(text.substr(at + 2));
      a.text = left + (same ? " == " : " != ") + right;
      if (right == "nullptr" || right == "false")
        a.value = Known::of(!same);
      else if (right == "true")
        a.value = Known::of(same);
      else
      {
        std::vector<Decl*> found = this->meant("assume", right, false, error);
        if (found.empty())
          return false;
        if (found[0]->kind != NodeKind::EnumeratorDecl)
        {
          error = "assume: " + left + " is compared with " + right + ", which is no enumerator, nullptr, true or false";
          return false;
        }
        a.value = {Known::Unknown, found[0]};
        a.differs = !same;
      }
    }
    if (left.find_first_of("<>=+*/%&|^?,\"'") != std::string::npos && left.find("->") == std::string::npos)
    {
      error = "assume: `" + left + "` is no name, nor names joined by `->` and `.`";
      return false;
    }
    std::vector<std::vector<Decl*>> chains;
    if (!this->chainOf(left, chains, error))
      return false;
    for (std::vector<Decl*>& chain : chains)
    {
      Assumption one = a;
      one.chain = std::move(chain);
      this->rules.assumptions.push_back(std::move(one));
    }
    return true;
  }

  static std::vector<std::string> strings(const Json& value)
  {
    if (value.kind == Json::String)
      return {value.text};
    std::vector<std::string> out;
    for (const Json& item : value.items)
      out.push_back(item.text);
    return out;
  }

  // A list's items, of which one may hold several (`Inserter,Loader`); a comma in parentheses or angle brackets is a name's
  // own (an id's parameters, `Ledger::add(i32, i32)`; a template's arguments).
  static std::vector<std::string> listed(const Json& value)
  {
    std::vector<std::string> out;
    for (const std::string& item : strings(value))
      for (size_t from = 0; from <= item.size();)
      {
        size_t comma = std::string::npos;
        int depth = 0;
        for (size_t i = from; i < item.size() && comma == std::string::npos; ++i)
          if (item[i] == '(' || item[i] == '<')
            ++depth;
          else if ((item[i] == ')' || item[i] == '>') && depth > 0)
            --depth;
          else if (item[i] == ',' && depth == 0)
            comma = i;
        if (std::string one = trimmed(item.substr(from, comma == std::string::npos ? std::string::npos : comma - from)); !one.empty())
          out.push_back(one);
        if (comma == std::string::npos)
          break;
        from = comma + 1;
      }
    return out;
  }

  // Whether a file's path is the path given or under it as a folder (`src/Map` is not `src/MapGen/`); the path given with
  // either slash and with `./` before it.
  static bool isUnder(const std::string& path, std::string given)
  {
    std::replace(given.begin(), given.end(), '\\', '/');
    while (given.starts_with("./"))
      given.erase(0, 2);
    if (given.empty() || path == given)
      return true;
    return path.starts_with(given.back() == '/' ? given : given + "/");
  }

  ClassDecl* classMeant(const char* what, const std::string& name, std::string& error)
  {
    std::vector<Decl*> found = this->meant(what, name, true, error);
    if (found.empty())
      return nullptr;
    Decl* defined = this->q.global().definitionOf(found[0]);
    return static_cast<ClassDecl*>(defined ? defined : found[0]);
  }

  // A request's parameters into the rules and what is asked; false, with error, for one that names nothing.
  bool take(const Json& args, std::string& error)
  {
    this->rules.sites = args["sites"].boolean;
    this->rules.lambdas = args["lambdas"].boolean;
    for (const std::string& text : strings(args["assume"]))
      if (!this->assume(text, true, error))
        return false;
    if (args.has("as") && this->asked.walks && !(this->rules.as = this->classMeant("as", args["as"].text, error)))
      return false;
    for (const std::string& name : listed(args["types"]))
    {
      bool under = name[0] == '+';
      ClassDecl* c = this->classMeant("types", under ? name.substr(1) : name, error);
      if (!c)
        return false;
      this->rules.types.push_back(c);
      if (under)
        for (ClassDecl* d : this->server.derivedOf(this->program, c))
          this->rules.types.push_back(d);
      this->rules.typed = true;
    }
    std::unordered_set<ClassDecl*> seen;
    std::erase_if(this->rules.types, [&](ClassDecl* c) { return !seen.insert(c).second; });
    if (args.has("typesUnder"))
    {
      if (!this->rules.typed)
        error = "typesUnder: which class's objects types is about: give types too";
      for (const std::string& name : listed(args["typesUnder"]))
        if (ClassDecl* c = error.empty() ? this->classMeant("typesUnder", name, error) : nullptr)
          this->rules.typesUnder.push_back(c);
      if (!error.empty())
        return false;
    }
    for (const std::string& name : listed(args["withoutLambdasPassedTo"]))
    {
      std::vector<Decl*> found = this->meant("withoutLambdasPassedTo", name, false, error);
      if (found.empty())
        return false;
      this->rules.withoutLambdasTo.insert(found.begin(), found.end());
    }
    for (const std::string& pair : strings(args["instantiation"]))
    {
      size_t equal = pair.find('=');
      if (equal == std::string::npos || trimmed(pair.substr(0, equal)).empty() || trimmed(pair.substr(equal + 1)).empty())
      {
        error = "instantiation: a template's parameter and its argument, T=Inserter, not " + pair;
        return false;
      }
      this->rules.instantiation.push_back({trimmed(pair.substr(0, equal)), trimmed(pair.substr(equal + 1))});
    }
    std::vector<std::string> cuts = listed(args["cut"]);
    if (args.has("cutFile"))
    {
      std::string text;
      if (!Queries::readText(args["cutFile"].text, text))
      {
        error = "cutFile: " + args["cutFile"].text + " cannot be read";
        return false;
      }
      for (size_t from = 0; from < text.size();)
      {
        size_t end = std::min(text.find('\n', from), text.size());
        std::string line = text.substr(from, end - from);
        // (a comment's `#` starts the line or follows a space: a lambda's id has one of its own, `update::lambda#1`)
        size_t comment = line.find('#');
        while (comment != std::string::npos && comment > 0 && line[comment - 1] != ' ' && line[comment - 1] != '\t')
          comment = line.find('#', comment + 1);
        // (a line with ` -> ` is a rule about one caller: with ` = ` its receivers, else a call cut)
        if (std::string name = trimmed(line.substr(0, comment)); name.find(" -> ") != std::string::npos)
        {
          if (!this->callRule(name, name.find(" = ") != std::string::npos, error))
            return false;
        }
        else if (!name.empty())
          cuts.push_back(name);
        from = end + 1;
      }
    }
    for (const std::string& text : strings(args["cutCall"]))
      if (!this->callRule(text, false, error))
        return false;
    for (const std::string& text : strings(args["typesAt"]))
      if (!this->callRule(text, true, error))
        return false;
    // (an operator's own `/` and `*` make its name no path and no pattern)
    auto has = [](const std::string& name, char c)
    {
      size_t op = name.rfind("operator");
      return name.substr(0, op).find(c) != std::string::npos;
    };
    for (const std::string& name : cuts)
      if (has(name, '/'))
        this->cutPaths.push_back(name);
      else if (has(name, '*') || name.find("::lambda#") != std::string::npos) // (a lambda's id is no declaration's name)
        this->cutPatterns.push_back(name);
      else
      {
        std::vector<Decl*> found = this->meant("cut", name, false, error);
        if (found.empty())
          return false;
        this->cutFunctions.insert(found.begin(), found.end());
      }
    return true;
  }

  // An operator's own `/` and `*` make its name no path and no pattern.
  static bool hasOutsideOperator(const std::string& name, char c) { return name.substr(0, name.rfind("operator")).find(c) != std::string::npos; }

  bool named(const char* what, const std::string& text, Named& out, std::string& error)
  {
    out.text = text;
    // (a lambda is named by its id, which no declaration has: `update::lambda#1`)
    if (hasOutsideOperator(text, '/') || hasOutsideOperator(text, '*') || text.find("::lambda#") != std::string::npos)
      return true;
    std::vector<Decl*> found = this->meant(what, text, false, error);
    out.functions.insert(found.begin(), found.end());
    return !found.empty();
  }

  bool fits(const Named& named, const Node& n)
  {
    if (n.lambda == CallGraph::NO_LAMBDA && named.functions.count(n.function))
      return true;
    if (!named.functions.empty())
      return false;
    if (hasOutsideOperator(named.text, '/'))
      return Queries::hasTokens(n.function) && isUnder(this->q.pathOf(this->codeFile(n.function)), named.text);
    return matches(this->title(n), named.text);
  }

  // `CALLER -> CALLEE`, or (types) `CALLER -> BASE::FUNCTION = CLASS,CLASS`.
  bool callRule(const std::string& text, bool types, std::string& error)
  {
    const char* what = types ? "typesAt" : "cutCall";
    const size_t arrow = text.find(" -> "), equal = types ? text.find(" = ", arrow == std::string::npos ? 0 : arrow) : std::string::npos;
    CallRule rule;
    rule.text = text;
    rule.types = types;
    const std::string caller = arrow == std::string::npos ? std::string() : trimmed(text.substr(0, arrow));
    const std::string callee = arrow == std::string::npos ? std::string() : trimmed(text.substr(arrow + 4, equal == std::string::npos ? std::string::npos : equal - arrow - 4));
    if (caller.empty() || callee.empty() || (types && equal == std::string::npos))
    {
      error = std::string(what) + (types ? ": a caller, a virtual function and its receivers' classes, `Inserter::update -> Entity::onMoved = Inserter,Loader`, not " : ": a caller and what it calls, `Inserter::update -> Entity::dump`, not ") + text;
      return false;
    }
    if (!this->named(what, caller, rule.caller, error) || !this->named(what, callee, rule.callee, error))
      return false;
    if (types)
    {
      if (rule.callee.functions.empty())
      {
        error = "typesAt: " + callee + " names no function: the virtual function called is given by its name";
        return false;
      }
      for (const std::string& name : listed(Json(text.substr(equal + 3))))
        if (ClassDecl* c = this->classMeant("typesAt", name, error))
          rule.receivers.push_back(c);
        else
          return false;
    }
    this->callRules.push_back(std::move(rule));
    return true;
  }

  // The rules about one caller, on what its code was found to call.
  void applyCallRules(CallGraph& graph, const Node& node, CallGraph::Found& found)
  {
    for (CallRule& rule : this->callRules)
    {
      if (!this->fits(rule.caller, node))
        continue;
      if (!rule.types)
      {
        rule.met += std::erase_if(found.calls, [&](const CallGraph::Call& c) { return this->fits(rule.callee, nodeOf(c.unit)); });
        continue;
      }
      std::unordered_set<Decl*> called, kept;
      for (Decl* f : rule.callee.functions)
      {
        f = graph.canonical(f);
        called.insert(f);
        for (ClassDecl* c : rule.receivers)
          if (Decl* runs = graph.finalOverrider(c, static_cast<FunctionDecl*>(f)))
            kept.insert(runs);
      }
      std::erase_if(found.calls, [&](const CallGraph::Call& c)
      {
        if (!c.dispatched || !called.count(c.overrides ? c.overrides : c.unit.function))
          return false;
        ++rule.met;
        return kept.count(c.unit.function) == 0;
      });
    }
  }

  // Whether a name matches a pattern whose `*` is any text.
  static bool matches(std::string_view name, std::string_view pattern)
  {
    size_t star = pattern.find('*');
    if (star == std::string_view::npos)
      return name == pattern;
    if (name.substr(0, star) != pattern.substr(0, star))
      return false;
    pattern.remove_prefix(star + 1);
    for (size_t from = star; from <= name.size(); ++from)
      if (matches(name.substr(from), pattern))
        return true;
    return false;
  }

  bool isCut(Decl* f)
  {
    if (this->cutFunctions.count(f))
      return true;
    if (!this->cutPaths.empty() && Queries::hasTokens(f))
    {
      std::string path = this->q.pathOf(this->codeFile(f));
      for (const std::string& p : this->cutPaths)
        if (isUnder(path, p))
          return true;
    }
    if (this->cutPatterns.empty())
      return false;
    std::string name = this->qualified(f);
    return std::any_of(this->cutPatterns.begin(), this->cutPatterns.end(), [&](const std::string& p) { return matches(name, p); });
  }

  // A lambda cut by its own id (`update::lambda#1`) or a pattern of it (`update::lambda*`); its function's cut is its own too.
  bool isCutLambda(const Node& n)
  {
    if (this->cutPatterns.empty())
      return false;
    std::string name = this->title(n);
    return std::any_of(this->cutPatterns.begin(), this->cutPatterns.end(), [&](const std::string& p) { return matches(name, p); });
  }

  // ---- the walk ----

  // The units a walk from functions starts at: on an object of --as's class, of --instantiation's instances.
  bool rootsOf(CallGraph& graph, const std::vector<Decl*>& found, std::vector<Unit>& roots, std::string& error)
  {
    for (Decl* d : found)
    {
      Unit unit{graph.canonical(d)};
      if (this->rules.as)
      {
        ClassDecl* owner = graph.ownerOf(unit.function);
        if (!owner || (unit.function->flags & DF_Static) || !graph.isOrDerives(static_cast<ClassDecl*>(this->rules.as), owner))
        {
          error = "as: " + this->qualified(unit.function) + " runs on no object of " + this->qualified(this->rules.as) +
                  (owner && !(unit.function->flags & DF_Static) ? ", which does not derive from " + this->qualified(owner) : std::string());
          return false;
        }
        unit.as = this->rules.as;
      }
      if (this->rules.instantiation.empty())
      {
        roots.push_back(unit);
        continue;
      }
      const std::vector<const CallGraph::Instance*>& instances = graph.instancesOf(unit.function);
      size_t before = roots.size();
      for (const CallGraph::Instance* i : instances)
      {
        bool fits = true;
        for (const auto& [param, type] : this->rules.instantiation)
          fits = fits && std::any_of(i->args.pairs.begin(), i->args.pairs.end(), [&](const auto& pair)
          {
            if (graph.nameOf(pair.first) != param)
              return false;
            // (as the error below writes them, with or without the spaces)
            std::string written = this->q.typeText(pair.second), wanted = type;
            std::erase(written, ' ');
            std::erase(wanted, ' ');
            return written == wanted || written.ends_with("::" + wanted);
          });
        if (fits)
        {
          unit.code = i->body;
          roots.push_back(unit);
        }
      }
      if (roots.size() == before)
      {
        std::string asked;
        for (const auto& [param, type] : this->rules.instantiation)
          asked += (asked.empty() ? "" : ", ") + param + " = " + type;
        error = "instantiation: " + this->qualified(unit.function) + (instances.empty() ? " has no instances" : " has no instance with " + asked + "; its instances:");
        for (size_t k = 0; k < instances.size() && k < 30; ++k)
        {
          std::string line;
          for (const auto& pair : instances[k]->args.pairs)
            line += (line.empty() ? "" : ", ") + graph.nameOf(pair.first) + " = " + this->q.typeText(pair.second);
          error += "\n  " + line;
        }
        if (instances.size() > 30)
          error += "\n  ... " + std::to_string(instances.size() - 30) + " more";
        return false;
      }
    }
    return true;
  }

  // The functions reached from some through the calls that can be followed, breadth first, each with the call that reached
  // it first; it ends where one of until is reached, when given. onRead(unit, node, depth, found) for each code read.
  template<class OnRead>
  Walk walk(CallGraph& graph, const std::vector<Unit>& from, int64_t maxDepth, const std::unordered_set<Decl*>* until, OnRead&& onRead)
  {
    Walk walk;
    std::deque<std::pair<Unit, int64_t>> pending;
    std::unordered_set<Unit, CallGraph::UnitHash> visited;
    std::unordered_map<Node, bool, NodeHash> cuts;
    std::unordered_set<const Decl*> assumed;
    for (const Assumption& a : this->rules.assumptions)
      if (a.chain.back()->kind == NodeKind::VariableDecl)
        assumed.insert(a.chain.back());
    for (const Unit& u : from)
      if (visited.insert(u).second)
      {
        if (walk.steps.emplace(nodeOf(u), Step{}).second)
          walk.order.push_back(nodeOf(u));
        pending.push_back({u, 0});
      }
    // (a depth's units are read at once, on several threads, and then taken in their order)
    std::vector<CallGraph::Found> read;
    std::vector<Unit> units;
    size_t next = 0;
    while (!walk.hit.function)
    {
      if (next == read.size())
      {
        if (pending.empty())
          break;
        units.clear();
        for (size_t k = 0; k < pending.size() && k < 4096 && pending[k].second == pending.front().second; ++k)
          units.push_back(pending[k].first);
        read.assign(units.size(), {});
        graph.forEach(units.size(), [&](size_t i, CallGraph& g) { read[i] = g.read(units[i]); });
        next = 0;
      }
      auto [unit, depth] = pending.front();
      pending.pop_front();
      Node node = nodeOf(unit);
      CallGraph::Found found = std::move(read[next++]);
      if (!found.body)
      {
        walk.steps[node].body = false;
        continue;
      }
      walk.lambdasLeftOut += found.lambdasLeftOut;
      walk.readAs[node].push_back(unit);
      this->applyCallRules(graph, node, found);
      onRead(unit, node, depth, found);
      for (const CallGraph::Access& a : found.accesses)
        if (a.write && assumed.count(a.variable))
          for (const Assumption& x : this->rules.assumptions)
            if (x.chain.back() == a.variable)
              walk.assumedWritten.emplace(x.text, this->title(node) + "  " + this->at(a.file, a.token));
      for (const CallGraph::Unfollowed& u : found.unfollowed)
        walk.unfollowed.push_back({node, u});
      for (CallGraph::Call& c : found.calls)
      {
        Node callee = nodeOf(c.unit);
        bool known = walk.steps.count(callee);
        if (maxDepth >= 0 && depth + 1 > maxDepth)
        {
          walk.beyond += !known;
          continue;
        }
        if (!visited.insert(c.unit).second)
          continue;
        // (every instance on any object: what a narrower one does is in it)
        if ((c.unit.as || c.unit.code || c.unit.object) && visited.count(Unit{c.unit.function, c.unit.lambda}))
          continue;
        auto [cut, asked] = cuts.emplace(callee, false);
        if (asked && (!this->cutFunctions.empty() || !this->cutPatterns.empty() || !this->cutPaths.empty()))
          cut->second = this->isCut(callee.function) || (callee.lambda != CallGraph::NO_LAMBDA && this->isCutLambda(callee));
        if (!known)
        {
          Step step{node, c, depth + 1};
          step.cut = cut->second;
          walk.steps.emplace(callee, std::move(step));
          walk.order.push_back(callee);
        }
        if (until)
          walk.cameBy.emplace(c.unit, std::pair{unit, c});
        if (until && until->count(callee.function) && callee.lambda == CallGraph::NO_LAMBDA)
        {
          walk.hit = c.unit;
          break;
        }
        if (!cut->second)
          pending.push_back({c.unit, depth + 1});
      }
    }
    return walk;
  }

  // ---- what an answer ends with ----

  // The calls a walk could not follow.
  std::string cannotFollow(const Walk& walk, const char* why)
  {
    std::string text;
    for (CallGraph::Unfollowed::Why which : {CallGraph::Unfollowed::Value, CallGraph::Unfollowed::Untyped, CallGraph::Unfollowed::NoType})
    {
      std::set<std::string> rows;
      for (const auto& [in, u] : walk.unfollowed)
        if (u.why == which)
          rows.insert(this->title(in) + "  " + this->q.pathOf(u.file) + ":" + std::to_string(this->q.lineOf(u.file, u.token)) + ": " +
                      this->q.lineText(u.file, this->q.lineOf(u.file, u.token), 100));
      if (rows.empty())
        continue;
      text += which == CallGraph::Unfollowed::Untyped ? "\nplaces whose types are not known (" + std::to_string(rows.size()) + "), where a call may be missing:"
              : which == CallGraph::Unfollowed::NoType ? "\nvirtual calls that no object of the types given receives (" + std::to_string(rows.size()) + "), left out:"
                     : "\ncalls it cannot follow (" + std::to_string(rows.size()) + "): through a function pointer or a std::Function, " + why;
      size_t k = 0;
      for (const std::string& row : rows)
      {
        if (k++ == 20)
        {
          text += "\n  ... " + std::to_string(rows.size() - 20) + " more";
          break;
        }
        text += "\n  " + row;
      }
    }
    return text;
  }

  // What the rules did that the reader has to know: an assumption that decided nothing, one that the code reached undoes, the
  // lambdas left out.
  std::vector<std::string> notes(const CallGraph& graph, const Walk& walk)
  {
    std::vector<std::string> out;
    std::map<std::string, size_t> met;
    for (const Assumption& a : graph.rules.assumptions)
      met[a.text] += a.met;
    for (const auto& [text, times] : met)
      if (times == 0)
        out.push_back("no code reached asks `" + text + "`: the assumption left nothing out");
    for (const auto& [text, place] : walk.assumedWritten)
      out.push_back("`" + text + "` is assumed throughout, and code reached writes it: " + place);
    if (walk.lambdasLeftOut)
      out.push_back(std::to_string(walk.lambdasLeftOut) + (walk.lambdasLeftOut == 1 ? " lambda is" : " lambdas are") + " left out, passed to the functions given");
    for (const CallRule& rule : this->callRules)
      out.push_back(rule.met == 0 ? "no call reached is one of `" + rule.text + "`: the rule left nothing out"
                                  : "`" + rule.text + "`: " + std::to_string(rule.met) + (rule.met == 1 ? " call" : " calls") + (rule.types ? " kept to its classes" : " left out"));
    return out;
  }

  std::string notesText(const CallGraph& graph, const Walk& walk)
  {
    std::string text;
    for (const std::string& n : this->notes(graph, walk))
      text += "\nnote: " + n;
    return text;
  }

  void putEnd(const CallGraph& graph, const Walk& walk)
  {
    std::set<std::tuple<std::string, const ParsedFile*, uint32_t, CallGraph::Unfollowed::Why>> said;
    for (const auto& [in, u] : walk.unfollowed)
    {
      if (!said.insert({this->idOf(in), u.file, u.token, u.why}).second)
        continue;
      Json r = this->record("unfollowed");
      r.set("in", this->idOf(in)).set("why", CallGraph::whyWord(u.why));
      this->setPlace(r, u.file, u.token);
      this->put(r);
    }
    for (const std::string& n : this->notes(graph, walk))
      this->put(this->record("note").set("text", n));
    Json end = this->record("end");
    end.set("functions", walk.order.size()).set("deeper", walk.beyond);
    this->put(end);
  }

  std::string ruleWords() const
  {
    std::string text = this->rules.typed ? "a virtual call: the overrides of the types given" : "a virtual call: every override";
    return " (" + text + "; the destructors it runs too)";
  }

  // What says which instance of a template a unit is: its copy of the code, or its class's instance. Null: every one.
  static const void* instanceOf(const Unit& u) { return u.code ? static_cast<const void*>(u.code) : static_cast<const void*>(u.object); }

  // An instance as records name it: its template's and its class's arguments (`F = Order::lambda, It = Item*`), a class's
  // instance by its type.
  const std::string& instanceText(const Unit& u)
  {
    auto [it, fresh] = this->instanceTexts.try_emplace(instanceOf(u));
    if (fresh && u.code && this->q.walkGraph)
    {
      if (const CallGraph::Instance* i = this->q.walkGraph->instanceOf(u.function, u.code))
        it->second = this->q.walkGraph->argumentsText(*i);
    }
    else if (fresh && u.object)
      it->second = this->q.typeText(u.object);
    return it->second;
  }

  // from: the unit whose code has the call, when the records keep a template's instances apart. through: the library's
  // function that makes the call, when from's code has the library's call that leads to it.
  void putCall(const Node& from, const CallGraph::Call& c, int64_t depth, const Unit* fromUnit = nullptr, Decl* through = nullptr)
  {
    Json r = this->record("call");
    r.set("from", this->idOf(from)).set("to", this->idOf(nodeOf(c.unit))).set("how", CallGraph::howWord(c.how));
    if (fromUnit && instanceOf(*fromUnit) && !this->instanceText(*fromUnit).empty())
      r.set("fromInstance", this->instanceText(*fromUnit));
    if (fromUnit && instanceOf(c.unit) && !this->instanceText(c.unit).empty())
      r.set("instance", this->instanceText(c.unit));
    this->setPlace(r, c.file, c.token);
    if (depth >= 0)
      r.set("depth", depth);
    if (c.overrides)
      r.set("overrides", this->idKept(c.overrides));
    if (c.deletes)
      r.set("deletes", this->nameKept(c.deletes));
    if (c.receiver)
      r.set("receiverClass", this->nameKept(c.receiver));
    if (c.object.root != CallGraph::Root::None)
      r.set("object", c.object.text).set("root", CallGraph::rootWord(c.object.root));
    if (!c.goes.empty())
      r.set("goes", c.goes);
    if (through)
      r.set("through", this->idKept(through));
    this->put(r);
  }

  void putAccess(const Node& in, const CallGraph::Access& a)
  {
    Json r = this->record(a.write ? "write" : "read");
    r.set("in", this->idOf(in)).set("variable", this->nameKept(a.variable)).set("storage", storageOf(a.variable));
    this->setPlace(r, a.file, a.token);
    if (a.path.root != CallGraph::Root::None)
      r.set("path", a.path.text).set("root", CallGraph::rootWord(a.path.root));
    this->put(r);
  }

  // readAs: the units read of it; its instances, when it was read as some of a template's and never as all of them.
  void putFunction(const Node& n, const Step& step, const std::vector<Unit>* readAs = nullptr)
  {
    Json r = this->record("function");
    this->setNode(r, n);
    r.set("depth", step.depth);
    if (readAs && !readAs->empty() && std::all_of(readAs->begin(), readAs->end(), [](const Unit& u) { return instanceOf(u) != nullptr; }))
    {
      std::set<std::string> texts;
      for (const Unit& u : *readAs)
        if (!this->instanceText(u).empty())
          texts.insert(this->instanceText(u));
      Json list = Json::array();
      for (const std::string& t : texts)
        list.push(t);
      if (!texts.empty())
        r.set("instances", std::move(list));
    }
    if (step.by.function)
      r.set("from", this->idOf(step.by));
    if (step.cut)
      r.set("cut", true);
    if (!step.body)
      r.set("body", false);
    this->put(r);
  }

  // ---- effects ----

  std::string effects(const std::string& name, int64_t line, std::string& error)
  {
    std::vector<Decl*> found = this->q.functionsNamed("effects", name, line, error);
    if (found.empty())
      return std::string();
    CallGraph& graph = this->walkGraph();
    graph.wantsPaths = this->rules.sites || this->asked.records;
    std::vector<Unit> roots;
    if (!this->rootsOf(graph, found, roots, error))
      return std::string();
    struct Effect
    {
      bool written = false;
      Node in; // the first function found to write it (else to read it)
      const ParsedFile* file = nullptr;
      uint32_t token = 0;
      std::unordered_set<Node, NodeHash> writers, readers;
      std::vector<std::pair<Node, CallGraph::Access>> sites;
    };
    std::unordered_map<Decl*, Effect> effects;
    std::set<std::tuple<Decl*, const ParsedFile*, uint32_t, bool, std::string>> listedSites;
    Walk walk = this->walk(graph, roots, this->asked.depth, nullptr, [&](const Unit&, const Node& node, int64_t, const CallGraph::Found& read)
    {
      for (const CallGraph::Access& a : read.accesses)
      {
        if (!a.write && !this->asked.reads)
          continue;
        Effect& e = effects[a.variable];
        if (!e.in.function || (a.write && !e.written))
          e.written = e.written || a.write, e.in = node, e.file = a.file, e.token = a.token;
        (a.write ? e.writers : e.readers).insert(node);
        if ((this->rules.sites || this->asked.records) && listedSites.insert({a.variable, a.file, a.token, a.write, a.path.text}).second)
          e.sites.push_back({node, a});
      }
    });
    // By class (globals first), each name once: `name  written in FUNCTION  place`; without functions, `name (N)` on the
    // class's line, those only read after `reads`.
    std::map<std::string, std::map<std::string, std::pair<bool, std::vector<std::string>>>> byOwner;
    size_t written = 0, read = 0;
    std::vector<std::pair<std::string, const Effect*>> records;
    // (two variables of one name, each private to its file or static in its function, are told apart by their places)
    std::map<std::string, int> namesakes;
    for (const auto& [d, e] : effects)
      ++namesakes[this->qualified(d)];
    for (const auto& [d, e] : effects)
    {
      bool member = d->parent && d->parent->kind == NodeKind::ClassDecl;
      std::string full = this->qualified(d);
      size_t colons = member ? full.rfind("::") : std::string::npos;
      (e.written ? written : read) += 1;
      if (this->asked.records)
      {
        records.push_back({full, &e});
        continue;
      }
      std::string own = member && colons != std::string::npos ? full.substr(colons + 2) : full;
      if (std::string storage = storageOf(d); storage == "thread_local" || (storage == "static" && !member))
        own += " [" + storage + "]";
      if (namesakes[full] > 1)
        own += " (" + this->q.place(d) + ")";
      std::vector<std::string> how;
      if (this->rules.sites)
        for (const auto& [in, a] : e.sites)
          how.push_back(std::string("  ") + (a.write ? "written in " : "read in ") + this->title(in) + "  " + this->at(a.file, a.token) +
                        (a.path.text.empty() ? "" : "  through " + a.path.text));
      else if (this->asked.functions)
        how.push_back(std::string("  ") + (e.written ? "written in " : "read in ") + this->title(e.in) + "  " + this->at(e.file, e.token));
      else if (size_t n = e.written ? e.writers.size() : e.readers.size(); n > 1)
        how.push_back(" (" + std::to_string(n) + ")");
      byOwner[member && colons != std::string::npos ? full.substr(0, colons) : std::string()][own] = {e.written, std::move(how)};
    }
    if (this->asked.records)
    {
      for (const Node& n : walk.order)
        this->putFunction(n, walk.steps[n]);
      std::sort(records.begin(), records.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      for (const auto& [full, e] : records)
        for (const auto& [in, a] : e->sites)
          this->putAccess(in, a);
      this->putEnd(graph, walk);
      return this->out;
    }
    size_t reached = walk.order.size() - std::min(walk.order.size(), found.size());
    std::string text = this->q.named(found, name) + " writes " + std::to_string(written) + (written == 1 ? " data member or global" : " data members and globals");
    if (this->asked.reads)
      text += " and only reads " + std::to_string(read);
    text += ", itself and the " + std::to_string(reached) + (reached == 1 ? " function" : " functions") + " it can call" +
            (this->asked.depth >= 0 ? " through " + std::to_string(this->asked.depth) + (this->asked.depth == 1 ? " call" : " calls") + " or fewer" : "") + this->ruleWords();
    bool lines = this->asked.functions || this->rules.sites, counts = false;
    for (const auto& [owner, names] : byOwner)
      for (const auto& [own, how] : names)
        counts = counts || (!lines && !how.second.empty());
    if (counts)
      text += "; (N): in N functions";
    size_t shown = 0, left = 0;
    for (const auto& [owner, names] : byOwner)
    {
      if (shown >= this->asked.limit)
      {
        left += names.size();
        continue;
      }
      text += "\n" + (owner.empty() ? std::string("globals") : owner);
      if (lines)
      {
        for (const auto& [own, how] : names)
          for (const std::string& row : how.second)
            if (shown++ < this->asked.limit)
              text += "\n  " + own + row;
            else
              ++left;
        continue;
      }
      // (written, then only read)
      std::string line[2];
      for (const auto& [own, how] : names)
        if (shown++ < this->asked.limit)
          line[how.first] += (line[how.first].empty() ? "" : ", ") + own + (how.second.empty() ? "" : how.second[0]);
        else
          ++left;
      text += ": " + line[1] + (line[0].empty() ? "" : (line[1].empty() ? "reads " : "; reads ") + line[0]);
    }
    if (left)
      text += "\n... " + std::to_string(left) + " more (limit shows more)";
    if (walk.beyond)
      text += "\ncalls deeper than depth " + std::to_string(this->asked.depth) + ", not followed (" + std::to_string(walk.beyond) + ")";
    text += this->cannotFollow(walk, "whose target may write anything");
    std::set<std::string> bodiless;
    // (a pure virtual function's overrides are reached where it is called)
    for (const Node& n : walk.order)
      if (!walk.steps[n].body && !(n.function->flags & (DF_Pure | DF_Default)))
        bodiless.insert(this->qualified(n.function));
    if (!bodiless.empty())
    {
      text += "\nfunctions it can call that have no body here (" + std::to_string(bodiless.size()) + "): imported C, built in or declared alone";
      size_t k = 0;
      for (const std::string& n : bodiless)
      {
        if (k++ == 20)
        {
          text += "\n  ... " + std::to_string(bodiless.size() - 20) + " more";
          break;
        }
        text += "\n  " + n;
      }
    }
    // (what a cut function writes is not among the above)
    std::set<std::string> cut;
    for (const Node& n : walk.order)
      if (walk.steps[n].cut)
        cut.insert(this->qualified(n.function));
    if (!cut.empty())
    {
      text += "\nfunctions cut, not entered (" + std::to_string(cut.size()) + "):";
      size_t k = 0;
      for (const std::string& n : cut)
      {
        if (k++ == 20)
        {
          text += "\n  ... " + std::to_string(cut.size() - 20) + " more";
          break;
        }
        text += "\n  " + n;
      }
    }
    return text + this->notesText(graph, walk) + this->q.errorsNote();
  }

  // ---- callees, reach ----

  // One call as an answer's line has it, after what is called.
  std::string calledText(const CallGraph::Call& c, const std::string& in, bool body)
  {
    std::string row = c.how == How::Lambda ? "  (written " : c.how == How::Stored ? "  (a value called " : "  (called ";
    row += (in.empty() ? "" : "in " + in + " ") + "at " + this->at(c.file, c.token);
    if (!c.goes.empty())
      row += ", " + c.goes;
    if (this->rules.sites && !c.object.text.empty())
      row += ", on " + c.object.text + (c.object.root == CallGraph::Root::This || c.object.root == CallGraph::Root::Other
                                          ? std::string()
                                          : std::string(" (") + CallGraph::rootWord(c.object.root) + ")");
    if (c.overrides)
      row += ", an override of " + this->qualified(c.overrides);
    if (c.deletes)
      row += ", a delete of " + this->qualified(c.deletes);
    if (!body && !(c.unit.function->flags & (DF_Pure | DF_Default)))
      row += ", no body here";
    return row + ")";
  }

  // The functions some call, to a depth, each once by depth, or (sites) each call. what: what the answer says they do.
  std::string called(const std::vector<Decl*>& found, const std::string& title, bool everything, std::string& error)
  {
    CallGraph& graph = this->walkGraph();
    graph.wantsPaths = this->rules.sites || this->asked.records;
    std::vector<Unit> roots;
    if (!this->rootsOf(graph, found, roots, error))
      return std::string();
    int64_t maxDepth = this->asked.depth;
    std::vector<std::tuple<Unit, CallGraph::Call, int64_t>> sites;
    std::unordered_map<Node, std::vector<CallGraph::Access>, NodeHash> accesses;
    bool each = this->rules.sites || (this->asked.records && !everything);
    graph.rules.sites = graph.rules.sites || each; // (records give every call, not a callee's first)
    // (records say each instance's calls, by the instance of what is called: a text's line is of them all)
    std::set<std::tuple<Decl*, uint32_t, const ParsedFile*, uint32_t, int, std::string, const void*, const void*>> listedSites;
    Walk walk = this->walk(graph, roots, maxDepth, nullptr, [&](const Unit& unit, const Node& node, int64_t depth, const CallGraph::Found& read)
    {
      if (each && (maxDepth < 0 || depth < maxDepth))
        for (const CallGraph::Call& c : read.calls)
          if (listedSites.insert({c.unit.function, c.unit.lambda, c.file, c.token, int(c.how), c.object.text, this->asked.records ? instanceOf(unit) : nullptr,
                                  this->asked.records ? instanceOf(c.unit) : nullptr}).second)
            sites.push_back({unit, c, depth + 1});
      if (this->asked.effects)
        for (const CallGraph::Access& a : read.accesses)
          if (a.write || this->asked.reads)
          {
            std::vector<CallGraph::Access>& list = accesses[node];
            if (std::none_of(list.begin(), list.end(), [&](const CallGraph::Access& x) { return x.variable == a.variable && x.token == a.token && x.write == a.write && x.path.text == a.path.text; }))
              list.push_back(a);
          }
    });
    if (this->asked.records)
    {
      for (const Node& n : walk.order)
      {
        this->putFunction(n, walk.steps[n], &walk.readAs[n]);
        for (const CallGraph::Access& a : accesses[n])
          this->putAccess(n, a);
      }
      for (const auto& [in, c, depth] : sites)
        this->putCall(nodeOf(in), c, depth, &in);
      this->putEnd(graph, walk);
      return this->out;
    }
    std::map<int64_t, std::vector<std::string>> byDepth;
    size_t count = 0;
    for (const Node& n : walk.order)
    {
      const Step& step = walk.steps[n];
      const bool named = !step.by.function;
      if (named && !this->asked.effects)
        continue;
      count += !named;
      if (!this->rules.sites)
      {
        std::string row = this->title(n) + "  " + this->placeOf(n) +
                          (named ? std::string() : this->calledText(step.call, step.depth > 1 ? this->title(step.by) : std::string(), step.body)) + (step.cut ? "  cut" : "");
        if (this->asked.effects)
          for (const CallGraph::Access& a : accesses[n])
            row += std::string("\n      ") + (a.write ? "writes " : "reads ") + this->qualified(a.variable) + "  " + this->at(a.file, a.token);
        byDepth[step.depth].push_back(std::move(row));
      }
    }
    for (const auto& [in, c, depth] : sites)
      byDepth[depth].push_back(this->title(nodeOf(c.unit)) + "  " + this->placeOf(nodeOf(c.unit)) +
                               this->calledText(c, depth > 1 ? this->title(nodeOf(in)) : std::string(), walk.steps[nodeOf(c.unit)].body) + (walk.steps[nodeOf(c.unit)].cut ? "  cut" : ""));
    std::string text = title + (everything ? " can run " : " calls ") + std::to_string(count) + (count == 1 ? " function" : " functions") +
                       (this->rules.sites ? " at " + std::to_string(sites.size()) + (sites.size() == 1 ? " place" : " places") : std::string()) +
                       (maxDepth == 1 ? " in its own code" : maxDepth >= 0 ? " through " + std::to_string(maxDepth) + " calls or fewer" : " at any depth") + this->ruleWords();
    size_t shown = 0;
    for (auto& [depth, rows] : byDepth)
    {
      std::sort(rows.begin(), rows.end());
      if (byDepth.size() > 1 && shown < this->asked.limit)
        text += "\ndepth " + std::to_string(depth) + " (" + std::to_string(rows.size()) + "):";
      for (const std::string& row : rows)
        if (shown++ < this->asked.limit)
          text += "\n  " + row;
    }
    if (shown > this->asked.limit)
      text += "\n... " + std::to_string(shown - this->asked.limit) + " more (limit shows more)";
    if (walk.beyond)
      text += "\ncalls deeper than depth " + std::to_string(maxDepth) + ", not followed (" + std::to_string(walk.beyond) + ")";
    return text + this->cannotFollow(walk, "whose target is not listed") + this->notesText(graph, walk) + this->q.errorsNote();
  }

  std::string callees(const std::string& name, int64_t line, std::string& error)
  {
    std::vector<Decl*> found = this->q.functionsNamed("callees", name, line, error);
    return found.empty() ? std::string() : this->called(found, this->q.named(found, name), false, error);
  }

  // The calls of the whole program, its libraries' too, by what they run.
  struct CallsTo
  {
    struct Row
    {
      Node by;
      const ParsedFile* file = nullptr;
      uint32_t token = 0;
      How how = How::Call;
      size_t places = 1;
    };
    std::unordered_map<Decl*, std::vector<Row>> rows;
  };

  const CallsTo& callsTo()
  {
    std::shared_ptr<void>& kept = this->server.cache.callsTo;
    if (!kept)
    {
      auto made = std::make_shared<CallsTo>();
      std::vector<Unit> starts; // (the lambdas in variables outside functions beside them)
      const std::vector<Decl*> functions = this->functionsUnder(std::string(), &starts, true);
      {
        // (the functions, then the lambdas; each made a unit here: a range of declarations is none to libstdc++'s insert)
        std::vector<Unit> all;
        all.reserve(functions.size() + starts.size());
        for (Decl* function : functions)
          all.push_back(Unit{function});
        all.insert(all.end(), starts.begin(), starts.end());
        starts = std::move(all);
      }
      CallGraph graph(this->server, this->program, {});
      std::vector<std::vector<std::pair<Decl*, CallsTo::Row>>> read(starts.size());
      graph.forEach(starts.size(), [&](size_t i, CallGraph& g)
      {
        for (const CallGraph::Call& c : g.read(starts[i]).calls)
        {
          auto same = std::find_if(read[i].begin(), read[i].end(), [&](const auto& r) { return r.first == c.unit.function; });
          if (same == read[i].end())
            read[i].push_back({c.unit.function, {nodeOf(starts[i]), c.file, c.token, c.how}});
          else if (same->second.file != c.file || same->second.token != c.token)
            ++same->second.places;
        }
      });
      for (auto& each : read)
        for (auto& [to, row] : each)
          made->rows[to].push_back(row);
      kept = made;
    }
    return *std::static_pointer_cast<CallsTo>(kept);
  }

  // `callers --runs`: every function whose code runs one, named in it or not.
  std::string callers(const std::string& name, int64_t line, std::string& error)
  {
    std::vector<Decl*> found = this->q.functionsNamed("callers", name, line, error);
    if (found.empty())
      return std::string();
    const CallsTo& all = this->callsTo();
    std::vector<Queries::FiledRow> rows;
    std::unordered_set<Node, NodeHash> functions;
    for (Decl* d : found)
      if (auto of = all.rows.find(this->server.canonical(this->q.global(), d)); of != all.rows.end())
        for (const CallsTo::Row& r : of->second)
        {
          if (!functions.insert(r.by).second)
            continue;
          std::string notes = r.how == How::Call ? "" : CallGraph::howWord(r.how);
          if (r.places > 1)
            notes += (notes.empty() ? "" : ", ") + std::to_string(r.places) + " places";
          rows.push_back({this->pathKept(r.file), this->q.lineOf(r.file, r.token), this->title(r.by) + (notes.empty() ? "" : "  (" + notes + ")"), std::string()});
        }
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return std::tie(a.path, a.line, a.head) < std::tie(b.path, b.line, b.head); });
    std::string out = std::to_string(rows.size()) + (rows.size() == 1 ? " function runs " : " functions run ") + this->q.named(found, name);
    const size_t more = rows.size() > this->asked.limit ? rows.size() - this->asked.limit : 0;
    rows.resize(rows.size() - more);
    if (!rows.empty())
      out += "\n" + this->q.byFile(rows);
    if (more)
      out += "\n... " + std::to_string(more) + " more (limit shows more)";
    return out + this->q.errorsNote();
  }

  // Everything some functions can run, as one walk from all of them.
  std::string reach(const std::vector<std::pair<std::string, int64_t>>& names, std::string& error)
  {
    std::vector<Decl*> all;
    std::string title;
    for (const auto& [name, line] : names)
    {
      std::vector<Decl*> found = this->q.functionsNamed("reach", name, line, error);
      if (found.empty())
        return std::string();
      title += (title.empty() ? "" : ", ") + this->q.named(found, name);
      all.insert(all.end(), found.begin(), found.end());
    }
    return this->called(all, title, true, error);
  }

  // ---- path ----

  std::string path(const std::string& from, int64_t fromLine, const std::string& to, int64_t toLine, std::string& error)
  {
    std::vector<Decl*> a = this->q.functionsNamed("path", from, fromLine, error);
    if (a.empty())
      return std::string();
    std::vector<Decl*> b = this->q.functionsNamed("path", to, toLine, error);
    if (b.empty())
      return std::string();
    CallGraph& graph = this->walkGraph();
    std::unordered_set<Decl*> targets;
    for (Decl* d : b)
      targets.insert(graph.canonical(d));
    std::string first = this->q.named(a, from), last = this->q.named(b, to);
    for (Decl* d : a)
      if (targets.count(graph.canonical(d)))
        return first + " is " + last + ": no call between";
    std::vector<Unit> roots;
    if (!this->rootsOf(graph, a, roots, error))
      return std::string();
    Walk walk = this->walk(graph, roots, -1, &targets, [](const Unit&, const Node&, int64_t, const CallGraph::Found&) {});
    if (!walk.hit.function)
    {
      size_t reached = walk.order.size() - std::min(walk.order.size(), a.size());
      return first + " cannot reach " + last + " (through the calls that can be followed: " + std::to_string(reached) + (reached == 1 ? " function" : " functions") +
             " reached, " + (this->rules.typed ? "a virtual call's overrides of the types given" : "a virtual call's every override") + " and the destructors run among them)" +
             this->cannotFollow(walk, "any of which may call it") + this->notesText(graph, walk) + this->q.errorsNote();
    }
    std::vector<std::pair<Unit, CallGraph::Call>> chain; // each unit with the call that runs it
    for (Unit u = walk.hit;;)
    {
      auto by = walk.cameBy.find(u);
      chain.push_back({u, by == walk.cameBy.end() ? CallGraph::Call{} : by->second.second});
      if (by == walk.cameBy.end())
        break;
      u = by->second.first;
    }
    std::reverse(chain.begin(), chain.end());
    std::string text = first + " reaches " + last + " through " + std::to_string(chain.size() - 1) + (chain.size() == 2 ? " call" : " calls") +
                       ", a shortest chain (calls at: the line of the next call):";
    std::vector<Queries::FiledRow> rows;
    for (size_t k = 0; k < chain.size(); ++k)
    {
      const Node n = nodeOf(chain[k].first);
      const CallGraph::Call& by = chain[k].second;
      std::string head = this->title(n);
      if (const CallGraph::Instance* i = chain[k].first.code ? graph.instanceOf(n.function, chain[k].first.code) : nullptr)
      {
        std::string arguments = graph.argumentsText(*i);
        head += " [" + (arguments.size() > 100 ? arguments.substr(0, 100) + "..." : arguments) + "]";
      }
      head += by.overrides ? " (an override of " + this->qualified(by.overrides) + ")" : by.deletes ? " (a delete of " + this->qualified(by.deletes) + ")" : std::string();
      if (k + 1 < chain.size())
      {
        const CallGraph::Call& next = chain[k + 1].second;
        std::string line = std::to_string(this->q.lineOf(next.file, next.token));
        head += (next.how == How::Lambda ? ", writes it at " : ", calls at ") + (next.file == this->codeFile(n.function) ? line : this->q.pathOf(next.file) + ":" + line);
      }
      if (n.lambda == CallGraph::NO_LAMBDA)
        rows.push_back(this->q.filedRow(n.function, head));
      else
      {
        const ParsedFile* f = this->codeFile(n.function);
        rows.push_back({this->q.pathOf(f), this->q.lineOf(f, n.lambda), head, std::string()});
      }
    }
    return text + "\n" + Queries::byFile(rows, true) + this->notesText(graph, walk) + this->q.errorsNote();
  }

  // ---- the whole graph ----

  // Every function with a body under a path (from the project's folder; empty: the program's files), by file and place.
  // lambdas, when given: those written outside any function too.
  std::vector<Decl*> functionsUnder(const std::string& under, std::vector<Unit>* lambdas = nullptr, bool library = false)
  {
    std::vector<std::pair<std::string, const ParsedFile*>> files;
    for (const ParsedFile* f : this->program.files)
    {
      if (!f->tokens || f->path.empty() || f->path[0] == '<' || f->isImported || isGeneratedSource(f->path))
        continue;
      std::string path = this->q.pathOf(f);
      if (under.empty() ? library || !f->isLibrary : isUnder(path, under))
        files.push_back({path, f});
    }
    std::sort(files.begin(), files.end());
    std::vector<Decl*> out;
    std::unordered_set<Decl*> seen;
    std::function<void(Span<Decl*>)> walk = [&](Span<Decl*> decls)
    {
      for (Decl* d : decls)
      {
        if (d->kind == NodeKind::FunctionDecl && (static_cast<FunctionDecl*>(d)->body || (d->flags & DF_Default)) && Queries::hasTokens(d))
        {
          // (once, by its definition: a declaration in the class and a definition outside it are one function)
          Decl* c = this->server.canonical(this->q.global(), d);
          Decl* defined = this->q.global().definitionOf(c);
          if (seen.insert(defined ? defined : c).second)
            out.push_back(c);
        }
        else if (lambdas && d->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(d)->init && Queries::hasTokens(d))
          forEachNode(static_cast<VariableDecl*>(d)->init, [&](::Node* n)
          {
            if (n->kind == NodeKind::LambdaExpr && static_cast<LambdaExpr*>(n)->ownFunction)
              lambdas->push_back({this->server.canonical(this->q.global(), d), n->token});
          });
        walk(childrenOf(d));
        if (d->kind == NodeKind::EnumDecl)
          walk(static_cast<EnumDecl*>(d)->members);
        // (the member functions of the classes written in a function)
        if (d->kind == NodeKind::FunctionDecl)
          forEachNode(static_cast<FunctionDecl*>(d)->body, [&](::Node* n)
          {
            if (n->kind == NodeKind::DeclStmt)
              for (Decl* inner : static_cast<DeclStmt*>(n)->decls)
                if (inner->kind == NodeKind::ClassDecl || inner->kind == NodeKind::EnumDecl)
                  walk(Span<Decl*>{&inner, 1});
          });
      }
    };
    for (const auto& [path, f] : files)
      walk(f->decls);
    return out;
  }

  // A call of the program's code that the library's makes, and the library's function whose code has it.
  struct LibraryCall
  {
    CallGraph::Call call;
    Decl* through = nullptr;
  };

  // What the library's functions run of the program's: a container the constructors of its elements, an algorithm what it
  // is given.
  struct LibraryRuns
  {
    std::unordered_map<Unit, std::vector<CallGraph::Call>, CallGraph::UnitHash> calls; // what each one's own code calls
    std::unordered_map<Unit, std::vector<LibraryCall>, CallGraph::UnitHash> runs;      // what each one asked runs, through any others
  };

  static bool isLibrarys(const Decl* d) { return d->file && d->file->isLibrary; }

  // Whether a call of the library's runs it there. A function's value (std::Function's own functions, by which it keeps what
  // it is made of) runs when it is called, which is listed where the program calls it: followed from the library's code, it
  // would lead to everything any value of its type holds.
  static bool runsLibrary(const CallGraph::Call& c) { return isLibrarys(c.unit.function) && c.how != How::Stored && (c.how != How::Named || c.writes); }

  static void followLibrary(CallGraph& graph, LibraryRuns& library, const std::vector<Unit>& asked)
  {
    std::vector<Unit> fresh;
    for (const Unit& u : asked)
      if (library.runs.try_emplace(u).second)
        fresh.push_back(u);
    std::vector<Unit> pending;
    auto reach = [&](const Unit& u)
    {
      if (library.calls.try_emplace(u).second)
        pending.push_back(u);
    };
    for (const Unit& u : fresh)
      reach(u);
    while (!pending.empty())
    {
      const std::vector<Unit> units = std::exchange(pending, {});
      std::vector<std::vector<CallGraph::Call>> read(units.size());
      graph.forEach(units.size(), [&](size_t i, CallGraph& g)
      {
        read[i] = g.read(units[i]).calls;
        std::erase_if(read[i], [](const CallGraph::Call& c) { return isLibrarys(c.unit.function) && !runsLibrary(c); });
      });
      for (size_t i = 0; i < units.size(); ++i)
      {
        for (const CallGraph::Call& c : read[i])
          if (isLibrarys(c.unit.function))
            reach(c.unit);
        library.calls[units[i]] = std::move(read[i]);
      }
    }
    std::vector<std::vector<LibraryCall>> runs(fresh.size());
    graph.forEach(fresh.size(), [&](size_t i, CallGraph&)
    {
      std::unordered_set<Unit, CallGraph::UnitHash> seen{fresh[i]};
      std::deque<Unit> units{fresh[i]};
      std::set<std::tuple<Decl*, uint32_t, How, Decl*, Decl*>> listed;
      while (!units.empty())
      {
        const Unit unit = units.front();
        units.pop_front();
        for (const CallGraph::Call& c : library.calls.find(unit)->second)
          if (!isLibrarys(c.unit.function))
          {
            if (listed.insert({c.unit.function, c.unit.lambda, c.how, c.overrides, c.deletes}).second)
              runs[i].push_back({c, unit.function});
          }
          else if (seen.insert(c.unit).second)
            units.push_back(c.unit);
      }
    });
    for (size_t i = 0; i < fresh.size(); ++i)
      library.runs[fresh[i]] = std::move(runs[i]);
  }

  // A node's records: itself, its calls, its reads and writes, what it could not follow.
  void putFound(const Node& n, const CallGraph::Found& found)
  {
    Json r = this->record("function");
    this->setNode(r, n);
    this->put(r);
    for (const CallGraph::Call& c : found.calls)
      this->putCall(n, c, -1);
    for (const CallGraph::Access& a : found.accesses)
      this->putAccess(n, a);
    for (const CallGraph::Unfollowed& u : found.unfollowed)
    {
      Json x = this->record("unfollowed");
      x.set("in", this->idOf(n)).set("why", CallGraph::whyWord(u.why));
      this->setPlace(x, u.file, u.token);
      this->put(x);
    }
  }

  // What a template's instances do alike, or a function's code for several elements, is said once.
  static void onceEach(CallGraph::Found& found)
  {
    std::set<std::tuple<Decl*, uint32_t, const ParsedFile*, uint32_t, How, Decl*, Decl*, Decl*, std::string>> calls;
    std::erase_if(found.calls, [&](const CallGraph::Call& c)
                  { return !calls.insert({c.unit.function, c.unit.lambda, c.file, c.token, c.how, c.overrides, c.deletes, c.receiver, c.object.text}).second; });
    std::set<std::tuple<Decl*, const ParsedFile*, uint32_t, bool, std::string>> accesses;
    std::erase_if(found.accesses, [&](const CallGraph::Access& a) { return !accesses.insert({a.variable, a.file, a.token, a.write, a.path.text}).second; });
    std::set<std::tuple<const ParsedFile*, uint32_t, CallGraph::Unfollowed::Why>> unfollowed;
    std::erase_if(found.unfollowed, [&](const CallGraph::Unfollowed& u) { return !unfollowed.insert({u.file, u.token, u.why}).second; });
  }

  std::string graph(const std::string& under, std::string& error)
  {
    std::vector<Unit> starts;
    std::vector<Decl*> functions = this->functionsUnder(under, &starts);
    if (functions.empty())
    {
      error = "graph: no function of the program is in a file under " + (under.empty() ? this->q.project() : under);
      return std::string();
    }
    this->rules.sites = true;
    CallGraph graph(this->server, this->program, this->rules);
    graph.wantsPaths = true;
    // One function's, or one lambda's, part of the answer.
    struct Part
    {
      Node node;
      std::string text;
      size_t calls = 0, accesses = 0;
      std::vector<CallGraph::Call> library; // the calls of the library's functions, in the program's code
      std::set<std::tuple<Decl*, uint32_t, const ParsedFile*, uint32_t, How>> direct; // and those of the program's, by what runs, its place and how
    };
    size_t calls = 0, accesses = 0;
    LibraryRuns library;
    std::unordered_set<Node, NodeHash> done;
    std::string text;
    {
      // (the functions, then the lambdas; each made a unit here: a range of declarations is none to libstdc++'s insert)
      std::vector<Unit> all;
      all.reserve(functions.size() + starts.size());
      for (Decl* function : functions)
        all.push_back(Unit{function});
      all.insert(all.end(), starts.begin(), starts.end());
      starts = std::move(all);
    }
    // (each thread's own: what it keeps of ids, names and places)
    std::unordered_map<CallGraph*, std::unique_ptr<CallQueries>> writers;
    std::mutex writersMutex;
    for (size_t from = 0; from < starts.size(); from += 8192)
    {
      std::vector<std::vector<Part>> parts(std::min<size_t>(8192, starts.size() - from));
      graph.forEach(parts.size(), [&](size_t i, CallGraph& g)
      {
        CallQueries* w = nullptr;
        {
          std::lock_guard lock(writersMutex);
          std::unique_ptr<CallQueries>& slot = writers[&g];
          if (!slot)
          {
            slot = std::make_unique<CallQueries>(this->q);
            slot->asked = this->asked;
            slot->rules = this->rules;
            slot->of = this->of;
          }
          w = slot.get();
        }
        // (a function's lambdas after it, when they are nodes of their own)
        std::deque<Unit> pending{starts[from + i]};
        while (!pending.empty())
        {
          Unit unit = pending.front();
          pending.pop_front();
          CallGraph::Found found = g.read(unit);
          std::vector<CallGraph::Call> ofLibrary; // (each instance's: what they run differs)
          if (!isLibrarys(unit.function))
            for (const CallGraph::Call& c : found.calls)
              if (runsLibrary(c))
                ofLibrary.push_back(c);
          onceEach(found);
          for (const CallGraph::Call& c : found.calls)
            if (c.how == How::Lambda)
              pending.push_back({c.unit.function, c.unit.lambda});
          Part part{nodeOf(unit), {}, found.calls.size(), found.accesses.size(), std::move(ofLibrary), {}};
          if (!part.library.empty())
            for (const CallGraph::Call& c : found.calls)
              part.direct.insert({c.unit.function, c.unit.lambda, c.file, c.token, c.how});
          if (this->asked.records)
          {
            w->out.clear();
            w->putFound(part.node, found);
            part.text = std::move(w->out);
          }
          parts[i].push_back(std::move(part));
        }
      });
      std::vector<Unit> asked;
      for (const std::vector<Part>& each : parts)
        for (const Part& part : each)
          for (const CallGraph::Call& c : part.library)
            asked.push_back(c.unit);
      followLibrary(graph, library, asked);
      for (std::vector<Part>& each : parts)
        for (Part& part : each)
        {
          if (!done.insert(part.node).second)
            continue;
          std::set<std::tuple<Decl*, uint32_t, const ParsedFile*, uint32_t, How, Decl*, Decl*>> listed;
          std::string own = std::exchange(this->out, std::string());
          for (const CallGraph::Call& c : part.library)
            for (const LibraryCall& runs : library.runs.find(c.unit)->second)
              // (an owning pointer's object's destructor is a call of the code that destroys the pointer already)
              if (!part.direct.count({runs.call.unit.function, runs.call.unit.lambda, c.file, c.token, runs.call.how}) &&
                  listed.insert({runs.call.unit.function, runs.call.unit.lambda, c.file, c.token, runs.call.how, runs.call.overrides, runs.call.deletes})
                    .second)
              {
                ++part.calls;
                if (!this->asked.records)
                  continue;
                CallGraph::Call made = runs.call; // (at the program's place; its object is named by the library's code)
                made.file = c.file;
                made.token = c.token;
                made.object = {};
                this->putCall(part.node, made, -1, nullptr, runs.through);
              }
          part.text += std::exchange(this->out, std::move(own));
          calls += part.calls;
          accesses += part.accesses;
          if (this->asked.records)
            this->out += part.text;
          else if (done.size() <= this->asked.limit)
            text += "\n" + this->title(part.node) + "  " + this->placeOf(part.node) + "  " + std::to_string(part.calls) + (part.calls == 1 ? " call, " : " calls, ") +
                    std::to_string(part.accesses) + (part.accesses == 1 ? " access" : " accesses");
        }
    }
    if (this->asked.records)
    {
      this->put(this->record("end").set("functions", done.size()).set("calls", calls).set("accesses", accesses));
      return this->out;
    }
    if (done.size() > this->asked.limit)
      text += "\n... " + std::to_string(done.size() - this->asked.limit) + " more (limit shows more)";
    return std::to_string(done.size()) + (done.size() == 1 ? " function, " : " functions, ") + std::to_string(calls) + " calls and " + std::to_string(accesses) +
           " reads and writes (format jsonl lists them)" + text + this->q.errorsNote();
  }

  // ---- what owns a class ----

  struct Holder
  {
    Decl* member = nullptr;    // the data member or global that holds it
    ClassDecl* in = nullptr;   // the data member's class
    bool owning = false;       // by an owning pointer, else by value
  };

  // The classes a type holds: itself and what a container's arguments are, by value or by an owning pointer.
  void held(const Ty* t, bool owning, int depth, std::vector<std::pair<Decl*, bool>>& out)
  {
    if (!t || depth > 12)
      return;
    if (t->kind == TyKind::Array || t->kind == TyKind::Vector)
      return this->held(t->inner, owning, depth + 1, out);
    if (t->kind != TyKind::Class || !t->decl)
      return;
    out.push_back({this->server.canonical(this->q.global(), t->decl), owning});
    std::string name = declarationName(t->decl, *this->program.symbols);
    if (!t->decl->file || !t->decl->file->isLibrary)
    {
      // (a program's own template says itself what it does with its argument: an instance holds what its data members are
      // in it, `Slot<Gem>`'s `T item` a Gem)
      if (!t->args.empty() && t->decl->kind == NodeKind::ClassDecl)
      {
        TemplateArgs args = this->q.global().classArgsOf(t);
        for (Decl* m : static_cast<ClassDecl*>(t->decl)->members)
          if (m->kind == NodeKind::VariableDecl && !(m->flags & DF_Static))
            this->held(this->q.global().typeOfDeclIn(m, args), owning, depth + 1, out);
      }
      return;
    }
    if (name.starts_with("Function"))
      return;
    // (the library's templates that point to their argument's objects or only name its type)
    for (const char* other : {"WeakPtr", "Span", "ReferenceWrapper", "Hash", "Less", "Greater", "EqualTo", "Allocator", "DefaultDelete", "InitializerList"})
      if (name == other)
        return;
    bool owns = owning || name == "UniquePtr" || name == "SharedPtr";
    for (const Ty* a : t->args)
      this->held(a, owns, depth + 1, out);
  }

  std::unordered_map<Decl*, std::vector<Holder>> holders;
  std::unordered_map<Decl*, std::vector<ClassDecl*>> derived;

  void knowHolders()
  {
    if (!this->holders.empty())
      return;
    GlobalScope& global = this->q.global();
    std::unordered_set<Decl*> seen;
    std::function<void(Span<Decl*>)> walk = [&](Span<Decl*> decls)
    {
      for (Decl* d : decls)
      {
        walk(childrenOf(d));
        if (d->kind != NodeKind::VariableDecl || !Queries::hasTokens(d))
          continue;
        Decl* one = this->server.canonical(global, d);
        if (!seen.insert(one).second)
          continue;
        ClassDecl* in = d->parent && d->parent->kind == NodeKind::ClassDecl && !(d->flags & DF_Static) ? static_cast<ClassDecl*>(d->parent) : nullptr;
        // (an anonymous union's members are the class's around it)
        while (in && in->name.empty() && in->parent && in->parent->kind == NodeKind::ClassDecl)
          in = static_cast<ClassDecl*>(in->parent);
        std::vector<std::pair<Decl*, bool>> types;
        this->held(global.typeOfDecl(d), false, 0, types);
        std::set<std::pair<Decl*, bool>> once(types.begin(), types.end());
        for (const auto& [type, owning] : once)
          this->holders[type].push_back({one, in, owning});
      }
    };
    for (const ParsedFile* f : this->program.files)
      if (f->tokens && !f->path.empty() && f->path[0] != '<' && !f->isImported && !isGeneratedSource(f->path))
        walk(f->decls);
  }

  // The data members that hold a class by value or by an owning pointer, then those that hold their classes, up to what
  // nothing owns: a base's holders are its derived classes' too, as an owned object may be of any.
  std::string owners(const std::string& name, int64_t line, std::string& error)
  {
    std::vector<Decl*> found = this->q.atLine(this->q.lookup(name, error), line, name, error);
    std::erase_if(found, [](Decl* d) { return d->kind != NodeKind::ClassDecl; });
    if (found.empty())
    {
      if (error.empty())
        error = "owners: of a class or a struct, not " + name;
      return std::string();
    }
    if (found.size() > 1)
    {
      error = "owners: several types are named " + name + ": a qualified name or line picks one";
      return std::string();
    }
    this->knowHolders();
    struct Row
    {
      Holder holder;
      Decl* of;
      int depth;
      Decl* through; // the base of `of` that is held, when it is not itself
    };
    std::vector<Row> rows;
    std::vector<Decl*> unowned;
    std::unordered_set<Decl*> seen{found[0]};
    std::set<std::pair<Decl*, Decl*>> listed;
    std::deque<std::pair<Decl*, int>> pending{{found[0], 1}};
    while (!pending.empty())
    {
      auto [c, depth] = pending.front();
      pending.pop_front();
      std::vector<ClassDecl*> chain;
      this->server.classesOf(this->q.global(), c, chain);
      bool any = false;
      for (ClassDecl* as : chain)
      {
        Decl* key = this->server.canonical(this->q.global(), as);
        auto held = this->holders.find(key);
        if (held == this->holders.end())
          continue;
        for (const Holder& h : held->second)
        {
          // (a base's value is no derived object)
          if (key != c && !h.owning)
            continue;
          any = true;
          if (listed.insert({h.member, c}).second)
            rows.push_back({h, c, depth, key == c ? nullptr : key});
          if (h.in)
            if (Decl* in = this->server.canonical(this->q.global(), h.in); seen.insert(in).second)
              pending.push_back({in, depth + 1});
        }
      }
      // (a class that is a base part of others lives in them)
      for (ClassDecl* x : this->server.derivedOf(this->program, c))
        if (Decl* in = this->server.canonical(this->q.global(), x); c != found[0])
        {
          any = true; // (whether or not the walk met the derived class before)
          if (seen.insert(in).second)
            pending.push_back({in, depth});
        }
      if (!any)
        unowned.push_back(c);
    }
    std::string text = std::to_string(rows.size()) + (rows.size() == 1 ? " data member or global owns " : " data members and globals own ") + this->qualified(found[0]) +
                       ", or what owns it, by value or by an owning pointer";
    std::map<int, std::vector<std::string>> byDepth;
    for (const Row& r : rows)
    {
      if (this->asked.records)
      {
        Json x = this->record("owner");
        x.set("holder", this->qualified(r.holder.member)).set("holds", this->qualified(r.of)).set("how", r.holder.owning ? "owning pointer" : "by value").set("depth", r.depth);
        x.set("storage", storageOf(r.holder.member));
        if (r.holder.in)
          x.set("in", this->qualified(r.holder.in));
        if (r.through)
          x.set("as", this->qualified(r.through));
        this->setPlace(x, r.holder.member->file, Queries::placeToken(r.holder.member));
        this->put(x);
        continue;
      }
      byDepth[r.depth].push_back(this->qualified(r.holder.member) + "  " + this->q.place(r.holder.member) + "  (" + this->qualified(r.of) +
                                 (r.through ? " as " + this->qualified(r.through) : "") + (r.holder.owning ? ", owning pointer" : ", by value") +
                                 (r.holder.in ? ")" : std::string(", ") + storageOf(r.holder.member) + ")"));
    }
    if (this->asked.records)
    {
      for (Decl* d : unowned)
        this->put(this->record("unowned").set("name", this->qualified(d)));
      return this->out;
    }
    size_t shown = 0;
    for (auto& [depth, list] : byDepth)
    {
      std::sort(list.begin(), list.end());
      if (shown < this->asked.limit)
        text += "\ndepth " + std::to_string(depth) + " (" + std::to_string(list.size()) + "):";
      for (const std::string& row : list)
        if (shown++ < this->asked.limit)
          text += "\n  " + row;
    }
    if (shown > this->asked.limit)
      text += "\n... " + std::to_string(shown - this->asked.limit) + " more (limit shows more)";
    if (!unowned.empty())
    {
      std::set<std::string> names;
      for (Decl* d : unowned)
        names.insert(this->qualified(d));
      text += "\nowned by no data member or global (" + std::to_string(names.size()) + "): ";
      size_t k = 0;
      for (const std::string& n : names)
      {
        text += k ? ", " : "";
        if (k++ == 40)
        {
          text += std::to_string(names.size() - 40) + " more";
          break;
        }
        text += n;
      }
    }
    return text + this->q.errorsNote();
  }

  // ---- what changed ----

  static uint64_t hashed(std::string_view text, uint64_t h = 14695981039346656037ull)
  {
    for (char c : text)
      h = (h ^ uint8_t(c)) * 1099511628211ull;
    return (h ^ 0xFF) * 1099511628211ull;
  }

  static std::string hex(uint64_t h)
  {
    char written[17];
    snprintf(written, sizeof written, "%016llx", static_cast<unsigned long long>(h));
    return written;
  }

  // The marks of the program as it is: of each function its text's (its tokens) and that of what it calls, reads and writes
  // as the compiler resolved it, of each class its data members' and bases'.
  struct Mark
  {
    uint64_t text = 0, links = 0;
    Decl* d = nullptr;
  };

  static uint64_t tokensHash(const ParsedFile* f, uint32_t from, uint32_t to, uint64_t h)
  {
    const std::vector<Token>& tokens = *f->tokens;
    for (uint32_t t = from; t < to && t < tokens.size(); ++t)
      h = hashed(std::string_view(f->text).substr(tokens[t].offset, tokens[t].length), h);
    return h;
  }

  std::map<std::string, Mark> marks()
  {
    std::map<std::string, Mark> out;
    CallGraph graph(this->server, this->program, {});
    auto add = [&](std::string id, Mark m)
    {
      // (two of one name and parameters: a test's helper in two files)
      for (int k = 2; !out.emplace(id, m).second; ++k)
        id = id.substr(0, id.find(" #")) + " #" + std::to_string(k);
    };
    std::unordered_map<Decl*, std::string> ids;
    auto idOf = [&](Decl* d) -> const std::string&
    {
      auto [it, fresh] = ids.emplace(d, std::string());
      if (fresh)
        it->second = this->q.idOf(d);
      return it->second;
    };
    std::unordered_set<Decl*> classes;
    const std::vector<Decl*> functions = this->functionsUnder(std::string());
    std::vector<CallGraph::Found> read(functions.size());
    graph.forEach(functions.size(), [&](size_t i, CallGraph& g) { read[i] = g.read(Unit{functions[i]}); });
    for (size_t i = 0; i < functions.size(); ++i)
    {
      Decl* d = functions[i];
      Mark m;
      m.d = d;
      FunctionDecl* defined = graph.bodyOf(d);
      m.text = defined ? tokensHash(defined->file, defined->token, defined->endToken, hashed("")) : 0;
      std::set<std::string> links;
      const CallGraph::Found found = std::move(read[i]);
      for (const CallGraph::Call& c : found.calls)
        links.insert("c" + idOf(c.unit.function));
      for (const CallGraph::Access& a : found.accesses)
        links.insert((a.write ? "w" : "r") + idOf(a.variable));
      m.links = hashed("");
      for (const std::string& l : links)
        m.links = hashed(l, m.links);
      add("f " + idOf(d), m);
    }
    std::function<void(Span<Decl*>)> walk = [&](Span<Decl*> decls)
    {
      for (Decl* d : decls)
      {
        if (d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->isDefinition && Queries::hasTokens(d) && !static_cast<ClassDecl*>(d)->name.empty())
        {
          auto* c = static_cast<ClassDecl*>(d);
          Mark m;
          m.d = d;
          m.text = hashed(this->q.basesOf(d));
          for (Decl* x : c->members)
            if (x->kind == NodeKind::VariableDecl)
              m.text = hashed(this->q.text(x, false), m.text);
          m.links = m.text;
          add("t " + this->q.idOf(d), m);
        }
        walk(childrenOf(d));
      }
    };
    for (const ParsedFile* f : this->program.files)
      if (f->tokens && !f->path.empty() && f->path[0] != '<' && !f->isImported && !f->isLibrary && !isGeneratedSource(f->path))
        walk(f->decls);
    return out;
  }

  static constexpr const char* STAMP = "kpp query stamp 1";

  // resumed: the rest of a cut answer is asked (a cursor): the stamp its first part wrote is not written again, and where
  // that took the place of the one asked against (`--since F --stamp F`), the one it replaced, kept beside it, is read.
  std::string changed(const std::string& since, const std::string& stamp, bool resumed, std::string& error)
  {
    std::string text, before;
    const bool replaces = !stamp.empty() && since == stamp;
    bool fromStamp = !since.empty() && Queries::readText(resumed && replaces ? since + ".before" : since, before) && before.starts_with(STAMP);
    std::map<std::string, Mark> now;
    if (!stamp.empty() || fromStamp)
      now = this->marks();
    std::vector<std::pair<std::string, std::vector<std::pair<std::string, Decl*>>>> groups;
    std::vector<std::string> notes;
    if (fromStamp)
    {
      std::vector<std::pair<std::string, Decl*>> code, links, made, classes, gone;
      std::map<std::string, std::pair<std::string, std::string>> then;
      bool whole = false;
      for (size_t from = before.find('\n') + 1; from < before.size();)
      {
        size_t end = std::min(before.find('\n', from), before.size());
        std::string line = before.substr(from, end - from);
        if (!line.empty() && line.back() == '\r')
          line.pop_back();
        if (line.starts_with("end "))
          whole = line == "end " + std::to_string(then.size());
        else if (line.size() > 34)
          then[line.substr(34)] = {line.substr(0, 16), line.substr(17, 16)};
        from = end + 1;
      }
      // (a stamp ends with the number of its lines: one cut short would call the rest new)
      if (!whole)
      {
        error = "changed: the stamp in " + since + " is not whole (its last line does not count its lines): write it again with stamp";
        return std::string();
      }
      for (const auto& [id, m] : now)
      {
        auto old = then.find(id);
        bool function = id[0] == 'f';
        if (old == then.end())
          made.push_back({id.substr(2), m.d});
        else if (old->second.first != hex(m.text))
          (function ? code : classes).push_back({id.substr(2), m.d});
        else if (old->second.second != hex(m.links))
          links.push_back({id.substr(2), m.d});
      }
      for (const auto& [id, marks] : then)
        if (!now.count(id))
          gone.push_back({id.substr(2), nullptr});
      groups = {{"code", std::move(code)}, {"calls", std::move(links)}, {"class", std::move(classes)}, {"new", std::move(made)}, {"removed", std::move(gone)}};
    }
    else if (!since.empty())
    {
      Queries::Changed found;
      if (!this->q.changedSince("changed", since, found, error))
        return std::string();
      std::vector<std::pair<std::string, Decl*>> code, classes;
      for (Decl* d : found.functions)
        code.push_back({this->q.idOf(d), d});
      for (Decl* d : found.classes)
        classes.push_back({this->q.idOf(d), d});
      std::sort(code.begin(), code.end());
      std::sort(classes.begin(), classes.end());
      groups = {{"code", std::move(code)}, {"class", std::move(classes)}};
      for (const std::string& o : found.outside)
        notes.push_back("changed outside any function: " + o);
      for (const std::string& e : found.elsewhere)
        notes.push_back("changed and not compiled in this cell: " + e);
      notes.push_back("a revision's files are read, not resolved: a function whose calls resolve otherwise with its text as it was shows only against a stamp (changed --stamp FILE, "
                      "later --since FILE)");
    }
    else if (stamp.empty())
    {
      error = "changed: since what (since: a revision or a stamp's file), or where a stamp is to go (stamp)";
      return std::string();
    }
    if (!stamp.empty())
    {
      std::string written = std::string(STAMP) + "\n";
      for (const auto& [id, m] : now)
        written += hex(m.text) + " " + hex(m.links) + " " + id + "\n";
      written += "end " + std::to_string(now.size()) + "\n";
      if (replaces && fromStamp && !resumed)
        if (FILE* kept = fopen((stamp + ".before").c_str(), "wb"))
        {
          fwrite(before.data(), 1, before.size(), kept);
          fclose(kept);
        }
      // (a file that is no stamp is never written over: a source file given by mistake)
      if (FILE* old = resumed ? nullptr : fopen(stamp.c_str(), "rb"))
      {
        char start[32] = {};
        size_t read = fread(start, 1, strlen(STAMP), old);
        fclose(old);
        if (read != 0 && std::string(start, read) != STAMP)
        {
          error = "changed: the file given for the stamp holds something else: it is not written over";
          return std::string();
        }
      }
      FILE* f = resumed ? nullptr : fopen(stamp.c_str(), "wb");
      bool whole = resumed || (f && fwrite(written.data(), 1, written.size(), f) == written.size());
      if (f)
        whole = fclose(f) == 0 && whole;
      if (!whole)
      {
        error = "changed: the stamp could not be written to " + stamp;
        return std::string();
      }
      std::string shown = stamp;
      std::replace(shown.begin(), shown.end(), '\\', '/');
      notes.push_back("the stamp of " + std::to_string(now.size()) + " functions and classes is written to " + shown);
    }
    static const std::map<std::string, std::string> titles = {{"code", "functions whose code changed"},
                                                              {"calls", "functions whose calls, reads or writes resolve otherwise, their code as it was"},
                                                              {"class", "classes whose data members or bases changed"},
                                                              {"new", "new functions and classes"},
                                                              {"removed", "functions and classes that are gone"}};
    if (this->asked.records)
    {
      for (const auto& [what, list] : groups)
        for (const auto& [id, d] : list)
        {
          Json r = this->record("changed");
          r.set("what", what);
          if (d)
            this->setDeclaration(r, d);
          else
            r.set("id", id);
          this->put(r);
        }
      for (const std::string& n : notes)
        this->put(this->record("note").set("text", n));
      return this->out;
    }
    size_t shown = 0;
    for (const auto& [what, list] : groups)
    {
      if (list.empty() && !(what == "code" && groups.size()))
        continue;
      text += (text.empty() ? "" : "\n") + titles.at(what) + " (" + std::to_string(list.size()) + ")" + (list.empty() ? "" : ":");
      size_t left = 0;
      for (const auto& [id, d] : list)
        if (shown++ < this->asked.limit)
          text += "\n  " + id + (d ? "  " + this->q.place(d) : "");
        else
          ++left;
      if (left)
        text += "\n  ... " + std::to_string(left) + " more (limit shows more)";
    }
    for (const std::string& n : notes)
      text += (text.empty() ? "note: " : "\nnote: ") + n;
    return text + this->q.errorsNote();
  }

  // ---- the other tools' records ----

  std::string bodyRecords(const std::vector<Decl*>& found)
  {
    for (Decl* d : found)
    {
      Json r = this->record("declaration");
      this->setDeclaration(r, d);
      Decl* defined = this->q.global().definitionOf(d);
      Decl* shown = defined && Queries::hasTokens(defined) ? defined : d;
      if (Queries::hasTokens(shown) && d->kind != NodeKind::NamespaceDecl)
      {
        size_t first = 0, last = 0;
        this->q.linesOf(shown, first, last);
        std::string text;
        for (size_t l = this->q.commentStart(shown->file, first); l <= last; ++l)
          text += (text.empty() ? "" : "\n") + this->q.rawLine(shown->file, l);
        r.set("commentLine", this->q.commentStart(shown->file, first)).set("text", std::move(text));
      }
      this->put(r);
    }
    return this->out;
  }

  std::string referencesRecords(const std::vector<Decl*>& found, const std::string& access)
  {
    this->server.knowReferences(this->program);
    for (Decl* d : found)
      for (const auto& [f, token] : this->q.usesOf(d))
      {
        if (!f->tokens || f->path.empty() || f->path[0] == '<')
          continue;
        bool variable = Queries::isVariable(d), writes = variable && this->server.isWrite(f, token);
        if ((access == "write" && !writes) || (access == "read" && writes))
          continue;
        Json r = this->record("use");
        r.set("id", this->q.idOf(d));
        this->setPlace(r, f, token);
        if (variable)
          r.set("access", writes ? "write" : "read");
        if (FunctionDecl* in = enclosingFunction(f->decls, token))
          r.set("in", this->q.idOf(this->server.canonical(this->q.global(), in)));
        this->put(r);
      }
    for (const Queries::Unresolved& u : this->q.unresolvedNames(found))
    {
      Json r = this->record("unresolved");
      this->setPlace(r, u.file, u.token);
      this->put(r.set("inactive", u.inactive));
    }
    return this->out;
  }

  std::string implementationsRecords(const std::vector<Decl*>& found)
  {
    for (Decl* d : found)
    {
      Decl* owner = d->kind == NodeKind::ClassDecl ? d : d->kind == NodeKind::FunctionDecl ? this->q.global().owningClass(d) : nullptr;
      if (!owner)
        continue;
      for (ClassDecl* x : this->server.derivedOf(this->program, this->server.canonical(this->q.global(), owner)))
      {
        if (d->kind == NodeKind::ClassDecl)
        {
          Json r = this->record("derived");
          this->setDeclaration(r, x);
          this->put(r);
          continue;
        }
        for (Decl* m : x->members)
          if (m->kind == NodeKind::FunctionDecl && this->server.sameVirtualFunction(this->q.global(), static_cast<FunctionDecl*>(d), static_cast<FunctionDecl*>(m)))
          {
            Json r = this->record("override");
            this->setDeclaration(r, m);
            this->put(r.set("overrides", this->q.idOf(d)));
          }
      }
    }
    return this->out;
  }

  std::string outlineRecords(const std::string& path, int64_t depth, std::string& error)
  {
    const ParsedFile* file = this->q.fileNamed(path, error);
    if (!file)
      return std::string();
    std::function<void(Span<Decl*>, const Decl*, int64_t)> walk = [&](Span<Decl*> decls, const Decl* owner, int64_t level)
    {
      for (Decl* d : decls)
      {
        if (d->file != file || !this->server.symbolKind(d) || d->builtin || Queries::writtenByParser(d, owner) || Queries::isImplicitSuper(d))
          continue;
        std::string own = declarationName(d, *this->program.symbols);
        if (own.empty())
          continue;
        if (bool hidden = Queries::hidden(d, own); !hidden && (depth < 0 || level <= depth))
        {
          Json r = this->record("declaration");
          this->setDeclaration(r, d);
          this->put(r.set("depth", level).set("text", this->q.text(d, false)));
        }
        int64_t below = d->kind == NodeKind::NamespaceDecl ? level : level + 1;
        walk(childrenOf(d), d, below);
        if (d->kind == NodeKind::EnumDecl)
          walk(static_cast<EnumDecl*>(d)->members, d, below);
      }
    };
    walk(file->decls, nullptr, 0);
    return this->out;
  }
};
