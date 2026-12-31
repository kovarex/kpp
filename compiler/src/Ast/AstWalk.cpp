#include "AstWalk.hpp"
#include <algorithm>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace
{
  // The nodes a walk has visited: pointers in a table of a power of two of slots, probed linearly and at most half full. A
  // thread keeps its tables from one walk to the next (one per walk under way: a walk's callback may walk too), so a walk of
  // a body allocates nothing: with a std::unordered_set, a node of the set for each node visited, the walks' sets were 2.3%
  // of the CPU of the game's debug build. Each walk begins with the first slots alone, so that the many small ones stay in the
  // processor's first cache whatever the largest one of the thread took.
  class VisitedNodes
  {
  public:
    VisitedNodes()
    {
      if (!spare.empty())
      {
        table = std::move(spare.back());
        spare.pop_back();
      }
    }
    ~VisitedNodes()
    {
      if (table.slots.size() > largestKept)
        return;
      for (uint32_t at : table.taken)
        table.slots[at] = nullptr;
      table.taken.clear();
      spare.push_back(std::move(table));
    }
    VisitedNodes(const VisitedNodes&) = delete;
    VisitedNodes& operator=(const VisitedNodes&) = delete;

    // Whether n is new.
    bool insert(const Node* n)
    {
      if ((table.taken.size() + 1) * 2 > used)
        grow();
      size_t at = place(n);
      if (table.slots[at])
        return false;
      table.slots[at] = n;
      table.taken.push_back(uint32_t(at));
      return true;
    }

  private:
    static constexpr size_t largestKept = size_t(1) << 16; // (a whole file's walk: its table goes with it)
    struct Table
    {
      std::vector<const Node*> slots;
      std::vector<uint32_t> taken; // the slots that hold a node
      std::vector<const Node*> moved; // (grow's)
    };

    // n's slot, or the empty one it would take.
    size_t place(const Node* n) const
    {
      const size_t last = used - 1;
      size_t at = size_t((uint64_t(reinterpret_cast<uintptr_t>(n)) * 0x9E3779B97F4A7C15ull) >> 32) & last;
      while (table.slots[at] && table.slots[at] != n)
        at = (at + 1) & last;
      return at;
    }

    void grow()
    {
      table.moved.clear();
      for (uint32_t at : table.taken)
        table.moved.push_back(std::exchange(table.slots[at], nullptr));
      used = std::max<size_t>(256, used * 2);
      if (table.slots.size() < used)
        table.slots.resize(used, nullptr);
      for (size_t i = 0; i < table.taken.size(); ++i)
      {
        table.taken[i] = uint32_t(place(table.moved[i]));
        table.slots[table.taken[i]] = table.moved[i];
      }
    }

    static thread_local std::vector<Table> spare;
    Table table;
    size_t used = 0; // this walk's slots, the first ones of the table's
  };
  thread_local std::vector<VisitedNodes::Table> VisitedNodes::spare;

  struct Walk
  {
    bool first(Node* n) { return n && seen.insert(n); }

    void name(const QualifiedName& q)
    {
      for (const NamePart& part : q.parts)
      {
        for (Node* a : part.templateArgs)
          node(a);
        type(part.convType);
      }
      type(q.typeQualifier);
    }

    void decls(Span<Decl*> list)
    {
      for (Decl* d : list)
        decl(d);
    }

    void exprs(Span<Expr*> list)
    {
      for (Expr* e : list)
        expr(e);
    }

    void node(Node* n)
    {
      if (!n)
        return;
      if (n->kind <= NodeKind::PackType)
        type(static_cast<Type*>(n));
      else if (n->kind <= NodeKind::ImportDecl)
        decl(static_cast<Decl*>(n));
      else if (n->kind <= NodeKind::MacroStmt)
        stmt(static_cast<Stmt*>(n));
      else
        expr(static_cast<Expr*>(n));
    }

    void type(Type* t)
    {
      if (!first(t))
        return;
      each(t);
      if (prune && (*prune)(t))
        return; // (visited, what lies under it not: forEachNodeExcept)
      switch (t->kind)
      {
        case NodeKind::NamedType: name(static_cast<NamedType*>(t)->name); break;
        case NodeKind::PointerType: type(static_cast<PointerType*>(t)->pointee); break;
        case NodeKind::LRefType: type(static_cast<LRefType*>(t)->referenced); break;
        case NodeKind::RRefType: type(static_cast<RRefType*>(t)->referenced); break;
        case NodeKind::ConstType: type(static_cast<ConstType*>(t)->inner); break;
        case NodeKind::ArrayType:
          type(static_cast<ArrayType*>(t)->element);
          expr(static_cast<ArrayType*>(t)->size);
          expr(static_cast<ArrayType*>(t)->asIndex);
          break;
        case NodeKind::FunctionType:
          type(static_cast<FunctionType*>(t)->result);
          decls(static_cast<FunctionType*>(t)->params);
          expr(static_cast<FunctionType*>(t)->asCall);
          expr(static_cast<FunctionType*>(t)->noexceptCondition);
          break;
        case NodeKind::DecltypeType: expr(static_cast<DecltypeType*>(t)->expr); break;
        case NodeKind::MemberPointerType:
          type(static_cast<MemberPointerType*>(t)->classType);
          type(static_cast<MemberPointerType*>(t)->pointee);
          break;
        case NodeKind::PackType: node(static_cast<PackType*>(t)->pattern); break; // (a type, or an expression: `(I * 2)...`)
        case NodeKind::AutoType: type(static_cast<AutoType*>(t)->constraint); break; // (`Integral auto`, `SameAs<i32> auto`)
        default: break;
      }
    }

    void decl(Decl* d)
    {
      if (!first(d))
        return;
      each(d);
      if (prune && (*prune)(d))
        return; // (visited, what lies under it not: forEachNodeExcept)
      decls(d->templateParams);
      expr(d->when);
      switch (d->kind)
      {
        case NodeKind::NamespaceDecl:
          name(static_cast<NamespaceDecl*>(d)->nested);
          decls(static_cast<NamespaceDecl*>(d)->decls);
          break;
        case NodeKind::ParamDecl:
          type(static_cast<ParamDecl*>(d)->type);
          expr(static_cast<ParamDecl*>(d)->defaultValue);
          break;
        case NodeKind::VariableDecl:
        {
          auto* v = static_cast<VariableDecl*>(d);
          type(v->type);
          name(v->name);
          expr(v->init);
          expr(v->bitfield);
          exprs(v->structuredBindings);
          expr(v->alignment);
          expr(v->requiresClause);
          break;
        }
        case NodeKind::TemplateParamDecl:
          type(static_cast<TemplateParamDecl*>(d)->valueType);
          node(static_cast<TemplateParamDecl*>(d)->defaultArg);
          decls(static_cast<TemplateParamDecl*>(d)->innerParams);
          break;
        case NodeKind::ClassDecl:
        {
          auto* c = static_cast<ClassDecl*>(d);
          name(c->name);
          for (const ClassDecl::Base& b : c->bases)
            type(b.type);
          decls(c->members);
          expr(c->alignment);
          expr(c->requiresClause);
          expr(c->inlineLimit);
          break;
        }
        case NodeKind::EnumDecl:
        {
          auto* e = static_cast<EnumDecl*>(d);
          name(e->name);
          type(e->underlying);
          decls(e->enumerators);
          decls(e->members);
          break;
        }
        case NodeKind::EnumeratorDecl: expr(static_cast<EnumeratorDecl*>(d)->value); break;
        case NodeKind::FunctionDecl:
        {
          auto* f = static_cast<FunctionDecl*>(d);
          type(f->returnType);
          name(f->name);
          decls(f->params);
          type(f->trailingReturn);
          stmt(f->body);
          for (const FunctionDecl::CtorInit& init : f->ctorInits)
          {
            name(init.member);
            exprs(init.args);
          }
          expr(f->requiresClause);
          expr(f->condition);
          expr(f->explicitCondition);
          expr(f->noexceptCondition);
          expr(f->overrideCondition);
          exprs(f->objectArgs);
          break;
        }
        case NodeKind::DeductionGuideDecl:
        {
          auto* g = static_cast<DeductionGuideDecl*>(d);
          name(g->name);
          decls(g->params);
          type(g->target);
          expr(g->requiresClause);
          break;
        }
        case NodeKind::ExplicitInstantiationDecl:
          type(static_cast<ExplicitInstantiationDecl*>(d)->type);
          expr(static_cast<ExplicitInstantiationDecl*>(d)->variable);
          break;
        case NodeKind::UsingAliasDecl: type(static_cast<UsingAliasDecl*>(d)->type); break;
        case NodeKind::UsingDirectiveDecl: name(static_cast<UsingDirectiveDecl*>(d)->name); break;
        case NodeKind::UsingNameDecl: name(static_cast<UsingNameDecl*>(d)->name); break;
        case NodeKind::StaticAssertDecl:
          expr(static_cast<StaticAssertDecl*>(d)->cond);
          expr(static_cast<StaticAssertDecl*>(d)->message);
          break;
        case NodeKind::FriendDecl:
          type(static_cast<FriendDecl*>(d)->type);
          decl(static_cast<FriendDecl*>(d)->decl);
          break;
        default: break;
      }
    }

    void stmt(Stmt* s)
    {
      if (!first(s))
        return;
      each(s);
      if (prune && (*prune)(s))
        return; // (visited, what lies under it not: forEachNodeExcept)
      switch (s->kind)
      {
        case NodeKind::BlockStmt:
          for (Stmt* x : static_cast<BlockStmt*>(s)->stmts)
            stmt(x);
          break;
        case NodeKind::ExprStmt: expr(static_cast<ExprStmt*>(s)->expr); break;
        case NodeKind::DeclStmt: decls(static_cast<DeclStmt*>(s)->decls); break;
        case NodeKind::IfStmt:
        {
          auto* c = static_cast<IfStmt*>(s);
          stmt(c->init);
          node(c->cond);
          stmt(c->then);
          stmt(c->else_);
          break;
        }
        case NodeKind::AssertStmt: expr(static_cast<AssertStmt*>(s)->cond); break;
        case NodeKind::ForStmt:
        {
          auto* c = static_cast<ForStmt*>(s);
          stmt(c->init);
          node(c->cond);
          expr(c->step);
          stmt(c->body);
          break;
        }
        case NodeKind::RangeForStmt:
        {
          auto* c = static_cast<RangeForStmt*>(s);
          decl(c->var);
          expr(c->range);
          stmt(c->body);
          break;
        }
        case NodeKind::ForConstexprStmt:
        {
          auto* c = static_cast<ForConstexprStmt*>(s);
          decl(c->var);
          node(c->list);
          stmt(c->body);
          for (Stmt* each : c->elementBodies)
            stmt(each);
          break;
        }
        case NodeKind::WhileStmt:
          node(static_cast<WhileStmt*>(s)->cond);
          stmt(static_cast<WhileStmt*>(s)->body);
          break;
        case NodeKind::DoStmt:
          stmt(static_cast<DoStmt*>(s)->body);
          expr(static_cast<DoStmt*>(s)->cond);
          break;
        case NodeKind::SwitchStmt:
        {
          auto* c = static_cast<SwitchStmt*>(s);
          stmt(c->init);
          node(c->cond);
          stmt(c->body);
          break;
        }
        case NodeKind::CaseStmt:
          expr(static_cast<CaseStmt*>(s)->value);
          expr(static_cast<CaseStmt*>(s)->rangeEnd);
          for (Expr* v : static_cast<CaseStmt*>(s)->moreValues)
            expr(v);
          break;
        case NodeKind::ReturnStmt: expr(static_cast<ReturnStmt*>(s)->value); break;
        case NodeKind::TryStmt:
        {
          auto* c = static_cast<TryStmt*>(s);
          stmt(c->body);
          for (const TryStmt::Handler& h : c->handlers)
          {
            decl(h.param);
            stmt(h.body);
          }
          break;
        }
        case NodeKind::AsmStmt:
        {
          // (its strings too: code generation reads their tokens, which a compile server's edit moves)
          auto* c = static_cast<AsmStmt*>(s);
          expr(c->templ);
          for (Span<AsmStmt::Operand> operands : {c->outputs, c->inputs})
            for (const AsmStmt::Operand& o : operands)
            {
              expr(o.constraint);
              expr(o.expr);
            }
          for (LiteralExpr* l : c->clobbers)
            expr(l);
          break;
        }
        default: break;
      }
    }

    void expr(Expr* e)
    {
      if (!first(e))
        return;
      each(e);
      if (prune && (*prune)(e))
        return; // (visited, what lies under it not: forEachNodeExcept)
      switch (e->kind)
      {
        case NodeKind::NameExpr: name(static_cast<NameExpr*>(e)->name); break;
        case NodeKind::CallExpr:
        {
          auto* c = static_cast<CallExpr*>(e);
          expr(c->callee);
          exprs(c->args);
          // A string literal's call: the nodes of the form its counts do not show too (CallExpr::literalForms), the
          // name's template argument or the call's two arguments.
          if (c->literalForms && c->callee && c->callee->kind == NodeKind::NameExpr && static_cast<NameExpr*>(c->callee)->name.parts.size() == 1)
          {
            const NamePart& part = static_cast<NameExpr*>(c->callee)->name.parts[0];
            node(part.templateArgs.data ? part.templateArgs.data[0] : nullptr);
            exprs(Span<Expr*>{c->args.data, c->args.data ? 2u : 0u});
          }
          break;
        }
        case NodeKind::IndexExpr:
          expr(static_cast<IndexExpr*>(e)->base);
          exprs(static_cast<IndexExpr*>(e)->args);
          break;
        case NodeKind::MemberExpr:
        {
          auto* c = static_cast<MemberExpr*>(e);
          expr(c->base);
          name(c->member);
          expr(c->dynamicMember);
          break;
        }
        case NodeKind::UnaryExpr: expr(static_cast<UnaryExpr*>(e)->operand); break;
        case NodeKind::BinaryExpr:
          expr(static_cast<BinaryExpr*>(e)->lhs);
          expr(static_cast<BinaryExpr*>(e)->rhs);
          break;
        case NodeKind::ConditionalExpr:
        {
          auto* c = static_cast<ConditionalExpr*>(e);
          expr(c->cond);
          expr(c->then);
          expr(c->else_);
          break;
        }
        case NodeKind::CastExpr:
          type(static_cast<CastExpr*>(e)->type);
          expr(static_cast<CastExpr*>(e)->operand);
          break;
        case NodeKind::NamedCastExpr:
          type(static_cast<NamedCastExpr*>(e)->type);
          expr(static_cast<NamedCastExpr*>(e)->operand);
          break;
        case NodeKind::SizeofExpr:
          type(static_cast<SizeofExpr*>(e)->type);
          expr(static_cast<SizeofExpr*>(e)->operand);
          break;
        case NodeKind::PackElementExpr: expr(static_cast<PackElementExpr*>(e)->pattern); break; // (the walk's: design.md 32)
        case NodeKind::NameofExpr: expr(static_cast<NameofExpr*>(e)->operand); break;
        case NodeKind::NoexceptExpr: expr(static_cast<NoexceptExpr*>(e)->operand); break;
        case NodeKind::NewExpr:
        {
          auto* c = static_cast<NewExpr*>(e);
          type(c->type);
          exprs(c->placement);
          exprs(c->args);
          break;
        }
        case NodeKind::DeleteExpr: expr(static_cast<DeleteExpr*>(e)->operand); break;
        case NodeKind::LambdaExpr:
        {
          auto* c = static_cast<LambdaExpr*>(e);
          decls(c->templateParams);
          decls(c->params);
          type(c->returnType);
          for (const LambdaCapture& cap : c->captures)
          {
            decl(cap.decl);
            expr(cap.init);
          }
          stmt(c->body);
          decl(c->closure);
          expr(c->noexceptCondition);
          expr(c->requiresClause);
          for (const LambdaExpr::ElementCopy* each = c->elementCopies; each; each = each->next)
            if (each->lambda->body != c->body) // (c has one's)
            {
              decls(each->lambda->params);
              type(each->lambda->returnType);
              for (const LambdaCapture& cap : each->lambda->captures)
              {
                decl(cap.decl);
                expr(cap.init);
              }
              stmt(each->lambda->body);
              expr(each->lambda->noexceptCondition);
              expr(each->lambda->requiresClause);
            }
          break;
        }
        case NodeKind::BraceInitExpr:
          exprs(static_cast<BraceInitExpr*>(e)->args);
          exprs(static_cast<BraceInitExpr*>(e)->indexes); // (C's `[N] = value`: null where an element has none)
          break;
        case NodeKind::ThrowExpr: expr(static_cast<ThrowExpr*>(e)->operand); break;
        case NodeKind::FunctionalCastExpr:
          type(static_cast<FunctionalCastExpr*>(e)->type);
          exprs(static_cast<FunctionalCastExpr*>(e)->args);
          break;
        case NodeKind::TypeidExpr: node(static_cast<TypeidExpr*>(e)->operand); break;
        case NodeKind::FoldExpr:
          expr(static_cast<FoldExpr*>(e)->lhs);
          expr(static_cast<FoldExpr*>(e)->rhs);
          break;
        case NodeKind::RequiresExpr:
        {
          auto* c = static_cast<RequiresExpr*>(e);
          decls(c->params);
          exprs(c->requirements);
          for (Type* t : c->typeRequirements)
            type(t);
          for (Type* t : c->resultConstraints)
            if (t)
              type(t);
          exprs(c->nested);
          break;
        }
        case NodeKind::ParenExpr: expr(static_cast<ParenExpr*>(e)->inner); break;
        default: break;
      }
    }

    const std::function<void(Node*)>& each;
    VisitedNodes seen; // a node reached twice (an init-capture's expression) is visited once
    const std::function<bool(Node*)>* prune = nullptr;
  };
}

