// struct Emitter's members: local variables and statements; their declarations in Statements.hpp,
// part of the struct's body in Codegen/Emitter.hpp. A translation unit of its own since 2026-11-05
// (codegen.cpp split, stage 2), moved without a change.
#include "Emitter.hpp"

auto codegen::Emitter::isStaticLocal(const VariableDecl* v) -> bool
{
  return v->parent && v->parent->kind == NodeKind::FunctionDecl && (v->flags & (DF_Static | DF_ThreadLocal)) &&
         !(v->flags & (DF_Extern | DF_Typedef));
}

auto codegen::Emitter::isAutomaticLocal(const Decl* d) -> bool
{
  return d->kind == NodeKind::ParamDecl || (d->kind == NodeKind::VariableDecl && d->parent && d->parent->kind == NodeKind::FunctionDecl &&
                                            !(d->flags & (DF_Static | DF_ThreadLocal | DF_Extern | DF_Typedef)));
}

auto codegen::Emitter::refuseOutsideItsFunction(Decl* d, Node* at, bool notConstant) -> void
{
  // A member function of a local class names its function's variable (C++'s [class.local]: no
  // odr-use of it), or a lambda one it does not capture. Until 2026-11-05 a variable was built as a
  // global from its initializer: `int value = 3; value += 1;` read 3 there, and a local class's
  // member hidden by it (the resolver searched the function's locals first) read the local.
  std::string name = d->kind == NodeKind::ParamDecl ? sym(static_cast<ParamDecl*>(d)->name) : sym(static_cast<VariableDecl*>(d)->name.last().symbol);
  std::string function = d->parent && d->parent->kind == NodeKind::FunctionDecl ? writtenName(d->parent) : std::string("its function");
  fail(at, name + ", a " + (d->kind == NodeKind::ParamDecl ? "parameter" : "local") + " of " + function +
               ", is used outside its function (a member function of a local class, or a lambda that does not capture it), which reads only a constant of it" +
               (notConstant ? ": its value is no constant" : ""));
}

auto codegen::Emitter::nestedNamesOf(Node* body) -> const NestedNames&
{
  auto [it, isNew] = nestedNamesByBody.try_emplace(body);
  if (!isNew || !body)
    return it->second;
  NestedNames& found = it->second;
  std::unordered_set<const Node*> nested;
  forEachNode(body, [&](Node* n)
  {
    if (n->kind != NodeKind::LambdaExpr && !(n->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(n)->isClosure))
      return;
    forEachNode(n, [&](Node* m)
    {
      nested.insert(m);
      if (m->kind == NodeKind::NameExpr && static_cast<NameExpr*>(m)->resolved)
        found.named.insert(static_cast<NameExpr*>(m)->resolved);
    });
  });
  forEachNode(body, [&](Node* n)
  {
    if (n->kind == NodeKind::VariableDecl && !nested.count(n))
      found.direct.insert(static_cast<Decl*>(n));
  });
  return found;
}

auto codegen::Emitter::plainWriter(VariableDecl* v) -> FunctionDecl*
{
  Decl* w = v->parent;
  if (!w || w->kind != NodeKind::FunctionDecl || !static_cast<FunctionDecl*>(w)->body)
    return nullptr;
  for (Decl* p = w; p; p = p->parent)
    if (!p->templateParams.empty() || (p != w && p->kind == NodeKind::FunctionDecl))
      return nullptr; // a template's, or a local class's member's
  auto* f = static_cast<FunctionDecl*>(w);
  return nestedNamesOf(f->body).direct.count(v) ? f : nullptr;
}

auto codegen::Emitter::localType(VariableDecl* v) -> const Ty*
{
  const Ty* t = declType(v);
  if ((!t || !t->isKnown() || types.isDependent(t)) && v->init && v->init->ty)
  {
    // Fall back to the initializer's type when the declared type is unknown (e.g. auto).
    const Ty* initTy = types.stripRef(v->init->ty);
    if (initTy && initTy->isKnown() && !types.isDependent(initTy))
      t = initTy;
  }
  return t;
}

auto codegen::Emitter::staticLocalName(const std::string& function, VariableDecl* v) -> std::string
{
  std::string owner = function;
  if (owner.rfind("@\"", 0) == 0)
    owner = owner.substr(2, owner.size() - 3);
  else if (!owner.empty() && owner[0] == '@')
    owner = owner.substr(1);
  // (`static auto [a, b] = pair;`: its hidden object has no name, its number tells it apart. The number, not the
  // token: a compile server keeps the code of a function an edit above it only moved, VariableDecl::number.)
  // (in a `for constexpr` body: one per element, its copy's mark)
  std::string element = v->elementMark ? "#" + std::to_string(v->elementMark) : std::string();
  return "@\"" + owner + "::" + (v->name.empty() ? std::string("[bindings]") : sym(v->name.last().symbol)) + "." +
         std::to_string(v->number != UINT32_MAX ? v->number : v->token) + element + "\"";
}

auto codegen::Emitter::sharedStaticText(const std::string& name, VariableDecl* v, const Ty* t, uint64_t alignment) -> std::string
{
  std::string storage = (v->flags & DF_ThreadLocal) ? " = linkonce_odr thread_local global " : " = linkonce_odr global ";
  std::string value = t->isReference() ? "ptr null, comdat" : llType(t, v) + " " + zeroImage(t, v) + ", comdat" + alignSuffix(t, alignment, v);
  return "$" + name.substr(1) + " = comdat any\n" + name + storage + value + "\n";
}

auto codegen::Emitter::addSharedStatic(const std::string& name, const std::string& text) -> void
{
  auto lock = sharedLock();
  if (moduleCount <= 1)
  {
    if (sh.sharedStaticsDefined.insert(name).second)
      moduleDecls[currentModule] += text;
    return;
  }
  const std::string& by = owner.empty() ? currentFunctionName : owner;
  std::vector<Shared::OwnedEntry>& here = sh.ownedEntries[currentModule];
  for (const Shared::OwnedEntry& o : here)
    if (o.owner == by && o.text == text)
      return;
  here.push_back({by, text});
}

auto codegen::Emitter::staticLocalElsewhere(VariableDecl* v, Node* at) -> std::string
{
  std::string name, text;
  if (FunctionDecl* plain = plainWriter(v))
  {
    if (!nestedNamesOf(plain->body).named.count(v))
      fail(at, "the static local " + sym(v->name.last().symbol) + " of " + writtenName(plain) +
                   " is named outside the function's emission, not from a lambda or a local class of it");
    // In the function's terms (staticLocal there): no template arguments, the function the context.
    ArgsScope noArgs(*this, nullptr);
    const Ty* t = localType(v);
    if (!t || !t->isKnown() || types.isDependent(t))
      unsupported(at, "the static local " + sym(v->name.last().symbol) + " of unknown type");
    name = staticLocalName(functionName(plain, {}, nullptr), v);
    text = sharedStaticText(name, v, t, variableAlignment(v, t, plain, at));
  }
  else
  {
    auto lock = sharedLock();
    auto it = globals.find(v);
    if (it == globals.end())
      unsupported(at, "the static local " + sym(v->name.last().symbol) + " of a template's instance or of a lambda, named before its function is emitted");
    name = it->second;
    if (auto shared = sh.sharedStatics.find(name); shared != sh.sharedStatics.end())
      text = shared->second;
  }
  if (!text.empty())
    addSharedStatic(name, text);
  return name;
}

auto codegen::Emitter::staticConstant(VariableDecl* v, const Ty* t) -> std::optional<std::string>
{
  const Ty* st = types.unqualified(t);
  ConstContextScope context(*this, v); // traits in the initializer resolve their names in the declaration's context
  // A number, a character, an enumerator or a bool is the value the initializer folds to. Any other type's value is
  // constantData's, which evaluates the initializer itself, so it is not folded first (until 2026-12-13 a static local of a
  // class type was evaluated twice, the fold's object thrown away: the game's static maps of lambdas, whose constants leave
  // memory allocated and fail).
  if (st->kind == TyKind::Int || st->kind == TyKind::Char || st->kind == TyKind::Enum || st->kind == TyKind::Float || st->kind == TyKind::Bool)
  {
    std::optional<ConstValue> c = foldAs(foldConst(v->init), st);
    if (!c || !c->isScalar())
      return std::nullopt;
    if (st->kind == TyKind::Float)
      return floatConstant(c->isFloat() ? c->f : double(c->i), st->bits);
    if (st->kind == TyKind::Bool)
      return std::string(c->truthy() ? "true" : "false");
    return c->isFloat() ? std::nullopt : std::optional<std::string>(std::to_string(c->i));
  }
  if (st->kind == TyKind::Pointer && v->init->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(v->init)->keyword == Kw::nullptr_)
    return std::string("null");
  if (st->kind == TyKind::Pointer && v->init->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(v->init)->literalKind == TokenKind::String)
    return stringConstant(static_cast<LiteralExpr*>(v->init));
  if (!isClass(st) && st->kind != TyKind::Array && st->kind != TyKind::Pointer)
    return std::nullopt;
  bool layoutFailed = false;
  std::optional<std::string> data = constantData(st, v->init, v, currentArgs ? *currentArgs : TemplateArgs(), v, nullptr, &layoutFailed);
  if (!data && layoutFailed)
    throw Unsupported{}; // the failed layout reported itself (as foldConst throws it)
  return data;
}

