#include "instance.hpp"
#include <algorithm>
#include <cstring>
#include <vector>

// Nodes are copied byte for byte first (every scalar field, and the pointers to what stays shared),
// then the pointers to the parts the copy owns are replaced by copies of their own. Declarations
// copied are remembered, so that references inside the copy to them (a name naming a parameter or
// a local, a type naming a local alias, a closure and its lambda) point to the copies.

template<typename T>
T* InstanceCopier::raw(const T* n)
{
  auto* copy = static_cast<T*>(arena.allocate(sizeof(T), alignof(T)));
  std::memcpy(static_cast<void*>(copy), static_cast<const void*>(n), sizeof(T));
  ++nodes;
  if (blocks)
    blocks->push_back({copy, sizeof(T), true, elementBodyDepth > 0});
  return copy;
}

template<typename T, typename F>
Span<T> InstanceCopier::span(Span<T> s, F&& each)
{
  if (s.empty())
    return s;
  Span<T> out;
  out.data = arena.array(s.data, s.count);
  out.count = s.count;
  if (blocks)
    blocks->push_back({out.data, sizeof(T) * s.count, false, elementBodyDepth > 0});
  for (uint32_t i = 0; i < out.count; ++i)
    each(out.data[i]);
  return out;
}

Span<Expr*> InstanceCopier::exprs(Span<Expr*> s)
{
  return span(s, [&](Expr*& e) { e = expr(e); });
}

Span<Decl*> InstanceCopier::declList(Span<Decl*> s)
{
  return span(s, [&](Decl*& d) { d = decl(d); });
}

QualifiedName InstanceCopier::name(const QualifiedName& q)
{
  QualifiedName out = q;
  out.parts = span(q.parts, [&](NamePart& part)
  {
    part.templateArgs = span(part.templateArgs, [&](Node*& a) { a = node(a); });
    part.convType = type(part.convType);
  });
  out.typeQualifier = type(q.typeQualifier);
  return out;
}

// A name an expression or a type uses keeps the template's parts when none owns a node: nothing writes such a part after
// parsing, and a copy would equal the original (a declaration's name is copied, as a closure's is renamed in place). A part
// whose template arguments are set, even to none, is copied: a string literal's call chooses its form by writing it.
QualifiedName InstanceCopier::usedName(const QualifiedName& q)
{
  for (const NamePart& part : q.parts)
    if (part.templateArgs.data || part.convType)
      return name(q);
  QualifiedName out = q;
  out.typeQualifier = type(q.typeQualifier);
  return out;
}

Node* InstanceCopier::node(const Node* n)
{
  if (!n)
    return nullptr;
  NodeKind k = n->kind;
  if (k <= NodeKind::PackType)
    return type(static_cast<const Type*>(n));
  if (k <= NodeKind::ImportDecl)
    return decl(static_cast<const Decl*>(n));
  if (k <= NodeKind::MacroStmt)
    return stmt(static_cast<const Stmt*>(n));
  return expr(static_cast<const Expr*>(n));
}

Type* InstanceCopier::type(const Type* t)
{
  if (!t)
    return nullptr;
  switch (t->kind)
  {
    case NodeKind::NamedType:
    {
      auto* c = raw(static_cast<const NamedType*>(t));
      c->name = usedName(c->name);
      return c;
    }
    case NodeKind::BuiltinType: return raw(static_cast<const BuiltinType*>(t));
    case NodeKind::AutoType: return raw(static_cast<const AutoType*>(t));
    case NodeKind::PointerType:
    {
      auto* c = raw(static_cast<const PointerType*>(t));
      c->pointee = type(c->pointee);
      return c;
    }
    case NodeKind::LRefType:
    {
      auto* c = raw(static_cast<const LRefType*>(t));
      c->referenced = type(c->referenced);
      return c;
    }
    case NodeKind::RRefType:
    {
      auto* c = raw(static_cast<const RRefType*>(t));
      c->referenced = type(c->referenced);
      return c;
    }
    case NodeKind::ConstType:
    {
      auto* c = raw(static_cast<const ConstType*>(t));
      c->inner = type(c->inner);
      return c;
    }
    case NodeKind::ArrayType:
    {
      auto* c = raw(static_cast<const ArrayType*>(t));
      c->element = type(c->element);
      c->size = expr(c->size);
      c->asIndex = expr(c->asIndex);
      return c;
    }
    case NodeKind::FunctionType:
    {
      auto* c = raw(static_cast<const FunctionType*>(t));
      c->result = type(c->result);
      c->params = declList(c->params);
      c->asCall = expr(c->asCall);
      c->noexceptCondition = expr(c->noexceptCondition);
      return c;
    }
    case NodeKind::DecltypeType:
    {
      auto* c = raw(static_cast<const DecltypeType*>(t));
      c->expr = expr(c->expr);
      return c;
    }
    case NodeKind::MemberPointerType:
    {
      auto* c = raw(static_cast<const MemberPointerType*>(t));
      c->classType = type(c->classType);
      c->pointee = type(c->pointee);
      return c;
    }
    case NodeKind::PackType:
    {
      auto* c = raw(static_cast<const PackType*>(t));
      // (a type, or an expression in a template's arguments: `IndexSequence<(I * 2)...>`)
      if (c->pattern && uint8_t(c->pattern->kind) > uint8_t(NodeKind::PackType))
        c->pattern = static_cast<Type*>(static_cast<Node*>(expr(static_cast<const Expr*>(static_cast<const Node*>(c->pattern)))));
      else
        c->pattern = type(c->pattern);
      return c;
    }
    default: return const_cast<Type*>(t);
  }
}

