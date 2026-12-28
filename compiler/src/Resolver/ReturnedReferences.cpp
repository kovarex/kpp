// GlobalScope::Impl::Walker::checkDanglingReturn (its declaration in Walker.hpp): a returned reference or pointer to what
// ends when the function returns, a temporary, a local or a parameter taken by value, is an error, never a silent wrong
// answer. Judged by a return statement's own expressions, in a template's instance too: what a call returns a reference to
// is not followed into the function called (but the library's that give their argument back: std::move, std::min, ...),
// and an expression the walk does not know stays unjudged.
#include "GlobalScopeImpl.hpp"

namespace
{
const Expr* strip(const Expr* e)
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<const ParenExpr*>(e)->inner;
  return e;
}

// What a returned reference refers to that ends with the function: a local or a parameter (decl, under its name), or a
// temporary (its type). Neither: nothing known to end.
struct Ended
{
  const Decl* decl = nullptr;
  uint32_t symbol = UINT32_MAX;
  const Ty* temporary = nullptr;

  explicit operator bool() const { return this->decl || this->temporary; }
};
}

// (a member of the Walker, which may name GlobalScope's Impl)
struct GlobalScope::Impl::Walker::ReturnedReferences
{
public:
  explicit ReturnedReferences(Walker& w) : w(w), types(w.types) {}

  // What a reference to target given e refers to: e's own object where the reference binds it directly ([dcl.init.ref] 5:
  // its type or a base of it), else the temporary the conversion makes. target null: the reference's type is deduced from e.
  Ended bound(const Expr* e, const Ty* target, int depth = 0)
  {
    e = strip(e);
    if (!e || depth > 64)
      return {};
    if (e->kind == NodeKind::BraceInitExpr && target)
    {
      auto* list = static_cast<const BraceInitExpr*>(e);
      if (list->args.size() == 1 && !list->text && list->designators.empty() && this->known(strip(list->args[0])) &&
          this->direct(strip(list->args[0])->ty, target))
        return this->bound(list->args[0], target, depth + 1); // (`return {x};` binds x, [dcl.init.list] 3.9)
      return this->temporary(target);
    }
    if (!this->known(e))
      return {};
    if (!target)
      return stringLiteralArray(e, e->ty, types) ? Ended{} : this->object(e, depth + 1); // (`auto& f() { return "abc"; }`: its array)
    if (!this->judged(target))
      return {};
    const Ty* to = types.unqualified(types.stripRef(target));
    const Ty* from = types.unqualified(types.stripRef(e->ty));
    if (to->kind == TyKind::Function || from->kind == TyKind::Function || from->kind == TyKind::Void)
      return {};
    if (to->kind == TyKind::Array && from->kind != TyKind::Array)
      return {}; // (a string literal, an lvalue of its array)
    if (this->direct(e->ty, target))
      return this->object(e, depth + 1);
    if (from->kind == TyKind::Class && this->convertsToReference(from, 0))
      return {}; // (its conversion operator may give the object referred to)
    return this->temporary(target);
  }

  // What the pointer e points at.
  Ended pointed(const Expr* e, int depth = 0)
  {
    e = strip(e);
    if (!this->known(e) || depth > 64)
      return {};
    const Ty* t = types.unqualified(types.stripRef(e->ty));
    if (t->kind == TyKind::Array)
      return e->kind == NodeKind::LiteralExpr ? Ended{} : this->object(e, depth + 1); // (decayed: its first element's address)
    if (t->kind != TyKind::Pointer)
      return {};
    switch (e->kind)
    {
      case NodeKind::UnaryExpr:
      {
        auto* u = static_cast<const UnaryExpr*>(e);
        if (u->isKeyword || u->postfix || P(u->op) != P::Amp || u->call == OperatorCall::Function)
          return {};
        const Expr* operand = strip(u->operand);
        return this->known(operand) ? this->object(operand, depth + 1) : Ended{};
      }
      case NodeKind::BinaryExpr:
      {
        auto* b = static_cast<const BinaryExpr*>(e);
        if (b->isKeyword || b->call == OperatorCall::Function)
          return {};
        if (P(b->op) == P::Comma)
          return this->pointed(b->rhs, depth + 1);
        if (P(b->op) != P::Plus && P(b->op) != P::Minus)
          return {};
        Ended left = this->pointed(b->lhs, depth + 1); // `values + 1`
        return left || P(b->op) == P::Minus ? left : this->pointed(b->rhs, depth + 1);
      }
      case NodeKind::ConditionalExpr:
      {
        auto* c = static_cast<const ConditionalExpr*>(e);
        Ended then = this->pointed(c->then, depth + 1);
        return then ? then : this->pointed(c->else_, depth + 1);
      }
      case NodeKind::CastExpr:
        return this->pointed(static_cast<const CastExpr*>(e)->operand, depth + 1);
      case NodeKind::NamedCastExpr:
        return this->pointed(static_cast<const NamedCastExpr*>(e)->operand, depth + 1);
      case NodeKind::CallExpr:
      {
        auto* c = static_cast<const CallExpr*>(e);
        return this->libraryFunction(c) == "addressOf" && c->args.size() == 1 && this->known(strip(c->args[0])) ? this->object(strip(c->args[0]), depth + 1)
                                                                                                               : Ended{};
      }
      default:
        return {};
    }
  }

private:
  bool judged(const Ty* t) const { return t && t->isKnown() && t->kind != TyKind::Pack && !types.isDependent(t) && !Impl::mentionsUnknown(t); }
  bool known(const Expr* e) const { return e && this->judged(e->ty); }