auto codegen::Emitter::staticLocal(VariableDecl* v, const Ty* t) -> void
{
  // `static const Map<String, SDL_Scancode>& keyStrings = generate();`: a pointer, bound on the
  // first pass to what the initializer names (an lvalue: a reference bound to a temporary would
  // need the temporary kept for the program).
  bool isRef = t->isReference();
  if (isRef && !v->init)
    unsupported(v, "a reference without an initializer");
  if (isRef && (v->flags & DF_ThreadLocal) && !(isLvalueExpression(v->init) || (v->init->ty && v->init->ty->isReference())))
    unsupported(v, "a thread_local reference bound to a temporary");
  bool shared = nestedNamesOf(bodyNow).named.count(v) != 0;
  FunctionDecl* plain = shared ? plainWriter(v) : nullptr;
  std::string name = staticLocalName(plain ? functionName(plain, {}, nullptr) : currentFunctionName, v);
  // Constant initialization (C++'s [basic.start.static]): one whose initializer folds, as a global's
  // does (globalForOnce), const or not, has its value from the program's start, with no guard and
  // nothing done on the pass; a const one is a constant, any other a global the program writes.
  // FluidBuffer::getFlowRate's `static constexpr double MAX_FLOW_MULTIPLIER = 0.8` checked a guard
  // and loaded the double from memory on every call; until 2026-11-05 a non-const one
  // (`static int counter = 5;`) was zero until its declaration ran, so a goto or a case label past
  // it read 0 where C++ reads 5. (Not one a lambda or a local class names: its copies elsewhere are
  // zero-initialized and set by the guarded pass, staticLocalElsewhere.)
  // (One with a destructor has its value from the start too, and the guarded pass below registers
  // its destruction: `static const Cd c(1);`, destroyed only if its declaration was passed.)
  bool constantValue = false;
  if (!shared && !isRef && v->init && !(v->flags & DF_ThreadLocal))
    if (std::optional<std::string> init = staticConstant(v, t))
    {
      bool destroyed = needsDestruction(t, v);
      bool writable = !isConstValue(v) || hasMutableMember(t, v) || destroyed;
      addOwnedEntry(name + " = internal " + (writable ? "global " : "constant ") + llType(t, v) + " " + *init +
                    alignSuffix(t, variableAlignment(v, t, typingContext(), v), v) + "\n");
      {
        auto lock = sharedLock();
        globals[v] = name;
      }
      locals[v] = {name, t, false};
      if (!destroyed)
        return;
      constantValue = true;
    }
  // (A reference bound to an object of static storage the same: `static int& r = x;` past a case label.)
  if (!shared && isRef && !(v->flags & DF_ThreadLocal))
    if (std::optional<std::string> target = referenceConstant(t, v->init, v, currentArgs ? *currentArgs : TemplateArgs(), v))
    {
      addOwnedEntry(name + " = internal constant ptr " + *target + "\n");
      {
        auto lock = sharedLock();
        globals[v] = name;
      }
      locals[v] = {name, t, true};
      return;
    }
  std::string guard = name.substr(0, name.size() - 1) + ".guard\"";
  std::string storage = (v->flags & DF_ThreadLocal) ? " = internal thread_local global " : " = internal global ";
  if (shared)
  {
    std::string text = sharedStaticText(name, v, t, variableAlignment(v, t, typingContext(), v));
    {
      auto lock = sharedLock();
      sh.sharedStatics[name] = text;
    }
    addSharedStatic(name, text);
  }
  else if (isRef)
    addOwnedEntry(name + storage + "ptr null\n");
  else if (!constantValue)
    addOwnedEntry(name + storage + llType(t, v) + " " + zeroImage(t, v) + alignSuffix(t, variableAlignment(v, t, typingContext(), v), v) + "\n");
  addOwnedEntry(guard + storage + "i8 0\n");
  {
    auto lock = sharedLock();
    globals[v] = name;
  }
  locals[v] = {name, t, isRef};
  locals[v].threadLocal = (v->flags & DF_ThreadLocal) != 0;
  // Built on the first pass whose initializer returns, once per program across threads ([stmt.dcl]
  // 4). The guard is 0 not built, 1 being built, 2 built: a pass that finds 2 goes on; one that claims
  // 0 for 1 (cmpxchg) builds it and releases 2, or, the initializer throwing, gives 0 back (an
  // unwind-only cleanup) for the next pass to try again; one that finds another thread building waits
  // for it. A thread_local one is its thread's alone: 0 or 1, set once the initializer returns. Until
  // 2026-11-05 the guard was set before the initializer ran: a constructor that threw left a
  // half-built object every later call used, and a second thread read the object before it was built.
  bool perThread = (v->flags & DF_ThreadLocal) != 0;
  // (a thread_local one's guard and object: this thread's, threadLocalAddress)
  std::string object = name;
  if (perThread)
  {
    guard = threadLocalAddress(guard);
    object = threadLocalAddress(name);
  }
  std::string done = newLabel("static.done"), init = newLabel("static.init");
  std::string state = newTemp(), built = newTemp();
  append(fn, "  ", state, " = load atomic i8, ptr ", guard, " acquire, align 1\n");
  append(fn, "  ", built, " = icmp eq i8 ", state, ", ", (perThread ? "1" : "2"), "\n");
  if (perThread)
    append(fn, "  br i1 ", built, ", label %", done, ", label %", init, "\n");
  else
  {
    std::string claim = newLabel("static.claim"), wait = newLabel("static.wait"), spin = newLabel("static.spin");
    append(fn, "  br i1 ", built, ", label %", done, ", label %", claim, "\n");
    startBlock(claim);
    std::string pair = newTemp(), won = newTemp();
    append(fn, "  ", pair, " = cmpxchg ptr ", guard, ", i8 0, i8 1 acq_rel acquire, align 1\n");
    append(fn, "  ", won, " = extractvalue { i8, i1 } ", pair, ", 1\n");
    append(fn, "  br i1 ", won, ", label %", init, ", label %", wait, "\n");
    startBlock(wait);
    std::string seen = newTemp(), finished = newTemp();
    append(fn, "  ", seen, " = load atomic i8, ptr ", guard, " acquire, align 1\n");
    append(fn, "  ", finished, " = icmp eq i8 ", seen, ", 2\n");
    append(fn, "  br i1 ", finished, ", label %", done, ", label %", spin, "\n");
    startBlock(spin);
    // (another thread builds it, or gave it back: claim again; x86's pause, AArch64's yield)
    append(fn, std::string("  call void asm sideeffect \""), (sh.target.arm64() ? "yield" : "pause"), "\", \"~{memory}\"()", bundle(), "\n");
    append(fn, "  br label %", claim, "\n");
  }
  startBlock(init);
  if (!perThread)
  {
    Object giveBack{guard, types.intType(8)}; // (a byte: no class, nothing that destroys it)
    giveBack.unwindOnly = true;
    giveBack.guardReset = guard;
    statementTemps.push_back(giveBack);
  }
  std::vector<Object> outerTemporaries = std::move(staticTemporaries); // (of a static inlined into another's initializer)
  staticTemporaries.clear();
  if (constantValue)
    ; // (its value is there)
  else if (isRef)
    append(fn, "  store ptr ", staticReferenceTarget(v, name, t, v->init, v, perThread), ", ptr ", object, "\n");
  else if (v->init && (isAggregate(t) || (t->kind == TyKind::Array && v->init->kind == NodeKind::BraceInitExpr)))
    initializeExtending(object, t, v, v->init, name, (v->flags & DF_ThreadLocal) != 0);
  else if (v->init)
    initializeFrom(object, t, v->init, v, scalarContext(t, v->bracedInit)); // (`static bool b = x;` copies, `static bool b{x};` does not)
  else if (isClass(t))
    defaultConstructVariable(object, t, v, name, perThread);
  else if (global.enumWithConstructors(t))
    constructEnum(object, t, {}, v); // `static Dir d;`: a kpp enum's default constructor (kovarex, 2026-11-11)
  else if (t->kind == TyKind::Array && needsConstruction(t, v))
    defaultConstructVariable(object, t, v, name, perThread);
  destroyTemps(); // (the claim's cleanup with them: the initializer returned)
  if (perThread && !isRef)
    registerThreadExits(object, t, v); // destroyed when the thread ends ([basic.stc.thread] 2)
  else if (!perThread)
    registerProgramExits(name, isRef ? types.voidType() : t, v); // destroyed at the program's end, as a global ([basic.start.term] 3)
  staticTemporaries = std::move(outerTemporaries);
  append(fn, "  store atomic i8 ", std::string(perThread ? "1" : "2"), ", ptr ", guard, " release, align 1\n");
  emitBranch(done);
  startBlock(done);
}

auto codegen::Emitter::extendedElementsOf(Expr* init, const Ty* cls, Node* at) -> std::vector<const Expr*>
{
  std::vector<const Expr*> elements;
  while (init && init->kind == NodeKind::ParenExpr)
    init = static_cast<ParenExpr*>(init)->inner;
  if (init && init->kind == NodeKind::ConditionalExpr)
  {
    // `Holder h = c ? Holder{T(1)} : Holder{T(2)};`: the branch that runs initializes h itself (initializeFrom).
    elements = extendedElementsOf(static_cast<ConditionalExpr*>(init)->then, cls, at);
    std::vector<const Expr*> others = extendedElementsOf(static_cast<ConditionalExpr*>(init)->else_, cls, at);
    elements.insert(elements.end(), others.begin(), others.end());
    return elements;
  }
  if (init && init->kind == NodeKind::FunctionalCastExpr)
  {
    // A list naming the class (`Holder h = Holder{T(3)}`, `auto h = ...`, `const Holder& r = ...`):
    // the prvalue initializes the object itself ([dcl.init.general] 17.6.1, [expr.type.conv] 2), its
    // list as the variable's own would, when the class is an aggregate (a constructor's arguments
    // are its parameters'). Until 2026-11-08 such temporaries died with the declaration, as clang 19
    // has them; g++ 13 and MSVC keep them, as the standard says.
    auto* c = static_cast<FunctionalCastExpr*>(init);
    const Ty* named = init->ty ? withCurrentArgs(types.unqualified(types.stripRef(init->ty))) : nullptr;
    if (!c->braced || c->args.size() != 1 || c->args[0]->kind != NodeKind::BraceInitExpr || !cls || !named || !isClass(named) || !isClass(cls) ||
        types.isDependent(named) || types.isDependent(cls) || canonicalClass(named, at) != canonicalClass(cls, at) ||
        constructorsTake(classDef(named->decl, at), named, static_cast<BraceInitExpr*>(c->args[0])->args, at))
      return elements;
    init = c->args[0];
  }
  if (!init || init->kind != NodeKind::BraceInitExpr || static_cast<BraceInitExpr*>(init)->text)
    return elements;
  // A class with constructors takes its list as a constructor's arguments, whose temporaries die with
  // the statement (a parameter's); an aggregate's and an array's elements initialize its parts.
  // (a struct's list no constructor of which takes it: its members', design.md 30)
  if (cls && isClass(cls) && !types.isDependent(cls) && constructorsTake(classDef(cls->decl, at), cls, static_cast<BraceInitExpr*>(init)->args, at))
    return elements;
  // The elements of its lists (`Outer o{{T(3)}, 4}`, `Holder hs[2] = {{T(1)}, {T(2)}}`) and the nested
  // lists themselves (`Holder h{{1, 2}}`: the list a reference member binds makes the temporary), not
  // those of a list inside an element (a call's argument `f(Holder{T(2)})`, whose temporary dies with
  // the statement).
  auto collect = [&](auto& self, Expr* e) -> void
  {
    while (e && e->kind == NodeKind::ParenExpr)
      e = static_cast<ParenExpr*>(e)->inner;
    if (!e)
      return;
    elements.push_back(e);
    if (e->kind == NodeKind::BraceInitExpr && !static_cast<BraceInitExpr*>(e)->text)
      for (Expr* a : static_cast<BraceInitExpr*>(e)->args)
        self(self, a);
  };
  for (Expr* a : static_cast<BraceInitExpr*>(init)->args)
    collect(collect, a);
  return elements;
}

auto codegen::Emitter::boundObjectWithLists(Expr* init, Node* at) -> const Expr*
{
  const Expr* object = temporaryOfSubobject(init);
  while (!object && init && init->kind == NodeKind::ParenExpr)
    init = static_cast<ParenExpr*>(init)->inner;
  if (!object)
    object = init;
  if (!object || object->kind == NodeKind::BraceInitExpr || !object->ty || !object->ty->isKnown() || object->ty->isReference() ||
      isLvalueExpression(object))
    return nullptr;
  const Ty* t = withCurrentArgs(types.unqualified(object->ty));
  return !types.isDependent(t) && holdsList(t, at) ? object : nullptr;
}

codegen::Emitter::ExtendingScope::ExtendingScope(Emitter& e, const std::vector<const Expr*>& elements, const std::string& staticName, bool threadLocal, uint32_t count,
                                                 const std::string& object)
  : e(e)
  , outerElements(e.extendingElements)
  , outerExtended(std::move(e.extendedTemporaries))
  , outerStatic(std::move(e.extendingStatic))
  , outerThreadLocal(e.extendingThreadLocal)
  , outerCount(e.extendingCount)
  , outerParts(std::move(e.extendingParts))
  , outerObject(e.extendingObject)
{
  e.extendingParts.clear();
  if (!object.empty())
    e.extendingParts.insert(object);
  e.extendingObject = nullptr;
  e.extendedTemporaries.clear();
  e.extendingElements = &elements;
  e.extendingStatic = staticName;
  e.extendingThreadLocal = threadLocal;
  e.extendingCount = count;
}

codegen::Emitter::ExtendingScope::~ExtendingScope()
{
  e.extendingElements = outerElements;
  e.extendedTemporaries = std::move(outerExtended);
  e.extendingStatic = std::move(outerStatic);
  e.extendingThreadLocal = outerThreadLocal;
  e.extendingCount = outerCount;
  e.extendingParts = std::move(outerParts);
  e.extendingObject = outerObject;
}

auto codegen::Emitter::ExtendingScope::keepInScope() -> void
{
  for (const std::string& addr : e.extendedTemporaries)
    for (size_t i = e.statementTemps.size(); i-- > 0;)
      if (e.statementTemps[i].addr == addr && !e.statementTemps[i].unwindOnly && !e.statementTemps[i].freeMemory && !e.statementTemps[i].exception)
      {
        e.scopes.back().push_back(e.statementTemps[i]);
        e.statementTemps.erase(e.statementTemps.begin() + i);
        break;
      }
  e.extendedTemporaries.clear();
}

