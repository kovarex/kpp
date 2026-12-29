#pragma once
// Part of the resolver: GlobalScopeImpl.hpp includes it inside namespace resolver_detail.

struct Subst;

// Local declarations inside a function body, template parameter lists and lambdas, kept as a
// stack that is searched backwards.
struct LocalStack
{
  struct Item
  {
    uint32_t symbol;
    // Where a block declares the name, when decl is another's: a block's `extern` declaration of a namespace's variable, a
    // using-declaration, a using-directive (Walker::checkDeclaredOnce's message, Impl::whereDeclared). UINT32_MAX: decl's
    // own token.
    uint32_t token = UINT32_MAX;
    Decl* decl;
    // The type this walk deduced for a local whose declared type has no initializer to deduce
    // from (a range-for variable): per walk, since one template body is typed concurrently for
    // several instantiations.
    const Ty* type = nullptr;
    // A parameter pack's: its elements are the copies that a lambda holds which is not mutable, const in its body (Walker::pushCopy).
    bool constCopies = false;
    // The copy of the variable that a lambda holds which is not mutable: that lambda, by its token (QualifiedName::copiedBy).
    uint32_t copiedBy = UINT32_MAX;
  };
  // A class or an enumeration declared in a function body (enter): the items below floor are the
  // locals of the functions around it, which a name in it finds only after its scope, its members
  // and bases ([basic.lookup.unqual]; lookupUnqualified). The innermost one last.
  struct ClassFrame
  {
    size_t floor;
    Scope* classScope;
  };
  // The pattern of an expansion or a fold that is walked for one of its elements: how many items stand around it, and the
  // substitution of the code there, in which the pattern's packs are whole (or are an element of an expansion further out).
  // What an item around the pattern is of, its type or its value, is by that one and never by the element's, which the
  // pattern's own code is walked under (substOf). Kept, not referred to: a generic lambda's environment outlives the walk.
  struct Pattern
  {
    size_t around;
    std::shared_ptr<const Subst> subst;
  };
  // The symbol of an item that is a body's `using namespace N;` (decl the NamespaceDecl whose own scope N is, as the
  // directive's place finds it): no name, a namespace for unqualified lookups to try.
  static constexpr uint32_t usingDirective = UINT32_MAX - 1;
  // The symbol of an item that only carries a nameless local's type for this walk (the hidden
  // object of structured bindings, while their get<i> calls are typed: Walker::tupleBindings).
  static constexpr uint32_t hiddenObject = UINT32_MAX - 2;
  // The symbol of a template parameter that is in scope without a name: it tells a walk that it is the template's own
  // (Walker::inGenericTemplate) where the parameter is found in its class's scope, never here.
  static constexpr uint32_t parameterInScope = UINT32_MAX - 3;
  // Code of d's, no locals yet: it sees the private names of the file it is written in (writtenIn) and those of the lists that
  // name it (code).
  explicit LocalStack(const Decl* d) : writtenIn(d ? d->file : nullptr), code(d), codeKnown(d), typeOf(aliasOf(d)) {}
  // Code of file's in no declaration (an explicit instantiation's).
  explicit LocalStack(const ParsedFile* file) : writtenIn(file) {}
  // Code that is not known here, of file's where that is known.
  static LocalStack unknown(const ParsedFile* file = nullptr)
  {
    LocalStack stack(file);
    stack.codeKnown = false;
    return stack;
  }
  // The code is stack's from here on.
  void setCode(const LocalStack& stack)
  {
    writtenIn = stack.writtenIn;
    code = stack.code;
    codeKnown = stack.codeKnown;
    befriending = stack.befriending;
    typeOf = stack.typeOf;
  }
  // The same code without its locals: for a name looked up past them, in a class's scope or a namespace's.
  LocalStack withoutLocals() const
  {
    LocalStack stack(writtenIn);
    stack.setCode(*this);
    return stack;
  }

