// struct Emitter's members: function definitions and startup globals; their declarations in
// FunctionDefinitions.hpp, part of the struct's body in Codegen/Emitter.hpp. A translation unit of
// its own since 2026-11-05 (codegen.cpp split, stage 2), moved without a change.
#include "Emitter.hpp"

// Whether a function type is one of the forms C++ gives main, which the program's entry calls
// (emitEntry): int() or int(int, char**), wmain's int(int, wchar_t**), const anywhere in the
// pointers (as C++ compilers take it). Another (main(int), the environment's main(int, char**,
// char**)) was called with no arguments, by register luck at -O0 and with none in a release build.
static bool entryForm(const Ty* ft, bool wide)
{
  auto isInt = [](const Ty* t) { return t && t->kind == TyKind::Int && t->bits == 32 && !t->isUnsigned && t->count == 0; };
  auto pointee = [](const Ty* t) -> const Ty* { return t && (t->kind == TyKind::Pointer || t->kind == TyKind::Array) ? t->inner : nullptr; };
  if (!isInt(ft->inner) || ft->variadic)
    return false;
  if (ft->args.size() == 0)
    return true;
  if (ft->args.size() != 2 || !isInt(ft->args[0]))
    return false;
  const Ty* c = pointee(pointee(ft->args[1]));
  return c && c->kind == TyKind::Char && (wide ? c->count == 1 : c->bits == 8 && c->count == 0 && !c->isUnsigned);
}

auto codegen::Emitter::retypedPerElement(FunctionDecl* f) -> bool
{
  for (Decl* p = f; p; p = p->parent)
    for (Decl* tp : p->templateParams)
      if (tp->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(tp)->isPack)
        return true;
  if (!f->body || (f->body->kind == NodeKind::BlockStmt && static_cast<BlockStmt*>(f->body)->noForConstexpr))
    return false;
  // In a lambda's body too for an instantiation's copy, which other threads read (a lambda's `for
  // constexpr` retypes the function it is written in); a plain function's own nodes are retyped in
  // place there, as they were (its private copy's walks, with no arguments, gave the lambda's
  // variable the type of the last element's walk: templates/for_constexpr_in_lambda_of_function).
  auto [it, added] = forConstexprIn.try_emplace(f->body, false); // (by body: a compile server's edit grafts a new one)
  if (added)
    it->second = containsForConstexpr(f->body, (f->attributes & ATTR_InstanceCopy) != 0);
  return it->second;
}

auto codegen::Emitter::containsForConstexpr(Node* n, bool intoLambdas, int depth) -> bool
{
  if (!n || depth > 256)
    return false;
  auto in = [&](Node* c) { return containsForConstexpr(c, intoLambdas, depth + 1); };
  auto any = [&](Span<Expr*> es)
  {
    for (Expr* e : es)
      if (in(e))
        return true;
    return false;
  };
  switch (n->kind)
  {
    case NodeKind::ForConstexprStmt: return true;
    case NodeKind::BlockStmt:
      if (static_cast<BlockStmt*>(n)->noForConstexpr)
        return false;
      for (Stmt* inner : static_cast<BlockStmt*>(n)->stmts)
        if (in(inner))
          return true;
      return false;
    case NodeKind::ExprStmt: return in(static_cast<ExprStmt*>(n)->expr);
    case NodeKind::DeclStmt:
      for (Decl* d : static_cast<DeclStmt*>(n)->decls)
        if (in(d))
          return true;
      return false;
    case NodeKind::VariableDecl: return in(static_cast<VariableDecl*>(n)->init); // (a condition that declares)
    case NodeKind::IfStmt:
    {
      auto* i = static_cast<IfStmt*>(n);
      return in(i->init) || in(i->cond) || in(i->then) || in(i->else_);
    }
    case NodeKind::ForStmt:
    {
      auto* f = static_cast<ForStmt*>(n);
      return in(f->init) || in(f->cond) || in(f->step) || in(f->body);
    }
    case NodeKind::RangeForStmt: return in(static_cast<RangeForStmt*>(n)->range) || in(static_cast<RangeForStmt*>(n)->body);
    case NodeKind::WhileStmt: return in(static_cast<WhileStmt*>(n)->cond) || in(static_cast<WhileStmt*>(n)->body);
    case NodeKind::DoStmt: return in(static_cast<DoStmt*>(n)->body) || in(static_cast<DoStmt*>(n)->cond);
    case NodeKind::SwitchStmt:
    {
      auto* s = static_cast<SwitchStmt*>(n);
      return in(s->init) || in(s->cond) || in(s->body);
    }
    case NodeKind::ReturnStmt: return in(static_cast<ReturnStmt*>(n)->value);
    case NodeKind::TryStmt:
    {
      auto* t = static_cast<TryStmt*>(n);
      if (in(t->body))
        return true;
      for (const TryStmt::Handler& h : t->handlers)
        if (in(h.body))
          return true;
      return false;
    }
    // A lambda's body is the function's nodes too (emitLambda retypes the function for it), and so
    // is whatever holds a lambda.
    case NodeKind::LambdaExpr:
    {
      if (!intoLambdas)
        return false;
      auto* l = static_cast<LambdaExpr*>(n);
      for (const LambdaCapture& c : l->captures)
        if (in(c.init))
          return true;
      return in(l->body);
    }
    case NodeKind::CallExpr: return in(static_cast<CallExpr*>(n)->callee) || any(static_cast<CallExpr*>(n)->args);
    case NodeKind::IndexExpr: return in(static_cast<IndexExpr*>(n)->base) || any(static_cast<IndexExpr*>(n)->args);
    case NodeKind::MemberExpr: return in(static_cast<MemberExpr*>(n)->base);
    case NodeKind::UnaryExpr: return in(static_cast<UnaryExpr*>(n)->operand);
    case NodeKind::BinaryExpr: return in(static_cast<BinaryExpr*>(n)->lhs) || in(static_cast<BinaryExpr*>(n)->rhs);
    case NodeKind::ConditionalExpr:
    {
      auto* c = static_cast<ConditionalExpr*>(n);
      return in(c->cond) || in(c->then) || in(c->else_);
    }
    case NodeKind::CastExpr: return in(static_cast<CastExpr*>(n)->operand);
    case NodeKind::NamedCastExpr: return in(static_cast<NamedCastExpr*>(n)->operand);
    case NodeKind::FunctionalCastExpr: return any(static_cast<FunctionalCastExpr*>(n)->args);
    case NodeKind::NewExpr: return any(static_cast<NewExpr*>(n)->placement) || any(static_cast<NewExpr*>(n)->args);
    case NodeKind::BraceInitExpr: return any(static_cast<BraceInitExpr*>(n)->args);
    case NodeKind::ThrowExpr: return in(static_cast<ThrowExpr*>(n)->operand);
    case NodeKind::ParenExpr: return in(static_cast<ParenExpr*>(n)->inner);
    case NodeKind::FoldExpr: return in(static_cast<FoldExpr*>(n)->lhs) || in(static_cast<FoldExpr*>(n)->rhs);
    default: return false;
  }
}

// The parameters a function's code only reads (Emitter::onlyReadParameters): each use of one takes its value, as it is or
// converted, and is never a place: one written, bound to a reference, whose address is taken, or that a member function is
// called on. A use this walk does not know is taken for a place: its parameter keeps its slot's loads.
namespace
{
struct ParameterReads
{
  // Whether a value of type t is a scalar passed whole: a number, a bool, a character, an enumeration or a pointer; never a
  // class, an array, a reference or a volatile value.
  static bool scalar(const Ty* t)
  {
    if (!t || t->isVolatile)
      return false;
    switch (t->kind)
    {
      case TyKind::Bool: case TyKind::Char: case TyKind::Int: case TyKind::Float: case TyKind::Enum: case TyKind::Pointer:
        return true;
      default:
        return false;
    }
  }

  // x's type as the walk gave it, under the template arguments of the function emitted (Emitter::withCurrentArgs).
  const Ty* typeOf(Expr* x) const { return x && x->ty ? e.withCurrentArgs(x->ty) : nullptr; }

  // Whether x is a number, a pointer or nullptr in the function emitted: an operator no walk decided on such operands is
  // the built-in one (no operator function takes only these), as the code generator finds.
  bool plain(Expr* x) const
  {
    const Ty* t = typeOf(x);
    if (!t || !t->isKnown() || e.types.isDependent(t))
      return false;
    t = e.types.unqualified(e.types.stripRef(t));
    return t->isArithmetic() || t->kind == TyKind::Pointer || t->kind == TyKind::Nullptr;
  }