Decl* InstanceCopier::decl(const Decl* d)
{
  if (!d)
    return nullptr;
  if (auto it = decls.find(const_cast<Decl*>(d)); it != decls.end())
    return it->second; // reached twice (a declaration listed in two places)
  if (forConstants && d != root && sharedByConstants(d))
    return const_cast<Decl*>(d);
  Decl* copy = nullptr;
  switch (d->kind)
  {
    case NodeKind::ParamDecl:
    {
      auto* c = raw(static_cast<const ParamDecl*>(d));
      decls[const_cast<Decl*>(d)] = c;
      c->type = type(c->type);
      c->defaultValue = expr(c->defaultValue);
      copy = c;
      break;
    }
    case NodeKind::VariableDecl:
    {
      auto* c = raw(static_cast<const VariableDecl*>(d));
      decls[const_cast<Decl*>(d)] = c;
      // The parser's `T x(args)` is a cast that shares the declaration's type (parseInitializer), by which the walker, the
      // interpreter and codegen tell it from one written `T(args)`: the copy's shares the copy's type. Until 2026-12-02 each
      // had a copy of its own, so an instance's `T& r(h.held)` was a cast to T&, a temporary made by T's copy constructor,
      // and r was bound to it, silently (RapidJSON's `InputStream& s(copy.s);` read a copy of its stream).
      bool direct = c->init && c->init->kind == NodeKind::FunctionalCastExpr && static_cast<FunctionalCastExpr*>(c->init)->type == c->type;
      c->type = type(c->type);
      c->name = name(c->name);
      c->init = expr(c->init);
      if (direct && c->init && c->init->kind == NodeKind::FunctionalCastExpr)
        static_cast<FunctionalCastExpr*>(c->init)->type = c->type;
      c->bitfield = expr(c->bitfield);
      // (Until 2026-12-24 `alignas(level) u8 b;` stayed the template's one node, whose name each instance's walk resolved to its
      // own `constexpr i32 level`: every instance had the alignment of the one walked last, SILENT: spec
      // templates/alignas_in_a_template_s_body_is_each_instance_s_own.)
      c->alignment = expr(c->alignment);
      c->requiresClause = expr(c->requiresClause);
      c->structuredBindings = exprs(c->structuredBindings);
      // A tuple-like binding's hidden `auto&& a = get<i>(e)` belongs to the nodes whose walk made it
      // (Walker::tupleBindings, which walks it again when it walks them again): the copy's walk
      // makes its own.
      for (Expr* b : c->structuredBindings)
        if (auto* n = static_cast<NameExpr*>(b);
            n->resolved && n->resolved->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(n->resolved)->tupleBinding)
        {
          n->resolved = nullptr;
          ownTypesMade = true;
        }
      copy = c;
      break;
    }
    case NodeKind::TemplateParamDecl:
    {
      auto* c = raw(static_cast<const TemplateParamDecl*>(d));
      decls[const_cast<Decl*>(d)] = c;
      c->valueType = type(c->valueType);
      c->defaultArg = node(c->defaultArg);
      c->innerParams = declList(c->innerParams);
      copy = c;
      break;
    }
    case NodeKind::ClassDecl:
    {
      // A class written inside the body (a local class, a lambda's closure): a class of this
      // instantiation, with members of its own.
      auto* c = raw(static_cast<const ClassDecl*>(d));
      decls[const_cast<Decl*>(d)] = c;
      c->ownScope = nullptr;
      ownTypesMade = true;
      ++typesCopied;
      c->templateParams = declList(c->templateParams);
      c->name = name(c->name);
      c->bases = span(c->bases, [&](ClassDecl::Base& b) { b.type = type(b.type); });
      c->members = declList(c->members);
      // (its storage members, copied with the members. Until 2026-12-24 the list stayed the template's own, in which each copy's
      // references were then set (fixReferences): `union enum Held : u8 { { {Count, i32}, {Level, T} } };` of a function template had one
      // instance's Level in every instance, SILENT: spec templates/typed_union_in_a_template_s_body_has_each_instance_s_alternatives)
      c->alternatives = declList(c->alternatives);
      c->alignment = expr(c->alignment);
      c->inlineLimit = expr(c->inlineLimit);
      copy = c;
      break;
    }
    case NodeKind::EnumDecl:
    {
      auto* c = raw(static_cast<const EnumDecl*>(d));
      decls[const_cast<Decl*>(d)] = c;
      c->ownScope = nullptr;
      ownTypesMade = true;
      ++typesCopied;
      c->name = name(c->name);
      c->underlying = type(c->underlying);
      c->enumerators = declList(c->enumerators);
      c->members = declList(c->members);
      copy = c;
      break;
    }
    case NodeKind::EnumeratorDecl:
    {
      auto* c = raw(static_cast<const EnumeratorDecl*>(d));
      decls[const_cast<Decl*>(d)] = c;
      c->value = expr(c->value);
      copy = c;
      break;
    }
    case NodeKind::FunctionDecl:
    {
      auto* c = raw(static_cast<const FunctionDecl*>(d));
      decls[const_cast<Decl*>(d)] = c;
      if (d != root) // the instantiated function's own parameters are what its arguments bind: kept
        c->templateParams = declList(c->templateParams);
      if (d == bodiless)
      {
        c->body = nullptr;
        c->ctorInits = {};
      }
      c->returnType = type(c->returnType);
      c->name = name(c->name);
      c->params = declList(c->params);
      c->trailingReturn = type(c->trailingReturn);
      c->body = stmt(c->body);
      c->ctorInits = span(c->ctorInits, [&](FunctionDecl::CtorInit& init)
      {
        init.member = name(init.member);
        init.args = exprs(init.args);
      });
      c->requiresClause = expr(c->requiresClause);
      c->condition = expr(c->condition);
      c->explicitCondition = expr(c->explicitCondition);
      c->noexceptCondition = expr(c->noexceptCondition);
      c->overrideCondition = expr(c->overrideCondition);
      copy = c;
      break;
    }
    case NodeKind::UsingAliasDecl:
    {
      auto* c = raw(static_cast<const UsingAliasDecl*>(d));
      decls[const_cast<Decl*>(d)] = c;
      c->type = type(c->type);
      copy = c;
      break;
    }
    case NodeKind::UsingDirectiveDecl:
    {
      auto* c = raw(static_cast<const UsingDirectiveDecl*>(d));
      decls[const_cast<Decl*>(d)] = c;
      c->name = name(c->name);
      copy = c;
      break;
    }
    case NodeKind::UsingNameDecl:
    {
      auto* c = raw(static_cast<const UsingNameDecl*>(d));
      decls[const_cast<Decl*>(d)] = c;
      c->name = name(c->name);
      if (auto beside = decls.find(c->besideInBlock); beside != decls.end())
        c->besideInBlock = static_cast<UsingNameDecl*>(beside->second);
      copy = c;
      break;
    }
    case NodeKind::StaticAssertDecl:
    {
      auto* c = raw(static_cast<const StaticAssertDecl*>(d));
      decls[const_cast<Decl*>(d)] = c;
      c->cond = expr(c->cond);
      copy = c;
      break;
    }
    case NodeKind::FriendDecl:
    {
      auto* c = raw(static_cast<const FriendDecl*>(d));
      decls[const_cast<Decl*>(d)] = c;
      c->type = type(c->type);
      copy = c;
      break;
    }
    case NodeKind::MacroDecl: copy = raw(static_cast<const MacroDecl*>(d)); break;
    case NodeKind::ErrorDecl: copy = raw(static_cast<const ErrorDecl*>(d)); break;
    case NodeKind::EmptyDecl: copy = raw(static_cast<const EmptyDecl*>(d)); break;
    case NodeKind::AsmDecl: copy = raw(static_cast<const AsmDecl*>(d)); break;
    default: return const_cast<Decl*>(d); // a namespace or an import cannot appear in a body
  }
  // (A declaration in a `for constexpr` body has a type per element, which the elements' walks give it: what the nodes
  // copied cached is one element's, or the whole pack's.)
  if (!keepTypes || elementBodyDepth > 0)
    copy->cachedType.store(nullptr, std::memory_order_relaxed); // typed again, for this instantiation
  copy->typeDependencies.store(nullptr, std::memory_order_relaxed);
  copy->inCopy = true;
  if (copy != d && d->when)
  {
    copy->when = expr(d->when);
    if (!keepTypes)
    {
      copy->whenKnown = -1; // decided again, for this instantiation
      copy->whenSeen = 0;
    }
  }
  if (!decls.count(const_cast<Decl*>(d)))
    decls[const_cast<Decl*>(d)] = copy;
  return copy;
}