void forEachNode(Span<Decl*> decls, const std::function<void(Node*)>& each)
{
  Walk w{each, {}};
  w.decls(decls);
}

void forEachNode(Node* root, const std::function<void(Node*)>& each)
{
  Walk w{each, {}};
  w.node(root);
}

void forEachNodeExcept(Node* root, const std::function<void(Node*)>& each, const std::function<bool(Node*)>& prune)
{
  Walk w{each, {}, &prune};
  w.node(root);
}

bool statementPath(Stmt* s, Stmt* target, std::vector<Stmt*>& path, int depth)
{
  if (!s || depth > 4096) // (as deep as anything the walk goes into)
    return false;
  path.push_back(s);
  if (s == target)
    return true;
  auto in = [&](Stmt* c) { return statementPath(c, target, path, depth + 1); };
  bool found = false;
  switch (s->kind)
  {
    case NodeKind::BlockStmt:
      for (Stmt* c : static_cast<BlockStmt*>(s)->stmts)
        if ((found = in(c)))
          break;
      break;
    case NodeKind::IfStmt: found = in(static_cast<IfStmt*>(s)->init) || in(static_cast<IfStmt*>(s)->then) || in(static_cast<IfStmt*>(s)->else_); break;
    case NodeKind::ForStmt: found = in(static_cast<ForStmt*>(s)->init) || in(static_cast<ForStmt*>(s)->body); break;
    case NodeKind::RangeForStmt: found = in(static_cast<RangeForStmt*>(s)->body); break;
    case NodeKind::ForConstexprStmt: found = in(static_cast<ForConstexprStmt*>(s)->body); break; // (the body being emitted: an element's copy)
    case NodeKind::WhileStmt: found = in(static_cast<WhileStmt*>(s)->body); break;
    case NodeKind::DoStmt: found = in(static_cast<DoStmt*>(s)->body); break;
    case NodeKind::SwitchStmt: found = in(static_cast<SwitchStmt*>(s)->init) || in(static_cast<SwitchStmt*>(s)->body); break;
    case NodeKind::TryStmt:
      found = in(static_cast<TryStmt*>(s)->body);
      for (const TryStmt::Handler& h : static_cast<TryStmt*>(s)->handlers)
        found = found || in(h.body);
      break;
    default: break;
  }
  if (!found)
    path.pop_back();
  return found;
}