  // Whether x is read where it is converted to t: t a scalar taken by value; an enumeration only from a number or another
  // enumeration (from any other value a kpp enum's constructor may build it, Emitter::enumConstructs).
  bool converts(const Ty* t, Expr* x) const
  {
    if (!t || !t->isKnown() || t->isReference())
      return false;
    t = e.types.unqualified(t);
    if (!scalar(t))
      return false;
    if (t->kind != TyKind::Enum)
      return true;
    const Ty* a = typeOf(x);
    a = a && a->isKnown() && !e.types.isDependent(a) ? e.types.unqualified(e.types.stripRef(a)) : nullptr;
    return a && (a->isArithmetic() || a->kind == TyKind::Enum);
  }

  // Whether x names a tracked parameter.
  bool named(Expr* x) const
  {
    return x && x->kind == NodeKind::NameExpr && tracked->count(static_cast<NameExpr*>(x)->resolved);
  }

  // Each name of a tracked parameter in n, which is not evaluated (a type, sizeof's operand), or only read.
  void readsIn(Node* n)
  {
    if (!n)
      return;
    forEachNodeExcept(n, [&](Node* x)
    {
      if (named(x->kind == NodeKind::NameExpr ? static_cast<Expr*>(x) : nullptr))
        reads.insert(x);
    }, [](Node* x) { return x->kind == NodeKind::FunctionDecl || x->kind == NodeKind::ClassDecl; });
  }

  // Whether x, as its context takes it (its value or its place), is a tracked parameter itself: through parentheses, a
  // condition's branches, a comma's right operand. What the walk reads for a context that depends on x's own type.
  bool namesTracked(Expr* x, int steps = 0) const
  {
    while (x && x->kind == NodeKind::ParenExpr)
      x = static_cast<ParenExpr*>(x)->inner;
    if (!x || steps > 64)
      return false;
    switch (x->kind)
    {
      case NodeKind::NameExpr:
        return named(x);
      case NodeKind::ConditionalExpr:
      {
        auto* c = static_cast<ConditionalExpr*>(x);
        return (!c->then && namesTracked(c->cond, steps + 1)) || (c->then && c->then->kind == NodeKind::HeldExpr && namesTracked(c->cond, steps + 1)) ||
               namesTracked(c->then, steps + 1) || namesTracked(c->else_, steps + 1);
      }
      case NodeKind::BinaryExpr:
        return P(static_cast<BinaryExpr*>(x)->op) == P::Comma && namesTracked(static_cast<BinaryExpr*>(x)->rhs, steps + 1);
      default:
        return false;
    }
  }

  // Whether the left operand of `a?->b` that a conditional holds (`(a) ? held->b : default`, the parser's) is read as a
  // pointer: the held value is the object of the chain's first `->`.
  static bool heldThroughArrow(Expr* x)
  {
    for (int steps = 0; x && steps < 256; ++steps)
      switch (x->kind)
      {
        case NodeKind::ParenExpr: x = static_cast<ParenExpr*>(x)->inner; break;
        case NodeKind::CallExpr: x = static_cast<CallExpr*>(x)->callee; break;
        case NodeKind::IndexExpr: x = static_cast<IndexExpr*>(x)->base; break;
        case NodeKind::UnaryExpr:
          if (!static_cast<UnaryExpr*>(x)->postfix)
            return false;
          x = static_cast<UnaryExpr*>(x)->operand;
          break;
        case NodeKind::MemberExpr:
        {
          auto* m = static_cast<MemberExpr*>(x);
          if (m->base && m->base->kind == NodeKind::HeldExpr)
            return m->op == P::Arrow;
          x = m->base;
          break;
        }
        default:
          return false;
      }
    return false;
  }

  // The function a call gives its arguments to, as far as the walk knows it: the type its parameters' types come from (a
  // declaration's as declared, a pointer's, a closure's), and for a declaration called, the declaration and the template
  // arguments the call deduced for the declaration's own template parameters.
  struct Callee
  {
    const Ty* type = nullptr; // TyKind::Function or TyKind::Lambda; null where the walk does not know it
    FunctionDecl* function = nullptr;
    Span<const Ty*> templateArgs;
    bool currentInstance = false; // a member of the class instance emitted now, called on an object of that instance
  };

  Callee functionCallee(FunctionDecl* f) const
  {
    const Ty* t = f ? e.global.typeOfDecl(f) : nullptr;
    return {t && t->kind == TyKind::Function ? t : nullptr, f, {}, false};
  }

  // Whether f, a member function, is called on an object of the class instance whose code is emitted now (`this.add(n)`):
  // its parameters' types are then as the function emitted sees them.
  bool ofCurrentInstance(Expr* callee, FunctionDecl* f) const
  {
    if (callee->kind != NodeKind::MemberExpr || !e.currentClassTy || e.global.owningClass(f) != e.currentClassTy->decl)
      return false;
    auto* m = static_cast<MemberExpr*>(callee);
    const Ty* object = typeOf(m->base);
    if (!object || !object->isKnown())
      return false;
    object = e.types.unqualified(e.types.stripRef(object));
    if (m->op != P::Dot)
    {
      if (m->op != P::Arrow || object->kind != TyKind::Pointer || !object->inner)
        return false;
      object = e.types.unqualified(object->inner);
    }
    return object == e.types.unqualified(e.currentClassTy);
  }

  Callee callee(CallExpr* c) const
  {
    Expr* x = c->callee;
    while (x && x->kind == NodeKind::ParenExpr)
      x = static_cast<ParenExpr*>(x)->inner;
    if (!x)
      return {};
    Decl* g = c->callOperator                    ? c->callOperator
              : x->kind == NodeKind::NameExpr   ? static_cast<NameExpr*>(x)->resolved
              : x->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(x)->resolved
                                                : nullptr;
    if (g && g->kind == NodeKind::FunctionDecl)
    {
      auto* f = static_cast<FunctionDecl*>(g);
      Callee out = functionCallee(f);
      if (!c->callOperator)
      {
        out.templateArgs = c->templateArgs();
        out.currentInstance = ofCurrentInstance(x, f);
      }
      return out;
    }
    if (c->callOperator || (g && g->kind != NodeKind::VariableDecl && g->kind != NodeKind::ParamDecl))
      return {};
    // (a pointer to a function, a closure: the type of the callee's value)
    const Ty* t = typeOf(x);
    if (!t || !t->isKnown())
      return {};
    t = e.types.unqualified(e.types.stripRef(t));
    if (t->kind == TyKind::Pointer && t->inner)
      t = e.types.unqualified(t->inner);
    if (t->kind == TyKind::Function || (t->kind == TyKind::Lambda && !codegen::Emitter::isGenericLambda(t)))
      return {t, nullptr, {}, false};
    return {};
  }

  // The type of parameter i of c as the walk knows it for this call: its declared one where that depends on no template
  // parameter; one of the function's own template parameters as the call deduced it; a pointer, whatever it points to;
  // under the arguments of the function emitted for a member of the class instance emitted now. Null for any other: a
  // parameter of another instance's member (`Box<i32&>::set(T)` called in Box<i32>'s code binds a reference), or one of a
  // closure or a pointer's type that names a template parameter.
  const Ty* parameterType(const Callee& c, size_t i) const
  {
    const Ty* p = c.type->args[i];
    if (!p || !p->isKnown())
      return nullptr;
    if (!e.types.isDependent(p))
      return p;
    const Ty* u = e.types.unqualified(p);
    if (u->kind == TyKind::Param && c.function)
      for (size_t k = 0; k < c.function->templateParams.size(); ++k)
        if (c.function->templateParams[k] == u->decl)
          return k < c.templateArgs.size() && c.templateArgs[k] ? e.withCurrentArgs(c.templateArgs[k]) : nullptr;
    if (u->kind == TyKind::Pointer)
      return u;
    return c.currentInstance ? e.withCurrentArgs(p) : nullptr;
  }

  // Whether parameter i of c takes arg by value as a scalar: a C function's variadic one too. An argument at or past a
  // parameter pack's place is one of its elements, whatever the pack's pattern (`T&... v` binds each); a function's type
  // is variadic for an unexpanded pack too, so one with no pack is C's only where the function says `...` (DF_Variadic)
  // or the type names no template parameter.
  bool byValue(const Callee& c, size_t i, Expr* arg) const
  {
    if (c.function)
      for (size_t k = 0; k < c.function->params.size() && k <= i; ++k)
        if (c.function->params[k]->kind != NodeKind::ParamDecl || static_cast<ParamDecl*>(c.function->params[k])->isPack)
          return false;
    if (i >= c.type->args.size())
      return c.type->kind == TyKind::Function && c.type->variadic &&
             (c.function ? (c.function->flags & DF_Variadic) != 0 : !e.types.isDependent(c.type));
    return converts(parameterType(c, i), arg);
  }

