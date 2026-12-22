#pragma once
// Part of the resolver: GlobalScopeImpl.hpp includes it inside namespace resolver_detail.

// Local declarations inside a function body, template parameter lists and lambdas, kept as a
// stack that is searched backwards.
struct LocalStack
{
  struct Item
  {
    uint32_t symbol;
    // Where a block declares the name, when decl is another's: a block's `extern` declaration of a namespace's variable
    // (Walker::checkDeclaredOnce's message). UINT32_MAX: decl's own token.
    uint32_t token = UINT32_MAX;
    Decl* decl;
    // The type this walk deduced for a local whose declared type has no initializer to deduce
    // from (a range-for variable): per walk, since one template body is typed concurrently for
    // several instantiations.
    const Ty* type = nullptr;
    // A parameter pack's: its elements are the copies that a lambda holds which is not mutable, const in its body (Walker::pushCopy).
    bool constCopies = false;
  };
  // A class declared in a function body (Walker's walk of its members): the items below floor
  // are the locals of the functions around it, which a name in a member function finds only
  // after the class's scope, its members and bases ([basic.lookup.unqual]; lookupUnqualified).
  // The innermost class last.
  struct ClassFrame
  {
    size_t floor;
    Scope* classScope;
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
    typeOf = stack.typeOf;
  }
  // The same code without its locals: for a name looked up past them, in a class's scope or a namespace's.
  LocalStack withoutLocals() const
  {
    LocalStack stack(writtenIn);
    stack.setCode(*this);
    return stack;
  }

  // The same code before it declares the local d: with the locals declared earlier.
  LocalStack before(const Decl* d) const
  {
    LocalStack stack = *this;
    for (size_t i = items.size(); i-- > 0;)
      if (items[i].decl == d)
      {
        stack.items.resize(i);
        while (!stack.classFrames.empty() && stack.classFrames.back().floor > i)
          stack.classFrames.pop_back();
        break;
      }
    return stack;
  }

  size_t mark() const { return items.size(); }
  void pop(size_t mark) { items.resize(mark); }
  void push(uint32_t symbol, Decl* decl)
  {
    if (symbol != UINT32_MAX)
      items.push_back({symbol, UINT32_MAX, decl});
  }
  Decl* find(uint32_t symbol) const
  {
    for (size_t i = items.size(); i-- > 0;)
      if (items[i].symbol == symbol)
        return items[i].decl;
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

  std::vector<Item> items;
  std::vector<ClassFrame> classFrames;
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
  // The alias or the typedef of a class or a namespace whose type the code is, or a part of it: declared after its type
  // ([basic.scope.pdecl] 3), so that its name there is what the scopes around it have (Impl::lookupUnqualified). Null: none.
  const Decl* typeOf = nullptr;
  // d if it is an alias or a typedef.
  static const Decl* aliasOf(const Decl* d)
  {
    return d && (d->kind == NodeKind::UsingAliasDecl || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))) ? d : nullptr;
  }
  // The file whose lists' names are all seen: a list's own names are looked up so (resolveListedName), as `private(step)
  // struct State` beside `private(Belt) void step(State& state)` names a function private to another list of its file.
  const ParsedFile* listsOf = nullptr;
  // The scope of the enum whose enumerators' values are walked or evaluated: `This` there names the class around the
  // enum (design.md 23c: the enum only in its methods), as the converter writes a static member there.
  const Scope* enumeratorValuesOf = nullptr;
};