  size_t mark() const { return items.size(); }
  void pop(size_t mark) { items.resize(mark); }
  // What around holds is declared around the code whose names these are: found after them.
  void putAround(LocalStack&& around)
  {
    const size_t below = around.items.size();
    around.items.insert(around.items.end(), this->items.begin(), this->items.end());
    for (const ClassFrame& frame : this->classFrames)
      around.classFrames.push_back({frame.floor + below, frame.classScope});
    for (Pattern& pattern : this->patterns)
      pattern.around += below;
    this->items = std::move(around.items);
    this->classFrames = std::move(around.classFrames);
  }
  // The code is in c from here on, which a function's body declares. (A lambda's closure is no scope of its own: its body sees
  // the function's locals first, Walker::walkDecl.)
  void enter(const Decl* c)
  {
    if (c->ownScope && (c->kind == NodeKind::EnumDecl || (c->kind == NodeKind::ClassDecl && !static_cast<const ClassDecl*>(c)->isClosure)))
      classFrames.push_back({mark(), c->ownScope});
  }
  // The same where the code is reached without that body: it is nested's, which c declares (null: c's own). An enumeration's scope
  // comes before the function's locals for its functions alone: a value of one of its enumerators sees those before it there
  // (Impl::pushEnumeratorsBefore). Both see its name, which a class's scope has and an enumeration's does not.
  void enterFor(const Decl* c, const Decl* nested)
  {
    if (c->kind != NodeKind::EnumDecl)
      return enter(c);
    if (const QualifiedName& name = static_cast<const EnumDecl*>(c)->name; name.parts.size() == 1)
      push(name.parts[0].symbol, const_cast<Decl*>(c));
    if (nested && nested->kind != NodeKind::EnumeratorDecl)
      enter(c);
  }
  void push(uint32_t symbol, Decl* decl, uint32_t token = UINT32_MAX)
  {
    if (symbol != UINT32_MAX)
      items.push_back({symbol, token, decl});
  }
  // The declaration whose `when`, if it has one, decides whether d, a local, exists (design.md 19): an enumerator's enumeration.
  static const Decl* declaration(const Decl* d) { return d->kind == NodeKind::EnumeratorDecl && d->parent ? d->parent : d; }
  // Whether d exists here: not where that condition is false, nor where it is not known (a template's own walk).
  static bool exists(const Decl* d) { return !declaration(d)->when || declaration(d)->whenKnown == 1; }
  // The names on top, from `from` on, are those of a declaration that does not exist here. One that another declaration of its block
  // has, whose names start at `block`, and which exists, is that one's: whatever looks for the name finds it. (One that no other has
  // stays: a use of it is an error, never what a block around it declares.)
  void keepWhatExists(size_t block, size_t from)
  {
    for (size_t i = items.size(); i-- > from;)
      if (std::any_of(items.begin() + block, items.begin() + from, [&](const Item& other) { return other.symbol == items[i].symbol && other.decl && exists(other.decl); }))
        items.erase(items.begin() + i);
  }
  Decl* find(uint32_t symbol) const
  {
    const Item* item = innermost(symbol);
    return item ? item->decl : nullptr;
  }
  const Item* innermost(uint32_t symbol) const
  {
    for (size_t i = items.size(); i-- > 0;)
      if (items[i].symbol == symbol)
        return &items[i];
    return nullptr;
  }
  // name: of an object that structured bindings name, as that one sees it (a lambda may hold a copy of one of them alone).
  const Ty* deducedTypeOf(const Decl* decl, uint32_t name = UINT32_MAX) const
  {
    for (size_t i = items.size(); i-- > 0;)
      if (items[i].decl == decl && (name == UINT32_MAX || items[i].symbol == name))
        return items[i].type;
    return nullptr;
  }
  // Whether the elements of the parameter pack decl are const here, a lambda's copies.
  bool holdsConstCopies(const Decl* decl) const
  {
    for (size_t i = items.size(); i-- > 0;)
      if (items[i].decl == decl)
        return items[i].constCopies;
    return false;
  }
  // The substitution that decl, named in code walked under s, has its type and its value by: that around the pattern which
  // decl stands outside of, else s. A parameter pack's and a template parameter's is s's, the element the pattern names.
  // Until 2026-12-22 it was s for every local: `values` of `std::Tuple<Ts...> values` was a Tuple of one element in
  // `([&] { Ts& value = std::get<I>(values); ... }(), ...)`, a call that did not resolve, and in
  // `return (same<Ts>(std::get<I>(values)) + ...);`, whose type was then its first element's, silently (Blender's
  // evaluate_chunked_varray_impl; spec templates/local_around_a_pattern_has_its_packs_whole).
  const Subst* substOf(const Decl* decl, const Subst* s) const
  {
    if (patterns.empty() || !decl || decl->kind == NodeKind::TemplateParamDecl ||
        (decl->kind == NodeKind::ParamDecl && static_cast<const ParamDecl*>(decl)->isPack))
      return s;
    for (size_t i = items.size(); i-- > 0;)
      if (items[i].decl == decl)
      {
        for (const Pattern& p : patterns)
          if (i < p.around)
            return p.subst.get();
        return s;
      }
    return s;
  }