auto codegen::Emitter::initializeExtending(const std::string& slot, const Ty* t, VariableDecl* v, Expr* init, const std::string& staticName, bool threadLocal,
                                           ConversionContext arrayContext) -> void
{
  std::vector<const Expr*> elements;
  if (!isLambda(t))
    elements = extendedElementsOf(init, t, v);
  // A class's `T x = v;` and `= Holder{...}` copy-initialize (`T x(v)` and `T x{v}` are a cast and a
  // list, each its own path); an array as its caller says.
  ConversionContext context = isLambda(t) ? ConversionContext::Unknown
                              : !isClass(t) ? arrayContext
                              : elements.empty() || init->kind != NodeKind::BraceInitExpr ? ConversionContext::Copy
                                                                                         : ConversionContext::Unknown;
  const bool lists = holdsList(t, v);
  if (elements.empty() && !lists)
  {
    initializeFrom(slot, t, init, v, context);
    return;
  }
  ExtendingScope extending(*this, elements, staticName, threadLocal, 0, lists ? slot : std::string());
  initializeFrom(slot, t, init, v, context);
  extending.keepInScope(); // (a local's: destroyed when its scope ends, after v, pushed after them)
}

auto codegen::Emitter::defaultConstructVariable(const std::string& slot, const Ty* t, Node* at, const std::string& staticName, bool threadLocal) -> void
{
  const std::vector<const Expr*> none;
  std::optional<ExtendingScope> extending;
  if (holdsList(t, at))
    extending.emplace(*this, none, staticName, threadLocal, 0, slot);
  if (t->kind == TyKind::Array)
    constructArray(slot, t, at);
  else
    defaultConstruct(slot, t, at);
  if (extending)
    extending->keepInScope();
}

auto codegen::Emitter::keepStaticTemporary(const std::string& addr, const Ty* type, Node* at) -> void
{
  if (!needsDestruction(type, at))
    return;
  Object made{addr, type};
  made.staticStorage = true;
  staticTemporaries.push_back(made);
  made.unwindOnly = true;
  statementTemps.push_back(made);
}

auto codegen::Emitter::staticTemporary(const Ty* type, Node* at) -> std::string
{
  std::string name = extendingStatic.substr(0, extendingStatic.size() - 1) + ".temp" + std::to_string(extendingCount++) + "\"";
  addOwnedEntry(name + (extendingThreadLocal ? " = internal thread_local global " : " = internal global ") + llType(type, at) + " " + zeroImage(type, at) +
                alignSuffix(type, 0, at) + "\n");
  if (extendingThreadLocal)
    name = threadLocalAddress(name); // (this thread's)
  return name;
}

auto codegen::Emitter::referenceInitializer(VariableDecl* v, Expr* init, const Ty* refTy) -> Expr*
{
  if (init->kind == NodeKind::FunctionalCastExpr && static_cast<FunctionalCastExpr*>(init)->type == v->type &&
      static_cast<FunctionalCastExpr*>(init)->args.size() == 1)
    init = static_cast<FunctionalCastExpr*>(init)->args[0];
  if (init->kind == NodeKind::BraceInitExpr && !static_cast<BraceInitExpr*>(init)->text && static_cast<BraceInitExpr*>(init)->args.size() == 1 &&
      static_cast<BraceInitExpr*>(init)->designators.empty())
  {
    // A reference to an array given one value that is no such array (`const int (&r)[3] = {9};`):
    // the list makes a temporary array, the value its first element and the others zero, never the
    // reference bound to the value ([dcl.init.list] 3.9 and 3.10: one element binds directly only
    // what it is related to). Until 2026-11-08 the reference was bound to a lone 9, and r[1] read
    // past it.
    Expr* only = static_cast<BraceInitExpr*>(init)->args[0];
    const Ty* array = refTy ? types.stripRef(refTy) : nullptr;
    const Ty* given = only->kind != NodeKind::BraceInitExpr && only->ty && only->ty->isKnown() ? types.stripRef(only->ty) : nullptr;
    // So does one to an aggregate class given a list or one value of an unrelated type (`const Holder&
    // r = {T(1)};`): the list aggregate-initializes a temporary of the class (3.10), its reference
    // members' temporaries living as long as it (declareLocal), never the value bound or converted
    // (until 2026-11-08 "a conversion from T to Holder").
    const Ty* referenced = array ? types.unqualified(array) : nullptr;
    const Ty* givenClass = given ? withCurrentArgs(types.unqualified(given)) : nullptr;
    std::vector<std::pair<std::string, uint32_t>> path;
    // (A class only declared makes no temporary: its one element is bound, `Handle& r{*p}`, or the binding's error
    // says that it needs its layout.)
    bool aggregateList = referenced && isClass(referenced) && !types.isDependent(referenced) && !declaredOnly(referenced) &&
                         !typedUnionOf(referenced, init) && !hasUserConstructors(classDef(referenced->decl, init)) &&
                         (only->kind == NodeKind::BraceInitExpr || given) &&
                         !(givenClass && isClass(givenClass) && !types.isDependent(givenClass) &&
                           (sameClass(givenClass, referenced, init) || basePath(givenClass, referenced, path, init)));
    if (!aggregateList && (!array || array->kind != TyKind::Array ||
                           (given && given->kind == TyKind::Array && given->count == array->count && llType(given, init) == llType(array, init))))
      init = only;
  }
  return init;
}

auto codegen::Emitter::referenceCastOperand(Expr* e) -> Expr*
{
  if (!e || !e->ty || !e->ty->isReference())
    return nullptr;
  if (e->kind == NodeKind::CastExpr)
    return static_cast<CastExpr*>(e)->operand;
  auto* c = e->kind == NodeKind::NamedCastExpr ? static_cast<NamedCastExpr*>(e) : nullptr;
  return c && (c->castKind == Kw::static_cast_ || c->castKind == Kw::const_cast_) ? c->operand : nullptr;
}

auto codegen::Emitter::castNamesOperand(Expr* cast, Expr* operand) -> bool
{
  const Ty* from = operand->ty ? withCurrentArgs(types.unqualified(types.stripRef(operand->ty))) : nullptr;
  const Ty* to = withCurrentArgs(types.unqualified(types.stripRef(cast->ty)));
  return from && isClass(from) && isClass(to) && isOrDerivesFrom(from, to, cast);
}

auto codegen::Emitter::temporaryOfSubobject(Expr* init) -> Expr*
{
  // `.member` (not `->`), a built-in subscript of an array (`make().items[1]`: an array of a
  // temporary is a part of it; a pointer's or an operator[]'s element is not) and a cast to a reference
  // (`static_cast<T&&>(make().t)`, `(const T&)make().t`; to a base, its base part) designate a part of their operand.
  // Until 2026-11-07 only `.` was followed: `const T& x = make().items[1];` destroyed the
  // temporary at the end of the statement and left x dangling.
  bool part = false;
  Expr* e = designatedObject(init, part);
  if (!part || !e || !e->ty || !isClass(types.stripRef(e->ty)))
    return nullptr;
  return castIntoTemporary(e) || (!e->ty->isReference() && !isLvalueExpression(e)) ? e : nullptr;
}

auto codegen::Emitter::castIntoTemporary(Expr* e) -> Expr*
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  Expr* operand = referenceCastOperand(e);
  return operand && referenceCast(e->ty, operand, e) == ReferenceCast::Constructs ? operand : nullptr;
}

auto codegen::Emitter::temporariesOfSubobject(Expr* init) -> std::vector<const Expr*>
{
  std::vector<const Expr*> objects;
  temporariesOfSubobject(init, objects);
  return objects;
}

auto codegen::Emitter::temporariesOfSubobject(Expr* init, std::vector<const Expr*>& objects) -> void
{
  bool part = false;
  Expr* e = designatedObject(init, part);
  if (auto* c = e && e->kind == NodeKind::ConditionalExpr && e->ty && e->ty->isReference() ? static_cast<ConditionalExpr*>(e) : nullptr; c && c->then)
  {
    for (Expr* operand : {c->then, c->else_})
      if (!conditionalConverts(operand, c->ty, c)) // (what a conversion function gives is no part of the object it converts)
        temporariesOfSubobject(operand, objects);
  }
  else if (Expr* object = temporaryOfSubobject(init))
    objects.push_back(object);
}

auto codegen::Emitter::designatedObject(Expr* init, bool& part) -> Expr*
{
  Expr* e = init;
  for (;;)
  {
    if (!e)
      return nullptr;
    if (e->kind == NodeKind::ParenExpr)
      e = static_cast<ParenExpr*>(e)->inner;
    else if (e->kind == NodeKind::MemberExpr && static_cast<MemberExpr*>(e)->op != P::Arrow && !static_cast<MemberExpr*>(e)->dynamicMember)
      part = true, e = static_cast<MemberExpr*>(e)->base;
    else if (Expr* b = e->kind == NodeKind::IndexExpr ? static_cast<IndexExpr*>(e)->base : nullptr;
             b && b->ty && types.unqualified(types.stripRef(b->ty))->kind == TyKind::Array)
      part = true, e = b;
    else if (Expr* operand = castIntoTemporary(e) ? nullptr : referenceCastOperand(e))
      part = part || castNamesOperand(e, operand), e = operand;
    else if (auto* b = e->kind == NodeKind::BinaryExpr ? static_cast<BinaryExpr*>(e) : nullptr;
             b && !b->isKeyword && P(b->op) == P::DotStar && b->rhs && b->rhs->ty && types.stripRef(b->rhs->ty)->kind == TyKind::MemberPointer &&
             e->ty && types.stripRef(e->ty)->kind != TyKind::Function)
      part = true, e = b->lhs; // `Wrap{T(1)}.*(&Wrap::t)`, a data member's pointer ([class.temporary] 6; until 2026-11-08 it dangled)
    else if (auto* b = e->kind == NodeKind::BinaryExpr ? static_cast<BinaryExpr*>(e) : nullptr;
             b && !b->isKeyword && P(b->op) == P::Comma && b->call != OperatorCall::Function)
      e = b->rhs; // `(count(), make().name)`
    else
      return e;
  }
}

auto codegen::Emitter::staticReferenceTarget(VariableDecl* v, const std::string& name, const Ty* t, Expr* init, Node* at, bool perThread) -> std::string
{
  init = referenceInitializer(v, init, t);
  // `static const T& r = static_cast<const T&>(make());`: r is bound to what was made, or to its base part
  for (Expr* e = init; e;)
  {
    while (e->kind == NodeKind::ParenExpr)
      e = static_cast<ParenExpr*>(e)->inner;
    Expr* operand = referenceCastOperand(e);
    if ((!operand && e->ty && !e->ty->isReference() && isClass(e->ty) && !isLvalueExpression(e)) || castIntoTemporary(e))
      init = e;
    e = operand && castNamesOperand(e, operand) ? operand : nullptr;
  }
  {
    // A member of a temporary (`const int& n = make().id;`) would keep the whole temporary.
    if (!temporariesOfSubobject(init).empty())
      unsupported(at, "a reference of static storage bound to a member of a temporary");
  }
  uint32_t temporaries = 0;
  auto temporary = [&](const Ty* type)
  {
    extendingStatic = name;
    extendingThreadLocal = perThread;
    extendingCount = temporaries++;
    std::string made = staticTemporary(type, at);
    if (needsDestruction(type, at))
      staticTemporaries.push_back({made, type}); // (destroyed at the program's or the thread's exit)
    extendingStatic.clear();
    return made;
  };
  const Ty* target = types.unqualified(types.stripRef(t));
  const Ty* given = init->ty && init->ty->isKnown() && !types.isDependent(init->ty) ? withCurrentArgs(types.unqualified(types.stripRef(init->ty))) : nullptr;
  Expr* castInto = castIntoTemporary(init); // (`static const T& r = static_cast<const T&>(x);`: r's temporary, made of x)
  bool named = !castInto && (isLvalueExpression(init) || (init->ty && init->ty->isReference()));
  if (castInto)
    init = castInto;
  if (!isClass(target) && !(isLambda(target) && given && isClass(given)))
  {
    if (named || (given && isClass(given)) || target->kind == TyKind::Function)
      return scalarReferenceTarget(t, init, at, temporary);
    std::string made = temporary(target);
    initializeFrom(made, target, init, at);
    return made;
  }
  std::vector<std::pair<std::string, uint32_t>> path;
  bool same = given && isClass(given) && sameClass(given, target, at);
  bool derived = given && isClass(given) && !same && basePath(given, target, path, at);
  if (named && same)
    return rvalue(init).text;
  if (named && derived)
    return convert(rvalue(init), target, at).text;
  if (!same && !derived && given && isClass(given))
  {
    // An operator that gives a reference binds what it refers to; one that gives a value, as a
    // converting constructor, makes the temporary below.
    const Ty* owner = nullptr;
    TemplateArgs opArgs;
    if (FunctionDecl* op = conversionOperator(given, target, at, &owner, false, &opArgs))
      if (const Ty* returned = conversionReturns(op, owner); returned && returned->isReference())
        return convert(rvalue(init), target, at).text;
  }
  const Ty* made = derived ? given : target;
  std::string object = temporary(made);
  // (an aggregate's: the temporaries its reference members bind of static storage too, numbered after
  // it, `static const Holder& r = Holder{T(1)};`, as a static so initialised keeps them; until
  // 2026-11-08 they died at the end of the initializer)
  std::vector<const Expr*> elements = extendedElementsOf(init, made, at);
  const bool lists = holdsList(made, at);
  if (elements.empty() && !lists)
    initializeFrom(object, made, init, at);
  else
  {
    ExtendingScope extending(*this, elements, name, perThread, temporaries, lists ? object : std::string());
    initializeFrom(object, made, init, at);
  }
  return derived ? convert(Value{object, made}, target, at).text : object;
}