  // A call's arguments, in the order of its parameters (the checker's, design.md 32) from parameter `first` on, each read
  // where its parameter takes it by value as a scalar; the callee asked only where an argument is a tracked parameter itself.
  template<typename Make>
  void arguments(Span<Expr*> args, Make&& make, size_t first = 0)
  {
    bool direct = false, expands = false;
    for (Expr* a : args)
    {
      direct = direct || namesTracked(a);
      expands = expands || e.isPackExpansion(a);
    }
    Callee c;
    if (direct && !expands)
      c = make();
    for (size_t i = 0; i < args.size(); ++i)
      expr(args[i], c.type && byValue(c, first + i, args[i]));
  }

  // x, whose value is read (read) or which is a place: written, bound to a reference, its address taken, an object a member
  // function is called on, or used in a way the walk does not know.
  void expr(Expr* x, bool read)
  {
    if (!x || depth > 400)
      return; // (its names are not read: their parameters keep their slots' loads)
    ++depth;
    switch (x->kind)
    {
      case NodeKind::NameExpr:
        if (named(x))
          (read ? reads : places).insert(x);
        break;
      case NodeKind::ParenExpr:
        expr(static_cast<ParenExpr*>(x)->inner, read);
        break;
      case NodeKind::BinaryExpr:
        binary(static_cast<BinaryExpr*>(x), read);
        break;
      case NodeKind::UnaryExpr:
      {
        auto* u = static_cast<UnaryExpr*>(x);
        P op = P(u->op);
        bool builtin = u->call == OperatorCall::Builtin || (u->call == OperatorCall::Undecided && plain(u->operand));
        expr(u->operand, !u->isKeyword && !u->postfix && builtin && (op == P::Minus || op == P::Plus || op == P::Bang || op == P::Tilde || op == P::Star));
        break;
      }
      case NodeKind::ConditionalExpr:
      {
        // The condition is read; `a ?: b`'s a is the value too, as `then` holds it (C's form: no `then`); `a?->b`'s a is
        // the pointer the chain reads.
        auto* c = static_cast<ConditionalExpr*>(x);
        bool holds = c->cond && c->cond->kind == NodeKind::ParenExpr && static_cast<ParenExpr*>(c->cond)->holds;
        bool cond = !c->then ? read : !holds ? true : c->then->kind == NodeKind::HeldExpr ? read : heldThroughArrow(c->then);
        expr(c->cond, cond);
        expr(c->then, read);
        expr(c->else_, read);
        break;
      }
      case NodeKind::MemberExpr:
      {
        auto* m = static_cast<MemberExpr*>(x);
        expr(m->base, !m->dynamicMember && (m->op == P::Arrow || m->op == P::SafeArrow)); // (a pointer read; `.`'s object a place)
        expr(m->dynamicMember, false);
        break;
      }
      case NodeKind::IndexExpr:
      {
        auto* ix = static_cast<IndexExpr*>(x);
        const Ty* base = typeOf(ix->base);
        base = base && base->isKnown() ? e.types.unqualified(e.types.stripRef(base)) : nullptr;
        if (!ix->callee && base && (base->kind == TyKind::Pointer || base->kind == TyKind::Array))
        {
          expr(ix->base, base->kind == TyKind::Pointer); // (an array is a place, as its element is)
          for (Expr* a : ix->args)
            expr(a, true);
          break;
        }
        expr(ix->base, false);
        if (ix->callee)
          arguments(ix->args, [&] { return functionCallee(ix->callee); });
        else
          for (Expr* a : ix->args)
            expr(a, false);
        break;
      }
      case NodeKind::CallExpr:
      {
        auto* c = static_cast<CallExpr*>(x);
        expr(c->callee, true); // (a pointer to a function read; a member function's object as its MemberExpr has it)
        arguments(c->args, [&] { return callee(c); });
        break;
      }
      case NodeKind::CastExpr:
      case NodeKind::NamedCastExpr:
      {
        // A value converted (a dynamic_cast's pointer read), or discarded (`(void)x`); a reference cast is a place.
        bool namedCast = x->kind == NodeKind::NamedCastExpr;
        Type* to = namedCast ? static_cast<NamedCastExpr*>(x)->type : static_cast<CastExpr*>(x)->type;
        Expr* operand = namedCast ? static_cast<NamedCastExpr*>(x)->operand : static_cast<CastExpr*>(x)->operand;
        const Ty* t = typeOf(x);
        bool value = to && to->kind != NodeKind::LRefType && to->kind != NodeKind::RRefType && t && t->isKnown() && !t->isReference() &&
                     (scalar(e.types.unqualified(t)) || t->kind == TyKind::Void);
        readsIn(to);
        expr(operand, value);
        break;
      }
      case NodeKind::FunctionalCastExpr:
      {
        // `T(a)`, and `T{a}`, whose list holds a: its one value converted.
        auto* f = static_cast<FunctionalCastExpr*>(x);
        readsIn(f->type);
        Span<Expr*> args = f->args;
        if (args.size() == 1 && args[0]->kind == NodeKind::BraceInitExpr)
        {
          auto* b = static_cast<BraceInitExpr*>(args[0]);
          if (!b->text && b->designators.empty() && b->indexes.empty())
            args = b->args;
        }
        bool one = args.size() == 1 && converts(typeOf(x), args[0]);
        for (Expr* a : args)
          expr(a, one);
        break;
      }
      case NodeKind::BraceInitExpr:
      {
        auto* b = static_cast<BraceInitExpr*>(x);
        if (b->text)
        {
          // A Text's pieces (Emitter::textTemporary): each bound to the library's thunk for its type, which reads a number,
          // a character or a pointer; an enumeration's prints through its own functions.
          for (Expr* a : b->args)
          {
            const Ty* t = typeOf(a);
            t = t && t->isKnown() && !e.types.isDependent(t) ? e.types.unqualified(e.types.stripRef(t)) : nullptr;
            expr(a, t && scalar(t) && t->kind != TyKind::Enum);
          }
          break;
        }
        bool one = b->args.size() == 1 && b->designators.empty() && b->indexes.empty() && converts(typeOf(x), b->args[0]);
        for (Expr* a : b->args)
          expr(a, one);
        break;
      }
      case NodeKind::SizeofExpr:
      case NodeKind::NoexceptExpr:
      case NodeKind::NameofExpr:
      case NodeKind::RequiresExpr:
        readsIn(x); // (not evaluated)
        break;
      case NodeKind::DeleteExpr:
        expr(static_cast<DeleteExpr*>(x)->operand, true);
        break;
      case NodeKind::ThrowExpr:
        expr(static_cast<ThrowExpr*>(x)->operand, true); // (a scalar copied into the exception)
        break;
      case NodeKind::NewExpr:
      {
        // The placement arguments as the operator new chosen takes them, after the size (and the alignment); without one,
        // `new (place) T`'s pointer read. An array's length is read.
        auto* n = static_cast<NewExpr*>(x);
        if (n->allocator)
          arguments(n->placement, [&] {
            Callee c = functionCallee(n->allocator);
            c.templateArgs = n->allocatorArgs;
            return c;
          }, n->alignedAllocation ? 2 : 1);
        else
          for (Expr* a : n->placement)
            expr(a, n->placement.size() == 1);
        if (n->type && n->type->kind == NodeKind::ArrayType)
          expr(static_cast<ArrayType*>(n->type)->size, true);
        readsIn(n->type);
        const Ty* made = typeOf(x);
        made = made && made->kind == TyKind::Pointer ? made->inner : nullptr;
        bool one = n->args.size() == 1 && converts(made, n->args[0]);
        for (Expr* a : n->args)
          expr(a, one);
        break;
      }
      case NodeKind::LambdaExpr:
        lambda(static_cast<LambdaExpr*>(x));
        break;
      default:
        break; // (a fold, a pack's element, typeid's operand...: no reads)
    }
    --depth;
  }

  // An operator: a built-in one reads its operands, but an assignment's left one, `.*`'s object, and a comma's right one,
  // which is the expression's value; an operator function takes them as its parameters do (a member's left one is its
  // object). Any other (a rewritten comparison, one not decided on a class or an enumeration) makes both places.
  void binary(BinaryExpr* b, bool read)
  {
    P op = P(b->op);
    if (b->isKeyword)
    {
      bool logical = Kw(b->op) == Kw::and_ || Kw(b->op) == Kw::or_; // (`and`, `or`: the built-in ones always)
      expr(b->lhs, logical);
      expr(b->rhs, logical);
      return;
    }
    if (b->call == OperatorCall::Builtin || (b->call == OperatorCall::Undecided && plain(b->lhs) && plain(b->rhs)))
    {
      if (op == P::Comma)
      {
        expr(b->lhs, true);
        expr(b->rhs, read);
      }
      else if (codegen::Emitter::isAssignment(op))
      {
        expr(b->lhs, false);
        expr(b->rhs, true);
      }
      else if (op == P::DotStar || op == P::ArrowStar)
      {
        expr(b->lhs, op == P::ArrowStar); // (`o.*m`'s o is a place, `p->*m` reads p)
        expr(b->rhs, true);
      }
      else
      {
        expr(b->lhs, true);
        expr(b->rhs, true);
      }
      return;
    }
    if (b->call == OperatorCall::Function && b->callee)
    {
      Expr* operands[2] = {b->lhs, b->rhs};
      if (b->calleeMember)
      {
        expr(b->lhs, false);
        arguments(Span<Expr*>{operands + 1, 1}, [&] { return functionCallee(b->callee); });
      }
      else
        arguments(Span<Expr*>{operands, 2}, [&] { return functionCallee(b->callee); });
      return;
    }
    expr(b->lhs, false);
    expr(b->rhs, false);
  }