  std::vector<Item> items;
  std::vector<ClassFrame> classFrames;
  std::vector<Pattern> patterns; // (the outermost first)
  // The file the code whose names are looked up is written in (privateFileFor), whose private names it sees (design.md 15):
  // a walk's from its start (Walker::Walker), a declaration's in a context of its own (contextOf). Its scope does not always
  // tell it: an out-of-line member function's (`int Manager::run() {...}` in another file than Manager's) is its class's,
  // another file's, and a namespace's is every file's. Null: the file the scope tells.
  const ParsedFile* writtenIn = nullptr;
  // The declaration the code is of, whose function or class (codePlaceOf) may name what is private to a list of functions and
  // classes (design.md 15): the function whose signature or body it is, the template or the class whose header it is, the
  // variable, alias or enumeration whose type or value it is. Null: in no declaration, or not known here (codeKnown).
  const Decl* code = nullptr;
  bool codeKnown = true;
  // The declaration around which a function declares the locals that stand below the others here (Impl::namesAround,
  // putEnclosingLocals): they are there once. Null: none were put there.
  const Decl* around = nullptr;
  // The class whose friend declaration declares a function of another class, `friend i32 Reader::read(const Shut& s);`: a name of
  // its parameters or its result that neither the function's class nor what is around that one has is looked up here
  // ([basic.lookup.unqual] 10). Null: the code is of no such declaration.
  Scope* befriending = nullptr;
  // The alias or the typedef of a class or a namespace whose type the code is, or a part of it, and while its type alone is
  // read the variable of one: declared after its type ([basic.scope.pdecl] 1, 3), so that its name there is another declaration
  // of the variable, or what the scopes around it have (Impl::lookupUnqualified). Null: none.
  const Decl* typeOf = nullptr;
  // d if it is an alias or a typedef.
  static const Decl* aliasOf(const Decl* d)
  {
    return d && (d->kind == NodeKind::UsingAliasDecl || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))) ? d : nullptr;
  }
  // What d's code n is the type of, or a part of it: d if it is an alias or a typedef, or a variable whose type n is.
  static const Decl* typedBy(const Decl* d, const Node* n)
  {
    const auto* v = d && d->kind == NodeKind::VariableDecl ? static_cast<const VariableDecl*>(d) : nullptr;
    return v && n && n == v->type && !v->name.empty() ? d : aliasOf(d);
  }
  // The file whose lists' names are all seen: a list's own names are looked up so (resolveListedName), as `private(step)
  // struct State` beside `private(Belt) void step(State& state)` names a function private to another list of its file.
  const ParsedFile* listsOf = nullptr;
  // The scope of the enum whose enumerators' values are walked or evaluated: `This` there names the class around the
  // enum (design.md 23c: the enum only in its methods), as the converter writes a static member there.
  const Scope* enumeratorValuesOf = nullptr;
};