auto codegen::Emitter::debugAggregateBindings(VariableDecl* v) -> void
{
  if (!sh.fullDebugInfo || v->structuredBindings.empty())
    return;
  auto it = locals.find(v);
  if (it == locals.end())
    return;
  const Local hidden = it->second;
  const Ty* object = types.unqualified(types.stripRef(hidden.ty));
  bool through = hidden.isRef || hidden.ty->isReference(); // (`auto& [a, b] = x`: the slot holds the object's address)
  // A variable `offset` bytes into the hidden object. Through a reference, at a nonzero offset, a
  // slot of its own holds the member's address (CodeView describes a dereference, not one then an
  // offset: LLVM drops such a variable).
  bool constObject = types.stripRef(hidden.ty)->isConst; // (a const object's members are const: `auto& [x, y] = constPoint`)
  auto declare = [&](const std::string& name, NameExpr* b, const Ty* t, uint64_t offset)
  {
    if (constObject && !t->isConst)
      t = types.qualified(t, true, t->isVolatile);
    if (through && offset)
    {
      std::string object = newTemp(), member = newTemp(), slot = "%v" + std::to_string(temp++);
      append(allocas, "  ", slot, " = alloca ptr\n");
      append(fn, "  ", object, " = load ptr, ptr ", hidden.addr, "\n");
      append(fn, "  ", member, " = getelementptr inbounds i8, ptr ", object, ", i64 ", decimal(offset), "\n");
      append(fn, "  store ptr ", member, ", ptr ", slot, "\n");
      debugVariable(name, b, slot, t, 0, false, false, true);
      return;
    }
    debugVariable(name, b, hidden.addr, t, 0, false, false, through);
    if (!debugVariables.empty() && debugVariables.back().name == name)
      debugVariables.back().offset = offset;
  };
  for (size_t i = 0; i < v->structuredBindings.size(); ++i)
  {
    auto* b = static_cast<NameExpr*>(v->structuredBindings[i]);
    Decl* own = b->resolved;
    if ((own && own->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(own)->tupleBinding) || b->name.empty())
      continue; // (a tuple's binding is a local of its own: declareTupleBindings)
    std::string name = sym(b->name.last().symbol);
    if (object->kind == TyKind::Array)
    {
      declare(name, b, object->inner, uint64_t(i) * sizeOf(object->inner, v));
      continue;
    }
    if (!isClass(object))
      return;
    // (the class with the members, as bindingAddress takes it: the object's, or its one base with members)
    const Ty* owner = object;
    uint64_t base = 0;
    for (int depth = 0; depth < maxClassNesting && structFor(owner, v).fieldDecls.empty(); ++depth)
    {
      const Ty* withMembers = nullptr;
      for (auto& [baseDef, baseIndex] : std::vector<std::pair<Decl*, uint32_t>>(structFor(owner, v).bases))
        if (const Ty* bt = structFor(owner, v).fieldTypes[baseIndex]; !structFor(bt, v).fieldDecls.empty() || !structFor(bt, v).bases.empty())
          withMembers = bt;
      if (!withMembers)
        break;
      std::optional<uint64_t> at = baseOffsetIn(owner, withMembers, v);
      if (!at)
        return;
      base += *at;
      owner = withMembers;
    }
    Decl* member = bindingMember(owner, i, v);
    if (!member || bitfieldIn(structFor(owner, v), member))
      continue;
    const Ty* mt = fieldTypeIn(owner, member, v);
    std::optional<uint64_t> offset = memberOffset(owner, member, v);
    if (!mt || mt->isReference() || !offset)
      continue;
    declare(name, b, mt, base + *offset);
  }
}

auto codegen::Emitter::declareTupleBindings(VariableDecl* v) -> void
{
  debugAggregateBindings(v);
  for (Expr* b : v->structuredBindings)
    if (Decl* own = static_cast<NameExpr*>(b)->resolved; own && own->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(own)->tupleBinding)
    {
      declareLocal(static_cast<VariableDecl*>(own));
      destroyTemps();
    }
}

auto codegen::Emitter::declareLocal(VariableDecl* v, Expr* given) -> void
{
  Expr* const initializer = given ? given : v->init;
  const Ty* t = localType(v);
  if ((!t || !t->isKnown() || types.isDependent(t)) && v->init && v->init->kind == NodeKind::NameExpr)
    if (auto local = locals.find(static_cast<NameExpr*>(v->init)->resolved); local != locals.end() && local->second.ty && local->second.ty->kind == TyKind::Vector)
      t = local->second.ty; // `auto xmm3 = xmm6;` of an SSE `auto` local, which the code generator typed
  if ((!t || !t->isKnown() || types.isDependent(t)) && v->init && v->init->kind == NodeKind::CallExpr && v->type &&
      v->type->kind == NodeKind::AutoType && !(v->flags & (DF_Static | DF_ThreadLocal)))
  {
    // `auto xmm0 = _mm_loadu_si128(...)`: an SSE operation, which the code generator types (the
    // type checker does not know them): the local has the vector type of its value.
    auto* call = static_cast<CallExpr*>(v->init);
    Decl* callee = call->callee && call->callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(call->callee)->resolved : nullptr;
    if (call->callee && call->callee->kind == NodeKind::NameExpr && (!callee || (callee->kind == NodeKind::FunctionDecl && callee->file && callee->file->isImported)))
      if (std::optional<Value> value = sseBuiltin(static_cast<NameExpr*>(call->callee), call); value && value->ty && value->ty->kind == TyKind::Vector)
      {
        std::string slot = "%v" + std::to_string(temp++);
        append(allocas, "  ", slot, " = alloca ", llType(value->ty, v), "\n");
        append(fn, "  store ", llType(value->ty, v), " ", value->text, ", ptr ", slot, "\n");
        locals[v] = {slot, value->ty, false};
        return;
      }
  }
  if (!t || !t->isKnown() || types.isDependent(t))
    unsupported(v, "a local of unknown type (" + (v->name.empty() ? std::string("[bindings]") : sym(v->name.last().symbol)) + ")");
  if (types.unqualified(t)->kind == TyKind::Void)
    fail(v, "the variable " + (v->name.empty() ? std::string("[bindings]") : sym(v->name.last().symbol)) + " is of type void, which holds no value");
  // `char buffer[N]` with N no constant the checker could evaluate has the length 0 (writes
  // would run past it).
  for (const Ty* a = types.unqualified(t); a && a->kind == TyKind::Array; a = types.unqualified(a->inner))
    if (a->count == 0)
      fail(v, "the local " + (v->name.empty() ? std::string("[bindings]") : sym(v->name.last().symbol)) +
                  " is an array whose length is no constant the compiler could evaluate" + lengthReason(v->type));
  // (`thread_local SignalsVector signals;` is static too: the function returns a reference to it.)
  if ((v->flags & (DF_Static | DF_ThreadLocal)) && !(v->flags & DF_Typedef))
  {
    staticLocal(v, t);
    return;
  }
  bool isRef = t->isReference();
  std::string slot;
  if (v == namedReturn && !isRef)
    slot = sretAddr; // built in the caller's result: every return returns it (builtInResult)
  else
  {
    slot = "%v" + std::to_string(temp++);
    allocas += "  " + slot + " = alloca " + (isRef ? std::string("ptr") : llType(t, v) + alignSuffix(t, variableAlignment(v, t, typingContext(), v), v)) + "\n";
  }
  locals[v] = {slot, t, isRef, scopes.size()};
  if (!v->name.empty())
    debugVariable(sym(v->name.last().symbol), v, slot, t);
  if (isRef)
  {
    if (!initializer)
      unsupported(v, "a reference without an initializer");
    // `const Sprite& s(expr);`, `T& r{expr};`: a reference initialised directly binds to the one
    // value, as `= expr` does (a copy into a temporary needs a copy constructor, Sprite's is
    // deleted).
    Expr* init = referenceInitializer(v, initializer, t);
    // An rvalue reference binds no lvalue of its type (C++'s [dcl.init.ref] 5.4.4, as for a parameter:
    // argumentText). Until 2026-11-05 `S&& r = a;` bound a itself, and a move from r moved a.
    // (`auto&& value = this->state;` is an lvalue reference since D's cee07bff, as in C++.)
    if (rvalueReferenceGivenLvalue(t, init, v))
      fail(v, "the " + types.toString(t, &symbols) +
                  " variable given an lvalue of its type: an rvalue reference binds only a temporary or what move() gives, never the object itself");
    // A member of a temporary (`const M& m = wrap(5).inner;`): the whole temporary lives as long as
    // the reference ([class.temporary] 6), never only to the end of the statement, which left the
    // reference dangling (until 2026-11-05).
    size_t tempsBefore = statementTemps.size();
    BoundTemporaries bound(*this, temporariesOfSubobject(init));
    std::string addr;
    const Ty* initClass = init->ty ? types.unqualified(types.stripRef(init->ty)) : nullptr;
    if (isClass(types.stripRef(t)) || (isLambda(types.stripRef(t)) && isClass(initClass))) // (a class derived from a closure type binds its base subobject)
    {
      // `const P& x = {6, 1};`, `P&& y = {7, 2};`: the list initializes a temporary of the referenced
      // class, which lives as long as the reference ([dcl.init.ref] 5.4, [class.temporary] 6; until
      // 2026-11-08 codegen refused the list).
      if (init->kind == NodeKind::BraceInitExpr && isClass(types.stripRef(t)))
      {
        const Ty* target = types.unqualified(types.stripRef(t));
        std::string tmp = newObjectSlot(target, v);
        // (and the temporaries its reference members bind with it: `const Two& r = {T(1), T(2)};`,
        // destroyed after it, as below)
        std::vector<const Expr*> elements = extendedElementsOf(init, target, v);
        {
          ExtendingScope extending(*this, elements, std::string(), false, 0, holdsList(target, v) ? tmp : std::string());
          initializeFrom(tmp, target, init, v);
          extending.keepInScope();
        }
        if (needsDestruction(target, v))
          scopes.back().push_back({tmp, target});
        append(fn, "  store ptr ", tmp, ", ptr ", slot, "\n");
        referenceByValue(locals[v], tmp);
        return;
      }
      // `const Sorted& r = path;`, `const String& s = "text";`: a value of another type that is
      // neither of a derived class nor converts by an operator binds to a temporary the class's
      // converting constructor makes, which lives as long as the reference.
      const Ty* target = types.unqualified(types.stripRef(t));
      const Ty* initTy = init->ty ? withCurrentArgs(types.unqualified(types.stripRef(init->ty))) : nullptr;
      if (initTy && initTy->isKnown() && !types.isDependent(initTy) && (!isClass(initTy) || !sameClass(initTy, target, v)))
      {
        std::vector<std::pair<std::string, uint32_t>> path;
        const Ty* owner = nullptr;
        TemplateArgs opArgs;
        // (the value as it is, an lvalue or an rvalue: `B&& r = a;` of an lvalue a takes `implicit B(A&)`; until
        // 2026-11-08 the constructor was looked for given an rvalue, "a conversion from A to B")
        const Ty* given = argumentType(init, init->ty, types);
        const Ty* object = given && !given->isReference() && isClass(given) ? types.rref(given) : given;
        bool converts = isClass(initTy) && (basePath(initTy, target, path, v) || conversionOperator(object, target, v, &owner, false, &opArgs));
        if (!converts && isClass(target) && findConstructor(target, {given}, v))
        {
          std::string tmp = newObjectSlot(target, v);
          Expr* one = init;
          constructInto(tmp, target, Span<Expr*>{&one, 1}, v, false, true); // (`const P& r = 5;` copy-initializes the temporary)
          if (needsDestruction(target, v))
            scopes.back().push_back({tmp, target});
          append(fn, "  store ptr ", tmp, ", ptr ", slot, "\n");
          referenceByValue(locals[v], tmp);
          return;
        }
      }
      // An aggregate temporary it binds (`const Holder& r = Holder{T(1)};`, `Holder&& r = ...`, a derived
      // one for a base's reference): the temporaries its reference members bind live as long as it,
      // destroyed after it, as a variable so initialised keeps them (extendedElementsOf). Until
      // 2026-11-08 they died with the declaration, and r's members referred to destroyed objects.
      std::vector<const Expr*> elements;
      std::vector<std::pair<std::string, uint32_t>> basePathOfInit;
      if (initTy && isClass(initTy) && isClass(target) && !types.isDependent(initTy) &&
          (sameClass(initTy, target, v) || basePath(initTy, target, basePathOfInit, v)))
        elements = extendedElementsOf(init, initTy, v);
      std::optional<ExtendingScope> extending;
      const Expr* listsOf = boundObjectWithLists(init, v);
      if (!elements.empty() || listsOf)
      {
        extending.emplace(*this, elements, std::string(), false, 0);
        extendingObject = listsOf;
      }
      Value o = rvalue(init);
      if (extending)
      {
        extending->keepInScope();
        extending.reset();
      }
      // `const Label& l = wrapper;`: an object of another class is converted, to its base or
      // through its conversion operator (reference_wrapper's `operator T&()`), never bound as
      // if it were the referenced class.
      Value whole = o;
      bool toBase = false;
      if (const Ty* target = types.unqualified(types.stripRef(t)); isClass(o.ty) && !types.isDependent(o.ty) && !sameClass(o.ty, target, v))
      {
        std::vector<std::pair<std::string, uint32_t>> path;
        toBase = basePath(o.ty, target, path, v);
        // (`Label&& l = wrapper;` with `operator const Label&()`: what the function gives is an lvalue, which a `T&&` binds no
        // more than one named, [dcl.init.ref] 5.4)
        const Ty* owner = nullptr;
        TemplateArgs opArgs;
        if (t->kind == TyKind::RRef && !toBase)
          if (FunctionDecl* op = conversionOperator(conversionObject(o), target, v, &owner, false, &opArgs))
            if (const Ty* returned = conversionReturns(op, owner, &opArgs); returned && returned->kind == TyKind::LRef)
              fail(v, "the " + types.toString(t, &symbols) + " variable given the lvalue that a conversion function of " +
                          types.toString(o.ty, &symbols) + " gives (" + types.toString(returned, &symbols) +
                          "): an rvalue reference binds only a temporary or what move() gives");
        o = convert(o, target, v);
      }
      addr = o.text;
      // The temporary lives as long as the reference ([class.temporary] 6), one of a derived class too
      // (`const Tracked& t = TrackedSquare{&log};`), destroyed then as the object it is: its base part's
      // address is no temporary, and until 2026-11-09 it died with the statement, the reference referring
      // to a destroyed object (its virtual calls the base's). (Through a conversion operator the reference
      // binds what it gives, never the object it was called on.)
      if (const Value& object = toBase ? whole : o; object.isTemporary)
      {
        for (size_t i = statementTemps.size(); i-- > 0;)
          if (statementTemps[i].addr == object.text)
            statementTemps.erase(statementTemps.begin() + i);
        scopes.back().push_back({object.text, toBase ? types.stripRef(whole.ty) : types.stripRef(t)});
      }
    }
    else if (types.stripRef(t)->kind == TyKind::Array && isArrayBraces(init))
    {
      // `const int (&r)[3] = {1, 2, 3};`, `const auto& r = Three{1, 2, 3};`: a temporary array, which
      // lives as long as the reference ([class.temporary] 6). A non-const lvalue reference binds none.
      const Ty* array = types.stripRef(t);
      const Ty* element = array;
      while (element->kind == TyKind::Array)
        element = element->inner;
      if (t->kind != TyKind::RRef && !array->isConst && !element->isConst)
        fail(v, "the " + types.toString(t, &symbols) + " variable given a temporary array: a non-const lvalue reference binds only an array, never a temporary made for it");
      {
        const std::vector<const Expr*> none; // (its elements' lists live as long)
        ExtendingScope extending(*this, none, std::string(), false, 0);
        extendingObject = holdsList(array, v) ? init : nullptr;
        addr = arrayTemporary(init, array, v);
        extending.keepInScope();
      }
      for (size_t i = statementTemps.size(); i-- > tempsBefore;)
        if (statementTemps[i].addr == addr)
        {
          scopes.back().push_back(statementTemps[i]); // (the reference's scope destroys it)
          statementTemps.erase(statementTemps.begin() + i);
        }
    }
    else
      addr = scalarReferenceTarget(t, init, v, {}, initializer->kind == NodeKind::BraceInitExpr && init != initializer,
                                   v->bracedInit || (initializer->kind == NodeKind::FunctionalCastExpr && init != initializer));
    bound.keepInScope();
    append(fn, "  store ptr ", addr, ", ptr ", slot, "\n");
    // Each use reads it as this address, as a reference parameter's: a reference is never bound again, and its use
    // comes after its declaration, on every path (a goto past it is an error). The slot stays for the debugger.
    referenceByValue(locals[v], addr);
    return;
  }
  // A constexpr local of a scalar type is its constant, the value a constant evaluation of its
  // initializer gives (`constexpr int c = which();` with `if consteval` in which: its compile-time
  // branch), never a call made at run time, which took the other branch (until 2026-11-06).
  std::optional<std::string> constant;
  if ((v->flags & DF_Constexpr) && v->init && !isClass(t) && t->kind != TyKind::Array && !t->isReference())
    constant = staticConstant(v, t);
  if (constant)
    append(fn, "  store ", llType(t, v), " ", *constant, ", ptr ", slot, "\n");
  else if (initializer && (isAggregate(t) || (t->kind == TyKind::Array && initializer->kind == NodeKind::BraceInitExpr))) // (`Holder hs[2] = {{T(1)}, {T(2)}}` keeps its T's too, as clang and g++ do; until 2026-11-08 they died with the declaration)
    initializeExtending(slot, t, v, initializer, "", false, v->bracedInit ? ConversionContext::Direct : ConversionContext::Copy);
  else if (initializer)
    initializeFrom(slot, t, initializer, v, scalarContext(t, v->bracedInit)); // (`T x = v;` and `T x = {v};` copy-initialize, `T x{v}` does not; `T x(v)` is a cast)
  else if (isClass(t))
    defaultConstructVariable(slot, t, v, "", false);
  else if (t->kind == TyKind::Array && needsConstruction(t, v))
    defaultConstructVariable(slot, t, v, "", false); // `StringView text[2];`
  else
    storeZero(t, slot, v);
  if (needsDestruction(t, v))
    scopes.back().push_back({slot, t});
}

