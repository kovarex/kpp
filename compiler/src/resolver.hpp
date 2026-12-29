#pragma once
// Order-independent name resolution and type checking: phase 1 indexes every file's declarations
// into one shared scope tree (in parallel), phase 2 resolves type names and identifiers in all
// declarations and function bodies against that tree and computes the type of every expression
// (in parallel; the tree is read-only, canonical types are interned in a shared table).
#include "Ast/Ast.hpp"
#include "consteval.hpp"
#include "TypeTable.hpp"
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct Scope;
class GlobalScope;
class InstanceCopier;

// Template parameter -> argument type, for queries about one instantiation.
struct TemplateArgs
{
  bool empty() const { return pairs.empty(); }
  // What the pattern's own mention of parameter names: its argument, of a pack in elementPacks the element; null for one not bound here.
  const Ty* argumentOf(const Decl* parameter) const;

  std::vector<std::pair<Decl*, const Ty*>> pairs;
  // While one element of a pack expansion is emitted: the packs its pattern expands and the
  // element's index. The pattern's own mentions of those packs name that element; everything else
  // (the function's parameters, the class instance, its members) keeps the whole packs the pairs
  // bind (`(OrderList::update<Ts>(lists[OrderList::getIndex<Ts>()]), ...)` with lists an
  // `Array<Entry, sizeof...(Ts)>&`).
  std::vector<Decl*> elementPacks;
  uint32_t elementIndex = 0;
  // The pattern of that expansion (the instance's copy's node; a member initializer's first argument): it alone is typed
  // for the element. An expansion inside it takes its packs whole (`sumAll(args, args...)...`: each element and all of
  // them, [temp.variadic] 5), and so does everything around it. The walk notes that it met it.
  const Node* elementPattern = nullptr;
  mutable bool patternTyped = false;
  // Where that expansion is in the pattern of others, or in a lambda in it: their patterns, each with the packs it expands and
  // the element it is emitted for (a lambda in the inner pattern is a closure of its own for each element of each:
  // Walker::expansionTrail).
  struct PatternAround
  {
    const Node* pattern;
    std::vector<Decl*> packs;
    uint32_t index;
  };
  std::vector<PatternAround> patternsAround;
};

// A lambda in a pack expansion's pattern, or in one there, and the element that its closure is made for.
struct PatternLambda
{
  const LambdaExpr* lambda = nullptr;
  std::vector<std::pair<Decl*, const Ty*>> packs; // those that the pattern expands, each with its type, the pack whole
  uint32_t index = 0;
};

// Where some code is in the patterns of pack expansions, each of whose elements has a closure of its own of every lambda in it
// ([temp.variadic] 5): the elements that the patterns around it are typed for (Walker::expansionTrail), and the lambdas in them that the
// code is of, both the outermost first. Empty outside.
struct PatternPlace
{
  bool empty() const { return trail.empty(); }
  // args, the arguments of the code, as code generation takes them there: the packs whole beside the element that the closure is made
  // for (TemplateArgs::elementPacks).
  void bindElement(TemplateArgs& args) const;

  std::vector<uint32_t> trail;
  std::vector<PatternLambda> lambdas;
};

// One whose body this thread types or emits for that element, for as long as the object lives: what the lambda declares
// (`([&] { T copy = args; ... }(), ...)`: a variable, an alias, a constant) is that element's, also where an expansion in its
// body names it for an element of its own.
struct ElementClosure : PatternLambda
{
  // args: the arguments that bind the packs whole.
  ElementClosure(const LambdaExpr* lambda, const std::vector<Decl*>& packs, const std::vector<std::pair<Decl*, const Ty*>>& args, uint32_t index);
  explicit ElementClosure(const PatternLambda& of);
  ~ElementClosure();
  ElementClosure(const ElementClosure&) = delete;
  ElementClosure& operator=(const ElementClosure&) = delete;

  const ElementClosure* around; // the one the thread was in before
};

// The lambdas of the patterns that some code is in, while that code is typed or emitted: a generic lambda's call operator, a function of
// a class that a lambda declares, wherever a call asks for it, in that pattern or far from it.
struct ElementClosures
{
  explicit ElementClosures(const PatternPlace& place)
  {
    for (const PatternLambda& lambda : place.lambdas)
      closures.push_back(std::make_unique<ElementClosure>(lambda));
  }
  ~ElementClosures()
  {
    while (!closures.empty())
      closures.pop_back();
  }
  ElementClosures(const ElementClosures&) = delete;
  ElementClosures& operator=(const ElementClosures&) = delete;

  std::vector<std::unique_ptr<ElementClosure>> closures;
};

// The arguments that code generation emits the code of d under, a function, or a variable with its initializer, for as long as the
// object lives: those given, the instance's or the class's, which name what the code names. In a class that a lambda in a pack
// expansion's pattern declares (`struct Local { i32 size() const { return count<Ts...>(); } };`) they bind the element that the closure
// is made for: there as the lambda's own code has them (PatternPlace::bindElement, ElementClosure).
struct CodeArguments
{
  CodeArguments(GlobalScope& global, const Decl* d, const TemplateArgs& given);
  CodeArguments(const CodeArguments&) = delete;
  CodeArguments& operator=(const CodeArguments&) = delete;

  const TemplateArgs* args;

private:
  TemplateArgs own;
  std::optional<ElementClosures> lambdas;
};

// Fields of nodes as they were before walks rewrote them (Walker::noteRewrite: a Text's pieces packed into one argument, a
// call's arguments arranged by type, ...), in order.
struct Rewrites
{
  struct Rewrite
  {
    void* at;
    uint32_t size;
    alignas(8) unsigned char was[16];
  };

  void note(void* at, size_t size)
  {
    Rewrite& r = list.emplace_back();
    r.at = at;
    r.size = uint32_t(size);
    std::memcpy(r.was, at, size);
  }
  // The fields as they were, the last rewrite first (from: only those noted since the list had so many).
  void putBack(size_t from = 0)
  {
    for (; list.size() > from; list.pop_back())
      std::memcpy(list.back().at, list.back().was, list.back().size);
  }

  std::vector<Rewrite> list;
};

// The rewrites of a `for constexpr`'s body while it is typed and emitted for one element, put back when the object goes: the
// next element's walk finds the body as it is written. Until 2026-12-24 it found it as the last one left it: `Both(X{5})`,
// whose argument the class's constructors take as their second for an i32 and as their first for a Size, was made in the
// Size's round with the i32's arrangement, silently.
struct ElementRewrites : Rewrites
{
  ElementRewrites() = default;
  ~ElementRewrites() { putBack(); }
  ElementRewrites(const ElementRewrites&) = delete;
  ElementRewrites& operator=(const ElementRewrites&) = delete;
};

// Whether an expression names an object that outlives the expression (an lvalue): a variable or
// parameter (a named rvalue reference included), a field, an element of an array or pointer, a
// dereference, and the built-in operators C++ makes lvalues of a scalar: a prefix increment or
// decrement, an assignment (`a = b`, `x += 1`), a comma whose right operand is one ([expr.pre.incr]
// 1, [expr.ass] 1, [expr.comma] 1; until 2026-11-05 values: `bump(++x)` with `bump(int&)` was
// refused). Calls and operators that yield references carry the reference in their type.
// The branch that goes on of `c ? throw x : y` (y; of `c ? y : throw x` too): the conditional is that
// branch, its type and value category ([expr.cond] 2). Null when neither or both throw.
inline Expr* branchBesideThrow(const ConditionalExpr* c)
{
  auto throws = [](const Expr* x)
  {
    while (x && x->kind == NodeKind::ParenExpr)
      x = static_cast<const ParenExpr*>(x)->inner;
    return x && x->kind == NodeKind::ThrowExpr;
  };
  return !c->then || throws(c->then) == throws(c->else_) ? nullptr : throws(c->then) ? c->else_ : c->then;
}

inline bool isLvalueExpression(const Expr* e);

// Whether d is a constant template parameter of a class type, t the type its name has: an lvalue of a const object, one for each
// value ([temp.param] 8, [expr.prim.id.unqual] 3). A number's, an enumeration's or a pointer's is a prvalue. Until 2026-12-23
// `f(P)` of `template<Point P>` took `f(Point&&)` before `f(const Point&)`, which moved from the argument, silently.
inline bool isTemplateObject(const Decl* d, const Ty* t)
{
  if (!d || d->kind != NodeKind::TemplateParamDecl || static_cast<const TemplateParamDecl*>(d)->isType)
    return false;
  if (t && t->kind == TyKind::Pack && !t->args.empty()) // (a pack of them: each element)
    t = t->args[0];
  if (t && t->kind == TyKind::Value)
    t = t->inner;
  return t && t->kind == TyKind::Class;
}

// A non-static data member that is no reference, named by `.`: a part of the object before it.
inline bool isMemberPart(const Expr* e)
{
  if (!e || e->kind != NodeKind::MemberExpr)
    return false;
  auto* m = static_cast<const MemberExpr*>(e);
  Decl* d = m->resolved;
  if (!d || d->kind != NodeKind::VariableDecl || (d->flags & (DF_Static | DF_Typedef)) || !m->base || P(m->op) != P::Dot)
    return false;
  const Type* declared = static_cast<const VariableDecl*>(d)->type;
  return !(declared && (declared->kind == NodeKind::LRefType || declared->kind == NodeKind::RRefType)) && !(e->ty && e->ty->isReference());
}

// A part (isMemberPart) of an object that is an rvalue (`make().b`, `move(h).b`,
// `Holder{...}.a`, `(count(), make().b)`): an xvalue ([expr.ref] 6.2), which a `T&&` binds and a by-value parameter moves from (until
// 2026-11-08 an lvalue: copied, and f(const T&) chosen over f(T&&); thread J's expression generator).
inline bool isXvalueMember(const Expr* e)
{
  for (;;)
    if (e && e->kind == NodeKind::ParenExpr)
      e = static_cast<const ParenExpr*>(e)->inner;
    else if (auto* b = e && e->kind == NodeKind::BinaryExpr ? static_cast<const BinaryExpr*>(e) : nullptr;
             b && !b->isKeyword && P(b->op) == P::Comma && b->call != OperatorCall::Function)
      e = b->rhs;
    else
      break;
  if (!isMemberPart(e))
    return false;
  const Expr* b = static_cast<const MemberExpr*>(e)->base;
  while (b && b->kind == NodeKind::ParenExpr)
    b = static_cast<const ParenExpr*>(b)->inner;
  if (!b || !b->ty || !b->ty->isKnown() || b->ty->kind == TyKind::LRef || b->ty->kind == TyKind::Pointer)
    return false;
  return !isLvalueExpression(b);
}

// Whether e is an array that is an xvalue, whose elements are so too ([expr.sub] 2): a member of an object that is an rvalue
// (`make().items`), what move() gives, an element of such an array of arrays.
inline bool isXvalueArray(const Expr* e)
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<const ParenExpr*>(e)->inner;
  return isXvalueMember(e) || (e && e->ty && e->ty->kind == TyKind::RRef && !isLvalueExpression(e));
}

// Whether the call `T(args)`, whose type is t, names a type and no function: a class, an enumeration, an alias, a template's type
// parameter, or one that names no declaration and has the type that it gives, a number's (`i32(x)`) or a built-in trait's
// (`RemoveConst<T>(x)`).
inline bool namesType(const CallExpr* call, const Ty* t)
{
  if (!t || !call->callee || call->callee->kind != NodeKind::NameExpr)
    return false;
  Decl* d = static_cast<const NameExpr*>(call->callee)->resolved;
  if (!d)
    return call->callee->ty == t;
  if (d->kind == NodeKind::TemplateParamDecl)
    return static_cast<const TemplateParamDecl*>(d)->isType;
  return d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl ||
         (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef));
}

inline bool namesReferenceType(const CallExpr* call, const Ty* t) { return t && t->isReference() && namesType(call, t); }

// x of `T(x)`, a call by its syntax, and of `decltype((y))(x)`, where T names a reference type (t, the expression's): a cast,
// `(T)x` ([expr.type.conv] 2), so that it names x, a part of it or what converts it, and copies nothing. Null for any other
// expression.
inline Expr* castByName(const Expr* e, const Ty* t)
{
  if (!e || !t || !t->isReference())
    return nullptr;
  Span<Expr*> args;
  if (e->kind == NodeKind::FunctionalCastExpr && !static_cast<const FunctionalCastExpr*>(e)->braced)
    args = static_cast<const FunctionalCastExpr*>(e)->args;
  else if (e->kind == NodeKind::CallExpr && namesReferenceType(static_cast<const CallExpr*>(e), t))
    args = static_cast<const CallExpr*>(e)->args;
  return args.size() == 1 && args[0]->kind != NodeKind::BraceInitExpr ? args[0] : nullptr;
}

inline Expr* castByName(const Expr* e) { return castByName(e, e ? e->ty : nullptr); }

// The list of `T{x}` where T names a reference type (t, the expression's): the expression names what `T r{x};` is bound to
// ([expr.type.conv] 2). Null for any other expression.
inline Expr* listByName(const Expr* e, const Ty* t)
{
  if (!e || e->kind != NodeKind::FunctionalCastExpr || !t || !t->isReference())
    return nullptr;
  auto* cast = static_cast<const FunctionalCastExpr*>(e);
  return cast->braced && cast->args.size() == 1 && cast->args[0]->kind == NodeKind::BraceInitExpr ? cast->args[0] : nullptr;
}

inline Expr* listByName(const Expr* e) { return listByName(e, e ? e->ty : nullptr); }

inline bool isLvalueExpression(const Expr* e)
{
  if (!e)
    return false;
  // A scalar operand, of a built-in operator (a class's operator function gives its result type).
  auto scalar = [](const Expr* x) {
    const Ty* t = x ? x->ty : nullptr;
    if (t && t->isReference())
      t = t->inner;
    return t && (t->isArithmetic() || t->kind == TyKind::Enum || t->kind == TyKind::Pointer || t->kind == TyKind::MemberPointer);
  };
  // A class's left operand: its implicit operator= (no function of its own) gives the object assigned.
  auto isClassOperand = [](const Expr* x) { return x && x->ty && (x->ty->isReference() ? x->ty->inner : x->ty)->kind == TyKind::Class; };
  switch (e->kind)
  {
    case NodeKind::BinaryExpr:
    {
      auto* b = static_cast<const BinaryExpr*>(e);
      if (b->isKeyword)
        return false;
      switch (P(b->op))
      {
        case P::Assign: case P::PlusAssign: case P::MinusAssign: case P::StarAssign: case P::SlashAssign: case P::PercentAssign:
        case P::AmpAssign: case P::PipeAssign: case P::CaretAssign: case P::ShlAssign: case P::ShrAssign:
          return (scalar(b->lhs) || (P(b->op) == P::Assign && b->call == OperatorCall::Builtin && isClassOperand(b->lhs))) && b->call != OperatorCall::Function;
        case P::Comma:
          return b->call != OperatorCall::Function && isLvalueExpression(b->rhs);
        default:
          return false;
      }
    }
    case NodeKind::NameExpr:
    {
      Decl* d = static_cast<const NameExpr*>(e)->resolved;
      return d && (d->kind == NodeKind::VariableDecl || d->kind == NodeKind::ParamDecl || isTemplateObject(d, e->ty));
    }
    case NodeKind::MemberExpr:
    {
      Decl* d = static_cast<const MemberExpr*>(e)->resolved;
      return d && d->kind == NodeKind::VariableDecl && !isXvalueMember(e);
    }
    case NodeKind::IndexExpr:
    {
      const Ty* base = static_cast<const IndexExpr*>(e)->base->ty;
      if (base && base->isReference())
        base = base->inner;
      return base && (base->kind == TyKind::Pointer || (base->kind == TyKind::Array && !(e->ty && e->ty->kind == TyKind::RRef))); // (isXvalueArray)
    }
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<const UnaryExpr*>(e);
      const Ty* t = u->operand ? u->operand->ty : nullptr;
      if (t && t->isReference())
        t = t->inner;
      if (!u->isKeyword && !u->postfix && (P(u->op) == P::PlusPlus || P(u->op) == P::MinusMinus))
        return scalar(u->operand) && u->call != OperatorCall::Function; // `++x`
      return !u->isKeyword && !u->postfix && P(u->op) == P::Star && t && t->kind == TyKind::Pointer;
    }
    case NodeKind::ParenExpr:
      return isLvalueExpression(static_cast<const ParenExpr*>(e)->inner);
    case NodeKind::HeldExpr:
      return isLvalueExpression(static_cast<const HeldExpr*>(e)->holder->inner);
    case NodeKind::ConditionalExpr:
    {
      // `c ? shift.second : shift.first`: two lvalues of one type make an lvalue (C++), a call
      // returning a reference one of them (`c ? map.unsafeRandom : map.getTriggersRandomGenerator()`).
      auto* c = static_cast<const ConditionalExpr*>(e);
      auto lvalue = [](const Expr* x) { return isLvalueExpression(x) || x->ty->kind == TyKind::LRef; };
      if (const Expr* other = branchBesideThrow(c))
        return other->ty && lvalue(other); // (`c ? throw x : a`)
      if (!c->then || !c->else_ || !c->then->ty || !c->else_->ty || !lvalue(c->then) || !lvalue(c->else_))
        return false;
      const Ty* a = c->then->ty->isReference() ? c->then->ty->inner : c->then->ty;
      const Ty* b = c->else_->ty->isReference() ? c->else_->ty->inner : c->else_->ty;
      return a == b;
    }
    default:
      return false;
  }
}

// A narrow string literal's type as C++ has it, an lvalue of const char[N] (adjacent literals
// joined, the terminating zero counted; the walk types the literal as the pointer it decays to):
// a `const T&` parameter deduces T = char[N] from it. Null for any other expression, a wide
// literal or one whose tokens are not at hand.
const Ty* stringLiteralArray(const Expr* e, const Ty* t, TypeTable& types);

// The string literal that e is, narrow or wide, parenthesised or not, or null.
inline LiteralExpr* stringLiteralOf(Expr* e)
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  return e && e->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(e)->literalKind == TokenKind::String ? static_cast<LiteralExpr*>(e) : nullptr;
}