  // A lambda copies a tracked parameter (read where the lambda is made; its body's names of it are the copy's) or refers
  // to it: its body, emitted on its own, reads and writes the parameter's slot, so it is walked for the parameters it
  // refers to, which it must only read too. A generic lambda's body is typed per call: its names of them stay places.
  void lambda(LambdaExpr* l)
  {
    for (const LambdaCapture& c : l->captures)
      if (c.init)
        expr(c.init, !c.byRef && !c.isPack); // (`[x = a]` copies a, `[&x = a]` refers to it)
    std::unordered_set<const Decl*> referred;
    for (const Decl* p : *tracked)
    {
      uint32_t symbol = static_cast<const ParamDecl*>(p)->name;
      uint8_t mode = l->defaultCapture; // 0 none, 1 by copy, 2 by reference
      for (const LambdaCapture& c : l->captures)
        if (!c.init && !c.isThis && c.symbol == symbol)
          mode = c.byRef ? 2 : 1;
      if (mode == 2)
        referred.insert(p);
      if (mode != 1)
        continue;
      forEachNodeExcept(l->body, [&](Node* x)
      {
        if (x->kind == NodeKind::NameExpr && static_cast<NameExpr*>(x)->resolved == p)
          reads.insert(x);
      }, [](Node* x) { return x->kind == NodeKind::FunctionDecl || x->kind == NodeKind::ClassDecl; });
    }
    if (referred.empty() || !l->templateParams.empty())
      return;
    const Ty* closure = typeOf(l);
    const Ty* result = closure && closure->kind == TyKind::Lambda && closure->inner ? e.withCurrentArgs(closure->inner) : nullptr;
    const std::unordered_set<const Decl*>* outer = tracked;
    bool outerReturns = returnsScalar;
    tracked = &referred;
    returnsScalar = result && result->isKnown() && !result->isReference() && scalar(e.types.unqualified(result));
    stmt(l->body);
    tracked = outer;
    returnsScalar = outerReturns;
  }

  // A variable's initializer (`T x = a`, `T x(a)`, `T x{a}`): a tracked parameter copied when the variable is a scalar
  // given that one value (its type asked only then); a list of several, or a reference bound, are places.
  void decl(Decl* d)
  {
    if (!d || d->kind != NodeKind::VariableDecl)
      return; // (a local alias, static_assert, class: names in them are not read here)
    auto* v = static_cast<VariableDecl*>(d);
    readsIn(v->type); // (a type's names are not evaluated)
    if (!v->init)
      return;
    // (`T x(a)` is a functional cast of the variable's type, `T x{a}` and `T x = {a}` a list: its one value is the
    // variable's, which a reference binds; the list's or the cast's own type may not say so)
    Span<Expr*> list{&v->init, 1};
    bool single = true;
    if (v->init->kind == NodeKind::FunctionalCastExpr)
    {
      auto* c = static_cast<FunctionalCastExpr*>(v->init);
      readsIn(c->type);
      list = c->args;
    }
    else if (v->init->kind == NodeKind::BraceInitExpr && !static_cast<BraceInitExpr*>(v->init)->text)
    {
      auto* b = static_cast<BraceInitExpr*>(v->init);
      list = b->args;
      single = b->designators.empty() && b->indexes.empty();
    }
    bool copies = single && list.size() == 1 && namesTracked(list[0]) && v->structuredBindings.empty() && !v->tupleBinding &&
                  (list[0] == v->init || !v->init->ty || !v->init->ty->isReference()) && converts(e.declType(v), list[0]);
    for (Expr* a : list)
      expr(a, copies);
  }

  // A constructor's initializers: a data member of a scalar type given one value copies it; any other is a place.
  void memberInits(FunctionDecl* f)
  {
    const codegen::StructInfo* info = nullptr;
    for (const FunctionDecl::CtorInit& init : f->ctorInits)
    {
      bool copies = false;
      if (init.args.size() == 1 && !init.isPack && !init.designated && init.member.parts.size() == 1 && !init.member.global &&
          !init.member.last().hasTemplateArgs && namesTracked(init.args[0]) && e.currentClassTy && codegen::Emitter::isClass(e.currentClassTy))
      {
        if (!info)
          info = &e.structFor(e.currentClassTy, f);
        for (Decl* d : info->fieldDecls)
          if (d->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(d)->name.empty() &&
              static_cast<VariableDecl*>(d)->name.last().symbol == init.member.last().symbol)
          {
            const Ty* declared = e.global.typeOfDecl(d);
            const Ty* field = info->fieldTypes[codegen::fieldIndexOf(*info, d)];
            copies = !(declared && declared->isReference()) && converts(field, init.args[0]);
          }
      }
      for (Expr* a : init.args)
        expr(a, copies);
    }
  }

  void leaveOut(Stmt* s)
  {
    if (s)
      leftOut.insert(s);
  }

  void stmt(Node* s)
  {
    if (!s)
      return;
    if (s->kind == NodeKind::VariableDecl)
    {
      decl(static_cast<Decl*>(s));
      return;
    }
    if (uint8_t(s->kind) >= uint8_t(NodeKind::NameExpr))
    {
      expr(static_cast<Expr*>(s), true); // (a condition, read)
      return;
    }
    switch (s->kind)
    {
      case NodeKind::BlockStmt:
        for (Stmt* inner : static_cast<BlockStmt*>(s)->stmts)
          stmt(inner);
        break;
      case NodeKind::ExprStmt:
        expr(static_cast<ExprStmt*>(s)->expr, true); // (its value, which nothing keeps)
        break;
      case NodeKind::DeclStmt:
        for (Decl* d : static_cast<DeclStmt*>(s)->decls)
          decl(d);
        break;
      case NodeKind::IfStmt:
      {
        // A branch the code generator never emits (`if consteval`'s first, an `if constexpr`'s the walk did not take,
        // Emitter::constexprTaken) is left out: no use of a parameter there is.
        auto* i = static_cast<IfStmt*>(s);
        stmt(i->init);
        stmt(i->cond);
        if (i->ifConsteval)
        {
          leaveOut(i->ifConsteval == 1 ? i->then : i->else_);
          stmt(i->ifConsteval == 1 ? i->else_ : i->then);
          break;
        }
        if (i->isConstexpr && i->constexprKnown >= 0)
        {
          leaveOut(i->constexprKnown ? i->else_ : i->then);
          stmt(i->constexprKnown ? i->then : i->else_);
          break;
        }
        stmt(i->then);
        stmt(i->else_);
        break;
      }
      case NodeKind::ForStmt:
      {
        auto* f = static_cast<ForStmt*>(s);
        stmt(f->init);
        stmt(f->cond);
        expr(f->step, true);
        stmt(f->body);
        break;
      }
      case NodeKind::WhileStmt:
        stmt(static_cast<WhileStmt*>(s)->cond);
        stmt(static_cast<WhileStmt*>(s)->body);
        break;
      case NodeKind::DoStmt:
        stmt(static_cast<DoStmt*>(s)->body);
        expr(static_cast<DoStmt*>(s)->cond, true);
        break;
      case NodeKind::SwitchStmt:
        stmt(static_cast<SwitchStmt*>(s)->init);
        stmt(static_cast<SwitchStmt*>(s)->cond);
        stmt(static_cast<SwitchStmt*>(s)->body);
        break;
      case NodeKind::RangeForStmt:
        expr(static_cast<RangeForStmt*>(s)->range, false); // (bound to the loop's reference)
        stmt(static_cast<RangeForStmt*>(s)->body);
        break;
      case NodeKind::ReturnStmt:
        expr(static_cast<ReturnStmt*>(s)->value, returnsScalar);
        break;
      case NodeKind::TryStmt:
      {
        auto* t = static_cast<TryStmt*>(s);
        stmt(t->body);
        for (const TryStmt::Handler& h : t->handlers)
          stmt(h.body);
        break;
      }
      case NodeKind::CaseStmt:
        readsIn(s); // (constants)
        break;
      case NodeKind::AssertStmt:
        expr(static_cast<AssertStmt*>(s)->cond, true);
        break;
      default:
        break; // (a `for constexpr`, asm, a label, a jump: no reads)
    }
  }