auto codegen::Emitter::debugLine(Node* at) -> void
{
  if (debugFile && debugFile == currentFile && inlining.empty())
    if (size_t line = lineOf(at, currentFile))
      append(fn, "  ;@", decimal(line), (debugBlock ? ":" + std::to_string(debugBlock) : std::string()), "\n");
}

auto codegen::Emitter::debugLineAt(uint32_t token) -> void
{
  Node end{NodeKind::BlockStmt, token};
  debugLine(&end);
}

auto codegen::Emitter::openDebugBlock(Node* at) -> uint32_t
{
  uint32_t outer = debugBlock;
  if (sh.fullDebugInfo && debugFile && debugFile == currentFile && inlining.empty() && at != bodyNow)
  {
    debugBlocks.push_back({outer, lineOf(at, currentFile)});
    debugBlock = uint32_t(debugBlocks.size());
  }
  return outer;
}

// Whether a statement declares a variable in its head (`for (int i = 0; ...)`, `if (int c = f())`):
// the variable is the statement's, in a lexical block of its own, or the `i` of two loops of a
// function would be two variables of one scope to a debugger, a watch of `i` naming either.
static bool declaresInHead(Stmt* s)
{
  auto declares = [](Node* n) { return n && n->kind == NodeKind::DeclStmt; };
  switch (s->kind)
  {
    case NodeKind::ForStmt: return declares(static_cast<ForStmt*>(s)->init);
    case NodeKind::RangeForStmt: return true;
    case NodeKind::IfStmt: return declares(static_cast<IfStmt*>(s)->init) || declares(static_cast<IfStmt*>(s)->cond);
    case NodeKind::WhileStmt: return declares(static_cast<WhileStmt*>(s)->cond);
    case NodeKind::SwitchStmt: return declares(static_cast<SwitchStmt*>(s)->init) || declares(static_cast<SwitchStmt*>(s)->cond);
    default: return false;
  }
}

auto codegen::Emitter::endIteration(bool declares, size_t outside, const std::string& condLabel, const std::string& falseLabel, const std::string& endLabel) -> void
{
  if (falseLabel != endLabel)
  {
    if (!blockTerminated)
      leaveScopes(outside);
    emitBranch(condLabel);
    startBlock(falseLabel);
    leaveScopes(outside);
    emitBranch(endLabel);
    popScope(); // (its objects are destroyed on both ways out)
    return;
  }
  if (declares)
    popScope();
  emitBranch(condLabel);
}

auto codegen::Emitter::constexprTaken(IfStmt* i) -> std::optional<bool>
{
  if (!i->isConstexpr)
    return std::nullopt;
  if (i->constexprKnown >= 0)
    return i->constexprKnown != 0; // (the resolver folded it as it instantiated the function)
  if (!i->init && i->cond && i->cond->kind != NodeKind::VariableDecl && i->cond->kind != NodeKind::DeclStmt)
    return evalCondition(static_cast<Expr*>(i->cond));
  return std::nullopt;
}

auto codegen::Emitter::ifChain(IfStmt* first) -> void
{
  // Each link of `if (a) ... else if (b) ... else if (c) ...` as statement() emits it as its else branch's
  // substatement, here in one frame, not by a recursion per link: a chain of thousands of branches is no
  // nesting (until 2026-11-10 one of 2048 was "expression nested too deeply"; D's note). The links stay
  // open until the last one's end: then each one's end, as the recursion's returns made them.
  // A link whose head declares nothing has nothing in its scope or in its else branch's (the next link
  // opens its own): those two close at once, where closing them emits nothing, and not at the chain's
  // end. A return, a break or a continue walks the scopes it leaves, so a chain of 100,000 links that
  // kept two open each took a minute of codegen when its branches returned (kovarex, 2026-11-11: "What
  // about the else-if chain?"). A link that declares keeps them: its variable is the later links' too.
  struct Open
  {
    std::string endLabel;
    uint32_t debugBlock; // (statement()'s guard restores it as a link's statement ends)
    bool scopes;         // its own scope and its else branch's are still open
  };
  std::vector<Open> open;
  for (IfStmt* i = first;;)
  {
    pushScope();
    if (i->init)
      statement(i->init);
    Value cond = condition(i->cond, i);
    destroyTemps();
    std::string tL = newLabel("if.then"), eL = newLabel("if.else"), jL = newLabel("if.end");
    append(fn, "  br i1 ", cond.text, ", label %", tL, ", label %", (i->else_ ? eL : jL), "\n");
    startBlock(tL);
    subStatement(i->then);
    emitBranch(jL);
    auto* next = i->else_ && i->else_->kind == NodeKind::IfStmt ? static_cast<IfStmt*>(i->else_) : nullptr;
    if (!next || next->ifConsteval || next->isConstexpr)
    {
      if (i->else_)
      {
        startBlock(eL);
        subStatement(i->else_);
        emitBranch(jL);
      }
      startBlock(jL);
      popScope();
      break;
    }
    startBlock(eL);
    bool keep = declaresInHead(i) || !scopes.back().empty();
    if (keep)
      pushScope(); // (subStatement's, for the else branch)
    else
      popScope(); // (empty: nothing to destroy, no line to mark)
    open.push_back({jL, debugBlock, keep});
    if (declaresInHead(next)) // (what statement() does before an if's own work)
      openDebugBlock(next);
    debugLine(next);
    coverStatement(next);
    i = next;
  }
  for (size_t k = open.size(); k-- > 0;)
  {
    debugBlock = open[k].debugBlock;
    if (open[k].scopes)
      popScope(); // the else branch's
    emitBranch(open[k].endLabel);
    startBlock(open[k].endLabel);
    if (open[k].scopes)
      popScope(); // the link's own
  }
}