void forEachDefinitionNode(const FunctionDecl* f, const std::function<void(Node*)>& each)
{
  Walk w{each, {}};
  w.node(f->body);
  for (const FunctionDecl::CtorInit& init : f->ctorInits)
  {
    w.name(init.member);
    w.exprs(init.args);
  }
}

bool isConstantLocal(const VariableDecl* v)
{
  return v->parent && v->parent->kind == NodeKind::FunctionDecl && !(v->flags & (DF_Static | DF_ThreadLocal | DF_Extern | DF_Typedef)) &&
         ((v->flags & DF_Constexpr) || (v->type && v->type->kind == NodeKind::ConstType));
}

NameExpr* nameWithin(Expr* e, Expr*& address)
{
  auto within = [](Expr* x)
  {
    while (x && x->kind == NodeKind::ParenExpr)
      x = static_cast<ParenExpr*>(x)->inner;
    return x;
  };
  e = within(e);
  auto* u = e && e->kind == NodeKind::UnaryExpr ? static_cast<UnaryExpr*>(e) : nullptr;
  address = u && !u->isKeyword && !u->postfix && P(u->op) == P::Amp ? u : nullptr;
  if (address)
    e = within(u->operand);
  return e && e->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(e)->name.empty() ? static_cast<NameExpr*>(e) : nullptr;
}