  codegen::Emitter& e;
  const std::unordered_set<const Decl*>* tracked; // the parameters asked about: those a lambda's body refers to while it is walked
  bool returnsScalar = false;
  std::unordered_set<const Node*> reads;   // names of tracked parameters read
  std::unordered_set<const Node*> places;  // and those (a node in two places too) that are places
  std::unordered_set<const Node*> leftOut; // branches the code generator does not emit
  int depth = 0;
};
}

auto codegen::Emitter::onlyReadParameters(FunctionDecl* f) -> std::unordered_set<const Decl*>
{
  std::unordered_set<const Decl*> tracked;
  if (!f->body || retypedPerElement(f))
    return tracked;
  for (Decl* d : f->params)
    if (d->kind == NodeKind::ParamDecl && !static_cast<ParamDecl*>(d)->isPack && static_cast<ParamDecl*>(d)->name != UINT32_MAX &&
        ParameterReads::scalar(declType(d)))
      tracked.insert(d);
  if (tracked.empty())
    return tracked;
  ParameterReads walk{*this, &tracked};
  walk.returnsScalar = currentReturn && ParameterReads::scalar(types.unqualified(currentReturn));
  walk.memberInits(f);
  walk.stmt(f->body);
  // Every name of a parameter in the function, which the walk saw read or not (a name it did not see is no read): those
  // of the parameters left are reads alone. Branches never emitted are not looked at.
  std::unordered_set<const Decl*> placed;
  auto note = [&](Node* x)
  {
    if (x->kind != NodeKind::NameExpr || !tracked.count(static_cast<NameExpr*>(x)->resolved))
      return;
    if (!walk.reads.count(x) || walk.places.count(x))
      placed.insert(static_cast<NameExpr*>(x)->resolved);
  };
  auto prune = [&](Node* x) { return x->kind == NodeKind::FunctionDecl || x->kind == NodeKind::ClassDecl || walk.leftOut.count(x); };
  forEachNodeExcept(f->body, note, prune);
  for (const FunctionDecl::CtorInit& init : f->ctorInits)
    for (Expr* a : init.args)
      forEachNodeExcept(a, note, prune);
  for (const Decl* d : placed)
    tracked.erase(d);
  return tracked;
}