auto codegen::Emitter::statement(Stmt* s) -> void
{
  if (!s)
    return;
  if (++recursionDepth > maxExpressionNesting)
  {
    recursionDepth = 0;
    fail(s, "statement nested too deeply");
  }
  struct DepthGuard { ~DepthGuard() { --d; } int& d; } dg{recursionDepth};
  if (blockTerminated)
    startBlock(newLabel("dead"));
  struct DebugBlockGuard { ~DebugBlockGuard() { block = outer; } uint32_t& block; uint32_t outer; } debugBlockGuard{debugBlock, debugBlock};
  Restore<Node*> requestingRestore(requestingStatement);
  Restore<ParsedFile*> requestingFileRestore(requestingFile);
  requestingStatement = s, requestingFile = currentFile;
  if (declaresInHead(s))
    openDebugBlock(s);
  debugLine(s);
  struct CoverAfter { ~CoverAfter() { e.coverAfter(from); } Emitter& e; size_t from; } coverAfterGuard{*this, fn.size()};
  coverStatement(s);
  switch (s->kind)
  {
    case NodeKind::BlockStmt:
    {
      auto* block = static_cast<BlockStmt*>(s);
      uint32_t outer = openDebugBlock(s);
      pushScope();
      scopeEnds.back() = block->endToken;
      for (Stmt* inner : block->stmts)
        statement(inner);
      // A function's end has its closing brace's line whatever there is to destroy, for a breakpoint
      // there; what comes after the body (a destructor's members and bases, the return) is at it too.
      if (s == bodyNow && block->endToken && !blockTerminated)
        debugLineAt(block->endToken);
      popScope();
      debugBlock = outer;
      break;
    }
    case NodeKind::ExprStmt:
      if (static_cast<ExprStmt*>(s)->expr)
      {
        layOutClosuresIn(static_cast<ExprStmt*>(s)->expr);
        rvalue(static_cast<ExprStmt*>(s)->expr);
      }
      destroyTemps();
      break;
    case NodeKind::GotoStmt:
    {
      // A jump to a label of this function destroys what it leaves ([stmt.jump] 2): the objects of
      // the scopes it leaves and, jumping back, those its label's scope built after the label. Until
      // 2026-11-05 none (`{ M m(n); goto again; }` destroyed no m: its comment took Factorio's labels
      // for jumps past nothing to destroy).
      uint32_t symbol = static_cast<GotoStmt*>(s)->label;
      if (!labelBlocks.count(symbol))
        labelBlocks[symbol] = newLabel("goto");
      if (auto place = labelPlaces.find(symbol); place != labelPlaces.end())
      {
        if (jumpBypassesInitialization(scopeIds, scopeInits, place->second.ids, place->second.inits))
          fail(s, "the goto to " + sym(symbol) + " enters the scope of a variable past its initialization, which C++ makes ill-formed ([stmt.dcl] 3)");
        size_t common = 0;
        while (common < place->second.ids.size() && common < scopeIds.size() && place->second.ids[common] == scopeIds[common])
          ++common;
        leaveScopes(common, common > 0 && common - 1 < place->second.counts.size() ? place->second.counts[common - 1] : size_t(-1));
        append(fn, "  br label %", labelBlocks[symbol], "\n");
      }
      else
      {
        PendingGoto g{{}, scopeIds, scopeInits, s};
        leaveForward(g.stops);
        pendingGotos[symbol].push_back(std::move(g));
      }
      blockTerminated = true;
      break;
    }
    case NodeKind::LabelStmt:
    {
      uint32_t symbol = static_cast<LabelStmt*>(s)->label;
      if (!labelBlocks.count(symbol))
        labelBlocks[symbol] = newLabel("goto");
      emitBranch(labelBlocks[symbol]);
      // The forward gotos to it: each one left its scopes at the goto, down to every depth in turn
      // (leaveForward); the stop at the depth it shares with the label goes on to the label.
      if (auto pending = pendingGotos.find(symbol); pending != pendingGotos.end())
      {
        for (const PendingGoto& g : pending->second)
          if (jumpBypassesInitialization(g.ids, g.inits, scopeIds, scopeInits))
            fail(g.at, "the goto to " + sym(symbol) + " skips the initialization of a variable in scope at the label, which C++ makes ill-formed ([stmt.dcl] 3)");
        for (const PendingGoto& g : pending->second)
        {
          size_t common = 0;
          while (common < g.ids.size() && common < scopeIds.size() && g.ids[common] == scopeIds[common])
            ++common;
          for (const GotoStop& stop : g.stops)
          {
            startBlock(stop.stop);
            emitBranch(stop.low <= common && common <= stop.high ? labelBlocks[symbol] : stop.next);
          }
        }
        pendingGotos.erase(pending);
      }
      startBlock(labelBlocks[symbol]);
      LabelPlace place;
      place.ids = scopeIds;
      place.inits = scopeInits;
      for (const std::vector<Object>& scope : scopes)
        place.counts.push_back(scope.size());
      labelPlaces[symbol] = place;
      break;
    }
    case NodeKind::DeclStmt:
      for (Decl* d : static_cast<DeclStmt*>(s)->decls)
      {
        if (d->when && d->whenKnown < 0)
          unsupported(d, "a when declaration the checker did not decide");
        if (d->whenKnown == 0)
          continue; // `when (false)` (design.md 19): no storage, no constructor, no destructor
        if (d->flags & DF_Extern)
          continue; // `extern int x;` in a block: the namespace's x, its uses resolved to it
        // A typedef in a block: the parser keeps it as a declarator, and it names a type, with no object. As a
        // variable a class's was built and destroyed, a jump past it was refused, and each had a slot and was the
        // debugger's variable (of a function type, one LLVM's verifier refuses).
        if (d->flags & DF_Typedef)
          continue;
        if (d->kind == NodeKind::VariableDecl)
        {
          // A variable whose initialization a jump into its scope would skip (jumpBypassesInitialization):
          // an automatic one with an initializer, a reference, bindings, or of a class (or an array of
          // one) whose default construction does something; not one that is default-initialized
          // vacuously (`int k;`).
          if (auto* v = static_cast<VariableDecl*>(d); !(v->flags & (DF_Static | DF_ThreadLocal | DF_Extern)) && !scopeInits.empty())
          {
            const Ty* vt = declType(v);
            if (v->init || !v->structuredBindings.empty() || (vt && (vt->isReference() || needsConstruction(types.unqualified(vt), v))))
              ++scopeInits.back();
          }
          layOutClosuresIn(static_cast<VariableDecl*>(d)->init); // the variable's slot may hold one
          declareLocal(static_cast<VariableDecl*>(d));
          destroyTemps();
          declareTupleBindings(static_cast<VariableDecl*>(d));
        }
        else if (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl ||
                 d->kind == NodeKind::UsingDirectiveDecl || d->kind == NodeKind::UsingNameDecl ||
                 d->kind == NodeKind::EmptyDecl || d->kind == NodeKind::StaticAssertDecl)
          continue; // names only (`using namespace gui;` in a body): resolved, nothing to emit
        else
          unsupported(d, "this local declaration");
      }
      break;
    case NodeKind::EmptyStmt:
      break;
    case NodeKind::ReturnStmt:
    {
      auto* r = static_cast<ReturnStmt*>(s);
      layOutClosuresIn(r->value);
      std::string retText;
      if (currentReturn->kind == TyKind::Void)
      {
        if (r->value)
          rvalue(r->value);
      }
      else if (returnsInMemory(currentReturn))
      {
        if (!r->value)
          unsupported(s, "return without a value");
        if (returnsNamedReturn(r->value))
        {
          // Built in the result already: the scopes left keep it (design.md 23). A declaration
          // namedReturnVariable took for one that is built elsewhere would return the result
          // unwritten: an error, never that.
          auto local = locals.find(namedReturn);
          if (local == locals.end() || local->second.addr != sretAddr)
            fail(s, "the named return " + (namedReturn->name.empty() ? std::string("?") : sym(namedReturn->name.last().symbol)) +
                        " was not built in the result (namedReturnVariable took a declaration codegen builds elsewhere)");
          keptOnReturn = sretAddr;
        }
        else if (returnedLocalObject(r->value))
          constructFromLocal(sretAddr, r->value, currentReturn, s); // `return result;`: the local is moved, as in C++
        else if (const Ty* local = localObjectOfOtherClass(r->value); local && returnTakesRvalue(local, s))
        {
          // `return obj;` with obj a local of another class (UniquePtr<Derived> returned as
          // UniquePtr<Base>): C++ takes the local as an rvalue first, for the converting
          // constructor that takes one, or the implicit move or copy constructor (of a base).
          NamedCastExpr moved{};
          moved.kind = NodeKind::NamedCastExpr;
          moved.token = r->value->token;
          moved.castKind = Kw::static_cast_;
          moved.operand = r->value;
          moved.ty = types.rref(local);
          initializeFrom(sretAddr, currentReturn, &moved, s, ConversionContext::Copy);
        }
        else
          initializeFrom(sretAddr, currentReturn, r->value, s, ConversionContext::Copy); // (a return copy-initializes its result)
      }
      else if (currentReturn->isReference())
      {
        if (!r->value)
          unsupported(s, "return without a value in a function returning a reference");
        checkRvalueReferenceResult(currentReturn, r->value);
        if (isAggregate(types.stripRef(currentReturn)))
        {
          Value v = rvalue(r->value);
          if (v.text.empty() || !v.ty || v.ty->kind == TyKind::Void)
            fail(r->value, "a function returning " + types.toString(currentReturn, &symbols) + " returns an expression without a value (of type void)");
          // A derived object returned as a base's reference is that base's subobject:
          // `PendingRobotsSetHook& asPendingRobotsHook() { return *this; }` returned the robot's
          // start, and unlinking that "hook" walked the vtable as its tree.
          const Ty* want = types.unqualified(types.stripRef(currentReturn));
          if (isClass(v.ty) && isClass(want) && classKey(v.ty) != classKey(want))
            v = convert(v, want, s);
          requireSameClosure(v.ty, want, true, s); // (`const decltype(l1)& f() { return l2; }`: an error, never l2 as l1)
          retText = v.text;
        }
        else
        {
          // A reference result of another scalar type than the value returned (`const double& f(const
          // int& i) { return i; }`): an error, where another type's would be a temporary that dies
          // with the return (and a non-const reference binds none). Until 2026-11-05 the int's own
          // bytes were returned as the double.
          const Ty* want = types.unqualified(types.stripRef(currentReturn));
          const Ty* have = r->value->ty && r->value->ty->isKnown() && !types.isDependent(r->value->ty) ? types.unqualified(types.stripRef(r->value->ty)) : nullptr;
          // `[]() -> decltype(auto) { return L"%lld"; }` (Unreal's CHARTEXT), a const wchar_t(&)[5] result: the literal's own
          // characters, an lvalue of that array, whose address the value the checker types it with (the pointer it decays
          // to) is. Until 2026-11-30 an error, "returns a value of type const wchar_t*".
          const Ty* literal = have && have->kind == TyKind::Pointer && want->kind == TyKind::Array ? stringLiteralArray(r->value, r->value->ty, types) : nullptr;
          if (literal && types.unqualified(literal) == want)
            retText = rvalue(r->value).text;
          else
          {
            if (have && want->isKnown() && !types.isDependent(want) && !isAggregate(have) && have != want && llType(have, s) != llType(want, s))
              fail(r->value, "a function returning " + types.toString(currentReturn, &symbols) + " returns a value of type " + types.toString(have, &symbols) +
                                 ": a reference result refers only to an object of its type (another type's would be a temporary, which dies with the return)");
            retText = lvalue(r->value);
          }
        }
      }
      else
      {
        if (!r->value)
          unsupported(s, "return without a value in a non-void function");
        if (r->value->kind == NodeKind::BraceInitExpr)
          retText = braceScalar(static_cast<BraceInitExpr*>(r->value), currentReturn, s).text; // `return {};` of an enum
        else
          retText = convert(rvalue(r->value), currentReturn, s, false, ConversionContext::Copy).text; // (a return copy-initializes its result)
      }
      // The result, once built, is destroyed when a destructor the return runs throws, the last
      // built first ([except.ctor] 2, CWG 2176; g++'s order; clang's MSVC target leaks it, as kpp did
      // until 2026-11-07): listed with the statement's temporaries, which every cleanup pad destroys
      // first, while they and the scopes are destroyed. A named return joins them as its scope is
      // left (destroyOnExit).
      bool resultListed = false;
      if (returnsInMemory(currentReturn) && keptOnReturn.empty() && needsDestruction(currentReturn, s))
      {
        Object result{sretAddr, currentReturn};
        result.unwindOnly = true;
        statementTemps.insert(statementTemps.begin(), result);
        resultListed = true;
      }
      destroyTemps();
      if (resultListed)
      {
        Object result{sretAddr, currentReturn};
        result.unwindOnly = true;
        statementTemps.push_back(result);
      }
      std::string retLl = currentReturn->kind == TyKind::Void || returnsInMemory(currentReturn) ? std::string()
                          : currentReturn->isReference()                                ? std::string("ptr")
                                                                                         : llType(currentReturn, s);
      if (!retLl.empty() && !currentFunclet().empty())
      {
        // Leaving a catch handler: the value crosses a funclet boundary through memory.
        std::string slot = "%v" + std::to_string(temp++);
        append(allocas, "  ", slot, " = alloca ", retLl, "\n");
        append(fn, "  store ", retLl, " ", retText, ", ptr ", slot, "\n");
        leaveScopes(0);
        retText = newTemp();
        append(fn, "  ", retText, " = load ", retLl, ", ptr ", slot, "\n");
      }
      else
        leaveScopes(0);
      statementTemps.clear();
      keptOnReturn.clear();
      if (retLl.empty() && !returnLabel.empty())
        append(fn, "  br label %", returnLabel, "\n"); // a destructor's: its members and bases are destroyed there
      else if (retLl.empty())
        emitReturnVoid(); // (a C-callable function's struct result in registers: from its slot)
      else
        append(fn, "  ret ", retLl, " ", retText, "\n");
      blockTerminated = true;
      break;
    }
    case NodeKind::IfStmt:
    {
      auto* i = static_cast<IfStmt*>(s);
      if (i->ifConsteval)
      {
        // `if consteval`: the program's branch alone (the other runs only at compile time).
        subStatement(i->ifConsteval == 1 ? i->else_ : i->then);
        break;
      }
      if (i->isConstexpr)
        GlobalScope::clearConstantReason();
      if (std::optional<bool> known = constexprTaken(i))
      {
        // Only the taken branch exists. When that is the next link of an `else if constexpr` chain, decided
        // too, the link is followed here, as statement() would start it (its line), and not by a
        // recursion per link: one of about 2048 was "statement nested too deeply" (kovarex, 2026-11-11:
        // "What about the else-if chain?"). The scopes the recursion opened around each link were empty.
        Stmt* taken = *known ? i->then : i->else_;
        while (taken && taken->kind == NodeKind::IfStmt)
        {
          auto* link = static_cast<IfStmt*>(taken);
          if (link->ifConsteval || declaresInHead(link))
            break;
          std::optional<bool> next = constexprTaken(link);
          if (!next)
            break;
          debugLine(link);
          taken = *next ? link->then : link->else_;
        }
        subStatement(taken);
        break;
      }
      if (i->isConstexpr) // ([stmt.if] 2: never a test at run time; here, with the layouts `sizeof` may need that the resolver has not)
      {
        // As a static assertion's: why the evaluation stopped, the interpreter's reason (kovarex, 2026-11-22: a constexpr
        // function the evaluator could not run said nothing of what it met).
        std::string why = GlobalScope::constantReason();
        fail(s, "the condition of an if constexpr is not a constant expression" + (why.empty() ? std::string() : ": " + why));
      }
      ifChain(i);
      break;
    }
    case NodeKind::AssertStmt:
    {
      auto* a = static_cast<AssertStmt*>(s);
      if (!a->release && !a->testKind && !debug)
        break; // assert compiles to nothing outside debug builds
      checkedCall = checkedCallOf(a);
      checkedArguments.clear();
      Value cond = condition(a->cond, s);
      checkedCall = nullptr;
      showCheckedArguments(cond.text, s); // (while the statement's temporaries live)
      destroyTemps();
      std::string okL = newLabel("assert.ok"), failL = newLabel("assert.fail");
      append(fn, "  br i1 ", cond.text, ", label %", okL, ", label %", failL, "\n");
      startBlock(failL);
      auto [line, column] = lineColumnOf(a->token);
      if (a->testKind)
      {
        // check, require and fail in a test (design.md 8.6, 8.7): the test runner records the
        // failure; a require's or a fail's call throws to end the test (compiler/src/tests.cpp).
        emitCall("", "void @kpp_check_failed(ptr " + cStringConstant(programPathOf(currentFile)) + ", i32 " + lineOperand(line) + ", i32 " +
                         std::to_string(column) + ", ptr " + cStringConstant(sourceText(a->startToken, a->endToken)) + ", i32 " +
                         std::to_string(a->testKind) + ")", a->testKind >= 2);
        emitBranch(okL);
        startBlock(okL);
        break;
      }
      // With a message: the expression's text and the message the failed condition made (`cond: message`), the
      // library's __kppAssertText, which the hook prints as it prints the expression alone.
      std::string text = cStringConstant(sourceText(a->startToken, a->endToken));
      if (a->hasMessage)
      {
        FunctionDecl* join = global.libraryFunction("__kppAssertText");
        if (!join)
          fail(s, "an assert with a message without the standard library's __kppAssertText");
        std::string joined = newTemp();
        emitCall(joined + " = ", "ptr " + useFunction(join, {}, nullptr, s) + "(ptr " + text + ")", false);
        text = joined;
      }
      callAssertFailed(line, column, text);
      fn += "  unreachable\n";
      startBlock(okL);
      break;
    }
    case NodeKind::WhileStmt:
    {
      auto* w = static_cast<WhileStmt*>(s);
      std::string cL = newLabel("while.cond"), bL = newLabel("while.body"), eL = newLabel("while.end");
      emitBranch(cL);
      startBlock(cL);
      // `while (T x = next())`: x lives for one iteration, the last one's ending with a false
      // condition ([stmt.while] 2).
      size_t outside = scopes.size();
      bool declares = w->cond->kind == NodeKind::DeclStmt;
      if (declares)
        pushScope();
      Value cond = condition(w->cond, s);
      destroyTemps();
      std::string fL = declares && !scopes.back().empty() ? newLabel("while.false") : eL;
      append(fn, "  br i1 ", cond.text, ", label %", bL, ", label %", fL, "\n");
      startBlock(bL);
      loops.push_back({eL, cL, outside});
      subStatement(w->body);
      loops.pop_back();
      endIteration(declares, outside, cL, fL, eL);
      startBlock(eL);
      break;
    }
    case NodeKind::DoStmt:
    {
      auto* d = static_cast<DoStmt*>(s);
      std::string bL = newLabel("do.body"), cL = newLabel("do.cond"), eL = newLabel("do.end");
      emitBranch(bL);
      startBlock(bL);
      loops.push_back({eL, cL, scopes.size()});
      subStatement(d->body);
      loops.pop_back();
      emitBranch(cL);
      startBlock(cL);
      debugLine(d->cond);
      Value cond = convert(rvalue(d->cond), types.boolType(), s, false, ConversionContext::Direct);
      coverCondition(d->cond, cond.text);
      destroyTemps();
      append(fn, "  br i1 ", cond.text, ", label %", bL, ", label %", eL, "\n");
      startBlock(eL);
      break;
    }
    case NodeKind::ForStmt:
    {
      auto* f = static_cast<ForStmt*>(s);
      pushScope();
      if (f->init)
        statement(f->init);
      std::string cL = newLabel("for.cond"), bL = newLabel("for.body"), sL = newLabel("for.step"), eL = newLabel("for.end");
      emitBranch(cL);
      startBlock(cL);
      // `for (; T x = next(); step)`: x lives for one iteration, the step included ([stmt.for] 1:
      // the step ends the body of the while it stands for), so continue stays in its scope.
      size_t outside = scopes.size();
      bool declares = f->cond && f->cond->kind == NodeKind::DeclStmt;
      if (declares)
        pushScope();
      std::string fL = eL;
      if (f->cond)
      {
        debugLine(f->cond);
        Value cond = condition(f->cond, s);
        destroyTemps();
        if (declares && !scopes.back().empty())
          fL = newLabel("for.false");
        append(fn, "  br i1 ", cond.text, ", label %", bL, ", label %", fL, "\n");
      }
      else
        append(fn, "  br label %", bL, "\n");
      startBlock(bL);
      loops.push_back({eL, sL, outside, scopes.size()});
      subStatement(f->body);
      loops.pop_back();
      emitBranch(sL);
      startBlock(sL);
      if (f->step)
      {
        debugLine(f->step);
        rvalue(f->step);
        destroyTemps();
      }
      endIteration(declares, outside, cL, fL, eL);
      startBlock(eL);
      popScope();
      break;
    }
    case NodeKind::BreakStmt:
      if (loops.empty())
        unsupported(s, "break outside a loop or switch");
      leaveScopes(loops.back().scopeDepth);
      emitBranch(loops.back().breakLabel);
      break;
    case NodeKind::ContinueStmt:
    {
      for (size_t i = loops.size(); i-- > 0;)
        if (!loops[i].continueLabel.empty())
        {
          leaveScopes(loops[i].continueDepth != size_t(-1) ? loops[i].continueDepth : loops[i].scopeDepth);
          emitBranch(loops[i].continueLabel);
          return;
        }
      unsupported(s, "continue outside a loop");
    }
    case NodeKind::SwitchStmt:
      switchStatement(static_cast<SwitchStmt*>(s));
      break;
    case NodeKind::TryStmt:
      tryStatement(static_cast<TryStmt*>(s));
      break;
    case NodeKind::RangeForStmt:
      rangeFor(static_cast<RangeForStmt*>(s));
      break;
    case NodeKind::ForConstexprStmt:
      forConstexpr(static_cast<ForConstexprStmt*>(s));
      break;
    case NodeKind::CaseStmt:
    case NodeKind::DefaultStmt:
      unsupported(s, "a case label outside a switch body");
    case NodeKind::FallthroughStmt:
      break;
    case NodeKind::AsmStmt:
      asmStatement(static_cast<AsmStmt*>(s));
      break;
    default:
      unsupported(s, std::string("the statement kind ") + nodeKindName(s->kind));
  }
}