// Whether a range-for over e, of the type t, asks for free functions begin(range) and end(range) alone ([stmt.ranged] 1): over
// a pointer, an enumeration or a number, which have no members. A string literal, typed as a pointer, is an array.
inline bool rangeOfFreeFunctionsAlone(Expr* e, const Ty* t)
{
  return (t->kind == TyKind::Pointer && !stringLiteralOf(e)) || t->kind == TyKind::Enum || t->kind == TyKind::Nullptr || t->isArithmetic();
}

// How one argument packed into a Text (design.md 14) appends itself: the library's function the
// Text calls for it (Text.kpp: appendMemberPiece<T>, appendFreePiece<T> or appendCTextPiece) and
// the type T it is instantiated for (null for C text); or error, why the argument can be no piece
// (a compile error naming its type). Neither for a type not known yet.
struct TextPieceKind
{
  FunctionDecl* thunk = nullptr;
  const Ty* type = nullptr;
  std::string error;
};

// The type an argument expression presents to overload resolution: an lvalue of a non-reference
// type is an lvalue reference to it, so that `T&&` parameters take only temporaries and `move(x)`
// (C++ rules); `t` is the expression's type, or one element of a pack it expands. A string
// literal presents its array (stringLiteralArray).
inline const Ty* argumentType(const Expr* e, const Ty* t, TypeTable& types)
{
  if (e && t && t->kind == TyKind::Pointer && (e->kind == NodeKind::LiteralExpr || e->kind == NodeKind::ParenExpr))
    if (const Ty* array = stringLiteralArray(e, t, types))
      return types.lref(array);
  if (t && t->isKnown() && t->kind != TyKind::Pack && !t->isReference() && isXvalueMember(e))
    return types.rref(t); // (an xvalue: `make().b` binds a T&& and no T&)
  if (!t || !t->isKnown() || t->kind == TyKind::Pack || !isLvalueExpression(e))
    return t;
  if (t->kind == TyKind::RRef)
    return types.lref(t->inner); // a named rvalue reference is an lvalue
  return t->isReference() ? t : types.lref(t);
}

// The pattern a pack's expansion `pattern...` repeats, its parentheses aside; e itself when it is no expansion.
inline const Expr* expansionPattern(const Expr* e)
{
  if (e && e->kind == NodeKind::UnaryExpr && !static_cast<const UnaryExpr*>(e)->isKeyword && static_cast<const UnaryExpr*>(e)->postfix &&
      P(static_cast<const UnaryExpr*>(e)->op) == P::Ellipsis && static_cast<const UnaryExpr*>(e)->operand)
  {
    e = static_cast<const UnaryExpr*>(e)->operand;
    while (e->kind == NodeKind::ParenExpr && static_cast<const ParenExpr*>(e)->inner)
      e = static_cast<const ParenExpr*>(e)->inner;
  }
  return e;
}

inline bool isExpansion(const Expr* e)
{
  return e && expansionPattern(e) != e;
}

// The type a brace list `{a, b, c}` presents to overload resolution: the brace list type
// (TypeTable::braceList) of the first element's type, the first of a pack's for `{args...}` (null
// when the elements are untyped or no class is given: the walk and the code generator give braceListDecl(), the
// library's InitializerList or the stand-in of a program without the standard library, the evaluator, which makes
// no value of a list without the library, the library's); for `{}`, and `{args...}` of an empty pack, the empty
// brace list.
// Only for ranking and deduction: the expression itself stays untyped, since a brace list also initialises aggregates and calls
// constructors. Each element initialises one of the list's from what it is, so when every
// element is an lvalue the element type is an lvalue reference: a converting constructor taking
// `T&` takes them (`implicit BoxRef(Box& b)` for `{a, b}`).
inline const Ty* braceListType(const Expr* e, Decl* initializerList, TypeTable& types)
{
  if (e && e->kind == NodeKind::BraceInitExpr && static_cast<const BraceInitExpr*>(e)->text)
    return e->ty; // a call's arguments packed for its Text parameter: a Text (design.md 14)
  if (!e || e->kind != NodeKind::BraceInitExpr || !initializerList)
    return nullptr;
  auto* b = static_cast<const BraceInitExpr*>(e);
  if (b->args.empty())
    return types.emptyBraceList(initializerList);
  if (!b->args[0])
    return nullptr;
  // (A nested list, `{{a, b}}`, is a brace list itself; an expansion of an empty pack, no element.)
  const Expr* firstElement = nullptr;
  const Ty* first = nullptr;
  for (const Expr* a : b->args)
  {
    first = !a ? nullptr : a->kind == NodeKind::BraceInitExpr ? braceListType(a, initializerList, types) : a->ty;
    if (!first || !first->isKnown())
      return nullptr;
    if (first->kind == TyKind::Pack && first->args.empty())
      continue;
    firstElement = a;
    break;
  }
  if (!firstElement)
    return types.emptyBraceList(initializerList);
  if (first->kind == TyKind::Pack)
  {
    if (!first->args[0] || !first->args[0]->isKnown())
      return nullptr;
    first = first->args[0];
  }
  bool lvalues = types.stripRef(first)->kind != TyKind::Array;
  for (const Expr* a : b->args)
    lvalues = lvalues && a && a->ty && a->ty->kind != TyKind::Pack && isLvalueExpression(a);
  // Each element as an argument presents it, and a pack's expansion each of its elements as its pattern is one, as a call's
  // arguments do; none when one is not known. (Until 2026-11-29 none for a pack's expansion, which overload resolution takes
  // for elements it cannot rank yet: `requires { takesU<T>({std::declval<Args>()...}); }` held for any constructor of T.)
  std::vector<const Ty*> elements;
  bool known = true;
  for (const Expr* a : b->args)
  {
    if (a && a->kind != NodeKind::BraceInitExpr && a->ty && a->ty->kind == TyKind::Pack)
    {
      for (const Ty* t : a->ty->args)
        if (t && t->isKnown())
          elements.push_back(argumentType(expansionPattern(a), t, types));
        else
          known = false;
      continue;
    }
    const Ty* t = a && a->kind == NodeKind::BraceInitExpr ? braceListType(a, initializerList, types)
                  : a && a->ty && a->ty->isKnown() ? argumentType(a, a->ty, types) : nullptr;
    if (!t)
      known = false;
    elements.push_back(t);
  }
  if (!known)
    elements.clear();
  // A list naming members (`{.uri = path, .detached = true}`) says which, as only an aggregate having them takes it
  // ([over.ics.list] 2); a pack's expansion among its values, which no name lines up with, is no list C++ has.
  if (!b->designators.empty() && known && elements.size() != b->args.size())
    return nullptr;
  return types.braceList(initializerList, lvalues ? argumentType(firstElement, first, types) : types.decay(first),
                         Span<const Ty*>{elements.data(), uint32_t(elements.size())}, b->designators);
}

#include "ResolveStats.hpp"

// The --why report: per cause of unknown expression types, the most common failing constructs
// with a count and the first place each occurs.
std::string whyReport(const ResolveStats& total, SymbolTable& symbols, int perCause);

class GlobalScope
{
public:
  explicit GlobalScope(SymbolTable& symbols);
  ~GlobalScope();
  // --why-at: print every expression typed on this line of the file whose path ends with
  // fileSuffix, with its type (to stderr, while resolving). Each call adds a line.
  void traceLine(const std::string& fileSuffix, uint32_t line);

  // Phase 1, thread-safe: index all top-level declarations of one file.
  void indexFile(ParsedFile& file, size_t count = SIZE_MAX); // (count: of its declarations only the first count, the others by indexImported)
  // The declarations [from, to) of the C headers' file, which are all global: a program's index takes that file in pieces, on several
  // threads (a program of 4,600 files imports 93,000 declarations, which one thread indexed for 50 ms after the last other file).
  void indexImported(ParsedFile& file, size_t from, size_t to);
  // After all files are indexed: attach out-of-line class definitions (`struct A::B {}`). On up to `threads` threads where it goes over
  // every name.
  void finishIndex(unsigned threads = 1);
  // After finishIndex: the errors for top-level names the program declares again although the
  // standard library declares them (design.md, "One global scope, so clashes are errors"), one
  // `path:line: error: ...` line each, sorted.
  std::vector<std::string> topLevelClashes(unsigned threads = 1);
  // Phase 2, thread-safe and read-only on the scope tree: resolve and type one file.
  void resolveFile(ParsedFile& file, const std::vector<Token>& tokens, std::string_view text, ResolveStats& stats);
  // After the checker (and the code generator, which asks it for instance bodies) is done: the
  // static_asserts of the class template instances it made are checked, and the errors the checker
  // found are returned, `path:line: error: ...` one each, sorted. A static_assert whose condition
  // is false, or no constant the checker can evaluate, is one. instancesChecked: how many of the
  // instances the code generator of this same build checked already (checkInstanceStaticAsserts'
  // result), 0 for all. codegenErrors: what the code generator reported, whose error of an instance is not said twice
  // (CheckerError::codegenSays).
  std::vector<std::string> checkerErrors(size_t instancesChecked = 0, const std::vector<std::string>& codegenErrors = {});
  // The checker's warnings, `path:line: warning: ...` one each, sorted: a [[nodiscard]] result
  // discarded, a [[deprecated]] function called (no error: code is generated).
  std::vector<std::string> checkerWarnings();
  // Whether the checker has reported an error in the program (checkerErrors' own, before any
  // instance codegen emits is checked).
  bool hasCheckerErrors();
  // Whether it has reported one codegen fails at too: any but a name declared and never used (CheckerError::unused). kpp
  // --check runs codegen beside only such errors, which keeps its session, so that codegen's own errors show beside them (a
  // new local is never used while it is typed).
  bool hasCheckerErrorsCodegenFails();
  // Access checking, warnings only, after enableAccessWarnings() before the resolve (kpp
  // --access-warnings; design.md, "struct and class"): the uses of private and protected members
  // outside their class, its derived classes (protected) and its friends, and the structs with a
  // private or protected member, a base that is not public or a virtual function. accessReport()
  // after the build: the warnings (`path:line: warning: ...`, each once, by file and line), with a
  // note for each use a friend declaration allows and for each friend declaration, and in summary
  // their counts.
  void enableAccessWarnings();
  // A use of a private or protected member its code may not name is an error (design.md "struct and
  // class": the default, not for a conversion's C++). Before the resolve.
  void enableAccessErrors();
  // The struct rule as errors (kpp --struct-rule; design.md "struct and class"): a struct with a
  // private or protected section, a base that is not public or a virtual function, or deriving from
  // a polymorphic class. Before the resolve. The default once the converter writes such structs as
  // classes.
  void enableStructRule();
  std::vector<std::string> accessReport(const std::vector<ParsedFile*>& files, std::string& summary);
  // What is wrong in a template instance's code counts only where the program uses that code, as C++ instantiates it only there:
  // the code generator says which copies it uses, and checkerErrors() has their errors. A function's it emits (instanceBody), a
  // parameter's of one whose default argument a call evaluates, a generic lambda's body that it emits a call of
  // (lambdaInstance), an initializer's check (instanceInitializer), and what a constant it folds runs or reads of them
  // (ConstHooks::ran, used).
  void copyUsed(const void* copy);
  // Codegen generates the program in full (a compile server's build its kept session declined, or one with none): what an
  // earlier build used counts no more, and what this one uses counts, so that an instance an earlier build emitted, which no
  // code asks for now, has its errors count no more, as in a build from scratch.
  void forgetUsedCopies();
  // The uses (copyUsed) by which an error or a warning counts, itself or through the constants that what is used ran or read: a
  // compile server's build that generated only what an edit changed looks for them in the code it has now (rebuildLLVM).
  // functions: the plain functions among them, where the error is in an element of a `for constexpr`, each used by its own
  // definition.
  std::vector<const void*> countingUses(std::vector<const FunctionDecl*>& functions);
  // Whether an instance's copy of a function's code declares f, a member of a class in it: made with that copy, so that the
  // definition that replaces f's under its name after an edit uses another.
  static bool declaredInCopy(const FunctionDecl* f);
  // Those of them that no code has now count no more. False: nor does an error or a warning that counted by them in the build before.
  bool forgetUses(const std::vector<const void*>& copies);
  // Copies that forgetUses was told of and that a function has whose definition stays, though no text reaches it in this build with
  // errors: they count again (countSetAside) at the start of the next build, which finds out whether a text reaches it then.
  void setUsesAside(const std::vector<const void*>& copies);
  void countSetAside();
  // The copies that the ones in of had before an edit had their instances checked again, each with its one of now.
  std::unordered_map<const void*, const void*> olderCopies(const std::unordered_set<const void*>& of);
  // How many static_asserts failed in instances' functions that the program does not use (all of them, when no code is generated).
  size_t unusedFailedAsserts();
  // Finds the instances' copies that count because a constant's evaluation ran them, if a copy that no code uses has an error or a
  // warning: checkerErrors and checkerWarnings ask that for each such one. Code generation does it beside its modules' assembly.
  void countUses() noexcept;
  // Whether this build generated code (a compile server's kept program: the last build's code
  // generator emitted functions): when not, none counts as emitted, as in a build from scratch.
  void setCodeGenerated(bool generated);
  // The target's C is LP64 with a 32-bit wchar_t (every target but Windows; docs/design.md, "Targets
  // and hosts"): `long` is 64 bits and `wchar_t` (with L"..." and L'x') 32, printf's `%ld` takes 64
  // bits, and MSVC's lengths (`%I64d`) are no C library's there. Before anything is resolved.
  void setLP64(bool lp64, bool wcharUnsigned = false);
  // The target's C++ ABI is MSVC's (the windows target, not windows-gnu): a pointer to a data member
  // is 4 bytes there (constSizeOf, as the code generator lays it out), 8 in Itanium's.
  void setMsvcAbi(bool msvc);
  // The target is Windows (windows-gnu too): a class's bit fields are laid out by MSVC's rules where the front end lays
  // classes out for its constants (as the code generator does), SysV's elsewhere.
  void setWindowsTarget(bool windows);
  // The target's C has a long double that is no double (Target::longDoubleIsDouble), where kpp's is double on every target.
  void setCLongDoubleWider(bool wider);
  // The data member of an imported C struct that stores such a long double (itself, in an array, through a typedef), null for
  // none: kpp has no type of its size, so the struct has no layout in kpp.
  Decl* cLongDoubleMember(ClassDecl* c);
  // A conversion's resolve (kpp --convert): both branches of an `if constexpr` in a function that is no
  // template are walked, as C++ checks them (the converter rewrites both); a build walks the taken one.
  void setConverting(bool converting);
  // config::debug of the build (kpp's `--config debug=...`, false in a release build): where it is
  // false, `assert` compiles to nothing (design.md 7), so the checker and the evaluator leave its
  // expression as discarded code (a `when (config::debug)` member it names is no error, design.md 19).
  void setDebug(bool debug);
  bool isDebug() const;
  // Whether a checker error at a place in the file at path was reported outside any unit (the
  // index's): walking the file again would not take it back.
  bool unitlessErrorIn(const std::string& path);
  // An error that no unit reported (the index's, or one the code generator's evaluation of a constant met first): nothing says what it
  // read, so that no edit takes it back. Empty when there is none.
  std::string errorOfNoUnit();
  // Whether the checker reported an error in f's text (its signature or body), or in f, an instance's
  // copy: a value of unknown type the code generator meets in f follows from it.
  bool checkerErrorIn(const FunctionDecl* f, const LambdaExpr* lambda = nullptr);
  // Whether the checker reported an error at a token of file from `from` to `to` (both included), one of the program's or,
  // given owner, one of owner's own (an instance's copy's, or one in an element of a `for constexpr` in owner: those its
  // emission reports): the code generator's failure on an expression holding it follows from that error.
  bool checkerErrorWithin(const ParsedFile* file, uint32_t from, uint32_t to, const FunctionDecl* owner = nullptr, const LambdaExpr* lambda = nullptr);
  // The types of a construction's arguments as an error writes them, a list's in braces (Impl::listedArguments).
  std::string listedArguments(Span<Expr*> args, const std::vector<const Ty*>& argTypes);
  // Whether the checker reported "'name' is not declared" or "'name' is private to ..." somewhere (a type the code
  // generator then meets in a layout or a parameter: its own error would only follow from that one).
  bool undeclaredReported(const std::string& name);
  // Whether the checker reported any name as missing (CheckerError::missesName), or in the code of the instance in, or of the copy of a
  // generic lambda for a call, alone: what a failure there on something of no known type follows from.
  bool missingNameReported(const FunctionDecl* in = nullptr, const LambdaExpr* lambda = nullptr);
  // Whether t is made of a type the checker does not know, or an object of it holds one (Impl::holdsUnknown).
  bool holdsUnknown(const Ty* t);
  // Whether the checker reported an error in the text of n, of file, or in the value of a constant that it names; owner, lambda: the
  // instance's code that n is in, as for checkerErrorWithin.
  bool checkerErrorOn(const ParsedFile* file, Node* n, const FunctionDecl* owner = nullptr, const LambdaExpr* lambda = nullptr);
  // The first part of checkerErrors: the static_asserts of the class template instances that something has looked into so
  // far (TypeTable::lookInto), and of those that these look into. The code generator runs it once its functions are emitted
  // (they use instances of their own), before it checks the asserts on layouts. From the from-th of them on (those before it
  // checked by an earlier call of the same build); returns how many there are now. And the initializers that constants read of
  // template instances' variables (Impl::checkReadInitializers), which may look into instances too. `after`: how many such calls
  // of the same build it comes after, each with asserts on layouts, which may have looked into the instances checked now
  // (`static_assert(sizeof(Row<Array<T>>) > 0);` in Row<T>): they count as instances nested in one another do.
  // initializersToo: false, the class instances alone.
  size_t checkInstanceStaticAsserts(size_t from = 0, size_t after = 0, bool initializersToo = true);
  bool checkClassInstances(size_t& from); // (its part for the class instances alone; false: one of them has no end)
  // A compile server's edit, its walks done: the class instances whose static_asserts and overrides it may have changed the answers of are
  // checked again by the next checkInstanceStaticAsserts, those whose checks read what it changes (invalidateReaders found them) or asked
  // for an instance that it took out, and those with an error, whose place it may have moved. What the checks of the instances made of a
  // closure, a class or an enumeration that it took out left to the code generator's layouts goes (an instance made of the new body's
  // closure, under the same name, has its own). The other instances' checks keep their answers.
  void forgetInstanceChecks();
  // A compile server's edit: no walk records which class template's instances it looks into, so one that nothing looks into any
  // more is checked with the others, and what is wrong in it may be no error of the program. The name of an instance whose
  // check finds an error and that no walk asks for, of which a build from scratch alone can tell; empty when
  // there is none. layoutsToo: the edit may have changed what the static_asserts left to the code generator's layouts say.
  std::string undecidedInstanceError(bool layoutsToo);
  // Those of these class instances that no walk asks for now, itself or through other instances: what the code generator made for a
  // function that has an error now keeps them, and what it emits again for no code asks for them again.
  std::vector<const Ty*> askedByNoWalk(const std::vector<const Ty*>& classes);
  void layoutAssertFailed(); // the code generator: one of layoutStaticAsserts() does not hold
  // How many class instances checkInstanceStaticAsserts checked since the program was made, each time counted: a compile
  // server's log says how many a build checked (the language server's edit loop counts them, so that a build that checks every
  // instance again shows).
  size_t instancesChecked() const;
  // The nodes of code that a compile server's edit replaced or took out: the classes, enumerations and closures that they declare
  // are out of the program.
  void takeOut(const std::unordered_set<Node*>& nodes);
  // Whether the last reportUnusedFields' answer stands, so that a compile server's edit that changed no declaration need not
  // report again: no walk unit's record of the private fields it names changed since, and it reported none (a field's place
  // may have moved). Every report reads what every unit named and every class of the program (kovarex, 2026-11-18: 16 to 34 ms
  // of each language-server check of the game).
  bool unusedFieldsStand() const;
  // The static_asserts whose condition needs a class's size or alignment, which only the code
  // generator's layout knows: each with the arguments of the instance it is in (none outside
  // templates) and that instance for messages. The checker leaves them to the code generator.
  struct LayoutStaticAssert
  {
    StaticAssertDecl* decl;
    TemplateArgs args;
    std::string instance;
    std::vector<const void*> key; // which one it is: decl and the arguments (two instances may have one name)
  };
  std::vector<LayoutStaticAssert> layoutStaticAsserts();
  // The layouts constants the front end evaluated took from its own port of the code generator's (a template argument's
  // sizeof, an array's length, an if constexpr): each class's or closure's size and alignment, and each data member's
  // offset an offsetof took. The code generator checks them against its layouts (a difference is a compiler error, never
  // a silent one); taking them clears them, as does a compile server's next walk.
  struct FrontLayouts
  {
    std::vector<std::tuple<const Ty*, int64_t, int64_t>> sizes;      // a type, its size and alignment
    std::vector<std::tuple<const Ty*, const Decl*, int64_t>> offsets; // a class, its data member and its offset
  };
  FrontLayouts takeFrontLayouts();
  // What a failing static_assert says after "static assertion failed": its message, else its condition as written
  // (`sizeof(Big) <= 128`), and a comparison's operand values as a failing check prints them (` (144 <= 128)`), each
  // operand's value from value. No values when an operand is a literal on both sides or a value is no number.
  static std::string staticAssertFailure(const StaticAssertDecl* s, const std::function<std::optional<ConstValue>(Expr*)>& value);
  // A number, a bool or a character code as the program would print it ("144", "true", "-1.5"); none for other values.
  static std::optional<std::string> constantNumberText(const ConstValue& v);
  // The layouts the code generator gave the program's classes in its last build (size, alignment), for the language
  // server's hover of `sizeof(T)` (a check builds them; none until code generation ran). setClassLayouts replaces them.
  void setClassLayouts(std::unordered_map<const Ty*, std::pair<uint64_t, uint64_t>> layouts);
  std::optional<std::pair<uint64_t, uint64_t>> classLayout(const Ty* t) const;
  // A class's layout as the front end has it for its constants (the code generator's, which checks each one a constant
  // took against its own): its size and alignment, whether it has a vtable pointer, each data member's offset (not a bit
  // field's), each base's and each anonymous struct's or union's. None for a type that is no complete class, or one that
  // depends on a template's parameter.
  struct ClassBytes
  {
    int64_t size = 0;
    int64_t align = 1;
    bool polymorphic = false;
    std::vector<std::pair<const Decl*, int64_t>> members;
    std::vector<std::pair<const Ty*, int64_t>> bases;
    std::vector<std::pair<const Ty*, int64_t>> anonymous;
  };
  std::optional<ClassBytes> classBytes(const Ty* t);
  // A type's size and alignment as a field of a class's layout; none when it is not known.
  std::optional<std::pair<int64_t, int64_t>> fieldSizeAndAlign(const Ty* t);