auto codegen::Emitter::emitFunction(FunctionDecl* original, const TemplateArgs& args, const Ty* classTy, const std::string& nameOverride,
                                    const std::string& spelledOverride) -> void
{
  // An instantiation is emitted from its own copy of the template's nodes, typed for args once
  // (GlobalScope::instanceBody); its IR name is the template's with the arguments. One that is
  // re-typed per pack element while it is emitted gets a copy of its own for that, so that
  // nobody reading the instantiation's copy meanwhile (a caller's default arguments, on another
  // thread) sees the element's types.
  FunctionDecl* f = args.empty() ? original : global.instanceBody(original, args, classTy);
  FunctionDecl* checked = f; // the body the checker typed, whose errors count now (GlobalScope::copyUsed)
  if (retypedPerElement(f))
    f = global.privateInstance(original, args, classTy);
  if (owner.empty())
    inlinedNow.clear(); // (what is noted from here is its own)
  if (!conditionHolds(f))
    return; // conditional(false): the function does not exist in this build
  Restore<const FunctionDecl*> restore(checkerChecked);
  checkerChecked = checked;
  if (args.empty() && !GlobalScope::declaredInCopy(checked)) // (no instance's: its own definition says that it is emitted, GlobalScope::countingUses)
    global.copyUsed(checked);
  else
    useCopy(checked);
  if (f != checked)
    useCopy(f);
  auto failed = [&](const std::string& name)
  {
    failedFunctions.push_back(name);
    failedUses.push_back({name, inlinedNow});
    failedUses.back().second.push_back(checked); // (a plain function's: no definition says that it is emitted)
  };
  currentFile = f->file;
  currentArgs = args.empty() ? nullptr : &args;
  currentClassTy = classTy;
  if (!currentClassTy)
    if (Decl* cls = global.owningClass(f))
    {
      // (a class whose layout fails reported why, in this function, and its member functions fail with it: one the
      // resolver attached to no scope, `struct Missing::Inner`, until 2026-12-01 stopped the build, "fatal: unknown
      // exception")
      currentContext = displayFunctionName(original, args, classTy);
      try
      {
        currentClassTy = cls->kind == NodeKind::EnumDecl ? types.enumType(cls) : canonicalClass(types.classType(cls, {}), f);
      }
      catch (Unsupported&)
      {
        failed(nameOverride.empty() ? functionName(original, args, classTy) : nameOverride);
        currentArgs = nullptr;
        return;
      }
    }
  // The type callers see: the template's own declaration under args. An `auto` instantiation's
  // return type is the one its body (the copy emitted here) deduced; asking for the copy's type
  // would type a copy of the copy, whose lambdas are other closure types than the body's.
  const Ty* ft = declType(original);
  if (!ft || ft->kind != TyKind::Function)
  {
    error(f, "function type unknown, skipped");
    currentArgs = nullptr;
    return;
  }
  resetFunctionState();
  currentFunction = f;
  currentTarget = f->target;
  retyped = {};
  // Its nodes were typed for this function alone (design.md 24): the checker's own copy by its walk,
  // or a private copy that keeps what that walk wrote (privateInstance; one holding what the walk
  // made of its own is typed by a walk of its own) and then, per element of a pack expansion or a
  // `for constexpr`, by retypeFor's (each a walk that records, of nodes no other emission reads).
  choicesRecorded = true;
  bodyNow = f->body;
  nestedNamesByBody.clear();
  if (sh.debugInfo)
  {
    debugAt = f;
    debugFile = currentFile;
    debugWritten = original;
  }
  currentReturn = ft->inner;
  // If the return type is unknown, pretend it's ptr so the function body can be emitted;
  // return statements will try to convert their value to a pointer (and throw if they can't).
  if (!currentReturn || !currentReturn->isKnown())
    currentReturn = types.pointer(types.voidType());
  sretAddr.clear();
  currentFunctionName = nameOverride.empty() ? functionName(original, args, classTy) : nameOverride;
  if (f != checked)
  {
    std::lock_guard lock(sh.privateCopiesMutex);
    sh.privateCopies[currentFunctionName] = f;
  }
  // (a debugger's name where its spelling is another: the queue's for a definition out of its class, else made as functionName
  // makes the name)
  if (sh.debugInfo && debuggerSpellingDiffers(currentFunctionName))
  {
    if (!spelledOverride.empty())
      spelledName = spelledOverride;
    else if (nameOverride.empty() || nameOverride == functionName(original, args, classTy))
      spelledName = debuggerFunctionName(original, args, classTy);
  }
  currentContext = displayFunctionName(original, args, classTy);
  // The program's main (or wmain): its file and line, the entry's in the debug information (emitEntry).
  if (sh.debugInfo && debugFile && (currentFunctionName == "@kpp.main" || currentFunctionName == "@kpp.wmain"))
    if (size_t line = lineOf(debugAt, debugFile))
    {
      std::string file = debugFileOf(debugFile);
      auto lock = sharedLock();
      sh.entryDebug[currentFunctionName] = {file, line};
    }
  struct OwnerScope
  {
    ~OwnerScope()
    {
      if (outermost)
        owner.clear();
    }

    std::string& owner;
    bool outermost;
  } ownerScope{owner, owner.empty()};
  if (ownerScope.outermost)
  {
    owner = currentFunctionName;
    emittingName = currentFunctionName;
    emittingNow = {original, args, classTy, currentModule, currentRequestedBy, nameOverride, currentDepth, currentRequestedByContext, currentChain};
    if (checked != original)
      emittingNow.body = checked;
    positionsNow.clear();
    layoutsNow.clear();
    requestsNow.clear();
    // One of the program's own functions (a level-0 item): what it owns goes in its module's
    // program piece (Shared::splitPieces).
    if (sh.splitPieces && currentDepth == 0 && currentRequestedBy.empty() && args.empty() && !classTy && nameOverride.empty() &&
        isProgramFunction(original))
    {
      programFunctionsNow.push_back(currentFunctionName);
      programFunctionFilesNow.push_back(original->file);
    }
    // A registration the parser wrote (a test's) runs at startup in its place among the globals' constructors, a function with
    // GCC's constructor attribute before those of its file, as GCC and clang order them.
    if (original->runsAtStartup() && currentDepth == 0 && args.empty() && !classTy && nameOverride.empty())
    {
      auto lock = sharedLock();
      if (sh.startupFunctions.insert(currentFunctionName).second) // (once: a server's build emits it again)
        startups.push_back(Shared::Startup{original->file ? original->file->index : 0, original->constructorAttribute ? nullptr : original,
                                           original->constructorAttribute ? original : nullptr, currentFunctionName});
    }
  }
  try
  {
    if (bool wide = currentFunctionName == "@kpp.wmain"; (currentFunctionName == "@kpp.main" || (wide && sh.target.windows())) && !entryForm(ft, wide))
      error(f, wide ? "wmain is int wmain() or int wmain(int argc, wchar_t** argv)"
                    : "main is int main() or int main(int argc, char** argv)" + std::string(ft->args.size() == 3 ? "; getenv reads the environment" : ""));
    else if (currentFunctionName == "@main") // (C++ too: a program that declares main with C language linkage is ill-formed)
      error(f, "main is not extern \"C\": the program's entry calls it");
    Signature s = signatureOf(original);
    std::string params, returnType = s.returnType;
    std::vector<std::string> paramNames;
    if (isCFunction(original) && cStructsByValue(s, currentReturn, f))
    {
      // A C-callable function (extern "C", or a C header's inline one) with a struct by value
      // takes its parameters and returns its result as its target's C does, as a C caller passes
      // them and kpp's own calls of it do (cDeclaration): a struct in registers is stored into a slot
      // of its own, which the body has as kpp's pointer to a copy (a `byval` copy on the stack is
      // that pointer already); a result in registers is built in a slot of its own, returned from
      // there (emitReturnVoid); one in memory takes C's result slot, `sret`.
      const Signature own = cDefinitionSignature(s, currentReturn, f); // (its header, which noteRequestDeclaration declares)
      returnType = own.returnType;
      CRegisters left;
      size_t next = 0;
      auto parameter = [&] // the next of the header's
      {
        std::string pn = "%p" + std::to_string(next);
        append(params, (params.empty() ? "" : ", "), own.paramTypes[next++], " ", pn);
        return pn;
      };
      for (size_t i = 0; i < s.paramTypes.size(); ++i)
      {
        const Ty* pt = s.paramTys[i];
        if (s.hasSret && i == 0)
        {
          const Ty* ret = currentReturn;
          CPassing r = cPassing(ret, f);
          if (r.inMemory)
          {
            left.ints -= 1;
            paramNames.push_back(parameter());
            continue;
          }
          cReturnParts = r.parts;
          cReturnOffsets = r.offsets;
          cReturnSize = r.size;
          paramNames.push_back(newObjectSlot(ret, f));
          continue;
        }
        if (!pt || !isAggregate(pt))
        {
          cScalarArgument(pt, left);
          paramNames.push_back(parameter());
          continue;
        }
        CPassing p;
        cArgumentTypes(pt, left, p, f);
        if (p.inMemory)
        {
          paramNames.push_back(parameter()); // (`ptr byval(...)`, or Windows' pointer to a copy)
          continue;
        }
        std::string copy = newObjectSlot(pt, f);
        for (size_t k = 0; k < p.parts.size(); ++k)
        {
          std::string pn = parameter(); // (with its attributes: Linux arm64's alignstack)
          storeCPart(copy, p.offsets[k], p.parts[k], pn, p.size - p.offsets[k]);
        }
        paramNames.push_back(copy);
      }
    }
    else
      for (size_t i = 0; i < s.paramTypes.size(); ++i)
      {
        std::string pn = "%p" + std::to_string(i);
        paramNames.push_back(pn);
        params += (i ? ", " : "") + s.paramTypes[i] + s.attributesOf(i) + " " + pn; // (the result slot's and a copy's: noalias, ...)
      }
    if (s.variadic)
      params += params.empty() ? "..." : ", ...";
    std::string name = currentFunctionName;
    declaredNames.claim(name);
    // A C header's inline function (useFunctionOnce: @"kpp.c-inline.NAME") is weak_odr: its home
    // module's copy is the only one, and ThinLTO dropped a linkonce_odr one that only other
    // modules called (`undefined symbol: floorl`).
    bool headerInline = original->file && original->file->isImported;
    // (a narrow result extended by the callee, as a C caller of it reads it: narrowExtension)
    const char* resultExtension = s.resultExtension; // (signatureOf's, as its declarations have it)
    std::string header = std::string("define ") + (headerInline ? "weak_odr " : original->weak ? "weak " : "") + (*resultExtension ? resultExtension + 1 + std::string(" ") : "") +
                         returnType + " " + name + "(" + params + ") " +
                         attributeText(f) + "{\nentry:\n";
    targetAttribute(f); // (its instruction sets, functionText's "target-features")
    pushScope();
    size_t slot = 0;
    if (s.hasThis)
    {
      // `this` is read as its parameter (Local::inlineValue, thisPointer): it never changes. Its slot is the debugger's
      // alone, with variables (Shared::fullDebugInfo): a load of it at each use was 22% of the game's loads.
      Local self{std::string(), nullptr, false};
      self.inlineValue = paramNames[slot];
      if (currentClassTy && sh.fullDebugInfo)
      {
        self.addr = "%v" + std::to_string(temp++);
        append(allocas, "  ", self.addr, " = alloca ptr\n");
        append(fn, "  store ptr ", paramNames[slot], ", ptr ", self.addr, "\n");
        debugVariable("this", f, self.addr, types.pointer(types.qualified(currentClassTy, f->flags & DF_Const, f->flags & DF_Volatile)), 1, true); // (a const one's points to const, as clang's)
      }
      locals[nullptr] = self;
      ++slot;
    }
    if (s.hasSret)
      sretAddr = paramNames[slot++];
    packLocals.clear();
    // The parameters only read are read as themselves (Local::inlineValue), as an inlined call's are: their slots, stored
    // once, are the debugger's, and that of any use that asks for the parameter's address to read it.
    std::unordered_set<const Decl*> onlyRead = onlyReadParameters(f);
    for (size_t i = 0; i < f->params.size(); ++i)
    {
      auto* pd = static_cast<ParamDecl*>(f->params[i]);
      size_t count = 1;
      if (pd->isPack)
      {
        const Ty* packTy = declType(pd);
        if (!packTy || packTy->kind != TyKind::Pack)
          unsupported(f, "a parameter pack that was not deduced");
        count = packTy->args.size();
        packLocals[pd] = {};
      }
      for (size_t k = 0; k < count; ++k, ++slot)
      {
        if (slot >= s.paramTys.size())
          unsupported(f, "parameter " + std::to_string(i + 1) + " (" + types.toString(declType(pd), &symbols) +
                             ") beyond the parameters of the function's type " + types.toString(ft, &symbols));
        const Ty* pt = s.paramTys[slot];
        Local local;
        if (isAggregate(pt))
        {
          local = {paramNames[slot], pt, false};
          if (needsDestruction(pt, f))
            scopes.back().push_back({paramNames[slot], pt});
        }
        else
        {
          bool isRef = pt->isReference();
          std::string ps = "%v" + std::to_string(temp++);
          append(allocas, "  ", ps, " = alloca ", (isRef ? std::string("ptr") : parameterType(pt, f)), "\n");
          append(fn, "  store ", (isRef ? std::string("ptr") : parameterType(pt, f)), " ", paramNames[slot], ", ptr ", ps, "\n");
          local = {ps, pt, isRef};
          referenceByValue(local, paramNames[slot]);
          if (!isRef && !pd->isPack && onlyRead.count(pd) && ParameterReads::scalar(pt))
          {
            local.inlineValue = paramNames[slot];
            local.inlineType = parameterType(pt, f);
          }
        }
        // (a pack's elements are the debugger's as one each: name#k)
        if (pd->name != UINT32_MAX)
        {
          // A class passed by pointer: the debugger's at a slot that keeps the pointer, read through it
          // (DW_OP_deref), as clang declares one; at the incoming pointer itself, which no slot kept
          // at -O0, Visual Studio showed "Variable is optimized away" (until 2026-11-05).
          std::string address = local.addr;
          bool indirect = false;
          if (isAggregate(pt) && sh.fullDebugInfo && debugFile && debugFile == currentFile && inlining.empty())
          {
            address = "%v" + std::to_string(temp++);
            append(allocas, "  ", address, " = alloca ptr\n");
            append(fn, "  store ptr ", paramNames[slot], ", ptr ", address, "\n");
            indirect = true;
          }
          debugVariable(sym(pd->name) + (pd->isPack ? "#" + std::to_string(k) : std::string()), pd, address, pt,
                        uint32_t(slot + 1 - (s.hasSret ? 1 : 0)), false, false, indirect);
        }
        if (pd->isPack)
          packLocals[pd].push_back(local);
        else
          locals[pd] = local;
      }
    }
    startBody();
    forgetTestCall(f);
    if ((f->flags & DF_Default) && !f->body)
    {
      // `= default`: the memberwise body; the source object, if any, is the parameter after this.
      size_t sourceIndex = s.hasSret ? 2 : 1;
      std::string source = paramNames.size() > sourceIndex ? paramNames[sourceIndex] : std::string();
      Value r = defaultedOperation(f, types.unqualified(types.stripRef(currentClassTy)), thisPointer(f), source, f);
      destroyTemps();
      popScope();
      if (isClass(currentReturn))
      {
        // A class result (a defaulted operator<=>'s strong_ordering): into the result slot.
        if (!sretAddr.empty() && r.ty && isClass(r.ty))
          append(fn, "  store i8 ", orderOf(r, f).text, ", ptr ", gep(structFor(currentReturn, f).name, sretAddr, 0), "\n");
        fn += "  ret void\n";
      }
      else if (currentReturn->kind == TyKind::Void)
        fn += "  ret void\n";
      else if (currentReturn->isReference())
        append(fn, "  ret ptr ", r.text, "\n");
      else
        append(fn, "  ret ", llType(currentReturn, f), " ", r.text, "\n");
      addFunction(name, functionText(header));
      currentArgs = nullptr;
      currentClassTy = nullptr;
      return;
    }
    // (a constructor's function-try-block runs them inside its try: tryBody; a kpp enum's constructor has no members to
    // initialize, kovarex 2026-11-11)
    if ((f->flags & DF_Constructor) && !isClass(currentClassTy) && !f->ctorInits.empty() && !global.checkerErrorWithin(f->file, f->token, f->token))
      fail(f, "an enum's constructor has no members to initialize: it assigns `this` in its body");
    // A kpp enum's constructor starts from the zero, as a value declared without one does (kpp zero-initializes): one that
    // assigns `this` on some paths only (`ActivationType(input, key) { if (auto t = input.findp(key)) this = ...; }`) left
    // the storage's garbage on the others (coordinator 2026-11-23, a later switch on it aborted).
    if ((f->flags & DF_Constructor) && !isClass(currentClassTy) && currentClassTy && currentClassTy->kind == TyKind::Enum)
      append(fn, "  store ", llType(currentClassTy, f), " 0, ptr ", thisPointer(f), "\n");
    if ((f->flags & DF_Constructor) && isClass(currentClassTy) && !constructorTryOf(f))
    {
      std::string held = holdTestCall(f);
      initializeMembers(thisPointer(f), currentClassTy, f->ctorInits, f, true);
      destroyTemps();
      releaseTestCall(held);
    }
    bool destructor = (f->flags & DF_Destructor) && isClass(currentClassTy);
    if (destructor)
    {
      storeVptrs(thisPointer(f), structFor(currentClassTy, f)); // virtual calls while it is destroyed reach this class's functions, as in C++
      // A destructor that may throw: its members and bases are destroyed when its body throws, too.
      if (destructionMayThrow(currentClassTy, f))
      {
        StructInfo& info = structFor(currentClassTy, f);
        std::string structName = info.name, self = thisPointer(f);
        std::vector<std::pair<Decl*, uint32_t>> bases = info.bases;
        std::vector<Decl*> fieldDecls = info.fieldDecls;
        std::vector<const Ty*> fieldTypes = info.fieldTypes;
        std::unordered_map<Decl*, uint32_t> fieldIndex = info.fieldIndex;
        auto member = [&](uint32_t index)
        {
          Object o{gep(structName, self, index), fieldTypes[index]};
          o.unwindOnly = true;
          scopes.back().push_back(o);
        };
        for (auto& [base, index] : bases)
          if (needsDestruction(fieldTypes[index], f))
            member(index);
        for (Decl* d : fieldDecls)
          if (!fieldTypes[fieldIndex[d]]->isReference() && needsDestruction(fieldTypes[fieldIndex[d]], f))
            member(fieldIndex[d]);
      }
      // The members and bases are destroyed after the body however it ends: falling off its end
      // or at a `return` (CargoBayResizeHelper's `if (!this->surface) return;` left its targeter
      // member in the hub's list, and destroying the hub faulted).
      returnLabel = newLabel("dtor.members");
    }
    namedReturn = builtInResult(global.namedReturnVariable(f->body, currentReturn, nullptr, currentArgs), f);
    coverBegin(f);
    statement(f->body);
    if (destructor)
    {
      popScope();
      emitBranch(returnLabel);
      startBlock(returnLabel);
      returnLabel.clear();
      destroyMembers(thisPointer(f), currentClassTy, f);
      fn += "  ret void\n";
    }
    else if (!blockTerminated)
    {
      popScope();
      if (currentReturn->kind == TyKind::Void || returnsInMemory(currentReturn))
        emitReturnVoid();
      else if (name == "@kpp.main" || name == "@kpp.wmain")
        fn += "  ret i32 0\n";
      else // falling off the end (after a throw, usually): a zero rather than `unreachable`, see emitThrow
      {
        endReached(f->body);
        append(fn, "  ret ", (currentReturn->isReference() ? std::string("ptr null") : llType(currentReturn, f) + " zeroinitializer"), "\n");
      }
    }
    coverFinish();
    addFunction(name, functionText(header));
  }
  catch (Unsupported&)
  {
    failed(currentFunctionName);
    failedAt[currentFunctionName] = writtenName(original) + " at " + programLocationOf(original, original->file); // what --stub-missing's stub says
    noteFailedRequests(owner);
  }
  currentArgs = nullptr;
  currentClassTy = nullptr;
}