auto codegen::Emitter::findMember(const Ty* classTy, const std::string& name, Node* at, const Ty** foundIn) -> FunctionDecl*
{
  return findMemberFunction(classTy, name, {}, classTy, at, foundIn);
}

auto codegen::Emitter::iteratorOperator(P op, const Ty* iterator, Node* at) -> IteratorOperator
{
  const Ty* operand = types.lref(iterator);
  IteratorOperator found;
  found.function = findMemberFunction(iterator, operatorName(op), {}, operand, at, &found.in, true);
  if (found.function && !freeOperatorBeats(found.function, found.in, op, operand, nullptr, at))
  {
    found.isMember = true;
    found.args = global.classArgsOf(found.in);
    if (!found.function->templateParams.empty())
      global.deduceArgs(found.function, {}, found.args);
    return found;
  }
  found.function = global.findFreeOperator(uint32_t(op), operand, nullptr, currentFunction);
  if (!found.function)
    fail(at, "a range-for over iterators of " + types.toString(iterator, &symbols) + ", which no " + operatorName(op) + " takes, neither a member nor a free one");
  found.in = friendClass(found.function, {operand}, at);
  if (found.in)
    found.args = global.classArgsOf(found.in);
  if (!found.function->templateParams.empty())
  {
    const size_t ofClass = found.args.pairs.size();
    global.deduceArgs(found.function, {operand}, found.args);
    if (found.args.pairs.size() < ofClass + found.function->templateParams.size())
      unsupported(at, "a call to " + writtenName(found.function) + " whose template arguments could not be deduced");
  }
  return found;
}