NameExpr* functionNamed(Expr* e, Expr*& address)
{
  NameExpr* n = nameWithin(e, address);
  return n && n->resolved && n->resolved->kind == NodeKind::FunctionDecl ? n : nullptr;
}

bool isParameterPack(const Decl* d)
{
  if (d && d->kind == NodeKind::VariableDecl)
  {
    const Expr* init = static_cast<const VariableDecl*>(d)->init;
    auto* u = init && init->kind == NodeKind::UnaryExpr ? static_cast<const UnaryExpr*>(init) : nullptr;
    return u && !u->isKeyword && u->postfix && P(u->op) == P::Ellipsis;
  }
  return d && d->kind == NodeKind::ParamDecl && static_cast<const ParamDecl*>(d)->isPack;
}

bool expandsItsPacks(const Node* n)
{
  switch (n->kind)
  {
    case NodeKind::PackType: case NodeKind::FoldExpr: return true;
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<const UnaryExpr*>(n);
      return !u->isKeyword && u->postfix && P(u->op) == P::Ellipsis;
    }
    case NodeKind::SizeofExpr: return static_cast<const SizeofExpr*>(n)->isPack;
    case NodeKind::ParamDecl: return static_cast<const ParamDecl*>(n)->isPack;
    case NodeKind::TemplateParamDecl: return static_cast<const TemplateParamDecl*>(n)->isPack;
    default: return false;
  }
}