  Ended temporary(const Ty* t) const
  {
    t = this->judged(t) ? types.unqualified(types.stripRef(t)) : nullptr;
    return t && t->kind != TyKind::Void ? Ended{nullptr, UINT32_MAX, t} : Ended{};
  }

  // Whether a reference to `to` binds an object of type `from` itself, no conversion's result.
  bool direct(const Ty* from, const Ty* to)
  {
    from = this->w.impl.unqualifiedDeep(types.stripRef(from));
    to = this->w.impl.unqualifiedDeep(types.stripRef(to));
    if (from == to || (from->kind == TyKind::Array && to->kind == TyKind::Array))
      return true;
    if (from->kind == TyKind::Class && to->kind == TyKind::Class)
      return this->w.impl.isBaseClass(to, from);
    while (from->kind == TyKind::Pointer && to->kind == TyKind::Pointer && from->inner && to->inner)
    {
      from = types.unqualified(from->inner); // (`const T* const&` of a T*: similar types)
      to = types.unqualified(to->inner);
    }
    return from == to;
  }

  // Whether a C-style cast of a `from` to a reference to `to` converts, as a static_cast does, rather than naming its bytes.
  bool castConverts(const Ty* from, const Ty* to)
  {
    from = types.unqualified(types.stripRef(from));
    to = types.unqualified(types.stripRef(to));
    return !this->direct(to, from) && this->w.impl.conversionRank(from, to) < Impl::NotViable;
  }

