// GlobalScope::Impl::Walker, phase 2: the Walker, which types and checks bodies (its class in Walker.hpp): a
// translation unit of its own since 2026-11-05 (resolver.cpp split, stage 2), moved without a change.
#include "GlobalScopeImpl.hpp"
#include "../Ast/AstWalk.hpp"
#include "../tests.hpp"
#include "gcc_atomics.hpp"
#include "sse_macros.hpp"
#include <cmath> // std::isnan, isinf, fabs (MSVC's headers brought it in by chance; libstdc++'s do not)

auto GlobalScope::Impl::Walker::probedCast(const Ty* t, const Ty* operand) -> const Ty*
{
  if (!probing || !t || !operand || !t->isKnown() || !operand->isKnown() || types.isDependent(t) || types.isDependent(operand))
    return t;
  const Ty* from = types.unqualified(types.stripRef(operand));
  const Ty* to = types.unqualified(types.stripRef(t));
  if (from->kind != TyKind::Class || to->kind == TyKind::Class || to->kind == TyKind::Void || from->isBraceList())
    return t;
  return impl.convertsByOperator(from, to, 0, 0, true) ? t : unknown(Why::Unsupported);
}

auto GlobalScope::Impl::Walker::formedOnly(const Ty* t, const Expr* a, const Expr* b, const Expr* c) -> const Ty*
{
  if (!probing && !substituting)
    return t;
  for (const Expr* x : {a, b, c})
    if (x && x->ty && !x->ty->isKnown() && x->kind != NodeKind::BraceInitExpr) // (a braced list has the type it initializes: `T{}`)
      return x->ty;
  return t;
}

// Forgets what an earlier walk of a for constexpr's body decided (IfStmt::constexprSeen, Decl::whenSeen), its own copies
// of the body and the loops' inside them included, before its elements are walked again.
static void clearSeen(Stmt* body)
{
  forEachNode(body, [](Node* n)
  {
    if (n->kind == NodeKind::IfStmt)
      static_cast<IfStmt*>(n)->constexprSeen = 0;
    else if (n->kind == NodeKind::VariableDecl || n->kind == NodeKind::UsingAliasDecl || n->kind == NodeKind::ClassDecl || n->kind == NodeKind::EnumDecl)
      static_cast<Decl*>(n)->whenSeen = 0;
    else if (n->kind == NodeKind::ForConstexprStmt)
      for (Stmt* copy : static_cast<ForConstexprStmt*>(n)->elementBodies)
        clearSeen(copy);
  });
}

auto GlobalScope::Impl::copyElementBodies(ForConstexprStmt* f, const std::vector<const Ty*>& elements, const Subst* around, Scope* scope, FunctionDecl* function) -> void
{
  size_t count = elements.size();
  if (!f->elementBodies.empty() || count == 0)
    return;
  // The body is instantiated once per element (design.md 8.2). What it declares that names can reach apart from the
  // walk (a local class or enum, a static or thread_local variable) needs nodes of each element's own; the rest is
  // retyped in place.
  bool own = false;
  forEachNode(f->body, [&](Node* n)
  {
    own = own || (n->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(n)->lambda) || n->kind == NodeKind::EnumDecl ||
          (n->kind == NodeKind::VariableDecl && (static_cast<Decl*>(n)->flags & (DF_Static | DF_ThreadLocal)) && !(static_cast<Decl*>(n)->flags & DF_Typedef));
  });
  // The switch of a `u[]` in a debugValue (design.md 8.5): each alternative's own copy, typed for it, which the debugger's
  // rule reads as one case per alternative (natvis.cpp; kovarex 2026-11-23: `return this[].debugValue();`).
  if (!own && f->var && f->var->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(f->var)->name != UINT32_MAX &&
      symbols.name(static_cast<TemplateParamDecl*>(f->var)->name).starts_with("__kpp_alternative") && function && !function->name.parts.empty() &&
      function->name.last().symbol != UINT32_MAX && symbols.name(function->name.last().symbol) == "debugValue")
    own = true;
  if (!own)
    return;
  Arena& arena = instanceArena();
  Span<Stmt*> bodies;
  bodies.data = static_cast<Stmt**>(arena.allocate(sizeof(Stmt*) * count, alignof(Stmt*)));
  bodies.count = uint32_t(count);
  for (size_t i = 0; i < count; ++i)
  {
    InstanceCopier copier(arena);
    Stmt* copy = copier.statement(f->body);
    // Its position in the loop, and in the loops around it (the same in every run, the same element type twice two).
    uint32_t mark = (((f->elementMark ^ 2166136261u) * 16777619u) ^ uint32_t(i + 1)) * 16777619u;
    mark = mark ? mark : 1;
    Subst own = around ? *around : Subst{};
    bool bound = false;
    for (Subst::Pair& p : own.pairs)
      if (p.param == f->var)
        p.type = elements[i], bound = true;
    if (!bound)
      own.pairs.push_back({f->var, elements[i]});
    forEachNode(copy, [&](Node* n)
    {
      if (n->kind == NodeKind::ClassDecl || n->kind == NodeKind::EnumDecl || n->kind == NodeKind::VariableDecl)
        static_cast<Decl*>(n)->elementMark = mark;
      else if (n->kind == NodeKind::ForConstexprStmt)
        static_cast<ForConstexprStmt*>(n)->elementMark = mark;
      if (n->kind == NodeKind::EnumDecl || (n->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(n)->lambda))
        recordInstanceSubst(static_cast<Decl*>(n), own);
      // (what the walk with the variable unbound cached is not this element's)
      if (n->kind == NodeKind::VariableDecl || n->kind == NodeKind::ParamDecl || n->kind == NodeKind::FunctionDecl || n->kind == NodeKind::UsingAliasDecl)
        static_cast<Decl*>(n)->cachedType.store(nullptr, std::memory_order_relaxed);
    });
    indexLocalTypes(copy, scope, function);
    bodies.data[i] = copy;
  }
  f->elementBodies = bodies;
}

auto GlobalScope::Impl::Walker::forConstexprElements(ForConstexprStmt* f, std::vector<const Ty*>& out) -> bool
{
  auto* v = static_cast<TemplateParamDecl*>(f->var);
  Node* list = f->list;
  if (list && list->kind == NodeKind::NamedType && isTypesList(static_cast<NamedType*>(list)))
  {
    for (Node* arg : static_cast<NamedType*>(list)->name.parts[0].templateArgs)
    {
      const Ty* t = arg && uint8_t(arg->kind) <= uint8_t(NodeKind::PackType) ? typeOf(static_cast<Type*>(arg)) : nullptr;
      if (!t || !t->isKnown() || types.isDependent(t))
        return false;
      if (arg->kind == NodeKind::PackType && t->kind == TyKind::Pack)
        out.insert(out.end(), t->args.begin(), t->args.end()); // `types<Ts...>`: each type of the pack in turn
      else
        out.push_back(t);
    }
    return v->isType;
  }
  if (list && list->kind == NodeKind::BraceInitExpr)
  {
    const Ty* elementTy = v->valueType ? typeOf(v->valueType) : nullptr;
    if (!v->isType && elementTy && elementTy->kind == TyKind::Auto)
    {
      // `for constexpr (auto v : {1, 'c', 2.5})`: each element of its own type (codegen's ownElement).
      for (Expr* e : static_cast<BraceInitExpr*>(list)->args)
      {
        std::optional<ConstValue> c = impl.constValue(e, ctx(), 0);
        const Ty* t = c && c->type ? types.unqualified(types.stripRef(c->type)) : nullptr;
        if (t && c->kind == ConstValue::Kind::Int && t->isIntegral())
          out.push_back(types.valueType(t, c->i));
        else if (t && c->isFloat() && t->kind == TyKind::Float)
          out.push_back(types.valueType(t, TypeTable::floatBits(c->f, t->bits)));
        else
          return false;
      }
      return true;
    }
    if (v->isType || !elementTy || !elementTy->isKnown() || types.isDependent(elementTy) || elementTy->kind == TyKind::Auto)
      return false;
    for (Expr* e : static_cast<BraceInitExpr*>(list)->args)
    {
      std::optional<int64_t> c = impl.constEval(e, ctx());
      if (!c)
        return false;
      out.push_back(types.valueType(elementTy, *c));
    }
    return true;
  }
  if (v->isType)
    return false;
  bool dependent = false;
  return reflectionElements(list, false, out, dependent);
}

auto GlobalScope::Impl::Walker::reflectionElements(Node* list, bool withBases, std::vector<const Ty*>& out, bool& dependent) -> bool
{
  // The descriptors `members(T)` or `alternatives(U)` lists (design.md 8.3, 8.5), for a T known here; dependent: T is a
  // template's parameter yet. A class with bases lists theirs first only withBases (`members(T)[i]`): a for constexpr's
  // walk leaves such a class's elements to the code generator, as it always has.
  dependent = false;
  Expr* subject = reflectionSubject(list);
  if (!subject)
    return false;
  ReflectionList which = *reflectionListNamed(symbols.name(static_cast<NameExpr*>(static_cast<CallExpr*>(list)->callee)->name.last().symbol));
  const Ty* cls = reflectedType(subject);
  dependent = cls && types.isDependent(cls);
  if (!cls || cls->kind != (which == ReflectionList::Enumerators ? TyKind::Enum : TyKind::Class) || dependent)
    return false;
  if (which == ReflectionList::Members && !withBases)
    if (ClassDecl* def = impl.classDefinition(cls); !def || !def->bases.empty())
      return false;
  return impl.reflectedElementsOf(cls, which, out, 0);
}

auto GlobalScope::Impl::Walker::typeOfReflectionSize(MemberExpr* m) -> const Ty*
{
  // `members(T).size`: how many members(T)[i] there are, a constant (the interpreter's constReflectionSize).
  walkExpr(reflectionSubject(m->base));
  std::vector<const Ty*> elements;
  bool dependent = false;
  if (!reflectionElements(m->base, true, elements, dependent) && !dependent && !inGenericTemplate())
    reportHere(m->token, "members(T).size or methods(T).size of a type that is no class, alternatives(U).size of one that is no typed union, or "
                         "enumerators(E).size of one that is no enum");
  m->resolved = nullptr;
  ++stats.membersBound;
  return types.sizeType();
}

auto GlobalScope::Impl::Walker::reflectedType(Expr* subject) -> const Ty*
{
  if (!subject || subject->kind != NodeKind::NameExpr)
    return nullptr;
  if (const QualifiedName& name = static_cast<NameExpr*>(subject)->name; name.parts.size() == 1 && symbols.name(name.parts[0].symbol).starts_with("__kpp_union"))
  {
    // `alternatives(__kpp_unionN)` of the switch the parser writes for a `u[]` (design.md 8.5): the alternatives of
    // the type of u, the variable it binds.
    const Ty* t = walkExpr(subject);
    return t ? types.unqualified(types.stripRef(t)) : nullptr;
  }
  NamedType named{};
  named.kind = NodeKind::NamedType;
  named.token = subject->token;
  named.name = static_cast<NameExpr*>(subject)->name;
  const Ty* t = typeOf(&named);
  return t ? types.unqualified(types.stripRef(t)) : nullptr;
}

auto GlobalScope::Impl::Walker::typeOfReflectionIndex(IndexExpr* i) -> const Ty*
{
  // `members(T)[i]`: T's i-th member's descriptor, the for constexpr's m for that member, anywhere (kovarex, 2026-11-22,
  // design.md 8.3: "can't I just check for the first member?"); `alternatives(U)[i]` the i-th alternative's.
  Expr* subject = reflectionSubject(i->base);
  walkExpr(subject); // (the type reflected on, as the for constexpr walks it)
  walkExpr(i->args[0]);
  std::vector<const Ty*> elements;
  bool dependent = false;
  bool known = reflectionElements(i->base, true, elements, dependent);
  if (!known && (dependent || inGenericTemplate()))
    return types.param(nullptr); // (typed per instantiation)
  std::string list(symbols.name(static_cast<NameExpr*>(static_cast<CallExpr*>(i->base)->callee)->name.last().symbol));
  if (!known)
  {
    reportHere(i->token, list == "alternatives"  ? "alternatives(U)[i] of a type that is no typed union"
                         : list == "enumerators" ? "enumerators(E)[i] of a type that is no enum"
                                                 : list + "(T)[i] of a type that is no class");
    return unknown(Why::Unsupported);
  }
  std::optional<int64_t> at = impl.constEval(i->args[0], ctx());
  if (!at)
  {
    if (inGenericTemplate())
      return types.param(nullptr);
    reportHere(i->token, list + "(T)[i] needs an index the compiler can evaluate");
    return unknown(Why::Unsupported);
  }
  if (*at < 0 || uint64_t(*at) >= elements.size())
  {
    std::string named = types.toString(reflectedType(subject), &symbols);
    reportHere(i->token, list + "(" + named + ")[" + std::to_string(*at) + "] is past its last " + (list == "members" || list == "ownMembers" ? "member" : list == "methods" ? "method" : list == "enumerators" ? "value" : "alternative") +
                           ": " + named + " has " + std::to_string(elements.size()));
    return unknown(Why::Unsupported);
  }
  return elements[size_t(*at)];
}

auto GlobalScope::Impl::Walker::decltypeOf(Expr* e, const Ty* t) -> const Ty*
{
  return Impl::decltypeOfExpression(e, t, types);
}

auto GlobalScope::Impl::Walker::memberOfEveryAlternative(Stmt* body) -> std::string
{
  // The member a `u[]` is read by (`u[].save(output)`: save), in the body of its switch (design.md 8.5); empty: none.
  std::string found;
  forEachNode(body, [&](Node* n) {
    if (!found.empty() || n->kind != NodeKind::MemberExpr)
      return;
    auto* m = static_cast<MemberExpr*>(n);
    Expr* base = m->base;
    while (base && base->kind == NodeKind::ParenExpr)
      base = static_cast<ParenExpr*>(base)->inner;
    if (!base || base->kind != NodeKind::IndexExpr || m->member.empty())
      return;
    Expr* u = static_cast<IndexExpr*>(base)->base;
    if (u && u->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(u)->name.empty() &&
        symbols.name(static_cast<NameExpr*>(u)->name.last().symbol).starts_with("__kpp_union") && m->member.last().symbol != UINT32_MAX)
      found = std::string(symbols.name(m->member.last().symbol));
  });
  return found;
}

auto GlobalScope::Impl::Walker::reportEveryAlternative(ForConstexprStmt* f, const std::vector<const Ty*>& elements,
                                                       const std::vector<std::vector<std::string>>& failures) -> void
{
  // One error for a `u[]` whose statement is not valid for some alternatives (design.md 8.5): which, and why, and which
  // it is valid for. A member none of the failing alternatives has is named as such (kovarex 2026-11-22: "not all of
  // <Typename>'s union variants have method save").
  size_t failing = 0;
  for (const std::vector<std::string>& f : failures)
    failing += !f.empty();
  if (failing == 0)
    return;
  ClassDecl* u = nullptr;
  auto describe = [&](size_t i) {
    size_t index = 0;
    ClassDecl* of = alternativeOf(elements[i], index);
    if (of)
      u = of;
    std::string name = of && of->tagEnum && index < static_cast<EnumDecl*>(of->tagEnum)->enumerators.size()
                           ? std::string(symbols.name(static_cast<EnumeratorDecl*>(static_cast<EnumDecl*>(of->tagEnum)->enumerators[index])->name))
                           : "?";
    const Ty* type = elements[i]->inner;
    bool isVoid = elements[i]->decl && elements[i]->decl->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(elements[i]->decl)->voidAlternative;
    return name + " (" + (isVoid ? std::string("void") : type ? types.toString(type, &symbols) : std::string("?")) + ")";
  };
  auto list = [&](const std::vector<std::string>& names) {
    std::string out;
    size_t shown = std::min<size_t>(names.size(), 10);
    for (size_t k = 0; k < shown; ++k)
      out += (k == 0 ? "" : k + 1 == shown && shown == names.size() ? " and " : ", ") + names[k];
    if (shown < names.size())
      out += " and " + std::to_string(names.size() - shown) + " more";
    return out;
  };
  std::vector<std::string> bad, good;
  for (size_t i = 0; i < elements.size(); ++i)
    (failures[i].empty() ? good : bad).push_back(describe(i));
  std::string unionName = u ? std::string(symbols.name(u->name.last().symbol)) : std::string("the typed union");
  std::string member = memberOfEveryAlternative(f->body);
  bool missing = !member.empty();
  for (const std::vector<std::string>& f : failures)
    if (!f.empty() && f[0].find("has no member '" + member + "'") == std::string::npos)
      missing = false;
  std::string message;
  std::string counted = failing > 10 ? std::to_string(failing) + " of " + std::to_string(elements.size()) + " " : std::string();
  if (missing)
    message = "not all of " + unionName + "'s alternatives have the member " + member + ": " + counted + list(bad) + (failing == 1 ? " has" : " have") +
              " none" + (good.empty() ? std::string() : "; " + list(good) + (good.size() == 1 ? " has" : " have") + " it");
  else
  {
    message = "u[] is not valid for every alternative of " + unionName + (counted.empty() ? std::string() : " (" + counted + "of them)");
    size_t shown = 0;
    for (size_t i = 0; i < elements.size() && shown < 10; ++i)
      if (!failures[i].empty())
      {
        message += (shown == 0 ? ": " : "; ") + describe(i) + ": " + failures[i][0];
        ++shown;
      }
    if (!good.empty())
      message += " (valid for " + list(good) + ")";
  }
  message += " (design.md 8.5)";
  // (reported as the loop's walk would report it, unbound: its variable in scope makes the walk generic, which reports nothing)
  if (!file || file->isImported || probing)
    return;
  // (at the first `u[]` of the statement, where the code generator's error on it would be, which it then leaves out)
  uint32_t at = f->token;
  forEachNode(f->body, [&](Node* n) {
    if (at == f->token && n->kind == NodeKind::IndexExpr && static_cast<IndexExpr*>(n)->base && static_cast<IndexExpr*>(n)->base->kind == NodeKind::NameExpr &&
        !static_cast<NameExpr*>(static_cast<IndexExpr*>(n)->base)->name.empty() &&
        symbols.name(static_cast<NameExpr*>(static_cast<IndexExpr*>(n)->base)->name.last().symbol).starts_with("__kpp_union"))
      at = n->token;
  });
  if (activeSubst)
  {
    reportInInstance(at, message);
    std::lock_guard lock(impl.checkerErrorsMutex);
    impl.everyAlternativeErrors.insert({file, at});
  }
  else
    impl.reportCheckerError(file, at, message);
}

auto GlobalScope::Impl::Walker::typedUnionOf(const Ty* t) -> ClassDecl*
{
  if (!t || t->kind != TyKind::Class || !t->decl || t->decl->kind != NodeKind::ClassDecl)
    return nullptr;
  auto* c = static_cast<ClassDecl*>(t->decl);
  return c->isTypedUnion && c->isDefinition ? c : nullptr;
}

auto GlobalScope::Impl::Walker::isTypesList(const NamedType* n) const -> bool
{
  return n->name.parts.size() == 1 && n->name.parts[0].hasTemplateArgs && symbols.name(n->name.parts[0].symbol) == "types";
}

auto GlobalScope::Impl::Walker::reflectionSubject(Node* list) const -> Expr*
{
  if (!list || list->kind != NodeKind::CallExpr)
    return nullptr;
  auto* c = static_cast<CallExpr*>(list);
  if (!c->callee || c->callee->kind != NodeKind::NameExpr || c->args.size() != 1)
    return nullptr;
  const QualifiedName& name = static_cast<NameExpr*>(c->callee)->name;
  if (name.parts.size() != 1 || name.parts[0].hasTemplateArgs)
    return nullptr;
  return reflectionListNamed(symbols.name(name.parts[0].symbol)) ? c->args[0] : nullptr;
}

auto GlobalScope::Impl::Walker::alternativeNamed(ClassDecl* u, Expr* index) -> EnumeratorDecl*
{
  if (!index || index->kind != NodeKind::NameExpr || !u->tagEnum)
    return nullptr;
  auto* n = static_cast<NameExpr*>(index);
  if (n->name.parts.size() != 1 || n->name.parts[0].hasTemplateArgs)
    return nullptr;
  for (Decl* d : static_cast<EnumDecl*>(u->tagEnum)->enumerators)
    if (d->kind == NodeKind::EnumeratorDecl && static_cast<EnumeratorDecl*>(d)->name == n->name.parts[0].symbol)
      return static_cast<EnumeratorDecl*>(d);
  return nullptr;
}

auto GlobalScope::Impl::Walker::alternativeOf(const Ty* descriptor, size_t& index) -> ClassDecl*
{
  if (!descriptor || descriptor->kind != TyKind::Member || descriptor->args.empty())
    return nullptr;
  ClassDecl* u = typedUnionOf(descriptor->args[0]);
  for (size_t i = 0; u && i < u->alternatives.size(); ++i)
    if (u->alternatives[i] == descriptor->decl)
    {
      index = i;
      return u;
    }
  return nullptr;
}

GlobalScope::Impl::Walker::Walker(Impl& impl, ResolveStats& stats, const std::vector<Token>& tokens, std::string_view text) : impl(impl), types(impl.types), stats(stats), symbols(impl.symbols), tokens(tokens), text(text), scope(&impl.root), tokenScope(&tokens, text)
{
  outerOnStack = walkOnStack;
  walkOnStack = this;
}

auto GlobalScope::Impl::Walker::spelling(uint32_t token) const -> std::string_view
{
  const Token& t = tokens[std::min<size_t>(token, tokens.size() - 1)];
  return text.substr(t.offset, t.length);
}

auto GlobalScope::Impl::Walker::spelling(const LiteralExpr* l) const -> std::string_view
{
  if (!l->file || !l->file->tokens || l->token >= l->file->tokens->size())
    return spelling(l->token);
  const Token& t = (*l->file->tokens)[l->token];
  return l->file->text.substr(t.offset, t.length);
}

auto GlobalScope::Impl::Walker::countUnresolved(const QualifiedName& name, uint32_t token) -> void
{
  uint32_t first = name.parts[0].symbol;
  if (first == impl.symStd && name.parts.size() > 1)
  {
    ++stats.qualifiedUnresolvedStd;
    return;
  }
  uint32_t key = name.last().symbol;
  if (key == UINT32_MAX)
    return;
  if (name.parts.size() == 1 && isAllCaps(symbols.name(key)))
  {
    ++stats.unresolvedMacroLike;
    return;
  }
  ++stats.unresolvedSymbols[key];
  stats.unresolvedFirst.emplace(key, ResolveStats::Where{stats.fileIndex, token});
}

auto GlobalScope::Impl::Walker::checkNotLibrary(const QualifiedName& name, uint32_t token) -> void
{
  if (name.empty() || !file || probing || activeSubst)
    return;
  Lookup l = impl.lookupQualified(name, scope, &locals, 0);
  if (l.scope && l.scope->library && l.decl && l.decl->kind == NodeKind::NamespaceDecl)
  {
    std::string library(symbols.name(l.scope->name));
    impl.reportCheckerError(file, token, "'" + library + "' is a library: its names are written " + library + "::name, never brought in by a using-directive or a namespace alias (design.md 16)");
  }
}

auto GlobalScope::Impl::Walker::checkNotLibrary(const Type* type, uint32_t token) -> void
{
  if (type && type->kind == NodeKind::NamedType)
    checkNotLibrary(static_cast<const NamedType*>(type)->name, token);
}

auto GlobalScope::Impl::Walker::scopedEnumeratorNamed(uint32_t symbol) -> std::string
{
  // The scoped enums the scopes around declare, each scope's entries read under its shards' locks (an error's
  // message only: never on a lookup's path). The innermost scope that has one, every shard of it: a name's shard follows its
  // symbol's number, which follows the order the threads interned the names in.
  std::string found;
  for (Scope* s = scope; s && found.empty(); s = s->parent)
    for (uint32_t i = 0; i < s->shardCount; ++i)
    {
      std::lock_guard lock(s->shards[i].mutex);
      for (const auto& [entrySymbol, entries] : s->shards[i].map)
        for (const Entry& e : entries)
          if (e.decl && e.decl->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(e.decl)->isClass && e.decl->ownScope &&
              e.decl->ownScope->find(symbol) && (found.empty() || symbols.name(entrySymbol) < found)) // (the first by spelling)
            found = symbols.name(entrySymbol);
    }
  return found;
}

auto GlobalScope::Impl::Walker::suiteHelperNamed(uint32_t symbol, uint32_t suite) -> std::string
{
  // A suite is a namespace of a name no program writes, in the scopes around (an error's message only, as
  // scopedEnumeratorNamed: every shard, the first suite by spelling).
  static const std::string_view prefix = "__kpp_suite_";
  if (symbol == UINT32_MAX)
    return {};
  std::string found;
  auto declares = [&](const Entry& e)
  {
    Scope* own = e.decl && e.decl->kind == NodeKind::NamespaceDecl ? (e.scope ? e.scope : e.decl->ownScope) : nullptr;
    return own && own->find(symbol);
  };
  if (suite != UINT32_MAX)
  {
    uint32_t space = impl.symbols.intern(std::string(prefix) + std::string(symbols.name(suite)));
    for (Scope* s = scope; s && found.empty(); s = s->parent)
      if (const std::vector<Entry>* entries = s->find(space))
        if (std::any_of(entries->begin(), entries->end(), declares))
          found = symbols.name(suite);
  }
  else
    for (Scope* s = scope; s && found.empty(); s = s->parent)
      for (uint32_t i = 0; i < s->shardCount; ++i)
      {
        std::lock_guard lock(s->shards[i].mutex);
        for (const auto& [entrySymbol, entries] : s->shards[i].map)
          if (std::string_view spelled = symbols.name(entrySymbol); spelled.starts_with(prefix) && std::any_of(entries.begin(), entries.end(), declares) &&
                                                                    (found.empty() || spelled.substr(prefix.size()) < found))
            found = spelled.substr(prefix.size());
      }
  if (found.empty())
    return {};
  return std::string(symbols.name(symbol)) + " is a helper of suite " + found + ", seen only by its tests: write the test inside the suite";
}

auto GlobalScope::Impl::Walker::camelCaseNamed(Scope* in, std::string_view spelled) -> std::string
{
  // C++'s spelling of a name kpp's library writes in camel case: `to_string` is toString, `string_view` StringView.
  if (!in || spelled.empty() || spelled.front() == '_' || spelled.back() == '_' || spelled.find("__") != std::string_view::npos)
    return {};
  auto upper = [](char c) { return c >= 'a' && c <= 'z' ? char(c - 'a' + 'A') : c; };
  std::string lowerCamel;
  for (size_t i = 0; i < spelled.size(); ++i)
    if (spelled[i] != '_')
      lowerCamel += i && spelled[i - 1] == '_' ? upper(spelled[i]) : spelled[i];
  std::string upperCamel = lowerCamel;
  upperCamel[0] = upper(upperCamel[0]);
  for (const std::string& candidate : {lowerCamel, upperCamel})
    if (candidate != spelled && in->find(impl.symbols.intern(candidate)))
      return candidate;
  return {};
}

auto GlobalScope::Impl::Walker::reportUndeclared(const QualifiedName& name, uint32_t token, const NameExpr* at, bool dependentCall) -> void
{
  if (probing && undeclaredSink && !(at && at == undeclaredLater) && !name.parts.empty() && name.parts[0].symbol != UINT32_MAX)
  {
    undeclaredSink->push_back({name, token, dependentCall}); // (the walker that made the probe judges it)
    return;
  }
  if ((at && at == undeclaredLater) || !file || file->isImported || probing || name.parts.empty() || name.parts[0].symbol == UINT32_MAX)
    return;
  // `util::LIMIT` of an unscoped library util, whose names are bare (design.md 16).
  if (name.parts.size() > 1 && !name.global && !name.typeQualifier && impl.unscopedLibraries.count(name.parts[0].symbol) &&
      impl.lookupUnqualified(name.parts[0].symbol, scope, &locals, 0, true).found == Found::No)
  {
    std::string library(symbols.name(name.parts[0].symbol));
    std::string message = "'" + library + "' is an unscoped library: its names are written bare, never " + library + "::name (design.md 16)";
    if (activeSubst)
      reportInInstance(token, message);
    else if (!inGenericTemplate())
      impl.reportCheckerError(file, token, message);
    return;
  }
  // `super::f()` or `super(v)` in a class with no base, and none around it (the parser gives a class
  // with a base the member alias, design.md 23f).
  if (!name.global && !name.typeQualifier && name.parts[0].symbol == impl.symSuper &&
      impl.lookupUnqualified(impl.symSuper, scope, &locals, 0, name.parts.size() > 1).found == Found::No)
  {
    std::string message = "`super` names the first base of the class it is in, and this code is in no class with a base";
    if (activeSubst)
      reportInInstance(token, message);
    else if (!(inGenericTemplate() && (dependentCall || inClassWithParameterBase())))
      impl.reportCheckerError(file, token, message);
    return;
  }
  if (name.parts.size() > 1 && !name.typeQualifier)
  {
    // `filesystem::recursive_directory_iterator`: a name its namespace does not declare (G's stdlib
    // comparison, 2026-11-05: codegen's "a range of unknown type" was all that was said). Only a
    // qualifier that is a namespace: a class's members are for the member lookup (bases that depend
    // on a template, an instance's specialization) to judge.
    QualifiedName qualifier = name;
    qualifier.parts.count -= 1;
    Lookup q = lookupHere(qualifier);
    // (a qualifier that a using-declaration names: what it names, `Priority::Lowest` after `using Low::Priority;`, as
    // `Low::Priority::Lowest` is judged)
    if (q.decl && q.decl->kind == NodeKind::UsingNameDecl && !q.ambiguousWith)
      if (Decl* named = impl.throughUsing(q.decl, 0); named && named != q.decl && Impl::namesScope(named))
        q.decl = named;
    if (q.found != Found::No && q.injectedAlso && !name.parts[name.parts.size() - 2].hasTemplateArgs)
    {
      reportInjectedAmbiguity(q, name.parts[name.parts.size() - 2].symbol, token);
      return;
    }
    // A qualifier that is a class template's or an alias template's name without its arguments, outside the class
    // template's own code, where it names no class (lookupWritten): `Traits::range`. In its code, and in a class derived
    // from one of its instances, a class template's injected class name is the instance.
    bool classTemplate = q.decl && q.decl->kind == NodeKind::ClassDecl && !(q.decl->flags & DF_Specialization) && !(q.foundIn && q.foundIn->owner == q.decl) &&
                         !q.injectedOf && !Impl::inCodeOf(scope, q.scope);
    bool aliasTemplate = q.decl && q.decl->kind == NodeKind::UsingAliasDecl;
    if (q.found != Found::No && (classTemplate || aliasTemplate) && !q.ambiguousWith && !q.decl->templateParams.empty() &&
        !name.parts[name.parts.size() - 2].hasTemplateArgs)
    {
      if (replayingRequirements)
        return; // (`requires { Traits::range; }` is a requirement not met)
      std::string spelled(symbols.name(name.parts[name.parts.size() - 2].symbol));
      std::string message = spelled + (classTemplate ? " is a class template" : " is an alias template") + ": its member is named through an instance, " +
                            spelled + "<...>::" + std::string(symbols.name(name.parts[name.parts.size() - 1].symbol)) +
                            (classTemplate ? " (its name alone is the class only in its own code)" : "");
      if (activeSubst)
        reportInInstance(token, message);
      else
        impl.reportCheckerError(file, token, message);
      return;
    }
    if (q.found == Found::No && !name.global && !(inGenericTemplate() && !activeSubst))
    {
      // (A template's own walk leaves it to its instances: an enum's generated checkValid names std::toString, which a
      // --no-std build has not, and is never instantiated there.)
      // `Nope::A`, whose qualifier names nothing (kovarex, 2026-11-22: `case Type::Item:`, Type undeclared, said nothing
      // until codegen's "an unresolved name"): the shortest part of it that names nothing is what is not declared.
      QualifiedName prefix = name;
      for (prefix.parts.count = 1; prefix.parts.count < name.parts.size(); ++prefix.parts.count)
        if (lookupHere(prefix).found == Found::No)
          break;
      if (prefix.parts.count < name.parts.size())
      {
        if (prefix.parts.count == 1 && name.parts.size() == 2)
          if (std::string helper = suiteHelperNamed(name.parts[1].symbol, name.parts[0].symbol); !helper.empty())
          {
            reportCheck(token, helper);
            return;
          }
        reportUndeclared(prefix, token, nullptr, dependentCall);
        return;
      }
    }
    // A qualifier that is a class only declared, which no file defines (design.md 2): it has no member to name, as C++'s
    // incomplete type (until 2026-11-29 nothing was said of `Handle::open()` beside `struct Handle;`: Unreal's Core names
    // `ITargetPlatformManagerModule::Get()`, a class of another module).
    if (q.found != Found::No && q.decl && q.decl->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(q.decl)->isDefinition &&
        q.decl->templateParams.empty() && !q.ambiguousWith && !(inGenericTemplate() && !activeSubst) && !replayingRequirements)
      if (Entry e{q.decl, nullptr}; !impl.scopeOfEntry(e, 0))
      {
        reportCheck(token, types.toString(types.classType(q.decl, {}), &impl.symbols) + " is only declared (no definition in the program): it has no member '" +
                               std::string(symbols.name(name.parts[name.parts.size() - 1].symbol)) + "'");
        return;
      }
    // A qualifier that is a class template's instance, its arguments known (`Id<f32>::value` outside a template or in an
    // instance): that instance's member lookup judges, as a plain class's below, and says "Id<float> has no member 'missing'",
    // or that Id<float> is only declared when the primary has no definition and no specialization matches (until 2026-11-30
    // the first specialization's member, silently, then codegen's "an unresolved name" or a call's wrong arity).
    if (q.found != Found::No && q.decl && q.decl->kind == NodeKind::ClassDecl && !q.ambiguousWith && name.parts[name.parts.size() - 2].hasTemplateArgs &&
        !(inGenericTemplate() && !activeSubst) && !name.parts[name.parts.size() - 1].hasTemplateArgs)
    {
      // (A requirement's `X<T>::missing` is one not met, never an error.)
      if (replayingRequirements)
        return;
      NamedType written{};
      written.kind = NodeKind::NamedType;
      written.token = token;
      written.name = qualifier;
      const Ty* cls = typeOf(&written);
      cls = cls ? types.unqualified(types.stripRef(cls)) : nullptr;
      if (cls && cls->kind == TyKind::Class && cls->isKnown() && !types.isDependent(cls) && !Impl::mentionsUnknown(cls))
        (void)memberOf(cls, name.parts[name.parts.size() - 1].symbol, nullptr, token);
      return;
    }
    // A qualifier that is an enumeration declared here: its enumerators are all its names (no base, no specialization),
    // so one it does not have is not declared (2026-11-25: `case SignalIDBase::Type::VirtualSignal:` after the
    // enumerator's rename said nothing until codegen's "a case label that is not a constant").
    bool enumeration = q.found != Found::No && q.decl && q.decl->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(q.decl)->isDefinition &&
                       !q.ambiguousWith;
    // A qualifier that is a plain class, neither a template nor in one: the member lookup judges, through its bases, and
    // says "X has no member 'missing'" (2026-11-26: `take(&X::missing)` for a template's parameter said only codegen's
    // "template arguments could not be deduced", `auto p = &X::missing;` its "a local of unknown type").
    if (q.found != Found::No && q.decl && q.decl->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(q.decl)->isDefinition && !q.ambiguousWith &&
        !(inGenericTemplate() && !activeSubst) && !name.parts[name.parts.size() - 1].hasTemplateArgs)
    {
      // (A requirement's `X::missing` is one not met, never an error: `requires { SoundPriority::count; }` is false.)
      if (replayingRequirements)
        return;
      bool plain = true;
      for (Decl* d = q.decl; d && plain; d = d->parent)
        plain = d->templateParams.empty() && !(d->flags & DF_Specialization) &&
                (d->kind != NodeKind::ClassDecl || static_cast<ClassDecl*>(d)->instanceParams.empty());
      if (plain)
      {
        const Ty* cls = types.classType(q.decl, {});
        if (cls && cls->isKnown() && !types.isDependent(cls))
          (void)memberOf(cls, name.parts[name.parts.size() - 1].symbol, nullptr, token);
      }
      return;
    }
    if (!enumeration && (q.found == Found::No || !q.decl || q.decl->kind != NodeKind::NamespaceDecl || q.ambiguousWith))
      return;
    std::string spelledName;
    for (size_t i = 0; i < name.parts.size(); ++i)
      spelledName += (i ? "::" : name.global ? "::" : "") + std::string(name.parts[i].symbol == UINT32_MAX ? "?" : symbols.name(name.parts[i].symbol));
    std::string message = "'" + spelledName + "' is not declared";
    if (uint32_t last = name.parts[name.parts.size() - 1].symbol; !enumeration && last != UINT32_MAX)
      if (std::string camel = camelCaseNamed(q.scope ? q.scope : q.decl->ownScope, symbols.name(last)); !camel.empty())
        message += "; did you mean " + spelledName.substr(0, spelledName.size() - symbols.name(last).size()) + camel + "?";
    if (activeSubst)
      reportInInstance(token, message);
    else if (!(inGenericTemplate() && (dependentCall || inClassWithParameterBase())))
      impl.reportCheckerError(file, token, message);
    return;
  }
  if (name.parts.size() != 1)
    return; // (the C import's inline bodies name the C compiler's builtins: codegen's to judge, if emitted)
  // `decltype(object->AsShared())::Mode` in a template's own walk, the operand having no type there (a member of an object
  // whose type depends on the template's parameters): its instances judge the name, in the class the operand has there.
  // (Until 2026-12-01 "'Mode' is not declared", Unreal's TDelegate::CreateSP.)
  if (name.typeQualifier && inGenericTemplate() && !activeSubst)
    if (const Ty* q = typeOf(name.typeQualifier); !q || !q->isKnown() || types.isDependent(q))
      return;
  // What the code generator implements by name, macros of the C headers: va_start and its kin,
  // the SSE intrinsics and their _MM_ helpers, and GCC's atomic and overflow builtins, which clang declares itself
  // (gcc_atomics.hpp; one it does not implement is its error).
  std::string_view spelled = symbols.name(name.parts[0].symbol);
  if (spelled == "va_start" || spelled == "va_end" || spelled == "va_copy" || spelled == "va_arg" || spelled.starts_with("_mm_") ||
      spelled.starts_with("_MM_") || spelled.starts_with("__sync_") || spelled.starts_with("__atomic_") || gccOverflow(spelled) ||
      gccCpuid(spelled))
    return;
  std::string message = "'" + std::string(spelled) + "' is not declared";
  if (name.parts[0].symbol == impl.symThisType)
    message = "`This` names the class the code is in, and this code is in none";
  else if (Lookup again = impl.lookupUnqualified(name.parts[0].symbol, scope, &locals, 0); again.absent)
  {
    // A false `when` declaration's name (design.md 19), which stopped the lookup.
    std::string condition = conditionText(again.absent);
    message = "'" + std::string(spelled) + "' exists only when " + condition + " holds: use it inside `if constexpr (" + condition + ")` or a `when` on it";
  }
  else if (const ParsedFile* owner = impl.filePrivateTo(name.parts[0].symbol, file))
    message = "'" + std::string(spelled) + "' is private to " + owner->path;
  else if (std::string member = memberThroughBaseInstances(name.parts[0].symbol); !member.empty())
    message = member;
  else if (std::string helper = suiteHelperNamed(name.parts[0].symbol, UINT32_MAX); !helper.empty())
    message = helper;
  else
  {
    // A library's name first (`String(input)` is std::String, whatever enum has an enumerator String), else a scoped enumerator.
    bool suggested = false;
    for (Scope* library : impl.libraryScopes)
      if (library->find(name.parts[0].symbol))
      {
        message += "; did you mean " + std::string(symbols.name(library->name)) + "::" + std::string(spelled) + "?";
        suggested = true;
        break;
      }
    for (size_t i = 0; i < impl.libraryScopes.size() && !suggested; ++i)
      if (std::string camel = camelCaseNamed(impl.libraryScopes[i], spelled); !camel.empty())
      {
        message += "; did you mean " + std::string(symbols.name(impl.libraryScopes[i]->name)) + "::" + camel + "?";
        suggested = true;
      }
    if (!suggested)
      if (std::string scoped = scopedEnumeratorNamed(name.parts[0].symbol); !scoped.empty())
        message += " (an enumerator of a scoped enum is named through its enum, in a case label too): write `" + scoped + "::" + std::string(spelled) +
                   "`, not `" + std::string(spelled) + "`";
  }
  if (activeSubst)
  {
    reportInInstance(token, message);
    return;
  }
  if (inGenericTemplate() && (dependentCall || inClassWithParameterBase()))
    return;
  impl.reportCheckerError(file, token, message);
}

// `check(a, b)` in a test is the statement (design.md 8.7), never a call of a `check` that a call
// there would find: read as a check and a message, the call would be a silent wrong answer. A call
// finds a name in the scopes around it, in an instance's dependent bases (which only the instance
// knows) and in the namespaces of its arguments.
auto GlobalScope::Impl::Walker::checkTestStatementName(const AssertStmt* a) -> void
{
  if (!a->testKind || !file || file->isImported || probing)
    return;
  const char* name = a->testKind == 1 ? "check" : a->testKind == 2 ? "require" : "fail";
  uint32_t symbol = impl.symbols.intern(name);
  Lookup found = impl.lookupUnqualified(symbol, scope, &locals, 0);
  if (found.found == Found::No && activeSubst && thisType && thisType->kind == TyKind::Pointer)
    impl.lookupThroughBaseInstances(types.unqualified(thisType->inner), symbol, found, 0);
  if (found.found == Found::No)
  {
    // The statement's arguments: cond, or `cond || __kppMessage(arguments...)`; fail's message alone.
    std::vector<const Expr*> arguments;
    auto addMessage = [&](const Expr* e)
    {
      if (e && e->kind == NodeKind::CallExpr)
        for (const Expr* argument : static_cast<const CallExpr*>(e)->args)
          arguments.push_back(argument);
    };
    if (a->testKind == 3)
      addMessage(a->cond);
    else if (a->cond->kind == NodeKind::BinaryExpr && P(static_cast<const BinaryExpr*>(a->cond)->op) == P::OrOr)
    {
      arguments.push_back(static_cast<const BinaryExpr*>(a->cond)->lhs);
      addMessage(static_cast<const BinaryExpr*>(a->cond)->rhs);
    }
    else
      arguments.push_back(a->cond);
    std::vector<Scope*> namespaces;
    for (const Expr* argument : arguments)
      if (argument && argument->ty && argument->ty->isKnown() && !types.isDependent(argument->ty))
        impl.associatedNamespaces(types.unqualified(types.stripRef(argument->ty)), namespaces);
    for (Scope* in : namespaces)
      if (found.found == Found::No)
        impl.lookupInScope(in, symbol, found, 0);
  }
  if (found.found == Found::No)
    return;
  std::string message = "'" + std::string(name) + "' in a test is the statement, and a declaration of that name is visible here: rename the declaration (design.md 8.7)";
  if (activeSubst)
    reportInInstance(a->token, message);
  else
    impl.reportCheckerError(file, a->token, message);
}

auto GlobalScope::Impl::Walker::reportInInstance(uint32_t token, std::string message) -> void
{
  // (a constructor's member initializers are its instance's as its body is: until 2026-12-01 none was reported, `: held(x)`
  // of a `T held` that two constructors take equally well, or `: small{y}` narrowing, ran silently)
  FunctionDecl* owner = bodyOf ? bodyOf : initializedBy;
  if ((!owner && !usedMemberInitializer && !lambdaCopy && !defaultArgumentOf) || undecidedBranches > 0)
    return;
  // (not where the instance was asked for: the first request to claim it, which varies with the
  // threads' order, and the error is to be the same at every thread count)
  std::string instance = instanceDescription();
  if (!instance.empty())
    message += " (in " + instance + ")";
  if (defaultArgumentOf)
  {
    // (an instance's default argument: until 2026-12-01 its walk had no owner, its errors going nowhere, and `T u = 5` with
    // T = Number ran Number(i64) silently)
    std::lock_guard lock(impl.checkerErrorsMutex);
    impl.instanceDefaultErrors[defaultArgumentOf].push_back(CheckerError{file, token, message});
    return;
  }
  if (!owner && !lambdaCopy)
  {
    impl.reportCheckerError(file, token, message); // (a default member initializer's, walked where code generation uses it)
    return;
  }
  std::lock_guard lock(impl.checkerErrorsMutex);
  if (!owner)
    impl.instanceLambdaErrors[lambdaCopy].push_back(CheckerError{file, token, message}); // (a generic lambda's for a call)
  else
    impl.instanceNameErrors[owner].push_back(CheckerError{file, token, message});
}

auto GlobalScope::Impl::Walker::constAsker() const -> ConstAsker
{
  for (const Walker* w = this; w; w = w->outerOnStack)
  {
    if (w->probing)
      continue;
    if (w->undecidedBranches > 0)
      return {};
    if (!w->activeSubst || w->plainElementWalks > 0 || w->usedMemberInitializer)
      return {nullptr, true};
    if (w->defaultArgumentOf)
      return {w->defaultArgumentOf, false};
    if (const FunctionDecl* owner = w->bodyOf ? w->bodyOf : w->initializedBy)
      return {owner, false};
    if (w->lambdaCopy)
      return {w->lambdaCopy, false};
  }
  return {nullptr, true};
}

auto GlobalScope::Impl::Walker::reportWarning(uint32_t token, const std::string& message) -> void
{
  if (undecidedBranches > 0)
    return;
  if (FunctionDecl* owner = bodyOf ? bodyOf : initializedBy; activeSubst && owner)
  {
    std::lock_guard lock(impl.checkerErrorsMutex);
    impl.instanceWarnings[owner].push_back(CheckerError{file, token, message});
    return;
  }
  impl.reportCheckerWarning(file, token, message);
}

auto GlobalScope::Impl::Walker::declaredNoReturn(FunctionDecl* g) -> bool
{
  if (!g)
    return false;
  if (g->attributes & ATTR_NoReturn)
    return true;
  if (FunctionDecl* d = impl.declarationOfDefinition(g)) // (an out-of-line member's: its declaration in the class says it)
    return (d->attributes & ATTR_NoReturn) != 0;
  // A free function's other declaration (`[[noreturn]] void fatal(const char* why);` and its definition below; in a file
  // with private names, beyond them too: forEachDeclarationAt, until 2026-12-01 not there, and such a definition that
  // could return was no error).
  if (g->name.parts.size() != 1 || g->name.last().special || g->name.last().symbol == UINT32_MAX)
    return false;
  bool noReturn = false;
  impl.forEachDeclarationAt(impl.lexicalScopeOf(g), g->name.last().symbol, [&](Decl* d)
  {
    noReturn = noReturn || (d && d != g && d->kind == NodeKind::FunctionDecl && (d->attributes & ATTR_NoReturn) &&
                            impl.sameFunction(g, static_cast<FunctionDecl*>(d)));
  });
  return noReturn;
}

auto GlobalScope::Impl::Walker::statementBreaks(Stmt* s) -> bool
{
  if (!s)
    return false;
  switch (s->kind)
  {
    case NodeKind::BreakStmt: return true;
    case NodeKind::BlockStmt:
      for (Stmt* c : static_cast<BlockStmt*>(s)->stmts)
        if (statementBreaks(c))
          return true;
      return false;
    case NodeKind::IfStmt:
      // An else-if chain's links in turn, not by a recursion per link (a chain of 100,000 links is no nesting).
      for (auto* i = static_cast<IfStmt*>(s);; i = static_cast<IfStmt*>(i->else_))
      {
        if (statementBreaks(i->then))
          return true;
        if (!i->else_ || i->else_->kind != NodeKind::IfStmt)
          return statementBreaks(i->else_);
      }
    case NodeKind::TryStmt:
      if (statementBreaks(static_cast<TryStmt*>(s)->body))
        return true;
      for (const TryStmt::Handler& h : static_cast<TryStmt*>(s)->handlers)
        if (statementBreaks(h.body))
          return true;
      return false;
    default: return false; // (a loop's or a switch's breaks are its own)
  }
}

auto GlobalScope::Impl::Walker::statementEnds(Stmt* s, EndFlow& flow) -> bool
{
  if (!s)
    return false;
  auto strip = [](Expr* e)
  {
    while (e && e->kind == NodeKind::ParenExpr)
      e = static_cast<ParenExpr*>(e)->inner;
    return e;
  };
  // `while (true)`, `while (1)`, `for (;;)`.
  auto alwaysTrue = [&](Node* c)
  {
    if (!c)
      return true;
    Expr* e = uint8_t(c->kind) >= uint8_t(NodeKind::NameExpr) ? strip(static_cast<Expr*>(c)) : nullptr;
    return e && e->kind == NodeKind::LiteralExpr &&
           (static_cast<LiteralExpr*>(e)->keyword == Kw::true_ ||
            (static_cast<LiteralExpr*>(e)->literalKind == TokenKind::Number && spelling(static_cast<LiteralExpr*>(e)) == "1"));
  };
  switch (s->kind)
  {
    case NodeKind::ReturnStmt: return true;
    case NodeKind::ExprStmt:
    {
      Expr* e = strip(static_cast<ExprStmt*>(s)->expr);
      if (e && e->kind == NodeKind::ThrowExpr)
        return true;
      if (!e || e->kind != NodeKind::CallExpr)
        return false;
      Expr* callee = strip(static_cast<CallExpr*>(e)->callee);
      Decl* g = callee && callee->kind == NodeKind::NameExpr     ? static_cast<NameExpr*>(callee)->resolved
                : callee && callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(callee)->resolved
                                                                 : nullptr;
      return g && g->kind == NodeKind::FunctionDecl && declaredNoReturn(static_cast<FunctionDecl*>(g));
    }
    case NodeKind::BlockStmt:
      for (Stmt* c : static_cast<BlockStmt*>(s)->stmts)
        if (statementEnds(c, flow))
          return true;
      return false;
    case NodeKind::IfStmt:
    {
      // A decided if constexpr ends where its branch does; another if where both of its branches do. An
      // else-if chain's links are followed in turn, not by a recursion per link (a chain of 100,000 links is
      // no nesting). An undecided if constexpr that does not end leaves the question to the instances
      // (a template's own walk), and so does one whose answer is a later link's.
      bool undecidedOnTheWay = false;
      for (auto* i = static_cast<IfStmt*>(s);;)
      {
        Stmt* next = nullptr;
        if (i->isConstexpr && i->constexprKnown == 1)
          next = i->then;
        else if (i->isConstexpr && i->constexprKnown == 0)
          next = i->else_;
        else
        {
          if (!i->else_ || !statementEnds(i->then, flow))
          {
            if (i->isConstexpr || undecidedOnTheWay)
              flow.undecided = true;
            return false;
          }
          undecidedOnTheWay = undecidedOnTheWay || i->isConstexpr;
          next = i->else_;
        }
        if (next && next->kind == NodeKind::IfStmt)
        {
          i = static_cast<IfStmt*>(next);
          continue;
        }
        bool ends = statementEnds(next, flow);
        if (!ends && undecidedOnTheWay)
          flow.undecided = true;
        return ends;
      }
    }
    case NodeKind::WhileStmt: return alwaysTrue(static_cast<WhileStmt*>(s)->cond) && !statementBreaks(static_cast<WhileStmt*>(s)->body);
    case NodeKind::ForStmt: return alwaysTrue(static_cast<ForStmt*>(s)->cond) && !statementBreaks(static_cast<ForStmt*>(s)->body);
    case NodeKind::DoStmt:
      return !statementBreaks(static_cast<DoStmt*>(s)->body) &&
             (statementEnds(static_cast<DoStmt*>(s)->body, flow) || alwaysTrue(static_cast<DoStmt*>(s)->cond));
    case NodeKind::TryStmt:
    {
      auto* t = static_cast<TryStmt*>(s);
      if (!statementEnds(t->body, flow))
        return false;
      for (const TryStmt::Handler& h : t->handlers)
        if (!statementEnds(h.body, flow))
          return false;
      return true;
    }
    case NodeKind::ForConstexprStmt:
    {
      // Its elements' bodies run in turn: one that ends ends it (`T& get() { for constexpr (auto a : alternatives(U))
      // if constexpr (isSame<a.type, T>) return this[a]; }`, a typed union's). Not expanded yet: its instances say.
      auto* fc = static_cast<ForConstexprStmt*>(s);
      if (fc->elementBodies.empty())
      {
        flow.undecided = true;
        return false;
      }
      for (Stmt* b : fc->elementBodies)
        if (!statementBreaks(b) && statementEnds(b, flow))
          return true;
      return false;
    }
    case NodeKind::SwitchStmt:
    {
      // Every case's statements end (kpp has no fallthrough: one that does not leaves the switch), and a default or
      // every enumerator of the enum it switches on is named (an enumerator naming another, `Last = Blue`, by that one),
      // whatever else is named: a constant of the enum that is no enumerator (thread B, 2026-11-11: `static constexpr
      // Dir None = Dir(16);` beside the four directions), a range (what it spans is not counted).
      auto* w = static_cast<SwitchStmt*>(s);
      if (!w->body || w->body->kind != NodeKind::BlockStmt)
        return false;
      bool hasDefault = false, inGroup = false, statements = false, groupEnds = false, fallsThrough = false;
      std::unordered_set<Decl*> named;
      bool undeclaredLabel = false; // (a label naming nothing: its error is said, and no second one that the end is reached)
      auto name = [&](Expr* v)
      {
        v = strip(v);
        if (v && v->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(v)->resolved)
          undeclaredLabel = true;
        if (v && v->kind == NodeKind::NameExpr && static_cast<NameExpr*>(v)->resolved && static_cast<NameExpr*>(v)->resolved->kind == NodeKind::EnumeratorDecl)
          named.insert(static_cast<NameExpr*>(v)->resolved);
      };
      // `switch (u.tag()) { for constexpr (auto a : alternatives(U)) case a.tag: S }`, the switch the parser writes for a
      // `u[]` (design.md 8.5): a case per alternative, ending where every alternative's S ends. In a debugValue each
      // element has its own copy of `case a.tag: S`; elsewhere the one body, walked per alternative, says it: a return or
      // a throw ends it in every alternative, an S that ends in none (`this[].f();`, coordinator 2026-11-23: no error
      // was given) ends it in none. One that ends by a call ([[noreturn]] in the alternative walked last) is not judged:
      // each alternative's callee may differ. `switch (value) { for constexpr (auto e : enumerators(E)) case e.value: S }`
      // over a kpp enum likewise names every value (design.md 8.3), and any other value aborts there, as in any switch on it.
      auto kppEnumSwitched = [&]() {
        Expr* ce = w->cond && uint8_t(w->cond->kind) >= uint8_t(NodeKind::NameExpr) ? strip(static_cast<Expr*>(w->cond)) : nullptr;
        const Ty* ct = ce && ce->ty && ce->ty->isKnown() ? types.unqualified(types.stripRef(ce->ty)) : nullptr;
        Decl* def = ct && ct->kind == TyKind::Enum ? ct->decl : nullptr;
        return def && def->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(def)->isKpp;
      };
      if (static_cast<BlockStmt*>(w->body)->stmts.size() == 1 && static_cast<BlockStmt*>(w->body)->stmts[0]->kind == NodeKind::ForConstexprStmt)
        if (auto* fc = static_cast<ForConstexprStmt*>(static_cast<BlockStmt*>(w->body)->stmts[0]); reflectionSubject(fc->list) &&
            (symbols.name(static_cast<NameExpr*>(static_cast<CallExpr*>(fc->list)->callee)->name.last().symbol) == "alternatives" ||
             (symbols.name(static_cast<NameExpr*>(static_cast<CallExpr*>(fc->list)->callee)->name.last().symbol) == "enumerators" && kppEnumSwitched())))
        {
          auto caseStatement = [](Stmt* b) -> Stmt* {
            return b && b->kind == NodeKind::BlockStmt && static_cast<BlockStmt*>(b)->stmts.size() == 2 && static_cast<BlockStmt*>(b)->stmts[0]->kind == NodeKind::CaseStmt
                     ? static_cast<BlockStmt*>(b)->stmts[1]
                     : nullptr;
          };
          if (fc->elementBodies.empty())
          {
            Stmt* each = caseStatement(fc->body);
            if (!each || statementBreaks(each))
              return false;
            EndFlow own;
            if (!statementEnds(each, own))
            {
              flow.undecided = flow.undecided || own.undecided;
              return false;
            }
            Expr* e = each->kind == NodeKind::ExprStmt ? strip(static_cast<ExprStmt*>(each)->expr) : nullptr;
            if (e && e->kind == NodeKind::CallExpr)
            {
              flow.undecided = true;
              return false;
            }
            return true;
          }
          for (Stmt* b : fc->elementBodies)
          {
            Stmt* each = caseStatement(b);
            if (!each || statementBreaks(each) || !statementEnds(each, flow))
              return false;
          }
          return true;
        }
      for (Stmt* c : static_cast<BlockStmt*>(w->body)->stmts)
      {
        if (c->kind == NodeKind::CaseStmt || c->kind == NodeKind::DefaultStmt)
        {
          if (inGroup && statements && !groupEnds && !fallsThrough) // (`fallthrough;`: the next case's statements decide)
            return false;
          fallsThrough = false;
          if (c->kind == NodeKind::DefaultStmt)
            hasDefault = true;
          else
          {
            auto* k = static_cast<CaseStmt*>(c);
            if (!k->rangeEnd)
              name(k->value);
            for (Expr* v : k->moreValues)
              name(v);
          }
          inGroup = true;
          statements = false;
          groupEnds = false;
          continue;
        }
        if (statementBreaks(c))
          return false;
        statements = true;
        groupEnds = groupEnds || statementEnds(c, flow);
        fallsThrough = c->kind == NodeKind::FallthroughStmt && !groupEnds;
      }
      if (!inGroup || !statements || !groupEnds)
        return false;
      if (hasDefault)
        return true;
      Node* cond = w->cond;
      Expr* ce = cond && uint8_t(cond->kind) >= uint8_t(NodeKind::NameExpr) ? strip(static_cast<Expr*>(cond)) : nullptr;
      const Ty* ct = ce && ce->ty && ce->ty->isKnown() ? types.unqualified(types.stripRef(ce->ty)) : nullptr;
      Decl* switched = ct && ct->kind == TyKind::Enum ? ct->decl : nullptr;
      if (ct && ct->kind == TyKind::Class)
        if (ClassDecl* u = impl.classDefinition(ct); u && u->isTypedUnion)
          switched = u->tagEnum; // (a typed union's switch names its alternatives: its tag's enumerators)
      if (!switched || switched->kind != NodeKind::EnumDecl || static_cast<EnumDecl*>(switched)->enumerators.empty())
        return false;
      if (undeclaredLabel)
        return true;
      // A label of another enum where checkCaseTypes says so: that error alone.
      auto scoped = [](Decl* d) { return d && d->kind == NodeKind::EnumDecl && (static_cast<EnumDecl*>(d)->isClass || static_cast<EnumDecl*>(d)->isKpp); };
      for (Decl* d : named)
        if (d->parent && d->parent != switched && d->parent->kind == NodeKind::EnumDecl && (scoped(switched) || scoped(d->parent)))
          return true;
      for (Decl* d : static_cast<EnumDecl*>(switched)->enumerators)
      {
        if (d->kind != NodeKind::EnumeratorDecl || named.count(d))
          continue;
        Expr* alias = strip(static_cast<EnumeratorDecl*>(d)->value);
        if (alias && alias->kind == NodeKind::NameExpr && named.count(static_cast<NameExpr*>(alias)->resolved))
          continue;
        return false;
      }
      return true;
    }
    default: return false;
  }
}

auto GlobalScope::Impl::Walker::checkFunctionEnd(FunctionDecl* f, bool autoReturn, const Ty* deduced) -> void
{
  if (!f->body || probing || retypingElements || !file || file->isImported || (f->flags & (DF_Constructor | DF_Destructor)))
    return;
  bool noReturn = declaredNoReturn(f);
  const Ty* result = nullptr;
  if (autoReturn)
    result = deduced;
  else if (const Ty* ft = impl.declaredTypeOf(f, activeSubst, 0); ft && ft->kind == TyKind::Function)
    result = ft->inner;
  bool valued = result && result->kind != TyKind::Void;
  if (valued && (!result->isKnown() || types.isDependent(result) || impl.containsAuto(result)))
    valued = false; // (a template's own walk: its instances say)
  // (a --tests build's main is __kpp_program_main)
  bool isMain = f->name.parts.size() == 1 && !f->name.last().special && f->name.last().symbol != UINT32_MAX &&
                (symbols.name(f->name.last().symbol) == "main" || symbols.name(f->name.last().symbol) == "__kpp_program_main") &&
                (!f->parent || f->parent->kind == NodeKind::NamespaceDecl);
  if ((!valued || isMain) && !noReturn)
    return; // (main's end returns 0, as C++'s does)
  // A goto, a label or asm: not judged (their paths are not the statements').
  bool jumps = false;
  std::function<void(Stmt*)> scan = [&](Stmt* s)
  {
    if (!s || jumps)
      return;
    switch (s->kind)
    {
      case NodeKind::GotoStmt: case NodeKind::LabelStmt: case NodeKind::AsmStmt: jumps = true; return;
      case NodeKind::BlockStmt:
        for (Stmt* c : static_cast<BlockStmt*>(s)->stmts)
          scan(c);
        return;
      case NodeKind::IfStmt:
        for (auto* i = static_cast<IfStmt*>(s);; i = static_cast<IfStmt*>(i->else_)) // (an else-if chain's links in turn)
        {
          scan(i->then);
          if (!i->else_ || i->else_->kind != NodeKind::IfStmt)
            return scan(i->else_);
        }
      case NodeKind::WhileStmt: scan(static_cast<WhileStmt*>(s)->body); return;
      case NodeKind::DoStmt: scan(static_cast<DoStmt*>(s)->body); return;
      case NodeKind::ForStmt: scan(static_cast<ForStmt*>(s)->body); return;
      case NodeKind::RangeForStmt: scan(static_cast<RangeForStmt*>(s)->body); return;
      case NodeKind::SwitchStmt: scan(static_cast<SwitchStmt*>(s)->body); return;
      case NodeKind::TryStmt:
        scan(static_cast<TryStmt*>(s)->body);
        for (const TryStmt::Handler& h : static_cast<TryStmt*>(s)->handlers)
          scan(h.body);
        return;
      default: return;
    }
  };
  scan(f->body);
  if (jumps)
    return;
  std::string name = impl.namePartText(f->name.last());
  uint32_t end = f->body->kind == NodeKind::BlockStmt && static_cast<BlockStmt*>(f->body)->endToken ? static_cast<BlockStmt*>(f->body)->endToken : f->token;
  EndFlow flow;
  bool ends = statementEnds(f->body, flow);
  if (noReturn)
  {
    // (its returns, none of a lambda's or a local class's: statements only)
    std::function<void(Stmt*)> returns = [&](Stmt* s)
    {
      if (!s)
        return;
      switch (s->kind)
      {
        case NodeKind::ReturnStmt: reportHere(s->token, name + " is [[noreturn]] and returns here: throw, or call a [[noreturn]] function, instead"); return;
        case NodeKind::BlockStmt:
          for (Stmt* c : static_cast<BlockStmt*>(s)->stmts)
            returns(c);
          return;
        case NodeKind::IfStmt:
          for (auto* i = static_cast<IfStmt*>(s);; i = static_cast<IfStmt*>(i->else_)) // (an else-if chain's links in turn)
          {
            returns(i->then);
            if (!i->else_ || i->else_->kind != NodeKind::IfStmt)
              return returns(i->else_);
          }
        case NodeKind::WhileStmt: returns(static_cast<WhileStmt*>(s)->body); return;
        case NodeKind::DoStmt: returns(static_cast<DoStmt*>(s)->body); return;
        case NodeKind::ForStmt: returns(static_cast<ForStmt*>(s)->body); return;
        case NodeKind::RangeForStmt: returns(static_cast<RangeForStmt*>(s)->body); return;
        case NodeKind::SwitchStmt: returns(static_cast<SwitchStmt*>(s)->body); return;
        case NodeKind::TryStmt:
          returns(static_cast<TryStmt*>(s)->body);
          for (const TryStmt::Handler& h : static_cast<TryStmt*>(s)->handlers)
            returns(h.body);
          return;
        default: return;
      }
    };
    returns(f->body);
    if (!ends && !flow.undecided)
      reportHere(end, name + " is [[noreturn]] and can reach its end: end it with a throw or a call of a [[noreturn]] function");
    return;
  }
  if (ends || flow.undecided)
    return;
  reportHere(end, "control can reach the end of " + name + ", which returns " + types.toString(result, &symbols) +
                    ": return a value there, or end that path with a throw or a call of a [[noreturn]] function");
}

auto GlobalScope::Impl::Walker::recordFieldNames(Decl* unit, Node* code) -> void
{
  if (!unusedFieldChecksOn() || !unit || !code || probing || activeSubst || retypingElements || !file || file->isImported)
    return;
  // The classes whose private members code may name: unit's, those enclosing it, and through a local class the class of
  // the member function it is in.
  std::vector<ClassDecl*> classes;
  for (Decl* d = impl.owningClassOf(unit); d && d->kind == NodeKind::ClassDecl && classes.size() < 16;)
  {
    classes.push_back(static_cast<ClassDecl*>(d));
    Decl* p = d->parent;
    d = !p ? nullptr : p->kind == NodeKind::ClassDecl ? p : p->kind == NodeKind::FunctionDecl ? impl.owningClassOf(p) : nullptr;
  }
  // Every data member's name, whatever its access (one made private later needs no walk again to have its names): read
  // from the member list as it is, unrecorded, so that a data member added is no change the walk read (an edit of the
  // class's layout stays incremental); a walk that names a new member looked its name up, and is walked again.
  std::unordered_map<uint32_t, std::vector<const Decl*>> bySymbol; // a data member's name -> the classes with one of that name
  for (ClassDecl* c : classes)
    for (Decl* m : c->members)
      if (m && m->kind == NodeKind::VariableDecl && !(m->flags & DF_Typedef))
        if (const QualifiedName& n = static_cast<VariableDecl*>(m)->name; n.parts.size() == 1 && n.parts[0].symbol != UINT32_MAX)
          bySymbol[n.parts[0].symbol].push_back(c);
  std::vector<std::pair<const Decl*, uint32_t>> named;
  if (!bySymbol.empty())
    forEachNode(code, [&](Node* x)
    {
      const QualifiedName* q = x->kind == NodeKind::MemberExpr ? &static_cast<MemberExpr*>(x)->member
                             : x->kind == NodeKind::NameExpr   ? &static_cast<NameExpr*>(x)->name
                             : x->kind == NodeKind::NamedType  ? &static_cast<NamedType*>(x)->name
                                                               : nullptr;
      if (q && !q->empty())
        if (auto it = bySymbol.find(q->last().symbol); it != bySymbol.end())
          for (const Decl* c : it->second)
            named.push_back({c, q->last().symbol});
    });
  std::sort(named.begin(), named.end());
  named.erase(std::unique(named.begin(), named.end()), named.end());
  impl.noteFieldNames(unit, std::move(named));
}

auto GlobalScope::Impl::Walker::checkUnusedNames(FunctionDecl* f) -> void
{
  // kovarex, 2026-11-11 (thread D's survey of missing checks, item 1): a local nothing uses, a local only ever
  // assigned, a parameter nothing uses and a lambda's capture nothing uses are errors; `(void)x;` (a use) or
  // [[maybe_unused]] keeps one. Once, in the walk as written: a template's own walk, whose names its instances
  // share. Not a parameter of an empty body, nor of a virtual function or one that overrides, whose signature is
  // another's. A class object whose making or ending does something (a lock, a timer) is used by being there, as
  // C++ compilers take it, and so is a reference that keeps a temporary alive. On by default since 2026-11-16 (the
  // game's kpp branch free of them).
  if (!unusedChecksOn() || !f || !f->body || probing || activeSubst || retypingElements || !file || file->isImported)
    return;
  // (reported in a template's own walk too, where reportHere leaves errors to the instances: once for all of them)
  auto report = [&](uint32_t token, const std::string& message) { impl.reportCheckerError(file, token, message); };
  struct Uses
  {
    uint32_t reads = 0, writes = 0;
  };
  std::unordered_map<const Decl*, Uses> uses;
  std::vector<VariableDecl*> locals;
  std::vector<LambdaExpr*> lambdas;
  std::unordered_set<const Node*> written;   // a statement's assignment's left side, or its ++'s or --'s operand: set, not read
  std::unordered_set<const Decl*> condition; // `if (auto p = find())`: its value is the condition's
  std::unordered_set<uint32_t> namedAsType;  // a bare name the parser read as a type, a template's argument (`Sequence<count>`)
  std::unordered_set<const Node*> discarded; // an if constexpr's branch the walk dropped: nothing in it was resolved
  auto strip = [](Expr* e)
  {
    while (e && e->kind == NodeKind::ParenExpr)
      e = static_cast<ParenExpr*>(e)->inner;
    return e;
  };
  auto conditionOf = [&](Node* c)
  {
    if (c && c->kind == NodeKind::DeclStmt)
      for (Decl* d : static_cast<DeclStmt*>(c)->decls)
        condition.insert(d);
  };
  // A statement that only sets a name: `x = e;`, `x += e;`, `++x;`, `x--;`, a for's step, either side of a comma
  // there. A value used (`a[i++]`, `if (n-- == 0)`, `y = (x = e)`) reads the name.
  std::function<void(Expr*)> statementWrites = [&](Expr* e)
  {
    e = strip(e);
    if (!e)
      return;
    if (e->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(e)->isKeyword)
    {
      auto* b = static_cast<BinaryExpr*>(e);
      if (P(b->op) == P::Comma)
      {
        statementWrites(b->lhs);
        statementWrites(b->rhs);
      }
      else if (isAssignmentOp(P(b->op)))
        if (Expr* l = strip(b->lhs); l && l->kind == NodeKind::NameExpr)
          written.insert(l);
    }
    else if (e->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(e)->isKeyword &&
             (P(static_cast<UnaryExpr*>(e)->op) == P::PlusPlus || P(static_cast<UnaryExpr*>(e)->op) == P::MinusMinus))
      if (Expr* o = strip(static_cast<UnaryExpr*>(e)->operand); o && o->kind == NodeKind::NameExpr)
        written.insert(o);
  };
  std::vector<Node*> nested; // a local class (its members' bodies are walked as functions of their own)
  auto ownBody = [&](Node* n)
  {
    return discarded.count(n) || (n != f && (n->kind == NodeKind::ClassDecl || n->kind == NodeKind::FunctionDecl));
  };
  forEachNodeExcept(f, [&](Node* n)
  {
    if (discarded.count(n))
      return;
    if (n != f && (n->kind == NodeKind::ClassDecl || n->kind == NodeKind::FunctionDecl))
    {
      nested.push_back(n);
      return;
    }
    switch (n->kind)
    {
      case NodeKind::DeclStmt:
        for (Decl* d : static_cast<DeclStmt*>(n)->decls)
          if (d && d->kind == NodeKind::VariableDecl)
            locals.push_back(static_cast<VariableDecl*>(d));
        break;
      case NodeKind::IfStmt:
      {
        auto* i = static_cast<IfStmt*>(n);
        conditionOf(i->cond);
        if (i->isConstexpr && i->constexprKnown >= 0)
          discarded.insert(i->constexprKnown ? static_cast<Node*>(i->else_) : static_cast<Node*>(i->then));
        break;
      }
      case NodeKind::ExprStmt: statementWrites(static_cast<ExprStmt*>(n)->expr); break;
      case NodeKind::WhileStmt: conditionOf(static_cast<WhileStmt*>(n)->cond); break;
      case NodeKind::SwitchStmt: conditionOf(static_cast<SwitchStmt*>(n)->cond); break;
      case NodeKind::ForStmt:
        conditionOf(static_cast<ForStmt*>(n)->cond);
        statementWrites(static_cast<ForStmt*>(n)->step);
        break;
      case NodeKind::NamedType:
        if (const QualifiedName& q = static_cast<NamedType*>(n)->name; q.parts.size() == 1 && !q.global)
          namedAsType.insert(q.parts[0].symbol);
        break;
      case NodeKind::LambdaExpr: lambdas.push_back(static_cast<LambdaExpr*>(n)); break;
      case NodeKind::NameExpr:
        if (Decl* d = static_cast<NameExpr*>(n)->resolved)
          ++(written.count(n) ? uses[d].writes : uses[d].reads);
        else if (const QualifiedName& q = static_cast<NameExpr*>(n)->name; q.parts.size() == 1 && !q.global)
          namedAsType.insert(q.parts[0].symbol); // (unresolved here, a decltype qualifier's `decltype(s)::g()`: what it spells)
        break;
      default:
        break;
    }
  }, ownBody);
  // What an if constexpr's dropped branch names is a use too, by its spelling (the walk resolved nothing there): a
  // local only another configuration reads (`if constexpr (config::debug) log(verbose);`), as C++ counts it.
  for (const Node* n : discarded)
    if (n)
      forEachNode(const_cast<Node*>(n), [&](Node* m)
      {
        const QualifiedName* q = m->kind == NodeKind::NameExpr    ? &static_cast<NameExpr*>(m)->name
                                 : m->kind == NodeKind::NamedType ? &static_cast<NamedType*>(m)->name
                                                                  : nullptr;
        if (q && q->parts.size() == 1 && !q->global)
          namedAsType.insert(q->parts[0].symbol);
      });
  // What a local class's member functions name is a use of the function's locals (`constexpr int k = 4; class Local {
  // int get() { return k; } };`): read, wherever it stands there.
  for (Node* n : nested)
    forEachNode(n, [&](Node* m)
    {
      if (m->kind == NodeKind::NameExpr)
      {
        if (Decl* d = static_cast<NameExpr*>(m)->resolved)
          ++uses[d].reads;
        else if (const QualifiedName& q = static_cast<NameExpr*>(m)->name; q.parts.size() == 1 && !q.global)
          namedAsType.insert(q.parts[0].symbol);
      }
      else if (m->kind == NodeKind::NamedType)
        if (const QualifiedName& q = static_cast<NamedType*>(m)->name; q.parts.size() == 1 && !q.global)
          namedAsType.insert(q.parts[0].symbol);
    });
  // Whether making or ending an object of type t does nothing a program sees: no class with a constructor or a
  // destructor of its own (nor a base or member with one), no reference to a class (it may keep a temporary alive).
  std::function<bool(const Ty*, int)> plain = [&](const Ty* t, int depth) -> bool
  {
    if (!t || depth > 16)
      return false;
    if (t->isReference())
      return types.unqualified(types.stripRef(t))->kind != TyKind::Class;
    t = types.unqualified(t);
    while (t->kind == TyKind::Array && t->inner)
      t = types.unqualified(t->inner);
    if (t->kind != TyKind::Class)
      return true;
    ClassDecl* def = impl.classDefinition(t);
    if (!def || def->isTypedUnion || impl.triviallyDestructible(t) != std::optional<bool>(true))
      return false;
    for (Decl* m : membersRead(def))
      if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor) && !defaultedWhereDeclared(static_cast<FunctionDecl*>(m)))
        return false;
      else if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)) &&
               !plain(impl.declaredTypeOf(m, nullptr, 0), depth + 1))
        return false;
    std::vector<const Ty*> bases;
    impl.directBases(t, def, bases);
    for (const Ty* b : bases)
      if (!plain(b, depth + 1))
        return false;
    return true;
  };
  auto nameOf = [&](const VariableDecl* v) { return std::string(symbols.name(v->name.last().symbol)); };
  // A capture named in a lambda's list is a use of the variable (as clang takes it): one its body never names is the
  // capture's error alone.
  for (LambdaExpr* l : lambdas)
    for (const LambdaCapture& c : l->captures)
      if (!c.isThis && !c.init && c.symbol != UINT32_MAX)
      {
        for (VariableDecl* v : locals)
          if (!v->name.empty() && v->name.last().symbol == c.symbol)
            ++uses[v].reads;
        for (Decl* p : f->params)
          if (static_cast<ParamDecl*>(p)->name == c.symbol)
            ++uses[p].reads;
      }
  for (VariableDecl* v : locals)
  {
    if (v->name.empty() || v->name.last().symbol == UINT32_MAX || (v->attributes & ATTR_MaybeUnused) || v->when || condition.count(v) ||
        !v->structuredBindings.empty() || v->tupleBinding || (v->flags & (DF_Extern | DF_Typedef)))
      continue;
    auto u = uses.find(v);
    if ((u != uses.end() && u->second.reads) || namedAsType.count(v->name.last().symbol))
      continue;
    const Ty* t = v->cachedType.load(std::memory_order_acquire);
    if (!t)
      t = impl.declaredTypeOf(v, nullptr, 0);
    if (!t || !t->isKnown() || types.isDependent(t) || Impl::mentionsUnknown(t) || impl.containsAuto(t) || !plain(t, 0))
      continue;
    // A lambda that copies what it captures (`[t]`, `[=]`, `[x = make()]`) makes those copies: a class's copy or ending
    // may do something (`auto byCopy = [tracker] {};`), so it is used by being there, as a class object is.
    if (Expr* init = strip(v->init); init && init->kind == NodeKind::LambdaExpr)
    {
      auto* l = static_cast<LambdaExpr*>(init);
      bool copies = l->defaultCapture == 1;
      for (const LambdaCapture& c : l->captures)
        copies = copies || (!c.isThis && !c.byRef);
      if (copies)
        continue;
    }
    std::string name = nameOf(v);
    if (u == uses.end() || !u->second.writes)
      report(v->token, "the local " + name + " is never used: remove it, or keep it with `(void)" + name + ";` or [[maybe_unused]]");
    else if (const Ty* s = types.unqualified(t); !t->isReference() && (s->isArithmetic() || s->kind == TyKind::Enum || s->kind == TyKind::Pointer))
      report(v->token, "the local " + name + " is assigned but never read: remove it, or keep it with `(void)" + name + ";` or [[maybe_unused]]");
  }
  // A virtual function's or an override's parameters are its base's signature: not judged, written so or found so.
  FunctionDecl* declared = impl.declarationOfDefinition(f);
  uint32_t flags = f->flags | (declared ? declared->flags : 0);
  bool signatureOfAnother = (flags & (DF_Virtual | DF_Override | DF_Pure | DF_Final)) != 0 || overridesBaseVirtual(declared ? declared : f);
  auto emptyBody = [](Stmt* body)
  {
    if (!body || body->kind != NodeKind::BlockStmt)
      return false;
    for (Stmt* s : static_cast<BlockStmt*>(body)->stmts)
      if (s && s->kind != NodeKind::EmptyStmt)
        return false;
    return true;
  };
  auto checkParams = [&](Span<Decl*> params, Stmt* body, const std::string& of)
  {
    if (emptyBody(body))
      return;
    for (Decl* p : params)
    {
      auto* pd = static_cast<ParamDecl*>(p);
      if (pd->name == UINT32_MAX || pd->isPack || (pd->attributes & ATTR_MaybeUnused) || uses.count(pd) || namedAsType.count(pd->name))
        continue;
      std::string name(symbols.name(pd->name));
      report(pd->token, "the parameter " + name + " of " + of + " is never used: use it, or keep it with `(void)" + name + ";` or [[maybe_unused]]");
    }
  };
  bool postfixDummy = !f->name.empty() && f->name.last().special == 2 &&
                      (P(f->name.last().opToken) == P::PlusPlus || P(f->name.last().opToken) == P::MinusMinus);
  // main's parameters are the program's signature, the system's to give (`int main(int argc, char** argv)`).
  bool programMain = f->name.parts.size() == 1 && !f->name.last().special && (!f->parent || f->parent->kind == NodeKind::NamespaceDecl) &&
                     (symbols.name(f->name.last().symbol) == "main" || symbols.name(f->name.last().symbol) == "__kpp_program_main");
  std::string functionName = impl.namePartText(f->name.last());
  if (!f->name.empty() && f->name.last().special == 2)
  {
    P op = P(f->name.last().opToken);
    functionName = "operator" + (op == P::LParen ? std::string("()") : op == P::LBracket ? std::string("[]") : std::string(punctuatorSpelling(op)));
  }
  if (!signatureOfAnother && !(f->flags & (DF_Default | DF_Delete)) && !postfixDummy && !programMain)
    checkParams(f->params, f->body, functionName);
  for (LambdaExpr* l : lambdas)
  {
    checkParams(l->params, l->body, "the lambda");
    // Its captures named one by one (not `this`, not an init-capture, not one a pack expands): each its body names.
    std::unordered_set<uint32_t> named;
    forEachNodeExcept(l->body, [&](Node* n)
    {
      if (n->kind == NodeKind::NamedType)
        if (const QualifiedName& q = static_cast<NamedType*>(n)->name; q.parts.size() == 1 && !q.global)
          named.insert(q.parts[0].symbol);
      if (n->kind == NodeKind::NameExpr)
        if (const QualifiedName& q = static_cast<NameExpr*>(n)->name; q.parts.size() == 1 && !q.global)
          named.insert(q.parts[0].symbol); // (as written: a for constexpr's variable resolves to no local)
    }, ownBody);
    for (const LambdaCapture& c : l->captures)
    {
      if (c.isThis || c.init || c.isPack || c.symbol == UINT32_MAX || named.count(c.symbol))
        continue;
      // By copy, a class whose copy or ending does something keeps that alive (a SharedPtr): used by being there. (A
      // range-for's variable too, `for (TSharedPtr<FTask>& Task : Tasks)`, which is no DeclStmt's: Unreal's task tests
      // capture each Task to keep it alive, and the check said to remove it, which would end the task's last reference.)
      bool kept = false;
      auto keeps = [&](Decl* d, bool element)
      {
        if (!d || d->kind != NodeKind::VariableDecl)
          return;
        auto* v = static_cast<VariableDecl*>(d);
        if (!v->name.empty() && v->name.last().symbol == c.symbol)
        {
          const Ty* t = v->cachedType.load(std::memory_order_acquire);
          kept = kept || !t || !plain(element ? types.stripRef(t) : t, 0); // (the element a reference variable names)
        }
      };
      if (!c.byRef)
      {
        for (VariableDecl* v : locals)
          keeps(v, false);
        forEachNodeExcept(f, [&](Node* n) { if (n->kind == NodeKind::RangeForStmt) keeps(static_cast<RangeForStmt*>(n)->var, true); }, ownBody);
      }
      if (!kept)
        report(l->token, "the lambda captures " + std::string(symbols.name(c.symbol)) + " and never uses it: remove it from the captures");
    }
  }
}

auto GlobalScope::Impl::Walker::overridesBaseVirtual(FunctionDecl* f) -> bool
{
  // A function of a class with a base whose virtual function of the same name it overrides (the override not written).
  ClassDecl* cls = f && f->parent && f->parent->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(f->parent) : nullptr;
  if (!cls || f->name.empty() || (f->flags & (DF_Static | DF_Constructor | DF_Destructor)))
    return false;
  std::function<bool(const Ty*, ClassDecl*, int)> search = [&](const Ty* t, ClassDecl* c, int depth) -> bool
  {
    if (!t || !c || depth > 64)
      return false;
    std::vector<const Ty*> bases;
    if (!impl.directBases(t, c, bases))
      return !c->bases.empty(); // (bases not known here: as if one had it)
    for (const Ty* bt : bases)
    {
      ClassDecl* bd = bt && bt->kind == TyKind::Class ? impl.classDefinition(bt) : nullptr;
      if (!bd)
        return true; // (a base not known here: as if it had one)
      for (Decl* m : membersRead(bd))
        if (m->kind == NodeKind::FunctionDecl && (m->flags & (DF_Virtual | DF_Override | DF_Pure)) && !static_cast<FunctionDecl*>(m)->name.empty() &&
            static_cast<FunctionDecl*>(m)->name.last().symbol == f->name.last().symbol && static_cast<FunctionDecl*>(m)->name.last().special == f->name.last().special)
          return true;
      if (search(bt, bd, depth + 1))
        return true;
    }
    return false;
  };
  return search(impl.selfType(cls), cls, 0);
}

auto GlobalScope::Impl::Walker::checkMisleadingIndentation(Stmt* s, Stmt* next) -> void
{
  // (on by default; once, in the walk of the code as written: no instance, no probe, no imported C)
  if (!indentationWarningsOn() || !s || !next || probing || activeSubst || !file || file->isImported || next->kind == NodeKind::EmptyStmt)
    return;
  // The body s ends with, down through bodies that are themselves one statement without braces (`for (...) if (x) a;`
  // ends with a), and the keyword that heads it (an else body's is the `else` just before it).
  Stmt* body = nullptr;
  uint32_t keyword = 0;
  for (Stmt* t = s; t;)
  {
    Stmt* inner = nullptr;
    uint32_t heads = t->token;
    switch (t->kind)
    {
      case NodeKind::IfStmt:
      {
        auto* i = static_cast<IfStmt*>(t);
        inner = i->else_ ? i->else_ : i->then;
        if (i->else_ && inner && inner->token > 0)
          heads = inner->token - 1; // `else`
        break;
      }
      case NodeKind::ForStmt: inner = static_cast<ForStmt*>(t)->body; break;
      case NodeKind::RangeForStmt: inner = static_cast<RangeForStmt*>(t)->body; break;
      case NodeKind::ForConstexprStmt: inner = static_cast<ForConstexprStmt*>(t)->body; break;
      case NodeKind::WhileStmt: inner = static_cast<WhileStmt*>(t)->body; break;
      default: break;
    }
    if (!inner || inner->kind == NodeKind::BlockStmt || inner->kind == NodeKind::EmptyStmt)
      return;
    body = inner;
    keyword = heads;
    t = inner->kind == NodeKind::IfStmt || inner->kind == NodeKind::ForStmt || inner->kind == NodeKind::RangeForStmt ||
            inner->kind == NodeKind::ForConstexprStmt || inner->kind == NodeKind::WhileStmt
          ? inner
          : nullptr;
  }
  if (!body || keyword >= tokens.size() || body->token >= tokens.size() || next->token >= tokens.size())
    return;
  // A token's line: where it starts, its indentation in columns (a tab to the next multiple of 8), whether that mixes
  // tabs and spaces, and whether the token is the first thing on it.
  struct Place
  {
    size_t lineStart = 0;
    int indent = 0;
    bool mixed = false;
    bool first = true;
  };
  auto place = [&](uint32_t token)
  {
    Place p;
    size_t offset = std::min<size_t>(tokens[token].offset, text.size());
    size_t newline = offset == 0 ? std::string_view::npos : text.rfind('\n', offset - 1);
    p.lineStart = newline == std::string_view::npos ? 0 : newline + 1;
    bool tab = false, space = false, leading = true;
    for (size_t i = p.lineStart; i < offset; ++i)
    {
      char c = text[i];
      if (leading && c == ' ')
        ++p.indent, space = true;
      else if (leading && c == '\t')
        p.indent = (p.indent / 8 + 1) * 8, tab = true;
      else
      {
        leading = false;
        p.first = false;
      }
    }
    p.mixed = tab && space;
    return p;
  };
  Place k = place(keyword), b = place(body->token), n = place(next->token);
  if (!b.first || !n.first || k.lineStart == b.lineStart || b.lineStart == n.lineStart || k.mixed || b.mixed || n.mixed ||
      b.indent != n.indent || b.indent <= k.indent)
    return;
  const Token& kw = tokens[keyword];
  const char* name = kw.is(Kw::else_) ? "else" : kw.is(Kw::for_) ? "for" : kw.is(Kw::while_) ? "while" : "if";
  size_t line = 1 + size_t(std::count(text.begin(), text.begin() + b.lineStart, '\n'));
  impl.reportCheckerWarning(file, next->token, std::string("this statement is indented as if it were in the body of the `") + name +
                                                   "` above it, which is only the statement on line " + std::to_string(line) +
                                                   ": put both in braces, or unindent this one");
}

auto GlobalScope::Impl::Walker::checkConstModification(uint32_t token, const Ty* object, const char* what, const Expr* operand) -> void
{
  if (!object || !object->isConst || !object->isKnown())
    return;
  while (operand && operand->kind == NodeKind::ParenExpr)
    operand = static_cast<const ParenExpr*>(operand)->inner;
  if (operand && operand->kind == NodeKind::NameExpr)
    if (Decl* d = static_cast<const NameExpr*>(operand)->resolved;
        d && std::find(constCopyCaptures.begin(), constCopyCaptures.end(), d) != constCopyCaptures.end())
    {
      reportCheck(token, std::string(what) + " " + std::string(symbols.name(static_cast<const NameExpr*>(operand)->name.last().symbol)) +
                           ", a capture by copy of a lambda that is not mutable (its copies are const)");
      return;
    }
  reportCheck(token, std::string(what) + " a const value (" + types.toString(object, &impl.symbols) + ")");
}

auto GlobalScope::Impl::Walker::checkConstDropped(uint32_t token, const std::string& what, const Ty* declared, const Ty* given) -> void
{
  if (!declared || !declared->isReference() || !declared->inner || !given || !given->isReference() || !given->inner || !given->isKnown() ||
      types.isDependent(given) || types.isDependent(declared) || Impl::mentionsUnknown(given) || Impl::mentionsUnknown(declared))
    return;
  bool dropsConst = Impl::isConstObject(given->inner) && !Impl::isConstObject(declared->inner);
  bool dropsVolatile = Impl::isVolatileObject(given->inner) && !Impl::isVolatileObject(declared->inner);
  if (!dropsConst && !dropsVolatile)
    return;
  const Ty* object = impl.unqualifiedDeep(given->inner);
  const Ty* referred = impl.unqualifiedDeep(declared->inner);
  if (object != referred && !(object->kind == TyKind::Class && referred->kind == TyKind::Class && impl.isBaseClass(referred, object)))
    return; // (an object of another type: a conversion's, never the object itself)
  if (dropsConst)
    reportCheck(token, what + " (" + types.toString(declared, &impl.symbols) + ") is bound to a const object (" + types.toString(given->inner, &impl.symbols) +
                           "): a non-const reference binds no const object, only a const reference does ([dcl.init.ref] 5)");
  else
    reportCheck(token, what + " (" + types.toString(declared, &impl.symbols) + ") is bound to a volatile object (" + types.toString(given->inner, &impl.symbols) +
                           "): a reference to a non-volatile object binds no volatile one, only a reference to volatile does ([dcl.init.ref] 5)");
}

auto GlobalScope::Impl::Walker::checkTemporaryBound(uint32_t token, const std::string& what, const Ty* declared, const Ty* given) -> void
{
  if (!declared || declared->kind != TyKind::LRef || !declared->inner || Impl::isConstObject(declared->inner) || !given ||
      !given->isKnown() || given->kind == TyKind::LRef || given->kind == TyKind::Pack || given->isBraceList() || types.isDependent(given) ||
      types.isDependent(declared) || Impl::mentionsUnknown(given) || Impl::mentionsUnknown(declared))
    return;
  if (given->kind == TyKind::RRef && Impl::isConstObject(given->inner))
    return; // (a const object's: checkConstDropped's error)
  if (types.stripRef(given)->kind == TyKind::Void)
    return; // (`return c.bump();` of a void call: no value at all, codegen's error)
  if (declared->inner->kind == TyKind::Function && types.stripRef(given)->kind == TyKind::Function)
    return; // (a function is an lvalue; which one and its noexcept: scalarReferenceTarget)
  if (impl.conversionRank(given, declared) < Impl::NotViable)
    return; // (a class whose conversion operator gives an lvalue of the type, a function)
  reportCheck(token, what + " (" + types.toString(declared, &impl.symbols) + ") is bound to a value (" +
                         types.toString(types.unqualified(types.stripRef(given)), &impl.symbols) +
                         "), no lvalue: a non-const reference binds an object, never a temporary ([dcl.init.ref] 5)");
}

auto GlobalScope::Impl::Walker::checkAssignable(uint32_t token, const char* what, const Expr* operand, const Ty* type) -> void
{
  if (!operand || !type || !type->isKnown() || types.isDependent(type) || Impl::mentionsUnknown(type) || type->kind == TyKind::LRef ||
      isLvalueExpression(operand))
    return;
  const Ty* s = types.unqualified(types.stripRef(type));
  // `a?->x = 3`: a value whatever its type (design.md 23a), an Optional too, whose operator= would assign to
  // the temporary and drop it.
  bool safeNavigation = operand->kind == NodeKind::ConditionalExpr && static_cast<const ConditionalExpr*>(operand)->else_ &&
                        static_cast<const ConditionalExpr*>(operand)->else_->kind == NodeKind::DefaultValueExpr;
  if (!safeNavigation && !(s->isArithmetic() || s->kind == TyKind::Enum || s->kind == TyKind::Pointer || s->kind == TyKind::MemberPointer))
    return; // (a class's operator, a function of its own, takes what it takes)
  reportCheck(token, std::string(what) + " is no lvalue (a value of " + types.toString(s, &impl.symbols) +
                         (safeNavigation ? "): `?->` gives a value, never the object it reaches (design.md 23a)"
                                         : "): a built-in assignment, increment or decrement changes an object, never a value ([expr.ass] 1, [expr.pre.incr] 1)"));
}

auto GlobalScope::Impl::Walker::checkCastConst(NamedCastExpr* c, const Ty* from, const Ty* to) -> void
{
  const char* cast = c->castKind == Kw::static_cast_        ? "static_cast"
                     : c->castKind == Kw::reinterpret_cast_ ? "reinterpret_cast"
                     : c->castKind == Kw::dynamic_cast_     ? "dynamic_cast"
                                                            : nullptr;
  if (!cast || !from || !to || !from->isKnown() || !to->isKnown() || types.isDependent(from) || types.isDependent(to) ||
      Impl::mentionsUnknown(from) || Impl::mentionsUnknown(to))
    return;
  // [expr.static.cast]: a conversion's inverse, and noexcept only goes by a conversion, never comes.
  auto functionIn = [&](const Ty* t)
  {
    t = types.unqualified(types.stripRef(t));
    return t->kind == TyKind::Pointer || t->kind == TyKind::MemberPointer ? types.unqualified(t->inner) : t;
  };
  if (c->castKind == Kw::static_cast_ && impl.losesNoexcept(functionIn(to), functionIn(from)))
    reportCheck(c->token, "a static_cast does not make a function noexcept: " + types.toString(from, &impl.symbols) + " to " + types.toString(to, &impl.symbols));
  // What the operand's const is on: the object a reference cast refers to, what a pointer (or an
  // array, decayed) points at.
  const Ty* source = nullptr;
  const Ty* target = nullptr;
  if (to->isReference())
  {
    source = types.stripRef(from);
    target = to->inner;
  }
  else if (const Ty* f = types.unqualified(types.stripRef(from)); to->kind == TyKind::Pointer && (f->kind == TyKind::Pointer || f->kind == TyKind::Array))
  {
    source = f->inner;
    target = to->inner;
  }
  if (!source || !target)
    return;
  bool dropsConst = Impl::isConstObject(source) && !Impl::isConstObject(target);
  bool dropsVolatile = Impl::isVolatileObject(source) && !Impl::isVolatileObject(target);
  if (!dropsConst && !dropsVolatile)
    return;
  reportCheck(c->token, std::string(cast) + "<" + types.toString(to, &impl.symbols) + "> casts away the " + (dropsConst ? "const" : "volatile") + " of " + types.toString(source, &impl.symbols) +
                            ": only const_cast does ([expr.static.cast] 1, [expr.reinterpret.cast] 2, [expr.dynamic.cast] 2)");
}

auto GlobalScope::Impl::Walker::reportCheck(uint32_t token, const std::string& message) -> void
{
  if (probing && (activeSubst || !inGenericTemplate()))
    ++probeErrors;
  if (!file || file->isImported || probing)
    return;
  if (activeSubst)
    reportInInstance(token, message);
  else if (!inGenericTemplate())
    impl.reportCheckerError(file, token, message);
}

auto GlobalScope::Impl::Walker::dropsObjectQualifier(FunctionDecl* f, const Ty* objectTy) -> bool
{
  const Ty* o = objectTy ? types.stripRef(objectTy) : nullptr;
  // (a kpp enum's method too: one that is not const changes the value it is called on)
  return f && o && o->isKnown() && (o->kind == TyKind::Class || o->kind == TyKind::Enum) && !(f->flags & (DF_Static | DF_Constructor | DF_Destructor)) &&
         ((o->isConst && !(f->flags & DF_Const)) || (o->isVolatile && !(f->flags & DF_Volatile)));
}

auto GlobalScope::Impl::Walker::checkConstObjectCall(FunctionDecl* f, const Ty* objectTy, uint32_t token) -> void
{
  if (!dropsObjectQualifier(f, objectTy))
    return;
  uint32_t symbol = impl.functionSymbol(f->name);
  const Ty* o = types.stripRef(objectTy);
  bool lacksConst = o->isConst && !(f->flags & DF_Const);
  bool lacksVolatile = o->isVolatile && !(f->flags & DF_Volatile);
  reportCheck(token, "the member function " + std::string(symbol == UINT32_MAX ? "?" : impl.symbols.name(symbol)) + " is not " +
                         (lacksConst && lacksVolatile ? "const volatile" : lacksConst ? "const" : "volatile") + ", and its object is a " +
                         types.toString(o, &impl.symbols));
}

auto GlobalScope::Impl::Walker::checkRefQualifierMix(FunctionDecl* f) -> void
{
  if (activeSubst || probing || !file || file->isImported || !f->parent || f->parent->kind != NodeKind::ClassDecl || f->name.empty() || (f->flags & DF_Static))
    return;
  const Ty* ft = nullptr;
  for (Decl* m : static_cast<ClassDecl*>(f->parent)->members)
  {
    if (m == f)
      return; // (reported at the later one)
    if (m->kind != NodeKind::FunctionDecl)
      continue;
    auto* g = static_cast<FunctionDecl*>(m);
    // (the same name: an operator's is its operator, `operator->() const` no overload of `operator T() const&`, until
    // 2026-11-22 this error, Unreal's TNotNullBase)
    if ((g->refQualifier == FunctionDecl::RefQualifier::None) == (f->refQualifier == FunctionDecl::RefQualifier::None) || g->name.empty() ||
        !Impl::sameNamePart(g->name.last(), f->name.last()) || (g->flags & DF_Conversion) != (f->flags & DF_Conversion) ||
        g->params.size() != f->params.size() || g->templateParams.size() != f->templateParams.size() ||
        (g->flags & (DF_Const | DF_Static)) != (f->flags & DF_Const) || !f->templateParams.empty())
      continue;
    if (!ft)
      ft = impl.declaredTypeOf(f, nullptr, 0);
    const Ty* gt = impl.declaredTypeOf(g, nullptr, 0);
    if (!ft || !gt || ft->kind != TyKind::Function || gt->kind != TyKind::Function || ft->args.size() != gt->args.size() || ft->variadic != gt->variadic ||
        !std::equal(ft->args.begin(), ft->args.end(), gt->args.begin()))
      continue;
    // (Conversion functions to two types are two names, `operator short() const` and `operator float()
    // const&` no overloads of each other: until 2026-11-08 this error.)
    if ((f->flags & DF_Conversion) && ft->inner != gt->inner)
      continue;
    impl.reportCheckerError(file, f->token, "the member function " + impl.namePartText(f->name.last()) +
                                              " has a ref qualifier and another overload of the same parameters has none");
    return;
  }
}

auto GlobalScope::Impl::Walker::checkRefQualifiedCall(FunctionDecl* f, const Ty* objectTy, uint32_t token) -> void
{
  if (!f || !objectTy || (f->flags & DF_Static) || f->refQualifier == FunctionDecl::RefQualifier::None)
    return;
  bool rvalueOnly = f->refQualifier == FunctionDecl::RefQualifier::RValue;
  if (rvalueOnly ? objectTy->kind != TyKind::LRef : objectTy->kind != TyKind::RRef || ((f->flags & DF_Const) && !(f->flags & DF_Volatile)))
    return;
  uint32_t symbol = impl.functionSymbol(f->name);
  reportCheck(token, "the member function " + std::string(symbol == UINT32_MAX ? "?" : impl.symbols.name(symbol)) + " is declared " +
                       (rvalueOnly ? "&& (for an rvalue object), and its object is an lvalue" : "& (for an lvalue object), and its object is an rvalue"));
}

auto GlobalScope::Impl::Walker::checkConstObjectOverloads(Decl* primary, const std::vector<Entry>* overloads, const std::vector<const Ty*>& argTypes, const Subst* classSubst,
                                                         const Ty* objectTy, const NamePart* namePart, Span<Expr*> callArgs, uint32_t token) -> bool
{
  const Ty* o = objectTy ? types.stripRef(objectTy) : nullptr;
  if (probing || !o || !(o->isConst || o->isVolatile) || o->kind != TyKind::Class || !o->isKnown())
    return false;
  bool ambiguous = false;
  FunctionDecl* g = pickOverload(primary, overloads, argTypes, classSubst, types.unqualified(o), ambiguous, namePart, callArgs, nullptr);
  if (!g || ambiguous)
    return false;
  checkConstObjectCall(g, objectTy, token);
  return true;
}

auto GlobalScope::Impl::Walker::reportDeductionConflict(Decl* primary, const std::vector<Entry>* overloads, const std::vector<const Ty*>& argTypes,
                                                      const NamePart& name, const Ty* objectTy, uint32_t token) -> void
{
  // Only where C++ has the error surely: every argument's type known, no template argument given, and every candidate
  // a function template one of whose parameters two arguments deduce as two types, each argument deduced alone
  // ([temp.deduct.call] 4, [temp.deduct.type] 2). Any other candidate, or failure, is left as it was (codegen's).
  if (probing || !file || file->isImported || (inGenericTemplate() && !activeSubst) || name.hasTemplateArgs)
    return;
  for (const Ty* a : argTypes)
    if (!a || !a->isKnown() || types.isDependent(a) || Impl::mentionsUnknown(a) || a->isBraceList())
      return;
  std::vector<FunctionDecl*> candidates;
  if (overloads)
  {
    for (const Entry& e : *overloads)
      if (e.decl->kind == NodeKind::FunctionDecl)
        candidates.push_back(static_cast<FunctionDecl*>(e.decl));
  }
  else if (primary && primary->kind == NodeKind::FunctionDecl)
    candidates.push_back(static_cast<FunctionDecl*>(primary));
  if (candidates.empty())
    return;
  std::string why;
  for (FunctionDecl* f : candidates)
  {
    const Ty* ft = f->templateParams.empty() ? nullptr : impl.declaredTypeOf(f, nullptr, 0);
    if (!ft || ft->kind != TyKind::Function)
      return; // (a plain function, or one not typed: not this)
    std::vector<std::pair<Decl*, std::pair<const Ty*, size_t>>> first;
    std::string conflict;
    for (size_t i = 0; i < argTypes.size() && i < f->params.size() && i < ft->args.size() && conflict.empty(); ++i)
    {
      if (static_cast<ParamDecl*>(f->params[i])->isPack)
        break;
      Subst one;
      impl.deduceParams(Span<Decl*>{&f->params[i], 1}, Span<const Ty*>{&ft->args[i], 1}, {argTypes[i]}, one);
      for (const Subst::Pair& q : one.pairs)
      {
        // (the function template's own parameters: a class template's, a member template's class's T, are the
        // instance's, not deduced)
        if (!q.type || !q.type->isKnown() || types.isDependent(q.type) || Impl::mentionsUnknown(q.type) || q.param->kind != NodeKind::TemplateParamDecl ||
            std::find(f->templateParams.begin(), f->templateParams.end(), q.param) == f->templateParams.end())
          continue;
        auto seen = std::find_if(first.begin(), first.end(), [&](const auto& e) { return e.first == q.param; });
        if (seen == first.end())
          first.push_back({q.param, {q.type, i}});
        else if (seen->second.first != q.type)
        {
          uint32_t pn = static_cast<TemplateParamDecl*>(q.param)->name;
          conflict = std::string(pn == UINT32_MAX ? "a template parameter" : symbols.name(pn)) + " deduced as " +
                     types.toString(seen->second.first, &symbols) + " from argument " + std::to_string(seen->second.second + 1) + " and as " +
                     types.toString(q.type, &symbols) + " from argument " + std::to_string(i + 1);
          break;
        }
      }
    }
    if (conflict.empty())
      return; // (this one may be viable, or fail otherwise: not sure)
    why += (why.empty() ? "" : "; ") + conflict;
  }
  std::string list;
  for (const Ty* a : argTypes)
    list += (list.empty() ? "" : ", ") + types.toString(types.stripRef(a), &symbols);
  std::string called = name.symbol == UINT32_MAX ? std::string("the function") : std::string(symbols.name(name.symbol));
  const Ty* o = objectTy ? types.unqualified(types.stripRef(objectTy)) : nullptr;
  if (o && o->kind == TyKind::Class && o->isKnown() && !types.isDependent(o))
    called = types.toString(o, &symbols) + "::" + called; // (a member's, as reportNoMatchingMember names it)
  reportCheck(token, "no " + called + " takes (" + list + "): " + why + " ([temp.deduct.call])");
}

auto GlobalScope::Impl::Walker::reportTemplatesRejected(Decl* primary, const std::vector<Entry>* overloads, const std::vector<const Ty*>& argTypes,
                                                      Span<Expr*> callArgs, const NamePart& name, const Subst* classSubst, const Ty* objectTy,
                                                      uint32_t token) -> void
{
  // (as reportDeductionConflict: only where C++ has the error surely, every candidate's reason one candidateRejection
  // knows; any other is left as it was, and a set of plain functions only is reportNoMatchingFunction's. Not where an
  // argument is a brace list, names functions without a target or expands a pack, as there.)
  if (probing || !file || file->isImported || (inGenericTemplate() && !activeSubst) || name.hasTemplateArgs || argTypes.size() != callArgs.size())
    return;
  for (Expr* a : callArgs)
    if (!a || a->kind == NodeKind::BraceInitExpr || namesFunctionsWithoutTarget(a) ||
        (a->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(a)->isKeyword && static_cast<UnaryExpr*>(a)->postfix &&
         P(static_cast<UnaryExpr*>(a)->op) == P::Ellipsis))
      return;
  std::vector<FunctionDecl*> candidates;
  if (overloads)
  {
    for (const Entry& e : *overloads)
      if (e.decl->kind == NodeKind::FunctionDecl)
        candidates.push_back(static_cast<FunctionDecl*>(e.decl));
  }
  else if (primary && primary->kind == NodeKind::FunctionDecl)
    candidates.push_back(static_cast<FunctionDecl*>(primary));
  if (std::none_of(candidates.begin(), candidates.end(), [](FunctionDecl* f) { return !f->templateParams.empty(); }))
    return;
  std::string why;
  for (FunctionDecl* f : candidates)
  {
    std::string one = impl.candidateRejection(f, argTypes, classSubst);
    if (one.empty())
      return;
    why += (why.empty() ? "" : "; ") + one + " (" + Impl::placeFrom(file, f->file, f->token) + ")";
  }
  std::string list;
  for (const Ty* a : argTypes)
    list += (list.empty() ? "" : ", ") + types.toString(types.stripRef(a), &symbols);
  std::string called = name.symbol == UINT32_MAX ? std::string("the function") : std::string(symbols.name(name.symbol));
  const Ty* o = objectTy ? types.unqualified(types.stripRef(objectTy)) : nullptr;
  if (o && o->kind == TyKind::Class && o->isKnown() && !types.isDependent(o))
    called = types.toString(o, &symbols) + "::" + called;
  reportCheck(token, "no " + called + " takes (" + list + "): " + why);
}

auto GlobalScope::Impl::Walker::reportNotByType(const std::string& called, const std::vector<const Ty*>& argTypes, uint32_t token) -> void
{
  std::string list;
  for (const Ty* a : argTypes)
    list += (list.empty() ? "" : ", ") + types.toString(types.stripRef(a), &symbols);
  reportCheck(token, "no overload of " + called + " takes (" + list + "): " + impl.lastArgumentsByType.why);
}

auto GlobalScope::Impl::Walker::reportNoMatchingMember(Decl* primary, const std::vector<Entry>* overloads, const Ty* objectTy, uint32_t symbol,
                                                     const std::vector<const Ty*>& argTypes, Span<Expr*> callArgs, const Subst* subst,
                                                     const Ty* category, const NamePart* last, uint32_t token) -> void
{
  // (only where every type is known: an unknown one is reported where it comes from, and a dependent
  // one is the instances' to judge; and only among plain functions: a function template's deduction
  // that pickOverload does not make, a pack's or an abbreviated template's, codegen may still make)
  auto plain = [](const Decl* d) { return d && d->kind == NodeKind::FunctionDecl && d->templateParams.empty() && !d->isTemplate; };
  if (!plain(primary))
    return;
  if (overloads)
    for (const Entry& e : *overloads)
      if (e.decl->kind == NodeKind::FunctionDecl && !plain(e.decl))
        return;
  const Ty* o = objectTy ? types.unqualified(types.stripRef(objectTy)) : nullptr;
  if (!o || o->kind != TyKind::Class || !o->isKnown() || types.isDependent(o) || Impl::mentionsUnknown(o))
    return;
  auto report = [&](const std::vector<const Ty*>& given)
  {
    std::string list;
    for (const Ty* a : given)
    {
      if (!a || !a->isKnown() || types.isDependent(a) || Impl::mentionsUnknown(a))
        return;
      list += (list.empty() ? "" : ", ") + types.toString(types.stripRef(a), &impl.symbols);
    }
    const std::string& byType = impl.lastArgumentsByType.why; // (why none took them by type either, design.md 32)
    reportCheck(token, "no overload of " + types.toString(o, &impl.symbols) + "::" + std::string(impl.symbols.name(symbol)) + " takes (" + list +
                         ")" + (byType.empty() ? "" : ": " + byType));
  };
  // An argument typed as a whole pack (`(this.add(values), ...)`): each element's call is its own, as a function's
  // (reportNoMatchingFunction). Until 2026-12-01 a member's was the whole pack's, "no overload of Adder::add takes (int32,
  // int32*)" for a fold over add(i32&) and add(i32*), and "takes ()" for an empty pack, where each element's call had one.
  std::vector<std::vector<const Ty*>> calls;
  switch (elementCalls(callArgs, calls))
  {
    case ElementCalls::None:
      report(argTypes);
      return;
    case ElementCalls::Unknown:
      return;
    case ElementCalls::Each:
      for (const std::vector<const Ty*>& one : calls)
      {
        bool ambiguous = false;
        if (!pickOverload(primary, overloads, one, subst, category, ambiguous, last, callArgs, nullptr))
        {
          report(one);
          return;
        }
      }
      return;
  }
}

// The calls a call's walk stands for where an argument is typed as a whole pack (the walk of a fold's pattern, `(show(ts),
// ...)`, or of a `for constexpr` body over a pack's types, `show(E{5})`, sees every element at once as the call's
// arguments): one per element, each its own call (Each, the lists in calls); None where no argument is such a pack
// (the call's own argument types are its one call); Unknown where two such packs differ in length or one beside them
// expands a pack itself (`f(ts...)`).
auto GlobalScope::Impl::Walker::elementCalls(Span<Expr*> callArgs, std::vector<std::vector<const Ty*>>& calls) -> ElementCalls
{
  bool walked = walkedArgs && callArgs.data == walkedArgs && callArgs.size() == walkedArgTypes.size();
  std::vector<const Ty*> own;
  size_t elements = SIZE_MAX;
  bool expands = false;
  for (size_t i = 0; i < callArgs.size(); ++i)
  {
    Expr* a = callArgs[i];
    const Ty* t = walked ? walkedArgTypes[i] : a ? a->ty : nullptr;
    if (a && a->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(a)->isKeyword && static_cast<UnaryExpr*>(a)->postfix &&
        P(static_cast<UnaryExpr*>(a)->op) == P::Ellipsis)
      expands = true;
    else if (t && t->kind == TyKind::Pack)
    {
      if (elements != SIZE_MAX && elements != t->args.size())
        return ElementCalls::Unknown;
      elements = t->args.size();
    }
    own.push_back(t);
  }
  if (elements == SIZE_MAX)
    return ElementCalls::None;
  if (expands)
    return ElementCalls::Unknown;
  for (size_t k = 0; k < elements; ++k)
  {
    std::vector<const Ty*> one;
    for (size_t i = 0; i < callArgs.size(); ++i)
      one.push_back(own[i] && own[i]->kind == TyKind::Pack ? argumentType(callArgs[i], own[i]->args[k], types)
                                                          : argumentType(callArgs[i], own[i], types));
    calls.push_back(std::move(one));
  }
  return ElementCalls::Each;
}

auto GlobalScope::Impl::Walker::reportNoMatchingFunction(Decl* primary, const std::vector<Entry>* overloads, const QualifiedName& name,
                                                       const std::vector<const Ty*>& argTypes, Span<Expr*> callArgs, const Subst* classSubst,
                                                       const Ty* objectTy, uint32_t token) -> void
{
  // (reportNoMatchingMember's conditions, and no explicit template arguments: a plain function takes none)
  auto plain = [](const Decl* d) { return d && d->kind == NodeKind::FunctionDecl && d->templateParams.empty() && !d->isTemplate; };
  if (!plain(primary) || name.parts.size() == 0 || name.last().hasTemplateArgs)
    return;
  if (overloads)
    for (const Entry& e : *overloads)
      if (e.decl->kind == NodeKind::FunctionDecl && !plain(e.decl))
        return;
  std::string called;
  for (size_t i = 0; i < name.parts.size(); ++i)
    called += (i ? "::" : "") + impl.namePartText(name.parts[i]);
  auto report = [&](const std::vector<const Ty*>& given)
  {
    std::string list;
    for (const Ty* a : given)
    {
      if (!a || !a->isKnown() || types.isDependent(a) || Impl::mentionsUnknown(a) || a->isBraceList())
        return;
      list += (list.empty() ? "" : ", ") + types.toString(types.stripRef(a), &impl.symbols);
    }
    const std::string& byType = impl.lastArgumentsByType.why; // (why none took them by type either, design.md 32)
    reportCheck(token, "no overload of " + called + " takes (" + list + ")" + (byType.empty() ? "" : ": " + byType));
  };
  // (an argument typed as a whole pack: each element's call its own, the error the first element's that no overload takes,
  // elementCalls; not where an argument expands a pack itself, `f(ts...)`)
  for (Expr* a : callArgs)
    if (!a || a->kind == NodeKind::BraceInitExpr || namesFunctionsWithoutTarget(a) ||
        (a->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(a)->isKeyword && static_cast<UnaryExpr*>(a)->postfix &&
         P(static_cast<UnaryExpr*>(a)->op) == P::Ellipsis))
      return;
  std::vector<std::vector<const Ty*>> calls;
  switch (elementCalls(callArgs, calls))
  {
    case ElementCalls::None:
      if (argTypes.size() == callArgs.size())
        report(argTypes);
      return;
    case ElementCalls::Unknown:
      return;
    case ElementCalls::Each:
      for (const std::vector<const Ty*>& one : calls)
      {
        bool ambiguous = false;
        if (!pickOverload(primary, overloads, one, classSubst, objectTy, ambiguous, &name.last(), callArgs, nullptr))
        {
          report(one);
          return;
        }
      }
      return;
  }
}

// A function's body against its declarations (design.md 8.7). `test` is decided by the first
// declaration: a body may not add it. A body outside a test class must repeat it: only with `test`
// does a build without tests skip it, and only then may it use the check statements.
auto GlobalScope::Impl::Walker::checkTestDeclaration(FunctionDecl* f) -> void
{
  if (!f->body || activeSubst || probing || !file || file->isImported || f->name.empty())
    return;
  RecordInto none(nullptr); // (as checkDefinedOnce)
  uint32_t symbol = impl.functionSymbol(f->name);
  Scope* home = impl.homeScope(f);
  Lookup look;
  if (symbol == UINT32_MAX || !home || !impl.lookupInScope(home, symbol, look, 0, false))
    return;
  auto compare = [&](Decl* d)
  {
    if (!d || d == f || d->kind != NodeKind::FunctionDecl)
      return;
    auto* declared = static_cast<FunctionDecl*>(d);
    // (a class template's member: the body has the class's parameters, definitionOf's comparison)
    bool member = home->kind == ScopeKind::Class && f->refQualifier == declared->refQualifier && (f->flags & (DF_Const | DF_Volatile)) == (declared->flags & (DF_Const | DF_Volatile)) &&
                  impl.typeAs(f, declared) == impl.matchedType(declared);
    if (declared->body || (!member && !impl.sameFunction(f, declared)))
      return;
    std::string name = impl.namePartText(f->name.last());
    if (f->testCode && !declared->testCode)
      impl.reportCheckerError(file, f->token, "the function " + name + " is test here and its first declaration is not: write test there (design.md 8.7)");
    else if (!f->testCode && declared->testCode && home->kind == ScopeKind::Class)
      impl.reportCheckerError(file, f->token, "the member function " + name + " of a test class is defined outside it: write test before its definition (design.md 8.7)");
  };
  if (look.overloads)
    for (const Entry& e : *look.overloads)
      compare(e.decl);
  else
    compare(look.decl);
}

// Until 2026-12-01 such a specialisation was a function of its own, which a call of the name with any arguments ran:
// beside `template<> i32 times<3>(i32)` and `template<> i32 times<4>(i32)` and no template, `times<4>(10)` was 30,
// silently; the converter had dropped Unreal's declared-only `template<ENameCase S> FNameHash HashName(FNameStringView);`.
// Only an unqualified name of a function's own (a member's is the class's to find, isMemberSpecialization).
auto GlobalScope::Impl::Walker::checkSpecializesTemplate(FunctionDecl* f) -> void
{
  if (!Impl::isFunctionSpecialization(f) || !f->body || activeSubst || probing || !file || file->isImported || f->name.parts.size() != 1 ||
      f->name.last().special != 0 || f->name.last().symbol == UINT32_MAX || (f->parent && f->parent->kind == NodeKind::ClassDecl) ||
      inGenericTemplate() || impl.specializedTemplateOf(f))
    return;
  std::string name(symbols.name(f->name.last().symbol));
  impl.reportCheckerError(file, f->token, "an explicit specialization of " + name + " (`template<>`), but no function template " + name +
                                              " of its scope has its type: declare the template it specializes (a declaration without a body is one), "
                                              "or drop `template<>` for a function of its own");
}

auto GlobalScope::Impl::Walker::checkDefinedOnce(FunctionDecl* f) -> void
{
  // (an instance's own member, `template<> int Converter<double>::kind() const`, is no second
  // definition of the template's: isMemberSpecialization)
  if (!f->body || activeSubst || probing || !file || file->isImported || !f->templateParams.empty() || f->condition ||
      f->name.empty() || Impl::isFunctionSpecialization(f) || Impl::isMemberSpecialization(f) || inGenericTemplate())
    return;
  // (not recorded as what f's walk reads: a compile server's build would walk f again for every
  // overload added to its name, and its codegen then emitted f twice. So an edit that adds a
  // definition before an unchanged one is not reported by the server's build: clang rejects the
  // two definitions, a build from scratch reports them.)
  RecordInto none(nullptr);
  Scope* home = impl.homeScope(f);
  if (!home)
    return;
  // A constructor is no entry of its class's name: its overloads are the class's constructors
  // (`C(int a)` and `C(int b)` reached clang as an "invalid redefinition" until 2026-11-22).
  std::vector<Entry> constructors;
  Lookup look;
  if (f->flags & DF_Constructor)
  {
    if (home->kind != ScopeKind::Class || !home->owner || home->owner->kind != NodeKind::ClassDecl)
      return;
    for (Decl* m : static_cast<ClassDecl*>(home->owner)->members)
      if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor))
        constructors.push_back({m, nullptr});
    look.overloads = &constructors;
  }
  else
  {
    uint32_t symbol = impl.functionSymbol(f->name);
    if (symbol == UINT32_MAX || !impl.lookupInScope(home, symbol, look, 0, false) || !look.overloads)
      return;
  }
  auto before = [](const FunctionDecl* a, const FunctionDecl* b) // a's definition comes first
  {
    uint32_t fa = a->file ? a->file->index : 0, fb = b->file ? b->file->index : 0;
    return fa != fb ? fa < fb : a->token < b->token;
  };
  const FunctionDecl* first = nullptr;
  for (const Entry& e : *look.overloads)
  {
    if (!e.decl || e.decl == f || e.decl->kind != NodeKind::FunctionDecl)
      continue;
    auto* g = static_cast<FunctionDecl*>(e.decl);
    // [except.spec] 4: every declaration of a function says the same (an instance's conditions are
    // compared where they are known, none of a template's here).
    if (!g->body && !impl.isCFunction(f) && f->templateParams.empty() && !inGenericTemplate() && impl.sameFunction(f, g) &&
        impl.isNoexcept(f, activeSubst) && impl.isNoexcept(g, activeSubst) && impl.isNoexcept(f, activeSubst) != impl.isNoexcept(g, activeSubst))
      impl.reportCheckerError(file, f->token, "the function " + impl.namePartText(f->name.last()) + " says otherwise of noexcept than its declaration at " + Impl::locationOf(g->file, g->token));
    if (g->body && g->templateParams.empty() && !g->condition && !Impl::isFunctionSpecialization(g) && !Impl::isMemberSpecialization(g) &&
        before(g, f) && (!first || before(g, first)) && !impl.replacedAllocation(g) && !impl.replacedAllocation(f) && impl.sameFunction(f, g))
      first = g;
  }
  if (!first)
    return;
  // (in the same file: its line, which was the text after the place's last ':', the column with
  // --diagnostic-columns and not a line in Visual Studio's form)
  impl.reportCheckerError(file, f->token, "the function " + impl.namePartText(f->name.last()) + " is defined twice (first at " +
                                              Impl::placeFrom(file, first->file, first->token) + ")");
}

auto GlobalScope::Impl::Walker::checkArrayBounds(VariableDecl* v) -> void
{
  if (probing || !file || file->isImported || (v->flags & DF_Typedef) || (inGenericTemplate() && !activeSubst) || undecidedBranches > 0)
    return;
  // (an explicit specialization's static member defined outside its class, `Helper<char>::tabs[This::MAX_TABS + 1]`:
  // under the arguments its name gives the class, as its type is, computeDeclaredType)
  TypeContext c = ctx();
  Subst ofInstance;
  if (!activeSubst && v->name.parts.size() > 1 && v->name.parts[v->name.parts.size() - 2].hasTemplateArgs)
  {
    ofInstance = impl.qualifierSubst(v->name, c, 0, scope);
    if (!ofInstance.pairs.empty())
      c.subst = &ofInstance;
  }
  for (Type* t = v->type; t;)
  {
    if (t->kind == NodeKind::ConstType)
    {
      t = static_cast<ConstType*>(t)->inner;
      continue;
    }
    if (t->kind != NodeKind::ArrayType)
      break;
    auto* a = static_cast<ArrayType*>(t);
    if (a->size)
    {
      Impl::constWhy().clear();
      std::optional<int64_t> n = impl.constEval(a->size, c);
      std::string name = v->name.empty() ? std::string("?") : impl.namePartText(v->name.last());
      if (!n)
      {
        std::string why = Impl::constWhy();
        impl.reportCheckerError(file, a->size->token, "the bound of the array " + name + " is no constant" + (why.empty() ? std::string() : ": " + why));
      }
      else if (*n < 0)
        impl.reportCheckerError(file, a->size->token, "the bound of the array " + name + " is negative (" + std::to_string(*n) + ")");
    }
    t = a->element;
  }
}

auto GlobalScope::Impl::Walker::checkElidedBound(VariableDecl* v, const Ty* declared) -> void
{
  if (probing || !file || file->isImported || !v->init || v->init->kind != NodeKind::BraceInitExpr || !declared || !declared->isKnown() ||
      (inGenericTemplate() && !activeSubst))
    return;
  Type* written = v->type;
  while (written && written->kind == NodeKind::ConstType)
    written = static_cast<ConstType*>(written)->inner;
  const Ty* t = types.unqualified(declared);
  if (!written || written->kind != NodeKind::ArrayType || static_cast<ArrayType*>(written)->size || t->kind != TyKind::Array || !t->inner)
    return;
  if (const Ty* et = types.unqualified(t->inner); et->kind != TyKind::Array && et->kind != TyKind::Class)
    return; // (elements whose braces no value elides: an element for each value, or a string's characters)
  Span<Expr*> values = static_cast<BraceInitExpr*>(v->init)->args;
  size_t count = impl.elementsFromValues(t->inner, values, [&](Expr* x) { return x->ty; }, activeSubst);
  if (count != t->count)
  {
    std::string name = v->name.empty() ? std::string("?") : impl.namePartText(v->name.last());
    impl.reportCheckerError(file, v->token, "the array " + name + " of unknown bound takes " + std::to_string(count) + " elements from its " +
                                                std::to_string(values.size()) + " values, whose braces are elided, but its type was counted with " +
                                                std::to_string(t->count) + " before they were typed: write its bound");
  }
}

auto GlobalScope::Impl::Walker::checkDiscarded(Expr* e) -> void
{
  if (probing || !file || file->isImported || retypingElements)
    return;
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  if (!e || e->kind != NodeKind::CallExpr)
    return;
  auto* c = static_cast<CallExpr*>(e);
  Decl* callee = c->callee && c->callee->kind == NodeKind::NameExpr     ? static_cast<NameExpr*>(c->callee)->resolved
                 : c->callee && c->callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(c->callee)->resolved
                                                                        : nullptr;
  if (!callee || callee->kind != NodeKind::FunctionDecl)
    return;
  auto* f = static_cast<FunctionDecl*>(callee);
  std::string name = f->name.empty() ? std::string("?") : impl.namePartText(f->name.last());
  if (f->attributes & ATTR_NoDiscard)
  {
    reportWarning(c->token, "the result of '" + name + "', which is [[nodiscard]], is discarded");
    return;
  }
  const Ty* t = c->ty && !c->ty->isReference() ? types.unqualified(c->ty) : nullptr;
  if (t && (t->kind == TyKind::Class || t->kind == TyKind::Enum) && t->decl && (t->decl->attributes & ATTR_NoDiscard))
    reportWarning(c->token, "the result of '" + name + "', a " + types.toString(t, &symbols) + ", which is [[nodiscard]], is discarded");
}

auto GlobalScope::Impl::Walker::noteDeprecatedCall(FunctionDecl* f, Node* at) -> void
{
  if (!f || !(f->attributes & ATTR_Deprecated) || probing || !file || file->isImported || retypingElements || !at)
    return;
  std::string why;
  if (f->file && f->file->tokens)
    for (const auto& [d, token] : f->file->deprecations)
      if (d == f && token < f->file->tokens->size())
      {
        const Token& t = (*f->file->tokens)[token];
        if (size_t(t.offset) + t.length <= f->file->text.size())
          why = std::string(f->file->text.substr(t.offset, t.length));
        if (why.size() >= 2 && why.front() == '"' && why.back() == '"')
          why = why.substr(1, why.size() - 2); // (the literal's text, as C++ compilers quote it)
      }
  std::string name = f->name.empty() ? std::string("?") : impl.namePartText(f->name.last());
  reportWarning(at->token, "'" + name + "' is deprecated" + (why.empty() ? std::string() : ": " + why));
}

auto GlobalScope::Impl::Walker::inClassWithParameterBase() -> bool
{
  for (Scope* s = scope; s; s = s->parent)
    if (s->kind == ScopeKind::Class && !s->baseTypes.empty())
    {
      impl.ensureBases(s, 0);
      if (s->baseScopes.size() < s->baseTypes.size())
        return true;
    }
  return false;
}

auto GlobalScope::Impl::Walker::unknown(Why why) -> const Ty*
{
  if (stats.collectWhy && current && file)
  {
    uint32_t symbol = UINT32_MAX;
    switch (current->kind)
    {
      case NodeKind::NameExpr:
        if (!static_cast<NameExpr*>(current)->name.empty())
          symbol = static_cast<NameExpr*>(current)->name.last().symbol;
        break;
      case NodeKind::MemberExpr:
        if (!static_cast<MemberExpr*>(current)->member.empty())
          symbol = static_cast<MemberExpr*>(current)->member.last().symbol;
        break;
      case NodeKind::CallExpr:
        if (Expr* callee = static_cast<CallExpr*>(current)->callee)
        {
          if (callee->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(callee)->name.empty())
            symbol = static_cast<NameExpr*>(callee)->name.last().symbol;
          else if (callee->kind == NodeKind::MemberExpr && !static_cast<MemberExpr*>(callee)->member.empty())
            symbol = static_cast<MemberExpr*>(callee)->member.last().symbol;
        }
        break;
      case NodeKind::BinaryExpr:
        if (!static_cast<BinaryExpr*>(current)->isKeyword && static_cast<BinaryExpr*>(current)->op < uint32_t(P::Count))
          symbol = impl.opSymbols[static_cast<BinaryExpr*>(current)->op];
        break;
      case NodeKind::UnaryExpr:
        if (!static_cast<UnaryExpr*>(current)->isKeyword && static_cast<UnaryExpr*>(current)->op < uint32_t(P::Count))
          symbol = impl.opSymbols[static_cast<UnaryExpr*>(current)->op];
        break;
      default:
        break;
    }
    uint64_t key = uint64_t(why) << 56 | uint64_t(activeSubst ? 1 : 0) << 55 | uint64_t(uint8_t(current->kind)) << 32 | symbol;
    auto [it, inserted] = stats.why.emplace(key, ResolveStats::WhySite{file, current->token, 0});
    ++it->second.count;
  }
  switch (why)
  {
    case Why::Name: ++stats.unknownName; break;
    case Why::Base: ++stats.unknownBase; break;
    case Why::Member: ++stats.unknownMember; break;
    case Why::Overload: ++stats.unknownOverload; break;
    case Why::Deduction: ++stats.unknownDeduction; break;
    case Why::AutoReturn: ++stats.unknownAutoReturn; break;
    case Why::Unsupported: ++stats.unknownUnsupported; break;
    case Why::Operator: ++stats.unknownOperator; break;
    case Why::Auto: ++stats.unknownAuto; break;
    default: break;
  }
  return types.unknown();
}

auto GlobalScope::Impl::Walker::settledCalleeType(Expr* e, const Ty* t) -> const Ty*
{
  if (t->kind != TyKind::Function || !t->inner || !impl.containsAuto(t->inner) ||
      (e->kind != NodeKind::NameExpr && e->kind != NodeKind::MemberExpr))
    return t;
  Decl* d = e->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(e)->resolved : static_cast<MemberExpr*>(e)->resolved;
  if (!d || d->kind != NodeKind::FunctionDecl || !d->templateParams.empty() || !static_cast<FunctionDecl*>(d)->body)
    return t;
  for (Decl* p = d->parent; p; p = p->parent)
    if ((p->kind == NodeKind::ClassDecl || p->kind == NodeKind::FunctionDecl) && !p->templateParams.empty())
      return t; // in a template: its instantiation's arguments decide
  // Through the function's one instance, never through what its own file's walk cached: that is
  // there or not by which file was walked first, and the instance then walked or not.
  const Ty* r = instantiateFunction(static_cast<FunctionDecl*>(d), Subst{}, true, nullptr);
  return r && r->isKnown() && !impl.containsAuto(r) ? types.functionLike(t, r, t->args) : t;
}

auto GlobalScope::Impl::Walker::record(Expr* e, const Ty* t) -> const Ty*
{
  if (!t)
    t = types.unknown();
  t = settledCalleeType(e, t);
  e->ty = t;
  if (!t->isKnown())
    ++stats.exprsUnknown;
  else if (types.isDependent(t))
    ++stats.exprsDependent;
  else
    ++stats.exprsTyped;
  if (!impl.whyAt.empty() && file)
    traceAt(e, t);
  return t;
}

auto GlobalScope::Impl::Walker::traceAt(Expr* e, const Ty* t) -> void
{
  const std::string& path = file->path;
  auto inFile = [&](const std::string& want) { return path.size() >= want.size() && path.compare(path.size() - want.size(), want.size(), want) == 0; };
  bool anyInFile = false;
  for (const auto& [want, wantLine] : impl.whyAt)
    anyInFile = anyInFile || inFile(want);
  if (!anyInFile)
    return;
  const Token& tk = tokens[std::min<size_t>(e->token, tokens.size() - 1)];
  uint32_t line = 1 + uint32_t(std::count(text.begin(), text.begin() + std::min<size_t>(tk.offset, text.size()), '\n'));
  bool wanted = false;
  for (const auto& [want, wantLine] : impl.whyAt)
    wanted = wanted || (wantLine == line && inFile(want));
  if (!wanted)
    return;
  // An operator's or a destructor's name part has no symbol of its own (`operator-(a, b)`).
  auto partName = [&](const NamePart& part)
  {
    if (part.special == 2 && part.opToken < uint32_t(P::Count))
      return std::string(symbols.name(impl.opSymbols[part.opToken]));
    if (part.special == 3)
      return std::string("operator <conversion>");
    std::string name = part.symbol == UINT32_MAX ? "?" : std::string(symbols.name(part.symbol));
    return part.special == 1 ? "~" + name : name;
  };
  std::string what = nodeKindName(e->kind);
  if (e->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(e)->name.empty())
    what += " " + partName(static_cast<NameExpr*>(e)->name.last());
  else if (e->kind == NodeKind::MemberExpr && !static_cast<MemberExpr*>(e)->member.empty())
    what += " ." + partName(static_cast<MemberExpr*>(e)->member.last());
  std::string inst;
  if (activeSubst)
    for (const Subst::Pair& p : activeSubst->pairs)
      inst += (inst.empty() ? " [" : ", ") + types.toString(p.type, &symbols);
  fprintf(stderr, "why-at %s:%u %s at '%.*s' -> %s%s%s\n", path.c_str(), line, what.c_str(), int(std::min<uint32_t>(tk.length, 40)),
          text.data() + tk.offset, types.toString(t, &symbols).c_str(), inst.c_str(), inst.empty() ? "" : "]");
}

auto GlobalScope::Impl::Walker::ctx() const -> TypeContext
{
  TypeContext c{scope, &locals, activeSubst, &tokens, text};
  c.elementPacks = elementPacks;
  c.elementIndex = elementIndex;
  c.wholePacks = expansionWhole; // (one element of an expansion typed: the packs whole, for the class's own name and sizeof...)
  return c;
}

auto GlobalScope::Impl::Walker::argsConcrete(TypeTable& types, const Ty* t) -> bool
{
  if (!t || t->kind != TyKind::Class || t->args.empty())
    return false;
  for (const Ty* a : t->args)
    if (!a->isKnown() || types.isDependent(a))
      return false;
  return true;
}

auto GlobalScope::Impl::Walker::memberInstanceSubst(FunctionDecl* f, Decl* cls, const Subst& classSubst) -> Subst
{
  // Out-of-line members carry their own template parameter list; map it positionally.
  Subst merged = classSubst;
  if (cls && f->templateParams.size() == cls->templateParams.size() && f->parent != cls)
    for (size_t i = 0; i < f->templateParams.size(); ++i)
      if (const Ty* t = classSubst.find(cls->templateParams[i]))
        merged.pairs.push_back({f->templateParams[i], t});
  return merged;
}

auto GlobalScope::Impl::Walker::checkMemberBody(Walker& sub, FunctionDecl* f, const Subst& classSubst, Impl::InstanceRecord* claimed) -> void
{
  Decl* cls = sub.scope->owner;
  Subst merged = memberInstanceSubst(f, cls, classSubst);
  bool producer = claimed != nullptr;
  Impl::InstanceRecord* inst = claimed;
  if (claimed)
    claimed->owner = std::this_thread::get_id(); // (claimed by the walk that used it: typed here)
  else
    inst = impl.claimInstance(f, merged, sub.thisType, producer);
  if (!producer)
    return;
  RecordInto into(&inst->deps); // what typing the instance reads is its own
  FunctionDecl* copy = impl.copyInstance(f, sub.scope, merged);
  inst->body = copy;
  // Walked by a walker of its own, as sub would walk it, so that its statistics are its own: a
  // compile server checks an instance again when its template's body changes (step 4).
  // A member defined out of its class in another file (`template <typename T> i32 Box<T>::count() { ... }`) is walked
  // with that file's tokens: its errors, the places its statistics name and the text a fix is written from are that
  // file's. Until 2026-12-02 its instance was walked with its class's file's tokens, the body's token numbers read in
  // the wrong file: an error was reported at another line of the class's file or past its end, and a braced argument's
  // fix read a token past the end of that file's tokens (OpenTTD's base_media_func.h, BaseMedia's members).
  const ParsedFile* bodyFile = f->file && f->file->tokens && f->file != sub.file ? f->file : sub.file;
  ResolveStats mine;
  mine.fileIndex = bodyFile != sub.file ? bodyFile->index : sub.stats.fileIndex;
  mine.collectWhy = sub.stats.collectWhy;
  Walker member(impl, mine, bodyFile != sub.file ? *bodyFile->tokens : sub.tokens, bodyFile != sub.file ? bodyFile->text : sub.text);
  member.file = bodyFile;
  FileOfLookups walkedFile(bodyFile);
  member.scope = sub.scope;
  member.thisType = sub.thisType;
  member.activeSubst = &merged;
  member.instantiationDepth = sub.instantiationDepth;
  member.requestFile = sub.requestFile;
  member.requestToken = sub.requestToken;
  member.rootFile = sub.rootFile;
  member.rootToken = sub.rootToken;
  member.current = sub.current;
  member.locals.items = sub.locals.items;
  if (f->parent != cls)
    for (Decl* p : f->templateParams)
      member.locals.push(static_cast<TemplateParamDecl*>(p)->name, p);
  if (recordingDependencies)
  {
    auto r = std::make_unique<Impl::InstanceRecord::Recheck>();
    r->member = true;
    r->source = f;
    r->scope = member.scope;
    r->thisType = member.thisType;
    r->subst = merged;
    r->locals = member.locals.items;
    r->file = member.file;
    r->depth = member.instantiationDepth;
    r->requestFile = member.requestFile;
    r->requestToken = member.requestToken;
    r->rootFile = member.rootFile;
    r->rootToken = member.rootToken;
    r->fileIndex = mine.fileIndex;
    r->collectWhy = mine.collectWhy;
    inst->recheck = std::move(r);
  }
  inst->rootFile = member.rootFile;
  inst->rootToken = member.rootToken;
  member.returnFrames.push_back(nullptr);
  member.walkDecl(copy);
  const Ty* deduced = member.returnFrames.back();
  member.returnFrames.pop_back();
  if (deduced)
    inst->deducedReturn = impl.deducedShape(copy->returnType && !copy->trailingReturn ? member.typeOf(copy->returnType) : nullptr, deduced);
  mine.instExprsTyped += mine.exprsTyped;
  mine.instExprsDependent += mine.exprsDependent;
  mine.instExprsUnknown += mine.exprsUnknown;
  impl.addInstanceStats(mine, inst); // counted once, whoever asked (Impl::instanceStatsTotal)
  ++impl.instBodies;
  inst->counted |= 1;
  markBuilt(inst->state);
}

auto GlobalScope::Impl::Walker::instantiateClass(const Ty* classTy, bool allMembers) -> void
{
  if (instantiationDepth > maxInstantiationDepth || !argsConcrete(types, classTy) || !classTy->decl || !classTy->decl->ownScope)
    return;
  for (const Ty* a : classTy->args)
    if (impl.holdsText(a) && current && classTy->decl->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(classTy->decl)->name.empty())
    {
      // `Vector<Text>`: its instance would keep the Text past the call (design.md 14).
      reportTextError(current->token, impl.isTextClosure(a) ? "a lambda capturing a Text cannot be stored (design.md 14)"
                                                            : textStored("an argument of " + std::string(symbols.name(static_cast<ClassDecl*>(classTy->decl)->name.last().symbol))));
      break;
    }
  if (!classTy->decl->isTemplate || classTy->decl->templateParams.empty())
    return;
  bool producer;
  Impl::Instantiation* inst = impl.claimClass(classTy, producer);
  if (!producer && !allMembers)
    return; // Done or being done by someone else; nothing here needs its result.
  // (An explicit instantiation of an instance made already: its other members now, each body once.)
  std::optional<RecordInto> into;
  if (producer)
    into.emplace(&inst->deps); // what checking the instance reads is its own
  Scope* cls = classTy->decl->ownScope;
  if (impl.queueMemberBodies.load(std::memory_order_relaxed))
  {
    // While the files are resolved: the instance's member bodies a task for whichever worker
    // is free (Impl::MemberTask), not a weight on the thread that happened to ask first.
    const ParsedFile* askedIn = current && file ? file : nullptr;
    uint32_t askedAt = askedIn ? current->token : UINT32_MAX;
    Impl::MemberTask task{classTy, nullptr, askedIn, askedAt, instantiationDepth};
    task.rootFile = activeSubst ? rootFile : askedIn;
    task.rootToken = activeSubst ? rootToken : askedAt;
    task.allMembers = allMembers;
    impl.queueMemberBody(task);
    if (producer)
    {
      markBuilt(inst->state);
    }
    return;
  }
  auto start = std::chrono::steady_clock::now();
  Subst subst = impl.substFor(classTy);
  subCheck(classTy->decl, subst, cls, types.pointer(classTy), [&](Walker& sub) { checkClassMembers(sub, classTy, subst, allMembers); });
  impl.instNanos += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
  if (producer)
  {
    markBuilt(inst->state);
  }
}

auto GlobalScope::Impl::Walker::checkedWithClass(Impl& impl, Decl* m, const Ty* classTy, bool allMembers) -> bool
{
  if (m->kind != NodeKind::FunctionDecl || !static_cast<FunctionDecl*>(m)->body || !m->templateParams.empty())
    return false;
  if (Impl::isMemberSpecialization(static_cast<FunctionDecl*>(m)))
    return impl.memberSpecializationIsFor(static_cast<FunctionDecl*>(m), classTy); // `template<> R Button<RecipeID>::f()`: for its instantiation only
  if (allMembers || (m->flags & (DF_Virtual | DF_Override | DF_Final | DF_Destructor)))
    return true;
  // A copy or move constructor (`Holder(const Holder& other)`, `Holder(Holder&& other)`): code generation runs it wherever an
  // instance is copied or moved, which no call names (a variable's initializer, an argument, a return, the implicit copy of a
  // class holding one), so it is checked with the class, as a destructor is; its errors count where code generation emits it
  // (GlobalScope::functionEmitted). Until 2026-12-01 none was checked: `: held(other.raw)` of a `T held` that two
  // constructors take equally well ran the first, silently.
  auto* f = static_cast<FunctionDecl*>(m);
  return (f->flags & DF_Constructor) && !f->params.empty() && impl.neverConversion(f);
}

auto GlobalScope::Impl::Walker::checkClassMembers(Walker& sub, const Ty* classTy, const Subst& subst, bool allMembers) -> void
{
  auto* c = static_cast<ClassDecl*>(classTy->decl);
  for (Decl* m : membersRead(c))
    if (checkedWithClass(impl, m, classTy, allMembers))
      checkMemberBody(sub, static_cast<FunctionDecl*>(m), subst);
  for (FunctionDecl* f : c->ownScope->outOfLineMembers)
    if (checkedWithClass(impl, f, classTy, allMembers))
      checkMemberBody(sub, f, subst);
}

auto GlobalScope::Impl::Walker::demandMember(FunctionDecl* f, const Subst* classSubst) -> void
{
  if (!f || !classSubst || classSubst->empty() || probing || !f->templateParams.empty() || instantiationDepth > maxInstantiationDepth)
    return;
  Decl* cls = f->parent && f->parent->kind == NodeKind::ClassDecl ? f->parent : impl.owningClassOf(f);
  if (!cls || cls->kind != NodeKind::ClassDecl || !cls->isTemplate || cls->templateParams.empty() || !cls->ownScope)
    return;
  const Ty* classTy = impl.substitute(impl.selfType(cls), *classSubst);
  if (!classTy || classTy->kind != TyKind::Class || classTy->decl != cls || !argsConcrete(types, classTy))
    return;
  FunctionDecl* def = impl.constDefinition(f); // its body: its own, or its out-of-line definition's
  if (!def || !def->body || Impl::isMemberSpecialization(def))
    return;
  // An `auto` member is typed where its type is read, by instantiateFunction, as before.
  if (f->returnType && !f->trailingReturn && Impl::astMentionsAuto(f->returnType))
    return;
  instantiateClass(classTy); // (its class-level checks and the members checked with it, once)
  if (checkedWithClass(impl, def, classTy, false))
    return;
  // Claimed here, by the walk that uses it, with the key the class's check uses (checkMemberBody):
  // the walk records its use of the record (a compile server's rewalk finds it so), and a body
  // claimed before answers at once.
  Subst subst = impl.substFor(classTy);
  bool producer;
  Impl::InstanceRecord* record = impl.claimInstance(def, memberInstanceSubst(def, cls, subst), types.pointer(classTy), producer);
  if (!producer)
    return;
  if (impl.queueMemberBodies.load(std::memory_order_relaxed))
  {
    // Queued for whichever worker is free; a walk that needs it first (a constant evaluation of
    // the member, instantiateFunction) takes it over by its queued flag, never waits for a task
    // no worker may reach (each worker could be the one waiting).
    const ParsedFile* askedIn = current && file ? file : nullptr;
    uint32_t askedAt = askedIn ? current->token : UINT32_MAX;
    record->memberOf = classTy;
    record->owner.store(std::thread::id()); // no thread's until one takes it over (instantiateFunction's recursion check)
    record->queued.store(1);
    Impl::MemberTask task{classTy, def, askedIn, askedAt, instantiationDepth};
    task.rootFile = activeSubst ? rootFile : askedIn;
    task.rootToken = activeSubst ? rootToken : askedAt;
    task.claimedMember = record;
    impl.queueMemberBody(task);
    impl.takeoverTestQueued(record);
    return;
  }
  checkDemandedMember(def, classTy, record);
}

// A constructor of a class template's instance that a construction chose: its member initializers and body are checked in that
// instance, as a member function's body is where it is called (demandMember). Until 2026-12-01 none was: an instance's
// constructor was typed for code generation alone, and what only the checker finds in it passed silently (`: held(x)` of a
// `T held` that two constructors take equally well ran the first, `: small{y}` narrowed). A constructor template, of any
// class: its instance for the arguments, deduced as a call's (returnTypeOfCall), checked as a function template's instance
// is (instantiateFunction), which until 2026-12-01 none was either (`template<typename U> Plain(U u) : held(u) {}` for
// `Plain p(4)` ran Number(i64), silently).
auto GlobalScope::Impl::Walker::demandConstructor(const Ty* c, FunctionDecl* chosen, const std::vector<const Ty*>& argTypes) -> void
{
  if (!chosen || !c || c->kind != TyKind::Class || !c->decl || probing)
    return;
  bool instance = !c->args.empty() && c->decl->isTemplate;
  Subst classSubst = instance ? impl.substFor(c) : Subst{};
  if (chosen->templateParams.empty())
  {
    if (instance)
      demandMember(chosen, &classSubst);
    return;
  }
  // (an inherited constructor template is its base's: not here)
  ClassDecl* def = impl.classDefinition(c);
  if (!def || impl.owningClassOf(chosen) != def || instantiationDepth > 16)
    return;
  const Ty* fnTy = impl.declaredTypeOf(chosen, classSubst.empty() ? nullptr : &classSubst, 0);
  if (!fnTy || fnTy->kind != TyKind::Function)
    return;
  Subst s = classSubst;
  impl.deduceCall(chosen, fnTy, argTypes, s);
  impl.fillDefaultTemplateArgs(chosen, s);
  for (Decl* p : chosen->templateParams)
    if (!s.find(p) && static_cast<TemplateParamDecl*>(p)->isPack)
      s.pairs.push_back({p, types.pack({})}); // (a pack no argument deduces is empty, as code generation deduces it)
  instantiateFunction(chosen, s, false, classSubst.empty() ? nullptr : &classSubst);
}

// Whether class def declares a constructor template (whose instances demandConstructor checks, a plain class's too).
auto GlobalScope::Impl::Walker::declaresConstructorTemplate(ClassDecl* def) -> bool
{
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor) && !m->templateParams.empty())
      return true;
  return false;
}

// The default construction of class t (`Holder<Number> h;`, `Holder<Number>()`, a member or base a constructor leaves to it):
// its default constructor, where one of a class template's instance is declared with a body or is a constructor template
// (demandConstructor); where the default constructor is implicit or defaulted, the default construction of each member it
// leaves to its own (one without a default member initializer) and of each base, as code generation emits it ([class.default.ctor]
// 4: an implicitly defined default constructor default-initializes them). Until 2026-12-01 those were not: `Owner2 o;` of a class
// declaring no constructor, holding a Box<Number> whose `Box() : held(2)` two constructors take equally well, ran the first,
// silently. A class's members once per walker (implicitDefaults).
auto GlobalScope::Impl::Walker::demandDefaultConstruction(const Ty* t) -> void
{
  if (!t || probing || t->isReference())
    return;
  t = types.unqualified(t);
  while (t->kind == TyKind::Array && t->inner)
    t = types.unqualified(t->inner);
  if (t->kind != TyKind::Class || !t->decl || !t->isKnown() || types.isDependent(t) || Impl::mentionsUnknown(t) || Impl::lambdaOf(t))
    return;
  ClassDecl* def = impl.classDefinition(t);
  if (!def || def->keyword == Kw::union_ || def->isTypedUnion)
    return;
  bool instance = !t->args.empty() && t->decl->isTemplate;
  if (FunctionDecl* chosen = impl.chooseConstructor(t, {}, nullptr, nullptr); chosen && !(chosen->flags & DF_Default))
  {
    // (a plain class's default constructor is checked with its class, and so are the members it leaves: one of its
    // constructor templates is not)
    if (instance || !chosen->templateParams.empty())
      demandConstructor(t, chosen, {});
    return;
  }
  if (!implicitDefaults.insert(t).second)
    return;
  Subst subst = instance ? impl.substFor(t) : Subst{};
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef | DF_Extern)) && !static_cast<VariableDecl*>(m)->init)
      demandDefaultConstruction(impl.declaredTypeOf(m, instance ? &subst : nullptr, 0));
  std::vector<const Ty*> bases;
  if (impl.directBases(t, def, bases))
    for (const Ty* b : bases)
      demandDefaultConstruction(b);
}

// The class a base's initializer names, template arguments and all (`: Holder<T>(x)`, `: Leaf<B>(b)` beside a Leaf<A>,
// `: Row<T...>(tail...)` in a partial specialization of Row, `: Base(x)` through an alias): the one its name gives here, as
// code generation finds the base it initializes (Emitter::initializerClass). (Until 2026-12-01 the base's own self type,
// the template's, dependent: no initializer of a class template's base was checked, `: Holder<Number>(1, 2)` nor an
// instance's `: Holder<T>(x)`.)
auto GlobalScope::Impl::Walker::initializedBase(const FunctionDecl::CtorInit& init, Decl* named, uint32_t token) -> const Ty*
{
  // (a name with template arguments by them: a partial specialization's self type names none, `Row/spec` for `Row<T...>`)
  const Ty* own = named && named->kind == NodeKind::ClassDecl && !init.member.last().hasTemplateArgs ? impl.selfType(named) : nullptr;
  if (own && !types.isDependent(own))
    return own;
  NamedType written{};
  written.kind = NodeKind::NamedType;
  written.token = token;
  written.name = init.member;
  const Ty* t = impl.convertType(&written, ctx(), 0);
  return t ? types.unqualified(types.stripRef(t)) : own;
}

// What a constructor leaves to their default constructors: the members its initializers do not name and that have no
// initializer of their own, and the bases they do not name; nothing when it delegates to another constructor, which
// constructs them.
auto GlobalScope::Impl::Walker::demandDefaultConstructed(FunctionDecl* f, const std::vector<Decl*>& namedMembers,
                                                         const std::vector<std::pair<const FunctionDecl::CtorInit*, Decl*>>& namedBases)
    -> void
{
  Decl* cls = impl.owningClassOf(f);
  if (!cls || cls->kind != NodeKind::ClassDecl || probing || inGenericTemplate())
    return;
  const Ty* self = activeSubst ? impl.substitute(impl.selfType(cls), *activeSubst) : impl.selfType(cls);
  if (!self || self->kind != TyKind::Class || !self->isKnown() || types.isDependent(self))
    return;
  // (two names of one class: a forward declaration's and the definition's, an instance's by either)
  auto same = [&](const Ty* a, const Ty* b)
  {
    if (a == b)
      return true;
    if (!a || !b || a->kind != TyKind::Class || b->kind != TyKind::Class || a->args.size() != b->args.size() ||
        impl.classDefinition(a) != impl.classDefinition(b))
      return false;
    for (size_t i = 0; i < a->args.size(); ++i)
      if (a->args[i] != b->args[i])
        return false;
    return true;
  };
  const QualifiedName& own = static_cast<ClassDecl*>(cls)->name;
  std::vector<const Ty*> named;
  for (auto [init, d] : namedBases)
  {
    if (!d || init->isPack)
      return; // (a name not found, another error; a pack's bases, not told apart here)
    if (!own.empty() && init->member.parts.size() == 1 && !init->member.last().hasTemplateArgs && init->member.last().symbol == own.last().symbol)
      return; // `Holder() : Holder(0) {}`
    const Ty* b = initializedBase(*init, d, f->token);
    if (!b || !b->isKnown() || types.isDependent(b) || same(b, self))
      return;
    named.push_back(b);
  }
  for (Decl* m : membersRead(static_cast<ClassDecl*>(cls)))
    if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef | DF_Extern)) &&
        !static_cast<VariableDecl*>(m)->init && std::find(namedMembers.begin(), namedMembers.end(), m) == namedMembers.end())
      demandDefaultConstruction(impl.declaredTypeOf(m, activeSubst, 0));
  std::vector<const Ty*> bases;
  if (impl.directBases(self, static_cast<ClassDecl*>(cls), bases))
    for (const Ty* b : bases)
      if (b && std::none_of(named.begin(), named.end(), [&](const Ty* n) { return same(n, types.unqualified(b)); }))
        demandDefaultConstruction(b);
}

auto GlobalScope::Impl::Walker::checkDemandedMember(FunctionDecl* def, const Ty* classTy, Impl::InstanceRecord* record) -> void
{
  Decl* cls = classTy->decl;
  Subst subst = impl.substFor(classTy);
  subCheck(cls, subst, cls->ownScope, types.pointer(classTy), [&](Walker& sub) { checkMemberBody(sub, def, subst, record); });
}

auto GlobalScope::Impl::Walker::instantiateFunction(FunctionDecl* f, const Subst& subst, bool needReturn, const Subst* classSubst, const Ty* objectType, Impl::InstanceRecord** record) -> const Ty*
{
  for (Decl* p : f->templateParams)
  {
    const Ty* t = subst.find(p);
    if (!t || types.isDependent(t) || !t->isKnown())
      return nullptr;
    // A pack with an element of no type is no instance either: `sumAll(args, 1)` typed for one element of a pack the
    // typing could not see made sumAll<unknown, int>, whose int result (`(0 + ... + a)`) the evaluator deduced the
    // outer sumAll from (5 for 5.75 at compile time, until 2026-11-16).
    if (t->kind == TyKind::Pack)
      for (const Ty* element : t->args)
        if (!element || !element->isKnown() || types.isDependent(element))
          return nullptr;
  }
  // The explicit specialization written for these arguments (`template<> auto make<A>(i32)` of `template<typename T> auto
  // make(i32)`), which a call of them calls (codegen's definitionOf): the return its body deduces, as a plain function's
  // (its one instance). Until 2026-12-01 such a call had the primary's (none without a body: `auto x = make<A>(7);` a
  // local of unknown type, which no check reported; codegen's "a local of unknown type").
  if (needReturn && !classSubst && !f->templateParams.empty())
    if (FunctionDecl* spec = impl.functionSpecializationFor(f, subst); spec && spec != f && spec->body && spec->templateParams.empty())
      return instantiateFunction(spec, Subst{}, true, nullptr, objectType, record);
  // So for a member of a class template's instance with an explicit specialization for it (`template<> auto
  // Box<f64>::get()`), whose body is typed as the instance's member (the class's check claims the same instance):
  // until 2026-12-01 a call had the class template's member's type, and `auto x = d.get();` took 2 of the 2.5 the
  // specialization returns, silently.
  if (needReturn && f->templateParams.empty())
    if (const Subst* forClass = classSubst ? classSubst : &subst; !forClass->empty())
      if (Decl* cls = impl.owningClassOf(f); cls && cls->kind == NodeKind::ClassDecl && !Impl::effectiveParams(cls).empty())
      {
        TemplateArgs classArgs;
        for (const Subst::Pair& pair : forClass->pairs)
          classArgs.pairs.push_back({pair.param, pair.type});
        if (Decl* d = impl.outer->definitionOf(f, classArgs); d && d != f && d->kind == NodeKind::FunctionDecl &&
                                                               Impl::isMemberSpecialization(static_cast<FunctionDecl*>(d)) && static_cast<FunctionDecl*>(d)->body)
        {
          Subst classPart = *forClass;
          return instantiateFunction(static_cast<FunctionDecl*>(d), Subst{}, true, &classPart, objectType, record);
        }
      }
  // A function template declared first and defined later, a member defined after its class (`template<bool B> auto*
  // Net::maybeGet(int) const {...}`) or a free one: the definition's body, the one codegen emits (definitionOf). Until
  // 2026-11-27 only a member whose `auto` return was needed found it, so no other such instance was checked, and the
  // checks only an instance makes (a function argument's braces naming their type) passed it by.
  FunctionDecl* def = f;
  if (!f->body)
    if (Decl* d = impl.outer->definitionOf(f); d && d->kind == NodeKind::FunctionDecl)
      def = static_cast<FunctionDecl*>(d);
  if (!def->body || instantiationDepth > maxInstantiationDepth)
    return nullptr;
  if (classSubst)
    for (const Subst::Pair& pair : classSubst->pairs)
      if (!pair.type->isKnown() || types.isDependent(pair.type))
        return nullptr;
  Subst full = subst;
  if (classSubst)
    for (const Subst::Pair& pair : classSubst->pairs)
      if (!full.find(pair.param))
        full.pairs.push_back(pair);
  // The instance is the definition's under its own parameters, as codegen names it (Emitter::definitionArguments: the
  // declaration's parameters as the definition's, a class template's then its), so that the body checked here is the
  // one emitted and its instance errors count (GlobalScope::functionEmitted); defFull, what the body is walked with,
  // has the declaration's as well.
  Subst key = full;
  if (def != f)
  {
    Span<Decl*> classParams;
    for (Decl* o = impl.owningClassOf(f); o && (o->kind == NodeKind::ClassDecl || o->kind == NodeKind::EnumDecl) && classParams.empty(); o = o->parent)
      classParams = o->templateParams;
    size_t classCount = def->templateParams.size() > f->templateParams.size() ? def->templateParams.size() - f->templateParams.size() : 0;
    if (classCount != classParams.size() || classCount + f->templateParams.size() != def->templateParams.size())
      return nullptr; // (no definition codegen would pair with the declaration's arguments: one of fewer parameters, a generic lambda's)
    std::vector<Subst::Pair> added;
    for (Subst::Pair& pair : key.pairs)
    {
      for (size_t i = 0; i < classCount; ++i)
        if (pair.param == classParams[i])
          added.push_back({def->templateParams[i], pair.type});
      for (size_t i = 0; i < f->templateParams.size(); ++i)
        if (pair.param == f->templateParams[i])
          pair.param = def->templateParams[classCount + i];
    }
    for (const Subst::Pair& pair : added)
      key.pairs.push_back(pair);
  }
  Subst defFull = full;
  for (const Subst::Pair& pair : key.pairs)
    if (!defFull.find(pair.param))
      defFull.pairs.push_back(pair);
  // (the qualifier looked up where the definition is written, not from the walk that asked for the instance: Unreal's
  // `namespace UE::SharedBuffer::Private { template <typename FOps> template <typename FOtherOps> bool
  // TBufferOwnerPtr<FOps>::operator==(...) }` asked for by FSharedBuffer's ==, whose scope has no TBufferOwnerPtr: until
  // 2026-11-28 the body was the asking class's, `this.Owner` its member, "FSharedBuffer::Owner is private")
  Scope* bodyScope = impl.lexicalScopeOf(def);
  if (def->name.parts.size() > 1)
  {
    Scope* asking = std::exchange(scope, bodyScope);
    bodyScope = semanticScopeFor(def, def->name);
    scope = asking;
  }
  const Ty* bodyThis = nullptr;
  if (objectType)
    bodyThis = types.pointer(types.unqualified(types.stripRef(objectType)));
  else if (Decl* cls = enclosingClassDecl(bodyScope))
    bodyThis = types.pointer(impl.substitute(impl.selfType(cls), full));
  ++impl.instRequests;
  bool producer;
  Impl::InstanceRecord* inst = impl.claimInstance(def, key, bodyThis, producer);
  if (record)
    *record = inst;
  if (!producer)
  {
    if (!needReturn)
      return nullptr;
    if (inst->state.load(std::memory_order_acquire) != 2)
    {
      // Queued and not started (by this thread or another): its result is needed now, so
      // this walk takes the check over (never waits for a task no worker may have reached).
      if (inst->queued.exchange(0) == 1)
      {
        if (inst->task)
          return runFunctionInstance(inst, *inst->task);
        checkDemandedMember(const_cast<FunctionDecl*>(static_cast<const FunctionDecl*>(inst->of)), inst->memberOf, inst); // a member a use queued (demandMember)
        return inst->deducedReturn;
      }
      if (inst->owner.load() == std::this_thread::get_id())
        return nullptr; // Recursive auto function (a queued check is no thread's: taken over by another, it is waited for).
      ++impl.instWaits;
      for (int seen = inst->state.load(std::memory_order_acquire); seen != 2; seen = inst->state.load(std::memory_order_acquire))
        inst->state.wait(seen, std::memory_order_acquire); // blocks (C++20 atomic wait) instead of spinning on yield
    }
    return inst->deducedReturn;
  }
  Impl::FunctionInstanceTask task{f, def, key, defFull, bodyScope, bodyThis, current && file ? file : nullptr,
                                  current && file ? current->token : UINT32_MAX, instantiationDepth};
  task.rootFile = activeSubst ? rootFile : task.requestFile;
  task.rootToken = activeSubst ? rootToken : task.requestToken;
  if (!needReturn && impl.queueMemberBodies.load(std::memory_order_relaxed))
  {
    // While the files are resolved: a check nobody waits for is a task for whichever worker
    // is free (docs/compile-speed.md, "The front end in parallel"), not a weight on the file that asked first.
    inst->task = std::make_unique<Impl::FunctionInstanceTask>(std::move(task));
    // No thread's until one takes it over (above: the recursion check). The claim named this thread, and a
    // worker that takes it over names itself only once it runs it: in between, this thread asking for its
    // result (a constant evaluation of the call this walk typed) took it for its own recursion, and the
    // evaluator ran the template's own body, whose `requires { T::mark; }` is no instance's.
    inst->owner.store(std::thread::id());
    inst->queued.store(1);
    impl.queueMemberBody({nullptr, nullptr, nullptr, 0, 0, inst});
    impl.takeoverTestQueued(inst);
    return nullptr;
  }
  return runFunctionInstance(inst, task);
}

auto GlobalScope::Impl::Walker::runFunctionInstance(Impl::InstanceRecord* inst, const Impl::FunctionInstanceTask& t) -> const Ty*
{
  RecordInto into(&inst->deps); // what typing the instance reads is its own
  if (recordingDependencies)
  {
    inst->recheck = std::make_unique<Impl::InstanceRecord::Recheck>();
    inst->recheck->source = t.def;
    inst->recheck->task = std::make_unique<Impl::FunctionInstanceTask>(t);
  }
  inst->owner.store(std::this_thread::get_id());
  // At the depth of the walk that asked for it, whoever runs it (the depth limit decides what
  // is checked, so it must not depend on which walk took a queued check over).
  int savedDepth = std::exchange(instantiationDepth, t.depth);
  struct DepthRestore { int& d; int saved; ~DepthRestore() { d = saved; } } depthRestore{instantiationDepth, savedDepth};
  if (!t.f->templateParams.empty())
    ++impl.instFunctions, inst->counted |= 2; // a function template's (a class template's member claimed here or by its class's check counts as a body either way)
  auto start = std::chrono::steady_clock::now();
  // The instantiation's own copy of f's nodes (its definition's), typed here and kept as its body.
  // One with no arguments at all is a function that is no template, typed before the walk of
  // its file reached it (for its `auto` return): its lambdas are the types that walk gives
  // them, which the code generator emits (`chunkLineByLineScan(...)`'s TransformView).
  FunctionDecl* copy = impl.copyInstance(t.def, t.bodyScope, t.full, t.full.pairs.empty());
  inst->body = copy;
  inst->rootFile = t.rootFile;
  inst->rootToken = t.rootToken;
  const Ty* deduced = nullptr;
  const Ty* pattern = nullptr; // the written `auto&`, `const auto*`...: the deduced type takes its shape
  subCheck(t.def, t.defFull, t.bodyScope, t.bodyThis, [&](Walker& sub)
  {
    if (t.requestFile)
    {
      sub.requestFile = t.requestFile;
      sub.requestToken = t.requestToken;
    }
    sub.rootFile = t.rootFile;
    sub.rootToken = t.rootToken;
    sub.returnFrames.push_back(nullptr);
    sub.walkDecl(copy);
    deduced = sub.returnFrames.back();
    sub.returnFrames.pop_back();
    if (copy->returnType && !copy->trailingReturn)
      pattern = sub.typeOf(copy->returnType);
    ++impl.instBodies;
    inst->counted |= 1;
  }, inst);
  inst->deducedReturn = deduced ? impl.deducedShape(pattern, deduced) : nullptr;
  impl.instNanos += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
  markBuilt(inst->state);
  return inst->deducedReturn;
}

auto GlobalScope::Impl::Walker::reportAmbiguity(const Lookup& l, const QualifiedName& name, uint32_t token) -> void
{
  if (l.injectedAlso && !name.empty() && !name.last().hasTemplateArgs)
  {
    reportInjectedAmbiguity(l, name.last().symbol, token); // (`Box copy;`, `Box{}`)
    return;
  }
  if (reportTwiceReached(l, name, token))
    return;
  if (l.ambiguousIn && !name.empty())
  {
    reportBaseAmbiguity(l, name.last().symbol, token);
    return;
  }
  if (!l.ambiguousWith || !l.decl || !file || name.parts.empty())
    return;
  std::string spelled;
  if (name.parts.size() == 1)
    spelled = impl.symbols.name(name.parts[0].symbol);
  else
  {
    // (a qualified name: one the namespace it names declares none of, which two namespaces its using-directives
    // nominate declare, [namespace.qual] 2: `C::Thing` of `namespace C { using namespace A; using namespace B; }`; until
    // 2026-12-08 the first one's was taken, silently; or one that it and an inline namespace of it declare)
    if (!l.foundIn || l.foundIn->kind != ScopeKind::Namespace)
      return;
    for (size_t i = 0; i < name.parts.size(); ++i)
      if (name.parts[i].symbol != UINT32_MAX)
        spelled += (i == 0 ? "" : "::") + std::string(impl.symbols.name(name.parts[i].symbol));
      else if (i > 0)
        return; // (an operator's or a destructor's name)
  }
  // (two declarations of one namespace, one or both in an inline namespace of it, [namespace.def] 7: no using-directive's;
  // until 2026-12-13 the message said a using-directive reached them, of Blender's sculpt brushes' `LocalData`)
  auto inlineNamespace = [](const Decl* p) { return p && p->kind == NodeKind::NamespaceDecl && static_cast<const NamespaceDecl*>(p)->isInline; };
  auto namespaceOf = [&](const Decl* d) -> const Scope*
  {
    const Decl* p = d->parent;
    while (inlineNamespace(p))
      p = p->parent;
    return p ? p->ownScope : nullptr;
  };
  bool inlineNamespaces = (inlineNamespace(l.decl->parent) || inlineNamespace(l.ambiguousWith->parent)) &&
                          namespaceOf(l.decl) == namespaceOf(l.ambiguousWith);
  impl.reportCheckerError(file, token, "'" + spelled + "' is ambiguous: the one declared at " + impl.locationOf(l.decl->file, l.decl->token) + " and the one at " +
                                           impl.locationOf(l.ambiguousWith->file, l.ambiguousWith->token) +
                                           (inlineNamespaces         ? " (an inline namespace's names are its enclosing namespace's too)"
                                            : name.parts.size() == 1 ? " (a using-directive puts both at one level)"
                                                                     : " (the namespace's using-directives reach both)"));
}

// A class template's name alone in a class with two bases of that template's classes, one a specialization (`struct Two :
// Box<f32>, Box<i16*>`): each base's injected class name is its own class, so the name is ambiguous ([temp.local] 4).
auto GlobalScope::Impl::Walker::reportInjectedAmbiguity(const Lookup& l, uint32_t symbol, uint32_t token) -> void
{
  if (!l.injectedAlso || !file || probing || inGenericTemplate() || replayingRequirements)
    return;
  std::string spelled(impl.symbols.name(symbol));
  std::string message = spelled + " is ambiguous: two bases are classes of the template " + spelled + ", each one named " + spelled +
                        " in the class (write the arguments, " + spelled + "<...>)";
  if (activeSubst)
    reportInInstance(token, message);
  else
    impl.reportCheckerError(file, token, message);
}

// A name whose lookup reached its declaration through two bases (Lookup::twiceIn): ambiguous where the bases are two instances
// of the template whose scope it is in (reportTwoInstances). The template's injected class name with arguments, `Box<i16>`,
// is the template ([temp.local] 4).
auto GlobalScope::Impl::Walker::reportTwiceReached(const Lookup& l, const QualifiedName& name, uint32_t token) -> bool
{
  if (!l.twiceIn || l.ambiguousIn || name.empty())
    return false;
  if (!l.twiceQualifier && name.last().hasTemplateArgs && l.decl && l.decl->kind == NodeKind::ClassDecl && l.foundIn && l.foundIn->owner == l.decl)
    return false;
  uint32_t symbol = l.twiceQualifier && name.parts.size() >= 2 ? name.parts[name.parts.size() - 2].symbol : name.last().symbol;
  return reportTwoInstances(l, &name, symbol, token, nullptr);
}

// The class around the code, as this walk's instance has it: none in a generic template's walk.
auto GlobalScope::Impl::Walker::classAroundCode() -> const Ty*
{
  for (Scope* s = scope; s; s = s->parent)
    if (s->kind == ScopeKind::Class && s->owner && s->owner->kind == NodeKind::ClassDecl)
    {
      const Ty* self = impl.selfType(s->owner);
      if (self && activeSubst)
        self = impl.substitute(self, *activeSubst);
      return self && self->kind == TyKind::Class && !types.isDependent(self) ? self : nullptr;
    }
  return nullptr;
}

// The class whose two bases reach the lookup's declaration (Lookup::twiceIn) as this code sees it: the class the qualifier
// names (`This::make()`, `Two::make()`, `Tpl<i8>::make()`), or a class around the code, or a base of one.
auto GlobalScope::Impl::Walker::twiceInType(const Lookup& l, const QualifiedName* name, uint32_t token) -> const Ty*
{
  Scope* cls = l.twiceIn;
  if (name && name->parts.size() > 1 && !l.twiceQualifier)
  {
    QualifiedName qualifier = *name;
    qualifier.parts.count -= 1;
    NamedType written{};
    written.kind = NodeKind::NamedType;
    written.token = token;
    written.name = qualifier;
    const Ty* q = typeOf(&written);
    q = q ? types.unqualified(types.stripRef(q)) : nullptr;
    if (!q || q->kind != TyKind::Class || !q->isKnown() || types.isDependent(q))
      return nullptr;
    Scope* qs = impl.classScopeOf(q);
    return !qs ? nullptr : qs == cls ? q : impl.instantiationOfBase(q, qs, cls, 0);
  }
  for (Scope* s = scope; s; s = s->parent)
  {
    if (s->kind != ScopeKind::Class || !s->owner || s->owner->kind != NodeKind::ClassDecl)
      continue;
    const Ty* self = impl.selfType(s->owner);
    if (self && activeSubst)
      self = impl.substitute(self, *activeSubst);
    if (!self || self->kind != TyKind::Class || types.isDependent(self))
      return nullptr;
    if (s == cls)
      return self;
    if (const Ty* base = impl.instantiationOfBase(self, s, cls, 0))
      return base;
  }
  return nullptr;
}

// A declaration of a class template's scope, which its instances share, that two bases of a class reach (Lookup::twiceIn):
// two instances of the template (`This::make()` in `struct Two : Box<i8>, Box<i16>`) have two members of the name, so it is
// ambiguous ([class.member.lookup] 6), and their injected class names two classes ([temp.local] 4: `Box::make()`); one
// instance reached through two bases (a diamond) is one class. The lookup, which searches the one scope, found one: until
// 2026-12-12 it was the first base's, silently.
auto GlobalScope::Impl::Walker::reportTwoInstances(const Lookup& l, const QualifiedName* name, uint32_t symbol, uint32_t token, const Ty* self) -> bool
{
  if (!l.twiceIn || !l.twiceOf || !l.twiceOf->owner || !file || probing || inGenericTemplate() || replayingRequirements || symbol == UINT32_MAX)
    return false;
  if (!self)
    self = twiceInType(l, name, token);
  if (!self || self->kind != TyKind::Class || types.isDependent(self) || impl.classScopeOf(self) != l.twiceIn)
    return false;
  std::vector<const Ty*> instances;
  impl.instantiationsOfBase(self, l.twiceIn, l.twiceOf->owner, 0, instances);
  if (instances.size() < 2)
    return false;
  std::string spelled(impl.symbols.name(symbol));
  auto named = [&](const Ty* t)
  {
    std::string written = kppSpelling(t);
    return written.empty() ? types.toString(t, &impl.symbols) : written;
  };
  std::string message = l.twiceQualifier ? spelled + " is ambiguous: two bases are classes of the template " + spelled + ", each one named " + spelled +
                                               " in the class (write the arguments, " + spelled + "<...>)"
                                         : "the member " + spelled + " is ambiguous: both bases " + named(instances[0]) + " and " + named(instances[1]) +
                                               " have one";
  if (activeSubst)
    reportInInstance(token, message);
  else
    impl.reportCheckerError(file, token, message);
  return true;
}

auto GlobalScope::Impl::Walker::reportBaseAmbiguity(const Lookup& l, uint32_t symbol, uint32_t token) -> void
{
  if (!l.ambiguousIn || !l.foundIn || !file || probing || inGenericTemplate() || symbol == UINT32_MAX)
    return;
  auto className = [&](Scope* s)
  {
    if (s && s->owner && s->owner->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(s->owner)->name.empty())
      return std::string(impl.symbols.name(static_cast<ClassDecl*>(s->owner)->name.last().symbol));
    return std::string("?");
  };
  impl.reportCheckerError(file, token, "the member " + std::string(impl.symbols.name(symbol)) + " is ambiguous: both bases " + className(l.foundIn) +
                                           " and " + className(l.ambiguousIn) + " have one");
}

auto GlobalScope::Impl::Walker::resolveTypeName(NamedType* t) -> void
{
  if (t->name.empty())
    return;
  Lookup l = impl.lookupTypeName(t, scope, &locals, 0, activeSubst, elementPacks, elementIndex);
  reportAmbiguity(l, t->name, t->token);
  noteImplicitMember(t, t->name, l, false); // (a constant the parser read as a type: `Box<limit>`, `sizeof(limit)`)
  bareMemberRule(t, t->name, l, false); // (the lookup gave the global already: what is left is the error)
  if (l.found == Found::Local && l.decl && l.decl->when && t->name.parts.size() == 1)
  {
    // A local alias, class or enumeration a `when` declares (design.md 19): the one of the name
    // that exists here (convertType takes it from resolved), or the error that none does.
    bool undecided = false;
    Decl* named = whenUse(t->name.parts[0].symbol, t->token, l.decl, undecided);
    if (!named)
    {
      t->resolved = nullptr;
      return;
    }
    l.decl = named;
    l.scope = named->ownScope;
  }
  // A name an earlier walk found among its function's local aliases, classes and enumerations, walked
  // again where those are not in scope (a copy typed on its own: typeOfSignatureExpression's probe,
  // which deduces a call's template arguments at compile time), names that declaration still, not
  // what the scope declares of the name: gcd's `using C = GcdType<M, N>;`, in `unsignedMagnitude(
  // static_cast<C>(m))`, deduced a program's class C (D, 2026-11-06).
  if (l.found != Found::Local && t->resolved && t->name.parts.size() == 1 && t->resolved->parent && t->resolved->parent->kind == NodeKind::FunctionDecl &&
      (t->resolved->kind == NodeKind::UsingAliasDecl || t->resolved->kind == NodeKind::ClassDecl || t->resolved->kind == NodeKind::EnumDecl ||
       (t->resolved->kind == NodeKind::VariableDecl && (t->resolved->flags & DF_Typedef))))
  {
    l.found = Found::Local;
    l.decl = t->resolved;
    l.scope = t->resolved->ownScope;
  }
  t->resolved = l.decl;
  if (l.found == Found::No)
  {
    if (t->name.parts.size() == 1 && impl.builtinByName(t->name.parts[0].symbol))
      ++stats.typesBuiltinByName;
    else if (impl.typeTraitPart(t->name, scope, &locals, 0))
      ++stats.typesResolved; // RemoveConst<T> and friends
    else
    {
      ++stats.typesUnresolved;
      countUnresolved(t->name, t->token);
      // A type name nothing declares is an error where it is written, as an undeclared name is
      // (not `class X` in a template argument, which declares X; not a value trait, isConst<T>,
      // written where a type may be). In a template's own walk too, used or not, as C++'s first
      // phase has it and as a value's name is (reportUndeclared: not in a class with a base its
      // parameters decide, whose members only the instance knows; not a member of a class a type
      // names, `decltype(t.make())::made`, the member lookup's). A function template's signature
      // since 2026-11-10 (an instance's walk of it reports into no body, reportInInstance: a call's
      // type was unknown and codegen's error about what took it), the rest of a template since the
      // converter dropped cxxopts' stringstream_parser, the converted game's one such name.
      if (!t->elaborated && !impl.boolTraitPart(t->name, scope, &locals, 0) &&
          (!inGenericTemplate() || inSpecializationPattern || undeclaredSink || !t->name.typeQualifier))
        reportUndeclared(t->name, t->token);
    }
  }
  else if (l.found == Found::Dependent)
    ++stats.typesDependent;
  else
    ++stats.typesResolved;
  // (before the checks, which convert them: `std::Array<i16, std::size(spans)>` picks among Array's specializations by
  // the call, whose names its walk resolves, onlyCallReading)
  for (const NamePart& part : t->name.parts)
    for (Node* arg : part.templateArgs)
      walkTemplateArgument(arg);
  checkTemplateArgumentCount(t, l);
  if (!checkArgumentKinds(t, l)) // (one of the other kind: no class of its arguments to check further)
  {
    checkValueArgumentsFit(t, l);
    checkClassConstraints(t, l);
    checkSpecializationTie(t, l);
  }
  if (!inGenericTemplate())
    checkQualifierTies(t->name, t->token); // `S<const long, long*>::Inner x;`
  checkUndecidedMember(t, l);
}

auto GlobalScope::Impl::Walker::checkSpecializationTie(NamedType* t, const Lookup& l) -> void
{
  const NamePart& last = t->name.last();
  if (!last.hasTemplateArgs || !l.decl || !l.overloads || !file || inGenericTemplate())
    return;
  Decl* primary = impl.primaryOf(*l.overloads);
  if (!primary || primary->kind != NodeKind::ClassDecl || !(primary->attributes & ATTR_Specialized))
    return;
  std::vector<const Ty*> args;
  TemplateParamDecl* undecided = nullptr; // (the first value parameter whose argument is no constant the checker could evaluate)
  std::string why;
  EarlierArguments earlier;
  for (size_t i = 0; i < last.templateArgs.size(); ++i)
  {
    auto* p = static_cast<TemplateParamDecl*>(impl.parameterFor(primary, i));
    Impl::constWhy().clear();
    const Ty* a = impl.templateArgument(last.templateArgs[i], p, ctx(), 0, earlier.get());
    earlier.add(p, a);
    if (a && a->isKnown() && types.isDependent(a))
      return;
    if ((!a || !a->isKnown()) && !undecided && p && !p->isType && p->name != UINT32_MAX)
    {
      undecided = p;
      why = Impl::constWhy();
    }
    args.push_back(a ? a : types.unknown());
  }
  if (undecided)
  {
    // `Pick<Owner, IsPod<Owner>::Value>::value` with IsPod's Value no constant (an `__is_pod` kpp has not): which of Pick's
    // classes the arguments pick is not known, so the name names none (typeOfTypeDecl, lookupWritten; until 2026-11-30 the
    // primary's, silently). (A type argument the checker could not resolve has its own error where it is written.)
    const Ty* named = types.classType(primary, Span<const Ty*>{args.data(), uint32_t(args.size())});
    std::string name = impl.debugName(last.symbol);
    reportCheck(t->token, types.toString(named, &symbols) + ": the argument for " + std::string(symbols.name(undecided->name)) + ", which picks among " +
                              name + "'s specializations, is a constant the compiler could not evaluate" + (why.empty() ? std::string() : " (" + why + ")"));
    return;
  }
  for (const Ty* a : args)
    if (!a->isKnown() || types.isDependent(a) || Impl::mentionsUnknown(a))
      return;
  // The parameters not written take their defaults, which pick among the specializations as written arguments do: a default
  // that gives no constant the compiler could evaluate, or no type it could resolve, names none of the classes either. Until
  // 2026-12-14 the lookup's appendDefaultPatterns stopped at it and the name was the primary's, silently: Blender's Eigen,
  // converted, defaulted conservative_resize_like_impl's IsVector to `&& bool(OtherDerived::IsVectorAtCompileTime)`, so its
  // specialization for vectors was never taken, and `bool V = D::Missing` or `typename U = typename D::Missing`, C++'s errors
  // where the name is written, took the primary. (Not a member template of a class template: its defaults may name the
  // enclosing class's arguments, which the lookup has and this check does not.)
  if (Impl::enclosingParamCount(primary) == 0)
  {
    std::vector<const Ty*> full = args;
    TemplateParamDecl* failed = nullptr;
    Impl::constWhy().clear();
    impl.appendDefaultPatterns(primary, full, 0, nullptr, &failed);
    if (failed)
    {
      size_t index = full.size();
      why = failed->isType ? std::string() : Impl::constWhy();
      full.push_back(types.unknown());
      const Ty* named = types.classType(primary, Span<const Ty*>{full.data(), uint32_t(full.size())});
      std::string which = failed->name != UINT32_MAX ? std::string(symbols.name(failed->name))
                                                     : "its parameter " + std::to_string(index + 1);
      std::string what = failed->isType ? "a type the compiler could not resolve" : "a constant the compiler could not evaluate";
      reportCheck(t->token, types.toString(named, &symbols) + ": the default argument for " + which + ", which picks among " +
                                impl.debugName(last.symbol) + "'s specializations, is " + what + (why.empty() ? "" : " (" + why + ")"));
      return;
    }
  }
  std::vector<ClassDecl*> tied;
  impl.matchSpecialization(l, args, 0, &tied);
  if (tied.size() < 2)
    return;
  std::string between;
  for (ClassDecl* c : tied)
  {
    std::vector<const Ty*> patterns;
    std::string written = impl.debugName(last.symbol) + "<";
    if (impl.specializationPatterns(c, primary, patterns, 0))
      for (size_t i = 0; i < patterns.size(); ++i)
        written += (i ? ", " : "") + types.toString(patterns[i], &symbols);
    between += (between.empty() ? "" : " and ") + written + "> (" + Impl::locationOf(c->file, c->token) + ")";
  }
  const Ty* named = types.classType(primary, Span<const Ty*>{args.data(), uint32_t(args.size())});
  impl.reportCheckerError(file, t->token, "the partial specializations of " + types.toString(named, &symbols) + " are ambiguous: " + between);
}

auto GlobalScope::Impl::Walker::checkUndecidedMember(NamedType* t, const Lookup& l) -> void
{
  if (t->name.parts.size() < 2 || !l.decl || !file || inGenericTemplate() ||
      !(l.decl->kind == NodeKind::UsingAliasDecl || (l.decl->kind == NodeKind::VariableDecl && (l.decl->flags & DF_Typedef))))
    return;
  const Ty* named = typeOf(t);
  for (const Ty* q = named ? types.unqualified(named) : nullptr; q && q->kind == TyKind::DependentMember; q = q->inner ? types.unqualified(q->inner) : nullptr)
  {
    const Ty* c = q->inner ? types.unqualified(q->inner) : nullptr;
    if (!c || c->kind != TyKind::Class || !c->decl || c->decl->kind != NodeKind::ClassDecl || !(c->decl->attributes & ATTR_Specialized) ||
        types.isDependent(c))
      continue;
    Span<Decl*> params = c->decl->templateParams;
    for (size_t i = 0; i < c->args.size() && i < params.size(); ++i)
      if (!c->args[i] || !c->args[i]->isKnown())
      {
        auto* p = static_cast<TemplateParamDecl*>(params[i]);
        auto* cls = static_cast<ClassDecl*>(c->decl);
        std::string which = p->name != UINT32_MAX ? "the argument for " + std::string(symbols.name(p->name)) : "argument " + std::to_string(i + 1);
        std::string name = cls->name.empty() ? std::string("?") : std::string(symbols.name(cls->name.last().symbol));
        reportCheck(t->token, "the type " + types.toString(named, &symbols) + ": " + which + ", which picks among " + name + "'s specializations, is " +
                                  (p->isType ? "a type the compiler could not resolve" : "a constant the compiler could not evaluate"));
        return;
      }
  }
}

auto GlobalScope::Impl::Walker::checkQualifierTies(const QualifiedName& name, uint32_t token) -> void
{
  for (size_t i = 0; i + 1 < name.parts.size(); ++i)
  {
    if (!name.parts[i].hasTemplateArgs)
      continue;
    NamedType qualifier{};
    qualifier.kind = NodeKind::NamedType;
    qualifier.token = token;
    qualifier.name = name;
    qualifier.name.parts.count = uint32_t(i + 1);
    Lookup l = lookupHere(qualifier.name);
    checkTemplateArgumentCount(&qualifier, l); // `Box<i32, i32>::size`
    if (checkArgumentKinds(&qualifier, l)) // `Box<5>::size`
      continue;
    checkValueArgumentsFit(&qualifier, l); // `Small<300>::value()`
    checkClassConstraints(&qualifier, l); // `C<double>::v()`, `S<double>::Inner::w()`
    checkSpecializationTie(&qualifier, l);
  }
}

auto GlobalScope::Impl::Walker::checkClassConstraints(NamedType* t, const Lookup& l) -> void
{
  const NamePart& last = t->name.last();
  if (!last.hasTemplateArgs || !l.decl || !file || inGenericTemplate())
    return;
  Decl* def = l.decl->kind == NodeKind::ClassDecl && l.scope && l.scope->owner && l.scope->kind == ScopeKind::Class ? l.scope->owner : l.decl;
  if (def->kind == NodeKind::ClassDecl && l.overloads)
    if (Decl* primary = impl.primaryOf(*l.overloads))
      def = primary;
  if (def->kind != NodeKind::ClassDecl)
    return;
  auto* klass = static_cast<ClassDecl*>(def);
  bool constrained = klass->requiresClause;
  for (Decl* p : def->templateParams)
    constrained = constrained || impl.typeConstraintOf(static_cast<TemplateParamDecl*>(p), def);
  if (!constrained)
    return;
  const Ty* ty = typeOf(t);
  if (!ty || ty->kind != TyKind::Class || types.isDependent(ty) || Impl::mentionsUnknown(ty))
    return;
  // The primary's parameters with the arguments written (a partial or explicit specialization's type
  // names its own: `template<> class S<String>` has none, its arguments the primary's String).
  Subst s;
  const Ty* shown = ty;
  if (ty->decl == def)
    s = impl.substFor(ty);
  else
  {
    std::vector<const Ty*> args = impl.primaryArgumentsOf(ty, def, 0);
    if (args.empty())
      return;
    shown = types.classType(def, Span<const Ty*>{args.data(), uint32_t(args.size())});
    Span<Decl*> params = Impl::effectiveParams(def); // (a member template's: the enclosing instance's arguments first)
    for (size_t i = 0; i < params.size() && i < args.size(); ++i)
    {
      auto* tp = static_cast<TemplateParamDecl*>(params[i]);
      if (tp->isPack && i + 1 == params.size()) // (an enclosing template's pack is one argument, a Pack)
      {
        s.pairs.push_back({tp, types.pack(Span<const Ty*>{args.data() + i, uint32_t(args.size() - i)})});
        break;
      }
      s.pairs.push_back({tp, args[i]});
    }
  }
  for (Decl* p : def->templateParams)
  {
    auto* tp = static_cast<TemplateParamDecl*>(p);
    VariableDecl* concept_ = impl.typeConstraintOf(tp, def);
    if (!concept_)
      continue;
    std::optional<bool> holds = impl.typeConstraintHolds(tp, def, s, 0);
    const Ty* arg = s.find(tp);
    if (holds && *holds)
      continue;
    if (!holds && (!arg || !arg->isKnown() || types.isDependent(arg) || Impl::mentionsUnknown(arg)))
      continue;
    // In a requirement's probe the name does not form, so the requirement is not satisfied ([temp.names] 8, [expr.prim.req]
    // 2: `requires { Box<T>{}; }` is false for a T that Box's constraint refuses); until 2026-11-29 an error there too.
    if (probing)
    {
      ++probeErrors;
      return;
    }
    std::string param(symbols.name(tp->name));
    std::string named = types.toString(shown, &symbols);
    std::string concept_name = concept_->name.empty() ? std::string("its concept") : impl.debugName(concept_->name.last().symbol);
    impl.reportCheckerError(file, t->token, holds ? named + ": " + param + " = " + types.toString(arg, &symbols) + " does not satisfy " + concept_name
                                                  : named + ": the constraint " + concept_name + " on " + param + " cannot be evaluated for " +
                                                      types.toString(arg, &symbols));
    return;
  }
  // Its requires clause (`template<class T> requires (sizeof(T) <= 4) struct S`), conjoined after the
  // parameters' constraints ([temp.constr.decl] 3); until 2026-11-08 it was never checked: S<double>
  // compiled where clang says "constraints not satisfied for class template 'S'".
  if (!klass->requiresClause)
    return;
  std::optional<bool> holds = impl.constraintValue(klass->requiresClause, def, s);
  if (holds && *holds)
    return;
  for (const auto& pair : s.pairs)
    if (!holds && (!pair.type || !pair.type->isKnown() || types.isDependent(pair.type) || Impl::mentionsUnknown(pair.type)))
      return;
  if (probing)
  {
    ++probeErrors; // (a requirement naming it is not satisfied, as above)
    return;
  }
  std::string named = types.toString(shown, &symbols);
  impl.reportCheckerError(file, t->token, holds ? named + ": the requires clause of " + impl.debugName(klass->name.last().symbol) + " is not satisfied"
                                                : named + ": the requires clause of " + impl.debugName(klass->name.last().symbol) + " cannot be evaluated");
}

auto GlobalScope::Impl::Walker::checkTemplateArgumentCount(NamedType* t, const Lookup& found) -> void
{
  const NamePart& last = t->name.last();
  if (!last.hasTemplateArgs || !found.decl || !file)
    return;
  Span<Decl*> params;
  size_t enclosing = 0; // (an enclosing class template's, first)
  Decl* def = argumentsTemplate(t, found, params, enclosing);
  if (!def)
    return;
  if (params.empty())
  {
    // `Plain<int>`, `std::StringView<char, CaseInsensitiveCharTraits>`: arguments for a class or an alias that is no
    // template, as in C++ (g++'s "'Plain' is not a template"). Until 2026-12-02 no error said so: the name was a type of
    // its own with the class's members, whose member functions' calls named functions nothing defines (clang's "use of
    // undefined value" in the IR, for OpenTTD's `std::basic_string_view<char, CaseInsensitiveCharTraits>`).
    size_t given = last.templateArgs.size();
    impl.reportCheckerError(file, t->token, impl.debugName(last.symbol) + " is not a template: it takes no template arguments, " + std::to_string(given) +
                                                " given");
    return;
  }
  bool pack = static_cast<TemplateParamDecl*>(params[params.size() - 1])->isPack;
  size_t given = 0;
  for (Node* arg : last.templateArgs)
  {
    if (arg && arg->kind == NodeKind::PackType)
      return; // `X<Args...>`: as many as the pack has, told once it is known
    ++given;
  }
  // Too few as too many ([temp.arg] 4): one of its own parameters after those given with no default argument, on this
  // declaration or on another of the template (`template<class T, class U = int> struct Def;`, templateDefaultHolder),
  // and no pack. Until 2026-11-10 only too many was an error, and `Pair<int>` of `template<class T, class U> struct Pair`
  // codegen's "the layout of Pair<int32>: the member b has an unknown type".
  size_t required = 0;
  for (size_t i = enclosing; i < params.size(); ++i)
  {
    auto* p = static_cast<TemplateParamDecl*>(params[i]);
    bool defaulted = p->isPack || p->defaultArg || (def->kind == NodeKind::ClassDecl && impl.templateDefaultHolder(def, i - enclosing));
    if (!defaulted)
      required = i - enclosing + 1;
  }
  size_t most = params.size() - enclosing;
  if (given >= required && (pack || given <= most))
    return;
  std::string takes = pack ? "at least " + std::to_string(required) : required == most ? std::to_string(most)
                                                                                       : std::to_string(required) + " to " + std::to_string(most);
  bool one = takes == "1" || takes == "at least 1";
  impl.reportCheckerError(file, t->token, impl.debugName(last.symbol) + " takes " + takes + " template argument" + (one ? "" : "s") + ", " +
                                              std::to_string(given) + " given");
}

auto GlobalScope::Impl::Walker::checkValueArgumentsFit(NamedType* t, const Lookup& found) -> void
{
  const NamePart& last = t->name.last();
  if (!last.hasTemplateArgs || !found.decl || !file || file->isImported || (inGenericTemplate() && !activeSubst))
    return;
  Span<Decl*> params;
  size_t first = 0; // (an enclosing class template's: not written here)
  Decl* def = argumentsTemplate(t, found, params, first);
  if (!def)
    return;
  if (std::none_of(params.begin() + std::min(first, params.size()), params.end(),
                   [](Decl* p) { return !static_cast<TemplateParamDecl*>(p)->isType && static_cast<TemplateParamDecl*>(p)->valueType; }))
    return;
  // Each written argument as templateArgument makes it, before normalizeValueArgs converts it to its parameter's type
  // (the arguments before it bound, converted, as a later parameter's type may name them: `Constant<u8, 300>`).
  std::vector<const Ty*> args(first, nullptr);
  Subst earlier;
  for (Node* written : last.templateArgs)
  {
    if (!written || params.size() <= first)
      return;
    size_t at = std::min(args.size(), params.size() - 1);
    auto* p = static_cast<TemplateParamDecl*>(params[at]);
    if (at < args.size() && !p->isPack)
      return; // (one too many: checkTemplateArgumentCount's)
    bool expansion = written->kind == NodeKind::PackType;
    if (expansion && !p->isPack)
      return; // (an expansion's elements before other parameters: which parameter each is for is told once they are known)
    const Ty* a = impl.templateArgument(written, p, ctx(), 0, earlier.pairs.empty() ? nullptr : &earlier);
    const Ty* of = !p->isType && p->valueType && a && (a->kind == TyKind::Value || a->kind == TyKind::Pack) && !a->decl
                       ? impl.valueParamType(params, at, Span<const Ty* const>{args.data(), uint32_t(args.size())}, def, 0)
                       : nullptr;
    // (an expansion into the last parameter, a pack, in an instance: `Bytes<V...>` with V 1 and 300, each element)
    for (const Ty* e : a && a->kind == TyKind::Pack ? a->args : Span<const Ty*>{&a, 1})
      if (std::string narrows = impl.valueNarrowing(e, of); !narrows.empty())
      {
        reportCheck(written->token, valueNarrowingMessage(narrows, p, impl.debugName(last.symbol)));
        break;
      }
    if (expansion)
      return;
    const Ty* bound = of ? impl.valueArgumentAs(a, of) : a;
    args.push_back(bound);
    if (!p->isPack)
      earlier.pairs.push_back({p, bound});
  }
}

auto GlobalScope::Impl::Walker::valueNarrowingMessage(const std::string& narrows, const TemplateParamDecl* p, const std::string& owner) -> std::string
{
  std::string param = p && p->name != UINT32_MAX ? std::string(symbols.name(p->name)) : std::string("parameter");
  return "a template argument narrows " + narrows + ", " + (owner.empty() ? param : owner + "'s " + param) +
         " ([temp.arg.nontype] 2): C++ refuses it, a cast says it is meant";
}

auto GlobalScope::Impl::Walker::argumentsTemplate(NamedType* t, const Lookup& found, Span<Decl*>& params, size_t& first) -> Decl*
{
  // An alias's own name in its type, and an elaborated name, are what is around the alias, as convertType has them:
  // `using Option = Option<DataType>;` names the base's member template Option (the game's LuaEventFiltersInstance).
  Lookup l = found;
  bool alias = l.decl->kind == NodeKind::UsingAliasDecl || (l.decl->kind == NodeKind::VariableDecl && (l.decl->flags & DF_Typedef));
  if (alias && t->name.parts.size() == 1 &&
      (t->elaborated || (l.decl->kind == NodeKind::UsingAliasDecl ? static_cast<UsingAliasDecl*>(l.decl)->type : static_cast<VariableDecl*>(l.decl)->type) == t))
    l = impl.lookupPastAlias(l.decl, t->name.parts[0].symbol, 0);
  if (!l.decl)
    return nullptr;
  Decl* def = l.decl->kind == NodeKind::ClassDecl && l.scope && l.scope->owner && l.scope->kind == ScopeKind::Class ? l.scope->owner : l.decl;
  if (def->kind == NodeKind::ClassDecl && l.overloads)
    if (Decl* primary = impl.primaryOf(*l.overloads))
      def = primary; // the primary's parameters, not a partial specialisation's (`FallbackValueHolder<T, true>`)
  if (def->kind == NodeKind::VariableDecl && !(def->flags & DF_Typedef))
  {
    // A variable template's, its primary's (`constVar<300>`; also of a name the lookup found a partial specialisation of).
    // Not a concept's, which a type-constraint names with one argument fewer (`ConvertibleTo<int> auto x`).
    VariableDecl* primary = impl.primaryVariableTemplate(l);
    if (!primary || Impl::conceptOf(primary))
      return nullptr;
    params = primary->templateParams;
    first = 0;
    return primary;
  }
  if (def->kind != NodeKind::ClassDecl && def->kind != NodeKind::UsingAliasDecl)
    return nullptr;
  params = def->kind == NodeKind::ClassDecl ? impl.effectiveParams(def) : def->templateParams;
  first = def->kind == NodeKind::ClassDecl ? impl.enclosingParamCount(def) : 0;
  return def;
}

// What a value of a template argument is, in its message: `'flag', a variable`.
static const char* valueWhat(const Decl* d)
{
  switch (d->kind)
  {
    case NodeKind::VariableDecl: return d->templateParams.empty() ? "a variable" : "a variable template";
    case NodeKind::EnumeratorDecl: return "an enumerator";
    case NodeKind::FunctionDecl: return d->templateParams.empty() ? "a function" : "a function template";
    case NodeKind::ParamDecl: return "a function's parameter";
    case NodeKind::TemplateParamDecl: return "a constant parameter";
    default: return "a value";
  }
}

auto GlobalScope::Impl::Walker::checkArgumentKinds(NamedType* t, const Lookup& found) -> bool
{
  const NamePart& last = t->name.last();
  if (!last.hasTemplateArgs || !found.decl || !file || file->isImported || (inGenericTemplate() && !activeSubst))
    return false;
  Span<Decl*> params;
  size_t at = 0; // (an enclosing class template's parameters first: not written here)
  if (!argumentsTemplate(t, found, params, at))
    return false;
  bool reported = false;
  for (Node* written : last.templateArgs)
  {
    // (an expansion: the parameters its elements meet are known once they are; one too many: checkTemplateArgumentCount's)
    if (!written || written->kind == NodeKind::PackType || at >= params.size())
      break;
    auto* p = static_cast<TemplateParamDecl*>(params[at]);
    if (!p->isPack)
      ++at;
    if (!p->innerParams.empty())
      continue; // (a template template parameter's: a template, as templateArgument takes it)
    ValueName named;
    ArgumentKind kind = writtenArgumentKind(written, named);
    if (p->isType ? kind != ArgumentKind::Value : kind != ArgumentKind::Type)
      continue;
    reported = true;
    std::string message = "a template argument for " + impl.debugName(last.symbol) + "'s " +
                          (p->name != UINT32_MAX ? std::string(symbols.name(p->name)) : std::string("parameter"));
    if (p->isType)
    {
      std::string name = "'" + impl.debugName(named.symbol) + "'";
      if (!named.decl)
        message += ", a type parameter, is a value";
      else if (written->kind == NodeKind::NamedType)
        message += ", a type parameter, is " + name + ", " + valueWhat(named.decl);
      else // (a function type's call or cast, an array type's index: `bool(flag)`)
      {
        Node* reading = written->kind == NodeKind::FunctionType ? static_cast<FunctionType*>(written)->asCall : nullptr;
        const char* what = !reading ? "an index" : reading->kind == NodeKind::FunctionalCastExpr ? "a cast" : "a call";
        message += std::string(", a type parameter, is ") + what + ", as " + name + " is " + valueWhat(named.decl);
      }
      reportCheck(written->token, message + " ([temp.arg.type] 1): C++ refuses it");
      continue;
    }
    const Ty* type = impl.convertType(static_cast<Type*>(written), ctx(), 0);
    std::string text = type && type->isKnown() ? types.toString(type, &symbols) : std::string("?");
    if (written->kind == NodeKind::FunctionType && static_cast<FunctionType*>(written)->asCall)
      reportCheck(written->token, message + ", a constant parameter, is a type, the function type " + text +
                                      ": what reads as a type and as an expression is the type ([temp.arg] 2, [temp.arg.nontype] 2): C++ refuses it");
    else
      reportCheck(written->token, message + ", a constant parameter, is a type, " + text + " ([temp.arg.nontype] 2): C++ refuses it");
  }
  return reported;
}

auto GlobalScope::Impl::Walker::writtenArgumentKind(Node* arg, ValueName& named) -> ArgumentKind
{
  if (!arg)
    return ArgumentKind::Unsure;
  switch (arg->kind)
  {
    case NodeKind::NamedType:
    case NodeKind::BuiltinType:
    case NodeKind::DecltypeType: return typeReadingKind(static_cast<Type*>(arg), named);
    case NodeKind::FunctionType:
    case NodeKind::ArrayType:
    {
      // A name in it that is no type leaves the call, the cast or the index the parser read beside the type; without one, a
      // type that does not form (its walk's error).
      ArgumentKind kind = typeReadingKind(static_cast<Type*>(arg), named);
      bool expression = arg->kind == NodeKind::FunctionType ? static_cast<FunctionType*>(arg)->asCall : static_cast<ArrayType*>(arg)->asIndex;
      return kind == ArgumentKind::Value && !expression ? ArgumentKind::Unsure : kind;
    }
    case NodeKind::PointerType:
    case NodeKind::LRefType:
    case NodeKind::RRefType:
    case NodeKind::ConstType:
    case NodeKind::MemberPointerType:
    {
      ArgumentKind kind = typeReadingKind(static_cast<Type*>(arg), named);
      return kind == ArgumentKind::Value ? ArgumentKind::Unsure : kind;
    }
    case NodeKind::AutoType:
    case NodeKind::PackType:
    case NodeKind::NameExpr: // (a name the parser read as an expression: what it names is the walk's)
    case NodeKind::ErrorExpr:
    case NodeKind::HeldExpr:
    case NodeKind::DefaultValueExpr:
    case NodeKind::DefaultArgumentExpr:
    case NodeKind::PackElementExpr: return ArgumentKind::Unsure;
    default: return uint8_t(arg->kind) >= uint8_t(NodeKind::NameExpr) ? ArgumentKind::Value : ArgumentKind::Unsure;
  }
}

auto GlobalScope::Impl::Walker::typeReadingKind(Type* t, ValueName& named) -> ArgumentKind
{
  if (!t)
    return ArgumentKind::Unsure;
  switch (t->kind)
  {
    case NodeKind::NamedType: return static_cast<NamedType*>(t)->elaborated ? ArgumentKind::Type : nameKind(static_cast<NamedType*>(t), named);
    case NodeKind::BuiltinType:
    case NodeKind::DecltypeType: return ArgumentKind::Type;
    case NodeKind::PointerType: return typeReadingKind(static_cast<PointerType*>(t)->pointee, named);
    case NodeKind::LRefType: return typeReadingKind(static_cast<LRefType*>(t)->referenced, named);
    case NodeKind::RRefType: return typeReadingKind(static_cast<RRefType*>(t)->referenced, named);
    case NodeKind::ConstType: return typeReadingKind(static_cast<ConstType*>(t)->inner, named);
    case NodeKind::ArrayType: return typeReadingKind(static_cast<ArrayType*>(t)->element, named); // (its size is a value either way)
    case NodeKind::FunctionType:
    {
      auto* f = static_cast<FunctionType*>(t);
      ArgumentKind kind = typeReadingKind(f->result, named);
      for (Decl* p : f->params)
      {
        if (kind == ArgumentKind::Value)
          break;
        ArgumentKind each = p && p->kind == NodeKind::ParamDecl ? typeReadingKind(static_cast<ParamDecl*>(p)->type, named) : ArgumentKind::Unsure;
        if (each != ArgumentKind::Type)
          kind = each;
      }
      return kind;
    }
    default: return ArgumentKind::Unsure;
  }
}

auto GlobalScope::Impl::Walker::nameKind(const NamedType* t, ValueName& named) -> ArgumentKind
{
  const QualifiedName& name = t->name;
  if (name.empty())
    return ArgumentKind::Unsure;
  if (impl.boolTraitPart(name, scope, &locals, 0))
    return ArgumentKind::Value; // `isSame<T, U>`
  if ((name.parts.size() == 1 && impl.builtinByName(name.parts[0].symbol)) || impl.typeTraitPart(name, scope, &locals, 0))
    return ArgumentKind::Type; // `uint32_t`, `RemoveConst<T>`
  // (as a type name is found: `Box<Value> Value;` names the Value around its class, `This` the class)
  Lookup l = impl.lookupTypeName(t, scope, &locals, 0, activeSubst, elementPacks, elementIndex);
  if (l.found == Found::No || l.ambiguousWith || !l.decl)
    return ArgumentKind::Unsure;
  // (a template parameter's own name is found dependent in its instances too, a name through one is known there only)
  if (l.found == Found::Dependent && (l.decl->kind != NodeKind::TemplateParamDecl || name.parts.size() != 1 || name.typeQualifier))
    return ArgumentKind::Unsure;
  Decl* d = l.decl;
  bool alone = !d->templateParams.empty() && !name.last().hasTemplateArgs; // (a template named alone: no type, no value here)
  auto value = [&]
  {
    named = ValueName{d, name.last().symbol};
    return ArgumentKind::Value;
  };
  switch (d->kind)
  {
    case NodeKind::ClassDecl:
    case NodeKind::EnumDecl:
    case NodeKind::UsingAliasDecl: return alone ? ArgumentKind::Unsure : ArgumentKind::Type;
    case NodeKind::VariableDecl: return (d->flags & DF_Typedef) ? ArgumentKind::Type : alone ? ArgumentKind::Unsure : value();
    case NodeKind::EnumeratorDecl:
    case NodeKind::FunctionDecl:
    case NodeKind::ParamDecl: return value();
    case NodeKind::TemplateParamDecl:
    {
      auto* p = static_cast<TemplateParamDecl*>(d);
      if (!p->innerParams.empty() || p->isPack)
        return ArgumentKind::Unsure;
      return p->isType ? ArgumentKind::Type : value();
    }
    default: return ArgumentKind::Unsure;
  }
}

auto GlobalScope::Impl::Walker::hiddenObjectType(VariableDecl* v) -> const Ty*
{
  const Ty* t = impl.declaredTypeOf(v, activeSubst, 0);
  if (t && impl.containsAuto(t))
  {
    if (const Ty* deduced = locals.deducedTypeOf(v))
      t = deduced; // the object as this walk deduced it (also a range-for variable's)
    else if (v->init && v->init->ty)
      t = constexprConst(v, impl.deduceVariable(v, t, v->init->ty, v->init));
    else if (const Ty* cached = v->cachedType.load(std::memory_order_acquire); cached && !impl.containsAuto(cached))
      t = cached;
    else
      t = nullptr;
  }
  return t && t->isKnown() ? t : nullptr;
}

auto GlobalScope::Impl::Walker::bindingType(VariableDecl* v, uint32_t symbol) -> const Ty*
{
  size_t index = v->structuredBindings.size();
  for (size_t i = 0; i < v->structuredBindings.size(); ++i)
    if (static_cast<NameExpr*>(v->structuredBindings[i])->name.last().symbol == symbol)
      index = i;
  if (index == v->structuredBindings.size())
    return nullptr;
  const Ty* t = hiddenObjectType(v);
  if (!t)
    return unknown(Why::Auto);
  bool isConst = types.stripRef(t)->isConst;
  const Ty* object = types.unqualified(types.stripRef(t));
  if (object->kind == TyKind::Array)
    return isConst ? types.qualified(object->inner, true, false) : object->inner;
  if (object->kind == TyKind::Param)
    return object; // the element of a range that depends on a template parameter
  if (object->kind != TyKind::Class)
    return unknown(Why::Unsupported);
  // The class declaring the members: the object's, or the base all of them are in.
  const Ty* holder = impl.bindingMembersClass(object);
  Scope* cs = holder ? impl.classScopeOf(holder) : nullptr;
  if (!cs || !cs->owner || cs->owner->kind != NodeKind::ClassDecl)
    return unknown(Why::Unsupported);
  size_t seen = 0;
  for (Decl* m : membersRead(static_cast<ClassDecl*>(cs->owner)))
  {
    // (an unnamed bit field is no member: `unsigned : 0;` before `double y;` gave y's binding the
    // type unsigned, and codegen read y's double through it)
    if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef)) || static_cast<VariableDecl*>(m)->name.empty())
      continue;
    if (seen++ == index)
    {
      Subst s = holder->args.empty() ? Subst{} : impl.substFor(holder);
      const Ty* mt = impl.declaredTypeOf(m, holder->args.empty() ? activeSubst : &s, 0);
      return mt && isConst ? types.qualified(mt, true, false) : mt;
    }
  }
  return unknown(Why::Unsupported);
}

auto GlobalScope::Impl::Walker::typeOfResolvedName(const Lookup& l, const NamePart& lastPart, Expr* e) -> const Ty*
{
  Decl* d = l.decl;
  if (!d)
    return unknown(Why::Name);
  switch (d->kind)
  {
    case NodeKind::VariableDecl:
    {
      if (auto* v = static_cast<VariableDecl*>(d); !v->structuredBindings.empty())
        if (const Ty* bt = bindingType(v, lastPart.symbol))
          return bt;
      if (lastPart.hasTemplateArgs && Impl::conceptOf(d))
        return types.boolType(); // `has_load<T, Input>` as a value: a concept-id is a bool
      if (lastPart.hasTemplateArgs && !d->templateParams.empty())
      {
        std::string unsatisfied;
        if (const Ty* t = impl.variableTemplateType(static_cast<VariableDecl*>(d), lastPart, ctx(), &unsatisfied))
          return t; // `two_v<int>`: T is int here
        if (!unsatisfied.empty())
        {
          // `v<char>` of a `template<class T> requires Big<T> constexpr int v`: an error, a substitution failure while probing
          if (file && !probing && !file->isImported)
          {
            if (activeSubst)
              reportInInstance(e ? e->token : 0, unsatisfied);
            else
              impl.reportCheckerError(file, e ? e->token : 0, unsatisfied);
          }
          return unknown(Why::Name);
        }
      }
      if (l.found == Found::Local)
        if (const Ty* walked = locals.deducedTypeOf(d); walked && !impl.containsAuto(walked))
          return walked; // the type this walk gave the local (a class of the function's own, under an instance's arguments)
      const Ty* t = impl.declaredTypeOf(d, activeSubst, 0);
      if (impl.containsAuto(t))
      {
        // A local whose initializer was typed already has its deduced type cached by the
        // walker; otherwise (members/globals in other files) deduce from the initializer now.
        auto* v = static_cast<VariableDecl*>(d);
        if (const Ty* deduced = locals.deducedTypeOf(v))
          return deduced; // a local (or range-for variable) as this walk deduced it
        // (Only a known initializer type: an unknown one is there or not by whether the
        // variable's own walk came first, and the use was then counted as auto's or not.)
        // A constexpr one is const, as declaredTypeOf gives it where it deduces the type: `decltype(table)` of a namespace's
        // `constexpr auto table = makeTuple(...)` in a template instance, whose substitution skips the cached type (until
        // 2026-12-01 not const there, so OpenTTD's `CallbackArgsHelper<void(*const)(Commands, ...)>` matched none of its
        // `std::tuple_element_t<Tcb, decltype(_callback_tuple)>`, and the dispatch table built with them was no constant).
        if (v->init && v->init->ty && v->init->ty->isKnown() && v->init->kind != NodeKind::BraceInitExpr)
          return constexprConst(v, impl.deduceVariable(v, t, v->init->ty, v->init));
        return unknown(Why::Auto);
      }
      return t;
    }
    case NodeKind::ParamDecl:
    {
      // (the generic pass; an instance's walk binds the pack, and the expansions are the same)
      if (static_cast<ParamDecl*>(d)->isPack && packPatterns == 0 && !activeSubst && !probing && file && !file->isImported)
        impl.reportCheckerError(file, e->token, "the parameter pack " + std::string(symbols.name(static_cast<ParamDecl*>(d)->name)) +
                                                    " is not expanded: a pack is named only in the pattern of a `...` ([temp.variadic] 5)");
      if (l.found == Found::Local)
        if (const Ty* walked = locals.deducedTypeOf(d))
          return walked; // a lambda's parameter as this walk typed it
      const Ty* t = impl.declaredTypeOf(d, activeSubst, 0);
      // A function parameter pack in the pattern of one element's expansion: that element.
      if (static_cast<ParamDecl*>(d)->isPack && elementPacks && !elementPacks->empty() && t && t->kind == TyKind::Pack && elementIndex < t->args.size())
        return t->args[elementIndex];
      return impl.containsAuto(t) ? unknown(Why::Auto) : t;
    }
    case NodeKind::EnumeratorDecl:
      return impl.declaredTypeOf(d, activeSubst, 0); // (of this instance's enum in a class template)
    case NodeKind::FunctionDecl:
    {
      // `getOrCreate<Expression, const NoiseExpression&>` as a value: the function template
      // with its explicit arguments (a trailing pack takes the rest), once they bind all of
      // its parameters.
      auto* f = static_cast<FunctionDecl*>(d);
      if (lastPart.hasTemplateArgs && !f->templateParams.empty() && (!l.overloads || l.overloads->size() <= 1))
      {
        Subst s;
        bindExplicitArgs(f, lastPart, Span<Expr*>{}, s);
        bool bound = true;
        for (Decl* p : f->templateParams)
          bound = bound && s.find(p);
        if (bound)
        {
          if (activeSubst)
            for (const Subst::Pair& p : activeSubst->pairs)
              if (!s.find(p.param))
                s.pairs.push_back(p); // the enclosing instance's (a member of a class template)
          return impl.namedFunctionType(f, impl.declaredTypeOf(f, &s, 0), &s);
        }
      }
      return impl.namedFunctionType(f, impl.declaredTypeOf(d, activeSubst, 0), activeSubst);
    }
    case NodeKind::ClassDecl:
    case NodeKind::EnumDecl:
    case NodeKind::UsingAliasDecl:
    {
      // A type used as an expression: constructor call `Foo(x)`, `Foo{}` or `Enum(x)`.
      TypeContext c = ctx();
      // `const_iterator(*this)` in a member of ParticleSurface : InfiniteRectangle<ParticleChunk*>:
      // the base's nested class with the base's arguments.
      Subst bs;
      if (e && e->kind == NodeKind::NameExpr && static_cast<NameExpr*>(e)->name.parts.size() == 1)
        bs = impl.baseSubstForUnqualified(l, c, 0);
      if (!bs.empty())
      {
        if (activeSubst)
          for (const Subst::Pair& p : activeSubst->pairs)
            bs.pairs.push_back(p);
        c.subst = &bs;
      }
      return impl.typeOfTypeDecl(d, l, lastPart, c, 0);
    }
    case NodeKind::TemplateParamDecl:
    {
      const Ty* t = impl.declaredTypeOf(d, activeSubst, 0);
      return t && t->kind == TyKind::Value && t->inner ? t->inner : t; // `M == Mode::Fast`: the value's type
    }
    case NodeKind::NamespaceDecl:
      return unknown(Why::Unsupported);
    default:
      (void)e;
      return unknown(Why::Unsupported);
  }
}

auto GlobalScope::Impl::Walker::dependentNameType(Decl* d) -> const Ty*
{
  const Ty* t = impl.declaredTypeOf(d, activeSubst, 0);
  const Ty* element = Impl::elementOf(d, t, ctx());
  if (element != t && element && element->kind == TyKind::Value && d->kind == NodeKind::TemplateParamDecl &&
      !static_cast<TemplateParamDecl*>(d)->isType && element->inner)
    return element->inner; // a constant's element, as declaredTypeOf gives a constant parameter's type
  return element;
}

auto GlobalScope::Impl::Walker::resolveName(NameExpr* e) -> const Ty*
{
  if (e->name.empty())
  {
    // The hidden object of `auto [a, b] = e;`, which a tuple-like binding's get<i>(object)
    // names (tupleBindings).
    if (e->resolved && e->resolved->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(e->resolved)->structuredBindings.empty())
      if (const Ty* t = hiddenObjectType(static_cast<VariableDecl*>(e->resolved)))
        return t;
    return unknown(Why::Unsupported);
  }
  walkType(e->name.typeQualifier); // `decltype(this->deviation)::CoordinateType::FractionalBits`
  if (const NamePart* trait = impl.boolTraitPart(e->name, scope, &locals, 0))
  {
    // A builtin trait: a bool the code generator evaluates once the arguments are known.
    for (Node* arg : trait->templateArgs)
      walkTemplateArgument(arg);
    e->resolved = nullptr;
    ++stats.namesGlobal;
    return types.boolType();
  }
  // Before the lookup, which converts them: `decltype((i))` reads what its operand's name resolved to
  // (`Name<decltype((i))>::value` was Name<int>, silently).
  for (const NamePart& part : e->name.parts)
    for (Node* arg : part.templateArgs)
      walkTemplateArgument(arg);
  // While probing or substituting, a template argument that does not form leaves the name none ([temp.deduct] 8):
  // `Size<sizeof(T::x)>::v` of an int (until 2026-11-10 the member of whatever Size the lookup found).
  if (probing || substituting)
    for (const NamePart& part : e->name.parts)
      for (Node* arg : part.templateArgs)
      {
        const Ty* at = !arg ? nullptr : Impl::isTypeNode(arg) ? typeOf(static_cast<Type*>(arg))
                                      : uint8_t(arg->kind) >= uint8_t(NodeKind::NameExpr) ? static_cast<Expr*>(arg)->ty : nullptr;
        if (arg && (!at || !at->isKnown()))
          return unknown(Why::Name);
      }
  Lookup l = lookupHere(e->name);
  if (l.found == Found::No && (e->name.parts.size() > 1 || e->name.typeQualifier))
  {
    if (const Ty* call = closureCallNamed(e))
      return call;
    if (e->name.parts.size() > 1)
      l = memberOfQualifierInstance(e);
  }
  Impl::preferValue(l); // (`&stat`: the function, not the struct)
  reportAmbiguity(l, e->name, e->token);
  // `using Colors::shade;` in a namespace: the name is the variable it names (functions stay the
  // using-declaration's overload set, which a call takes through withNamespaceUsings).
  if (l.decl && l.decl->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(l.decl)->isEnum && !l.ambiguousWith && l.foundIn &&
      (l.foundIn->kind == ScopeKind::Namespace || l.foundIn->kind == ScopeKind::Class)) // (`using A::x;` in a class: A's field)
  {
    Lookup target = impl.lookupQualified(static_cast<UsingNameDecl*>(l.decl)->name, impl.lexicalScopeOf(l.decl), nullptr, 0);
    if (target.decl && target.decl->kind == NodeKind::VariableDecl)
      l = target;
  }
  e->resolved = l.decl;
  // A template-id naming a variable: `println(ll < u, " ", sc >> 1)` reads `ll<u, " ", sc>` and then
  // `> 1` (design.md 22: the token after the `>` decides), which is an error, never the variable with
  // its arguments dropped (until 2026-11-05 println printed `false` for `true -28`).
  if (!e->name.parts.empty() && e->name.last().hasTemplateArgs && l.decl &&
      (l.decl->kind == NodeKind::ParamDecl || (l.decl->kind == NodeKind::VariableDecl && l.decl->templateParams.empty() && !(l.decl->flags & DF_Typedef))) &&
      file && !file->isImported && !probing)
  {
    impl.reportCheckerError(file, e->token, "'" + std::string(symbols.name(e->name.last().symbol)) +
                                                "' is a variable, not a template: `a < b, c > d` and `a < b, c >> d` read as a template-id when the token after the `>` "
                                                "would follow one (design.md 22): write the comparison in parentheses, `(a < b)`");
    return unknown(Why::Name);
  }
  // A variable template's arguments meet its parameters as a class template's in a type do (`typeVar<i32, i32>`,
  // `typeVar<5>`, `constVar<300>`): until 2026-12-14 none was checked, and its value was taken for them (30, 40),
  // or code generation's "not supported" said what the front end had not.
  if (!e->name.parts.empty() && e->name.last().hasTemplateArgs && l.decl && l.decl->kind == NodeKind::VariableDecl && !(l.decl->flags & DF_Typedef))
  {
    NamedType named{};
    named.kind = NodeKind::NamedType;
    named.token = e->token;
    named.name = e->name;
    checkTemplateArgumentCount(&named, l);
    if (!checkArgumentKinds(&named, l))
      checkValueArgumentsFit(&named, l);
  }
  if (!whenLookup(l, e))
    return types.unknown(); // (design.md 19: reported, or the instances' to tell)
  noteImplicitMember(e, e->name, l, false);
  if (Lookup outside = bareMemberRule(e, e->name, l, false); outside.decl != l.decl)
  {
    l = outside; // (required `this.`: a bare name that is a member and a global, the global)
    e->resolved = l.decl;
  }
  switch (l.found)
  {
    case Found::No:
      if (e->name.parts.size() == 1)
        if (const Ty* b = impl.builtinByName(e->name.parts[0].symbol))
          return b; // `uint32_t(x)`
      ++stats.namesUnresolved;
      countUnresolved(e->name, e->token);
      if (e->name.parts.size() > 1)
        checkQualifierTies(e->name, e->token); // (`Pick<Owner, IsPod<Owner>::Value>::value`: a qualifier's argument no constant)
      reportUndeclared(e->name, e->token, e);
      return unknown(Why::Name);
    case Found::Local: ++stats.namesLocal; break;
    case Found::Member: ++stats.namesMember; break;
    case Found::Global: ++stats.namesGlobal; break;
    case Found::Dependent: ++stats.namesDependent; break;
  }
  if (l.found == Found::Dependent)
    return l.decl ? dependentNameType(l.decl) : types.unknown();
  // A qualifier's arguments meet their parameters wherever its member is: a class template's (`S<Box<int>, int>::v`, its
  // specialization's tie too), and a member of a class that is no template, an explicit specialization's (`Pick<300>::value`
  // of Pick<true>'s; until 2026-12-14 only a class template's member's qualifier was checked, and 300 was taken as true)
  if (e->name.parts.size() > 1)
    checkQualifierTies(e->name, e->token);
  // Members of the current class template keep their dependent types; members reached
  // through a qualified name on an instantiation get substituted: of a class nested in one too (`Outer<i32>::C::check<U>`,
  // the nested class's own parameters being its outer class's; until 2026-11-30 such a member's type kept Outer's T unbound).
  if ((e->name.parts.size() > 1 || e->name.typeQualifier) && l.found == Found::Member && l.foundIn && l.foundIn->owner &&
      (!l.foundIn->owner->templateParams.empty() ||
       ((l.foundIn->owner->kind == NodeKind::EnumDecl || l.foundIn->owner->kind == NodeKind::ClassDecl) && !Impl::effectiveParams(l.foundIn->owner).empty())))
  {
    // Qualifier like `Vector<int>::npos`: substitute from the qualifier type when it is an
    // instantiation; `decltype(check<T>(nullptr))::value` from the class the decltype names.
    QualifiedName qualifier = e->name;
    qualifier.parts.count -= 1;
    NamedType tmp{};
    tmp.kind = NodeKind::NamedType;
    tmp.name = qualifier;
    tmp.token = e->token;
    const Ty* q = qualifier.parts.empty() ? typeOf(e->name.typeQualifier) : typeOf(&tmp);
    q = q ? types.unqualified(types.stripRef(q)) : types.unknown();
    // `IsSmall::value` with `struct IsSmall : Constant<bool, true> {}`: a member of a template
    // base takes that base instantiation's arguments.
    if (q->kind == TyKind::Class && (!q->args.empty() || (q->decl && q->decl->ownScope != l.foundIn)))
      if (Subst s = impl.memberSubst(q, l.foundIn, 0); !s.pairs.empty())
      {
        // `&Direct<i32>::check<No>` of a member function template: under its explicit arguments too, as a class's that is no
        // template (typeOfResolvedName). Until 2026-11-30 they were dropped, so its signature formed for any of them: Unreal's
        // TModels_V of a concept struct `decltype(&Concept::Requires<Ts...>)` held for every type, silently.
        if (auto* f = l.decl->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(l.decl) : nullptr;
            f && e->name.last().hasTemplateArgs && !f->templateParams.empty() && (!l.overloads || l.overloads->size() <= 1))
        {
          Subst both;
          bindExplicitArgs(f, e->name.last(), Span<Expr*>{}, both);
          bool bound = true;
          for (Decl* p : f->templateParams)
            bound = bound && both.find(p);
          if (bound)
          {
            for (const Subst::Pair& p : s.pairs)
              if (!both.find(p.param))
                both.pairs.push_back(p);
            return memberThroughThis(l, impl.namedFunctionType(f, impl.declaredTypeOf(f, &both, 0), &both));
          }
        }
        return memberThroughThis(l, impl.namedFunctionType(l.decl, impl.declaredTypeOf(l.decl, &s, 0), &s));
      }
    // `Fast::Enum::True` with an enum declared in a class template: that instance's enumerator.
    if (q->kind == TyKind::Enum)
      if (Subst s = impl.substFor(q); !s.pairs.empty())
        return impl.declaredTypeOf(l.decl, &s, 0);
  }
  return memberThroughThis(l, typeOfResolvedName(l, e->name.last(), e));
}

auto GlobalScope::Impl::Walker::reachThroughBases(Scope* cls, Scope* target, int depth) -> int
{
  if (cls == target)
    return 1;
  if (depth > 16 || cls->baseTypes.empty() || !cls->owner)
    return 0;
  LocalStack params;
  for (Decl* p : cls->templateParams)
    params.push(static_cast<TemplateParamDecl*>(p)->name, p);
  Impl::pushEnclosingTemplateParams(cls->owner->parent, params);
  int reached = 0;
  for (Type* b : cls->baseTypes)
  {
    Scope* bs = impl.scopeOfType(b, cls->parent, &params, depth + 1);
    if (!bs || bs == cls)
      continue;
    int via = reachThroughBases(bs, target, depth + 1);
    if (!via)
      continue;
    const Ty* bt = impl.convertType(b, TypeContext{cls->parent, &params, nullptr}, depth + 1);
    if (via == 1 && !(bt && types.isDependent(bt)))
      return 1;
    reached = 2;
  }
  return reached;
}

auto GlobalScope::Impl::bareNameOutside(const QualifiedName& name, const Lookup& l, Scope* scope, Decl** onlyMember) -> Lookup
{
  // (the mark is the program's own files only: the stdlib keeps the old meaning until --this-reference is the default, A's plan step 4)
  if (!name.requiresThis || l.found != Found::Member || !l.foundIn || l.foundIn->kind != ScopeKind::Class || !l.foundIn->owner)
    return l;
  Decl* d = l.decl;
  if (d && d->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(d)->isEnum) // (`using Base::f;`, then `f()`)
    d = usingTarget(static_cast<UsingNameDecl*>(d), 0).decl; // (none while it is looked up: `using BaseType::Base;`)
  if (!d || (d->kind != NodeKind::VariableDecl && d->kind != NodeKind::FunctionDecl) || (d->flags & (DF_Typedef | DF_Constructor | DF_Destructor)))
    return l; // (types, enumerators and nested classes need no `this.`)
  const NamePart& part = name.parts[0];
  uint32_t symbol = !part.special ? part.symbol : part.special == 2 && part.opToken < uint32_t(P::Count) ? opSymbols[part.opToken] : UINT32_MAX;
  if (symbol == UINT32_MAX)
    return l;
  // Outside every class around the code (a nested class's outer classes too; a local class's function's locals are no
  // bare name's either): what a bare name means once it is never a member.
  Scope* outside = nullptr;
  for (Scope* s = scope; s; s = s->parent)
    if (s->kind == ScopeKind::Class)
      outside = s->parent;
  if (outside)
    if (Lookup global = lookupUnqualified(symbol, outside, nullptr, 0); global.found != Found::No && global.decl)
      return global; // (a member and a global of one spelling: the global, Q10)
  if (onlyMember)
    *onlyMember = d;
  return l;
}

auto GlobalScope::Impl::Walker::bareMemberRule(const Node* n, const QualifiedName& qualified, const Lookup& l, bool called) -> Lookup
{
  Decl* d = nullptr;
  Lookup outside = impl.bareNameOutside(qualified, l, scope, &d);
  // (a requires-expression's probe too: an error, never a requirement silently unmet)
  const ParsedFile* where = file ? file : probedFile;
  if (d && where && !activeSubst && thisRuleNoted.insert(n).second)
  {
    const NamePart& part = qualified.parts[0];
    uint32_t symbol = !part.special ? part.symbol : impl.opSymbols[part.opToken];
    std::string name(symbols.name(symbol));
    std::string old = !part.special ? name
                                    : Impl::spelledTokens(where, n->token, n->token + (P(part.opToken) == P::LParen || P(part.opToken) == P::LBracket ? 2 : 1));
    bool isStatic = false;
    std::string qualifier = bareMemberQualifier(d, l, isStatic, called);
    if (name != "__tag") // (what the parser wrote for a union enum)
      impl.reportCheckerError(where, n->token, name + " is a " + (isStatic ? "static member" : d->kind == NodeKind::FunctionDecl ? "member function" : "data member") +
                                                  ": write `" + qualifier + old + "`, not `" + old + "` (design.md 23c)");
  }
  return outside;
}

// A member of a base that a class template's instance derives from through its parameters, which the scopes around the
// code do not reach (`frand()` in `struct Math : Platform`, Platform : Sse<Generic>, `template<class Base> struct Sse :
// Base`): the bare member rule's message and its fix (design.md 23c), where "not declared" named no fix (Unreal's
// FMath::FRandRange calling FGenericPlatformMath::FRand through TUnrealPlatformMathSSE4Base<...>). Empty for none.
auto GlobalScope::Impl::Walker::memberThroughBaseInstances(uint32_t symbol) -> std::string
{
  for (Scope* s = scope; s; s = s->parent)
  {
    if (s->kind != ScopeKind::Class || !s->owner || s->owner->kind != NodeKind::ClassDecl || s->baseTypes.empty())
      continue;
    const Ty* self = impl.selfType(s->owner);
    if (!self || types.isDependent(self))
      continue;
    Lookup l;
    impl.lookupThroughBaseInstances(self, symbol, l, 0);
    Decl* d = l.decl;
    if (l.found == Found::No || !d || (d->kind != NodeKind::VariableDecl && d->kind != NodeKind::FunctionDecl) ||
        (d->flags & (DF_Typedef | DF_Constructor | DF_Destructor)))
      continue;
    bool isStatic = false;
    std::string qualifier = bareMemberQualifier(d, l, isStatic);
    std::string name(symbols.name(symbol));
    return name + " is a " + (isStatic ? "static member" : d->kind == NodeKind::FunctionDecl ? "member function" : "data member") + ": write `" + qualifier +
           name + "`, not `" + name + "` (design.md 23c)";
  }
  return {};
}

// What a bare member's fix writes before it (design.md 23c): `this.`; for a static, `This::`, or the name of the
// class around that has it where that is not the innermost one (a nested class's `This` is the nested class). A
// function named in a static function is the static one, whichever overload the name found first. called: the name is
// a call's (`Append(...)`), not a value (`&Append`, an argument, an initializer).
auto GlobalScope::Impl::Walker::bareMemberQualifier(const Decl* d, const Lookup& l, bool& isStatic, bool called) -> std::string
{
  // An overload set with a non-static function among static ones (Unreal's StringBuilder Append): `this.`, which calls either
  // (it said `This::` or `this.` by the first of the set, and by the walk, two fixes for one name). And a member of the
  // class the code is in, through its bases, wants its object wherever no `this` is typed yet (a trailing return type,
  // `-> decltype(Append(...))`, as C++ allows `this` there); a member of an outer class is that class's.
  bool anyNonStatic = d->kind == NodeKind::FunctionDecl && !(d->flags & DF_Static);
  bool anyStatic = d->kind == NodeKind::FunctionDecl && (d->flags & DF_Static);
  if (d->kind == NodeKind::FunctionDecl && l.overloads)
    for (const Entry& e : *l.overloads)
    {
      anyNonStatic = anyNonStatic || (e.decl && e.decl->kind == NodeKind::FunctionDecl && !(e.decl->flags & DF_Static));
      anyStatic = anyStatic || (e.decl && e.decl->kind == NodeKind::FunctionDecl && (e.decl->flags & DF_Static));
    }
  // Such a set named as a value, not called, is its static functions' (C++ makes no value of a bare non-static member
  // function's name: [over.over] chooses among the static ones): `This::`, as `this.f` of a set must be called. Unreal's
  // uLangCore, `: CAllocatorInstance(Allocate, Reallocate, Deallocate)` beside a member `void * Allocate(uint32_t)`: the
  // --this-warnings pass wrote `this.Allocate`, "an overload set ... must be called".
  bool valueOfStatic = !called && anyStatic;
  Scope* inner = nullptr;
  for (Scope* s = scope; s && !inner; s = s->parent)
    if (s->kind == ScopeKind::Class)
      inner = s;
  bool ownClass = inner && reachThroughBases(inner, l.foundIn, 0);
  // A member of a class around the innermost one (a nested or a local class's code naming its outer class's member):
  // `this` is the innermost class's object, which has none of it, so the fix is the outer class's, its static function's
  // as C++ calls it there (VerseCompiler's `Snip(Start, Stop)` in CParser's nested SInvoke, a static CParserBase::Snip
  // among non-static overloads, which the --this-warnings pass wrote `this.Snip`: "an assignment whose right operand has no
  // known type"). Not a member the innermost class reaches through no written base (a base instance's, through a
  // template parameter: memberThroughBaseInstances), which no class around reaches either.
  bool outerMember = false;
  if (inner && !ownClass)
    for (Scope* s = inner->parent; s && !outerMember; s = s->parent)
      outerMember = s->kind == ScopeKind::Class && reachThroughBases(s, l.foundIn, 0);
  bool staticBody = bodyOf && (bodyOf->flags & DF_Static); // (a static function's body has no object: its static overload)
  isStatic = valueOfStatic || ((d->flags & DF_Static) != 0 && !anyNonStatic) ||
             (d->kind == NodeKind::FunctionDecl && (outerMember || (!thisType && !(anyNonStatic && ownClass && !staticBody))));
  // A data member named in a static or a friend function's body, which has no object: C++ names one there in an
  // unevaluated operand alone (`sizeof Id`, Unreal's FIoChunkId's friend GetTypeHash), and its fix is its class's, as a
  // static's is, never `this.`, which such a function has none of (the --this-warnings pass wrote `sizeof this.Id`); an
  // outer class's likewise.
  bool noObject = !isStatic && d->kind == NodeKind::VariableDecl &&
                  (outerMember || (!thisType && bodyOf && (bodyOf->flags & (DF_Static | DF_Friend))));
  if (!isStatic && !noObject)
    return "this.";
  Scope* innermost = nullptr;
  for (Scope* s = scope; s; s = s->parent)
    if (s->kind == ScopeKind::Class)
    {
      if (!innermost)
        innermost = s;
      if (reachThroughBases(s, l.foundIn, 0))
      {
        if (s == innermost || !s->owner || s->owner->kind != NodeKind::ClassDecl || static_cast<ClassDecl*>(s->owner)->name.empty() ||
            static_cast<ClassDecl*>(s->owner)->name.last().symbol == UINT32_MAX)
          return "This::";
        return std::string(symbols.name(static_cast<ClassDecl*>(s->owner)->name.last().symbol)) + "::";
      }
    }
  return "This::";
}

auto GlobalScope::Impl::Walker::noteImplicitMember(const Node* n, const QualifiedName& qualified, const Lookup& l, bool called) -> void
{
  const ParsedFile* where = file ? file : probedFile; // (a requires-expression's probe too: what the rule will take)
  if (!thisWarningsOn() || l.found != Found::Member || qualified.parts.size() != 1 || qualified.global || qualified.typeQualifier || !where ||
      where->isImported || declaredTypes > 0 || !l.foundIn || l.foundIn->kind != ScopeKind::Class || !l.foundIn->owner)
    return;
  Decl* d = l.decl;
  if (d && d->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(d)->isEnum) // (`using Base::f;`, then `f()`)
    d = impl.lookupQualified(static_cast<UsingNameDecl*>(d)->name, impl.lexicalScopeOf(d), nullptr, 0).decl;
  if (!d || (d->kind != NodeKind::VariableDecl && d->kind != NodeKind::FunctionDecl) || (d->flags & (DF_Typedef | DF_Constructor | DF_Destructor)))
    return; // (types, enumerators and nested classes need no `this.`: design.md 23c)
  // (`operator=(other)`: the operator's symbol; a destructor's or a conversion's name has none to give)
  const NamePart& part = qualified.parts[0];
  uint32_t symbol = !part.special ? part.symbol : part.special == 2 && part.opToken < uint32_t(P::Count) ? impl.opSymbols[part.opToken] : UINT32_MAX;
  if (symbol == UINT32_MAX)
    return;
  std::string name(symbols.name(symbol));
  // As written (`operator ==`): the operator's tokens, `()` and `[]` two of them.
  std::string old = !part.special ? name
                                  : Impl::spelledTokens(where, n->token, n->token + (P(part.opToken) == P::LParen || P(part.opToken) == P::LBracket ? 2 : 1));
  if (old.empty())
    return;
  bool isStatic = false;
  std::string qualifier = bareMemberQualifier(d, l, isStatic, called);
  if (name == "__tag") // (what the parser wrote for a union enum)
    return;
  std::string message = Impl::locationOf(where, n->token) + ": warning: " + name + " is a " +
                        (isStatic ? "static member" : d->kind == NodeKind::FunctionDecl ? "member function" : "data member");
  for (Scope* s = scope; s; s = s->parent)
    if (s->kind == ScopeKind::Class)
      if (int via = reachThroughBases(s, l.foundIn, 0))
      {
        // What the scopes around the class have of the name: what a bare name means once it is never a
        // member (Q10). (A dependent base's member is no bare name's: lookupUnqualified skips them.)
        (void)via;
        if (impl.lookupUnqualified(symbol, s->parent, nullptr, 0).found != Found::No)
          message += " (a bare " + name + " will be the one around the class)";
        break;
      }
  // The fix last, the form an editor's quick fix reads: a static is no value of the object (design.md 23c).
  noteThisWarning(message + ": write `" + qualifier + old + "`, not `" + old + "`");
}

auto GlobalScope::Impl::Walker::safeNavigationOptional(const Ty* value, const Expr* at) -> const Ty*
{
  if (!value || !value->isKnown() || types.isDependent(value) || Impl::mentionsUnknown(value) || value->kind == TyKind::Void ||
      value->kind == TyKind::Pointer || value->kind == TyKind::Nullptr || value->kind == TyKind::Bool || value->kind == TyKind::Function)
    return nullptr;
  if (value->kind == TyKind::Class)
  {
    // A pointer of a class: its default is the empty one (and an Optional stays one Optional).
    MemberResult arrow = memberOf(value, impl.opSymbols[uint32_t(P::Arrow)], nullptr, 0, false);
    Subst s;
    if (arrow.decl && impl.conversionFunctionTo(value, types.boolType(), s))
      return nullptr;
  }
  Decl* optional = impl.optionalDecl();
  if (!optional)
  {
    if (file && !file->isImported && !probing)
      impl.reportCheckerError(file, at->token, "`?->` of a " + types.toString(value, &symbols) + " gives an Optional, which is the standard library's");
    return nullptr;
  }
  const Ty* args[] = {value};
  return types.classType(optional, Span<const Ty*>{args, 1});
}

auto GlobalScope::Impl::Walker::noteThisReference(uint32_t token, const std::string& message) -> void
{
  noteThisReferenceWarning(Impl::locationOf(file, token) + ": warning: " + message);
}

auto GlobalScope::Impl::Walker::noteThisAddress(Expr* t) -> void
{
  if (thisUsesNoted.insert(t).second)
    noteThisReference(t->token, "this is a reference (the object's address): write `&this`, not `this`");
}

// `this` the object as the parser writes it (--this-reference, design.md 23d): an implicit `*this`.
static bool isObjectThis(const Node* e)
{
  if (!e || e->kind != NodeKind::UnaryExpr)
    return false;
  const Expr* operand = static_cast<const UnaryExpr*>(e)->operand;
  return operand && operand->kind == NodeKind::ThisExpr && static_cast<const ThisExpr*>(operand)->form == 1;
}

auto GlobalScope::Impl::Walker::objectThisError(Expr* e) -> void
{
  // The code's own walk says it once, not each instance's; a probe (a requires-expression's, an instance's too) says it as well: the
  // mistake is in the source wherever it is, never a requirement silently unmet (`if constexpr (requires { this->items[0] = v; })`).
  auto fail = [&](uint32_t token, const std::string& message)
  {
    const ParsedFile* where = file ? file : probedFile;
    if (where && (probing || !activeSubst))
      impl.reportCheckerError(where, token, message);
  };
  // One mistake says one error: the tree is repaired to the old pointer's form. Never a template's own tree, which other threads
  // copy for its instances (each instance repairs its copy, and the answers must not depend on who came first). A compile server
  // walks a repaired tree again in a later build (the source still has the mistake): a form 1 ThisExpr out of the parser's implicit
  // `*` is a repair, and says its error again.
  auto repair = [&](Expr*& objectThis)
  {
    if (inGenericTemplate())
      return;
    Expr* t = static_cast<UnaryExpr*>(objectThis)->operand;
    thisUsesNoted.insert(t);
    objectThis = t;
  };
  auto repeated = [&](Expr* x, uint32_t token, const std::string& message)
  {
    if (!x || x->kind != NodeKind::ThisExpr || static_cast<ThisExpr*>(x)->form != 1)
      return false;
    if (thisUsesNoted.insert(x).second)
      fail(token, message);
    return true;
  };
  auto classHas = [&](P op)
  {
    if (!thisType || thisType->kind != TyKind::Pointer || !thisType->inner)
      return true; // (no class: what `this` is there says so already)
    const Ty* cls = types.unqualified(thisType->inner);
    return cls->kind != TyKind::Class || memberOf(cls, impl.opSymbols[uint32_t(op)], nullptr, 0, false).decl != nullptr;
  };
  auto isNull = [&](const Expr* x)
  {
    if (!x || x->kind != NodeKind::LiteralExpr || x->token >= tokens.size())
      return false;
    std::string_view spelled = text.substr(tokens[x->token].offset, tokens[x->token].length);
    return spelled == "nullptr" || spelled == "0" || spelled == "NULL";
  };
  const std::string never = "this is a reference, never null (design.md 23d)";
  switch (e->kind)
  {
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<UnaryExpr*>(e);
      if (u->isKeyword || u->postfix || P(u->op) != P::Star)
        return;
      if (!u->implicitThis && repeated(u->operand, u->token, "this is a reference (the object): write `this`, not `*this`"))
        return;
      if (isObjectThis(u) && thisType && thisType->kind != TyKind::Pointer)
        fail(u->token, "`this` of an enum's method defined outside the enum is not supported with --this-reference yet");
      else if (isObjectThis(u->operand) && !classHas(P::Star))
      {
        fail(u->token, "this is a reference (the object): write `this`, not `*this`");
        repair(u->operand); // (`this`)
      }
      return;
    }
    case NodeKind::MemberExpr:
    case NodeKind::CallExpr:
    {
      auto* m = e->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(e) : nullptr;
      if (auto* c = e->kind == NodeKind::CallExpr ? static_cast<CallExpr*>(e) : nullptr; c && c->callee && c->callee->kind == NodeKind::MemberExpr)
        m = static_cast<MemberExpr*>(c->callee); // (`this->f()`: a member call walks its callee's object itself, not the MemberExpr)
      if (m && P(m->op) == P::Arrow && repeated(m->base, m->base->token, "this is a reference (the object): write `this.`, not `this->`"))
        return;
      if (m && P(m->op) == P::Arrow && isObjectThis(m->base) && !classHas(P::Arrow))
      {
        fail(m->base->token, "this is a reference (the object): write `this.`, not `this->`");
        repair(m->base); // (`->` on the pointer, which the walk types as it did)
      }
      return;
    }
    case NodeKind::BinaryExpr:
    {
      auto* b = static_cast<BinaryExpr*>(e);
      if (b->isKeyword)
        return;
      P op = P(b->op);
      if (repeated(b->lhs, b->lhs->token, never) || repeated(b->rhs, b->rhs->token, never))
        return;
      bool nullTest = ((op == P::EqEq || op == P::NotEq) && ((isObjectThis(b->lhs) && isNull(b->rhs)) || (isObjectThis(b->rhs) && isNull(b->lhs)))) ||
                      ((op == P::AndAnd || op == P::OrOr) && (isObjectThis(b->lhs) || isObjectThis(b->rhs)));
      if (!nullTest)
        return;
      fail(isObjectThis(b->lhs) ? b->lhs->token : b->rhs->token, never);
      if (isObjectThis(b->lhs)) // (the pointer's test, which the walk types as it did)
        repair(b->lhs);
      if (isObjectThis(b->rhs))
        repair(b->rhs);
      return;
    }
    case NodeKind::ConditionalExpr:
      if (auto* c = static_cast<ConditionalExpr*>(e); !repeated(c->cond, c->cond->token, never) && isObjectThis(c->cond))
      {
        fail(c->cond->token, never);
        repair(c->cond);
      }
      return;
    case NodeKind::DeleteExpr: // `delete this`: delete takes the address
      if (auto* d = static_cast<DeleteExpr*>(e); !repeated(d->operand, d->operand->token, "this is a reference (the object): write `&this`, not `this`") && isObjectThis(d->operand))
      {
        fail(d->operand->token, "this is a reference (the object): write `&this`, not `this`");
        repair(d->operand);
      }
      return;
    case NodeKind::NewExpr: // `new (this) T`: the place is an address, unless an operator new takes the object there (C++'s
    {                       // `new (*this) T`, Unreal's TChunkedArray: classes/placement_new_gives_the_object_to_an_operator_new_taking_it)
      Span<Expr*> placement = static_cast<NewExpr*>(e)->placement;
      for (size_t i = 0; i < placement.size(); ++i)
      {
        Expr*& place = placement[i];
        if (isObjectThis(place) && impl.allocationTakesAnObject(i + 1))
          continue;
        if (!repeated(place, place->token, "this is a reference (the object): write `&this`, not `this`") && isObjectThis(place))
        {
          fail(place->token, "this is a reference (the object): write `&this`, not `this`");
          repair(place);
        }
      }
      return;
    }
    default:
      return;
  }
}

auto GlobalScope::Impl::Walker::objectThisWherePointer(const Expr* e, const Ty* to, bool always) -> bool
{
  const ParsedFile* where = file ? file : probedFile;
  if (!where || !where->thisReference || !isObjectThis(e) || (activeSubst && !probing))
    return false;
  if (!always && (!to || types.unqualified(types.stripRef(to))->kind != TyKind::Pointer))
    return false;
  if (thisUsesNoted.insert(e).second)
    impl.reportCheckerError(where, e->token, "this is a reference (the object): write `&this`, not `this`");
  return true;
}

auto GlobalScope::Impl::Walker::noteThisCondition(Node* cond) -> Node*
{
  // `if (this)`, `while (this)`: a reference is never null (Q17); under --this-reference an error
  if (file && file->thisReference)
  {
    if (!isObjectThis(cond))
      return cond;
    if (!probing && !activeSubst)
      impl.reportCheckerError(file, cond->token, "this is a reference, never null (design.md 23d)");
    return static_cast<UnaryExpr*>(cond)->operand; // (the pointer's test, which says nothing more)
  }
  if (thisReferenceWarningsOn() && file && !file->isImported && !probing && cond && cond->kind == NodeKind::ThisExpr &&
      thisUsesNoted.insert(static_cast<Expr*>(cond)).second)
    noteThisReference(cond->token, "this is a reference, never null (design.md 23d)");
  return cond;
}

auto GlobalScope::Impl::Walker::noteDefaultCaptureOfThis(LambdaExpr* l) -> void
{
  // `[=]` that uses the object, a member named bare or `this`: it will not capture it (design.md 23d)
  if (l->defaultCapture != 1 || !l->body)
    return;
  for (const LambdaCapture& c : l->captures)
    if (c.isThis)
      return; // `[=, this]`, `[=, &this]`: captured as written
  std::unordered_set<Decl*> inner;
  std::vector<Decl*> used;
  bool usesThis = false;
  impl.lambdaNames(l->body, inner, used, usesThis);
  if (!usesThis)
    return;
  for (uint32_t i = l->token + 1; i < tokens.size() && i < l->token + 4; ++i)
    if (text.substr(tokens[i].offset, tokens[i].length) == "=")
    {
      if (file->thisReference) // (the object is captured by `&this` alone)
      {
        if (!activeSubst)
          impl.reportCheckerError(file, i, "[=] does not capture the object (design.md 23d): write `=, &this`, not `=`");
      }
      else
        noteThisReference(i, "[=] will not capture the object (design.md 23d): write `=, &this`, not `=`");
      return;
    }
}

auto GlobalScope::Impl::Walker::noteThisUse(Expr* e) -> void
{
  if (!thisType || thisType->kind != TyKind::Pointer) // (an enumeration's method: `this` is its value, in both meanings)
    return;
  auto isThis = [](const Expr* x) { return x && x->kind == NodeKind::ThisExpr; };
  auto isNull = [&](const Expr* x)
  {
    if (!x || x->kind != NodeKind::LiteralExpr || x->token >= tokens.size())
      return false;
    std::string_view spelled = text.substr(tokens[x->token].offset, tokens[x->token].length);
    return spelled == "nullptr" || spelled == "0" || spelled == "NULL";
  };
  auto claim = [&](const Expr* t, const std::string& message)
  {
    if (thisUsesNoted.insert(t).second)
      noteThisReference(t->token, message);
  };
  const std::string never = "this is a reference, never null (design.md 23d)";
  switch (e->kind)
  {
    case NodeKind::ThisExpr:
      noteThisAddress(e); // (no parent spoke for it: passed, returned, stored)
      break;
    case NodeKind::MemberExpr:
    case NodeKind::CallExpr: // (`this->f()`: a member call walks its callee's object itself, not the MemberExpr)
    {
      auto* m = e->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(e) : nullptr;
      if (auto* c = e->kind == NodeKind::CallExpr ? static_cast<CallExpr*>(e) : nullptr; c && c->callee && c->callee->kind == NodeKind::MemberExpr)
        m = static_cast<MemberExpr*>(c->callee);
      if (!m || !isThis(m->base))
        break;
      if (P(m->op) == P::Arrow)
        claim(m->base, "this is a reference: write `this.`, not `this->`");
      else if (P(m->op) == P::Dot) // `this.x` written the new way already (required `this.`'s fix): no fix, `&this.x` would be wrong
        thisUsesNoted.insert(m->base);
      break;
    }
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<UnaryExpr*>(e);
      if (!isThis(u->operand) || u->isKeyword)
        break;
      if (P(u->op) == P::Star && !u->postfix)
      {
        // (the editor's fix starts at the `*`)
        bool hasStar = false;
        if (thisType && thisType->kind == TyKind::Pointer && thisType->inner)
          if (const Ty* cls = types.unqualified(thisType->inner); cls->kind == TyKind::Class)
            if (Scope* scope = impl.classScopeOf(cls))
            {
              Lookup star; // (a lookup that reports nothing: two bases' operator* is no error of this warning's)
              hasStar = impl.lookupInScope(scope, impl.opSymbols[uint32_t(P::Star)], star, 0) && star.decl;
            }
        if (thisUsesNoted.insert(u->operand).second)
          noteThisReference(u->token, hasStar ? "this is a reference (its class has an operator*, which `*this` will call): write `this`, not `*this`"
                                              : "this is a reference: write `this`, not `*this`");
      }
      else if (P(u->op) == P::Bang)
        claim(u->operand, never);
      break;
    }
    case NodeKind::BinaryExpr:
    {
      auto* b = static_cast<BinaryExpr*>(e);
      if (b->isKeyword)
        break;
      P op = P(b->op);
      if (op == P::EqEq || op == P::NotEq)
      {
        for (auto [side, other] : {std::pair{b->lhs, b->rhs}, std::pair{b->rhs, b->lhs}})
          if (isThis(side))
            claim(side, isNull(other) ? never : "this is a reference (a comparison of the object's address): write `&this`, not `this`");
      }
      else if (op == P::AndAnd || op == P::OrOr)
      {
        if (isThis(b->lhs))
          claim(b->lhs, never);
        if (isThis(b->rhs))
          claim(b->rhs, never);
      }
      break;
    }
    case NodeKind::ConditionalExpr:
      if (auto* c = static_cast<ConditionalExpr*>(e); isThis(c->cond))
        claim(c->cond, never);
      break;
    case NodeKind::DeleteExpr:
      if (auto* d = static_cast<DeleteExpr*>(e); isThis(d->operand))
        claim(d->operand, "this is a reference (delete takes its address): write `&this`, not `this`");
      break;
    case NodeKind::LambdaExpr:
    {
      auto* l = static_cast<LambdaExpr*>(e);
      // The capture list's tokens, `[` at the lambda's token to its `]`: where `this` and `=` are written.
      auto tokenIn = [&](std::string_view want) -> uint32_t
      {
        int depth = 0;
        for (uint32_t i = l->token; i < tokens.size() && i < l->token + 256; ++i)
        {
          std::string_view spelled = text.substr(tokens[i].offset, tokens[i].length);
          if (spelled == "[" || spelled == "(")
            ++depth;
          else if (spelled == "]" || spelled == ")")
          {
            if (--depth == 0)
              break;
          }
          else if (depth == 1 && spelled == want)
            return i;
        }
        return UINT32_MAX;
      };
      for (const LambdaCapture& cap : l->captures)
        if (cap.isThis && !cap.byRef && !cap.init)
          if (uint32_t at = tokenIn("this"); at != UINT32_MAX)
            noteThisReference(at, "this is a reference (a capture by reference): write `&this`, not `this`");
      break;
    }
    default:
      break;
  }
}

auto GlobalScope::Impl::Walker::notePlainEnumDecl(EnumDecl* e) -> void
{
  if (e->isClass || (e->attributes & ATTR_C) || !e->isDefinition || activeSubst)
    return;
  if (e->name.empty())
    notePlainEnumWarning(Impl::locationOf(file, e->token) + ": warning: a nameless plain enum: kpp has only enum class (design.md 8.4)");
  else
  {
    std::string name = impl.debugName(e->name.last().symbol);
    notePlainEnumWarning(Impl::locationOf(file, e->token) + ": warning: " + name + " is a plain enum: kpp has only enum class (design.md 8.4)");
  }
}

auto GlobalScope::Impl::Walker::notePlainEnumUse(const Expr* operand, const char* kind) -> void
{
  // An enumerator of a plain enum declared in kpp code, named here (through parentheses too)
  while (operand && operand->kind == NodeKind::ParenExpr)
    operand = static_cast<const ParenExpr*>(operand)->inner;
  if (!operand || operand->kind != NodeKind::NameExpr)
    return;
  const Decl* d = static_cast<const NameExpr*>(operand)->resolved;
  if (!d || d->kind != NodeKind::EnumeratorDecl || !d->parent || d->parent->kind != NodeKind::EnumDecl)
    return;
  auto* en = static_cast<const EnumDecl*>(d->parent);
  if (en->isClass || (en->attributes & ATTR_C) || !en->file || en->file->isImported)
    return;
  std::string name = en->name.empty() ? std::string("a nameless plain enum") : impl.debugName(en->name.last().symbol);
  notePlainEnumWarning(Impl::locationOf(file, operand->token) + ": warning: " + impl.debugName(static_cast<const EnumeratorDecl*>(d)->name) +
                       " of " + name + " used in " + kind + " (the enum at " + Impl::locationOf(en->file, en->token) + ")");
}

auto GlobalScope::Impl::Walker::notePlainEnumUses(Expr* e) -> void
{
  switch (e->kind)
  {
    case NodeKind::BinaryExpr:
    {
      auto* b = static_cast<BinaryExpr*>(e);
      if (b->isKeyword)
        break;
      switch (P(b->op))
      {
        case P::Pipe: case P::Amp: case P::Caret: case P::PipeAssign: case P::AmpAssign: case P::CaretAssign: case P::Shl: case P::Shr:
        case P::ShlAssign: case P::ShrAssign:
          notePlainEnumUse(b->lhs, "a bit operation");
          notePlainEnumUse(b->rhs, "a bit operation");
          break;
        case P::Plus: case P::Minus: case P::Star: case P::Slash: case P::Percent: case P::PlusAssign: case P::MinusAssign:
        case P::StarAssign: case P::SlashAssign: case P::PercentAssign:
          notePlainEnumUse(b->lhs, "arithmetic, as an integer");
          notePlainEnumUse(b->rhs, "arithmetic, as an integer");
          break;
        case P::Less: case P::Greater: case P::LessEq: case P::GreaterEq: case P::EqEq: case P::NotEq:
        {
          // (against its own enum's value it stays a comparison of enumerators)
          auto sameEnum = [&](const Expr* x, const Expr* y)
          {
            const Ty* a = x && x->ty ? types.unqualified(types.stripRef(x->ty)) : nullptr;
            const Ty* b2 = y && y->ty ? types.unqualified(types.stripRef(y->ty)) : nullptr;
            return a && b2 && a == b2 && a->kind == TyKind::Enum;
          };
          // (a typed union against its tag compares the alternative held: design.md 8.5)
          auto typedUnion = [&](const Expr* x) { return x && x->ty && typedUnionOf(types.unqualified(types.stripRef(x->ty))); };
          if (!sameEnum(b->lhs, b->rhs) && !typedUnion(b->lhs) && !typedUnion(b->rhs))
          {
            notePlainEnumUse(b->lhs, "a comparison with an integer");
            notePlainEnumUse(b->rhs, "a comparison with an integer");
          }
          break;
        }
        default:
          break;
      }
      break;
    }
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<UnaryExpr*>(e);
      if (u->isKeyword)
        break;
      if (P(u->op) == P::Tilde)
        notePlainEnumUse(u->operand, "a bit operation");
      else if (P(u->op) == P::Minus || P(u->op) == P::Plus)
        notePlainEnumUse(u->operand, "arithmetic, as an integer");
      break;
    }
    case NodeKind::IndexExpr:
      if (auto* i = static_cast<IndexExpr*>(e); !(i->base && i->base->ty && typedUnionOf(types.unqualified(types.stripRef(i->base->ty))))) // (`u[Name]` names an alternative)
        for (Expr* a : i->args)
          notePlainEnumUse(a, "an array's index");
      break;
    case NodeKind::CastExpr:
      if (auto* c = static_cast<CastExpr*>(e); e->ty && types.unqualified(types.stripRef(e->ty))->isArithmetic() &&
                                                 types.unqualified(types.stripRef(e->ty))->kind != TyKind::Enum)
        notePlainEnumUse(c->operand, "a conversion to an integer");
      break;
    case NodeKind::FunctionalCastExpr: // `int(Mask::Water)`
      if (auto* c = static_cast<FunctionalCastExpr*>(e); c->args.size() == 1 && e->ty && types.unqualified(types.stripRef(e->ty))->isArithmetic() &&
                                                           types.unqualified(types.stripRef(e->ty))->kind != TyKind::Enum)
        notePlainEnumUse(c->args[0], "a conversion to an integer");
      break;
    default:
      break;
  }
}

auto GlobalScope::Impl::Walker::memberThroughThis(const Lookup& l, const Ty* t) -> const Ty*
{
  // In a const member function a data member is const, unless mutable; in a volatile one volatile,
  // a mutable one too ([dcl.stc] 10 lifts const alone).
  if (!t || !t->isKnown() || t->isReference() || l.found != Found::Member || !l.decl || l.decl->kind != NodeKind::VariableDecl ||
      (l.decl->flags & (DF_Static | DF_Typedef)) || !l.foundIn || l.foundIn->kind != ScopeKind::Class || !thisType ||
      thisType->kind != TyKind::Pointer || !thisType->inner)
    return t;
  bool addConst = thisType->inner->isConst && !(l.decl->flags & DF_Mutable) && !Impl::isConstObject(t);
  bool addVolatile = thisType->inner->isVolatile && !t->isVolatile;
  if (!addConst && !addVolatile)
    return t;
  if (!thisReachesClassScope(l.foundIn))
    return t;
  return types.qualified(t, t->isConst || addConst, t->isVolatile || addVolatile);
}

auto GlobalScope::Impl::Walker::closureCallNamed(NameExpr* e) -> const Ty*
{
  const NamePart& last = e->name.last();
  if (last.special != 2 || last.opToken != uint32_t(P::LParen))
    return nullptr;
  QualifiedName qualifier = e->name;
  qualifier.parts.count -= 1;
  NamedType written{};
  written.kind = NodeKind::NamedType;
  written.token = e->token;
  written.name = qualifier;
  const Ty* q = qualifier.parts.empty() ? typeOf(e->name.typeQualifier) : typeOf(&written); // (`decltype(half)::operator()`)
  q = q ? types.unqualified(types.stripRef(q)) : nullptr;
  if (!q || q->kind != TyKind::Lambda || types.isDependent(q))
    return nullptr;
  ClosureCall* call = impl.closureCall(q);
  if (!call)
    return nullptr;
  if (Impl::isGenericLambda(q))
  {
    if (!substituting)
      reportCheck(e->token, "the call operator of a generic lambda is a template: `L::operator()` names no one function of it, so "
                            "neither its address nor its type is known");
    return unknown(Why::Name);
  }
  e->resolved = &call->decl;
  ++stats.namesMember;
  return impl.namedFunctionType(&call->decl, call->signature, nullptr);
}

auto GlobalScope::Impl::Walker::memberOfQualifierInstance(NameExpr* e) -> Lookup
{
  QualifiedName qualifier = e->name;
  qualifier.parts.count -= 1;
  NamedType written{};
  written.kind = NodeKind::NamedType;
  written.token = e->token;
  written.name = qualifier;
  const Ty* q = typeOf(&written);
  q = q ? types.unqualified(types.stripRef(q)) : nullptr;
  if (!q || q->kind != TyKind::Class || types.isDependent(q))
    return {};
  MemberResult r = memberOf(q, e->name.last().symbol, nullptr, e->token, false);
  if (!r.decl || !r.decl->parent || r.decl->parent->kind != NodeKind::ClassDecl || !r.decl->parent->ownScope)
    return {};
  Lookup l;
  l.found = Found::Member;
  l.decl = r.decl;
  l.overloads = r.overloads;
  l.foundIn = r.decl->parent->ownScope;
  return l;
}

auto GlobalScope::Impl::Walker::objectOperand(const Expr* e, const Ty* t) -> const Ty*
{
  const Ty* object = t ? types.stripRef(t) : nullptr;
  if (!e || !e->ty || !e->ty->isKnown() || !object || object->kind != TyKind::Class)
    return t;
  return isLvalueExpression(e) || e->ty->kind == TyKind::LRef || t->kind == TyKind::LRef ? types.lref(object) : types.rref(object);
}

auto GlobalScope::Impl::Walker::objectForArrow(const Ty* t, int depth, const Expr* objectExpr) -> const Ty*
{
  t = types.stripRef(t);
  if (!t)
    return t;
  if (depth > Impl::maxArrowChain) // (never the class the chain stopped at: a member of that name there would be the wrong one)
    return types.unknown();
  // An array's `->` is its first element's: the array converts to a pointer to that element ([conv.array]), as codegen's
  // value of the array is. OpenSSL's curve448 reads `red->limb[j]` of a `gf red;` (`typedef struct gf_s {...} gf_s, gf[1];`)
  // and DES `ks->ks->deslong` of DES_key_schedule's array of unions: the member's type was unknown, which codegen refused.
  if (t->kind == TyKind::Pointer || t->kind == TyKind::Array)
    return t->inner;
  if (t->kind == TyKind::Class)
  {
    MemberResult arrow = memberOf(t, impl.opSymbols[uint32_t(P::Arrow)], nullptr, 0, false);
    if (arrow.overloads && arrow.overloads->size() > 1)
    {
      // `const T* operator->() const` and `T* operator->()`: the one the object's constness picks.
      Decl* pick = nullptr;
      for (const Entry& entry : *arrow.overloads)
        if (entry.decl && entry.decl->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(entry.decl)->params.empty() &&
            (!pick || ((entry.decl->flags & DF_Const) != 0) == t->isConst))
          pick = entry.decl;
      // (`&` beside `&&`: the object's value category chooses, as for any operator; the next `->`'s object is a call's result)
      if (std::vector<const Ty*> none; objectExpr)
        if (bool ambiguous; FunctionDecl* chosen = pickOverload(arrow.decl, arrow.overloads, none, &arrow.subst, objectOperand(objectExpr, t), ambiguous))
          pick = chosen;
      if (pick)
      {
        arrow.decl = pick;
        arrow.type = impl.declaredTypeOf(pick, arrow.subst.pairs.empty() ? nullptr : &arrow.subst, 0);
      }
    }
    // `auto operator->() { return this->idIterator.operator->(); }`: what the body returns.
    if (arrow.decl && arrow.decl->kind == NodeKind::FunctionDecl &&
        (arrow.why == Why::Auto || (arrow.type && arrow.type->kind == TyKind::Function && impl.containsAuto(arrow.type->inner))))
      return objectForArrow(returnTypeOfCall(static_cast<FunctionDecl*>(arrow.decl), arrow.subst.pairs.empty() ? nullptr : &arrow.subst,
                                             Span<Expr*>{}, nullptr),
                            depth + 1);
    if (arrow.type && arrow.type->kind == TyKind::Function)
      return objectForArrow(arrow.type->inner, depth + 1);
    return types.unknown();
  }
  return t;
}

auto GlobalScope::Impl::Walker::instantiationOfBase(const Ty* t, Scope* cls, Scope* in, int depth) -> const Ty*
{
  return impl.instantiationOfBase(t, cls, in, depth);
}

auto GlobalScope::Impl::Walker::memberOfInstantiatedBases(const Ty* t, Scope* cls, uint32_t symbol, uint32_t token) -> std::optional<MemberResult>
{
  if (!cls->owner || instantiatedBaseDepth > 16)
    return std::nullopt;
  Subst own = impl.substFor(t);
  LocalStack params;
  for (Decl* p : cls->templateParams)
    params.push(static_cast<TemplateParamDecl*>(p)->name, p);
  ParsedFile* file = cls->owner->file;
  TypeContext ctx{cls->parent, &params, own.pairs.empty() ? nullptr : &own, file ? file->tokens : nullptr, file ? file->text : std::string_view()};
  // Every base is searched: a name two bases declare (members of two different classes) is
  // ambiguous, as C++'s member lookup says ([class.member.lookup] 6), never the first base's.
  std::optional<MemberResult> result;
  const Ty* resultBase = nullptr;
  ++instantiatedBaseDepth;
  for (Type* b : cls->baseTypes)
    for (const Ty* bt : impl.baseInstances(b, ctx, 1))
    {
      // (a closure base too: its call operator, impl.closureCall)
      if (!bt || (bt->kind != TyKind::Class && bt->kind != TyKind::Lambda) || !bt->decl || types.isDependent(bt))
        continue;
      MemberResult r = memberOf(bt, symbol, nullptr, token, false);
      if (!r.decl)
        continue;
      if (!result)
      {
        result = std::move(r);
        resultBase = bt;
      }
      else if (r.decl->parent != result->decl->parent && file && !probing && !inGenericTemplate())
        impl.reportCheckerError(file, token,
                                "the member " + std::string(impl.symbols.name(symbol)) + " is ambiguous: both bases " +
                                    types.toString(resultBase, &impl.symbols) + " and " + types.toString(bt, &impl.symbols) + " have one");
    }
  --instantiatedBaseDepth;
  return result;
}

auto GlobalScope::Impl::Walker::usingQualifierIn(const UsingNameDecl* u, const Ty* owner) -> const Ty*
{
  if (!u || !owner || u->isEnum || u->name.parts.size() < 2)
    return nullptr;
  Subst args = impl.substFor(types.unqualified(owner));
  if (args.empty() || types.isDependent(owner))
    return nullptr;
  NamedType written{};
  written.kind = NodeKind::NamedType;
  written.token = u->token;
  written.name = u->name;
  written.name.parts.count -= 1;
  Scope* scope = impl.lexicalScopeOf(const_cast<UsingNameDecl*>(u));
  const std::vector<Token>* toks = u->file ? u->file->tokens : nullptr;
  std::string_view text = u->file ? u->file->text : std::string_view();
  const Ty* generic = impl.convertType(&written, TypeContext{scope, nullptr, nullptr, toks, text}, 0);
  if (!generic || !generic->isKnown() || !types.isDependent(generic))
    return nullptr; // (the class a lookup without the arguments finds)
  const Ty* q = impl.convertType(&written, TypeContext{scope, nullptr, &args, toks, text}, 0);
  q = q ? types.unqualified(types.stripRef(q)) : nullptr;
  if (!q || !q->isKnown() || types.isDependent(q) || (q->kind != TyKind::Class && q->kind != TyKind::Lambda))
    return nullptr;
  return q;
}

auto GlobalScope::Impl::Walker::usingPackQualifiersIn(const UsingNameDecl* u, const Ty* owner, std::vector<const Ty*>& out) -> bool
{
  if (!u || !u->isPack || !owner || u->isEnum || u->name.parts.size() < 2)
    return false;
  Subst args = impl.substFor(types.unqualified(owner));
  if (args.empty() || types.isDependent(owner))
    return false;
  NamedType written{};
  written.kind = NodeKind::NamedType;
  written.token = u->token;
  written.name = u->name;
  written.name.parts.count -= 1;
  PackType expansion{};
  expansion.kind = NodeKind::PackType;
  expansion.token = u->token;
  expansion.pattern = &written;
  Scope* scope = impl.lexicalScopeOf(const_cast<UsingNameDecl*>(u));
  const std::vector<Token>* toks = u->file ? u->file->tokens : nullptr;
  std::string_view text = u->file ? u->file->text : std::string_view();
  const Ty* pack = impl.convertType(&expansion, TypeContext{scope, nullptr, &args, toks, text}, 0);
  if (!pack || pack->kind != TyKind::Pack)
    return false;
  std::vector<const Ty*> elements;
  for (const Ty* e : pack->args)
  {
    const Ty* q = e ? types.unqualified(types.stripRef(e)) : nullptr;
    if (!q || !q->isKnown() || types.isDependent(q) || (q->kind != TyKind::Class && q->kind != TyKind::Lambda))
      return false;
    elements.push_back(q);
  }
  out.insert(out.end(), elements.begin(), elements.end());
  return true;
}

auto GlobalScope::Impl::Walker::instanceQualifierOf(const UsingNameDecl* u) -> const Ty*
{
  if (!u || u->isEnum || u->name.parts.size() < 2 || !u->name.parts[u->name.parts.size() - 2].hasTemplateArgs)
    return nullptr;
  NamedType written{};
  written.kind = NodeKind::NamedType;
  written.token = u->token;
  written.name = u->name;
  written.name.parts.count -= 1;
  Scope* scope = impl.lexicalScopeOf(const_cast<UsingNameDecl*>(u));
  const std::vector<Token>* toks = u->file ? u->file->tokens : nullptr;
  std::string_view text = u->file ? u->file->text : std::string_view();
  const Ty* q = impl.convertType(&written, TypeContext{scope, nullptr, nullptr, toks, text}, 0);
  q = q ? types.unqualified(types.stripRef(q)) : nullptr;
  if (!q || !q->isKnown() || types.isDependent(q) || q->kind != TyKind::Class || q->args.empty())
    return nullptr;
  return q;
}

auto GlobalScope::Impl::Walker::withUsingOverloads(const Lookup& l, const Ty* t, Scope* cls, Subst& baseArgs, InstanceArgs* instances) -> std::shared_ptr<std::vector<Entry>>
{
  auto isUsing = [](Decl* d) { return d && d->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(d)->isEnum; };
  if (!l.overloads && isUsing(l.decl) && l.foundIn && l.foundIn->kind == ScopeKind::Class)
  {
    // The using-declaration alone of its name: an overload set of one.
    std::vector<Entry> alone{Entry{l.decl, nullptr}};
    Lookup one = l;
    one.overloads = &alone;
    return withUsingOverloads(one, t, cls, baseArgs, instances);
  }
  if (!l.overloads || l.overloads->empty() || !l.foundIn || l.foundIn->kind != ScopeKind::Class)
    return nullptr;
  // A using-declaration whose qualifier is a template parameter of the class (`using X::operator();`,
  // `using Ts::operator()...;`): the members of the instance's argument, or of each element of
  // its pack, which a lookup of the qualified name without the instance's arguments did not reach.
  Subst instanceArgs = t ? impl.substFor(t) : Subst{};
  auto parameterTypes = [&](UsingNameDecl* u, std::vector<const Ty*>& out)
  {
    if (u->name.parts.size() != 2 || u->name.parts[0].hasTemplateArgs || u->name.global)
      return false;
    for (const Subst::Pair& p : instanceArgs.pairs)
      if (p.param && p.param->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(p.param)->name == u->name.parts[0].symbol && p.type)
      {
        if (p.type->kind == TyKind::Pack)
          out.insert(out.end(), p.type->args.begin(), p.type->args.end());
        else
          out.push_back(p.type);
        return true;
      }
    return false;
  };
  if (std::none_of(l.overloads->begin(), l.overloads->end(), [&](const Entry& e) { return isUsing(e.decl); }))
    return nullptr;
  auto merged = std::make_shared<std::vector<Entry>>();
  for (const Entry& e : *l.overloads)
    if (e.decl && e.decl->kind == NodeKind::FunctionDecl)
      merged->push_back(e);
  size_t ownCount = merged->size();
  // Each entry's base instance (InstanceArgs): an index into found.substs, -1 for the class's own and the ones a lookup
  // without arguments reaches.
  InstanceArgs found;
  found.entry.assign(merged->size(), -1);
  // The instance whose class declares the using-declarations (t's, or a base's on the way to it), and so the arguments
  // their qualifiers are read with (usingQualifierIn) and its own functions' types are taken in (hidden).
  const Ty* owner = !t || !cls ? nullptr : l.foundIn == cls ? t : instantiationOfBase(t, cls, l.foundIn, 0);
  // The class's own function hides the base's of the same parameter types and qualifiers
  // (C++ [namespace.udecl] 14): ArtilleryTurret's `getInventory(uint8) override` beside `using
  // super::getInventory;` is one candidate. A type that names a template parameter of the class is
  // compared in the instance, as C++ instantiates both declarations:
  // TargeterWithCallback<T>'s `operator=(T*)` hides Targeter<TargetType>'s `operator=(TargetType*)`,
  // and Derived<T>'s `g(T)` the base's `g(i32)` in Derived<i32> only (until 2026-11-30 such types
  // were never the same, and a call of either function was ambiguous:
  // classes/using_declaration_of_a_dependent_base_hidden_in_the_instance). A function template hides
  // the base's function template whose parameters are its own with the base's template parameters
  // read as its own, by position, of the same kinds, as g++ and clang have it (neither compares the
  // result types nor the defaults): Eigen's Map, whose `template<typename OtherDerived> Map&
  // operator=(const DenseBase<OtherDerived>&)` stands beside `using Base::operator=;` of MatrixBase's
  // `Derived& operator=(const DenseBase<OtherDerived>&)`. Not where either is constrained (a
  // requires-clause or a concept's parameter), whose template heads C++ compares: overload resolution
  // chooses there. Until 2026-12-13 only plain functions hid, and a call of such a template was
  // ambiguous: classes/using_declaration_of_a_base_function_template_hidden_by_the_class_s_own.
  Subst ownArgs = owner ? impl.substFor(owner) : t && cls ? Subst{} : instanceArgs;
  auto inInstance = [&](FunctionDecl* f, const Subst* args)
  {
    const Ty* ft = impl.declaredTypeOf(f, nullptr, 0);
    if (ft && ft->kind == TyKind::Function && args && !args->pairs.empty() && types.isDependent(ft))
      ft = impl.declaredTypeOf(f, args, 0);
    return ft && ft->kind == TyKind::Function ? ft : nullptr;
  };
  // (a function template whose template head C++ compares: a requires-clause, or a parameter that a concept constrains)
  auto constrained = [](FunctionDecl* f)
  {
    if (f->requiresClause)
      return true;
    for (Decl* p : f->templateParams)
      if (static_cast<TemplateParamDecl*>(p)->isType && static_cast<TemplateParamDecl*>(p)->valueType)
        return true;
    return false;
  };
  auto hidden = [&](FunctionDecl* base, const Subst* baseSubst)
  {
    const uint32_t quals = DF_Const | DF_Volatile | DF_RefQual | DF_Static | DF_Variadic;
    if (!base->templateParams.empty() && constrained(base))
      return false;
    const Ty* bt = nullptr; // (computed for the first own function that could hide it)
    for (size_t i = 0; i < ownCount; ++i)
    {
      auto* own = static_cast<FunctionDecl*>((*merged)[i].decl);
      if (own->templateParams.size() != base->templateParams.size() || (own->flags & quals) != (base->flags & quals) ||
          own->refQualifier != base->refQualifier || own->params.size() != base->params.size())
        continue;
      // The base's template parameters as the class's function's, by position (`OtherDerived` of each).
      Subst asOwn;
      bool alike = own->templateParams.empty() || !constrained(own);
      for (size_t k = 0; k < own->templateParams.size() && alike; ++k)
      {
        auto* op = static_cast<TemplateParamDecl*>(own->templateParams[k]);
        auto* bp = static_cast<TemplateParamDecl*>(base->templateParams[k]);
        alike = op->isType == bp->isType && op->isPack == bp->isPack && op->innerParams.size() == bp->innerParams.size();
        asOwn.pairs.push_back({bp, types.param(op)});
      }
      if (!alike)
        continue;
      if (!bt && !(bt = inInstance(base, baseSubst)))
        return false;
      // (A constant parameter of another type, `template<i64 N>` beside `template<i32 N>`: the template heads differ, which
      // g++ and clang ignore where the parameter types do not name it, `g(W<i32>)`, and not where they do, `f(A<N>)`, an
      // A<i32(N)> in C++.)
      for (size_t k = 0; k < own->templateParams.size() && alike; ++k)
      {
        auto* op = static_cast<TemplateParamDecl*>(own->templateParams[k]);
        auto* bp = static_cast<TemplateParamDecl*>(base->templateParams[k]);
        if (op->isType || !op->valueType || !bp->valueType)
          continue;
        const Ty* ov = impl.valueParamTypeIn(own->templateParams, k, ownArgs, 0);
        const Ty* bv = impl.valueParamTypeIn(base->templateParams, k, baseSubst ? *baseSubst : Subst{}, 0);
        if (ov && bv && ov == impl.substitute(bv, asOwn))
          continue;
        auto names = [&](auto& self, const Ty* x, int level) -> bool
        {
          if (!x || level > 16)
            return false;
          if (x->decl == bp)
            return true;
          if (self(self, x->inner, level + 1))
            return true;
          for (const Ty* a : x->args)
            if (self(self, a, level + 1))
              return true;
          return false;
        };
        for (const Ty* a : bt->args)
          alike = alike && !names(names, a, 0);
      }
      if (!alike)
        continue;
      const Ty* ot = inInstance(own, &ownArgs);
      if (!ot || ot->args.size() != bt->args.size())
        continue;
      bool same = true;
      for (size_t a = 0; a < ot->args.size() && same; ++a)
        same = ot->args[a] == (asOwn.empty() ? bt->args[a] : impl.substitute(bt->args[a], asOwn));
      if (same)
        return true;
    }
    return false;
  };
  for (const Entry& e : *l.overloads)
  {
    if (!isUsing(e.decl))
      continue;
    std::vector<const Ty*> bases;
    bool viaArguments = parameterTypes(static_cast<UsingNameDecl*>(e.decl), bases);
    if (!viaArguments)
      viaArguments = usingPackQualifiersIn(static_cast<UsingNameDecl*>(e.decl), owner, bases); // `using Base<Ts>::size...;`
    if (const Ty* q = viaArguments ? nullptr : usingQualifierIn(static_cast<UsingNameDecl*>(e.decl), owner))
    {
      bases.push_back(q); // (`using Super::get;` of `using Super = Handler<Mode>;`: the specialization the arguments choose)
      viaArguments = true;
    }
    // `using Base<i64>::width;`: that instance's members, with its arguments (the lookup without them, below, finds the
    // template's, and the first instance of it among the bases gave the arguments: Base<i16>'s beside `using
    // Base<i16>::width;`, until 2026-12-01).
    if (const Ty* q = viaArguments ? nullptr : instanceQualifierOf(static_cast<UsingNameDecl*>(e.decl)))
    {
      bases.push_back(q);
      viaArguments = true;
    }
    if (viaArguments)
    {
      uint32_t symbol = impl.functionSymbol(static_cast<UsingNameDecl*>(e.decl)->name);
      for (const Ty* base : bases)
      {
        MemberResult m = memberOf(base, symbol, nullptr, e.decl->token, false);
        int32_t index = int32_t(found.substs.size());
        found.substs.push_back(m.subst);
        found.classes.push_back(base);
        if (m.overloads)
          for (size_t k = 0; k < m.overloads->size(); ++k)
          {
            const Entry& te = (*m.overloads)[k];
            if (!te.decl || te.decl->kind != NodeKind::FunctionDecl)
              continue;
            // (an entry the base's own using-declarations bring from two instances of its own: theirs, which its type is
            // taken in to be compared with the class's own functions too)
            int32_t ownIndex = m.instances && k < m.instances->entry.size() ? m.instances->entry[k] : -1;
            Subst both;
            if (ownIndex >= 0)
            {
              both = m.instances->substs[ownIndex];
              for (const Subst::Pair& p : m.subst.pairs)
                if (!both.find(p.param))
                  both.pairs.push_back(p);
            }
            if (hidden(static_cast<FunctionDecl*>(te.decl), ownIndex >= 0 ? &both : &m.subst))
              continue;
            merged->push_back(te);
            if (ownIndex >= 0)
            {
              found.entry.push_back(int32_t(found.substs.size()));
              found.substs.push_back(std::move(both));
              found.classes.push_back(ownIndex < int32_t(m.instances->classes.size()) ? m.instances->classes[ownIndex] : base);
            }
            else
              found.entry.push_back(index);
          }
        for (const Subst::Pair& p : m.subst.pairs)
          if (!baseArgs.find(p.param))
            baseArgs.pairs.push_back(p);
      }
      continue;
    }
    Lookup target = impl.lookupQualified(static_cast<UsingNameDecl*>(e.decl)->name, l.foundIn, nullptr, 0);
    // The instance's arguments of the base the using-declaration names (Targeter<T>'s, as the instance
    // makes T), for its functions' types.
    Subst targetArgs;
    if (t && cls && target.foundIn && target.foundIn != l.foundIn && target.foundIn->kind == ScopeKind::Class)
      if (const Ty* base = instantiationOfBase(t, cls, target.foundIn, 0))
        targetArgs = impl.substFor(base);
    // What the base's own using-declarations bring in too (`using B::g;` where B has `using A::g;`
    // beside its g(long): A's g(char) and g(unsigned) as well, [namespace.udecl] 1; until 2026-11-08
    // only B's own, so `c.g(4u)` called g(long)).
    std::shared_ptr<std::vector<Entry>> nested;
    static thread_local int usingDepth = 0;
    if (target.overloads && usingDepth < 16)
    {
      ++usingDepth;
      nested = withUsingOverloads(target, nullptr, nullptr, baseArgs);
      --usingDepth;
    }
    if (nested)
    {
      for (const Entry& te : *nested)
        if (te.decl && te.decl->kind == NodeKind::FunctionDecl && !hidden(static_cast<FunctionDecl*>(te.decl), &targetArgs))
          merged->push_back(te);
    }
    else if (target.overloads)
    {
      for (const Entry& te : *target.overloads)
        if (te.decl && te.decl->kind == NodeKind::FunctionDecl && !hidden(static_cast<FunctionDecl*>(te.decl), &targetArgs))
          merged->push_back(te);
    }
    else if (target.decl && target.decl->kind == NodeKind::FunctionDecl && !hidden(static_cast<FunctionDecl*>(target.decl), &targetArgs))
      merged->push_back(Entry{target.decl, nullptr});
    found.entry.resize(merged->size(), -1);
    for (const Subst::Pair& p : targetArgs.pairs)
      if (!baseArgs.find(p.param))
        baseArgs.pairs.push_back(p);
  }
  if (merged->empty())
    return nullptr; // (nothing the using-declarations name: the lookup's own answer)
  // One instance a using-declaration names (`using Box<i16>::make;` in a class whose bases are Box<i8> and Box<i16>) where
  // the qualifier's first instance of that template, which code generation takes without one, is another: its entries keep
  // it too (CallExpr::calleeClass; until 2026-12-12 Box<i8>'s make was called, silently).
  bool notFirst = false;
  if (t && cls)
    for (const Ty* named : found.classes)
      if (Scope* ns = named && named->kind == TyKind::Class ? impl.classScopeOf(named) : nullptr; ns && ns != cls && impl.instantiationOfBase(t, cls, ns, 0) != named)
        notFirst = true;
  if (notFirst && !found.conflicting())
  {
    if (instances)
      *instances = std::move(found);
  }
  else if (found.conflicting())
  {
    // Two instances of one class template, its parameters bound to two types: each entry with its own (pickOverload's
    // entrySubsts), and in baseArgs no type for them, so that a use that does not take these finds no function of the
    // first instance where another's is meant.
    for (const Subst& own : found.substs)
      for (const Subst::Pair& p : own.pairs)
        for (const Subst& other : found.substs)
          if (const Ty* t2 = other.find(p.param); t2 && t2 != p.type)
          {
            for (Subst::Pair& q : baseArgs.pairs)
              if (q.param == p.param)
                q.type = types.unknown();
            break;
          }
    if (instances)
      *instances = std::move(found);
  }
  return merged;
}

auto GlobalScope::Impl::Walker::memberOf(const Ty* objectTy, uint32_t symbol, const QualifiedName* name, uint32_t token, bool countMissing) -> MemberResult
{
  MemberResult r;
  const Ty* t = types.stripRef(objectTy);
  if (!t || !t->isKnown())
  {
    r.why = Why::Base;
    return r;
  }
  if (t->kind == TyKind::Param || (t->kind == TyKind::Class && types.isDependent(t) && !t->decl))
  {
    r.type = types.param(t->decl);
    return r;
  }
  if (t->kind == TyKind::DependentMember)
  {
    // `typename T::X` object: known once T is.
    r.type = types.param(nullptr);
    return r;
  }
  // A closure type's one member, its call operator (impl.closureCall): what `using
  // Ts::operator()...;` names in a class derived from closures, and what a lookup through such a
  // base finds.
  if (t->kind == TyKind::Lambda && symbol == impl.opSymbols[uint32_t(P::LParen)] && (!name || name->parts.size() <= 1))
    if (ClosureCall* call = impl.closureCall(types.unqualified(t)))
    {
      r.decl = &call->decl;
      r.overloads = &call->entries;
      r.type = call->signature;
      return r;
    }
  if (t->kind != TyKind::Class && t->kind != TyKind::Enum)
  {
    r.why = Why::Base;
    return r;
  }
  Scope* cls = t->decl ? t->decl->ownScope : nullptr;
  if (!cls)
  {
    // Only a forward declaration was seen.
    Entry e{t->decl, nullptr};
    cls = impl.scopeOfEntry(e, 0);
    if (!cls)
    {
      // A class only declared, which no file defines (design.md 2): it has no member to name, as C++'s incomplete type
      // (until 2026-11-29 nothing was said here, codegen's "is no data member" only of a data member, where it emitted the
      // code: Unreal's Core calls members of ITargetPlatform, a class of another module).
      if (countMissing && !probing && t->kind == TyKind::Class && t->decl && t->decl->kind == NodeKind::ClassDecl && !types.isDependent(t))
      {
        bool afterOperator = token + 1 < tokens.size() && (tokens[token].is(P::Dot) || tokens[token].is(P::Arrow)); // (the error marks the name)
        // (of a class template's instance: the primary only declared, and no specialization the one its arguments pick)
        bool instance = !t->decl->templateParams.empty();
        reportCheck(afterOperator ? token + 1 : token, types.toString(types.unqualified(t), &impl.symbols) +
                                                         (instance ? " is only declared (its primary template has no definition in the program, and "
                                                                     "no specialization matches)"
                                                                   : " is only declared (no definition in the program)") +
                                                         ": it has no member '" + std::string(symbols.name(symbol)) + "'");
      }
      r.why = Why::Base;
      return r;
    }
  }
  Lookup l;
  bool found = true;
  const Ty* foundInBase = nullptr; // the instantiation of the base l was found in, once computed
  if (name && name->parts.size() > 1)
  {
    // `obj.Base::member`: Base as the object's class sees it, else as the expression's context
    // does (`prototype->Super::addValues(result)` with Super a template parameter).
    l = impl.lookupQualified(*name, cls, nullptr, 0);
    if (l.found == Found::No || !l.decl)
    {
      QualifiedName qualifier = *name;
      qualifier.parts.count -= 1;
      NamedType written{};
      written.kind = NodeKind::NamedType;
      written.token = token;
      written.name = qualifier;
      const Ty* q = typeOf(&written);
      if (q && q->isKnown() && types.isDependent(q))
      {
        r.type = types.param(nullptr); // known once Super is
        return r;
      }
      if (Scope* qs = q && q->kind == TyKind::Class ? impl.classScopeOf(q) : nullptr)
      {
        Lookup inQualifier;
        if (impl.lookupMember(qs, symbol, inQualifier, 0))
          l = inQualifier;
        // A member the class reaches only through a base that its template's parameter names (`other.OtherFieldType::
        // GetValueData()` with OtherFieldType FCbField, a TCbBuffer<FCbFieldView> whose base is its ViewType): the scope's
        // lookup cannot follow that base, the class's own instance can (memberOf of it, as the qualifier written with
        // the class's name finds it). Until 2026-12-01 nothing, and codegen's "'GetValueData' of const
        // FCbFieldIterator::super is no data member" (Unreal's TCbFieldIterator::Equals).
        else if (const Ty* qc = types.unqualified(q); qc->isKnown() && !types.isDependent(qc))
          if (const Ty* object = types.unqualified(t); qc == object || impl.derivesFrom(object, qc))
            return memberOf(qc, symbol, nullptr, token, countMissing);
      }
    }
    else if (l.found == Found::Dependent && !types.isDependent(t))
    {
      // `this.Container::at(i)` in an instance of `template<typename Container> class Indexed : public Container`: the
      // qualifier is the class's own parameter, which the lookup in the class's scope finds as the parameter; the member is
      // that of the class the instance binds it to. Until 2026-12-01 the parameter itself, so the call had no function and
      // the code generator said "'at' of const Indexed<...> is no data member", or crashed naming `operator[]` (OpenTTD's
      // EnumClassIndexContainer).
      QualifiedName qualifier = *name;
      qualifier.parts.count -= 1;
      NamedType written{};
      written.kind = NodeKind::NamedType;
      written.token = token;
      written.name = qualifier;
      const Ty* q = typeOf(&written);
      q = q ? types.unqualified(types.stripRef(q)) : nullptr;
      if (q && q->kind == TyKind::Class && q->isKnown() && !types.isDependent(q))
        return memberOf(q, symbol, nullptr, token, countMissing);
    }
    else if (l.foundIn && l.foundIn != cls && l.foundIn->kind == ScopeKind::Class && !types.isDependent(t))
    {
      // `m.Leaf<char>::value` with the bases Leaf<int> and Leaf<char>: the member of the class the
      // qualifier names, of which every instance of Leaf shares the scope it was found in. (Until
      // 2026-11-07 the first base of that scope's: an int read from the char's byte.)
      QualifiedName qualifier = *name;
      qualifier.parts.count -= 1;
      NamedType written{};
      written.kind = NodeKind::NamedType;
      written.token = token;
      written.name = qualifier;
      const Ty* q = typeOf(&written);
      q = q ? types.unqualified(types.stripRef(q)) : nullptr;
      const Ty* object = types.unqualified(t);
      if (q && q->kind == TyKind::Class && q->isKnown() && !types.isDependent(q) && (q == object || impl.derivesFrom(object, q)))
        if (Scope* qs = impl.classScopeOf(q))
        {
          foundInBase = qs == l.foundIn ? q : instantiationOfBase(q, qs, l.foundIn, 0);
          // A qualifier the instance's arguments decide (`this.Super::get()` with `using Super = Handler<Mode>;`,
          // `this.Handler<Mode>::get()`) names the class they choose, an explicit or partial specialization of its own:
          // the lookup without them found another class's member, which is not the instance's (until 2026-11-30 the
          // first explicit specialization's: Handler<ModeA>'s get called for a Base<ModeB>, silently).
          if (!foundInBase)
            return memberOf(q, symbol, nullptr, token, countMissing);
        }
    }
  }
  else
  {
    found = impl.lookupMember(cls, symbol, l, 0); // (a member, never the class template's parameter of the name)
    reportBaseAmbiguity(l, symbol, token);
    if (found && l.twiceIn && !l.ambiguousIn && !types.isDependent(t)) // (`two.make()`: two instances' members)
      if (const Ty* self = l.twiceIn == cls ? types.unqualified(t) : impl.instantiationOfBase(types.unqualified(t), cls, l.twiceIn, 0))
        reportTwoInstances(l, nullptr, symbol, token, self);
    // A class template's bases are linked to its scope once, without its arguments, so a base
    // the arguments choose (`struct X : BoolConstant<B>`, `Conditional<c, Value<T>, T>`) is
    // missing there or is some other class: an instantiation's members come from its own bases.
    if (!t->args.empty() && !types.isDependent(t) && !cls->baseTypes.empty())
    {
      bool viaOtherClass = false;
      if (found && l.foundIn && l.foundIn != cls && l.foundIn->kind == ScopeKind::Class)
      {
        foundInBase = instantiationOfBase(t, cls, l.foundIn, 0);
        viaOtherClass = !foundInBase;
      }
      if ((!found && !l.absent) || viaOtherClass) // (a false `when` member's name stops it: design.md 19)
        if (std::optional<MemberResult> viaBase = memberOfInstantiatedBases(t, cls, symbol, token))
          return *viaBase;
      // Found only in a base class template's scope that t does not derive from (the primary's, where t's base is a
      // specialization that declares no such member), and none of t's bases has it: no member of t's, as
      // lookupThroughBaseInstances has it (until 2026-12-14 the primary's member, silently: `Holder<i32[4]>::Value` 7).
      if (viaOtherClass)
      {
        std::vector<const Ty*> bases = impl.directBaseInstances(t, cls, 0);
        found = !std::all_of(bases.begin(), bases.end(), [&](const Ty* bt) {
          return bt && bt->isKnown() && !types.isDependent(bt) && !Impl::mentionsUnknown(bt);
        });
      }
    }
    else if (!found && !l.absent && !types.isDependent(t) && !cls->baseTypes.empty())
    {
      // A plain class deriving from such an instantiation (`struct Item : H<Item, true>`,
      // whose Hook takes a sibling nested class as its base by the arguments): the member
      // through the bases as types.
      if (std::optional<MemberResult> viaBase = memberOfInstantiatedBases(t, cls, symbol, token))
        return *viaBase;
    }
  }
  if (!found && l.absent && symbols.name(symbol) != "operator=") // (`operator=`: the implicit one, as when it is not declared at all)
  {
    // A member a false `when` dropped (design.md 19): used where its condition is not known to hold.
    if (file && !file->isImported && !probing && token)
    {
      std::string condition = conditionText(l.absent);
      impl.reportCheckerError(file, token, "'" + std::string(symbols.name(symbol)) + "' exists only when " + condition +
                                               " holds: use it inside `if constexpr (" + condition + ")` or a `when` on it");
    }
    r.type = types.unknown();
    return r;
  }
  if (!found)
  {
    if (types.isDependent(t))
    {
      r.type = types.unknown();
      r.why = Why::None; // Member of a dependent base: cannot know yet.
      if (countMissing)
        ++stats.membersDependent;
      return r;
    }
    if (hasUnknownBase(cls, 0))
    {
      // A base class outside the corpus (std::vector...) may declare it.
      r.why = Why::Base;
      if (countMissing)
      {
        ++stats.membersUnknownBase;
        ++stats.unknownBaseMembers[symbol];
      }
      return r;
    }
    r.why = Why::Member;
    // `v.index()`, `v.get<1>()` on a typed union (E's report): std::variant's members, which it has
    // not; it is asked with `v == U::Name` or v.tag() and read with `v[Name]` (design.md 8.5).
    if (countMissing && !probing && typedUnionOf(types.unqualified(t)))
    {
      std::string_view called = symbols.name(symbol);
      if (called == "index" || called == "get" || called == "getIf" || called == "holdsAlternative" || called == "emplace" || called == "valueless_by_exception")
      {
        std::string u = types.toString(types.unqualified(t), &impl.symbols);
        reportCheck(token, std::string(called) + " is no member of the typed union " + u + ": a `union enum` is asked with `v == " + u +
                               "::Name` (or v.tag()) and read with `v[Name]` (design.md 8.5)");
      }
    }
    if (countMissing)
    {
      ++stats.membersNotFound;
      ++stats.missingMembers[symbol];
      stats.missingMembersFirst.emplace(symbol, ResolveStats::Where{stats.fileIndex, token});
      // (`a.operator=(b)` names the implicit assignment, which no class declares)
      if (!probing && !Impl::mentionsUnknown(t) && symbols.name(symbol) != "operator=")
      {
        bool afterOperator = token + 1 < tokens.size() && (tokens[token].is(P::Dot) || tokens[token].is(P::Arrow)); // (the error marks the name)
        std::string said = types.toString(types.unqualified(t), &impl.symbols) + " has no member '" + std::string(symbols.name(symbol)) + "'";
        // (`TransportBelt::runGrid` where a class and a suite share the name)
        if (const Ty* u = types.unqualified(t); !afterOperator && u->kind == TyKind::Class && u->decl && u->decl->kind == NodeKind::ClassDecl)
          if (const QualifiedName& n = static_cast<ClassDecl*>(u->decl)->name; !n.empty())
            if (std::string helper = suiteHelperNamed(symbol, n.last().symbol); !helper.empty())
              said = helper;
        reportCheck(afterOperator ? token + 1 : token, said);
      }
    }
    return r;
  }
  Subst usingArgs;
  InstanceArgs instances;
  std::shared_ptr<std::vector<Entry>> merged = withUsingOverloads(l, t, cls, usingArgs, &instances);
  if (merged)
  {
    l.decl = merged->front().decl;
    l.overloads = merged.get();
    if (!instances.empty())
      r.instances = std::make_shared<InstanceArgs>(std::move(instances));
  }
  if (l.decl && l.decl->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(l.decl)->isEnum)
  {
    // `using Base::f;` in the class: f means the base's overloads, as members of that base
    // (`using super::front;` with `using super = CompactDeque<T>;`: front's T is CompactDeque's).
    // A qualifier the instance's arguments decide: the member of the class they choose (`using Super::value;` of an
    // explicit specialization's data member, until 2026-11-30 the first specialization's, read at its offset).
    const Ty* owner = !l.foundIn || l.foundIn == cls ? t : instantiationOfBase(t, cls, l.foundIn, 0);
    if (const Ty* q = usingQualifierIn(static_cast<UsingNameDecl*>(l.decl), owner))
      return memberOf(q, symbol, nullptr, token, countMissing);
    Lookup target = impl.lookupQualified(static_cast<UsingNameDecl*>(l.decl)->name, l.foundIn ? l.foundIn : cls, nullptr, 0);
    if (target.found != Found::No && target.decl)
    {
      l.decl = target.decl;
      l.overloads = target.overloads;
      if (target.foundIn && target.foundIn->kind == ScopeKind::Class)
      {
        l.foundIn = target.foundIn;
        foundInBase = nullptr;
      }
    }
  }
  if (l.found == Found::No || !l.decl)
  {
    r.why = Why::Member;
    return r;
  }
  Impl::preferValue(l); // (`p.Reading(3)` beside a nested class Reading: the member function)
  r.decl = l.decl;
  r.overloads = l.overloads;
  r.merged = merged;
  const Ty* owner = t;
  if (l.foundIn && l.foundIn != cls && l.foundIn->kind == ScopeKind::Class)
    if (const Ty* base = foundInBase ? foundInBase : instantiationOfBase(t, cls, l.foundIn, 0))
      owner = base; // `v.x` with x declared in the base Vector2<T, V>: that base's instantiation binds T
  r.subst = impl.substFor(owner);
  if (!r.subst.empty())
    instantiateClass(types.unqualified(owner));
  for (const Subst::Pair& p : usingArgs.pairs)
    if (!r.subst.find(p.param))
      r.subst.pairs.push_back(p);
  if (l.found == Found::Dependent)
  {
    r.type = types.param(l.decl);
    return r;
  }
  // Several `when` data members of the name in a class template (design.md 19, an #ifdef/#else pair: `when
  // (isTriviallyCopyable<T>) T copy; when (!isTriviallyCopyable<T>) short copy;`): the instance's is the one whose
  // condition holds under its arguments, as its layout has it (codegen's whenMemberHolds). None, or two, is an error.
  if (l.decl->kind == NodeKind::VariableDecl && l.decl->when && l.decl->whenKnown < 0 && l.overloads && l.overloads->size() > 1 &&
      !types.isDependent(owner) && !r.subst.empty())
  {
    int holding = 0;
    bool undecided = false;
    if (Decl* chosen = impl.whenMemberOf(l.decl, r.subst, holding, undecided))
    {
      r.decl = chosen;
      r.overloads = nullptr;
    }
    else if (!undecided)
    {
      if (file && !file->isImported && !probing && token)
        impl.reportCheckerError(file, token, "'" + std::string(symbols.name(symbol)) + "' " +
                                                 (holding == 0 ? "does not exist in " + types.toString(owner, &symbols) + ": none of its `when` conditions holds there"
                                                               : "is declared twice in " + types.toString(owner, &symbols) + ": the `when` conditions of " +
                                                                   std::to_string(holding) + " of its declarations hold there") +
                                                 " (design.md 19)");
      r.type = types.unknown();
      return r;
    }
  }
  const Ty* declared = impl.declaredTypeOf(r.decl, &r.subst, 0);
  if (impl.containsAuto(declared))
  {
    auto* v = r.decl->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(r.decl) : nullptr;
    declared = v && v->init && v->init->ty ? impl.deduceVariable(v, declared, v->init->ty, v->init) : types.unknown();
    if (!declared->isKnown())
      r.why = Why::Auto;
  }
  r.type = declared;
  return r;
}

auto GlobalScope::Impl::Walker::hasUnknownBase(Scope* cls, int depth) -> bool
{
  if (!cls || depth > 16 || cls->baseTypes.empty())
    return false;
  impl.ensureBases(cls, 0);
  if (cls->baseScopes.size() < cls->baseTypes.size())
    return true;
  for (Scope* b : cls->baseScopes)
    if (hasUnknownBase(b, depth + 1))
      return true;
  return false;
}

auto GlobalScope::Impl::Walker::typeOfMember(MemberExpr* m) -> const Ty*
{
  checkPostfixAfterParenthesisedType(m->base, m->token);
  if (!m->dynamicMember && m->op == P::Dot && m->member.parts.size() == 1 && reflectionSubject(m->base) &&
      symbols.name(m->member.parts[0].symbol) == "size")
    return typeOfReflectionSize(m);
  const Ty* base = walkExpr(m->base);
  m->objectQualifiers = 0;
  if (m->dynamicMember)
  {
    // `object.[m]`: the data member the descriptor m names (reflection, design.md 8.3).
    const Ty* d = types.stripRef(walkExpr(m->dynamicMember));
    const Ty* object = m->op == P::Arrow || m->op == P::SafeArrow ? objectForArrow(base, 0, m->base) : base;
    if (!d || !d->isKnown())
      return unknown(Why::Base);
    if (d->kind != TyKind::Member || !d->decl)
    {
      m->resolved = nullptr;
      ++stats.membersDependent;
      return types.isDependent(d) ? d : unknown(Why::Unsupported); // in a template body: dependent until the loop binds m
    }
    m->resolved = d->decl;
    ++stats.membersBound;
    const Ty* t = d->inner ? d->inner : types.unknown();
    const Ty* obj = object ? types.stripRef(object) : nullptr;
    if (obj && obj->isConst && t->isKnown() && !t->isReference() && !t->isConst)
    {
      m->objectQualifiers = 1;
      t = types.qualified(t, true, t->isVolatile);
    }
    return t;
  }
  for (const NamePart& part : m->member.parts)
    for (Node* arg : part.templateArgs)
      walkTemplateArgument(arg);
  if (m->member.empty())
    return unknown(Why::Unsupported);
  const NamePart& last = m->member.last();
  uint32_t symbol = last.special == 2 && last.opToken < uint32_t(P::Count) ? impl.opSymbols[last.opToken] : last.symbol;
  if (symbol == UINT32_MAX)
  {
    if (last.special == 1)
    {
      // obj.~Foo()
      ++stats.membersBound;
      return types.function(types.voidType(), {}, false);
    }
    return unknown(Why::Unsupported);
  }
  const Ty* object = base;
  if (m->op == P::Arrow || m->op == P::SafeArrow)
    object = objectForArrow(base, 0, m->base);
  if (!object || !object->isKnown())
  {
    ++stats.membersUnknownBase;
    ++stats.unknownBaseMembers[symbol];
    return unknown(Why::Base);
  }
  if (const Ty* descriptor = types.stripRef(object); descriptor->kind == TyKind::Member)
  {
    // A reflection descriptor (`for constexpr (auto m : members(T))`): m.name, m.offset, m.type
    // (written as a type: `a.type value;`, read as decltype(a.type)); an alternative's
    // (`alternatives(U)`) also a.tag, its U::Tag value.
    m->resolved = nullptr;
    ++stats.membersBound;
    std::string_view which = symbols.name(symbol);
    if (which == "name")
      return types.pointer(types.qualified(types.charType(), true, false));
    if (descriptor->decl && descriptor->decl->kind == NodeKind::EnumeratorDecl)
    {
      // A descriptor of enumerators(E) (design.md 8.3): e.value, the enumerator's value, a constant of E.
      if (which == "value")
        return descriptor->inner ? descriptor->inner : types.unknown();
      reportHere(m->token, "an enumerator's descriptor has name and value only");
      return unknown(Why::Member);
    }
    if (descriptor->decl && descriptor->decl->kind == NodeKind::FunctionDecl)
    {
      // A descriptor of methods(T) (design.md 8.3): f.pointer, the pointer to the member function, a constant; f.isNoDiscard;
      // f.parameterNames.
      if (which == "pointer")
      {
        m->resolved = descriptor->decl; // (named here: its access is checked, and it counts as used, as `&T::f` would)
        return descriptor->inner ? descriptor->inner : types.unknown();
      }
      if (which == "isNoDiscard")
        return types.boolType();
      if (which == "parameterNames") // (its parameters' names, then a null pointer: a `const char* const*` constant)
        return types.pointer(types.qualified(types.pointer(types.qualified(types.charType(), true, false)), true, false));
      reportHere(m->token, "a descriptor of methods(T) has name, pointer, isNoDiscard and parameterNames only");
      return unknown(Why::Member);
    }
    if (which == "type")
      return descriptor->inner ? descriptor->inner : types.unknown();
    size_t index = 0;
    if (ClassDecl* u = alternativeOf(descriptor, index))
      return which == "tag" && u->tagEnum ? impl.tagTypeOf(u, descriptor->args.empty() ? nullptr : descriptor->args[0])
           : which == "boxed"            ? types.boolType() // (kept on the heap: design.md 8.5, "inline(N)")
                                         : unknown(Why::Member);
    if (which == "offset")
      return types.sizeType();
    if (which == "hasInitializer" && descriptor->decl && descriptor->decl->kind == NodeKind::VariableDecl)
      return types.boolType(); // (whether it has a default member initializer, a constant: design.md 8.3)
    if (which == "initializer" && descriptor->inner && descriptor->decl && descriptor->decl->kind == NodeKind::VariableDecl)
    {
      // The member's default value alone (its default member initializer, else its default construction), as a
      // value of its type: no object is made (kovarex, 2026-11-21, design.md 8.3). A reference member's is an error,
      // the code generator's (Emitter::memberInitializerAlone).
      return types.unqualified(types.stripRef(descriptor->inner));
    }
    return unknown(Why::Member);
  }
  MemberResult r = memberOf(object, symbol, &m->member, m->token);
  m->resolved = r.decl;
  if (r.decl)
  {
    // (A plain member function of a known object is bound whatever its type says yet: one whose
    // `auto` result is not deduced yet (another thread deducing it) read as dependent, so the count
    // depended on the threads' timing: `getScreenPositionFunction()`, the headline at -j 8 and 32.)
    bool plainFunction = r.decl->kind == NodeKind::FunctionDecl && r.decl->templateParams.empty() && !types.isDependent(types.stripRef(object));
    if (r.type && types.isDependent(r.type) && !plainFunction)
      ++stats.membersDependent;
    else
      ++stats.membersBound;
  }
  else if (r.why == Why::Base)
    ++stats.membersUnknownBase;
  if (r.why != Why::None)
    return unknown(r.why);
  if (r.type && r.type->kind == TyKind::Function && last.special == 0)
  {
    // `obj.method` used as a value is only meaningful in a call, which handles overloads.
  }
  // A data member of a const object is const (`rectangle.data.begin()` with `const Rect&
  // rectangle` calls the const begin()), unless it is mutable, static or a reference; an array
  // member's elements are (`this->cells[0] = 5;` in a const member function was no error).
  // (What it adds, decltype of the access leaves out: objectQualifiers.)
  if (r.type && r.decl && r.decl->kind == NodeKind::VariableDecl && !(r.decl->flags & (DF_Static | DF_Mutable | DF_Typedef)) &&
      !r.type->isReference() && r.type->isKnown() && !Impl::isConstObject(r.type))
    if (const Ty* obj = types.stripRef(object); obj && obj->isConst)
    {
      m->objectQualifiers = uint8_t(1 | (obj->isVolatile && !r.type->isVolatile ? 2 : 0));
      return types.qualified(r.type, true, r.type->isVolatile || obj->isVolatile);
    }
  // (of a volatile one volatile, the same way, a mutable one too, and read and written as one)
  if (r.type && r.decl && r.decl->kind == NodeKind::VariableDecl && !(r.decl->flags & (DF_Static | DF_Typedef)) && !r.type->isReference() && r.type->isKnown())
    if (const Ty* obj = types.stripRef(object); obj && obj->isVolatile)
    {
      m->objectQualifiers = r.type->isVolatile ? 0 : 2;
      return types.qualified(r.type, r.type->isConst, true);
    }
  return r.type ? r.type : types.unknown();
}

auto GlobalScope::Impl::Walker::reachesClassScope(Scope* cls, Scope* target, int depth) -> bool
{
  if (cls == target)
    return true;
  if (depth > 16 || cls->kind != ScopeKind::Class || cls->baseTypes.empty())
    return false;
  impl.ensureBases(cls, depth);
  for (Scope* b : cls->baseScopes)
    if (reachesClassScope(b, target, depth + 1))
      return true;
  return false;
}

auto GlobalScope::Impl::Walker::thisReachesClassScope(Scope* target) -> bool
{
  if (!target || !thisType || thisType->kind != TyKind::Pointer || !thisType->inner)
    return false;
  const Ty* self = types.unqualified(thisType->inner);
  Scope* cls = impl.classScopeOf(self);
  if (!cls)
    return false;
  if (reachesClassScope(cls, target, 0))
    return true;
  if (!impl.hasUnlinkedBase(cls, 0))
    return false; // (`Math::clamp(x, 0, 1)` in a member function: no base the scopes left unlinked, no walk of the bases' types)
  // A base the scopes cannot link, a template's parameter or a class named by one, in the class or in a base of it
  // (`using Super = P;`, Unreal's TDelegate through UserPolicy::FDelegateExtras; `class Concrete : public Pane<Base>`
  // with `template<typename W> class Pane : public W`): the bases as the instance's arguments make them (until
  // 2026-11-29 `Super::get()` in a const member function had no object, and a const and a non-const overload were
  // "ambiguous").
  const Ty* instance = activeSubst ? impl.substitute(self, *activeSubst) : self;
  return instance && instance->isKnown() && !types.isDependent(instance) && impl.instantiationOfBase(instance, cls, target, 0);
}

auto GlobalScope::Impl::Walker::reportAmbiguousCall(CallExpr* c, const NamePart& name, const std::vector<const Ty*>& argTypes, const std::vector<FunctionDecl*>& tied, const Subst* classSubst) -> void
{
  if (!Impl::ambiguousCallsAreErrors || tied.size() < 2 || inGenericTemplate() || probing)
    return;
  for (const Ty* a : argTypes)
    if (!a || !a->isKnown() || types.isDependent(a) || Impl::mentionsUnknown(a))
      return;
  std::vector<std::string> candidates;
  for (FunctionDecl* f : tied)
  {
    const Ty* ft = impl.declaredTypeOf(f, classSubst, 0);
    // (a function template's type names its own parameters: `int32(T)` beside `int32(T&)` is
    // as ambiguous, C++'s partial ordering finding neither more specialised)
    if (!ft || (types.isDependent(ft) && f->templateParams.empty()))
      return;
    candidates.push_back(types.toString(ft, &impl.symbols) + " (" + Impl::locationOf(f->file, f->token) + ")");
  }
  std::sort(candidates.begin(), candidates.end());
  std::string message = "the call of " + impl.namePartText(name) + " with (";
  for (size_t i = 0; i < argTypes.size(); ++i)
    message += (i ? ", " : "") + types.toString(argTypes[i], &impl.symbols);
  message += ") is ambiguous between " + candidates[0];
  for (size_t i = 1; i < candidates.size(); ++i)
    message += (i + 1 == candidates.size() ? " and " : ", ") + candidates[i];
  impl.reportCheckerError(file, c->token, message);
}

auto GlobalScope::Impl::Walker::tiedByUnknownArgument(const std::vector<const Ty*>& argTypes, const std::vector<FunctionDecl*>& tied) -> bool
{
  if (tied.size() < 2 || inGenericTemplate() || probing)
    return false;
  // (a type of a parameter there is no generic walk's: one the checker could not compute, `<unknown>::Type`; and no
  // type at all, a brace list's with an element of unknown type, braceListType's null, which until 2026-12-14 tied them
  // and the first was called, silently)
  return std::any_of(argTypes.begin(), argTypes.end(),
                     [&](const Ty* a) { return !a || !a->isKnown() || Impl::mentionsUnknown(a) || types.isDependent(a); });
}

auto GlobalScope::Impl::Walker::reportAmbiguousOperator(uint32_t token, P op, const std::vector<const Ty*>& operands, const std::vector<FunctionDecl*>& tied, const Subst* classSubst,
                                                       bool builtin) -> void
{
  if (!Impl::ambiguousCallsAreErrors || tied.size() + (builtin ? 1 : 0) < 2 || inGenericTemplate() || probing)
    return;
  for (const Ty* a : operands)
    if (!a || !a->isKnown() || types.isDependent(a) || Impl::mentionsUnknown(a))
      return;
  std::vector<std::string> candidates;
  for (FunctionDecl* f : tied)
  {
    const Ty* ft = impl.declaredTypeOf(f, classSubst, 0);
    if (!ft || (types.isDependent(ft) && f->templateParams.empty()))
      return;
    candidates.push_back(types.toString(ft, &impl.symbols) + " (" + Impl::locationOf(f->file, f->token) + ")");
  }
  std::sort(candidates.begin(), candidates.end());
  std::string spelling(op == P::LBracket ? "[]" : op < P::Count ? punctuatorSpelling(op) : "?");
  if (builtin)
    candidates.push_back("the built-in operator " + spelling + " ([over.match.oper] 3: neither takes the operands better)");
  std::string message = "the operator " + spelling + " on ";
  for (size_t i = 0; i < operands.size(); ++i)
    message += (i ? " and " : "") + types.toString(types.unqualified(types.stripRef(operands[i])), &impl.symbols);
  message += " is ambiguous between " + candidates[0];
  for (size_t i = 1; i < candidates.size(); ++i)
    message += (i + 1 == candidates.size() ? " and " : ", ") + candidates[i];
  impl.reportCheckerError(file, token, message);
}

auto GlobalScope::Impl::Walker::sayOperatorTie(const OperatorTie& tie) -> void
{
  if (!tie.found)
    return;
  if (!tie.memberAndFree)
    return reportAmbiguousOperator(tie.token, tie.op, tie.operands, tie.tied, tie.hasClassSubst ? &tie.classSubst : nullptr);
  std::string spelling(tie.op < P::Count ? punctuatorSpelling(tie.op) : std::string_view("?"));
  reportHere(tie.token, "the operator " + spelling + " on " + types.toString(types.unqualified(types.stripRef(tie.operands[0])), &symbols) + " and " +
                          types.toString(types.unqualified(types.stripRef(tie.operands[1])), &symbols) + " is ambiguous: the class's member operator" + spelling +
                          " and a free one take the operands equally well");
}

auto GlobalScope::Impl::Walker::reportPrivateTakenOver(CallExpr* c, const NamePart& name, const std::vector<const Ty*>& argTypes, FunctionDecl* own,
                                                      FunctionDecl* global, const Subst* classSubst) -> void
{
  for (const Ty* a : argTypes)
    if (!a || !a->isKnown() || types.isDependent(a) || Impl::mentionsUnknown(a))
      return;
  auto described = [&](FunctionDecl* f)
  {
    const Ty* ft = impl.declaredTypeOf(f, classSubst, 0);
    return (ft ? types.toString(ft, &impl.symbols) : impl.namePartText(name)) + " (" + Impl::locationOf(f->file, f->token) + ")";
  };
  std::string message = "the call of " + impl.namePartText(name) + " with (";
  for (size_t i = 0; i < argTypes.size(); ++i)
    message += (i ? ", " : "") + types.toString(argTypes[i], &impl.symbols);
  message += ") takes this file's private " + described(own) + ", and the global " + described(global) +
             " better: rename the private function, or convert the arguments to its parameters (C++ calls the global one only where the file "
             "includes its declaration, design.md 15)";
  reportHere(c->token, message);
}

auto GlobalScope::Impl::Walker::alignValType() -> const Ty*
{
  Decl* d = impl.libraryDecl("align_val_t", NodeKind::EnumDecl);
  return d ? impl.selfType(d) : nullptr;
}

auto GlobalScope::Impl::Walker::newExtended(const Ty* t) -> bool
{
  if (!t || !t->isKnown() || types.isDependent(t))
    return false;
  std::optional<int64_t> a = impl.constAlignOf(t, 0);
  return a && *a > 16;
}

auto GlobalScope::Impl::Walker::usualDeallocation(const Ty* t, uint32_t token, bool& sized, bool& declared, bool array, bool* aligned) -> FunctionDecl*
{
  sized = false;
  declared = false;
  if (aligned)
    *aligned = false;
  MemberResult r = memberOf(t, array ? impl.symOperatorDeleteArray : impl.symOperatorDelete, nullptr, token, false);
  if (!r.decl || r.decl->kind != NodeKind::FunctionDecl)
    return nullptr;
  declared = true;
  std::vector<FunctionDecl*> candidates;
  if (r.overloads)
  {
    for (const Entry& c : *r.overloads)
      if (c.decl && c.decl->kind == NodeKind::FunctionDecl)
        candidates.push_back(static_cast<FunctionDecl*>(c.decl));
  }
  else
    candidates.push_back(static_cast<FunctionDecl*>(r.decl));
  // An object aligned to more than 16 bytes, or an array of them: the forms taking std::align_val_t last, `(void*,
  // align_val_t)` before `(void*, size_t, align_val_t)`, when the class declares one ([expr.delete] 10); else the others
  const Ty* alignTy = aligned && newExtended(t) ? alignValType() : nullptr;
  auto paramIs = [&](FunctionDecl* f, size_t i, const Ty* want)
  {
    const Ty* p = impl.declaredTypeOf(f->params[i], &r.subst, 0);
    return p && types.unqualified(types.stripRef(p)) == want;
  };
  if (alignTy)
  {
    FunctionDecl* alignedWithSize = nullptr;
    for (FunctionDecl* f : candidates)
    {
      if (!f->templateParams.empty())
        continue;
      if (f->params.size() == 2 && paramIs(f, 1, alignTy))
      {
        *aligned = true;
        return f;
      }
      if (f->params.size() == 3 && !alignedWithSize && paramIs(f, 1, types.sizeType()) && paramIs(f, 2, alignTy))
        alignedWithSize = f;
    }
    if (alignedWithSize)
    {
      *aligned = true;
      sized = true;
      return alignedWithSize;
    }
  }
  FunctionDecl* withSize = nullptr;
  for (FunctionDecl* f : candidates)
  {
    if (!f->templateParams.empty())
      continue;
    if (f->params.size() == 1)
      return f; // (of the class's own, the one without a size, [expr.delete] 10)
    if (f->params.size() == 2 && !withSize)
      if (const Ty* second = impl.declaredTypeOf(f->params[1], &r.subst, 0); second && types.unqualified(types.stripRef(second)) == types.sizeType())
        withSize = f;
  }
  sized = withSize != nullptr;
  return withSize;
}

auto GlobalScope::Impl::Walker::chooseAllocation(NewExpr* n, const Ty* t, bool array) -> void
{
  n->allocator = nullptr;
  n->deallocator = nullptr;
  n->allocatorArgs = {};
  n->deallocatorArgs = {};
  n->sizedDeallocation = false;
  n->alignedAllocation = false;
  n->alignedDeallocation = false;
  MemberResult r;
  if (t && t->kind == TyKind::Class && !n->global)
    r = memberOf(t, array ? impl.symOperatorNewArray : impl.symOperatorNew, nullptr, n->token, false);
  if (!r.decl || r.decl->kind != NodeKind::FunctionDecl)
  {
    chooseGlobalAllocation(n, t, array);
    return;
  }
  std::vector<const Ty*> argTypes{types.sizeType()};
  for (const Ty* a : argTypesOf(n->placement))
    argTypes.push_back(a);
  bool ambiguous = false;
  FunctionDecl* f = nullptr;
  // A type aligned to more than 16 bytes, an array's element type too: the form with its alignment after the size first
  // ([expr.new] 19, C++17)
  if (const Ty* alignTy = newExtended(t) ? alignValType() : nullptr)
  {
    std::vector<const Ty*> alignedTypes = argTypes;
    alignedTypes.insert(alignedTypes.begin() + 1, alignTy);
    FunctionDecl* g = pickOverload(r.decl, r.overloads, alignedTypes, &r.subst, nullptr, ambiguous);
    if (g && !ambiguous)
    {
      f = g;
      n->alignedAllocation = true;
    }
    ambiguous = false;
  }
  if (!f)
    f = pickOverload(r.decl, r.overloads, argTypes, &r.subst, nullptr, ambiguous);
  if (!f || ambiguous)
  {
    std::string with;
    for (const Ty* a : argTypes)
      with += (with.empty() ? "" : ", ") + types.toString(types.unqualified(types.stripRef(a)), &symbols);
    std::string name = array ? "operator new[]" : "operator new";
    reportHere(n->token, std::string(array ? "the new[] of " : "the new of a ") + types.toString(t, &symbols) +
                             (ambiguous ? " is ambiguous: more than one of its class's " + name + " takes (" : ": none of its class's " + name + " takes (") + with + ")" +
                             (ambiguous ? "" : " (`::new` allocates with the global one)"));
    return;
  }
  if (!f->templateParams.empty())
  {
    reportHere(n->token, "a class's own operator new that is a template is not supported yet");
    return;
  }
  n->allocator = f;
  // (sizedDeallocation: the class's usual operator delete takes the size; an array's then has a
  // cookie, whatever operator new[] made it, for delete[] to know its size)
  bool declared = false;
  FunctionDecl* usual = usualDeallocation(t, n->token, n->sizedDeallocation, declared, array, &n->alignedDeallocation);
  if (n->placement.empty())
  {
    n->deallocator = usual;
    return;
  }
  n->sizedDeallocation = false;
  n->alignedDeallocation = false;
  // A placement form's: the operator delete whose parameters after the first are the operator
  // new's, none when the class declares no such one (the memory is then not given back, as in C++).
  MemberResult d = memberOf(t, array ? impl.symOperatorDeleteArray : impl.symOperatorDelete, nullptr, n->token, false);
  if (!d.decl || d.decl->kind != NodeKind::FunctionDecl)
    return;
  std::vector<FunctionDecl*> candidates;
  if (d.overloads)
  {
    for (const Entry& c : *d.overloads)
      if (c.decl && c.decl->kind == NodeKind::FunctionDecl)
        candidates.push_back(static_cast<FunctionDecl*>(c.decl));
  }
  else
    candidates.push_back(static_cast<FunctionDecl*>(d.decl));
  for (FunctionDecl* g : candidates)
  {
    if (g->params.size() != f->params.size() || !g->templateParams.empty())
      continue;
    bool same = true;
    for (size_t i = 1; i < f->params.size() && same; ++i)
      same = impl.declaredTypeOf(f->params[i], &r.subst, 0) == impl.declaredTypeOf(g->params[i], &d.subst, 0);
    if (same)
    {
      n->deallocator = g;
      return;
    }
  }
}

auto GlobalScope::Impl::Walker::chooseGlobalAllocation(NewExpr* n, const Ty* t, bool array) -> void
{
  // (malloc, or the placement at an address; `new (std::nothrow) T` calls the library's operator new(size_t, const
  // std::nothrow_t&) in a program without allocation functions of its own too, null where `new T` throws BadAlloc)
  bool nothrow = n->placement.size() == 1 && n->placement[0] && impl.isNothrowTag(n->placement[0]->ty);
  if (!t || !t->isKnown() || types.isDependent(t) || (!impl.programAllocationFunctions() && !nothrow))
    return;
  Lookup l;
  if (!impl.lookupInScope(&impl.root, array ? impl.symOperatorNewArray : impl.symOperatorNew, l, 0))
    return;
  std::vector<const Ty*> argTypes{types.sizeType()};
  for (const Ty* a : argTypesOf(n->placement))
    argTypes.push_back(a);
  bool ambiguous = false;
  FunctionDecl* f = nullptr;
  std::vector<const Ty*> chosenFor = argTypes; // (the argument types f was chosen for: the aligned form's with the alignment)
  // A type aligned to more than 16 bytes, an array's element type too: the form with its alignment, a std::align_val_t,
  // after the size first ([expr.new] 19, C++17), the library's `operator new(size_t, std::align_val_t)` or the program's
  // own, and a placement form's (Unreal's `operator new(size_t, std::align_val_t, FMemStackBase&, int32)`). Until
  // 2026-12-01 only a placement form's: `new T` of such a type in a program with allocation functions of its own was
  // codegen's refusal (Unreal's FNamedTaskThread, alignas(64)), and new[] of one operator new[](size_t)'s block, 16-aligned,
  // silently.
  if (const Ty* alignTy = newExtended(t) ? alignValType() : nullptr)
  {
    std::vector<const Ty*> alignedTypes = argTypes;
    alignedTypes.insert(alignedTypes.begin() + 1, alignTy);
    FunctionDecl* g = pickOverload(l.decl, l.overloads, alignedTypes, nullptr, nullptr, ambiguous);
    if (g && !ambiguous)
    {
      f = g;
      n->alignedAllocation = true;
      chosenFor = alignedTypes;
    }
    ambiguous = false;
  }
  if (!f)
    f = pickOverload(l.decl, l.overloads, argTypes, nullptr, nullptr, ambiguous);
  if (!f || ambiguous)
  {
    const Ty* place = n->placement.size() == 1 ? types.unqualified(types.stripRef(argTypes[1])) : nullptr;
    if (!ambiguous && place && (place->kind == TyKind::Pointer || place->kind == TyKind::Array))
      return; // `new (p) T`: the library's placement at an address
    std::string with;
    for (const Ty* a : argTypes)
      with += (with.empty() ? "" : ", ") + types.toString(types.unqualified(types.stripRef(a)), &symbols);
    reportHere(n->token, std::string(ambiguous ? "more than one" : "no") + " global " + (array ? "operator new[]" : "operator new") + " takes (" + with + ")");
    return;
  }
  // A template (Unreal's `template <typename T, uint32 N, typename A> void* operator new(size_t, TChunkedArray<T, N, A>&)`,
  // which TChunkedArray's `new (this) T(item)` calls): its arguments deduced from the size and the placement arguments, as a
  // call's are, and its instance checked; in a template's own walk, where they depend on its parameters, each instance's walk
  // decides (classes/placement_new_gives_the_object_to_an_operator_new_taking_it)
  Subst allocatorSubst;
  if (!f->templateParams.empty())
  {
    impl.deduceCall(f, impl.declaredTypeOf(f, nullptr, 0), chosenFor, allocatorSubst);
    impl.fillDefaultTemplateArgs(f, allocatorSubst);
    std::vector<const Ty*> deduced;
    for (Decl* p : f->templateParams)
    {
      const Ty* a = allocatorSubst.find(p);
      if (a && a->isKnown() && types.isDependent(a))
        return;
      if (!a || !a->isKnown() || a->kind == TyKind::Pack)
      {
        reportHere(n->token, std::string("the template arguments of the global ") + (array ? "operator new[]" : "operator new") + " it calls could not be deduced");
        return;
      }
      deduced.push_back(a);
    }
    n->allocatorArgs = Span<const Ty*>{impl.instanceArena().array(deduced.data(), deduced.size()), uint32_t(deduced.size())};
    instantiateFunction(f, allocatorSubst, false, nullptr);
  }
  n->allocator = f;
  if (n->placement.empty())
    return; // (the usual global operator delete gives it back: codegen's globalDeallocation)
  // A placement form's: the global operator delete whose parameters after the first are its, none
  // when there is no such one (the memory is then not given back, as in C++).
  Lookup d;
  if (!impl.lookupInScope(&impl.root, array ? impl.symOperatorDeleteArray : impl.symOperatorDelete, d, 0))
    return;
  std::vector<Decl*> all;
  if (d.overloads)
    for (const Entry& c : *d.overloads)
      all.push_back(c.decl);
  else
    all.push_back(d.decl);
  // (f's parameter types, its instance's when it is a template)
  std::vector<const Ty*> fParams;
  for (Decl* p : f->params)
  {
    const Ty* pt = impl.declaredTypeOf(p, nullptr, 0);
    fParams.push_back(pt && !allocatorSubst.pairs.empty() ? impl.substitute(pt, allocatorSubst) : pt);
  }
  for (Decl* c : all)
  {
    if (!c || c->kind != NodeKind::FunctionDecl || impl.replacedAllocation(static_cast<FunctionDecl*>(c)))
      continue;
    auto* g = static_cast<FunctionDecl*>(c);
    if (g->params.size() != f->params.size())
      continue;
    Subst s;
    std::vector<const Ty*> deduced;
    if (!g->templateParams.empty())
    {
      // A template matches when the deduction of its arguments from f's parameter types gives them all, and its parameter
      // types after the first are then f's ([temp.deduct.decl] 1, [expr.new] 24: Unreal's delegates' operator new and
      // operator delete of a `const TWriteLockedDelegateAllocation<ThreadSafetyMode>&`).
      const Ty* gTy = impl.declaredTypeOf(g, nullptr, 0);
      if (!gTy || gTy->kind != TyKind::Function || gTy->args.empty())
        continue;
      std::vector<const Ty*> from = fParams;
      from[0] = gTy->args[0];
      impl.deduceCall(g, gTy, from, s);
      impl.fillDefaultTemplateArgs(g, s);
      for (Decl* p : g->templateParams)
        if (const Ty* a = s.find(p); a && a->isKnown() && !types.isDependent(a) && a->kind != TyKind::Pack)
          deduced.push_back(a);
      if (deduced.size() != g->templateParams.size())
        continue;
    }
    bool same = true;
    for (size_t i = 1; i < f->params.size() && same; ++i)
    {
      const Ty* gt = impl.declaredTypeOf(g->params[i], nullptr, 0);
      same = (gt && !s.pairs.empty() ? impl.substitute(gt, s) : gt) == fParams[i];
    }
    if (!same)
      continue;
    n->deallocator = g;
    if (!deduced.empty())
    {
      n->deallocatorArgs = Span<const Ty*>{impl.instanceArena().array(deduced.data(), deduced.size()), uint32_t(deduced.size())};
      instantiateFunction(g, s, false, nullptr);
    }
    return;
  }
}

auto GlobalScope::Impl::Walker::pickOverload(Decl* primary, const std::vector<Entry>* overloads, const std::vector<const Ty*>& argTypes, const Subst* classSubst, const Ty* objectTy, bool& ambiguous, const NamePart* namePart, Span<Expr*> callArgs, std::vector<FunctionDecl*>* tied, EntrySubsts* instances) -> FunctionDecl*
{
  std::vector<FunctionDecl*> candidates;
  std::vector<size_t> entryOf; // each candidate's entry of overloads (SIZE_MAX: primary)
  if (overloads)
  {
    for (size_t i = 0; i < overloads->size(); ++i)
      if (const Entry& e = (*overloads)[i]; e.decl && e.decl->kind == NodeKind::FunctionDecl)
      {
        candidates.push_back(static_cast<FunctionDecl*>(e.decl));
        entryOf.push_back(i);
      }
  }
  else if (primary && primary->kind == NodeKind::FunctionDecl)
  {
    candidates.push_back(static_cast<FunctionDecl*>(primary));
    entryOf.push_back(SIZE_MAX);
  }
  // The library's allocation function a program replaced is no candidate: the program's is it.
  if (candidates.size() > 1)
    for (size_t i = candidates.size(); i-- > 0;)
      if (impl.replacedAllocation(candidates[i]))
      {
        candidates.erase(candidates.begin() + i);
        entryOf.erase(entryOf.begin() + i);
      }
  // (with instances: each candidate's class arguments, InstanceArgs)
  std::vector<const Subst*> substs;
  if (instances)
    for (size_t k : entryOf)
      substs.push_back(k < instances->perEntry.size() ? instances->perEntry[k] : nullptr);
  const std::vector<const Subst*>* perCandidate = instances ? &substs : nullptr;
  size_t chosen = SIZE_MAX;
  auto answer = [&](FunctionDecl* f)
  {
    if (instances)
    {
      size_t k = f && chosen < entryOf.size() ? entryOf[chosen] : SIZE_MAX;
      instances->chosen = k < instances->perEntry.size() ? instances->perEntry[k] : nullptr;
      instances->chosenClass = k < instances->classes.size() ? instances->classes[k] : nullptr;
    }
    return f;
  };
  // The arguments that are the literal 0, a null pointer for a pointer parameter.
  std::vector<bool> nullConstants;
  bool anyNull = false;
  for (Expr* a : callArgs)
  {
    Expr* x = a;
    while (x && x->kind == NodeKind::ParenExpr)
      x = static_cast<ParenExpr*>(x)->inner;
    bool zero = false;
    if (x && x->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(x)->literalKind == TokenKind::Number)
    {
      std::string_view text = spelling(static_cast<LiteralExpr*>(x));
      zero = isZeroLiteral(text);
    }
    nullConstants.push_back(zero);
    anyNull = anyNull || zero;
  }
  const std::vector<bool>* nulls = anyNull ? &nullConstants : nullptr;
  // The arguments that are bit-fields promoting by their width (`unsigned u3 : 3` to int): their
  // conversion to that type ranks as a promotion ([conv.prom] 5, [over.ics.scs]).
  std::vector<const Ty*> promotions;
  bool anyPromotion = false;
  for (size_t i = 0; i < callArgs.size(); ++i)
  {
    const Ty* promoted = i < argTypes.size() ? impl.bitFieldPromotion(callArgs[i], argTypes[i], ctx().subst) : nullptr;
    promotions.push_back(promoted);
    anyPromotion = anyPromotion || promoted;
  }
  const std::vector<const Ty*>* bitFields = anyPromotion ? &promotions : nullptr;
  if (!namePart && !callSets)
    return answer(impl.chooseAmong(candidates, argTypes, classSubst, objectTy, ambiguous, nullptr, nulls, tied, bitFields, perCandidate, &chosen));
  // The explicit template arguments (`load<bool>()`): a candidate with fewer parameters than
  // the list names (`typeIndex<T, Tail...>` with Tail known), and no pack to take the rest,
  // is not one, nor one whose parameter is of another kind than its argument. An overload set
  // among the arguments: only a candidate that takes one of its functions (takesCallSets).
  Narrowing firstNarrowing;
  std::function<bool(FunctionDecl*, Subst&)> bind = [&](FunctionDecl* f, Subst& s)
  {
    if (!takesCallSets(f, s))
      return false;
    if (!namePart || !namePart->hasTemplateArgs)
      return true;
    if (namePart->templateArgs.empty()) // `f<>(1)`: a template, its arguments all deduced; never a plain f
      return !f->templateParams.empty() || (f->flags & DF_Constructor);
    size_t n = f->templateParams.size();
    size_t before = s.pairs.size();
    Narrowing narrowed;
    size_t given = bindExplicitArgs(f, *namePart, callArgs, s, true, &narrowed);
    if (given > n && !(n && static_cast<TemplateParamDecl*>(f->templateParams[n - 1])->isPack))
      return false;
    for (size_t i = before; i < s.pairs.size(); ++i)
      if (!argumentKindFits(s.pairs[i].type, static_cast<TemplateParamDecl*>(s.pairs[i].param)))
        return false; // `create<Abs>` names no `template<VoronoiType TYPE> create`
    // A value its parameter's type cannot hold makes the substitution fail ([temp.deduct] 2.2): `f<256>()` names no
    // `template<u8 N> f` (until 2026-12-04 it was f<0>, silently); with no other candidate, the error says why.
    if (!narrowed.message.empty())
    {
      if (firstNarrowing.message.empty())
        firstNarrowing = narrowed;
      return false;
    }
    return true;
  };
  FunctionDecl* picked = answer(impl.chooseAmong(candidates, argTypes, classSubst, objectTy, ambiguous, &bind, nulls, tied, bitFields, perCandidate, &chosen));
  if (!picked && !ambiguous && !firstNarrowing.message.empty())
    reportCheck(firstNarrowing.token, firstNarrowing.message);
  return picked;
}

auto GlobalScope::Impl::Walker::packParamIn(Node* n, int depth) -> Decl*
{
  if (!n || depth > 32)
    return nullptr;
  switch (n->kind)
  {
    case NodeKind::NameExpr:
    {
      // Before the walk resolved the name (an instance's copy, typed the first time), the
      // parameter it names among the locals.
      auto* name = static_cast<NameExpr*>(n);
      Decl* d = name->resolved;
      if (!d && name->name.parts.size() == 1 && !name->name.parts[0].hasTemplateArgs)
        d = locals.find(name->name.parts[0].symbol);
      return d && d->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(d)->isPack ? d : nullptr;
    }
    case NodeKind::ParenExpr: return packParamIn(static_cast<ParenExpr*>(n)->inner, depth + 1);
    case NodeKind::UnaryExpr: return packParamIn(static_cast<UnaryExpr*>(n)->operand, depth + 1);
    case NodeKind::CastExpr: return packParamIn(static_cast<CastExpr*>(n)->operand, depth + 1);
    case NodeKind::NamedCastExpr: return packParamIn(static_cast<NamedCastExpr*>(n)->operand, depth + 1);
    case NodeKind::MemberExpr: return packParamIn(static_cast<MemberExpr*>(n)->base, depth + 1);
    case NodeKind::BinaryExpr: // `v * 2` (`[...w = v * 2]`, `f(v + 1)...`)
      if (Decl* d = packParamIn(static_cast<BinaryExpr*>(n)->lhs, depth + 1))
        return d;
      return packParamIn(static_cast<BinaryExpr*>(n)->rhs, depth + 1);
    case NodeKind::CallExpr:
    {
      auto* c = static_cast<CallExpr*>(n);
      if (Decl* d = packParamIn(c->callee, depth + 1))
        return d;
      for (Expr* a : c->args)
        if (Decl* d = packParamIn(a, depth + 1))
          return d;
      return nullptr;
    }
    case NodeKind::LambdaExpr:
      // A capture of a parameter pack without `...` (`[&args] { ... }...`): one element, the lambda a part of the pattern.
      for (const LambdaCapture& cap : static_cast<LambdaExpr*>(n)->captures)
        if (Decl* d = capturedElementPack(cap))
          return d;
      return nullptr;
    default: return nullptr;
  }
}

auto GlobalScope::Impl::Walker::capturedElementPack(const LambdaCapture& cap) -> Decl*
{
  if (cap.init || cap.isThis || cap.expandsPack || cap.symbol == UINT32_MAX)
    return nullptr;
  Decl* d = locals.find(cap.symbol);
  return d && d->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(d)->isPack ? d : nullptr;
}

auto GlobalScope::Impl::Walker::isEmptyExpansion(Expr* a) -> bool
{
  if (!a || a->kind != NodeKind::UnaryExpr || static_cast<UnaryExpr*>(a)->isKeyword ||
      P(static_cast<UnaryExpr*>(a)->op) != P::Ellipsis || !static_cast<UnaryExpr*>(a)->postfix)
    return false;
  Decl* pd = packParamIn(static_cast<UnaryExpr*>(a)->operand);
  if (!pd)
    return false;
  const Ty* pt = impl.declaredTypeOf(pd, activeSubst, 0);
  return pt && pt->kind == TyKind::Pack && pt->args.empty();
}

auto GlobalScope::Impl::Walker::argTypesOf(const Span<Expr*>& args, std::vector<Expr*>* from) -> std::vector<const Ty*>
{
  bool walked = walkedArgs && args.data == walkedArgs && args.size() == walkedArgTypes.size();
  std::vector<const Ty*> out;
  for (size_t i = 0; i < args.size(); ++i)
  {
    Expr* a = args[i];
    if (isEmptyExpansion(a))
      continue;
    const Ty* t = walked ? walkedArgTypes[i] : a ? a->ty : nullptr;
    bool expansion = a && a->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(a)->isKeyword && static_cast<UnaryExpr*>(a)->postfix &&
                     P(static_cast<UnaryExpr*>(a)->op) == P::Ellipsis && static_cast<UnaryExpr*>(a)->operand;
    if (a && t && t->kind == TyKind::Pack)
    {
      // Each element as its pattern is one: `args...` of a pack of parameters gives lvalues (named),
      // by value or forwarding, so that a forwarding reference given one deduces an lvalue
      // reference and forward<> copies it (`Args... args` given a String deduced String, and
      // makeUnique moved from it: templates/by_value_pack_element_forwards_as_lvalue).
      Expr* pattern = expansion ? static_cast<UnaryExpr*>(a)->operand : a;
      while (pattern->kind == NodeKind::ParenExpr && static_cast<ParenExpr*>(pattern)->inner)
        pattern = static_cast<ParenExpr*>(pattern)->inner;
      for (const Ty* e : t->args)
      {
        out.push_back(argumentType(pattern, e, types));
        if (from)
          from->push_back(a);
      }
      continue;
    }
    if (a && a->kind == NodeKind::BraceInitExpr)
      out.push_back(braceListType(a, impl.braceListDecl(), types));
    else
      out.push_back(a ? argumentType(a, t, types) : nullptr);
    if (from)
      from->push_back(expansion ? nullptr : a);
  }
  return out;
}

auto GlobalScope::Impl::Walker::bindExplicitArgs(Span<Decl*> templateParams, const NamePart& namePart, Span<Expr*> args, Subst& s, bool emptyPackWithoutArgs,
                                                Decl* owner, Narrowing* narrowing) -> size_t
{
  // A value its parameter's type cannot hold, before normalizeValueSubst converts it: at the argument written for that
  // parameter where the list is one argument per parameter up to it, else at the list's first. Given to the caller that
  // asks (pickOverload's candidate is then none), else reported: `&f<256>`, `Fn p = f<300>;`, `l.operator()<260>()`.
  auto checkNarrowing = [&]
  {
    size_t at = 0;
    std::string narrows = narrowing && !narrowing->message.empty() ? std::string() : impl.valueSubstNarrowing(templateParams, s, 0, at);
    if (narrows.empty())
      return;
    Node* written = namePart.templateArgs.empty() ? nullptr : namePart.templateArgs[0];
    for (size_t i = 0; i < namePart.templateArgs.size() && namePart.templateArgs[i] && namePart.templateArgs[i]->kind != NodeKind::PackType; ++i)
      if (i == at)
        written = namePart.templateArgs[i];
    uint32_t symbol = owner && owner->kind == NodeKind::FunctionDecl ? impl.functionSymbol(static_cast<FunctionDecl*>(owner)->name) : UINT32_MAX;
    Narrowing found{written ? written->token : 0, valueNarrowingMessage(narrows, static_cast<TemplateParamDecl*>(templateParams[at]),
                                                                        symbol == UINT32_MAX ? std::string() : std::string(symbols.name(symbol)))};
    if (narrowing)
      *narrowing = std::move(found);
    else
      reportCheck(found.token, found.message);
  };
  size_t n = templateParams.size(), named = 0;
  std::vector<const Ty*> given;
  // A parameter pack takes the written arguments from its position on, wherever it is
  // (`template<typename... Ts, typename InputT, typename... Args> dummyLoad(InputT&, Args&&...)`
  // called `dummyLoad<char, int>(input)`): the parameters after it are deduced.
  size_t firstPack = n;
  for (size_t i = 0; i < n; ++i)
    if (static_cast<TemplateParamDecl*>(templateParams[i])->isPack)
    {
      firstPack = i;
      break;
    }
  // The arguments before each one by their parameters, after the classes' around owner that s binds, for a constant
  // parameter whose type names them (`template<typename Tspec, u16 (*F)(const Tspec*)>`: Impl::functionArgument); none
  // after a pack's.
  Subst earlier;
  for (Decl* d = owner ? owner->parent : nullptr; d; d = d->parent)
    for (Decl* tp : d->templateParams)
      if (const Ty* t = s.find(tp))
        earlier.pairs.push_back({tp, t});
  bool aligned = true;
  for (Node* written : namePart.templateArgs)
  {
    size_t before = given.size();
    Decl* param = n ? templateParams[std::min(std::min(before, n - 1), firstPack)] : nullptr;
    const Ty* t = explicitArgument(written, param, aligned ? &earlier : nullptr);
    bool expansion = written && written->kind == NodeKind::PackType;
    if (expansion && t && t->kind == TyKind::Pack)
    {
      given.insert(given.end(), t->args.begin(), t->args.end());
      named += t->args.size();
    }
    else
    {
      given.push_back(t);
      named += !expansion;
    }
    aligned = aligned && param && before < n && param == templateParams[before] && !static_cast<TemplateParamDecl*>(param)->isPack &&
              !expansion && given.size() == before + 1;
    if (aligned)
      earlier.pairs.push_back({param, t});
  }
  if (n == 0)
    return named;
  for (size_t i = 0; i < given.size() && i < n; ++i)
  {
    auto* param = static_cast<TemplateParamDecl*>(templateParams[i]);
    if (param->isPack)
    {
      std::vector<const Ty*> rest(given.begin() + i, given.end());
      s.pairs.push_back({param, types.pack(Span<const Ty*>{rest.data(), uint32_t(rest.size())})});
      checkNarrowing();
      impl.normalizeValueSubst(templateParams, s, 0);
      return named;
    }
    s.pairs.push_back({param, given[i]});
  }
  if (namePart.hasTemplateArgs && args.empty() && emptyPackWithoutArgs)
  {
    auto* last = static_cast<TemplateParamDecl*>(templateParams[n - 1]);
    if (last->isPack && !s.find(last))
      s.pairs.push_back({last, types.pack({})}); // `count<int>()`: nothing left for Args
  }
  // A value in its parameter's type where that names an earlier parameter (`typed<u8, 1>()` of `template<class T, T V>`:
  // V a u8, as decltype(V) says; until 2026-12-01 the literal's int, silently).
  checkNarrowing();
  impl.normalizeValueSubst(templateParams, s, 0);
  return named;
}

auto GlobalScope::Impl::Walker::bindExplicitArgs(FunctionDecl* f, const NamePart& namePart, Span<Expr*> args, Subst& s, bool emptyPackWithoutArgs,
                                                Narrowing* narrowing) -> size_t
{
  return bindExplicitArgs(f->templateParams, namePart, args, s, emptyPackWithoutArgs, f, narrowing);
}

auto GlobalScope::Impl::Walker::argumentKindFits(const Ty* t, const TemplateParamDecl* p) -> bool
{
  if (!t || !t->isKnown() || !p->innerParams.empty())
    return true; // template template parameters take templates: not checked here
  if (t->kind == TyKind::Pack)
  {
    for (const Ty* e : t->args)
      if (!argumentKindFits(e, p))
        return false;
    return true;
  }
  bool constantParam = t->kind == TyKind::Param && t->decl && !static_cast<TemplateParamDecl*>(t->decl)->isType;
  if (p->isType)
    return t->kind != TyKind::Value && !constantParam;
  return t->kind == TyKind::Value || constantParam || t->kind == TyKind::DependentMember; // `T::value` may be either
}

auto GlobalScope::Impl::Walker::explicitArgument(Node* written, Decl* param, const Subst* earlier) -> const Ty*
{
  const Ty* t = impl.templateArgument(written, param, ctx(), 0, earlier);
  bool packParam = param && param->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(param)->isPack;
  if (t && t->kind == TyKind::Pack && t->args.size() == 1 && !packParam && !(written && written->kind == NodeKind::PackType))
    return t->args[0];
  return t;
}

auto GlobalScope::Impl::Walker::recordTemplateArgs(CallExpr* call, FunctionDecl* f, const Subst& s) -> void
{
  const Ty* found[8] = {};
  uint8_t n = 0;
  for (Decl* p : f->templateParams)
  {
    const Ty* t = s.find(p);
    if (!t || n >= 8)
      break;
    found[n++] = t;
  }
  for (uint8_t i = 0; i < n; ++i)
    call->templateArgs[i] = found[i];
  call->templateArgCount = n;
}

auto GlobalScope::Impl::Walker::returnTypeOfCall(FunctionDecl* f, const Subst* classSubst, const Span<Expr*>& args, const NamePart* namePart, CallExpr* call, const std::vector<const Ty*>* operands) -> const Ty*
{
  auto argTypes = [&] { return operands ? *operands : argTypesOf(args); };
  noteDeprecatedCall(f, call);
  demandMember(f, classSubst); // a class template instance's member called: its body checked (not every member's with the class)
  // A requirement's probe of a call of a deleted function (`requires { consume(v); }`, `requires(T& t, U u) { t = u; }`
  // through a deleted operator=): no well-formed expression ([dcl.fct.def.delete] 2), so the requirement is not met.
  // A template's is decided once its arguments are, as the explicit specialization for them is no deleted function.
  if ((probing || substituting) && (f->flags & DF_Delete) && f->templateParams.empty())
    return unknown(Why::Overload);
  if (f->body == nullptr && f->returnType == nullptr && !(f->flags & (DF_Constructor | DF_Destructor | DF_Conversion)))
    return unknown(Why::Unsupported);
  bool autoReturn = false;
  if (f->returnType && Impl::astMentionsAuto(f->returnType) && !f->trailingReturn)
    autoReturn = true; // `auto`, `auto&`, `const auto*`: the body decides
  if (autoReturn)
  {
    if (!f->templateParams.empty())
    {
      Subst s = classSubst ? *classSubst : Subst{};
      const Ty* fnTy = impl.declaredTypeOf(f, classSubst, 0);
      if (namePart)
        bindExplicitArgs(f, *namePart, args, s);
      takesCallSets(f, s); // (an overload set's argument deduces what it decides: `apply(over, 4)`)
      impl.deduceCall(f, fnTy, argTypes(), s);
      impl.fillDefaultTemplateArgs(f, s);
      if ((probing || substituting) && (f->flags & DF_Delete) && !impl.functionSpecializationFor(f, s))
        return unknown(Why::Overload);
      if (call)
      {
        recordTemplateArgs(call, f, s);
        checkBracedDeducedArguments(f, fnTy, s, args);
      }
      if (const Ty* r = instantiateFunction(f, s, true, classSubst))
        return r;
      return unknown(Why::AutoReturn);
    }
    // The body's deduction through the function's one instance (checked once, whoever asks
    // first), never through what its own file's walk cached: that was there or not by which
    // file was walked first, and the instance walked or not with it.
    if (const Ty* r = instantiateFunction(f, Subst{}, true, classSubst))
      return r;
    return unknown(Why::AutoReturn);
  }
  Subst subst = classSubst ? *classSubst : Subst{};
  Subst outer;
  const Subst* forType = argumentsToDeduceFrom(f, classSubst, outer);
  const Ty* fnTy = impl.declaredTypeOf(f, forType, 0);
  if (!f->templateParams.empty())
  {
    // Explicit template arguments first, then deduction from the arguments.
    if (namePart)
      bindExplicitArgs(f, *namePart, args, subst);
    takesCallSets(f, subst); // (an overload set's argument deduces what it decides: `apply(over, 4)`)
    impl.deduceCall(f, fnTy, argTypes(), subst);
    impl.fillDefaultTemplateArgs(f, subst);
    if ((probing || substituting) && (f->flags & DF_Delete) && !impl.functionSpecializationFor(f, subst))
      return unknown(Why::Overload);
    if (call)
    {
      recordTemplateArgs(call, f, subst);
      checkBracedDeducedArguments(f, fnTy, subst, args); // `std::exchange(handle, {})`
    }
    {
      static bool debugCalls = getenv("KPP_DEBUG_CALLS") != nullptr;
      if (debugCalls)
      {
        std::string line = std::string(call ? "call " : "call(no expr) ") + impl.debugName(f->name.last().symbol) + ":";
        for (size_t i = 0; call && i < call->templateArgCount; ++i)
          line += " " + types.toString(call->templateArgs[i], &impl.symbols);
        line += " | args:";
        for (const Ty* a : argTypes())
          line += " " + types.toString(a, &impl.symbols);
        line += " | explicit:";
        if (namePart)
          for (size_t i = 0; i < namePart->templateArgs.size() && i < f->templateParams.size(); ++i)
            line += " " + types.toString(impl.templateArgument(namePart->templateArgs[i], f->templateParams[i], ctx(), 0), &impl.symbols);
        line += " | subst:";
        if (activeSubst)
          for (auto& [d, ty] : activeSubst->pairs)
            line += " " + impl.debugName(static_cast<TemplateParamDecl*>(d)->name) + "=" + types.toString(ty, &impl.symbols);
        fprintf(stderr, "%s\n", line.c_str());
      }
    }
    const Ty* result = impl.substitute(fnTy->inner, subst);
    Type* written = f->trailingReturn ? f->trailingReturn : f->returnType;
    LocalStack own;
    Impl::pushEnclosingTemplateParams(f, own);
    if ((f->trailingReturn && Impl::astMentionsDecltype(f->trailingReturn)) || impl.astNeedsArguments(written, impl.lexicalScopeOf(f), &own))
    {
      // `-> Future<decltype(callable())>`, `typename Conditional<(sizeof(A) < sizeof(B)), B,
      // A>::Type`: typed again with the deduced arguments, since the generic type substituted
      // keeps neither what calling the closure gives nor which specialisation the condition picks.
      Subst all = subst;
      if (forType)
        for (const Subst::Pair& p : forType->pairs)
          if (!all.find(p.param))
            all.pairs.push_back(p);
      if (const Ty* full = impl.declaredTypeOf(f, &all, 0); full && full->kind == TyKind::Function && full->inner->isKnown())
        result = full->inner;
    }
    if (impl.dependsOn(result, f->templateParams))
      return unknown(Why::Deduction);
    // The library's move, forward and asConst: the cast the declaration's type is for the argument,
    // never an instance (design.md 25; the game's 8,448 checked instances of move and 4,822 of forward
    // were the most of any function template's). The call keeps f and its argument for codegen.
    if (CallIntrinsic which = impl.callIntrinsicOf(f); which != CallIntrinsic::None)
    {
      // `move` of a const object: a const rvalue, which the copy constructor takes (kovarex, 2026-11-09). Not
      // in a template's instance, whose argument may be what made it const.
      if (const Ty* moved = types.stripRef(result);
          which == CallIntrinsic::Move && moved && moved->isConst && call && !activeSubst && !probing && file && !file->isImported && !retypingElements)
        reportWarning(call->token, "move of a const object (" + types.toString(moved, &impl.symbols) + "): its result is a const rvalue, so it is copied, not moved");
      return result;
    }
    if (!types.isDependent(result))
      instantiateFunction(f, subst, false, classSubst);
    return result;
  }
  return fnTy->inner;
}

auto GlobalScope::Impl::Walker::addArgumentDependentCandidates(Lookup& l, uint32_t symbol, const std::vector<const Ty*>& argTypes, Subst& friendArgs, uint32_t token,
                                                              InstanceArgs* instances) -> void
{
  std::vector<Scope*> namespaces;
  std::vector<const NamespaceDecl*> unnamed;
  for (const Ty* a : argTypes)
    impl.associatedNamespaces(a, namespaces, 0, nullptr, &unnamed);
  for (Scope* ns : namespaces)
  {
    if (ns == l.foundIn || (l.foundIn && l.foundIn->privateTo && l.foundIn->parent == ns))
      continue; // (ordinary lookup got that far: a file's `private` names stand before the global ones)
    // In the global namespace, as ordinary lookup has it: this file's `private` functions first (design.md 15).
    Scope* in = ns;
    if (ns == &impl.root)
      if (Scope* own = impl.privateScopeFor(scope, &locals); own && own->parent == ns && own->find(symbol))
        in = own;
    Lookup found;
    if (!impl.lookupInScope(in, symbol, found, 0, false) || !found.decl || found.decl->kind != NodeKind::FunctionDecl || found.foundIn != in ||
        !impl.keepArgumentDependent(found, unnamed)) // (not an unnamed namespace's function, unless an argument's class is of it)
      continue;
    l = l.found == Found::No ? found : impl.mergeOverloads(l, found);
  }
  std::string conflict;
  InstanceArgs friendInstances;
  Lookup friends = impl.hiddenFriendLookup(symbol, argTypes, friendArgs, &conflict, instances ? &friendInstances : nullptr);
  if (!conflict.empty())
    reportHere(token, conflict);
  if (!friends.decl)
    return;
  if (friendInstances.empty())
  {
    l = l.found == Found::No ? friends : impl.mergeOverloads(l, friends);
    return;
  }
  // The friends of several instances of one class template (InstanceArgs): one set of l's functions and theirs, made here
  // (mergeOverloads keeps one copy of a set two instances share), l's with the call's arguments.
  bool functions = l.found == Found::No || (l.decl && l.decl->kind == NodeKind::FunctionDecl);
  if (functions && l.found != Found::No && l.overloads)
    for (const Entry& e : *l.overloads)
      functions = functions && e.decl && e.decl->kind == NodeKind::FunctionDecl;
  if (!functions)
    return; // (as mergeOverloads: a lookup that found something else keeps its answer)
  auto all = std::make_shared<std::vector<Entry>>();
  std::vector<int32_t> entry;
  if (l.found != Found::No)
  {
    if (l.overloads)
      all->insert(all->end(), l.overloads->begin(), l.overloads->end());
    else
      all->push_back(Entry{l.decl, nullptr});
    entry.assign(all->size(), -1);
  }
  all->insert(all->end(), friendInstances.owned->begin(), friendInstances.owned->end());
  entry.insert(entry.end(), friendInstances.entry.begin(), friendInstances.entry.end());
  if (l.found == Found::No)
    l = friends;
  l.decl = all->front().decl;
  l.overloads = all.get();
  friendInstances.owned = std::move(all);
  friendInstances.entry = std::move(entry);
  *instances = std::move(friendInstances);
}

auto GlobalScope::Impl::Walker::reportHere(uint32_t token, const std::string& message) -> void
{
  if (probing && (activeSubst || !inGenericTemplate()))
    ++probeErrors;
  if (!file || file->isImported || probing)
    return;
  if (activeSubst)
    reportInInstance(token, message);
  else if (!inGenericTemplate())
    impl.reportCheckerError(file, token, message);
}

auto GlobalScope::Impl::Walker::onlyPlainCandidate(Decl* d, const std::vector<Entry>* overloads) -> bool
{
  if (!d || d->kind != NodeKind::FunctionDecl || !d->templateParams.empty())
    return false;
  // Each function once: `void select(ItemStackIndex index);` and its definition later are one candidate, whose own error
  // (an explicit type's conversion, design.md 33) says more than "no overload of select takes (InventoryIndex)".
  std::vector<FunctionDecl*> functions;
  if (overloads)
    for (const Entry& e : *overloads)
      if (e.decl->kind == NodeKind::FunctionDecl &&
          std::none_of(functions.begin(), functions.end(), [&](FunctionDecl* f) { return impl.sameFunction(f, static_cast<FunctionDecl*>(e.decl)); }))
        if (functions.emplace_back(static_cast<FunctionDecl*>(e.decl)); functions.size() > 1)
          return false;
  return true;
}

auto GlobalScope::Impl::Walker::leftToInstances(Decl* d, const std::vector<Entry>* overloads, const std::vector<const Ty*>& argTypes) -> bool
{
  // In a template's own walk, a call of several functions (or of a template) with an argument whose type depends on the
  // template's parameters, or that this walk cannot type (`ValueToWidget::make(*value)` with value a `const UniquePtr<T>&`),
  // is resolved in each instance with the instance's types ([temp.dep.candidate]), not here: ranking the candidates
  // against a type not known yet decides nothing, and costs the most of all in a set of hundreds. So under arguments that
  // are template parameters still (a template's signature typed with its own parameters, an alias template applied to
  // them), for an argument that depends on them, by name, as a member, a class's operator() or its operator[]: until
  // 2026-11-30 the walk took the first of the candidates there, so `decltype(bind(declval<T>()))` in `h(...)` beside an
  // `h(Any)` was bind's first overload, h's parameter a `const char*`, and `h<std::String>(s)` took h(Any), silently.
  bool genericWalk = !activeSubst && inGenericTemplate();
  if ((!genericWalk && !activeSubst) || onlyPlainCandidate(d, overloads))
    return false;
  for (const Ty* a : argTypes)
    if (genericWalk ? !a || !a->isKnown() || types.isDependent(a) : a && types.isDependent(a))
      return true;
  return false;
}

auto GlobalScope::Impl::Walker::namesFunctionsWithoutTarget(Expr* e) -> bool
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  if (e && e->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(e)->isKeyword && !static_cast<UnaryExpr*>(e)->postfix &&
      P(static_cast<UnaryExpr*>(e)->op) == P::Amp)
    e = static_cast<UnaryExpr*>(e)->operand;
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  if (e && e->kind == NodeKind::MemberExpr)
  {
    // `t.f` not called: a non-static member function is no expression unless called
    // ([expr.ref]); static ones as a name of them.
    auto* m = static_cast<MemberExpr*>(e);
    if (!m->resolved || m->resolved->kind != NodeKind::FunctionDecl || m->member.empty())
      return false;
    if (!(m->resolved->flags & DF_Static))
      return true;
    if (m->member.last().hasTemplateArgs)
      return false;
    const Ty* object = m->base && m->base->ty ? types.unqualified(types.stripRef(m->base->ty)) : nullptr;
    if (object && m->op == P::Arrow)
      object = object->kind == TyKind::Pointer && object->inner ? types.unqualified(object->inner) : nullptr;
    if (!object || object->kind != TyKind::Class)
      return false;
    MemberResult r = memberOf(object, m->member.last().symbol, nullptr, m->token, false);
    return r.decl && r.decl->kind == NodeKind::FunctionDecl && !onlyPlainCandidate(r.decl, r.overloads);
  }
  if (!e || e->kind != NodeKind::NameExpr)
    return false;
  auto* n = static_cast<NameExpr*>(e);
  if (!n->resolved || n->resolved->kind != NodeKind::FunctionDecl || n->name.empty() || n->name.last().hasTemplateArgs)
    return false;
  Lookup l = lookupHere(n->name);
  if (l.found == Found::No && n->name.parts.size() > 1)
    l = memberOfQualifierInstance(n);
  return l.decl && l.decl->kind == NodeKind::FunctionDecl && !onlyPlainCandidate(l.decl, l.overloads);
}

auto GlobalScope::Impl::Walker::noteFunctionNameUse(NameExpr* n) -> void
{
  // (a probe decides as before; a template argument's parameter is its target, the template's own checks choose by it)
  if (probing || walkingTemplateArgument || !n->resolved || n->resolved->kind != NodeKind::FunctionDecl || n->name.empty() ||
      n->name.last().hasTemplateArgs || !namesFunctionsWithoutTarget(n))
    return;
  functionNameUses.push_back({n});
}

auto GlobalScope::Impl::Walker::bindFunctionNameUse(NameExpr* n) -> void
{
  for (FunctionNameUse& use : functionNameUses)
    if (use.name == n)
      use.bound = true;
}

auto GlobalScope::Impl::Walker::bindFunctionNameUsesFrom(size_t from) -> void
{
  for (size_t i = from; i < functionNameUses.size(); ++i)
    functionNameUses[i].bound = true;
}

auto GlobalScope::Impl::Walker::checkFunctionNamesBound(size_t from) -> void
{
  // Until 2026-12-13 such a name was its first function, silently: `auto p = &std::abs; p(-2.5)` was 2, abs(i32)'s, and
  // `std::Function<f64(f64)> h = &scaled;` beside a scaled(i32) declared first called that one.
  for (size_t i = from; i < functionNameUses.size(); ++i)
  {
    const FunctionNameUse& use = functionNameUses[i];
    bool again = false; // (a name walked twice, a retyped loop's, is one use)
    for (size_t k = from; k < i && !again; ++k)
      again = functionNameUses[k].name == use.name;
    if (use.bound || again || !use.name->resolved || use.name->resolved->kind != NodeKind::FunctionDecl)
      continue; // (or a name the walk took for something else after all: `u[Union::Alternative]` is its tag)
    std::string written;
    for (const NamePart& part : use.name->name.parts)
      written += (written.empty() ? "" : "::") + std::string(symbols.name(part.symbol));
    Lookup l = lookupHere(use.name->name);
    bool oneTemplate = !use.name->resolved->templateParams.empty() && (!l.overloads || l.overloads->size() <= 1);
    std::string what = oneTemplate ? "`" + written + "` is a function template" : "`" + written + "` names several functions";
    // (which ones, as an ambiguous call's message lists its candidates: a name can find functions its writer did not
    // mean, a using-directive's in another file)
    std::vector<FunctionDecl*> functions;
    std::vector<std::string> places;
    if (!oneTemplate && l.overloads)
      for (const Entry& e : *l.overloads)
        if (e.decl && e.decl->kind == NodeKind::FunctionDecl &&
            std::none_of(functions.begin(), functions.end(), [&](FunctionDecl* f) { return impl.sameFunction(f, static_cast<FunctionDecl*>(e.decl)); }))
        {
          FunctionDecl* f = functions.emplace_back(static_cast<FunctionDecl*>(e.decl));
          const Ty* ft = impl.declaredTypeOf(f, nullptr, 0);
          places.push_back((ft ? types.toString(ft, &symbols) + " at " : std::string()) + Impl::placeFrom(file, f->file, f->token));
        }
    std::sort(places.begin(), places.end());
    constexpr size_t SHOWN = 6;
    for (size_t k = 0; k < places.size() && k < SHOWN; ++k)
      what += (k == 0 ? " (" : k + 1 == places.size() ? " and " : ", ") + places[k];
    if (places.size() > SHOWN)
      what += " and " + std::to_string(places.size() - SHOWN) + " more";
    if (!places.empty())
      what += ")";
    if (use.wanted && use.several)
      reportCheck(use.name->token, what + ", more than one of them a " + types.toString(use.wanted, &symbols) + " ([over.over])");
    else if (use.wanted)
      reportCheck(use.name->token, what + (oneTemplate ? ", and no instance of it is a " : ", and none of them is a ") + types.toString(use.wanted, &symbols) +
                                       " ([over.over])");
    else
      reportCheck(use.name->token, what + ", and nothing here gives the type that chooses " + (oneTemplate ? "its arguments" : "one of them") +
                                       " ([over.over]): give it a function pointer's type, `R (*p)(A) = &" + written +
                                       ";` or `static_cast<R (*)(A)>(&" + written + ")`");
  }
  functionNameUses.resize(from);
}

auto GlobalScope::Impl::Walker::walkTemplateArgument(Node* arg) -> void
{
  bool outer = walkingTemplateArgument;
  walkingTemplateArgument = true;
  walkNode(arg);
  walkingTemplateArgument = outer;
}

auto GlobalScope::Impl::Walker::bindOperatorOperands(FunctionDecl* callee, bool member, Expr* lhs, Expr* rhs) -> void
{
  Expr* operands[2] = {member ? rhs : lhs, member ? nullptr : rhs};
  Subst classSubst;
  if (member && lhs && lhs->ty)
    if (const Ty* object = types.unqualified(types.stripRef(lhs->ty)); object->kind == TyKind::Class && !types.isDependent(object))
      classSubst = impl.substFor(object);
  for (size_t i = 0; i < 2 && i < callee->params.size(); ++i)
    if (operands[i] && namesFunctionsWithoutTarget(operands[i]))
      if (const Ty* pt = impl.declaredTypeOf(callee->params[i], classSubst.empty() ? nullptr : &classSubst, 0); pt && !types.isDependent(pt))
        bindTemplateAddresses(operands[i], pt);
}

auto GlobalScope::Impl::Walker::setHasFunctionOf(const OverloadSetArgument& set, const Ty* target) -> bool
{
  Subst qs = set.name->name.parts.size() > 1 ? impl.qualifierSubst(set.name->name, ctx(), 0, set.set.foundIn) : Subst{};
  for (const Entry& e : *set.set.overloads)
    if (e.decl && e.decl->kind == NodeKind::FunctionDecl && e.decl->templateParams.empty())
      if (const Ty* t = impl.namedFunctionType(e.decl, impl.declaredTypeOf(e.decl, qs.empty() ? activeSubst : &qs, 0), qs.empty() ? activeSubst : &qs);
          t == target || impl.losesNoexcept(t, target))
        return true;
  if (set.withTemplates && target->kind == TyKind::Function)
    for (const Entry& e : *set.set.overloads)
      if (e.decl && e.decl->kind == NodeKind::FunctionDecl && !e.decl->templateParams.empty())
        if (Subst s; instanceForTarget(static_cast<FunctionDecl*>(e.decl), set.name->name.last(), target, s))
          return true;
  return false;
}

auto GlobalScope::Impl::Walker::argumentsToDeduceFrom(FunctionDecl* f, const Subst* classSubst, Subst& outer) -> const Subst*
{
  // The enclosing instantiation's arguments apply, but never to the callee's own parameters (a template calling itself,
  // `sum(rest...)` inside `sum<int, int, int>`, deduces them afresh from the arguments).
  const Subst* forType = classSubst ? classSubst : activeSubst;
  if (!classSubst && activeSubst && !f->templateParams.empty())
  {
    for (const Subst::Pair& p : activeSubst->pairs)
    {
      bool own = false;
      for (Decl* tp : f->templateParams)
        own = own || tp == p.param;
      if (!own)
        outer.pairs.push_back(p);
    }
    forType = outer.pairs.empty() ? nullptr : &outer;
  }
  return forType;
}

auto GlobalScope::Impl::Walker::takesCallSets(FunctionDecl* f, Subst& s) -> bool
{
  if (!callSets)
    return true;
  // A parameter of a function type its template's parameters decide (`R (*f)(int)`) deduces from an overload set: of the
  // set's functions, the one whose type deduces it, when exactly one does ([temp.deduct.call] 6). Until 2026-11-10 the set
  // deduced nothing: `apply(over, 4)` was "template arguments could not be deduced".
  if (!f->templateParams.empty())
    if (const Ty* generic = impl.declaredTypeOf(f, s.pairs.empty() ? nullptr : &s, 0); generic && generic->kind == TyKind::Function)
      for (const OverloadSetArgument& set : *callSets)
      {
        if (set.index >= generic->args.size() || !set.set.overloads || set.templates)
          continue;
        const Ty* pt = types.unqualified(types.stripRef(generic->args[set.index]));
        const Ty* pattern = pt && pt->kind == TyKind::Pointer ? pt->inner : pt;
        if (!pattern || pattern->kind != TyKind::Function || !types.isDependent(pattern))
          continue;
        Subst chosen;
        int matches = 0;
        for (const Entry& e : *set.set.overloads)
        {
          if (!e.decl || e.decl->kind != NodeKind::FunctionDecl || !e.decl->templateParams.empty() ||
              (e.decl->parent && e.decl->parent->kind == NodeKind::ClassDecl && !(e.decl->flags & DF_Static)))
            continue;
          const Ty* fnTy = impl.declaredTypeOf(e.decl, nullptr, 0);
          if (!fnTy || fnTy->kind != TyKind::Function || !fnTy->isKnown() || types.isDependent(fnTy))
            continue;
          Subst one = s;
          impl.deduceArgument(pattern, fnTy, one, 1);
          if (one.failed || !Impl::sameArgument(impl.substitute(pattern, one), fnTy))
            continue;
          ++matches;
          chosen = one;
        }
        if (matches == 1)
          s = chosen;
      }
  const Ty* ft = impl.declaredTypeOf(f, s.pairs.empty() ? nullptr : &s, 0);
  if (!ft || ft->kind != TyKind::Function)
    return true;
  for (const OverloadSetArgument& set : *callSets)
  {
    if (set.index >= ft->args.size() || !set.set.overloads || set.templates)
      continue;
    const Ty* pt = types.unqualified(types.stripRef(ft->args[set.index]));
    const Ty* target = pt && (pt->kind == TyKind::Pointer || pt->kind == TyKind::MemberPointer) ? pt->inner : pt;
    if (!target || target->kind != TyKind::Function || types.isDependent(target))
      continue;
    if (!setHasFunctionOf(set, target))
      return false;
  }
  return true;
}

auto GlobalScope::Impl::Walker::overloadSetArgument(Expr* a, size_t index, OverloadSetArgument& out) -> bool
{
  while (a && a->kind == NodeKind::ParenExpr)
    a = static_cast<ParenExpr*>(a)->inner;
  Expr* address = nullptr;
  if (a && a->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(a)->isKeyword && !static_cast<UnaryExpr*>(a)->postfix &&
      P(static_cast<UnaryExpr*>(a)->op) == P::Amp)
  {
    address = a;
    a = static_cast<UnaryExpr*>(a)->operand;
  }
  if (!a || a->kind != NodeKind::NameExpr)
    return false;
  auto* n = static_cast<NameExpr*>(a);
  if (!n->resolved || n->resolved->kind != NodeKind::FunctionDecl || n->name.empty())
    return false;
  Lookup l = lookupHere(n->name);
  if (l.found == Found::Global)
    l = impl.withNamespaceUsings(l, 0);
  size_t functions = 0, templates = 0;
  if (l.overloads)
    for (const Entry& e : *l.overloads)
      if (e.decl && e.decl->kind == NodeKind::FunctionDecl)
        ++(e.decl->templateParams.empty() ? functions : templates);
  if (functions == 0 && !n->resolved->templateParams.empty() && !n->name.last().hasTemplateArgs)
  {
    // `add(name, &EditorAction::SetCloneTiles)` of a union enum class's creator, a template of a pack: the instance
    // the chosen callee's parameter deduces, as a variable's type does (bindTemplateAddress through bindOverloadSet).
    out = OverloadSetArgument{index, n, address, l, true};
    return true;
  }
  // (a plain function beside templates too: `apply(trunc)` with Eigen's trunc of an array beside C's, until 2026-12-13
  // typed as the first of them; a name with template arguments names the templates' instances alone)
  if (functions == 0 || functions + templates < 2 || n->name.last().hasTemplateArgs)
    return false;
  out = OverloadSetArgument{index, n, address, l, false, templates > 0};
  return true;
}

auto GlobalScope::Impl::Walker::instanceForTarget(FunctionDecl* f, const NamePart& written, const Ty* want, Subst& s) -> const Ty*
{
  bindExplicitArgs(f, written, Span<Expr*>{}, s, false);
  if (activeSubst)
    for (const Subst::Pair& p : activeSubst->pairs)
      if (!s.find(p.param))
        s.pairs.push_back(p); // the enclosing instance's (a member of a class template)
  const Ty* fnTy = impl.declaredTypeOf(f, &s, 0);
  std::vector<const Ty*> argTypes(want->args.begin(), want->args.end());
  impl.deduceCall(f, fnTy, argTypes, s);
  for (Decl* p : f->templateParams)
    if (!s.find(p))
    {
      if (!static_cast<TemplateParamDecl*>(p)->isPack)
        return nullptr; // not deduced: left as typed
      s.pairs.push_back({p, types.pack({})});
    }
  const Ty* instance = impl.declaredTypeOf(f, &s, 0);
  // `auto`, `decltype(auto)`: the result the instance's body deduces, as a call's (returnTypeOfCall), the instance's own
  // arguments and its class's its key. Until 2026-11-30 the name was left as typed, codegen's "taking the address of a
  // function template without all its arguments".
  if (instance && instance->kind == TyKind::Function && instance->inner && impl.containsAuto(instance->inner))
  {
    Subst cls;
    if (Decl* c = impl.owningClassOf(f))
      for (Decl* p : Impl::effectiveParams(c))
        if (const Ty* t = s.find(p))
          cls.pairs.push_back({p, t});
    Subst own = cls;
    for (Decl* p : f->templateParams)
      if (const Ty* t = s.find(p))
        own.pairs.push_back({p, t});
    const Ty* r = instantiateFunction(f, own, true, cls.pairs.empty() ? nullptr : &cls);
    instance = r && r->isKnown() && !impl.containsAuto(r) ? types.functionLike(instance, r, instance->args) : nullptr;
  }
  if (!instance || instance->kind != TyKind::Function || !instance->isKnown() || types.isDependent(instance))
    return nullptr;
  // The instance is the target's function only where its type is the target's ([over.over] 1, [temp.deduct.funcaddr] 1):
  // the deduction above, a call's, also gives `T lowered(const T&)` a T for a `f64 (*)(f64)`, and its instance takes a
  // reference. Until 2026-12-13 that instance was taken, and an explicit conversion, `(UnaryOpFunc)lowered`, called it
  // with a double where it reads an address, silently (a crash); an implicit one was codegen's "does not convert".
  if (const Ty* named = impl.namedFunctionType(f, instance, &s); named != want && !impl.losesNoexcept(named, want))
    return nullptr;
  return instance;
}

auto GlobalScope::Impl::Walker::bindTemplateAddress(Expr* a, const Ty* target) -> void
{
  Expr* named = a;
  while (named && named->kind == NodeKind::ParenExpr)
    named = static_cast<ParenExpr*>(named)->inner;
  Expr* address = nullptr;
  if (named && named->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(named)->isKeyword && P(static_cast<UnaryExpr*>(named)->op) == P::Amp)
  {
    address = named;
    named = static_cast<UnaryExpr*>(named)->operand;
  }
  if (!named || named->kind != NodeKind::NameExpr || !target)
    return;
  auto* n = static_cast<NameExpr*>(named);
  if (!n->resolved || n->resolved->kind != NodeKind::FunctionDecl || n->name.empty())
    return;
  auto* f = static_cast<FunctionDecl*>(n->resolved);
  if (f->templateParams.empty() && n->name.last().hasTemplateArgs)
  {
    // `constructExpression<BitwiseNot>` beside a constructExpression(double) that is no
    // template: the written arguments name the template (the only one of the name).
    Lookup l = lookupHere(n->name);
    FunctionDecl* only = nullptr;
    int templates = 0;
    if (l.overloads)
      for (const Entry& entry : *l.overloads)
        if (entry.decl && entry.decl->kind == NodeKind::FunctionDecl && !entry.decl->templateParams.empty())
        {
          only = static_cast<FunctionDecl*>(entry.decl);
          ++templates;
        }
    if (templates != 1)
      return;
    f = only;
  }
  // The templates the name means: f, written with its arguments; else each template of the name's set.
  std::vector<FunctionDecl*> templates;
  if (!n->name.last().hasTemplateArgs)
  {
    // A name of plain functions and function templates: the plain function of the target's type, a template's instance
    // only where no plain function has it ([over.over] 4). The walk resolved the name to the set's first function: a
    // template first was taken for its instance where a plain function of the target's type follows it (`i32 (*p)(i32)
    // = thrice;` called the template's thrice<i32>, silently, until 2026-12-01), and a plain function first, of another
    // type, stayed where the template's instance has the type (codegen's "does not convert ... without a cast").
    Lookup l = lookupHere(n->name);
    if (l.found == Found::Global)
      l = impl.withNamespaceUsings(l, 0);
    size_t plains = 0;
    if (l.overloads)
      for (const Entry& entry : *l.overloads)
        if (entry.decl && entry.decl->kind == NodeKind::FunctionDecl)
        {
          if (entry.decl->templateParams.empty())
            ++plains;
          else if (std::find(templates.begin(), templates.end(), entry.decl) == templates.end())
            templates.push_back(static_cast<FunctionDecl*>(entry.decl));
        }
    const Ty* pt = types.unqualified(types.stripRef(target));
    const Ty* want = pt && (pt->kind == TyKind::Pointer || pt->kind == TyKind::MemberPointer) ? pt->inner : pt;
    // (its plain functions alone: `AreaFn f = Shape::area;` beside an area(int), the one of the pointer's type)
    OverloadSetArgument set{0, n, address, l};
    if (plains && (templates.empty() || (want && want->kind == TyKind::Function && want->isKnown() && !types.isDependent(want) &&
                                         setHasFunctionOf(set, want))))
    {
      if (plains + templates.size() > 1)
        bindOverloadSet(set, target);
      return;
    }
  }
  if (templates.empty() && !f->templateParams.empty())
    templates.push_back(f); // (a name its own lookup does not find again: a member of a qualifier's instance)
  const Ty* pt = types.unqualified(types.stripRef(target));
  const Ty* want = pt && pt->kind == TyKind::Pointer ? pt->inner : pt;
  if (templates.empty() || !want || want->kind != TyKind::Function || !want->isKnown() || types.isDependent(want))
    return;
  for (FunctionNameUse& use : functionNameUses)
    if (use.name == n)
      use.wanted = want; // (bound below where an instance has the type; "none of them is a ..." where none)
  // Each template's instance of the target's type; of several, the one more specialized than each other ([over.over] 5,
  // [temp.func.order]). Until 2026-12-13 the name's first template alone was tried: `UnaryOpFunc(floor)` beside a floor of
  // a vector declared first had no instance, and a first template of another instance of the type was taken.
  std::vector<FunctionDecl*> matching;
  std::vector<const Ty*> instances;
  for (FunctionDecl* t : templates)
    if (Subst s; const Ty* instance = instanceForTarget(t, n->name.last(), want, s))
    {
      matching.push_back(t);
      instances.push_back(instance);
    }
  size_t best = matching.size() == 1 ? 0 : matching.size();
  for (size_t i = 0; i < matching.size() && matching.size() > 1 && best == matching.size(); ++i)
  {
    bool beforeEach = true;
    for (size_t j = 0; j < matching.size() && beforeEach; ++j)
      beforeEach = i == j || impl.moreSpecialized(matching[i], matching[j], want->args.size(), nullptr);
    if (beforeEach)
      best = i;
  }
  if (best == matching.size())
  {
    for (FunctionNameUse& use : functionNameUses)
      if (use.name == n)
        use.several = matching.size() > 1;
    return;
  }
  n->resolved = matching[best];
  record(n, instances[best]);
  bindFunctionNameUse(n);
  if (address)
    record(address, types.pointer(instances[best]));
}

auto GlobalScope::Impl::Walker::bindTemplateAddresses(Expr* e, const Ty* target, int depth) -> void
{
  if (!e || !target || depth > 8)
    return;
  const Ty* t = types.unqualified(types.stripRef(target));
  if (t->kind == TyKind::Function)
    t = types.pointer(t); // `int (&r)(double) = twice;` chooses as a pointer does
  if (e->kind != NodeKind::BraceInitExpr)
  {
    bindTemplateAddress(e, t);
    return;
  }
  auto* list = static_cast<BraceInitExpr*>(e);
  if (!list->designators.empty())
    return;
  if (t->kind == TyKind::Array && t->inner)
  {
    for (Expr* a : list->args)
      bindTemplateAddresses(a, t->inner, depth + 1);
    return;
  }
  if (t->kind != TyKind::Class || !t->isKnown() || types.isDependent(t))
    return;
  if (impl.isInitializerList(t))
  {
    if (!t->args.empty())
      for (Expr* a : list->args)
        bindTemplateAddresses(a, t->args[0], depth + 1);
    return;
  }
  Scope* s = impl.classScopeOf(t);
  if (!s || !s->owner || s->owner->kind != NodeKind::ClassDecl)
    return;
  auto* cls = static_cast<ClassDecl*>(s->owner);
  Subst subst = impl.substFor(t);
  // A class with constructors: the one constructor (copy and move ones aside) whose parameters
  // the list's elements can fill, its parameter types (`OperationTestCase(const char* name,
  // ExpressionBuilder expressionBuilder, ...)`); several or none decide nothing here.
  FunctionDecl* taker = nullptr;
  int takers = 0;
  bool constructors = false;
  for (Decl* m : membersRead(cls))
  {
    if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Constructor) || (m->flags & DF_Delete))
      continue;
    constructors = true;
    auto* f = static_cast<FunctionDecl*>(m);
    size_t required = 0;
    for (Decl* p : f->params)
      required += !static_cast<ParamDecl*>(p)->defaultValue && !static_cast<ParamDecl*>(p)->isPack;
    if (f->params.size() < list->args.size() || required > list->args.size() || !f->templateParams.empty())
      continue;
    if (f->params.size() == 1)
      if (const Ty* only = impl.declaredTypeOf(f->params[0], subst.empty() ? nullptr : &subst, 0);
          only && types.unqualified(types.stripRef(only)) == t)
        continue; // the copy or move constructor
    taker = f;
    ++takers;
  }
  if (constructors)
  {
    if (takers != 1)
      return;
    for (size_t i = 0; i < list->args.size(); ++i)
      bindTemplateAddresses(list->args[i], impl.declaredTypeOf(taker->params[i], subst.empty() ? nullptr : &subst, 0), depth + 1);
    return;
  }
  if (!cls->bases.empty())
    return;
  size_t i = 0;
  for (Decl* m : membersRead(cls))
  {
    if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef | DF_Friend)))
      continue;
    if (i >= list->args.size())
      break;
    bindTemplateAddresses(list->args[i++], impl.declaredTypeOf(m, subst.empty() ? nullptr : &subst, 0), depth + 1);
  }
}

auto GlobalScope::Impl::Walker::bindOverloadSet(const OverloadSetArgument& s, const Ty* pt) -> void
{
  if (s.templates)
  {
    bindTemplateAddress(s.address ? s.address : s.name, pt);
    return;
  }
  pt = pt ? types.unqualified(types.stripRef(pt)) : nullptr;
  const Ty* target = pt && (pt->kind == TyKind::Pointer || pt->kind == TyKind::MemberPointer) ? pt->inner : pt;
  if (!target || target->kind != TyKind::Function || types.isDependent(target))
    return;
  Subst qs = s.name->name.parts.size() > 1 ? impl.qualifierSubst(s.name->name, ctx(), 0, s.set.foundIn) : Subst{};
  FunctionDecl* chosen = nullptr;
  const Ty* chosenTy = nullptr;
  bool several = false;
  for (const Entry& e : *s.set.overloads)
  {
    if (!e.decl || e.decl->kind != NodeKind::FunctionDecl || !e.decl->templateParams.empty())
      continue;
    const Ty* ot = impl.namedFunctionType(e.decl, impl.declaredTypeOf(e.decl, qs.empty() ? activeSubst : &qs, 0), qs.empty() ? activeSubst : &qs);
    if (ot != target && !impl.losesNoexcept(ot, target))
      continue;
    // Declarations of one function (`extern "C" int luaopen_base(lua_State*);` beside its definition) are one function
    // of the type: the one the name resolved to, when it is one of them.
    if (chosen && ot == chosenTy)
    {
      if (e.decl == s.name->resolved)
        chosen = static_cast<FunctionDecl*>(e.decl);
      continue;
    }
    several = several || chosen;
    chosen = static_cast<FunctionDecl*>(e.decl);
    chosenTy = ot;
  }
  if (!chosen && s.withTemplates)
  {
    bindTemplateAddress(s.address ? s.address : s.name, pt); // no plain function has the type: a template's instance
    return;
  }
  if (chosen && !several)
    bindFunctionNameUse(s.name);
  else
    for (FunctionNameUse& use : functionNameUses)
      if (use.name == s.name)
      {
        use.wanted = target;
        use.several = several;
      }
  if (!chosen || several || chosen == s.name->resolved)
    return;
  s.name->resolved = chosen;
  record(s.name, chosenTy);
  if (s.address && s.address->ty)
  {
    const Ty* was = s.address->ty;
    if (was->kind == TyKind::MemberPointer && !was->args.empty())
      record(s.address, types.memberPointer(chosenTy, was->args[0]));
    else if (was->kind == TyKind::Pointer)
      record(s.address, types.pointer(chosenTy));
  }
}

auto GlobalScope::Impl::Walker::bindOverloadSets(const std::vector<OverloadSetArgument>& sets, const Ty* fnTy) -> void
{
  if (!fnTy || fnTy->kind != TyKind::Function)
    return;
  for (const OverloadSetArgument& s : sets)
    if (s.index < fnTy->args.size())
      bindOverloadSet(s, fnTy->args[s.index]);
}

auto GlobalScope::Impl::Walker::bindCallOverloadSets(const std::vector<OverloadSetArgument>& sets, FunctionDecl* f, const Subst* classSubst,
                                                     const NamePart& namePart, const std::vector<const Ty*>& argTypes, const Ty* fnTy) -> void
{
  if (sets.empty())
    return;
  if (f->templateParams.empty())
  {
    bindOverloadSets(sets, fnTy);
    return;
  }
  // A template's parameter takes the function of its type under the template's arguments: those written (`call<int,
  // C>(&C::get, k)`) and those the call deduces, from the other arguments where the set leaves the parameter to them
  // ([temp.deduct.call] 6: `write(project, &toJson)` for `write(const T&, bool (*)(const T&, Doc*))` beside several
  // toJson that would deduce T) or from the set's one function that deduces it ([over.over] 1). Until 2026-12-02 only the
  // written ones did: the generic parameter took nothing, and the name's first function was passed, codegen's "does not
  // convert" (VerseCompiler's WriteJSONFile). Spec templates/overloaded_function_name_for_a_parameter_the_other_arguments_deduce.
  Subst written = classSubst ? *classSubst : Subst{};
  bindExplicitArgs(f, namePart, Span<Expr*>{}, written, false);
  Subst deduced = written;
  Subst outer;
  takesCallSets(f, deduced);
  impl.deduceCall(f, impl.declaredTypeOf(f, argumentsToDeduceFrom(f, classSubst, outer), 0), argTypes, deduced);
  impl.fillDefaultTemplateArgs(f, deduced);
  bindOverloadSets(sets, impl.declaredTypeOf(f, deduced.failed ? &written : &deduced, 0));
}

auto GlobalScope::Impl::Walker::checkClassToScalar(const Ty* from, const Ty* to, uint32_t token, bool ambiguousOnly, const Expr* source) -> void
{
  if (probing || activeSubst || !file || !from || !to || !from->isKnown() || !to->isKnown() || types.isDependent(from) ||
      types.isDependent(to))
    return;
  const Ty* f = types.unqualified(types.stripRef(from));
  const Ty* t = types.unqualified(types.stripRef(to));
  if (f->kind != TyKind::Class || f->isBraceList() || Impl::lambdaOf(f) || Impl::mentionsUnknown(f) || (f->decl && (f->decl->attributes & ATTR_Draft)))
    return;
  if (!t->isArithmetic() && t->kind != TyKind::Enum && t->kind != TyKind::Pointer)
    return;
  // The one rule codegen converts by (design.md 24, chooseConversion): an error exactly where it
  // finds no operator. (The object an lvalue or an rvalue as from says, argumentType's: `operator
  // int() &` beside `operator int() &&` converts either.)
  // (its const too: a const object calls a const operator only, `bool x = kb;` of `operator short() const` beside a
  // non-const `operator int()` is no ambiguity)
  const Ty* object = from->kind == TyKind::LRef ? types.lref(types.stripRef(from)) : types.rref(types.stripRef(from));
  // (a non-const lvalue reference binds what an operator giving one gives: `operator int&()` beside `operator int() &`)
  auto kind = to->kind == TyKind::LRef && !to->inner->isConst ? GlobalScope::ConversionKind::ToLvalue : GlobalScope::ConversionKind::ToType;
  bool ambiguous = false;
  if (impl.chooseConversion(object, t, kind, false, nullptr, nullptr, false, &ambiguous))
    return; // (an explicit operator bool converts a condition, never an argument or a copy-initialization)
  if (ambiguous)
  {
    // Two conversion operators equally good (`operator int` and `operator double` to a long): C++'s
    // ambiguous conversion, here rather than codegen's "a class where a scalar is expected".
    impl.reportCheckerError(file, token, "the conversion of " + types.toString(f, &symbols) + " to " + types.toString(t, &symbols) +
                                           " is ambiguous: more than one of its conversion operators converts to it equally well");
    return;
  }
  if (ambiguousOnly)
    return;
  // Explicit by default: an operator that converts only when marked implicit, which a direct-initialization takes.
  const Ty* foundIn = nullptr;
  Subst opArgs;
  bool twoOperators = false;
  if (FunctionDecl* op = impl.chooseConversion(object, t, kind, true, &foundIn, &opArgs, false, &twoOperators);
      op && !twoOperators && explicitByDefaultOn() && !(op->flags & DF_Explicit))
  {
    std::string name = types.toString(t, &symbols);
    impl.reportCheckerError(file, token, "copy-initialising " + name + " from " + types.toString(f, &symbols) +
                                           " by its conversion operator, which converts only when marked implicit (design.md \"Explicit by default\"): " + name +
                                           "(...) takes it");
    return;
  }
  if (objectThisWherePointer(source, to)) // `take(this)` for a C*: C++'s pointer
    return;
  // An object of a C struct where a pointer to it is wanted: C++'s reference parameter that a C header declares as a
  // pointer (the Windows SDK's REFGUID, `SHGetKnownFolderPath(FOLDERID_Documents, ...)`, the C import's `const GUID*`).
  // Its address, which the fix writes (kovarex, 2026-11-22: the checker offers the `&`). A choice between two such
  // names, which C++ binds to the reference as the lvalue it is (Unreal's `SHGetKnownFolderPath(low ? FOLDERID_LocalAppDataLow
  // : FOLDERID_LocalAppData, ...)`), takes each one's address, `low ? &A : &B`: a fix at each.
  auto nameIn = [](const Expr* e) -> const NameExpr* {
    while (e && e->kind == NodeKind::ParenExpr)
      e = static_cast<const ParenExpr*>(e)->inner;
    return e && e->kind == NodeKind::NameExpr && !static_cast<const NameExpr*>(e)->name.empty() ? static_cast<const NameExpr*>(e) : nullptr;
  };
  std::vector<const NameExpr*> named;
  if (const NameExpr* n = nameIn(source))
    named.push_back(n);
  else
  {
    const Expr* choice = source;
    while (choice && choice->kind == NodeKind::ParenExpr)
      choice = static_cast<const ParenExpr*>(choice)->inner;
    if (choice && choice->kind == NodeKind::ConditionalExpr && static_cast<const ConditionalExpr*>(choice)->then)
    {
      const NameExpr* a = nameIn(static_cast<const ConditionalExpr*>(choice)->then);
      const NameExpr* b = nameIn(static_cast<const ConditionalExpr*>(choice)->else_);
      if (a && b)
        named = {a, b};
    }
  }
  const Ty* pointee = t->kind == TyKind::Pointer && t->inner ? types.unqualified(t->inner) : nullptr;
  if (pointee && pointee == types.unqualified(f) && f->kind == TyKind::Class && f->decl && f->decl->file && f->decl->file->isImported && !named.empty())
  {
    for (const NameExpr* n : named)
    {
      std::string spelled;
      const QualifiedName& name = n->name;
      for (uint32_t k = 0; k < name.parts.size(); ++k)
        spelled += (k ? "::" : "") + std::string(name.parts[k].symbol != UINT32_MAX ? symbols.name(name.parts[k].symbol) : "");
      impl.reportCheckerError(file, n->token, "a " + types.toString(f, &symbols) + " where its C function takes a " + types.toString(t, &symbols) +
                                                " (C++'s reference, the C header's pointer): write `&" + spelled + "`, not `" + spelled + "`");
    }
    return;
  }
  impl.reportCheckerError(file, token, "a class (" + types.toString(f, &symbols) + ") does not convert to " + types.toString(t, &symbols) +
                                         ": it has no implicit conversion operator to a scalar");
}

auto GlobalScope::Impl::Walker::checkParenthesizedArray(Span<Expr*> args, const Ty* array, uint32_t token) -> void
{
  if (probing || !file || file->isImported || !array || array->kind != TyKind::Array || !array->isKnown() || types.isDependent(array) || inGenericTemplate())
    return;
  for (Expr* a : args)
    if (!a || (a->kind == NodeKind::UnaryExpr && static_cast<UnaryExpr*>(a)->postfix && P(static_cast<UnaryExpr*>(a)->op) == P::Ellipsis))
      return; // (a pack's elements: counted where they are expanded)
  const Ty* element = array->inner;
  std::string elementName = types.toString(element, &symbols);
  if (array->count != 0 && args.size() > array->count)
  {
    reportCheck(args[array->count]->token, std::to_string(args.size()) + " values in parentheses for an array of " + std::to_string(array->count) + " " + elementName);
    return;
  }
  for (Expr* a : args)
  {
    if (a->kind == NodeKind::BraceInitExpr || !a->ty || !a->ty->isKnown() || types.isDependent(a->ty) || Impl::mentionsUnknown(a->ty))
      continue; // (an element's own braces, as in a list; what the walk could not type is said where it is)
    const Ty* from = argumentType(a, a->ty, types);
    if (impl.conversionRank(from, element, 0) >= NotViable)
      reportCheck(a->token, "an array's element of type " + elementName + " is initialized from a value of type " + types.toString(types.stripRef(from), &symbols) +
                                ", which does not convert to it (parentheses elide no braces: each value is one element)");
  }
  if (array->count > args.size())
    if (std::optional<bool> fills = impl.defaultConstructible(element); fills && !*fills)
      reportCheck(token, "the array's elements after the " + std::to_string(args.size()) + " values in parentheses are value-initialized, and " + elementName +
                             " has no default constructor");
}

auto GlobalScope::Impl::Walker::missingDefaultConstructor(const Ty* t) -> std::string
{
  const Ty* c = t ? types.unqualified(t) : nullptr;
  if (!c || c->kind != TyKind::Class || !c->isKnown() || types.isDependent(c) || Impl::lambdaOf(c) || Impl::mentionsUnknown(c))
    return {};
  ClassDecl* def = impl.classDefinition(c);
  if (!def || def->isTypedUnion || def->keyword == Kw::union_)
    return {}; // (a union's variant members delete its default constructor by rules of their own: [class.default.ctor] 2)
  // A default constructor the class declares decides; with none, the implicit one, which other constructors leave
  // (kovarex, 2026-11-17: kpp keeps it beside them, where C++ drops it), built when its parts are, below.
  for (Decl* m : membersRead(def))
  {
    if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Constructor))
      continue;
    auto* f = static_cast<FunctionDecl*>(m);
    bool takesNone = true;
    for (Decl* p : f->params)
      takesNone = takesNone && (static_cast<ParamDecl*>(p)->defaultValue || static_cast<ParamDecl*>(p)->isPack);
    if (!takesNone)
      continue;
    if (f->flags & DF_Delete)
      return "its default constructor is deleted";
    if (!(f->flags & DF_Default))
      return {}; // a user-provided one
    break; // `= default`: as the implicit one, below
  }
  // The implicit (or defaulted) one is deleted by a part that cannot be default-initialized ([class.default.ctor] 2).
  std::vector<const Ty*> bases;
  if (!impl.directBases(c, def, bases))
    return {};
  for (const Ty* b : bases)
    if (impl.defaultConstructible(b, 1, def) == std::optional<bool>(false))
      return "its base " + types.toString(b, &symbols) + " has none";
  Subst s = impl.substFor(c);
  for (Decl* m : membersRead(def))
  {
    // (not an unnamed bit-field, which is no member, [class.bit] 2: `unsigned : 4;`)
    if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef | DF_Friend)) || static_cast<VariableDecl*>(m)->init ||
        static_cast<VariableDecl*>(m)->name.parts.empty())
      continue;
    const Ty* mt = impl.declaredTypeOf(m, s.pairs.empty() ? nullptr : &s, 0);
    if (!mt || !mt->isKnown() || types.isDependent(mt))
      return {};
    // (a flexible array member, `std::Atomic<Bucket*> buckets[];`: its elements are past the class, made by whoever puts
    // them there, and its constructor makes none, as clang has it in C++; until 2026-11-29 "its member 'buckets'
    // (std::Atomic<Bucket*>[]) has none", Unreal's ParkingLot.cpp)
    if (mt->kind == TyKind::Array && mt->count == 0)
      continue;
    std::string name = "'" + std::string(symbols.name(static_cast<VariableDecl*>(m)->name.last().symbol)) + "'";
    if (mt->isReference())
      return "its member " + name + ", a reference, has no initializer";
    if (const Ty* au = types.unqualified(mt); au->kind == TyKind::Array && au->count == 0)
      continue; // a flexible array member: no elements of its own to construct (defaultConstructible)
    const Ty* mu = mt;
    while (mu->kind == TyKind::Array)
      mu = mu->inner;
    if (mu->isConst && mu->kind != TyKind::Class)
      return "its const member " + name + " has no initializer";
    if (ClassDecl* md = mu->kind == TyKind::Class ? impl.classDefinition(types.unqualified(mu)) : nullptr; md && md->keyword == Kw::union_)
      continue; // (an anonymous union's members: its own rules)
    if (impl.defaultConstructible(mt, 1, def) == std::optional<bool>(false))
      return "its member " + name + " (" + types.toString(mt, &symbols) + ") has none";
  }
  return {};
}

auto GlobalScope::Impl::Walker::checkDefaultConstruction(const Ty* t, uint32_t token) -> void
{
  if (probing || !file || file->isImported || !t || inGenericTemplate())
    return;
  std::string why = missingDefaultConstructor(t);
  if (!why.empty())
    reportCheck(token, types.toString(types.unqualified(t), &symbols) + " has no default constructor: " + why);
  else
    demandDefaultConstruction(t); // `Holder<Number> h;`, `new Holder<Number>`
}

auto GlobalScope::Impl::Walker::checkConstruction(const Ty* t, Span<Expr*> args, uint32_t token, Decl* initialized) -> void
{
  checkBracedConstruction(t, args, initialized); // (before the exit below: an instance's construction too)
  // (a template instance's construction too, reported as its instance's (reportCheck): `Data(forward<A>(a)...)` and a
  // union enum class's creators were codegen's "a constructor of Data taking 1 arguments", the expansion counted once)
  if (probing || !file || file->isImported || inGenericTemplate() || !t || !t->isKnown() || types.isDependent(t))
    return;
  const Ty* c = types.unqualified(types.stripRef(t));
  if (c->kind != TyKind::Class || c->isBraceList() || Impl::lambdaOf(c) || Impl::mentionsUnknown(c) || (c->decl && (c->decl->attributes & ATTR_Draft)))
    return;
  ClassDecl* def = impl.classDefinition(c);
  if (def && args.empty())
    demandDefaultConstruction(c); // `Holder<Number>()`
  if (!def || args.empty())
    return; // (no arguments: the default constructor, or an aggregate's value-initialization)
  for (Expr* a : args)
    if (!a || a->kind == NodeKind::BraceInitExpr || !a->ty || !a->ty->isKnown() || types.isDependent(a->ty) || Impl::mentionsUnknown(a->ty))
      return; // (a brace list, an argument not typed: left to codegen, as before)
    else if (a->ty->kind == TyKind::Pack && !(a->kind == NodeKind::UnaryExpr && static_cast<UnaryExpr*>(a)->postfix && P(static_cast<UnaryExpr*>(a)->op) == P::Ellipsis))
      return; // (`Token(args)` in a fold over args: one element at a time, not checked here)
  std::vector<const Ty*> argTypes = argTypesOf(args); // (a pack expansion: its elements)
  if (argTypes.empty())
  {
    demandDefaultConstruction(c);
    return; // (`T(forward<Args>(args)...)` of no arguments: a default construction, the class's implicit one too, not chosen here)
  }
  for (const Ty* a : argTypes)
    if (!a || !a->isKnown() || types.isDependent(a) || Impl::mentionsUnknown(a))
      return;
  if (def->isTypedUnion)
  {
    // `U(U::Tag::Patch, 1, 2)`, a creator's `U(U::Tag::Patch, forward<A>(a)...)`: the alternative the constant tag
    // names is built from the rest (design.md 8.5), unless a constructor of the union's own takes them all.
    Expr* first = args[0];
    if (argTypes.empty() || first->ty->kind == TyKind::Pack || types.unqualified(types.stripRef(first->ty)) != types.unqualified(impl.tagTypeOf(def, c)))
      return;
    bool ambiguous = false;
    if (impl.chooseConstructor(c, argTypes, nullptr, nullptr, false, &ambiguous) || ambiguous)
      return;
    std::optional<int64_t> v = impl.constEval(first, ctx());
    if (!v || *v < 0 || size_t(*v) >= def->alternatives.size() || static_cast<VariableDecl*>(def->alternatives[size_t(*v)])->voidAlternative)
      return;
    Subst s = c->args.empty() ? Subst{} : impl.substFor(c);
    const Ty* alternative = impl.declaredTypeOf(def->alternatives[size_t(*v)], s.pairs.empty() ? nullptr : &s, 0);
    checkConstruction(alternative, Span<Expr*>{args.data + 1, uint32_t(args.size() - 1)}, token);
    return;
  }
  bool constructors = false;
  for (Decl* m : membersRead(def))
    constructors = constructors || (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor));
  std::vector<const Ty*> inherited;
  impl.inheritedConstructorSources(def, c, inherited, 0);
  if (!constructors && inherited.empty())
  {
    // (`new T(forward<Args>(args)...)` of one value whose class converts to the aggregate T: that conversion, as
    // codegen takes it, not T's members from the value; until 2026-11-20 "a Deserialiser does not convert to
    // std::String" for SelectedPrototypeData)
    if (argTypes.size() == 1)
      if (const Ty* a = types.unqualified(types.stripRef(argTypes[0]));
          a->kind == TyKind::Class && a != c && !types.isDependent(a) && impl.convertsByOperator(a, c, 0, 0, true))
        return;
    checkAggregateElements(c, args); // an aggregate: its members take the arguments
    return;
  }
  if (argTypes.size() == 1)
  {
    // A copy or move from the class or a class derived from it: its implicit copy or move
    // constructor takes it where it declares none, unless a declared one takes a derived class's
    // value as well (chooseConstructor's ambiguity: as another base of it, `P p(d)` with D deriving
    // from P and Other beside P(const Other&); until 2026-12-01 P(const Other&), silently).
    const Ty* a = types.unqualified(types.stripRef(argTypes[0]));
    if (a == c)
      return;
    if (a->kind == TyKind::Class && impl.isBaseClass(c, a))
    {
      bool ambiguous = false;
      impl.chooseConstructor(c, argTypes, nullptr, nullptr, false, &ambiguous);
      if (!ambiguous)
        return;
      SpecialMembers declared = impl.specialMembersOf(def, c);
      std::string name = types.toString(c, &symbols);
      reportCheck(token, "the construction of " + name + " from (" + types.toString(argTypes[0], &symbols) +
                             ") is ambiguous: more than one constructor takes it as well" +
                             (declared.copyCtor || declared.copyCtorNonConst || declared.moveCtor
                                ? ""
                                : " (" + name + "'s implicit copy or move constructor, which takes the " + types.toString(a, &symbols) +
                                    " as its base " + name + ", and one that takes it as another base, [over.ics.rank] 4.4)"));
      return;
    }
    // From a class with a conversion operator, own or a base's (an explicit one too, in a direct
    // initialization): it may make the T that the copy or move constructor takes (`SignalID(connector)`
    // through SignalIDConnector's `operator const SignalID&()`). Not checked here yet: left to codegen.
    if (impl.hasConversionOperator(a))
      return;
  }
  bool ambiguous = false;
  FunctionDecl* chosen = impl.chooseConstructor(c, argTypes, nullptr, nullptr, false, &ambiguous);
  if (chosen && !ambiguous)
  {
    demandConstructor(c, chosen, argTypes);
    checkArgumentCopies(c, def, chosen, args, argTypes); // `Holder h(5);` of a Holder(Number)
    return;
  }
  // (no constructor it declares takes them: a struct's members do, in order, design.md 30)
  if (!ambiguous && impl.memberwiseTakes(c, def, argTypes))
    return;
  std::string list;
  for (const Ty* a : argTypes)
    list += (list.empty() ? "" : ", ") + types.toString(a, &symbols);
  // (a class whose members would take them, were it a struct: say why they do not)
  std::string memberwise = !ambiguous && def->keyword == Kw::class_ && !def->isTypedUnion && !def->isClosure && impl.aggregateTakes(c, def, argTypes, true)
                             ? " (its members would take them in order, as a struct's do beside its constructors: a class's do not, design.md 30)"
                             : "";
  reportCheck(token, ambiguous ? "the construction of " + types.toString(c, &symbols) + " from (" + list + ") is ambiguous: more than one constructor takes it as well"
                                : "no constructor of " + types.toString(c, &symbols) + " takes (" + list + ")" + memberwise);
}

// A cast to a class, `static_cast<Number>(1)`, `(Number)2`: its result is direct-initialized from the operand ([expr.static.cast] 4,
// [expr.cast] 4), as `Number(1)` is built, so its construction is checked as that one's, and in a requirement (while probing or
// substituting) it is formed only where the class is constructible from the operand, as `Number(t)` is (isConstructible). Until
// 2026-12-01 neither: one that two constructors take equally well ran the first of them, silently, and
// `requires(T t) { static_cast<Number>(t); }` held for any T, a const char* too.
auto GlobalScope::Impl::Walker::castConstructs(const Ty* t, Expr* operand, uint32_t token) -> bool
{
  if (!t || !operand || t->isReference() || types.unqualified(t)->kind != TyKind::Class || types.isDependent(t))
    return true;
  Span<Expr*> args{&operand, 1};
  if (probing || substituting)
    if (std::vector<const Ty*> argTypes = argTypesOf(args);
        argTypes.size() == 1 && argTypes[0] && argTypes[0]->isKnown() && !types.isDependent(argTypes[0]) &&
        impl.traitValue("isConstructible", {t, argTypes[0]}) == false)
      return false;
  checkConstruction(t, args, token);
  return true;
}

auto GlobalScope::Impl::Walker::checkCopiedFromVolatile(const Ty* from, const Ty* to, uint32_t token) -> void
{
  const Ty* source = types.stripRef(from);
  const Ty* t = types.unqualified(types.stripRef(to));
  if (!source->isVolatile || t->kind != TyKind::Class || t->isBraceList())
    return;
  const Ty* f = types.unqualified(source);
  if (f != t && !(f->kind == TyKind::Class && impl.isBaseClass(t, f)))
    return; // (a conversion's, not a copy)
  bool ambiguous = false;
  std::vector<const Ty*> args{types.lref(source)};
  if (impl.chooseConstructor(t, args, nullptr, nullptr, false, &ambiguous) || ambiguous)
    return; // (one the class declares takes a volatile object)
  reportCheck(token, types.toString(t, &impl.symbols) + " is copied from a volatile object (" + types.toString(source, &impl.symbols) +
                         "), and no constructor of it takes one ([class.copy.ctor] 7)");
}

auto GlobalScope::Impl::Walker::checkImplicitAssignmentVolatile(const Ty* l, const Ty* rhs, uint32_t token) -> void
{
  if (l->isVolatile)
  {
    reportCheck(token, "assignment to a volatile object (" + types.toString(l, &impl.symbols) + "): the implicit assignment operator of " +
                           types.toString(types.unqualified(l), &impl.symbols) + " is not volatile ([class.copy.assign])");
    return;
  }
  if (const Ty* r = rhs ? types.stripRef(rhs) : nullptr; r && r->isVolatile && types.unqualified(r) == types.unqualified(l))
    reportCheck(token, "assignment from a volatile object (" + types.toString(r, &impl.symbols) + "): the implicit assignment operator of " +
                           types.toString(types.unqualified(l), &impl.symbols) + " takes none ([class.copy.assign])");
}

// An aggregate's bases and members are copy-initialised from its elements in order, a parenthesised list as a braced one
// ([dcl.init.general] 16.6.2.2, [dcl.init.aggr] 4.2), so a constructor or conversion operator that is explicit (by
// default, not marked implicit) makes none of them (kovarex 2026-11-19: Commandable::BadTarget, built by
// `emplace_back(input)` with its position read from the map deserialiser through Optional's explicit constructor and its
// tick left 0, was a silent wrong answer; clang: "no viable conversion"). A brace list element is checked against its
// member the same way; checking stops at an element that may begin a brace elision (a member that is an aggregate or an
// array, given no list of its own). A copy or move of the aggregate itself is its own constructor's.
auto GlobalScope::Impl::Walker::checkAggregateElements(const Ty* t, Span<Expr*> elements, int depth, uint32_t token) -> void
{
  if (probing || !file || file->isImported || inGenericTemplate() || !t || !t->isKnown() || types.isDependent(t) || depth > 16 || elements.empty())
    return;
  const Ty* c = types.unqualified(types.stripRef(t));
  if (c->kind == TyKind::Array && c->inner)
  {
    // `void* table[2] = {0, nullptr};`: an element is the array's element (an array or class one, where a brace
    // elision may begin, is no pointer): a literal 0 for a pointer is no pointer, as below.
    for (Expr* e : elements)
      noteZeroNull(e, c->inner);
    // `Number numbers[2] = {5, 6};`: each value copy-initialises an element of a class (checkCopyAmbiguity; an aggregate
    // one, where a brace elision may begin, takes none), and each list constructs one (checkListConstruction).
    if (types.isDependent(c->inner) || types.unqualified(types.stripRef(c->inner))->kind != TyKind::Class)
      return;
    for (Expr* e : elements)
    {
      auto* list = e && e->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(e) : nullptr;
      if (list && list->designators.empty() && !list->text)
        checkListConstruction(c->inner, list->args, depth + 1, list->token);
      else if (!list && e && e->ty && e->ty->isKnown() && e->ty->kind != TyKind::Pack)
        checkCopyAmbiguity(argumentType(e, e->ty, types), c->inner, e->token, e);
    }
    return;
  }
  if (c->kind != TyKind::Class || c->isBraceList() || Impl::lambdaOf(c) || Impl::mentionsUnknown(c) || impl.isInitializerList(c))
    return;
  ClassDecl* def = impl.classDefinition(c);
  if (!def || def->isTypedUnion || def->isClosure)
    return;
  uint32_t at = token != UINT32_MAX ? token : elements[0] ? elements[0]->token : 0;
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor))
    {
      checkListConstruction(c, elements, depth, at); // (no aggregate: its constructors take the elements)
      return;
    }
  std::vector<const Ty*> inherited;
  impl.inheritedConstructorSources(def, c, inherited, 0);
  if (!inherited.empty())
  {
    checkListConstruction(c, elements, depth, at);
    return;
  }
  auto typeOf = [&](Expr* e) -> const Ty*
  {
    return e && e->kind != NodeKind::BraceInitExpr && e->ty && e->ty->isKnown() && !types.isDependent(e->ty) && !Impl::mentionsUnknown(e->ty) &&
               e->ty->kind != TyKind::Pack
             ? argumentType(e, e->ty, types)
             : nullptr;
  };
  if (elements.size() == 1)
    if (const Ty* a = elements[0] && elements[0]->kind != NodeKind::BraceInitExpr && argTypesOf(elements).size() == 1 ? argTypesOf(elements)[0] : nullptr)
      if (const Ty* u = types.unqualified(types.stripRef(a)); u == c || (u->kind == TyKind::Class && impl.isBaseClass(c, u)))
        return; // (a copy or move)
  std::vector<const Ty*> parts;
  if (!impl.directBases(c, def, parts))
    return;
  size_t bases = parts.size();
  // Its members in order, as fieldTypes gives them, and an anonymous struct or union among them as one member, of its own
  // class (`struct Agg { int tag; union { int a; i64 b; }; int after; }` takes `{3, {7}, 8}`, and `{4, 6, 9}` with the
  // union's braces elided), as the interpreter's layout has it.
  Subst memberArgs = impl.substFor(c);
  for (Decl* m : membersRead(def))
  {
    const Ty* part = nullptr;
    if (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.empty() && static_cast<ClassDecl*>(m)->isDefinition)
      part = memberArgs.pairs.empty() ? impl.selfType(m) : impl.substitute(impl.selfType(m), memberArgs);
    else if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)))
      part = impl.declaredTypeOf(m, memberArgs.pairs.empty() ? nullptr : &memberArgs, 0);
    else
      continue;
    if (!part || !part->isKnown() || types.isDependent(part))
      return;
    parts.push_back(part);
  }
  bool isUnion = def->keyword == Kw::union_;
  if (isUnion && parts.size() > 1)
    parts.resize(1); // (a union's first member: the one a list initializes)
  // The elements' types, a pack expansion's by its elements (`T(forward<Args>(args)...)` in an instance: emplace_back's).
  // A pack named without one (`Box{args}` in a fold over args) is one value of each element in turn: the first element's
  // checked here, and no count of values.
  bool lists = false, foldElement = false;
  for (Expr* e : elements)
  {
    lists = lists || (e && e->kind == NodeKind::BraceInitExpr);
    foldElement = foldElement || (e && e->ty && e->ty->kind == TyKind::Pack &&
                                  !(e->kind == NodeKind::UnaryExpr && static_cast<UnaryExpr*>(e)->postfix && P(static_cast<UnaryExpr*>(e)->op) == P::Ellipsis));
  }
  std::vector<const Ty*> expanded = lists ? std::vector<const Ty*>() : argTypesOf(elements);
  size_t count = lists ? elements.size() : expanded.size();
  for (size_t i = 0; i < count && i < parts.size(); ++i)
  {
    Expr* e = elements[std::min(i, size_t(elements.size() - 1))];
    const Ty* part = parts[i];
    if (!e || !part || !part->isKnown() || types.isDependent(part))
      return;
    // `Info info = {0, 4};` for a pointer member: the literal 0 is no pointer (design.md, "The core language"), the walk's error at the 0
    // as an initializer's (until 2026-11-30 code generation's alone, which a function with an earlier error, or a
    // conversion's nullptr pass checking a program code generation does not reach, never said)
    noteZeroNull(e, part);
    if (lists && e->kind == NodeKind::BraceInitExpr)
    {
      auto* list = static_cast<BraceInitExpr*>(e);
      checkAggregateList(part, list, depth + 1);
      continue;
    }
    const Ty* a = lists ? typeOf(e) : expanded[i];
    if (!a || !a->isKnown() || types.isDependent(a) || Impl::mentionsUnknown(a))
      return;
    const Ty* p = types.unqualified(types.stripRef(part));
    const Ty* u = types.unqualified(types.stripRef(a));
    if (p->kind == TyKind::Array)
      return; // (a brace elision may begin here)
    if (p->kind == TyKind::Class && p != u && !(u->kind == TyKind::Class && impl.isBaseClass(p, u)))
    {
      bool aggregate = true;
      if (ClassDecl* pd = impl.classDefinition(p))
        for (Decl* m : membersRead(pd))
          aggregate = aggregate && !(m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor));
      if (aggregate)
        return; // (an aggregate member given no list of its own: a brace elision may begin here)
    }
    checkExplicitCopy(a, part, e->token, e);
  }
  // More values than the bases and members they go to, none of which takes several (where one may, a brace elision, the
  // loop has ended): an error, as in C++ ([dcl.init.aggr] 5.3, "excess elements"; `Empty e(7);`, `Point p{1, 2, 3};`).
  // Until 2026-12-02 code generation built a class without members from any values, which it never evaluated
  // (`Empty e(bump());` did not call bump), and for another class said it did "not support" the values left over.
  if (count <= parts.size() || foldElement)
    return;
  auto counted = [](size_t n, const char* one, const char* many)
  { return n == 0 ? std::string("no ") + many : n == 1 ? std::string("a ") + one : std::to_string(n) + " " + many; };
  std::string given = count == 1 ? std::string("a value") : std::to_string(count) + " values", name = types.toString(c, &symbols);
  if (isUnion)
    reportCheck(at, given + " for " + name + ", a union, which takes one, for its first member");
  else
    reportCheck(at, given + " for " + name + ", which has " +
                        (bases ? counted(bases, "base", "bases") + " and " + counted(parts.size() - bases, "member", "members")
                               : counted(parts.size(), "member", "members")));
}

auto GlobalScope::Impl::Walker::checkAggregateList(const Ty* t, BraceInitExpr* list, int depth) -> void
{
  if (!list || list->text)
    return;
  if (list->designators.empty())
    checkAggregateElements(t, list->args, depth, list->token);
  else
    checkDesignatedElements(t, list, depth);
}

// A list naming members (`P{.number = 2.5}`, `.x = 1`): a name that is no member of the class, and a member named twice, are
// errors ([dcl.init.aggr] 3.1: each designator names a direct non-static data member, no two the same; until 2026-11-25 the
// last of two was taken, and a misspelt one was codegen's "does not support"). An aggregate's member is copy-initialised from
// the value its name is given, checked as checkAggregateElements checks one given in order.
auto GlobalScope::Impl::Walker::checkDesignatedElements(const Ty* t, BraceInitExpr* list, int depth) -> void
{
  if (probing || !file || file->isImported || inGenericTemplate() || !t || !t->isKnown() || types.isDependent(t) || depth > 16)
    return;
  const Ty* c = types.unqualified(types.stripRef(t));
  if (c->kind != TyKind::Class || c->isBraceList() || Impl::lambdaOf(c) || Impl::mentionsUnknown(c) || impl.isInitializerList(c))
    return;
  ClassDecl* def = impl.classDefinition(c);
  if (!def || def->isTypedUnion || def->isClosure)
    return;
  bool anonymous = false, constructors = false;
  for (Decl* m : membersRead(def))
  {
    anonymous = anonymous || (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)) && static_cast<VariableDecl*>(m)->name.empty());
    constructors = constructors || (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor));
  }
  Subst s = impl.substFor(c);
  std::vector<uint32_t> named;
  for (size_t i = 0; i < list->args.size() && i < list->designators.size(); ++i)
  {
    uint32_t designator = list->designators[i];
    Expr* e = list->args[i];
    if (designator == UINT32_MAX || !e)
      continue;
    VariableDecl* member = nullptr;
    for (Decl* m : membersRead(def))
      if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)) && !static_cast<VariableDecl*>(m)->name.empty() &&
          static_cast<VariableDecl*>(m)->name.last().symbol == designator)
        member = static_cast<VariableDecl*>(m);
    std::string name(symbols.name(designator));
    if (!member)
    {
      if (!anonymous) // (an anonymous union's or struct's members: codegen's)
        reportCheck(e->token, "a designator naming no member of " + types.toString(c, &symbols) + " (" + name + ")");
      continue;
    }
    if (std::find(named.begin(), named.end(), designator) != named.end())
    {
      reportCheck(e->token, "the member " + name + " of " + types.toString(c, &symbols) + " is given a value twice in one list: name it once");
      continue;
    }
    named.push_back(designator);
    if (constructors)
      continue; // (a struct's member-wise construction beside its constructors, design.md 30: the names checked, no more)
    const Ty* part = impl.declaredTypeOf(member, s.pairs.empty() ? nullptr : &s, 0);
    if (!part || !part->isKnown() || types.isDependent(part) || Impl::mentionsUnknown(part))
      continue;
    noteZeroNull(e, part); // (`.base = 0` for a pointer member, as an element above)
    if (e->kind == NodeKind::BraceInitExpr)
    {
      checkAggregateList(part, static_cast<BraceInitExpr*>(e), depth + 1);
      continue;
    }
    if (!e->ty || !e->ty->isKnown() || types.isDependent(e->ty) || Impl::mentionsUnknown(e->ty) || e->ty->kind == TyKind::Pack)
      continue;
    const Ty* a = argumentType(e, e->ty, types);
    const Ty* p = types.unqualified(types.stripRef(part));
    const Ty* u = types.unqualified(types.stripRef(a));
    if (p->kind == TyKind::Array)
      continue;
    if (p->kind == TyKind::Class && p != u && !(u->kind == TyKind::Class && impl.isBaseClass(p, u)))
    {
      bool aggregate = true;
      if (ClassDecl* pd = impl.classDefinition(p))
        for (Decl* m : membersRead(pd))
          aggregate = aggregate && !(m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor));
      if (aggregate)
        continue; // (an aggregate member given no list of its own: codegen's)
    }
    checkExplicitCopy(a, part, e->token, e);
  }
}

// A list's construction of class c by a constructor ([over.match.list]): `Number n{1};`, `Number{1}`, `new Number{1}`,
// `Number n = {1};`, `return {1};`, `: number{1}`, a list given to an aggregate's member or to a constructor's parameter
// (`Wrapper w{{1}};` of a Wrapper(Number)). An InitializerList constructor that takes the elements is chosen first (1.1),
// else the constructor that takes them as its arguments (1.2), as chooseConstructor chooses for codegen and the
// interpreter (design.md 24): two that take them equally well are an error, as in parentheses (checkConstruction) and in
// C++ ([over.match.best] 2). Until 2026-12-01 no list's construction was checked so, and codegen took the first of them,
// silently: `Number n{1};` beside Number(i64) and Number(f64) ran Number(i64), and `Either e{{1}};` beside
// Either(const First&) and Either(const Second&), of two aggregates, ran the first, where clang and g++ refuse both.
auto GlobalScope::Impl::Walker::checkListConstruction(const Ty* c, Span<Expr*> elements, int depth, uint32_t token) -> void
{
  if (probing || !file || file->isImported || inGenericTemplate() || !c || !c->isKnown() || types.isDependent(c) || depth > 16 ||
      elements.empty())
    return;
  c = types.unqualified(types.stripRef(c));
  if (c->kind != TyKind::Class || c->isBraceList() || Impl::lambdaOf(c) || Impl::mentionsUnknown(c) || impl.isInitializerList(c) ||
      (c->decl && (c->decl->attributes & ATTR_Draft)))
    return;
  ClassDecl* def = impl.classDefinition(c);
  if (!def || def->isTypedUnion || def->isClosure)
    return;
  std::vector<const Ty*> argTypes = argTypesOf(elements);
  if (argTypes.size() != elements.size())
    return; // (a pack's expansion among them, `T{forward<A>(a)...}`: an instance's elements)
  for (size_t i = 0; i < argTypes.size(); ++i)
  {
    const Ty* a = argTypes[i];
    if (!elements[i] || !a || !a->isKnown() || types.isDependent(a) || Impl::mentionsUnknown(a) || a->kind == TyKind::Pack)
      return;
    if (a->isBraceList() && !a->inner && !static_cast<BraceInitExpr*>(elements[i])->args.empty())
      return; // (a list whose elements are not all known)
  }
  // (a copy or move, from a derived class, or from a class with a conversion operator, which may build the object itself,
  // CWG2327's `A x{b};` by B's `operator A()`: as checkConstruction leaves them)
  if (argTypes.size() == 1)
    if (const Ty* u = types.unqualified(types.stripRef(argTypes[0]));
        u == c || (u->kind == TyKind::Class && !u->isBraceList() && (impl.isBaseClass(c, u) || impl.hasConversionOperator(u))))
      return;
  // (the InitializerList constructor the list chooses, `std::Vector<i32> v{5};`, as code generation and the interpreter
  // choose it: each element copy-initialises an element of the list)
  const Ty* list = nullptr;
  const Ty* element = nullptr;
  const Ty* inheritedFrom = nullptr;
  bool ambiguousList = false;
  if (FunctionDecl* f = listConstructorFor(c, elements, token, &list, &element, &inheritedFrom, &ambiguousList))
  {
    if (element)
      for (size_t i = 0; i < elements.size(); ++i)
        if (elements[i]->kind != NodeKind::BraceInitExpr)
          checkCopyAmbiguity(argTypes[i], element, elements[i]->token, elements[i]);
    if (!inheritedFrom)
      demandConstructor(c, f, {list});
    return;
  }
  if (ambiguousList)
  {
    reportCheck(token, "the list (" + listedArguments(elements, argTypes) + ") initializing " + types.toString(c, &symbols) +
                         " is taken as well by more than one of its InitializerList constructors (ambiguous)");
    return;
  }
  bool ambiguous = false;
  FunctionDecl* chosen = impl.chooseConstructor(c, argTypes, nullptr, nullptr, false, &ambiguous);
  if (ambiguous)
  {
    reportCheck(token, "the construction of " + types.toString(c, &symbols) + " from (" + listedArguments(elements, argTypes) +
                         ") is ambiguous: more than one constructor takes it as well");
    return;
  }
  demandConstructor(c, chosen, argTypes);
  checkArgumentCopies(c, def, chosen, elements, argTypes, depth); // each element is its parameter's: `Holder h{5};`, `Wrapper w{{5}};`
}

auto GlobalScope::Impl::Walker::listConstructorFor(const Ty* c, Span<Expr*> elements, uint32_t token, const Ty** list, const Ty** element,
                                                   const Ty** inheritedFrom, bool* ambiguous) -> FunctionDecl*
{
  BraceInitExpr written{};
  written.kind = NodeKind::BraceInitExpr;
  written.token = token;
  written.args = elements;
  const Ty* typed = braceListType(&written, impl.braceListDecl(), types);
  if (list)
    *list = typed;
  if (!typed)
  {
    if (element)
      *element = nullptr;
    if (inheritedFrom)
      *inheritedFrom = nullptr;
    if (ambiguous)
      *ambiguous = false;
    return nullptr;
  }
  return impl.chooseListConstructor(c, typed, inheritedFrom, ambiguous, element);
}

// The arguments the constructor chosen for class c takes (one of its own and no template: an inherited one's parameters
// are its base's): each copy-initialises its parameter (checkCopyAmbiguity: `Holder h(5);` and `Holder h{5};` of a
// Holder(Number)), and a list among them is a list's construction of the parameter's class (checkListConstruction:
// `Wrapper w{{5}};` of a Wrapper(Number)).
auto GlobalScope::Impl::Walker::checkArgumentCopies(const Ty* c, ClassDecl* def, FunctionDecl* chosen, Span<Expr*> args,
                                                    const std::vector<const Ty*>& argTypes, int depth) -> void
{
  if (!chosen || !chosen->templateParams.empty() || args.size() != argTypes.size() || depth > 16)
    return; // (a pack's expansion among them: an instance's elements)
  bool own = false;
  for (Decl* m : membersRead(def))
    own = own || m == chosen;
  if (!own)
    return;
  Subst s = impl.substFor(c);
  for (size_t i = 0; i < args.size() && i < chosen->params.size(); ++i)
  {
    const Ty* p = args[i] && !static_cast<ParamDecl*>(chosen->params[i])->isPack
                    ? impl.declaredTypeOf(chosen->params[i], s.empty() ? nullptr : &s, 0)
                    : nullptr;
    if (!p || !p->isKnown() || types.isDependent(p))
      continue;
    auto* list = args[i]->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(args[i]) : nullptr;
    if (!list)
      checkCopyAmbiguity(argTypes[i], p, args[i]->token, args[i]);
    else if (list->designators.empty() && !list->text)
      checkListConstruction(p, list->args, depth + 1, list->token);
  }
}

auto GlobalScope::Impl::Walker::listedArguments(Span<Expr*> args, const std::vector<const Ty*>& argTypes) -> std::string
{
  std::string out;
  for (size_t i = 0; i < args.size(); ++i)
  {
    out += i ? ", " : "";
    auto* list = args[i] && args[i]->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(args[i]) : nullptr;
    if (!list)
    {
      out += i < argTypes.size() && argTypes[i] ? types.toString(argTypes[i], &symbols) : "?";
      continue;
    }
    std::vector<const Ty*> inner;
    for (Expr* e : list->args)
      inner.push_back(e && e->kind != NodeKind::BraceInitExpr && e->ty && e->ty->kind != TyKind::Pack ? argumentType(e, e->ty, types)
                                                                                                     : nullptr);
    std::string elements;
    for (size_t k = 0; k < list->args.size(); ++k)
    {
      uint32_t designator = k < list->designators.size() ? list->designators[k] : UINT32_MAX;
      elements += (k ? ", " : "") + (designator != UINT32_MAX ? "." + std::string(symbols.name(designator)) + " = " : std::string()) +
                  listedArguments(Span<Expr*>{&list->args[k], 1}, {inner[k]});
    }
    out += "{" + elements + "}";
  }
  return out;
}

// A value's copy-initialization of class t by one of its converting constructors ([dcl.init] 17.6.3, [over.match.copy]
// 1.1): two that take it equally well are an error, as C++ has it ([over.best.ics] 10), wherever a value converts so:
// `Number n = 5;`, `return 5;`, a call's argument and a default argument (`take(5)`, `void f(Number n = 5)`), an
// operator's operand (`number == 5`, `n = 5;`), a constructor's argument (`Holder h(5);`, `Holder h{5};` of a
// Holder(Number)), an aggregate's member (`Pair p{5};`, `Pair p{.number = 5};`), an array's element and an
// InitializerList's (`Number numbers[2] = {5, 6};`, `std::Vector<Number> v{5};`), and a conditional operator's operand
// converted to the other's class (`flag ? number : 5`, [expr.cond] 4). Until 2026-12-01 none was checked so, and codegen
// ran the first of them, silently: Number(i64) beside Number(f64) for each, where clang and g++ say "conversion from
// 'int' to 'Number' is ambiguous". A value of a class with a conversion operator is left alone, as checkConstruction
// leaves it: the operator is a candidate as well (1.2).
auto GlobalScope::Impl::Walker::checkCopyAmbiguity(const Ty* from, const Ty* to, uint32_t token, const Expr* source) -> void
{
  // (while probing too, a requires-expression's probe having no file of its own: reportCheck counts it, and a requirement
  // whose expression converts so is unmet, as in C++)
  if ((!file && !probing) || !from || !to || (to->kind == TyKind::LRef && !to->inner->isConst))
    return; // (a non-const lvalue reference binds no converted temporary: another error)
  // The literal 0 is a null pointer for a constructor taking a pointer, as codegen chooses it.
  const Expr* value = source;
  while (value && value->kind == NodeKind::ParenExpr)
    value = static_cast<const ParenExpr*>(value)->inner;
  std::vector<bool> nulls{value && value->kind == NodeKind::LiteralExpr && static_cast<const LiteralExpr*>(value)->literalKind == TokenKind::Number &&
                          isZeroLiteral(spelling(static_cast<const LiteralExpr*>(value)))};
  if (impl.ambiguousCopy(from, to, nulls[0] ? &nulls : nullptr))
  {
    reportCheck(token, "copy-initialising " + types.toString(types.unqualified(types.stripRef(to)), &symbols) + " from " +
                         types.toString(types.unqualified(types.stripRef(from)), &symbols) +
                         " is ambiguous: more than one of its constructors takes it as well");
    return;
  }
  // The converting constructor it runs, of a class template's instance or a constructor template: checked in that instance
  // (`Holder<Number> h = 6;`, `Wrap w = 7;` of a `template<typename U> implicit Wrap(U u)`).
  const Ty* t = types.unqualified(types.stripRef(to));
  const Ty* f = types.unqualified(types.stripRef(from));
  if (probing || t->kind != TyKind::Class || !t->decl || f == t || !t->isKnown() || !f->isKnown() || types.isDependent(t) ||
      types.isDependent(f) || Impl::mentionsUnknown(t) || Impl::mentionsUnknown(f) || f->isBraceList() || f->kind == TyKind::Pack ||
      (f->kind == TyKind::Class && (impl.isBaseClass(t, f) || impl.hasConversionOperator(f))))
    return;
  if (t->args.empty() || !t->decl->isTemplate)
    if (ClassDecl* def = impl.classDefinition(t); !def || !declaresConstructorTemplate(def))
      return;
  if (impl.conversionRank(from, t, 0) >= NotViable)
    return;
  bool ambiguous = false;
  FunctionDecl* c = impl.chooseConstructor(t, {from}, nulls[0] ? &nulls : nullptr, nullptr, true, &ambiguous);
  if (c && !ambiguous && !(c->explicitCondition && !c->templateParams.empty())) // (an explicit(cond) one: the caller's to decide)
    demandConstructor(t, c, {from});
}

auto GlobalScope::Impl::Walker::checkExplicitCopy(const Ty* from, const Ty* to, uint32_t token, const Expr* source) -> void
{
  // (in template code too, each instance: reportExplicitError; `It<T> m = this->find();` in a class template's member,
  // through It's explicit constructor template, built until 2026-11-08 without --explicit-by-default, C's spec)
  if (probing)
  {
    checkCopyAmbiguity(from, to, token, source); // (a requirement's `t = u`: unmet by an ambiguous conversion, as in C++)
    return;
  }
  if (!file || !from || !to || !from->isKnown() || !to->isKnown() || types.isDependent(from) || types.isDependent(to) ||
      Impl::mentionsUnknown(from) || Impl::mentionsUnknown(to))
    return;
  if (!to->isReference())
    checkCopiedFromVolatile(from, to, token);
  const Ty* t = types.unqualified(types.stripRef(to));
  const Ty* f = types.unqualified(types.stripRef(from));
  // The value's class's conversion operator that a direct-initialization takes and this one does not: one explicit by
  // default (or marked `explicit` while converting), the rule's error (codegen said it did "not support" the
  // constructor or the conversion). result: the type it gives must be (a non-const lvalue reference binds what an
  // operator returning one gives, [dcl.init.ref] 5.1.2).
  auto explicitOperator = [&](const Ty* target, bool lvalueResult) -> FunctionDecl*
  {
    if (f->kind != TyKind::Class || Impl::lambdaOf(f) || f->isBraceList())
      return nullptr;
    const Ty* foundIn = nullptr;
    Subst opArgs;
    bool ambiguous = false;
    FunctionDecl* op = impl.chooseConversion(f, target, GlobalScope::ConversionKind::ToType, true, &foundIn, &opArgs, false, &ambiguous);
    if (!op || ambiguous || !impl.isExplicit(op, opArgs.pairs.empty() ? nullptr : &opArgs))
      return nullptr;
    const Ty* fnTy = impl.declaredTypeOf(op, opArgs.pairs.empty() ? nullptr : &opArgs, 0);
    if (lvalueResult && (!fnTy || fnTy->kind != TyKind::Function || !fnTy->inner || fnTy->inner->kind != TyKind::LRef))
      return nullptr;
    return op;
  };
  auto operatorError = [&](FunctionDecl* op, const std::string& what, const std::string& direct)
  {
    if (explicitByDefaultOn() && !(op->flags & DF_Explicit))
      reportExplicitError(token, what + " by its conversion operator, which converts only when marked implicit (design.md \"Explicit by default\"): " + direct +
                                     " takes it");
    else
      reportExplicitError(token, what + " by its explicit conversion operator, which only a direct-initialisation takes (" + direct + ")");
  };
  if (t->kind == TyKind::Class && to->kind == TyKind::LRef && !to->inner->isConst && f->kind == TyKind::Class && f != t && !impl.isBaseClass(t, f))
  {
    if (impl.conversionRank(from, to, 0) >= NotViable)
      if (FunctionDecl* op = explicitOperator(to, true))
        operatorError(op, "binding a " + types.toString(to, &symbols) + " to " + types.toString(f, &symbols), "static_cast<" + types.toString(to, &symbols) + ">(...)");
    return;
  }
  if (t->kind != TyKind::Class || f == t || f->isBraceList() || f->kind == TyKind::Pack || (t->decl && (t->decl->attributes & ATTR_Draft)) ||
      (to->kind == TyKind::LRef && !to->inner->isConst) || (f->kind == TyKind::Class && impl.isBaseClass(t, f)))
    return; // (a non-const lvalue reference binds no converted temporary: another error)
  if (impl.conversionRank(from, t, 0) < NotViable)
  {
    checkCopyAmbiguity(from, to, token, source); // an implicit conversion: by one constructor
    return;
  }
  bool ambiguous = false;
  FunctionDecl* ctor = impl.chooseConstructor(t, {from}, nullptr, nullptr, false, &ambiguous);
  Subst s = impl.substFor(t);
  // `Outer2 o = 5;` with `Outer2(Inner)` and `Inner(int)`: the constructor takes the value only
  // through a conversion of its own, a second user-defined conversion, which no implicit
  // conversion has ([over.best.ics] 4; codegen made both).
  // (Not of a class with a constructor template, which may take the value itself, one conversion:
  // Optional's `Optional(U&& v)` given a typed union's alternative for an Optional<Union>.)
  bool constructorTemplate = false;
  if (ClassDecl* def = impl.classDefinition(t))
    for (Decl* m : membersRead(def))
      constructorTemplate = constructorTemplate || (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor) && !m->templateParams.empty());
  if (ctor && !ambiguous && !constructorTemplate && ctor->templateParams.empty() && !ctor->params.empty() && !impl.isExplicit(ctor, s.empty() ? nullptr : &s))
  {
    const Ty* pt = impl.declaredTypeOf(ctor->params[0], s.empty() ? nullptr : &s, 0);
    if (int rank = pt ? impl.conversionRank(from, pt, 0) : NotViable; rank >= 4 && rank < NotViable)
    {
      std::string name = types.toString(t, &symbols), via = types.toString(types.unqualified(types.stripRef(pt)), &symbols);
      reportExplicitError(token, "copy-initialising " + name + " from " + types.toString(f, &symbols) + " takes two user-defined conversions, to " + via +
                          " and then to " + name + ", where an implicit conversion has one at most ([over.best.ics] 4): " + name + "(...) says which");
      return;
    }
  }
  if (!ctor && !ambiguous)
  {
    if (FunctionDecl* op = explicitOperator(t, false))
    {
      std::string name = types.toString(t, &symbols);
      operatorError(op, "copy-initialising " + name + " from " + types.toString(f, &symbols), name + "(...)");
      return;
    }
    // Nothing converts it ([dcl.init] 17.6.3: no constructor a direct-initialization takes, no conversion operator; one
    // explicit by default is the error above). Until 2026-11-10 codegen's error about something else, or for an aggregate
    // its first member's initialization: `Foo f = 7;` was Foo{7}, and `take(3)` for a Foo parameter took it so, where
    // C++ takes an aggregate's values in braces only. Not a Text's pieces, a lambda (its own checks), the name of
    // functions without a target, or the literal 0, a null pointer for a constructor taking one. Nor where the value as
    // an lvalue or as an rvalue converts: a caller's type may not say which it is (a return's, of `this.items` an lvalue
    // for `implicit Span(Array<U, N>&)`, of a local both, [class.copy.elision] 3).
    const Expr* value = source;
    while (value && value->kind == NodeKind::ParenExpr)
      value = static_cast<const ParenExpr*>(value)->inner;
    bool zero = value && value->kind == NodeKind::LiteralExpr && static_cast<const LiteralExpr*>(value)->literalKind == TokenKind::Number &&
                isZeroLiteral(spelling(static_cast<const LiteralExpr*>(value)));
    if (impl.isText(t) || Impl::lambdaOf(f) || (f->decl && (f->decl->attributes & ATTR_Draft)) || f->kind == TyKind::Function ||
        (f->kind == TyKind::Int && (!source || zero)) || (source && namesFunctionsWithoutTarget(const_cast<Expr*>(source))))
      return;
    for (const Ty* category : {types.lref(types.stripRef(from)), types.rref(types.stripRef(from))})
    {
      bool either = false;
      if (impl.conversionRank(category, t, 0) < NotViable || impl.chooseConstructor(t, {category}, nullptr, nullptr, false, &either) || either)
        return;
    }
    // Nor a class whose bases, as its definition makes them for its arguments, reach t: a partial specialization's over a
    // pack (`Chain<Head, Tail...> : Chain<Tail...>`) is one the scopes do not link (isBaseClass). Bases not known: as
    // if they reached it.
    std::function<bool(const Ty*, int)> reaches = [&](const Ty* d, int depth) -> bool
    {
      ClassDecl* def = depth < maxNestedLevels ? impl.classDefinition(d) : nullptr;
      std::vector<const Ty*> bases;
      if (!def || !impl.directBases(d, def, bases))
        return true;
      for (const Ty* b : bases)
      {
        const Ty* u = b ? types.unqualified(b) : nullptr;
        if (!u || !u->isKnown() || u == t || (u->kind == TyKind::Class && reaches(u, depth + 1)))
          return true;
      }
      return false;
    };
    if (f->kind == TyKind::Class && reaches(f, 0))
      return;
    std::string fromName = types.toString(f, &symbols), toName = types.toString(t, &symbols);
    std::string article = !fromName.empty() && std::strchr("aeioAEIO", fromName[0]) ? "an " : "a ";
    if (f->kind == TyKind::Class)
    {
      reportHere(token, article + fromName + " does not convert to " + types.toString(to, &symbols) + ": " + fromName + " does not derive from " +
                          toName + ", no constructor of " + toName + " takes it, and no conversion operator of " + fromName + " gives one");
      return;
    }
    bool constructors = false;
    if (ClassDecl* def = impl.classDefinition(t))
      for (Decl* m : membersRead(def))
        constructors = constructors || (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor));
    reportHere(token, article + fromName + " does not convert to " + types.toString(to, &symbols) + ": no constructor of " + toName + " takes one" +
                        (constructors ? std::string() : ", and an aggregate takes its values in braces (" + toName + "{...})"));
    return;
  }
  if (ambiguous)
    return;
  // A constructor template's condition with its own arguments deduced from the value: `Box<OnlyExplicit> b = 6;` with
  // `template<typename U> implicit(isConvertible<U, T>) Box(U&& u)`, as std::optional<E> o = 6 for an explicit
  // E(int), is no copy-initialization (it took the constructor whatever its condition gave; K's spec).
  Subst own = s;
  if (ctor->explicitCondition && !ctor->templateParams.empty())
  {
    impl.deduceCall(ctor, impl.declaredTypeOf(ctor, s.empty() ? nullptr : &s, 0), {from}, own);
    for (Decl* p : ctor->templateParams)
      if (const Ty* bound = own.find(p); !bound || !bound->isKnown() || types.isDependent(bound))
        return; // (not deduced: the instances, or another error, say)
  }
  if (!impl.isExplicit(ctor, own.empty() ? nullptr : &own))
    return;
  std::string name = types.toString(t, &symbols);
  if (explicitByDefaultOn() && !(ctor->flags & DF_Explicit))
    reportExplicitError(token, "copy-initialising " + name + " from " + types.toString(f, &symbols) +
                                 " by its constructor, which converts only when marked implicit (design.md \"Explicit by default\"): " + name +
                                 "(...) takes it");
  else
    reportExplicitError(token, "copy-initialising " + name + " from " + types.toString(f, &symbols) +
                                 " by its explicit constructor, which only a direct-initialisation takes (" + name + "(...))");
}

auto GlobalScope::Impl::Walker::checkUnmarkedListElements(BraceInitExpr* b, const Ty* to) -> void
{
  if (probing || !file || !b || b->text || !b->designators.empty() || !to || !to->isKnown() ||
      types.isDependent(to) || Impl::mentionsUnknown(to))
    return;
  const Ty* t = types.unqualified(types.stripRef(to));
  ClassDecl* def = t->kind == TyKind::Class && !impl.isInitializerList(t) ? impl.classDefinition(t) : nullptr;
  if (!def || def->isTypedUnion)
    return;
  std::vector<const Ty*> argTypes;
  for (Expr* a : b->args)
  {
    if (!a || a->kind == NodeKind::BraceInitExpr || !a->ty || !a->ty->isKnown() || types.isDependent(a->ty) || Impl::mentionsUnknown(a->ty))
      return;
    argTypes.push_back(argumentType(a, a->ty, types));
  }
  // The InitializerList constructors C++ tries first ([over.match.list] 1.1): one that takes the list (chooseListConstructor)
  // takes it; else an InitializerList constructor's element type, whose conversions are the error.
  bool ambiguousList = false;
  if (listConstructorFor(t, b->args, b->token, nullptr, nullptr, nullptr, &ambiguousList) || ambiguousList)
    return;
  Subst s = impl.substFor(t);
  const Ty* element = nullptr;
  for (Decl* m : membersRead(def))
  {
    auto* f = m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor) ? static_cast<FunctionDecl*>(m) : nullptr;
    const Ty* first = f && f->templateParams.empty() && impl.isListConstructor(f, s) ? impl.declaredTypeOf(f->params[0], s.empty() ? nullptr : &s, 0)
                                                                                     : nullptr;
    const Ty* list = first ? types.unqualified(types.stripRef(first)) : nullptr;
    if (list && !list->args.empty() && !element)
      element = list->args[0];
  }
  if (!element)
    return;
  bool ambiguous = false;
  if (impl.chooseConstructor(t, argTypes, nullptr, nullptr, false, &ambiguous) || ambiguous)
    return; // (taken by a constructor of the values)
  // `Box<Strict> b = {5, 6};`: no constructor takes the values, the InitializerList's for want of each element's
  // conversion; that conversion is the error, as C++'s for an explicit Strict(int) (it was codegen's "a constructor
  // taking 2 arguments").
  for (size_t i = 0; i < argTypes.size(); ++i)
    checkExplicitCopy(argTypes[i], element, b->args[i]->token, b->args[i]);
}

auto GlobalScope::Impl::Walker::checkSwitchOnClass(SwitchStmt* w) -> void
{
  if (probing || !w || !w->cond || w->cond->kind == NodeKind::DeclStmt || uint8_t(w->cond->kind) < uint8_t(NodeKind::NameExpr))
    return;
  const Ty* ct = static_cast<Expr*>(w->cond)->ty;
  if (!ct || !ct->isKnown() || types.isDependent(ct) || Impl::mentionsUnknown(ct))
    return;
  const Ty* cls = types.unqualified(types.stripRef(ct));
  if (cls->kind != TyKind::Class || typedUnionOf(cls) || (cls->decl && (cls->decl->attributes & ATTR_Draft)))
    return; // (a typed union switches on its tag)
  Subst args;
  if (impl.chooseConversion(cls, nullptr, GlobalScope::ConversionKind::ToIntegral, false, nullptr, &args))
    return;
  // (codegen's rule, chooseConversion: it said "a switch on a class without a conversion ... yet", which now holds
  // this error: at the condition)
  std::string name = types.toString(cls, &symbols);
  reportExplicitError(w->cond->token, "a switch on " + name + " needs its conversion operator to an integer or an enum, and " + name + " has " +
                                          (explicitByDefaultOn() ? "none marked implicit (design.md \"Explicit by default\")" : "no implicit one") +
                                          ": switch on the value it converts to");
}

auto GlobalScope::Impl::Walker::checkExplicitListCopy(BraceInitExpr* b, const Ty* to) -> void
{
  checkAggregateList(to, b); // (`Target t = {source};`: an aggregate's members copy-initialised)
  // Explicit by default, a list of two or more values takes an unmarked constructor (`return {x, y};`,
  // `Color c = {1, 0, 0};`), and `{a}` an implicit one, as `= a` does (design.md "Explicit by default", rule 1);
  // `{}` any default one (rule 2); in template code too (reportExplicitError).
  if (explicitByDefaultOn() && b && b->args.size() >= 2)
  {
    checkUnmarkedListElements(b, to);
    return;
  }
  if (explicitByDefaultOn() && b && b->args.empty())
    return; // (`{}`: a default constructor's, never a conversion, rule 2)
  if (probing || !file || !b || !b->designators.empty() || !to || !to->isKnown() || types.isDependent(to) || Impl::mentionsUnknown(to))
    return;
  const Ty* t = types.unqualified(types.stripRef(to));
  if (t->kind != TyKind::Class || impl.isInitializerList(t))
    return; // (an aggregate has no constructor chosen below)
  std::vector<const Ty*> argTypes;
  for (Expr* a : b->args)
  {
    if (!a || !a->ty || !a->ty->isKnown() || types.isDependent(a->ty) || Impl::mentionsUnknown(a->ty) || a->kind == NodeKind::BraceInitExpr)
      return;
    argTypes.push_back(argumentType(a, a->ty, types));
  }
  if (argTypes.size() == 1 && types.unqualified(types.stripRef(argTypes[0])) == t)
    return; // a copy or move of an object of the class itself
  Subst s = impl.substFor(t);
  // [over.match.list]'s first phase: the InitializerList constructor the list chooses (chooseListConstructor) is the one
  // (`Vector<int> v = {9};`), not one taking the elements as its arguments.
  bool ambiguousList = false;
  if (listConstructorFor(t, b->args, b->token, nullptr, nullptr, nullptr, &ambiguousList) || ambiguousList)
    return;
  bool ambiguous = false;
  FunctionDecl* ctor = impl.chooseConstructor(t, argTypes, nullptr, nullptr, false, &ambiguous);
  if (!ctor || ambiguous || (ctor->explicitCondition && !ctor->templateParams.empty()) || !impl.isExplicit(ctor, s.empty() ? nullptr : &s))
    return;
  std::string name = types.toString(t, &symbols);
  if (explicitByDefaultOn() && !(ctor->flags & DF_Explicit))
    reportExplicitError(b->token, "copy-list-initialising " + name + " by its constructor, which converts only when marked implicit (design.md "
                                  "\"Explicit by default\"): " + name + "(...) takes it");
  else
    reportExplicitError(b->token, "copy-list-initialising " + name + " by its explicit constructor, which only a direct-initialisation takes (" + name + "{...})");
}

auto GlobalScope::Impl::Walker::surelyNotConstant(const Expr* e, int depth) -> bool
{
  if (!e || depth > 16)
    return false;
  switch (e->kind)
  {
    case NodeKind::NameExpr:
    {
      Decl* d = static_cast<const NameExpr*>(e)->resolved;
      if (!d)
        return false;
      if (d->kind == NodeKind::ParamDecl)
        return true;
      if (d->kind == NodeKind::VariableDecl && !(d->flags & (DF_Constexpr | DF_Typedef)))
      {
        const Ty* t = impl.declaredTypeOf(d, activeSubst, 0);
        return t && t->isKnown() && !t->isReference() && !Impl::isConstObject(t);
      }
      return false;
    }
    case NodeKind::MemberExpr:
    {
      Decl* d = static_cast<const MemberExpr*>(e)->resolved;
      return d && d->kind == NodeKind::VariableDecl && !(d->flags & (DF_Static | DF_Constexpr | DF_Typedef));
    }
    case NodeKind::CallExpr:
    {
      const Expr* callee = static_cast<const CallExpr*>(e)->callee;
      Decl* d = callee && callee->kind == NodeKind::NameExpr ? static_cast<const NameExpr*>(callee)->resolved
                : callee && callee->kind == NodeKind::MemberExpr ? static_cast<const MemberExpr*>(callee)->resolved
                : nullptr;
      return d && d->kind == NodeKind::FunctionDecl && !(d->flags & (DF_Constexpr | DF_Consteval));
    }
    case NodeKind::ParenExpr: return surelyNotConstant(static_cast<const ParenExpr*>(e)->inner, depth + 1);
    case NodeKind::UnaryExpr: return surelyNotConstant(static_cast<const UnaryExpr*>(e)->operand, depth + 1);
    case NodeKind::BinaryExpr:
      return surelyNotConstant(static_cast<const BinaryExpr*>(e)->lhs, depth + 1) || surelyNotConstant(static_cast<const BinaryExpr*>(e)->rhs, depth + 1);
    case NodeKind::CastExpr: return surelyNotConstant(static_cast<const CastExpr*>(e)->operand, depth + 1);
    case NodeKind::NamedCastExpr: return surelyNotConstant(static_cast<const NamedCastExpr*>(e)->operand, depth + 1);
    case NodeKind::IndexExpr: return surelyNotConstant(static_cast<const IndexExpr*>(e)->base, depth + 1);
    default: return false;
  }
}

auto GlobalScope::Impl::Walker::narrows(Expr* e, const Ty* from, const Ty* to, std::string& why, bool notConstant) -> bool
{
  const Ty* f = from ? types.unqualified(types.stripRef(from)) : nullptr;
  const Ty* t = to ? types.unqualified(types.stripRef(to)) : nullptr;
  if (!e || !f || !t || !f->isKnown() || !t->isKnown() || types.isDependent(f) || types.isDependent(t) || Impl::mentionsUnknown(f) ||
      Impl::mentionsUnknown(t))
    return false;
  if (f->kind == TyKind::Enum)
  {
    if (!f->decl || static_cast<EnumDecl*>(f->decl)->isClass)
      return false; // (a scoped enumeration converts to no integer: another check's)
    const Ty* u = impl.declaredUnderlying(f);
    f = u && u->isKnown() && u->kind != TyKind::Enum ? types.unqualified(u) : types.intType(32);
  }
  std::string target = types.toString(t, &impl.symbols);
  if (t->kind == TyKind::Enum)
  {
    // An enumeration with a fixed underlying type U from a list's one value converts it to U, a narrowing conversion
    // refused as one to U ([dcl.init.list] 3.8, C++17): `Feature{300}` of an `enum class Feature : u8` (until 2026-12-01
    // built, 44). One without a fixed type takes no other type's value: code generation's error.
    Decl* def = t->decl;
    if (def && !def->ownScope)
    {
      Entry entry{def, nullptr};
      if (Scope* s = impl.scopeOfEntry(entry, 0))
        def = s->owner;
    }
    auto* d = def && def->kind == NodeKind::EnumDecl ? static_cast<EnumDecl*>(def) : nullptr;
    const Ty* u = !d ? nullptr : d->underlying ? impl.declaredUnderlying(t) : d->isClass ? types.intType(32) : nullptr;
    if (!u || !u->isKnown() || u->kind == TyKind::Enum)
      return false;
    t = types.unqualified(u);
    target += " (" + types.toString(t, &impl.symbols) + ")";
  }
  auto integral = [](const Ty* x) { return x->kind == TyKind::Int || x->kind == TyKind::Char || x->kind == TyKind::Bool; };
  std::string source = types.toString(f, &impl.symbols);
  if ((f->kind == TyKind::Pointer || f->kind == TyKind::MemberPointer) && t->kind == TyKind::Bool)
  {
    why = source + " to bool";
    return true;
  }
  if (f->kind == TyKind::Float && integral(t))
  {
    why = source + " to " + target;
    return true;
  }
  // Whether integer type t holds every value of integer type f.
  auto holdsAll = [&](const Ty* x, const Ty* of) {
    if (of->kind == TyKind::Bool)
      return true;
    if (x->kind == TyKind::Bool)
      return false;
    if (of->isUnsigned == x->isUnsigned)
      return x->bits >= of->bits;
    return of->isUnsigned && x->bits > of->bits;
  };
  bool floatNarrower = f->kind == TyKind::Float && t->kind == TyKind::Float && t->bits < f->bits;
  bool intToFloat = integral(f) && t->kind == TyKind::Float;
  bool intToInt = integral(f) && integral(t) && !holdsAll(t, f);
  if (!floatNarrower && !intToFloat && !intToInt)
    return false;
  // The exception: a constant the target holds.
  std::string savedWhy = Impl::constWhy();
  std::optional<ConstValue> v = probesSharedNodes() || notConstant ? std::nullopt : impl.constValue(e, ctx());
  Impl::constWhy() = savedWhy;
  if (!v || !v->isScalar())
  {
    if (!notConstant && !surelyNotConstant(e))
      return false;
    why = source + ", which is no constant, to " + target;
    return true;
  }
  bool fits = true;
  std::string shown;
  if (v->isFloat())
  {
    double x = v->f;
    shown = std::to_string(x);
    if (t->kind == TyKind::Float && t->bits == 32)
      fits = std::isnan(x) || std::isinf(x) || std::fabs(x) <= double(std::numeric_limits<float>::max());
  }
  else
  {
    // The integer as its type has it: a 64-bit unsigned one's bits are its value.
    bool big = f->isUnsigned && f->bits == 64 && v->i < 0;
    uint64_t u = uint64_t(v->i);
    shown = big ? std::to_string(u) : std::to_string(v->i);
    if (t->kind == TyKind::Float)
    {
      double asFloat = t->bits == 32 ? double(float(big ? double(u) : double(v->i))) : (big ? double(u) : double(v->i));
      fits = big ? asFloat < 18446744073709551616.0 && uint64_t(asFloat) == u : asFloat >= -9223372036854775808.0 && asFloat < 9223372036854775808.0 && int64_t(asFloat) == v->i;
    }
    else if (t->kind == TyKind::Bool)
      fits = !big && (v->i == 0 || v->i == 1);
    else if (t->isUnsigned)
      fits = big ? t->bits == 64 : v->i >= 0 && (t->bits >= 64 || uint64_t(v->i) < (uint64_t(1) << t->bits));
    else
      fits = !big && (t->bits >= 64 || (v->i >= -(int64_t(1) << (t->bits - 1)) && v->i < (int64_t(1) << (t->bits - 1))));
  }
  if (fits)
    return false;
  why = shown + " (" + source + ") to " + target + ", which cannot hold it";
  return true;
}

auto GlobalScope::Impl::Walker::checkEnumeratorFits(EnumDecl* e, EnumeratorDecl* en, EnumCount& count) -> void
{
  // (until 2026-12-08 the value was wrapped to the type: `enum Quad : char { INIT = 1 << 7 }` built INIT as -128, kpp's
  // char being signed, where Blender's C++ has 128 with -funsigned-char; `enum class Small : u8 { {Big = 300} }` as 44)
  bool first = count.first;
  count.first = false;
  if (probing || probesSharedNodes() || !file || (!e->underlying && !e->isClass))
  {
    count.known = false;
    return;
  }
  // (a class template's own enumeration, of a dependent type `Table<V>::Index`, is checked in each instance,
  // checkInstanceEnumerators: this walk reports nothing of a generic template, reportCheck)
  const Ty* enumType = impl.enumTypeIn(e, activeSubst);
  const Ty* u = !enumType ? nullptr : e->underlying ? impl.declaredUnderlying(enumType) : types.intType(32);
  u = u && u->isKnown() && !types.isDependent(u) ? types.unqualified(u) : nullptr;
  std::string enumName = enumType ? types.toString(enumType, &impl.symbols) : std::string();
  if (enumType && types.isDependent(enumType))
    enumType = u;
  if (!u || !(u->kind == TyKind::Int || u->kind == TyKind::Char || u->kind == TyKind::Bool))
  {
    count.known = false;
    return;
  }
  std::string name = impl.debugName(en->name);
  // An enumeration template's own walk (`template<class Tag> enum class Named : u8`) says what depends on no argument
  // itself: the generic walk reports nothing (reportCheck), and no instance's walk comes to its enumerators.
  auto report = [&](uint32_t token, const std::string& message)
  {
    if (!e->templateParams.empty() && !activeSubst && !file->isImported)
      impl.reportCheckerError(file, token, message);
    else
      reportCheck(token, message);
  };
  if (Expr* v = en->value)
  {
    count.known = false;
    if (!v->ty || !v->ty->isKnown() || types.isDependent(v->ty) || Impl::mentionsUnknown(v->ty))
      return;
    std::string why;
    if (narrows(v, v->ty, enumType, why))
    {
      // (to a dependent enumeration's underlying type u: named as an enumeration's, `Named<Tag> (uint8)`)
      std::string to = " to " + types.toString(u, &impl.symbols);
      if (size_t at = why.find(to); enumType == u && !enumName.empty() && at != std::string::npos)
        why.replace(at, to.size(), " to " + enumName + " (" + types.toString(u, &impl.symbols) + ")");
      report(v->token, "the enumerator " + name + "'s value narrows " + why + " ([dcl.enum] 5): C++ refuses it, a cast says it is meant");
      return;
    }
    std::string savedWhy = Impl::constWhy();
    std::optional<ConstValue> c = impl.constValue(v, ctx());
    Impl::constWhy() = savedWhy;
    if (!c || c->kind != ConstValue::Kind::Int)
      return;
    count.known = true;
    count.before = c->i;
    return;
  }
  if (first)
  {
    count.known = true;
    count.before = 0;
    return;
  }
  if (!count.known)
    return;
  // One more than the one before, which the type held: past it only where that was the type's greatest value.
  std::string shown;
  if (Impl::enumeratorPastType(u, count.before, shown))
  {
    count.known = false;
    report(en->token, "the enumerator " + name + ", one more than the one before, is " + shown + ", which " + enumName + "'s underlying type " +
                          types.toString(u, &impl.symbols) + " cannot hold ([dcl.enum] 5): C++ refuses it");
    return;
  }
  ++count.before;
}

auto GlobalScope::Impl::Walker::checkListNarrowing(Span<Expr*> elements, const Ty* to, int depth) -> void
{
  if (probing || !file || depth > 8 || !to || !to->isKnown() || types.isDependent(to) || Impl::mentionsUnknown(to))
    return;
  const Ty* t = types.unqualified(types.stripRef(to));
  // One element initializing what: a nested list the same way, an expression checked.
  auto element = [&](Expr* e, const Ty* target) {
    if (!e || !target)
      return;
    if (e->kind == NodeKind::BraceInitExpr)
    {
      if (static_cast<BraceInitExpr*>(e)->designators.empty() && !static_cast<BraceInitExpr*>(e)->text)
        checkListNarrowing(static_cast<BraceInitExpr*>(e)->args, target, depth + 1);
      return;
    }
    if (!e->ty || !e->ty->isKnown() || e->ty->kind == TyKind::Pack || types.isDependent(e->ty) || Impl::mentionsUnknown(e->ty))
      return;
    std::string why;
    // A class object converting to a scalar target: the conversion function's result narrowed after it, a function
    // that is not constexpr giving no constant (`int&& x = {a};` with `operator unsigned()`, clang's error; until
    // 2026-11-08 built). Where a copy-list-initialization and a direct-list-initialization would take different
    // functions (an explicit one to the target beside an implicit one), not told here: no check.
    const Ty* given = types.unqualified(types.stripRef(e->ty));
    const Ty* scalarTarget = types.unqualified(types.stripRef(target));
    if (given->kind == TyKind::Class && (scalarTarget->isArithmetic() || scalarTarget->kind == TyKind::Enum))
    {
      const Ty* object = impl.conversionObject(argumentType(e, e->ty, types));
      Subst opArgs, directArgs;
      FunctionDecl* op = impl.chooseConversion(object, scalarTarget, GlobalScope::ConversionKind::ToType, false, nullptr, &opArgs, false);
      FunctionDecl* direct = impl.chooseConversion(object, scalarTarget, GlobalScope::ConversionKind::ToType, true, nullptr, &directArgs, true);
      if (op != direct)
        op = op ? nullptr : direct; // (only an explicit one: what a direct-list-initialization takes, a copy's error is another check's)
      if (op == direct && !op)
        return;
      if (op == direct)
        opArgs = directArgs;
      const Ty* fnTy = op ? impl.declaredTypeOf(op, opArgs.empty() ? nullptr : &opArgs, 0) : nullptr;
      const Ty* result = fnTy && fnTy->kind == TyKind::Function && fnTy->inner ? fnTy->inner : nullptr;
      if (result && !op->templateParams.empty())
        result = impl.substitute(result, opArgs);
      if (result && !(op->flags & DF_Constexpr) && narrows(e, result, target, why, true))
        reportCheck(e->token, "a brace initialization narrows " + why + " ([dcl.init.list] 7), after " + types.toString(given, &impl.symbols) +
                                  "'s conversion function: C++ refuses it, a cast says it is meant");
      return;
    }
    if (narrows(e, e->ty, target, why))
      reportCheck(e->token, "a brace initialization narrows " + why + " ([dcl.init.list] 7): C++ refuses it, a cast says it is meant");
  };
  // Whether an element that is no list initializes a whole element of type target (else brace
  // elision spreads it over target's parts: the targets are not told here).
  auto whole = [&](Expr* e, const Ty* target) {
    const Ty* u = types.unqualified(types.stripRef(target));
    if (!e || e->kind == NodeKind::BraceInitExpr || (u->kind != TyKind::Class && u->kind != TyKind::Array))
      return true;
    const Ty* given = e->ty ? types.unqualified(types.stripRef(e->ty)) : nullptr;
    return given && (given == u || (given->kind == TyKind::Class && u->kind == TyKind::Class && impl.isBaseClass(u, given)));
  };
  if (t->isArithmetic() || t->kind == TyKind::Enum || t->kind == TyKind::Pointer)
  {
    if (elements.size() == 1)
      element(elements[0], t);
    return;
  }
  if (t->kind == TyKind::Array && t->inner)
  {
    for (Expr* e : elements)
      if (!whole(e, t->inner))
        return;
    for (Expr* e : elements)
      element(e, t->inner);
    return;
  }
  if (t->kind == TyKind::Vector && t->inner)
  {
    // An SSE vector's lanes in order, the rest zero (clang's vector literal; the code generator's vectorFromList):
    // each value narrowed to the lane's type is refused as an element's, and more values than lanes are an error,
    // as clang's "excess elements in vector initializer" (MSVC's `__m128i{16 chars}` fills its union's bytes:
    // kpp's __m128i has 4 lanes of int32). One value of a vector or a class (converting to one) is that vector.
    if (elements.size() == 1 && elements[0] && elements[0]->kind != NodeKind::BraceInitExpr && elements[0]->ty && elements[0]->ty->isKnown())
      if (const Ty* given = types.unqualified(types.stripRef(elements[0]->ty)); given->kind == TyKind::Vector || given->kind == TyKind::Class)
        return;
    if (elements.size() > t->count)
    {
      if (Expr* excess = elements[t->count])
        reportCheck(excess->token, "a brace list of " + std::to_string(elements.size()) + " values for " + types.toString(t, &impl.symbols) +
                                       ", which has " + std::to_string(t->count) + " lanes of " + types.toString(t->inner, &impl.symbols));
      return;
    }
    for (Expr* e : elements)
      element(e, t->inner);
    return;
  }
  if (t->kind != TyKind::Class || t->isBraceList() || Impl::lambdaOf(t))
    return;
  if (impl.isInitializerList(t))
  {
    if (!t->args.empty())
      for (Expr* e : elements)
        element(e, t->args[0]);
    return;
  }
  ClassDecl* def = impl.classDefinition(t);
  if (!def || def->isTypedUnion || (def->attributes & ATTR_Draft))
    return;
  Subst s = impl.substFor(t);
  const Subst* sp = s.pairs.empty() ? nullptr : &s;
  bool constructors = false;
  for (Decl* m : membersRead(def))
    constructors = constructors || (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor));
  if (!constructors)
  {
    // An aggregate: its members in order (one with bases: its bases first, not told here).
    if (!def->bases.empty())
      return;
    std::vector<const Ty*> members;
    for (Decl* m : membersRead(def))
      if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)) && !static_cast<VariableDecl*>(m)->name.empty())
        members.push_back(impl.declaredTypeOf(m, sp, 0));
    if (elements.size() > members.size())
      return;
    for (size_t i = 0; i < elements.size(); ++i)
      if (!members[i] || !whole(elements[i], members[i]))
        return;
    for (size_t i = 0; i < elements.size(); ++i)
      element(elements[i], members[i]);
    return;
  }
  // A class with constructors: its InitializerList constructor when the elements convert to its
  // element type ([over.match.list] 1), else the constructor chosen for the elements as arguments.
  std::vector<const Ty*> argTypes;
  for (Expr* a : elements)
  {
    if (!a || a->kind == NodeKind::BraceInitExpr || !a->ty || !a->ty->isKnown() || types.isDependent(a->ty) || Impl::mentionsUnknown(a->ty) ||
        a->ty->kind == TyKind::Pack)
      return;
    argTypes.push_back(argumentType(a, a->ty, types));
  }
  if (argTypes.size() == 1 && types.unqualified(types.stripRef(argTypes[0])) == t)
    return; // a copy or a move
  const Ty* listElement = nullptr;
  bool ambiguousList = false;
  if (listConstructorFor(t, elements, elements.empty() ? 0 : elements[0]->token, nullptr, &listElement, nullptr, &ambiguousList) || ambiguousList)
  {
    if (listElement)
      for (Expr* e : elements)
        element(e, listElement);
    return;
  }
  bool ambiguous = false;
  FunctionDecl* ctor = impl.chooseConstructor(t, argTypes, nullptr, nullptr, false, &ambiguous);
  if (!ctor || ambiguous || !ctor->templateParams.empty())
    return;
  for (size_t i = 0; i < elements.size() && i < ctor->params.size(); ++i)
    if (auto* p = static_cast<ParamDecl*>(ctor->params[i]); p && !p->isPack)
      element(elements[i], impl.declaredTypeOf(p, sp, 0));
}

namespace
{
  // The token closing the bracket opened at token (a `{`, `(` or `<` of a template argument list), or UINT32_MAX.
  uint32_t closingToken(const ParsedFile* file, uint32_t token)
  {
    if (!file || !file->tokens || token >= file->tokens->size())
      return UINT32_MAX;
    const std::vector<Token>& t = *file->tokens;
    bool angle = t[token].is(P::Less);
    int depth = 0, inner = 0; // (inner: parentheses and brackets, inside which a `>` closes no argument list)
    for (uint32_t i = token; i < t.size() && i < token + 65536; ++i)
    {
      if (t[i].is(P::LBrace) || t[i].is(P::LParen) || t[i].is(P::LBracket))
        angle && i != token ? ++inner : ++depth;
      else if (t[i].is(P::RBrace) || t[i].is(P::RParen) || t[i].is(P::RBracket))
        angle ? --inner : --depth;
      else if (angle && inner == 0 && t[i].is(P::Less))
        ++depth;
      else if (angle && inner == 0 && (t[i].is(P::Greater) || t[i].is(P::Shr)))
        depth -= t[i].is(P::Shr) ? 2 : 1;
      if (depth <= 0 && inner <= 0)
        return depth == 0 && inner == 0 ? i : UINT32_MAX;
      if (inner < 0 || (angle && t[i].is(P::Semi)))
        return UINT32_MAX;
    }
    return UINT32_MAX;
  }

  // The last token of the qualified name at token (`::geometry::Vector2<i32>`), or UINT32_MAX.
  uint32_t qualifiedNameEnd(const ParsedFile* file, uint32_t token)
  {
    if (!file || !file->tokens)
      return UINT32_MAX;
    const std::vector<Token>& t = *file->tokens;
    uint32_t i = token, last = UINT32_MAX;
    if (i < t.size() && t[i].is(P::ColonColon))
      ++i;
    while (i < t.size() && t[i].getKind() == TokenKind::Identifier)
    {
      last = i++;
      if (i < t.size() && t[i].is(P::Less))
      {
        last = closingToken(file, i);
        if (last == UINT32_MAX)
          return UINT32_MAX;
        i = last + 1;
      }
      if (i + 1 < t.size() && t[i].is(P::ColonColon))
        ++i;
      else
        break;
    }
    return last;
  }
}

auto GlobalScope::Impl::Walker::reportExplicitError(uint32_t token, const std::string& message) -> void
{
  if (!explicitByDefaultOn())
    return reportHere(token, message);
  if (!file || file->isImported || probing)
    return;
  if (activeSubst)
    reportInInstance(token, message);
  else
    impl.reportCheckerError(file, token, message);
}

auto GlobalScope::Impl::Walker::checkEnumConstructor(FunctionDecl* f) -> void
{
  // (once, at the declaration as written)
  if (!f || !(f->flags & DF_Constructor) || probing || activeSubst || retypingElements || !file || file->isImported)
    return;
  Decl* owner = impl.owningClassOf(f);
  if (!owner || owner->kind != NodeKind::EnumDecl || static_cast<EnumDecl*>(owner)->name.empty())
    return;
  if (!f->ctorInits.empty())
    impl.reportCheckerError(file, f->token, "an enum's constructor has no members to initialize: it assigns `this` in its body");
  if (!f->templateParams.empty() || f->params.empty() || !impl.takesArgumentCount(f, 1))
    return;
  const Ty* p = impl.declaredTypeOf(f->params[0], nullptr, 0);
  const Ty* u = p && p->isKnown() && !types.isDependent(p) ? types.unqualified(types.stripRef(p)) : nullptr;
  if (!u || !(u->isArithmetic() || u->kind == TyKind::Enum))
    return;
  std::string name(symbols.name(static_cast<EnumDecl*>(owner)->name.last().symbol));
  impl.reportCheckerError(file, f->token, "this constructor of " + name + " takes one " + types.toString(u, &symbols) + ", which it is never called with: " +
                                              name + "(x) of a number or an enumeration value is its conversion");
}

auto GlobalScope::Impl::Walker::checkConversionMark(FunctionDecl* f) -> void
{
  // (once, at the declaration that has the word: its walk as written, not an instance's)
  if (!explicitByDefaultOn() || probing || activeSubst || retypingElements || !file || file->isImported || !file->tokens || !f ||
      f->conversionMark == UINT32_MAX || f->conversionMark >= file->tokens->size() || !(f->flags & DF_Explicit) || (f->flags & DF_Implicit) ||
      !(f->flags & (DF_Constructor | DF_Conversion)) || !(*file->tokens)[f->conversionMark].is(Kw::explicit_))
    return;
  const std::string what = (f->flags & DF_Constructor) ? "constructors" : "conversion operators";
  const std::string rule = " (design.md \"Explicit by default\")";
  uint32_t at = f->conversionMark;
  if (!f->explicitCondition)
  {
    impl.reportCheckerError(file, at, what + " are explicit by default: remove `explicit`" + rule);
    return;
  }
  // `explicit(cond)` is `implicit(!cond)`: the condition turned round, as plainly as its form allows.
  uint32_t close = at + 1 < file->tokens->size() && (*file->tokens)[at + 1].is(P::LParen) ? closingToken(file, at + 1) : UINT32_MAX;
  std::string old = close != UINT32_MAX && close > at + 2 ? Impl::spelledTokens(file, at, close) : std::string();
  const std::string head = what + " are explicit by default, and implicit(condition) says when one converts";
  if (old.empty() || old.find('\n') != std::string::npos || old.find('`') != std::string::npos)
  {
    impl.reportCheckerError(file, at, head + ": write implicit with the condition turned round, not explicit(condition)" + rule);
    return;
  }
  uint32_t first = at + 2, last = close - 1;
  Expr* c = f->explicitCondition;
  if (c->kind == NodeKind::LiteralExpr && (static_cast<LiteralExpr*>(c)->keyword == Kw::true_ || static_cast<LiteralExpr*>(c)->keyword == Kw::false_))
  {
    if (static_cast<LiteralExpr*>(c)->keyword == Kw::true_)
      impl.reportCheckerError(file, at, what + " are explicit by default: remove `" + old + "`" + rule);
    else
      impl.reportCheckerError(file, at, head + ": write `implicit`, not `" + old + "`" + rule);
    return;
  }
  std::string turned;
  if (c->kind == NodeKind::UnaryExpr && P(static_cast<UnaryExpr*>(c)->op) == P::Bang && !static_cast<UnaryExpr*>(c)->postfix && first < last)
  {
    // `explicit(!isConvertible<U, T>)`: implicit(isConvertible<U, T>); `explicit(!(a && b))`: implicit(a && b)
    uint32_t from = first + 1, to = last;
    if ((*file->tokens)[from].is(P::LParen) && closingToken(file, from) == to && from + 1 < to)
    {
      ++from;
      --to;
    }
    turned = Impl::spelledTokens(file, from, to);
  }
  else if (c->kind == NodeKind::BinaryExpr && P(static_cast<BinaryExpr*>(c)->op) == P::OrOr)
  {
    // `explicit(!a || !b)`: implicit(a && b), when every operand of the `||`s is a negation (each spans from
    // its `!` to the next operator, whose token the expression records).
    std::vector<Expr*> leaves;
    std::vector<uint32_t> operators;
    std::function<void(Expr*)> flatten = [&](Expr* e)
    {
      if (e && e->kind == NodeKind::BinaryExpr && P(static_cast<BinaryExpr*>(e)->op) == P::OrOr)
      {
        flatten(static_cast<BinaryExpr*>(e)->lhs);
        operators.push_back(e->token);
        flatten(static_cast<BinaryExpr*>(e)->rhs);
      }
      else
        leaves.push_back(e);
    };
    flatten(c);
    bool negations = leaves.size() == operators.size() + 1;
    for (size_t k = 0; k < leaves.size() && negations; ++k)
    {
      uint32_t from = k == 0 ? first : operators[k - 1] + 1, to = k + 1 == leaves.size() ? last : operators[k] - 1;
      Expr* leaf = leaves[k];
      negations = leaf && leaf->kind == NodeKind::UnaryExpr && P(static_cast<UnaryExpr*>(leaf)->op) == P::Bang && !static_cast<UnaryExpr*>(leaf)->postfix &&
                  leaf->token == from && from < to;
      if (negations)
        turned += (k ? " && " : "") + Impl::spelledTokens(file, from + 1, to);
    }
    if (!negations)
      turned = "!(" + Impl::spelledTokens(file, first, last) + ")";
  }
  else if (c->kind == NodeKind::NameExpr || c->kind == NodeKind::CallExpr || c->kind == NodeKind::MemberExpr || c->kind == NodeKind::ParenExpr)
    turned = "!" + Impl::spelledTokens(file, first, last);
  else
    turned = "!(" + Impl::spelledTokens(file, first, last) + ")";
  impl.reportCheckerError(file, at, head + ": write `implicit(" + turned + ")`, not `" + old + "`" + rule);
}

auto GlobalScope::Impl::Walker::bracedArgumentNamesNoType(BraceInitExpr* b, const Ty* to) -> bool
{
  // A function argument's outermost braces name their type, whatever they reach: a constructor, an aggregate, `{}`
  // (design.md "Explicit by default", rule 1). Not for a parameter that is an InitializerList itself (`max({a, b, c})`)
  // nor for a container's list (bracesBuildAContainer), nor inside braces, whose nested braces never name one.
  if (!b || b->text || !to)
    return false; // (the checker's own list of `out << a << b`: no braces written)
  const Ty* t = types.unqualified(types.stripRef(to));
  if (!t || !t->isKnown() || Impl::mentionsUnknown(t) || types.isDependent(t) || t->kind == TyKind::Param || t->kind == TyKind::Pack ||
      t->kind == TyKind::DependentMember)
    return false; // (a template parameter is deduced from no list: another error; or each instance says)
  return !impl.isInitializerList(t) && !bracesBuildAContainer(b, t);
}

auto GlobalScope::Impl::Walker::bracesBuildAContainer(BraceInitExpr* b, const Ty* t) -> bool
{
  // A list given where a list is wanted (kovarex, 2026-12-05): braces that build the parameter's class through its
  // InitializerList constructor marked `implicit` (every std container's, Span's, the game's SmallVector's) stay
  // unnamed: `fill({1, 2, 3})`, `fill({})`, `lookup({{"a", 1}})`. Only through that constructor: braces whose elements
  // do not fit it (`{3, "x"}` of a Vector<String>, C++'s Vector(3, "x")) and a class whose constructor has no mark
  // name their type.
  if (t->kind != TyKind::Class || !b->designators.empty())
    return false;
  bool ambiguous = false;
  const Ty* inheritedFrom = nullptr;
  FunctionDecl* ctor = listConstructorFor(t, b->args, b->token, nullptr, nullptr, &inheritedFrom, &ambiguous);
  if (!ctor || ambiguous)
    return false;
  Subst s = impl.substFor(inheritedFrom ? inheritedFrom : t);
  return !impl.isExplicit(ctor, s.empty() ? nullptr : &s);
}

auto GlobalScope::Impl::Walker::scopePath(Decl* d) -> std::optional<std::string>
{
  std::string path;
  for (; d; d = d->parent)
    if (d->kind == NodeKind::NamespaceDecl)
    {
      if (static_cast<NamespaceDecl*>(d)->name != UINT32_MAX) // (an unnamed namespace's names are its file's)
        path = TypeTable::namespaceName(d, symbols) + "::" + path;
    }
    else if (d->kind == NodeKind::ClassDecl && d->templateParams.empty() && !d->isTemplate && !(d->flags & DF_Specialization))
    {
      const QualifiedName& n = static_cast<ClassDecl*>(d)->name;
      if (n.empty() || n.last().symbol == UINT32_MAX)
        return std::nullopt; // (an unnamed class)
      path = std::string(symbols.name(n.last().symbol)) + "::" + path;
    }
    else if (d->kind == NodeKind::FunctionDecl)
    {
      // A function's local class: its bare name where the walk is in that function's body (a lambda's in it too), as
      // the name is visible there (`v.push_back(UpgradeCount{...})` of a local struct); outside, nothing names it.
      for (Decl* f = bodyOf; f; f = f->parent)
        if (f == d)
          return path;
      return std::nullopt;
    }
    else
      return std::nullopt; // (a class template's member needs its arguments)
  return path;
}

auto GlobalScope::Impl::Walker::kppSpelling(const Ty* t, int depth) -> std::string
{
  if (!t || depth > 8 || !t->isKnown() || types.isDependent(t) || Impl::mentionsUnknown(t))
    return {};
  std::string cv = std::string(t->isConst ? "const " : "") + (t->isVolatile ? "volatile " : "");
  switch (t->kind)
  {
    case TyKind::Void: return cv + "void";
    case TyKind::Bool: return cv + "bool";
    case TyKind::Char: return cv + (t->isWchar() ? "wchar_t" : t->bits == 8 ? (t->isUnsigned ? "char8_t" : "char") : t->bits == 16 ? "char16_t" : "char32_t");
    case TyKind::Int:
      if (t->isLong())
        return cv + (t->isUnsigned ? "unsigned long" : "long");
      return cv + (t->isUnsigned ? "u" : "i") + std::to_string(t->bits);
    case TyKind::Float: return cv + (t->bits == 32 ? "f32" : "f64");
    case TyKind::Pointer:
    {
      std::string inner = kppSpelling(t->inner, depth + 1);
      return inner.empty() ? std::string() : inner + "*" + (t->isConst ? " const" : "");
    }
    case TyKind::Class:
    case TyKind::Enum:
    {
      std::string s = kppDeclSpelling(t->decl, std::vector<const Ty*>(t->args.begin(), t->args.end()), depth);
      return s.empty() ? std::string() : cv + s;
    }
    case TyKind::MemberPointer:
    {
      // (a data member's pointer, `ControlInput ControlSettings::*`: the game's SmallVector of them, given braces)
      if (!t->inner || t->inner->kind == TyKind::Function || t->args.empty())
        return {};
      std::string member = kppSpelling(t->inner, depth + 1), cls = kppSpelling(t->args[0], depth + 1);
      return member.empty() || cls.empty() ? std::string() : member + " " + cls + "::*" + (t->isConst ? " const" : "");
    }
    default:
      return {}; // (a function, an array, a member function's pointer, a closure: no name to write before braces)
  }
}

auto GlobalScope::Impl::Walker::kppDeclSpelling(Decl* d, const std::vector<const Ty*>& args, int depth) -> std::string
{
  if (!d || depth > 8 || (d->kind != NodeKind::ClassDecl && d->kind != NodeKind::EnumDecl))
    return {};
  const QualifiedName& n = d->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(d)->name : static_cast<EnumDecl*>(d)->name;
  if (n.empty() || n.last().symbol == UINT32_MAX || (d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->lambda))
    return {};
  if (d->flags & DF_Specialization)
  {
    // A full specialization (`template<> struct Order<void>`, std::Less<void>) by its template and the arguments it
    // writes, found as the checker matches it (matchSpecialization); a partial one's arguments are its own parameters',
    // not the name's (`Describe<T*>`'s T).
    auto* c = static_cast<ClassDecl*>(d);
    if (d->kind != NodeKind::ClassDecl || !d->templateParams.empty() || !args.empty() || c->name.parts.size() != 1)
      return {};
    Scope* scope = impl.lexicalScopeOf(c);
    const std::vector<Entry>* entries = scope ? scope->find(n.last().symbol) : nullptr;
    Decl* primary = entries ? Impl::primaryOf(*entries) : nullptr;
    if (!primary || primary == d || (primary->flags & DF_Specialization))
      return {};
    TypeContext sctx{scope, nullptr, nullptr, c->file ? c->file->tokens : nullptr, c->file ? c->file->text : std::string_view()};
    std::vector<const Ty*> written;
    for (size_t i = 0; i < n.last().templateArgs.size(); ++i)
      written.push_back(impl.templateArgument(n.last().templateArgs[i], Impl::parameterFor(primary, i), sctx, 0));
    return kppDeclSpelling(primary, written, depth + 1);
  }
  // The arguments of the class templates around d first (effectiveParams), then d's own: `Timer<T>::Trigger` has its
  // Timer's, `Timer<T>::Box<U>` Timer's and its own (ClassDecl::instanceParams).
  size_t own = 0;
  bool inTemplate = false;
  if (d->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(d)->instanceParams.empty())
  {
    own = Impl::enclosingParamCount(d);
    inTemplate = true;
  }
  else if (d->templateParams.empty() && !Impl::effectiveParams(d).empty())
  {
    own = args.size();
    inTemplate = true;
  }
  if (own > args.size())
    return {};
  // As many of its own as it has parameters, or fewer where the rest have defaults (a full specialization's written
  // ones); a pack, its last, takes any number.
  size_t count = args.size() - own, params = d->templateParams.size();
  for (size_t i = 0; i < params; ++i)
    if (d->templateParams[i]->kind != NodeKind::TemplateParamDecl ||
        (static_cast<TemplateParamDecl*>(d->templateParams[i])->isPack && i + 1 != params))
      return {};
  bool pack = params && static_cast<TemplateParamDecl*>(d->templateParams[params - 1])->isPack;
  if (pack ? count + 1 < params : count > params || (count < params && !impl.templateDefaultHolder(d, count)))
    return {};
  std::string s;
  if (inTemplate)
  {
    // (a pack of the templates around it: its elements are among the arguments, which no count splits)
    Decl* parent = d->parent;
    if (!parent || parent->kind != NodeKind::ClassDecl)
      return {};
    for (Decl* p : Impl::effectiveParams(parent))
      if (p->kind != NodeKind::TemplateParamDecl || static_cast<TemplateParamDecl*>(p)->isPack)
        return {};
    s = kppDeclSpelling(parent, std::vector<const Ty*>(args.begin(), args.begin() + own), depth + 1);
    if (s.empty())
      return {};
    s += "::";
  }
  else if (d->parent && d->parent->kind == NodeKind::ClassDecl)
  {
    // (a class of no template around it, or a full specialization: `Order<void>::Inner`)
    s = kppDeclSpelling(d->parent, {}, depth + 1);
    if (s.empty())
      return {};
    s += "::";
  }
  else if (std::optional<std::string> path = scopePath(d->parent))
    s = *path;
  else
    return {};
  s += symbols.name(n.last().symbol);
  // The last arguments that the template's defaults give are left to them, as C++ writes `std::span<int>` and clang prints
  // it: `std::Span<i32>{}`, where until 2026-12-04 the fix was `std::Span<i32, -1>{}`, dynamicExtent's usize(-1) written
  // as a signed number, which the usize parameter refuses as narrowing since 7bfdbe33 (OpenTTD's 9 calls given `{}` for a
  // std::span). With every argument left so, the list stays, empty, as C++ wants it (`Order<>`, `std::Less<>`).
  if (count == 0)
    return s;
  size_t end = args.size();
  if (!inTemplate && !pack && d->kind == NodeKind::ClassDecl)
    for (size_t k = own; k < end; ++k)
    {
      std::vector<const Ty*> given(args.begin() + own, args.begin() + k);
      impl.appendDefaultPatterns(d, given, depth + 1);
      if (given.size() == count && std::equal(given.begin() + (k - own), given.end(), args.begin() + k))
      {
        end = k;
        break;
      }
    }
  s += "<";
  for (size_t i = own; i < end; ++i)
  {
    const Ty* a = args[i];
    std::string arg;
    if (a && a->kind == TyKind::Value && !a->isObjectValue() && !a->decl)
    {
      if (a->inner && a->inner->kind == TyKind::Float)
        return {}; // (a float's value is its bits, which no number written says: `V<0.5>` was `V<4602678819172646912>`)
      if (a->inner && a->inner->kind == TyKind::Bool)
        arg = a->value ? "true" : "false";
      else if (a->inner && a->inner->kind == TyKind::Int && a->inner->isUnsigned)
      {
        // (an unsigned value as the number it is, `Masked<i32, 18446744073709551615u>` for u64(-1), never -1, which narrows)
        uint64_t v = uint64_t(a->value);
        if (a->inner->bits < 64)
          v &= (uint64_t(1) << a->inner->bits) - 1;
        arg = std::to_string(v) + (v >> 63 ? "u" : ""); // (a number past i64's takes its suffix, as in C++)
      }
      else
        arg = std::to_string(int64_t(a->value));
    }
    else
      arg = kppSpelling(a, depth + 1);
    if (arg.empty())
      return {};
    s += (i > own ? ", " : "") + arg;
  }
  return s + ">";
}

auto GlobalScope::Impl::Walker::spelledInItsTemplate(Decl* d, const Ty* to) -> std::string
{
  Type* core = !d                                  ? nullptr
               : d->kind == NodeKind::ParamDecl    ? static_cast<ParamDecl*>(d)->type
               : d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d)->type
                                                   : nullptr;
  while (core && (core->kind == NodeKind::LRefType || core->kind == NodeKind::RRefType || core->kind == NodeKind::ConstType))
    core = core->kind == NodeKind::LRefType   ? static_cast<LRefType*>(core)->referenced
           : core->kind == NodeKind::RRefType ? static_cast<RRefType*>(core)->referenced
                                              : static_cast<ConstType*>(core)->inner;
  if (!activeSubst || !initializedBy || !to || !core || core->kind != NodeKind::NamedType || !d->file || !d->file->tokens)
    return {};
  // Both written in the class: the constructor walked (an out-of-line definition names the class's parameters by words of its
  // own) and d (a member template's parameter is no class template's).
  Decl* cls = Impl::enclosingClassDecl(scope);
  Decl* owner = d->kind == NodeKind::ParamDecl ? d->parent : d;
  if (!cls || cls->kind != NodeKind::ClassDecl || initializedBy->parent != cls || !owner || owner->parent != cls ||
      (owner->kind == NodeKind::FunctionDecl && !owner->templateParams.empty()))
    return {};
  // (a trait's choice that the parameters make, `Conditional<isSame<P, nullptr_t>, A, B>`, is no type until an instance
  // makes it: OpenTTD's GUIList::SortFunction)
  const Ty* declared = impl.declaredTypeOf(d, nullptr, 0);
  if (!declared || (!types.isDependent(declared) && !Impl::mentionsUnknown(declared)))
    return {}; // (the same in every instance: spelledParameterType's spelling)
  // (what the template's words make in this instance, the type the braces are given: the declaration's type under its
  // arguments, as the call's own was found, and not the dependent type substituted, which keeps a dependent alias's
  // choice unmade: OpenTTD's `std::Span<SortFunction * const>`, SortFunction a std::Conditional of the parameters)
  const Ty* here = impl.declaredTypeOf(d, activeSubst, 0);
  if (!here || types.unqualified(types.stripRef(here)) != types.unqualified(types.stripRef(to)))
    return {};
  uint32_t end = qualifiedNameEnd(d->file, core->token);
  return end != UINT32_MAX ? Impl::spelledTokens(d->file, core->token, end) : std::string();
}

auto GlobalScope::Impl::Walker::spelledParameterType(ParamDecl* p, const Ty* to) -> std::string
{
  Type* core = p ? p->type : nullptr;
  while (core && (core->kind == NodeKind::LRefType || core->kind == NodeKind::RRefType || core->kind == NodeKind::ConstType))
    core = core->kind == NodeKind::LRefType   ? static_cast<LRefType*>(core)->referenced
           : core->kind == NodeKind::RRefType ? static_cast<RRefType*>(core)->referenced
                                              : static_cast<ConstType*>(core)->inner;
  if (core && core->kind == NodeKind::BuiltinType && p->file && p->file->tokens)
  {
    const std::vector<Token>& tk = *p->file->tokens;
    auto word = [&](uint32_t i)
    {
      return i < tk.size() && (tk[i].is(Kw::unsigned_) || tk[i].is(Kw::signed_) || tk[i].is(Kw::long_) || tk[i].is(Kw::short_) || tk[i].is(Kw::int_) ||
                               tk[i].is(Kw::char_) || tk[i].is(Kw::bool_) || tk[i].is(Kw::float_) || tk[i].is(Kw::double_) || tk[i].is(Kw::wchar_t_) ||
                               tk[i].is(Kw::char8_t_) || tk[i].is(Kw::char16_t_) || tk[i].is(Kw::char32_t_));
    };
    if (word(core->token))
    {
      uint32_t end = core->token;
      while (word(end + 1))
        ++end;
      return Impl::spelledTokens(p->file, core->token, end);
    }
  }
  // As the parameter writes it, when that names no template parameter: an unqualified name declared in a
  // namespace or a class qualified so, for the call may be outside it (`CircuitNetworkHelper::VectorOfSignalValues`,
  // `LocaleStringReplacer::Parameters`). Each name found from the parameter's own scope, as its type is: never the
  // walk's resolution of it (named->resolved), which another file's walk may not have made yet (the fix was
  // `Info{1, 2}` or `Holder::Info{1, 2}` by which file was walked first, for a call in an out-of-class member).
  if (core && core->kind == NodeKind::NamedType && p->file)
  {
    auto* named = static_cast<NamedType*>(core);
    const Ty* written = impl.declaredTypeOf(p, nullptr, 0);
    if (written && written->isKnown() && !types.isDependent(written) && !named->typename_)
      if (uint32_t end = qualifiedNameEnd(p->file, named->token); end != UINT32_MAX)
      {
        std::string text = Impl::spelledTokens(p->file, named->token, end);
        DeclContext dc;
        impl.declContextFor(p, dc);
        // A template argument written by a name its namespaces or classes qualify (`Vector<AreaAlign>` in agui's
        // namespace) leaves the type to kpp's spelling below, which qualifies each (`Vector<agui::AreaAlign>`);
        // `Box<int>` and `Pair2<i32>` stay as written.
        std::function<bool(const QualifiedName&, int)> unqualifiedArgument = [&](const QualifiedName& name, int depth)
        {
          for (const NamePart& part : name.parts)
            for (Node* a : part.templateArgs)
            {
              while (a && (a->kind == NodeKind::PointerType || a->kind == NodeKind::ConstType || a->kind == NodeKind::LRefType ||
                           a->kind == NodeKind::RRefType))
                a = a->kind == NodeKind::PointerType ? static_cast<Node*>(static_cast<PointerType*>(a)->pointee)
                    : a->kind == NodeKind::ConstType ? static_cast<Node*>(static_cast<ConstType*>(a)->inner)
                    : a->kind == NodeKind::LRefType  ? static_cast<Node*>(static_cast<LRefType*>(a)->referenced)
                                                     : static_cast<Node*>(static_cast<RRefType*>(a)->referenced);
              if (!a || a->kind != NodeKind::NamedType)
                continue; // (a built-in type, a value)
              auto* argument = static_cast<NamedType*>(a);
              if (argument->name.parts.size() == 1 && !argument->name.global)
              {
                Decl* d = impl.lookupQualified(argument->name, dc.scope, &dc.params, 0).decl;
                std::optional<std::string> path = d ? scopePath(d->parent) : std::nullopt;
                if ((!path || !path->empty()) && !(d && d->file && d->file->isLibrary))
                  return true; // (a library's name, written bare while the bridge lasts: as it is written)
              }
              if (depth < 8 && unqualifiedArgument(argument->name, depth + 1))
                return true;
            }
          return false;
        };
        if (!unqualifiedArgument(named->name, 0))
        {
          // (`super::ControlInputs`, `This::X`: words of the parameter's own class, another at the call (the
          // game's SimpleSlot, called from ItemSpawnGui): the type in kpp's spelling below)
          std::string_view first = named->name.parts.empty() || named->name.parts[0].symbol == UINT32_MAX
                                     ? std::string_view()
                                     : std::string_view(symbols.name(named->name.parts[0].symbol));
          bool relative = !named->name.global && named->name.parts.size() > 1 && (first == "super" || first == "This");
          if (relative)
            return kppSpelling(to ? types.unqualified(types.stripRef(to)) : nullptr);
          if (named->name.parts.size() > 1 || named->name.global)
            return text;
          Decl* found = impl.lookupQualified(named->name, dc.scope, &dc.params, 0).decl;
          if (!found)
            return text;
          if (std::optional<std::string> path = scopePath(found->parent))
            return *path + text;
        }
      }
  }
  // Else the type itself in kpp's spelling: `Pair<BlueprintRecordID, f32>` for Map::insert's value_type,
  // `Vector<i32>` (empty: no fix, a printed type being no kpp, `int32`).
  return kppSpelling(to ? types.unqualified(types.stripRef(to)) : nullptr);
}

auto GlobalScope::Impl::Walker::checkBracedArguments(FunctionDecl* f, const Ty* fnTy, const Span<Expr*>& args, std::vector<bool>* refused, bool delegated) -> void
{
  if (!explicitByDefaultOn() || probing || !f || !fnTy || fnTy->kind != TyKind::Function || !file || file->isImported || !file->tokens ||
      undecidedBranches > 0)
    return;
  bool any = false;
  for (Expr* a : args)
    any = any || (a && a->kind == NodeKind::BraceInitExpr);
  if (!any)
    return;
  if (inGenericTemplate() && !activeSubst)
    return; // (template code: its instances say, one error where they agree: GlobalScope::checkerErrors)
  for (size_t i = 0; i < args.size() && i < fnTy->args.size(); ++i)
  {
    // (an argument for a pack: an element of a class's pack, its type in fnTy; a function's own pack is deduced from
    // no list, and fnTy holds it unexpanded)
    auto* p = i < f->params.size() ? static_cast<ParamDecl*>(f->params[i])
              : !f->params.empty() && static_cast<ParamDecl*>(f->params[f->params.size() - 1])->isPack ? static_cast<ParamDecl*>(f->params[f->params.size() - 1])
                                                                                                        : nullptr;
    if (!p || (p->isPack && fnTy->args.size() != args.size()))
      break;
    if (!args[i] || args[i]->kind != NodeKind::BraceInitExpr || !bracedArgumentNamesNoType(static_cast<BraceInitExpr*>(args[i]), fnTy->args[i]))
      continue;
    refuseBracedArgument(static_cast<BraceInitExpr*>(args[i]), fnTy->args[i], p, delegated ? p : nullptr);
    if (refused)
    {
      refused->resize(args.size());
      (*refused)[i] = true;
    }
  }
}

auto GlobalScope::Impl::Walker::checkBracedDeducedArguments(FunctionDecl* f, const Ty* fnTy, const Subst& s, const Span<Expr*>& args) -> void
{
  // A parameter of a template parameter's type takes braces as any other once the call has decided that type, from
  // another argument or the parameter's default (C++ deduces nothing from a list there, [temp.deduct.call] 1): the
  // library's `exchange(T& slot, U&& newValue)`, U = T, given `{}`. Until 2026-12-04 such braces were let through: a
  // class's `{}` compiled, a scalar's was code generation's "does not support the expression kind BraceInitExpr".
  if (!explicitByDefaultOn() || probing || !f || f->templateParams.empty() || !fnTy || fnTy->kind != TyKind::Function || !file || file->isImported ||
      !file->tokens || undecidedBranches > 0)
    return;
  if (inGenericTemplate() && !activeSubst)
    return; // (template code: its instances say)
  for (size_t i = 0; i < args.size() && i < fnTy->args.size() && i < f->params.size(); ++i)
  {
    auto* p = static_cast<ParamDecl*>(f->params[i]);
    if (!p || p->isPack)
      break; // (a function's own pack is deduced from no list)
    if (!args[i] || args[i]->kind != NodeKind::BraceInitExpr || !impl.dependsOn(fnTy->args[i], f->templateParams))
      continue; // (one whose type names none of f's parameters: checkBracedArguments')
    // A list deduces an array's bound and elements and an InitializerList's elements ([temp.deduct.call] 1): `count({1,
    // 2, 3})` of `const T (&)[N]`, `max({a, b})`; its braces are that parameter's own, as rule 1's InitializerList is.
    if (const Ty* written = types.unqualified(types.stripRef(fnTy->args[i])); written->kind == TyKind::Array || impl.isInitializerList(written))
      continue;
    const Ty* to = impl.substitute(fnTy->args[i], s);
    if (bracedArgumentNamesNoType(static_cast<BraceInitExpr*>(args[i]), to))
      refuseBracedArgument(static_cast<BraceInitExpr*>(args[i]), to, p);
  }
}

auto GlobalScope::Impl::Walker::refuseBracedArgument(BraceInitExpr* b, const Ty* to, ParamDecl* p, Decl* own) -> void
{
  const Ty* t = types.unqualified(types.stripRef(to));
  uint32_t close = (*file->tokens)[b->token].is(P::LBrace) ? closingToken(file, b->token) : UINT32_MAX;
  std::string old = close != UINT32_MAX ? Impl::spelledTokens(file, b->token, close) : std::string();
  // The whole list in the clause when it is short and on one line; else its `{` alone ("write `Point{`, not `{`"),
  // which the editor's fix replaces as well.
  bool whole = !old.empty() && old.size() <= 80 && old.find('\n') == std::string::npos && old.find('`') == std::string::npos;
  std::string fix, replaced = whole ? old : std::string("{");
  std::string unfixed = types.toString(t, &symbols) + "{...}"; // (what the message names when no fix fits)
  if (t->kind == TyKind::Pointer || t->kind == TyKind::MemberPointer || t->kind == TyKind::Nullptr)
  {
    // (a pointer's type is no prefix of braces: `nullptr` for `{}`, the value itself for `{p}`)
    uint32_t last = close != UINT32_MAX && close > b->token + 1 ? close - 1 : UINT32_MAX;
    if (last != UINT32_MAX && last > b->token + 1 && (*file->tokens)[last].is(P::Comma))
      --last;
    if (whole && b->args.empty())
      fix = "nullptr";
    else if (whole && b->args.size() == 1 && b->designators.empty() && last != UINT32_MAX)
      fix = Impl::spelledTokens(file, b->token + 1, last);
  }
  // In a class template's constructor, braces given to the same instance's own (`: Range({}, last)`, `: list({})`): the type
  // as the template writes it, `Tenum{}`, `std::Span<SortFunction * const>{}`, which every instance agrees on, where until
  // 2026-12-02 each named its own (ZoomLevel{}, VehicleType{}, ... in OpenTTD's 32 instances of EnumRange: "another in
  // another instance, so no fix fits the line").
  else if (std::string type = old.empty() ? std::string()
                                          : [&]
                                            {
                                              std::string written = spelledInItsTemplate(own, to);
                                              return !written.empty() ? written : spelledParameterType(p, to);
                                            }();
           !type.empty())
  {
    // An aggregate of one part that is an aggregate itself (Array's `T elements[N]`) given a list of two or more values:
    // the list relies on brace elision, initializing that part (`Array<C, 5>({ {1, 2}, {3, 4} })`, C++20's parenthesized
    // aggregate initialization of the member), so named it takes the braces elision dropped: `Array<C, 5>{{ ... }}`.
    // `Array<C, 5>{ {1, 2}, {3, 4} }` has more values than Array has members (clang: "excess elements in struct
    // initializer"; codegen's "more values than Array has fields"): the game's TestSelectionToolPreSelectionLuaEvents.
    bool elided = false;
    if (ClassDecl* def = t->kind == TyKind::Class && b->args.size() >= 2 && b->designators.empty() ? impl.classDefinition(t) : nullptr;
        def && !def->isTypedUnion && impl.aggregateTakes(t, def, {}))
    {
      std::vector<const Ty*> parts;
      if (impl.directBases(t, def, parts) && impl.fieldTypes(t, def, parts) && parts.size() == 1 && parts[0])
      {
        const Ty* part = types.unqualified(types.stripRef(parts[0]));
        ClassDecl* inner = part->kind == TyKind::Class ? impl.classDefinition(part) : nullptr;
        elided = part->kind == TyKind::Array || (inner && !inner->isTypedUnion && impl.aggregateTakes(part, inner, {}));
      }
    }
    // A long list, whose `{` alone the fix replaces, keeps its braces where no value is a list itself: named, the type's
    // braces give the part the values by brace elision, as C++'s copy of the list did (`Array<i32, 256>{ 8, 7, ... }`,
    // OpenTTD's 26 CheckPartialPixelZ tests); a list of lists would need a `}` more, which no fix of the `{` writes.
    bool lists = std::any_of(b->args.begin(), b->args.end(), [](Expr* a) { return a && a->kind == NodeKind::BraceInitExpr; });
    if (!elided || (!whole && !lists))
      fix = type + replaced;
    else if (whole)
      fix = type + "{" + old + "}";
    else
      unfixed = type + "{{...}}"; // (a long list of lists: its `}` would need one more too)
  }
  std::string message = "the braces of a function argument name their type";
  if (!fix.empty())
    message += ": write `" + fix + "`, not `" + replaced + "`";
  else
    message += ": " + unfixed;
  message += " (design.md \"Explicit by default\")";
  if (activeSubst)
    reportInInstance(b->token, message);
  else
    impl.reportCheckerError(file, b->token, message);
}

auto GlobalScope::Impl::Walker::checkBracedConstruction(const Ty* t, const Span<Expr*>& args, Decl* initialized) -> void
{
  if (!explicitByDefaultOn() || probing || !t)
    return;
  bool any = false;
  for (Expr* a : args)
    any = any || (a && a->kind == NodeKind::BraceInitExpr);
  const Ty* c = any ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!c || c->kind != TyKind::Class || !c->isKnown() || types.isDependent(c) || Impl::mentionsUnknown(c) || c->isBraceList() || Impl::lambdaOf(c))
    return;
  bool ambiguous = false;
  FunctionDecl* ctor = impl.chooseConstructor(c, argTypesOf(args), nullptr, nullptr, false, &ambiguous);
  if (ctor && !ambiguous)
  {
    Subst s = impl.substFor(c);
    // (`: Range({}, last)`: a constructor delegating to another of its own class, the same instance)
    bool delegated = initialized && initialized->kind == NodeKind::ClassDecl && thisType && thisType->kind == TyKind::Pointer && thisType->inner &&
                     types.unqualified(thisType->inner) == c;
    checkBracedArguments(ctor, impl.declaredTypeOf(ctor, s.empty() ? nullptr : &s, 0), args, nullptr, delegated);
    return;
  }
  // `: color({r, g, b})`, `Color c({r, g, b})`: one list, which no declared constructor takes: the implicit copy or
  // move constructor's.
  if (!ctor && args.size() == 1 && args[0] && args[0]->kind == NodeKind::BraceInitExpr && !(inGenericTemplate() && !activeSubst) && file && !file->isImported &&
      file->tokens && undecidedBranches == 0 && bracedArgumentNamesNoType(static_cast<BraceInitExpr*>(args[0]), c))
    refuseBracedArgument(static_cast<BraceInitExpr*>(args[0]), c, nullptr,
                         initialized && initialized->kind == NodeKind::VariableDecl ? initialized : nullptr); // (`: list({})`)
}

auto GlobalScope::Impl::Walker::checkExplicitArguments(FunctionDecl* f, const Ty* fnTy, const Span<Expr*>& args) -> void
{
  std::vector<bool> refused;
  checkBracedArguments(f, fnTy, args, &refused); // (before the exit below: a template's call too)
  // A function template's parameter its own template parameters do not name (`put(T a, Number n)`'s n given 5), and a
  // requirement's call (checkCopyAmbiguity: an argument converted ambiguously leaves it unmet); the rest below.
  if (f && fnTy && fnTy->kind == TyKind::Function && (probing || !f->templateParams.empty()))
    if (std::vector<const Ty*> argTypes = argTypesOf(args); argTypes.size() == args.size())
      for (size_t i = 0; i < args.size() && i < fnTy->args.size() && fnTy->args[i] && fnTy->args[i]->kind != TyKind::Pack; ++i)
        if (args[i] && args[i]->kind != NodeKind::BraceInitExpr && argTypes[i] && argTypes[i]->kind != TyKind::Pack &&
            !types.isDependent(fnTy->args[i]))
          checkCopyAmbiguity(argTypes[i], fnTy->args[i], args[i]->token, args[i]);
  if (probing || !f || !f->templateParams.empty() || !fnTy || fnTy->kind != TyKind::Function || types.isDependent(fnTy))
    return;
  std::vector<const Ty*> argTypes = argTypesOf(args);
  if (argTypes.size() != args.size())
    return;
  for (size_t i = 0; i < args.size() && i < fnTy->args.size(); ++i)
    if (args[i] && argTypes[i] && argTypes[i]->kind != TyKind::Pack)
    {
      if (args[i]->kind == NodeKind::BraceInitExpr)
      {
        if (i < refused.size() && refused[i])
          continue; // (one error for the list: it is no argument at all)
        if (static_cast<BraceInitExpr*>(args[i])->designators.empty() && !static_cast<BraceInitExpr*>(args[i])->text)
          packListText(static_cast<BraceInitExpr*>(args[i])->args, fnTy->args[i], args[i]->token); // `take({4, "bad ", point})`
        checkExplicitListCopy(static_cast<BraceInitExpr*>(args[i]), fnTy->args[i]);
        if (static_cast<BraceInitExpr*>(args[i])->designators.empty() && !static_cast<BraceInitExpr*>(args[i])->text)
          checkListNarrowing(static_cast<BraceInitExpr*>(args[i])->args, fnTy->args[i]); // `take({1.5})` for an int
      }
      else
        checkExplicitCopy(argTypes[i], fnTy->args[i], args[i]->token, args[i]);
    }
}

auto GlobalScope::Impl::Walker::checkScalarArguments(FunctionDecl* f, const Ty* fnTy, const Span<Expr*>& args, bool ambiguousOnly) -> void
{
  if (probing || !f || !f->templateParams.empty() || !fnTy || fnTy->kind != TyKind::Function || types.isDependent(fnTy))
    return;
  std::vector<const Ty*> argTypes = argTypesOf(args);
  if (argTypes.size() != args.size())
    return;
  for (size_t i = 0; i < args.size() && i < fnTy->args.size(); ++i)
    if (args[i] && args[i]->kind != NodeKind::BraceInitExpr && argTypes[i] && argTypes[i]->kind != TyKind::Pack)
    {
      checkClassToScalar(argTypes[i], fnTy->args[i], args[i]->token, ambiguousOnly, args[i]);
      if (!ambiguousOnly)
        checkPointerToScalar(argTypes[i], fnTy->args[i], args[i]);
    }
  if (fnTy->variadic) // `printf("%p", this)`: C's `...` would take the object itself
    for (size_t i = fnTy->args.size(); i < args.size(); ++i)
      objectThisWherePointer(args[i], nullptr, true);
}

auto GlobalScope::Impl::Walker::singleCandidateResult(FunctionDecl* f, const Subst* subst, const Span<Expr*>& args, const NamePart* namePart,
                                                     CallExpr* call) -> const Ty*
{
  if (probing || substituting || !f || !f->templateParams.empty() || f->isTemplate)
    return nullptr;
  const Ty* fnTy = impl.declaredTypeOf(f, subst, 0);
  if (!fnTy || fnTy->kind != TyKind::Function || !fnTy->inner || !fnTy->inner->isKnown() || types.isDependent(fnTy->inner) ||
      impl.containsAuto(fnTy->inner) || Impl::mentionsUnknown(fnTy->inner))
    return nullptr;
  const Ty* result = returnTypeOfCall(f, subst, args, namePart, call);
  return result && result->isKnown() ? result : nullptr;
}

auto GlobalScope::Impl::Walker::checkPointerToScalar(const Ty* given, const Ty* param, Expr* arg) -> void
{
  const Ty* a = given ? types.decay(given) : nullptr;
  const Ty* p = param ? types.unqualified(types.stripRef(param)) : nullptr;
  if (!a || a->kind != TyKind::Pointer || !p || !p->isKnown() || types.isDependent(p) || types.isDependent(a))
    return;
  if (p->kind != TyKind::Int && p->kind != TyKind::Char && p->kind != TyKind::Float && p->kind != TyKind::Enum)
    return;
  reportHere(arg->token, "a pointer (" + types.toString(a, &symbols) + ") does not convert to " + types.toString(p, &symbols) +
                           " without a cast: a pointer converts to bool and to other pointers only");
}

auto GlobalScope::Impl::Walker::checkArgumentCount(const Span<Decl*>* params, const Ty* fnTy, bool variadic, const Span<Expr*>& args, uint32_t token, const std::string& callee) -> bool
{
  if (probing)
    return false;
  for (Expr* a : args)
    if (a && a->kind == NodeKind::UnaryExpr && static_cast<UnaryExpr*>(a)->postfix && P(static_cast<UnaryExpr*>(a)->op) == P::Ellipsis)
      return false; // (`f(rest...)`: as many as the pack's elements)
  size_t total = 0, required = 0;
  if (params && std::any_of(params->begin(), params->end(), [](Decl* p) { return static_cast<ParamDecl*>(p)->isPack; }))
  {
    // A pack of the class's, as many arguments as its elements (classPackArity; until 2026-12-01 any number, those short
    // of its elements read where none was passed); a function template's own pack takes any number.
    if (variadic || !impl.classPackArity(*params, fnTy, required, total))
      return false;
  }
  else if (params)
    for (Decl* p : *params)
    {
      auto* pd = static_cast<ParamDecl*>(p);
      ++total;
      required += !pd->defaultValue;
    }
  else if (fnTy && fnTy->kind == TyKind::Function)
  {
    for (const Ty* a : fnTy->args)
      if (!a || a->kind == TyKind::Pack || types.isDependent(a))
        return false;
    total = required = fnTy->args.size();
    variadic = variadic || fnTy->variadic;
  }
  else
    return false;
  // A Text parameter, the last (design.md 14), takes the remaining arguments, however many, and none.
  if (total > 0 && fnTy && fnTy->kind == TyKind::Function && impl.textParameterOf(fnTy) == total - 1)
  {
    variadic = true;
    required = std::min(required, total - 1);
  }
  size_t given = args.size();
  bool tooMany = given > total && !variadic;
  if (!tooMany && given >= required)
    return false;
  auto count = [](size_t n) { return n == 0 ? std::string("no argument") : n == 1 ? std::string("1 argument") : std::to_string(n) + " arguments"; };
  std::string takes = required == total ? count(total) : tooMany ? "at most " + count(total) : "at least " + count(required);
  reportHere(token, "the call of " + callee + " gives " + count(given) + ", and " + callee + " takes " + takes +
                        (tooMany ? ": an argument is never dropped" : ""));
  return true;
}

auto GlobalScope::Impl::Walker::checkReferenceArguments(FunctionDecl* f, const Ty* fnTy, const Span<Expr*>& args, const std::string& callee) -> void
{
  if (!f || !f->templateParams.empty() || !fnTy || fnTy->kind != TyKind::Function)
    return;
  // (an operator called by its name, `counter.operator()(1)`, `operator+(Counter(), 1)`: its name has no symbol)
  checkReferenceBindings(!callee.empty() ? callee : f->name.empty() ? std::string("the function") : impl.namePartText(f->name.last()), f->params,
                         fnTy->args, args);
}

auto GlobalScope::Impl::Walker::checkReferenceBindings(const std::string& callee, Span<Decl*> params, Span<const Ty*> paramTypes, const Span<Expr*>& args) -> void
{
  if (probing || inGenericTemplate())
    return;
  for (const Ty* t : paramTypes)
    if (!t || types.isDependent(t))
      return;
  std::vector<const Ty*> argTypes = argTypesOf(args);
  if (argTypes.size() != args.size())
    return;
  for (size_t i = 0; i < args.size() && i < paramTypes.size(); ++i)
  {
    const Ty* param = paramTypes[i];
    const Ty* given = argTypes[i];
    bool expansion = args[i] && args[i]->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(args[i])->isKeyword &&
                     static_cast<UnaryExpr*>(args[i])->postfix && P(static_cast<UnaryExpr*>(args[i])->op) == P::Ellipsis;
    if (!args[i] || expansion || !param || !param->isReference() || !param->inner || !given || !given->isKnown() || given->kind == TyKind::Pack ||
        types.isDependent(given) || Impl::mentionsUnknown(given))
      continue;
    const Ty* a = types.unqualified(types.stripRef(given));
    const Ty* pt = types.unqualified(param->inner);
    bool related = a == pt || (a->kind == TyKind::Class && pt->kind == TyKind::Class && impl.isBaseClass(pt, a));
    auto* p = i < params.size() ? static_cast<ParamDecl*>(params[i]) : nullptr;
    std::string name = p && p->name != UINT32_MAX ? std::string(symbols.name(p->name)) : "#" + std::to_string(i + 1);
    std::string argument = "the argument for " + name + " (" + types.toString(param, &symbols) + ") of " + callee;
    // `take(v)` with a volatile v: no reference binds a volatile object unless it is a reference to volatile, a
    // reference to const included ([dcl.init.ref] 5.4.3).
    if (related && Impl::isVolatileObject(types.stripRef(given)) && !Impl::isVolatileObject(param->inner))
    {
      reportHere(args[i]->token, argument + " is a volatile object (" + types.toString(types.stripRef(given), &symbols) +
                                     "): a reference to a non-volatile object binds no volatile one, only a reference to volatile does ([dcl.init.ref] 5)");
      continue;
    }
    if (param->kind == TyKind::LRef && Impl::isConstObject(param->inner))
      continue;
    if (impl.conversionRank(given, param) < Impl::NotViable)
      continue;
    // `take(move(s))` with a const s: an rvalue of a const object, which a T&& does not bind.
    if (param->kind == TyKind::RRef && given->kind == TyKind::RRef && related && Impl::isConstObject(types.stripRef(given)) && !Impl::isConstObject(param->inner))
    {
      reportHere(args[i]->token, argument + " is a const object (" + types.toString(types.stripRef(given), &symbols) +
                                     "): an rvalue reference to a non-const object binds no const one ([dcl.init.ref] 5)");
      continue;
    }
    // (A T&& given an lvalue of another type converts it to a temporary, which it binds: what is
    // not viable there is another conversion's, the code generator's error.)
    if (param->kind == TyKind::RRef && (given->kind != TyKind::LRef || a->kind == TyKind::Function || !related))
      continue;
    if (param->kind == TyKind::RRef)
      reportHere(args[i]->token, argument + " is an lvalue of " + types.toString(types.stripRef(given), &symbols) +
                                     ": an rvalue reference binds a temporary or what move() gives, never an lvalue of its type or of a class "
                                     "derived from it ([dcl.init.ref] 5.4.4)");
    else
      reportHere(args[i]->token, argument + " is no lvalue of its type (it is " +
                                     (given->isBraceList() ? std::string("a brace list") : types.toString(types.stripRef(given), &symbols)) +
                                     "): a non-const reference binds an lvalue of its type, or of a class derived from it, never a temporary "
                                     "([dcl.init.ref] 5)");
  }
}

auto GlobalScope::Impl::Walker::bindOverloadSetsToConstructor(const std::vector<OverloadSetArgument>& sets, const Ty* t, Span<Expr*> args) -> void
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  // `UnaryOpFunc(floor)` with UnaryOpFunc a pointer to a function: a functional cast, the cast-expression's conversion
  // ([expr.type.conv] 2), whose type chooses among an overloaded function's ([over.over] 1) as `(UnaryOpFunc)floor`'s does.
  // Until 2026-12-13 the name's first function was converted, silently: `UnaryOpFunc(sin)` beside a sin(f32) declared
  // first called that one with the bits of a double.
  if (t && t->kind != TyKind::Class && args.size() == 1 && !sets.empty())
  {
    bindTemplateAddresses(args[0], t);
    return;
  }
  if (!t || t->kind != TyKind::Class || !t->isKnown() || types.isDependent(t))
    return;
  Scope* s = impl.classScopeOf(t);
  if (!s || !s->owner || s->owner->kind != NodeKind::ClassDecl)
    return;
  std::vector<FunctionDecl*> constructors;
  for (Decl* m : membersRead(static_cast<ClassDecl*>(s->owner)))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor))
      constructors.push_back(static_cast<FunctionDecl*>(m));
  Subst subst = impl.substFor(t);
  if (constructors.empty())
  {
    // `NamedFunction{Expression::computeConstant}` of an aggregate: its data members take the
    // arguments in order (a class with bases is left: they would come first).
    auto* cls = static_cast<ClassDecl*>(s->owner);
    if (!cls->bases.empty())
      return;
    std::vector<const Ty*> members;
    for (Decl* m : membersRead(cls))
      if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef | DF_Friend)))
        members.push_back(impl.declaredTypeOf(m, subst.empty() ? nullptr : &subst, 0));
    bindOverloadSets(sets, types.function(types.voidType(), Span<const Ty*>{members.data(), uint32_t(members.size())}, false));
    return;
  }
  bool ambiguous = false;
  std::vector<const Ty*> argTypes = argTypesOf(args);
  for (const OverloadSetArgument& set : sets)
    if (set.index < argTypes.size() && !set.templates)
      argTypes[set.index] = types.unknown(); // the overload set decides nothing until the constructor is chosen
  if (FunctionDecl* ctor = impl.chooseAmong(constructors, argTypes, subst.empty() ? nullptr : &subst, nullptr, ambiguous); ctor && !ambiguous)
    bindOverloadSets(sets, impl.declaredTypeOf(ctor, subst.empty() ? nullptr : &subst, 0));
}

auto GlobalScope::Impl::Walker::bindOverloadSetsOfConstruction(const Ty* t, Span<Expr*> args) -> void
{
  std::vector<OverloadSetArgument> sets;
  for (size_t i = 0; i < args.size(); ++i)
    if (OverloadSetArgument s; overloadSetArgument(args[i], i, s))
      sets.push_back(s);
  if (!sets.empty())
    bindOverloadSetsToConstructor(sets, t, args);
}

auto GlobalScope::Impl::Walker::parenthesisedTypeCallee(Expr* e) -> NameExpr*
{
  if (!e || e->kind != NodeKind::CallExpr)
    return nullptr;
  auto* c = static_cast<CallExpr*>(e);
  if (!c->callee || c->callee->kind != NodeKind::ParenExpr || c->args.size() != 1)
    return nullptr;
  return parenthesisedTypeName(static_cast<ParenExpr*>(c->callee)->inner);
}

auto GlobalScope::Impl::Walker::parenthesisedTypeName(Expr* inner) -> NameExpr*
{
  if (!inner || inner->kind != NodeKind::NameExpr || static_cast<NameExpr*>(inner)->name.empty())
    return nullptr;
  auto* n = static_cast<NameExpr*>(inner);
  Lookup l = lookupHere(n->name);
  if (l.found == Found::No)
    return n->name.parts.size() == 1 && !n->name.parts[0].hasTemplateArgs && impl.builtinByName(n->name.parts[0].symbol) ? n : nullptr;
  Decl* d = l.decl;
  bool type = d && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl ||
                    (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)) ||
                    (d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isType));
  return type ? n : nullptr;
}

auto GlobalScope::Impl::Walker::parenthesisedFunctionCallee(Expr* callee) -> NameExpr*
{
  if (!callee || callee->kind != NodeKind::ParenExpr)
    return nullptr;
  Expr* e = callee;
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  bool address = e && e->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(e)->isKeyword && !static_cast<UnaryExpr*>(e)->postfix &&
                 P(static_cast<UnaryExpr*>(e)->op) == P::Amp;
  if (address)
    for (e = static_cast<UnaryExpr*>(e)->operand; e && e->kind == NodeKind::ParenExpr;)
      e = static_cast<ParenExpr*>(e)->inner;
  if (!e || e->kind != NodeKind::NameExpr || static_cast<NameExpr*>(e)->name.empty())
    return nullptr;
  auto* n = static_cast<NameExpr*>(e);
  Lookup l = lookupHere(n->name);
  if (l.found == Found::Dependent || !l.decl || l.decl->kind != NodeKind::FunctionDecl || (l.decl->flags & (DF_Constructor | DF_Destructor)))
    return nullptr;
  // (`&Class::member` of a member function: a pointer to a member, which is no function to call)
  if (address && !(l.decl->flags & DF_Static) && l.decl->parent && l.decl->parent->kind == NodeKind::ClassDecl)
    return nullptr;
  return n;
}

auto GlobalScope::Impl::Walker::castChain(Expr* e, std::vector<Expr*>* names) -> ParenExpr*
{
  if (!e || e->kind != NodeKind::CallExpr || static_cast<CallExpr*>(e)->args.size() != 1)
    return nullptr;
  std::vector<Expr*> found; // (the last cast's name first)
  Expr* callee = static_cast<CallExpr*>(e)->callee;
  for (; callee && callee->kind == NodeKind::CallExpr; callee = static_cast<CallExpr*>(callee)->callee)
  {
    auto* c = static_cast<CallExpr*>(callee);
    if (c->args.size() != 1 || !parenthesisedTypeName(c->args[0]))
      return nullptr;
    found.push_back(c->args[0]);
  }
  if (found.empty() || !callee || callee->kind != NodeKind::ParenExpr || !parenthesisedTypeName(static_cast<ParenExpr*>(callee)->inner))
    return nullptr;
  if (names)
    names->assign(found.rbegin(), found.rend());
  return static_cast<ParenExpr*>(callee);
}

auto GlobalScope::Impl::Walker::checkPostfixAfterParenthesisedType(Expr* base, uint32_t token) -> void
{
  // (`(T)(U)(x).m` too, casts one after another, which typeOfCallUnpacked makes of the calls: until 2026-12-02 the
  // postfix applied to them, `(Box)(Count)(item).kind` the member of a Box made of the item, silently)
  if (file && (parenthesisedTypeCallee(base) || castChain(base, nullptr)))
    impl.reportCheckerError(file, token, "`(T)(x)` followed by `.`, `->`, `[`, `(`, `++` or `--` is a cast of the whole postfix "
                                         "expression in C++; write `T(x)` or `(T)((x)...)` to say which");
}

auto GlobalScope::Impl::Walker::ownsNodes() const -> bool
{
  if (probing)
    return false;
  if (activeSubst)
    return true;
  for (Decl* d = bodyOf; d; d = d->parent)
    if (!d->templateParams.empty())
      return false;
  for (Scope* s = scope; s; s = s->parent)
    if (s->owner && !s->owner->templateParams.empty())
      return false;
  return true;
}

// The parser read `sizeof(view[0])` as the array type `view[0]` and as the expression (ArrayType::asIndex); convertType
// takes a variable's name under subscripts as the variable's element, through arrays and pointers only. A class's
// operator[] needs the expression, which C++ reads there: Unreal's `sizeof(VersionText[0])` of an FAnsiStringView was
// "codegen does not support this sizeof yet". Only in nodes this walk owns: a template's own keep both readings, and each
// instance's walk chooses for its copy.
auto GlobalScope::Impl::Walker::subscriptsThroughOperator(Type* t) -> Expr*
{
  auto* array = t && t->kind == NodeKind::ArrayType ? static_cast<ArrayType*>(t) : nullptr;
  if (!array || !array->asIndex || !ownsNodes())
    return nullptr;
  size_t levels = 0;
  Type* inner = t;
  for (; inner && inner->kind == NodeKind::ArrayType; inner = static_cast<ArrayType*>(inner)->element)
    ++levels;
  auto* named = inner && inner->kind == NodeKind::NamedType ? static_cast<NamedType*>(inner) : nullptr;
  if (!named || !named->sizeofOperand)
    return nullptr;
  Lookup l = impl.lookupTypeName(named, scope, &locals, 0, activeSubst, elementPacks, elementIndex);
  Decl* d = l.ambiguousWith ? nullptr : l.decl;
  if (!d || d->when || !((d->kind == NodeKind::ParamDecl && !static_cast<ParamDecl*>(d)->isPack) || (d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef))))
    return nullptr;
  const Ty* element = impl.declaredTypeOf(d, activeSubst, 0);
  for (size_t k = 0; k < levels && element && element->isKnown() && !types.isDependent(element); ++k)
  {
    element = types.unqualified(types.stripRef(element));
    if (element->kind == TyKind::Class)
      return array->asIndex;
    if (element->kind != TyKind::Array && element->kind != TyKind::Pointer)
      return nullptr;
    element = element->inner;
  }
  return nullptr;
}

// The parser read a template argument `f(a, b)` as a function type and as a call (FunctionType::asCall), not knowing what
// its names are, and templateArgument takes the call for a constant parameter. A name of the type reading that is no type (a
// function, a variable, an enumerator, a constant parameter: `Holder<std::size(values)>`, `At<Point(x)>`) leaves the call
// the one reading C++ has ([temp.arg] 2 prefers the type only where both are valid), so the walk takes it as the expression
// it is: its names resolved and typed, as the interpreter needs them to bind a reference parameter to a local array no
// constant expression reads. Until 2026-12-02 no walk took it: `std::Array<Height, std::size(curve_maps)>` of a function's
// local array was "a constant the compiler could not evaluate" (OpenTTD's tgp.cpp). A name this walk cannot say yet (one
// that depends on a parameter, one not declared) keeps the type's walk, as before.
auto GlobalScope::Impl::Walker::onlyCallReading(FunctionType* f) -> bool
{
  auto namesNoType = [&](Type* t)
  {
    for (;;)
      if (t && t->kind == NodeKind::PointerType)
        t = static_cast<PointerType*>(t)->pointee;
      else if (t && t->kind == NodeKind::LRefType)
        t = static_cast<LRefType*>(t)->referenced;
      else if (t && t->kind == NodeKind::RRefType)
        t = static_cast<RRefType*>(t)->referenced;
      else if (t && t->kind == NodeKind::ConstType)
        t = static_cast<ConstType*>(t)->inner;
      else if (t && t->kind == NodeKind::ArrayType)
        t = static_cast<ArrayType*>(t)->element;
      else
        break;
    auto* named = t && t->kind == NodeKind::NamedType ? static_cast<NamedType*>(t) : nullptr;
    if (!named || named->name.empty())
      return false;
    Lookup l = impl.lookupTypeName(named, scope, &locals, 0, activeSubst, elementPacks, elementIndex);
    Decl* d = l.ambiguousWith ? nullptr : l.decl;
    if (!d)
      return false;
    switch (d->kind)
    {
      case NodeKind::FunctionDecl:
      case NodeKind::ParamDecl:
      case NodeKind::EnumeratorDecl: return true;
      case NodeKind::VariableDecl: return !(d->flags & DF_Typedef);
      case NodeKind::TemplateParamDecl: return !static_cast<TemplateParamDecl*>(d)->isType;
      default: return false;
    }
  };
  if (namesNoType(f->result))
    return true;
  for (Decl* p : f->params)
    if (p && p->kind == NodeKind::ParamDecl && namesNoType(static_cast<ParamDecl*>(p)->type))
      return true;
  return false;
}

auto GlobalScope::Impl::Walker::markTextCapture(LambdaExpr* l, size_t mark) -> void
{
  if (!impl.textDecl() || !l->closure)
    return;
  auto outsideHoldsText = [&](Decl* d)
  {
    for (size_t i = 0; i < mark && i < locals.items.size(); ++i)
      if (locals.items[i].decl == d)
      {
        const Ty* t = locals.items[i].type ? locals.items[i].type : impl.declaredTypeOf(d, activeSubst, 0);
        return impl.holdsText(t);
      }
    return false;
  };
  bool holds = false;
  for (const LambdaCapture& cap : l->captures)
    if (!cap.decl && cap.symbol != UINT32_MAX)
      for (size_t i = std::min(mark, locals.items.size()); i-- > 0;)
        if (locals.items[i].symbol == cap.symbol)
        {
          holds = holds || outsideHoldsText(locals.items[i].decl);
          break;
        }
  if (!holds && l->body)
    forEachNode(l->body, [&](Node* n)
    {
      if (!holds && n->kind == NodeKind::NameExpr)
        if (Decl* d = static_cast<NameExpr*>(n)->resolved; d && (d->kind == NodeKind::ParamDecl || d->kind == NodeKind::VariableDecl))
          holds = outsideHoldsText(d);
    });
  if (holds)
    impl.markTextClosure(l->closure);
}

auto GlobalScope::Impl::Walker::reportTextError(uint32_t token, const std::string& message) -> void
{
  if (probing || !file)
    return;
  if (!file->isLibrary)
    impl.reportCheckerError(file, token, message);
  else if (activeSubst && requestFile && !requestFile->isLibrary)
    impl.reportCheckerError(requestFile, requestToken, message);
  // (else an instance the library asked for, which the program's own request reported)
}

auto GlobalScope::Impl::Walker::checkClosureTo(const Expr* value, const Ty* to, uint32_t token) -> void
{
  if (!value || !value->ty || !to || !impl.isTextClosure(value->ty) || inGenericTemplate())
    return;
  const Ty* target = types.unqualified(types.stripRef(to));
  if (target->kind == TyKind::Param || types.isDependent(target) || target == types.unqualified(types.stripRef(value->ty)))
    return;
  reportTextError(token, "a lambda capturing a Text cannot be stored (design.md 14)");
}

auto GlobalScope::Impl::Walker::checkClosureConversion(const Expr* value, const Ty* to, uint32_t token, bool assigned) -> void
{
  // Codegen took l2's closure for l1's, a call running l1's body on l2's captures, until B's commits of 2026-11-08
  // refused it there (Emitter::requireSameClosure, which stays behind this: B's note for D).
  if (probing || !value || !to || !file || file->isImported)
    return;
  if (value->kind == NodeKind::BraceInitExpr && static_cast<const BraceInitExpr*>(value)->args.size() == 1)
    value = static_cast<const BraceInitExpr*>(value)->args[0];
  const Ty* given = value ? value->ty : nullptr;
  if (!given || !given->isKnown() || !to->isKnown() || types.isDependent(given) || types.isDependent(to) || Impl::mentionsUnknown(given) ||
      Impl::mentionsUnknown(to))
    return;
  const Ty* from = types.unqualified(types.stripRef(given));
  const Ty* target = types.unqualified(types.stripRef(to));
  if (from == target || !Impl::lambdaOf(from) || !Impl::lambdaOf(target))
    return;
  const std::string why = ": each lambda's closure is a type of its own, with no conversion to another's ([expr.prim.lambda.closure] 1)";
  reportCheck(token, assigned             ? "a closure assigned another lambda's closure" + why
                     : to->isReference() ? "a reference to a closure bound to another lambda's closure" + why
                                         : "a closure initialised from another lambda's closure" + why);
}

auto GlobalScope::Impl::Walker::checkAggregateClosures(const BraceInitExpr* b, const Ty* to) -> void
{
  // Each element initializes the next member ([dcl.init.aggr] 4).
  if (probing || !b || !to || b->text || !b->designators.empty())
    return;
  const Ty* t = types.unqualified(types.stripRef(to));
  if (!t->isKnown() || t->kind != TyKind::Class || types.isDependent(t) || Impl::lambdaOf(t))
    return;
  ClassDecl* def = impl.classDefinition(t);
  if (!def || def->isTypedUnion || !def->bases.empty() || def->keyword == Kw::union_)
    return;
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor))
      return; // (no aggregate)
  Subst s = impl.substFor(t);
  size_t i = 0;
  for (Decl* m : membersRead(def))
  {
    if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef)) || static_cast<VariableDecl*>(m)->name.empty())
      continue;
    if (i >= b->args.size())
      break;
    if (const Ty* member = impl.declaredTypeOf(m, s.empty() ? nullptr : &s, 0); member && b->args[i])
      checkClosureConversion(b->args[i], member, b->args[i]->token);
    ++i;
  }
}

auto GlobalScope::Impl::Walker::textStored(const std::string& as) -> std::string
{
  return "a Text is valid only during the call that gives it, so it cannot be " + as + " (design.md 14)";
}

auto GlobalScope::Impl::Walker::checkOverrideNoexcept(FunctionDecl* f) -> void
{
  // [except.spec] 4: an overrider allows no exception its overridden function does not, whether
  // it says override or not. (A destructor's, implicit too: checkDestructorNoexcept.)
  if (probing || retypingElements || !file || file->isImported || (f->flags & (DF_Static | DF_Constructor | DF_Destructor)) || !f->templateParams.empty())
    return;
  Decl* cls = impl.owningClassOf(f);
  if (!cls || cls->kind != NodeKind::ClassDecl)
    return;
  const Ty* self = impl.selfType(cls);
  if (activeSubst)
    self = impl.substitute(self, *activeSubst);
  else if (inGenericTemplate())
    return;
  if (!self || !self->isKnown() || types.isDependent(self) || impl.isNoexcept(f, activeSubst) != std::optional<bool>(false))
    return;
  std::string key;
  if (FunctionDecl* base = impl.overriddenNoexcept(self, f, self, key, 0))
    impl.reportCheckerError(file, f->token, "this function overrides the noexcept function at " + impl.locationOf(base->file, base->token) + " and is not noexcept itself");
}

auto GlobalScope::Impl::Walker::checkDestructorNoexcept(ClassDecl* c) -> void
{
  // A class's own, every destructor of it having one exception specification; an instance's is checked
  // when the instance is laid out, as naming it does not instantiate it (collectVtables).
  if (probing || retypingElements || !file || file->isImported || !c->isDefinition || c->isClosure || c->isTypedUnion || c->bases.empty() || activeSubst || inGenericTemplate())
    return;
  const Ty* self = impl.selfType(c);
  const Ty* base = self && self->isKnown() && !types.isDependent(self) ? impl.destructorLoosens(self) : nullptr;
  if (!base)
    return;
  uint32_t at = c->token;
  for (Decl* m : membersRead(c))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Destructor))
      at = m->token;
  impl.reportCheckerError(file, at, Impl::destructorLoosensText(types.toString(self, &impl.symbols), types.toString(base, &impl.symbols)));
}

auto GlobalScope::Impl::Walker::checkDestructorRedeclared(FunctionDecl* f) -> void
{
  // `S::~S() noexcept(false) {}` of `~S();`: [except.spec] 4, by what each says or, with no specifier, the
  // implicit one's. A template's are compared by nothing here: clang neither.
  if (!(f->flags & DF_Destructor) || f->name.parts.size() < 2 || probing || retypingElements || !file || file->isImported || activeSubst || inGenericTemplate())
    return;
  Decl* cls = impl.owningClassOf(f);
  if (!cls || cls->kind != NodeKind::ClassDecl)
    return;
  const Ty* self = impl.selfType(cls);
  if (!self || !self->isKnown() || types.isDependent(self))
    return;
  auto says = [&](FunctionDecl* d) -> std::optional<bool>
  {
    if (d->flags & DF_Noexcept)
      return impl.isNoexcept(d, nullptr);
    std::optional<bool> parts = impl.destructorPartsMayThrow(self);
    return parts ? std::optional<bool>(!*parts) : std::nullopt;
  };
  for (Decl* m : membersRead(static_cast<ClassDecl*>(cls)))
    if (auto* d = static_cast<FunctionDecl*>(m); m != f && m->kind == NodeKind::FunctionDecl && (m->flags & DF_Destructor) && says(d) && says(f) && says(d) != says(f))
      impl.reportCheckerError(file, f->token, "this destructor says otherwise of noexcept than its declaration at " + Impl::locationOf(d->file, d->token));
}

auto GlobalScope::Impl::Walker::walkSwitchBody(Stmt* body) -> void
{
  if (!noImplicitFallthroughOn() || !body || body->kind != NodeKind::BlockStmt)
    return walkStmt(body);
  size_t mark = locals.mark(), savedBlock = blockLocals, savedScope = scopeLocals;
  blockLocals = mark;
  if (body != scopeBody)
    scopeLocals = mark;
  blockStarts.push_back(mark);
  for (Stmt* inner : static_cast<BlockStmt*>(body)->stmts)
  {
    if (inner && (inner->kind == NodeKind::CaseStmt || inner->kind == NodeKind::DefaultStmt))
      locals.pop(mark); // (the group before it ends: its names with it)
    walkStmt(inner);
  }
  blockStarts.pop_back();
  blockLocals = savedBlock;
  scopeLocals = savedScope;
  locals.pop(mark);
}

auto GlobalScope::Impl::Walker::checkPlacedInSwitch(Stmt* s) -> void
{
  if (!noImplicitFallthroughOn() || cSwitchBodies || activeSubst || probing || !file || file->isImported || !file->tokens || !s ||
      s->token >= file->tokens->size())
    return;
  const std::string rule = " (design.md \"No implicit fallthrough\")";
  if (s->kind == NodeKind::FallthroughStmt)
  {
    if ((*file->tokens)[s->token].is(P::LBracket))
      impl.reportCheckerError(file, s->token, "a case runs on into the next by `fallthrough;` alone: write `fallthrough;`, not `" +
                                                  Impl::spelledTokens(file, s->token, s->token + 5) + "`" + rule);
    else if (!placedFallthroughs.count(s))
      impl.reportCheckerError(file, s->token, "fallthrough; is the last statement of a case with another case after it, which it runs on into: not "
                                              "inside another statement, in the last case or outside a switch" + rule);
    return;
  }
  if (!switchLabels.count(s))
    impl.reportCheckerError(file, s->token, std::string(s->kind == NodeKind::CaseStmt ? "a case label" : "a default label") +
                                                " is a statement of its switch's body: nested in another statement it means nothing where every "
                                                "case ends with a break" + rule);
}

auto GlobalScope::Impl::Walker::checkCaseValues(Stmt* body) -> void
{
  // (Until 2026-11-08 no one asked: codegen gave LLVM a switch of two cases of one value, which it refuses, and the
  // evaluator took the first. A `for constexpr`'s labels are its elements', codegen's to tell.)
  if (probing || retypePath || !file || file->isImported || !body || body->kind != NodeKind::BlockStmt || (inGenericTemplate() && !activeSubst))
    return; // (retypePath: the instance's typing checked its labels)
  std::unordered_map<int64_t, uint32_t> seen; // a value, the token of its first label
  for (Stmt* s : static_cast<BlockStmt*>(body)->stmts)
  {
    if (!s || s->kind != NodeKind::CaseStmt || static_cast<CaseStmt*>(s)->rangeEnd)
      continue;
    auto* c = static_cast<CaseStmt*>(s);
    for (size_t k = 0; k <= c->moreValues.size(); ++k)
    {
      Expr* e = k == 0 ? c->value : c->moreValues[k - 1];
      std::optional<int64_t> v = e ? impl.constEval(e, ctx()) : std::nullopt;
      if (!v)
        continue;
      auto [first, fresh] = seen.emplace(*v, e->token);
      if (!fresh)
        reportCheck(e->token, "the case value " + std::to_string(*v) + " is a label of this switch already, at " + Impl::locationOf(file, first->second) +
                                  ": each value is one label's ([stmt.switch] 2)");
    }
  }
}

auto GlobalScope::Impl::Walker::checkCaseTypes(SwitchStmt* w) -> void
{
  // A label of another enum in a switch on an enum class, a kpp enum or a typed union's tag (`case Type::Item:` in a
  // switch on UpgradeIDBase::Tag, kovarex 2026-11-22) is an error, as C++'s scoped enum converts to no other type
  // ([stmt.switch] 2): it was compared by its number, and ran the case of whatever enumerator had it. Two C enums
  // keep C++'s meaning (each converts to its integer).
  if (probing || retypePath || !file || file->isImported || !w || !w->cond || !w->body || w->body->kind != NodeKind::BlockStmt ||
      uint8_t(w->cond->kind) < uint8_t(NodeKind::NameExpr) || (inGenericTemplate() && !activeSubst))
    return;
  const Ty* ct = static_cast<Expr*>(w->cond)->ty;
  if (!ct || !ct->isKnown() || types.isDependent(ct) || Impl::mentionsUnknown(ct))
    return;
  ct = types.unqualified(types.stripRef(ct));
  Decl* switched = ct->kind == TyKind::Enum ? ct->decl : nullptr;
  if (ct->kind == TyKind::Class)
    if (ClassDecl* u = impl.classDefinition(ct); u && u->isTypedUnion)
      switched = u->tagEnum;
  if (!switched || switched->kind != NodeKind::EnumDecl)
    return;
  auto scoped = [](Decl* d) { return d && d->kind == NodeKind::EnumDecl && (static_cast<EnumDecl*>(d)->isClass || static_cast<EnumDecl*>(d)->isKpp); };
  for (Stmt* s : static_cast<BlockStmt*>(w->body)->stmts)
  {
    if (!s || s->kind != NodeKind::CaseStmt)
      continue;
    auto* c = static_cast<CaseStmt*>(s);
    for (size_t k = 0; k <= c->moreValues.size() + (c->rangeEnd ? 1 : 0); ++k)
    {
      Expr* e = k == 0 ? c->value : k <= c->moreValues.size() ? c->moreValues[k - 1] : c->rangeEnd;
      const Ty* lt = e ? e->ty : nullptr;
      if (!lt || !lt->isKnown() || types.isDependent(lt) || Impl::mentionsUnknown(lt))
        continue;
      lt = types.unqualified(types.stripRef(lt));
      if (lt->kind != TyKind::Enum || !lt->decl || lt->decl == switched || !(scoped(switched) || scoped(lt->decl)))
        continue;
      reportCheck(e->token, "this case label is a " + types.toString(lt, &symbols, true) + ", and the switch is on " +
                                (ct->kind == TyKind::Enum ? types.toString(ct, &symbols, true) : "the tag of " + types.toString(ct, &symbols, true)) +
                                ": a label is a value of the switched enum ([stmt.switch] 2)");
    }
  }
}

auto GlobalScope::Impl::Walker::checkCaseEnds(Stmt* body, bool kppRules) -> void
{
  // The first step of no implicit fallthrough (design.md): what a case runs on into the next by is written, so
  // that the flip to an implicit break changes the meaning of nothing. Whether its end is reached, by the
  // statements alone, as the converter says it when it writes `fallthrough;`.
  if (activeSubst || probing || !file || file->isImported || !body || body->kind != NodeKind::BlockStmt)
    return;
  if (noImplicitFallthroughOn() && kppRules)
  {
    // Step 2, kpp's rule since the flip (no implicit fallthrough; off while converting, and C++ text's switches keep
    // step 1): every case ends with a break, each label beginning a group of its own (an empty one does nothing). Its
    // last `break;` (also as the last statement of a block that ends it) is an error naming its removal;
    // `fallthrough;` ending a group with another after it, a group of `fallthrough;` alone too, runs on into it
    // (rules 2 and 5).
    auto trailingBreak = [&](Stmt* last)
    {
      while (last && last->kind == NodeKind::BlockStmt && !static_cast<BlockStmt*>(last)->stmts.empty())
        last = static_cast<BlockStmt*>(last)->stmts[static_cast<BlockStmt*>(last)->stmts.size() - 1];
      if (last && last->kind == NodeKind::BreakStmt && file->tokens && last->token + 1 < file->tokens->size())
        impl.reportCheckerError(file, last->token, "every case ends with a break: remove `" + Impl::spelledTokens(file, last->token, last->token + 1) +
                                                       "` (design.md \"No implicit fallthrough\")");
    };
    Stmt* ending = nullptr; // the last statement since a label
    std::function<void(Span<Stmt*>)> groups = [&](Span<Stmt*> stmts)
    {
      for (Stmt* s : stmts)
      {
        if (!s || s->kind == NodeKind::EmptyStmt)
          continue;
        if (s->kind == NodeKind::CaseStmt || s->kind == NodeKind::DefaultStmt)
        {
          switchLabels.insert(s);
          if (ending && ending->kind == NodeKind::FallthroughStmt)
            placedFallthroughs.insert(ending);
          else
            trailingBreak(ending);
          ending = nullptr;
        }
        else if (s->kind == NodeKind::ForConstexprStmt)
        {
          // `for constexpr (...) case T::kind: ...`: each element's statements are written once.
          Stmt* each = static_cast<ForConstexprStmt*>(s)->body;
          if (each && each->kind == NodeKind::BlockStmt)
            groups(static_cast<BlockStmt*>(each)->stmts);
          else if (each && (each->kind == NodeKind::CaseStmt || each->kind == NodeKind::DefaultStmt))
          {
            switchLabels.insert(each);
            ending = nullptr;
          }
          else if (each)
            ending = each;
        }
        else
          ending = s;
      }
    };
    groups(static_cast<BlockStmt*>(body)->stmts);
    trailingBreak(ending); // (the last case's: no case after it, and a `fallthrough;` there is misplaced)
    return;
  }
  std::function<bool(Stmt*)> closes = [&](Stmt* s)
  {
    if (!s)
      return false;
    switch (s->kind)
    {
      case NodeKind::ReturnStmt: case NodeKind::BreakStmt: case NodeKind::ContinueStmt: case NodeKind::GotoStmt: case NodeKind::FallthroughStmt:
        return true;
      case NodeKind::ExprStmt:
        return static_cast<ExprStmt*>(s)->expr && static_cast<ExprStmt*>(s)->expr->kind == NodeKind::ThrowExpr;
      case NodeKind::BlockStmt:
      {
        auto* b = static_cast<BlockStmt*>(s);
        return !b->stmts.empty() && closes(b->stmts[b->stmts.size() - 1]);
      }
      case NodeKind::IfStmt:
        return static_cast<IfStmt*>(s)->else_ && closes(static_cast<IfStmt*>(s)->then) && closes(static_cast<IfStmt*>(s)->else_);
      default:
        return false;
    }
  };
  auto reportAt = [&](uint32_t token)
  {
    impl.reportCheckerError(file, token, "the case before this one runs on into it: end that case with `fallthrough;` to say so, or with `break;` (design.md, \"No implicit fallthrough\")");
  };
  Stmt* last = nullptr; // the last statement since a label
  std::function<void(Span<Stmt*>)> section = [&](Span<Stmt*> stmts)
  {
    for (Stmt* s : stmts)
    {
      if (!s || s->kind == NodeKind::EmptyStmt)
        continue;
      if (s->kind == NodeKind::CaseStmt || s->kind == NodeKind::DefaultStmt)
      {
        if (last && !closes(last))
          reportAt(s->token);
        last = nullptr;
      }
      else if (s->kind == NodeKind::ForConstexprStmt)
      {
        // `for constexpr (...) case T::kind: ...`: each element's statements are written once.
        Stmt* each = static_cast<ForConstexprStmt*>(s)->body;
        if (each && each->kind == NodeKind::BlockStmt)
          section(static_cast<BlockStmt*>(each)->stmts);
        else if (each)
          last = each->kind == NodeKind::CaseStmt || each->kind == NodeKind::DefaultStmt ? nullptr : each;
      }
      else
        last = s;
    }
  };
  section(static_cast<BlockStmt*>(body)->stmts);
}

auto GlobalScope::Impl::Walker::checkOverride(FunctionDecl* f) -> void
{
  checkOverrideNoexcept(f);
  checkDestructorRedeclared(f);
  // A function a base says `final` is overridden by none ([class.virtual] 4), whatever the overrider says
  // (`override`, `final` or neither). A class template's are its instances' (GlobalScope::checkInstanceStaticAsserts).
  if (!probing && !retypingElements && file && !file->isImported && !activeSubst && !inGenericTemplate() && f->name.parts.size() == 1 &&
      f->templateParams.empty() && !(f->flags & (DF_Static | DF_Constructor)))
    if (Decl* cls = impl.owningClassOf(f); cls && cls->kind == NodeKind::ClassDecl)
      if (const Ty* self = impl.selfType(cls); self && self->isKnown() && !types.isDependent(self))
      {
        const Ty* base = nullptr;
        if (FunctionDecl* closed = impl.finalOverridden(self, impl.overrideKey(f, self), &base))
        {
          impl.reportCheckerError(file, f->token, impl.finalOverrideMessage(f, closed, base, file));
          return;
        }
      }
  // (factorio: a stream deriving from OutStream kept `writeBytes(const char*, int) override` when the
  // library's sizes became unsigned, compiled, and writing to it called the base's pure function)
  // Required `override` (design.md 23b): one that overrides says so, `override` or `final` (Q6); a destructor
  // need not, a polymorphic class's being virtual (Q5), and an out-of-line definition cannot: the word is
  // its class's declaration's. A class template's are its instances' to tell, each by its arguments (Q7,
  // GlobalScope::checkInstanceStaticAsserts, which names the instance).
  bool unmarked = f->name.parts.size() == 1 && !(f->flags & (DF_Override | DF_Final | DF_Static | DF_Constructor | DF_Destructor));
  if ((!(f->flags & DF_Override) && !unmarked) || probing || retypingElements || !file || file->isImported || activeSubst || inGenericTemplate())
    return;
  Decl* cls = impl.owningClassOf(f);
  if (!cls || cls->kind != NodeKind::ClassDecl)
    return;
  const Ty* self = impl.selfType(cls);
  if (!self || !self->isKnown() || types.isDependent(self))
    return;
  std::optional<bool> overrides = impl.overridesVirtual(self, impl.overrideKey(f, self), 0);
  if (!overrides || *overrides != unmarked)
    return;
  const NamePart& n = f->name.last();
  std::string name = (f->flags & DF_Destructor) ? std::string("the destructor") : n.special ? std::string("this operator") : impl.debugName(n.symbol);
  uint32_t overrideToken = UINT32_MAX;
  std::string old = Impl::spelledTokens(file, f->token, Impl::declaratorEnd(file, f->token, &overrideToken));
  if (unmarked)
    impl.reportCheckerError(file, f->token, name + " overrides a virtual function: write `" + old + " override`, not `" + old + "`");
  else
    impl.reportCheckerError(file, overrideToken != UINT32_MAX ? overrideToken : f->token, name + " says override and overrides no virtual function: remove `override`");
}

auto GlobalScope::Impl::Walker::checkNotEqualOperator(FunctionDecl* f) -> void
{
  // `a != b` is only ever `!(a == b)`, C++20's rewrite, which kpp does for a class with only == (kovarex,
  // 2026-11-09, design.md 4): a written one returning bool can only repeat == or disagree with it. One returning
  // another type (a SIMD mask, an expression object) stays, decided so. Once per function, as written, never an
  // instance's: a member at its declaration in its class (an out-of-line definition is that one's), a free one or
  // a friend at its definition (a declaration without a body is the definition's).
  if (probing || retypingElements || activeSubst || !file || file->isImported || f->name.parts.size() != 1)
    return;
  const NamePart& n = f->name.last();
  if (n.special != 2 || n.opToken >= uint32_t(P::Count) || P(n.opToken) != P::NotEq)
    return;
  Decl* cls = impl.owningClassOf(f);
  bool member = cls && cls->kind == NodeKind::ClassDecl && !(f->flags & DF_Friend);
  if (!member && !f->body && !(f->flags & DF_Default))
    return;
  Type* written = f->trailingReturn ? f->trailingReturn : f->returnType;
  bool returnsBool = written && written->kind == NodeKind::BuiltinType && static_cast<BuiltinType*>(written)->keyword == Kw::bool_;
  if (!returnsBool && written && !Impl::astMentionsAuto(written))
    if (const Ty* ft = impl.declaredTypeOf(f, nullptr, 0); ft && ft->kind == TyKind::Function && ft->inner && ft->inner->isKnown())
      returnsBool = types.unqualified(types.stripRef(ft->inner))->kind == TyKind::Bool; // (a bool by another name)
  if (returnsBool)
    impl.reportCheckerError(file, f->token, "operator!= returning bool is not declared in kpp: write only ==; a != b is !(a == b)");
}

static const Ty* explicitTypeOf(TypeTable& types, const Ty* t);

auto GlobalScope::Impl::Walker::checkPrivateOperatorBypassed(FunctionDecl* f) -> void
{
  // A library template's instance is one for the program, made from its template's file, and does not see a file's
  // private operators (kovarex, 2026-12-05: kpp/private_operator_of_a_global_class_in_an_instance_made_in_its_file_is_error).
  // Where it takes their operands without them, the instance (std::find, std::sort, check(a == b)) calls another
  // operator than the file's own code: until 2026-12-06 silently (a struct Point's private operator== comparing x
  // alone: `points[0] == Point(1, 9)` true, `std::find` found nothing by the implicit ==; a private operator< hiding a
  // global one: `std::sort` ordered by the global one). Asked as the instance asks, from the global scope with the
  // file's private names out of sight; an operand of a type private to the file brings them back, as a function's
  // argument-dependent lookup has it (operandScopeOf), and what it finds then is the file's own. Once per function, at
  // its definition, never an instance's.
  if (probing || retypingElements || activeSubst || !file || file->isImported || !f->filePrivate || (f->flags & DF_Friend) || f->name.parts.size() != 1)
    return;
  const NamePart& n = f->name.last();
  if (n.special != 2 || n.opToken >= uint32_t(P::Count) || (!f->body && !(f->flags & DF_Default)) || impl.owningClassOf(f))
    return;
  P op = P(n.opToken);
  size_t arity = f->params.size();
  if (arity < 1 || arity > 2 || op == P::Assign)
    return;
  Scope* own = impl.privateScopeFor(scope, &locals);
  if (!own || !own->parent)
    return;
  std::string spelling(punctuatorSpelling(op));
  // The operands as an instance has them: an lvalue of each parameter's type, an xvalue for an rvalue reference.
  std::vector<const Ty*> operands;
  std::string shown;
  bool known = true, privateOperand = false;
  for (Decl* p : f->params)
  {
    const Ty* t = impl.declaredTypeOf(p, nullptr, 0);
    const Ty* s = t ? types.unqualified(types.stripRef(t)) : nullptr;
    if (!s || !s->isKnown() || types.isDependent(s) || Impl::mentionsUnknown(s))
      known = false;
    if (s && (s->kind == TyKind::Class || s->kind == TyKind::Enum))
      for (Decl* d = s->decl; d && d->kind != NodeKind::NamespaceDecl; d = d->parent)
        if (d->filePrivate && d->file == f->file)
          privateOperand = true;
    shown += std::string(shown.empty() ? "" : " and ") + (s ? types.toString(s, &symbols) : std::string("?"));
    operands.push_back(!s ? nullptr : t->kind == TyKind::RRef ? types.rref(s) : types.lref(s));
  }
  // A template's operands are known for its instances alone: whether an instance takes them without it is not known
  // at its declaration (Box<T>'s implicit == for a Box<i32>).
  if (!f->templateParams.empty())
  {
    if (!privateOperand)
      impl.reportCheckerError(file, f->token, "the private operator template " + spelling + " for " + shown +
                                                  " may not be what a library template's instance calls (std::find, std::sort, check(a == b)): it does not see a"
                                                  " file's private operators, and whether the operands compare without it is known only for its instances;"
                                                  " make it global, or give it a name of its own, which a lambda passes to the library (design.md 15)");
    return;
  }
  if (!known)
    return;
  const Ty* l = operands[0];
  const Ty* r = arity == 2 ? operands[1] : nullptr;
  const Ty* ls = types.stripRef(l);
  const Ty* rs = r ? types.stripRef(r) : nullptr;
  bool postfix = (op == P::PlusPlus || op == P::MinusMinus) && arity == 2;
  bool comparison = op == P::EqEq || op == P::NotEq || op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq || op == P::Spaceship;
  auto ownFunction = [&](FunctionDecl* g) { return g && g->filePrivate && g->file == f->file; };
  auto named = [&](FunctionDecl* g, bool member)
  {
    const NamePart& gn = g->name.last();
    std::string gs(gn.special == 2 && gn.opToken < uint32_t(P::Count) ? punctuatorSpelling(P(gn.opToken)) : std::string_view("?"));
    return std::string(member ? "the member operator" : "the operator") + gs + " at " + impl.locationOf(g->file, g->token);
  };
  std::string what; // what the instance calls instead, and whether it is a function (else built in: the advice differs)
  bool function = false;
  {
    bool savedProbing = probing;
    uint32_t savedProbeErrors = probeErrors;
    Scope* savedScope = scope;
    const ParsedFile* savedWrittenIn = locals.writtenIn;
    const ParsedFile* savedLookupFile = lookupFile;
    FunctionDecl* savedChosen = operatorChosen;
    bool savedIsMember = operatorIsMember;
    OperatorCall savedCall = operatorCall;
    FunctionDecl* savedRewritten = rewrittenChosen;
    bool savedRewrittenMember = rewrittenMember, savedRewrittenReversed = rewrittenReversed;
    std::string savedMissing = missingComparison;
    probing = true;
    scope = own->parent;
    locals.writtenIn = nullptr;
    lookupFile = nullptr;
    if (ls->kind == TyKind::Class || (rs && rs->kind == TyKind::Class))
    {
      const Ty* t = arity == 1 ? overloadedOperator(op, ls, nullptr, f->token, 1, false, l)
                               : overloadedOperator(op, ls, postfix ? types.intType() : r, f->token, 2, false, l);
      if (t && operatorCall == OperatorCall::Function && operatorChosen)
      {
        if (!ownFunction(operatorChosen))
          what = named(operatorChosen, operatorIsMember), function = true;
      }
      else if (t && operatorCall == OperatorCall::Rewritten && rewrittenChosen)
      {
        if (!ownFunction(rewrittenChosen))
          what = named(rewrittenChosen, rewrittenMember) + (rewrittenReversed ? ", its operands reversed" : ""), function = true;
      }
      else if (t && operatorCall == OperatorCall::Rewritten)
        what = types.toString(ls, &symbols) + "'s implicit == (design.md 31)";
      else if (t && operatorCall == OperatorCall::Builtin && op != P::Assign && op != P::AndAnd && op != P::OrOr && op != P::Bang)
        what = "the built-in " + spelling;
      else if ((!t || operatorCall == OperatorCall::Builtin) && (op == P::AndAnd || op == P::OrOr || op == P::Bang))
      {
        // (overloadedOperator's bool for any class: the built-in one where the operands convert to bool)
        const Ty* lc = nullptr, *rc = nullptr;
        bool ambiguous = false;
        if (impl.builtinOperands(op, impl.conversionObject(l), r ? impl.conversionObject(r) : nullptr, &lc, &rc, &ambiguous))
          what = "the built-in " + spelling + " on the operands' conversions";
      }
      else if (!t && comparison && rs && typedUnionOf(ls) && types.unqualified(rs) == types.unqualified(ls))
        what = types.toString(ls, &symbols) + "'s own " + spelling + " (its alternative, then its value: design.md 8.5)";
      else if (!t && (op == P::EqEq || op == P::NotEq) && rs &&
               ((typedUnionOf(ls) && rs->kind == TyKind::Enum) || (typedUnionOf(rs) && ls->kind == TyKind::Enum)))
        what = "the typed union's comparison with its tag (design.md 8.5)";
      else if (!t && op != P::PlusPlus && op != P::MinusMinus && !isAssignmentOp(op))
      {
        const Ty* lc = nullptr, *rc = nullptr;
        bool ambiguous = false;
        if (impl.builtinOperands(op, impl.conversionObject(l), r ? impl.conversionObject(r) : nullptr, &lc, &rc, &ambiguous))
          what = "the built-in " + spelling + " on the operands' conversions";
      }
    }
    else if (ls->kind == TyKind::Enum || (rs && rs->kind == TyKind::Enum))
    {
      FunctionDecl* chosen = nullptr;
      bool isMember = false;
      const Ty* t = arity == 1 || postfix ? enumUnaryOperator(op, postfix, l, f->token, &chosen, &isMember) : enumOperator(op, l, r, f->token, &chosen, &isMember);
      const Ty* explicitType = explicitTypeOf(types, ls);
      if (explicitType && static_cast<EnumDecl*>(explicitType->decl)->enumerators.size())
        explicitType = nullptr;
      bool explicitArithmetic = explicitType && rs &&
                                (((op == P::Plus || op == P::Minus || op == P::Star || op == P::Slash || op == P::Percent || op == P::Amp ||
                                   op == P::Pipe || op == P::Caret) &&
                                  explicitTypeOf(types, rs) == explicitType) ||
                                 op == P::Shl || op == P::Shr);
      if (t && chosen)
      {
        if (!ownFunction(chosen))
          what = named(chosen, isMember), function = true;
      }
      else if (explicitArithmetic || (comparison && explicitType && explicitTypeOf(types, rs) == explicitType))
        what = "the explicit type's built-in " + spelling + " (design.md 33)";
      else if (!postfix && op != P::PlusPlus && op != P::MinusMinus && !isAssignmentOp(op) && impl.builtinOperatorTakes(op, ls, rs))
        what = "the built-in " + spelling + " of the enumeration";
    }
    probing = savedProbing;
    probeErrors = savedProbeErrors;
    scope = savedScope;
    locals.writtenIn = savedWrittenIn;
    lookupFile = savedLookupFile;
    operatorChosen = savedChosen;
    operatorIsMember = savedIsMember;
    operatorCall = savedCall;
    rewrittenChosen = savedRewritten;
    rewrittenMember = savedRewrittenMember;
    rewrittenReversed = savedRewrittenReversed;
    missingComparison = savedMissing;
  }
  if (what.empty())
    return;
  impl.reportCheckerError(file, f->token, "the private operator" + spelling + " for " + shown +
                                              " is not what a library template's instance calls (std::find, std::sort, check(a == b)): it does not see a"
                                              " file's private operators, and calls " + what + " instead; " +
                                              (function ? "give this one a name of its own, which a lambda passes to the library (design.md 15)"
                                                        : "make it global, which instances call, or give it a name of its own, which a lambda passes to the library"
                                                          " (design.md 15)"));
}

auto GlobalScope::Impl::Walker::checkAbstractObject(VariableDecl* v, const Ty* declared) -> void
{
  // (factorio: a stream whose writeBytes no longer overrode the pure one was made, and writing to it
  // called the pure function)
  if (!declared || probing || retypingElements || !file || file->isImported || (v->flags & (DF_Extern | DF_Typedef)))
    return;
  const Ty* t = types.unqualified(declared);
  while (t->kind == TyKind::Array)
    t = types.unqualified(t->inner);
  if (t->kind != TyKind::Class || !t->isKnown() || types.isDependent(t) || impl.containsAuto(t) || Impl::mentionsUnknown(t))
    return;
  std::optional<bool> abstract;
  if (bodyOf)
    abstract = impl.abstractClass(t, {}); // a local: what the function's walk reads
  else
  {
    // A declaration outside a function body (a global, a static or data member, a class
    // instance's member) records nothing of what the check reads: a compile server emits the
    // initializer of a global whose walk read an edited name again, and a data member or a
    // constant has none to emit (incremental 44: Frame's `Shape inner;` read Shape's members, and
    // a layout edit of Shape built the program in full). A member list read outside any unit
    // (RecordInto(nullptr)) would build an edit of its class from scratch, so the reads go to a
    // list of their own, dropped; an error stays the declaration's. An edit that makes the class
    // abstract is reported when the declaration is walked again, by a new process at the latest.
    Dependencies dropped;
    RecordInto into(&dropped);
    if (recordingDependencies)
      reportingUnit = into.savedReporting;
    abstract = impl.abstractClass(t, {});
  }
  if (abstract && *abstract)
    impl.reportCheckerError(file, v->token, "an object of the abstract class " + types.toString(t, &impl.symbols) +
                                                " (a pure virtual function of it or of a base that nothing overrides)");
}

auto GlobalScope::Impl::Walker::checkTextSignature(FunctionDecl* f) -> void
{
  if (probing || !impl.textDecl() || activeSubst)
    return; // (an instance's parameters are its template's, `const T& a` a Text where the template has none)
  const Ty* ft = impl.declaredTypeOf(f, nullptr, 0);
  if (!ft || ft->kind != TyKind::Function)
    return;
  bool generic = inGenericTemplate();
  // (an operator's or a conversion's last part names no symbol)
  std::string fname = !f->name.empty() && f->name.last().symbol != UINT32_MAX ? std::string(symbols.name(f->name.last().symbol)) : std::string();
  for (size_t i = 0; i < f->params.size() && i < ft->args.size(); ++i)
  {
    auto* p = static_cast<ParamDecl*>(f->params[i]);
    std::string name = p->name != UINT32_MAX ? std::string(symbols.name(p->name)) : std::to_string(i + 1);
    if (impl.isText(ft->args[i]))
    {
      if (i + 1 != f->params.size())
        reportTextError(p->token, "the Text parameter " + name + " takes the remaining arguments, so it must be the last parameter (design.md 14)");
      if (p->defaultValue)
        reportTextError(p->token, "the Text parameter " + name +
                                    " takes the remaining arguments, so it has no default argument; no arguments make an empty Text (design.md 14)");
      if (f->flags & DF_ExternC)
        reportTextError(p->token, "a Text parameter cannot be passed from C: " + fname + " is extern \"C\" (design.md 14)");
    }
    else if (!generic && impl.holdsText(ft->args[i]) && types.unqualified(types.stripRef(ft->args[i]))->kind == TyKind::Pointer)
      reportTextError(p->token, textStored("pointed to"));
  }
  // (A template's instance passes one on, `move(closure)`, as the function it is written in does.)
  if (!generic && ft->inner && impl.holdsText(ft->inner))
    reportTextError(f->token, textStored("the result of " + (fname.empty() ? std::string("an operator") : fname)));
  // `void appendTo(const Meters& m, String& out)` outside a class: a free appendTo the
  // program writes would never be called (design.md 14: the member is the one form).
  if (file && !file->isLibrary && f->name.parts.size() == 1 && fname == "appendTo" &&
      !impl.owningClassOf(f) && !(f->flags & DF_Friend))
    reportTextError(f->token, "appendTo is a member: write `void appendTo(String& out) const` in the type, not a free function (design.md 14)");
}

auto GlobalScope::Impl::Walker::checkTextVariable(VariableDecl* v, const Ty* declared) -> void
{
  if (probing || !declared || !impl.holdsText(declared) || inGenericTemplate() || v->name.empty())
    return;
  std::string name(symbols.name(v->name.last().symbol));
  bool member = v->parent && v->parent->kind == NodeKind::ClassDecl && !(v->flags & DF_Static);
  bool local = bodyOf && !member && !(v->flags & (DF_Static | DF_Extern | DF_ThreadLocal));
  if (member)
    reportTextError(v->token, textStored("the type of the data member " + name));
  else if (!local)
    reportTextError(v->token, textStored("the type of the variable " + name));
  else if (types.unqualified(types.stripRef(declared))->kind == TyKind::Pointer)
    reportTextError(v->token, textStored("pointed to"));
  else if (const Ty* c = types.unqualified(types.stripRef(declared)); c->kind == TyKind::Class && !impl.isText(c) && c->decl &&
                                                                     c->decl->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(c->decl)->name.empty())
    reportTextError(v->token, textStored("an argument of " + std::string(symbols.name(static_cast<ClassDecl*>(c->decl)->name.last().symbol))));
  else if (impl.isText(declared) && (!v->init || !v->init->ty || !impl.isText(v->init->ty) ||
                                     (v->init->kind == NodeKind::BraceInitExpr && !static_cast<BraceInitExpr*>(v->init)->text)))
    reportTextError(v->token, "a Text is made only by passing arguments to a Text parameter (design.md 14)");
}

auto GlobalScope::Impl::Walker::packText(Span<Expr*>& args, FunctionDecl* f, uint32_t token) -> void
{
  if (f && impl.namesTextLast(f))
    packTextAt(args, impl.textParameterOf(impl.declaredTypeOf(f, nullptr, 0)), token);
}

auto GlobalScope::Impl::Walker::packTextThrough(Span<Expr*>& args, const Ty* callee, uint32_t token) -> void
{
  const Ty* t = callee ? types.unqualified(types.stripRef(callee)) : nullptr;
  if (t && t->kind == TyKind::Pointer && t->inner)
    t = types.unqualified(t->inner);
  if (t && (t->kind == TyKind::Lambda || t->kind == TyKind::Function) && !t->args.empty() && !t->variadic && impl.isText(t->args[t->args.size() - 1]))
    packTextAt(args, t->args.size() - 1, token);
  // A brace list for a parameter of a class (`buildAction({position, BuildMode::Forced})` through a pointer): its values
  // by type where no constructor takes them by position (design.md 32), as a named function's (checkExplicitArguments).
  if (t && t->kind == TyKind::Function)
    for (size_t i = 0; i < args.size() && i < t->args.size(); ++i)
      if (args[i] && args[i]->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(args[i])->designators.empty() &&
          !static_cast<BraceInitExpr*>(args[i])->text)
        arrangeConstructionByType(t->args[i], static_cast<BraceInitExpr*>(args[i])->args, args[i]->token);
}

auto GlobalScope::Impl::Walker::packTextAt(Span<Expr*>& args, size_t k, uint32_t token) -> void
{
  if (k == SIZE_MAX || args.size() < k)
    return;
  if (args.size() == k + 1 && args[k] &&
      ((args[k]->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(args[k])->text) || (args[k]->ty && impl.isText(args[k]->ty))))
    return;
  // An argument before the Text of no known type yet: the overload, and so where its Text starts, is not decided. A for
  // constexpr's body walked before its elements are bound chose println(FILE*, Text) for `println(e.name)`, packing the
  // Text of nothing after e.name, which each element's walk then took for a piece (2026-11-26: "a brace list is no
  // piece of a Text").
  for (size_t i = 0; i < k && i < args.size(); ++i)
    if (args[i] && (!args[i]->ty || !args[i]->ty->isKnown()))
      return;
  bool known = true;
  auto check = [&](Expr* a, const Ty* t)
  {
    TextPieceKind piece = impl.textPieceOf(a, t);
    if (!piece.error.empty())
    {
      if (!probing)
        impl.reportCheckerError(file, a->token, piece.error);
      known = false;
    }
    else if (!piece.thunk)
      known = false;
  };
  for (size_t i = k; i < args.size(); ++i)
  {
    Expr* a = args[i];
    if (!a || isEmptyExpansion(a))
      continue;
    if (a->kind == NodeKind::BraceInitExpr)
    {
      if (!probing)
        impl.reportCheckerError(file, a->token, "a brace list is no piece of a Text: it has no type (design.md 14)");
      known = false;
      continue;
    }
    bool expansion = a->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(a)->isKeyword && static_cast<UnaryExpr*>(a)->postfix &&
                     P(static_cast<UnaryExpr*>(a)->op) == P::Ellipsis;
    if (a->ty && a->ty->kind == TyKind::Pack && !expansion)
    {
      // `(r.append(text(rest)), ...)`: one element of the pack per expansion of the pattern, typed
      // (and its overload chosen: text(int) before text(Text)) where the pattern expands, never
      // the whole pack packed into one Text.
      known = false;
      continue;
    }
    if (a->ty && a->ty->kind == TyKind::Pack)
      for (const Ty* e : a->ty->args)
        check(a, e);
    else
      check(a, a->ty);
  }
  const Ty* text = impl.textType();
  if (!known || !text || !ownsNodes())
    return;
  Arena& arena = impl.instanceArena();
  auto* packed = arena.make<BraceInitExpr>();
  packed->kind = NodeKind::BraceInitExpr;
  packed->token = k < args.size() ? args[k]->token : token;
  packed->args = Span<Expr*>{arena.array(args.data + k, args.size() - k), uint32_t(args.size() - k)};
  packed->text = true;
  record(packed, text);
  std::vector<Expr*> all(args.begin(), args.begin() + k);
  all.push_back(packed);
  noteRewrite(args);
  args = Span<Expr*>{arena.array(all.data(), all.size()), uint32_t(all.size())};
}

auto GlobalScope::Impl::Walker::insideConsteval() const -> bool
{
  if (initializersOf && (initializersOf->flags & DF_Consteval))
    return true;
  for (Decl* d = bodyOf; d; d = d->parent)
    if (d->kind == NodeKind::FunctionDecl && (d->flags & DF_Consteval))
      return true;
  return false;
}

auto GlobalScope::Impl::Walker::immediateFails(const std::function<std::optional<ConstValue>()>& evaluate, std::string& why) -> bool
{
  bool outerExact = impl.exactLayoutOnly, outerNeeded = impl.layoutNeeded;
  impl.exactLayoutOnly = true;
  impl.layoutNeeded = false;
  impl.constWhy().clear();
  const FunctionDecl* outerBody = impl.constBodyOf;
  impl.constBodyOf = bodyOf; // (the function a `caller` default's call is written in)
  std::optional<ConstValue> v = evaluate();
  impl.constBodyOf = outerBody;
  why = v ? std::string() : impl.constWhy();
  bool needed = impl.layoutNeeded;
  impl.exactLayoutOnly = outerExact;
  impl.layoutNeeded = outerNeeded;
  return !v && !needed;
}

auto GlobalScope::Impl::Walker::checkImmediate(FunctionDecl* f, uint32_t token, const std::function<std::optional<ConstValue>()>& evaluate) -> void
{
  if (!f || !(f->flags & DF_Consteval) || probing || inGenericTemplate() || insideConsteval() || inDefaultArgument || f->name.empty() || !file)
    return;
  std::string why;
  if (!immediateFails(evaluate, why))
    return;
  std::string name = f->name.last().symbol != UINT32_MAX ? std::string(symbols.name(f->name.last().symbol)) : std::string("operator");
  if (f->flags & DF_Constructor)
    name += "::" + name;
  reportTextError(token, "the call of consteval " + name + " is no constant" + (why.empty() ? std::string() : ": " + why));
}

auto GlobalScope::Impl::Walker::checkImmediateConversion(Expr* arg, const Ty* param) -> void
{
  const Ty* cls = param ? types.unqualified(types.stripRef(param)) : nullptr;
  if (!arg || !arg->ty || !cls || cls->kind != TyKind::Class || types.isDependent(cls) || !cls->isKnown() || impl.isText(cls))
    return;
  if (types.unqualified(types.stripRef(arg->ty)) == cls)
    return;
  Scope* s = impl.classScopeOf(cls);
  if (!s || !s->owner || s->owner->kind != NodeKind::ClassDecl)
    return;
  std::vector<FunctionDecl*> ctors;
  bool immediate = false;
  for (Decl* m : membersRead(static_cast<ClassDecl*>(s->owner)))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor) && !(m->flags & DF_Delete))
    {
      ctors.push_back(static_cast<FunctionDecl*>(m));
      immediate = immediate || (m->flags & DF_Consteval);
    }
  if (!immediate)
    return;
  Subst subst = impl.substFor(cls);
  bool ambiguous = false;
  FunctionDecl* ctor = impl.chooseAmong(ctors, {argumentType(arg, arg->ty, types)}, subst.empty() ? nullptr : &subst, nullptr, ambiguous);
  if (!ctor || ambiguous || !(ctor->flags & DF_Consteval))
    return;
  checkImmediate(ctor, arg->token, [&]() -> std::optional<ConstValue>
  {
    std::optional<ConstValue> value = impl.constValue(arg, ctx(), 0);
    if (!value)
      return std::nullopt;
    if (ctor->templateParams.empty())
      return impl.constRunConstructor(ctor, cls, {*value}, 0);
    // (a constructor template, `template <int32 N> consteval TCheckedFormatStringPrivate(const CharType (&Fmt)[N])`,
    // Unreal's format check: its parameters as the argument deduces them, as the evaluator's construction does; it ran
    // with N unbound, no constant)
    Subst own = subst;
    impl.deduceCall(ctor, impl.declaredTypeOf(ctor, subst.empty() ? nullptr : &subst, 0), {argumentType(arg, arg->ty, types)}, own);
    if (!impl.fillDefaultTemplateArgs(ctor, own))
      return std::nullopt;
    for (Decl* p : ctor->templateParams)
      if (const Ty* bound = own.find(p); !bound || !bound->isKnown() || types.isDependent(bound))
        return std::nullopt;
    return impl.constRunConstructor(ctor, cls, {*value}, 0, &own);
  });
}

auto GlobalScope::Impl::Walker::pieceCount(Span<Expr*> args, size_t k) -> size_t
{
  if (args.size() == k + 1 && args[k] &&
      ((args[k]->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(args[k])->text) || (args[k]->ty && impl.isText(args[k]->ty))))
    return SIZE_MAX;
  size_t n = 0;
  for (size_t i = k; i < args.size(); ++i)
  {
    Expr* a = args[i];
    if (!a || isEmptyExpansion(a))
      continue;
    bool expansion = a->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(a)->isKeyword && static_cast<UnaryExpr*>(a)->postfix &&
                     P(static_cast<UnaryExpr*>(a)->op) == P::Ellipsis;
    if (a->ty && a->ty->kind == TyKind::Pack)
    {
      if (!expansion)
        return SIZE_MAX;
      n += a->ty->args.size();
    }
    else if (expansion || !a->ty || !a->ty->isKnown())
      return SIZE_MAX;
    else
      ++n;
  }
  return n;
}

auto GlobalScope::Impl::Walker::checkTextPieces(FunctionDecl* f, const Ty* ft, Span<Expr*> args) -> void
{
  if (probing || inGenericTemplate() || insideConsteval() || !file || !ft || ft->kind != TyKind::Function)
    return;
  size_t k = impl.textParameterOf(impl.declaredTypeOf(f, nullptr, 0));
  if (k == SIZE_MAX || k == 0 || k > ft->args.size() || args.size() < k)
    return;
  const Ty* cls = types.unqualified(types.stripRef(ft->args[k - 1]));
  if (!cls || cls->kind != TyKind::Class || types.isDependent(cls) || !cls->isKnown())
    return;
  Scope* s = impl.classScopeOf(cls);
  if (!s || !s->owner || s->owner->kind != NodeKind::ClassDecl)
    return;
  if (checkPiecesSymbol == UINT32_MAX)
    checkPiecesSymbol = impl.symbols.intern("checkPieces");
  FunctionDecl* check = nullptr;
  std::vector<FunctionDecl*> ctors;
  for (Decl* m : membersRead(static_cast<ClassDecl*>(s->owner)))
    if (m->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(m)->name.empty() && static_cast<FunctionDecl*>(m)->name.last().symbol == checkPiecesSymbol)
      check = static_cast<FunctionDecl*>(m);
    else if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor) && !(m->flags & DF_Delete))
      ctors.push_back(static_cast<FunctionDecl*>(m));
  Expr* arg = args[k - 1];
  if (!check || !arg)
    return;
  if (!(check->flags & DF_Consteval) || check->params.size() != 1)
  {
    reportTextError(arg->token, "checkPieces of " + types.toString(cls, &symbols) + " is not `consteval void checkPieces(ContainerSize pieces) const` (design.md 14)");
    return;
  }
  size_t n = pieceCount(args, k);
  if (n == SIZE_MAX)
    return;
  Subst subst = impl.substFor(cls);
  const Ty* countTy = impl.declaredTypeOf(check->params[0], subst.empty() ? nullptr : &subst, 0);
  // One evaluation builds the argument's object and runs checkPieces on it, so that what the
  // object or a thrown exception holds (a message built in a String) lives until the end.
  bool built = false;
  std::string why;
  bool fails = immediateFails([&]() -> std::optional<ConstValue>
  {
    return impl.constOutermost([&]() -> std::optional<ConstValue>
    {
      std::optional<ConstValue> value = impl.constValue(arg, ctx(), 0);
      if (!value)
        return std::nullopt;
      if (arg->ty && types.unqualified(types.stripRef(arg->ty)) != cls)
      {
        bool ambiguous = false;
        FunctionDecl* ctor = impl.chooseAmong(ctors, {argumentType(arg, arg->ty, types)}, subst.empty() ? nullptr : &subst, nullptr, ambiguous);
        if (!ctor || ambiguous)
          return std::nullopt;
        value = impl.constRunConstructor(ctor, cls, {*value}, 0);
        if (!value)
          return std::nullopt;
      }
      built = true;
      std::optional<ConstValue> self = value;
      return impl.constCallOn(check, subst, {ConstValue::integer(int64_t(n), countTy)}, &self, 0);
    }, 0);
  }, why);
  // (an argument that is no constant here is not checked; a consteval constructor's own failure
  // is reported by its check)
  if (fails && built)
    reportTextError(arg->token, types.toString(cls, &symbols) + " does not take " + std::to_string(n) + (n == 1 ? " piece" : " pieces") +
                                    (why.empty() ? std::string() : ": " + why) + " (design.md 14)");
}

auto GlobalScope::Impl::Walker::textConstructor(const Ty* cls, Span<Expr*> args) -> FunctionDecl*
{
  cls = cls ? types.unqualified(types.stripRef(cls)) : nullptr;
  if (!cls || cls->kind != TyKind::Class || !cls->isKnown() || types.isDependent(cls))
    return nullptr;
  Scope* s = impl.classScopeOf(cls);
  if (!s || !s->owner || s->owner->kind != NodeKind::ClassDecl)
    return nullptr;
  std::vector<FunctionDecl*> ctors;
  bool any = false;
  for (Decl* m : membersRead(static_cast<ClassDecl*>(s->owner)))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor) && !(m->flags & DF_Delete))
    {
      ctors.push_back(static_cast<FunctionDecl*>(m));
      any = any || impl.namesTextLast(static_cast<FunctionDecl*>(m));
    }
  if (!any)
    return nullptr;
  Subst subst = impl.substFor(cls);
  bool ambiguous = false;
  FunctionDecl* f = impl.chooseAmong(ctors, argTypesOf(args), subst.empty() ? nullptr : &subst, nullptr, ambiguous);
  return f && !ambiguous && impl.namesTextLast(f) ? f : nullptr;
}

auto GlobalScope::Impl::Walker::arrangeByType(Span<Expr*>& args, uint32_t token) -> bool
{
  const Impl::ArgumentsByType& by = impl.lastArgumentsByType;
  if ((!by.chosen && !by.memberwise) || by.params.size() != by.argumentOf.size() || !ownsNodes())
    return false;
  // The values the arguments stand for, as argTypesOf lists them (argumentOf's indices): an expansion of a pack, element by
  // element, each a PackElementExpr of its pattern, which must name the pack once and do nothing else (a forward, a move,
  // the name), so that the elements apart are what the expansion would give.
  std::vector<Expr*> slots;
  for (Expr* a : args)
  {
    if (isEmptyExpansion(a))
      continue;
    bool expansion = a && a->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(a)->isKeyword && static_cast<UnaryExpr*>(a)->postfix &&
                     P(static_cast<UnaryExpr*>(a)->op) == P::Ellipsis;
    if (expansion && (!a->ty || a->ty->kind != TyKind::Pack))
      return false; // (an expansion whose elements this walk does not know)
    if (a && a->ty && a->ty->kind == TyKind::Pack)
    {
      if (a->kind != NodeKind::UnaryExpr || static_cast<UnaryExpr*>(a)->isKeyword || !static_cast<UnaryExpr*>(a)->postfix ||
          P(static_cast<UnaryExpr*>(a)->op) != P::Ellipsis || !simplePackPattern(static_cast<UnaryExpr*>(a)->operand))
        return false;
      Expr* pattern = static_cast<UnaryExpr*>(a)->operand;
      for (size_t k = 0; k < a->ty->args.size(); ++k)
      {
        auto* element = impl.instanceArena().make<PackElementExpr>();
        element->kind = NodeKind::PackElementExpr;
        element->token = a->token;
        element->pattern = pattern;
        element->index = uint32_t(k);
        record(element, a->ty->args[k]);
        slots.push_back(element);
      }
      continue;
    }
    slots.push_back(a);
  }
  for (int32_t j : by.argumentOf)
    if (j >= 0 && size_t(j) >= slots.size())
      return false;
  // (a member-wise construction gets a value for every member, as codegen takes one beside constructors: design.md 30)
  size_t end = by.memberwise ? by.argumentOf.size() : 0;
  for (size_t k = 0; k < by.argumentOf.size(); ++k)
    if (by.argumentOf[k] >= 0)
      end = std::max(end, k + 1);
  Arena& arena = impl.instanceArena();
  std::vector<Expr*> arranged;
  for (size_t k = 0; k < end; ++k)
  {
    if (by.argumentOf[k] >= 0)
    {
      arranged.push_back(slots[size_t(by.argumentOf[k])]);
      continue;
    }
    // (a prvalue of the parameter's type, as its default is; an lvalue for a `T&` one)
    auto* d = arena.make<DefaultArgumentExpr>();
    d->kind = NodeKind::DefaultArgumentExpr;
    d->token = token;
    d->param = uint32_t(k);
    const Ty* pt = by.params[k];
    record(d, pt->kind == TyKind::LRef && !types.stripRef(pt)->isConst ? pt : types.unqualified(types.stripRef(pt)));
    arranged.push_back(d);
  }
  noteRewrite(args);
  args = Span<Expr*>{arena.array(arranged.data(), arranged.size()), uint32_t(arranged.size())};
  return true;
}

auto GlobalScope::Impl::Walker::simplePackPattern(Expr* pattern) -> bool
{
  while (pattern && pattern->kind == NodeKind::ParenExpr)
    pattern = static_cast<ParenExpr*>(pattern)->inner;
  auto namesPack = [](Expr* e)
  {
    while (e && e->kind == NodeKind::ParenExpr)
      e = static_cast<ParenExpr*>(e)->inner;
    Decl* d = e && e->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(e)->resolved : nullptr;
    return d && d->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(d)->isPack;
  };
  if (namesPack(pattern))
    return true;
  if (pattern && pattern->kind == NodeKind::NamedCastExpr)
    return static_cast<NamedCastExpr*>(pattern)->castKind == Kw::static_cast_ && namesPack(static_cast<NamedCastExpr*>(pattern)->operand);
  if (!pattern || pattern->kind != NodeKind::CallExpr || static_cast<CallExpr*>(pattern)->args.size() != 1)
    return false;
  auto* c = static_cast<CallExpr*>(pattern);
  Decl* callee = c->callee && c->callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(c->callee)->resolved : nullptr;
  return callee && callee->kind == NodeKind::FunctionDecl && impl.callIntrinsicOf(static_cast<FunctionDecl*>(callee)) != GlobalScope::CallIntrinsic::None &&
         namesPack(c->args[0]);
}

auto GlobalScope::Impl::Walker::arrangeConstructionByType(const Ty* t, Span<Expr*>& args, uint32_t token) -> void
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (args.empty() || !t || t->kind != TyKind::Class || types.isDependent(t) || !ownsNodes())
    return;
  ClassDecl* def = impl.classDefinition(t);
  if (!def || def->isClosure || impl.isInitializerList(t)) // (an InitializerList's braces are its elements)
    return;
  if (def->isTypedUnion)
  {
    // `U(U::Tag::Place, forward<A>(a)...)`, a union enum class's creator: the alternative the constant tag names is built
    // from the rest (design.md 8.5), by type too, unless a constructor of the union's own takes them all.
    Expr* first = args[0];
    if (args.size() < 2 || !first || !first->ty || first->ty->kind == TyKind::Pack ||
        types.unqualified(types.stripRef(first->ty)) != types.unqualified(impl.tagTypeOf(def, t)))
      return;
    std::vector<const Ty*> all = argTypesOf(args);
    bool ambiguous = false;
    if (impl.chooseConstructor(t, all, nullptr, nullptr, false, &ambiguous) || ambiguous)
      return;
    std::optional<int64_t> v = impl.constEval(first, ctx());
    if (!v || *v < 0 || size_t(*v) >= def->alternatives.size() || static_cast<VariableDecl*>(def->alternatives[size_t(*v)])->voidAlternative)
      return;
    Subst s = impl.substFor(t);
    const Ty* alternative = impl.declaredTypeOf(def->alternatives[size_t(*v)], s.pairs.empty() ? nullptr : &s, 0);
    Span<Expr*> rest{args.data + 1, uint32_t(args.size() - 1)};
    {
      Restore local(localArguments);
      localArguments = &rest;
      arrangeConstructionByType(alternative, rest, token);
    }
    if (rest.data != args.data + 1)
    {
      std::vector<Expr*> arranged{first};
      arranged.insert(arranged.end(), rest.begin(), rest.end());
      noteRewrite(args);
      args = Span<Expr*>{impl.instanceArena().array(arranged.data(), arranged.size()), uint32_t(arranged.size())};
    }
    return;
  }
  bool defaulted = impl.memberwiseBesideConstructors(def), hasConstructors = false; // (a struct's members: by type too)
  for (Decl* m : membersRead(def))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor))
    {
      hasConstructors = true;
      if (m->templateParams.empty())
        for (Decl* p : static_cast<FunctionDecl*>(m)->params)
          defaulted = defaulted || static_cast<ParamDecl*>(p)->defaultValue;
    }
  if (!defaulted)
  {
    std::vector<const Ty*> inherited;
    impl.inheritedConstructorSources(def, t, inherited, 0);
    if (inherited.empty())
      return;
  }
  for (Expr* a : args)
    if (a && a->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(a)->isKeyword && static_cast<UnaryExpr*>(a)->postfix &&
        P(static_cast<UnaryExpr*>(a)->op) == P::Ellipsis && (!a->ty || a->ty->kind != TyKind::Pack))
      return; // (an expansion whose elements this walk does not know)
  std::vector<const Ty*> argTypes = argTypesOf(args);
  for (const Ty* a : argTypes)
    if (!a || !a->isKnown() || types.isDependent(a) || Impl::mentionsUnknown(a) || a->kind == TyKind::Pack)
      return;
  // (one value of the class, of a class derived from it or of a class converting by an operator: its copy, move or
  // conversion, which no declared constructor is chosen for, as checkConstruction leaves it)
  if (argTypes.size() == 1)
    if (const Ty* a = types.unqualified(types.stripRef(argTypes[0])); a == t || (a->kind == TyKind::Class && (impl.isBaseClass(t, a) || impl.convertsByOperator(a, t, 0, 0, true))))
      return;
  impl.lastArgumentsByType = {};
  bool ambiguous = false;
  FunctionDecl* f = nullptr;
  {
    Impl::AllowArgumentsByType byType(true);
    f = impl.chooseConstructor(t, argTypes, nullptr, nullptr, false, &ambiguous);
  }
  // (by position first: a struct's member-wise construction by position, design.md 30, before a constructor by type;
  // `InputAction::Upgrade(box, mode)`'s SelectUpgradeData{selectAreaData, upgradeMode} stays that)
  bool memberwiseByPosition = impl.memberwiseBesideConstructors(def) && impl.aggregateTakes(t, def, argTypes, hasConstructors);
  if (f && !ambiguous && impl.lastArgumentsByType.chosen == f)
  {
    if (!memberwiseByPosition)
      arrangeByType(args, token);
    return;
  }
  // A struct's member-wise construction (design.md 30) that its members take by type only.
  if (f || ambiguous || !impl.memberwiseBesideConstructors(def) || memberwiseByPosition)
    return;
  std::string why;
  std::optional<std::vector<int32_t>> order = impl.memberwiseByType(t, def, argTypes, &why);
  if (!order)
    return;
  impl.lastArgumentsByType = {};
  impl.lastArgumentsByType.memberwise = true;
  if (!impl.fieldTypes(t, def, impl.lastArgumentsByType.params))
    return;
  impl.lastArgumentsByType.argumentOf = std::move(*order);
  arrangeByType(args, token);
}

auto GlobalScope::Impl::Walker::packListText(Span<Expr*>& elements, const Ty* t, uint32_t token) -> void
{
  arrangeConstructionByType(t, elements, token); // (`Build{position, BuildMode::Forced}`: by type, design.md 32)
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (t && t->kind == TyKind::Class && !types.isDependent(t))
    packText(elements, textConstructor(t, elements), token);
}

auto GlobalScope::Impl::Walker::typeOfCall(CallExpr* c) -> const Ty*
{
  if (c->literalForms)
    impl.chooseLiteralForm(c, scope, &locals, 0); // `"abc"_x`: which call it is, by what the name finds here
  const Ty* t = typeOfCallUnpacked(c);
  Expr* callee = c->callee;
  Decl* d = callee && callee->kind == NodeKind::NameExpr     ? static_cast<NameExpr*>(callee)->resolved
            : callee && callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(callee)->resolved
                                                             : nullptr;
  if (d && d->kind == NodeKind::FunctionDecl)
  {
    auto* f = static_cast<FunctionDecl*>(d);
    if (const Ty* ft = impl.declaredTypeOf(f, nullptr, 0); ft && ft->kind == TyKind::Function)
    {
      for (size_t i = 0; i < c->args.size() && i < ft->args.size(); ++i)
      {
        checkClosureTo(c->args[i], ft->args[i], c->args[i]->token);
        checkClosureConversion(c->args[i], ft->args[i], c->args[i]->token); // `take(l2)` for take(decltype(l1))
      }
      // A function template's parameters as this call's instance has them (`CountedFormat<sizeof...(A)>`
      // for A = int, String: CountedFormat<2>), its deduced arguments substituted, never as declared;
      // those before a parameter pack only (they are the arguments at their positions), and none
      // while the call's arguments are not deduced.
      size_t checked = c->args.size();
      if (!f->templateParams.empty())
      {
        Subst deduced;
        for (size_t i = 0; i < c->templateArgCount && i < f->templateParams.size(); ++i)
          deduced.pairs.push_back({f->templateParams[i], c->templateArgs[i]});
        ft = deduced.pairs.size() == f->templateParams.size() ? impl.declaredTypeOf(f, &deduced, 0) : nullptr;
        if (ft && (ft->kind != TyKind::Function || types.isDependent(ft)))
          ft = nullptr;
        for (size_t i = 0; i < f->params.size(); ++i)
          if (static_cast<ParamDecl*>(f->params[i])->isPack)
            checked = std::min(checked, i);
      }
      for (size_t i = 0; ft && i < checked && i < ft->args.size(); ++i)
        checkImmediateConversion(c->args[i], ft->args[i]);
      checkTextPieces(f, ft, c->args);
    }
    checkImmediate(f, c->token, [&] { return impl.constValue(c, ctx(), 0); });
    packText(c->args, f, c->token);
  }
  else if (d && t && d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isType &&
           types.unqualified(t)->kind == TyKind::Class && !types.isDependent(t))
  {
    // `T(...)` of a type parameter while probing or substituting: as a class named so (below), its constructors must take
    // the arguments (`decltype(T(), 1)` of a class with only a `Needs(int)` held until 2026-11-10).
    if (probing || substituting)
    {
      std::vector<const Ty*> traitArgs{t};
      bool known = true;
      for (const Ty* a : argTypesOf(c->args))
      {
        known = known && a && a->isKnown() && !types.isDependent(a);
        traitArgs.push_back(a);
      }
      if (known && impl.traitValue("isConstructible", traitArgs) == false)
        return unknown(Why::Overload);
    }
    // And in an instance, its construction is checked as a class's named so is (`T(x)` of T = Number beside implicit
    // Number(i64) and Number(f64) ran Number(i64) until 2026-12-01, silently, where C++ finds it ambiguous).
    checkConstruction(t, c->args, c->token);
  }
  else if (d && t && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::UsingAliasDecl || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))))
  {
    // In a requirement (`requires { StringView(value); }`), a class built from arguments none of
    // its constructors takes is no well-formed expression: the requirement fails, never holds
    // because the cast has the class's type whatever the constructors.
    // (While substituting too, and without arguments: `decltype(T(), 1)` of a class with only a `Needs(int)`, which held until
    // 2026-11-10.)
    if ((probing || substituting) && types.unqualified(t)->kind == TyKind::Class && !types.isDependent(t))
    {
      std::vector<const Ty*> traitArgs{t};
      bool known = true;
      for (const Ty* a : argTypesOf(c->args))
      {
        known = known && a && a->isKnown() && !types.isDependent(a);
        traitArgs.push_back(a);
      }
      if (known && impl.traitValue("isConstructible", traitArgs) == false)
        return unknown(Why::Overload);
    }
    arrangeConstructionByType(t, c->args, c->token); // `Build(position, BuildMode::Forced)` (design.md 32)
    checkConstruction(t, c->args, c->token);
    packText(c->args, textConstructor(t, c->args), c->token); // `Problem("bad ", point)`
  }
  else if (callee)
    packTextThrough(c->args, callee->ty, c->token); // `log("a", b)` with `auto log = [](Text text) {...}` or a function pointer
  return t;
}

auto GlobalScope::Impl::Walker::isBuiltinAppendTo(const Ty* t, uint32_t symbol) -> bool
{
  if (!t || symbol == UINT32_MAX || symbols.name(symbol) != "appendTo")
    return false;
  if (t->kind == TyKind::Enum)
  {
    // (a kpp enum's own appendTo method, in its scope, is called as written)
    Decl* e = t->decl;
    Lookup own;
    return e && !(e->ownScope && impl.lookupInScope(e->ownScope, symbol, own, 0) && own.decl && own.decl->kind == NodeKind::FunctionDecl);
  }
  return t->kind == TyKind::Bool || t->kind == TyKind::Char || t->kind == TyKind::Int || t->kind == TyKind::Float;
}

auto GlobalScope::Impl::Walker::builtinMemberCall(CallExpr* c, MemberExpr* m, const Ty* base, const Ty* builtin) -> const Ty*
{
  std::vector<const Ty*> argTypes{argumentType(m->base, base, types)};
  for (Expr* a : c->args)
    argTypes.push_back(argumentType(a, walkExpr(a), types));
  std::vector<FunctionDecl*> candidates;
  Lookup l;
  if (impl.lookupInScope(impl.stdlibScope(), m->member.last().symbol, l, 0))
  {
    if (l.overloads)
    {
      for (const Entry& e : *l.overloads)
        if (e.decl && e.decl->kind == NodeKind::FunctionDecl && e.decl->file && e.decl->file->isLibrary)
          candidates.push_back(static_cast<FunctionDecl*>(e.decl));
    }
    else if (l.decl && l.decl->kind == NodeKind::FunctionDecl && l.decl->file && l.decl->file->isLibrary)
      candidates.push_back(static_cast<FunctionDecl*>(l.decl));
  }
  bool ambiguous = false;
  FunctionDecl* f = candidates.empty() ? nullptr : impl.chooseAmong(candidates, argTypes, nullptr, nullptr, ambiguous);
  const Ty* ft = f ? impl.declaredTypeOf(f, nullptr, 0) : nullptr;
  const Ty* takes = ft && ft->kind == TyKind::Function && !ft->args.empty() ? types.unqualified(types.stripRef(ft->args[0])) : nullptr;
  if (!f || ambiguous || !takes || (f->templateParams.empty() && takes != builtin))
  {
    // (an exact one only: no promotion makes a u8 print through the i32's)
    if (!probing && !inGenericTemplate())
      impl.reportCheckerError(file, m->token, types.toString(builtin, &symbols) + " has no appendTo taking it (design.md 14)");
    record(m, types.unknown());
    return unknown(Why::Member);
  }
  if (!ownsNodes())
  {
    record(m, ft);
    return ft->inner;
  }
  Arena& arena = impl.instanceArena();
  auto* name = arena.make<NameExpr>();
  name->kind = NodeKind::NameExpr;
  name->token = m->token;
  name->name = m->member;
  std::vector<Expr*> args{m->base};
  args.insert(args.end(), c->args.begin(), c->args.end());
  noteRewrite(c->callee);
  noteRewrite(c->args);
  c->callee = name;
  c->args = Span<Expr*>{arena.array(args.data(), args.size()), uint32_t(args.size())};
  return typeOfCallUnpacked(c);
}

auto GlobalScope::Impl::Walker::typeOfCallUnpacked(CallExpr* c) -> const Ty*
{
  if (!probesSharedNodes())
    c->calleeClass = nullptr; // (set below where the callee is one instance's among several)
  // `(u64)(u32)(x)`, parsed `((u64)(u32))(x)`: casts one after another, `(u64)((u32)(x))`, the one way C++ reads it when
  // the second parenthesised name is a type too (until 2026-11-22 "`(T)(x)` followed by `(` is a cast of the whole
  // postfix expression", Unreal's xxhash `(xxh_u64)(xxh_u32)(data_key & 0xFFFFFFFF)`); three or more as well,
  // `(Wide)(Word)(Byte)(x)` (until 2026-12-02 code generation's "taking the address of Byte").
  std::vector<Expr*> chain;
  if (ParenExpr* first = !probesSharedNodes() ? castChain(c, &chain) : nullptr)
  {
    Arena& arena = impl.instanceArena();
    Span<Expr*> operand = c->args;
    for (size_t i = chain.size(); i-- > 0;) // (the last cast, of x, first)
    {
      auto* paren = arena.make<ParenExpr>();
      paren->kind = NodeKind::ParenExpr;
      paren->token = chain[i]->token;
      paren->inner = chain[i];
      auto* inner = arena.make<CallExpr>();
      inner->kind = NodeKind::CallExpr;
      inner->token = c->token;
      inner->callee = paren;
      inner->args = operand;
      Expr* cast = inner;
      operand = Span<Expr*>{arena.array(&cast, 1), 1};
    }
    noteRewrite(c->callee);
    noteRewrite(c->args);
    c->callee = first;
    c->args = operand;
  }
  if (c->callee && c->callee->kind == NodeKind::CallExpr)
    checkPostfixAfterParenthesisedType(c->callee, c->token);
  if (NameExpr* typeName = parenthesisedTypeCallee(c); typeName && !probesSharedNodes())
  {
    noteRewrite(c->callee);
    c->callee = typeName; // `(ImU32)(255)` as the functional cast `ImU32(255)`, which means the same
  }
  // `(f)(x)`, `(&f)(x)`: a call of the functions f names, chosen among them by the arguments as `f(x)`'s are, without
  // argument-dependent lookup ([over.call.func] 3): the Windows headers' `(std::max)(a, b)` beside a max macro, Eigen's
  // `(std::min)(a, b)`. Until 2026-12-13 the parenthesised name was typed as the first of its functions and that one
  // called: `(std::abs)(-2.5)` was 2, silently, and `(std::max)(1.5, 2.5)` codegen's "taking the address of a function
  // template without all its arguments". A probe of an instance walks the template's own nodes (probesSharedNodes): it
  // takes the name without rewriting the call.
  NameExpr* parenthesisedName = parenthesisedFunctionCallee(c->callee);
  if (parenthesisedName && !probesSharedNodes())
  {
    noteRewrite(c->callee);
    noteRewrite(c->parenthesisedCallee);
    c->callee = parenthesisedName;
    c->parenthesisedCallee = true;
  }
  std::vector<const Ty*> walked;
  walked.reserve(c->args.size());
  for (Expr* a : c->args)
    walked.push_back(walkExpr(a));
  std::vector<OverloadSetArgument> sets;
  for (size_t i = 0; i < c->args.size(); ++i)
    if (OverloadSetArgument s; overloadSetArgument(c->args[i], i, s))
    {
      sets.push_back(s);
      if (!s.templates)
        walked[i] = types.unknown(); // (a template keeps the type it has without a target: a template callee deduces it)
    }
  WalkedArgs walkedArgsScope(*this, c->args, std::move(walked));
  struct SetsScope
  {
    const std::vector<OverloadSetArgument>*& current;
    const std::vector<OverloadSetArgument>* saved;
    ~SetsScope() { current = saved; }
  } setsScope{callSets, callSets};
  callSets = sets.empty() ? nullptr : &sets;
  Expr* callee = parenthesisedName ? parenthesisedName : c->callee;
  bool ambiguous = false;
  if (callee->kind == NodeKind::NameExpr)
  {
    auto* n = static_cast<NameExpr*>(callee);
    if (n->name.parts.size() == 1 && !n->name.parts[0].hasTemplateArgs && c->args.size() == 2 &&
        c->args[1]->kind == NodeKind::SizeofExpr && static_cast<SizeofExpr*>(c->args[1])->type &&
        impl.symbols.name(n->name.parts[0].symbol) == "va_arg")
    {
      // `va_arg(list, T)` (the parser's form, Parser::parseVaArg): the next argument, a T.
      n->resolved = nullptr;
      ++stats.callsResolved;
      const Ty* t = typeOf(static_cast<SizeofExpr*>(c->args[1])->type);
      record(n, types.function(t, {}, false));
      return t;
    }
    if (const NamePart* traitPart = impl.typeTraitPart(n->name, scope, &locals, 0))
      if (const Ty* trait = impl.typeTrait(*traitPart, ctx(), 0); trait && trait->isKnown())
      {
        // `Conditional<isSigned<U>, int64_t, uint64_t>(value)`: a functional cast to the type the
        // built-in trait gives, as the same name gives in a declaration (not the library's
        // Conditional struct).
        n->resolved = nullptr;
        for (Node* arg : traitPart->templateArgs)
          walkTemplateArgument(arg);
        ++stats.callsResolved;
        record(n, trait);
        return trait;
      }
    if (n->name.parts.size() > 1 && n->name.last().special == 3 && n->name.last().convType)
    {
      // `super::operator bool()`: the conversion function of the class the qualifier names.
      NamedType written{};
      written.kind = NodeKind::NamedType;
      written.token = n->token;
      written.name = n->name;
      written.name.parts.count -= 1;
      const Ty* q = typeOf(&written);
      walkType(n->name.last().convType);
      Subst cs;
      if (FunctionDecl* conv = q && q->isKnown() && !types.isDependent(q)
                                   ? impl.conversionFunctionTo(types.unqualified(types.stripRef(q)), typeOf(n->name.last().convType), cs)
                                   : nullptr)
      {
        const Ty* ft = impl.declaredTypeOf(conv, cs.pairs.empty() ? nullptr : &cs, 0);
        n->resolved = conv;
        ++stats.callsResolved;
        record(n, ft);
        return ft->inner;
      }
    }
    // (before the lookup, which converts them: resolveName)
    for (const NamePart& part : n->name.parts)
      for (Node* arg : part.templateArgs)
        walkTemplateArgument(arg);
    // `decltype(p)::code()`: p typed, as resolveName types it, where code generation reads the class decltype names (until
    // 2026-12-02 it had no type there, so a class template's static function was called without the instance's arguments)
    walkType(n->name.typeQualifier);
    checkQualifierTies(n->name, n->token); // `S<const int, int*>::v()`
    Lookup l = lookupHere(n->name);
    Impl::preferValue(l); // (`stat("/", &s)`: the function, not the struct's aggregate initialisation)
    reportTwiceReached(l, n->name, n->token); // (`This::make()`, `make()`, `Box::make()` with two instances of Box as bases)
    if (!whenLookup(l, n))
    {
      record(n, types.unknown());
      return types.unknown(); // (design.md 19: reported, or the instances' to tell)
    }
    noteImplicitMember(n, n->name, l, true);
    if (Lookup outside = bareMemberRule(n, n->name, l, true); outside.decl != l.decl)
      l = outside; // (required `this.`: a bare call of a name that is a member and a global, the global's)
    Subst friendArgs; // the class arguments of the friend functions argument-dependent lookup finds
    InstanceArgs callInstances; // where two instances of one class template bring candidates: theirs (InstanceArgs)
    if (l.found == Found::Global)
      l = impl.withNamespaceUsings(l, 0); // `using lib::size;` beside the namespace's own size(int)
    // `using std::String;` then `String(p)`: the class the using-declaration names, a functional cast as `std::String(p)` is
    // (until 2026-11-16 the declaration itself, a value of no type, which codegen took for a function's address); a class's
    // `using Base::Nested;` then `Nested(4)` in a member too. (`using Base::Base;` inherits constructors and is no name in
    // the class: Indexer.)
    if (l.decl && l.decl->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(l.decl)->isEnum && !l.ambiguousWith && l.foundIn &&
        (l.foundIn->kind == ScopeKind::Namespace || l.foundIn->kind == ScopeKind::Class))
    {
      Lookup target = impl.lookupQualified(static_cast<UsingNameDecl*>(l.decl)->name, impl.lexicalScopeOf(l.decl), nullptr, 0);
      if (Decl* t = target.decl; t && (t->kind == NodeKind::ClassDecl || t->kind == NodeKind::EnumDecl || t->kind == NodeKind::UsingAliasDecl ||
                                       (t->kind == NodeKind::VariableDecl && (t->flags & DF_Typedef))))
        l = target;
    }
    if ((!l.decl || l.decl->kind != NodeKind::FunctionDecl) && l.found != Found::Dependent && n->name.parts.size() > 1 &&
        n->name.last().special == 2 && P(n->name.last().opToken) == P::Assign && c->args.size() == 1 && thisType)
    {
      // `super::operator=(other)` of a class declaring none: its implicit assignment, of the
      // class the name is qualified with, on this object, as `this->super::operator=(other)`.
      NamedType written{};
      written.kind = NodeKind::NamedType;
      written.token = n->token;
      written.name = n->name;
      written.name.parts.count -= 1;
      if (const Ty* q = typeOf(&written); q && q->isKnown() && types.unqualified(types.stripRef(q))->kind == TyKind::Class)
      {
        const Ty* target = types.unqualified(types.stripRef(q));
        n->resolved = nullptr;
        ++stats.callsResolved;
        record(n, types.function(types.lref(target), {}, false));
        return types.lref(target);
      }
    }
    MemberResult viaInstance; // keeps a merged overload set alive
    if (l.found == Found::No && n->name.parts.size() > 1)
    {
      // `super::paintBackgroundGlow(...)` with super a DragPaneWidget<agui::VerticalFlow, 1>
      // deriving from its parameter: the member of the instance, found in the base its
      // arguments make, which the class template's own scope does not have; a member template
      // with its arguments too (`super::staticInitGenericOnOffControlBehaviorMembers<T>()`).
      NamedType written{};
      written.kind = NodeKind::NamedType;
      written.token = n->token;
      written.name = n->name;
      written.name.parts.count -= 1;
      const Ty* q = typeOf(&written);
      q = q && q->isKnown() && !types.isDependent(q) ? types.unqualified(types.stripRef(q)) : nullptr;
      if (q && q->kind == TyKind::Class)
      {
        viaInstance = memberOf(q, n->name.last().symbol, nullptr, n->token, false);
        if (viaInstance.decl && viaInstance.decl->kind == NodeKind::FunctionDecl && viaInstance.decl->parent &&
            viaInstance.decl->parent->ownScope)
        {
          l.decl = viaInstance.decl;
          l.overloads = viaInstance.overloads;
          if (viaInstance.instances)
            callInstances = *viaInstance.instances;
          l.found = Found::Member;
          l.foundIn = viaInstance.decl->parent->ownScope;
        }
      }
    }
    // The file's private functions (design.md 15) beside the global ones of their name, as C++ overloads a source file's
    // static function with the functions its headers declare: until 2026-12-01 they hid them, so OpenTTD's widget.cpp
    // `ScaleGUITrad(r.left)`, its static ScaleGUITrad(const RectPadding&) beside zoom_func.h's ScaleGUITrad(int), was
    // "no overload of ScaleGUITrad takes (uint8)" (kpp/private_function_beside_the_global_functions_of_its_name).
    const std::vector<Entry>* privateOnly = nullptr;
    if (n->name.parts.size() == 1 && l.found == Found::Global && l.foundIn && l.foundIn->privateTo)
      if (Lookup both = impl.privateBesideGlobals(l, n->name.parts[0].symbol, 0); both.overloads != l.overloads)
      {
        privateOnly = l.overloads;
        l = both;
      }
    // Argument-dependent lookup, as C++ has it: an unqualified call also finds the functions of
    // its name in the namespaces of its arguments' classes and enumerations
    // (`shortNumberFormat(time, StringUtil::Compactness::Loose)` from namespace TimeUtil),
    // unless ordinary lookup found something else than namespace functions (a member, a local).
    if (n->name.parts.size() == 1 && !c->args.empty() && (l.found == Found::No || (l.found == Found::Global && l.decl && l.decl->kind == NodeKind::FunctionDecl)) &&
        !(l.found == Found::No && impl.builtinByName(n->name.parts[0].symbol)) && !parenthesisedName && !c->parenthesisedCallee)
      addArgumentDependentCandidates(l, n->name.parts[0].symbol, argTypesOf(c->args), friendArgs, n->token, &callInstances);
    n->resolved = l.decl;
    switch (l.found)
    {
      case Found::No:
        if (n->name.parts.size() == 1)
          if (const Ty* b = impl.builtinByName(n->name.parts[0].symbol))
          {
            record(n, b); // `uint32_t(x)`: a functional cast, not an unresolved name
            return b;
          }
        ++stats.namesUnresolved;
        countUnresolved(n->name, n->token);
        {
          bool dependentCall = false;
          for (const Ty* a : argTypesOf(c->args))
            dependentCall = dependentCall || !a || !a->isKnown() || types.isDependent(a);
          reportUndeclared(n->name, n->token, nullptr, dependentCall);
        }
        record(n, unknown(Why::Name));
        // An SSE operation clang's intrinsics headers have as a macro (_mm_shuffle_ps), which the code
        // generator builds by name: its macro's result (`(__m128)__builtin_ia32_shufps(...)`), so an
        // overload, a template argument and a converting constructor are chosen by it as C++ does.
        if (n->name.parts.size() == 1 && n->name.parts[0].symbol != UINT32_MAX)
          if (const Ty* t = sseMacroResult(symbols.name(n->name.parts[0].symbol), types))
            return t;
        // GCC's overflow builtins (gcc_atomics.hpp): bool, whether the result did not fit, as clang types them.
        if (n->name.parts.size() == 1 && n->name.parts[0].symbol != UINT32_MAX &&
            gccOverflow(symbols.name(n->name.parts[0].symbol)))
          return types.boolType();
        // cpuid.h's __cpuid and __cpuid_count macros (gcc_atomics.hpp): statements, void.
        if (n->name.parts.size() == 1 && n->name.parts[0].symbol != UINT32_MAX && gccCpuid(symbols.name(n->name.parts[0].symbol)))
          return types.voidType();
        // GCC's atomic builtins (gcc_atomics.hpp): bool, void, or the type the first argument points to, as clang types
        // `__sync_fetch_and_add(&count, 1)`.
        if (n->name.parts.size() == 1 && n->name.parts[0].symbol != UINT32_MAX)
          switch (gccAtomic(symbols.name(n->name.parts[0].symbol)))
          {
            case GccAtomic::None:
              break;
            case GccAtomic::Bool:
              return types.boolType();
            case GccAtomic::Void:
              return types.voidType();
            case GccAtomic::Operand:
              if (std::vector<const Ty*> args = argTypesOf(c->args); !args.empty() && args[0])
                if (const Ty* p = types.unqualified(types.stripRef(args[0])); p && p->kind == TyKind::Pointer && p->inner)
                  return types.unqualified(p->inner);
              break;
          }
        return types.unknown();
      case Found::Local: ++stats.namesLocal; break;
      case Found::Member: ++stats.namesMember; break;
      case Found::Global: ++stats.namesGlobal; break;
      case Found::Dependent: ++stats.namesDependent; break;
    }
    if (l.found == Found::Dependent)
    {
      // (`Args()` in the pattern of one element's expansion: that element's type.)
      const Ty* t = l.decl ? dependentNameType(l.decl) : types.unknown();
      record(n, t);
      if (l.decl && l.decl->kind == NodeKind::TemplateParamDecl && !static_cast<TemplateParamDecl*>(l.decl)->isType)
        return callResultOfValue(t && t->kind == TyKind::Value && t->inner ? t->inner : t, c); // `func(a, b)`: a call through a constant parameter
      return t;
    }
    // `save(t)` in a member of a class with `using Vector2::save;` beside its own save overloads.
    Subst usingArgs;
    std::shared_ptr<std::vector<Entry>> usingMerged;
    if (n->name.parts.size() == 1 && l.found == Found::Member && l.foundIn && l.foundIn->kind == ScopeKind::Class)
    {
      const Ty* self = thisType && thisType->kind == TyKind::Pointer ? types.unqualified(thisType->inner) : classAroundCode(); // (a static member function's)
      if ((usingMerged = withUsingOverloads(l, self, self ? impl.classScopeOf(self) : nullptr, usingArgs, &callInstances)))
      {
        l.decl = usingMerged->front().decl;
        l.overloads = usingMerged.get();
      }
    }
    else if (n->name.parts.size() > 1 && l.foundIn && l.foundIn->kind == ScopeKind::Class)
    {
      // `super::transfer(move(data))` with RollingStock's `using Vehicle::transfer;` beside its
      // own transfer(Fluid&): both sets, of the class the qualifier names.
      NamedType written{};
      written.kind = NodeKind::NamedType;
      written.token = n->token;
      written.name = n->name;
      written.name.parts.count -= 1;
      const Ty* q = typeOf(&written);
      q = q && q->isKnown() && !types.isDependent(q) ? types.unqualified(types.stripRef(q)) : nullptr;
      if ((usingMerged = withUsingOverloads(l, q, q ? impl.classScopeOf(q) : nullptr, usingArgs, &callInstances)))
      {
        l.decl = usingMerged->front().decl;
        l.overloads = usingMerged.get();
      }
    }
    Decl* d = l.decl;
    if (d && d->kind == NodeKind::FunctionDecl)
    {
      // `DamageTypeID::fromIndex(i)` with `using DamageTypeID = ID<DamageType, uint8_t>`: a static
      // member named through an instantiation has that instantiation's arguments.
      Subst qualifier = usingArgs;
      for (const Subst::Pair& p : friendArgs.pairs)
        qualifier.pairs.push_back(p); // a friend defined in an instance's class: that instance's arguments
      // (an enumeration's, too: `DragBuild::fromBool(b)` with `using DragBuild = NamedBool<DragBuildTag>`)
      if (n->name.parts.size() > 1 && l.foundIn && (l.foundIn->kind == ScopeKind::Class || l.foundIn->kind == ScopeKind::Enum))
      {
        qualifier = impl.qualifierSubst(n->name, ctx(), 0, l.foundIn);
        for (const Subst::Pair& p : usingArgs.pairs)
          if (!qualifier.find(p.param))
            qualifier.pairs.push_back(p); // the base instances the using-declarations reach
      }
      else if (n->name.parts.size() == 1 && l.found == Found::Member && activeSubst && l.foundIn && l.foundIn->kind == ScopeKind::Class &&
               l.foundIn->owner)
      {
        // `construct(...)` in a member of UniquePointer<T>: the member of this instantiation (or of
        // the base it was found in), whose parameter types and constraints need T.
        for (const Subst::Pair& p : impl.baseSubstForUnqualified(l, ctx(), 0).pairs)
          if (!qualifier.find(p.param))
            qualifier.pairs.push_back(p);
        // With the enclosing instantiation's arguments, except a candidate's own parameters,
        // which the call deduces afresh (a member template calling itself).
        auto ownOfCandidate = [&](Decl* param)
        {
          auto owns = [&](Decl* f) { return std::find(f->templateParams.begin(), f->templateParams.end(), param) != f->templateParams.end(); };
          if (!l.overloads)
            return owns(d);
          for (const Entry& e : *l.overloads)
            if (e.decl && e.decl->kind == NodeKind::FunctionDecl && owns(e.decl))
              return true;
          return false;
        };
        for (const Subst::Pair& p : activeSubst->pairs)
          if (!qualifier.find(p.param) && !ownOfCandidate(p.param))
            qualifier.pairs.push_back(p);
      }
      const Subst* classSubst = qualifier.empty() ? nullptr : &qualifier;
      std::vector<FunctionDecl*> tied;
      std::vector<const Ty*> argTypes = argTypesOf(c->args);
      if (leftToInstances(d, l.overloads, argTypes))
      {
        c->templateArgCount = 0;
        n->resolved = nullptr;
        record(n, types.unknown());
        return unknown(Why::None);
      }
      // A member called on the implicit object (`getSurface()`, `super::getStack(location)` in a
      // member of the class or of one derived from it): *this, whose const-ness chooses between
      // a const and a non-const overload as an explicit object's does.
      const Ty* implicitObject = nullptr;
      if (l.foundIn && l.foundIn->kind == ScopeKind::Class && thisReachesClassScope(l.foundIn))
        implicitObject = thisType->inner;
      // (*this is an lvalue: a member qualified && is no candidate, `f() &` is.)
      // A call no candidate takes by position may take its arguments by type (design.md 32): arranged in the parameters'
      // order, as a call by position; one this walk may not rewrite is left unchecked here (the instance's walk does it).
      impl.lastArgumentsByType = {};
      FunctionDecl* f = nullptr;
      EntrySubsts entrySubsts;
      {
        Impl::AllowArgumentsByType byType(true);
        f = pickOverload(d, l.overloads, argTypes, classSubst, implicitObject ? types.lref(implicitObject) : nullptr, ambiguous, &n->name.last(), c->args, &tied,
                         entrySubsts.build(callInstances.empty() ? nullptr : &callInstances, classSubst));
      }
      if (entrySubsts.chosen)
        classSubst = entrySubsts.chosen; // (the arguments of the instance whose member or friend it is: InstanceArgs)
      if (f && !ambiguous && !probesSharedNodes())
        c->calleeClass = entrySubsts.chosenClass; // (codegen and the evaluator call that instance's)
      bool byTypeLeft = f && !ambiguous && impl.lastArgumentsByType.chosen == f && !arrangeByType(c->args, c->token);
      if (f && !ambiguous && !byTypeLeft)
      {
        checkConstObjectCall(f, implicitObject, c->token);
        checkExplicitArguments(f, impl.declaredTypeOf(f, classSubst, 0), c->args); // `lane(7)` with `explicit Strict(int)`
        checkScalarArguments(f, impl.declaredTypeOf(f, classSubst, 0), c->args, true); // `g(a)` for a long, a converting two ways
      }
      // A call the file's private function takes and a global one takes better: C++ calls the global one only where the
      // file includes its declaration, which kpp, seeing every file's global names, cannot tell, so neither is called
      // (kpp/private_function_taking_a_call_a_global_function_takes_better_is_error). A function a private
      // using-declaration names (`private using Tracking::clamp;`) is the file's candidate as a private function is, though
      // no private function itself (kpp/private_using_declaration_names_in_its_file_only).
      if (privateOnly && f && !ambiguous && !f->filePrivate &&
          std::none_of(privateOnly->begin(), privateOnly->end(), [&](const Entry& e) { return e.decl == f; }))
      {
        bool privateTied = false;
        FunctionDecl* own = pickOverload(d, privateOnly, argTypes, classSubst, nullptr, privateTied, &n->name.last(), c->args, nullptr);
        if (own || privateTied)
          reportPrivateTakenOver(c, n->name.last(), argTypes, own ? own : static_cast<FunctionDecl*>(privateOnly->front().decl), f, classSubst);
      }
      if (!f)
      {
        // No callee the code generator could trust: not the first of several overloads, nor a
        // template with the arguments an earlier walk of this call recorded (the generic
        // one's). A single plain candidate stays: the code generator converts the arguments
        // itself and says so when it cannot.
        bool constObjectError = checkConstObjectOverloads(d, l.overloads, argTypes, classSubst, implicitObject, &n->name.last(), c->args, c->token); // `touch(1)` in a const member function
        c->templateArgCount = 0;
        // `holdsAlternative<int>(v)`, `get<int>(v)` on a typed union (E's report): std::variant's
        // functions take none; it is asked with `v == U::Name` and read with `v[Name]` (design.md 8.5).
        // (It was codegen's "a call that did not resolve".)
        for (const Ty* a : argTypes)
          if (const Ty* u = a ? types.unqualified(types.stripRef(a)) : nullptr; u && typedUnionOf(u) && !probing)
          {
            std::string_view called = symbols.name(n->name.last().symbol);
            if (called == "holdsAlternative" || called == "get" || called == "getIf" || called == "visit" || called == "variantSize" || called == "index")
            {
              std::string t = types.toString(u, &impl.symbols);
              reportCheck(c->token, std::string(called) + " takes no typed union (" + t + "): a `union enum` is asked with `v == " + t +
                                        "::Name` (or v.tag()) and read with `v[Name]` (design.md 8.5)");
              break;
            }
          }
        if (!callInstances.empty() || !onlyPlainCandidate(d, l.overloads)) // (one function of two instances is two: InstanceArgs)
        {
          n->resolved = nullptr;
          if (!constObjectError)
            reportNoMatchingFunction(d, l.overloads, n->name, argTypes, c->args, classSubst, implicitObject ? types.lref(implicitObject) : nullptr,
                                     c->token); // `k(&c)` with k(int*) and k(double*)
          reportDeductionConflict(d, l.overloads, argTypes, n->name.last(), nullptr, c->token); // `refConv(1, 2.0)` for `refConv(const T&, T)`
          reportTemplatesRejected(d, l.overloads, argTypes, c->args, n->name.last(), classSubst, nullptr, c->token); // `make(1)` for `make(T) -> typename T::Value`
        }
        else if (!impl.lastArgumentsByType.why.empty())
          reportNotByType(impl.namePartText(n->name.last()), argTypes, c->token); // `once(1, Mode::A, Mode::B)` (design.md 32)
        else if (auto* only = static_cast<FunctionDecl*>(d); !checkArgumentCount(&only->params, impl.declaredTypeOf(d, classSubst, 0), (only->flags & DF_Variadic) != 0, c->args, c->token,
                                                                                    impl.namePartText(n->name.last())))
        {
          // `takeInt(item)` with a UniquePtr<Item>: a class where a parameter is a scalar, the checker's error
          checkScalarArguments(static_cast<FunctionDecl*>(d), impl.declaredTypeOf(d, classSubst, 0), c->args);
          checkExplicitArguments(static_cast<FunctionDecl*>(d), impl.declaredTypeOf(d, classSubst, 0), c->args);
          checkReferenceArguments(static_cast<FunctionDecl*>(d), impl.declaredTypeOf(d, classSubst, 0), c->args); // `setHalf(i)` for a double&
          if (const Ty* result = singleCandidateResult(only, classSubst, c->args, &n->name.last(), c))
          {
            record(n, impl.declaredTypeOf(d, classSubst, 0));
            return result;
          }
        }
        record(n, types.unknown());
        return unknown(Why::Overload);
      }
      if (ambiguous)
      {
        ++stats.callsAmbiguousArity;
        reportAmbiguousCall(c, n->name.last(), argTypes, tied, classSubst);
        // An argument of unknown type tied them: none called, as with no callee, which the code generator says where it is
        // reached. Until 2026-12-13 the first was, silently: `pick(viaTrait(5))` with `viaTrait` of a return type the checker
        // could not compute called pick(i32) beside pick(f64) (kpp/call_tied_by_an_argument_of_unknown_type_calls_none).
        if (tiedByUnknownArgument(argTypes, tied))
        {
          n->resolved = nullptr;
          record(n, types.unknown());
          return unknown(Why::Overload);
        }
      }
      ++stats.callsResolved;
      n->resolved = f;
      const Ty* fnTy = impl.declaredTypeOf(f, classSubst, 0);
      record(n, fnTy);
      bindCallOverloadSets(sets, f, classSubst, n->name.last(), argTypes, fnTy);
      if (fnTy && fnTy->kind == TyKind::Function)
        for (size_t i = 0; i < c->args.size() && i < fnTy->args.size(); ++i)
          noteZeroNull(c->args[i], fnTy->args[i]); // `count(0)` for a Node*
      return returnTypeOfCall(f, classSubst, c->args, &n->name.last(), c);
    }
    // Constructor call, functional cast, callable variable...
    const Ty* t = typeOfResolvedName(l, n->name.last(), n);
    // A callable variable named through a class template's instance (`Table<i32>::twice(x)`, `Table<i32>::functor(x)`):
    // of the type that instance gives it, as the name alone is (resolveName), not under the arguments of the instance the
    // call is written in, which are another's in a member of Table<i64>. Until 2026-12-04 that call went through an
    // i64(*)(i64) to Table<i32>'s function of i32, and through Twice<i64>::operator() on Table<i32>'s Twice<i32>, silently.
    if (d && d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef) && (n->name.parts.size() > 1 || n->name.typeQualifier) &&
        l.found == Found::Member && l.foundIn && l.foundIn->kind == ScopeKind::Class)
      if (Subst qualifier = impl.qualifierSubst(n->name, ctx(), 0, l.foundIn); !qualifier.pairs.empty())
      {
        if (activeSubst)
          for (const Subst::Pair& p : activeSubst->pairs)
            if (!qualifier.find(p.param))
              qualifier.pairs.push_back(p); // (a parameter the qualifier does not bind keeps the instance's argument)
        if (const Ty* typed = impl.declaredTypeOf(d, &qualifier, 0); typed && typed->isKnown() && !impl.containsAuto(typed))
          t = typed;
      }
    record(n, t);
    if (!sets.empty())
      bindOverloadSetsToConstructor(sets, t, c->args);
    if (d && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl ||
              (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))))
    {
      ++stats.callsResolved; // a functional cast, `int64_t(x)` included when int64_t is an imported typedef
      if (n->name.parts.size() > 1 &&
          (d->kind == NodeKind::UsingAliasDecl || d->kind == NodeKind::VariableDecl ||
           ((d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl) &&
            (d->templateParams.empty() ? !impl.effectiveParams(d).empty() : impl.enclosingParamCount(d) > 0))))
      {
        // `Table::value_type(65)`: the alias as the type path reads it, with the qualifier's
        // instantiation substituted (Array<unsigned char, 4>::value_type is unsigned char);
        // `Surface::const_iterator(surface)`: the nested class of the base
        // InfiniteRectangle<Chunk*> with that base's arguments; `Flag<A>::Enum(1)`: that instance's.
        // A class template nested in one, `Box<char>::Deep<long>()`: Deep<char, long> (until 2026-11-10
        // Deep<T, long>, which codegen could not emit).
        NamedType written{};
        written.kind = NodeKind::NamedType;
        written.token = n->token;
        written.name = n->name;
        if (const Ty* asType = typeOf(&written); asType && asType->isKnown())
          t = asType;
      }
      if (impl.isUndeducedClassTemplate(t) && Impl::deducesClassArgs(l, n->name.last()))
        if (const Ty* deduced = impl.deduceClassArgs(t, argTypesOf(c->args)))
        {
          record(n, deduced);
          return deduced; // `Pair(a, b)`, `Span(p, n)`: the class's arguments from a constructor (CTAD)
        }
      return t;
    }
    return callResultOfValue(t, c);
  }
  if (callee->kind == NodeKind::MemberExpr)
  {
    auto* m = static_cast<MemberExpr*>(callee);
    checkPostfixAfterParenthesisedType(m->base, m->token);
    const Ty* base = walkExpr(m->base);
    for (const NamePart& part : m->member.parts)
      for (Node* arg : part.templateArgs)
        walkTemplateArgument(arg);
    const Ty* object = (m->op == P::Arrow || m->op == P::SafeArrow) ? objectForArrow(base, 0, m->base) : base;
    if (m->member.empty())
    {
      record(m, types.unknown());
      return unknown(Why::Unsupported);
    }
    const NamePart& last = m->member.last();
    if (!object || !object->isKnown())
    {
      ++stats.membersUnknownBase;
      if (last.symbol != UINT32_MAX)
        ++stats.unknownBaseMembers[last.symbol];
      record(m, types.unknown());
      return unknown(Why::Base);
    }
    if (last.special == 1)
    {
      ++stats.membersBound;
      record(m, types.function(types.voidType(), {}, false));
      return types.voidType();
    }
    if (last.special == 2 && P(last.opToken) == P::LParen && m->member.parts.size() == 1 && types.stripRef(object)->kind == TyKind::Lambda)
    {
      // `runTest.operator()<CraftingMachine>(name)`: the lambda called, its template arguments
      // those written, then those its parameters deduce.
      ++stats.membersBound;
      record(m, types.stripRef(object));
      return callResultOfValue(object, c, &last);
    }
    if (last.special == 3 && last.convType)
    {
      // `commands.operator AllowedCommands::Enum()`: the class's conversion function to that type.
      walkType(last.convType);
      Subst cs;
      if (FunctionDecl* conv = impl.conversionFunctionTo(types.unqualified(types.stripRef(object)), typeOf(last.convType), cs))
      {
        const Ty* ft = impl.declaredTypeOf(conv, cs.pairs.empty() ? nullptr : &cs, 0);
        m->resolved = conv;
        ++stats.membersBound;
        record(m, ft);
        return ft->inner;
      }
    }
    uint32_t symbol = last.special == 2 && last.opToken < uint32_t(P::Count) ? impl.opSymbols[last.opToken] : last.symbol;
    if (symbol == UINT32_MAX)
    {
      record(m, types.unknown());
      return unknown(Why::Unsupported);
    }
    if (const Ty* builtin = types.unqualified(types.stripRef(object)); m->op == P::Dot && m->member.parts.size() == 1 && !last.hasTemplateArgs &&
                                                                       isBuiltinAppendTo(builtin, symbol))
      return builtinMemberCall(c, m, base, builtin);
    MemberResult r = memberOf(object, symbol, &m->member, m->token);
    m->resolved = r.decl;
    if ((!r.decl || r.decl->kind != NodeKind::FunctionDecl) && last.special == 2 && P(last.opToken) == P::Assign && c->args.size() == 1)
    {
      // `this->CollisionMask::operator=(other)` of a class declaring none: its implicit
      // assignment, of the class the name is qualified with (or the object's), giving the object.
      const Ty* target = types.unqualified(types.stripRef(object));
      if (m->member.parts.size() > 1)
      {
        NamedType written{};
        written.kind = NodeKind::NamedType;
        written.token = m->token;
        written.name = m->member;
        written.name.parts.count -= 1;
        if (const Ty* q = typeOf(&written); q && q->isKnown() && types.unqualified(types.stripRef(q))->kind == TyKind::Class)
          target = types.unqualified(types.stripRef(q));
      }
      if (target && target->kind == TyKind::Class)
      {
        ++stats.callsResolved;
        m->resolved = nullptr; // (the qualifier's class, which the name found instead)
        record(m, types.function(types.lref(target), {}, false));
        return types.lref(target);
      }
    }
    if (!r.decl)
    {
      if (r.why == Why::Base)
        ++stats.membersUnknownBase;
      record(m, types.unknown());
      return r.why == Why::None ? types.unknown() : unknown(r.why);
    }
    if (r.decl->kind == NodeKind::FunctionDecl)
    {
      std::vector<FunctionDecl*> tied;
      std::vector<const Ty*> argTypes = argTypesOf(c->args);
      if (leftToInstances(r.decl, r.overloads, argTypes))
      {
        c->templateArgCount = 0;
        m->resolved = nullptr;
        record(m, types.unknown());
        return unknown(Why::None);
      }
      // The object with its value category (argumentType's: an lvalue T&, an xvalue T&&, a prvalue
      // as T&& too), which a ref-qualified member function's candidacy depends on.
      const Ty* category = m->op == P::Arrow || m->op == P::SafeArrow ? types.lref(types.stripRef(object)) : argumentType(m->base, base, types);
      if (category && !category->isReference())
        category = types.rref(category);
      impl.lastArgumentsByType = {};
      FunctionDecl* f = nullptr;
      EntrySubsts entrySubsts;
      {
        Impl::AllowArgumentsByType byType(true); // (by type where by position takes none, as for a name: design.md 32)
        f = pickOverload(r.decl, r.overloads, argTypes, &r.subst, category, ambiguous, &last, c->args, &tied, entrySubsts.build(r.instances.get(), &r.subst));
      }
      if (entrySubsts.chosen)
        r.subst = *entrySubsts.chosen; // (the arguments of the instance whose member it is: InstanceArgs)
      if (f && !ambiguous && !probesSharedNodes())
        c->calleeClass = entrySubsts.chosenClass; // (codegen and the evaluator call that instance's)
      bool byTypeLeft = f && !ambiguous && impl.lastArgumentsByType.chosen == f && !arrangeByType(c->args, c->token);
      if (f && !ambiguous && !byTypeLeft)
      {
        checkConstObjectCall(f, object, m->token);
        checkRefQualifiedCall(f, category, m->token);
        checkExplicitArguments(f, impl.declaredTypeOf(f, &r.subst, 0), c->args);
        checkScalarArguments(f, impl.declaredTypeOf(f, &r.subst, 0), c->args, true);
      }
      if (!f)
      {
        bool constObjectError = checkConstObjectOverloads(r.decl, r.overloads, argTypes, &r.subst, object, &last, c->args, m->token); // `items.push_back(1)` on a const Vector
        ++stats.membersBound;
        c->templateArgCount = 0; // as for a name
        if (r.instances || !onlyPlainCandidate(r.decl, r.overloads)) // (one function of two instances is two: InstanceArgs)
        {
          m->resolved = nullptr;
          if (!constObjectError) // (`items.push_back(1)` on a const Vector is that error alone, not "no overload" too)
            reportNoMatchingMember(r.decl, r.overloads, object, symbol, argTypes, c->args, &r.subst, category, &last,
                                   m->token); // `s.find("x", 0, 5)`: String has no find of three
          reportDeductionConflict(r.decl, r.overloads, argTypes, last, object, m->token); // `box.both(1, 'c')` for `both(T, T)`
          reportTemplatesRejected(r.decl, r.overloads, argTypes, c->args, last, &r.subst, object, m->token); // `box.wide(1)` for `wide(T) requires (sizeof(T) > 4)`
        }
        else if (!impl.lastArgumentsByType.why.empty())
          reportNotByType(types.toString(types.unqualified(types.stripRef(object)), &impl.symbols) + "::" + impl.namePartText(last), argTypes, m->token);
        else if (auto* only = static_cast<FunctionDecl*>(r.decl);
                 !checkArgumentCount(&only->params, impl.declaredTypeOf(r.decl, &r.subst, 0), (only->flags & DF_Variadic) != 0, c->args, c->token, impl.namePartText(last)))
        {
          // `counter.add(item)` with a UniquePtr<Item>, as for a name
          checkScalarArguments(static_cast<FunctionDecl*>(r.decl), impl.declaredTypeOf(r.decl, &r.subst, 0), c->args);
          checkExplicitArguments(static_cast<FunctionDecl*>(r.decl), impl.declaredTypeOf(r.decl, &r.subst, 0), c->args);
          checkReferenceArguments(static_cast<FunctionDecl*>(r.decl), impl.declaredTypeOf(r.decl, &r.subst, 0), c->args);
          if (const Ty* result = singleCandidateResult(only, &r.subst, c->args, &last, c))
          {
            record(m, impl.declaredTypeOf(r.decl, &r.subst, 0));
            return result;
          }
        }
        record(m, types.unknown());
        return unknown(Why::Overload);
      }
      if (ambiguous)
      {
        ++stats.callsAmbiguousArity;
        reportAmbiguousCall(c, last, argTypes, tied, &r.subst);
        if (tiedByUnknownArgument(argTypes, tied)) // (as for a name: none called)
        {
          m->resolved = nullptr;
          record(m, types.unknown());
          return unknown(Why::Overload);
        }
      }
      ++stats.callsResolved;
      m->resolved = f;
      const Ty* fnTy = impl.declaredTypeOf(f, &r.subst, 0);
      // A plain `auto` member function's signature: the one its instance deduces (returnTypeOfCall's),
      // never what declaredTypeOf has cached by now, which another thread's walk of the body writes
      // or not yet: the member access was typed `auto(...)` or deduced, and counted dependent or
      // bound, by the threads' timing (`getScreenPositionFunction()`, the headline at -j 8 and 32).
      const Ty* deducedResult = nullptr;
      if (f->templateParams.empty() && f->returnType && !f->trailingReturn && Impl::astMentionsAuto(f->returnType) && fnTy &&
          fnTy->kind == TyKind::Function)
      {
        deducedResult = returnTypeOfCall(f, &r.subst, c->args, &last, c);
        const Ty* declared = impl.computeDeclaredType(f, &r.subst, 0); // (the auto one)
        if (deducedResult && deducedResult->isKnown() && declared && declared->kind == TyKind::Function)
        {
          std::vector<const Ty*> params(declared->args.begin(), declared->args.end());
          fnTy = types.functionLike(declared, impl.deducedShape(declared->inner, deducedResult), Span<const Ty*>{params.data(), uint32_t(params.size())});
        }
      }
      record(m, fnTy);
      if (fnTy && fnTy->kind == TyKind::Function)
        for (size_t i = 0; i < c->args.size() && i < fnTy->args.size(); ++i)
          noteZeroNull(c->args[i], fnTy->args[i]);
      if (types.isDependent(fnTy))
        ++stats.membersDependent;
      else
        ++stats.membersBound;
      bindCallOverloadSets(sets, f, &r.subst, last, argTypes, fnTy);
      return deducedResult ? deducedResult : returnTypeOfCall(f, &r.subst, c->args, &last, c);
    }
    if (r.type && types.isDependent(r.type))
      ++stats.membersDependent;
    else
      ++stats.membersBound;
    record(m, r.type ? r.type : types.unknown());
    if (r.why != Why::None)
      return unknown(r.why);
    return callResultOfValue(r.type, c);
  }
  const Ty* t = walkExpr(callee);
  return callResultOfValue(t, c);
}

auto GlobalScope::Impl::Walker::genericLambdaCall(const Ty* t, CallExpr* c, const NamePart* written) -> const Ty*
{
  t = types.unqualified(t); // `(*this->f)(x)` with a `const F*` f: the closure type the lambda's environment is kept for
  LambdaExpr* l = Impl::lambdaOf(t);
  std::vector<const Ty*> argTypes = argTypesOf(c->args);
  Subst deduced;
  std::vector<const Ty*> patterns(t->args.begin(), t->args.end());
  if (written && written->hasTemplateArgs)
  {
    bindExplicitArgs(l->templateParams, *written, c->args, deduced);
    for (const Ty*& pattern : patterns)
      pattern = impl.substitute(pattern, deduced);
  }
  impl.deduceParams(l->params, Span<const Ty*>{patterns.data(), uint32_t(patterns.size())}, argTypes, deduced);
  Subst own; // in parameter order: the instantiation's key
  for (Decl* p : l->templateParams)
  {
    const Ty* a = deduced.find(p);
    if (!a || !a->isKnown() || types.isDependent(a))
      return unknown(Why::Deduction);
    own.pairs.push_back({p, a});
  }
  if (own.pairs.size() > 8)
    return unknown(Why::Deduction);
  for (size_t i = 0; i < own.pairs.size(); ++i)
    c->templateArgs[i] = own.pairs[i].type;
  c->templateArgCount = uint8_t(own.pairs.size()); // the count last: other threads type the same call
  // The instantiation's own copy of the body, typed once (null while the lambda calls itself
  // through a capture).
  const Ty* callTy = instantiationDepth > maxInstantiationDepth ? nullptr : impl.checkLambdaInstance(t, own, nullptr, &stats);
  return callTy && callTy->kind == TyKind::Function ? callTy->inner : unknown(Why::AutoReturn);
}

auto GlobalScope::Impl::Walker::callResultOfValue(const Ty* t, CallExpr* c, const NamePart* written) -> const Ty*
{
  t = types.stripRef(t);
  if (!t || !t->isKnown())
    return types.unknown();
  // The value called as a message names it: a variable's name (`pointer(d)`, `sink(d)`).
  auto calleeName = [&]() -> std::string
  {
    if (c && c->callee && c->callee->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(c->callee)->name.empty())
      if (uint32_t s = static_cast<NameExpr*>(c->callee)->name.last().symbol; s != UINT32_MAX)
        return std::string(symbols.name(s));
    if (c && c->callee && c->callee->kind == NodeKind::MemberExpr && !static_cast<MemberExpr*>(c->callee)->member.empty())
      if (uint32_t s = static_cast<MemberExpr*>(c->callee)->member.last().symbol; s != UINT32_MAX)
        return std::string(symbols.name(s));
    return "the function called";
  };
  // The overload sets among the arguments take the function of their parameter's type ([over.over] 1), as a named
  // function's call binds them (bindCallOverloadSets): `add(true, &Renderer::draw)` with a lambda add taking a pointer to
  // a member. Until 2026-12-13 a call of a value bound none, and the name's first function was passed, silently.
  auto bindSetsTo = [&](Span<const Ty*> params)
  {
    if (c && callSets)
      for (const OverloadSetArgument& s : *callSets)
        if (s.index < params.size())
          bindOverloadSet(s, params[s.index]);
  };
  // While probing or substituting, the call forms only when its arguments are as many as the parameters take and each
  // converts to its parameter ([over.match.viable] 2 and 4): `requires(F f) { f(1); }` of an `int (*)(int*)` is unmet
  // ([expr.call] 7), and so is `decltype(f(x, y))` of a lambda taking one, more arguments than a function that is not
  // variadic takes or fewer than those without a default (a lambda's; a function type has none). An expansion `a...`
  // gives its pack's elements, each an argument of its own (argTypesOf). Until 2026-11-10 an argument that did not
  // convert left the call formed, and until 2026-11-30 the count too, and a pack was one argument matched with the first
  // parameter, so `decltype(f(a...))` of a lambda or a pointer to a function given one element never formed: a priority
  // tag's fallback was chosen instead, silently (spec templates/call_of_a_function_value_given_a_pack_in_a_signature).
  // A body's call is the code generator's error, as before. A literal 0 still reaches a pointer.
  auto argumentsConvert = [&](Span<const Ty*> params, bool variadic, LambdaExpr* l)
  {
    if (!c || (!probing && !substituting))
      return true;
    std::vector<Expr*> from;
    std::vector<const Ty*> given = argTypesOf(c->args, &from);
    // The count, where each argument is known (not a pack whose elements are not, nor one of a dependent type) and each
    // parameter is one (no pack).
    bool countKnown = true;
    for (size_t i = 0; i < given.size(); ++i)
      countKnown = countKnown && from[i] && given[i] && given[i]->isKnown() && !types.isDependent(given[i]);
    size_t total = params.size(), required = total;
    for (const Ty* p : params)
      countKnown = countKnown && p && p->kind != TyKind::Pack;
    if (l && l->params.size() == total)
    {
      required = 0;
      for (Decl* p : l->params)
      {
        countKnown = countKnown && !static_cast<ParamDecl*>(p)->isPack;
        required += !static_cast<ParamDecl*>(p)->defaultValue;
      }
    }
    if (countKnown && total > 0 && !types.isDependent(params[total - 1]) && impl.isText(params[total - 1]))
    {
      variadic = true; // (a Text parameter, the last, takes the remaining arguments, however many: design.md 14)
      required = std::min(required, total - 1);
    }
    if (countKnown && ((given.size() > total && !variadic) || given.size() < required))
      return false;
    if (l && !l->templateParams.empty())
      return true; // (a generic lambda's parameter types are deduced: genericLambdaCall)
    for (size_t i = 0; i < given.size() && i < params.size(); ++i)
    {
      const Ty* param = params[i];
      if (!given[i] || !given[i]->isKnown() || types.isDependent(given[i]) || given[i]->kind == TyKind::Pack || !param || !param->isKnown() ||
          types.isDependent(param) || param->kind == TyKind::Pack || impl.conversionRank(given[i], param, 0) < NotViable)
        continue;
      Expr* x = from[i];
      while (x && x->kind == NodeKind::ParenExpr)
        x = static_cast<ParenExpr*>(x)->inner;
      const Ty* target = types.unqualified(types.stripRef(param));
      if (x && x->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(x)->literalKind == TokenKind::Number &&
          isZeroLiteral(spelling(static_cast<LiteralExpr*>(x))) && (target->kind == TyKind::Pointer || target->kind == TyKind::MemberPointer))
        continue;
      return false;
    }
    return true;
  };
  if (t->kind == TyKind::Function)
  {
    if (c && !checkArgumentCount(nullptr, t, false, c->args, c->token, calleeName()))
      checkReferenceBindings(calleeName(), {}, t->args, c->args);
    bindSetsTo(t->args);
    return argumentsConvert(t->args, t->variadic, nullptr) ? t->inner : unknown(Why::Overload);
  }
  if (t->kind == TyKind::Pointer && t->inner->kind == TyKind::Function)
  {
    if (c && !checkArgumentCount(nullptr, t->inner, false, c->args, c->token, calleeName())) // `pointer(1, 2)` with an `int (*)(int)`
      checkReferenceBindings(calleeName(), {}, t->inner->args, c->args); // `pointer(d)` with a `void (*)(Base&&)`
    bindSetsTo(t->inner->args);
    return argumentsConvert(t->inner->args, t->inner->variadic, nullptr) ? t->inner->inner : unknown(Why::Overload);
  }
  if (t->kind == TyKind::Lambda)
  {
    LambdaExpr* l = Impl::lambdaOf(t);
    if (c && Impl::isGenericLambda(t))
      return l && !argumentsConvert(t->args, t->variadic, l) ? unknown(Why::Overload) : genericLambdaCall(t, c, written);
    if (c && l)
      checkReferenceBindings(calleeName(), l->params, t->args, c->args); // `lambda(d)` with `[](Base&& x)`
    bindSetsTo(t->args);
    if (!argumentsConvert(t->args, t->variadic, l))
      return unknown(Why::Overload);
    return t->inner ? t->inner : unknown(Why::AutoReturn);
  }
  if (t->kind == TyKind::Class)
  {
    // `fn(4)` with a conversion of fn to a pointer to a function: that function's result.
    auto surrogateCall = [&]() -> const Ty*
    {
      bool ambiguous = false;
      const Ty* through = impl.surrogateFunction(t, argTypesOf(c->args), ambiguous);
      if (!through)
        return nullptr;
      if (ambiguous)
        reportCheck(c->token, "the call of an object of " + types.toString(types.unqualified(t), &impl.symbols) + " is ambiguous between the functions its conversions give");
      const Ty* callee = types.unqualified(types.stripRef(through));
      callee = callee->kind == TyKind::Pointer ? types.unqualified(callee->inner) : callee;
      checkReferenceBindings(calleeName(), {}, callee->args, c->args);
      if (!ambiguous)
        bindSetsTo(callee->args);
      return callee->inner;
    };
    MemberResult r = memberOf(t, impl.opSymbols[uint32_t(P::LParen)], nullptr, c->token, false);
    if (r.decl && r.decl->kind == NodeKind::FunctionDecl)
    {
      bool ambiguous;
      std::vector<const Ty*> argTypes = argTypesOf(c->args);
      if (leftToInstances(r.decl, r.overloads, argTypes))
        return unknown(Why::None);
      std::vector<FunctionDecl*> tied;
      if (FunctionDecl* f = pickOverload(r.decl, r.overloads, argTypes, &r.subst, c ? objectOperand(c->callee, t) : t, ambiguous, nullptr, {}, &tied))
      {
        if (!ambiguous)
          checkConstObjectCall(f, t, c->token);
        if (c)
          recordObjectOperator(c, c->callOperator, ambiguous ? nullptr : f);
        // A closure base's call operator (`using Ts::operator()...;`, the overload-set idiom): the
        // lambda's call, as on the closure itself. Two that take the arguments alike (`[](int)
        // {...}` twice) are an ambiguous call, as in C++, never the first one's; and so are two of a
        // class's own (`c(size)` of a u64 with operator()(i32) and operator()(i64): until 2026-11-30 the
        // first one declared was called, a closure's ties alone were the error).
        if (ambiguous)
        {
          NamePart callOperator;
          callOperator.special = 2;
          callOperator.opToken = uint32_t(P::LParen);
          reportAmbiguousCall(c, callOperator, argTypes, tied, &r.subst);
        }
        if (ClosureCall* call = impl.closureCallOf(f))
          return callResultOfValue(call->closure, c, written);
        if (!ambiguous && callSets)
          bindCallOverloadSets(*callSets, f, &r.subst, written ? *written : NamePart{}, argTypes, impl.declaredTypeOf(f, &r.subst, 0));
        return returnTypeOfCall(f, &r.subst, c->args, nullptr);
      }
      if (const Ty* through = surrogateCall())
        return through;
      if (!r.instances && onlyPlainCandidate(r.decl, r.overloads) && // `sink(d)` with a `void operator()(Base&& x)`, as for a name
          !checkArgumentCount(&static_cast<FunctionDecl*>(r.decl)->params, impl.declaredTypeOf(r.decl, &r.subst, 0), (r.decl->flags & DF_Variadic) != 0, c->args, c->token,
                              calleeName()))
        checkReferenceArguments(static_cast<FunctionDecl*>(r.decl), impl.declaredTypeOf(r.decl, &r.subst, 0), c->args, calleeName());
      return unknown(Why::Overload);
    }
    if (const Ty* through = surrogateCall())
      return through;
    // `fn(4)` through a conversion to a function that has no mark (explicit by default: no surrogate call, as C++ forms
    // none of an explicit one): the rule's error (codegen said "S has no operator()").
    if (const Ty* to = nullptr; !r.decl && c && !probing && unmarkedScalarConversion(t, to, 0, true))
      reportExplicitError(c->token, "the call of an object of " + types.toString(types.unqualified(t), &impl.symbols) + " takes it only by its conversion operator to " +
                                      types.toString(to, &impl.symbols) + ", which converts only when marked implicit (design.md \"Explicit by default\")");
    return r.why == Why::Member ? unknown(Why::Member) : types.unknown();
  }
  if (t->kind == TyKind::Param)
    return t;
  return unknown(Why::Unsupported);
}

auto GlobalScope::Impl::Walker::reversedSubscript(const Ty* b, const Ty* base) -> bool
{
  if (b->kind == TyKind::Int || b->kind == TyKind::Char || b->kind == TyKind::Bool)
    return true;
  if (b->kind == TyKind::Enum)
    return !static_cast<EnumDecl*>(b->decl)->isClass;
  if (b->kind != TyKind::Class || typedUnionOf(b) || memberOf(b, impl.opSymbols[uint32_t(P::LBracket)], nullptr, 0, false).decl)
    return false;
  return impl.conversionRank(base, types.intType(64)) < Impl::NotViable; // (`oi[arr]`, through its conversion to an integer)
}

auto GlobalScope::Impl::Walker::subscriptIndexType(const Ty* t) -> bool
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (t && t->kind == TyKind::Class)
    t = builtinOperand(t) ? types.unqualified(types.stripRef(builtinOperand(t))) : nullptr; // (`scoped[oi]`)
  if (!t || !t->isKnown())
    return false;
  if (t->kind == TyKind::Enum)
    return t->decl && t->decl->kind == NodeKind::EnumDecl && !static_cast<EnumDecl*>(t->decl)->isClass && !static_cast<EnumDecl*>(t->decl)->isExplicitType;
  return t->kind == TyKind::Int || t->kind == TyKind::Char || t->kind == TyKind::Bool;
}

auto GlobalScope::Impl::Walker::promote(const Ty* t) -> const Ty*
{
  t = types.unqualified(types.stripRef(t));
  switch (t->kind)
  {
    case TyKind::Bool: case TyKind::Char: case TyKind::Int: return types.promoted(t); // (char32_t to unsigned int)
    case TyKind::Enum:
    {
      // One with a fixed underlying type promotes as that type does ([conv.prom]/4: an `enum :
      // long long` stays 64 bits, an `enum : uint8_t` is an int); another is an int (MSVC's).
      const Ty* u = impl.declaredUnderlying(t);
      return u && u->isKnown() && u->kind != TyKind::Enum ? promote(u) : types.intType(32);
    }
    default: return t;
  }
}

auto GlobalScope::Impl::Walker::operandType(Expr* e, const Ty* t) -> const Ty*
{
  if (!designatedBitField(e))
  {
    // (or a structured binding, which may name a bit field: bitFieldPromotion finds which)
    Expr* x = designatedName(e);
    Decl* d = x && x->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(x)->resolved : nullptr;
    if (!d || d->kind != NodeKind::VariableDecl || static_cast<VariableDecl*>(d)->structuredBindings.empty())
      return t; // (any other operand at once: no context made)
  }
  const Ty* promoted = impl.bitFieldPromotion(e, t, ctx().subst);
  return promoted ? promoted : t;
}

// An explicit type (`using X = explicit u16;`, design.md 33): the type, unqualified, or null.
static const Ty* explicitTypeOf(TypeTable& types, const Ty* t)
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  return t && t->kind == TyKind::Enum && t->decl && t->decl->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(t->decl)->isExplicitType ? t : nullptr;
}

auto GlobalScope::Impl::Walker::arithmetic(const Ty* a, const Ty* b) -> const Ty*
{
  a = promote(a);
  b = promote(b);
  return types.usualArithmetic(a, b);
}

// Whether f, an operator= member lookup found for class def, is one `a = b` of a def calls: def's
// own, or a base's that a using-declaration in def brings in (BoolConfigItem's `using
// StorageConfigItem<bool>::operator=;`). Any other base's is hidden by def's implicit assignment.
static bool callableAssignment(ClassDecl* def, FunctionDecl* f)
{
  if (!def || f->parent == def)
    return true;
  for (Decl* m : def->members)
    if (m->kind == NodeKind::UsingNameDecl)
    {
      const QualifiedName& name = static_cast<UsingNameDecl*>(m)->name;
      if (!name.empty() && name.last().special == 2 && P(name.last().opToken) == P::Assign)
        return true;
    }
  return false;
}

auto GlobalScope::Impl::Walker::operatorFunction(P op, const Ty* lhs, const Ty* rhs, uint32_t token, size_t arity, Subst& subst, bool& isMember, const Ty* object,
                                                 OperatorTie* tie) -> FunctionDecl*
{
  FunctionDecl* constViolation = nullptr; // the class's own operator, non-const, on a const lhs
  Subst violationSubst;
  FunctionDecl* member = nullptr; // the class's own operator that takes the operands
  Subst memberSubst;
  std::vector<FunctionDecl*> memberTied; // the class's own operators that take them equally well, member among them
  uint32_t symbol = impl.opSymbols[uint32_t(op)];
  const Ty* l = types.stripRef(lhs);
  isMember = false;
  // A class's own operators, and a kpp enum's (design.md 8.4: its methods are a class's; thread B, 2026-11-12: `a + b`
  // with `Dir operator+(const Dir&) const` in the enum was typed int32, and codegen refused "+ on a value of an enum class").
  bool enumMembers = l && l->kind == TyKind::Enum && l->decl && l->decl->kind == NodeKind::EnumDecl &&
                     (static_cast<EnumDecl*>(l->decl)->isKpp || static_cast<EnumDecl*>(l->decl)->isExplicitType); // (`class X : explicit T`)
  if (l && (l->kind == TyKind::Class || enumMembers))
  {
    MemberResult r = memberOf(l, symbol, nullptr, token, false);
    if (r.decl && r.decl->kind == NodeKind::FunctionDecl)
    {
      bool ambiguous;
      std::vector<const Ty*> argTypes;
      if (arity == 2)
        argTypes.push_back(rhs);
      std::vector<FunctionDecl*> tied;
      FunctionDecl* f = pickOverload(r.decl, r.overloads, argTypes, &r.subst, object ? object : lhs, ambiguous, nullptr, {}, &tied);
      // `a = b` of a class that declares no operator= of its own: its implicit copy or move
      // assignment, which hides every base's operator= (C++ [class.copy.assign]; a using-declaration
      // brings one in: BoolConfigItem's `using StorageConfigItem<bool>::operator=;`). Not the base's, which would leave the class's own members as they
      // were (classes/implicit_assignment_hides_base_operator).
      if (f && op == P::Assign && !enumMembers && f->parent && !callableAssignment(impl.classDefinition(l), f))
        f = nullptr;
      if (f && op == P::Assign && !enumMembers && arity == 2 && impl.implicitAssignmentBeats(impl.classDefinition(l), l, f, r.subst, rhs))
        f = nullptr;
      if (f)
      {
        if (!dropsObjectQualifier(f, lhs))
        {
          member = f;
          memberSubst = r.subst;
          memberTied = std::move(tied);
        }
        else
        {
          constViolation = f;
          violationSubst = r.subst;
        }
      }
    }
  }
  // Free function: look in the namespaces of both operand classes and enums and the current
  // scope; members are not candidates here (a class's own operator== hides no free one). The
  // operands' classes' friend operators are candidates beside them, with their classes'
  // arguments in out. quiet: a member operator takes the operands too, and the free one is only
  // ranked against it: no built-in operator is a candidate then, and nothing is reported.
  std::vector<const Ty*> argTypes{lhs};
  if (arity == 2)
    argTypes.push_back(rhs);
  std::vector<FunctionDecl*> freeTied; // the free operators that take the operands equally well, the one found among them
  // Two or more of the operators that take the operands, tied: said, or kept in *tie for the caller to say once it has
  // ranked a comparison's rewritten candidates beside them (overloadedOperator).
  auto tiedOperators = [&](std::vector<FunctionDecl*>& candidates, const Subst* classSubst, bool memberAndFree = false)
  {
    if (!memberAndFree && candidates.size() < 2)
      return;
    OperatorTie own;
    OperatorTie& kept = tie ? *tie : own;
    kept.found = true;
    kept.memberAndFree = memberAndFree;
    kept.token = token;
    kept.op = op;
    kept.operands = argTypes;
    kept.tied = std::move(candidates);
    kept.hasClassSubst = classSubst != nullptr;
    if (classSubst)
      kept.classSubst = *classSubst;
    if (!tie)
      sayOperatorTie(own);
  };
  auto findFree = [&](bool quiet, Subst& out) -> FunctionDecl*
  {
    Subst friendArgs;
    std::string conflict;
    InstanceArgs friendInstances; // (the friends of two instances of one class template: each with its own arguments)
    Lookup friends = impl.hiddenFriendLookup(symbol, argTypes, friendArgs, &conflict, &friendInstances);
    if (!conflict.empty() && !quiet)
      reportHere(token, conflict);
    InstanceArgs allInstances; // (friendInstances as entries of `all`, below)
    allInstances.substs = friendInstances.substs;
    allInstances.classes = friendInstances.classes;
    auto pick = [&](const Lookup& look) -> FunctionDecl*
    {
      bool ambiguous;
      std::vector<FunctionDecl*> tied;
      EntrySubsts entrySubsts;
      FunctionDecl* f = pickOverload(look.decl, look.overloads, argTypes, friendArgs.empty() ? nullptr : &friendArgs, nullptr, ambiguous, nullptr, {}, &tied,
                                     entrySubsts.build(allInstances.empty() ? nullptr : &allInstances, &friendArgs));
      if (!f)
        return nullptr;
      // (codegen finds the instance of a friend again by the operands: GlobalScope::hiddenFriendClass ranks the instances
      // declaring it as this does)
      const Subst* classArgs = entrySubsts.chosen ? entrySubsts.chosen : friendArgs.empty() ? nullptr : &friendArgs;
      // Against the built-in operator on the operands' conversions (no member operator here).
      if (!quiet)
        switch (impl.freeOperatorAgainstBuiltin(f, (f->flags & DF_Friend) ? classArgs : nullptr, op, argTypes))
        {
          case 0:
            return nullptr;
          case -1:
            reportHere(token, "the operator " + std::string(punctuatorSpelling(op)) + " on " + types.toString(types.unqualified(l), &symbols) +
                                  (arity == 2 ? " and " + types.toString(types.unqualified(types.stripRef(rhs)), &symbols) : std::string()) +
                                  " is ambiguous: the free operator" +
                                  std::string(punctuatorSpelling(op)) + " at " + impl.locationOf(f->file, f->token) +
                                  " takes an operand by a user-defined conversion, as the built-in operator does by a conversion operator");
            break;
        }
      if ((f->flags & DF_Friend) && classArgs)
        out = *classArgs;
      freeTied = std::move(tied);
      return f;
    };
    std::vector<Scope*> places;
    std::vector<const NamespaceDecl*> unnamed;
    for (const Ty* t : {l, types.stripRef(rhs)})
      if (t && (t->kind == TyKind::Class || t->kind == TyKind::Enum) && t->decl)
      {
        places.push_back(impl.operandScopeOf(t->decl));
        impl.associatedNamespaces(t, places, 0, nullptr, &unnamed); // (its bases' and its arguments' too, [basic.lookup.argdep] 2)
      }
    size_t argumentDependent = places.size(); // (the places before it argument-dependent lookup's: keepArgumentDependent)
    places.push_back(scope);
    // The file's private operators (design.md 15), where the scopes around the code do not pass its private
    // scope: a function's at the file's top level, in a namespace or out of its class's file (until 2026-12-01 none
    // of them, "no operator==", and another file's of a class of that file: kpp/private_operators_of_two_files).
    Scope* own = impl.privateScopeFor(scope, &locals);
    if (own)
      places.push_back(own);
    // Every place's operators ranked together, as C++ ranks argument-dependent lookup's and
    // ordinary lookup's ([over.match.oper] 3): from each place the innermost scope declaring the
    // name, and the operands' classes' friends. The first place with a viable one won:
    // `left / Path(right)` with left a filesystem::path took filesystem's operator/(const path&,
    // const path&), a path, over Filesystem's operator/(const path&, const Path&), which takes the
    // operands exactly and gives the Path C++ gives (language/operator_from_every_associated_namespace).
    std::vector<Entry> all;
    std::unordered_set<Decl*> seen;
    auto add = [&](const Lookup& look) {
      if (look.overloads)
      {
        for (const Entry& e : *look.overloads)
          if (e.decl && e.decl->kind == NodeKind::FunctionDecl && seen.insert(e.decl).second)
            all.push_back(e);
      }
      else if (look.decl && look.decl->kind == NodeKind::FunctionDecl && seen.insert(look.decl).second)
        all.push_back(Entry{look.decl, nullptr});
      allInstances.entry.resize(all.size(), -1);
    };
    for (size_t i = 0; i < places.size(); ++i)
      for (Scope* s = places[i]; s; s = s->parent)
      {
        if (s->kind == ScopeKind::Class)
          continue;
        Lookup look;
        if (!impl.lookupInScope(s, symbol, look, 0))
          continue;
        // (a namespace's `using ::operator==;`: the functions it names, Unreal's UEOps; until 2026-11-29 none, and the
        // declaration hid the global ones, so another namespace's viable operator was called: language/
        // using_declaration_of_global_functions_in_a_namespace)
        look = impl.withNamespaceUsings(look, 0);
        if (i < argumentDependent && !impl.keepArgumentDependent(look, unnamed))
          continue; // (an unnamed namespace's operators alone, which argument-dependent lookup does not see)
        if (look.decl && look.decl->kind == NodeKind::FunctionDecl)
          add(look);
        break;
      }
    impl.hideGlobalsRedeclared(all, own);
    allInstances.entry.resize(all.size(), -1); // (none of them a friend yet)
    if (friends.decl && !friendInstances.empty())
    {
      // (each instance's friends, one declaration as often as the instances have it)
      for (size_t i = 0; i < friends.overloads->size(); ++i)
        if (const Entry& e = (*friends.overloads)[i]; e.decl && e.decl->kind == NodeKind::FunctionDecl && !seen.count(e.decl))
        {
          all.push_back(e);
          allInstances.entry.push_back(i < friendInstances.entry.size() ? friendInstances.entry[i] : -1);
        }
    }
    else if (friends.decl)
      add(friends);
    if (!all.empty())
    {
      Lookup merged;
      merged.found = Found::Global;
      merged.decl = all[0].decl;
      merged.overloads = &all;
      if (FunctionDecl* f = pick(merged))
        return f;
    }
    return nullptr;
  };
  if (member)
  {
    // C++ ranks the class's own operator and the free ones together ([over.match.oper]): a free one
    // that takes the operands strictly better is called (`A{1} + 1.5` with A::operator+(int) beside
    // operator+(const A&, double): the free one, where the member was, silently another function
    // than C++'s; classes/operator_member_and_free_ranked_together).
    Subst freeSubst;
    if (FunctionDecl* free = impl.memberOperatorExact(member, memberSubst, rhs, arity) ? nullptr : findFree(true, freeSubst))
    {
      int better = impl.compareFreeWithMember(free, freeSubst, member, memberSubst, lhs, rhs, arity);
      if (better == 1)
      {
        subst = freeSubst;
        tiedOperators(freeTied, freeSubst.pairs.empty() ? nullptr : &freeSubst);
        return free;
      }
      // Neither takes the operands better: ambiguous, as in C++ (`m + 1` with M::operator+(long)
      // beside operator+(const M&, unsigned); the member was taken).
      if (better == 0 && !probing)
      {
        std::vector<FunctionDecl*> both{member, free};
        tiedOperators(both, nullptr, true);
        memberTied.clear(); // (said once)
      }
    }
    subst = memberSubst;
    isMember = true;
    // (the class's own operators, two or more tied: `m << size` with operator<<(i32) and operator<<(i64))
    tiedOperators(memberTied, &memberSubst);
    return member;
  }
  if (FunctionDecl* free = findFree(false, subst))
  {
    // (free ones tied: `std::cerr << size` of a usize with operator<<(StderrStream&, i32), (.., i64) and (.., u32))
    tiedOperators(freeTied, subst.pairs.empty() ? nullptr : &subst);
    return free;
  }
  // (A requirement's probe: none, as no operator takes a const object by a non-const member; `requires(const T& t, U u)
  // { t = u; }` was met by T::operator=(U).)
  if (constViolation && !probing)
  {
    // (no other operator takes it: the error, and the operator for the walk to go on with)
    checkConstObjectCall(constViolation, lhs, token);
    subst = violationSubst;
    isMember = true;
    return constViolation;
  }
  return nullptr;
}

auto GlobalScope::Impl::Walker::threeWayDefaulted(const Ty* lhs, const Ty* rhs, uint32_t token, FunctionDecl** function, bool* member) -> bool
{
  Subst subst;
  bool isMember;
  // (a tie among the class's operator<=>s is not said: `==` calls none of them, a defaulted one only through the == it
  // implies, which is one function; classes/equality_ignores_tied_three_way_operators)
  OperatorTie ignored;
  FunctionDecl* f = operatorFunction(P::Spaceship, lhs, rhs, token, 2, subst, isMember, nullptr, &ignored);
  if (!f || !defaultedWhereDeclared(f))
    return false; // (one defaulted after its declaration implies no ==, as in C++: [class.compare.default] 5)
  if (function)
    *function = f;
  if (member)
    *member = isMember;
  return true;
}

auto GlobalScope::Impl::Walker::implicitEquality(const Ty* lhs, const Ty* rhs, uint32_t token, FunctionDecl** function, bool* member) -> bool
{
  const Ty* cls = types.unqualified(types.stripRef(lhs));
  if (!cls || cls->kind != TyKind::Class)
    return false;
  // A struct's implicit == (design.md 31): two of one struct, never another type converted to it.
  if (const Ty* other = rhs ? types.unqualified(types.stripRef(rhs)) : nullptr; other == cls && impl.hasImplicitEquality(cls))
  {
    if (function)
      *function = nullptr;
    return true;
  }
  FunctionDecl* threeWay = nullptr;
  bool threeWayMember = false;
  if (!threeWayDefaulted(cls, cls, token, &threeWay, &threeWayMember))
    return false;
  if (impl.conversionRank(rhs, types.lref(types.qualified(cls, true, false))) >= Impl::NotViable)
    return false;
  if (function)
    *function = threeWay;
  if (member)
    *member = threeWayMember;
  return true;
}

auto GlobalScope::Impl::Walker::deletedDefaultedEquality(const Ty* cls, uint32_t token, int level, const std::string& prefix) -> std::string
{
  cls = cls ? types.unqualified(types.stripRef(cls)) : nullptr;
  ClassDecl* def = cls && cls->kind == TyKind::Class && cls->isKnown() && !types.isDependent(cls) && !Impl::mentionsUnknown(cls) && !Impl::lambdaOf(cls)
                     ? impl.classDefinition(cls)
                     : nullptr;
  if (!def || level > 8 || def->isTypedUnion || (def->attributes & ATTR_Draft))
    return {};
  Subst s = impl.substFor(cls);
  const Subst* sp = s.pairs.empty() ? nullptr : &s;
  // How a subobject of type t (an array's elements) compares: nothing when C++ compares it, else why not.
  auto compares = [&](const Ty* t, const std::string& name, bool base) -> std::string
  {
    t = types.unqualified(t);
    while (t->kind == TyKind::Array && t->inner)
      t = types.unqualified(t->inner);
    if (t->kind != TyKind::Class || typedUnionOf(t))
      return {}; // (a scalar's built-in ==; a typed union's, design.md 8.5)
    const Ty* operand = types.lref(types.qualified(t, true, false));
    Subst subst;
    bool isMember = false;
    FunctionDecl* f = nullptr;
    {
      bool wasProbing = probing;
      probing = true;
      f = operatorFunction(P::EqEq, operand, operand, token, 2, subst, isMember);
      bool implied = !f && threeWayDefaulted(operand, operand, token);
      probing = wasProbing;
      if (implied)
        return deletedDefaultedEquality(t, token, level + 1, name); // (the == its defaulted <=> implies)
      if (!f && impl.hasImplicitEquality(t))
        return {}; // a struct's implicit == (design.md 31)
    }
    if (f && (f->flags & DF_Delete))
      return "its " + name + " has a deleted operator==";
    if (f && (f->flags & DF_Default) && f->parent == impl.classDefinition(t))
      return deletedDefaultedEquality(t, token, level + 1, name);
    if (f)
      return {};
    // The built-in == on the operands' conversions (a class converting to bool).
    if (builtinOperand(operand))
      return {};
    const Ty* lc = nullptr, *rc = nullptr;
    if (impl.builtinOperands(P::EqEq, impl.conversionObject(operand), impl.conversionObject(operand), &lc, &rc, nullptr))
      return {};
    return "its " + name + (base ? std::string() : ", a " + types.toString(t, &impl.symbols) + ",") + " has no operator==";
  };
  std::vector<const Ty*> bases;
  if (impl.directBases(cls, def, bases))
    for (const Ty* b : bases)
    {
      const Ty* base = types.unqualified(types.stripRef(b));
      std::string name = (level > 0 ? prefix + "'s base " : "base ") + types.toString(base, &impl.symbols);
      if (std::string why = compares(base, name, true); !why.empty())
        return why;
    }
  for (Decl* m : membersRead(def))
  {
    if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef)) || static_cast<VariableDecl*>(m)->name.empty())
      continue;
    const Ty* t = impl.declaredTypeOf(m, sp, 0);
    if (!t || !t->isKnown() || types.isDependent(t) || Impl::mentionsUnknown(t))
      continue;
    std::string name = (level > 0 ? prefix + "'s member " : "member ") + std::string(symbols.name(static_cast<VariableDecl*>(m)->name.last().symbol));
    if (t->isReference())
      return "its " + name + " is a reference";
    if (std::string why = compares(t, name, false); !why.empty())
      return why;
  }
  return {};
}

auto GlobalScope::Impl::Walker::rewrittenBeats(P op, FunctionDecl* f, const Subst& subst, bool member, const Ty* lhs, const Ty* rhs, uint32_t token) -> bool
{
  std::vector<int> mine = impl.binaryOperatorRanks(f, subst, member, lhs, rhs);
  if (mine.size() != 2)
    return false;
  bool mineTemplate = !f->templateParams.empty();
  // (theirs ranks the operands in the candidate's own order: the reversed one takes rhs first)
  auto beats = [&](FunctionDecl* g, const std::vector<int>& theirs, bool reversed) {
    if (!g || g == f || theirs.size() != 2)
      return false;
    int l = reversed ? theirs[1] : theirs[0], r = reversed ? theirs[0] : theirs[1];
    if (l <= mine[0] && r <= mine[1] && (l < mine[0] || r < mine[1]))
      return true;
    return l == mine[0] && r == mine[1] && mineTemplate && g->templateParams.empty();
  };
  P with = op == P::EqEq || op == P::NotEq ? P::EqEq : P::Spaceship;
  // (the winner, for a requirement's access check: rewrittenChosen)
  auto wins = [&](FunctionDecl* g, bool member, bool reversed)
  {
    rewrittenChosen = g;
    rewrittenMember = member;
    rewrittenReversed = reversed;
    return true;
  };
  // (each candidate's tie among the operators that take the operands is said only if it is called)
  if (op != P::EqEq && op != P::Spaceship) // (`a == b`'s forward candidate is f itself, and the forward <=> where op is <=>)
  {
    Subst forward;
    bool forwardMember = false;
    OperatorTie forwardTie;
    if (FunctionDecl* g = operatorFunction(with, lhs, rhs, token, 2, forward, forwardMember, nullptr, &forwardTie))
      if (beats(g, impl.binaryOperatorRanks(g, forward, forwardMember, lhs, rhs), false))
      {
        sayOperatorTie(forwardTie);
        return wins(g, forwardMember, false);
      }
  }
  Subst reversed;
  bool reversedMember = false;
  OperatorTie reversedTie;
  if (FunctionDecl* g = operatorFunction(with, rhs, lhs, token, 2, reversed, reversedMember, nullptr, &reversedTie))
    if (beats(g, impl.binaryOperatorRanks(g, reversed, reversedMember, rhs, lhs), true))
    {
      sayOperatorTie(reversedTie);
      return wins(g, reversedMember, true);
    }
  return false;
}

auto GlobalScope::Impl::Walker::overloadedOperator(P op, const Ty* lhs, const Ty* rhs, uint32_t token, size_t arity, bool countFailure, const Ty* lhsOperand,
                                                  const Expr* rhsValue) -> const Ty*
{
  const Ty* l = types.stripRef(lhs);
  Subst subst;
  bool isMember;
  Span<Expr*> none;
  // The left operand as an argument (an lvalue a reference): a free `Stream& operator<<(Stream&,
  // const char*)` binds the stream lvalue.
  operatorChosen = nullptr;
  operatorCall = OperatorCall::Undecided;
  rewrittenChosen = nullptr;
  rewrittenMember = false;
  rewrittenReversed = false;
  // A left operand no reference is a prvalue (an lvalue came as T&, an xvalue as T&&): a member's object, for `&` beside `&&`.
  const Ty* prvalue = lhsOperand && lhsOperand->kind == TyKind::Class ? types.rref(lhsOperand) : nullptr;
  bool comparison = arity == 2 && (op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq || op == P::EqEq || op == P::NotEq);
  // (a comparison's tie among the operators that take the operands, said once its rewritten candidates are ranked:
  // `id == n` with Id's operator==s tied on n's conversions calls Number's reversed, and nothing is ambiguous)
  OperatorTie tie;
  if (FunctionDecl* f = operatorFunction(op, lhsOperand ? lhsOperand : lhs, rhs, token, arity, subst, isMember, prvalue, comparison ? &tie : nullptr))
  {
    // `one < 1.5` with a member operator<(const Box&), which converts 1.5 by a constructor, and an
    // operator<=> template taking it as it is: the rewritten `(one <=> 1.5) < 0`, a better match
    // (classes/rewritten_three_way_beats_operator_needing_a_conversion; it compared 1 with 1);
    // `w != x` with an operator!= template beside an operator== taking x as well: `!(w == x)`.
    if (comparison && rewrittenBeats(op, f, subst, isMember, lhsOperand ? lhsOperand : lhs, rhs, token))
    {
      operatorCall = OperatorCall::Rewritten;
      return types.boolType();
    }
    sayOperatorTie(tie);
    // A member that takes the right operand by a user-defined conversion against the built-in
    // operator through the left one's conversion operator: neither is better, as C++ ranks them
    // (B's `float32x4 < __m128`, which clang rejects; kpp took the member).
    if (isMember && arity == 2 && !probing && impl.memberOperatorAgainstBuiltin(f, subst.empty() ? nullptr : &subst, op, lhs, rhs) < 0)
      reportHere(token, "the operator " + std::string(punctuatorSpelling(op)) + " on " + types.toString(types.unqualified(l), &symbols) + " and " +
                          types.toString(types.unqualified(types.stripRef(rhs)), &symbols) + " is ambiguous: the member operator" +
                          std::string(punctuatorSpelling(op)) + " at " + impl.locationOf(f->file, f->token) +
                          " takes the right operand by a user-defined conversion, as the built-in operator takes the left one by its conversion operator");
    operatorChosen = f;
    operatorIsMember = isMember;
    operatorCall = OperatorCall::Function;
    // An operand its parameter takes by a converting constructor (checkCopyAmbiguity: `number == 5` through a member
    // operator==(const Number&), beside implicit Number(i64) and Number(f64)).
    if (f->templateParams.empty())
    {
      std::vector<std::pair<const Ty*, const Expr*>> taken; // (each parameter's operand, and the right one's expression)
      if (!isMember)
        taken.push_back({lhsOperand ? lhsOperand : lhs, nullptr});
      if (arity == 2)
        taken.push_back({rhs, rhsValue});
      for (size_t i = 0; i < taken.size() && i < f->params.size(); ++i)
        if (const Ty* p = taken[i].first ? impl.declaredTypeOf(f->params[i], subst.empty() ? nullptr : &subst, 0) : nullptr)
          checkCopyAmbiguity(taken[i].first, p, token, taken[i].second);
    }
    // The operands a template deduces from: a member's object is not one of them.
    std::vector<const Ty*> operands;
    if (!isMember)
      operands.push_back(lhsOperand ? lhsOperand : lhs);
    if (arity == 2)
      operands.push_back(rhs);
    return returnTypeOfCall(f, isMember || !subst.empty() ? &subst : nullptr, none, nullptr, nullptr, &operands);
  }
  if (arity == 2)
  {
    // The comparisons C++ rewrites when the class defines no operator for them: `a != b` is
    // `!(a == b)`, `a < b` and the other orderings are `(a <=> b) < 0`, and a defaulted
    // operator<=> gives `==` too. The function each calls through is kept, for a requirement's access check
    // (rewrittenChosen; null for a struct's implicit ==).
    auto rewritten = [&](FunctionDecl* g, bool member, bool reversed)
    {
      operatorCall = OperatorCall::Rewritten;
      rewrittenChosen = g;
      rewrittenMember = g && member;
      rewrittenReversed = reversed;
      return types.boolType();
    };
    FunctionDecl* g = nullptr;
    bool gMember = false;
    switch (op)
    {
      case P::NotEq:
      {
        // `id != n`: the forward `!(id == n)` ranked against the reversed `!(n == id)`, as C++ ranks them ([over.match.oper]
        // 3.4, [over.match.best]): Number's operator==, which takes both operands as they are, over Id's two, which take n
        // by its conversions and tie. Until 2026-12-03 the forward one wherever there was one (Id's first, silently, then the
        // error for the tie; classes/reversed_equality_beats_operators_tied_by_conversions). Codegen and the interpreter
        // read which on the node (BinaryExpr::rewrittenReversed).
        OperatorTie forwardTie;
        if ((g = operatorFunction(P::EqEq, lhs, rhs, token, 2, subst, isMember, nullptr, &forwardTie)))
        {
          if (rewrittenBeats(P::EqEq, g, subst, isMember, lhs, rhs, token))
            return rewritten(rewrittenChosen, rewrittenMember, true);
          sayOperatorTie(forwardTie);
          return rewritten(g, isMember, false);
        }
        if (threeWayDefaulted(lhs, rhs, token, &g, &gMember))
          return rewritten(g, gMember, false);
        if ((g = operatorFunction(P::EqEq, rhs, lhs, token, 2, subst, isMember)))
          return rewritten(g, isMember, true); // `3 != id` through Id::operator==(int): the operands reversed
        if (implicitEquality(lhs, rhs, token, &g, &gMember))
          return rewritten(g, gMember, false);
        if (implicitEquality(rhs, lhs, token, &g, &gMember))
          return rewritten(g, gMember, true);
        break;
      }
      case P::EqEq:
        if (threeWayDefaulted(lhs, rhs, token, &g, &gMember))
          return rewritten(g, gMember, false);
        if ((g = operatorFunction(P::EqEq, rhs, lhs, token, 2, subst, isMember)))
          return rewritten(g, isMember, true);
        if (implicitEquality(lhs, rhs, token, &g, &gMember))
          return rewritten(g, gMember, false);
        if (implicitEquality(rhs, lhs, token, &g, &gMember))
          return rewritten(g, gMember, true);
        break;
      case P::Less: case P::Greater: case P::LessEq: case P::GreaterEq:
      {
        // `minimum < scale` through scale's operator<=>(const double&) too: C++20's reversed
        // candidate, `0 < (scale <=> minimum)`; and where both take the operands, the better one, as for `!=` above
        // (`m < two` with Meters' operator<=>(const Meters&), taking two by its conversion, and Length's
        // operator<=>(const Meters&): `0 < (two <=> m)`; classes/reversed_comparison_beats_forward_one_needing_a_conversion).
        OperatorTie forwardTie;
        if ((g = operatorFunction(P::Spaceship, lhs, rhs, token, 2, subst, isMember, nullptr, &forwardTie)))
        {
          if (rewrittenBeats(P::Spaceship, g, subst, isMember, lhs, rhs, token))
            return rewritten(rewrittenChosen, rewrittenMember, true);
          sayOperatorTie(forwardTie);
          return rewritten(g, isMember, false);
        }
        if ((g = operatorFunction(P::Spaceship, rhs, lhs, token, 2, subst, isMember)))
          return rewritten(g, isMember, true);
        break;
      }
      case P::Spaceship:
      {
        // `minimum <=> scale`: the reversed `0 <=> (scale <=> minimum)`, of that call's type, or the library's
        // strong_ordering where the call gives a number (turnedOrderType).
        Subst reversed;
        if (FunctionDecl* f = operatorFunction(P::Spaceship, rhs, lhs, token, 2, reversed, isMember))
        {
          std::vector<const Ty*> operands;
          if (!isMember)
            operands.push_back(rhs);
          operands.push_back(lhs);
          operatorCall = OperatorCall::Rewritten;
          const Ty* type = returnTypeOfCall(f, isMember || !reversed.empty() ? &reversed : nullptr, none, nullptr, nullptr, &operands);
          rewrittenChosen = f;
          rewrittenMember = isMember;
          rewrittenReversed = true;
          return turnedOrderType(type);
        }
        break;
      }
      default:
        break;
    }
  }
  // Operators every class has or that always yield bool.
  switch (op)
  {
    case P::Assign:                                   // implicit copy/move assignment
      // A requirement's probe (`requires(T& t, U u) { t = u; }`): an assignment C++ refuses is no well-formed
      // expression, so the requirement is not met ([expr.prim.req] 5). Elsewhere the checks below say why.
      if (probing && !probedAssignment(l, lhsOperand, rhs))
        return types.unknown();
      if (l && l->kind == TyKind::Class)
      {
        const Ty* self = types.lref(types.qualified(l, true, false));
        checkConstModification(token, l, "assignment to");
        checkImplicitAssignmentVolatile(l, rhs, token);
        checkExplicitCopy(rhs, self, token, rhsValue); // `s = 5;`: its operator=(const S&) given 5
      }
      else if (l && rhs && types.unqualified(types.stripRef(rhs))->kind == TyKind::Class && impl.conversionRank(rhs, l, 0) >= NotViable)
        reportUnmarkedOperand(rhs, "=", token); // `kind = result;` through an operator explicit by default
      operatorCall = OperatorCall::Builtin;
      return l && l->kind == TyKind::Class ? types.lref(l) : lhs; // (a class's implicit operator= gives T&: `S& r = (a = b);`, `(a = b)(0)` on an lvalue)
    case P::AndAnd: case P::OrOr: case P::Bang:
      operatorCall = OperatorCall::Builtin;
      return types.boolType();
    case P::EqEq: case P::NotEq: case P::Less: case P::Greater: case P::LessEq: case P::GreaterEq:
      if (l && l->kind == TyKind::Enum)
      {
        operatorCall = OperatorCall::Builtin;
        return types.boolType();
      }
      break;
    default:
      break;
  }
  return countFailure ? unknown(Why::Operator) : nullptr;
}

auto GlobalScope::Impl::Walker::deletedAssignment(const Ty* cls, bool move, int level, const std::string& prefix, bool defaulted) -> std::string
{
  cls = cls ? types.unqualified(types.stripRef(cls)) : nullptr;
  ClassDecl* def = cls && cls->kind == TyKind::Class && cls->isKnown() && !types.isDependent(cls) && !Impl::mentionsUnknown(cls) && !Impl::lambdaOf(cls)
                     ? impl.classDefinition(cls)
                     : nullptr;
  if (!def || level > 8 || def->isTypedUnion || def->keyword == Kw::union_ || (def->attributes & ATTR_Draft))
    return {};
  Subst s = impl.substFor(cls);
  const Subst* sp = s.pairs.empty() ? nullptr : &s;
  // Its own special members: an operator= or a constructor taking the class alone (the rest defaulted).
  FunctionDecl* copyAssign = nullptr;
  FunctionDecl* moveAssign = nullptr;
  bool copyConstructor = false, moveConstructor = false, destructor = false;
  for (Decl* m : membersRead(def))
  {
    if (m->kind != NodeKind::FunctionDecl || m->builtin)
      continue;
    auto* f = static_cast<FunctionDecl*>(m);
    if (f->flags & DF_Destructor)
    {
      destructor = true;
      continue;
    }
    if (!f->templateParams.empty() || f->params.empty() || f->name.empty())
      continue;
    // (one whose requires clause the class's arguments fail is none of its members: Unreal's TOptional<FText> has
    // `operator=(TOptional&&) requires (!isMoveConstructible<OptionalType>) = delete` beside the one that holds, and
    // until 2026-11-22 the last declared was taken, so a class with a TOptional<FText> member had no assignment)
    if (f->requiresClause && sp)
      if (std::optional<bool> holds = impl.constraintValue(f->requiresClause, f, s); holds && !*holds)
        continue;
    bool rest = true;
    for (size_t i = 1; i < f->params.size(); ++i)
      rest = rest && static_cast<ParamDecl*>(f->params[i])->defaultValue;
    const Ty* p = impl.declaredTypeOf(f->params[0], sp, 0);
    if (!rest || !p || !p->isKnown() || types.unqualified(types.stripRef(p)) != cls)
      continue;
    bool assign = f->name.last().special == 2 && P(f->name.last().opToken) == P::Assign && f->params.size() == 1;
    if (f->flags & DF_Constructor)
      (p->kind == TyKind::RRef ? moveConstructor : copyConstructor) = p->isReference();
    else if (assign)
      (p->kind == TyKind::RRef ? moveAssign : copyAssign) = f;
  }
  if (level == 0 && (copyAssign || (moveAssign && move)))
  {
    // An operator= of its own, the walk's choice or none: not the implicit one. A defaulted one the walk calls
    // (defaulted) assigns the bases and members as the implicit one would, below: a copy by copies, a move by moves.
    FunctionDecl* own = moveAssign && move ? moveAssign : copyAssign;
    if (!defaulted || !(own->flags & DF_Default))
      return {};
    move = own == moveAssign;
  }
  else if (level == 0 && (moveConstructor || moveAssign))
    return std::string("it declares a move ") + (moveConstructor ? "constructor" : "assignment") + ", so its copy assignment is deleted";
  if (level > 0)
  {
    std::string member = "its " + prefix;
    // A move takes its move assignment, where it has one (declared, or implicit: none of its
    // copy constructor, copy assignment, move constructor or destructor declared); else its copy.
    if (move && !moveAssign && (copyConstructor || copyAssign || moveConstructor || destructor))
      move = false;
    FunctionDecl* own = move ? moveAssign : copyAssign;
    if (own && (own->flags & DF_Delete))
      return member + " has a deleted " + (move ? "move" : "copy") + " assignment";
    if (own && !(own->flags & DF_Default))
      return {}; // (its own, which assigns as it is written)
    if (!own && !move && (moveConstructor || moveAssign))
      return member + " declares a move " + (moveConstructor ? "constructor" : "assignment") + ", so its copy assignment is deleted";
  }
  // The implicit (or defaulted) one assigns the bases and members: each must be assignable.
  auto subobjects = [&]() -> std::string
  {
    std::vector<const Ty*> bases;
    if (impl.directBases(cls, def, bases))
      for (const Ty* b : bases)
      {
        std::string name = types.toString(types.unqualified(types.stripRef(b)), &impl.symbols);
        if (std::string why = deletedAssignment(b, move, level + 1, "base " + name); !why.empty())
          return why;
      }
    for (Decl* m : membersRead(def))
    {
      if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef)) || static_cast<VariableDecl*>(m)->name.empty())
        continue;
      const Ty* t = impl.declaredTypeOf(m, sp, 0);
      if (!t || !t->isKnown() || types.isDependent(t))
        continue;
      std::string name = (level > 0 ? prefix + "'s member " : "member ") + std::string(symbols.name(static_cast<VariableDecl*>(m)->name.last().symbol));
      if (t->isReference())
        return "its " + name + " is a reference";
      if (Impl::isConstObject(t))
        return "its " + name + " is const";
      while (t->kind == TyKind::Array && t->inner)
        t = t->inner;
      if (t->kind == TyKind::Class)
        if (std::string why = deletedAssignment(t, move, level + 1, name); !why.empty())
          return why;
    }
    return std::string();
  };
  std::string why = subobjects();
  // A move that gets here is by the implicit or a defaulted move assignment (a user-provided or deleted one of its own
  // returned above). C++ defines that one as deleted, and such a one is no candidate ([over.match.funcs] 8): the copy
  // assignment takes the rvalue (`s = S()` of an S whose member's move assignment is deleted and copy assignment is
  // not). For the defaulted one the walk calls, deletedDefaultedAssignment decides.
  if (!why.empty() && move && !defaulted && deletedAssignment(cls, false, level, prefix).empty())
    return {};
  return why;
}

auto GlobalScope::Impl::Walker::deletedDefaultedAssignment(const Ty* cls, FunctionDecl* f) -> std::string
{
  const Ty* own = cls ? types.unqualified(types.stripRef(cls)) : nullptr;
  ClassDecl* def = own && own->kind == TyKind::Class && own->isKnown() && !types.isDependent(own) && !Impl::mentionsUnknown(own) ? impl.classDefinition(own) : nullptr;
  if (!def || f->params.empty())
    return {};
  bool move = impl.selfParameter(f->params[0], def) == 3;
  std::string why = deletedAssignment(own, move, 0, {}, true);
  if (why.empty() || !move)
    return why;
  // A defaulted move assignment C++ defines as deleted is no candidate ([over.match.funcs] 8): the copy assignment takes
  // the rvalue, one of its own that is not deleted (none is left when it declares the move assignment).
  FunctionDecl* copy = impl.specialMembersOf(def).copyAssign;
  if (!copy || (copy->flags & DF_Delete))
    return why;
  if (!(copy->flags & DF_Default))
    return {};
  return deletedAssignment(own, false, 0, {}, true).empty() ? std::string() : why;
}

auto GlobalScope::Impl::Walker::probedAssignment(const Ty* l, const Ty* lhsOperand, const Ty* rhs) -> bool
{
  if (!l || !rhs || !l->isKnown() || !rhs->isKnown() || types.isDependent(l) || types.isDependent(rhs) || Impl::mentionsUnknown(l) || Impl::mentionsUnknown(rhs))
    return true; // (decided once both are known)
  const Ty* own = types.unqualified(l);
  if (own->kind != TyKind::Class)
  {
    // A built-in assignment changes a modifiable lvalue ([expr.ass] 1).
    if (!own->isArithmetic() && own->kind != TyKind::Enum && own->kind != TyKind::Pointer && own->kind != TyKind::MemberPointer)
      return true;
    return !l->isConst && (!lhsOperand || lhsOperand->kind == TyKind::LRef);
  }
  // The implicit assignments are no const (nor volatile) members.
  if (l->isConst || l->isVolatile)
    return false;
  ClassDecl* def = impl.classDefinition(own);
  if (!def || def->isTypedUnion || (def->attributes & ATTR_Draft) || Impl::lambdaOf(own))
    return true;
  // A copy or move assignment of its own, none of which took the value (the walk calls the one that does), leaves no
  // implicit one that may: a declared copy assignment suppresses both, a declared move assignment the move, and it
  // deletes the copy ([class.copy.assign] 2, 4).
  SpecialMembers special = impl.specialMembersOf(def);
  if (special.copyAssign || special.copyAssignNonConst || special.moveAssign)
    return false;
  // The value converted to the class implicitly (explicit by default, an unmarked constructor converts nothing:
  // Vector's assign took the assignment path for a Counted of an unmarked Counted(int)).
  if (!rhs->isBraceList() && impl.conversionRank(rhs, types.lref(types.qualified(own, true, false)), 0) >= NotViable)
    return false;
  // A copy from an lvalue of the class (or of one derived from it), else a move, by one C++ does not define as deleted.
  const Ty* object = types.unqualified(types.stripRef(rhs));
  bool copy = rhs->kind == TyKind::LRef && object && (object == own || (object->kind == TyKind::Class && impl.isBaseClass(own, object)));
  return deletedAssignment(own, !copy, 0, {}).empty();
}

auto GlobalScope::Impl::Walker::probedScalarConversion(Expr* value, const Ty* given, const Ty* target) -> bool
{
  const Ty* to = target ? types.unqualified(types.stripRef(target)) : nullptr;
  const Ty* from = given ? types.unqualified(types.stripRef(given)) : nullptr;
  Expr* inner = value;
  while (inner && inner->kind == NodeKind::ParenExpr)
    inner = static_cast<ParenExpr*>(inner)->inner;
  if (!to || !from || !inner || !to->isKnown() || !from->isKnown() || types.isDependent(to) || types.isDependent(from) || Impl::mentionsUnknown(to) ||
      Impl::mentionsUnknown(from) || from->isBraceList() || inner->kind == NodeKind::LiteralExpr || inner->kind == NodeKind::BraceInitExpr)
    return true;
  bool scalarTo = to->isArithmetic() || to->kind == TyKind::Enum || (to->kind == TyKind::Pointer && to->inner && to->inner->kind != TyKind::Function);
  bool scalarFrom = from->isArithmetic() || from->kind == TyKind::Enum || from->kind == TyKind::Pointer;
  if (!scalarTo || !scalarFrom)
    return true;
  return impl.conversionRank(argumentType(value, given, types), to, 0) < NotViable;
}

auto GlobalScope::Impl::Walker::isAssignmentOp(P op) -> bool
{
  switch (op)
  {
    case P::Assign: case P::PlusAssign: case P::MinusAssign: case P::StarAssign: case P::SlashAssign: case P::PercentAssign:
    case P::AmpAssign: case P::PipeAssign: case P::CaretAssign: case P::ShlAssign: case P::ShrAssign:
      return true;
    default:
      return false;
  }
}

auto GlobalScope::Impl::Walker::builtinOperandsOf(P op, Expr* le, const Ty* l, Expr* re, const Ty* r, uint32_t token) -> std::pair<const Ty*, const Ty*>
{
  if (!l || (re && !r))
    return {nullptr, nullptr};
  const Ty* lc = nullptr, *rc = nullptr;
  bool ambiguous = false;
  if (impl.builtinOperands(op, impl.conversionObject(argumentType(le, l, types)), re ? impl.conversionObject(argumentType(re, r, types)) : nullptr, &lc, &rc,
                           &ambiguous))
    return {lc, rc};
  // Two built-in candidates equally good (`a + 1` of a class converting to int and to double: operator+(int, int) and
  // operator+(double, int)), or the best one's operand converting ambiguously: C++'s ambiguous operator (codegen said
  // "A has no operator+").
  if (ambiguous && !probing && !activeSubst && file)
  {
    std::string text = file->tokens && token < file->tokens->size() ? Impl::spelledTokens(file, token, token) : std::string("operator");
    std::string operands = types.toString(types.unqualified(types.stripRef(l)), &impl.symbols) +
                           (re ? " and " + types.toString(types.unqualified(types.stripRef(r)), &impl.symbols) : std::string());
    reportCheck(token, "the built-in " + text + " of " + operands + " is ambiguous: more than one of the built-in candidates takes the operands'"
                       " conversions equally well ([over.match.oper] 3.3, [over.built])");
  }
  return {nullptr, nullptr};
}

auto GlobalScope::Impl::Walker::builtinOperand(const Ty* t) -> const Ty*
{
  const Ty* s = types.stripRef(t);
  if (!s || s->kind != TyKind::Class)
    return t;
  return impl.scalarConversionOf(s);
}

auto GlobalScope::Impl::Walker::unmarkedScalarConversion(const Ty* t, const Ty*& scalar, int depth, bool toFunction) -> FunctionDecl*
{
  const Ty* c = t ? types.unqualified(types.stripRef(t)) : nullptr;
  ClassDecl* def = c && c->kind == TyKind::Class && c->isKnown() && !types.isDependent(c) ? impl.classDefinition(c) : nullptr;
  if (!def || depth > 8 || !explicitByDefaultOn())
    return nullptr;
  // None where the class (or a base) converts implicitly in some way, a template's or a condition's too: then what fails
  // is not the mark (the game tests' DynamicEntityPointer, `template<typename T> implicit operator T()` beside an
  // unmarked operator bool, assigned to a pointer).
  std::function<bool(const Ty*, int)> convertsImplicitly = [&](const Ty* k, int level) -> bool
  {
    ClassDecl* kd = k && k->kind == TyKind::Class ? impl.classDefinition(k) : nullptr;
    if (!kd || level > 8)
      return false;
    for (Decl* m : membersRead(kd))
      if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Conversion) &&
          ((m->flags & DF_Implicit) || static_cast<FunctionDecl*>(m)->explicitCondition))
      {
        if ((m->flags & DF_Implicit) && implicitUsesOn())
          noteImplicitAsked(m->file, m->token); // (its mark decides the error: --implicit-uses)
        return true;
      }
    std::vector<const Ty*> kb;
    if (impl.directBases(k, kd, kb))
      for (const Ty* b : kb)
        if (convertsImplicitly(b, level + 1))
          return true;
    return false;
  };
  if (depth == 0 && convertsImplicitly(c, 0))
    return nullptr;
  Subst s = impl.substFor(c);
  for (Decl* m : membersRead(def))
  {
    if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Conversion) || (m->flags & (DF_Implicit | DF_Explicit)) ||
        static_cast<FunctionDecl*>(m)->explicitCondition || !m->templateParams.empty())
      continue;
    const Ty* fnTy = impl.declaredTypeOf(m, s.pairs.empty() ? nullptr : &s, 0);
    const Ty* r = fnTy && fnTy->kind == TyKind::Function && fnTy->inner ? types.unqualified(types.stripRef(fnTy->inner)) : nullptr;
    if (!r || !r->isKnown())
      continue;
    bool function = r->kind == TyKind::Function || (r->kind == TyKind::Pointer && r->inner && types.unqualified(r->inner)->kind == TyKind::Function);
    if (toFunction ? function : !function && (r->isArithmetic() || r->kind == TyKind::Enum || r->kind == TyKind::Pointer))
    {
      scalar = toFunction ? fnTy->inner : r;
      return static_cast<FunctionDecl*>(m);
    }
  }
  std::vector<const Ty*> bases;
  if (impl.directBases(c, def, bases))
    for (const Ty* b : bases)
      if (FunctionDecl* f = unmarkedScalarConversion(b, scalar, depth + 1, toFunction))
        return f;
  return nullptr;
}

auto GlobalScope::Impl::Walker::reportUnmarkedOperand(const Ty* side, const std::string& op, uint32_t token) -> bool
{
  const Ty* scalar = nullptr;
  if (probing || !side || !unmarkedScalarConversion(side, scalar))
    return false;
  // (codegen said it did "not support an operator with a class on the right that no function defines" or "X has no operator[]")
  std::string to = types.toString(scalar, &symbols);
  reportExplicitError(token, "the built-in " + op + " takes " + types.toString(types.unqualified(types.stripRef(side)), &symbols) +
                               " only by its conversion operator to " + to + ", which converts only when marked implicit (design.md \"Explicit by default\"): " + to +
                               "(...) takes it");
  return true;
}

auto GlobalScope::Impl::Walker::reportMissingComparison(BinaryExpr* b, const Ty* l, const Ty* r, const Ty* lc, const Ty* rc) -> void
{
  // The operands as written: `const char[31]` for a string literal (argumentType), the object's own const.
  auto shown = [&](Expr* e, const Ty* t) { return types.toString(types.stripRef(argumentType(e, t, types)), &symbols); };
  std::string op(punctuatorSpelling(P(b->op)));
  std::string message = "no operator" + op + " between " + shown(b->lhs, l) + " and " + shown(b->rhs, r);
  if (lc && rc)
    message += ": the built-in " + op + " would compare " + types.toString(types.decay(types.unqualified(types.stripRef(lc))), &symbols) + " with " +
               types.toString(types.decay(types.unqualified(types.stripRef(rc))), &symbols) + ", and C++ compares no pointer with a number";
  reportComparisonError(b->token, message);
}

auto GlobalScope::Impl::Walker::reportComparisonError(uint32_t token, const std::string& message) -> void
{
  missingComparison = message;
  // (the runner's __kppEqual instance: its check reports it, at its own line)
  if (!probing && file && file->path == testRunnerPath)
    return;
  reportCheck(token, message);
}

auto GlobalScope::Impl::Walker::pointerAgainstNumber(const Ty* lc, Expr* le, const Ty* rc, Expr* re) -> bool
{
  const Ty* a = types.unqualified(types.stripRef(lc));
  const Ty* c = types.unqualified(types.stripRef(rc));
  auto pointer = [](const Ty* t) { return t->kind == TyKind::Pointer || t->kind == TyKind::Array || t->kind == TyKind::MemberPointer; };
  auto number = [](const Ty* t) { return t->isArithmetic() || t->kind == TyKind::Enum; };
  auto literal = [](Expr* e)
  {
    // (a check's operand, held: checkTestComparison)
    for (;;)
    {
      e = unparenthesized(e);
      if (e && e->kind == NodeKind::HeldExpr && static_cast<HeldExpr*>(e)->holder)
        e = static_cast<HeldExpr*>(e)->holder->inner;
      else
        break;
    }
    return e && e->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(e)->literalKind == TokenKind::Number;
  };
  if (!a || !c || !a->isKnown() || !c->isKnown() || types.isDependent(a) || types.isDependent(c))
    return false;
  return (pointer(a) && number(c) && !literal(re)) || (number(a) && pointer(c) && !literal(le));
}

auto GlobalScope::Impl::Walker::checkTestComparison(const AssertStmt* a) -> void
{
  if (!a->compares || !file || file->isImported || probing || activeSubst || inGenericTemplate())
    return;
  // cond: `__kppEqual(x, y)`, or `__kppEqual(x, y) || __kppMessage(...)`.
  Expr* compare = a->cond;
  if (compare && compare->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(compare)->isKeyword && P(static_cast<BinaryExpr*>(compare)->op) == P::OrOr)
    compare = static_cast<BinaryExpr*>(compare)->lhs;
  if (!compare || compare->kind != NodeKind::CallExpr || static_cast<CallExpr*>(compare)->args.size() != 2)
    return;
  Expr* le = static_cast<CallExpr*>(compare)->args[0];
  Expr* re = static_cast<CallExpr*>(compare)->args[1];
  auto plain = [&](const Ty* t) { return t && t->isKnown() && !types.isDependent(t) && !Impl::mentionsUnknown(t); };
  if (!plain(le->ty) || !plain(re->ty))
    return;
  if (types.stripRef(le->ty)->kind != TyKind::Class && types.stripRef(re->ty)->kind != TyKind::Class)
    return;
  // The comparison `x == y` typed again on the operands as walked (held: not walked twice), probing: the error the
  // class branch reports is the check's.
  ParenExpr holders[2] = {};
  HeldExpr held[2] = {};
  Expr* operands[2] = {le, re};
  for (int i = 0; i < 2; ++i)
  {
    holders[i].kind = NodeKind::ParenExpr;
    holders[i].token = operands[i]->token;
    holders[i].inner = operands[i];
    holders[i].ty = argumentType(operands[i], operands[i]->ty, types);
    held[i].kind = NodeKind::HeldExpr;
    held[i].token = operands[i]->token;
    held[i].holder = &holders[i];
  }
  BinaryExpr b = {};
  b.kind = NodeKind::BinaryExpr;
  b.token = compare->token;
  b.op = a->compareOp;
  b.isKeyword = false;
  b.lhs = &held[0];
  b.rhs = &held[1];
  missingComparison.clear();
  bool wasProbing = probing;
  uint32_t errors = probeErrors;
  probing = true;
  OperatorCall call = OperatorCall::Undecided;
  FunctionDecl* callee = nullptr;
  bool member = false;
  typeOfBinaryOperator(&b, call, callee, member);
  probing = wasProbing;
  probeErrors = errors;
  if (!missingComparison.empty())
    impl.reportCheckerError(file, compare->token, missingComparison);
  missingComparison.clear();
}

// The function C++ calls for an enumeration's operator (enumOperator, enumUnaryOperator: no operand a class), of f, the
// free operator the lookup's overload resolution picks, and those tied with it: the ones that take an enumeration operand
// as its type are the candidates, beside the built-in operator ([over.match.oper] 3, Impl::enumOperatorCall). Null for
// the built-in operator; two candidates that it does not beat, or one that it neither beats nor loses to, are C++'s
// ambiguity, said. Operators that take the enumerations only through conversions (to some class) are no candidates,
// however many of them tie (until 2026-12-13 two such tied were "ambiguous": Blender's compositor compared two
// eNodeSocketDatatype beside the operator==s of two classes built from a float;
// language/enum_operands_beside_class_operators_tied_are_compared_built_in). args: the function's template's arguments.
auto GlobalScope::Impl::Walker::calledEnumOperator(FunctionDecl* f, const OperatorTie& tie, P op, const std::vector<const Ty*>& operands, uint32_t token,
                                                   const Subst& subst, Subst& args) -> FunctionDecl*
{
  std::vector<FunctionDecl*> found;
  if (tie.found && !tie.memberAndFree)
    found = tie.tied;
  else if (f)
    found.push_back(f);
  size_t candidates = 0;
  size_t beaten = 0;
  FunctionDecl* called = nullptr;
  bool equal = false;
  for (FunctionDecl* g : found)
  {
    Subst gArgs;
    EnumOperatorCall call = impl.enumOperatorCall(g, op, operands, subst.empty() ? nullptr : &subst, &gArgs);
    if (call == EnumOperatorCall::NotCandidate)
      continue;
    ++candidates;
    if (call == EnumOperatorCall::BuiltIn)
    {
      ++beaten;
      continue;
    }
    called = g;
    equal = call == EnumOperatorCall::Ambiguous;
    args = std::move(gArgs);
  }
  if (beaten == candidates)
    return nullptr;
  if (candidates > 1)
  {
    sayOperatorTie(tie);
    return nullptr;
  }
  if (equal)
  {
    reportAmbiguousOperator(token, op, operands, {called}, args.empty() ? nullptr : &args, true);
    return nullptr;
  }
  return called;
}

auto GlobalScope::Impl::Walker::enumUnaryOperator(P op, bool postfix, const Ty* operand, uint32_t token, FunctionDecl** chosen, bool* member) -> const Ty*
{
  // Postfix `d++` is `operator++(d, 0)` ([over.oper.incr]): the candidates taking (E&, int).
  bool step = op == P::PlusPlus || op == P::MinusMinus;
  bool twoOperands = step && postfix;
  Subst subst;
  bool isMember;
  OperatorTie tie;
  FunctionDecl* f = operatorFunction(op, operand, twoOperands ? types.intType() : nullptr, token, twoOperands ? 2 : 1, subst, isMember, nullptr, &tie);
  if (member)
    *member = false;
  if (isMember)
    sayOperatorTie(tie);
  if (f && isMember && member)
  {
    // (a kpp enum's own member operator, `Dir operator-() const`: the operand its object)
    *member = true;
    if (chosen)
      *chosen = f;
    Span<Expr*> none;
    std::vector<const Ty*> operands;
    if (twoOperands)
      operands.push_back(types.intType());
    return returnTypeOfCall(f, &subst, none, nullptr, nullptr, &operands);
  }
  if (!f || isMember)
    return nullptr;
  // One that takes the enumeration as it is (not through a conversion to some class), better than the built-in operator;
  // a template's for the arguments the operands deduce (OpenTTD's `++zoom` of `template <typename E, enable_if_t<...> =
  // true> E& operator++(E&)`).
  std::vector<const Ty*> operands{operand};
  if (twoOperands)
    operands.push_back(types.intType());
  Subst args;
  f = calledEnumOperator(f, tie, op, operands, token, subst, args);
  if (!f)
    return nullptr;
  if (chosen)
    *chosen = f;
  Span<Expr*> none;
  return returnTypeOfCall(f, args.empty() ? nullptr : &args, none, nullptr, nullptr, &operands);
}

auto GlobalScope::Impl::Walker::enumOperator(P op, const Ty* lhs, const Ty* rhs, uint32_t token, FunctionDecl** chosen, bool* member) -> const Ty*
{
  Subst subst;
  bool isMember;
  OperatorTie tie;
  FunctionDecl* f = operatorFunction(op, lhs, rhs, token, 2, subst, isMember, nullptr, &tie);
  if (member)
    *member = false;
  if (isMember)
    sayOperatorTie(tie);
  if (f && isMember && member)
  {
    // (a kpp enum's own member operator: its object the left operand, the right one its argument)
    *member = true;
    if (chosen)
      *chosen = f;
    Span<Expr*> none;
    std::vector<const Ty*> operands{rhs};
    return returnTypeOfCall(f, &subst, none, nullptr, nullptr, &operands);
  }
  if (!f || isMember || !lhs || !rhs)
    return nullptr;
  std::vector<const Ty*> operands{lhs, rhs};
  Subst args;
  f = calledEnumOperator(f, tie, op, operands, token, subst, args);
  if (!f)
    return nullptr;
  if (chosen)
    *chosen = f;
  Span<Expr*> none;
  return returnTypeOfCall(f, args.empty() ? nullptr : &args, none, nullptr, nullptr, &operands);
}

auto GlobalScope::Impl::Walker::turnedOrderType(const Ty* type) -> const Ty*
{
  const Ty* t = type ? types.unqualified(types.stripRef(type)) : nullptr;
  if (!t || !t->isKnown() || types.isDependent(t) || t->kind == TyKind::Class)
    return type;
  const Ty* ordering = impl.orderingType();
  return ordering ? ordering : type;
}

// A comparison of operands of no class, an enumeration among them: the operators that take the operands as written (operator==s
// for `a != b`), for a relation the operator<=>s that take them so, and the operator==s (for a relation the operator<=>s) that
// take them reversed, each found as operatorFunction finds them (the one overload resolution among them picks, and those tied
// with it), ranked beside the built-in operator by Impl::chooseEnumComparison, whose definition has the rule. A kpp enum's own
// member operator that takes the operands as written is called, as enumOperator calls it.
auto GlobalScope::Impl::Walker::enumComparison(P op, const Ty* lhs, const Ty* rhs, uint32_t token, OperatorCall& call, FunctionDecl*& callee,
                                               bool& member) -> const Ty*
{
  if (!lhs || !rhs)
    return nullptr;
  bool equality = op == P::EqEq || op == P::NotEq;
  Span<Expr*> none;
  // The one called, given the operands as it takes them: the written operator's that takes them as written is its call, any
  // other a rewritten comparison ([over.match.oper] 9) of bool, or for `a <=> b` the reversed `0 <=> (b <=> a)`, of the type
  // its operator<=> gives.
  auto called = [&](const EnumComparisonCandidate& c) -> const Ty*
  {
    callee = c.f;
    member = c.member;
    std::vector<const Ty*> operands;
    if (!c.member)
      operands.push_back(c.reversed ? rhs : lhs);
    operands.push_back(c.reversed ? lhs : rhs);
    const Ty* type = returnTypeOfCall(c.f, c.member || !c.args.empty() ? &c.args : nullptr, none, nullptr, nullptr, &operands);
    if (op != P::NotEq && !c.reversed && !c.threeWay)
    {
      call = OperatorCall::Function;
      return type;
    }
    call = OperatorCall::Rewritten;
    rewrittenChosen = c.f;
    rewrittenMember = c.member;
    rewrittenReversed = c.reversed;
    return op == P::Spaceship ? turnedOrderType(type) : types.boolType();
  };
  P written = op == P::NotEq ? P::EqEq : op;    // (the operator whose functions take the operands as written)
  P turned = equality ? P::EqEq : P::Spaceship; // (and whose functions take them reversed)
  Subst subst;
  bool isMember = false;
  OperatorTie tie;
  FunctionDecl* f = operatorFunction(written, lhs, rhs, token, 2, subst, isMember, nullptr, &tie);
  if (isMember)
  {
    sayOperatorTie(tie);
    if (!f)
      return nullptr;
    EnumComparisonCandidate own;
    own.f = f;
    own.args = subst;
    own.member = true;
    return called(own);
  }
  std::vector<EnumComparisonCandidate> candidates;
  // (the one overload resolution picks and those tied with it: the built-in operator may beat some of them)
  auto add = [&](P which, FunctionDecl* found, const OperatorTie& tied, const Subst& classArgs, bool isMember, bool reversed, bool threeWay)
  {
    std::vector<FunctionDecl*> list;
    if (!isMember && tied.found && !tied.memberAndFree)
      list = tied.tied;
    else if (found)
      list.push_back(found);
    impl.addEnumComparisonCandidates(candidates, which, list, classArgs, isMember, reversed, threeWay, lhs, rhs);
  };
  add(written, f, tie, subst, false, false, false);
  if (!equality && op != P::Spaceship)
  {
    Subst forwardSubst;
    bool forwardMember = false;
    OperatorTie forwardTie;
    FunctionDecl* g = operatorFunction(P::Spaceship, lhs, rhs, token, 2, forwardSubst, forwardMember, nullptr, &forwardTie);
    add(P::Spaceship, g, forwardTie, forwardSubst, forwardMember, false, true);
  }
  Subst reversedSubst;
  bool reversedMember = false;
  OperatorTie reversedTie;
  FunctionDecl* g = operatorFunction(turned, rhs, lhs, token, 2, reversedSubst, reversedMember, nullptr, &reversedTie);
  add(turned, g, reversedTie, reversedSubst, reversedMember, true, !equality);
  if (candidates.empty())
    return nullptr;
  std::vector<size_t> unbeaten;
  if (std::optional<size_t> chosen = impl.chooseEnumComparison(op, candidates, lhs, rhs, &unbeaten))
    return candidates[*chosen].f ? called(candidates[*chosen]) : nullptr;
  // None better than each other one: C++'s ambiguity, said with the ones no other beats.
  std::vector<FunctionDecl*> tied;
  const Subst* tiedArgs = nullptr;
  bool builtinTied = false;
  for (size_t i : unbeaten)
  {
    const EnumComparisonCandidate& c = candidates[i];
    if (!c.f)
      builtinTied = true;
    else if (std::find(tied.begin(), tied.end(), c.f) == tied.end())
    {
      tied.push_back(c.f);
      tiedArgs = &c.args;
    }
  }
  reportAmbiguousOperator(token, op, {lhs, rhs}, tied, tied.size() == 1 && !tiedArgs->empty() ? tiedArgs : nullptr, builtinTied);
  return nullptr;
}

auto GlobalScope::Impl::Walker::unparenthesized(Expr* e) -> Expr*
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  return e;
}

auto GlobalScope::Impl::Walker::isCText(const Ty* t) -> bool
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!t || !t->isKnown() || types.isDependent(t) || (t->kind != TyKind::Pointer && t->kind != TyKind::Array) || !t->inner)
    return false;
  const Ty* c = types.unqualified(t->inner);
  return c->kind == TyKind::Char && c->bits == 8;
}

auto GlobalScope::Impl::Walker::checkTextOperators(BinaryExpr* b, P op, const Ty* l, const Ty* r) -> bool
{
  // A probe or a substitution: two pointers added do not form, as in C++ ([temp.deduct] 8), C text too (no join
  // there: a requirement or an overload keeps C++'s answer), with no error.
  if ((probing || substituting) && op == P::Plus && !b->isKeyword && l && r)
  {
    const Ty* ls = types.unqualified(types.stripRef(l)), *rs = types.unqualified(types.stripRef(r));
    if ((ls->kind == TyKind::Pointer || ls->kind == TyKind::Array) && (rs->kind == TyKind::Pointer || rs->kind == TyKind::Array))
      return true;
  }
  if (probing || substituting || inGenericTemplate() || !file)
    return false;
  auto isLiteral = [](Expr* e)
  {
    e = unparenthesized(e);
    return e && e->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(e)->literalKind == TokenKind::String;
  };
  auto isInteger = [&](const Ty* t)
  {
    t = t ? types.unqualified(types.stripRef(t)) : nullptr;
    return t && (t->kind == TyKind::Int || t->kind == TyKind::Char || t->kind == TyKind::Bool || t->kind == TyKind::Enum);
  };
  auto isPointer = [&](const Ty* t)
  {
    t = t ? types.unqualified(types.stripRef(t)) : nullptr;
    return t && (t->kind == TyKind::Pointer || t->kind == TyKind::Array);
  };
  auto isCharPointer = [&](const Ty* t)
  {
    t = t ? types.unqualified(types.stripRef(t)) : nullptr;
    const Ty* c = t && (t->kind == TyKind::Pointer || t->kind == TyKind::Array) && t->inner ? types.unqualified(t->inner) : nullptr;
    return c && c->kind == TyKind::Char && c->bits == 8;
  };
  // `p + q` of pointers other than two C texts (which join: typeOfBinaryOperator): C++ adds no two pointers (a
  // string literal is one). Until 2026-11-17 it was typed int64, silently, and codegen failed on its use first.
  if (op == P::Plus && isPointer(l) && isPointer(r) && !(isCharPointer(l) && isCharPointer(r)))
  {
    impl.reportCheckerError(file, b->token, std::string(isLiteral(b->lhs) || isLiteral(b->rhs) ? "a string literal + a pointer" : "a pointer + a pointer") +
                                              " is no arithmetic: C++ adds no two pointers; only two C texts join (design.md 14)");
    return true;
  }
  if (op == P::Minus && ((isLiteral(b->lhs) && isPointer(r)) || (isLiteral(b->rhs) && isPointer(l))))
  {
    impl.reportCheckerError(file, b->token, "a string literal - a pointer is no text (design.md 14)");
    return true;
  }
  if ((op == P::Plus || op == P::Minus) && ((isLiteral(b->lhs) && isInteger(r)) || (isLiteral(b->rhs) && isInteger(l))))
    impl.reportCheckerError(file, b->token, std::string("a string literal ") + (op == P::Plus ? "+" : "-") +
                                              " an integer is pointer arithmetic, not text: write &\"...\"[n] for a pointer into it (design.md 14)");
  if (op != P::Amp && op != P::Pipe && op != P::Caret)
    return false;
  Decl* string = impl.libraryDecl("String", NodeKind::ClassDecl);
  auto intoString = [&](Expr* e)
  {
    // (written without parentheses: a ParenExpr around it is the program's own grouping)
    if (!e || e->kind != NodeKind::BinaryExpr || static_cast<BinaryExpr*>(e)->isKeyword || P(static_cast<BinaryExpr*>(e)->op) != P::Shl)
      return false;
    while (e->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(e)->isKeyword && P(static_cast<BinaryExpr*>(e)->op) == P::Shl)
      e = static_cast<BinaryExpr*>(e)->lhs;
    const Ty* t = e && e->ty ? types.unqualified(types.stripRef(e->ty)) : nullptr;
    return string && t && t->kind == TyKind::Class && t->decl == string;
  };
  if (intoString(b->lhs) || intoString(b->rhs))
  {
    const char* o = op == P::Amp ? "&" : op == P::Pipe ? "|" : "^";
    impl.reportCheckerError(file, b->token, std::string("a << chain into a String mixed with ") + o + " needs parentheses: `out << (a " + o +
                                              " b)` (design.md 14)");
  }
  return false;
}

auto GlobalScope::Impl::Walker::typeOfBinary(BinaryExpr* b) -> const Ty*
{
  OperatorCall call = OperatorCall::Undecided;
  FunctionDecl* callee = nullptr;
  bool member = false;
  const Ty* t = formedOnly(typeOfBinaryOperator(b, call, callee, member), b->lhs, b->rhs);
  if (file && file->thisReference && !b->isKeyword && call != OperatorCall::Function && call != OperatorCall::Rewritten)
    switch (P(b->op))
    {
      case P::EqEq: case P::NotEq: case P::Less: case P::Greater: case P::LessEq: case P::GreaterEq: case P::Spaceship:
        // `this == &other`, `this < p`: C++'s pointers compared
        objectThisWherePointer(b->lhs, b->rhs ? b->rhs->ty : nullptr);
        objectThisWherePointer(b->rhs, b->lhs ? b->lhs->ty : nullptr);
        break;
      case P::Assign: // `owner = this;`
        objectThisWherePointer(b->rhs, b->lhs ? b->lhs->ty : nullptr);
        break;
      default:
        break;
    }
  recordOperatorCall(b, t, b->lhs, b->rhs, call, callee, member);
  if (call == OperatorCall::Function && callee && !b->isKeyword)
    bindOperatorOperands(callee, member, b->lhs, b->rhs);
  // (which way a rewritten comparison takes its operands, for codegen and the interpreter, which find its operator again)
  if (!probesSharedNodes())
    b->rewrittenReversed = call == OperatorCall::Rewritten && rewrittenReversed;
  // A comparison C++ rewrites (`a != b`, `a < b`, `3 == id`): the operator== or operator<=> it calls through, which no walk
  // records on the node (codegen chooses it again), kept by a requirement's probe for its access (Impl::usedAt).
  if (call == OperatorCall::Rewritten && probing && probedOperatorCalls && rewrittenChosen)
    (*probedOperatorCalls)[b] = {rewrittenChosen, rewrittenMember, rewrittenReversed};
  return t;
}

auto GlobalScope::Impl::Walker::typeOfBinaryOperator(BinaryExpr* b, OperatorCall& call, FunctionDecl*& callee, bool& member) -> const Ty*
{
  const Ty* l = walkExpr(b->lhs);
  const Ty* r = walkExpr(b->rhs);
  if (l && l->kind == TyKind::Void && !b->isKeyword && P(b->op) == P::Assign && b->lhs->kind == NodeKind::IndexExpr)
  {
    // `u[Stop] = void()`: a void alternative set, the union's own members kept (design.md 8.5).
    if (r && r->isKnown() && types.stripRef(r)->kind != TyKind::Void)
      reportHere(b->token, "a void alternative is set with `= void()`, not with a value of type " + types.toString(r, &symbols));
    return types.voidType();
  }
  if (r && r->isKnown() && types.stripRef(r)->kind == TyKind::Void && l && l->isKnown() && !b->isKeyword && P(b->op) == P::Assign && !probing &&
      b->lhs->kind == NodeKind::IndexExpr && typedUnionOf(types.stripRef(static_cast<IndexExpr*>(b->lhs)->base->ty ? static_cast<IndexExpr*>(b->lhs)->base->ty : types.unknown())))
  {
    // `u[Level] = void()`: void() sets a void alternative only.
    reportHere(b->token, "`void()` sets only an alternative of type void; this one's is " + types.toString(types.unqualified(types.stripRef(l)), &symbols));
    return types.unknown();
  }
  if (!b->isKeyword && isAssignmentOp(P(b->op)) && b->lhs && b->lhs->kind == NodeKind::ConditionalExpr)
    checkAssignable(b->token, "the left operand of an assignment", b->lhs, l); // (`a?->o = x` of a class too: its operator= would take it)
  if (!b->isKeyword && (P(b->op) == P::Assign || P(b->op) == P::EqEq || P(b->op) == P::NotEq))
  {
    noteZeroNull(b->rhs, l); // `p = 0`, `p == 0`
    if (P(b->op) != P::Assign)
      noteZeroNull(b->lhs, r); // `0 != p`
  }
  if (!b->isKeyword && P(b->op) == P::Assign && l && !probesSharedNodes())
    if (const Ty* target = types.unqualified(types.stripRef(l));
        (target->kind == TyKind::Pointer || target->kind == TyKind::MemberPointer) && target->inner && target->inner->kind == TyKind::Function)
    {
      // `h = &twice;` beside a twice(int), `make = construct<Add>;`: the function of the pointer's type, as for an
      // initializer (bindTemplateAddresses).
      bindTemplateAddresses(b->rhs, target);
      r = b->rhs->ty ? b->rhs->ty : r;
    }
  if (b->isKeyword)
  {
    switch (Kw(b->op))
    {
      case Kw::and_: case Kw::or_: case Kw::not_eq_: return types.boolType();
      default: return arithmetic(operandType(b->lhs, l), operandType(b->rhs, r));
    }
  }
  P op = P(b->op);
  if (op == P::Comma)
  {
    // `(a, b)` with an operator, that takes a's and b's classes (C++ lets a class overload it):
    // its call; else the built-in comma, b. Until 2026-11-06 always b, the operator ignored.
    const Ty* ls = types.stripRef(l), *rs = types.stripRef(r);
    if (ls && rs && (ls->kind == TyKind::Class || rs->kind == TyKind::Class) && ls->isKnown() && rs->isKnown() && !types.isDependent(ls) &&
        !types.isDependent(rs))
      if (const Ty* t = overloadedOperator(op, l, argumentType(b->rhs, r, types), b->token, 2, false, argumentType(b->lhs, l, types));
          t && operatorCall == OperatorCall::Function && operatorChosen)
      {
        call = operatorCall;
        callee = operatorChosen;
        member = operatorIsMember;
        return t;
      }
    return r;
  }
  // `"names." + e.str()`: C text + C text (string literals, char arrays, char pointers) is a new String, the
  // library's kppJoinCText called (kovarex, 2026-11-17, option B; design.md 14). C++ adds no two pointers, so no
  // program C++ compiles changes meaning; a probe or a substitution keeps C++'s answer (checkTextOperators).
  if (P(b->op) == P::Plus && !b->isKeyword && !probing && !substituting && isCText(l) && isCText(r))
    if (auto* join = static_cast<FunctionDecl*>(impl.libraryDecl("kppJoinCText", NodeKind::FunctionDecl)))
      if (const Ty* ft = impl.declaredTypeOf(join, nullptr, 0); ft && ft->kind == TyKind::Function)
      {
        call = OperatorCall::Function;
        callee = join;
        member = false;
        return ft->inner;
      }
  if (checkTextOperators(b, op, l, r))
    return types.unknown(); // (no value: what uses it follows from the error)
  const Ty* ls = types.stripRef(l);
  const Ty* rs = types.stripRef(r);
  if (!ls || !rs)
    return types.unknown();
  // `l1 = l2` of two lambdas' closures (a closure is no class here, TyKind::Lambda).
  if (op == P::Assign && ls->kind == TyKind::Lambda)
    checkClosureConversion(b->rhs, l, b->token, true);
  // (`obj->*k` with obj of a class that overloads operator->*: its call, below)
  if ((op == P::DotStar || op == P::ArrowStar) && (rs->kind == TyKind::MemberPointer || ls->kind != TyKind::Class))
    return rs->kind == TyKind::MemberPointer ? memberPointerAccess(b, rs) : types.unknown();
  if ((op == P::EqEq || op == P::NotEq) &&
      ((typedUnionOf(ls) && rs->kind == TyKind::Enum) || (typedUnionOf(rs) && ls->kind == TyKind::Enum)))
    return types.boolType(); // `p == Property::Integer`: the typed union's tag (design.md 8.5)
  if (ls->kind == TyKind::Class || rs->kind == TyKind::Class)
  {
    // `a = {5, 6}`, `a = {}`: the implicit assignment from the list's temporary, the object (`a = b = {}`, `auto& r = (a =
    // {})`, until 2026-12-02 code generation's "no known type").
    if (op == P::Assign && ls->kind == TyKind::Class && !rs->isKnown())
      if (const Ty* t = braceAssignment(b, ls))
        return t;
    if (!ls->isKnown() || !rs->isKnown())
      return types.unknown();
    if (types.isDependent(ls) || types.isDependent(rs))
      return types.param(ls->kind == TyKind::Param ? ls->decl : rs->decl);
    if (op == P::Assign)
      checkClosureTo(b->rhs, l, b->token); // `later = [=] { ... text ... }`
    if (const Ty* t = overloadedOperator(op, l, argumentType(b->rhs, r, types), b->token, 2, false, argumentType(b->lhs, l, types), b->rhs))
    {
      // `a = b` by the class's implicit assignment (no operator= of its own took b): one C++ deletes
      // is an error. A copy from an lvalue of the class (or of one derived from it), a move from
      // anything else. Not a typed union's alternative (`target[a] = a.type(input)`), which the
      // assignment builds in place (design.md 8.5).
      if (op == P::Assign && operatorCall == OperatorCall::Builtin && ls->kind == TyKind::Class && !probing)
      {
        Expr* target = b->lhs;
        while (target && target->kind == NodeKind::ParenExpr)
          target = static_cast<ParenExpr*>(target)->inner;
        bool alternative = target && target->kind == NodeKind::IndexExpr && static_cast<IndexExpr*>(target)->base &&
                           typedUnionOf(types.stripRef(static_cast<IndexExpr*>(target)->base->ty));
        const Ty* given = argumentType(b->rhs, r, types);
        const Ty* object = given ? types.unqualified(types.stripRef(given)) : nullptr;
        bool copy = given && given->kind == TyKind::LRef && object &&
                    (object == types.unqualified(ls) || (object->kind == TyKind::Class && impl.isBaseClass(types.unqualified(ls), object)));
        if (!alternative && given && given->isKnown())
          if (std::string why = deletedAssignment(ls, !copy, 0, {}); !why.empty())
            reportCheck(b->token, types.toString(types.unqualified(ls), &impl.symbols) +
                                      " is assigned by its implicit assignment, which C++ defines as deleted: " + why + " ([class.copy.assign] 2, 7)");
      }
      // `a = b` by a defaulted operator= of the class's own (`S& operator=(const S&) = default;`): one C++ defines as
      // deleted, as it would the implicit one, is an error, and a requirement's probe of it is not met (the probe was
      // met, and the assignment compiled, a const member assigned).
      if (op == P::Assign && ls->kind == TyKind::Class && operatorChosen && (operatorChosen->flags & DF_Default) &&
          operatorChosen->parent == impl.classDefinition(types.unqualified(ls)))
        if (std::string why = deletedDefaultedAssignment(ls, operatorChosen); !why.empty())
        {
          if (probing)
            return unknown(Why::Overload);
          reportCheck(b->token, types.toString(types.unqualified(ls), &impl.symbols) +
                                    " is assigned by its defaulted operator=, which C++ defines as deleted: " + why + " ([class.copy.assign] 7)");
        }
      // `a == b` (or `a != b`) of one class by its defaulted operator== (its own, or the one its defaulted <=> implies):
      // one C++ defines as deleted is an error, and a requirement's probe of it is not met (codegen compared a
      // reference member's addresses, a union's first member, a member class's members where it declares no ==).
      if ((op == P::EqEq || op == P::NotEq) && ls->kind == TyKind::Class && types.unqualified(ls) == types.unqualified(rs) &&
          (!operatorChosen || ((operatorChosen->flags & DF_Default) && operatorChosen->parent == impl.classDefinition(types.unqualified(ls)))))
      {
        const Ty* operand = types.lref(types.qualified(types.unqualified(ls), true, false));
        Subst own;
        bool ownMember = false;
        bool wasProbing = probing;
        probing = true;
        FunctionDecl* eq = operatorChosen ? operatorChosen : operatorFunction(P::EqEq, operand, operand, b->token, 2, own, ownMember);
        bool defaulted = eq ? (eq->flags & DF_Default) && eq->parent == impl.classDefinition(types.unqualified(ls)) : threeWayDefaulted(operand, operand, b->token);
        probing = wasProbing;
        if (defaulted)
          if (std::string why = deletedDefaultedEquality(ls, b->token); !why.empty())
          {
            std::string message = types.toString(types.unqualified(ls), &impl.symbols) + " is compared by its defaulted operator==, which C++ defines as deleted: " +
                                  why + " ([class.compare.default] 2)";
            if (probing)
            {
              missingComparison = message; // (a check's: checkTestComparison)
              return unknown(Why::Overload);
            }
            reportComparisonError(b->token, message);
          }
      }
      call = operatorCall;
      callee = operatorChosen;
      member = operatorIsMember;
      if (FunctionDecl* f = operatorChosen)
      {
        // `out << point` through `operator<<(String&, Text)`: the right operand packed (packText).
        Expr* operands[2] = {b->lhs, b->rhs};
        Span<Expr*> args{operatorIsMember ? operands + 1 : operands, operatorIsMember ? 1u : 2u};
        {
          Restore local(localArguments);
          localArguments = &args;
          packText(args, f, b->token);
        }
        if (args.size() > 0 && args[args.size() - 1] != b->rhs)
        {
          noteRewrite(b->rhs);
          b->rhs = args[args.size() - 1];
        }
      }
      return t;
    }
    // Two of one struct that has no implicit == (design.md 31: a pointer or reference among its members) and no
    // conversion to compare by: the error says which member leaves it out.
    if ((op == P::EqEq || op == P::NotEq) && types.unqualified(ls) == types.unqualified(rs))
      if (std::optional<std::string> why = impl.implicitEqualityOf(ls); why && !why->empty())
      {
        std::string message = types.toString(types.unqualified(ls), &impl.symbols) + " has no operator==: a struct's implicit == leaves it out, as " + *why +
                              " (design.md 31); declare one to compare it";
        if (probing)
        {
          missingComparison = message; // (a check's: checkTestComparison)
          return unknown(Why::Overload);
        }
        reportComparisonError(b->token, message);
        return types.boolType();
      }
    // Two typed unions of one type with no operator of their own compare as std::variant's
    // (design.md 8.5): by the alternative held, then by its values.
    if (typedUnionOf(ls) && types.unqualified(ls) == types.unqualified(rs))
      switch (op)
      {
        case P::EqEq: case P::NotEq: case P::Less: case P::Greater: case P::LessEq: case P::GreaterEq:
          return types.boolType();
        case P::Spaceship:
          return impl.orderingType();
        default:
          break;
      }
    // No operator function: the built-in operator on the operands' scalar conversions (an
    // assignment's left operand is the object itself and converts to nothing).
    const Ty* lc = isAssignmentOp(op) ? (ls->kind == TyKind::Class ? nullptr : l) : builtinOperand(l);
    const Ty* rc = builtinOperand(r);
    if ((!lc || !rc) && !isAssignmentOp(op))
      std::tie(lc, rc) = builtinOperandsOf(op, b->lhs, l, b->rhs, r, b->token); // (a class converting to several scalar types)
    bool comparison = op == P::EqEq || op == P::NotEq || op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq || op == P::Spaceship;
    if (!lc || !rc)
    {
      // (an operand that converts only by an operator explicit by default: the rule's error; an assignment's left
      // operand converts to nothing)
      std::string text = file && file->tokens && b->token < file->tokens->size() ? Impl::spelledTokens(file, b->token, b->token) : std::string("operator");
      bool unmarked = !lc && !isAssignmentOp(op) && reportUnmarkedOperand(l, text, b->token);
      if (!unmarked && !rc)
        unmarked = reportUnmarkedOperand(r, text, b->token);
      // (codegen said "S has no operator== yet", in the test runner's text for a check's comparison)
      if (comparison && !unmarked && !Impl::mentionsUnknown(ls) && !Impl::mentionsUnknown(rs))
        reportMissingComparison(b, l, r, nullptr, nullptr);
      return unknown(Why::Operator);
    }
    // `info == "text"` of a class converting to an enumeration or a number: no built-in == compares it with a pointer
    // (codegen said "an integer (DragBuild) does not convert to const char* without a cast", or, in a check, "a
    // conversion from const char* to const char[31]" in the test runner's text).
    if (comparison && pointerAgainstNumber(lc, b->lhs, rc, b->rhs))
    {
      reportMissingComparison(b, l, r, lc, rc);
      return unknown(Why::Operator);
    }
    l = lc;
    r = rc;
    ls = types.stripRef(l);
    rs = types.stripRef(r);
  }
  if (!ls->isKnown() || !rs->isKnown())
  {
    // Comparisons and logic have a known result regardless of the operands.
    switch (op)
    {
      case P::EqEq: case P::NotEq: case P::Less: case P::Greater: case P::LessEq: case P::GreaterEq:
      case P::AndAnd: case P::OrOr:
        return types.boolType();
      default:
        if (op == P::Assign || op == P::PlusAssign || op == P::MinusAssign || op == P::StarAssign ||
            op == P::SlashAssign || op == P::PercentAssign || op == P::AmpAssign || op == P::PipeAssign ||
            op == P::CaretAssign || op == P::ShlAssign || op == P::ShrAssign)
          return ls->isKnown() ? l : types.unknown();
        return types.unknown();
    }
  }
  if (ls->kind == TyKind::Param || rs->kind == TyKind::Param)
    return ls->kind == TyKind::Param ? ls : rs;
  if ((ls->kind == TyKind::Enum || rs->kind == TyKind::Enum) && (op == P::EqEq || op == P::NotEq || op == P::Less || op == P::Greater ||
                                                                 op == P::LessEq || op == P::GreaterEq || op == P::Spaceship))
  {
    if (bool isMember = false; const Ty* user = enumComparison(op, argumentType(b->lhs, l, types), argumentType(b->rhs, r, types), b->token, call, callee, isMember))
    {
      member = isMember;
      return user;
    }
  }
  else if ((ls->kind == TyKind::Enum || rs->kind == TyKind::Enum) && op != P::Assign)
    if (bool isMember = false; const Ty* user = enumOperator(op, argumentType(b->lhs, l, types), argumentType(b->rhs, r, types), b->token, &callee, &isMember))
    {
      call = OperatorCall::Function;
      member = isMember;
      return user;
    }
  // An explicit type's arithmetic is of its own type (design.md 33): two of it, or one shifted. Another operand is
  // codegen's error.
  if (const Ty* sl = explicitTypeOf(types, ls); sl && !static_cast<EnumDecl*>(sl->decl)->enumerators.size())
    switch (op)
    {
      case P::Plus: case P::Minus: case P::Star: case P::Slash: case P::Percent: case P::Amp: case P::Pipe: case P::Caret:
        if (explicitTypeOf(types, rs) == sl)
          return sl;
        break;
      case P::Shl: case P::Shr:
        return sl;
      default:
        break;
    }
  switch (op)
  {
    case P::Assign: case P::PlusAssign: case P::MinusAssign: case P::StarAssign: case P::SlashAssign:
    case P::PercentAssign: case P::AmpAssign: case P::PipeAssign: case P::CaretAssign: case P::ShlAssign:
    case P::ShrAssign:
      // (A requirement's probe of one C++ refuses: not met, as the two checks below and codegen refuse it elsewhere.)
      if (probing && (!probedAssignment(ls, argumentType(b->lhs, l, types), argumentType(b->rhs, r, types)) ||
                      (op == P::Assign && !probedScalarConversion(b->rhs, r, ls))))
        return unknown(Why::Operator);
      checkConstModification(b->token, ls, "assignment to", b->lhs);
      checkAssignable(b->token, "the left operand of an assignment", b->lhs, l); // `f() = 5`, `x++ = 5`
      return l;
    case P::EqEq: case P::NotEq: case P::Less: case P::Greater: case P::LessEq: case P::GreaterEq:
    case P::AndAnd: case P::OrOr:
      return types.boolType();
    case P::Spaceship:
      return impl.orderingType();
    case P::Shl: case P::Shr:
      return promote(operandType(b->lhs, l));
    case P::Plus: case P::Minus:
    {
      bool lp = ls->kind == TyKind::Pointer || ls->kind == TyKind::Array;
      bool rp = rs->kind == TyKind::Pointer || rs->kind == TyKind::Array;
      if (lp && rp && op == P::Plus && (probing || substituting))
        return unknown(Why::Operator); // two pointers do not add ([expr.add] 1): `decltype(p + q)` a substitution failure (a body's is codegen's error)
      if (lp && rp)
        return types.ptrdiffType();
      if (lp)
        return types.decay(ls);
      if (rp)
        return types.decay(rs);
      return arithmetic(operandType(b->lhs, l), operandType(b->rhs, r));
    }
    case P::Star: case P::Slash: case P::Percent: case P::Amp: case P::Pipe: case P::Caret:
      return arithmetic(operandType(b->lhs, l), operandType(b->rhs, r));
    case P::DotStar: case P::ArrowStar:
      return rs->kind == TyKind::MemberPointer ? memberPointerAccess(b, rs) : types.unknown();
    default:
      return unknown(Why::Unsupported);
  }
}

auto GlobalScope::Impl::Walker::braceAssignment(BinaryExpr* b, const Ty* object) -> const Ty*
{
  auto* list = b->rhs && b->rhs->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(b->rhs) : nullptr;
  if (!list || list->text || probing || substituting || !object || object->kind != TyKind::Class || !object->isKnown() || types.isDependent(object) ||
      Impl::mentionsUnknown(object) || typedUnionOf(object))
    return nullptr;
  const Ty* cls = types.unqualified(object);
  ClassDecl* def = impl.classDefinition(cls);
  if (!def)
    return nullptr;
  for (Decl* m : membersRead(def))
  {
    // (an operator= of its own, a template too, or a base's that a using-declaration brings in, as codegen's
    // declaresAssignment: C++ chooses among them for the list, which then initializes what the chosen one takes)
    const QualifiedName* name = m->kind == NodeKind::FunctionDecl    ? &static_cast<FunctionDecl*>(m)->name
                                : m->kind == NodeKind::UsingNameDecl ? &static_cast<UsingNameDecl*>(m)->name
                                                                     : nullptr;
    if (name && !name->empty() && name->last().special == 2 && P(name->last().opToken) == P::Assign)
      return nullptr;
  }
  // The assignment, as `a = T{5, 6}`'s: to a const object, or by an implicit assignment C++ defines as deleted (a const or
  // reference member), is an error, where until 2026-12-02 it wrote the const object or rebound the reference.
  checkConstModification(b->token, object, "assignment to", b->lhs);
  checkImplicitAssignmentVolatile(object, nullptr, b->token);
  if (std::string why = deletedAssignment(cls, true, 0, {}); !why.empty())
    reportCheck(b->token, types.toString(cls, &impl.symbols) + " is assigned by its implicit assignment, which C++ defines as deleted: " + why +
                              " ([class.copy.assign] 2, 7)");
  // The list, as `T tmp = {5, 6};`'s (checkInitialization): its elements arranged by type and packed for a Text
  // constructor, an unmarked constructor taking `{a}`, a narrowing (`a = {half, 2}` of i32 members wrote 1 until
  // 2026-12-02).
  checkAggregateClosures(list, cls);
  if (list->designators.empty())
    packListText(list->args, cls, list->token);
  checkExplicitListCopy(list, cls);
  if (list->designators.empty())
    checkListNarrowing(list->args, cls);
  return types.lref(object);
}

auto GlobalScope::Impl::Walker::memberPointerAccess(BinaryExpr* b, const Ty* pointer) -> const Ty*
{
  // A member function's access is only called, `(o.*p)(args)` ([expr.mptr.oper] 6): anywhere else an error, and in a
  // template's signature a substitution failure. Until 2026-11-30 it was the member function itself, so an overload
  // taking a data member's pointer `R C::*`, which deduction also gives a member function's, took one: Unreal's
  // Invoke(Accessors.IsType, Field) had the function for its result, "'TestEqual' of FCbFieldTestBase is no data member".
  if (!pointer->inner || pointer->inner->kind != TyKind::Function || b->called)
    return types.lref(pointer->inner);
  bool dot = P(b->op) == P::DotStar;
  if (!substituting)
    reportCheck(b->token, std::string("the member function that ") + (dot ? ".*" : "->*") + " gives can only be called, `" +
                              (dot ? "(object.*member)" : "(pointer->*member)") + "(arguments)` ([expr.mptr.oper] 6)");
  return unknown(Why::Operator);
}

auto GlobalScope::Impl::Walker::typeOfExpansion(UnaryExpr* u) -> const Ty*
{
  // Inside another expansion's pattern, typed for one of its elements: this expansion expands its
  // packs whole (`sumAll(args, args...)...`, [temp.variadic] 5), from the substitution that binds them
  // whole (expansionWhole), not the element's (until 2026-11-09 the inner `args...` was that one
  // element, sumAll(args, args...) of two arguments, which instantiated sumAll<uint32, uint32>).
  const Subst* whole = expansionWhole ? expansionWhole : activeSubst;
  Decl* pd = whole ? packParamIn(u->operand) : nullptr;
  const Ty* pt = pd ? impl.declaredTypeOf(pd, whole, 0) : nullptr;
  // A pattern of no function parameter pack, of a template parameter pack: `get(Is)...` and `t.get<Is>()...` of `int... Is`
  // (the index-sequence idiom), `sizeof(Ts)...`, as the code generator expands it (typePacksIn). Until 2026-11-22 it was
  // typed once, one argument: `count(get(Is)...)` called count<int> for Is = 1, 2, 3, and the code generator gave it the
  // three, silently 1 for sizeof...(Types) (Unreal's TransformTuple, so UE::Zip's iterators, had a type of one element).
  std::vector<Decl*> templatePacks;
  if (!pd && whole)
  {
    impl.packsNamedIn(u->operand, *whole, templatePacks);
    if (!templatePacks.empty())
    {
      pd = templatePacks[0];
      pt = whole->find(pd);
    }
  }
  if (!pt || pt->kind != TyKind::Pack)
    return nullptr;
  const Subst* caller = activeSubst;
  activeSubst = whole;
  struct Restore
  {
    ~Restore() { walker.activeSubst = caller; }
    Walker& walker;
    const Subst* caller;
  } restore{*this, caller};
  // An expansion of the packs whose one element the code generator emits (elementPacks): its
  // pattern typed once, for that element, as typeOfUnary types an expansion of no pack. Not one
  // inside such a pattern (`sumAll(args, args...)...`): that one takes its packs whole, as C++ expands
  // the innermost expansion of a pack first ([temp.variadic] 5; until 2026-11-09 it was typed for the
  // element too, sumAll(args, args...) a call of two arguments, 9 where C++ gives 24).
  if (elementPacks && !elementPacks->empty() && pd->kind == NodeKind::ParamDecl && typedForElement(u->operand))
  {
    std::vector<Decl*> packs;
    impl.packsNamedIn(static_cast<ParamDecl*>(pd)->type, *activeSubst, packs);
    for (Decl* p : packs)
      if (std::find(elementPacks->begin(), elementPacks->end(), p) != elementPacks->end())
        return nullptr;
  }
  if (elementPacks && !elementPacks->empty() && !templatePacks.empty() && typedForElement(u->operand))
    for (Decl* p : templatePacks)
      if (std::find(elementPacks->begin(), elementPacks->end(), p) != elementPacks->end())
        return nullptr;
  ElementPacksAside aside(*this, inElementPattern && !typedForElement(u->operand));
  size_t n = pt->args.size();
  if (n == 0)
  {
    // No element: C++ instantiates no pattern, so nothing is typed or counted; its names are
    // still resolved, on a scratch walk, for the code generator, which finds the pack
    // through them.
    ResolveStats scratch;
    Walker probe(impl, scratch, tokens, text);
    probe.file = file;
    FileOfLookups walkedFile(file);
    probe.scope = scope;
    probe.locals = locals;
    probe.activeSubst = activeSubst;
    probe.thisType = thisType;
    probe.walkExpr(u->operand);
    return types.pack({});
  }
  const Subst* outer = activeSubst;
  // The packs the pattern expands, each bound to its element in a walk of it, every other pack whole: the packs it names
  // outside an expansion inside it, a function parameter pack's the packs its type names ([temp.variadic] 5), as the code
  // generator binds them (typePacksIn). Until 2026-11-29 every pack of the expansion's length took its element, so
  // `sum(pick(Tup<Ts...>{}, Is)...)` typed `Tup<Ts...>` as one element's Tup<i32> and chose pick and sum for that, which
  // the code generator then called with the whole pack's Tup<i32, f32> (a silent wrong answer: 1 where C++ has
  // 2000000000001).
  std::vector<Decl*> expanded = templatePacks;
  if (pd && expanded.empty())
  {
    impl.packsNamedIn(u->operand, *outer, expanded, 0, &locals);
    if (pd->kind == NodeKind::ParamDecl)
      impl.packsNamedIn(static_cast<ParamDecl*>(pd)->type, *outer, expanded, 0, &locals);
  }
  std::vector<const Ty*> elements;
  for (size_t i = 0; i < n; ++i)
  {
    Subst one;
    for (const Subst::Pair& p : outer->pairs)
    {
      bool pack = std::find(expanded.begin(), expanded.end(), p.param) != expanded.end();
      one.pairs.push_back({p.param, pack && p.type && p.type->kind == TyKind::Pack && p.type->args.size() == n ? p.type->args[i] : p.type});
    }
    activeSubst = &one;
    const Subst* enclosing = expansionWhole;
    expansionWhole = outer; // (an expansion inside the pattern: its packs whole)
    const Ty* e = nullptr;
    {
      TrailScope trail(*this, true, uint32_t(i)); // (a lambda in the pattern: element i's closure)
      e = walkExpr(u->operand);
    }
    expansionWhole = enclosing;
    activeSubst = outer;
    elements.push_back(e ? e : types.unknown());
  }
  return types.pack(Span<const Ty*>{elements.data(), uint32_t(elements.size())});
}

auto GlobalScope::Impl::Walker::typedForElement(const Node* pattern) const -> bool
{
  return pattern && (pattern == elementPattern || !inElementPattern);
}

auto GlobalScope::Impl::Walker::foldType(FoldExpr* f, const Ty* l, const Ty* r) -> const Ty*
{
  // The type of the operators' chain over the elements, each typed as its own element (a probe
  // expansion of the pattern), as C++ instantiates `E1 op (E2 op (... op En))` ([temp.variadic] 10):
  // `(args + ...)` of an int and a double is a double, `(... << args)` the first operand's promoted
  // type, a comparison or a logical operator a bool, a comma its last operand. Until 2026-11-09 the
  // first element's type: an int 3 for 1 + 2.5, a char -61 for 'a' + 'b' (thread J's pack generator).
  // Null for operands of a class or an enumeration (an operator of their own decides), pointer
  // arithmetic and the empty pack: the caller's rules.
  if (!activeSubst)
    return nullptr;
  UnaryExpr probe;
  probe.kind = NodeKind::UnaryExpr;
  probe.token = f->token;
  probe.op = uint32_t(P::Ellipsis);
  probe.postfix = true;
  const Ty* elements = nullptr;
  Expr* init = nullptr;
  const Ty* initType = nullptr;
  bool right = false;
  if (f->lhs && packParamIn(f->lhs))
  {
    probe.operand = f->lhs;
    elements = typeOfExpansion(&probe);
    right = true;
    init = f->rhs;
    initType = r;
  }
  else if (f->rhs && packParamIn(f->rhs))
  {
    probe.operand = f->rhs;
    elements = typeOfExpansion(&probe);
    init = f->lhs;
    initType = l;
  }
  if (!elements || elements->kind != TyKind::Pack || (init && !initType))
    return nullptr;
  P op = P(f->op);
  if (elements->args.empty())
  {
    // No element: a binary fold is its initial value, a unary && or || true or false, a unary comma
    // void() ([temp.variadic] 10; `(pr(args) && ...)` of none was of no type).
    if (init) // (of assignments: the operand itself, an object if it is one)
      return isAssignmentOp(op) && initType->isKnown() && isLvalueExpression(init) ? types.lref(types.stripRef(initType)) : initType;
    if (op == P::AndAnd || op == P::OrOr)
      return types.boolType();
    return op == P::Comma ? types.voidType() : nullptr;
  }
  if (isAssignmentOp(op))
  {
    // `((E1 op E2) op ...) op En`, `E1 op (E2 op (... op En))`: E1 assigned to last or first, each Ei of a right fold
    // too. Its result is E1, the object, where the built-in operator runs; a class's own operator says what it gives (the
    // caller's rule).
    const Ty* first = !right && init ? initType : elements->args[0];
    size_t assigned = right ? elements->args.size() - (init ? 0 : 1) : 0;
    bool oneOperand = !init && elements->args.size() == 1;
    for (size_t i = 0; i < assigned; ++i)
      if (const Ty* t = elements->args[i]; t && types.stripRef(t)->kind != TyKind::Class)
        checkConstModification(f->token, types.stripRef(t), "assignment to");
    if (!right && !oneOperand && first && types.stripRef(first)->kind != TyKind::Class)
      checkConstModification(f->token, types.stripRef(first), "assignment to", init);
    if (!oneOperand)
      checkAssignable(f->token, "the left operand of a fold's assignment", !right && init ? init : right ? f->lhs : f->rhs, first);
    if (!first || !first->isKnown() || types.isDependent(first) || types.stripRef(first)->kind == TyKind::Class)
      return nullptr;
    return oneOperand && !isLvalueExpression(right ? f->lhs : f->rhs) ? first : types.lref(types.stripRef(first));
  }
  bool arithmeticOp = op == P::Plus || op == P::Minus || op == P::Star || op == P::Slash || op == P::Percent || op == P::Amp ||
                      op == P::Pipe || op == P::Caret || op == P::Shl || op == P::Shr;
  bool boolOp = op == P::EqEq || op == P::NotEq || op == P::Less || op == P::LessEq || op == P::Greater || op == P::GreaterEq ||
                op == P::AndAnd || op == P::OrOr;
  if (!arithmeticOp && !boolOp && op != P::Comma)
    return nullptr;
  std::vector<const Ty*> operands;
  for (const Ty* t : elements->args)
    operands.push_back(t);
  if (init)
    operands.push_back(operandType(init, initType)); // (a bit field promotes by its width)
  for (const Ty*& t : operands)
  {
    if (!t)
      return nullptr;
    t = types.unqualified(types.stripRef(t));
    if (!t->isKnown() || types.isDependent(t))
      return nullptr;
    bool scalar = t->kind == TyKind::Bool || t->kind == TyKind::Char || t->kind == TyKind::Int || t->kind == TyKind::Float;
    // (a class or an enumeration under a comma or a logical operator: its own operator's type, below)
    bool own = (op == P::Comma || op == P::AndAnd || op == P::OrOr) && (t->kind == TyKind::Class || t->kind == TyKind::Enum);
    if (!own && (arithmeticOp ? !scalar : (t->kind == TyKind::Class || t->kind == TyKind::Lambda || t->kind == TyKind::Enum || t->kind == TyKind::Void)))
      return nullptr;
  }
  const Ty* initOperand = init ? operands.back() : nullptr;
  if (init)
    operands.pop_back();
  auto step = [&](const Ty* a, const Ty* b) -> const Ty*
  {
    if (!a || !b)
      return nullptr;
    // `(args , ...)` of a class with an operator, of its own: that operator's result, step by step, as C++
    // instantiates `E0 , (E1 , E2)` (the chain's last call's type, Mark; it was void, so `(args , ...).v` failed);
    // a comma of no operator of its own gives its right operand, a logical operator a bool.
    auto ownKind = [](const Ty* t) { t = t->kind == TyKind::LRef || t->kind == TyKind::RRef ? t->inner : t; return t->kind == TyKind::Class || t->kind == TyKind::Enum; };
    if ((op == P::Comma || op == P::AndAnd || op == P::OrOr) && (ownKind(a) || ownKind(b)))
    {
      if (const Ty* called = overloadedOperator(op, a, b, f->token, 2, false); called && called->isKnown() && operatorCall == OperatorCall::Function)
        return called;
      return op == P::Comma ? b : types.boolType();
    }
    if (boolOp)
      return types.boolType();
    if (op == P::Comma)
      return b;
    if (op == P::Shl || op == P::Shr)
      return promote(a);
    return arithmetic(a, b);
  };
  const Ty* acc = nullptr;
  if (right)
  {
    // E1 op (E2 op (... op (En op init)))
    size_t i = operands.size();
    acc = initOperand ? initOperand : operands[--i];
    while (i-- > 0)
      acc = step(operands[i], acc);
  }
  else
  {
    // (((init op E1) op E2) op ...) op En
    size_t i = 0;
    acc = initOperand ? initOperand : operands[i++];
    for (; i < operands.size(); ++i)
      acc = step(acc, operands[i]);
  }
  return acc;
}

auto GlobalScope::Impl::Walker::typeOfUnary(UnaryExpr* u) -> const Ty*
{
  OperatorCall call = OperatorCall::Undecided;
  FunctionDecl* callee = nullptr;
  bool member = false;
  const Ty* t = formedOnly(typeOfUnaryOperator(u, call, callee, member), u->operand);
  recordOperatorCall(u, t, u->operand, nullptr, call, callee, member);
  return t;
}

auto GlobalScope::Impl::Walker::typeOfUnaryOperator(UnaryExpr* u, OperatorCall& call, FunctionDecl*& callee, bool& member) -> const Ty*
{
  PatternScope pattern(*this, !u->isKeyword && P(u->op) == P::Ellipsis && u->postfix);
  if (!u->isKeyword && P(u->op) == P::Ellipsis && u->postfix)
  {
    if (const Ty* pack = typeOfExpansion(u))
      return pack;
    if (elementPacks && !elementPacks->empty())
    {
      // Typed once, for the element the code generator emits: an expansion inside the pattern takes
      // its packs whole (typeOfExpansion).
      bool was = inElementPattern;
      inElementPattern = true;
      TrailScope trail(*this, true, elementIndex); // (a lambda in it: that element's closure, as typeOfExpansion's)
      const Ty* t = walkExpr(u->operand);
      inElementPattern = was;
      return t;
    }
  }
  // (`(Counter)(count)++` is `(Counter)((count)++)` in C++: until 2026-11-29 kpp incremented a Counter made of count)
  if (!u->isKeyword && u->postfix && (P(u->op) == P::PlusPlus || P(u->op) == P::MinusMinus))
    checkPostfixAfterParenthesisedType(u->operand, u->token);
  const Ty* t = walkExpr(u->operand);
  const Ty* s = types.stripRef(t);
  if (u->isKeyword)
    return Kw(u->op) == Kw::not_ ? types.boolType() : promote(operandType(u->operand, t));
  P op = P(u->op);
  if (op == P::Amp && !u->postfix && t && impl.isText(t) && !inGenericTemplate())
    reportTextError(u->token, textStored("pointed to"));
  if (op == P::Ellipsis)
    return t;
  if (!s || !s->isKnown())
    return op == P::Bang ? types.boolType() : types.unknown();
  if (op == P::Amp && u->operand->kind == NodeKind::NameExpr)
  {
    // `&Style::field`: a pointer to a member of the class, not to the field of some object.
    auto* n = static_cast<NameExpr*>(u->operand);
    Decl* d = n->resolved;
    // (a qualified name: `&decltype(both)::operator()` too, a type qualifier and one part)
    if ((n->name.parts.size() > 1 || n->name.typeQualifier) && d && (d->kind == NodeKind::VariableDecl || d->kind == NodeKind::FunctionDecl) &&
        !(d->flags & DF_Static) && d->parent && d->parent->kind == NodeKind::ClassDecl)
    {
      // (`&L::operator()` of a lambda's closure type: a pointer to a member of the lambda's type, the one an object of it has)
      if (ClosureCall* call = d->kind == NodeKind::FunctionDecl ? impl.closureCallOf(static_cast<FunctionDecl*>(d)) : nullptr)
        return types.memberPointer(s, call->closure);
      // A member of a class template's instance is a member of that instance: `&Box<i32>::get` is `i32 (Box<i32>::*)() const`,
      // the declaring class's instance the qualifier names (a base's for a base's member), as `&Plain::get` is Plain's.
      // Until 2026-11-30 it was the template's own Box<T>, dependent, so a substitution that failed in it went unseen:
      // `decltype(&Concept::Requires<Ts...>)` of a concept struct nested in a class template formed for every type, and
      // Unreal's TModels_V held where clang's is false, silently.
      const Ty* owner = impl.selfType(d->parent);
      if (types.isDependent(owner))
      {
        QualifiedName qualifier = n->name;
        qualifier.parts.count -= 1;
        NamedType written{};
        written.kind = NodeKind::NamedType;
        written.token = n->token;
        written.name = qualifier;
        const Ty* q = qualifier.parts.empty() ? typeOf(n->name.typeQualifier) : typeOf(&written);
        q = q ? types.unqualified(types.stripRef(q)) : nullptr;
        if (q && q->kind == TyKind::Class && q->isKnown() && !types.isDependent(q))
        {
          const Ty* declaring = impl.instantiationOfBase(q, impl.classScopeOf(q), d->parent->ownScope, 0);
          if (declaring && !types.isDependent(declaring))
            owner = declaring;
        }
      }
      // A member function whose body deduces its return type (`auto s71(const char*)`) of a class template's instance: the
      // type that instance's body deduces, as its call's is (returnTypeOfCall). The name kept `auto` there (a member of a
      // template: settledCalleeType leaves it to the instance), so a pointer to it matched no parameter: VerseCompiler's
      // `WhenExpr(..., &CParser::S71, &RightExpr)` in CParser<SGenerateVst> was a call of no function, "a local of unknown
      // type" (until 2026-12-02).
      if (d->kind == NodeKind::FunctionDecl && s->kind == TyKind::Function && impl.containsAuto(s->inner) && d->templateParams.empty() &&
          static_cast<FunctionDecl*>(d)->body && owner && owner->kind == TyKind::Class && !types.isDependent(owner))
      {
        Subst classSubst = impl.substFor(owner);
        if (const Ty* r = instantiateFunction(static_cast<FunctionDecl*>(d), Subst{}, true, classSubst.empty() ? nullptr : &classSubst);
            r && r->isKnown() && !impl.containsAuto(r) && !types.isDependent(r))
          s = types.functionLike(s, r, s->args);
      }
      return types.memberPointer(s, owner);
    }
  }
  if (s->kind == TyKind::Param)
    return op == P::Bang ? types.boolType() : op == P::Amp ? types.pointer(s) : s;
  if (s->kind == TyKind::Enum && op != P::Amp && op != P::Star)
    if (bool isMember = false; const Ty* r = enumUnaryOperator(op, u->postfix, argumentType(u->operand, t, types), u->token, &callee, &isMember))
    {
      call = OperatorCall::Function;
      member = isMember;
      return r;
    }
  if (s->kind == TyKind::Class)
  {
    // `&x` of a class with its own unary operator& is that operator's result (CComPtr<T>'s
    // gives T**), the built-in address only where the class has none.
    if (op == P::Amp)
    {
      if (!types.isDependent(s))
        if (const Ty* r = overloadedOperator(op, t, nullptr, u->token, 1, false, argumentType(u->operand, t, types)))
        {
          call = operatorCall;
          callee = operatorChosen;
          member = operatorIsMember;
          return r;
        }
      return types.pointer(s);
    }
    if (types.isDependent(s))
      return types.unknown();
    if (u->postfix && (op == P::PlusPlus || op == P::MinusMinus))
    {
      // `c++`: the class's postfix operator, `operator++(int)` (a member's, or a free one taking the
      // object and an int), never the prefix `operator++()`, which `c++` called (MSVC's extension:
      // C++ rejects it, [over.inc]).
      if (const Ty* r = overloadedOperator(op, t, types.intType(), u->token, 2, false, argumentType(u->operand, t, types)))
      {
        call = operatorCall;
        callee = operatorChosen;
        member = operatorIsMember;
        return r;
      }
      if (const Ty* prefix = overloadedOperator(op, t, nullptr, u->token, 1, false, argumentType(u->operand, t, types)))
      {
        Expr* operand = u->operand;
        while (operand && operand->kind == NodeKind::ParenExpr)
          operand = static_cast<ParenExpr*>(operand)->inner;
        std::string written = operand && operand->kind == NodeKind::NameExpr ? std::string(symbols.name(static_cast<NameExpr*>(operand)->name.last().symbol)) : "an object";
        reportHere(u->token, written + std::string(punctuatorSpelling(op)) + " of " + types.toString(types.unqualified(s), &symbols) +
                                 ", which declares no postfix operator" + std::string(punctuatorSpelling(op)) +
                                 "(int): C++ calls that one for a postfix " + std::string(punctuatorSpelling(op)) + ", never the prefix one ([over.inc])");
        operatorCall = OperatorCall::Undecided;
        return prefix;
      }
    }
    else if (const Ty* r = overloadedOperator(op, t, nullptr, u->token, 1, false, argumentType(u->operand, t, types)))
    {
      call = operatorCall;
      callee = operatorChosen;
      member = operatorIsMember;
      return r;
    }
    // No operator function: the built-in one on the operand's scalar conversion (`-speed`
    // with a Const<double>); ++ and -- change the object itself.
    const Ty* c = op == P::PlusPlus || op == P::MinusMinus ? nullptr : builtinOperand(t);
    if (!c && (op == P::Minus || op == P::Plus || op == P::Tilde))
      c = builtinOperandsOf(op, u->operand, t, nullptr, nullptr, u->token).first; // (a class converting to several scalar types)
    if (!c)
      return unknown(Why::Operator);
    t = c;
    s = types.stripRef(c);
  }
  switch (op)
  {
    case P::Star:
      if (s->kind == TyKind::Pointer || s->kind == TyKind::Array)
        return types.lref(s->inner);
      return unknown(Why::Operator);
    case P::Amp: return types.pointer(s);
    case P::Bang: case P::Minus: case P::Plus: case P::Tilde:
      if (s->kind == TyKind::Lambda)
      {
        // A closure is an operand only through its conversion to a pointer to its function, which only a lambda that is
        // not generic and has no lambda-capture has ([expr.prim.lambda.closure] 8): `+closure` is the pointer, noexcept as
        // its call operator is, `!closure` a bool (false). Until 2026-11-30 `+closure` was the pointer for a lambda with captures
        // too (`[k]`, `[=]`), so `decltype(+f)` formed and the overload taking it was chosen over C++'s (Unreal Engine's
        // TFunction: "codegen does not support a lambda with captures used as a pointer to function"; a `[=]` capturing
        // nothing called through it), and `-closure`, `~closure` and `!closure` of any lambda were IR clang refused.
        if ((op == P::Plus || op == P::Bang) && !Impl::isGenericLambda(s) && Impl::hasFunctionPointerConversion(s) && s->inner)
        {
          if (op == P::Bang)
            return types.boolType();
          ClosureCall* call = impl.closureCall(types.unqualified(s));
          bool isNoexcept = call && impl.isNoexcept(&call->decl, activeSubst) == std::optional<bool>(true);
          return types.pointer(types.function(s->inner, s->args, false, false, isNoexcept));
        }
        std::string spelled(punctuatorSpelling(op));
        if (op != P::Plus && op != P::Bang)
          reportHere(u->token, "no operator" + spelled + " takes the closure of a lambda: a closure converts only to the pointer to its "
                               "function (`+closure`), which has none");
        else if (Impl::isGenericLambda(s))
          reportHere(u->token, "`" + spelled + "closure` of a generic lambda: which instance's pointer is not known; convert it to the "
                               "pointer type wanted (`static_cast<i32 (*)(i32)>(closure)`)");
        else
          reportHere(u->token, "`" + spelled + "closure` of a lambda with a capture list: such a closure (`[k]`, `[&]`, `[=]`, "
                               "`[&this]`, whatever it captures) has no conversion to a pointer to function, as in C++ "
                               "([expr.prim.lambda.closure] 8)");
        return unknown(Why::Operator);
      }
      if (op == P::Bang)
        return types.boolType();
      // `+values` of an array: a pointer to its first element, `+f` of a function a pointer to it (the array-to-pointer and
      // function-to-pointer conversions, [expr.unary.op] 7). Until 2026-11-22 the array itself, so decltype(+values) was
      // int[6], silently, and Unreal's GetNum of a C array (`isPointer<decltype(+declval<T>())>`) had no candidate.
      if (op == P::Plus && s->kind == TyKind::Array && s->inner)
        return types.pointer(s->inner);
      if (op == P::Plus && s->kind == TyKind::Function)
        return types.pointer(s);
      if (const Ty* strong = explicitTypeOf(types, s)) // (design.md 33: `-index` is an index)
        return strong;
      return promote(operandType(u->operand, t));
    case P::PlusPlus: case P::MinusMinus:
      checkConstModification(u->token, s, op == P::PlusPlus ? "increment of" : "decrement of", u->operand);
      // `f()++`, `++(x + 1)`. Not of a pointer: `++v.begin()`, `--this->groups.end()` increment a
      // temporary iterator, which C++'s are classes taking it (vector.md: kpp's are pointers).
      if (s->kind != TyKind::Pointer)
        checkAssignable(u->token, op == P::PlusPlus ? "the operand of ++" : "the operand of --", u->operand, t);
      return u->postfix ? types.unqualified(s) : t;
    default: return unknown(Why::Unsupported);
  }
}

auto GlobalScope::Impl::Walker::typeOfLiteral(LiteralExpr* l) -> const Ty*
{
  switch (l->literalKind)
  {
    case TokenKind::Keyword:
      return l->keyword == Kw::nullptr_ ? types.nullptrType() : types.boolType();
    case TokenKind::Char:
    {
      std::string_view s = spelling(l);
      if (s.starts_with("u8")) return types.charType(8, true);
      if (s.starts_with("u")) return types.charType(16, true);
      if (s.starts_with("U")) return types.charType(32, true);
      if (s.starts_with("L")) return types.wcharType();
      return multiCharacterLiteral(s) ? types.intType(32) : types.charType(8, false);
    }
    case TokenKind::String:
    {
      std::string_view s = spelling(l);
      const Ty* ch = types.charType(8, false);
      if (s.starts_with("u8")) ch = types.charType(8, true);
      else if (s.starts_with("u")) ch = types.charType(16, true);
      else if (s.starts_with("U")) ch = types.charType(32, true);
      else if (s.starts_with("L")) ch = types.wcharType();
      return types.pointer(types.qualified(ch, true, false));
    }
    case TokenKind::Number:
    {
      // The type the compile-time evaluator gives the literal (consteval.cpp: C++'s rules for
      // suffixes and the first type that holds the value), so that the two agree.
      ConstArith arith{types};
      if (std::optional<ConstValue> v = arith.literal(TokenKind::Number, spelling(l)); v && v->type)
        return v->type;
      return types.unknown();
    }
    default:
      return types.unknown();
  }
}

auto GlobalScope::Impl::Walker::freeRangeFunction(const Ty* range, uint32_t symbol) -> FunctionDecl*
{
  // The range as the argument, its const kept: a const range's `begin(const Bag&)`.
  const Ty* t = types.unqualified(types.stripRef(range));
  std::vector<const Ty*> argTypes{types.lref(types.stripRef(range))};
  for (Scope* place : {impl.lexicalScopeOf(t->decl), scope})
    for (Scope* s = place; s; s = s->parent)
    {
      if (s->kind == ScopeKind::Class)
        continue;
      Lookup look;
      if (!impl.lookupInScope(s, symbol, look, 0))
        continue;
      look = impl.withNamespaceUsings(look, 0); // (`using ::begin;`: the functions it names)
      if (look.decl && look.decl->kind == NodeKind::FunctionDecl)
      {
        bool ambiguous = false;
        FunctionDecl* f = pickOverload(look.decl, look.overloads, argTypes, nullptr, nullptr, ambiguous);
        return ambiguous ? nullptr : f; // (an ambiguous call recorded as none: codegen decides, or fails, as before)
      }
      break;
    }
  return nullptr;
}

auto GlobalScope::Impl::Walker::recordRangeFunctions(RangeForStmt* f, const Ty* range) -> void
{
  if (probesSharedNodes())
    return;
  f->begin = f->end = nullptr;
  f->rangeMembers = false;
  const Ty* t = types.unqualified(types.stripRef(range));
  if (!t || !t->isKnown() || t->kind != TyKind::Class || types.isDependent(t))
    return;
  // C++ [stmt.ranged]: the class's members when it has a member named begin or end, else the free
  // functions found for the range.
  MemberResult begin = memberOf(range, impl.symBegin, nullptr, 0, false);
  MemberResult end = memberOf(range, impl.symEnd, nullptr, 0, false);
  if (begin.decl || end.decl)
  {
    if (!begin.decl || !end.decl || begin.decl->kind != NodeKind::FunctionDecl || end.decl->kind != NodeKind::FunctionDecl)
      return;
    bool ambiguousBegin = false, ambiguousEnd = false;
    f->begin = pickOverload(begin.decl, begin.overloads, {}, &begin.subst, range, ambiguousBegin);
    f->end = pickOverload(end.decl, end.overloads, {}, &end.subst, range, ambiguousEnd);
    if (ambiguousBegin || ambiguousEnd)
      f->begin = f->end = nullptr; // (recorded as none: codegen decides, or fails, as before)
    f->rangeMembers = true;
  }
  else
  {
    f->begin = freeRangeFunction(range, impl.symBegin);
    f->end = freeRangeFunction(range, impl.symEnd);
  }
  if (!f->begin || !f->end)
    f->begin = f->end = nullptr;
}

auto GlobalScope::Impl::Walker::freeBeginType(const Ty* t, Expr* rangeExpr) -> const Ty*
{
  std::vector<const Ty*> argTypes{types.lref(t)};
  for (Scope* place : {impl.lexicalScopeOf(t->decl), scope})
    for (Scope* s = place; s; s = s->parent)
    {
      if (s->kind == ScopeKind::Class)
        continue;
      Lookup look;
      if (!impl.lookupInScope(s, impl.symBegin, look, 0))
        continue;
      if (look.decl && look.decl->kind == NodeKind::FunctionDecl)
      {
        bool ambiguous;
        if (FunctionDecl* f = pickOverload(look.decl, look.overloads, argTypes, nullptr, nullptr, ambiguous))
          return returnTypeOfCall(f, nullptr, Span<Expr*>{&rangeExpr, 1}, nullptr);
      }
      break;
    }
  return nullptr;
}

auto GlobalScope::Impl::Walker::unboundedArray(Node* e) -> VariableDecl*
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  Decl* d = !e ? nullptr
          : e->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(e)->resolved
          : e->kind == NodeKind::NameExpr   ? static_cast<NameExpr*>(e)->resolved
          : e->kind == NodeKind::NamedType  ? static_cast<NamedType*>(e)->resolved
                                            : nullptr;
  auto* v = d && d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef) ? static_cast<VariableDecl*>(d) : nullptr;
  bool member = v && !(v->flags & DF_Static) && impl.owningClassOf(v);
  return member && v->type && v->type->kind == NodeKind::ArrayType && !static_cast<ArrayType*>(v->type)->size ? v : nullptr;
}

auto GlobalScope::Impl::Walker::constObjectPlaced(Expr* place) -> Decl*
{
  auto bare = [](Expr* e)
  {
    while (e && e->kind == NodeKind::ParenExpr)
      e = static_cast<ParenExpr*>(e)->inner;
    return e;
  };
  Expr* e = bare(place);
  bool addressTaken = false;
  if (e && e->kind == NodeKind::UnaryExpr)
  {
    auto* u = static_cast<UnaryExpr*>(e);
    if (u->isKeyword || u->postfix || u->op != uint32_t(P::Amp))
      return nullptr;
    e = bare(u->operand);
    addressTaken = true;
  }
  auto declaredArray = [&](Decl* d)
  {
    const Ty* t = d ? impl.declaredTypeOf(d, activeSubst, 0) : nullptr;
    return t && t->kind == TyKind::Array;
  };
  for (;;)
  {
    if (e && e->kind == NodeKind::MemberExpr && static_cast<MemberExpr*>(e)->op == P::Dot && addressTaken)
      e = bare(static_cast<MemberExpr*>(e)->base);
    else if (e && e->kind == NodeKind::IndexExpr && addressTaken)
    {
      Expr* base = bare(static_cast<IndexExpr*>(e)->base);
      if (!base || base->kind != NodeKind::NameExpr || !declaredArray(static_cast<NameExpr*>(base)->resolved))
        return nullptr; // (a pointer's element: not visibly the object)
      e = base;
    }
    else
      break;
  }
  if (!e || e->kind != NodeKind::NameExpr)
    return nullptr;
  Decl* d = static_cast<NameExpr*>(e)->resolved;
  if (!d || (d->kind != NodeKind::VariableDecl && d->kind != NodeKind::ParamDecl) || (d->flags & DF_Typedef))
    return nullptr;
  if (!addressTaken && !declaredArray(d))
    return nullptr; // (a pointer variable's value is the place, not its own object)
  const Ty* t = impl.declaredTypeOf(d, activeSubst, 0);
  if (!t || t->kind == TyKind::LRef || t->kind == TyKind::RRef)
    return nullptr; // (a reference names an object declared elsewhere, maybe not const)
  while (t && t->kind == TyKind::Array)
    t = t->inner;
  return t && t->isConst ? d : nullptr;
}

auto GlobalScope::Impl::Walker::functionThrows(FunctionDecl* f, const Subst* subst, std::string& unsupported) -> bool
{
  std::optional<bool> isNoexcept = impl.isNoexcept(f, subst);
  if (!isNoexcept)
    unsupported = "a call of a function whose noexcept condition is no constant here";
  return isNoexcept && !*isNoexcept;
}

auto GlobalScope::Impl::Walker::destroyingThrows(const Ty* t, std::string& unsupported) -> bool
{
  std::optional<bool> mayThrow = impl.destructorMayThrow(t);
  if (!mayThrow)
    unsupported = "the destruction of a class holding a closure";
  return mayThrow.value_or(false);
}

auto GlobalScope::Impl::Walker::defaultMembersThrow(const Ty* t, size_t given, std::string& unsupported, int depth) -> bool
{
  // [except.spec] 7: the constructors of the parts it builds, and the default member initializers, from
  // the given-th part on (an aggregate's first ones are the list's).
  ClassDecl* def = impl.classDefinition(t);
  std::vector<const Ty*> bases;
  if (!def || !impl.directBases(t, def, bases))
  {
    unsupported = "a construction of a class not known here";
    return false;
  }
  bool any = false;
  size_t part = 0;
  for (const Ty* b : bases)
    if (part++ >= given)
      any = constructingThrows(b, {}, unsupported, depth + 1) || any;
  Subst subst = impl.substFor(t);
  for (Decl* m : membersRead(def))
  {
    if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef | DF_Friend)) || part++ < given)
      continue;
    auto* v = static_cast<VariableDecl*>(m);
    if (v->init)
    {
      any = canThrow(v->init, unsupported) || any;
      continue;
    }
    // A reference member without an initializer constructs nothing: it deletes the default constructor, the
    // construction's own error (checkDefaultConstruction). It was followed into the class it refers to, and
    // through the references back (the game's InitializerList<ChartBundleChunkRenderRequest>: no end but the
    // depth, after hours, K's spec language/noexcept_operator_of_a_construction_without_a_constructor_is_error).
    const Ty* mt = impl.declaredTypeOf(v, subst.pairs.empty() ? nullptr : &subst, 0);
    if (mt && mt->isReference())
      continue;
    any = constructingThrows(mt, {}, unsupported, depth + 1) || any;
  }
  return any;
}

auto GlobalScope::Impl::Walker::constructingThrows(const Ty* t, const std::vector<const Ty*>& argTypes, std::string& unsupported, int depth) -> bool
{
  const Ty* u = t ? types.unqualified(types.stripRef(t)) : nullptr;
  while (u && u->kind == TyKind::Array)
    u = types.unqualified(u->inner);
  if (!u || !u->isKnown() || types.isDependent(u) || depth > 32)
  {
    unsupported = "a construction of a type not known here";
    return false;
  }
  if (u->kind != TyKind::Class)
    return false;
  // A copy or a move, of the class or of one derived from it.
  if (argTypes.size() == 1 && argTypes[0])
    if (const Ty* a = types.unqualified(types.stripRef(argTypes[0])); a == u || (a->kind == TyKind::Class && impl.isBaseClass(u, a)))
    {
      std::optional<bool> nothrow = impl.constructibleFromSelf(u, argTypes[0]->kind != TyKind::LRef && !argTypes[0]->isConst, TraitForm::Nothrow);
      if (!nothrow)
        unsupported = "a copy of a class that has none here";
      return !nothrow.value_or(true);
    }
  bool ambiguous = false;
  FunctionDecl* f = impl.chooseConstructor(u, argTypes, nullptr, nullptr, false, &ambiguous);
  if (ambiguous)
  {
    unsupported = "a construction of a class by constructors equally good";
    return false;
  }
  Subst subst = impl.substFor(u);
  if (f && !f->templateParams.empty())
    impl.deduceCall(f, impl.declaredTypeOf(f, &subst, 0), argTypes, subst);
  if (f && (!defaultedWhereDeclared(f) || (f->flags & DF_Noexcept)))
    return functionThrows(f, subst.pairs.empty() ? nullptr : &subst, unsupported);
  // No default constructor (constructors declared, none taking no argument, or a deleted one): no construction
  // to ask about, the construction's own error (checkDefaultConstruction), not the parts' of an implicit one.
  if (!f && argTypes.empty() && !missingDefaultConstructor(u).empty())
    return false;
  // No constructor written: an implicit one, or an aggregate's elements each to its part in order.
  bool any = false;
  if (!f && !argTypes.empty())
  {
    ClassDecl* def = impl.classDefinition(u);
    std::vector<const Ty*> parts;
    if (!def || !impl.directBases(u, def, parts) || !impl.fieldTypes(u, def, parts) || argTypes.size() > parts.size())
    {
      unsupported = "a construction of a class not known here";
      return false;
    }
    for (size_t i = 0; i < argTypes.size(); ++i)
      any = constructingThrows(parts[i], {argTypes[i]}, unsupported, depth + 1) || any;
  }
  return defaultMembersThrow(u, argTypes.size(), unsupported, depth) || any;
}

auto GlobalScope::Impl::Walker::convertingThrows(Expr* from, const Ty* to, bool explicitCast, std::string& unsupported) -> bool
{
  const Ty* a = from && from->ty ? types.unqualified(types.stripRef(from->ty)) : nullptr;
  const Ty* t = to ? types.unqualified(types.stripRef(to)) : nullptr;
  if (!a || !t || !a->isKnown() || !t->isKnown() || types.isDependent(a) || types.isDependent(t))
  {
    unsupported = "an argument of a type not known here";
    return false;
  }
  if (a->kind != TyKind::Class && t->kind != TyKind::Class)
    return false;
  bool byReference = to->isReference();
  // A prvalue of the class is built where the parameter is; a reference binds what it can.
  bool same = a == t || (a->kind == TyKind::Class && t->kind == TyKind::Class && impl.isBaseClass(t, a));
  if (same && byReference)
    return false;
  if (t->kind == TyKind::Class)
  {
    bool built = same && a == t && !from->ty->isReference() && !isLvalueExpression(from);
    bool constructs = !built && constructingThrows(t, {argumentType(from, from->ty, types)}, unsupported);
    return constructs || destroyingThrows(t, unsupported);
  }
  const Ty* foundIn = nullptr;
  Subst opArgs;
  bool ambiguous = false;
  FunctionDecl* op = impl.chooseConversion(impl.conversionObject(argumentType(from, from->ty, types)), t, GlobalScope::ConversionKind::ToType, explicitCast, &foundIn,
                                          &opArgs, explicitCast, &ambiguous);
  if (!op || ambiguous)
  {
    unsupported = "a conversion of a class to a scalar";
    return false;
  }
  return functionThrows(op, opArgs.pairs.empty() ? nullptr : &opArgs, unsupported);
}

auto GlobalScope::Impl::Walker::callArgumentsThrow(FunctionDecl* f, const Ty* signature, const Subst* subst, Span<Expr*> args, std::string& unsupported) -> bool
{
  bool any = false;
  for (size_t i = 0; i < args.size(); ++i)
  {
    Expr* a = args[i];
    if (a && a->kind == NodeKind::BraceInitExpr)
    {
      unsupported = "a braced list as an argument";
      return false;
    }
    any = canThrow(a, unsupported) || any;
    const Ty* parameter = signature && i < signature->args.size() ? signature->args[i] : nullptr;
    if (parameter && a && (!parameter->isKnown() || types.isDependent(parameter) || parameter->kind == TyKind::Pack))
      parameter = nullptr; // (a parameter of a template, as the call's instance has it: by the argument's own type)
    if (parameter)
      any = convertingThrows(a, parameter, false, unsupported) || any;
  }
  // The default arguments of those left out ([expr.call] 4 evaluates them where the call is).
  if (f)
    for (size_t i = args.size(); i < f->params.size(); ++i)
      if (auto* p = static_cast<ParamDecl*>(f->params[i]); p->defaultValue)
        any = canThrow(p->defaultValue, unsupported) || any;
  (void)subst;
  return any;
}

auto GlobalScope::Impl::Walker::canThrow(Expr* e, std::string& unsupported) -> bool
{
  if (!e || !unsupported.empty())
    return false;
  auto scalar = [&](const Expr* x)
  {
    const Ty* t = x && x->ty ? types.unqualified(types.stripRef(x->ty)) : nullptr;
    return t && t->isKnown() && t->kind != TyKind::Class;
  };
  // A class by value, what a full-expression destroys at its end.
  auto temporaryThrows = [&](const Expr* x)
  {
    return x && x->ty && x->ty->kind == TyKind::Class && !x->ty->isReference() && !isLvalueExpression(x) && destroyingThrows(x->ty, unsupported);
  };
  // An operator function: its operands to its parameters, and a result by value.
  auto operatorThrows = [&](FunctionDecl* f, bool member, Expr* first, Expr* second)
  {
    Subst subst;
    if (member && first && first->ty)
      subst = impl.substFor(types.unqualified(types.stripRef(first->ty)));
    const Subst* sp = subst.pairs.empty() ? nullptr : &subst;
    const Ty* signature = impl.declaredTypeOf(f, sp, 0);
    size_t next = 0;
    bool any = canThrow(first, unsupported);
    if (second)
      any = canThrow(second, unsupported) || any;
    if (!f->templateParams.empty())
      return any || functionThrows(f, sp, unsupported); // (its parameters are the instance's)
    if (!member && first && signature && next < signature->args.size())
      any = convertingThrows(first, signature->args[next++], false, unsupported) || any;
    if (second && signature && next < signature->args.size())
      any = convertingThrows(second, signature->args[next], false, unsupported) || any;
    return any || functionThrows(f, sp, unsupported);
  };
  switch (e->kind)
  {
    case NodeKind::LiteralExpr: case NodeKind::NameExpr: case NodeKind::ThisExpr: case NodeKind::SizeofExpr:
    case NodeKind::HeldExpr: case NodeKind::DefaultValueExpr:
    case NodeKind::NameofExpr: case NodeKind::NoexceptExpr: case NodeKind::RequiresExpr:
      return false;
    case NodeKind::ParenExpr: return canThrow(static_cast<ParenExpr*>(e)->inner, unsupported);
    case NodeKind::ThrowExpr: return true;
    case NodeKind::DeleteExpr:
    {
      // As the destructor says, and a deallocation function that says otherwise itself ([except.spec] 10).
      auto* d = static_cast<DeleteExpr*>(e);
      bool any = canThrow(d->operand, unsupported);
      const Ty* p = d->operand->ty ? types.unqualified(types.stripRef(d->operand->ty)) : nullptr;
      std::optional<bool> mayThrow = p && p->kind == TyKind::Pointer ? impl.destructorMayThrow(p->inner) : std::nullopt;
      if (!mayThrow)
      {
        unsupported = "a delete of what is no pointer, or of a class holding a closure";
        return false;
      }
      return any || *mayThrow || (d->deallocator && (d->deallocator->flags & DF_Noexcept) && impl.isNoexcept(d->deallocator, activeSubst) != std::optional<bool>(true));
    }
    case NodeKind::NewExpr:
    {
      // The allocation function, unless it is the placement one or a class's that says it does not; the
      // constructor; the arguments of both. (A failing allocation is the allocator's: `new (nothrow)`.)
      auto* n = static_cast<NewExpr*>(e);
      bool any = false;
      for (Expr* a : n->placement)
        any = canThrow(a, unsupported) || any;
      std::vector<const Ty*> argTypes;
      Span<Expr*> args = n->args;
      if (n->braced && args.size() == 1 && args[0]->kind == NodeKind::BraceInitExpr)
        args = static_cast<BraceInitExpr*>(args[0])->args;
      for (Expr* a : args)
      {
        any = canThrow(a, unsupported) || any;
        argTypes.push_back(a && a->ty ? argumentType(a, a->ty, types) : nullptr);
      }
      const Ty* made = e->ty && e->ty->kind == TyKind::Pointer ? e->ty->inner : nullptr;
      any = constructingThrows(made, argTypes, unsupported) || any;
      if (n->allocator)
        return functionThrows(n->allocator, activeSubst, unsupported) || any;
      return n->placement.empty() || any;
    }
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<UnaryExpr*>(e);
      if (u->call == OperatorCall::Function && u->callee)
        return operatorThrows(u->callee, u->calleeMember, u->operand, nullptr) || temporaryThrows(e);
      if (scalar(u->operand))
        return canThrow(u->operand, unsupported);
      if (!u->isKeyword && P(u->op) == P::Bang)
        return canThrow(u->operand, unsupported) || convertingThrows(u->operand, types.boolType(), true, unsupported); // `!x`, a condition
      if (!u->isKeyword && P(u->op) == P::Amp)
        return canThrow(u->operand, unsupported); // the built-in `&` of an object
      unsupported = "a built-in operator on a class's conversion";
      return false;
    }
    case NodeKind::BinaryExpr:
    {
      auto* b = static_cast<BinaryExpr*>(e);
      if (b->call == OperatorCall::Function && b->callee)
        return operatorThrows(b->callee, b->calleeMember, b->lhs, b->rhs) || temporaryThrows(e);
      // (`o.*p`, `q->*p`: the built-in one on any object)
      bool memberPointer = !b->isKeyword && (P(b->op) == P::DotStar || P(b->op) == P::ArrowStar);
      if ((scalar(b->lhs) && scalar(b->rhs)) || memberPointer)
      {
        bool l = canThrow(b->lhs, unsupported), r = canThrow(b->rhs, unsupported);
        return l || r;
      }
      if (b->call == OperatorCall::Rewritten)
      {
        unsupported = "a comparison C++ rewrites";
        return false;
      }
      if (!b->isKeyword && P(b->op) == P::Comma)
      {
        bool l = canThrow(b->lhs, unsupported), r = canThrow(b->rhs, unsupported);
        return l || r || temporaryThrows(b->lhs);
      }
      // `a = b` of a class with no operator= written.
      if (!b->isKeyword && P(b->op) == P::Assign && b->lhs->ty && b->rhs->ty && !scalar(b->lhs))
      {
        const Ty* t = types.unqualified(types.stripRef(b->lhs->ty));
        std::optional<bool> nothrow = impl.assignableFromSelf(t, b->rhs->ty->kind != TyKind::LRef && !isLvalueExpression(b->rhs), TraitForm::Nothrow);
        if (!nothrow)
          unsupported = "an assignment of a class that has none here";
        bool l = canThrow(b->lhs, unsupported), r = canThrow(b->rhs, unsupported);
        return l || r || !nothrow.value_or(true);
      }
      unsupported = "a built-in operator on a class's conversion";
      return false;
    }
    case NodeKind::ConditionalExpr:
    {
      auto* c = static_cast<ConditionalExpr*>(e);
      bool any = canThrow(c->cond, unsupported);
      if (c->cond && !scalar(c->cond))
        any = convertingThrows(c->cond, types.boolType(), true, unsupported) || any;
      any = canThrow(c->then, unsupported) || any;
      any = canThrow(c->else_, unsupported) || any;
      return any || temporaryThrows(e);
    }
    case NodeKind::IndexExpr:
    {
      auto* x = static_cast<IndexExpr*>(e);
      bool any = canThrow(x->base, unsupported);
      if (scalar(x->base))
      {
        for (Expr* a : x->args)
          any = canThrow(a, unsupported) || any;
        return any;
      }
      const Ty* t = x->base->ty ? types.unqualified(types.stripRef(x->base->ty)) : nullptr;
      MemberResult r = t ? memberOf(t, impl.opSymbols[uint32_t(P::LBracket)], nullptr, x->token, false) : MemberResult{};
      bool ambiguous = false;
      FunctionDecl* f = r.decl ? pickOverload(r.decl, r.overloads, argTypesOf(x->args), &r.subst, t, ambiguous, nullptr, {}, nullptr) : nullptr;
      if (!f || ambiguous)
      {
        unsupported = "an index of a class";
        return false;
      }
      const Subst* sp = r.subst.pairs.empty() ? nullptr : &r.subst;
      return callArgumentsThrow(f, impl.declaredTypeOf(f, sp, 0), sp, x->args, unsupported) || any || functionThrows(f, sp, unsupported) || temporaryThrows(e);
    }
    case NodeKind::MemberExpr:
    {
      auto* m = static_cast<MemberExpr*>(e);
      if (m->dynamicMember)
        break;
      const Ty* t = m->base && m->base->ty ? types.unqualified(types.stripRef(m->base->ty)) : nullptr;
      if (m->op != P::Dot && t && t->kind == TyKind::Class)
      {
        // `p->x` through the class's operator->.
        MemberResult r = memberOf(t, impl.opSymbols[uint32_t(P::Arrow)], nullptr, m->token, false);
        bool ambiguous = false;
        FunctionDecl* f = r.decl ? pickOverload(r.decl, r.overloads, {}, &r.subst, t, ambiguous, nullptr, {}, nullptr) : nullptr;
        if (!f || ambiguous)
        {
          unsupported = "a member through a class's operator->";
          return false;
        }
        return canThrow(m->base, unsupported) || functionThrows(f, r.subst.pairs.empty() ? nullptr : &r.subst, unsupported);
      }
      return canThrow(m->base, unsupported);
    }
    case NodeKind::CastExpr:
    case NodeKind::NamedCastExpr:
    {
      Type* written = e->kind == NodeKind::CastExpr ? static_cast<CastExpr*>(e)->type : static_cast<NamedCastExpr*>(e)->type;
      Expr* operand = e->kind == NodeKind::CastExpr ? static_cast<CastExpr*>(e)->operand : static_cast<NamedCastExpr*>(e)->operand;
      bool any = canThrow(operand, unsupported);
      const Ty* to = written ? typeOf(written) : e->ty;
      // [except.spec] 6: a dynamic_cast to a reference that needs a runtime check.
      if (e->kind == NodeKind::NamedCastExpr && static_cast<NamedCastExpr*>(e)->castKind == Kw::dynamic_cast_)
      {
        const Ty* from = operand->ty ? types.unqualified(types.stripRef(operand->ty)) : nullptr;
        const Ty* target = to ? types.unqualified(types.stripRef(to)) : nullptr;
        return any || (to && to->isReference() && !(from && target && (from == target || impl.isBaseClass(target, from))));
      }
      if (to && to->isReference())
        return any;
      if (to && operand->ty)
        any = convertingThrows(operand, to, true, unsupported) || any;
      return any;
    }
    case NodeKind::FunctionalCastExpr:
    {
      auto* f = static_cast<FunctionalCastExpr*>(e);
      Span<Expr*> args = f->args;
      if (f->braced && args.size() == 1 && args[0]->kind == NodeKind::BraceInitExpr)
        args = static_cast<BraceInitExpr*>(args[0])->args;
      bool any = false;
      std::vector<const Ty*> argTypes;
      for (Expr* a : args)
      {
        any = canThrow(a, unsupported) || any;
        argTypes.push_back(a && a->ty ? argumentType(a, a->ty, types) : nullptr);
      }
      const Ty* t = f->ty ? types.unqualified(types.stripRef(f->ty)) : nullptr;
      if (!t || !t->isKnown())
      {
        unsupported = "a construction of a type not known here";
        return false;
      }
      if (t->kind != TyKind::Class)
        return any || (args.size() == 1 && args[0] && !scalar(args[0]) && convertingThrows(args[0], t, true, unsupported));
      return constructingThrows(t, argTypes, unsupported) || any || destroyingThrows(t, unsupported);
    }
    case NodeKind::TypeidExpr:
    {
      // Of a glvalue of a polymorphic class, which a null pointer makes throw.
      auto* t = static_cast<TypeidExpr*>(e);
      if (t->qualifiedName || t->operandType || !t->operand || uint8_t(t->operand->kind) < uint8_t(NodeKind::NameExpr))
        return false;
      auto* x = static_cast<Expr*>(t->operand);
      const Ty* c = x->ty ? types.unqualified(types.stripRef(x->ty)) : nullptr;
      std::optional<bool> polymorphic = c && c->kind == TyKind::Class ? impl.polymorphicClass(c) : std::optional<bool>(false);
      Expr* bare = x;
      while (bare && bare->kind == NodeKind::ParenExpr)
        bare = static_cast<ParenExpr*>(bare)->inner;
      bool throughPointer = bare && bare->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(bare)->isKeyword && P(static_cast<UnaryExpr*>(bare)->op) == P::Star;
      return polymorphic.value_or(true) && throughPointer;
    }
    case NodeKind::LambdaExpr:
    {
      // What it holds by value is copy-initialized where it is made, a variable's copy from it as an
      // lvalue and an init-capture from its initializer ([expr.prim.lambda.capture] 15); the closure, a
      // temporary, is destroyed at the end of the expression. (Until 2026-11-07 a capture's copy was
      // never asked: `noexcept([big] {})` was true with Big's copy constructor potentially-throwing.)
      auto* l = static_cast<LambdaExpr*>(e);
      bool any = false;
      for (const LambdaCapture& cap : l->captures)
        if (cap.init)
          any = canThrow(cap.init, unsupported) || any;
      std::optional<std::vector<GlobalScope::ClosurePart>> parts = impl.closureValueParts(l->ty);
      std::optional<bool> mayThrow = impl.destructorMayThrow(l->ty);
      if (!parts || !mayThrow)
      {
        unsupported = "a lambda whose captures are not known here";
        return any;
      }
      for (const GlobalScope::ClosurePart& p : *parts)
      {
        const Ty* from = p.init ? (p.init->ty ? argumentType(p.init, p.init->ty, types) : nullptr) : types.lref(p.type);
        if (!from)
        {
          unsupported = "a lambda whose captures are not known here";
          continue;
        }
        if (p.init && !from->isReference() && types.unqualified(from) == types.unqualified(p.type))
          continue; // `[s = make()]`: the prvalue is the capture
        any = constructingThrows(p.type, {from}, unsupported) || any;
      }
      return any || *mayThrow;
    }
    case NodeKind::CallExpr:
    {
      auto* c = static_cast<CallExpr*>(e);
      // `x.~X()`, `p->~X()`: as the destructor says, a scalar's none ([except.spec] 8).
      if (auto* m = c->callee && c->callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(c->callee) : nullptr; m && !m->member.empty() && m->member.last().special == 1)
      {
        bool any = canThrow(m->base, unsupported);
        const Ty* object = m->base->ty ? types.unqualified(types.stripRef(m->base->ty)) : nullptr;
        if (object && m->op != P::Dot)
          object = object->kind == TyKind::Pointer ? types.unqualified(object->inner) : nullptr; // (a class's operator->: said below)
        if (object && m->member.parts.size() > 1)
        {
          // `p->Base::~Base()`: that class's.
          NamedType qualifier{};
          qualifier.kind = NodeKind::NamedType;
          qualifier.token = m->token;
          qualifier.name = m->member;
          qualifier.name.parts.count -= 1;
          object = typeOf(&qualifier);
        }
        std::optional<bool> mayThrow = object ? impl.destructorMayThrow(object) : std::nullopt;
        if (!mayThrow)
          unsupported = "a call of a destructor of a class holding a closure";
        return any || mayThrow.value_or(false);
      }
      Decl* callee = c->callee && c->callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(c->callee)->resolved
                     : c->callee && c->callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(c->callee)->resolved
                                                                            : nullptr;
      // `T(a, b)`, `T{a}` parsed as a call: a construction, and a destruction at the expression's end.
      if (callee && (callee->kind == NodeKind::ClassDecl || (callee->flags & DF_Constructor) || callee->kind == NodeKind::UsingAliasDecl ||
                     (callee->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(callee)->isType) ||
                     (callee->kind == NodeKind::VariableDecl && (callee->flags & DF_Typedef))))
      {
        const Ty* t = e->ty ? types.unqualified(types.stripRef(e->ty)) : nullptr;
        bool any = false;
        std::vector<const Ty*> argTypes;
        for (Expr* a : c->args)
        {
          any = canThrow(a, unsupported) || any;
          argTypes.push_back(a && a->ty ? argumentType(a, a->ty, types) : nullptr);
        }
        return constructingThrows(t, argTypes, unsupported) || any || (t && t->kind == TyKind::Class && destroyingThrows(t, unsupported));
      }
      // `p()`, `(o.*m)()`, `l()`: noexcept as the pointer's function type, or the closure's call operator, says.
      const Ty* through = c->callee && c->callee->ty ? types.unqualified(types.stripRef(c->callee->ty)) : nullptr;
      if (through && through->kind == TyKind::Pointer)
        through = types.unqualified(through->inner);
      if (callee && callee->kind == NodeKind::FunctionDecl)
        through = nullptr;
      if (through && through->kind == TyKind::Lambda)
      {
        ClosureCall* closure = impl.closureCall(through);
        std::optional<bool> isNoexcept = closure ? impl.isNoexcept(&closure->decl, activeSubst) : std::nullopt;
        through = isNoexcept ? types.function(types.voidType(), {}, false, false, *isNoexcept) : nullptr;
      }
      // `o(1)`, an object's operator().
      if (through && through->kind == TyKind::Class)
      {
        MemberResult r = memberOf(through, impl.opSymbols[uint32_t(P::LParen)], nullptr, c->token, false);
        bool ambiguous = false;
        FunctionDecl* f = r.decl ? pickOverload(r.decl, r.overloads, argTypesOf(c->args), &r.subst, through, ambiguous, nullptr, {}, nullptr) : nullptr;
        if (!f || ambiguous)
        {
          unsupported = "a call of an object";
          return false;
        }
        const Subst* sp = r.subst.pairs.empty() ? nullptr : &r.subst;
        bool any = canThrow(c->callee, unsupported);
        any = callArgumentsThrow(f, impl.declaredTypeOf(f, sp, 0), sp, c->args, unsupported) || any;
        return any || functionThrows(f, sp, unsupported) || temporaryThrows(e);
      }
      if (through && through->kind != TyKind::Function)
        through = nullptr;
      if (!through && (!callee || callee->kind != NodeKind::FunctionDecl))
      {
        unsupported = "a call through a pointer or a closure";
        return false;
      }
      bool any = temporaryThrows(e); // a class by value: built where it is wanted, destroyed at the expression's end
      if (through)
      {
        any = canThrow(c->callee, unsupported) || any;
        any = callArgumentsThrow(nullptr, through, nullptr, c->args, unsupported) || any;
        return any || !through->isNoexcept();
      }
      if (c->callee->kind == NodeKind::MemberExpr)
        any = canThrow(static_cast<MemberExpr*>(c->callee)->base, unsupported) || any;
      // A function template's condition under the call's own template arguments (c<int>() of
      // `template<class T> void c() noexcept(sizeof(T) == 4)`: T int), beside the walk's.
      auto* fd = static_cast<FunctionDecl*>(callee);
      Subst withCall;
      const Subst* subst = activeSubst;
      // A member of a class template: under the instance it is called on, or named through.
      if (fd->parent && fd->parent->kind == NodeKind::ClassDecl && !Impl::effectiveParams(fd->parent).empty())
      {
        if (c->callee->kind == NodeKind::MemberExpr)
        {
          auto* m = static_cast<MemberExpr*>(c->callee);
          const Ty* object = m->base->ty ? types.unqualified(types.stripRef(m->base->ty)) : nullptr;
          if (object && object->kind == TyKind::Pointer)
            object = types.unqualified(object->inner);
          if (object && object->kind == TyKind::Class)
            withCall = impl.memberSubst(object, fd->parent->ownScope, 0);
        }
        else if (auto* named = static_cast<NameExpr*>(c->callee); named->name.parts.size() > 1)
          withCall = impl.qualifierSubst(named->name, TypeContext{scope, &locals, activeSubst}, 0, impl.lexicalScopeOf(fd));
      }
      if (activeSubst)
        for (const Subst::Pair& p : activeSubst->pairs)
          if (!withCall.find(p.param))
            withCall.pairs.push_back(p);
      if (!fd->templateParams.empty() && c->templateArgCount == fd->templateParams.size())
        for (size_t i = 0; i < c->templateArgCount; ++i)
          withCall.pairs.push_back({fd->templateParams[i], c->templateArgs[i]});
      if (!withCall.pairs.empty())
        subst = &withCall;
      any = callArgumentsThrow(fd, impl.declaredTypeOf(fd, subst, 0), subst, c->args, unsupported) || any;
      return any || functionThrows(fd, subst, unsupported);
    }
    default:
      break;
  }
  unsupported = std::string("its operand (") + nodeKindName(e->kind) + ")";
  return false;
}

auto GlobalScope::Impl::Walker::noteZeroNull(Expr* e, const Ty* target) -> void
{
  if (!file || file->isImported || probing) // (a template's own walk too: `T*` is a pointer whatever T is)
    return;
  target = target ? types.unqualified(types.stripRef(target)) : nullptr;
  if (!target || (target->kind != TyKind::Pointer && target->kind != TyKind::MemberPointer))
    return;
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  if (!e || e->kind != NodeKind::LiteralExpr || static_cast<LiteralExpr*>(e)->literalKind != TokenKind::Number)
    return;
  auto* l = static_cast<LiteralExpr*>(e);
  const ParsedFile* in = l->file ? l->file : file;
  if (!in || in->isImported || !in->tokens || l->token >= in->tokens->size())
    return;
  const Token& t = (*in->tokens)[l->token];
  std::string_view text = in->text.substr(t.offset, t.length);
  if (!isZeroLiteral(text))
    return;
  if (!firstZeroNull(in, l->token))
    return;
  if (zeroNullWarningsOn()) // (convert.cmd's nullptr pass: warnings, for fix-null.py)
    noteZeroNullWarning(Impl::locationOf(in, l->token) + ": warning: the literal 0 is no pointer: write nullptr (design.md, \"The core language\")");
  else
    impl.reportCheckerError(in, l->token, "the literal 0 is no pointer: write nullptr (design.md, \"The core language\")");
}

auto GlobalScope::Impl::Walker::elementTypeOf(const Ty* range, Expr* rangeExpr) -> const Ty*
{
  const Ty* t = types.stripRef(range);
  if (!t || !t->isKnown())
    return types.unknown();
  if (t->kind == TyKind::Array || t->kind == TyKind::Pointer)
    return types.lref(t->inner);
  if (t->kind == TyKind::Class)
  {
    if (types.isDependent(t))
      return types.unknown();
    MemberResult begin = memberOf(t, impl.symBegin, nullptr, 0, false);
    const Ty* iterator = nullptr;
    if (begin.decl && begin.decl->kind == NodeKind::FunctionDecl)
    {
      bool ambiguous;
      Span<Expr*> none;
      if (FunctionDecl* f = pickOverload(begin.decl, begin.overloads, {}, &begin.subst, t, ambiguous))
        iterator = returnTypeOfCall(f, &begin.subst, none, nullptr);
    }
    else if (!begin.decl && rangeExpr)
      iterator = freeBeginType(t, rangeExpr);
    if (!iterator || !iterator->isKnown())
      return types.unknown();
    const Ty* it = types.stripRef(iterator);
    if (it->kind == TyKind::Pointer)
      return types.lref(it->inner);
    if (it->kind == TyKind::Class && !types.isDependent(it))
    {
      MemberResult deref = memberOf(it, impl.opSymbols[uint32_t(P::Star)], nullptr, 0, false);
      if (deref.decl && deref.decl->kind == NodeKind::FunctionDecl)
      {
        bool ambiguous;
        Span<Expr*> none;
        if (FunctionDecl* f = pickOverload(deref.decl, deref.overloads, {}, &deref.subst, it, ambiguous))
          return returnTypeOfCall(f, &deref.subst, none, nullptr);
      }
    }
    return types.unknown();
  }
  return types.unknown();
}

auto GlobalScope::Impl::Walker::walkNode(Node* n) -> void
{
  if (!n)
    return;
  if (uint8_t(n->kind) <= uint8_t(NodeKind::PackType))
    walkType(static_cast<Type*>(n));
  else if (uint8_t(n->kind) >= uint8_t(NodeKind::NameExpr))
    walkExpr(static_cast<Expr*>(n));
  else if (uint8_t(n->kind) >= uint8_t(NodeKind::BlockStmt))
    walkStmt(static_cast<Stmt*>(n));
  else
    walkDecl(static_cast<Decl*>(n));
}

auto GlobalScope::Impl::Walker::walkType(Type* t) -> void
{
  if (!t)
    return;
  switch (t->kind)
  {
    case NodeKind::AutoType:
      // A constrained placeholder that no parameter's invented template parameter took and that is no constant template
      // parameter's type (a variable's, a result's): its constraint is not checked yet, so an error, never an unchecked `auto`.
      if (static_cast<AutoType*>(t)->constraint && !probing && file && !file->isImported)
        reportHere(t->token, "a constrained placeholder (`Concept auto`) is supported for a function's parameters and a template's constant parameters only yet");
      break;
    case NodeKind::NamedType:
      walkType(static_cast<NamedType*>(t)->name.typeQualifier); // `decltype(x)::member`: x typed first
      resolveTypeName(static_cast<NamedType*>(t));
      break;
    case NodeKind::PointerType: walkType(static_cast<PointerType*>(t)->pointee); break;
    case NodeKind::LRefType: walkType(static_cast<LRefType*>(t)->referenced); break;
    case NodeKind::RRefType: walkType(static_cast<RRefType*>(t)->referenced); break;
    case NodeKind::ConstType: walkType(static_cast<ConstType*>(t)->inner); break;
    case NodeKind::PackType:
    {
      PatternScope pattern(*this, true);
      walkNode(static_cast<PackType*>(t)->pattern); // (a type's, or an expression's: `IndexSequence<(I * 2)...>`)
      break;
    }
    case NodeKind::ArrayType:
    {
      // `T& a[N]`: C++ has no array of references ([dcl.array] 1), and a parameter's took the decay of it, a pointer to
      // references, checked only at a call (2026-11-26). The written element, in a template's own walk too (its instances
      // stay quiet: one error); one through an alias or a template parameter is not seen here.
      Type* element = static_cast<ArrayType*>(t)->element;
      while (element && element->kind == NodeKind::ConstType)
        element = static_cast<ConstType*>(element)->inner;
      if (element && (element->kind == NodeKind::LRefType || element->kind == NodeKind::RRefType) && !probing && !activeSubst && file && !file->isImported)
        impl.reportCheckerError(file, t->token, "an array of references is not allowed: write an array of pointers, or a reference to the array (`T (&a)[N]`)");
      walkType(static_cast<ArrayType*>(t)->element);
      walkExpr(static_cast<ArrayType*>(t)->size);
      if (plainEnumWarningsOn() && file && !file->isImported && !probing)
        notePlainEnumUse(static_cast<ArrayType*>(t)->size, "an array's size");
      break;
    }
    case NodeKind::FunctionType:
    {
      auto* f = static_cast<FunctionType*>(t);
      if (f->asCall && onlyCallReading(f))
      {
        walkExpr(f->asCall);
        break;
      }
      walkType(f->result);
      size_t mark = locals.mark();
      for (Decl* p : f->params)
        walkParam(static_cast<ParamDecl*>(p));
      locals.pop(mark);
      break;
    }
    case NodeKind::DecltypeType:
    {
      bool outer = walkingTemplateArgument; // (`Box<decltype(&f)>`: no target for the operand, which no parameter takes)
      walkingTemplateArgument = false;
      walkExpr(static_cast<DecltypeType*>(t)->expr);
      walkingTemplateArgument = outer;
      break;
    }
    case NodeKind::MemberPointerType:
      walkType(static_cast<MemberPointerType*>(t)->classType);
      walkType(static_cast<MemberPointerType*>(t)->pointee);
      break;
    default: break;
  }
}

auto GlobalScope::Impl::Walker::checkTypeNamesNoVariable(Node* base, uint32_t token, const char* why) -> void
{
  for (;;)
    if (base && base->kind == NodeKind::PointerType)
      base = static_cast<PointerType*>(base)->pointee;
    else if (base && base->kind == NodeKind::LRefType)
      base = static_cast<LRefType*>(base)->referenced;
    else if (base && base->kind == NodeKind::RRefType)
      base = static_cast<RRefType*>(base)->referenced;
    else if (base && base->kind == NodeKind::ConstType)
      base = static_cast<ConstType*>(base)->inner;
    else if (base && base->kind == NodeKind::PackType)
      base = static_cast<PackType*>(base)->pattern;
    else if (base && base->kind == NodeKind::FunctionType)
      base = static_cast<FunctionType*>(base)->result; // (`f(*p)(x);`'s p, a pointer to a function whose result f names)
    else if (base && base->kind == NodeKind::ArrayType)
      base = static_cast<ArrayType*>(base)->element; // (`A::f(*p)[1] = x;`'s p, a pointer to an array of what A::f names)
    else
      break;
  Decl* named = base && base->kind == NodeKind::NamedType ? static_cast<NamedType*>(base)->resolved : nullptr;
  if (!named || !file || file->isImported)
    return;
  std::string name = "'" + std::string(symbols.name(static_cast<NamedType*>(base)->name.last().symbol)) + "'";
  if (named->kind == NodeKind::ParamDecl || (named->kind == NodeKind::VariableDecl && !(named->flags & DF_Typedef)))
    impl.reportCheckerError(file, token, name + " is a variable, not a type: " +
                                             (why ? why : "`a * b;` and `a b;` declare b, `T f(a)` at namespace scope a function") + " (design.md 22)");
  // A function's name is no type either: a statement's parenthesised declarator after a qualified or a template name declares
  // (`task_accessor::isolation(*proxy) = ed.isolation;`, oneTBB's, C++'s assignment through the reference the call returns),
  // as one followed by parameters does after any name (`f(*p)(x);`). Until 2026-12-08 the declaration had a type of nothing,
  // without an error, and its local hid the variable of its name in the rest of the block: a global or an outer block's
  // variable read as the local's initializer there, silently (spec language/parenthesised_declarator_after_a_function_name_is_error).
  else if (named->kind == NodeKind::FunctionDecl && !(named->flags & (DF_Constructor | DF_Destructor)))
    impl.reportCheckerError(file, token, name + " is a function, not a type: " +
                                             (why ? why : "a statement `A::f(*p) = x;`, `A::f(*p)[i] = x;` or `f<T>(*p) = x;` declares p, as `f(*p)(x);` "
                                                          "does; write `(A::f(*p)) = x;` for the call") + " (design.md 22)");
}

auto GlobalScope::Impl::Walker::walkParam(ParamDecl* p, bool instanceDefault) -> void
{
  checkNotThis(p->name, p->token);
  checkNotNumberName(p->name, p->token, nullptr);
  ++declaredTypes;
  walkType(p->type);
  --declaredTypes;
  if (!p->inheritedDefault)
  {
    bool outer = inDefaultArgument;
    inDefaultArgument = true;
    const ParamDecl* outerDefault = defaultArgumentOf;
    if (instanceDefault && p->defaultValue)
      defaultArgumentOf = p; // (an instance's own parameter: its errors count where a call uses it)
    walkExpr(p->defaultValue);
    // (`void h(f64 (*p)(f64) = &f)`: the parameter's type chooses among f's functions, [over.over] 1, as an initializer's)
    if (p->defaultValue && p->type)
      bindTemplateAddresses(p->defaultValue, typeOf(p->type));
    inDefaultArgument = outer;
    // `void f(Number n = 5)`: the value copy-initialises the parameter in each call leaving it out
    if (Expr* v = p->defaultValue; v && v->kind != NodeKind::BraceInitExpr && v->ty && v->ty->isKnown() && !types.isDependent(v->ty) && p->type)
      checkCopyAmbiguity(argumentType(v, v->ty, types), typeOf(p->type), v->token, v);
    defaultArgumentOf = outerDefault;
  }
  locals.push(p->name, p);
}

auto GlobalScope::Impl::Walker::pushTemplateParams(Span<Decl*> params) -> void
{
  for (Decl* d : params)
  {
    auto* p = static_cast<TemplateParamDecl*>(d);
    // `template<C auto V>`: the placeholder's concept, which typeConstraintHolds checks against V's type
    if (NamedType* constraint = p->isType ? nullptr : Impl::constraintWritten(p))
      walkType(constraint);
    else
      walkType(p->valueType);
    if (!probing && !activeSubst && file && !file->isImported)
      reportConstraintNotConcept(file, Impl::constraintWritten(p), true);
    walkTemplateArgument(p->defaultArg); // (its parameter is its target)
    locals.push(p->name, p);
  }
}

auto GlobalScope::Impl::Walker::reportConstraintNotConcept(const ParsedFile* in, NamedType* t, bool parameter) -> void
{
  if (!in || in->isImported || !t || t->name.empty() || !t->resolved || Impl::conceptOf(t->resolved))
    return;
  Decl* d = t->resolved;
  bool templ = !d->templateParams.empty();
  bool type = d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl ||
              (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)) ||
              (d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isType);
  // A template parameter's type name is a constant parameter of that type, which the parser cannot tell from a constraint
  // and the index makes one where it classifies a declaration's parameters (classifyTemplateParam): not yet a lambda's, a
  // local class's or a friend's (`[]<typename T, T V>()`), whose walk takes the argument as before.
  if (parameter && type)
    return;
  std::string what;
  switch (d->kind)
  {
    case NodeKind::VariableDecl: what = (d->flags & DF_Typedef) ? "a type" : templ ? "a variable template" : "a variable"; break;
    case NodeKind::ClassDecl: what = templ ? "a class template" : "a class"; break;
    case NodeKind::EnumDecl: what = "an enumeration"; break;
    case NodeKind::UsingAliasDecl: what = templ ? "an alias template" : "a type"; break;
    case NodeKind::FunctionDecl: what = templ ? "a function template" : "a function"; break;
    case NodeKind::NamespaceDecl: what = "a namespace"; break;
    case NodeKind::TemplateParamDecl: what = "a template parameter"; break;
    default: what = "something else"; break;
  }
  std::string name(symbols.name(t->name.last().symbol));
  impl.reportCheckerError(in, t->token, "'" + name + "' is " + what + ", not a concept: a type-constraint names a concept");
}

auto GlobalScope::Impl::Walker::semanticScopeFor(const Decl* d, const QualifiedName& name) -> Scope*
{
  if (name.parts.size() <= 1)
    return scope;
  if (auto it = d ? impl.specializationMembers.find(const_cast<Decl*>(d)) : impl.specializationMembers.end();
      it != impl.specializationMembers.end())
    return it->second; // (as finishIndex attached it)
  QualifiedName qualifier = name;
  qualifier.parts.count -= 1;
  Lookup l = impl.lookupQualified(qualifier, scope, &locals, 0);
  if (l.scope && l.scope->kind == ScopeKind::Class)
  {
    if (Scope* special = impl.fullSpecializationScope(qualifier, scope, &locals, file, 0))
      return special; // `int Flag<true>::value() {...}`: the body of the specialisation's member
    // `template <typename T> usize P<T, bool>::g() {...}` (an instance's copy of it too): the partial specialisation's
    // body, which reads its members; the qualifier's lookup gives the primary template's scope, whose members were read
    // until 2026-11-30, silently.
    if (d && !d->templateParams.empty())
      if (Scope* partial = impl.partialSpecializationScope(qualifier, l, scope, d->templateParams, file))
        return partial;
  }
  return l.scope ? l.scope : scope;
}

auto GlobalScope::Impl::Walker::signatureFromWalk(FunctionDecl* f) -> bool
{
  bool found = false;
  auto look = [&](Node* t)
  {
    if (t)
      forEachNode(t, [&](Node* n) { found = found || n->kind == NodeKind::DecltypeType || n->kind == NodeKind::AutoType; });
  };
  look(f->returnType);
  look(f->trailingReturn);
  for (Decl* p : f->params)
    look(static_cast<ParamDecl*>(p)->type);
  return found;
}

auto GlobalScope::Impl::Walker::inGenericTemplate() const -> bool
{
  for (const LocalStack::Item& item : locals.items)
    if (item.decl && item.decl->kind == NodeKind::TemplateParamDecl && (!activeSubst || !activeSubst->find(item.decl)))
      return true;
  return false;
}

auto GlobalScope::Impl::Walker::replacedBySpecialization(Decl* d) -> bool
{
  if (!activeSubst)
    return false;
  for (Decl* p = d->parent; p; p = p->parent)
    if (p->kind == NodeKind::FunctionDecl)
    {
      auto* f = static_cast<FunctionDecl*>(p);
      return !f->templateParams.empty() && impl.functionSpecializationFor(f, *activeSubst);
    }
  return false;
}

auto GlobalScope::Impl::Walker::instanceDescription() const -> std::string
{
  std::string out;
  std::vector<std::string> seen; // an out-of-line member's parameters repeat its class's
  if (activeSubst)
    for (const Subst::Pair& p : activeSubst->pairs)
      if (p.param && p.param->kind == NodeKind::TemplateParamDecl)
      {
        uint32_t name = static_cast<TemplateParamDecl*>(p.param)->name;
        // A class's own type by its class too (`T = UpgradeIDBase::Tag`: every union enum has a Tag; kovarex, 2026-11-22).
        const Ty* bare = p.type ? types.unqualified(types.stripRef(p.type)) : nullptr;
        bool nested = bare && (bare->kind == TyKind::Class || bare->kind == TyKind::Enum) && bare->decl && bare->decl->parent &&
                      (bare->decl->parent->kind == NodeKind::ClassDecl || bare->decl->parent->kind == NodeKind::EnumDecl);
        std::string one = std::string(name == UINT32_MAX ? "?" : impl.symbols.name(name)) + " = " + types.toString(p.type, &impl.symbols, nested);
        if (std::find(seen.begin(), seen.end(), one) != seen.end())
          continue;
        seen.push_back(one);
        out += (out.empty() ? "" : ", ") + one;
      }
  return out;
}

auto GlobalScope::Impl::Walker::computeThisType() -> const Ty*
{
  Decl* cls = enclosingClassDecl(scope);
  if (!cls)
    return nullptr;
  if (cls->kind == NodeKind::EnumDecl)
    return types.lref(impl.enumTypeIn(cls, activeSubst)); // in an enum's methods, `this` is the value
  return types.pointer(impl.selfType(cls));
}

auto GlobalScope::Impl::Walker::walkDecls(Span<Decl*> decls) -> void
{
  for (Decl* d : decls)
    walkDecl(d);
}

auto GlobalScope::Impl::Walker::walkWhenCondition(Decl* d) -> void
{
  // A decided `when`'s condition (design.md 19: the parser's at namespace and class scope, the walk's
  // for a local) is walked for its names alone, so that they resolve as any other expression's do
  // (the language server's hover, definition, references on `config::debug` there; item 13 of the
  // refactoring list): what it decided stays.
  if (d && d->when && d->whenKnown >= 0 && !probing && !d->when->ty)
    walkExpr(d->when);
}

auto GlobalScope::Impl::Walker::checkNotThis(uint32_t symbol, uint32_t token) -> void
{
  if (!file || file->isImported || probing || activeSubst)
    return;
  if (symbol == impl.symThisType)
    impl.reportCheckerError(file, token, "`This` is a keyword: it names the class the code is in");
  // `super` is every class's first base, built in (design.md 23f): nothing declares it, so that it
  // never names another class than that (kovarex, 2026-11-10: "it might be a gotcha").
  else if (symbol == impl.symSuper)
    impl.reportCheckerError(file, token, "`super` is built in: it names the first base of the class it is in, and nothing may declare it (design.md 23f)");
}

// kpp's number types are built in as C++'s int is (design.md 13): no lookup from kpp code finds a declaration of one's name
// (lookupUnqualified), which until 2026-12-01 replaced the type in every file (a program's `typedef i64 i32;`). So nothing
// a bare name finds takes one: a type, a variable or function of a namespace, a local, a parameter, a template parameter.
// A class's (or enum's) data member or member function, which `this.`, an object or the class names (a bit-field `unsigned
// u32 : 32`), may: member is the declaration when it is a variable or function, null for the others. So may an enumerator.
auto GlobalScope::Impl::Walker::checkNotNumberName(uint32_t symbol, uint32_t token, const Decl* member) -> void
{
  if (!file || file->isImported || probing || activeSubst || !impl.isKppNumberName(symbol))
    return;
  if (member && member->parent && (member->parent->kind == NodeKind::ClassDecl || member->parent->kind == NodeKind::EnumDecl))
    return;
  impl.reportCheckerError(file, token, "`" + std::string(symbols.name(symbol)) +
                                           "` is built in: it names a kpp number type, and only a data member, a member function or an "
                                           "enumerator may take its name (design.md 13)");
}

auto GlobalScope::Impl::Walker::checkSpecializationNames(Decl* d, const QualifiedName& name) -> void
{
  // (a variable's partial specialization is one by the arguments its name has: `template<class T> bool hasBig<T, ...>`)
  if (probing || activeSubst || !file || file->isImported || name.empty() || !name.last().hasTemplateArgs ||
      !((d->flags & DF_Specialization) || d->kind == NodeKind::VariableDecl))
    return;
  LocalStack own;
  impl.pushEnclosingTemplateParams(d, own);
  Scope* at = impl.lexicalScopeOf(d);
  auto check = [&](const QualifiedName& written, uint32_t token)
  {
    if (written.empty() || written.parts[0].symbol == UINT32_MAX || written.typeQualifier || written.last().special)
      return;
    if (written.parts.size() == 1 && impl.builtinByName(written.parts[0].symbol))
      return;
    if (impl.typeTraitPart(written, at, &own, 0) || impl.boolTraitPart(written, at, &own, 0))
      return;
    if (impl.lookupQualified(written, at, &own, 0).found != Found::No)
      return;
    // (`typename T::Big`: a qualifier that is a parameter, or names a member of one, is the instances')
    for (size_t i = 1; i < written.parts.size(); ++i)
    {
      QualifiedName qualifier = written;
      qualifier.parts.count = uint32_t(i);
      Lookup q = impl.lookupQualified(qualifier, at, &own, 0);
      if (q.found == Found::Dependent || (q.decl && q.decl->kind == NodeKind::TemplateParamDecl))
        return;
    }
    reportUndeclared(written, token);
  };
  for (Node* arg : name.last().templateArgs)
    forEachNode(arg, [&](Node* n)
    {
      if (n->kind == NodeKind::NamedType && !static_cast<NamedType*>(n)->elaborated)
        check(static_cast<NamedType*>(n)->name, n->token);
      else if (n->kind == NodeKind::NameExpr)
        check(static_cast<NameExpr*>(n)->name, n->token);
    });
}

auto GlobalScope::Impl::Walker::walkDecl(Decl* d) -> void
{
  // (its own names of functions: those of an expression around it, a lambda's, a condition's, stay for that one to bind)
  size_t uses = functionNameUses.size();
  bool outer = walkingTemplateArgument;
  walkingTemplateArgument = false;
  walkDeclUnchecked(d);
  walkingTemplateArgument = outer;
  checkFunctionNamesBound(uses);
}

auto GlobalScope::Impl::Walker::walkDeclUnchecked(Decl* d) -> void
{
  if (!d)
    return;
  walkWhenCondition(d);
  switch (d->kind) // (nothing in kpp code is named `This` or `super`, nor a number type but a member: design.md 23c, 23f, 13)
  {
    case NodeKind::ClassDecl: // (a class specialization's arguments: walkClass's inSpecializationPattern)
      if (const QualifiedName& n = static_cast<ClassDecl*>(d)->name; !n.empty())
      {
        checkNotThis(n.last().symbol, d->token);
        checkNotNumberName(n.last().symbol, d->token, nullptr);
      }
      break;
    case NodeKind::EnumDecl:
      if (const QualifiedName& n = static_cast<EnumDecl*>(d)->name; !n.empty())
      {
        checkNotThis(n.last().symbol, d->token);
        checkNotNumberName(n.last().symbol, d->token, nullptr);
      }
      break;
    case NodeKind::FunctionDecl:
      if (const QualifiedName& n = static_cast<FunctionDecl*>(d)->name; !n.empty() && !n.last().special)
      {
        checkNotThis(n.last().symbol, d->token);
        if (n.parts.size() == 1) // (one defined outside its class or namespace had its declaration's)
          checkNotNumberName(n.last().symbol, d->token, d);
      }
      break;
    case NodeKind::VariableDecl:
      if (const QualifiedName& n = static_cast<VariableDecl*>(d)->name; !n.empty())
      {
        checkNotThis(n.last().symbol, d->token);
        if (n.parts.size() == 1)
          checkNotNumberName(n.last().symbol, d->token, (d->flags & DF_Typedef) ? nullptr : d);
        checkSpecializationNames(d, n);
      }
      break;
    case NodeKind::UsingAliasDecl:
      if (!(d->flags & DF_Implicit)) // (not the parser's own `using super = FirstBase;`)
      {
        uint32_t name = static_cast<UsingAliasDecl*>(d)->name;
        if (name == impl.symSuper)
          checkNotThis(name, d->token);
        checkNotNumberName(name, d->token, nullptr);
      }
      break;
    default: break;
  }
  for (Decl* p : d->templateParams)
    if (p && p->kind == NodeKind::TemplateParamDecl)
      checkNotNumberName(static_cast<TemplateParamDecl*>(p)->name, p->token, nullptr);
  // While the files are resolved, a template function's own walk (the generic one, outside any
  // other unit) is a task for whichever worker is free: one file of heavy templates
  // (ValueToWidget.kpp: 18 template functions of 50 to 100 ms each, 1.26 s of the game's 1.31 s
  // resolve) no longer walks them all on one thread. Nothing outside the body reads what its walk
  // leaves on its nodes (the evaluator runs instances' copies), except a signature the walk types
  // (a decltype, a deduced auto: its callers read it), so such a function is walked in place.
  if (d->kind == NodeKind::FunctionDecl && !walkingQueued && file && file->tokens && !recordingInto && !activeSubst && instantiationDepth == 0 &&
      static_cast<FunctionDecl*>(d)->body && (!d->templateParams.empty() || inGenericTemplate()) &&
      impl.queueMemberBodies.load(std::memory_order_relaxed) && !signatureFromWalk(static_cast<FunctionDecl*>(d)))
  {
    auto dw = std::make_shared<Impl::DeclWalk>(Impl::DeclWalk{static_cast<FunctionDecl*>(d), scope, thisType, locals, file, &stats});
    Impl::MemberTask task{nullptr, nullptr, nullptr, 0, 0, nullptr, std::move(dw)};
    impl.queueMemberBody(task);
    return;
  }
  // A declaration's walk outside any other unit (a function's body, a variable's initializer, a
  // static_assert, an alias, an enumeration's values) is a unit of its own; what is declared
  // inside it belongs to it. Not a namespace's or a class's: their members are units each.
  std::optional<RecordInto> unit;
  if (!recordingInto && !activeSubst && d->kind != NodeKind::NamespaceDecl && d->kind != NodeKind::ClassDecl)
    unit.emplace(recordingDependencies ? impl.dependenciesOf(d, Impl::UNIT_Walk) : nullptr);
  size_t mark = locals.mark();
  if (!d->templateParams.empty())
    pushTemplateParams(d->templateParams);
  switch (d->kind)
  {
    case NodeKind::NamespaceDecl:
    {
      auto* ns = static_cast<NamespaceDecl*>(d);
      Scope* saved = scope;
      if (ns->ownScope)
        scope = ns->ownScope;
      walkDecls(ns->decls);
      scope = saved;
      break;
    }
    case NodeKind::ClassDecl:
    {
      auto* c = static_cast<ClassDecl*>(d);
      Scope* saved = scope;
      const Ty* savedThis = thisType;
      // The bases are named from where the class is (its scope's parent: `class A::B : Base`
      // sees A's Base, as in C++), not from where its definition is written.
      if (c->ownScope && c->ownScope->parent)
        scope = c->ownScope->parent;
      for (const ClassDecl::Base& b : c->bases)
      {
        walkType(b.type);
        // (`class SQDelegable : public CHAINABLE_OBJ` with `const auto CHAINABLE_OBJ = SQCollectable;`: no base, and an error)
        if (b.type)
          checkTypeNamesNoVariable(b.type, b.type->token, "a class's base is a class");
        // A virtual base would be laid out as an ordinary one (a diamond's shared base twice,
        // silently): an error until it is supported.
        if (b.isVirtual && b.type && !activeSubst && !probing && file && !file->isImported)
        {
          Type* named = b.type->kind == NodeKind::PackType ? static_cast<PackType*>(b.type)->pattern : b.type;
          std::string base = named->kind == NodeKind::NamedType && !static_cast<NamedType*>(named)->name.empty()
                               ? impl.namePartText(static_cast<NamedType*>(named)->name.last())
                               : std::string("?");
          std::string of = c->name.empty() ? std::string("a class") : impl.namePartText(c->name.last());
          impl.reportCheckerError(file, b.type->token, "virtual base classes are not supported (" + base + ", a base of " + of + ")");
        }
      }
      // `class alignas(uint32) FIoHash`: its name resolved, a type's or a constant's, for codegen's alignmentValue
      // (as a data member's; a typedef's name was no constant there).
      walkExpr(c->alignment);
      // A specialization's arguments (`template<typename T> struct Describe<Vector<T>>`), named from where its bases are: a
      // name in them that nothing declares is an error, as anywhere (it was a specialization no instance matched, silently).
      if ((c->flags & DF_Specialization) && !c->name.empty() && c->name.last().hasTemplateArgs)
      {
        bool savedPattern = inSpecializationPattern;
        inSpecializationPattern = true;
        for (Node* a : c->name.last().templateArgs)
          walkNode(a);
        inSpecializationPattern = savedPattern;
      }
      // The class's own checks below (a struct's polymorphic base, its destructor's exception specification against its
      // bases' and members', a typed union's special members, its final bases) read the member lists of its bases and of its
      // members' classes. Outside any other unit they are a unit of their own, the class's walk: a compile server's edit of
      // such a class's members finds them and walks their file again, and they hold no code, only errors (BodyGraft.cpp).
      // Not its bases' and alignment's walks before them, nor its members, which are units each. (Until 2026-12-07 they
      // were in no unit, and a data member added to any class one of them had read, 1,313 of OpenTTD's with Vehicle
      // among them, built the program from scratch: "a changed class's member list was read outside any recorded unit".)
      std::optional<RecordInto> checks;
      if (!recordingInto && !activeSubst)
        checks.emplace(recordingDependencies ? impl.dependenciesOf(c, Impl::UNIT_Walk) : nullptr);
      // A struct is a public value type (design.md "struct and class"): one deriving from a
      // polymorphic class is none (its own virtual functions the parser reports).
      if (impl.structRuleErrors && c->keyword == Kw::struct_ && c->isDefinition && !c->isClosure && !c->isTypedUnion && !activeSubst && !probing && file &&
          !file->isImported &&
          !Impl::declaresVirtual(c, false))
        if (ClassDecl* base = impl.polymorphicBaseOf(c, 0, false))
          impl.reportCheckerError(file, c->token, "struct " + (c->name.empty() ? std::string("(anonymous)") : impl.namePartText(c->name.last())) +
                                                      " derives from " + (base->name.empty() ? std::string("a") : impl.namePartText(base->name.last()) + ",") +
                                                      " a polymorphic class (a struct is a public value type, design.md \"struct and class\"): make it a class");
      checkDestructorNoexcept(c);
      // A typed union's copy and move constructors, destructor and assignments are the compiler's (design.md 8.5): its own
      // would never be called (until 2026-11-16 an operator= of its own was skipped by the union's assignment). Its other
      // constructors are its own, the first alternative built before their bodies (kpp/typed_union_own_constructor).
      if (c->isTypedUnion && c->isDefinition && !activeSubst && !probing && file && !file->isImported)
      {
        GlobalScope::Impl::SpecialMembers special = impl.specialMembersOf(c);
        for (Decl* m : c->members)
        {
          if (m->kind != NodeKind::FunctionDecl)
            continue;
          auto* f = static_cast<FunctionDecl*>(m);
          const char* what = f == special.copyCtor || f == special.copyCtorNonConst || f == special.moveCtor ? "a copy or move constructor"
                           : (f->flags & DF_Destructor)                                                         ? "a destructor"
                           : !f->name.empty() && f->name.last().special == 2 && f->name.last().opToken == uint32_t(P::Assign) ? "an assignment operator"
                                                                                                                : nullptr;
          if (what)
            impl.reportCheckerError(file, f->token, "the typed union " + impl.namePartText(c->name.last()) + " declares " + what +
                                                        ": a typed union's copy and move constructors, destructor and assignments are the compiler's (design.md 8.5)");
        }
      }
      if (c->isDefinition && !activeSubst && !probing && !retypingElements && file && !file->isImported && !inGenericTemplate() &&
          c->templateParams.empty() && !c->bases.empty())
        if (const Ty* self = impl.selfType(c); self && self->isKnown() && !types.isDependent(self))
          impl.checkFinalBases(self, c);
      checks.reset();
      if (c->ownScope)
        scope = c->ownScope;
      else if (c->name.parts.size() > 1)
        scope = semanticScopeFor(c, c->name);
      if (!activeSubst || c->ownScope != scope)
        thisType = computeThisType();
      // A class declared in a function body: its member functions find the class's members and
      // bases before the function's locals, which are below this frame (lookupUnqualified).
      bool local = bodyOf && c->ownScope;
      if (local)
        locals.classFrames.push_back({locals.mark(), c->ownScope});
      walkDecls(c->members);
      if (local)
        locals.classFrames.pop_back();
      scope = saved;
      thisType = savedThis;
      break;
    }
    case NodeKind::EnumDecl:
    {
      auto* e = static_cast<EnumDecl*>(d);
      if (plainEnumWarningsOn() && file && !file->isImported && !probing)
        notePlainEnumDecl(e);
      walkType(e->underlying);
      // Local to an instance of a function, this copy is that instance's alone, and only this walk
      // has its arguments (a class template's enumeration has them in its type: substFor): what
      // they make its underlying type is kept for all who ask later.
      if (activeSubst && ownsNodes() && Impl::effectiveParams(e).empty())
        impl.declaredUnderlying(types.enumType(e), activeSubst);
      Scope* saved = scope;
      const Ty* savedThis = thisType;
      if (e->ownScope)
      {
        scope = e->ownScope;
        thisType = computeThisType(); // the enum's methods see `this` as the value
      }
      const Scope* savedValuesOf = locals.enumeratorValuesOf;
      locals.enumeratorValuesOf = e->ownScope; // (`This` in a value: the class around, design.md 23c)
      EnumCount count;
      for (Decl* en : e->enumerators)
        if (en->kind == NodeKind::EnumeratorDecl)
        {
          walkExpr(static_cast<EnumeratorDecl*>(en)->value);
          checkEnumeratorFits(e, static_cast<EnumeratorDecl*>(en), count);
        }
      locals.enumeratorValuesOf = savedValuesOf;
      walkDecls(e->members);
      scope = saved;
      thisType = savedThis;
      break;
    }
    case NodeKind::FunctionDecl:
    {
      auto* f = static_cast<FunctionDecl*>(d);
      if (activeSubst && (f->attributes & ATTR_InstanceCopy))
        impl.recordInstanceSubst(f, *activeSubst); // the classes of its body see these arguments
      Scope* saved = scope;
      const Ty* savedThis = thisType;
      const ParsedFile* savedWrittenIn = locals.writtenIn;
      ++declaredTypes;
      walkType(f->returnType);
      --declaredTypes;
      if (f->returnType)
        checkTypeNamesNoVariable(f->returnType, f->returnType->token, "a function's result is a type");
      // A friend naming a namespace's function (`friend Ref Private::makeRef<T, M>(T* p, Counter<M>* c);`) declares that
      // function, but its declarator's names are the granting class's, as C++ looks them up ([basic.lookup.unqual] 10):
      // its class template parameters and members, a static member `M` getting its `This::M` (design.md 23c). Until
      // 2026-11-22 they were looked up in the namespace, "'Mode' is not declared" (Unreal's TSharedRef befriending
      // UE::Core::Private::MakeSharedRef<ObjectType, Mode>).
      Scope* qualifierScope = f->name.parts.size() > 1 ? semanticScopeFor(f, f->name) : nullptr;
      bool friendOfNamespace = (f->flags & DF_Friend) && qualifierScope && qualifierScope->kind == ScopeKind::Namespace;
      if (f->name.parts.size() > 1 && !friendOfNamespace)
      {
        // An out-of-line member function sees its own file's private names (design.md 15), not its class's
        // file's: Unreal's `void FFileManagerGeneric::ProcessCommandLineOptions()` in its .cpp names that file's
        // log category and static helpers, its class is declared in a header.
        locals.writtenIn = f->file;
        scope = qualifierScope;
        if (!activeSubst)
          thisType = computeThisType();
      }
      else if (f->parent && f->parent->kind == NodeKind::NamespaceDecl && f->parent->ownScope)
      {
        // finishIndex simplified the qualified name but set the parent to the namespace decl.
        scope = f->parent->ownScope;
      }
      for (const NamePart& part : f->name.parts)
      {
        for (Node* arg : part.templateArgs)
          walkTemplateArgument(arg);
        if (part.special == 3)
          walkType(part.convType);
      }
      NamesScope names(*this, "the function's parameters");
      for (Decl* p : f->params)
      {
        // (an instance's own default arguments, outside any other function's body: their errors count where a call uses them)
        walkParam(static_cast<ParamDecl*>(p), activeSubst && !bodyOf && !initializedBy);
        checkTypeNamesNoVariable(static_cast<ParamDecl*>(p)->type, p->token); // (a function's own: not a function type's, `gcd(P1::num, P2::num)`, which may be a call)
        checkDeclaredOnce(p, static_cast<ParamDecl*>(p)->name, p->token);
      }
      walkType(f->trailingReturn);
      if (f->trailingReturn)
        checkTypeNamesNoVariable(f->trailingReturn, f->trailingReturn->token, "a function's result is a type");
      walkExpr(f->requiresClause);
      walkExpr(f->condition);
      checkDefinedOnce(f);
      checkSpecializesTemplate(f);
      checkTestDeclaration(f);
      checkRefQualifierMix(f);
      checkTextSignature(f);
      checkOverride(f);
      checkNotEqualOperator(f);
      checkPrivateOperatorBypassed(f);
      checkConversionMark(f);
      checkEnumConstructor(f);
      Decl* initialized = f->ctorInits.empty() ? nullptr : impl.owningClassOf(f);
      FunctionDecl* savedInitializedBy = initializedBy;
      initializedBy = f; // (an instance's errors in them are its own: reportInInstance)
      std::vector<Decl*> namedMembers; // (the members and bases its initializers name: demandDefaultConstructed, the rest)
      std::vector<std::pair<const FunctionDecl::CtorInit*, Decl*>> namedBases;
      for (FunctionDecl::CtorInit& init : f->ctorInits)
      {
        if (initialized && initialized->kind == NodeKind::ClassDecl && absentMemberInit(static_cast<ClassDecl*>(initialized), init))
          continue; // a member a false `when` dropped: its initializer is not there either (design.md 19)
        Lookup l = impl.lookupQualified(init.member, scope, &locals, 0);
        if (l.decl && l.decl->kind == NodeKind::VariableDecl && !(l.decl->flags & DF_Typedef))
          namedMembers.push_back(l.decl);
        else
          namedBases.push_back({&init, l.decl});
        if (l.found == Found::No)
        {
          ++stats.namesUnresolved;
          countUnresolved(init.member, f->token);
        }
        else
          ++stats.namesMember;
        FunctionDecl* savedInitializers = initializersOf;
        initializersOf = f;
        {
          PatternScope pattern(*this, init.isPack); // (`Bs(args)...`)
          for (Expr* a : init.args)
            walkExpr(a);
        }
        initializersOf = savedInitializers;
        // `x{d}` with a double d for an int member: a brace initialization that narrows.
        if (init.braced && !init.isPack && l.decl && (l.decl->kind == NodeKind::VariableDecl || l.decl->kind == NodeKind::ClassDecl))
        {
          const Ty* target = l.decl->kind == NodeKind::VariableDecl ? impl.declaredTypeOf(l.decl, activeSubst, 0) : initializedBase(init, l.decl, f->token);
          // (`m{.x = 1}`'s one argument is the member's list itself; `m{{3, 4}}`'s list is an element of it, which until
          // 2026-12-01 was taken for the list as well)
          bool packed = init.args.size() == 1 && init.args[0] && init.args[0]->kind == NodeKind::BraceInitExpr &&
                        static_cast<BraceInitExpr*>(init.args[0])->text;
          Span<Expr*>& elements = init.designated ? static_cast<BraceInitExpr*>(init.args[0])->args : init.args;
          if (target && !packed)
          {
            // (`: Base{pick}`: a name of several functions among the elements is the one of the type the chosen
            // constructor's parameter takes, as in parentheses below)
            if (!init.designated && target->kind == TyKind::Class && !types.isDependent(target))
              bindOverloadSetsOfConstruction(target, elements);
            packListText(elements, target, f->token); // `problem{4, "bad ", point}` for a member (or base)
            checkListNarrowing(elements, target);
            if (!init.designated && !init.isPack)
              checkListConstruction(target, elements, 0, !elements.empty() && elements[0] ? elements[0]->token : f->token); // `: number{1}`
          }
        }
        // `: f(l2)` for a member `const decltype(l1)& f`.
        if (!init.isPack && init.args.size() == 1 && l.decl && l.decl->kind == NodeKind::VariableDecl)
          checkClosureConversion(init.args[0], impl.declaredTypeOf(l.decl, activeSubst, 0), init.args[0] ? init.args[0]->token : f->token);
        // `: buffer(0)`, `: link{0}` for a pointer member: the literal 0 is no pointer (design.md, "The core language"), as in `u8* buffer = 0;`
        // (until 2026-11-30 code generation said "an integer 0" at the constructor, which a conversion's nullptr pass
        // could not rewrite, and in its --zero-null-warnings mode made the null pointer without a word)
        if (!init.isPack && init.args.size() == 1 && l.decl && l.decl->kind == NodeKind::VariableDecl)
          noteZeroNull(init.args[0], impl.declaredTypeOf(l.decl, activeSubst, 0));
        // `: fallback(pick)` for a member of a function pointer type: of the name's functions, the one of the member's type
        // ([over.over]), as `Allocate fallback = pick;` chooses (bindTemplateAddresses), never the first declared
        if (!init.isPack && init.args.size() == 1 && l.decl && l.decl->kind == NodeKind::VariableDecl)
          if (const Ty* member = impl.declaredTypeOf(l.decl, activeSubst, 0); member && member->kind != TyKind::Class && !types.isDependent(member))
            bindTemplateAddresses(init.args[0], member);
        // `problem("bad ", point)` for a member (or base) constructed with a Text (design.md 14).
        if (!init.braced && !init.isPack && l.decl)
        {
          const Ty* initialized = l.decl->kind == NodeKind::VariableDecl ? impl.declaredTypeOf(l.decl, activeSubst, 0)
                                : l.decl->kind == NodeKind::ClassDecl  ? initializedBase(init, l.decl, f->token)
                                                                       : nullptr;
          if (initialized && initialized->kind == TyKind::Class && !types.isDependent(initialized))
          {
            // (a name of several functions among the arguments: the one of the type the chosen constructor's parameter
            // takes, [over.over], as for a construction elsewhere. Unreal's uLangCore, `: CAllocatorInstance(Allocate,
            // Reallocate, Deallocate)` beside a member `void * Allocate(uint32_t)`: until 2026-12-02 the name's first
            // function, "no constructor of CAllocatorInstance takes (void*(uint32), ...)")
            bindOverloadSetsOfConstruction(initialized, init.args);
            arrangeConstructionByType(initialized, init.args, f->token); // `: build(position, BuildMode::Forced)` (design.md 32)
            packText(init.args, textConstructor(initialized, init.args), f->token);
            // `: targetData(input)` that no constructor takes (until 2026-11-20 codegen's "does not support a
            // constructor of SchedulableTargetData taking 1 arguments", once its (Deserialiser&) one was removed), and
            // `: origin(0, {1, 2})`'s braces (checkBracedConstruction)
            if (!init.args.empty())
              checkConstruction(initialized, init.args, init.args[0] ? init.args[0]->token : f->token, l.decl);
          }
          if (initialized && initialized->kind == TyKind::Array && l.decl->kind == NodeKind::VariableDecl && !init.args.empty())
            checkParenthesizedArray(init.args, initialized, f->token); // `values(4, 5)` (C++20)
          // `: super({5, 6})`, a base named by an alias: its braces name their type as those of a base named by its class
          // do (rule 1; until 2026-12-05 not checked, and code generation took them for the base's own list, Pick(5, 6)
          // where `Pick p({5, 6});` calls Pick(Sum), silently). The base's other checks stay code generation's.
          if (!initialized && l.decl->kind == NodeKind::UsingAliasDecl && !init.args.empty())
            if (const Ty* base = initializedBase(init, l.decl, f->token);
                base && base->kind == TyKind::Class && !types.isDependent(base))
              checkBracedConstruction(base, init.args, l.decl);
        }
      }
      if ((f->flags & DF_Constructor) && f->body && !(f->flags & DF_Default))
        demandDefaultConstructed(f, namedMembers, namedBases);
      initializedBy = savedInitializedBy;
      bool autoReturn = f->returnType && Impl::astMentionsAuto(f->returnType) && !f->trailingReturn;
      if (autoReturn)
      {
        returnFrames.push_back(nullptr);
        decltypeReturns.push_back(f->returnType->kind == NodeKind::AutoType && static_cast<AutoType*>(f->returnType)->isDecltypeAuto);
      }
      if (f->flags & DF_Static)
        thisType = nullptr;
      else if ((f->flags & (DF_Const | DF_Volatile)) && thisType && thisType->kind == TyKind::Pointer)
        thisType = impl.types.pointer(impl.types.qualified(thisType->inner, thisType->inner->isConst || (f->flags & DF_Const), // `const C* this` in a const method,
                                                           thisType->inner->isVolatile || (f->flags & DF_Volatile)));       // `volatile C* this` in a volatile one
      else if ((f->flags & (DF_Const | DF_Volatile)) && thisType && thisType->kind == TyKind::LRef)
        thisType = impl.types.lref(impl.types.qualified(thisType->inner, thisType->inner->isConst || (f->flags & DF_Const), // an enum's: `const E& this`
                                                        thisType->inner->isVolatile || (f->flags & DF_Volatile)));          // (2026-11-11: it was assignable)
      FunctionDecl* savedBodyOf = bodyOf;
      bodyOf = f;
      const FunctionDecl* savedConstBodyOf = impl.constBodyOf;
      impl.constBodyOf = f; // (a `caller` default of a call evaluated in it: written in f)
      size_t savedDeclaredReturnFrames = declaredReturnFrames;
      if (!autoReturn)
        declaredReturnFrames = returnFrames.size();
      const std::vector<Stmt*>* path = retypePath;
      if (path && path->front() != f->body)
        retypePath = nullptr; // (a function inside the one retyped along a path, a local class's member: its body whole)
      names.body(f->body);
      retypePath = path;
      declaredReturnFrames = savedDeclaredReturnFrames;
      checkFunctionEnd(f, autoReturn, autoReturn ? returnFrames.back() : nullptr); // (bodyOf still f: an instance's errors are its own)
      checkUnusedNames(f);
      recordFieldNames(f, f);
      checkFlow(f);
      bodyOf = savedBodyOf;
      impl.constBodyOf = savedConstBodyOf;
      if ((impl.accessWarnings || impl.accessErrors) && !probing && !retypingElements)
      {
        // In an instance of a class template, the instance: its bases are as its arguments make them.
        const Ty* self = nullptr;
        if (activeSubst)
          if (Decl* cls = impl.owningClassOf(f); cls && cls->kind == NodeKind::ClassDecl)
            self = impl.substitute(impl.selfType(cls), *activeSubst);
        impl.checkAccessIn(f, self);
      }
      if (autoReturn)
      {
        const Ty* deduced = returnFrames.back();
        returnFrames.pop_back();
        decltypeReturns.pop_back();
        if (deduced && !returnFrames.empty() && !returnFrames.back())
          returnFrames.back() = deduced; // an instantiation's frame around the body takes it
        // Not from a template's own (generic) walk: what its body deduces there is no
        // instance's type (a closure of the generic body), and callers read it or not by which
        // file was walked first.
        if (deduced && deduced->isKnown() && !types.isDependent(deduced) && !inGenericTemplate())
        {
          // Cache the deduced signature for callers in other files, shaped as the result is written (`auto&&`, `const auto&`):
          // the declared type as computed (the auto one), never declaredTypeOf's, which is the deduced one once a walk of the
          // body cached it. Until 2026-12-12 a compile server's walk of a file again took `std::String&` for `auto&&` there, no
          // `auto` in it, and decayed the deduction: the callers emitted again called the function as one returning a value,
          // SILENT (a copy of what an `auto&&` member returned was an empty String, a write through an `auto&` result lost).
          const Ty* fnTy = impl.declaredTypeOf(f, nullptr, 0);
          const Ty* written = impl.computeDeclaredType(f, nullptr, 0);
          const Ty* pattern = written && written->kind == TyKind::Function ? written->inner : fnTy->inner;
          std::vector<const Ty*> params(fnTy->args.begin(), fnTy->args.end());
          f->cachedType.store(types.functionLike(fnTy, impl.deducedShape(pattern, deduced), Span<const Ty*>{params.data(), uint32_t(params.size())}), std::memory_order_release);
        }
      }
      scope = saved;
      thisType = savedThis;
      locals.writtenIn = savedWrittenIn;
      break;
    }
    case NodeKind::VariableDecl:
    {
      auto* v = static_cast<VariableDecl*>(d);
      deducedLocal = nullptr; // this variable's own, if it deduces one (not the one walked before)
      // A class template's data member a `when` on its parameters declares (design.md 19): its
      // condition, which codegen folds per instance for the layout, walked with the member.
      if (v->when && v->whenKnown < 0 && v->parent && v->parent->kind == NodeKind::ClassDecl)
        walkExpr(v->when);
      bool member = v->parent && v->parent->kind == NodeKind::ClassDecl;
      Scope* saved = scope;
      const ParsedFile* savedWrittenIn = locals.writtenIn;
      // An out-of-line static member's declaration: in its class's scope, as its declared type is (declContextFor), C++'s
      // for what follows the name (`u8 Pools::table[SIZE] = {0};`, Unreal's FMallocBinned2::MemSizeToPoolIndex; until
      // 2026-11-22 the type was walked outside, "'SIZE' is not declared"), and its own file's private names, as a function's.
      if (v->name.parts.size() > 1)
      {
        locals.writtenIn = v->file;
        scope = semanticScopeFor(v, v->name);
      }
      else if (!member && v->parent && v->parent->kind == NodeKind::NamespaceDecl && v->parent->ownScope)
      {
        // A namespace's variable defined outside it (`i32 a::limit = value();`): finishIndex simplified its name and gave
        // it the namespace for its parent, and what follows its name is looked up there, as in a function defined so
        // (C++20 [basic.lookup.unqual] 13), its declared type too (declContextFor). Until 2026-12-07 its walk had the scope it
        // was written in: `value()` called the global namespace's value, silently, where C++ calls a::value.
        scope = v->parent->ownScope;
      }
      declaredTypes += member;
      walkType(v->type);
      declaredTypes -= member;
      checkTypeNamesNoVariable(v->type, v->token, (v->flags & DF_Typedef) ? "an alias names a type" : nullptr);
      checkArrayBounds(v);
      walkExpr(v->bitfield);
      walkExpr(v->alignment); // (`alignas(T)`: its name resolved, a type's or a constant's, for codegen's alignmentValue)
      if (declaredBeforeInit == v)
      {
        declaredBeforeInit = nullptr;
        declareLocal(v); // (for its initializer: walkLocalDecl declares it again for what follows)
      }
      // `Lock Lock(&x);`: the initializer the parser makes, `Lock(&x)`, shares the type walked above. Walked again, with
      // the local declared, its name would be the local's ([basic.scope.pdecl] 1: the type names what is around); until
      // 2026-11-29 a variable's name read as a type gave the variable's type, so that it came out the same.
      if (v->init && v->init->kind == NodeKind::FunctionalCastExpr && static_cast<FunctionalCastExpr*>(v->init)->type == v->type)
        initTypeWalked = v->type;
      const Ty* initTy = walkExpr(v->init);
      initTypeWalked = nullptr;
      scope = saved;
      locals.writtenIn = savedWrittenIn;
      if (member && v->init && !bodyOf)
        recordFieldNames(v, v->init); // (a default initializer naming another field: `int b = this.a + 1;`)
      if ((impl.accessWarnings || impl.accessErrors) && !probing && !retypingElements && !bodyOf && returnFrames.empty())
        impl.checkAccessIn(v); // (a local, also a lambda's in a member initializer: with the function it is in)
      // Deduce `auto` now that the initializer is typed, and cache it on the declaration.
      // A type past a bound of nesting (`S<5000>::T` with S's member alias naming S<N - 1>'s, 4096
      // levels) is an error saying so, where codegen said only that a type could not be resolved.
      uint64_t tripsBefore = Impl::evaluationTrips;
      std::string savedWhy = std::move(Impl::constWhy());
      Impl::constWhy().clear();
      const Ty* declared = impl.declaredTypeOf(v, activeSubst, 0);
      if (Impl::evaluationTrips != tripsBefore && !probing && !Impl::constWhy().empty() && !v->name.empty())
        impl.reportCheckerError(file, v->token, "the type of " + std::string(impl.symbols.name(v->name.last().symbol)) + ": " + Impl::constWhy());
      Impl::constWhy() = std::move(savedWhy);
      // A retype with no arguments (a plain function's walk again after one per element of a `for
      // constexpr` in its body or a lambda's there) deduces an `auto` local again: the type cached on
      // it is the last element's walk's (a lambda's closure of that element, whose call operator
      // codegen then emitted a second time).
      if (retypingElements && !activeSubst && v->type && Impl::astMentionsAuto(v->type))
        declared = typeOf(v->type);
      if (v->init && declared && declared->isKnown() && !impl.containsAuto(declared) && !probesSharedNodes())
        bindTemplateAddresses(v->init, declared); // `const Expr& (*binary)(const Expr&, const Expr&) = construct<Add>;`
      checkTextVariable(v, declared);
      checkElidedBound(v, declared);
      if (v->init && !v->bracedInit)
        noteZeroNull(v->init, declared); // `Node* a = 0;`
      checkInitialization(v, v->init, initTy, declared);
      bool isDraft = declared && declared->kind == TyKind::Class && declared->decl && (declared->decl->attributes & ATTR_Draft);
      if ((!declared || isDraft || Impl::mentionsUnknown(declared)) && v->type && !probesSharedNodes())
      {
        // A type only the function's locals know (`using Match = Pair<int, int>;` in the body,
        // `Map<Key, int>` with a local class Key): resolved here, where the locals are, and
        // cached for everyone asking later.
        const Ty* local = typeOf(v->type);
        if (local && local->isKnown() && (!declared || !declared->isKnown() || isDraft || !Impl::mentionsUnknown(local)))
        {
          v->cachedType.store(local, std::memory_order_release);
          declared = local;
          deducedLocal = local; // kept with the local by walkLocalDecl, for this walk's uses of it
        }
      }
      // (`NP p;` has no initializer. A template's own walk leaves it to its instances: the name there may
      // be the class's own, which means the instance.)
      bool defaultInitialized = !v->init && !(v->flags & (DF_Extern | DF_Typedef)) && !inGenericTemplate() &&
                                !(v->parent && v->parent->kind == NodeKind::ClassDecl && !(v->flags & DF_Static));
      if ((v->init || defaultInitialized) && !probesSharedNodes() && impl.isUndeducedClassTemplate(declared) &&
          impl.deducesClassArgs(v->type, scope, &locals, activeSubst, 0))
      {
        // `ScopedSetter guard(x, true)`: the class's arguments from a constructor (CTAD);
        // `Array names = {a, b}`: from an aggregate's members; `Duration budget =
        // Milliseconds(5)`: from the initializer's value, one argument.
        Span<Expr*> args;
        bool copyInit = false;
        if (!v->init)
          ;
        else if (v->init->kind == NodeKind::FunctionalCastExpr && static_cast<FunctionalCastExpr*>(v->init)->type == v->type)
          args = static_cast<FunctionalCastExpr*>(v->init)->args; // the parser's `T x(args)`
        else if (v->init->kind == NodeKind::BraceInitExpr)
          args = static_cast<BraceInitExpr*>(v->init)->args;
        else
          copyInit = initTy && initTy->isKnown();
        std::vector<const Ty*> argTypes = copyInit ? std::vector<const Ty*>{argumentType(v->init, initTy, types)} : argTypesOf(args);
        // `T x = ...` and `T x = {...}` copy-initialise: an explicit deduction guide is none for them.
        bool direct = !v->init || (v->init->kind == NodeKind::FunctionalCastExpr && static_cast<FunctionalCastExpr*>(v->init)->type == v->type) || v->bracedInit;
        const Ty* deduced = impl.deduceClassArgs(declared, argTypes, !direct);
        if (!deduced && v->init && v->init->kind == NodeKind::BraceInitExpr)
          deduced = impl.deduceAggregateArgs(declared, argTypes);
        // `Box b = 7;` where only `Box b(7)` deduces: an explicit constructor's guide is none for a copy
        // ([over.match.class.deduct] 3), and an unmarked one's too (rule 5).
        if (!deduced && !direct && !inGenericTemplate() && impl.deduceClassArgs(declared, argTypes, false))
        {
          std::string from;
          for (const Ty* a : argTypes)
            from += (from.empty() ? "" : ", ") + types.toString(a, &symbols);
          std::string name = types.toString(declared, &symbols);
          if (Scope* cs = impl.classScopeOf(declared); cs && cs->owner && cs->owner->kind == NodeKind::ClassDecl)
            if (const QualifiedName& n = static_cast<ClassDecl*>(cs->owner)->name; !n.empty() && n.last().symbol != UINT32_MAX)
              name = std::string(symbols.name(n.last().symbol)); // (Box, not Box<T>)
          reportHere(v->token, "the arguments of " + name + " are deduced from (" + from + ") only by a constructor that " +
                                   (explicitByDefaultOn() ? "converts only when marked implicit (design.md \"Explicit by default\")"
                                                          : "is explicit ([over.match.class.deduct] 3)") +
                                   ", which a copy-initialisation does not take: a direct-initialisation does, " + name + " " +
                                   (v->name.empty() || v->name.last().symbol == UINT32_MAX ? std::string("x") : std::string(symbols.name(v->name.last().symbol))) + "(...)");
        }
        // No guide at all (`W b(2.5);` where W's requires clause refuses a double, or no constructor
        // takes the arguments): an error here, as clang's "no viable constructor or deduction guide",
        // never codegen's local of unknown type.
        else if (!deduced && !inGenericTemplate() &&
                 std::all_of(argTypes.begin(), argTypes.end(), [&](const Ty* a) { return a && a->isKnown() && !types.isDependent(a) && !Impl::mentionsUnknown(a); }))
        {
          std::string from;
          for (const Ty* a : argTypes)
            from += (from.empty() ? "" : ", ") + types.toString(a, &symbols);
          std::string name = types.toString(declared, &symbols);
          if (Scope* cs = impl.classScopeOf(declared); cs && cs->owner && cs->owner->kind == NodeKind::ClassDecl)
            if (const QualifiedName& n = static_cast<ClassDecl*>(cs->owner)->name; !n.empty() && n.last().symbol != UINT32_MAX)
              name = std::string(symbols.name(n.last().symbol));
          reportHere(v->token, "no constructor or deduction guide of " + name + " deduces its arguments from (" + from + ")");
        }
        // `constexpr Array names = {...}` is const, and `const Box b{1};` is a const Box<int> as
        // `const Box<int>` is: the declaration's qualifiers stay (until 2026-11-06 a const one
        // was dropped, so b.get() called the non-const get() and `b.v = 5` compiled).
        if (deduced && ((v->flags & DF_Constexpr) || declared->isConst || declared->isVolatile))
          deduced = types.qualified(deduced, (v->flags & DF_Constexpr) || declared->isConst, declared->isVolatile);
        if (deduced)
        {
          v->cachedType.store(deduced, std::memory_order_release);
          if (v->init && v->init->kind == NodeKind::FunctionalCastExpr)
            record(v->init, deduced);
          declared = deduced;
          deducedLocal = deduced; // the uses in this walk (a template instance's body asks under its substitution)
        }
      }
      // `ActionData::RemoteViewSurfaceData params;` of a class without a default constructor (its other constructors
      // dropped the implicit one, [class.default.ctor] 1): the checker's error, as `new T` is; codegen said it "does not
      // support default construction" (kovarex, 2026-11-17). A static member in its class is only declared there.
      if (defaultInitialized && declared && !(v->parent && v->parent->kind == NodeKind::ClassDecl) && !probesSharedNodes())
      {
        const Ty* element = declared;
        while (element->kind == TyKind::Array && element->inner)
          element = element->inner; // `NoDefault all[4];`
        checkDefaultConstruction(element, v->token);
      }
      if (impl.containsAuto(declared))
      {
        // From the type this walk gave the initializer, not the one on its (shared) node.
        Expr* initExpr = v->init; // (whose value category an `auto&&` takes)
        // `auto& r(x);`, `const auto& c(x);`, `auto&& f(x);`, `decltype(auto) d(x);`: the parser's `T x(args)` deduces from
        // its one argument ([dcl.type.auto.deduct] 2.2: E is the expression in the parentheses). Until 2026-12-02 only
        // `auto x(e)` deduced, its initializer typed as the cast `auto(e)`; the others were codegen's local of unknown type.
        if (!v->bracedInit && v->init && v->init->kind == NodeKind::FunctionalCastExpr && !static_cast<FunctionalCastExpr*>(v->init)->braced &&
            static_cast<FunctionalCastExpr*>(v->init)->type == v->type && static_cast<FunctionalCastExpr*>(v->init)->args.size() == 1)
          if (Expr* only = static_cast<FunctionalCastExpr*>(v->init)->args[0]; only && only->ty)
          {
            initTy = only->ty;
            initExpr = only;
          }
        if (declared == types.decltypeAutoType())
          initTy = decltypeOf(initExpr, initTy); // `decltype(auto) r = (x);` is a reference
        if (v->bracedInit && v->init && v->init->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(v->init)->args.size() == 1)
          if (Expr* only = static_cast<BraceInitExpr*>(v->init)->args[0]; only && only->ty)
          {
            initTy = only->ty; // `auto x{e}`, the init-capture `[callback{::move(callback)}]`: e's type
            initExpr = only;
          }
        if (!v->bracedInit && v->init && v->init->kind == NodeKind::BraceInitExpr && declared != types.decltypeAutoType())
          if (const Ty* list = impl.initializerListOfElements(static_cast<BraceInitExpr*>(v->init)))
            initTy = list; // `const auto entityNames = {"pipe", "storage-tank"};` is an InitializerList<const char*>
        const Ty* deduced = v->init && initTy ? impl.deduceVariable(v, declared, initTy, initExpr) : types.unknown();
        if (deduced->isKnown() && (v->flags & DF_Constexpr) && !deduced->isReference())
          deduced = types.qualified(deduced, true, false); // `constexpr auto limit = 5;` is a const int
        if (deduced->isKnown())
        {
          deducedLocal = deduced; // kept with the local by walkLocalDecl, per walk
          if (!probesSharedNodes())
            v->cachedType.store(deduced, std::memory_order_release);
        }
        else if ((activeSubst && !activeSubst->empty()) || !d->file || d->file->index == stats.fileIndex)
          ++stats.unknownAuto; // once, by its own file's walk (or its instance's): a global walked for another file's statistics may come before or not
      }
      // A constexpr variable is a context that needs its constant: checked where its type is
      // known, as a static_assert is (not in a template's own walk: its instances are).
      if ((v->flags & DF_Constexpr) && v->init && !(v->flags & DF_Typedef) && undecidedBranches == 0 && !inGenericTemplate() &&
          !retypingElements && !probing)
      {
        const Ty* type = deducedLocal ? deducedLocal : declared;
        impl.checkConstexprVariable(v, type, ctx(), activeSubst && !plainElementWalks ? bodyOf : nullptr, file);
      }
      checkAbstractObject(v, deducedLocal ? deducedLocal : declared);
      break;
    }
    case NodeKind::ParamDecl: walkParam(static_cast<ParamDecl*>(d)); break;
    case NodeKind::UsingAliasDecl:
    {
      Type* aliased = static_cast<UsingAliasDecl*>(d)->type;
      checkNotLibrary(aliased, d->token);
      walkType(aliased);
      if (aliased && !(d->flags & DF_Implicit)) // (super's, the base's: its own error)
        checkTypeNamesNoVariable(aliased, aliased->token, "an alias names a type");
      break;
    }
    case NodeKind::UsingNameDecl:
    {
      auto* u = static_cast<UsingNameDecl*>(d);
      Lookup l = impl.lookupQualified(u->name, scope, &locals, 0);
      if (l.found == Found::No)
      {
        ++stats.typesUnresolved;
        countUnresolved(u->name, u->token);
        // A name its namespace does not declare (`using std::tan;` where the library has no tan, `using nowhere::thing;`)
        // is an error where it is written, as in C++ ([namespace.udecl] 1): until 2026-12-13 nothing was said, and a call
        // of the name went to whatever else of it was visible. Eigen's numext::tan, `using std::tan; return tan(x);`,
        // called itself until the stack ran out (exit 139), where C++ runs std::tan. A class's member (`using Base::f;`)
        // is left to the member lookup, and an instance's walk to its template's own, which said it.
        if (!u->isEnum && !u->isPack && u->name.parts.size() > 1 && !u->name.typeQualifier && !activeSubst)
        {
          QualifiedName qualifier = u->name;
          qualifier.parts.count -= 1;
          Lookup q = lookupHere(qualifier);
          if (q.found == Found::No || (q.decl && q.decl->kind == NodeKind::NamespaceDecl && !q.ambiguousWith))
            reportUndeclared(u->name, u->token, nullptr, false);
        }
      }
      else
        ++stats.typesResolved;
      break;
    }
    case NodeKind::UsingDirectiveDecl:
    {
      auto* u = static_cast<UsingDirectiveDecl*>(d);
      checkNotLibrary(u->name, u->token);
      Lookup l = impl.lookupQualified(u->name, scope, &locals, 0);
      if (l.found == Found::No)
      {
        ++stats.typesUnresolved;
        countUnresolved(u->name, u->token);
      }
      else
        ++stats.typesResolved;
      break;
    }
    case NodeKind::StaticAssertDecl:
    {
      auto* s = static_cast<StaticAssertDecl*>(d);
      walkExpr(s->cond);
      // Checked where its condition is known: not in a template's own walk (its instances
      // are), nor in a branch of an instance's `if constexpr` left undecided (it may be the
      // discarded one).
      if (undecidedBranches == 0 && !inGenericTemplate() && !replacedBySpecialization(s) && !retypingElements)
      {
        std::string instance = instanceDescription();
        if (!instance.empty() && requestFile)
          instance += ", asked for at " + Impl::locationOf(requestFile, requestToken);
        // In an instance's function, it counts if the program uses the function (C++ does not
        // instantiate the members, or the calls in the branches, nobody uses).
        impl.checkStaticAssert(s, ctx(), instance, activeSubst && !plainElementWalks ? bodyOf : nullptr);
      }
      break;
    }
    case NodeKind::FriendDecl: walkType(static_cast<FriendDecl*>(d)->type); break;
    default: break;
  }
  locals.pop(mark);
}

// The checks of a variable's initializer init (v's own, or a copy of a class template's default member initializer an instance
// uses: GlobalScope::instanceInitializer), of type initTy, against the type it initializes, declared: a closure's conversions, a
// class copy-initializing a scalar, an explicit or ambiguous conversion, a brace list's (a Text constructor's elements, an
// explicit constructor's, an aggregate's, an array's in parentheses, narrowing) and a reference's (to a const object, a
// temporary).
auto GlobalScope::Impl::Walker::checkInitialization(VariableDecl* v, Expr* init, const Ty* initTy, const Ty* declared) -> void
{
  if (init && declared && !impl.containsAuto(declared))
    checkClosureTo(init, declared, v->token); // `Function<void()> f = [&] { ... text ... };`
  if (init && declared && !impl.containsAuto(declared))
  {
    checkClosureConversion(init, declared, init->token); // `decltype(l1) f = l2;`, `const decltype(l1)& r = l2;`
    if (init->kind == NodeKind::BraceInitExpr)
      checkAggregateClosures(static_cast<BraceInitExpr*>(init), declared); // `Holder h{l2};`
  }
  // `int count = item;`, `Item* raw = item;`: a class copy-initializing a scalar (not `T x(args)` or a brace list,
  // which take explicit conversion operators too).
  if (init && declared && !impl.containsAuto(declared) && !v->bracedInit && init->kind != NodeKind::BraceInitExpr &&
      !(init->kind == NodeKind::FunctionalCastExpr && static_cast<FunctionalCastExpr*>(init)->type == v->type))
  {
    checkClassToScalar(argumentType(init, initTy, types), declared, init->token, false, init);
    checkExplicitCopy(argumentType(init, initTy, types), declared, init->token, init); // `Strict s = 5;` (an lvalue as one: `B&& x = a;` takes `implicit B(A&)`)
  }
  // `Problem p{4, "bad ", point};`, `Problem p = {4, "bad ", point};`: the list's elements for a Text constructor (design.md 14).
  if (init && declared && !impl.containsAuto(declared) && init->kind == NodeKind::BraceInitExpr &&
      static_cast<BraceInitExpr*>(init)->designators.empty() && !static_cast<BraceInitExpr*>(init)->text)
    packListText(static_cast<BraceInitExpr*>(init)->args, declared, init->token);
  if (init && declared && !impl.containsAuto(declared) && !v->bracedInit && init->kind == NodeKind::BraceInitExpr)
    checkExplicitListCopy(static_cast<BraceInitExpr*>(init), declared); // `Strict s = {5};`
  if (init && declared && !impl.containsAuto(declared) && v->bracedInit && init->kind == NodeKind::BraceInitExpr)
    checkAggregateList(declared, static_cast<BraceInitExpr*>(init)); // `Target t{source};`, `P p{.name = "a"};`
  if (init && declared && declared->kind == TyKind::Array && init->kind == NodeKind::FunctionalCastExpr && !static_cast<FunctionalCastExpr*>(init)->braced)
    checkParenthesizedArray(static_cast<FunctionalCastExpr*>(init)->args, declared, init->token); // `int a[3](1, 2)` (C++20)
  // `int x{1.5};`, `char c = {300};`, `int a[2] = {1, 2.5};`: a brace list narrowing an element.
  if (init && declared && !impl.containsAuto(declared) && init->kind == NodeKind::BraceInitExpr &&
      static_cast<BraceInitExpr*>(init)->designators.empty() && !static_cast<BraceInitExpr*>(init)->text)
    checkListNarrowing(static_cast<BraceInitExpr*>(init)->args, declared);
  // `int& r = c;` with `const int c`, `int& e{c};`: a non-const reference given a const object.
  if (init && declared && declared->isReference() && !impl.containsAuto(declared) && !v->name.empty())
  {
    Expr* bound = init;
    const Ty* boundTy = initTy;
    if (v->bracedInit && bound->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(bound)->args.size() == 1)
    {
      bound = static_cast<BraceInitExpr*>(bound)->args[0];
      boundTy = bound ? bound->ty : nullptr;
    }
    if (bound && bound->kind != NodeKind::BraceInitExpr && boundTy)
    {
      checkConstDropped(bound->token, std::string(symbols.name(v->name.last().symbol)), declared, argumentType(bound, boundTy, types));
      checkTemporaryBound(bound->token, std::string(symbols.name(v->name.last().symbol)), declared, argumentType(bound, boundTy, types)); // `int& r = value();`
    }
  }
}

auto GlobalScope::Impl::Walker::declareLocal(Decl* d) -> void
{
  switch (d->kind)
  {
    case NodeKind::VariableDecl:
    {
      auto* v = static_cast<VariableDecl*>(d);
      if ((v->flags & DF_Extern) && v->name.parts.size() == 1)
      {
        // `extern int x;` in a block: the namespace's x, whatever hides it here ([basic.link] 7),
        // no variable of its own (until 2026-11-06 it was one, a local reading 0).
        uint32_t symbol = v->name.parts[0].symbol;
        Lookup l = impl.lookupUnqualified(symbol, scope, nullptr, 0);
        if (l.found == Found::No || !l.decl || l.decl->kind != NodeKind::VariableDecl)
          reportCheck(v->token, "extern " + std::string(impl.symbols.name(symbol)) + " in a block: no namespace declares a variable of the name");
        else
        {
          checkDeclaredOnce(l.decl, symbol, v->token); // (beside another extern of the variable: one entity)
          locals.push(symbol, l.decl);
          locals.items.back().token = v->token;
        }
        // (`extern int x = 5;` in a block, which C++ refuses: until 2026-12-05 its initializer was dropped silently)
        if (v->init)
          reportCheck(v->token, "extern " + std::string(impl.symbols.name(symbol)) +
                                  " in a block declares the namespace's variable and cannot initialize it: define it at namespace scope");
        break;
      }
      if (v->name.parts.size() == 1)
      {
        checkDeclaredOnce(v, v->name.parts[0].symbol, v->token);
        locals.push(v->name.parts[0].symbol, v);
      }
      for (Expr* b : v->structuredBindings)
      {
        // A tuple-like binding names its hidden variable (tupleBindings), any other the object.
        Decl* own = static_cast<NameExpr*>(b)->resolved;
        bool tuple = own && own->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(own)->tupleBinding;
        uint32_t symbol = static_cast<NameExpr*>(b)->name.parts[0].symbol;
        checkDeclaredOnce(tuple ? own : v, symbol, b->token, true);
        locals.push(symbol, tuple ? own : v);
        if (tuple)
          locals.items.back().type = own->cachedType.load(std::memory_order_acquire); // as its walk deduced it
      }
      break;
    }
    case NodeKind::ClassDecl:
    {
      auto* c = static_cast<ClassDecl*>(d);
      if (c->name.parts.size() == 1)
      {
        checkDeclaredOnce(c, c->name.parts[0].symbol, c->token);
        locals.push(c->name.parts[0].symbol, c);
      }
      break;
    }
    case NodeKind::EnumDecl:
    {
      auto* e = static_cast<EnumDecl*>(d);
      if (e->name.parts.size() == 1)
      {
        checkDeclaredOnce(e, e->name.parts[0].symbol, e->token);
        locals.push(e->name.parts[0].symbol, e);
      }
      for (Decl* en : e->isClass ? Span<Decl*>{} : e->enumerators) // a scoped enum's stay in it
        if (en->kind == NodeKind::EnumeratorDecl)
        {
          checkDeclaredOnce(en, static_cast<EnumeratorDecl*>(en)->name, en->token);
          locals.push(static_cast<EnumeratorDecl*>(en)->name, en);
        }
      break;
    }
    case NodeKind::UsingAliasDecl:
      if (d->whenKnown != 0) // (a false `when`'s is not checked: design.md 19)
        checkNotLibrary(static_cast<UsingAliasDecl*>(d)->type, d->token);
      checkDeclaredOnce(d, static_cast<UsingAliasDecl*>(d)->name, d->token);
      locals.push(static_cast<UsingAliasDecl*>(d)->name, d);
      break;
    case NodeKind::UsingDirectiveDecl: // `using namespace Helpers;`
      checkNotLibrary(static_cast<UsingDirectiveDecl*>(d)->name, d->token);
      locals.push(LocalStack::usingDirective, d);
      break;
    case NodeKind::UsingNameDecl:
    {
      // `using Graphics::Architecture;` in a block: the name it brings in, for the block.
      auto* u = static_cast<UsingNameDecl*>(d);
      if (u->isEnum)
      {
        impl.pushLocalUsingEnum(u, scope, locals); // `using enum UndoActionDescription::Type;`: its enumerators
        break;
      }
      if (u->name.empty())
        break;
      if (Decl* target = impl.localUsingTarget(u, scope, &locals))
        locals.push(u->name.last().symbol, target);
      else
        locals.push(u->name.last().symbol, u); // functions: the overload set it names, through the using-declaration (lookupUnqualified)
      break;
    }
    case NodeKind::FunctionDecl:
    {
      auto* f = static_cast<FunctionDecl*>(d);
      if (f->name.parts.size() == 1 && f->name.parts[0].special == 0)
      {
        checkDeclaredOnce(f, f->name.parts[0].symbol, f->token);
        locals.push(f->name.parts[0].symbol, f);
      }
      break;
    }
    default: break;
  }
}

auto GlobalScope::Impl::Walker::checkDeclaredOnce(Decl* d, uint32_t symbol, uint32_t token, bool binding) -> void
{
  // (not where no scope is known, nor in a walk that repeats one: code generation's retyping of an instance's copy)
  if (scopeLocals == SIZE_MAX || symbol >= LocalStack::hiddenObject || !d || probing || retypingElements ||
      keepConstexprBranches || !file || file->isImported)
    return;
  // A `when` declaration whose condition this walk found false, or did not decide (a template's own walk of a condition on
  // its parameters), is not there to clash (design.md 19).
  auto exists = [](const Decl* x) { return !x->when || x->whenKnown == 1; };
  if (!exists(d))
    return;
  auto namesType = [](const Decl* x) { return x->kind == NodeKind::ClassDecl || x->kind == NodeKind::EnumDecl; };
  auto defines = [](const Decl* x)
  {
    return x->kind == NodeKind::ClassDecl ? static_cast<const ClassDecl*>(x)->isDefinition
                                          : static_cast<const EnumDecl*>(x)->isDefinition;
  };
  auto alias = [](const Decl* x)
  {
    return x->kind == NodeKind::UsingAliasDecl || (x->kind == NodeKind::VariableDecl && (x->flags & DF_Typedef));
  };
  auto value = [&](const Decl* x)
  {
    return x->kind == NodeKind::ParamDecl || x->kind == NodeKind::EnumeratorDecl || x->kind == NodeKind::FunctionDecl ||
           (x->kind == NodeKind::VariableDecl && !alias(x));
  };
  // The type an alias names, as this walk has it; null where it cannot tell (a template's own walk, a dependent type).
  auto typeNamed = [&](Decl* x) -> const Ty*
  {
    Type* t = x->kind == NodeKind::UsingAliasDecl ? static_cast<UsingAliasDecl*>(x)->type : static_cast<VariableDecl*>(x)->type;
    const Ty* ty = t ? typeOf(t) : nullptr;
    return ty && ty->isKnown() && !Impl::mentionsUnknown(ty) ? ty : nullptr;
  };
  for (size_t i = scopeLocals; i < locals.items.size(); ++i)
  {
    Decl* other = locals.items[i].decl;
    if (locals.items[i].symbol != symbol || !other || (other == d && !binding) || !exists(other))
      continue;
    // Not one overload set (local functions, which are errors of their own), nor a class or an enumeration beside a value,
    // which hides it ([basic.scope.scope] 4.2, C's `struct stat` beside stat).
    if ((other->kind == NodeKind::FunctionDecl && d->kind == NodeKind::FunctionDecl) || (namesType(other) && value(d)) ||
        (value(other) && namesType(d)))
      continue;
    // A class or an enumeration declared ahead (`struct Support;`) and defined later, or declared again, is one; two
    // definitions clash.
    if (namesType(other) && namesType(d) && other->kind == d->kind && !(defines(other) && defines(d)))
      continue;
    // Two names of one type: `using T = i32;` twice, `struct S {};` beside `using S = S;` (a walk that cannot tell the
    // type leaves them to the instances' walks).
    if (alias(other) && alias(d))
    {
      const Ty* a = typeNamed(other);
      const Ty* b = typeNamed(d);
      if (!a || !b || a == b)
        continue;
    }
    else if ((alias(other) && namesType(d)) || (namesType(other) && alias(d)))
    {
      const Ty* ty = typeNamed(alias(other) ? other : d);
      const Decl* named = alias(other) ? d : other;
      if (!ty || ((ty->kind == TyKind::Class || ty->kind == TyKind::Enum) && ty->decl == named && !ty->isConst && !ty->isVolatile))
        continue;
    }
    // A lambda's copy of a variable it captures, which the walk lists among its own: the variable is the scope's around.
    bool copy = false;
    for (size_t k = 0; k < scopeLocals && !copy; ++k)
      copy = locals.items[k].decl == other;
    if (copy)
      continue;
    std::string name(symbols.name(symbol));
    // `_` declares a binding or an init-capture of its own each time, as a local (design.md 7.7, C++26's
    // name-independent declarations); two parameters of the name clash, as in C++.
    if (name == "_" && d->kind != NodeKind::ParamDecl && other->kind != NodeKind::ParamDecl)
      return;
    bool declaredHere = locals.items[i].token != UINT32_MAX; // (a block's `extern` declaration of other)
    std::string first =
      Impl::placeFrom(file, declaredHere ? file : other->file, declaredHere ? locals.items[i].token : other->token);
    bool inBody = blockLocals != SIZE_MAX && scopeLocals <= blockLocals; // (d in a block of the scope, not in its parentheses)
    std::string twice = "'" + name + "' is declared twice ";
    if (d->when && other->when)
      impl.reportCheckerError(file, token, twice + whenWhere() + ": both `when` conditions hold");
    else if (inBody && i >= blockLocals)
      impl.reportCheckerError(file, token, twice + "in this block (first at " + first + ")");
    else if (inBody && scopeOwner)
      impl.reportCheckerError(file, token, twice + "in one scope (first at " + first + "): a body's outermost block is in the scope of " +
                                             scopeOwner);
    else
      impl.reportCheckerError(file, token, twice + "in one scope (first at " + first + ")");
    return;
  }
}

auto GlobalScope::Impl::Walker::tupleBindings(VariableDecl* v, const Ty* object) -> void
{
  if (v->structuredBindings.empty() || probesSharedNodes())
    return;
  // The hidden variables an earlier walk of these same nodes made are walked again, not made anew:
  // a retype in place (GlobalScope::retypeFor, per element of a pack expansion or a `for constexpr`)
  // walks the body the code generator is emitting, which declared them and names them. (Until
  // 2026-11-07 it made new ones, and the uses after `T(args...)` named variables of no function.) A
  // copy's nodes have none (InstanceCopier).
  std::vector<VariableDecl*> earlier(v->structuredBindings.size(), nullptr);
  for (size_t i = 0; i < v->structuredBindings.size(); ++i)
  {
    auto* b = static_cast<NameExpr*>(v->structuredBindings[i]);
    if (b->resolved && b->resolved->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(b->resolved)->tupleBinding)
      earlier[i] = static_cast<VariableDecl*>(b->resolved);
    b->resolved = nullptr; // (named again below, unless the object binds member by member here)
  }
  const Ty* e = object ? types.unqualified(types.stripRef(object)) : nullptr;
  if (!e || e->kind != TyKind::Class || !e->isKnown() || types.isDependent(e) || Impl::mentionsUnknown(e))
    return;
  std::optional<int64_t> size;
  if (!impl.tupleSizeOf(e, size, 0))
    return;
  size_t n = v->structuredBindings.size();
  if (!size || *size != int64_t(n))
  {
    if (!inGenericTemplate())
      impl.reportCheckerError(v->file, v->token,
                              !size ? "a structured binding of " + types.toString(e, &impl.symbols) + ", whose TupleSize<>::value is no constant"
                                    : std::to_string(n) + " names bound to " + types.toString(e, &impl.symbols) + ", whose TupleSize<>::value is " +
                                          std::to_string(*size));
    return;
  }
  if (n > impl.indexTokens.size())
    return;
  bool member = impl.hasMemberGet(e, 0);
  Arena& arena = impl.instanceArena();
  size_t mark = locals.mark();
  locals.items.push_back({LocalStack::hiddenObject, UINT32_MAX, v, object}); // the object as the calls name it (resolveName)
  for (size_t i = 0; i < n; ++i)
  {
    auto* b = static_cast<NameExpr*>(v->structuredBindings[i]);
    if (VariableDecl* again = earlier[i]; again && again->init && again->init->kind == NodeKind::CallExpr &&
        (static_cast<CallExpr*>(again->init)->callee->kind == NodeKind::MemberExpr) == member)
    {
      deducedLocal = nullptr;
      walkDecl(again);
      deducedLocal = nullptr;
      b->resolved = again;
      continue;
    }
    auto* hidden = arena.make<NameExpr>();
    hidden->kind = NodeKind::NameExpr;
    hidden->token = b->token;
    hidden->resolved = v; // no name: the hidden object itself (resolveName)
    auto* index = arena.make<LiteralExpr>();
    index->kind = NodeKind::LiteralExpr;
    index->token = uint32_t(i);
    index->literalKind = TokenKind::Number;
    index->keyword = Kw{};
    index->file = &impl.indexFile;
    Node* indexArg = index;
    NamePart part{};
    part.symbol = impl.symGet;
    part.templateArgs = Span<Node*>{arena.array(&indexArg, 1), 1};
    part.hasTemplateArgs = true;
    auto* call = arena.make<CallExpr>();
    call->kind = NodeKind::CallExpr;
    call->token = b->token;
    if (member)
    {
      auto* m = arena.make<MemberExpr>();
      m->kind = NodeKind::MemberExpr;
      m->token = b->token;
      m->base = hidden;
      m->member.parts = Span<NamePart>{arena.array(&part, 1), 1};
      m->op = P::Dot;
      call->callee = m;
    }
    else
    {
      // `::get<i>(object)`: the library's get and those argument-dependent lookup finds, never
      // a member or a local named get.
      auto* callee = arena.make<NameExpr>();
      callee->kind = NodeKind::NameExpr;
      callee->token = b->token;
      callee->name.parts = Span<NamePart>{arena.array(&part, 1), 1};
      callee->name.global = true;
      Expr* argument = hidden;
      call->callee = callee;
      call->args = Span<Expr*>{arena.array(&argument, 1), 1};
    }
    auto* deduced = arena.make<AutoType>();
    deduced->kind = NodeKind::AutoType;
    deduced->token = b->token;
    auto* reference = arena.make<RRefType>();
    reference->kind = NodeKind::RRefType;
    reference->token = b->token;
    reference->referenced = deduced;
    auto* var = arena.make<VariableDecl>();
    var->kind = NodeKind::VariableDecl;
    var->token = b->token;
    var->endToken = v->endToken;
    var->file = v->file;
    var->parent = v->parent;
    var->type = reference;
    var->name = b->name;
    var->init = call;
    var->tupleBinding = true;
    deducedLocal = nullptr;
    walkDecl(var);
    deducedLocal = nullptr;
    b->resolved = var;
  }
  locals.pop(mark);
}

auto GlobalScope::Impl::Walker::conditionText(Decl* d) -> std::string
{
  const ParsedFile* f = d->file ? d->file : file;
  if (!d->when || !f || !f->tokens)
    return "its condition";
  uint32_t first = UINT32_MAX;
  forEachNode(d->when, [&](Node* n) { first = std::min(first, n->token); });
  const std::vector<Token>& tokens = *f->tokens;
  uint32_t end = first;
  for (int depth = 0; end < tokens.size(); ++end)
    if (tokens[end].is(P::LParen))
      ++depth;
    else if (tokens[end].is(P::RParen) && depth-- == 0)
      break;
  if (first >= end || end >= tokens.size())
    return "its condition";
  return std::string(f->text.substr(tokens[first].offset, tokens[end - 1].offset + tokens[end - 1].length - tokens[first].offset));
}

auto GlobalScope::Impl::Walker::whenWhere() -> std::string
{
  std::string where = "here";
  if (activeSubst && bodyOf && !bodyOf->name.empty())
  {
    where = "in this instance (" + std::string(symbols.name(bodyOf->name.last().symbol)) + "<";
    for (size_t k = 0; k < activeSubst->pairs.size(); ++k)
      where += (k ? ", " : "") + types.toString(activeSubst->pairs[k].type, &symbols);
    where += ">)";
  }
  return where;
}

auto GlobalScope::Impl::Walker::whenUse(uint32_t symbol, uint32_t token, Decl* found, bool& undecided) -> Decl*
{
  undecided = false;
  size_t at = locals.items.size();
  while (at > 0 && locals.items[at - 1].decl != found)
    --at;
  if (at == 0)
    return found;
  size_t start = 0;
  for (size_t s : blockStarts)
    if (s < at)
      start = s;
  std::vector<Decl*> candidates, existing;
  std::string conditions;
  for (size_t i = start; i < locals.items.size(); ++i)
    if (Decl* c = locals.items[i].decl;
        locals.items[i].symbol == symbol && c && std::find(candidates.begin(), candidates.end(), c) == candidates.end())
    {
      candidates.push_back(c);
      if (!c->when || c->whenKnown == 1)
        existing.push_back(c);
      else if (c->whenKnown < 0)
        undecided = true;
      if (c->when)
        conditions += (conditions.empty() ? "" : ", ") + conditionText(c);
    }
  if (undecided)
    return candidates.size() == 1 ? found : nullptr; // (a lone one typed as itself; of several, the instances tell)
  if (!existing.empty())
    return existing[0];
  if (file && !file->isImported && !probing)
  {
    std::string name(symbols.name(symbol));
    std::string message = candidates.size() == 1 ? "'" + name + "' exists only when " + conditions + " holds: use it inside `if constexpr (" +
                                                       conditions + ")` or a `when` on it"
                                                 : "'" + name + "' does not exist here: none of its `when` conditions holds (" + conditions + ")";
    if (activeSubst)
      reportInInstance(token, message);
    else
      impl.reportCheckerError(file, token, message);
  }
  return nullptr;
}

auto GlobalScope::Impl::Walker::whenLookup(Lookup& l, NameExpr* n) -> bool
{
  if (l.found == Found::Member && activeSubst && l.decl && l.decl->kind == NodeKind::VariableDecl && l.decl->when && l.decl->whenKnown < 0 &&
      l.overloads && l.overloads->size() > 1 && n->name.parts.size() == 1)
    return whenMemberLookup(l, n);
  if (l.found != Found::Local || !l.decl || !l.decl->when || n->name.parts.size() != 1)
    return true;
  bool undecided = false;
  Decl* named = whenUse(n->name.parts[0].symbol, n->token, l.decl, undecided);
  if (!named)
    return false;
  l.decl = named;
  n->resolved = named;
  return true;
}

auto GlobalScope::Impl::Walker::whenMemberLookup(Lookup& l, NameExpr* n) -> bool
{
  Decl* c = l.decl->parent;
  if (!c || c->kind != NodeKind::ClassDecl || l.foundIn != c->ownScope)
    return true;
  for (Decl* p : Impl::effectiveParams(c))
    if (!activeSubst->find(p))
      return true;
  int holding = 0;
  bool undecided = false;
  Decl* chosen = impl.whenMemberOf(l.decl, *activeSubst, holding, undecided);
  if (undecided)
    return true;
  if (chosen)
  {
    l.decl = chosen;
    l.overloads = nullptr;
    n->resolved = chosen;
    return true;
  }
  reportInInstance(n->token, "'" + std::string(symbols.name(n->name.parts[0].symbol)) + "' " +
                               (holding == 0 ? std::string("does not exist in this instance: none of its `when` conditions holds there")
                                             : "is declared twice in this instance: the `when` conditions of " + std::to_string(holding) +
                                                 " of its declarations hold there") +
                               " (design.md 19)");
  return false;
}

auto GlobalScope::Impl::Walker::configCondition(Node* n, int depth) -> bool
{
  if (!n || depth > 32)
    return false;
  switch (n->kind)
  {
    case NodeKind::LiteralExpr: return true;
    case NodeKind::ParenExpr: return configCondition(static_cast<ParenExpr*>(n)->inner, depth + 1);
    case NodeKind::UnaryExpr: return configCondition(static_cast<UnaryExpr*>(n)->operand, depth + 1);
    case NodeKind::BinaryExpr:
      return configCondition(static_cast<BinaryExpr*>(n)->lhs, depth + 1) && configCondition(static_cast<BinaryExpr*>(n)->rhs, depth + 1);
    case NodeKind::NameExpr:
    {
      Decl* d = static_cast<NameExpr*>(n)->resolved;
      if (d && d->kind == NodeKind::EnumeratorDecl)
      {
        // `config::platform == Platform::Linux`: an enumerator of an enumeration no template
        // declares, the same in every instance (Util::sleep_for's Windows branch named Sleep, which
        // the template's own walk checked on Linux: templates/discarded_config_branch_in_template).
        for (Decl* p = d->parent; p; p = p->parent)
          if (p->isTemplate || !p->templateParams.empty())
            return false;
        return true;
      }
      if (!d || d->kind != NodeKind::VariableDecl)
        return false;
      Decl* top = d->parent;
      while (top && top->parent)
        top = top->parent;
      return top && top->kind == NodeKind::NamespaceDecl && static_cast<NamespaceDecl*>(top)->name != UINT32_MAX &&
             symbols.name(static_cast<NamespaceDecl*>(top)->name) == "config";
    }
    default: return false;
  }
}

auto GlobalScope::Impl::Walker::whenHolds(Decl* d) -> bool
{
  if (!d->when)
    return true;
  if (keepConstexprBranches && d->whenKnown >= 0)
    return d->whenKnown != 0;
  walkExpr(d->when);
  if (!activeSubst && (impl.converting || (inGenericTemplate() && !configCondition(d->when))))
    return true; // (a template's own walk decides only a condition of config constants and literals)
  std::optional<bool> known = impl.constCondition(d->when, ctx(), 0);
  if (!known)
  {
    impl.reportCheckerError(file, d->when->token, "a when condition is a constant expression, as if constexpr's (design.md 19)");
    return true;
  }
  d->whenKnown = int8_t(*known ? 1 : 0);
  if (!retypingElements && !probing)
    d->whenSeen = uint8_t((elementWalks ? d->whenSeen : 0) | (*known ? 1 : 2));
  // Several `when`s may declare one name, as an #ifdef/#else pair (`when (c) A t; when (!c) B
  // t;`); two that exist at once are a clash (checkDeclaredOnce, where it is declared).
  return *known;
}

auto GlobalScope::Impl::Walker::walkLocalDecl(Decl* d) -> void
{
  if (!whenHolds(d))
  {
    // Declared all the same, absent (whenKnown 0): a use of its name finds it, never a name of an
    // outer scope or of the library, and is an error unless it is discarded code (whenUse).
    walkWhenCondition(d);
    declareLocal(d);
    return;
  }
  // Classes are in scope in their own bodies. A variable whose type is written is in scope
  // in its own initializer, as C++ declares it before that (`Function<void(int)> visit =
  // [&](int n) { visit(n - 1); };`); an `auto` one is not, its type comes from there. Not in its
  // type, which names what is around ([basic.scope.pdecl] 1: `Ptr Ptr = &x;`, `FScopeLock FScopeLock(&Lock);`;
  // until 2026-11-22 "'Ptr' is a variable, not a type", Unreal's ModuleManager and LinearAllocator).
  if (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl)
  {
    declareLocal(d);
    walkDecl(d);
  }
  else
  {
    auto* v = d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d) : nullptr;
    bool early = v && v->type && v->init && v->structuredBindings.empty() && !Impl::astMentionsAuto(v->type);
    Decl* outerBeforeInit = declaredBeforeInit;
    declaredBeforeInit = early ? d : nullptr;
    deducedLocal = nullptr;
    walkDecl(d);
    declaredBeforeInit = outerBeforeInit;
    const Ty* deduced = v ? deducedLocal : nullptr;
    deducedLocal = nullptr;
    if (v && !v->structuredBindings.empty())
      tupleBindings(v, deduced ? deduced : hiddenObjectType(v));
    size_t declaredAt = locals.mark();
    declareLocal(d);
    if (deduced)
      for (size_t i = declaredAt; i < locals.items.size(); ++i)
        if (locals.items[i].decl == d)
          locals.items[i].type = deduced; // `auto x = e;`: the type this walk deduced
  }
}

auto GlobalScope::Impl::Walker::walkStmt(Stmt* s) -> void
{
  size_t uses = functionNameUses.size(); // (as walkDecl's)
  bool outer = walkingTemplateArgument;
  walkingTemplateArgument = false;
  walkStmtUnchecked(s);
  walkingTemplateArgument = outer;
  checkFunctionNamesBound(uses);
}

auto GlobalScope::Impl::Walker::walkStmtUnchecked(Stmt* s) -> void
{
  if (!s)
    return;
  if (retypePath)
  {
    if (s == retypePath->back())
    {
      // The loop: the whole of it.
      const std::vector<Stmt*>* path = retypePath;
      retypePath = nullptr;
      walkStmt(s);
      retypePath = path;
      return;
    }
    // Beside the path, its declarations only (what the loop may name).
    if (s->kind != NodeKind::DeclStmt && s->kind != NodeKind::MacroStmt && std::find(retypePath->begin(), retypePath->end(), s) == retypePath->end())
      return;
  }
  switch (s->kind)
  {
    case NodeKind::BlockStmt:
    {
      size_t mark = locals.mark(), savedBlock = blockLocals, savedScope = scopeLocals;
      if (!static_cast<BlockStmt*>(s)->implicitElse) // (the statements after an if as written: the block around it's)
        blockLocals = mark;
      if (s != scopeBody) // (a body's outermost block: in the scope of its parameters, its condition)
        scopeLocals = mark;
      blockStarts.push_back(mark);
      Span<Stmt*> stmts = static_cast<BlockStmt*>(s)->stmts;
      for (size_t k = 0; k < stmts.size(); ++k)
      {
        walkStmt(stmts[k]);
        if (k + 1 < stmts.size())
          checkMisleadingIndentation(stmts[k], stmts[k + 1]);
      }
      blockStarts.pop_back();
      blockLocals = savedBlock;
      scopeLocals = savedScope;
      locals.pop(mark);
      break;
    }
    case NodeKind::ExprStmt:
    {
      const Expr* outer = unusedValue;
      unusedValue = static_cast<ExprStmt*>(s)->expr;
      walkExpr(static_cast<ExprStmt*>(s)->expr);
      unusedValue = outer;
      checkDiscarded(static_cast<ExprStmt*>(s)->expr);
      break;
    }
    case NodeKind::AssertStmt:
      // Where config::debug is false an assert compiles to nothing (design.md 7): its expression is
      // discarded code, not checked (a `when (config::debug)` member it names, design.md 19).
      if (auto* a = static_cast<AssertStmt*>(s); a->release || a->testKind || impl.debug)
        walkExpr(a->cond);
      checkTestComparison(static_cast<AssertStmt*>(s));
      checkTestStatementName(static_cast<AssertStmt*>(s));
      break;
    case NodeKind::DeclStmt:
      for (Decl* d : static_cast<DeclStmt*>(s)->decls)
        walkLocalDecl(d);
      break;
    case NodeKind::IfStmt:
    {
      auto* i = static_cast<IfStmt*>(s);
      size_t mark = locals.mark();
      NamesScope names(*this, "what the if declares in its parentheses");
      walkStmt(i->init);
      if (i->isConstexpr && keepConstexprBranches && i->constexprKnown >= 0)
      {
        names.body(i->constexprKnown ? i->then : i->else_); // the instance's branch (keepConstexprBranches)
        locals.pop(mark);
        break;
      }
      i->cond = noteThisCondition(i->cond);
      walkNode(i->cond);
      // In an instantiation, and in a function that is no template (`if constexpr (config::debug)`,
      // whose discarded branch names what only the other configuration declares: design.md
      // 7.4, discarded branches); a template's own walk leaves both to its instances, but for a
      // condition of config constants and literals, the same in every instance (a `when` member
      // the discarded branch names: design.md 19).
      if (i->isConstexpr && (activeSubst || (!impl.converting && (!inGenericTemplate() || configCondition(i->cond)))) && i->cond &&
          uint8_t(i->cond->kind) > uint8_t(NodeKind::PackType) && uint8_t(i->cond->kind) >= uint8_t(NodeKind::NameExpr))
        if (std::optional<bool> known = impl.constCondition(static_cast<Expr*>(i->cond), ctx(), 0))
        {
          // if constexpr with a known condition: the discarded branch is not checked (nor are
          // its calls instantiated), as in C++.  Store the result so codegen can read it
          // without re-evaluating (codegen's TypeContext lacks function-body locals).
          i->constexprKnown = int8_t(*known ? 1 : 0);
          if (!retypingElements && !probing)
            i->constexprSeen = uint8_t((elementWalks ? i->constexprSeen : 0) | (*known ? 1 : 2));
          names.body(*known ? i->then : i->else_);
          locals.pop(mark);
          break;
        }
      bool undecided = i->isConstexpr && activeSubst;
      undecidedBranches += undecided;
      names.body(i->then);
      names.body(i->else_);
      undecidedBranches -= undecided;
      locals.pop(mark);
      break;
    }
    case NodeKind::ForStmt:
    {
      auto* f = static_cast<ForStmt*>(s);
      size_t mark = locals.mark();
      NamesScope names(*this, "what the for declares in its parentheses");
      walkStmt(f->init);
      f->cond = noteThisCondition(f->cond);
      walkNode(f->cond);
      walkExpr(f->step);
      names.body(f->body);
      locals.pop(mark);
      break;
    }
    case NodeKind::RangeForStmt:
    {
      auto* f = static_cast<RangeForStmt*>(s);
      size_t mark = locals.mark();
      NamesScope names(*this, "the loop's variable");
      const Ty* range = walkExpr(f->range);
      if (VariableDecl* unbounded = unboundedArray(f->range))
        impl.reportCheckerError(file, f->token, "a range-for over " + std::string(symbols.name(unbounded->name.last().symbol)) +
                                                    ", an array without a length (a flexible array member): where it ends is not known");
      if (f->range->kind == NodeKind::BraceInitExpr)
      {
        // `for (X* kids : {&a, &b})`: an array of the first element's type.
        auto* b = static_cast<BraceInitExpr*>(f->range);
        const Ty* first = !b->args.empty() && b->args[0]->ty ? types.decay(b->args[0]->ty) : nullptr;
        if (first && first->isKnown())
          range = record(f->range, types.array(first, uint32_t(b->args.size())));
      }
      recordRangeFunctions(f, range);
      auto* v = static_cast<VariableDecl*>(f->var);
      walkType(v->type);
      const Ty* declared = impl.declaredTypeOf(v, activeSubst, 0);
      const Ty* loopVarType = nullptr;
      bool isDraft = declared && types.unqualified(types.stripRef(declared))->decl &&
                     (types.unqualified(types.stripRef(declared))->decl->attributes & ATTR_Draft);
      if ((!declared || isDraft || Impl::mentionsUnknown(declared)) && v->type && !probesSharedNodes())
      {
        // `for (ToCall& toCall : ...)` with ToCall a class of the function's own: the type
        // where the locals are (as for any local variable).
        const Ty* local = typeOf(v->type);
        if (local && local->isKnown() && !Impl::mentionsUnknown(local))
        {
          v->cachedType.store(local, std::memory_order_release);
          declared = local;
          loopVarType = local;
        }
      }
      // `for (int& x : numbers)` over const elements: a non-const reference given a const object.
      if (declared && declared->isReference() && !impl.containsAuto(declared) && !v->name.empty())
      {
        checkConstDropped(v->token, std::string(symbols.name(v->name.last().symbol)), declared, elementTypeOf(range, f->range));
        checkTemporaryBound(v->token, std::string(symbols.name(v->name.last().symbol)), declared, elementTypeOf(range, f->range));
      }
      if (impl.containsAuto(declared))
      {
        const Ty* element = elementTypeOf(range, f->range);
        const Ty* deduced = element->isKnown() ? impl.deduceVariable(v, declared, element) : types.unknown();
        if (deduced->isKnown())
        {
          v->cachedType.store(deduced, std::memory_order_release);
          loopVarType = deduced;
        }
        else if (range && range->isKnown() && types.isDependent(range))
          loopVarType = impl.deduceAuto(declared, types.lref(types.param(nullptr))); // typed per instantiation
        else
          ++stats.unknownAuto;
      }
      if (!v->structuredBindings.empty())
        tupleBindings(v, loopVarType ? loopVarType : hiddenObjectType(v)); // `for (auto& [key, value] : tuples)`, each iteration's get<i>
      size_t declaredAt = locals.mark();
      declareLocal(v);
      if (loopVarType)
        for (size_t i = declaredAt; i < locals.items.size(); ++i)
          if (locals.items[i].decl == v)
            locals.items[i].type = loopVarType;
      names.body(f->body);
      locals.pop(mark);
      break;
    }
    case NodeKind::ForConstexprStmt:
    {
      // The loop variable is a template parameter of the body: in the generic pass the body
      // depends on it; the code generator re-types it per element (as a pack expansion).
      auto* f = static_cast<ForConstexprStmt*>(s);
      size_t mark = locals.mark();
      NamesScope names(*this, "the loop's variable");
      auto* v = static_cast<TemplateParamDecl*>(f->var);
      walkType(v->valueType);
      if (f->list && f->list->kind == NodeKind::NamedType && isTypesList(static_cast<NamedType*>(f->list)))
        for (Node* arg : static_cast<NamedType*>(f->list)->name.parts[0].templateArgs)
          walkTemplateArgument(arg); // `types<A, B>`: the elements; the list itself is the compiler's
      else if (Expr* subject = reflectionSubject(f->list))
        walkExpr(subject); // `members(T)`: the type reflected on
      else
      {
        PatternScope pattern(*this, true); // (`for constexpr (auto x : args)`: the body is its pattern, once per element)
        walkNode(f->list);
      }
      bool generic = inGenericTemplate(); // (of what is around the loop: its own variable makes the body generic, unbound)
      locals.push(v->name, v);
      ++forConstexprDepth;
      names.body(f->body);
      --forConstexprDepth;
      // The body once per element, the variable bound to it, as the code generator emits it: wherever the elements are
      // known (a function that is no template, an instance), for what the body asserts of each (a failing static_assert
      // in one element's body is an error), and in an instance of an auto function whose return type is still open
      // (`visit(f, u)` returning f's result from inside the loop), until a return gives the type.
      std::vector<const Ty*> elements;
      // (Not in a function whose return type is declared: walking each element there, on each of codegen's retypes of one
      // element, walked n bodies n times, `payload<T>()` over InputAction's 358 alternatives, and kept every condition's
      // copies: 28 GB for a build of the game's tests, 10 GB before, until 2026-11-17.)
      // (Codegen's retype of a function that is no template after its loop, with no arguments, is such a walk too: walking
      // only the unbound body there gave a lambda around the loop no return type, void, in place, and the next codegen of
      // the kept front end called `[&]() { ...; return visitor(this.data[]); }()` a void (2026-11-25, the game's
      // ZoomSpecification::getZoom after an edit through the compile server).)
      bool open = (activeSubst || retypingElements) && !returnFrames.empty() && !returnFrames.back() && returnFrames.size() != declaredReturnFrames;
      bool checked = !generic && !retypingElements && !probing;
      // (Codegen's retype of one element lists none unless the return type is open: the walk it retypes made the loop's
      // copies of its body, and codegen lists the elements itself.)
      bool listed = !generic && (open || checked || (f->elementBodies.empty() && !retypingElements)) && forConstexprElements(f, elements);
      if (!listed && checked && symbols.name(v->name).starts_with("__kpp_alternative") && file && !file->isImported)
        if (Expr* subject = reflectionSubject(f->list))
          if (const Ty* t = walkExpr(subject); t && t->isKnown() && !types.isDependent(t) && !typedUnionOf(types.unqualified(types.stripRef(t))))
          {
            // `x[]` of a value that is no typed union (design.md 8.5)
            std::string message = "u[] repeats its statement once per alternative of a typed union, and this value is of type " +
                                  types.toString(types.unqualified(types.stripRef(t)), &symbols) + ", which is none (design.md 8.5)";
            if (activeSubst)
              reportInInstance(f->token, message);
            else
              impl.reportCheckerError(file, f->token, message);
          }
      if (listed && bodyOf && !probing)
        impl.copyElementBodies(f, elements, activeSubst, scope, bodyOf);
      if (listed && (open || checked))
      {
        Subst bound = activeSubst ? *activeSubst : Subst{};
        bound.pairs.push_back({v, nullptr});
        const Subst* saved = activeSubst;
        plainElementWalks += !saved;
        // What the elements decide is gathered from here, the outermost loop, over each element's walk (a branch some
        // element takes is not inactive code: kovarex, 2026-11-17, InputAction's `if constexpr (std::isSame<a.type, void>)`).
        if (elementWalks == 0 && !retypingElements && !probing)
          clearSeen(f); // (its body, and its copies of the body)
        ++elementWalks;
        activeSubst = &bound;
        // The switch the parser writes for a `u[]` (design.md 8.5): each alternative's errors gathered, and reported as
        // one error naming the alternatives the statement is not valid for.
        bool everyAlternative = checked && bodyOf && symbols.name(v->name).starts_with("__kpp_alternative");
        std::vector<std::vector<std::string>> failures(everyAlternative ? elements.size() : 0);
        for (size_t i = 0; i < elements.size(); ++i)
        {
          bound.pairs.back().type = elements[i];
          size_t inner = locals.mark();
          size_t errorsBefore = 0;
          if (everyAlternative)
          {
            std::lock_guard lock(impl.checkerErrorsMutex);
            auto it = impl.instanceNameErrors.find(bodyOf);
            errorsBefore = it == impl.instanceNameErrors.end() ? 0 : it->second.size();
          }
          names.body(f->elementBodies.empty() ? f->body : f->elementBodies[i]);
          locals.pop(inner);
          if (everyAlternative)
          {
            std::lock_guard lock(impl.checkerErrorsMutex);
            if (auto it = impl.instanceNameErrors.find(bodyOf); it != impl.instanceNameErrors.end() && it->second.size() > errorsBefore)
            {
              for (size_t k = errorsBefore; k < it->second.size(); ++k)
              {
                std::string message = it->second[k].message;
                if (size_t in = message.rfind(" (in "); in != std::string::npos)
                  message.erase(in); // (the alternative, which the error names)
                if (std::find(failures[i].begin(), failures[i].end(), message) == failures[i].end())
                  failures[i].push_back(message);
              }
              it->second.resize(errorsBefore);
              if (it->second.empty())
                impl.instanceNameErrors.erase(it);
            }
            if (failures[i].empty() && elements[i]->kind == TyKind::Member && elements[i]->decl && elements[i]->decl->kind == NodeKind::VariableDecl &&
                static_cast<VariableDecl*>(elements[i]->decl)->voidAlternative)
              if (std::string member = memberOfEveryAlternative(f->body); !member.empty())
                failures[i].push_back("void has no member '" + member + "'");
          }
          if (!checked && returnFrames.back())
            break;
        }
        --elementWalks;
        activeSubst = saved;
        plainElementWalks -= !saved;
        if (everyAlternative)
          reportEveryAlternative(f, elements, failures);
      }
      locals.pop(mark);
      break;
    }
    case NodeKind::WhileStmt:
    {
      auto* w = static_cast<WhileStmt*>(s);
      size_t mark = locals.mark();
      NamesScope names(*this, "what the while declares in its condition");
      w->cond = noteThisCondition(w->cond);
      walkNode(w->cond);
      names.body(w->body);
      locals.pop(mark);
      break;
    }
    case NodeKind::DoStmt:
    {
      // (a declaration as its body, which no block holds, is in a scope of its own, and does not outlive the loop)
      size_t mark = locals.mark();
      NamesScope names(*this, nullptr);
      names.body(static_cast<DoStmt*>(s)->body);
      static_cast<DoStmt*>(s)->cond = static_cast<Expr*>(noteThisCondition(static_cast<DoStmt*>(s)->cond));
      walkExpr(static_cast<DoStmt*>(s)->cond);
      locals.pop(mark);
      break;
    }
    case NodeKind::SwitchStmt:
    {
      auto* w = static_cast<SwitchStmt*>(s);
      checkCaseEnds(w->body, !w->cRules);
      size_t mark = locals.mark();
      NamesScope names(*this, "what the switch declares in its parentheses");
      walkStmt(w->init);
      walkNode(w->cond);
      checkSwitchOnClass(w);
      if (w->cRules)
      {
        ++cSwitchBodies;
        names.body(w->body); // (C's or C++'s switch: one scope, its labels and `[[fallthrough]];` C++'s)
        --cSwitchBodies;
      }
      else
      {
        scopeBody = w->body; // (its case groups: in the scope of what its parentheses declare)
        walkSwitchBody(w->body);
        scopeBody = nullptr;
      }
      checkCaseValues(w->body);
      checkCaseTypes(w);
      locals.pop(mark);
      break;
    }
    case NodeKind::CaseStmt:
      checkPlacedInSwitch(s);
      walkExpr(static_cast<CaseStmt*>(s)->value);
      walkExpr(static_cast<CaseStmt*>(s)->rangeEnd);
      for (Expr* v : static_cast<CaseStmt*>(s)->moreValues)
        walkExpr(v);
      break;
    case NodeKind::DefaultStmt:
    case NodeKind::FallthroughStmt:
      checkPlacedInSwitch(s);
      break;
    case NodeKind::ReturnStmt:
    {
      const Ty* t = walkExpr(static_cast<ReturnStmt*>(s)->value);
      // The function's own return, not a lambda's in it: in an instance's walk too, whose frame for the deduction of its
      // return type is the function's (declaredReturnFrames). Until 2026-12-01 only where no frame was open, which no
      // instance's walk is, so none of the checks below ran in a template's instance: `return {1.5};` from T = int,
      // `return 5;` from a `T&` and `return this.held;` from a const member returning `T&` built silently.
      bool own = bodyOf && returnFrames.size() == declaredReturnFrames;
      bool asWritten = own && returnFrames.empty(); // (where its rewrites ran: a plain function's walk or a template's own)
      // What the value copy-initialises: the function's result, or that of the lambda whose frame is the innermost, its return
      // type written (`[]() -> Number { return 5; }`; until 2026-12-01 none was checked, in plain code either: `return {1.5};`
      // from a lambda returning int, or `return 5;` from one returning int&, built silently).
      const Ty* result = nullptr;
      std::string resultName; // (in an error: "the result of f")
      if (own)
        if (const Ty* ft = impl.declaredTypeOf(bodyOf, activeSubst, 0); ft && ft->kind == TyKind::Function)
        {
          if (asWritten)
            noteZeroNull(static_cast<ReturnStmt*>(s)->value, ft->inner); // (`return 0;` from a function returning T*: design.md, "The core language")
          if (!(bodyOf->flags & DF_Constructor))
            result = ft->inner;
          if (uint32_t symbol = impl.functionSymbol(bodyOf->name); symbol != UINT32_MAX)
            resultName = "the result of " + std::string(symbols.name(symbol));
        }
      if (!own && !lambdaReturns.empty() && lambdaReturns.back().frames == returnFrames.size())
      {
        result = lambdaReturns.back().declared;
        resultName = "the result of the lambda";
      }
      // `return 5;` from a function returning Strict: a copy-initialisation of the result.
      if (Expr* value = static_cast<ReturnStmt*>(s)->value; value && result && !impl.containsAuto(result))
      {
        if (value->kind == NodeKind::BraceInitExpr)
        {
          if (asWritten && static_cast<BraceInitExpr*>(value)->designators.empty() && !static_cast<BraceInitExpr*>(value)->text)
            packListText(static_cast<BraceInitExpr*>(value)->args, result, value->token); // `return {4, "bad ", point};`
          checkExplicitListCopy(static_cast<BraceInitExpr*>(value), result);
          if (static_cast<BraceInitExpr*>(value)->designators.empty() && !static_cast<BraceInitExpr*>(value)->text)
            checkListNarrowing(static_cast<BraceInitExpr*>(value)->args, result); // `return {1.5};` from a function returning int
        }
        else
        {
          if (asWritten)
            objectThisWherePointer(value, result); // `return this;` from a function returning C*
          // `return pick;` from a function returning a function pointer, beside a pick(u32): the function of the result's
          // type, as for an initializer, which the value is ([over.over]; bindTemplateAddresses). Until 2026-12-02 the
          // name's first function: "a pointer (void*(uint32)*) does not convert to void*(uint64)* without a cast".
          if (const Ty* target = types.unqualified(types.stripRef(result));
              !probesSharedNodes() && !types.isDependent(target) &&
              (target->kind == TyKind::Function ||
               ((target->kind == TyKind::Pointer || target->kind == TyKind::MemberPointer) && target->inner && target->inner->kind == TyKind::Function)))
          {
            bindTemplateAddresses(value, result);
            t = value->ty ? value->ty : t;
          }
          checkExplicitCopy(t, result, value->token, value);
          checkClosureConversion(value, result, value->token); // `return l2;` from a function returning `const decltype(l1)&`
          // `int& get() const { return this->v; }`: the result, a non-const reference, given a const object.
          if (result->isReference() && t && !resultName.empty())
          {
            checkConstDropped(value->token, resultName, result, argumentType(value, t, types));
            checkTemporaryBound(value->token, resultName, result, argumentType(value, t, types)); // `return 5;` for an int&
          }
        }
      }
      if (own)
      {
        if (result)
          checkDanglingReturn(static_cast<ReturnStmt*>(s)->value, t, result, false);
      }
      else if (bool inLambda = !lambdaReturns.empty() && lambdaReturns.back().frames == returnFrames.size(); inLambda || bodyOf)
      {
        Type* written = inLambda ? nullptr : bodyOf->trailingReturn ? bodyOf->trailingReturn : bodyOf->returnType; // (`const auto& f()`)
        checkDanglingReturn(static_cast<ReturnStmt*>(s)->value, t, inLambda ? lambdaReturns.back().written : written ? typeOf(written) : nullptr,
                            !decltypeReturns.empty() && decltypeReturns.back());
      }
      if (!decltypeReturns.empty() && decltypeReturns.back())
        t = decltypeOf(static_cast<ReturnStmt*>(s)->value, t);
      else if (t && t->isKnown() && t->kind != TyKind::Pack && !t->isReference() && isLvalueExpression(static_cast<ReturnStmt*>(s)->value))
        t = types.lref(t); // an lvalue as `auto&&` deduces it (`return this->member;`: T&); `auto` decays it (deducedShape)
      // Inside a for constexpr body of an instantiation, before the loop binds its variable,
      // a return that depends on it gives no type (the per-element walk does).
      bool open = forConstexprDepth > 0 && activeSubst && t && (types.isDependent(t) || impl.containsAuto(t));
      if (!returnFrames.empty() && !returnFrames.back() && t && t->isKnown() && !open)
        returnFrames.back() = t;
      break;
    }
    case NodeKind::TryStmt:
    {
      auto* t = static_cast<TryStmt*>(s);
      walkStmt(t->body);
      for (const TryStmt::Handler& h : t->handlers)
      {
        size_t mark = locals.mark();
        NamesScope names(*this, "the handler's parameter");
        if (h.param)
          walkParam(static_cast<ParamDecl*>(h.param));
        names.body(h.body);
        locals.pop(mark);
      }
      break;
    }
    case NodeKind::AsmStmt:
    {
      // GCC's asm statement: its strings and its operands' expressions, an output's the lvalue it writes (code
      // generation's asmStatement)
      auto* a = static_cast<AsmStmt*>(s);
      walkExpr(a->templ);
      for (Span<AsmStmt::Operand> operands : {a->outputs, a->inputs})
        for (const AsmStmt::Operand& o : operands)
        {
          walkExpr(o.constraint);
          walkExpr(o.expr);
        }
      for (LiteralExpr* l : a->clobbers)
        walkExpr(l);
      break;
    }
    default: break;
  }
}

auto GlobalScope::Impl::Walker::walkExprs(Span<Expr*> exprs) -> void
{
  for (Expr* e : exprs)
    walkExpr(e);
}

auto GlobalScope::Impl::Walker::walkExpr(Expr* e) -> const Ty*
{
  const Ty* t = walkExprDispatch(e);
  if (e && plainEnumWarningsOn() && file && !file->isImported && !probing)
    notePlainEnumUses(e); // (after: its operands' names are resolved)
  return t;
}

auto GlobalScope::Impl::Walker::walkExprDispatch(Expr* e) -> const Ty*
{
  if (!e)
    return nullptr;
  struct Current
  {
    Expr*& slot;
    Expr* saved;
    Current(Expr*& slot, Expr* e) : slot(slot), saved(slot) { slot = e; }
    ~Current() { slot = saved; }
  } guard(current, e);
  if (thisReferenceWarningsOn() && file && !file->isImported && !file->thisReference && !probing)
    noteThisUse(e);
  if (const ParsedFile* where = file ? file : probedFile; where && where->thisReference) // (a probe's too: a requires-expression's)
    objectThisError(e);
  switch (e->kind)
  {
    case NodeKind::NameExpr:
    {
      const Ty* t = record(e, resolveName(static_cast<NameExpr*>(e)));
      noteFunctionNameUse(static_cast<NameExpr*>(e));
      return t;
    }
    case NodeKind::CallerExpr:
    {
      // Alone, typed by the parameter it defaults; in a default argument's expression (`caller.line()`), the library's
      // CallerLocation.
      Decl* location = static_cast<CallerExpr*>(e)->part ? impl.libraryDecl("CallerLocation", NodeKind::ClassDecl) : nullptr;
      return record(e, location ? types.classType(location, {}) : types.unknown());
    }
    case NodeKind::DefaultArgumentExpr: return record(e, e->ty ? e->ty : types.unknown()); // (typed by the rewrite that made it)
    case NodeKind::PackElementExpr:
    {
      // (its pattern walked as the expansion's operand is, so that a copy of the instance names its own parameter pack;
      // typed by the rewrite that made it)
      const Ty* element = e->ty;
      walkExpr(static_cast<PackElementExpr*>(e)->pattern);
      return record(e, element ? element : types.unknown());
    }
    case NodeKind::NameofExpr:
    {
      size_t uses = functionNameUses.size();
      walkExpr(static_cast<NameofExpr*>(e)->operand);
      bindFunctionNameUsesFrom(uses); // (`nameof(f)` of several functions f: their name)
      return record(e, types.pointer(types.qualified(types.charType(), true, false)));
    }
    case NodeKind::NoexceptExpr:
    {
      auto* n = static_cast<NoexceptExpr*>(e);
      walkExpr(n->operand);
      if (!inGenericTemplate())
      {
        std::string unsupported;
        bool throws = canThrow(n->operand, unsupported);
        if (unsupported.empty())
          n->value = throws ? 0 : 1;
        else if (file && !probing)
          impl.reportCheckerError(file, e->token, "the noexcept operator does not decide " + unsupported + " yet");
      }
      return record(e, formedOnly(types.boolType(), n->operand));
    }
    case NodeKind::LiteralExpr: return record(e, typeOfLiteral(static_cast<LiteralExpr*>(e)));
    case NodeKind::ThisExpr:
      // A static or a friend function's body has no object: `this` there is an error ([expr.prim.this] 3), never the
      // code generator's "a member used outside a method" or "this sizeof".
      if (!thisType && bodyOf && (bodyOf->flags & (DF_Static | DF_Friend)) && file && !probing && !substituting)
        impl.reportCheckerError(file, e->token, "`this` in " + std::string(symbols.name(bodyOf->name.last().symbol)) + ", a " +
                                                    ((bodyOf->flags & DF_Friend) ? "friend" : "static member") +
                                                    " function, which has no object: name the object, or a data member in an "
                                                    "unevaluated operand by its class (`sizeof This::x`)");
      return record(e, thisType ? thisType : unknown(Why::Unsupported));
    case NodeKind::HeldExpr: return record(e, static_cast<HeldExpr*>(e)->holder->ty);
    case NodeKind::CallExpr: return record(e, typeOfCall(static_cast<CallExpr*>(e)));
    case NodeKind::IndexExpr:
    {
      auto* i = static_cast<IndexExpr*>(e);
      if (i->args.size() == 1 && reflectionSubject(i->base))
        return record(e, typeOfReflectionIndex(i));
      if (i->args.empty() && file && !file->isImported && file->path.ends_with(".kpp"))
      {
        // A `u[]` the parser wrote no switch for: outside any statement (a default argument, a member's initializer)
        walkExpr(i->base);
        reportHere(i->token, "u[] (its statement once per alternative of a typed union, design.md 8.5) is written in an expression "
                             "statement, a return, a variable's initializer or an if's or while's condition");
        return record(e, unknown(Why::Unsupported));
      }
      checkPostfixAfterParenthesisedType(i->base, i->token);
      const Ty* base = walkExpr(i->base);
      const Ty* firstIndex = nullptr;
      // `p[Integer]` names a typed union's alternative, which no lookup finds: a lone name as the
      // index is judged undeclared once the subscript had its say (judged: its base is known).
      struct TagLater
      {
        Walker& w;
        NameExpr* tag;
        const NameExpr* saved;
        bool judged = false;
        ~TagLater()
        {
          w.undeclaredLater = saved;
          if (tag && judged && !tag->resolved)
            w.reportUndeclared(tag->name, tag->token);
        }
      } later{*this,
              i->args.size() == 1 && i->args[0]->kind == NodeKind::NameExpr && static_cast<NameExpr*>(i->args[0])->name.parts.size() == 1
                ? static_cast<NameExpr*>(i->args[0]) : nullptr,
              undeclaredLater};
      // `pin[Hub]` with a class Hub in scope: a lone name that is one of the typed union's alternatives
      // names it before any other lookup (design.md 8.5), as a case label names a switched enum's
      // enumerator; a variable of that name too is an error, never one silently chosen over the other.
      EnumeratorDecl* tagFirst = nullptr;
      if (const Ty* bb = later.tag && base ? types.stripRef(base) : nullptr; bb && bb->kind == TyKind::Class)
        if (ClassDecl* u = typedUnionOf(bb))
          tagFirst = alternativeNamed(u, later.tag);
      if (tagFirst)
      {
        Lookup l = lookupHere(later.tag->name);
        if (l.decl && l.decl != tagFirst &&
            (l.decl->kind == NodeKind::ParamDecl || (l.decl->kind == NodeKind::VariableDecl && !(l.decl->flags & DF_Typedef))))
        {
          later.tag = nullptr; // (reported here)
          if (!probing)
          {
            std::string name(symbols.name(tagFirst->name)), unionName(symbols.name(typedUnionOf(types.stripRef(base))->name.last().symbol));
            reportHere(i->token, "'" + name + "' in the subscript of the typed union " + unionName + " names its alternative " + name +
                                     " and also a variable in scope: write `" + unionName + "::Tag::" + name + "` for the alternative, or rename the variable");
          }
          return record(e, unknown(Why::Operator));
        }
        later.tag->resolved = tagFirst;
        firstIndex = record(later.tag, impl.tagTypeOf(typedUnionOf(types.stripRef(base)), types.stripRef(base)));
      }
      undeclaredLater = later.tag;
      for (Expr* a : i->args)
      {
        if (tagFirst)
          break;
        const Ty* at = walkExpr(a);
        if (a == i->args[0])
          firstIndex = at;
      }
      undeclaredLater = later.saved;
      const Ty* b = types.stripRef(base);
      if (!b || !b->isKnown())
        return record(e, types.unknown());
      // `2[a]`, `oi[arr]`: the built-in subscript takes the pointer on either side ([expr.sub] 1). The
      // node keeps one shape for all who read it (in a template's own walk it stays as written).
      if (const Ty* pointer = firstIndex && i->args.size() == 1 ? types.unqualified(types.stripRef(firstIndex)) : nullptr;
          pointer && (pointer->kind == TyKind::Pointer || pointer->kind == TyKind::Array) && reversedSubscript(b, base))
      {
        later.judged = true;
        if (ownsNodes())
        {
          noteSwap(i);
          std::swap(i->base, i->args[0]);
          i->indexFirst = !i->indexFirst;
        }
        return record(e, types.lref(pointer->inner));
      }
      // `2[scoped]`: the same of a class that converts to a pointer (subscriptPointerOf; no member candidate where the
      // left operand is no class, [over.match.oper] 3.1). Its object, then its conversion, after the index, as written.
      if (const Ty* object = firstIndex && i->args.size() == 1 ? types.stripRef(firstIndex) : nullptr;
          object && object->kind == TyKind::Class && reversedSubscript(b, base) && subscriptIndexType(b))
        if (const Ty* pointer = impl.subscriptPointerOf(impl.conversionObject(argumentType(i->args[0], firstIndex, types)), nullptr))
        {
          later.judged = true;
          if (ownsNodes())
          {
            noteSwap(i);
            std::swap(i->base, i->args[0]);
            i->indexFirst = !i->indexFirst;
          }
          return record(e, types.lref(pointer->inner));
        }
      if (b->kind == TyKind::Pointer || b->kind == TyKind::Array)
      {
        later.judged = true;
        // `arr[0, 1]`: a comma in brackets separates indexes (C++23's [expr.sub]), and a built-in subscript takes
        // one (it read arr[0], neither C++20's comma operator, arr[1], nor C++23's error, thread E's battery a5).
        if (i->args.size() != 1)
        {
          reportHere(i->token, "a built-in subscript takes one index, and this one is given " + std::to_string(i->args.size()) +
                                   ": a comma in brackets separates indexes, as in C++23 (write `a[(i, j)]` for the comma operator)");
          return record(e, types.lref(b->inner));
        }
        // (an index of a class that converts to an integer only by an operator explicit by default: the rule's error)
        if (firstIndex && i->args.size() == 1 && !builtinOperand(firstIndex))
          reportUnmarkedOperand(firstIndex, "[]", i->token);
        return record(e, types.lref(b->inner));
      }
      if (b->kind == TyKind::Param)
        return record(e, b);
      later.judged = true;
      if (b->kind == TyKind::Class)
      {
        if (ClassDecl* u = typedUnionOf(b); u && i->args.size() == 1)
        {
          // `p[Property::Integer]`: the alternative the enumerator names (design.md 8.5); `p[a]`
          // with a descriptor of alternatives(U): the one it describes.
          std::optional<int64_t> v;
          size_t index = 0;
          // `u[UpgradeID::Item]`: an alternative's name qualified by the union's names that alternative, as `u[Item]`
          // does, not its creator `UpgradeID::Item(value)` (coordinator 2026-11-23: the subscript was typed unknown, no
          // error, and codegen said "a typed union indexed with something other than one of its alternatives").
          if (!tagFirst && u->tagEnum && i->args[0]->kind == NodeKind::NameExpr)
            if (auto* n = static_cast<NameExpr*>(i->args[0]);
                n->name.parts.size() >= 2 && n->resolved && n->resolved->kind == NodeKind::FunctionDecl && n->resolved->parent == u)
            {
              const auto& tags = static_cast<EnumDecl*>(u->tagEnum)->enumerators;
              for (size_t k = 0; k < tags.size() && k < u->alternatives.size(); ++k)
                if (tags[k]->kind == NodeKind::EnumeratorDecl && static_cast<EnumeratorDecl*>(tags[k])->name == n->name.last().symbol)
                {
                  tagFirst = static_cast<EnumeratorDecl*>(tags[k]);
                  bindFunctionNameUse(n); // (no longer the creator's functions)
                  n->resolved = tagFirst;
                  firstIndex = record(n, impl.tagTypeOf(u, b));
                  break;
                }
            }
          if (const Ty* it = firstIndex ? types.stripRef(firstIndex) : nullptr; it && it->kind == TyKind::Member)
          {
            if (alternativeOf(it, index) != u)
              return record(e, unknown(Why::Operator)); // a descriptor of another union, or of a member
            v = int64_t(index);
          }
          else if (firstIndex && types.isDependent(firstIndex))
            return record(e, types.unknown()); // `u[a]` before the loop binds a
          else if (tagFirst)
            v = impl.constOfDecl(tagFirst, ctx(), 0); // `p[Integer]`: an alternative's name as written in the union (design.md 8.5)
          else if (const Ty* it = firstIndex ? types.unqualified(types.stripRef(firstIndex)) : nullptr;
                   it && it->isKnown() && it != types.unqualified(impl.tagTypeOf(u, b)))
          {
            // `p[1]`, `p[Side::Left]`: only a tag of the union's own names an alternative (until 2026-11-18 any
            // integer constant chose one by its number, so another enum's enumerator silently chose the wrong one).
            if (!probing)
            {
              std::string unionName(symbols.name(u->name.last().symbol));
              reportHere(i->token, "the typed union " + unionName + " is indexed with a value of type " + types.toString(it, &symbols) +
                                       ": its subscript takes one of its alternatives (`" + unionName + "::Tag::Name`, the name alone, or `a` of `alternatives(" +
                                       unionName + ")`)");
            }
            return record(e, unknown(Why::Operator));
          }
          else
            v = impl.constEval(i->args[0], ctx());
          if (!v && firstIndex && !probing && types.unqualified(types.stripRef(firstIndex)) == types.unqualified(impl.tagTypeOf(u, b)))
          {
            // `u[type]` with a tag read at run time: which alternative, so its type, is not known (design.md 8.5).
            std::string unionName(symbols.name(u->name.last().symbol));
            reportHere(i->token, "the typed union " + unionName + " is indexed with a tag known only at run time: its alternative is chosen by a "
                                 "constant tag; switch on the tag over `for constexpr (auto a : alternatives(" + unionName + ")) case a.tag:` and use `u[a]`");
            return record(e, unknown(Why::Operator));
          }
          if (!v || *v < 0 || size_t(*v) >= u->alternatives.size())
            return record(e, unknown(Why::Operator));
          if (static_cast<VariableDecl*>(u->alternatives[size_t(*v)])->voidAlternative)
          {
            // `{Stop, void}`: its value is void (design.md 8.5, void as a value): `out << u[a]` takes a
            // `operator<<(Out&, void)`; `u[Stop] = void()` sets it (typeOfBinaryOperator).
            return record(e, types.voidType());
          }
          Subst s = b->args.empty() ? Subst{} : impl.substFor(b);
          const Ty* alt = impl.declaredTypeOf(u->alternatives[size_t(*v)], s.pairs.empty() ? nullptr : &s, 0);
          if (!alt || !alt->isKnown())
            return record(e, types.unknown());
          return record(e, types.lref(b->isConst ? types.qualified(alt, true, false) : alt));
        }
        if (types.isDependent(b))
          return record(e, types.unknown());
        MemberResult r = memberOf(b, impl.opSymbols[uint32_t(P::LBracket)], nullptr, i->token, false);
        if (r.decl && r.decl->kind == NodeKind::FunctionDecl)
        {
          bool ambiguous;
          std::vector<FunctionDecl*> tied;
          std::vector<const Ty*> indexTypes = argTypesOf(i->args);
          if (leftToInstances(r.decl, r.overloads, indexTypes))
            return record(e, unknown(Why::None));
          if (FunctionDecl* f = pickOverload(r.decl, r.overloads, indexTypes, &r.subst, objectOperand(i->base, b), ambiguous, nullptr, {}, &tied))
          {
            // (two or more tied: `v[size]` of a u64 with operator[](i32) and operator[](i64))
            std::vector<const Ty*> operands{b};
            operands.insert(operands.end(), indexTypes.begin(), indexTypes.end());
            reportAmbiguousOperator(i->token, P::LBracket, operands, tied, &r.subst);
            checkConstObjectCall(f, base, i->token); // (`o[0]` of a const or volatile o by a member without the qualifier)
            recordObjectOperator(i, i->callee, ambiguous ? nullptr : f);
            return record(e, returnTypeOfCall(f, &r.subst, i->args, nullptr));
          }
        }
        // `v[1, 2]` where every operator[] of the class takes fewer indexes: a comma in brackets separates them, as in
        // C++23 (codegen said "V has no operator[]").
        if (i->args.size() > 1 && r.decl && r.decl->kind == NodeKind::FunctionDecl)
        {
          size_t most = 0;
          bool more = false;
          auto weigh = [&](Decl* d) {
            if (!d || d->kind != NodeKind::FunctionDecl)
              return;
            auto* f = static_cast<FunctionDecl*>(d);
            for (Decl* p : f->params)
              more = more || static_cast<ParamDecl*>(p)->isPack;
            most = std::max(most, f->params.size());
          };
          if (r.overloads)
            for (const Entry& entry : *r.overloads)
              weigh(entry.decl);
          else
            weigh(r.decl);
          if (!more && most < i->args.size())
            reportHere(i->token, types.toString(types.unqualified(b), &symbols) + "'s operator[] takes " + (most == 1 ? std::string("one index") : std::to_string(most) + " indexes") +
                                     " at most, and this subscript is given " + std::to_string(i->args.size()) +
                                     ": a comma in brackets separates indexes, as in C++23 (write `v[(i, j)]` for the comma operator)");
        }
        // `oi[values]`: the built-in subscript of a pointer index, the class converting to an integer only by an operator
        // explicit by default (the rule's error; codegen said "OI has no operator[]")
        if (const Ty* index = firstIndex && i->args.size() == 1 ? types.unqualified(types.stripRef(firstIndex)) : nullptr;
            !r.decl && index && (index->kind == TyKind::Pointer || index->kind == TyKind::Array))
          reportUnmarkedOperand(b, "[]", i->token);
        // `scoped[i]` of a class with no operator[] that takes the index: the built-in subscript of the pointer its implicit
        // conversion operator gives ([over.match.oper] 3.3, [over.built] 14; subscriptPointerOf). Recast's rcScopedDelete and
        // dtFixedArray, `implicit operator T*()`: until 2026-12-02 typed unknown, and codegen said "rcScopedDelete has no
        // operator[]".
        else if (i->args.size() == 1 && subscriptIndexType(firstIndex))
        {
          bool ambiguous = false;
          if (const Ty* pointer = impl.subscriptPointerOf(impl.conversionObject(argumentType(i->base, base, types)), &ambiguous))
            return record(e, types.lref(pointer->inner));
          std::string shown = types.toString(types.unqualified(b), &symbols);
          if (ambiguous && !probing)
            reportHere(i->token, "the built-in subscript of " + shown + " is ambiguous: it converts to two pointer types by two conversion "
                                 "operators, neither better for it ([over.match.oper] 3.3, [over.ics.rank] 3.3)");
          else if (!reportUnmarkedOperand(b, "[]", i->token) && !probing)
            // (`c[1]` of a const object whose class converts to a pointer by a non-const operator alone: C++'s "no viable
            // operator[]", codegen's "has no operator[]")
            if (const Ty* pointer = impl.subscriptPointerOf(types.lref(types.unqualified(b)), nullptr))
              reportHere(i->token, std::string("the built-in subscript takes ") + (b->isConst ? "a const " : "an rvalue ") + shown +
                                       " only by its conversion operator to " + types.toString(pointer, &symbols) + ", which " +
                                       (b->isConst ? "is not const" : "takes an lvalue") + " ([over.match.funcs] 4)");
        }
        return record(e, unknown(Why::Operator));
      }
      return record(e, unknown(Why::Operator));
    }
    case NodeKind::MemberExpr: return record(e, typeOfMember(static_cast<MemberExpr*>(e)));
    case NodeKind::UnaryExpr: return record(e, typeOfUnary(static_cast<UnaryExpr*>(e)));
    case NodeKind::BinaryExpr: return record(e, typeOfBinary(static_cast<BinaryExpr*>(e)));
    case NodeKind::ConditionalExpr:
    {
      auto* c = static_cast<ConditionalExpr*>(e);
      bool safeNavigation = c->else_ && c->else_->kind == NodeKind::DefaultValueExpr;
      // `p?->f();` as a statement: f runs when p is set and its result is dropped, never copied into an Optional; so
      // the `?->`s after it in the chain (`p?->q()?->f();`), which are its then (2026-11-26: a reference to an
      // object that cannot be copied was codegen's deleted copy constructor, one that can a silent copy).
      bool unused = safeNavigation && unusedValue == e;
      unusedValue = unused ? c->then : nullptr;
      const Ty* cond = walkExpr(c->cond);
      const Ty* then = walkExpr(c->then);
      unusedValue = nullptr;
      if (unused)
      {
        record(c->else_, types.voidType());
        return record(e, types.voidType());
      }
      if (safeNavigation)
      {
        // `a?->b`: a value of b's type (a reference gives a copy). When a is not set, a pointer is null, a
        // class with operator-> and a bool conversion (UniquePtr, T^) empty and a bool false; any other
        // result is an Optional of it, empty then (kovarex, 2026-11-07, design.md 23a).
        const Ty* value = then ? types.unqualified(types.stripRef(then)) : nullptr;
        if (value && value->kind == TyKind::Array && value->inner)
          value = types.pointer(value->inner);
        if (const Ty* optional = safeNavigationOptional(value, c))
          value = optional;
        record(c->else_, value);
        return record(e, value);
      }
      const Ty* other = walkExpr(c->else_);
      if (const Ty* failed = formedOnly(nullptr, c->cond, c->then, c->else_))
        return record(e, failed); // (an operand that does not form, while probing: nor does the conditional)
      if (!c->then)
        return record(e, cond); // Elvis
      // `o ?: b` of an Optional o and a b that is no such Optional: o's value, or b (design.md 23a: `t?->engine->power
      // ?: -1`). The held side becomes `*held`, Optional's operator*, typed as the conditional's other side then.
      if (c->then->kind == NodeKind::HeldExpr && then && other && ownsNodes())
        if (const Ty* held = types.unqualified(types.stripRef(then));
            held->kind == TyKind::Class && held->decl && held->decl == impl.optionalDecl() && !types.isDependent(held) &&
            types.unqualified(types.stripRef(other)) != held)
        {
          auto* value = impl.instanceArena().make<UnaryExpr>();
          value->kind = NodeKind::UnaryExpr;
          value->token = c->then->token;
          value->operand = c->then;
          value->op = uint32_t(P::Star);
          value->isKeyword = false;
          value->postfix = false;
          noteRewrite(c->then);
          c->then = value;
          then = walkExpr(value);
        }
      const Ty* a = types.stripRef(then);
      const Ty* b = types.stripRef(other);
      // A branch of unknown type (`self(self, n - 1)` through a generic lambda's `auto&& self`): no
      // guess from the other branch unless that is a class (the one the unknown converts to); a
      // scalar one beside it would be wrong for a wider type (`n <= 1 ? 1 : ...` typed int cut a long
      // long), and codegen takes the type both branches have as each instance emits them.
      if (!a || !b || !a->isKnown())
        return record(e, b && b->isKnown() && b->kind == TyKind::Class ? other : types.unknown());
      if (!b->isKnown())
        return record(e, a->kind == TyKind::Class ? then : types.unknown());
      // `c ? throw x : value`: a throw-expression's branch leaves, and the conditional is the other
      // branch, its type and value category ([expr.cond] 2); both throw: void.
      if (Expr* beside = branchBesideThrow(c))
        return record(e, beside == c->then ? then : other);
      // Two lambdas' closures: no common type, neither converting to the other ([expr.cond] 4 to 6), as each lambda's
      // closure is a type of its own (`c ? [a] { ... } : [b] { ... }`; codegen's backstop refused it).
      if (types.unqualified(a) != types.unqualified(b) && Impl::lambdaOf(types.unqualified(a)) && Impl::lambdaOf(types.unqualified(b)) &&
          !types.isDependent(a) && !types.isDependent(b))
      {
        reportCheck(c->token, "the branches of ?: are two lambdas' closures, which have no common type: each lambda's closure is a type of its "
                              "own, with no conversion to another's ([expr.cond] 4)");
        return record(e, then);
      }
      // `target ? &target[i] : 0`: a literal 0 beside a pointer would be that pointer (design.md, "The core language").
      noteZeroNull(c->else_, a->kind == TyKind::Array ? types.decay(a) : a);
      noteZeroNull(c->then, b->kind == TyKind::Array ? types.decay(b) : b);
      // `info ? info->buffer : nullptr`: the other branch's type, an array decayed to a pointer.
      if (a->kind == TyKind::Nullptr)
        return record(e, b->kind == TyKind::Array ? types.decay(b) : other);
      if (b->kind == TyKind::Nullptr)
        return record(e, a->kind == TyKind::Array ? types.decay(a) : then);
      // Two arithmetic or unscoped enumeration operands of two types: the usual arithmetic
      // conversions ([expr.cond]/7.2): `c ? U200 : 0.1f` is a float, `c ? small : -7` an int.
      auto arithmeticOrEnum = [](const Ty* t) { return t->isArithmetic() || (t->kind == TyKind::Enum && !static_cast<EnumDecl*>(t->decl)->isClass); };
      // An SSE vector and a scalar: the vector, the scalar given to every lane, as clang's GCC vectors have it (the code
      // generator refuses a scalar that would lose a value, as an operator's). As the then branch's type, `c ? 2.0f : v` was
      // a float, v's lowest lane (interop/sse_vector_conditional_with_a_scalar).
      if (const Ty* ua = types.unqualified(a), *ub = types.unqualified(b);
          (ua->kind == TyKind::Vector) != (ub->kind == TyKind::Vector) && arithmeticOrEnum(ua->kind == TyKind::Vector ? ub : ua))
        return record(e, ua->kind == TyKind::Vector ? ua : ub);
      if (arithmeticOrEnum(a) && arithmeticOrEnum(b) && types.unqualified(a) != types.unqualified(b))
        return record(e, arithmetic(operandType(c->then, a), operandType(c->else_, b))); // (`no ? u3 : -1`: an int, u3 a bit-field)
      // `on ? "true" : "false"`, `c ? buffer : fallback`, `c ? derived : base`: arrays decay to
      // pointers, and two pointers meet at their composite pointer type.
      if (a != b && (a->kind == TyKind::Array || a->kind == TyKind::Pointer) && (b->kind == TyKind::Array || b->kind == TyKind::Pointer))
        if (const Ty* composite = impl.compositePointer(types.decay(a), types.decay(b)))
          return record(e, composite);
      // Two functions, one noexcept: an lvalue of the other's type, the noexcept one's reference converting.
      if (a != b && a->kind == TyKind::Function && (impl.losesNoexcept(a, b) || impl.losesNoexcept(b, a)))
        return record(e, types.lref(types.withNoexcept(a, false)));
      // `cond ? "_" : someString`: the class branch's type; the other converts to it. Unless only
      // the class converts to the other (`c ? modifier : 0.0` with `operator double()`, `nested ? scope : outer` with
      // `operator T*()` beside a Scope*, a lambda's closure beside a function's address): then the other's type, an array's
      // or function's the pointer it decays to, as C++ tries each way ([expr.cond] 4.3.3). A pointer was left out until
      // 2026-12-02, and the conditional had the class's type: VerseCompiler's `... ? Scope : _Context._Scope` was "no
      // constructor of uLang::TSPtrG takes (CScope*)". A closure is the object beside no class; beside one, the class is
      // (`callback ? [callback](i32 id) { ... } : std::Function<void(i32)>()`, the closure converting to it).
      auto object = [](const Ty* t, const Ty* beside) { return t->kind == TyKind::Class || (t->kind == TyKind::Lambda && beside->kind != TyKind::Class); };
      if (object(a, b) != object(b, a))
      {
        const Ty* objectType = object(a, b) ? then : other;
        const Ty* value = object(a, b) ? other : then;
        const Ty* cls = types.unqualified(types.stripRef(objectType));
        const Ty* plain = types.decay(value);
        if (impl.conversionRank(objectType, plain) < Impl::NotViable && !(impl.conversionRank(value, cls) < Impl::NotViable))
          return record(e, plain);
        // (the value converts to the class: by one constructor, [expr.cond] 4, `flag ? number : 5`; by none, or only by an
        // explicit one, the error of a copy-initialization from it, as C++'s "incompatible operand types": until 2026-12-02
        // `c ? holder : 7` built the aggregate Holder{7})
        if (cls->kind == TyKind::Class)
        {
          Expr* converted = object(a, b) ? c->else_ : c->then;
          checkExplicitCopy(argumentType(converted, value, types), cls, converted->token, converted);
          return record(e, cls);
        }
      }
      // Two classes: the one the other converts to, as C++ tries each way (`first && second ?
      // Undo(first->start, second->end) : first` with first an Optional<Undo> is an Optional<Undo>).
      if (a->kind == TyKind::Class && b->kind == TyKind::Class && types.unqualified(a) != types.unqualified(b))
      {
        // One a base of the other (`negate ? unary : expression` with a UnaryExpression, which
        // derives from NoiseExpression, and a NoiseExpression): the derived one converts to the
        // base, the base never to the derived through a converting constructor (C++ [expr.cond]
        // 4.3.1). Two lvalues, the base qualified at least as the derived, make an lvalue of the
        // base (4.1).
        bool aBase = impl.isBaseClass(types.unqualified(a), types.unqualified(b));
        if (aBase || impl.isBaseClass(types.unqualified(b), types.unqualified(a)))
        {
          const Ty* base = aBase ? a : b;
          const Ty* derived = aBase ? b : a;
          bool lvalues = argumentType(c->then, then, types)->kind == TyKind::LRef && argumentType(c->else_, other, types)->kind == TyKind::LRef;
          bool binds = (base->isConst || !derived->isConst) && (base->isVolatile || !derived->isVolatile);
          return record(e, lvalues && binds ? types.lref(base) : types.unqualified(base));
        }
        bool toB = impl.conversionRank(then, types.unqualified(b)) < Impl::NotViable;
        bool toA = impl.conversionRank(other, types.unqualified(a)) < Impl::NotViable;
        if (toB != toA)
        {
          Expr* converted = toB ? c->then : c->else_;
          checkCopyAmbiguity(argumentType(converted, toB ? then : other, types), types.unqualified(toB ? b : a), converted->token, converted);
          return record(e, types.unqualified(toB ? b : a));
        }
        // Each converting to the other: ambiguous, an error as C++'s ([expr.cond] 4.3: both sequences formed). A String and
        // a StringView are so (String's `implicit String(StringView)`, StringView's `implicit StringView(const String&)`),
        // where C++'s std::string_view converts to a std::string only explicitly: OpenTTD's `crashlog ? _personal_dir :
        // FiosGetScreenshotDir()`, a string_view in C++. Until 2026-12-05 the conditional had the then branch's type,
        // silently: there a String temporary, which the StringView it initialized outlived (the screenshot's path was freed
        // memory, and no file was made).
        if (toB && toA && !types.isDependent(a) && !types.isDependent(b) && !Impl::mentionsUnknown(a) && !Impl::mentionsUnknown(b))
        {
          std::string first = types.toString(types.unqualified(a), &symbols);
          std::string second = types.toString(types.unqualified(b), &symbols);
          reportCheck(c->token, "the branches of ?: are a " + first + " and a " + second + ", each converting implicitly to the other: the "
                                "conditional is ambiguous, as C++ has it ([expr.cond] 4.3); name the type meant, `" + second + "(...)` or `" +
                                first + "(...)`");
        }
      }
      return record(e, then);
    }
    case NodeKind::CastExpr:
    {
      auto* c = static_cast<CastExpr*>(e);
      walkType(c->type);
      if (c->type && !probing)
        checkTypeNamesNoVariable(c->type, c->type->token, "a cast's target is a type");
      const Ty* operand = walkExpr(c->operand);
      const Ty* t = typeOf(c->type);
      objectThisWherePointer(c->operand, t); // `(void*)this`
      // `(double (*)(double))twice`: an overloaded function's name takes the overload of the cast's
      // type ([over.over] 1, an explicit conversion), as an initializer's does; it took the first one
      bindTemplateAddresses(c->operand, t);
      operand = c->operand && c->operand->ty ? c->operand->ty : operand;
      if (!castConstructs(t, c->operand, c->token)) // `(Number)2`
        return unknown(Why::Overload);
      return record(e, formedOnly(probedCast(t, operand), c->operand));
    }
    case NodeKind::NamedCastExpr:
    {
      auto* c = static_cast<NamedCastExpr*>(e);
      walkType(c->type);
      if (c->type && !probing)
        checkTypeNamesNoVariable(c->type, c->type->token, "a cast's target is a type");
      const Ty* operand = walkExpr(c->operand);
      const Ty* t = typeOf(c->type);
      objectThisWherePointer(c->operand, t); // `static_cast<Base*>(this)`
      if (c->castKind == Kw::static_cast_)
      {
        bindTemplateAddresses(c->operand, t); // (`static_cast<long long (*)(long long)>(twice)`: as the C-style cast above)
        operand = c->operand && c->operand->ty ? c->operand->ty : operand;
        if (!castConstructs(t, c->operand, c->token)) // `static_cast<Number>(1)`
          return unknown(Why::Overload);
      }
      checkCastConst(c, operand, t); // `static_cast<S&&>(s)` of a const s
      return record(e, formedOnly(c->castKind == Kw::static_cast_ ? probedCast(t, operand) : t, c->operand));
    }
    case NodeKind::SizeofExpr:
    {
      auto* z = static_cast<SizeofExpr*>(e);
      PatternScope pattern(*this, z->isPack); // (`sizeof...(args)` counts the pack)
      if (Expr* subscripts = z->isPack ? nullptr : subscriptsThroughOperator(z->type))
      {
        noteRewrite(z->operand);
        noteRewrite(z->type);
        z->operand = subscripts; // `sizeof(VersionText[0])` of an FAnsiStringView: the expression it is
        z->type = nullptr;
      }
      walkType(z->type);
      walkExpr(z->operand);
      // `sizeof(s->items)` of a flexible array member (or of `extern int table[];`): an array
      // without a length has no size ([expr.sizeof] 1), never 0.
      if (!z->isPack && z->sizeofKind != Kw::alignof_)
        if (VariableDecl* v = unboundedArray(z->operand ? static_cast<Node*>(z->operand) : z->type))
          impl.reportCheckerError(file, e->token, "sizeof of " + std::string(symbols.name(v->name.last().symbol)) +
                                                      ", an array without a length (a flexible array member), which has no size");
      if ((probing || substituting) && z->type && !z->isPack)
        if (const Ty* named = typeOf(z->type); !named || !named->isKnown())
          return record(e, types.unknown()); // (`sizeof(T::value)`, read as a type, of an int: as formedOnly)
      // `sizeof(row[0])` of a variable, which the parser read as an array type of its name: an element whose type
      // convertType cannot give (an operator[] that is a template, deduces its result or is not const for a const
      // object; a type without a subscript) is an error here, where codegen said "this sizeof"; the expression,
      // `sizeof row[0]`, is typed as any subscript is.
      if (!probing && !z->isPack && z->type && z->type->kind == NodeKind::ArrayType)
      {
        Type* inner = z->type;
        while (inner && inner->kind == NodeKind::ArrayType)
          inner = static_cast<ArrayType*>(inner)->element;
        auto* named = inner && inner->kind == NodeKind::NamedType ? static_cast<NamedType*>(inner) : nullptr;
        Decl* r = named && named->sizeofOperand ? named->resolved : nullptr;
        if (r && (r->kind == NodeKind::ParamDecl || (r->kind == NodeKind::VariableDecl && !(r->flags & DF_Typedef))))
          if (const Ty* element = typeOf(z->type); !element || !element->isKnown())
          {
            std::string name(symbols.name(named->name.last().symbol));
            std::string op = z->sizeofKind == Kw::alignof_ ? "alignof" : "sizeof";
            reportHere(e->token, "the subscript of " + name + " under this " + op +
                                     ", read as a type, has no type here (its operator[] is a template, deduces its result or is "
                                     "not const for a const object, or its type has no subscript): write it without the parentheses, `" +
                                     op + " " + name + "[...]`, an expression");
          }
      }
      return record(e, formedOnly(types.sizeType(), z->operand));
    }
    case NodeKind::NewExpr:
    {
      auto* n = static_cast<NewExpr*>(e);
      walkExprs(n->placement);
      if (n->placement.size() == 1)
        if (Decl* constant = constObjectPlaced(n->placement[0]))
        {
          uint32_t name = constant->kind == NodeKind::ParamDecl ? static_cast<ParamDecl*>(constant)->name
                                                                 : static_cast<VariableDecl*>(constant)->name.last().symbol;
          impl.reportCheckerError(file, n->token, "a placement new over " + (name == UINT32_MAX ? std::string("an object") : "'" + std::string(symbols.name(name)) + "'") +
                                                      ", which is declared const: a const object is never replaced (design.md 21)");
        }
      walkType(n->type);
      if (n->type && !probing)
        checkTypeNamesNoVariable(n->type, n->type->token, "new makes an object of a type");
      walkExprs(n->args);
      const Ty* t = typeOf(n->type);
      bool array = t->kind == TyKind::Array;
      const Ty* wholeArray = array ? t : nullptr;
      if (array)
        t = t->inner;
      else if (impl.isUndeducedClassTemplate(t) && impl.deducesClassArgs(n->type, scope, &locals, activeSubst, 0))
      {
        // `new DeleteHelper(old.release())`: the class's arguments from a constructor (CTAD); `new Pair{a, b}`:
        // from what the braces hold, or an aggregate's members.
        Span<Expr*> args = n->args;
        if (n->braced && args.size() == 1 && args[0]->kind == NodeKind::BraceInitExpr)
          args = static_cast<BraceInitExpr*>(args[0])->args;
        std::vector<const Ty*> argTypes = argTypesOf(args);
        if (const Ty* deduced = impl.deduceClassArgs(t, argTypes))
          t = deduced;
        else if (const Ty* aggregate = n->braced ? impl.deduceAggregateArgs(t, argTypes) : nullptr)
          t = aggregate;
      }
      if (!n->braced && !n->args.empty())
        bindOverloadSetsOfConstruction(t, n->args);
      if (impl.holdsText(t) && !inGenericTemplate())
        reportTextError(n->token, impl.isTextClosure(t) ? "a lambda capturing a Text cannot be stored (design.md 14)" : textStored("allocated"));
      if (n->braced && !array)
      {
        if (n->args.size() == 1 && n->args[0] && n->args[0]->kind == NodeKind::BraceInitExpr)
          checkAggregateList(t, static_cast<BraceInitExpr*>(n->args[0])); // `new Target{source}`, `new P{.name = "a"}`
        else
          checkAggregateElements(t, n->args);
      }
      if (!n->braced && array && !n->args.empty())
        checkParenthesizedArray(n->args, wholeArray, n->token); // `new int[3](8, 9)` (C++20)
      else if (!n->braced)
      {
        arrangeConstructionByType(t, n->args, n->token); // `new Build(position, BuildMode::Forced)` (design.md 32)
        checkConstruction(t, n->args, n->token);
        packText(n->args, textConstructor(t, n->args), n->token); // `new Problem("bad ", point)`
      }
      else if (n->args.size() == 1 && n->args[0] && n->args[0]->kind == NodeKind::BraceInitExpr)
      {
        if (auto* list = static_cast<BraceInitExpr*>(n->args[0]); list->designators.empty() && !list->text)
        {
          packListText(list->args, t, n->token); // `new Problem{4, "bad ", point}`
          checkListNarrowing(list->args, t); // `new int{1.5}`
        }
      }
      else
      {
        packListText(n->args, t, n->token);
        checkListNarrowing(n->args, t);
      }
      if (!n->braced && n->args.empty())
      {
        // `new T`, `new (p) T()`, `new T[n]`: the element's (a requirement's probe of it not met)
        if (probing && !missingDefaultConstructor(t).empty())
          return record(e, unknown(Why::Overload));
        checkDefaultConstruction(t, n->token);
      }
      chooseAllocation(n, t, array);
      return record(e, t->isKnown() ? types.pointer(t) : t);
    }
    case NodeKind::DeleteExpr:
    {
      auto* d = static_cast<DeleteExpr*>(e);
      walkExpr(d->operand);
      d->deallocator = nullptr;
      const Ty* p = d->operand->ty ? types.unqualified(types.stripRef(d->operand->ty)) : nullptr;
      if (!d->global && p && p->kind == TyKind::Pointer && p->inner && types.unqualified(p->inner)->kind == TyKind::Class)
      {
        bool declared = false;
        const Ty* cls = types.unqualified(p->inner);
        // A class whose vtable an outside ABI fixes has no destructor there to call (design.md 23b), unless it
        // declares a virtual one, its own or a base's below the mark, whose slot follows the interface's functions
        // (the game's WindowsWriteStream, an IStream whose Release does `delete this`).
        if (const Ty* marked = impl.foreignVtableClass(cls); marked && !impl.hasVirtualDestructor(cls) && file && !file->isImported && !probing)
          reportHere(d->token, types.toString(cls, &symbols) + " has [[foreign_vtable]]" +
                                   (marked != cls ? " (from " + types.toString(marked, &symbols) + ")" : std::string()) +
                                   ": its vtable has no destructor, so delete cannot destroy it: release it the way its ABI says");
        d->deallocator = usualDeallocation(cls, d->token, d->sizedDeallocation, declared, d->isArray, &d->alignedDeallocation);
        std::string name = d->isArray ? "operator delete[]" : "operator delete";
        if (!d->deallocator && declared)
          reportHere(d->token, std::string(d->isArray ? "the delete[] of " : "the delete of a ") + types.toString(cls, &symbols) + " finds its class's " + name +
                                   ", and none of them is the usual one, " + name + "(void*) or " + name + "(void*, size_t)");
      }
      return record(e, types.voidType());
    }
    case NodeKind::LambdaExpr:
    {
      auto* l = static_cast<LambdaExpr*>(e);
      bool generic = !l->templateParams.empty(); // a template: its call operator is typed per call
      std::vector<LocalStack::Item> environment;
      if (generic)
        environment = locals.items; // what the body can see, kept for typing it for each call
      size_t mark = locals.mark();
      NamesScope names(*this, "the lambda's parameters and captures");
      for (const LambdaCapture& cap : l->captures)
      {
        if (cap.decl)
          walkLocalDecl(cap.decl); // init-capture: a variable of the closure, typed from its initializer
        else if (Decl* captured = cap.isThis ? nullptr : locals.find(cap.symbol); captured && captured->when)
        {
          bool undecided = false;
          whenUse(cap.symbol, l->token, captured, undecided); // (design.md 19: a use of the local)
        }
        // `[&args]` of a parameter pack is one element of it, the lambda a part of an expansion's pattern; outside one
        // the pack is not expanded ([temp.variadic] 5), as a name of it would not be. Until 2026-12-02 the parser
        // dropped a capture's `...`, and `[&args]` captured every element wherever it was.
        if (packPatterns == 0 && !activeSubst && !probing && file && !file->isImported)
          if (Decl* pack = capturedElementPack(cap))
            impl.reportCheckerError(file, l->token, "the capture of the parameter pack " + std::string(symbols.name(static_cast<ParamDecl*>(pack)->name)) +
                                                        " is not expanded: `[" + (cap.byRef ? "&" : "") + std::string(symbols.name(cap.symbol)) +
                                                        "...]` captures every element, and without the `...` a lambda in the pattern of a `...` "
                                                        "captures the element it is made for ([temp.variadic] 5)");
      }
      // Its captures by copy as its body sees them: const where the lambda is not `mutable`, as its
      // operator() is ([expr.prim.lambda.closure] 12), so that writing one is an error as in C++ (the
      // parser dropped `mutable`, and every copy was writable:
      // language/lambda_copy_capture_is_const_unless_mutable); a mutable one's as its variable is
      // (over a const one of a lambda around it). An item over each, its type the copy's.
      size_t copiesMark = constCopyCaptures.size();
      {
        auto variable = [](Decl* d) {
          return d && (d->kind == NodeKind::ParamDecl || (d->kind == NodeKind::VariableDecl && !(d->flags & (DF_Static | DF_Typedef))));
        };
        // The copy's type for the item at i: its variable's, a reference's referent, const unless mutable. element: a
        // capture of a parameter pack without `...`, the element the code generator types the pattern for (as a name
        // of the pack there is, Found::Local's ParamDecl; the instance's walk binds the element itself).
        auto copyType = [&](size_t i, bool element = false) -> const Ty* {
          const Ty* t = locals.items[i].type ? locals.items[i].type : impl.declaredTypeOf(locals.items[i].decl, activeSubst, 0);
          if (!t || !t->isKnown() || impl.containsAuto(t))
            return nullptr;
          if (element && t->kind == TyKind::Pack && elementPacks && !elementPacks->empty() && elementIndex < t->args.size())
            t = t->args[elementIndex];
          t = types.stripRef(t);
          if (t->kind == TyKind::Array || t->kind == TyKind::Pack)
            return nullptr; // (an array's elements, a pack's: not told here)
          return l->isMutable ? t : types.qualified(t, true, t->isVolatile);
        };
        auto copy = [&](size_t i, bool element = false) {
          if (const Ty* t = copyType(i, element))
          {
            LocalStack::Item item = locals.items[i];
            item.type = t;
            locals.items.push_back(item);
            if (generic)
              environment.push_back(item);
            if (!l->isMutable)
              constCopyCaptures.push_back(item.decl);
          }
        };
        auto outer = [&](uint32_t symbol) -> std::optional<size_t> {
          for (size_t i = std::min(mark, locals.items.size()); i-- > 0;)
            if (locals.items[i].symbol == symbol)
              return variable(locals.items[i].decl) ? std::optional<size_t>(i) : std::nullopt;
          return std::nullopt;
        };
        std::vector<uint32_t> named;
        for (const LambdaCapture& cap : l->captures)
        {
          if (cap.isThis)
            continue;
          named.push_back(cap.symbol);
          if (cap.decl)
          {
            // `[k = 1]`: the closure's own variable, const too unless mutable (`[&k = x]` refers).
            for (size_t i = locals.items.size(); i-- > mark;)
              if (locals.items[i].decl == cap.decl)
              {
                if (const Ty* t = cap.byRef ? nullptr : copyType(i))
                {
                  locals.items[i].type = t;
                  if (!l->isMutable)
                    constCopyCaptures.push_back(cap.decl);
                }
                break;
              }
          }
          else if (!cap.byRef)
            if (std::optional<size_t> i = outer(cap.symbol))
              copy(*i, capturedElementPack(cap) != nullptr);
        }
        if (l->defaultCapture == 1) // `[=]`: every variable around it the body names, by copy
          for (size_t i = std::min(mark, locals.items.size()); i-- > 0;)
          {
            uint32_t symbol = locals.items[i].symbol;
            if (std::find(named.begin(), named.end(), symbol) != named.end())
              continue;
            named.push_back(symbol); // (the innermost of the name only)
            if (variable(locals.items[i].decl))
              copy(i);
          }
      }
      size_t ownLocals = locals.mark();
      pushTemplateParams(l->templateParams);
      std::vector<const Ty*> params;
      for (Decl* p : l->params)
      {
        auto* pd = static_cast<ParamDecl*>(p);
        walkParam(pd);
        checkDeclaredOnce(p, pd->name, p->token);
        // `[x](i32 x)`: a parameter of the name of a variable it captures by name ([expr.prim.lambda.capture] 5), which the
        // body could not tell apart
        for (const LambdaCapture& cap : l->captures)
          if (!cap.isThis && !cap.decl && cap.symbol == pd->name && pd->name != UINT32_MAX && !probing && file && !file->isImported)
            impl.reportCheckerError(file, p->token, "'" + std::string(symbols.name(pd->name)) +
                                                        "' is a parameter of the lambda and a variable it captures: rename the parameter");
        const Ty* t = impl.declaredTypeOf(p, activeSubst, 0);
        // As this walk sees the type, its locals included: `const Layers::value_type&` with
        // `using Layers = ...;` in a function around the lambda, which the declaration's own
        // context does not see, nor the template parameters of a lambda around this one
        // (`[&](ChooseButton<IDType>*)` in `[&]<class IDType>(...)`, which it read as a draft
        // class). The parameter's uses take it from the local.
        if (const Ty* walked = pd->type ? typeOf(pd->type) : nullptr;
            walked && walked->isKnown() && !impl.containsAuto(walked) && !Impl::mentionsUnknown(walked) &&
            (((!t || !t->isKnown() || types.isDependent(t)) && !types.isDependent(walked)) || (t && Impl::mentionsUnknown(t))))
        {
          t = walked->kind == TyKind::Array ? types.decay(walked) : walked;
          if (!locals.items.empty() && locals.items.back().decl == p)
            locals.items.back().type = t;
        }
        // A pack of the template around it, in an instance (`[](std::String name, TFn&& f, TArgs&&... a)` in OpenTTD's
        // StartNewThread<TFn, TArgs...>): one parameter per element, as a function's own pack has them (declaredTypeOf),
        // and the code generator takes the elements' slots for the pack (emitLambda). Until 2026-12-02 one parameter
        // of the pack's type: "codegen does not support the type int32&&, int32&& (a parameter pack) of LambdaExpr".
        if (pd->isPack && impl.spliceIfPack(t, params))
          continue;
        params.push_back(t);
      }
      walkType(l->returnType);
      const Ty* result = nullptr;
      if (l->returnType)
        result = typeOf(l->returnType);
      returnFrames.push_back(nullptr);
      lambdaReturns.push_back({returnFrames.size(), result && !impl.containsAuto(result) ? result : nullptr, result, ownLocals});
      decltypeReturns.push_back(l->returnType && l->returnType->kind == NodeKind::AutoType && static_cast<AutoType*>(l->returnType)->isDecltypeAuto);
      // Its body whole, also in a retype along a statement path (retypePath), which is the function's statements alone:
      // walking only the body's declarations gave the lambda no return type, void, until 2026-11-30 (a `for constexpr`
      // after `auto f = [&] { return 5; };` that calls f was "a conversion from void to int32").
      const std::vector<Stmt*>* path = retypePath;
      retypePath = nullptr;
      names.body(l->body);
      retypePath = path;
      markTextCapture(l, mark);
      const Ty* deduced = returnFrames.back();
      returnFrames.pop_back();
      lambdaReturns.pop_back();
      decltypeReturns.pop_back();
      if (!result)
        result = deduced ? types.decay(deduced) : types.voidType();
      else if (impl.containsAuto(result))
        result = deduced ? impl.deducedShape(result, deduced) : types.voidType(); // `-> decltype(auto)`, `-> auto&`
      if (generic && (!result->isKnown() || types.isDependent(result)))
        result = nullptr; // deduced per call
      locals.pop(mark);
      constCopyCaptures.resize(copiesMark);
      // In a template, the lambda is a different type in each instantiation (its body differs).
      // The mark telling them apart is a hash of the arguments as printed (with their classes'
      // full paths: two classes named LineInfo are two arguments), in parameter-name order, so
      // that it (and every name printed with it) is the same in every run. A body typed again
      // with no arguments at all (a function's `auto` return deduced on demand) is no
      // instantiation: its lambda is the one of the plain walk.
      // In a pack expansion's pattern, typed for one element: the arguments binding the packs whole (expansionWhole, not
      // the element's), and the elements the patterns around are typed for (expansionTrail), the same in the instance's
      // walk and in the code generator's for that element: a closure of its own per element, whatever the element's
      // type ([temp.variadic] 5). Until 2026-12-02 the instance's walk named it by the element's arguments, one closure
      // for elements of one type, and the code generator's by the whole pack's: `sumOf([&args] { ... }...)` deduced
      // sumOf for one closure and could not build the expansion, "a pack expansion that does not name a parameter pack".
      const Subst* instanceArgs = expansionWhole && !expansionTrail.empty() ? expansionWhole : activeSubst;
      int64_t instance = 0;
      if (instanceArgs && !instanceArgs->pairs.empty())
      {
        // An unnamed parameter (`template<typename F, typename = void>`, an abbreviated template's `auto`) by its rank among
        // the unnamed ones in the order they are written (their files' paths, then their tokens), which an edit that only
        // moves the template keeps. Until 2026-12-13 by its token: a compile server keeps the instance's lambda, and after
        // lines added above the template a build from scratch named it otherwise; an undo left a call of the old name, its
        // link failing with "undefined symbol" (spec kpp/server_lambda_in_a_template_keeps_its_name_after_lines_added_above).
        // Until 2026-11-30 its name was read as a symbol, a crash where a lambda is in an instance of a template that has one
        // (templates/lambda_in_an_instance_of_a_template_with_an_unnamed_parameter).
        auto nameOf = [](const Decl* d)
        { return d && d->kind == NodeKind::TemplateParamDecl ? static_cast<const TemplateParamDecl*>(d)->name : UINT32_MAX; };
        auto writtenAt = [](const Decl* d)
        { return std::pair(d && d->file ? std::string_view(d->file->path) : std::string_view(), d ? d->token : 0); };
        std::vector<std::pair<std::string_view, uint32_t>> unnamed;
        for (auto& [d, ty] : instanceArgs->pairs)
          if (nameOf(d) == UINT32_MAX)
            unnamed.push_back(writtenAt(d));
        std::sort(unnamed.begin(), unnamed.end());
        unnamed.erase(std::unique(unnamed.begin(), unnamed.end()), unnamed.end());
        std::vector<std::string> printed;
        for (auto& [d, ty] : instanceArgs->pairs)
        {
          uint32_t name = nameOf(d);
          size_t rank = std::lower_bound(unnamed.begin(), unnamed.end(), writtenAt(d)) - unnamed.begin();
          std::string key = name != UINT32_MAX ? std::string(symbols.name(name)) : "#" + std::to_string(rank);
          printed.push_back(key + "=" + types.toString(ty, &symbols, true));
        }
        std::sort(printed.begin(), printed.end());
        for (uint32_t element : expansionTrail)
          printed.push_back("..." + std::to_string(element)); // (after the sorted arguments, outermost first)
        uint64_t h = 1469598103934665603ull;
        for (const std::string& p : printed)
          for (unsigned char c : p + ";")
            h = (h ^ c) * 1099511628211ull;
        instance = int64_t(h ? h : 1);
      }
      uint32_t element = expansionTrail.empty() ? 0 : expansionTrail.back() + 1;
      const Ty* lambdaTy = types.lambda(result, Span<const Ty*>{params.data(), uint32_t(params.size())}, l->closure, instance, element);
      if (instance != 0)
      {
        std::lock_guard lock(impl.lambdaInstanceSubstMutex);
        if (!impl.lambdaInstanceSubsts.count(lambdaTy))
          impl.lambdaInstanceSubsts.emplace(lambdaTy, *instanceArgs);
      }
      if (generic && !closuresKept)
      {
        Impl::LambdaEnv env;
        env.lambda = l;
        env.locals = std::move(environment);
        env.scope = scope;
        env.thisType = thisType;
        if (activeSubst)
          env.subst = *activeSubst;
        // In the pattern the code generator types for one element: its packs bound to that element, as typeOfExpansion's
        // walk binds them for the instance's walk, so that the call operator's instances are typed alike whichever walk
        // recorded the closure last (the two make one closure type for the element).
        if (elementPacks && !elementPacks->empty() && inElementPattern && !expansionTrail.empty())
          for (Subst::Pair& p : env.subst.pairs)
            if (std::find(elementPacks->begin(), elementPacks->end(), p.param) != elementPacks->end() && p.type && p.type->kind == TyKind::Pack &&
                elementIndex < p.type->args.size())
              p.type = p.type->args[elementIndex];
        env.tokens = &tokens;
        env.text = text;
        env.file = file ? file : lambdaFile;
        env.depth = instantiationDepth;
        std::lock_guard lock(impl.lambdaEnvMutex);
        impl.lambdaEnvs[lambdaTy] = std::move(env);
      }
      if ((thisReferenceWarningsOn() || (file && file->thisReference)) && file && !file->isImported && !probing)
        noteDefaultCaptureOfThis(l); // (after the body's walk: its names resolved, members among them)
      return record(e, lambdaTy);
    }
    case NodeKind::BraceInitExpr:
      walkExprs(static_cast<BraceInitExpr*>(e)->args);
      if (static_cast<BraceInitExpr*>(e)->text)
        if (const Ty* text = impl.textType())
          return record(e, text); // a call's arguments packed for its Text parameter (packText)
      return record(e, unknown(Why::Unsupported));
    case NodeKind::ThrowExpr:
      walkExpr(static_cast<ThrowExpr*>(e)->operand);
      return record(e, types.voidType());
    case NodeKind::FunctionalCastExpr:
    {
      auto* c = static_cast<FunctionalCastExpr*>(e);
      if (c->type != std::exchange(initTypeWalked, nullptr)) // (a declaration's `T x(args)`: walked as its type, walkDecl)
        walkType(c->type);
      const Ty* operand = nullptr;
      for (Expr* a : c->args)
      {
        const Ty* at = walkExpr(a);
        if (a == c->args[0])
          operand = at;
      }
      const Ty* t = typeOf(c->type);
      if (t->kind == TyKind::Auto && c->args.size() == 1 && operand)
        t = types.decay(operand); // auto(x)
      if (c->args.size() == 1 && !c->braced)
        t = probedCast(t, operand); // `bool(instance)` in a requirement
      if (impl.isUndeducedClassTemplate(t) && impl.deducesClassArgs(c->type, scope, &locals, activeSubst, 0))
      {
        // `Pair(a, b)`, `Span(p, n)`, `Pair{a, b}` in an expression: the class's arguments from a
        // constructor, or from an aggregate's members (CTAD).
        Span<Expr*> args = c->args;
        if (c->braced && args.size() == 1 && args[0]->kind == NodeKind::BraceInitExpr)
          args = static_cast<BraceInitExpr*>(args[0])->args;
        std::vector<const Ty*> argTypes = argTypesOf(args);
        if (const Ty* deduced = impl.deduceClassArgs(t, argTypes))
          t = deduced;
        else if (const Ty* aggregate = c->braced ? impl.deduceAggregateArgs(t, argTypes) : nullptr)
          t = aggregate;
      }
      if (!c->args.empty())
      {
        // (`NamedFunction{set}`: the list's elements, for the aggregate's members or the constructor.)
        Span<Expr*> args = c->args;
        if (c->braced && args.size() == 1 && args[0]->kind == NodeKind::BraceInitExpr)
        {
          bindTemplateAddresses(args[0], t);
          args = static_cast<BraceInitExpr*>(args[0])->args;
        }
        bindOverloadSetsOfConstruction(t, args);
      }
      if (c->braced)
      {
        // (`P{.number = 2.5}`: by the names, where until 2026-11-25 the elements were checked by position, "a double does
        // not convert to std::String" for a temporary whose variable `P p{.number = 2.5};` was taken)
        if (c->args.size() == 1 && c->args[0] && c->args[0]->kind == NodeKind::BraceInitExpr)
          checkAggregateList(t, static_cast<BraceInitExpr*>(c->args[0])); // `Target{source}`
        else
          checkAggregateElements(t, c->args);
      }
      if (!c->braced)
      {
        arrangeConstructionByType(t, c->args, c->token); // `Build build(position, BuildMode::Forced);` (design.md 32)
        checkConstruction(t, c->args, c->token);
        packText(c->args, textConstructor(t, c->args), c->token); // `Problem("bad ", point)`, `Problem problem("bad ", point);`
      }
      else if (c->args.size() == 1 && c->args[0] && c->args[0]->kind == NodeKind::BraceInitExpr)
      {
        if (auto* list = static_cast<BraceInitExpr*>(c->args[0]); list->designators.empty() && !list->text)
        {
          packListText(list->args, t, c->token); // `Problem{4, "bad ", point}`
          checkListNarrowing(list->args, t); // `int{1.5}`, `Point{1.5, 2}`
        }
      }
      else
      {
        packListText(c->args, t, c->token);
        checkListNarrowing(c->args, t);
      }
      for (Expr* a : c->args)
        if (const Ty* failed = formedOnly(nullptr, a))
          return record(e, failed); // (`void(T::value)` of an int, while probing)
      // While probing or substituting, `T()` or `T{}` of a class whose constructors take no call without arguments is no
      // construction ([dcl.init] 7, 9, [class.default.ctor] 1): `decltype(T(), 1)` of a class with only a `Needs(int)`
      // (until 2026-11-10 it held, the construction without arguments left to codegen).
      if ((probing || substituting) && t && t->isKnown() && !types.isDependent(t))
      {
        bool noArguments = c->args.empty() || (c->braced && c->args.size() == 1 && c->args[0] && c->args[0]->kind == NodeKind::BraceInitExpr &&
                                               static_cast<BraceInitExpr*>(c->args[0])->args.empty());
        const Ty* k = types.unqualified(types.stripRef(t));
        if (noArguments && k->kind == TyKind::Class && !k->isBraceList() && !Impl::lambdaOf(k))
          if (impl.traitValue("isConstructible", {t}) == false)
            return record(e, unknown(Why::Overload));
      }
      return record(e, t);
    }
    case NodeKind::TypeidExpr:
    {
      auto* t = static_cast<TypeidExpr*>(e);
      size_t uses = functionNameUses.size();
      walkNode(t->operand);
      if (t->qualifiedName)
        bindFunctionNameUsesFrom(uses); // (`qualifiednameof(f)` of several functions f: their name)
      if (t->operand && uint8_t(t->operand->kind) <= uint8_t(NodeKind::PackType))
      {
        // typeid(Widget), or typeid(q) with q a variable the parser read as a type name.
        auto* n = t->operand->kind == NodeKind::NamedType ? static_cast<NamedType*>(t->operand) : nullptr;
        Lookup l = n ? lookupHere(n->name) : Lookup{};
        if (l.decl && (l.decl->kind == NodeKind::VariableDecl || l.decl->kind == NodeKind::ParamDecl) && !(l.decl->flags & DF_Typedef))
        {
          t->operandDecl = l.decl;
          t->operandType = impl.declaredTypeOf(l.decl, activeSubst, 0);
        }
        else
          t->operandType = typeOf(static_cast<Type*>(t->operand));
      }
      if (t->qualifiedName)
      {
        // `qualifiednameof(x)`: a string literal (design.md 8.3). Probed by a requirement, a type with no name to write makes
        // it not met (`if constexpr (requires { qualifiednameof(T); })`); built, the code generator reports it.
        if (probing)
        {
          const Ty* named = t->operandDecl || (t->operand && uint8_t(t->operand->kind) <= uint8_t(NodeKind::PackType)) ? t->operandType
                          : t->operand ? static_cast<Expr*>(t->operand)->ty : nullptr;
          named = named ? types.unqualified(types.stripRef(named)) : nullptr;
          std::string why;
          if (named && named->isKnown() && !types.isDependent(named) && (types.sourceName(named, impl.symbols, why), !why.empty()))
            return record(e, unknown(Why::Unsupported));
        }
        return record(e, types.pointer(types.qualified(types.charType(), true, false)));
      }
      if (Decl* info = impl.typeInfoDecl())
        return record(e, types.classType(info, {})); // the library's TypeInfo; the code generator fills in the name
      return record(e, unknown(Why::Unsupported));
    }
    case NodeKind::FoldExpr:
    {
      auto* f = static_cast<FoldExpr*>(e);
      // The fold the code generator emits for one element (or another fold while it does): its pattern
      // typed once, for that element; the fold's own type is the whole fold's, typed again after.
      bool once = elementPacks && !elementPacks->empty() && (typedForElement(f->lhs) || typedForElement(f->rhs));
      bool was = inElementPattern;
      if (once)
        inElementPattern = true;
      std::optional<ElementPacksAside> aside;
      if (!once)
        aside.emplace(*this, inElementPattern); // (a fold inside such a pattern: its packs whole)
      PatternScope foldPattern(*this, true);
      // (a lambda in the side that is the pattern, typed for the element: that element's closure, as foldType's
      // typeOfExpansion makes it; not one in the initial value, which is no part of the pattern)
      bool lhsPattern = once && (f->lhs == elementPattern || (f->rhs != elementPattern && f->lhs && packParamIn(f->lhs)));
      bool rhsPattern = once && !lhsPattern && f->rhs && (f->rhs == elementPattern || packParamIn(f->rhs));
      const Ty* l = nullptr;
      const Ty* r = nullptr;
      {
        TrailScope trail(*this, lhsPattern, elementIndex);
        l = walkExpr(f->lhs);
      }
      {
        TrailScope trail(*this, rhsPattern, elementIndex);
        r = walkExpr(f->rhs);
      }
      inElementPattern = was;
      if (!once)
        if (const Ty* folded = foldType(f, l, r))
          return record(e, folded);
      if (f->op == uint32_t(P::Comma))
        return record(e, types.voidType());
      const Ty* pattern = l ? l : r;
      const Ty* init = l && r ? (l->kind == TyKind::Pack ? r : l) : nullptr;
      if (pattern && pattern->kind == TyKind::Pack && pattern->args.empty())
      {
        // An empty pack: a binary fold is its initial value (`(xs + ... + 0)` of `[](auto... xs)`
        // called with none: an int, which was void), a unary && or || true or false.
        if (init && init->kind != TyKind::Pack)
          return record(e, init);
        if (f->op == uint32_t(P::AndAnd) || f->op == uint32_t(P::OrOr))
          return record(e, types.boolType());
      }
      if (pattern && pattern->kind == TyKind::Pack)
        pattern = pattern->args.empty() ? types.voidType() : pattern->args[0];
      return record(e, pattern ? pattern : types.unknown());
    }
    case NodeKind::RequiresExpr:
    {
      // `requires { t.save(); }`: true when every requirement is well-typed for the types at
      // hand, probed on a scratch walker so that the misses count in no statistic.
      auto* r = static_cast<RequiresExpr*>(e);
      ResolveStats scratch;
      Walker probe(impl, scratch, tokens, text);
      probe.scope = scope;
      probe.locals = locals;
      probe.activeSubst = activeSubst;
      probe.thisType = thisType;
      probe.probing = true;
      probe.probedFile = file ? file : probedFile;
      Impl::ProbedOperatorCalls operatorCalls; // (the operator functions it chooses, for their access)
      probe.probedOperatorCalls = &operatorCalls;
      // In a template's own walk (or a function that is no template): a name nothing declares, unless a call's arguments
      // depend on the parameters (argument-dependent lookup finds its function in an instance, or none: the requirement
      // false), is this walk's error. An instance's probe sees the arguments, no longer what depends on them.
      // (a requires-expression inside such a probe's: its names to the same walker, `requires requires { ... }`)
      std::vector<UndeclaredSeen> undeclared;
      if (!probing && !activeSubst && (file || probedFile))
        probe.undeclaredSink = &undeclared;
      else if (probing && undeclaredSink)
        probe.undeclaredSink = undeclaredSink;
      for (Decl* p : r->params)
      {
        // As the walk sees its type (`requires(const T& value)` in `[]<class T>(T) { ... }`, or
        // with `using T = L::ThePrototypeType;` in the lambda's body): the declaration's own
        // context sees neither a lambda's template parameters nor its body's aliases.
        auto* pd = static_cast<ParamDecl*>(p);
        probe.walkParam(pd);
        if (const Ty* walked = pd->type ? probe.typeOf(pd->type) : nullptr;
            walked && walked->isKnown() && !impl.containsAuto(walked) && !Impl::mentionsUnknown(walked))
          probe.locals.items.back().type = walked->kind == TyKind::Array ? types.decay(walked) : walked;
      }
      // Each requirement on a copy of its own, its names' access checked from where the
      // requires-expression is (Impl::namesOnlyAccessible): the function walked, its class and
      // the classes around it, as the instance it is (self).
      std::vector<Scope*> context;
      if (bodyOf)
        impl.accessContext(bodyOf, context);
      for (Scope* s = scope; s; s = s->parent)
        if (s->kind == ScopeKind::Class)
          context.push_back(s);
      const Ty* self = nullptr;
      if (activeSubst && bodyOf)
        if (Decl* cls = impl.owningClassOf(bodyOf); cls && cls->kind == NodeKind::ClassDecl)
          self = impl.substitute(impl.selfType(cls), *activeSubst);
      InstanceCopier copier(impl.instanceArena());
      bool satisfied = true;
      for (Type* t : r->typeRequirements)
      {
        Type* copy = copier.typeAlone(t);
        uint32_t errorsBefore = probe.probeErrors;
        probe.walkType(copy); // (its names resolved, for their access)
        // (`typename W<int>::Short` with W<int> no such member: a dependent member of a class that is not, namesMissingMember)
        if (const Ty* ty = probe.typeOf(copy); !ty || !ty->isKnown() || probe.probeErrors != errorsBefore || impl.namesMissingMember(ty, 0) ||
            (!impl.types.isDependent(ty) && !impl.namesOnlyAccessible(copy, bodyOf, context, self, &operatorCalls)))
          satisfied = false;
      }
      std::vector<const Ty*> resultTypes;
      bool dependent = false;
      for (size_t i = 0; i < r->requirements.size(); ++i)
      {
        Expr* copy = copier.expression(r->requirements[i]);
        uint32_t errorsBefore = probe.probeErrors;
        const Ty* ty = probe.walkExpr(copy);
        if (!ty || !ty->isKnown() || probe.probeErrors != errorsBefore || probe.namesFunctionsWithoutTarget(copy) ||
            (!impl.types.isDependent(ty) && !impl.namesOnlyAccessible(copy, bodyOf, context, self, &operatorCalls)))
          satisfied = false;
        else if (i < r->noexceptRequired.size() && r->noexceptRequired[i] && !impl.types.isDependent(ty) && !probe.inGenericTemplate())
        {
          // `{ t.size() } noexcept`: not satisfied when the expression is potentially-throwing ([expr.prim.req.compound]
          // 1.2); what canThrow does not decide yet is an error, never a guess.
          std::string unsupported;
          bool throws = probe.canThrow(copy, unsupported);
          if (!unsupported.empty() && file && !probing)
            impl.reportCheckerError(file, r->requirements[i]->token, "a compound requirement's noexcept does not decide " + unsupported + " yet");
          if (throws || !unsupported.empty())
            satisfied = false;
        }
        dependent = dependent || (ty && impl.types.isDependent(ty));
        resultTypes.push_back(ty ? argumentType(copy, ty, impl.types) : nullptr);
      }
      // The compound requirements' result constraints name concepts (reportConstraintNotConcept), in the walk that reports
      // what the requirements name: an undeclared name is the replay's below.
      if (probe.undeclaredSink)
        for (Type* t : r->resultConstraints)
          if (t && t->kind == NodeKind::NamedType)
          {
            auto* copy = static_cast<NamedType*>(copier.typeAlone(t));
            probe.walkType(copy);
            reportConstraintNotConcept(file ? file : probedFile, copy, false);
          }
      // The compound requirements' result constraints and the nested requirements (requirementsExtraHold).
      if (satisfied && !dependent && (!r->nested.empty() || std::any_of(r->resultConstraints.begin(), r->resultConstraints.end(), [](Type* t) { return t != nullptr; })))
      {
        Decl* owner = bodyOf ? static_cast<Decl*>(bodyOf) : nullptr;
        Subst none;
        if (owner)
          if (std::optional<bool> extra = impl.requirementsExtraHold(r, resultTypes, owner, activeSubst ? *activeSubst : none); extra && !*extra)
            satisfied = false;
      }
      // A nested requirement (`requires flag<T>;`), which requirementsExtraHold evaluates: its names, for the same errors.
      if (probe.undeclaredSink)
        for (Expr* n : r->nested)
          probe.walkExpr(copier.expression(n));
      replayingRequirements = true;
      for (const UndeclaredSeen& u : undeclared)
        reportUndeclared(u.name, u.token, nullptr, u.dependentCall);
      replayingRequirements = false;
      r->satisfied = satisfied;
      return record(e, types.boolType());
    }
    case NodeKind::ParenExpr:
      return record(e, walkExpr(static_cast<ParenExpr*>(e)->inner));
    default:
      return record(e, unknown(Why::Unsupported));
  }
}