void forEachUnexpandedName(Node* written, const std::function<void(const QualifiedName&, uint32_t, const Node*)>& each)
{
  // What a declaration's own `...` expands, which no node says: a member initializer's name and a using-declaration's.
  std::unordered_set<const Node*> expanded;
  std::unordered_set<const Node*> variables; // (range-fors': the walk of the loop is theirs)
  const auto expand = [&](const QualifiedName& name)
  {
    expanded.insert(name.typeQualifier);
    for (const NamePart& part : name.parts)
    {
      expanded.insert(part.templateArgs.begin(), part.templateArgs.end());
      expanded.insert(part.convType);
    }
  };
  const std::function<bool(Node*)> apart = [&](Node* n)
  {
    if (n == written)
      return false;
    const bool declares = n->kind > NodeKind::PackType && n->kind <= NodeKind::ImportDecl && n->kind != NodeKind::ParamDecl &&
                          n->kind != NodeKind::TemplateParamDecl && n->kind != NodeKind::EnumeratorDecl && !variables.count(n);
    return declares || n->kind == NodeKind::NameofExpr || expandsItsPacks(n) || expanded.count(n);
  };
  forEachNodeExcept(written, [&](Node* n)
  {
    if (apart(n))
      return;
    switch (n->kind)
    {
      case NodeKind::NameExpr: each(static_cast<NameExpr*>(n)->name, n->token, n); break;
      case NodeKind::NamedType: each(static_cast<NamedType*>(n)->name, n->token, n); break;
      case NodeKind::FunctionDecl:
        for (const FunctionDecl::CtorInit& init : static_cast<FunctionDecl*>(n)->ctorInits)
          if (init.isPack)
          {
            expand(init.member);
            expanded.insert(init.args.begin(), init.args.end());
          }
          else
            each(init.member, init.args.empty() || !init.args[0] ? n->token : init.args[0]->token, n);
        break;
      case NodeKind::UsingNameDecl:
        if (auto* u = static_cast<UsingNameDecl*>(n); u->isPack)
          expand(u->name);
        else
          each(u->name, n->token, n);
        break;
      case NodeKind::RangeForStmt: variables.insert(static_cast<RangeForStmt*>(n)->var); break;
      case NodeKind::ForConstexprStmt: // (`for constexpr (auto x : args)`: the body is the pattern of a pack that is the list)
        if (Node* list = static_cast<ForConstexprStmt*>(n)->list; list && (list->kind == NodeKind::NameExpr || list->kind == NodeKind::NamedType))
          expanded.insert(list);
        break;
      default: break;
    }
  }, apart);
}

void forEachPatternName(Node* pattern, const std::function<void(Node*)>& each)
{
  std::unordered_set<uint32_t> own;
  std::unordered_set<const Decl*> declared; // (what own names: a name that a walk has resolved tells which one it is, `[&] { use(v); { T v = 1; use(v); } }`)
  // (what initializes a lambda's captures is in no scope of the lambda's, [expr.prim.lambda.capture] 6. Until 2026-12-25 the pack in
  // `([v = v] { return use(v); }() + ...)` was taken for the captured variable: "a fold expression that expands no parameter pack".)
  std::unordered_set<const Node*> initializers;
  if (pattern->kind == NodeKind::LambdaExpr)
    for (const LambdaCapture& capture : static_cast<LambdaExpr*>(pattern)->captures)
      if (capture.init)
      {
        own.insert(capture.symbol);
        declared.insert(capture.decl);
        initializers.insert(capture.init);
        forEachPatternName(capture.init, each);
      }
  std::vector<Node*> names;
  forEachNodeExcept(pattern, [&](Node* n)
  {
    if (n->kind == NodeKind::ParamDecl || n->kind == NodeKind::VariableDecl)
      declared.insert(static_cast<const Decl*>(n));
    if (n->kind == NodeKind::ParamDecl)
      own.insert(static_cast<ParamDecl*>(n)->name);
    else if (n->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(n)->name.empty())
      own.insert(static_cast<VariableDecl*>(n)->name.last().symbol);
    else if ((n->kind == NodeKind::NameExpr || n->kind == NodeKind::NamedType) && !initializers.count(n))
      names.push_back(n);
  }, [&](Node* n) { return initializers.count(n) || expandsItsPacks(n); });
  for (Node* n : names)
  {
    const QualifiedName& name = n->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(n)->name : static_cast<NamedType*>(n)->name;
    const Decl* told = n->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(n)->resolved : static_cast<NamedType*>(n)->resolved;
    if (name.parts.size() != 1 || name.global || !own.count(name.parts[0].symbol) || (told && !declared.count(told)))
      each(n);
  }
}

PackNames packNamesIn(LambdaExpr* lambda, const Decl* d)
{
  PackNames names;
  // (`sizeof(v)`: the parser reads the name as a type's)
  auto isPack = [d](Node* n)
  {
    return (n->kind == NodeKind::NameExpr && static_cast<NameExpr*>(n)->resolved == d) ||
           (n->kind == NodeKind::NamedType && static_cast<NamedType*>(n)->resolved == d);
  };
  forEachPatternName(lambda->body, [&](Node* n) { names.alone += isPack(n); });
  forEachNodeExcept(lambda->body, [&](Node* n) { names.all += isPack(n); },
                    [](Node* n) { return n->kind == NodeKind::SizeofExpr && static_cast<SizeofExpr*>(n)->isPack; });
  return names;
}