  size_t scopeCount() const;

  // A file that left the program, its declarations unindexed before (an edit to an empty text): what the index lists of it goes.
  void unindexFile(const ParsedFile& file);
  size_t entryCount() const;
  size_t typeCount() const;
  // The types that mention no unknown one (TypeTable::sizeWithoutUnknown): the report's, deterministic.
  size_t typeCountWithoutUnknown(unsigned threads = 1) const;
  struct InstantiationStats
  {
    size_t classes, functions, bodies, requests, waits;
    double seconds;
  };
  InstantiationStats instantiationStats() const;
  // The statistics of the template instances' walks, each counted once whichever walk (a file's,
  // another instance's, a probe's) asked for it first: added to the files' to make the totals.
  ResolveStats instanceStats();
  // What the units of the front end's work recorded they read (docs/compile-speed.md, "The dependency
  // record"): how many units of each kind, and their names and uses in all.
  struct DependencyStats
  {
    size_t walks = 0, declaredTypes = 0, instances = 0, classInstances = 0, scopes = 0;
    size_t names = 0, uses = 0;
  };
  DependencyStats dependencyStats();
  // Whether the resolve records them (before resolveAll; a compile server's builds do).
  static void recordDependencies(bool on);
  static bool recordsDependencies();
  // Whether what the walks count is read by anybody (statisticsRead): each instance's walk adds its statistics to the total then, and a
  // compile server keeps them (before the index, as recordDependencies).
  static void countStatistics(bool on);

  // What the walks and checks that a compile server's edit does again decided anew of what others have, who read no change themselves:
  // the type that a declaration's walk gives it (`auto limit = count();`), an answer the evaluator got from a body as its walk had
  // decided it, what a lambda holds. What has one is found as the edit's own readers are (invalidateReaders), and walked and checked in
  // a further round. (Until 2026-12-30 each made the build one from scratch: spec
  // kpp/server_type_that_only_a_walk_gives_is_followed_to_its_readers.)
  struct DecidedAnew
  {
    std::vector<std::pair<const Decl*, const Ty*>> typed; // declarations whose walks give them another type, each with the one it had
    std::vector<const Decl*> declared;                    // those whose declared types are made with a decision made anew
    std::vector<const Node*> ran;                         // bodies (functions, generic lambdas' copies) and constants decided anew that the evaluator ran or read
    std::vector<const Node*> ranNow;                      // the instances' copies among them as they are now: a unit that ran one has the new answer,
    std::unordered_set<const void*> followed;             // and old code, but for those that the round followed or made: their records
    std::vector<const void*> told;                        // what walks told of lambdas (Impl::ToldAnswer)
    std::vector<const void*> instances;                   // instances that deduce another return type
    std::vector<const Decl*> enumerators;                 // those that have another value now
    std::string why;                                      // the first of them, as the server's log names it
    bool empty() const { return typed.empty() && declared.empty() && ran.empty() && told.empty() && instances.empty() && enumerators.empty(); }
  };

  // The compile server's body edit (docs/compile-speed.md, "What an edit builds again"): a file whose function bodies
  // alone changed is walked again in the kept program. resolveDone: what is instantiated from now
  // on is codegen's. beginRewalk/endRewalk around the new walk: endRewalk is false, with why, when
  // the walk asked for an instance that codegen had made and that has an error, or a
  // `for constexpr`'s copies of its body are for another number of elements than its list has now. An instance that codegen
  // alone had asked for and that was checked then, or the copy of a constant that the evaluator read, is one of the walk's
  // from there on, counted with those it made (rewalkCounts); so is one that codegen had typed for itself, unchecked, which
  // endRewalk checks as a resolve from scratch does: instancesOf and droppedClasses, as recheckInstancesOf's, of those whose
  // copies declare something of their own; what the walks tell of their lambdas otherwise than they did is added to anew. forgetWalks: the
  // file's walks' recorded reads, before they are walked again. instancesWalksUse: the instances the file's walks requested.
  void resolveDone();
  // --unused-field-checks: after a build's walks (a compile server's walk of an edit too), a private data member of a
  // class definition that no walk unit named (Walker::recordFieldNames) is an error; the last report's errors go first.
  void reportUnusedFields(const std::vector<std::unique_ptr<ParsedFile>>& files);

  // Checks the conditions that the parser decided by their text (ParsedFile::declarationConditions): each build's, again after an
  // edit that changed a declaration.
  void checkDeclarationConditions(const std::vector<std::unique_ptr<ParsedFile>>& files);
  // A compile server's build has answered its client: what it leaves of the answers kept while it ran goes (Impl::releaseKeptAnswers).
  void releaseAnswers();
  void beginRewalk(bool further = false); // (further: a further round of the same edit's)
  bool endRewalk(std::string& why, std::vector<const Decl*>& instancesOf, std::vector<const Ty*>& droppedClasses, DecidedAnew& anew);
  // The copies of bodies with a `for constexpr` that constants run (Impl::constantsBodies, ConstLambda::nodes), forgotten: an
  // edit moves the tokens of the nodes they are of, which they are not mapped with. A constant that needs one makes it anew.
  void forgetConstantsCopies();
  void forgetWalks(const ParsedFile& file);
  std::vector<const void*> instancesWalksUse(const ParsedFile& file);
  // One function's walk, for a compile server's edit of its body alone (BodyGraft.cpp): whether its file's walk noted where it
  // starts (the scope, `this` and the locals around it), its walk forgotten (as forgetWalks forgets a file's), what it asked for,
  // and its walk again from where it starts, its statistics into stats (the file's are then not the file's walk's).
  bool walksAlone(const FunctionDecl* f);
  void forgetWalk(const FunctionDecl* f);
  std::vector<const void*> instancesWalkUses(const FunctionDecl* f);
  void resolveFunction(FunctionDecl* f, ResolveStats& stats);
  // Those of the instances (the old walks' of the files walked again, and those that the old checks of instances checked
  // again asked for: recheckInstancesOf's unasked) no walk or used instance asks for now, and what only they asked
  // for, taken out of the tables with their statistics and errors (a server's edit; a build from
  // scratch never makes them): what the report counted of them added to dropped, their templates to
  // templates. One that code generation asked for stays, as one made after the resolve, unless it is made of what the edit took
  // out (ofRemoved: of a function; of a class; of a closure) or its copy is of what the edit replaced (oldCopies). One call for all
  // the files: what is used is
  // found by following the candidates' askers back (the index of instances' askers, made at the first call that needs it),
  // not by a pass over every unit's recorded uses. And every instance made for a closure the files no longer have, with
  // closuresGone also when no instance is given (an edit took out a closure that codegen alone made an instance for).
  void dropUnusedInstances(const std::vector<const void*>& instances, const std::vector<const ParsedFile*>& files,
                           bool closuresGone, InstantiationStats& dropped, std::vector<const Decl*>& templates,
                           std::vector<const Ty*>& droppedClasses, const std::vector<const void*>& ofRemoved,
                           const std::unordered_set<const Node*>& oldCopies);
  // The function instances that codegen alone asked for (made by instanceBody, or left to it by dropUnusedInstances) and whose
  // definitions it has dropped since: taken out of the tables, but for one that something asks for. A build from scratch never makes
  // them, and a later walk that asks for one makes it, checked. (Until 2026-12-22 they stayed, and that walk's build was one from
  // scratch: endRewalk.)
  struct TypedInstance
  {
    FunctionDecl* f;
    TemplateArgs args;
    const Ty* objectType;
  };
  void dropTypedInstances(const std::vector<TypedInstance>& instances);
  // An instance's body, if the instance is made (null: it is not; instanceBody makes it).
  const FunctionDecl* madeInstanceBody(const TypedInstance& instance);
  // What the last dropUnusedInstances did: the instances it took out, and the requests of their askers it looked at.
  std::pair<size_t, size_t> lastDrop() const;
  // What the instances a rewalk made (beginRewalk to endRewalk) added to the report's counts.
  InstantiationStats rewalkCounts() const;
  // Whether the class instance classTy is made now: asked for by a walk, a check or codegen, and taken out by no drop since.
  bool hasClassInstance(const Ty* classTy) const;

  // A changed function's name as lookups recorded it: its symbol, and for a member the class scope
  // (lookups in a class are recorded with the class; anyClass: a member whose class is unknown, read
  // by a lookup in any class; null: a namespace's function).
  struct ChangedName
  {
    static inline const void* const anyClass = reinterpret_cast<const void*>(uintptr_t(1));