auto codegen::Emitter::checkLayoutAssert(const GlobalScope::LayoutStaticAssert& a) -> void
{
  StaticAssertDecl* s = a.decl;
  if (!s || !s->cond)
    return;
  ArgsScope scope(*this, &a.args);
  ConstContextScope context(*this, s);
  currentFile = s->file;
  currentFunctionName.clear();
  currentRequestedBy.clear();
  Restore chainRestore(currentChain);
  currentChain.reset();
  std::optional<bool> v;
  GlobalScope::clearConstantReason();
  try
  {
    v = evalCondition(s->cond);
  }
  catch (Unsupported&)
  {
    return;
  }
  if (v && *v)
    return;
  global.layoutAssertFailed();
  // As the checker words it: a condition that is no constant says why (the interpreter's reason).
  std::string why = v ? std::string() : GlobalScope::constantReason();
  std::string message = v                ? "static assertion failed"
                      : !why.empty()     ? "static assertion whose condition is no constant: " + why
                                         : "static assertion whose condition the compiler cannot evaluate yet";
  if (v) // its message or condition, and a comparison's operand values
  {
    try
    {
      message += GlobalScope::staticAssertFailure(s, [&](Expr* e) { return foldConst(e); });
    }
    catch (Unsupported&) // (an operand's layout failed and reported itself: the failure without its values)
    {
    }
  }
  else if (s->message && s->message->kind == NodeKind::LiteralExpr && s->file && s->file->tokens && !s->file->tokens->empty())
  {
    const Token& t = (*s->file->tokens)[std::min<size_t>(s->message->token, s->file->tokens->size() - 1)];
    append(message, ": ", std::string(s->file->text.substr(t.offset, t.length)));
  }
  if (v && !a.instance.empty())
    append(message, " (in ", a.instance, ")");
  error(s, message);
}

auto codegen::Emitter::settleDefinitionFlags(Span<Decl*> decls) -> void
{
  for (Decl* d : decls)
  {
    if (d->kind == NodeKind::NamespaceDecl)
      settleDefinitionFlags(static_cast<NamespaceDecl*>(d)->decls);
    if (d->kind == NodeKind::ClassDecl)
    {
      // (`Flow(Flow&&) noexcept;` in the class and `Flow::Flow(Flow&&) noexcept = default;` outside: the index made the
      // declaration defaulted too, GlobalScope::settleDefaulted, before the walks read it)
      settleDefinitionFlags(static_cast<ClassDecl*>(d)->members); // nested classes
      continue;
    }
    if (d->kind != NodeKind::FunctionDecl || static_cast<FunctionDecl*>(d)->name.parts.size() <= 1)
      continue;
    auto* def = static_cast<FunctionDecl*>(d);
    FunctionDecl* declaration = global.declarationOf(def);
    // `template<> void LuaDefines::setKey<const String&>(lua_State*, ...) {...}`: an explicit
    // specialisation of a member function template is static when the template is (`static` is
    // written in the class only, and the declaration lookup matches no template). Without it the
    // definition took a `this` its callers never pass, and read every argument one off.
    if (!declaration && def->isTemplate && def->templateParams.empty() && !(def->flags & DF_Static))
      if (Decl* owner = global.owningClass(def); owner && owner->kind == NodeKind::ClassDecl)
        if (ClassDecl* cls = classDef(owner, def))
        {
          const NamePart& name = def->name.last();
          bool anyTemplate = false, allStatic = true;
          for (Decl* m : cls->members)
            if (m->kind == NodeKind::FunctionDecl && !m->templateParams.empty() && !static_cast<FunctionDecl*>(m)->name.empty())
              if (const NamePart& mn = static_cast<FunctionDecl*>(m)->name.last(); mn.symbol == name.symbol && mn.special == name.special &&
                                                                                   mn.opToken == name.opToken)
              {
                anyTemplate = true;
                allStatic = allStatic && (m->flags & DF_Static);
              }
          if (anyTemplate && allStatic)
            def->flags |= DF_Static;
        }
  }
}