Stmt* InstanceCopier::stmt(const Stmt* s)
{
  if (!s)
    return nullptr;
  switch (s->kind)
  {
    case NodeKind::BlockStmt:
    {
      auto* c = raw(static_cast<const BlockStmt*>(s));
      c->stmts = span(c->stmts, [&](Stmt*& x) { x = stmt(x); });
      return c;
    }
    case NodeKind::ExprStmt:
    {
      auto* c = raw(static_cast<const ExprStmt*>(s));
      c->expr = expr(c->expr);
      return c;
    }
    case NodeKind::DeclStmt:
    {
      auto* c = raw(static_cast<const DeclStmt*>(s));
      c->decls = declList(c->decls);
      return c;
    }
    case NodeKind::IfStmt:
    {
      auto* c = raw(static_cast<const IfStmt*>(s));
      c->init = stmt(c->init);
      c->cond = node(c->cond);
      c->then = stmt(c->then);
      c->else_ = stmt(c->else_);
      if (!keepTypes)
      {
        c->constexprKnown = -1;
        c->constexprSeen = 0;
      }
      return c;
    }
    case NodeKind::AssertStmt:
    {
      auto* c = raw(static_cast<const AssertStmt*>(s));
      c->cond = expr(c->cond);
      return c;
    }
    case NodeKind::ForStmt:
    {
      auto* c = raw(static_cast<const ForStmt*>(s));
      c->init = stmt(c->init);
      c->cond = node(c->cond);
      c->step = expr(c->step);
      c->body = stmt(c->body);
      return c;
    }
    case NodeKind::RangeForStmt:
    {
      auto* c = raw(static_cast<const RangeForStmt*>(s));
      c->var = decl(c->var);
      c->range = expr(c->range);
      c->body = stmt(c->body);
      if (!keepTypes)
      {
        c->begin = c->end = nullptr; // chosen by the copy's own walk
        c->rangeMembers = false;
      }
      return c;
    }
    case NodeKind::ForConstexprStmt:
    {
      auto* c = raw(static_cast<const ForConstexprStmt*>(s));
      // (a copy that keeps the closures keeps the variable, which the environments recorded for generic lambdas name)
      if (!keepClosures)
        c->var = decl(c->var);
      c->list = node(c->list);
      ++elementBodyDepth;
      c->body = stmt(c->body);
      // The bodies made for the elements (Impl::copyElementBodies) are the copy's own, as all of its nodes are: its walk
      // makes them, and a copy that keeps the types, which no walk types, copies those of the nodes copied. Until 2026-12-24
      // a copy that keeps the closures shared them: the walks of a function and of its copy typed one body on two threads
      // while a constant ran it, so that a call in it was one of the first of its name's functions, whatever it was given,
      // in some builds (98 of 1,500 of one program), silently; the copies of a default argument, one for each function that
      // takes it, named each other's variables; and with --debug-info a member function of a class that a body declares kept
      // its old lines in a compile server's build after lines added above it.
      if (forConstants || keepTypes)
      {
        std::vector<Block>* const noted = blocks;
        blocks = nullptr; // (a copy typed by its walk allocates none here: KPP_CHECK_PRIVATE_COPY)
        c->elementBodies = span(c->elementBodies, [&](Stmt*& x) { x = stmt(x); });
        blocks = noted;
      }
      else
        c->elementBodies = Span<Stmt*>{};
      --elementBodyDepth;
      if (!keepTypes)
        c->inPlace = false;
      return c;
    }
    case NodeKind::WhileStmt:
    {
      auto* c = raw(static_cast<const WhileStmt*>(s));
      c->cond = node(c->cond);
      c->body = stmt(c->body);
      return c;
    }
    case NodeKind::DoStmt:
    {
      auto* c = raw(static_cast<const DoStmt*>(s));
      c->body = stmt(c->body);
      c->cond = expr(c->cond);
      return c;
    }
    case NodeKind::SwitchStmt:
    {
      auto* c = raw(static_cast<const SwitchStmt*>(s));
      c->init = stmt(c->init);
      c->cond = node(c->cond);
      c->body = stmt(c->body);
      return c;
    }
    case NodeKind::CaseStmt:
    {
      auto* c = raw(static_cast<const CaseStmt*>(s));
      c->value = expr(c->value);
      c->rangeEnd = expr(c->rangeEnd);
      c->moreValues = exprs(c->moreValues);
      return c;
    }
    case NodeKind::ReturnStmt:
    {
      auto* c = raw(static_cast<const ReturnStmt*>(s));
      c->value = expr(c->value);
      return c;
    }
    case NodeKind::TryStmt:
    {
      auto* c = raw(static_cast<const TryStmt*>(s));
      c->body = stmt(c->body);
      c->handlers = span(c->handlers, [&](TryStmt::Handler& h)
      {
        h.param = decl(h.param);
        h.body = stmt(h.body);
      });
      return c;
    }
    case NodeKind::DefaultStmt: return raw(static_cast<const DefaultStmt*>(s));
    case NodeKind::BreakStmt: return raw(static_cast<const BreakStmt*>(s));
    case NodeKind::ContinueStmt: return raw(static_cast<const ContinueStmt*>(s));
    case NodeKind::FallthroughStmt: return raw(static_cast<const FallthroughStmt*>(s));
    case NodeKind::GotoStmt: return raw(static_cast<const GotoStmt*>(s));
    case NodeKind::LabelStmt: return raw(static_cast<const LabelStmt*>(s));
    case NodeKind::EmptyStmt: return raw(static_cast<const EmptyStmt*>(s));
    case NodeKind::AsmStmt:
    {
      // (the instance's own operands, which its walk types, and strings, as every literal of a body)
      auto* c = raw(static_cast<const AsmStmt*>(s));
      auto literal = [&](LiteralExpr*& l) { l = static_cast<LiteralExpr*>(expr(l)); };
      literal(c->templ);
      auto operand = [&](AsmStmt::Operand& o)
      {
        literal(o.constraint);
        o.expr = expr(o.expr);
      };
      c->outputs = span(c->outputs, operand);
      c->inputs = span(c->inputs, operand);
      c->clobbers = span(c->clobbers, literal);
      return c;
    }
    case NodeKind::ErrorStmt: return raw(static_cast<const ErrorStmt*>(s));
    case NodeKind::MacroStmt: return raw(static_cast<const MacroStmt*>(s));
    default: return const_cast<Stmt*>(s);
  }
}