std::string writtenText(Node* root, const std::function<void(const QualifiedName&, std::string&, std::unordered_set<const Node*>&)>& named,
                        const std::function<void(uint32_t)>& declared, const std::function<bool(Node*, std::string&)>& told)
{
  std::string out;
  std::unordered_set<const Node*> seenTo;
  auto number = [&](uint64_t n) { out += std::to_string(n) + ' '; };
  forEachNodeExcept(root, [&](Node* n)
  {
    if (n->kind == NodeKind::ParenExpr || seenTo.count(n))
      return;
    const bool asked = told && (uint8_t(n->kind) <= uint8_t(NodeKind::PackType) || n->kind == NodeKind::NameExpr || n->kind == NodeKind::LiteralExpr);
    if (asked && told(n, out))
    {
      seenTo.insert(n);
      return;
    }
    // (a name alone is a type to the parser in some places and an expression in others, and an object made of it, `X()`, a call)
    auto* call = n->kind == NodeKind::CallExpr ? static_cast<CallExpr*>(n) : nullptr;
    std::string type;
    const bool makes = call && told && call->callee->kind == NodeKind::NameExpr && told(call->callee, type);
    number(uint64_t(makes ? NodeKind::FunctionalCastExpr : n->kind == NodeKind::NameExpr ? NodeKind::NamedType : n->kind));
    switch (n->kind)
    {
      case NodeKind::NamedType: named(static_cast<NamedType*>(n)->name, out, seenTo); break;
      case NodeKind::NameExpr: named(static_cast<NameExpr*>(n)->name, out, seenTo); break;
      case NodeKind::MemberExpr:
        number(uint64_t(static_cast<MemberExpr*>(n)->op));
        if (!static_cast<MemberExpr*>(n)->member.empty())
          number(static_cast<MemberExpr*>(n)->member.last().symbol);
        break;
      case NodeKind::BuiltinType:
      {
        auto* t = static_cast<BuiltinType*>(n);
        number(uint64_t(t->keyword));
        number(t->longCount * 4u + (t->isUnsigned ? 2u : 0u) + (t->isSigned ? 1u : 0u));
        break;
      }
      case NodeKind::ConstType: number((static_cast<ConstType*>(n)->isConst ? 2u : 0u) + (static_cast<ConstType*>(n)->isVolatile ? 1u : 0u)); break;
      case NodeKind::ArrayType: number(static_cast<ArrayType*>(n)->size ? 1 : 0); break;
      case NodeKind::FunctionType:
      {
        auto* t = static_cast<FunctionType*>(n);
        number(t->params.size());
        number((t->isConst ? 1u : 0u) + (t->isVolatile ? 2u : 0u) + (t->isNoexcept ? 4u : 0u) + (t->isVariadic ? 8u : 0u) + t->refQualifier * 16u);
        break;
      }
      case NodeKind::DecltypeType: number(static_cast<DecltypeType*>(n)->isAuto ? 1 : 0); break;
      case NodeKind::AutoType: number(static_cast<AutoType*>(n)->isDecltypeAuto ? 1 : 0); break;
      case NodeKind::ParamDecl: declared(static_cast<ParamDecl*>(n)->name); break;
      case NodeKind::TemplateParamDecl: declared(static_cast<TemplateParamDecl*>(n)->name); break;
      case NodeKind::LiteralExpr:
      {
        auto* l = static_cast<LiteralExpr*>(n);
        if (l->file && l->file->tokens && l->token < l->file->tokens->size())
        {
          const Token& t = (*l->file->tokens)[l->token];
          out += l->file->text.substr(t.offset, t.length);
          out += ' ';
        }
        else
          number(uint64_t(l->keyword));
        break;
      }
      case NodeKind::UnaryExpr:
      {
        auto* u = static_cast<UnaryExpr*>(n);
        number(u->op);
        number((u->isKeyword ? 1u : 0u) + (u->postfix ? 2u : 0u) + (u->ofOffsetof ? 4u : 0u));
        break;
      }
      case NodeKind::BinaryExpr: number(static_cast<BinaryExpr*>(n)->op); number(static_cast<BinaryExpr*>(n)->isKeyword ? 1 : 0); break;
      case NodeKind::FoldExpr: number(static_cast<FoldExpr*>(n)->op); number(static_cast<FoldExpr*>(n)->lhs ? 1 : 0); break;
      case NodeKind::NamedCastExpr: number(uint64_t(static_cast<NamedCastExpr*>(n)->castKind)); break;
      case NodeKind::SizeofExpr: number(uint64_t(static_cast<SizeofExpr*>(n)->sizeofKind)); number(static_cast<SizeofExpr*>(n)->isPack ? 1 : 0); break;
      case NodeKind::CallExpr: number(call->args.size() * (makes ? 2 : 1)); break;
      case NodeKind::IndexExpr: number(static_cast<IndexExpr*>(n)->args.size()); break;
      case NodeKind::BraceInitExpr: number(static_cast<BraceInitExpr*>(n)->args.size()); break;
      case NodeKind::FunctionalCastExpr:
      {
        auto* made = static_cast<FunctionalCastExpr*>(n);
        number(made->args.size() * 2 + (made->braced ? 1 : 0));
        break;
      }
      case NodeKind::RequiresExpr:
      {
        auto* r = static_cast<RequiresExpr*>(n);
        number(r->params.size());
        number(r->requirements.size());
        number(r->typeRequirements.size());
        number(r->nested.size());
        for (Type* t : r->resultConstraints)
          number(t ? 1 : 0);
        for (uint8_t b : r->noexceptRequired)
          number(b);
        break;
      }
      default: break;
    }
  }, [&](Node* n) { return seenTo.count(n) != 0; });
  return out;
}

void markRequiredThis(Span<Decl*> decls)
{
  std::vector<Node*> declaredTypes;
  forEachNode(decls, [&](Node* n)
  {
    switch (n->kind)
    {
      case NodeKind::NameExpr:
      {
        QualifiedName& name = static_cast<NameExpr*>(n)->name;
        name.requiresThis = name.parts.size() == 1 && !name.global && !name.typeQualifier;
        break;
      }
      case NodeKind::NamedType: // (`Box<limit>`, `sizeof(limit)`: a constant the parser read as a type)
      {
        QualifiedName& name = static_cast<NamedType*>(n)->name;
        name.requiresThis = name.parts.size() == 1 && !name.global && !name.typeQualifier;
        break;
      }
      case NodeKind::ParamDecl:
        declaredTypes.push_back(static_cast<ParamDecl*>(n)->type);
        break;
      case NodeKind::FunctionDecl:
        declaredTypes.push_back(static_cast<FunctionDecl*>(n)->returnType); // (a trailing one is code: `this` is in scope there)
        break;
      // A data member's type keeps a bare name. So do, as before the walk reached them (until 2026-12-12 it did not, and a
      // compile server's kept file left their tokens stale), a class's, a variable template's, a deduction guide's and a
      // lambda's requires clause, a variable's alignas, a deduction guide's types, a lambda's and a function type's noexcept
      // condition and a placeholder's concept.
      case NodeKind::ClassDecl:
        for (Decl* member : static_cast<ClassDecl*>(n)->members)
          if (member->kind == NodeKind::VariableDecl)
            declaredTypes.push_back(static_cast<VariableDecl*>(member)->type);
        declaredTypes.push_back(static_cast<ClassDecl*>(n)->requiresClause);
        break;
      case NodeKind::VariableDecl:
        declaredTypes.push_back(static_cast<VariableDecl*>(n)->alignment);
        declaredTypes.push_back(static_cast<VariableDecl*>(n)->requiresClause);
        break;
      case NodeKind::DeductionGuideDecl:
      {
        auto* g = static_cast<DeductionGuideDecl*>(n);
        declaredTypes.insert(declaredTypes.end(), g->params.begin(), g->params.end());
        declaredTypes.push_back(g->target);
        declaredTypes.push_back(g->requiresClause);
        break;
      }
      case NodeKind::LambdaExpr:
        declaredTypes.push_back(static_cast<LambdaExpr*>(n)->noexceptCondition);
        declaredTypes.push_back(static_cast<LambdaExpr*>(n)->requiresClause);
        break;
      case NodeKind::FunctionType:
        declaredTypes.push_back(static_cast<FunctionType*>(n)->noexceptCondition);
        break;
      case NodeKind::AutoType:
        declaredTypes.push_back(static_cast<AutoType*>(n)->constraint);
        break;
      default:
        break;
    }
  });
  for (Node* type : declaredTypes)
    forEachNode(type, [](Node* n)
    {
      if (n->kind == NodeKind::NameExpr)
        static_cast<NameExpr*>(n)->name.requiresThis = false;
      else if (n->kind == NodeKind::NamedType)
        static_cast<NamedType*>(n)->name.requiresThis = false;
    });
}