  // Whether the class cls, or a base of it, has a conversion operator giving a reference (or one a template declares).
  bool convertsToReference(const Ty* cls, int depth)
  {
    ClassDecl* def = cls->kind == TyKind::Class ? this->w.impl.classDefinition(cls) : nullptr;
    if (!def || depth > 8)
      return true; // (not known here)
    Subst own = this->w.impl.substFor(cls);
    for (Decl* m : membersRead(def))
    {
      if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Conversion))
        continue;
      if (!m->templateParams.empty())
        return true;
      const Ty* ft = this->w.impl.declaredTypeOf(m, own.pairs.empty() ? nullptr : &own, 0);
      if (!ft || ft->kind != TyKind::Function || !ft->inner || !ft->inner->isKnown() || ft->inner->isReference())
        return true;
    }
    std::vector<const Ty*> bases;
    if (this->w.impl.directBases(cls, def, bases))
      for (const Ty* b : bases)
        if (this->convertsToReference(types.unqualified(b), depth + 1))
          return true;
    return false;
  }

  // Whether d is an automatic variable or a parameter of the function or lambda whose body is walked: not of one around
  // it, whose variable a lambda's body names through its capture, nor the namespace's variable a block's `extern`
  // declaration names (an item of another's token: `extern RoadTypeInfo _roadtypes[ROADTYPE_END];`, which outlives the call).
  bool ownLocal(const Decl* d) const
  {
    const std::vector<LocalStack::Item>& items = this->w.locals.items;
    size_t first = this->w.lambdaReturns.empty() ? 0 : this->w.lambdaReturns.back().locals;
    if (!this->w.locals.classFrames.empty())
      first = std::max(first, this->w.locals.classFrames.back().floor);
    for (size_t i = items.size(); i-- > first;)
      if (items[i].decl == d)
        return items[i].token == UINT32_MAX;
    return false;
  }

  Ended variable(const NameExpr* n, int depth)
  {
    Decl* d = n->resolved;
    if (!d)
      return {};
    if (d->kind == NodeKind::EnumeratorDecl)
      return this->temporary(n->ty);
    if (d->kind == NodeKind::TemplateParamDecl) // (a constant; a class's, and what a reference parameter names, are objects of the program)
      return n->ty->isReference() || types.unqualified(n->ty)->kind == TyKind::Class ? Ended{} : this->temporary(n->ty);
    if ((d->kind != NodeKind::VariableDecl && d->kind != NodeKind::ParamDecl) || (d->flags & (DF_Static | DF_Extern | DF_ThreadLocal | DF_Typedef)) ||
        n->name.empty() || !this->ownLocal(d))
      return {};
    uint32_t symbol = n->name.last().symbol;
    if (d->kind == NodeKind::ParamDecl)
      return n->ty->isReference() || static_cast<ParamDecl*>(d)->isPack ? Ended{} : Ended{d, symbol};
    auto* v = static_cast<VariableDecl*>(d);
    if (!v->structuredBindings.empty())
    {
      // `auto [a, b] = pair;`: a part of the hidden copy, which `auto& [a, b]` has none of.
      const Ty* hidden = this->w.hiddenObjectType(v);
      return n->ty->isReference() || !hidden || hidden->isReference() ? Ended{} : Ended{d, symbol};
    }
    if (!n->ty->isReference())
      return Ended{d, symbol};
    return v->init ? this->bound(v->init, n->ty, depth + 1) : Ended{}; // `const T& r = make(); return r;`
  }

  // The object the expression e designates (e->ty known): the one it is a part of.
  Ended object(const Expr* e, int depth)
  {
    e = strip(e);
    if (!this->known(e) || depth > 64)
      return {};
    switch (e->kind)
    {
      case NodeKind::NameExpr:
        return this->variable(static_cast<const NameExpr*>(e), depth);
      case NodeKind::HeldExpr:
        return this->object(static_cast<const HeldExpr*>(e)->holder->inner, depth + 1);
      case NodeKind::MemberExpr:
      {
        auto* m = static_cast<const MemberExpr*>(e);
        bool field = m->dynamicMember || (m->resolved && m->resolved->kind == NodeKind::VariableDecl && !(m->resolved->flags & (DF_Static | DF_Typedef)));
        if (!field || e->ty->isReference())
          return {};
        if (m->resolved && static_cast<VariableDecl*>(m->resolved)->bitfield)
          return this->temporary(e->ty); // (a reference binds a copy of a bit field)
        if (P(m->op) == P::Dot)
          return this->object(m->base, depth + 1);
        return P(m->op) == P::Arrow ? this->pointed(m->base, depth + 1) : Ended{};
      }
      case NodeKind::IndexExpr:
      {
        auto* i = static_cast<const IndexExpr*>(e);
        const Expr* base = strip(i->base);
        if (!this->known(base))
          return {};
        const Ty* b = types.unqualified(types.stripRef(base->ty));
        if (b->kind == TyKind::Array)
          return this->object(base, depth + 1);
        if (b->kind == TyKind::Pointer)
          return this->pointed(base, depth + 1);
        if (b->kind == TyKind::Class && !i->callee && this->w.typedUnionOf(b))
          return this->object(base, depth + 1); // `u[tag]`
        return b->kind == TyKind::Class && i->callee ? this->result(e) : Ended{};
      }
      case NodeKind::UnaryExpr:
      {
        auto* u = static_cast<const UnaryExpr*>(e);
        if (u->implicitThis || u->isKeyword)
          return {};
        if (u->call == OperatorCall::Function)
        {
          // An Optional holds its value itself: `*makeOptional()`, and what `a?->b ?: c` reads of the copy `?->` gives.
          const Expr* operand = strip(u->operand);
          const Ty* o = P(u->op) == P::Star && !u->postfix && this->known(operand) ? types.unqualified(types.stripRef(operand->ty)) : nullptr;
          if (o && o->kind == TyKind::Class && o->decl && o->decl == this->w.impl.optionalDecl() && !o->args.empty() && o->args[0] && !o->args[0]->isReference())
            return this->object(operand, depth + 1);
          return this->result(e);
        }
        if (u->postfix)
          return P(u->op) == P::PlusPlus || P(u->op) == P::MinusMinus ? this->result(e) : Ended{};
        switch (P(u->op))
        {
          case P::Star:
            return this->pointed(u->operand, depth + 1);
          case P::PlusPlus: case P::MinusMinus:
            return this->object(u->operand, depth + 1);
          case P::Plus: case P::Minus: case P::Tilde: case P::Bang: case P::Amp:
            return this->result(e);
          default:
            return {};
        }
      }
      case NodeKind::BinaryExpr:
      {
        auto* b = static_cast<const BinaryExpr*>(e);
        if (b->isKeyword || b->call == OperatorCall::Function || b->call == OperatorCall::Rewritten)
          return this->result(e);
        switch (P(b->op))
        {
          case P::Comma:
            return this->object(b->rhs, depth + 1);
          case P::DotStar:
            return b->called || e->ty->isReference() ? Ended{} : this->object(b->lhs, depth + 1);
          case P::ArrowStar:
            return b->called || e->ty->isReference() ? Ended{} : this->pointed(b->lhs, depth + 1);
          case P::Assign: case P::PlusAssign: case P::MinusAssign: case P::StarAssign: case P::SlashAssign: case P::PercentAssign:
          case P::AmpAssign: case P::PipeAssign: case P::CaretAssign: case P::ShlAssign: case P::ShrAssign:
            return isLvalueExpression(e) ? this->object(b->lhs, depth + 1) : Ended{};
          default:
            return this->result(e);
        }
      }
      case NodeKind::ConditionalExpr:
      {
        auto* c = static_cast<const ConditionalExpr*>(e);
        if (c->else_ && c->else_->kind == NodeKind::DefaultValueExpr)
          return this->temporary(e->ty); // `a?->b` is a value whatever b is (design.md 23a)
        Ended then = this->bound(c->then ? c->then : c->cond, e->ty, depth + 1);
        return then ? then : this->bound(c->else_, e->ty, depth + 1);
      }
      case NodeKind::CastExpr:
        return e->ty->isReference() ? this->castObject(e, static_cast<const CastExpr*>(e)->operand, depth) : this->temporary(e->ty);
      case NodeKind::NamedCastExpr:
      {
        auto* c = static_cast<const NamedCastExpr*>(e);
        if (!e->ty->isReference())
          return this->temporary(e->ty);
        if (c->castKind != Kw::static_cast_ && c->operand && stringLiteralArray(c->operand, c->operand->ty, types))
          return {};
        // (a static_cast may make a temporary, or go down to a derived class; the others name the operand's object)
        bool converts = c->castKind == Kw::static_cast_ && this->known(strip(c->operand)) && !this->direct(e->ty, strip(c->operand)->ty);
        return converts ? this->bound(c->operand, e->ty, depth + 1) : this->object(c->operand, depth + 1);
      }
      case NodeKind::FunctionalCastExpr:
      {
        auto* c = static_cast<const FunctionalCastExpr*>(e);
        if (!e->ty->isReference())
          return this->temporary(e->ty);
        if (const Expr* operand = castByName(e)) // `decltype((x))(y)`
          return this->castObject(e, operand, depth);
        return c->args.size() == 1 ? this->bound(c->args[0], e->ty, depth + 1) : Ended{};
      }
      case NodeKind::CallExpr:
      {
        auto* c = static_cast<const CallExpr*>(e);
        if (!e->ty->isReference())
          return this->temporary(e->ty);
        if (const Expr* operand = castByName(e)) // `T(x)` with T naming a reference type
          return this->castObject(e, operand, depth);
        // The library's functions that give back a reference to an argument.
        std::string_view name = this->libraryFunction(c);
        size_t given = name == "move" || name == "forward" || name == "asConst" ? 1
                       : name == "min" || name == "max"                           ? 2
                       : name == "clamp"                                          ? 3
                                                                                  : 0;
        if (c->args.size() < given || (given == 1 && c->args.size() != 1))
          return {}; // (std::move of a range, the algorithm)
        for (size_t i = 0; i < given; ++i)
          if (Ended ended = this->bound(c->args[i], e->ty, depth + 1))
            return ended;
        return {};
      }
      case NodeKind::LiteralExpr: case NodeKind::NameofExpr:
        return types.unqualified(types.stripRef(e->ty))->kind == TyKind::Array ? Ended{} : this->temporary(e->ty);
      case NodeKind::SizeofExpr: case NodeKind::NoexceptExpr: case NodeKind::RequiresExpr: case NodeKind::LambdaExpr:
      case NodeKind::NewExpr: case NodeKind::CallerExpr:
        return this->temporary(e->ty);
      default:
        return {};
    }
  }

  // What the C-style cast e of operand to a reference type names.
  Ended castObject(const Expr* e, const Expr* operand, int depth)
  {
    operand = strip(operand);
    if (!this->known(operand))
      return {};
    const Ty* text = stringLiteralArray(operand, operand->ty, types);
    if (text && this->w.impl.castNamesBytes(e->ty, types.lref(text)))
      return {}; // (`(const Header&)"abcd"`: the text's characters)
    // (a T&, or a class no conversion gives: another view of the operand's object)
    const bool view = (e->ty->kind == TyKind::LRef && !Impl::isConstObject(e->ty->inner)) || !this->castConverts(operand->ty, e->ty);
    return view ? this->object(operand, depth + 1) : this->bound(operand, e->ty, depth + 1);
  }

  // The result of an operator's function, or of a built-in operator giving a value.
  Ended result(const Expr* e) const { return e->ty->isReference() ? Ended{} : this->temporary(e->ty); }

  // The name of the function of namespace std that c calls; empty for another's.
  std::string_view libraryFunction(const CallExpr* c) const
  {
    const Expr* callee = strip(c->callee);
    Decl* d = callee && callee->kind == NodeKind::NameExpr ? static_cast<const NameExpr*>(callee)->resolved : nullptr;
    if (!d || d->kind != NodeKind::FunctionDecl || !d->parent || d->parent->kind != NodeKind::NamespaceDecl)
      return {};
    auto* f = static_cast<FunctionDecl*>(d);
    uint32_t space = static_cast<NamespaceDecl*>(d->parent)->name;
    if (f->name.empty() || f->name.last().special || f->name.last().symbol == UINT32_MAX || space == UINT32_MAX || this->w.symbols.name(space) != "std")
      return {};
    return this->w.symbols.name(f->name.last().symbol);
  }

  Walker& w;
  TypeTable& types;
};