Expr* InstanceCopier::expr(const Expr* e)
{
  if (!e)
    return nullptr;
  Expr* out = nullptr;
  switch (e->kind)
  {
    case NodeKind::NameExpr:
    {
      auto* c = raw(static_cast<const NameExpr*>(e));
      c->name = usedName(c->name);
      out = c;
      break;
    }
    case NodeKind::LiteralExpr: out = raw(static_cast<const LiteralExpr*>(e)); break;
    case NodeKind::ThisExpr: out = raw(static_cast<const ThisExpr*>(e)); break;
    case NodeKind::CallerExpr: out = raw(static_cast<const CallerExpr*>(e)); break;
    case NodeKind::DefaultArgumentExpr:
      ownTypesMade = true; // (a call's arguments arranged by type: the walk's own rewrite, which it makes for each element)
      out = raw(static_cast<const DefaultArgumentExpr*>(e));
      break;
    case NodeKind::PackElementExpr:
    {
      ownTypesMade = true;
      auto* c = raw(static_cast<const PackElementExpr*>(e));
      c->pattern = expr(c->pattern);
      out = c;
      break;
    }
    case NodeKind::ErrorExpr: out = raw(static_cast<const ErrorExpr*>(e)); break;
    case NodeKind::CallExpr:
    {
      auto* c = raw(static_cast<const CallExpr*>(e));
      c->callee = expr(c->callee);
      c->args = exprs(c->args);
      // A string literal's call (CallExpr::literalForms): the nodes of the form its counts do not show copied too, so
      // that the copy's own walk may show either (a span of none stays the original's, whose nodes it would share).
      if (c->literalForms && c->callee && c->callee->kind == NodeKind::NameExpr && static_cast<NameExpr*>(c->callee)->name.parts.size() == 1)
      {
        NamePart& part = static_cast<NameExpr*>(c->callee)->name.parts[0];
        if (part.templateArgs.count == 0 && part.templateArgs.data)
        {
          part.templateArgs = span(Span<Node*>{part.templateArgs.data, 1}, [&](Node*& a) { a = node(a); });
          part.templateArgs.count = 0;
        }
        if (c->args.count == 0 && c->args.data)
        {
          c->args = exprs(Span<Expr*>{c->args.data, 2});
          c->args.count = 0;
        }
      }
      if (!keepTypes)
      {
        c->deducedArgs = nullptr;
        c->calleeClass = nullptr;
        c->callOperator = nullptr; // decided by the copy's own walk
        if (c->literalForms)
          c->literalForms = 1;
      }
      out = c;
      break;
    }
    case NodeKind::IndexExpr:
    {
      auto* c = raw(static_cast<const IndexExpr*>(e));
      c->base = expr(c->base);
      c->args = exprs(c->args);
      if (!keepTypes)
        c->callee = nullptr; // decided by the copy's own walk
      out = c;
      break;
    }
    case NodeKind::MemberExpr:
    {
      auto* c = raw(static_cast<const MemberExpr*>(e));
      c->base = expr(c->base);
      c->member = usedName(c->member);
      c->dynamicMember = expr(c->dynamicMember);
      out = c;
      break;
    }
    case NodeKind::UnaryExpr:
    {
      auto* c = raw(static_cast<const UnaryExpr*>(e));
      c->operand = expr(c->operand);
      if (!keepTypes)
      {
        c->call = OperatorCall::Undecided; // decided by the copy's own walk
        c->callee = nullptr;
      }
      out = c;
      break;
    }
    case NodeKind::BinaryExpr:
    {
      auto* c = raw(static_cast<const BinaryExpr*>(e));
      c->lhs = expr(c->lhs);
      c->rhs = expr(c->rhs);
      if (!keepTypes)
      {
        c->call = OperatorCall::Undecided; // decided by the copy's own walk
        c->callee = nullptr;
      }
      out = c;
      break;
    }
    case NodeKind::ConditionalExpr:
    {
      auto* c = raw(static_cast<const ConditionalExpr*>(e));
      c->cond = expr(c->cond);
      c->then = expr(c->then);
      c->else_ = expr(c->else_);
      out = c;
      break;
    }
    case NodeKind::CastExpr:
    {
      auto* c = raw(static_cast<const CastExpr*>(e));
      c->type = type(c->type);
      c->operand = expr(c->operand);
      out = c;
      break;
    }
    case NodeKind::NamedCastExpr:
    {
      auto* c = raw(static_cast<const NamedCastExpr*>(e));
      c->type = type(c->type);
      c->operand = expr(c->operand);
      out = c;
      break;
    }
    case NodeKind::SizeofExpr:
    {
      auto* c = raw(static_cast<const SizeofExpr*>(e));
      c->type = type(c->type);
      c->operand = expr(c->operand);
      out = c;
      break;
    }
    case NodeKind::NameofExpr:
    {
      auto* c = raw(static_cast<const NameofExpr*>(e));
      c->operand = expr(c->operand);
      out = c;
      break;
    }
    case NodeKind::NoexceptExpr:
    {
      auto* c = raw(static_cast<const NoexceptExpr*>(e));
      c->operand = expr(c->operand);
      if (!keepTypes)
        c->value = -1; // (each instance's walk decides)
      out = c;
      break;
    }
    case NodeKind::NewExpr:
    {
      auto* c = raw(static_cast<const NewExpr*>(e));
      c->type = type(c->type);
      c->placement = exprs(c->placement);
      c->args = exprs(c->args);
      out = c;
      break;
    }
    case NodeKind::DeleteExpr:
    {
      auto* c = raw(static_cast<const DeleteExpr*>(e));
      c->operand = expr(c->operand);
      out = c;
      break;
    }
    case NodeKind::LambdaExpr:
    {
      // The closure class is part of the lambda: one closure type per instantiation. A copy that
      // keeps the closures keeps a generic lambda's template parameters too (the parameters'
      // types name them), so that its lambda type is the original's.
      auto* c = raw(static_cast<const LambdaExpr*>(e));
      if (!keepClosures)
        c->templateParams = declList(c->templateParams);
      c->noexceptCondition = expr(c->noexceptCondition);
      c->params = declList(c->params);
      c->requiresClause = expr(c->requiresClause); // (one after the parameters names them)
      c->returnType = type(c->returnType);
      c->captures = span(c->captures, [&](LambdaCapture& cap)
      {
        Expr* init = cap.init;
        Decl* var = cap.decl;
        cap.decl = decl(var);
        // The parser gives an init-capture's variable the capture's own expression: one node, one copy.
        if (var && var->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(var)->init == init)
          cap.init = static_cast<VariableDecl*>(cap.decl)->init;
        else
          cap.init = expr(init);
      });
      const size_t typesBefore = typesCopied;
      ++lambdaBodies;
      c->body = stmt(c->body);
      --lambdaBodies;
      const bool declaresTypes = typesCopied != typesBefore;
      if (!keepClosures)
      {
        c->closure = decl(c->closure);
        if (c->closure && c->closure->kind == NodeKind::ClassDecl)
          static_cast<ClassDecl*>(c->closure)->lambda = c;
      }
      // The function the body's declarations belong to (one written outside any function): the copy's, its parameters
      // and body the copy's, which the copies of those declarations name as their parent (fixReferences), so that the
      // types they name are looked up there. Until 2026-12-24 a copy that keeps the closures kept the one of the nodes
      // copied: in `[] { struct Row { T n; }; Row k = Row(); ... }` of a class template's member's initializer k had the
      // Row of those nodes, not the copy's, "a Row does not convert to Row". (What constants run shares those classes.)
      if (c->ownFunction && !forConstants)
      {
        auto* own = raw(static_cast<const FunctionDecl*>(c->ownFunction));
        decls[c->ownFunction] = own;
        if (keepClosures)
          lambdaFunctions.push_back(c->ownFunction);
        own->params = c->params;
        own->body = c->body;
        own->ofLambda = c;
        c->ownFunction = own;
      }
      copyBodyFunction(c);
      if (declaresTypes)
        makeBodyFunction(static_cast<const LambdaExpr*>(e), c);
      out = c;
      break;
    }
    case NodeKind::BraceInitExpr:
    {
      auto* c = raw(static_cast<const BraceInitExpr*>(e));
      c->args = exprs(c->args);
      out = c;
      break;
    }
    case NodeKind::ThrowExpr:
    {
      auto* c = raw(static_cast<const ThrowExpr*>(e));
      c->operand = expr(c->operand);
      out = c;
      break;
    }
    case NodeKind::FunctionalCastExpr:
    {
      auto* c = raw(static_cast<const FunctionalCastExpr*>(e));
      c->type = type(c->type);
      c->args = exprs(c->args);
      out = c;
      break;
    }
    case NodeKind::TypeidExpr:
    {
      auto* c = raw(static_cast<const TypeidExpr*>(e));
      c->operand = node(c->operand);
      out = c;
      break;
    }
    case NodeKind::FoldExpr:
    {
      auto* c = raw(static_cast<const FoldExpr*>(e));
      c->lhs = expr(c->lhs);
      c->rhs = expr(c->rhs);
      out = c;
      break;
    }
    case NodeKind::RequiresExpr:
    {
      auto* c = raw(static_cast<const RequiresExpr*>(e));
      c->params = declList(c->params);
      c->requirements = exprs(c->requirements);
      c->typeRequirements = span(c->typeRequirements, [&](Type*& t) { t = type(t); });
      c->resultConstraints = span(c->resultConstraints, [&](Type*& t) { t = t ? type(t) : nullptr; });
      c->nested = exprs(c->nested);
      out = c;
      break;
    }
    case NodeKind::ParenExpr:
    {
      auto* c = raw(static_cast<const ParenExpr*>(e));
      c->inner = expr(c->inner);
      if (c->holds)
        holders[static_cast<const ParenExpr*>(e)] = c;
      out = c;
      break;
    }
    case NodeKind::HeldExpr:
    {
      auto* c = raw(static_cast<const HeldExpr*>(e));
      c->holder = holders.at(c->holder); // (its condition, copied first)
      out = c;
      break;
    }
    case NodeKind::DefaultValueExpr: out = raw(static_cast<const DefaultValueExpr*>(e)); break;
    default: return const_cast<Expr*>(e);
  }
  if (!keepTypes)
    out->ty = nullptr; // typed again, for this instantiation
  return out;
}