auto codegen::Emitter::callIteratorOperator(P op, const std::string& iterator, const Ty* iteratorTy, Node* at) -> Value
{
  const IteratorOperator called = iteratorOperator(op, iteratorTy, at);
  if (called.isMember)
    return memberCall(Value{iterator, iteratorTy, false, Value::Category::Lvalue}, called.function, called.in, {}, at, "");
  PlaceName place(*this, iterator, iteratorTy, at->token);
  Expr* arg = &place.name;
  return callFunction(called.function, called.args, called.in, "", "", Span<Expr*>{&arg, 1}, at);
}

auto codegen::Emitter::elementTypeOf(const Ty* iterator, Node* at) -> const Ty*
{
  if (iterator->kind == TyKind::Pointer)
    return types.lref(iterator->inner);
  const IteratorOperator star = iteratorOperator(P::Star, iterator, at);
  ArgsScope scope(*this, &star.args);
  const Ty* t = declType(star.function);
  if (!t || t->kind != TyKind::Function || !t->inner || !t->inner->isKnown() || types.isDependent(t->inner))
    unsupported(at, "a range-for over " + types.toString(iterator, &symbols) + ", whose operator* gives a value of unknown type");
  return t->inner;
}

auto codegen::Emitter::elementIsOfVariable(const Ty* elementTy, const Ty* vt, Node* at) -> bool
{
  if (elementTy->kind != TyKind::LRef || vt->kind == TyKind::RRef)
    return false;
  const Ty* element = types.unqualified(types.stripRef(elementTy)), *variable = types.unqualified(types.stripRef(vt));
  if (element != variable && !(isClass(element) && isClass(variable) && sameClass(element, variable, at)))
    return elementIsOwnerRead(elementTy, vt);
  TemplateArgs args;
  return vt->isReference() || !(isLambda(variable) || constructorTakingObject(vt, elementTy, at, true, args));
}

auto codegen::Emitter::variableRefersToElement(const Ty* elementTy, const Ty* vt, Node* at) -> bool
{
  const Ty* element = types.unqualified(types.stripRef(elementTy)), *variable = types.unqualified(types.stripRef(vt));
  const bool lvalue = elementTy->kind == TyKind::LRef;
  if (!isAggregate(element))
    return lvalue && !isAggregate(variable) && llType(element, at) == llType(variable, at); // (`long&` over ints of its bits: one representation)
  if (!isClass(element))
    return lvalue && element == variable;
  std::vector<std::pair<std::string, uint32_t>> path;
  if (isClass(variable) && (sameClass(element, variable, at) || basePath(element, variable, path, at)))
    return lvalue;
  const Ty* owner = nullptr;
  TemplateArgs args;
  return conversionOf(elementTy, types.stripRef(vt), GlobalScope::ConversionKind::ToLvalue, false, at, &owner, &args) != nullptr;
}

auto codegen::Emitter::declareLoopVariable(VariableDecl* v, const std::string& iterator, const Ty* iteratorTy, Node* at) -> void
{
  const Ty* vt = declType(v);
  if (!vt || !vt->isKnown() || types.isDependent(vt))
    unsupported(v, "a loop variable of unknown type");
  const Ty* elementTy = elementTypeOf(iteratorTy, at);
  if (elementIsOfVariable(elementTy, vt, v))
  {
    // An element of the variable's own type, which a reference refers to and a value copies.
    std::string element;
    if (iteratorTy->kind == TyKind::Pointer)
    {
      element = newTemp();
      append(fn, "  ", element, " = load ptr, ptr ", iterator, "\n");
    }
    else
      element = callIteratorOperator(P::Star, iterator, iteratorTy, at).text;
    std::string slot = "%v" + std::to_string(temp++);
    if (vt->isReference())
    {
      append(allocas, "  ", slot, " = alloca ptr\n");
      append(fn, "  store ptr ", element, ", ptr ", slot, "\n");
      locals[v] = {slot, vt, true, scopes.size()};
      referenceByValue(locals[v], element); // (each iteration's: the body follows it)
    }
    else
    {
      if (v == namedReturn)
        slot = sretAddr; // built in the caller's result, each iteration (builtInResult)
      else
        append(allocas, "  ", slot, " = alloca ", llType(vt, v), alignSuffix(vt, variableAlignment(v, vt, typingContext(), v), v), "\n");
      if (isAggregate(vt))
        constructFrom(slot, element, vt, GlobalScope::givenAs(elementTy), v);
      else if (const Ty* array = types.unqualified(vt); array->kind == TyKind::Array)
        transferArray(slot, element, array, v, GlobalScope::givenAs(elementTy), false); // (`for (auto [u, w] : pairs)` over arrays, [dcl.struct.bind] 1)
      else
        store(load(element, elementTy, v), slot, vt, v);
      locals[v] = {slot, vt, false, scopes.size()};
      if (needsDestruction(vt, v))
        scopes.back().push_back({slot, vt});
    }
    if (!v->name.empty())
      debugVariable(sym(v->name.last().symbol), v, slot, vt); // the loop variable, each iteration's
  }
  else
  {
    if (vt->kind == TyKind::LRef && !types.stripRef(vt)->isConst && !variableRefersToElement(elementTy, vt, v))
      fail(v, "the loop variable of type " + types.toString(vt, &symbols) + " over elements of type " + types.toString(types.stripRef(elementTy), &symbols) +
                  ": a non-const lvalue reference binds only an element of its type");
    PlaceName place(*this, iterator, iteratorTy, v->token);
    UnaryExpr dereference{};
    dereference.kind = NodeKind::UnaryExpr;
    dereference.token = v->token;
    dereference.op = uint32_t(P::Star);
    dereference.operand = &place.name;
    dereference.ty = iteratorTy->kind == TyKind::Pointer ? types.stripRef(elementTy) : elementTy;
    declareLocal(v, &dereference);
  }
  destroyTemps(); // (the initializer's, before the body: a temporary that the variable refers to is the scope's)
  declareTupleBindings(v); // `for (auto& [a, b] : tuples)`: each element's get<i>
}

auto codegen::Emitter::iteratorLoop(RangeForStmt* f, Value begin, Value end) -> void
{
  auto own = [&](const Value& v)
  {
    for (size_t i = statementTemps.size(); i-- > 0;)
      if (statementTemps[i].addr == v.text)
        statementTemps.erase(statementTemps.begin() + i);
    if (needsDestruction(v.ty, f))
      scopes.back().push_back({v.text, v.ty});
  };
  own(begin);
  own(end);
  destroyTemps();
  // `auto __begin = range.begin(), __end = range.end();` ([stmt.ranged] 1): lvalues, not const whatever the two functions give.
  begin.ty = types.unqualified(begin.ty);
  begin.category = Value::Category::Lvalue;
  if (isClass(end.ty))
    end.ty = types.unqualified(end.ty);
  // `it != end`, or `!(it == end)`; end may be of another type than the iterator (a sentinel:
  // CircleIterator's `nullptr_t end()` and `bool operator!=(nullptr_t)`).
  const Ty* in = nullptr;
  std::vector<const Ty*> argTypes{isClass(end.ty) ? types.lref(end.ty) : end.ty};
  bool negate = false;
  FunctionDecl* compare = findMemberFunction(begin.ty, "operator!=", argTypes, types.lref(begin.ty), f, &in);
  if (!compare)
  {
    compare = findMemberFunction(begin.ty, "operator==", argTypes, types.lref(begin.ty), f, &in);
    negate = true;
    if (freeOperatorBeats(compare, in, P::EqEq, types.lref(types.stripRef(begin.ty)), isClass(end.ty) ? types.lref(types.stripRef(end.ty)) : end.ty, f))
      compare = nullptr;
  }
  std::string cL, bL, sL, eL;
  if (!compare)
  {
    // No operator== of the iterator's own: `__begin != __end` as that expression is anywhere ([stmt.ranged] 1), of
    // the two as lvalues: `!(__begin == __end)` through a free operator== (a function template with a requires
    // clause, a hidden friend), the operands the other way round among them (C++20's rewritten and reversed
    // candidates), or a struct's implicit == (design.md 31). Unreal's arrays compare their iterators through a
    // function template; until 2026-11-30 "an iterator without operator!= or operator==" (spec
    // language/range_for_iterator_compared_by_a_free_operator).
    const Ty* endTy = types.stripRef(end.ty);
    std::string endObject = end.text;
    if (!end.ty->isReference() && !isClass(endTy))
    {
      endObject = newObjectSlot(endTy, f);
      store(end, endObject, endTy, f);
    }
    cL = newLabel("iter.cond"), bL = newLabel("iter.body"), sL = newLabel("iter.step"), eL = newLabel("iter.end");
    emitBranch(cL);
    startBlock(cL);
    Value cond;
    {
      Restore restoreLoop(comparedIterators);
      Restore restoreEnd(comparedEnd);
      comparedIterators = f;
      comparedEnd = endTy;
      cond = convert(comparedAt(P::NotEq, begin.text, begin.ty, endObject, endTy, false, f), types.boolType(), f, false, ConversionContext::Direct);
    }
    destroyTemps(); // (the comparison's temporaries, a by-value parameter's copy: at the end of its full-expression)
    append(fn, "  br i1 ", cond.text, ", label %", bL, ", label %", eL, "\n");
  }
  else
  {
    TemplateArgs compareArgs = global.classArgsOf(in);
    std::string compareName = useFunction(compare, compareArgs, in);
    Signature compareSig;
    {
      ArgsScope scope(*this, &compareArgs);
      compareSig = signatureOf(compare);
    }
    cL = newLabel("iter.cond"), bL = newLabel("iter.body"), sL = newLabel("iter.step"), eL = newLabel("iter.end");
    emitBranch(cL);
    startBlock(cL);
    std::string thisArg = begin.text;
    if (canonicalClass(begin.ty, f) != in)
      baseAddress(begin.ty, in, begin.text, thisArg, f);
    // (a comparison taking the iterator by value gets a copy of the end, its own: argumentCopy)
    std::string endArg = "ptr " + (isClass(end.ty) && compareSig.paramTys.size() > 1 ? argumentCopy(compareSig.paramTys[1], end.text, f, Given::Lvalue) : end.text);
    if (!isClass(end.ty) && compareSig.paramTys.size() > 1 && compareSig.paramTys[1])
    {
      const Ty* pt = compareSig.paramTys[1];
      if (pt->isReference())
      {
        std::string slot = newObjectSlot(end.ty, f);
        store(end, slot, end.ty, f);
        endArg = "ptr " + slot;
      }
      else
        endArg = compareSig.paramTypes[1] + " " + convert(end, pt, f).text;
    }
    std::string cond = newTemp();
    emitCall(cond + " = ", compareSig.returnType + " " + compareName + "(ptr " + thisArg + ", " + endArg + ")", callMayThrow(compare, compareArgs, false));
    if (compareSig.returnType != "i1")
      cond = convert(Value{cond, types.intType(32)}, types.boolType(), f).text;
    if (negate)
    {
      std::string flipped = newTemp();
      append(fn, "  ", flipped, " = xor i1 ", cond, ", true\n");
      cond = flipped;
    }
    append(fn, "  br i1 ", cond, ", label %", bL, ", label %", eL, "\n");
  }
  startBlock(bL);
  // The iteration's scope, the loop variable's: break and continue leave it too, destroying the
  // variable on the way (until 2026-11-15 their depth was inside it, and neither did: spec
  // language/range_for_break_and_continue_destroy_the_loop_variable).
  size_t outside = scopes.size();
  pushScope();
  declareLoopVariable(static_cast<VariableDecl*>(f->var), begin.text, types.stripRef(begin.ty), f);
  loops.push_back({eL, sL, outside});
  subStatement(f->body);
  loops.pop_back();
  popScope();
  emitBranch(sL);
  startBlock(sL);
  callIteratorOperator(P::PlusPlus, begin.text, types.stripRef(begin.ty), f);
  destroyTemps();
  emitBranch(cL);
  startBlock(eL);
}