auto codegen::Emitter::collectStartupGlobals(Span<Decl*> decls, std::vector<VariableDecl*>& out) -> void
{
  for (Decl* d : decls)
  {
    if (d->kind == NodeKind::NamespaceDecl)
      collectStartupGlobals(static_cast<NamespaceDecl*>(d)->decls, out);
    else if (d->kind == NodeKind::ClassDecl)
    {
      auto* c = static_cast<ClassDecl*>(d);
      if (!c->templateParams.empty() || !c->isDefinition || c->isClosure || global.isTemplateContext(c))
        continue;
      for (Decl* m : c->members)
      {
        // `static inline T x = ...;` in the class, or `static bool registered;` defined outside
        // (`bool FontBank::loaderRegistered = ...;`, whose initializer considerStartupGlobal reads).
        if (m->kind == NodeKind::VariableDecl && (m->flags & DF_Static))
          considerStartupGlobal(static_cast<VariableDecl*>(m), out);
        else if (m->kind == NodeKind::ClassDecl)
          collectStartupGlobals(Span<Decl*>{&m, 1}, out); // a nested class
      }
    }
    else if (d->kind == NodeKind::VariableDecl && (static_cast<VariableDecl*>(d)->name.parts.size() == 1 || specializesVariableTemplate(d)))
      considerStartupGlobal(static_cast<VariableDecl*>(d), out); // (an out-of-line static member: through its class)
  }
}

auto codegen::Emitter::specializesVariableTemplate(const Decl* d) -> bool
{
  return d->kind == NodeKind::VariableDecl && (d->flags & DF_Specialization) && !(d->flags & DF_Typedef) && d->templateParams.empty() &&
         !static_cast<const VariableDecl*>(d)->name.empty() && static_cast<const VariableDecl*>(d)->name.last().hasTemplateArgs;
}

auto codegen::Emitter::considerStartupGlobal(VariableDecl* v, std::vector<VariableDecl*>& out) -> void
{
  if (specializesVariableTemplate(v))
  {
    // (`template <> i32 counter<i64> = first();`: built whether anything names it or not, emitStartupGlobal; a class's member
    // without an initializer declares, [temp.expl.spec] 14)
    if ((v->init || !global.owningClass(v)) && !(v->flags & (DF_Constexpr | DF_ThreadLocal)) && !(v->file && v->file->isImported) && !global.isTemplateContext(v))
      out.push_back(v);
    return;
  }
  VariableDecl* def = variableDefinition(v);
  if ((v->flags & (DF_Typedef | DF_Constexpr | DF_ThreadLocal)) || (def->flags & (DF_Constexpr | DF_ThreadLocal)) || v->isTemplate ||
      !v->structuredBindings.empty() || (v->file && v->file->isImported) || global.isTemplateContext(v))
    return;
  if ((v->flags & DF_Extern) && !def->init && def == v)
    return; // a C library's variable
  if (def->init)
  {
    if (def->init->kind == NodeKind::LiteralExpr)
      return; // a constant: built by nobody
  }
  else
  {
    const Ty* t = global.typeOfDecl(v);
    const Ty* element = t;
    while (element && element->kind == TyKind::Array)
      element = element->inner;
    if (!element || !isClass(element))
      return; // zero
  }
  out.push_back(v);
}

auto codegen::Emitter::collectInstanceStartupGlobals(const Ty* cls, std::vector<std::pair<VariableDecl*, const Ty*>>& out) -> void
{
  Decl* d = global.definitionOf(cls->decl);
  if (!d || d->kind != NodeKind::ClassDecl)
    return;
  auto* definition = static_cast<ClassDecl*>(d);
  std::vector<const ClassDecl*> nested; // (one declared in the class and defined further down or outside it is one class)
  for (Decl* m : definition->members)
    if (m->kind == NodeKind::VariableDecl)
      considerInstanceStartupGlobal(static_cast<VariableDecl*>(m), cls, out);
    // (a class nested in it is instantiated with it, its arguments the instance's. Until 2026-12-22 its static data members
    // were not built, silently.)
    else if (ClassDecl* c = global.nestedClassOf(definition, m); c && std::find(nested.begin(), nested.end(), c) == nested.end())
    {
      nested.push_back(c);
      collectInstanceStartupGlobals(types.classType(c, cls->args), out);
    }
}

auto codegen::Emitter::considerInstanceStartupGlobal(VariableDecl* v, const Ty* cls, std::vector<std::pair<VariableDecl*, const Ty*>>& out,
                                                      bool specialized) -> void
{
  if (!(v->flags & DF_Static))
    return;
  VariableDecl* def = variableDefinition(v, cls);
  if ((v->flags & (DF_Typedef | DF_Constexpr | DF_ThreadLocal)) || (def->flags & (DF_Constexpr | DF_ThreadLocal)) || v->isTemplate)
    return;
  if (specialized != (def != v && (def->flags & DF_Specialization)) || (specialized && !def->init))
    return; // (one without an initializer declares, [temp.expl.spec] 14)
  if (def->init ? def->init->kind != NodeKind::LiteralExpr : needsConstruction(global.typeOfDeclIn(v, global.classArgsOf(cls)), v))
    out.push_back({v, cls});
}

auto codegen::Emitter::emitStartupGlobal(VariableDecl* v, const Ty* classTy) -> void
{
  auto it = fileModule.find(v->file);
  currentModule = it == fileModule.end() ? 0 : it->second;
  currentFunctionName = "@\"kpp.init." + (classTy ? irString(classTy) + "::" + sym(v->name.last().symbol) : withSpecialisationArgs(qualifiedName(v), v)) + "\"";
  currentRequestedBy.clear();
  currentContext = "the initializer of " + shownVariable(v, classTy);
  currentRequestedByContext.clear();
  currentChain.reset();
  currentFile = v->file; // its errors point at its declaration
  requestsNow.clear();
  try
  {
    if (specializesVariableTemplate(v))
      buildSpecialization(v);
    else
      globalFor(v, v, classTy);
  }
  catch (Unsupported&)
  {
    noteFailedRequests(currentFunctionName);
  }
  currentFunctionName.clear();
  currentFile = nullptr;
}

auto codegen::Emitter::buildSpecialization(VariableDecl* v) -> void
{
  const Ty* t = global.typeOfDecl(v);
  if (!t || !t->isKnown() || (v->init && v->init->kind == NodeKind::LiteralExpr && !isClass(types.stripRef(t))) || (!v->init && !needsConstruction(t, v) && !needsDestruction(t, v)))
    return;
  if (t->isReference() || !needsDestruction(t, v))
  {
    PreEvaluated value;
    preEvaluateGlobal(v, v, nullptr, value);
    if (value.scalar || value.data)
      return; // (constant data that nothing destroys: made where something names it)
  }
  VariableDecl* primary = global.specializedVariableTemplate(v);
  if (!primary)
    unsupported(v, "the specialization " + writtenName(v) + " of a variable template it does not find (internal)");
  NameExpr written{};
  written.kind = NodeKind::NameExpr;
  written.token = v->token;
  written.name = v->name;
  ConstContextScope context(*this, v);
  const VariableInstance of = variableInstance(primary, variableTemplateArgs(&written, primary, nullptr, v), nullptr);
  if (of.source == v)
    variableInstanceGlobal(primary, of, types.unqualified(types.stripRef(t)), v);
}

auto codegen::Emitter::collectFunctions(Span<Decl*> decls, std::vector<FunctionDecl*>& out) -> void
{
  for (Decl* d : decls)
  {
    switch (d->kind)
    {
      case NodeKind::NamespaceDecl: collectFunctions(static_cast<NamespaceDecl*>(d)->decls, out); break;
      case NodeKind::ClassDecl:
        if (static_cast<ClassDecl*>(d)->templateParams.empty())
          collectFunctions(static_cast<ClassDecl*>(d)->members, out);
        break;
      case NodeKind::EnumDecl: collectFunctions(static_cast<EnumDecl*>(d)->members, out); break;
      case NodeKind::FunctionDecl:
      {
        auto* f = static_cast<FunctionDecl*>(d);
        // (not the library's allocation function a program replaced: the program's is that function)
        if (f->body && f->templateParams.empty() && !global.isTemplateContext(f) && !(f->file && f->file->isImported) && !global.replacedAllocation(f))
          out.push_back(f);
        break;
      }
      default: break;
    }
  }
}

auto codegen::Emitter::isProgramFunction(FunctionDecl* f) -> bool
{
  if (!f->body || !f->templateParams.empty() || global.isTemplateContext(f) || (f->file && f->file->isImported))
    return false;
  for (Decl* p = f->parent; p; p = p->parent)
    if (p->kind == NodeKind::FunctionDecl || (p->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(p)->templateParams.empty()))
      return false;
  return true;
}