void InstanceCopier::fix(Decl*& d) const
{
  if (d)
    if (auto it = decls.find(d); it != decls.end())
      d = it->second;
}

// A closure a copy keeps (keepClosures) is the copied nodes' own, and fixReferences makes the copy's function (or class) its
// parent, the declaration it is written in, which code generation reads as the function whose nodes it types again for the
// lambda (a `for constexpr`, a pack expansion in its body) and the function that writes its call operator. A copy made of
// those nodes before this one did the same, so the parent is that copy's declaration, which fix does not know: the parent
// is the original of it, the declaration copied now at its place (its kind and token), and fix makes it this copy's. Until
// 2026-12-12 it stayed the copy before: a function emitted again with the body it had (by a compile server's next build, for
// its moved lines or a callee inlined in it that changed) typed the earlier copy's nodes for each alternative of a `u[]` in a
// lambda (an initializer's, a condition's), and the lambda's code took one alternative's types for every case, silently:
// `int id = i[].id;` of an i holding its second alternative asserted that it held the first (seed 23 of the edit fuzzer).
void InstanceCopier::rehomeKeptClosure(Decl* closure)
{
  Decl* p = closure->parent;
  if (!p || decls.count(p) || (p->kind != NodeKind::FunctionDecl && p->kind != NodeKind::ClassDecl))
    return;
  auto key = [](const Decl* d) { return (uint64_t(d->kind) << 32) | d->token; };
  if (!copiedAtMade)
  {
    copiedAtMade = true;
    for (const auto& copied : decls)
    {
      Decl* original = copied.first;
      if (original->kind != NodeKind::FunctionDecl && original->kind != NodeKind::ClassDecl)
        continue;
      auto [it, added] = copiedAt.emplace(key(original), original);
      if (!added && it->second != original)
        it->second = nullptr; // (two at one place: neither is told)
    }
  }
  auto it = copiedAt.find(key(p));
  if (it != copiedAt.end() && it->second && it->second->file == p->file)
    closure->parent = it->second;
}