namespace
{
  // A class whose names are being marked, and the classes it is written in.
  struct MarkedClass
  {
    ClassDecl* decl;
    const MarkedClass* around;
    std::unordered_map<uint32_t, uint32_t> firstDeclared; // each member's name, the token of its first declaration in the class
  };

  void addMembers(std::unordered_map<uint32_t, uint32_t>& first, Span<Decl*> members)
  {
    auto add = [&](uint32_t symbol, uint32_t token)
    {
      if (auto [it, added] = first.emplace(symbol, token); !added)
        it->second = std::min(it->second, token);
    };
    auto addName = [&](const QualifiedName& name, uint32_t token)
    {
      if (!name.empty() && !name.last().special)
        add(name.last().symbol, token);
    };
    for (Decl* m : members)
      switch (m->kind)
      {
        case NodeKind::ClassDecl:
          if (static_cast<ClassDecl*>(m)->name.empty()) // (an anonymous union's members are the class's names)
            addMembers(first, static_cast<ClassDecl*>(m)->members);
          else if (static_cast<ClassDecl*>(m)->name.parts.size() == 1)
            addName(static_cast<ClassDecl*>(m)->name, m->token);
          break;
        case NodeKind::EnumDecl:
          addName(static_cast<EnumDecl*>(m)->name, m->token);
          if (!static_cast<EnumDecl*>(m)->isClass)
            for (Decl* e : static_cast<EnumDecl*>(m)->enumerators)
              if (e->kind == NodeKind::EnumeratorDecl)
                add(static_cast<EnumeratorDecl*>(e)->name, e->token);
          break;
        case NodeKind::FunctionDecl:
          if (!(m->flags & DF_Constructor)) // (whose name is the class's, there from its head)
            addName(static_cast<FunctionDecl*>(m)->name, m->token);
          break;
        case NodeKind::VariableDecl: addName(static_cast<VariableDecl*>(m)->name, m->token); break;
        case NodeKind::UsingAliasDecl: add(static_cast<UsingAliasDecl*>(m)->name, m->token); break;
        case NodeKind::UsingNameDecl:
        {
          const QualifiedName& name = static_cast<UsingNameDecl*>(m)->name;
          size_t n = name.parts.size();
          if (n < 2 || name.parts[n - 2].symbol != name.parts[n - 1].symbol) // (`using Base::Base;`, the base's constructors: no name)
            addName(name, m->token);
          break;
        }
        default: break;
      }
  }
}

void markLaterMembers(Span<Decl*> decls)
{
  // (a class in a function's body keeps the names it has: the body completes the classes around the function, not that one)
  std::deque<MarkedClass> classes;
  auto addClass = [&](ClassDecl* c, const MarkedClass* around)
  {
    classes.push_back({c, around, {}});
    addMembers(classes.back().firstDeclared, c->members);
  };
  std::vector<Span<Decl*>> scopes{decls};
  while (!scopes.empty())
  {
    Span<Decl*> scopeDecls = scopes.back();
    scopes.pop_back();
    for (Decl* d : scopeDecls)
      if (d->kind == NodeKind::NamespaceDecl)
        scopes.push_back(static_cast<NamespaceDecl*>(d)->decls);
      else if (d->kind == NodeKind::ClassDecl)
        addClass(static_cast<ClassDecl*>(d), nullptr);
  }
  for (size_t k = 0; k < classes.size(); ++k)
  {
    const MarkedClass& c = classes[k]; // (a deque's elements stay where they are)
    // before: the declaration a function's names stand in, which is no name for them yet ([basic.scope.pdecl] 1)
    auto mark = [&c](Node* root, uint32_t before = UINT32_MAX)
    {
      if (root)
        forEachNode(root, [&](Node* n)
        {
          QualifiedName* name = n->kind == NodeKind::NameExpr    ? &static_cast<NameExpr*>(n)->name
                                : n->kind == NodeKind::NamedType ? &static_cast<NamedType*>(n)->name
                                                                 : nullptr;
          if (!name || name->parts.size() != 1 || name->global || name->typeQualifier || name->parts[0].special)
            return;
          int level = 0;
          for (const MarkedClass* in = &c; in && level < 16; in = in->around, ++level)
            if (auto it = in->firstDeclared.find(name->parts[0].symbol); it != in->firstDeclared.end() && it->second >= std::min(before, n->token))
              name->laterMembers |= uint16_t(1u << level);
        });
    };
    auto markTemplateParams = [&](Decl* d)
    {
      for (Decl* p : d->templateParams)
        if (p->kind == NodeKind::TemplateParamDecl)
        {
          mark(static_cast<TemplateParamDecl*>(p)->valueType);
          mark(static_cast<TemplateParamDecl*>(p)->defaultArg);
        }
    };
    for (Decl* m : c.decl->members)
    {
      if (m->kind == NodeKind::FriendDecl)
      {
        mark(static_cast<FriendDecl*>(m)->type);
        m = static_cast<FriendDecl*>(m)->decl;
        if (!m)
          continue;
      }
      markTemplateParams(m);
      switch (m->kind)
      {
        case NodeKind::ClassDecl:
        {
          auto* nested = static_cast<ClassDecl*>(m);
          for (const ClassDecl::Base& b : nested->bases)
            mark(b.type);
          mark(nested->alignment);
          mark(nested->requiresClause);
          addClass(nested, &c);
          break;
        }
        case NodeKind::FunctionDecl:
        {
          auto* f = static_cast<FunctionDecl*>(m);
          mark(f->returnType, f->token);
          mark(f->trailingReturn, f->token);
          mark(f->requiresClause, f->token);
          mark(f->explicitCondition, f->token);
          for (Decl* p : f->params)
            if (p->kind == NodeKind::ParamDecl)
              mark(static_cast<ParamDecl*>(p)->type, f->token);
          break;
        }
        case NodeKind::VariableDecl:
        {
          auto* v = static_cast<VariableDecl*>(m);
          mark(v->type);
          mark(v->bitfield);
          mark(v->alignment);
          mark(v->requiresClause);
          if (v->flags & DF_Static) // (another's is a default member initializer)
            mark(v->init);
          break;
        }
        case NodeKind::EnumDecl:
          mark(static_cast<EnumDecl*>(m)->underlying);
          for (Decl* e : static_cast<EnumDecl*>(m)->enumerators)
            if (e->kind == NodeKind::EnumeratorDecl)
              mark(static_cast<EnumeratorDecl*>(e)->value);
          break;
        case NodeKind::UsingAliasDecl: mark(static_cast<UsingAliasDecl*>(m)->type, m->token); break;
        case NodeKind::StaticAssertDecl: mark(static_cast<StaticAssertDecl*>(m)->cond); break;
        default: break;
      }
    }
  }
}