    uint32_t symbol;
    const void* classScope;
    bool memberOnly = false; // a member function (no friend): only lookups in its class, or a class derived from it, reach it
  };
  // Step 4 (functions added, removed or changed in a kept file). unindexFunction: takes a function
  // out of the index (its scope's entry, or its class's out-of-line definitions). indexFunctions:
  // indexes functions grafted into a kept file (their parents set), out-of-line definitions
  // attached as finishIndex attaches them; false when one needs what only a whole index gives (a
  // definition matching no declaration, an object declaration to decide). Both forget the cached
  // overload sets that merged the names' entries.
  void unindexFunction(FunctionDecl* f);
  // An edit of the kept program begins: what the definitions that the edit before put in found their places by is read as every other's
  // is from now on (Impl::placeReads).
  void beginEdit();
  // Whether what the index told by the declared types of functions stands now that an edit gave f another: the declaration in its class
  // that each definition outside it is of (f, or one of f's name), with the `static` and `virtual` that the definition took from it; one
  // type for every declaration of a C function. (False too where declarations of f's name give each other default arguments.)
  bool matchesStand(FunctionDecl* f);
  // A class's data members taken out of its scope (with their walks' recorded reads) and indexed in
  // it (their parents set): step 4's layout edits. membersReadOutsideUnits: whether the class's member
  // list was read outside any recorded unit (an edit of it is then a build from scratch).
  void unindexMember(VariableDecl* v);
  void indexMembers(const std::vector<VariableDecl*>& added);
  // The same for an alias of a namespace or a class; a static_assert or a `;` alone, which the index does not hold: what its walk
  // read and reported is forgotten.
  void unindexAside(Decl* d);
  void indexAside(const std::vector<Decl*>& added);
  // aliasNameOf's table is made again: an alias's access is another now.
  void forgetAliasNames();
  bool membersReadOutsideUnits(const Decl* cls);
  // Whether a namespace declares a variable of it with `extern` beside v: the index ties the two, one variable.
  bool declaredExtern(const VariableDecl* v);
  bool indexFunctions(const std::vector<FunctionDecl*>& added);
  // A class taken out or put in whole (step 4: a plain class of a namespace added, removed or renamed, BodyGraft's plainClass;
  // a fixture test's class, which the parser declares beside its test function): unindexClass takes its entry out of its
  // namespace's scope and forgets its scope's entries and its members' walks; indexClasses indexes classes grafted into a kept
  // file (their parents set), their scopes and their members' as the file's index made them, false when one needs what
  // only a whole index gives. Both forget the cached overload sets.
  void unindexClass(ClassDecl* c);
  bool indexClasses(const std::vector<ClassDecl*>& added);
  // The same for an enumeration or an explicit type of a namespace or of a class (BodyGraft's wholeEnum), with its enumerators.
  void unindexEnum(EnumDecl* e);
  bool indexEnums(const std::vector<EnumDecl*>& added);
  // Blocks of namespaces put in or taken out (step 4), what they declare put in and taken out by itself: indexNamespaces makes their
  // scopes where no block had opened them, unindexNamespaces takes out those that no block of the program's files opens any more (false
  // where one still holds a declaration, written outside it: `i32 a::get() {...}`). names: the names of the ones made, and gone.
  void indexNamespaces(const std::vector<NamespaceDecl*>& added, std::vector<uint32_t>& names);
  bool unindexNamespaces(const std::vector<NamespaceDecl*>& gone, const std::vector<std::unique_ptr<ParsedFile>>& files,
                         std::vector<uint32_t>& names);
  // An enumeration's enumerators edited (step 4: BodyGraft's plainEnum, kept whole): unindexEnumerator takes one out of its
  // scope (with what its value's walk read), indexEnumerators puts the new ones in it, and forgetEnumerators forgets what was
  // kept of them (their values, the declared type of its values, `E[count]`), as a build from scratch never computed it.
  void unindexEnumerator(EnumDecl* e, EnumeratorDecl* en);
  void indexEnumerators(EnumDecl* e, const std::vector<EnumeratorDecl*>& added);
  void forgetEnumerators(EnumDecl* e);
  // The virtual functions of the bases of member function f's class (directly or deeper) that f overrides, by its override key,
  // and f's class (owner; f may be its definition outside it): an override added or taken out (step 4) changes its class's
  // tables, and what the evaluator ran of those it overrides. False, with why, where a compile server's edit leaves it to a
  // build from scratch: f overrides none, a base is not known here, or one that it overrides is pure (whether a class is
  // abstract changes with it) or a template's.
  bool overriddenFunctions(FunctionDecl* f, ClassDecl*& owner, std::vector<FunctionDecl*>& out, std::string& why);
  // Member function f, a virtual function its class introduces (written `virtual`, overriding nothing), and its class (owner):
  // one added or taken out (step 4) gives the class's table a slot more or less, and every derived class's after it. False,
  // with why, where a compile server's edit leaves it to a build from scratch: f overrides a base's function (it says so
  // with `override`, or it is an error), its class or a base is not known here, or no base and no virtual function the edit
  // leaves (edited: the functions it adds and takes out) makes the class polymorphic, so that f is its first or its last:
  // what the class is changes (a table pointer in its objects, a virtual destructor, its traits).
  bool virtualIntroduced(FunctionDecl* f, const std::unordered_set<const Decl*>& edited, ClassDecl*& owner, std::string& why);
  // The instances the walks and the declared types of declarations about to be taken out asked for (unindexFunction,
  // unindexMember and unindexClass forget what they read): candidates the rewalk's dropUnusedInstances takes out when nothing
  // else asks for them, as a build from scratch never makes them (a fixture test's __kppRunFixture<its class>).
  std::vector<const void*> instancesUsedBy(const std::vector<const Decl*>& decls);
  // The instances of these function templates and the evaluator's copies of these functions' bodies, whoever asked for them:
  // codegen's evaluation of a constant asks for one with no unit that says so.
  std::vector<const void*> instancesMadeOf(const std::vector<const Decl*>& decls);
  // Whether every declaration of a name in a namespace (its scope's entries; container null: the global namespace) is one of
  // those given: a class added or removed whole whose name nothing else there declares (a forward declaration, a clash).
  bool declaredOnlyBy(const Decl* container, uint32_t symbol, const std::unordered_set<const Decl*>& decls);
  // The scope of the names a namespace or a class declares (null: the top level), one for every block of a namespace.
  const Scope* scopeOfNames(const Decl* container) const;
  // Whether an elaborated type specifier outside a function body names the symbol (`class Cache* getCache();`), which may
  // declare the class (finishIndex): a class of the name taken out is a change a build from scratch decides.
  bool namedByElaborated(uint32_t symbol) const;
  // Whether the names that lists of functions and classes write as audiences (`private(Inserter::update, Belt)`, design.md 15)
  // name after an edit's functions and classes what they named before it, looked up again: false, a build from scratch gives
  // the names private to them their new audience, or the list its error.
  bool audienceListsStand();
  // What read a name (by symbol) or a declaration's declared type: the files of the walks that did
  // (to walk again), the declarations whose declared types did (forgotten here, with what they
  // cached, and followed: what read those types is found too); false when an instance, a class
  // instance or a scope's relations read one (a resolve from scratch could make them otherwise).
  // walks: the declarations whose walks read them (their functions' code changes with them).
  // bodies: function definitions whose bodies changed, for the units the compile-time evaluator ran
  // them in (a constexpr function's), and constants whose initializers changed, for the units it read
  // them in: such walks are found as the names' readers are; it is false when one ran outside any unit,
  // an enumeration's values or a class's layout read one, or a declared type ran one (an array bound, a
  // constant template argument: what it typed may be a layout; a constant read by a declared type whose
  // change is followed, a function's or an alias's, is followed as a changed name is). classes: the
  // classes whose member lists changed, and the enumerations whose enumerators did, for what read them
  // by position (USE_ClassMembers; a function's declared type that read an enumeration's is followed). why: the
  // reason it is false. instances: the function and member instances that read them, to be checked
  // again (recheckInstancesOf); without it such an instance makes it false. typedByWalk: the
  // declarations among the reading walks whose type the walk gives (decltype, a deduced auto), to be
  // compared after the walk (typeOfDecl, forgetTypesFromWalks); without it such a declaration makes it false.
  // retyped: the functions whose declared types it forgot, each with the type it had (codegen named the
  // function, and its callers' calls, by it). variables: the data members of classes that are no template's, the
  // static ones among them, and the variables of namespaces whose declared types read them (`Mode mode;` of an
  // enumeration given another underlying type, `i32 all[SIZE];`), as if the edit had written them anew: what reads
  // their names, their types, their values or their classes' member lists read a change too, and codegen lays their
  // classes out again, or makes their definitions anew; without it such a variable makes it false. anew: what the round of
  // walks before decided anew, as if the edit had changed it.
  bool invalidateReaders(const std::vector<ChangedName>& changed, const std::vector<const Decl*>& decls, std::vector<const ParsedFile*>& files,
                         std::vector<const Decl*>* walks = nullptr, const std::vector<const Decl*>& bodies = {}, std::string* why = nullptr,
                         std::vector<const void*>* instances = nullptr, std::vector<const Decl*>* typedByWalk = nullptr,
                         const std::vector<const Decl*>& classes = {}, std::vector<std::pair<const Decl*, const Ty*>>* retyped = nullptr,
                         std::vector<const Ty*>* layouts = nullptr, std::vector<const Decl*>* variables = nullptr,
                         const DecidedAnew* anew = nullptr);
  // Their declared types forgotten (with what computing them read): after their walks, typeOfDecl gives them anew, and those that
  // are not the types before are added to anew (typesStand).
  void forgetTypesFromWalks(const std::vector<const Decl*>& decls);
  void typesStand(const std::vector<const Decl*>& typedByWalk, const std::vector<const Ty*>& before, DecidedAnew& anew);
  // After forgetWalks and forgetWalk, before the walks: the types that the evaluator's copy of a function that is no template, or of a
  // constant's initializer, gave the variables that it is a copy of, given again where the copy stands: it is not one of readers (the
  // instances that read a change) nor of a function in changed, which are checked again and give the types that they find then. The classes
  // that the function declares are the copy's too, and name those variables (`struct Sample { decltype(reading) whole; };`).
  void giveTypesAgain(const std::vector<FunctionDecl*>& changed, const std::vector<const void*>& readers);
  // What the walks and the instances' checks that read a change decided in their nodes, before they are walked and checked
  // again: the declaration each name and member was found to be, the function each operator, call of an object and subscript
  // calls, each call's template arguments (the walk's annotations). Another computation reads such a decision without a
  // lookup of its own, so with no record of the names behind it: a declaration's declared type, which evaluates the array
  // bounds and constant template arguments in the declaration's own nodes, and the evaluator, which runs a body as its walk
  // or its instance's check decided it (for a walk's constant or `if constexpr`, a declared type's, a cached answer's).
  // decisionsStand compares them with what the walks and checks decide now, and adds to anew each that changed and that such a
  // computation may have read, which then holds what the old decision gave. (Until 2026-12-08 such a computation kept the old
  // decision's answer: a nearer function of the name a declaration's constant called, added in another file, left `using Storage =
  // u8[usize(helper()) * 2];` its old size.) False, and why, where a class or an enumeration that a walk declares is made of something
  // else now: it keeps its type, and what is kept of that is out of date.
  struct Decisions
  {
    struct Unit
    {
      const Decl* walk = nullptr;         // a walk's declaration, or
      const void* instance = nullptr;     // an instance's record (checked again, its body is a new copy)
      const Node* ran = nullptr;          // what the evaluator's runs of its body or initializer record (null: none runs)
      std::vector<const void*> declared;  // the decisions in the nodes its declared type is made from
      std::vector<const void*> rest;      // in the others (a body, an initializer)
      std::vector<std::pair<const Decl*, std::vector<const void*>>> locals; // the classes and enumerations in them, and what each is made of
      std::vector<std::pair<const Decl*, std::optional<int64_t>>> values;   // an enumeration's: the enumerators it writes, and their values
      bool ofLocal = false; // the member function of such a class: its decisions, and what the locals are that it names
      bool retyped = false; // such a class in it has a data member or a static one whose declared type the edit changes
    };
    std::vector<Unit> units;
  };
  // retyped: the variables whose declared types are made anew (invalidateReaders' `variables`)
  Decisions decisionsOf(const std::vector<const Decl*>& walks, const std::vector<const void*>& instances, const std::vector<const Decl*>& retyped);
  bool decisionsStand(const Decisions& before, DecidedAnew& anew, std::string& why);
  std::string walkNamed(const Decl* d); // (`/sizes.kpp:4: the walk of tools::Buffer`, for the server's log)
  // The decisions a walk made in the nodes under root, as decisionsOf records them (a default argument's).
  std::vector<const void*> decisionsIn(Node* root);
  uint32_t functionSymbolOf(const FunctionDecl* f);
  ChangedName changedNameOf(const FunctionDecl* f);
  ChangedName changedNameOf(const VariableDecl* v); // (a static data member's definition outside its class: the member's)
  // The static data member that a definition outside its class (`const i32 Gui::LIMIT = 21;`) defines; null for a definition of
  // none, a namespace's variable among them.
  const VariableDecl* memberDefinedBy(const VariableDecl* definition);
  ChangedName changedNameOf(const UsingAliasDecl* a);
  ChangedName changedMemberOf(const Decl* c, uint32_t symbol); // (a member of class c: a nested type's, an enumerator's, a using-declaration's name)
  ChangedName changedMethodsOf(const Decl* c); // (a class's list of member functions, methods(T): one added, taken out or made private)
  ChangedName changedNameOf(const ClassDecl* c); // (a namespace's class: its name, read by every lookup of it)
  ChangedName changedNameOf(const EnumDecl* e); // (a namespace's or a class's)
  // The declarations whose walks read one of the names (nothing forgotten): the callers of an edited
  // function, whose code may hold its body (codegen inlines trivial functions).
  std::vector<const Decl*> walksReading(const std::vector<ChangedName>& changed);
  // Whether the base clause of some class asks about the class itself, which is an error (Impl::clauseAsksItself). That it was said, and
  // that nobody is given the class's bases, stays: a compile server builds the next edit from scratch.
  bool anyClassAsksItself() const;
  // Asks what the base clauses asked of their own classes again, now that the bases are known (Impl::askQuestionsLeft): after the walks, so
  // that an error is said before any code is generated. checkerErrors() asks what the code generator's instances left.
  void askBaseQuestionsLeft();
  // Whether what a build kept rests on an answer that a class's own base clause gave without its bases (Impl::questionsLeft): only a build
  // from scratch asks it again, so a compile server builds the next edit so.
  bool anyBaseQuestionLeft() const;
  // A body a compile server's build grafted into a kept function (BodyGraft's graftBodies): its local classes and enumerations
  // get their scopes, as the file's index gave its old body's (Indexer's indexLocalTypes), an out-of-line member's seeing its
  // class (finishIndex's localTypesOfOutOfLine). Its old body's keep theirs: nothing reaches them now.
  void indexGraftedBody(FunctionDecl* f);
  // The lambdas with a template parameter list of such a body, its declarations the kept function's: their constant
  // parameters of a named type told from type parameters, as finishIndex tells a parsed file's (ParsedFile::templateLambdas).
  void classifyLambdaTemplateParams(const std::vector<LambdaExpr*>& lambdas);
  // The `(HANDLE) -1` in what a compile server's edit put into file, each with the declaration it is in (null: the file's top
  // level): a cast where HANDLE is a type, told once every name is indexed, as finishIndex tells a parsed file's
  // (ParsedFile::castCandidates).
  void decideCasts(const ParsedFile& file, const std::vector<std::pair<BinaryExpr*, Decl*>>& casts);
  std::vector<FunctionDecl*> outOfLineDefinitions(const Decl* type); // a class's or an enumeration's functions defined outside it: their definitions
  // Step 4, a template's body changed: its instances (function instances, class instances' members)
  // copied from the new body and checked again, their statistics replacing theirs; false when one
  // cannot be (only codegen made it, it deduces another return type). Between beginRewalk and
  // endRewalk, which tell whether the checks made instances anew.
  // readers: instances invalidateReaders found reading a change, checked again likewise, or, made by
  // codegen, taken out of the table with the codegen-made instances that used them (codegen, run in
  // full, makes them anew); dropped: how many were taken out. instancesOf: the templates of every
  // instance checked again or taken out (once each, in their files' order), what codegen emits their
  // instances again from: what it asked instanceBody for (and the definition whose body was copied,
  // where that is another declaration). droppedClasses: the classes and enumerations the old copies of those instances declare
  // (codegen drops their names and layouts, as a replaced body's). unasked: the instances the old checks asked for that no
  // unit asks for now, the walks of the files walked again aside (forgotten: walked after this), which a build from scratch
  // may not make (dropUnusedInstances takes out those that no walk reaches once the files are walked); without it such an
  // instance makes it false. removed: function templates an edit took out, whose instances are taken out of the table (none is
  // checked again: what asks for one now finds no template), what they asked for left to the walks as unasked. anew: takes the
  // instances that deduce another return type; without it such an instance makes it false.
  // Of functions, those with an instance record that copied their body, though they are no template
  // (the evaluator runs a function from such a copy; an `auto` return typed before its file's walk
  // makes one): a body edit of one has its copy made anew (recheckInstancesOf), as a template's.
  std::vector<FunctionDecl*> withBodyCopies(const std::vector<FunctionDecl*>& functions);
  // Of functions, those the evaluator ran from their own bodies, of which it makes no copy (an enum's methods): a body edit of
  // one has what ran it found, as a constexpr one's.
  std::vector<FunctionDecl*> ranFromOwnBodies(const std::vector<FunctionDecl*>& functions);
  // Whether no other file writes one of these constants too, whose initializers an edit replaced: whether the two are one, written
  // alike, is left to a whole index. (One private to its file is another than theirs.)
  bool writtenOnce(const std::vector<const Decl*>& variables, std::string& why);
  // Constants whose initializers a compile server's graft replaced (BodyGraft): the copies of their old initializers that
  // constant evaluation reads (instance records of the variables, Walker's constInitializerOf) taken out of the table with
  // their errors and statistics, so that the next reader makes one of the new initializer. False when one is unfinished.
  bool takeOutInitializerCopies(const std::vector<const Decl*>& variables, std::string& why);
  // While a class is laid out on this thread (codegen's buildStruct, the evaluator's classByteLayout): the constants the
  // evaluator reads are noted as a layout's (an alignment's, a bit-field's width), and an edit of one of them is a build from
  // scratch (invalidateReaders): a server keeps the layouts it made.
  struct LayoutReads
  {
    LayoutReads();
    ~LayoutReads();
    LayoutReads(const LayoutReads&) = delete;
    LayoutReads& operator=(const LayoutReads&) = delete;
  };
  // While the values of the enumeration e, or the type that holds them, are computed on this thread, to be kept: by the front end
  // (keptEnumerators, declaredUnderlying) and by a server's emitters. What they read is noted as an enumeration's: the constants
  // and the bodies the evaluator runs, the classes it measures or whose members it reads, the declared types. An edit of one of
  // them has e walked again, or is a build from scratch (invalidateReaders): who asks for a kept value reads none of it.
  struct EnumeratorReads
  {
    EnumeratorReads(GlobalScope& global, const EnumDecl* e);
    ~EnumeratorReads();
    EnumeratorReads(const EnumeratorReads&) = delete;
    EnumeratorReads& operator=(const EnumeratorReads&) = delete;

    struct Noted;
    std::unique_ptr<Noted> noted; // (null in a build that records nothing)
    const EnumDecl* around;       // (the one under way before)
  };
  // While codegen lays a class out on this thread (buildStruct): the types whose layouts the evaluator measures for it (sizeof(T)
  // in a member's or a base's type, an alignas: its size, its alignment, a member's offset, a cached answer's measurements
  // replayed) go into `into`, the measurements of the front end's own layouts made on the way too, but not those of another class
  // codegen lays out meanwhile, which collects its own (the innermost one collects). A compile server lays the class out again
  // when one of them changes (rebuildModules).
  struct MeasuredLayouts
  {
    explicit MeasuredLayouts(std::vector<const Ty*>& into);
    ~MeasuredLayouts();
    MeasuredLayouts(const MeasuredLayouts&) = delete;
    MeasuredLayouts& operator=(const MeasuredLayouts&) = delete;

    std::vector<const Ty*>* saved;
  };
  // While an emitter of codegen works on this thread: the bodies that the evaluator runs and the constants that it reads for the emitter
  // outside any recorded unit and any fold go to note, which notes them with the code being emitted, as those of a fold are
  // (ConstHooks::ran, read), and says whether there is any. So do those of a type that the code writes and codegen asks for again
  // (typeOfAstIn), of a local's (`Num<LIMIT + sizeof(T)> num;`), of a call's constraints. The walk of the code has asked for them too, and
  // recorded them. Until 2026-12-30 they were noted nowhere, and an edit of LIMIT or of level built the whole program from scratch once any
  // code called `Num<LIMIT>::size()` or `Num<level(3)>::size()` (spec kpp/server_constant_in_the_type_a_call_names_is_incremental).
  struct CodeReads
  {
    using Note = bool (*)(void* code, const Decl* read);
    CodeReads(Note note, void* code);
    ~CodeReads();
    CodeReads(const CodeReads&) = delete;
    CodeReads& operator=(const CodeReads&) = delete;

    Note note;
    void* code;
    const CodeReads* around;
  };
  // While codegen lays class key out on this thread (buildStruct), in a compile server: what it reads is recorded as the layout's
  // (the names, the declared types and the member lists that its members' types, `when` conditions and alignments ask for, for a
  // class template's instance through its arguments: `typename T::Count n;`), so that an edit finds the layouts that are others now
  // (invalidateReaders' layouts), which are no walk's. A layout made meanwhile has a record of its own. further: added to what the
  // record holds (what the class's definition to the debugger reads beside: debugComposite).
  struct LayoutRecord
  {
    LayoutRecord(GlobalScope& scope, const Ty* key, bool further = false);
    ~LayoutRecord();
    LayoutRecord(const LayoutRecord&) = delete;
    LayoutRecord& operator=(const LayoutRecord&) = delete;

    struct Recording;
    std::unique_ptr<Recording> recording; // (null: nothing is recorded)
  };
  // Whether t's layout, the front end's (a type codegen has not laid out), is that of a class of the declarations given or holds
  // one in its fields, down; true where that cannot be told (a layout that fails, one too deep).
  bool layoutHoldsAny(const Ty* t, const std::vector<const Decl*>& classes);
  bool recheckInstancesOf(const std::vector<FunctionDecl*>& sources, const std::vector<const void*>& readers, std::string& why,
                          size_t* dropped = nullptr, std::vector<const Decl*>* instancesOf = nullptr,
                          std::vector<const Ty*>* droppedClasses = nullptr, std::vector<const void*>* unasked = nullptr,
                          const std::unordered_set<const Decl*>& removed = {}, DecidedAnew* anew = nullptr);
  // The instance statistics as the resolve counts them: every instance walk's but codegen's.
  ResolveStats instanceStatsAtResolveEnd();