// The function that the classes and enumerations of the body of c, a lambda copied whole, are declared in
// (LambdaExpr::bodyFunction): the copy's own, which those copied name as their parent then (fixReferences). Not in a copy that
// constants run, which shares those classes.
void InstanceCopier::copyBodyFunction(LambdaExpr* c)
{
  if (!c->bodyFunction || forConstants)
    return;
  auto* own = raw(static_cast<const FunctionDecl*>(c->bodyFunction));
  decls[c->bodyFunction] = own;
  own->templateParams = c->templateParams;
  own->params = c->params;
  own->body = c->body;
  c->bodyFunction = own;
}

// A lambda in an expression copied on its own (a requirement, an operand typed apart), not with the function it is written in,
// whose body c declares a class, an enumeration or another lambda: what the body declares belongs to a function of the copy's
// (LambdaExpr::bodyFunction), as what a generic lambda's instance declares does. The types that such a declaration names are
// looked up in the body of what it belongs to, and that of the function around holds the lambda copied, whose class of the name
// is another: `Own k = Own();` after `struct Own {};` in a requirement's lambda would convert the one to the other, which is no
// valid expression, and the requirement would not be met.
void InstanceCopier::makeBodyFunction(const LambdaExpr* l, LambdaExpr* c)
{
  Decl* const around = l->closure ? l->closure->parent : nullptr;
  if (!alone || lambdaBodies || keepClosures || forConstants || c->ownFunction || c->bodyFunction || !c->templateParams.empty() ||
      c->body->kind != NodeKind::BlockStmt || !around || around->kind != NodeKind::FunctionDecl || decls.count(around))
    return;
  auto* own = arena.make<FunctionDecl>();
  ++nodes;
  own->kind = NodeKind::FunctionDecl;
  own->token = c->body->token;
  own->endToken = static_cast<BlockStmt*>(c->body)->endToken;
  // (in the body of a generic lambda its declarations belong to that body's function: the innermost one)
  own->parent = around;
  for (const auto& [d, copy] : decls)
    if (declaredIn(d, own) && d->parent->token > own->parent->token)
      own->parent = d->parent;
  own->file = c->closure->file;
  own->name = static_cast<ClassDecl*>(c->closure)->name;
  own->params = c->params;
  own->body = c->body;
  c->bodyFunction = own;
  bodies.push_back(own);
}

// Whether d is declared in body, the function of a lambda's body, and belongs to a function around it in the nodes copied. (Not a
// closure, which stays that function's: LambdaExpr::bodyFunction.)
bool InstanceCopier::declaredIn(const Decl* d, const Decl* body)
{
  return d->token > body->token && d->token < body->endToken && d->parent && d->parent->kind == NodeKind::FunctionDecl &&
         d->parent->token < body->token && !(d->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(d)->isClosure);
}

// The function of a body copied that d belongs to in the copy, or null.
Decl* InstanceCopier::bodyAround(const Decl* d) const
{
  for (Decl* body : bodies)
    if (declaredIn(d, body))
      return body;
  return nullptr;
}

LambdaExpr* InstanceCopier::lambdaInstance(const LambdaExpr* l)
{
  for (const LambdaCapture& cap : l->captures)
    if (cap.decl)
      decls[cap.decl] = cap.decl; // kept: the closure holds these
  if (l->closure)
    decls[l->closure] = l->closure;
  auto* c = raw(l);
  c->noexceptCondition = expr(c->noexceptCondition);
  c->params = declList(c->params);
  c->requiresClause = expr(c->requiresClause);
  c->returnType = type(c->returnType);
  c->body = stmt(c->body);
  copyBodyFunction(c);
  if (c->bodyFunction && !forConstants)
  {
    c->bodyFunction->attributes |= ATTR_InstanceCopy;
    bodies.push_back(c->bodyFunction);
  }
  fixReferences(c);
  return c;
}

FunctionDecl* InstanceCopier::function(const FunctionDecl* f)
{
  root = f;
  auto* copy = static_cast<FunctionDecl*>(decl(f));
  if (keepTypes && ownTypesMade)
    return nullptr; // (fixReferences would point the closures kept, the nodes', at a copy no one uses)
  if (!keepTypes)
    copy->cachedType.store(nullptr, std::memory_order_relaxed);
  copy->parent = f->parent;
  copy->attributes |= ATTR_InstanceCopy;
  fixReferences(copy);
  return copy;
}