uint32_t ParsedFile::offsetNow(uint32_t offset, size_t editsThen) const
{
  for (size_t e = editsThen; e < edits.size() && offset != UINT32_MAX; ++e)
  {
    const std::vector<OffsetRun>& runs = edits[e];
    auto after = std::upper_bound(runs.begin(), runs.end(), offset, [](uint32_t o, const OffsetRun& r) { return o < r.from; });
    offset = after != runs.begin() && offset < (after - 1)->to ? (after - 1)->at + (offset - (after - 1)->from) : UINT32_MAX;
  }
  return offset;
}

void forEachMember(const Decl* type, const std::function<void(Decl*)>& each)
{
  auto eachOf = [&](Span<Decl*> list)
  {
    for (Decl* m : list)
      if (m)
      {
        each(m);
        forEachMember(m, each);
      }
  };
  if (type->kind == NodeKind::ClassDecl)
    eachOf(static_cast<const ClassDecl*>(type)->members);
  else if (type->kind == NodeKind::EnumDecl)
  {
    eachOf(static_cast<const EnumDecl*>(type)->enumerators);
    eachOf(static_cast<const EnumDecl*>(type)->members);
  }
}

void remapNodeTokens(Node* n, const std::function<uint32_t(uint32_t)>& remap)
{
  n->token = remap(n->token);
  if (n->kind > NodeKind::PackType && n->kind <= NodeKind::ImportDecl)
  {
    auto* d = static_cast<Decl*>(n);
    if (d->endToken)
      d->endToken = remap(d->endToken - 1) + 1; // one past the last
    if (n->kind == NodeKind::MacroDecl && static_cast<MacroDecl*>(n)->endToken)
      static_cast<MacroDecl*>(n)->endToken = remap(static_cast<MacroDecl*>(n)->endToken - 1) + 1;
    if (n->kind == NodeKind::ErrorDecl && static_cast<ErrorDecl*>(n)->endToken)
      static_cast<ErrorDecl*>(n)->endToken = remap(static_cast<ErrorDecl*>(n)->endToken - 1) + 1;
    if (n->kind == NodeKind::ImportDecl)
      static_cast<ImportDecl*>(n)->pathToken = remap(static_cast<ImportDecl*>(n)->pathToken);
    if (n->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(n)->conversionMark != UINT32_MAX)
      static_cast<FunctionDecl*>(n)->conversionMark = remap(static_cast<FunctionDecl*>(n)->conversionMark); // (its `explicit`)
  }
  else if (n->kind == NodeKind::AssertStmt)
  {
    auto* a = static_cast<AssertStmt*>(n);
    a->startToken = remap(a->startToken);
    if (a->endToken)
      a->endToken = remap(a->endToken - 1) + 1;
  }
  else if (n->kind == NodeKind::ErrorStmt && static_cast<ErrorStmt*>(n)->endToken)
    static_cast<ErrorStmt*>(n)->endToken = remap(static_cast<ErrorStmt*>(n)->endToken - 1) + 1;
  else if (n->kind == NodeKind::NameExpr && static_cast<NameExpr*>(n)->name.copiedBy != UINT32_MAX)
    static_cast<NameExpr*>(n)->name.copiedBy = remap(static_cast<NameExpr*>(n)->name.copiedBy); // (the lambda that holds a copy)
  // (a block's closing brace itself: its line is the function's last and where the block's objects are destroyed, in --debug-info;
  // until 2026-11-10 a kept function emitted again for its moved lines gave the line of the token as many places before it as the
  // edit added, kpp/server_moved_lines_keep_closing_brace_lines)
  else if (n->kind == NodeKind::BlockStmt && static_cast<BlockStmt*>(n)->endToken)
    static_cast<BlockStmt*>(n)->endToken = remap(static_cast<BlockStmt*>(n)->endToken);
  // (the function of a lambda, which stands where the lambda does and which no walk comes to)
  else if (n->kind == NodeKind::LambdaExpr && static_cast<LambdaExpr*>(n)->ownFunction)
    static_cast<LambdaExpr*>(n)->ownFunction->token = n->token;
}