  // Queries for code generation (after resolveFile ran on every file).
  TypeTable& types();
  const Ty* typeOfDecl(Decl* d);                 // Declared (or deduced) canonical type.
  // The type of the name symbol of `auto [a, b] = e;` (v), its hidden object being of type object: null when symbol is no binding of v.
  const Ty* bindingType(const VariableDecl* v, uint32_t symbol, const Ty* object);
  const Ty* typeOfAst(Type* t, Decl* context);   // A written type, resolved in the context of a declaration.
  Decl* definitionOf(Decl* d);                   // Class/enum definition, or the out-of-line definition of a member function or a static data member.
  // The same for a member of a class template instantiation (classArgs: the class's arguments):
  // the explicit specialisation written for it (`template<> R Button<RecipeID>::f()`), if any.
  Decl* definitionOf(Decl* d, const TemplateArgs& classArgs);
  // The explicit specializations a call of f runs in f's place, f a function template or a class template's member. known:
  // the arguments of the template and of its class that are known. decided: they all are, and the answer is the one
  // specialization written for them, or none; else it is every one there is, any of which the call may run.
  std::vector<FunctionDecl*> specializationsOf(FunctionDecl* f, const TemplateArgs& known, bool& decided);
  // What a using-declaration names (`using sky::float4;`: the struct), through a using-declaration it names in turn; d itself
  // when it is none, or names nothing found.
  Decl* throughUsing(Decl* d);
  // Whether the arguments of a template around class c decide the base that c writes so: C++ looks no bare name in c up there
  // ([temp.dep] 4). The template itself around c is none, `struct List<T>::Sorted : List<T>` ([temp.dep.type] 1).
  bool dependentBase(ClassDecl* c, Type* base);
  // A count that changes whenever a compile server's edit indexes or unindexes declarations (unindexFunction, indexFunctions,
  // unindexMember, indexMembers): what definitionOf answers for a function stands while it is the same, a body's edit
  // keeping it (codegen keeps its answers for the instances it emitted between builds, Shared::Definition::Asked).
  uint64_t indexVersion() const;
  // qualifiednameof's alias of a template's instance (design.md 8.3): of the `using X = Instance;` that name t (without const)
  // at namespace or class scope, the one closest to the global scope, X as written from anywhere (`EntityID`, `Game::ItemID`,
  // `Surface::Index`); empty when there is none or two are closest. An alias template, one in a function, in a class
  // template, private or protected or private to its file does not count. Made at the first ask, again after the index changed
  // or an edit forgot an alias's declared type (it may name another instance now: a constant's edit).
  std::string aliasNameOf(const Ty* t);
  // Makes aliasNameOf's table now, as its first ask would (the driver, on a thread of its own as code generation starts: the
  // emitters that ask then find it made, where they waited for the first asker).
  void prepareAliasNames();
  // A message with each template instance's name replaced by its alias as aliasNameOf chooses it (`EntityID` for
  // `ID<EntityPrototype>`, `std::Vector<EntityID>`; kovarex, 2026-11-21: "use this in error messages as well, this would make
  // them much more readable"): the build's errors and warnings as printed. A name another class instance prints alike, or
  // part of a longer name, is left as it is. Not for IR names, which TypeTable::toString's text keeps.
  std::string withAliasNames(const std::string& message);
  Decl* initializerListDecl();                   // The library's InitializerList class, or null.
  Decl* braceListDecl();                         // The class a brace list's type names (braceListType): that one, or a stand-in.
  const Ty* textType();                          // The library's Text class (design.md 14), or null.
  // Which of the library's compiler intrinsics f is (Text.kpp: 1 kppEnumeratorName, 2
  // kppEnumTypeName), 0 for none: code generation computes their calls.
  int intrinsicOf(const FunctionDecl* f);
  // Which of the library's move, forward and asConst f is (stdlib/core/Utility.kpp, UtilityExt.kpp), by
  // declaration: a call of one is typed as the cast it is and never instantiated, and code generation
  // emits it as the cast (design.md, "move, forward and asConst are casts"). None for any other function.
  enum class CallIntrinsic : uint8_t { None, Move, Forward, AsConst };
  CallIntrinsic callIntrinsicOf(const FunctionDecl* f);
  // How an argument of type t (e: the expression, for a string literal) packed into a Text appends
  // itself (TextPieceKind): by its type alone, wherever the call is.
  TextPieceKind textPieceOf(const Expr* e, const Ty* t);
  Decl* typeInfoDecl();                         // The library's TypeInfo class (what typeid yields), or null.
  Decl* enumFromStrDecl();                       // The library's enumFromStr<E>(const char*) template (E::fromStr lowers to it), or null.
  Decl* strongOrderingDecl();                    // The library's strong_ordering class (what `a <=> b` yields), or null.
  bool isExplicit(FunctionDecl* f, const TemplateArgs& args); // `explicit`, or `explicit(cond)` with cond true under args.
  bool isNoexcept(FunctionDecl* f, const TemplateArgs& args); // `noexcept`, or `noexcept(cond)` with cond true under args.
  // The constructors by which objects of class t are copied and moved, of those it declares ([class.copy.ctor] 1, 2: no
  // templates; one may have further parameters, with default arguments), `= default` and `= delete` ones included: the one
  // of each kind that overload resolution takes (of two alike the more constrained; tied where neither is, an ambiguity).
  // Null where it declares none whose requires clause t's arguments satisfy; declared: whether it declares one at all, which
  // leaves it no implicit one.
  struct CopyConstructors
  {
    FunctionDecl* copy = nullptr;         // T(const T&)
    FunctionDecl* copyNonConst = nullptr; // T(T&), which an object that is not const binds better
    FunctionDecl* move = nullptr;         // T(T&&), or T(const T&&) where it is the only one
    FunctionDecl* moveConst = nullptr;    // T(const T&&)
    bool copyTied = false;
    bool copyNonConstTied = false;
    bool moveTied = false;
    bool copyDeclared = false; // T(const T&) or T(T&)
    bool moveDeclared = false;
  };
  CopyConstructors copyConstructorsOf(const Ty* t);
  // How an object presents itself to what makes another one from it: as a T&, a const T&, a T&& (it ends, or is moved from)
  // or a const T&&.
  enum class Given : uint8_t { Lvalue, ConstLvalue, Ending, ConstEnding };
  // By an argument's type: a reference for an lvalue and an xvalue, the object's own for a prvalue.
  static Given givenAs(const Ty* argument);
  // The type of an argument that is an object of t presenting itself so.
  static const Ty* givenType(const Ty* t, Given given, TypeTable& types);
  // A part of an object that presents itself as whole does; constant: the part is declared const; isMutable: mutable, which
  // is not const in a const object either.
  static Given partGiven(Given whole, bool constant, bool isMutable = false);
  // What makes an object of a class, or a closure, from another one of its type: of the copy and move constructors it
  // declares (copyConstructorsOf) and its implicit ones the one that overload resolution chooses ([class.copy.ctor],
  // [over.match.best]). A constructor template, none of them, may take the object better.
  struct ObjectCopy
  {
    enum class By : uint8_t
    {
      Constructor, // a constructor written for it
      Copy,        // the implicit copy constructor, or one `= default`: each part copied
      Move,        // the implicit move constructor, or one `= default`: each part moved
      Refused,     // none takes it, a deleted one does, or two equally well: an error
      Unknown      // not known here (what a closure among its parts holds)
    };
    By by = By::Unknown;
    FunctionDecl* constructor = nullptr; // the declared one chosen, one `= default` too
    Given parts = Given::ConstLvalue;    // Copy, Move: what the parts are given to their own constructors as (partGiven)
    // Refused: overload resolution finds none, no constructor or two equally well, not a deleted one. (`return x;` and
    // `throw x;` then give the local x, taken for an object that ends first, as the lvalue it is, [class.copy.elision] 3.)
    bool none = false;
  };
  // why: why it is Refused, worded to follow the type's name in a message; classes: the classes whose declarations the
  // answer is made of are added.
  ObjectCopy objectCopy(const Ty* t, Given given, std::string* why = nullptr, std::vector<const Ty*>* classes = nullptr);
  // The destructor class t declares, `= default` and `= delete` ones included: of several the most constrained whose requires
  // clause t's arguments satisfy ([class.dtor] 4); null where it declares none.
  FunctionDecl* destructorOf(const Ty* t);
  // Whether making a t from another one that presents itself as given cannot throw, its constructor alone
  // (isNothrowMoveConstructible<t> asks its destructor too, as the libraries do). False where it cannot be told.
  bool constructsWithoutThrowing(const Ty* t, Given given);
  // Whether an alternative that typed union u holds takes an object of its type, which presents itself as given, by its class's
  // operator= (design.md 8.5): else it is destroyed and built anew.
  bool alternativeAssigned(const Ty* alternative, Given given, const Ty* u);
  // The same of a value of another type than the alternative's, of type given, by what the checker chose for assignment, `u[X] = x`
  // (null: not known): the operator= of X's that takes it, or X's implicit one; none, where X has its own and none of them does.
  bool alternativeTakes(const Ty* alternative, const Ty* given, const BinaryExpr* assignment, const Ty* u);
  // Whether an alternative of class t that is set to a value of type given (an lvalue's a reference to it), where the union holds
  // another, is built of it in its place, once what the union held is gone: where nothing throws that makes a t of the value, or
  // where the class's move, by which a temporary would come there, may throw as well ([variant.assign] 13, 8.5). direct: made of it
  // as `t(x)`, since an operator= of t's own takes x, not as `t item = x`.
  bool alternativeBuiltInPlace(const Ty* t, const Ty* given, bool direct);
  // What the implicit copy assignment of class t (or a defaulted one) gives its bases' and members' own assignments, the object of t
  // presenting itself as given: const ones, or non-const ones where one of them takes no const object, t's own then being an
  // operator=(T&) ([class.copy.assign] 2).
  Given assignedPartsAs(const Ty* t, Given given);
  // How the object of class t that an assignment of a value of type given takes presents itself: as the value does, where that is an
  // object of t or of a class derived from it, as the reference that an object's conversion function gives, else as the temporary that
  // the value converts to.
  Given assignedObjectAs(const Ty* t, const Ty* given);
  // Whether the copy assignment that class t declares is an operator=(T&) alone, which takes no const object and none that ends.
  bool assignsNonConstAlone(const Ty* t);
  // The operator= that assigns an object of class t another one, which presents itself as given, where that is none of t's copy and
  // move assignments: a part of a class is assigned as `part = other.part` is ([class.copy.assign] 12), so that a function made of
  // a template may take it better (`template<typename U> Pointer& operator=(Pointer<U>&&)` what ends, beside an `operator=(const
  // Pointer&)` alone), or one for what t converts to, where t's own do not take it. Null where one of t's own does.
  FunctionDecl* otherAssignment(const Ty* t, Given given);
  // Whether such an operator= assigns t, or a part of it that its implicit or defaulted assignment assigns, from an object of t
  // which presents itself as given.
  bool assignedByOther(const Ty* t, Given given);
  // Whether `a = move(b)` of typed union u moves what b holds: else it copies it, as where a class has no move assignment.
  bool typedUnionMoves(const Ty* u);
  // Whether t's destructor may throw ([except.spec] 8); unknown where what a closure among its parts
  // holds by value is not known here (closureValueParts).
  std::optional<bool> destructorMayThrow(const Ty* t);
  // A structured binding a lambda's body names (lambdaNames): its hidden object, its name, the type
  // of its first use.
  struct BindingUse
  {
    Decl* object;
    uint32_t name;
    const Ty* type;
  };
  // What a closure is laid out from: the names its lambda's body uses (lambdaNames) and, for a lambda in the body of a
  // `for constexpr` or in the pattern of a pack expansion or a fold, the type that each variable it captures has for the
  // element its closure is of (held: by the variable, or the init-capture).
  struct LambdaNames
  {
    std::vector<Decl*> used;
    bool usesThis = false;
    std::unordered_map<Decl*, const Ty*> useTypes;
    std::vector<BindingUse> bindingUses;
    std::unordered_map<Decl*, const Ty*> held;
  };
  // Those of lambda l's closure of type closure, l the lambda its class names: for a closure of one element as the walk of the
  // function met the lambda for that element, the nodes holding the last one's names and types; else as its nodes have them.
  LambdaNames closureNames(LambdaExpr* l, const Ty* closure);
  // Those that l's nodes have, held left out: of a private copy typed for the element whose code is emitted. everyBranch: also what
  // the branches name that an `if constexpr` in it left out, and the patterns over no element: the code that is emitted may leave out
  // more than the walk did that made the closure (a generic lambda's copy for one call, a pattern's for its last element), and it
  // finds the closure's fields by the names it has.
  LambdaNames namesOfLambda(LambdaExpr* l, bool everyBranch = false);
  // The function or constructor of a template's instance whose run by the interpreter made closure, the closure type of a
  // lambda with nothing in its brackets written in it: the declaration a call of it names, its own template arguments and its
  // class's type (null: none). Its code alone emits the lambda's call operator, so a constant that holds the lambda's function
  // uses it (Emitter::useClosureMaker). None for a function of a class that a function declares, or of an enumeration, and for
  // a consteval one, which has no code.
  struct ClosureMaker
  {
    FunctionDecl* function = nullptr;
    std::vector<std::pair<Decl*, const Ty*>> args;
    const Ty* classType = nullptr;
  };
  std::optional<ClosureMaker> closureMaker(const Ty* closure);
  // What a lambda's body names, from its AST alone: the locals of the functions around it (each once,
  // in the order first written: used) and whether it uses `this`. inner gathers what is declared
  // inside it (its parameters, its locals, nested lambdas' own), which is no capture; C++ declares a
  // name before its uses, so it is in inner before a use is reached. useTypes, when given, gets the
  // type of each used local's first name expression. keptBranches: an `if constexpr` its instance
  // decided names only what the kept branch names (in a generic lambda one that the function around it
  // decides: what its own parameters decide is left to each call, and the closure holds what both branches name).
  // bindingUses, when given, gets each structured binding the body names, once, in the order first
  // written. The code generator's capture list is made from it, and so is closureValueParts.
  void lambdaNames(Node* n, std::unordered_set<Decl*>& inner, std::vector<Decl*>& used, bool& usesThis,
                   std::unordered_map<Decl*, const Ty*>* useTypes = nullptr, int depth = 0, bool keptBranches = false,
                   std::vector<BindingUse>* bindingUses = nullptr);
  // A capture a closure holds by value: its type, and the initializer of an init-capture (null for a
  // copy of a variable, made from it as an lvalue).
  struct ClosurePart
  {
    const Ty* type;
    Expr* init;
  };
  // The type lambdaTy's closure holds a variable captured by copy as ([expr.prim.lambda.capture] 10): the variable's own,
  // const only where it is declared so, of a reference the object's it names; an init-capture's as its initializer
  // deduces it. names: what the closure is made from (closureNames), whose useTypes are const where the lambda, l, is not
  // mutable, whatever the variable is. lambdaTy null: of the closure being walked. Null: not known here.
  const Ty* capturedType(Decl* d, Expr* init, const LambdaNames& names, const LambdaExpr* l, const Ty* lambdaTy);
  // The same of a structured binding of object, by its name.
  const Ty* capturedBindingType(const VariableDecl* object, uint32_t name, const Ty* use, const Ty* lambdaTy);
  // Whether the closure of type lambdaTy copies the variable (binding: a structured binding's name, d its object) from a const
  // object: from the copy that a lambda around it holds which is not mutable, though the variable itself is not const.
  bool capturedFromConst(const Decl* d, const Ty* lambdaTy, uint32_t binding = UINT32_MAX);
  // What a closure of lambda type lambdaTy holds by value, as the code generator lays it out (a capture
  // by reference holds a pointer, `this` too): each capture by copy, a structured binding's own, a
  // pack's element by element. Null where one of them is not known here. The traits and the
  // destructor's exception specification of a closure are made from it.
  std::optional<std::vector<ClosurePart>> closureValueParts(const Ty* lambdaTy);
  // The direct base of t whose noexcept virtual destructor t's, which may throw, overrides; null: none.
  const Ty* destructorLoosens(const Ty* t);
  // t's destructor is virtual: written so, a base's, or a class's with a virtual function, its own or a base's
  // (kovarex's rule, design.md 23b), unless t is marked [[foreign_vtable]], its own or a base's.
  bool hasVirtualDestructor(const Ty* t);
  // t or a base of it is marked [[foreign_vtable]]: an outside ABI (COM) may make its objects and their vtables.
  bool hasForeignVtable(const Ty* t);
  // The initializer of v (a data member's default initializer, a static member's or a variable
  // template's) for one instantiation: a copy typed under args once and kept, as instanceBody's
  // copies of function bodies are; v's own initializer when args is empty. Thread-safe. checked: code
  // generation uses it (a construction, the variable's value), where C++ instantiates it, and it is
  // checked in the instance then; gets what its errors belong to (copyUsed), null for a plain one. None for a class's
  // constant described in debug information.
  Expr* instanceInitializer(VariableDecl* v, const TemplateArgs& args, const void** checked = nullptr);
  // The declaration a variable template takes its value from for these arguments (the
  // primary's parameters bound, defaults included): the most specialised matching partial or
  // full specialisation, or the primary, that one's own parameters bound in sourceArgs, and those of the classes around it by
  // owner, the instance of a class template that it is a member of (or null).
  // A specialisation matches when its written arguments deduce to these and stay well-formed with
  // them (`force_memcpy_save<T, VoidT<T::force_memcpy_save>>` needs T to have the member). Null
  // when no match is more specialised than all the others (ambiguous, an error in C++).
  VariableDecl* variableTemplateFor(VariableDecl* primary, const TemplateArgs& args, const Ty* owner, TemplateArgs& sourceArgs);
  // The variable template that v, an explicit specialization, specializes, or null.
  VariableDecl* specializedVariableTemplate(VariableDecl* v);
  // Whether requires-expression r, written in owner (a variable template's initializer:
  // `hasBegin<T> = requires (T& t) { t.begin(); }`), holds for args: its requirements probed for
  // them, not the value its last typing left on the shared node. nullopt when it cannot be told.
  std::optional<bool> requirementsHold(RequiresExpr* r, Decl* owner, const TemplateArgs& args);
  Decl* owningClass(Decl* d);                    // The class a member (possibly defined out of line) belongs to.
  // Whether member function f, which says no `override`, overrides a virtual function in none, in some or in each of these
  // instances of its class template (none where a base of one is not known): for --convert, which writes the `override` that kpp
  // requires. introducedBy: for some of them, the classes that declare the functions it overrides, where an instance derives from
  // one of them exactly if f overrides there; else empty.
  enum class Overrides { No, Some, Yes };
  Overrides overridesInInstances(FunctionDecl* f, const std::vector<const Ty*>& instances, std::vector<ClassDecl*>& introducedBy);
  // A program's own global allocation and deallocation functions (design.md, "Allocation functions"):
  // whether it declares any (new and delete then call the global ones, not malloc and free); whether
  // f, one of the library's, is replaced by a program definition of the same parameters (not
  // emitted, never a candidate); and the global `operator delete` (array: `operator delete[]`) that
  // takes the size after the pointer (sized) or not, and for an over-aligned type's block (aligned) a
  // std::align_val_t last, the program's where it replaced the library's.
  bool programAllocationFunctions();
  // A class object given as a template argument (TypeTable::objectValue), as the value it is.
  std::optional<ConstValue> argumentObject(const Ty* t);
  bool replacedAllocation(const FunctionDecl* f);
  FunctionDecl* globalDeallocation(bool array, bool sized, bool aligned = false);
  // The arguments for the out-of-class definition of a class template's static data member:
  // classArgs, and the definition's own declarations of the class's parameters bound the same.
  TemplateArgs definitionArgs(Decl* def, const TemplateArgs& classArgs);
  // The in-class declaration of an out-of-line member definition (`static` and `virtual` are
  // written there and copied onto the definition); null when there is none.
  FunctionDecl* declarationOf(FunctionDecl* def);
  void mergeDefaultArguments(FunctionDecl* f); // finishIndex: every declaration of f in its file gets all of its default arguments
  // finishIndex: an out-of-line definition `= default` (`Flow::Flow() = default;`) makes the declaration in its class defaulted
  // too (DF_Default, FunctionDecl::defaultedOutOfLine), before any walk reads it.
  void settleDefaulted(FunctionDecl* def);
  // What tells the instances of function template f, in their names, from those of another template of its name declared beside it
  // that may have the same arguments and the same types of parameters (`f(T, i32)` beside `f(i32, T)`): a hash of f's own type as it
  // is declared, its parameters by their places. 0 where there is no such other.
  uint64_t signatureMark(FunctionDecl* f);
  // The other function templates of f's name declared beside f: those whose mark f, added, taken out or given another type, may change.
  std::vector<FunctionDecl*> templatesBeside(FunctionDecl* f);
  // `ns::Class::name`, as the IR names it: what is private to a file or to other code has its audience's tag before it
  // (filePrivatePrefix, `belt.kpp@6c1f0e2a::limit`), so that two files' are two names.
  std::string qualifiedName(Decl* d);
  // The same as code writes it, without the tag: what a message or a text of the program's shows (`caller.function_name()`).
  std::string writtenName(Decl* d);
  // The name a type name declared nowhere was written with, for the placeholder class the resolver
  // gives it (a draft, ATTR_Draft) so that checking goes on; "?" for any other declaration.
  std::string draftName(const Decl* d);
  bool isExternC(FunctionDecl* f);
  // The same of a variable: C's linkage of one of its declarations in its namespace is every one's ([dcl.link] 5):
  // `extern "C" const char* names[];`, then `const char* names[] = {...};`.
  bool isExternC(VariableDecl* v);
  // The named return variable of f (NRVO, kovarex 2026-11-04): the one automatic local every
  // `return` of f names (`return v;`, nested lambdas' and local classes' returns aside), of f's
  // return class (cv aside), built in the result's place with no copy, no move and no constructor
  // needed. Null when f has none: a return of something else or of another variable, v a
  // parameter, static, thread_local, extern, volatile, a reference, a structured binding, a catch's
  // parameter, a compile-time loop's variable, absent by its `when`, declared alignas, or of another
  // type. v is declared where codegen builds it at the result: a declaration statement (an init and
  // a condition are ones) or a range-for's variable. Typed by typeOfDecl alone: a template instance's
  // typed copy needs its arguments (the overload below). why: when none, the reason, for
  // --return-copy-warnings.
  VariableDecl* namedReturnVariable(const FunctionDecl* f, std::string* why = nullptr);
  // The same over any body given the type it returns: a lambda's call operator's, whose body
  // codegen emits from the LambdaExpr (no FunctionDecl). args: the template arguments the body's
  // declarations are typed under (codegen's declType: typeOfDeclIn), given for an instance's typed
  // copy, whose variables typeOfDecl alone does not give the instance's types.
  VariableDecl* namedReturnVariable(const Stmt* body, const Ty* result, std::string* why = nullptr, const TemplateArgs* args = nullptr);
  // --return-copy-warnings: each `return x;` of a local or parameter of class type that is copied
  // or moved, not built in the result's place, with why (the program's files; not templates yet).
  std::vector<std::string> returnCopyWarnings(const std::vector<ParsedFile*>& files);
  // --implicit-uses (source.hpp): a line for each constructor and conversion operator marked `implicit` in the program's
  // files (not imported C), in their order, "PATH:LINE<TAB>constructor|conversion<TAB>NAME<TAB>uses N<TAB>asked M",
  // "<TAB>conditional" after an `implicit(cond)`; each use's place on a line of its own after it, "<TAB>at PATH:LINE".
  std::vector<std::string> implicitUses(const std::vector<ParsedFile*>& files);
  bool isTemplateContext(Decl* d);               // Inside a template (any enclosing declaration has parameters).
  // Instantiation queries, single-threaded (code generation):
  const Ty* typeOfDeclIn(Decl* d, const TemplateArgs& args);
  // Whether the instance of a class template with these arguments has its data member m, which a `when` condition decides
  // (design.md 19), or nothing where the condition is no constant there: the checker's own answer (design.md 24).
  std::optional<bool> whenMemberHolds(Decl* m, const TemplateArgs& args);
  // d's type under the arguments of the instantiation's copy whose body declares the class `in` (a
  // closure), as that copy's walk typed it, or null when `in` is in no copy: what a closure
  // capturing a parameter pack lays out, whichever function needs the closure first.
  const Ty* typeInInstanceOf(Decl* d, const Decl* in);
  const Ty* typeOfAstIn(Type* t, Decl* context, const TemplateArgs& args);
  // The type that the qualifier of a member named through an object names (`Kind` of `object.Kind::value()`, `Base` of
  // `object.Base::~Base()`), looked up in the class of the object (its type) first, then as typeOfAstIn does.
  const Ty* memberQualifierIn(NamedType* qualifier, const Ty* object, Decl* context, const TemplateArgs& args);
  // The direct bases of class type cls, whose definition is def, in order, as the checker's lookups and layouts have them: each with
  // the base that def's base clause writes which gives it (`struct Overload : Ts...`: one for each element of the pack). False
  // where they are not known.
  struct Base
  {
    const Ty* type;
    const ClassDecl::Base* written;
  };
  bool basesOf(const Ty* cls, const ClassDecl* def, std::vector<Base>& out);
  // The template parameter packs a written type names that args bind to packs, as the walk finds those a pack parameter's
  // pattern expands (packsNamedIn): `ToString<Decay<Ps>>... in` names Ps, where its declared type, a decltype its template's
  // parameters decide, names none.
  std::vector<Decl*> packsNamedIn(Node* written, const TemplateArgs& args);
  // The template argument arg written in context for parameter param under args, as an instantiation takes it: a type, or a
  // constant's value type (`&call<&Obj::weight>`: the member pointer's value, functionValue). earlier: the arguments of the
  // parameters before param and of its classes', which a constant parameter's type may name (`u16 (*F)(const Tspec*)`).
  const Ty* templateArgumentIn(Node* arg, Decl* param, Decl* context, const TemplateArgs& args, const TemplateArgs* earlier = nullptr);
  // The primary template of the class template whose partial or explicit specialization spec is (`template<> struct
  // Traits<Kind::A>`'s Traits), looked up where spec is declared, as the checker finds it; null when none is declared there.
  Decl* primaryTemplateOf(ClassDecl* spec);
  // Whether the template that spec specializes, a class, a variable or a function by an explicit or partial specialization or
  // a class's member by one or by its definition outside its specialized class, is defined for spec's arguments without spec.
  // (The converter's question for a specialization that C++ has for `long double`, which is double in kpp.)
  bool definedWithout(Decl* spec);
  // methods(T)'s descriptors of class cls, in declaration order (design.md 8.3); false when the compiler cannot list them.
  bool methodDescriptorsOf(const Ty* cls, std::vector<const Ty*>& out);
  // enumerators(E)'s descriptors of enumeration enumType, one per value (design.md 8.3); false when the compiler cannot list them.
  bool enumeratorDescriptorsOf(const Ty* enumType, std::vector<const Ty*>& out);
  // What the variable of a `for constexpr` in function, an instantiation for args, is bound to in turn; false when the
  // compiler cannot list them. held: the typed union whose alternatives the switch of a `u[]` goes over, null for a loop
  // the program writes.
  bool forConstexprElementsIn(ForConstexprStmt* loop, FunctionDecl* function, const TemplateArgs& args, const Ty* held,
                              std::vector<const Ty*>& out);
  // The value of the constant expression e (read from file, written in context: a function, the
  // variable whose initializer it is, a class) under args: the checker's compile-time evaluator,
  // with the code generator's arithmetic mode, enumeration storage and layouts (hooks). Null when
  // e is no constant.
  std::optional<ConstValue> evaluate(Expr* e, ParsedFile* file, Decl* context, const TemplateArgs& args, const ConstHooks& hooks);
  // Whether some base subobject anywhere in class cls's hierarchy is at a non-zero offset: a pointer
  // to its member functions then carries an adjustment of `this` (16 bytes, MSVC's multiple
  // inheritance model), else it is the function alone (8). Decided from the declarations as the
  // code generator lays classes out (its own vtable pointer, the polymorphic bases, then the others;
  // an empty base takes no bytes), so that sizeof agrees at compile time and at run time, and never
  // from a layout, which may hold such a pointer to the class itself.
  bool hasBaseAtOffset(const Ty* cls);
  // Whether an object of class cls starts with its subobject of class base, or is one, from the
  // declarations as hasBaseAtOffset (a layout may need the class asking): only the first base the
  // layout places counts, so a false may be a base that takes the start after an empty one.
  bool classStartsWith(const Ty* cls, const Ty* base);
  // Whether base is a base of cls, from the declarations.
  bool classDerivesFrom(const Ty* cls, const Ty* base);
  // The value init gives an object of type t when it initializes one (a global's or static
  // member's initializer: `Flags f = {A, B};`, `Array<int, 3> a = {1, 2, 3}`, `Box b = Box(1, 2);`):
  // a brace list's elements, a constructor's arguments, a conversion; no init (`constexpr P p;`):
  // t default-initialized. Context and hooks as for evaluate. Null when it is no constant (the
  // object is then initialized at run time).
  // build.kpp at compile time (design.md 12): a Project default-constructed, its configuration
  // the enumerator of that name, build(project) run, then describe(project): that String's
  // characters. Nullopt with error ("Build.kpp:12: why") when that is no constant (a call it
  // cannot run, memory left allocated, more than a million steps). With projectlib's
  // kppDescribe(project, part, parts), up to `threads` parts at once, each after a build() of its own.
  std::optional<std::string> runBuild(std::string_view configuration, std::string& error, unsigned threads = 1);
  // Why this thread's last evaluation that failed is no constant ("a call to puts, ..."), empty
  // when the interpreter cannot evaluate it yet; cleared by clearConstantReason.
  static std::string constantReason();
  static void clearConstantReason();
  // Whether the initializer of v (defined by def, of type t) is one that C++ requires to be a constant: a constexpr variable's,
  // a static const integral member's in its class, one not `inline`.
  static bool constantRequired(const VariableDecl* v, const VariableDecl* def, const Ty* t);
  // What an object no call operator of which takes these arguments is called through
  // (Impl::surrogateFunction): a conversion's pointer or reference to a function, or null.
  const Ty* surrogateFunction(const Ty* object, const std::vector<const Ty*>& args);
  // The underlying type of an enumeration type, under an instance's arguments (`enum : T`): the
  // fixed one, or one int cannot hold off Windows; null when it is int, unknown while dependent.
  const Ty* underlyingOf(const Ty* enumeration);
  // Whether a cast in parentheses (or by a type's name) to a reference names the object's own bytes, as a reinterpret_cast does
  // ([expr.cast] 4): where neither a const_cast nor a static_cast makes the reference, nor the one after the other. `(u32&)ratio`,
  // `(const Color&)number`, which no implicit conversion makes; `(const u32&)ratio` is bound to a temporary of the value converted.
  bool castNamesBytes(const Ty* reference, const Ty* given);
  // The value of an enumerator of the enumeration enumType, an instance's (`Tm<3>::value`).
  std::optional<ConstValue> evaluateEnumerator(Decl* enumerator, const Ty* enumType, const ConstHooks& hooks);
  std::optional<ConstValue> evaluateInitializer(const Ty* t, Expr* init, ParsedFile* file, Decl* context, const TemplateArgs& args,
                                                const ConstHooks& hooks);
  // The arguments that the name n, written in context (its tokens file's) under args, gives the parameters of the variable
  // template v, a member of an instance of owner (or null), as the evaluator takes them: those it writes, a pack's elements
  // each its own (`total<4, Ns...>`), a value the parser read as a type (`width<bool(flag)>`), and for the rest the defaults,
  // which may name the classes' parameters. False where one is not known.
  bool variableTemplateArgs(NameExpr* n, VariableDecl* v, const Ty* owner, ParsedFile* file, Decl* context, const TemplateArgs& args,
                            const ConstHooks& hooks, TemplateArgs& own);
  // The value of variable template definition source (the primary or the specialisation that arguments picked) for the
  // arguments of its parameters (and of the classes' around a member template), as the evaluator takes it where code names
  // it (ConstHooks::variable gave both): kept, or computed again with what it reads now.
  std::optional<ConstValue> variableTemplateValueFor(VariableDecl* source, const std::vector<std::pair<Decl*, const Ty*>>& args,
                                                     const ConstHooks& hooks);
  // The answers that measured a layout (the code generator's, by its hooks) forgotten, all of them: as it lays everything out anew. A
  // rebuild of a compile server's that gave up may have asked for one with the layouts it had kept (rebuildLLVM). (Until 2026-12-23
  // `i32 bytes = [] { auto level = made(); return measured([level] { ... }); }();`, whose measured() takes a variable template's value,
  // kept the size of the lambda that held the old type: spec kpp/server_template_that_measured_a_lambda_follows_what_it_holds.)
  void forgetMeasuredAnswers();
  // That value as the resolver keeps it, computing nothing (none: not kept, as after an edit of what computing it read).
  std::optional<ConstValue> keptVariableTemplateValue(VariableDecl* source, const std::vector<std::pair<Decl*, const Ty*>>& args);
  // A built-in trait's value for these arguments (ConstHooks::trait gave both) as the resolver keeps it, computing nothing
  // (none: not kept, as after an edit of what computing it read).
  std::optional<bool> keptTraitValue(std::string_view name, const std::vector<const Ty*>& args);
  // Re-types the body of f for one instantiation (expression types and resolved callees are
  // rewritten in place). objectType: the instantiated class for members, or null. packElement:
  // args bind a parameter pack to one of its elements (to emit a pattern of its expansion), and
  // the if constexpr branches the instance took with the whole pack stay taken.
  // path (one element of a `for constexpr`): the statements from f's body down to the loop, the loop last; only they
  // are re-typed, the loop whole, beside the declarations in them (Walker::retypePath). Null: the whole body.
  // rewrites (null: they stay): gets what the walk rewrites of the nodes, for the caller to put back (ElementRewrites).
  void retypeFor(FunctionDecl* f, const TemplateArgs& args, const Ty* objectType, bool packElement = false,
                 const std::vector<Stmt*>* path = nullptr, Rewrites* rewrites = nullptr);
  // The instantiation of f for args (objectType: the instantiated class for members, or null): a
  // copy of the nodes f owns, typed for these arguments once and kept, so that the template's own
  // nodes are never written for an instantiation (docs/design.md, "Instantiations own their typed
  // bodies"). Thread-safe; the same copy for the same arguments.
  FunctionDecl* instanceBody(FunctionDecl* f, const TemplateArgs& args, const Ty* objectType);
  // A copy of that instantiation (of f itself when args is empty) no one else has, typed for args:
  // for an emitter that re-types it in place, once per element of a pack expansion or `for
  // constexpr` (retypeFor), while other threads read the instantiation's own copy. Its lambdas keep
  // the instantiation's closure types, and its nodes the types the instantiation's walk wrote (a copy
  // holding a local class or enum, a tuple-like binding or a call's arguments arranged by type is
  // typed by a walk of its own: InstanceCopier::keepTypes). Not kept.
  // KPP_CHECK_PRIVATE_COPY: each copy that kept the types is compared with one typed by its own walk.
  FunctionDecl* privateInstance(FunctionDecl* f, const TemplateArgs& args, const Ty* objectType);
  // The one variable that a static local or a local constant is, whichever copy of its function v is declared in: v itself, or the
  // one that it was copied from in a copy that keeps the function's classes and closures (a private copy; that of a function that
  // is no template, typed for its `auto` result), by which the functions of those classes name it. Thread-safe.
  VariableDecl* sharedLocalOf(VariableDecl* v);
  // The arguments of the instance whose copy of a function's, or of a lambda's, code declares d (of the element's, for a copy that a
  // fold, an expansion or a `for constexpr` has for each): none outside such a copy. Thread-safe.
  TemplateArgs argumentsAround(const Decl* d);
  // The call operator of a generic lambda (one with template parameters, written or invented for
  // its `auto` parameters) for one set of its own arguments: its parameters and body copied and
  // typed in the environment the lambda was written in, once, and kept (body gets the copy; its
  // captures and closure are the lambda's). Returns the operator's type (parameters and result)
  // or null; fullArgs gets the enclosing instantiation's arguments plus the lambda's own, for
  // declarations in the body: for a lambda in a pack expansion's pattern as the code of that pattern has them, the packs whole
  // beside the element that the closure is made for (TemplateArgs::elementPacks). Thread-safe.
  const Ty* lambdaInstance(const Ty* lambdaTy, const TemplateArgs& own, TemplateArgs* fullArgs, LambdaExpr** body);
  // Where the code of the generic lambda of type lambdaTy is in the patterns of pack expansions. Thread-safe.
  PatternPlace patternPlace(const Ty* lambdaTy);
  // Where that of d is, a function or a variable of a class that a lambda declares. Thread-safe.
  PatternPlace patternPlace(const Decl* d);
  // The arguments that d's code there has: those given, and those of the instance that it is in, which a friend of such a class or a
  // function of an enumeration is called without. Thread-safe.
  TemplateArgs argumentsThere(const Decl* d, const TemplateArgs& given);
  // The template arguments of the generic lambda's call operator that a pointer to a function of type fn points to, once the
  // lambda is converted to one ([expr.prim.lambda.closure] 9); false where it does not convert.
  bool closureForPointer(const Ty* lambdaTy, const Ty* fn, TemplateArgs& own);
  // A copy of such an instance's body (body: lambdaInstance's) no one else has, typed for args (its
  // fullArgs): for an emitter that retypes it in place, once per element of a pack expansion or
  // `for constexpr` in it (retypeLambdaFor), while other threads read the instance's own copy. Not
  // kept. Null when the lambda's environment is not known. withBody: false for its parameters alone (their default arguments).
  LambdaExpr* privateLambdaInstance(const Ty* lambdaTy, LambdaExpr* body, const TemplateArgs& args, bool withBody = true);
  // What stands for l, a lambda of a copy that code generation has for itself, where the names in its code are looked up: written
  // where context is or in it (l's closure, or LambdaExpr::instanceFunction), with l's own body, whose `for constexpr` has the
  // body of the element that is emitted.
  FunctionDecl* contextOfCopy(LambdaExpr* l, Decl* context);
  // Where the lambda of type lambdaTy is written, one with default arguments, which are typed and emitted there whoever calls it, or
  // one whose closure no code makes (Emitter::emitUnmadeCallOperator): args gets the arguments of the template's instance, or of the
  // generic lambda's around it, that made the closure's type (one in an expansion's pattern: as lambdaInstance gives them),
  // classType the type of the class around it, or null. False when that is not known.
  bool closurePlace(const Ty* lambdaTy, TemplateArgs& args, const Ty*& classType);
  // How many of the types of a closure's call operator, slots in all, each parameter of l is, its lambda or the copy of it whose code has the
  // arguments args: one, or the elements of its pack. Empty where that is not known. Thread-safe.
  std::vector<size_t> parameterCounts(const LambdaExpr* l, size_t slots, const TemplateArgs& args);
  // Retypes such a copy for args, as retypeFor retypes a function's (packElement and rewrites alike).
  void retypeLambdaFor(const Ty* lambdaTy, LambdaExpr* body, const TemplateArgs& args, bool packElement = false, Rewrites* rewrites = nullptr);
  // A copy of init, v's initializer for args (instanceInitializer's, or v's own), no one else has, typed for args: for an
  // emitter that retypes it in place, once per element of a pack expansion or `for constexpr` in it (retypeInitializerFor),
  // while other threads read init. Its lambdas keep init's closure types. Not kept.
  Expr* privateInitializer(VariableDecl* v, Expr* init, const TemplateArgs& args);
  // Retypes such a copy for args, as retypeFor retypes a function's (packElement and rewrites alike).
  void retypeInitializerFor(VariableDecl* v, Expr* init, const TemplateArgs& args, bool packElement, Rewrites* rewrites = nullptr);
  // The same of f's default arguments: a copy of f (instanceBody's for args, or a plain function) without its body and
  // constructor initializers, typed for args, which retypeFor retypes.
  FunctionDecl* privateDefaultArguments(FunctionDecl* f, const TemplateArgs& args, const Ty* objectType);
  TemplateArgs classArgsOf(const Ty* classType); // Parameters of the class template -> arguments of the type.
  // Overload resolution by conversion ranking among candidates (members: objectType is the
  // object they are called on, classArgs its instantiation). Null if none is viable. nullConstants:
  // per argument, whether it is the literal 0 (a null pointer constant), as the checker's calls rank it.
  FunctionDecl* chooseOverload(const std::vector<FunctionDecl*>& candidates, const std::vector<const Ty*>& argTypes,
                               const TemplateArgs& classArgs, const Ty* objectType, bool* ambiguous = nullptr,
                               const std::vector<bool>* nullConstants = nullptr);
  // A closure type's call operator as a member function ([expr.prim.lambda.closure] 4): a candidate
  // of chooseOverload beside a class's own (`using Ts::operator()...;` in a class derived from
  // closures), a declaration only, in no class's members; null for any other type.
  FunctionDecl* closureCallOperator(const Ty* lambdaTy);
  // The closure type whose call operator f is (closureCallOperator), or null: a call of it calls
  // the lambda, never a function of that name.
  const Ty* closureOfCallOperator(const FunctionDecl* f);
  // The constructor of class classType (known, not dependent) a construction with these arguments
  // runs (design.md 24: one rule for codegen, the interpreter and the checker): the class's own
  // constructors and those it inherits by `using Base::Base;` (a base's copy and move constructors
  // aside, and one with an own constructor's parameters hidden by it), chosen by overload
  // resolution; null if none is viable. nullConstants as for chooseOverload. inheritedFrom, when
  // given: the base class whose constructor won, else null.
  // implicitOnly: a copy-initialization (`T x = v;`, an argument, a return), which no explicit
  // constructor (under explicit by default: none not marked implicit) makes. ambiguous, when given: whether another one
  // takes the arguments as well.
  FunctionDecl* chooseConstructor(const Ty* classType, const std::vector<const Ty*>& argTypes,
                                  const std::vector<bool>* nullConstants = nullptr, const Ty** inheritedFrom = nullptr, bool implicitOnly = false,
                                  bool* ambiguous = nullptr);
  // What makes an object of class t of one other object (design.md 24): one overload resolution among the constructors of t,
  // its implicit copy and move constructors included, and the conversion functions of the object's class.
  struct ObjectFrom
  {
    enum class By : uint8_t
    {
      Nothing,
      Ambiguous,   // two of them take the object equally well
      Constructor, // function: one of t's own, or one it inherits (in: the base that declares it)
      Object,      // the object is one of t, or of a class derived from it: copied or moved as objectCopy says
      Conversion   // function: a conversion function (in: the class that declares it; args: what it is called with)
    };
    By by = By::Nothing;
    FunctionDecl* function = nullptr;
    const Ty* in = nullptr;
    TemplateArgs args;
    // What the conversion function gives, a reference kept. An object of t by value is the one made; of any other, a reference
    // or an object of a class derived from t, it is made as conversionResultFrom says.
    const Ty* result = nullptr;
  };
  // given: the object's type, an lvalue's a reference to it. copyInit: a copy-initialization (`T x = v;`, an argument by
  // value, a return), which takes no explicit function, and for an object of another class none that converts it a second time.
  ObjectFrom objectFrom(const Ty* t, const Ty* given, bool copyInit);
  // The same of what a conversion function gave for it: after a copy-initialization any constructor of t may take it, after a
  // direct one it is t's copy or move constructor's.
  ObjectFrom conversionResultFrom(const Ty* t, const Ty* result, bool copyInit);
  // What a reference to a T is bound to for one object of a class that is neither T nor derived from it ([dcl.init.ref] 5):
  // first the lvalue that a conversion function gives, where the reference binds it; else, for a reference to const or an rvalue
  // reference, what a conversion function gives as an rvalue or a temporary: of a class T one that a converting constructor of T
  // makes, whichever takes the object better, of any other T one converted from what a conversion function gives (refersTo).
  // By::Nothing where nothing converts it. given: as objectFrom's; direct: of a cast or a direct-initialization
  // (`const T& r(s)`), which takes an explicit conversion function too that gives a T, but no explicit constructor.
  ObjectFrom referenceFrom(const Ty* reference, const Ty* given, bool direct);
  // Whether a reference of type reference is bound to the object that the conversion function chosen for it refers to, result
  // being what it returns; else to a temporary, which holds what it gives, converted to the type referred to.
  static bool refersTo(const Ty* reference, const Ty* result, TypeTable& types);
  // What keeps a reference from binding an object ([dcl.init.ref] 5): the checker asks it wherever one is bound, and code
  // generation before it takes the object's place.
  enum class BindingFault : uint8_t
  {
    None,
    Const,    // the object is const, and what the reference refers to is not
    Volatile, // the object is volatile, and what the reference refers to is not
    Value,    // no lvalue, for a reference that binds one alone: an lvalue reference that is not to const
    Lvalue,   // an lvalue of its type, for an rvalue reference
    OtherType // an object of another type, which a temporary could be made of, for a reference that binds none
  };
  // given: the object's type as an argument presents it (argumentType), a brace list's own; direct: as referenceFrom's. None too
  // where a type is not known, and where the reference would be bound to a temporary: whether one can be made is asked apart.
  BindingFault bindingFault(const Ty* reference, const Ty* given, bool direct);
  // The same of a cast to a reference type (cast: `static_cast<T&>(x)`, `(T&)x`, `Ref(x)`), which also names what no reference is
  // bound to without one: an lvalue as an object that ends, the object of a derived class around its base's part, and, any cast
  // but a static_cast, the place of a glvalue of another type ([expr.static.cast] 2 to 4, [expr.reinterpret.cast] 11,
  // [expr.const.cast] 4, [expr.dynamic.cast] 2, [expr.cast] 4).
  BindingFault castFault(const Ty* reference, const Ty* given, const Expr* cast);
  // The error of a fault: what is bound (`r`, `the result of get`), and to what.
  std::string bindingFaultText(BindingFault fault, std::string_view what, const Ty* reference, const Ty* given);
  // The same of a cast's (castFault), by what that cast names.
  std::string castFaultText(BindingFault fault, const Expr* cast, const Ty* reference, const Ty* given);
  // Whether a loop variable of type variable is a reference to an owner of a const T (`const T^&`) over elements that are owners
  // of a T (`T^`, const or not), both with the default deleter: one layout, so the variable refers to the element itself, as a
  // `const T*` reads a `T*`'s object (design.md 20).
  bool elementIsOwnerRead(const Ty* element, const Ty* variable);
  // Why a value of type given does not convert to the type to without a cast, as the error that says it: two scalars (an array and a
  // function are their pointers, a reference what it refers to) of which no standard conversion makes the one of the other ([conv]),
  // nor a function of an enumeration's own (enumConversion, enumWithConstructors). Empty where it converts, where one is a class, and
  // where a type is not known. direct: `T x(v)`, `T x{v}`, a member's `x(v)`, `new T(v)`, where a bool is made of nullptr
  // ([conv.bool]) and of an explicit bool (design.md 33).
  std::string castNeeded(const Ty* given, const Ty* to, bool direct);
  // Why the built-in operator op does not take a left and a right operand of these types (right null: the unary one's operand), one of
  // them an enumeration, as the error that says it. An enum class has no arithmetic and compares with its own type only
  // ([expr.arith.conv], [expr.rel], [expr.eq]); an explicit type (design.md 33) has it with its own type, and is shifted by an integer,
  // but an explicit bool has none; !, && and || take what a condition takes (castNeeded). Empty where it takes them, where neither is
  // an enumeration, for an operator that converts no operand, and where a type is not known. An operator function that takes them is
  // chosen before.
  std::string enumOperatorRefused(uint32_t op, const Ty* left, const Ty* right);
  // The type that the conversion function marked implicit of an explicit type's own gives (`class SurfaceIndex : explicit u32 {
  // implicit operator u32() const; }`), as which it compares with another type; null where it has none, or several.
  const Ty* implicitConversionOfExplicitType(const Ty* t);
  // The conversion function of a kpp enum's or an explicit type's own that gives exactly the type to: one marked implicit, in a
  // direct initialization and a condition any; else null.
  FunctionDecl* enumConversion(const Ty* from, const Ty* to, bool direct);
  // What the parameter of the implicit copy or move assignment of class t is bound to for one object of a class that is
  // neither t nor derived from it (`text = wrapper;`): referenceFrom's answer for the operator that takes it, whose parameter's
  // type is reference. Ambiguous where each takes it, by two conversions. given: as objectFrom's.
  ObjectFrom assignedFrom(const Ty* t, const Ty* given, const Ty*& reference);
  // [over.match.list] 1.1: the InitializerList constructor of class classType that a list-initialization by brace list `list`
  // (braceListType's) runs, the one rule for codegen, the interpreter and the checker. The candidates are the class's
  // InitializerList constructors ([dcl.init.list] 2: the first parameter an InitializerList<E> or a reference to one, each
  // other one defaulted or a pack of the class template's that this instance leaves empty), its own and those it inherits by
  // `using Base::Base;` (one an own constructor's parameters hide aside), a constructor template among them with its E
  // deduced from every element alike; overload resolution chooses among them as for one argument, the list, each ranked by
  // the worst conversion of an element to its E ([over.ics.list] 5), a template losing a tie. Null if none takes the list,
  // whose elements then choose among all the constructors (1.2). inheritedFrom: as chooseConstructor's; ambiguous, when given:
  // whether two took it as well (null then); element, when given: the chosen one's E, as the elements deduce a template's.
  FunctionDecl* chooseListConstructor(const Ty* classType, const Ty* list, const Ty** inheritedFrom = nullptr, bool* ambiguous = nullptr,
                                      const Ty** element = nullptr);
  // The base of class classType that a using-declaration of it names and that brings it the constructors of declaring
  // (chooseConstructor's inheritedFrom): that one (`using Base::Base;`, through an alias `using BaseType::TFutureBase;`), or a
  // base inheriting them from it in turn (`using D::D;` for a constructor D inherits from B); null if none.
  const Ty* inheritingBase(const Ty* classType, const Ty* declaring);
  // Adds every base whose constructors a using-declaration of class classType names; false where one is no known class.
  bool inheritedConstructorBases(const Ty* classType, std::vector<const Ty*>& out);
  // A kpp enum that declares constructors (kovarex, 2026-11-11: `Direction() { this = None; }`): its definition; null for
  // any other type, and for an enum declaring none. Its values are made by them as a class's objects are: one without an
  // initializer (a local, a member, an element, `E()`, `E{}`) by its default constructor; `E(x)` of one number or
  // enumeration value stays the conversion. chooseConstructor chooses among them.
  EnumDecl* enumWithConstructors(const Ty* t);
  // Whether t is the closure type of a lambda with captures, which has no default constructor ([expr.prim.lambda.closure] 13).
  bool closureHasCaptures(const Ty* t);
  // Which conversion operator of class `from` (own or a base's, the class first, then each base
  // level) a conversion runs (design.md 24: one rule for codegen, the interpreter and the checker), or
  // null. ToType: to `to` (implicit, or an explicit cast with explicitCast): the operator to `to`
  // itself first, else one to a class derived from `to`, else, for a scalar `to`, one to any scalar;
  // an explicit operator only for a bool or, in an explicit cast, to `to` itself. A
  // template `operator T()` takes T = to when its constraints hold. ToPointer (`delete object`), ToIntegral (a switch):
  // contextual conversions ([conv] 5), to is null: a non-explicit one to the one pointer type, or the one enumeration, integer, char
  // or bool, that the class converts to. foundIn: the class declaring it; opArgs: what it is called with.
  // ToValue: as ToType, no conversion function giving an lvalue reference (an rvalue reference to a
  // scalar bound to what a class object converts to: `int&& r(object);` never takes `operator int&()`).
  // ToLvalue: as ToType, only those giving a non-const lvalue reference (a non-const `int&` bound to what
  // it converts to: `operator int&()`, never `operator int()` beside it, [over.match.ref] 1.1).
  // ToConstLvalue: as ToLvalue, and those giving a const lvalue reference (what a `const T&` binds itself).
  // ToObject: only those that give an object of class `to` itself, no reference and no object of a class derived from it
  // (what a direct-initialization of one weighs beside its constructors: objectFrom).
  // Named: only those declared to give exactly `to`, a reference too, as `object.operator T()` names one, and a template's
  // function that does.
  // contextualBool: an explicit operator bool converts to bool (a condition, a direct-initialization);
  // false for a copy-initialization, which takes only implicit ones (C++ [class.conv.fct] 2).
  enum class ConversionKind : uint8_t { ToType, ToPointer, ToIntegral, ToValue, ToLvalue, ToConstLvalue, ToObject, Named };
  // ambiguous, when given: two of them were equally good, or the context's type is not one (null returned).
  FunctionDecl* chooseConversion(const Ty* from, const Ty* to, ConversionKind kind, bool explicitCast = false, const Ty** foundIn = nullptr,
                                 TemplateArgs* opArgs = nullptr, bool contextualBool = true, bool* ambiguous = nullptr);
  // The free function `operator<punctuator>(lhs[, rhs])` that context's code finds (the operands' namespaces' and those its own
  // scopes have), chosen by overload ranking; null if none. at: the token where the operator stands, in a body whose blocks
  // may bring operators in (Emitter::usingsAround); UINT32_MAX: none of them does.
  FunctionDecl* findFreeOperator(uint32_t punctuator, const Ty* lhs, const Ty* rhs, Decl* context, uint32_t at = UINT32_MAX);
  // Whether a value of type from (an lvalue as a reference to its type) converts implicitly to to.
  bool converts(const Ty* from, const Ty* to);
  // The composite pointer type of two pointers ([expr.type] 3), which a comparison and a conditional of them have; null for none.
  const Ty* compositePointer(const Ty* a, const Ty* b);
  // Whether class t is an aggregate as C++ has it ([dcl.init.aggr] 1): no constructors (inherited ones included), no private
  // or protected data member or base, no virtual base or function. Not known (no definition): nullopt.
  std::optional<bool> aggregateClass(const Ty* t);
  // The same for a free function by name (the library's `__kppCallValue`).
  FunctionDecl* findFreeFunction(std::string_view name, const std::vector<const Ty*>& argTypes, Decl* context);
  // The free function `begin(range)` or `end(range)` (name) that a range-for of context's code calls over a class without
  // both as members, as the walk chooses it (Impl::rangeFunction); null if none, or if two take the range equally well.
  FunctionDecl* rangeFunction(std::string_view name, const Ty* range, Decl* context);
  // What the compiler names in the standard library, std (design.md 16).
  FunctionDecl* libraryFunction(std::string_view name);
  bool isLibraryClass(const Ty* t, std::string_view name);
  // Whether struct t has the implicit operator== of a struct that declares none (design.md 31): no pointer or
  // reference among its bases and members, each comparing by an ==.
  bool hasImplicitEquality(const Ty* t);
  // What compares two parts of type t (an array's elements) of class of, bases or members, in its defaulted == or <=>, or the
  // values of its alternatives where it is a typed union (design.md 8.5): the call of op, ==, <=> or <, on two const lvalues
  // ([class.compare.default] 1), or on two others where changeable (mutable members, or a comparison that takes its objects by
  // value). The checker, the constants and code generation all ask this.
  struct PartComparison
  {
    enum class By
    {
      BuiltIn,      // the built-in operator of a scalar
      Function,     // an operator function
      Alternatives, // the values of a typed union's alternatives
      Parts,        // the parts of a struct with its implicit == (design.md 31)
      Separately,   // == and then <: there is no <=> ([class.spaceship] 4)
      Converted,    // the built-in operator on what t converts to
      Ambiguous,    // two operator functions, neither better than the other
      Nothing,
    } by = By::BuiltIn;
    const Ty* type = nullptr;         // t or its element, without cv-qualifiers
    const Ty* operand = nullptr;      // what the operator is given two of: a reference to it, to a const one unless changeable
    FunctionDecl* function = nullptr; // (Function)
    const Ty* in = nullptr;           // the class whose member or hidden friend function is, t or a base of it
    bool member = false;
    bool implied = false; // the == that function, a defaulted <=>, implies
    const Ty* converted = nullptr; // (Converted)
  };
  PartComparison partComparison(uint32_t op, const Ty* t, ClassDecl* of, bool changeable = false);
  // Whether the defaulted comparison f of class in takes its objects by value: it compares two copies, no const objects.
  bool comparesCopies(FunctionDecl* f, const Ty* in);
  // Whether two parts that only == and < order may be unordered in the defaulted <=> f of class in, `a < b` and `b < a` both false:
  // where it gives a std::partial_ordering. Null: the order of a typed union's values, which may be.
  bool ordersPartially(FunctionDecl* f, const Ty* in);
  // The class a friend function defined in a class (a hidden friend) was found through for these
  // argument types (an instance of a class template: its arguments are the function's); null for
  // any other function, or when two instances of its class are among the arguments.
  const Ty* hiddenFriendClass(FunctionDecl* f, const std::vector<const Ty*>& argTypes);
  // The class that declares member function f, which the checker chose for an operator of an object of class t: t or one of its
  // bases. Of two instances of one class template among them (`struct Both : Base<i32>, Base<i64>` with a using-declaration of
  // each one's operator==) the one whose function the arguments' types and the object choose, as the walk ranked them. Null
  // where t has none, or they choose neither.
  const Ty* memberInstance(const Ty* t, FunctionDecl* f, const std::vector<const Ty*>& argTypes, const Ty* object);
  // The class whose member its name in class t is: t or one of its bases. Of two instances of one class template among them the
  // one that a using-declaration names (`using Base<i64>::value;`), else the first; of a function that they name in both the one where
  // its type is type, none without one.
  const Ty* memberInstance(const Ty* t, const Decl* member, const Ty* type = nullptr);
  // The usual deallocation function that a delete of an object of class t calls ([expr.delete] 10): of its class's own operator
  // delete, or the bases' that its lookup finds, a using-declaration's among them. overAligned: whether t is aligned to more than
  // new gives by itself, so that the forms with a std::align_val_t go first.
  struct Deallocation
  {
    FunctionDecl* function = nullptr; // (null: the lookup finds none, or none of the usual form)
    const Ty* in = nullptr;           // the class that declares it
    bool sized = false;               // it takes the block's size
    bool aligned = false;             // it takes the block's alignment
    bool declared = false;            // the lookup finds an operator delete
    bool ambiguous = false;           // two classes' that take the same: function is one of them
  };
  Deallocation usualDeallocation(const Ty* t, bool overAligned);
  // The member function of the name that named, a using-declaration in class t, brings in which an operator of an object of t
  // runs, those that t declares itself among the candidates, and in in the class that declares it (a closure's call operator:
  // the closure). templates: whether function templates are candidates.
  FunctionDecl* chooseMember(const Ty* t, const UsingNameDecl* named, const std::vector<const Ty*>& argTypes, const Ty* object, bool templates,
                             const Ty*& in);
  // What a class operand converts to for a built-in operator when no operator function takes it
  // (`area < smallBlueprintAreaSize` with a Const<float>): the result type of its one non-explicit
  // conversion operator to a non-class type, its own or inherited; null when it has none or
  // several, or an operator template too. The resolver types such operators by this.
  const Ty* scalarConversionOf(const Ty* classType);
  // The pointer that `*object` of a class with no operator* goes through: what the class's one conversion function to no
  // class gives, else as a built-in subscript of the object has it (subscriptPointerOf, of an object as it takes it).
  const Ty* dereferencedPointerOf(const Ty* object);
  // Whether the implicit object parameter of f, a member function, binds object, an lvalue as T&, an rvalue as T&&, one whose
  // value category is not known as T ([over.match.funcs] 4, 5). A static member takes any.
  bool takesObject(const FunctionDecl* f, const Ty* object) const;
  // What a class object a built-in subscript takes converts to (`scoped[i]` of a class with no operator[], Recast's
  // rcScopedDelete): the pointer to an object its one implicit conversion operator gives, chosen for the object as
  // C++ chooses among the candidates `T& operator[](T*, std::ptrdiff_t)` ([over.match.oper] 3.3, [over.built] 14).
  // object: an lvalue as T&, an rvalue as T&& (chooseConversion). Null when it converts to none (an operator template
  // names none); null and ambiguousOut when two operators give two such candidates neither better than the other.
  const Ty* subscriptPointerOf(const Ty* object, bool* ambiguousOut = nullptr);
  // The built-in operator `l op r` (r null: `op l`) takes when a class operand converts to several
  // scalar types (scalarConversionOf none), as C++ chooses it among the built-in candidates
  // ([over.built] 13-14, 24: every pair of promoted arithmetic types, of promoted integral ones for
  // % & | ^ << >>; 15: an enumeration's comparisons): each class operand converted to the
  // candidate's parameter by chooseConversion, the best candidate by the conversion sequences
  // ([over.match.best], [over.ics.rank]). l, r: a
  // class object as T& for an lvalue, T&& for an rvalue (chooseConversion), a scalar as it is. lc,
  // rc: the parameter types of the candidate chosen, which each operand converts to. A comparison of
  // a class with a pointer, an array or (== and !=) nullptr ranks those of pointer types instead,
  // `bool operator==(T*, T*)`, which alone take a pointer ([over.built] 16, 19): the class converted
  // by its operators to pointers, beside an `operator bool()` too. A compound assignment (`l += r`) to
  // no class: l as it is, r as the best R of `L& operator+=(L&, R)`. False when no candidate takes them,
  // when two are equally good (ambiguousOut), and where a class converts by an operator template, whose candidates are not here.
  bool builtinOperands(uint32_t op, const Ty* l, const Ty* r, const Ty** lc, const Ty** rc, bool* ambiguousOut = nullptr);
  // What the explicit instantiations of file (ExplicitInstantiationDecl) instantiate, in order: an instance of a class
  // template, or a class nested in one (`template struct Registry<i32>;`), or one static data member of it alone (member:
  // `template i32 Registry<i32>::loaded;`). One that names no such thing is left out (its walk's error), and one of an
  // instance that an explicit specialization is written for (specialized), which has no effect ([temp.explicit] 14).
  struct ExplicitInstantiation
  {
    ExplicitInstantiationDecl* decl;
    const Ty* cls;
    VariableDecl* member = nullptr;
    bool specialized = false;
  };
  std::vector<ExplicitInstantiation> explicitInstantiationsOf(const ParsedFile& file);
  // The definition of the class that member m of class template (or of a class nested in one) cls declares, which an
  // instance's explicit instantiation instantiates with it ([temp.explicit] 12): null where m is no class, a member
  // template or a closure, or is only declared. In cls or outside it (`template <typename T> struct Registry<T>::Inner {...}`).
  ClassDecl* nestedClassOf(const ClassDecl* cls, Decl* m);
  // The static data members that the program specializes for one instance of a class template each, a global of its own
  // (`template <> i32 Registry<i64>::loaded = first();`): the class's declaration of the member and the instance, in the
  // order the specializations are written.
  std::vector<std::pair<VariableDecl*, const Ty*>> specializedStaticMembers();
  // A conversion's C++ (kpp --convert): each integer division that C++ converts to a floating type implicitly
  // (`float s = a / b;`, its quotient truncated first), which kpp refuses ("an integer division converted to float"),
  // noted by the walks, so that the converter writes the conversion C++ makes (`float(a / b)`). Before the resolve.
  void noteConvertedDivisions();
  // Those of file, by their `/` tokens in order, each with the floating type it converts to as C++ spells it (`float`,
  // `double`): none where two walks of it named two types.
  std::vector<std::pair<Expr*, std::string>> convertedDivisionsOf(const ParsedFile& file);
  // The user's free operator for `lhs op rhs` with an enumeration operand (`Flags operator|(Flags,
  // Flags)`), which wins over the built-in one; null when the built-in applies. The resolver types
  // the expression by the same rule.
  FunctionDecl* enumOperator(uint32_t punctuator, const Ty* lhs, const Ty* rhs, Decl* context, uint32_t at = UINT32_MAX);
  // Whether free operator f takes `lhs op rhs` strictly better than member operator member, which
  // C++ ranks together with the free ones ([over.match.oper]) and the resolver too: no worse for
  // either operand, better for one, where a member that lhs's class inherits converts it to the base ([over.match.funcs]
  // 4). rhs null: a unary operator. freeArgs: f's class's arguments (a hidden friend's); memberArgs: those of the class
  // member was found in.
  bool freeOperatorBeatsMember(FunctionDecl* f, const TemplateArgs& freeArgs, FunctionDecl* member, const TemplateArgs& memberArgs, const Ty* lhs,
                               const Ty* rhs);
  // Whether the implicit copy or move assignment of class lhs beats member, the operator= of lhs's class codegen found for
  // rhs (memberArgs: the class's arguments), as the checker decides it: Impl::implicitAssignmentBeats.
  bool implicitAssignmentBeats(FunctionDecl* member, const TemplateArgs& memberArgs, const Ty* lhs, const Ty* rhs);
  // Adds to args what f's own template parameters deduce to from the argument types (for a
  // constructor template chosen by code generation; args holds the class's arguments).
  void deduceArgs(FunctionDecl* f, const std::vector<const Ty*>& argTypes, TemplateArgs& args);
  // Adds to bound, which holds its class's, what name, written in context under args, gives f's own template parameters (`&Smoke::position<Ps...>`):
  // each its own argument, an expansion's elements one after another, a pack all from its position on. false where one is not known or
  // is none for its parameter.
  bool bindWrittenIn(FunctionDecl* f, NameExpr* name, Decl* context, const TemplateArgs& args, TemplateArgs& bound);
  // Those with which f's type is t (the instance that a function pointer of t takes), explicit ones and its class's in args already.
  // false where none make them one type.
  bool deduceArgsFromType(FunctionDecl* f, const Ty* t, TemplateArgs& args);
  // Whether f's requires clause holds for args (true when it has none): for a template the code
  // generator picks itself (a conversion operator template for the type converted to).
  bool constraintsHold(FunctionDecl* f, const TemplateArgs& args);
  // The value of a builtin boolean type trait (`isArray<T>`, `isSame<A, B>`...) written as a
  // name with template arguments, under the instantiation args; nullopt if it is not one or
  // its arguments are still dependent.
  std::optional<bool> typeTraitValue(NameExpr* e, Decl* context, const TemplateArgs& args);
private:
  struct Impl;
  const Ty* inTypeContextOf(Node* t, Decl* param, bool asArgument, Decl* context, const TemplateArgs& args, bool inClass = true,
                            const TemplateArgs* earlier = nullptr, const Ty* destroyed = nullptr);
  // use(the names and arguments in scope where t is written, an Impl::TypeContext).
  template<typename Use>
  auto withTypeContextOf(Node* t, Decl* context, const TemplateArgs& args, bool inClass, Use&& use);
  // aliasNameOf's table, made again after the index changed or an alias's declared type was forgotten (under
  // Impl::aliasNamesMutex).
  void makeAliasNames();
  // Types `nodes` (f itself, or an instantiation's copy of f's nodes, which copier made) for one instantiation of f;
  // returns what the body's returns deduced (an `auto` function's return type), or null. result: where the walk says it, from the
  // first `return` on, for the calls that the rest of the code makes of the same instance.
  // retypingElements: a type pack bound to one element (retypeFor), whose static_asserts are not
  // checked again; keepBranches: retypeFor's packElement; checked: the errors that only the checker finds are kept with the
  // instance too, said where code generation emits it (copyUsed).
  const Ty* typeFunctionFor(FunctionDecl* f, FunctionDecl* nodes, const TemplateArgs& args, const Ty* objectType, const InstanceCopier* copier,
                            bool retypingElements = false, bool keepBranches = false, const std::vector<Stmt*>* path = nullptr, bool checked = false,
                            Rewrites* rewrites = nullptr, const Ty** result = nullptr);
  // The same of v's initializer: types init, a copy of it, for one instantiation of v (retypingElements, keepBranches alike).
  // copier: what made the copy; null for one that is typed again.
  void typeInitializerFor(VariableDecl* v, Expr* init, const TemplateArgs& args, const InstanceCopier* copier, bool keepBranches = false,
                          Rewrites* rewrites = nullptr);
  // The free function named symbol that context's code finds for these argument types (findFreeOperator, findFreeFunction;
  // Impl::freeCandidates and the hidden friends).
  FunctionDecl* findFree(uint32_t symbol, const std::vector<const Ty*>& argTypes, Decl* context, uint32_t at = UINT32_MAX);
public:
  // Resolves `count` files with resolveOne(i) on `threads` workers, which take the class instances'
  // member bodies as tasks when they run out of files (queued by the files' walks instead of
  // checked by the asking walk; a task may queue more), until nothing is left.
  void resolveAll(size_t count, unsigned threads, const std::function<void(size_t)>& resolveOne);
  // From here on a walk queues the checks of the instances that it asks for and needs no result of, while `threads` threads are at
  // work, each of which calls typeQueuedInstances once it has no more of its own; 0: no longer, each walk makes the checks itself.
  // The files' walks do so (resolveAll), and code generation's levels: a function that no walk asked for, as no call names it (a
  // destructor, a conversion, what a defaulted operator calls), is typed where its code is emitted, and so was each function that it
  // called and no walk had asked for, one after the other. Until 2026-12-29 three threads typed such functions for 2 s of a build of
  // Blender in kpp from scratch, while 29 waited.
  void queueInstances(unsigned threads);
  // Makes the queued checks until none is left and no thread may queue one more: true. With more than `most` waiting for a thread it
  // is false: enough of them to have others help (queueInstances, with their number).
  bool typeQueuedInstances(size_t most = SIZE_MAX);
  // The places in a file each instance walk's own statistics name ("first at"), to move with its tokens.
  void forEachInstanceStatsPlace(const ParsedFile* file, const std::function<void(uint32_t& token)>& visit);
  // The token a compile server's edit gives such a place in a body it replaced (no token of the new text is it): an
  // instance of the body's template is checked again and its statistics with it, so none is left after that unless
  // some walk not checked again named it (instanceStatsPlaceLost; the build is then one from scratch).
  static constexpr uint32_t lostStatsPlace = UINT32_MAX - 1;
  bool instanceStatsPlaceLost(const ResolveStats& total);
  // The places of the checker's errors and warnings in a file (each one's token), to move with its tokens: those of units no
  // walk or check of the build reports again (an instance kept with its error) say where they are now. One in a body the edit
  // replaced is lostStatsPlace: its unit is walked or checked again, and reports it anew, so none is left after that unless a
  // unit not done again reported it (checkerPlaceLost; the build is then one from scratch).
  void moveCheckerPlaces(const ParsedFile* file, const std::function<void(uint32_t& token)>& visit);
  bool checkerPlaceLost();
  // The places in a file that kept errors' and warnings' messages name, whatever file they are in (`its constraints are not
  // satisfied (sized.kpp:3)`, sourceLocation's marks of a compile server), to move with its tokens: place(line, column)
  // gives a place's line and column now (column 0: the mark has none), false when it has no place now. A message with such
  // a place is lost as one in a replaced body is (checkerPlaceLost), unless its unit reports it anew.
  void moveMessagePlaces(const std::string& path, const std::function<bool(size_t& line, size_t& column)>& place);
  // The instances' own copies of a file's nodes (bodies, initializers, generic lambdas' operators),
  // with the declaration each was copied from: they index the file's tokens too.
  void forEachInstanceCopy(const ParsedFile& file, const std::function<void(Node* copy, const Decl* source)>& visit);
  // The same for every file at once, with the file each copy's tokens index (`kpp --lsp`'s rename).
  void forEachInstanceCopy(const std::function<void(Node* copy, const Decl* source, const ParsedFile& file)>& visit);
  // The lambdas in a file's aliases, types and signatures that were typed on a copy of their own, each with the closure of the one
  // written there: one that stays does not want is forgotten.
  void forEachSignatureLambda(const ParsedFile& file, const std::function<bool(struct LambdaExpr* copy, const Decl* written)>& stays);
  // The instances' own copies of functions and of generic lambdas' bodies, each with what it is an instance of: its template's
  // arguments and its class's (args), and the class instance it is a member of (thisType, null for none). `kpp query`'s calls
  // of one instance.
  struct FunctionInstance
  {
    FunctionDecl* body = nullptr;
    LambdaExpr* lambda = nullptr; // a generic lambda's call operator's (body is null then)
    const Decl* source = nullptr;
    const Ty* thisType = nullptr;
    TemplateArgs args;
  };
  void forEachFunctionInstance(const std::function<void(const FunctionInstance& instance)>& visit);
  // The names in a file's lists of functions and classes as audiences (design.md 15, `private(Inserter::update, Belt)`), each
  // with its first token and the declarations it names, every overload's of a function: `kpp --lsp`'s references of them.
  void forEachListedName(const ParsedFile& file, const std::function<void(const QualifiedName& name, uint32_t token, const std::vector<Decl*>& named)>& visit) const;
  // The function instances' bodies, each with where the program's own code asked for it in the end
  // (through the instances that asked for one another: InstanceRecord::rootFile; null rootFile for
  // none): `kpp --lsp`'s references of a constructor an instance runs.
  void forEachInstanceRoot(const std::function<void(Node* copy, const ParsedFile& file, const ParsedFile* rootFile, uint32_t rootToken)>& visit);
private:
  Impl* impl;
};