// Points the references inside the copy at the copies of the declarations they name: what a
// resolved name, member or type refers to, a declaration's parent, a closure's lambda.
void InstanceCopier::fixReferences(Node* root)
{
  std::vector<Node*> todo{root};
  while (!todo.empty())
  {
    Node* n = todo.back();
    todo.pop_back();
    if (!n)
      continue;
    auto push = [&](Node* c) { if (c) todo.push_back(c); };
    auto pushName = [&](const QualifiedName& q)
    {
      for (const NamePart& p : q.parts)
      {
        for (Node* a : p.templateArgs)
          push(a);
        push(p.convType);
      }
      push(q.typeQualifier);
    };
    switch (n->kind)
    {
      case NodeKind::NamedType: fix(static_cast<NamedType*>(n)->resolved); pushName(static_cast<NamedType*>(n)->name); break;
      case NodeKind::PointerType: push(static_cast<PointerType*>(n)->pointee); break;
      case NodeKind::LRefType: push(static_cast<LRefType*>(n)->referenced); break;
      case NodeKind::RRefType: push(static_cast<RRefType*>(n)->referenced); break;
      case NodeKind::ConstType: push(static_cast<ConstType*>(n)->inner); break;
      case NodeKind::ArrayType:
        push(static_cast<ArrayType*>(n)->element);
        push(static_cast<ArrayType*>(n)->size);
        push(static_cast<ArrayType*>(n)->asIndex);
        break;
      case NodeKind::FunctionType:
        push(static_cast<FunctionType*>(n)->result);
        for (Decl* p : static_cast<FunctionType*>(n)->params)
          push(p);
        push(static_cast<FunctionType*>(n)->noexceptCondition);
        break;
      case NodeKind::DecltypeType: push(static_cast<DecltypeType*>(n)->expr); break;
      case NodeKind::MemberPointerType: push(static_cast<MemberPointerType*>(n)->classType); push(static_cast<MemberPointerType*>(n)->pointee); break;
      case NodeKind::PackType: push(static_cast<PackType*>(n)->pattern); break;
      case NodeKind::ParamDecl: case NodeKind::VariableDecl: case NodeKind::TemplateParamDecl: case NodeKind::ClassDecl: case NodeKind::EnumDecl:
      case NodeKind::EnumeratorDecl: case NodeKind::FunctionDecl: case NodeKind::UsingAliasDecl: case NodeKind::StaticAssertDecl: case NodeKind::FriendDecl:
      case NodeKind::UsingNameDecl: case NodeKind::UsingDirectiveDecl:
      {
        // (A using-declaration's class or function too: until 2026-12-23 it was the template's own, so that `using Base::Base;` of
        // a class in a function's instance named the class Base as the template's body declares it.)
        auto* d = static_cast<Decl*>(n);
        // What the body of a generic lambda's instance declares is declared in that instance's function, where it has one, as
        // the body's classes are: what a variable's type names is looked up in this copy of the body, not in the lambda as
        // written, whose class of the name is another.
        if (Decl* body = bodyAround(d))
          d->parent = body;
        else
          fix(d->parent);
        if (!forConstants) // (a function's own are the ones of the nodes copied)
          for (Decl* tp : d->templateParams)
            push(tp);
        switch (n->kind)
        {
          case NodeKind::ParamDecl: push(static_cast<ParamDecl*>(n)->type); push(static_cast<ParamDecl*>(n)->defaultValue); break;
          case NodeKind::VariableDecl:
          {
            auto* v = static_cast<VariableDecl*>(n);
            push(v->type);
            push(v->init);
            push(v->bitfield);
            push(v->alignment);
            push(v->requiresClause);
            for (Expr* b : v->structuredBindings)
              push(b);
            break;
          }
          case NodeKind::TemplateParamDecl:
            push(static_cast<TemplateParamDecl*>(n)->valueType);
            push(static_cast<TemplateParamDecl*>(n)->defaultArg);
            for (Decl* p : static_cast<TemplateParamDecl*>(n)->innerParams)
              push(p);
            break;
          case NodeKind::ClassDecl:
          {
            auto* c = static_cast<ClassDecl*>(n);
            for (const ClassDecl::Base& b : c->bases)
              push(b.type);
            for (Decl* m : c->members)
              push(m);
            push(c->alignment);
            push(c->inlineLimit);
            fix(c->tagEnum);
            fix(c->tagField);
            for (Decl*& a : c->alternatives)
              fix(a);
            break;
          }
          case NodeKind::EnumDecl:
            push(static_cast<EnumDecl*>(n)->underlying);
            for (Decl* x : static_cast<EnumDecl*>(n)->enumerators)
              push(x);
            for (Decl* x : static_cast<EnumDecl*>(n)->members)
              push(x);
            break;
          case NodeKind::EnumeratorDecl: push(static_cast<EnumeratorDecl*>(n)->value); break;
          case NodeKind::FunctionDecl:
          {
            auto* f = static_cast<FunctionDecl*>(n);
            push(f->returnType);
            for (Decl* p : f->params)
              push(p);
            push(f->trailingReturn);
            push(f->body);
            for (const FunctionDecl::CtorInit& init : f->ctorInits)
            {
              pushName(init.member);
              for (Expr* a : init.args)
                push(a);
            }
            push(f->requiresClause);
            push(f->condition);
            push(f->explicitCondition);
            push(f->noexceptCondition);
            push(f->overrideCondition);
            break;
          }
          case NodeKind::UsingAliasDecl: push(static_cast<UsingAliasDecl*>(n)->type); break;
          case NodeKind::UsingNameDecl: pushName(static_cast<UsingNameDecl*>(n)->name); break;
          case NodeKind::StaticAssertDecl: push(static_cast<StaticAssertDecl*>(n)->cond); break;
          case NodeKind::FriendDecl: push(static_cast<FriendDecl*>(n)->type); fix(static_cast<FriendDecl*>(n)->decl); break;
          default: break;
        }
        break;
      }
      case NodeKind::BlockStmt:
        for (Stmt* s : static_cast<BlockStmt*>(n)->stmts)
          push(s);
        break;
      case NodeKind::ExprStmt: push(static_cast<ExprStmt*>(n)->expr); break;
      case NodeKind::DeclStmt:
        for (Decl* d : static_cast<DeclStmt*>(n)->decls)
          if (!forConstants || !sharedByConstants(d))
            push(d);
        break;
      case NodeKind::IfStmt:
      {
        auto* s = static_cast<IfStmt*>(n);
        push(s->init);
        push(s->cond);
        push(s->then);
        push(s->else_);
        break;
      }
      case NodeKind::AssertStmt: push(static_cast<AssertStmt*>(n)->cond); break;
      case NodeKind::ForStmt:
      {
        auto* s = static_cast<ForStmt*>(n);
        push(s->init);
        push(s->cond);
        push(s->step);
        push(s->body);
        break;
      }
      case NodeKind::RangeForStmt: push(static_cast<RangeForStmt*>(n)->var); push(static_cast<RangeForStmt*>(n)->range); push(static_cast<RangeForStmt*>(n)->body); break;
      case NodeKind::ForConstexprStmt:
        for (Stmt* s : static_cast<ForConstexprStmt*>(n)->elementBodies)
          push(s);
        if (!forConstants)
          push(static_cast<ForConstexprStmt*>(n)->var);
        push(static_cast<ForConstexprStmt*>(n)->list);
        push(static_cast<ForConstexprStmt*>(n)->body);
        break;
      case NodeKind::WhileStmt: push(static_cast<WhileStmt*>(n)->cond); push(static_cast<WhileStmt*>(n)->body); break;
      case NodeKind::DoStmt: push(static_cast<DoStmt*>(n)->body); push(static_cast<DoStmt*>(n)->cond); break;
      case NodeKind::SwitchStmt: push(static_cast<SwitchStmt*>(n)->init); push(static_cast<SwitchStmt*>(n)->cond); push(static_cast<SwitchStmt*>(n)->body); break;
      case NodeKind::CaseStmt:
        push(static_cast<CaseStmt*>(n)->value);
        push(static_cast<CaseStmt*>(n)->rangeEnd);
        for (Expr* v : static_cast<CaseStmt*>(n)->moreValues)
          push(v);
        break;
      case NodeKind::ReturnStmt: push(static_cast<ReturnStmt*>(n)->value); break;
      case NodeKind::AsmStmt:
        for (Span<AsmStmt::Operand> operands : {static_cast<AsmStmt*>(n)->outputs, static_cast<AsmStmt*>(n)->inputs})
          for (const AsmStmt::Operand& o : operands)
            push(o.expr);
        break;
      case NodeKind::TryStmt:
        push(static_cast<TryStmt*>(n)->body);
        for (const TryStmt::Handler& h : static_cast<TryStmt*>(n)->handlers)
        {
          push(h.param);
          push(h.body);
        }
        break;
      case NodeKind::NameExpr: fix(static_cast<NameExpr*>(n)->resolved); pushName(static_cast<NameExpr*>(n)->name); break;
      case NodeKind::CallExpr:
        push(static_cast<CallExpr*>(n)->callee);
        for (Expr* a : static_cast<CallExpr*>(n)->args)
          push(a);
        break;
      case NodeKind::IndexExpr:
        push(static_cast<IndexExpr*>(n)->base);
        for (Expr* a : static_cast<IndexExpr*>(n)->args)
          push(a);
        break;
      case NodeKind::MemberExpr:
      {
        auto* m = static_cast<MemberExpr*>(n);
        fix(m->resolved);
        push(m->base);
        pushName(m->member);
        push(m->dynamicMember);
        break;
      }
      case NodeKind::UnaryExpr: push(static_cast<UnaryExpr*>(n)->operand); break;
      case NodeKind::BinaryExpr: push(static_cast<BinaryExpr*>(n)->lhs); push(static_cast<BinaryExpr*>(n)->rhs); break;
      case NodeKind::ConditionalExpr: push(static_cast<ConditionalExpr*>(n)->cond); push(static_cast<ConditionalExpr*>(n)->then); push(static_cast<ConditionalExpr*>(n)->else_); break;
      case NodeKind::CastExpr: push(static_cast<CastExpr*>(n)->type); push(static_cast<CastExpr*>(n)->operand); break;
      case NodeKind::NamedCastExpr: push(static_cast<NamedCastExpr*>(n)->type); push(static_cast<NamedCastExpr*>(n)->operand); break;
      case NodeKind::SizeofExpr: push(static_cast<SizeofExpr*>(n)->type); push(static_cast<SizeofExpr*>(n)->operand); break;
      case NodeKind::NameofExpr: push(static_cast<NameofExpr*>(n)->operand); break;
      case NodeKind::NoexceptExpr: push(static_cast<NoexceptExpr*>(n)->operand); break;
      case NodeKind::NewExpr:
        push(static_cast<NewExpr*>(n)->type);
        for (Expr* a : static_cast<NewExpr*>(n)->placement)
          push(a);
        for (Expr* a : static_cast<NewExpr*>(n)->args)
          push(a);
        break;
      case NodeKind::DeleteExpr: push(static_cast<DeleteExpr*>(n)->operand); break;
      case NodeKind::LambdaExpr:
      {
        auto* l = static_cast<LambdaExpr*>(n);
        for (Decl* p : l->params)
          push(p);
        push(l->returnType);
        push(l->requiresClause);
        for (LambdaCapture& cap : l->captures)
        {
          push(cap.init);
          push(cap.decl);
          fix(cap.variable);
        }
        push(l->body);
        if (forConstants)
          break; // (its closure and what that holds are the ones of the nodes copied)
        for (Decl* p : l->templateParams)
          push(p);
        // (a closure kept of a lambda outside any function, or of one in such a lambda, stays written in the function of
        // the nodes copied, which is the one of the lambda that it names)
        if (const Decl* writtenIn = l->closure ? l->closure->parent : nullptr;
            std::find(lambdaFunctions.begin(), lambdaFunctions.end(), writtenIn) == lambdaFunctions.end())
        {
          if (keepClosures && l->closure)
            rehomeKeptClosure(l->closure);
          push(l->closure);
        }
        if (l->ownFunction)
          fix(l->ownFunction->parent); // (its parameters and body are the lambda's, pushed above)
        if (l->bodyFunction) // (as its)
        {
          if (Decl* body = bodyAround(l->bodyFunction))
            l->bodyFunction->parent = body;
          else
            fix(l->bodyFunction->parent);
        }
        break;
      }
      case NodeKind::BraceInitExpr:
        for (Expr* a : static_cast<BraceInitExpr*>(n)->args)
          push(a);
        break;
      case NodeKind::ThrowExpr: push(static_cast<ThrowExpr*>(n)->operand); break;
      case NodeKind::FunctionalCastExpr:
        push(static_cast<FunctionalCastExpr*>(n)->type);
        for (Expr* a : static_cast<FunctionalCastExpr*>(n)->args)
          push(a);
        break;
      case NodeKind::TypeidExpr: fix(static_cast<TypeidExpr*>(n)->operandDecl); push(static_cast<TypeidExpr*>(n)->operand); break;
      case NodeKind::FoldExpr: push(static_cast<FoldExpr*>(n)->lhs); push(static_cast<FoldExpr*>(n)->rhs); break;
      case NodeKind::RequiresExpr:
        for (Decl* p : static_cast<RequiresExpr*>(n)->params)
          push(p);
        for (Expr* r : static_cast<RequiresExpr*>(n)->requirements)
          push(r);
        for (Type* t : static_cast<RequiresExpr*>(n)->typeRequirements)
          push(t);
        for (Type* t : static_cast<RequiresExpr*>(n)->resultConstraints)
          if (t)
            push(t);
        for (Expr* x : static_cast<RequiresExpr*>(n)->nested)
          push(x);
        break;
      case NodeKind::ParenExpr: push(static_cast<ParenExpr*>(n)->inner); break;
      default: break;
    }
  }
}