auto GlobalScope::Impl::Walker::checkDanglingReturn(Expr* value, const Ty* t, const Ty* declared, bool isDecltype) -> void
{
  if (!value || probing || retypingElements || !file || file->isImported || (declared && !impl.containsAuto(declared) && types.isDependent(declared)))
    return;
  bool deduced = !declared || impl.containsAuto(declared);
  if (isDecltype)
    declared = decltypeOf(value, t);
  else if (deduced && (!declared || !declared->isReference()))
    declared = t && t->isKnown() ? types.decay(types.unqualified(types.stripRef(t))) : nullptr; // (`auto`: a value)
  bool reference = declared && declared->isReference();
  if (!declared || (!declared->isKnown() && !(deduced && reference)))
    return;
  if (!reference && types.unqualified(declared)->kind != TyKind::Pointer)
    return;
  const Expr* returned = strip(value);
  if (!reference && returned->kind == NodeKind::BraceInitExpr && static_cast<const BraceInitExpr*>(returned)->args.size() == 1)
    returned = strip(static_cast<const BraceInitExpr*>(returned)->args[0]); // `return {&x};`
  ReturnedReferences references(*this);
  Ended ended = reference ? references.bound(returned, deduced ? nullptr : declared) : references.pointed(returned);
  if (!ended)
    return;
  // A value given to a non-const reference is no lvalue, checkTemporaryBound's error.
  if (ended.temporary && declared->kind == TyKind::LRef && !Impl::isConstObject(declared->inner) && t)
    if (const Ty* given = argumentType(value, t, types); !given || given->kind != TyKind::LRef)
      return;
  std::string what = ended.temporary                                  ? "a temporary (" + types.toString(ended.temporary, &impl.symbols) + ")"
                     : ended.decl->kind == NodeKind::ParamDecl ? "the parameter " + std::string(symbols.name(ended.symbol))
                                                                      : "the local " + std::string(symbols.name(ended.symbol));
  std::string message = std::string("this returns a ") + (reference ? "reference" : "pointer") + " to " + what +
                        ", which ends when the function returns: return it by value, or what outlives the call";
  if (activeSubst)
    reportInInstance(strip(value)->token, message);
  else
    impl.reportCheckerError(file, strip(value)->token, message);
}
