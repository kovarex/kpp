#pragma once
// A copy of the nodes a function owns (its parameters, body, constructor initializers, default
// arguments, and the type and declaration nodes inside them) for one instantiation of it: the copy
// is typed in place and kept as that instantiation's body, while the template's own nodes stay as
// the parser and the generic pass left them. See docs/design.md, "Instantiations own their typed
// bodies".
#include "Ast/Ast.hpp"
#include <unordered_map>
#include <vector>

class InstanceCopier
{
public:
  explicit InstanceCopier(Arena& arena) : arena(arena) {}

  // The function with its own parts copied: parameters, body, constructor initializers, the
  // requires clause and conditions. What it refers to outside itself (its class, the names it
  // calls, its template parameters) stays shared. The copy's parent is the original's. Null for a
  // copy that keeps the types where the nodes hold what their walk made of its own (keepTypes): it is
  // given up before its references are fixed, which would point the closures kept at it.
  FunctionDecl* function(const FunctionDecl* f);
  // The same without its body and constructor initializers: its default arguments, to be typed again on their own.
  FunctionDecl* declaration(const FunctionDecl* f)
  {
    bodiless = f;
    return function(f);
  }

  // One expression on its own (a default member initializer, a static member's initializer), the
  // references inside it to its own declarations (a lambda's parameters) pointed at the copies.
  Expr* expression(const Expr* e)
  {
    copyingAlone();
    Expr* copy = expr(e);
    fixReferences(copy);
    return copy;
  }

  // One statement on its own (a `for constexpr` body for one of its elements), the references inside it to its own
  // declarations pointed at the copies.
  Stmt* statement(const Stmt* s)
  {
    Stmt* copy = stmt(s);
    fixReferences(copy);
    return copy;
  }

  // One type on its own (a requires-expression's type requirement, probed on its copy).
  Type* typeAlone(const Type* t)
  {
    copyingAlone();
    Type* copy = type(t);
    fixReferences(copy);
    return copy;
  }

  // A generic lambda's parameters, return type and body for one instantiation of its call
  // operator. The captures and the closure stay the lambda's own, so that the copy's body names
  // the variables the closure was laid out with.
  LambdaExpr* lambdaInstance(const LambdaExpr* l);

  // The copy of a declaration copied so far (a parameter, a local), or the original when it was not
  // part of the copy.
  Decl* copyOf(Decl* d) const
  {
    auto it = decls.find(d);
    return it == decls.end() ? d : it->second;
  }

  // The classes and enumerations that the copied part declares: each copy's original.
  std::unordered_map<const Decl*, Decl*> originalTypes() const
  {
    std::unordered_map<const Decl*, Decl*> originals;
    for (const auto& [original, copy] : decls)
      if (original->kind == NodeKind::ClassDecl || original->kind == NodeKind::EnumDecl)
        originals.emplace(copy, original);
    return originals;
  }
  // Each copied declaration's original.
  std::unordered_map<const Decl*, Decl*> originalDecls() const
  {
    std::unordered_map<const Decl*, Decl*> originals;
    for (const auto& [original, copy] : decls)
      originals.emplace(copy, original);
    return originals;
  }

  size_t nodesCopied() const { return nodes; }
private:
  template<typename T>
  T* raw(const T* n);
  Node* node(const Node* n);
  Type* type(const Type* t);
  Expr* expr(const Expr* e);
  Stmt* stmt(const Stmt* s);
  Decl* decl(const Decl* d);
  QualifiedName name(const QualifiedName& q);
  QualifiedName usedName(const QualifiedName& q);
  template<typename T, typename F>
  Span<T> span(Span<T> s, F&& each);
  Span<Expr*> exprs(Span<Expr*> s);
  Span<Decl*> declList(Span<Decl*> s);
  void fix(Decl*& d) const;
  void fixReferences(Node* n);
  void rehomeKeptClosure(Decl* closure);
  void copyBodyFunction(LambdaExpr* c);
  void makeBodyFunction(const LambdaExpr* l, LambdaExpr* c);
  static bool declaredIn(const Decl* d, const Decl* body);
  Decl* bodyAround(const Decl* d) const;
  // The functions of the bodies copied (LambdaExpr::bodyFunction) that every declaration in them gets as its parent: a generic
  // lambda's instance's (lambdaInstance), those of the lambdas in an expression copied on its own (makeBodyFunction).
  std::vector<Decl*> bodies;
  bool alone = false;      // copying an expression or a type on its own
  int lambdaBodies = 0;    // the bodies of lambdas around what is copied
  size_t typesCopied = 0;  // classes (closures too) and enumerations
  void copyingAlone()
  {
    alone = true;
    bodies.clear();
  }
public:
  // The copy's lambdas keep the closures (and generic lambdas their template parameters) of the
  // nodes copied: a private copy of an instantiation made for re-typing it in place, or the copy
  // of a function that is no template typed for its `auto` return; its lambdas are the same types
  // as the nodes copied.
  bool keepClosures = false;
  // The copy keeps what the walk that typed the nodes copied wrote into them (each expression's type and a declaration's,
  // the calls' template arguments and the instance whose function a call chose, the operators and range functions chosen,
  // `if constexpr` and `when` decided), so that it is typed without a walk of its own: a private copy of an instantiation's
  // typed body (GlobalScope::privateInstance). Not the type of a declaration in a `for constexpr` body, which each element's
  // walk gives it. It cannot where the nodes hold what that walk made of its own: a local class or enum (the copy's is a
  // type of its own), a tuple-like binding's hidden variables, a call's arguments arranged by type (DefaultArgumentExpr,
  // PackElementExpr), which only the copy's own walk makes again (function gives such a copy up).
  bool keepTypes = false;
  // Every block the copy allocated, in order (node: a node, else a span's elements; inElementBody: in a `for constexpr`
  // body), for KPP_CHECK_PRIVATE_COPY: two copies of the same nodes allocate theirs in the same order.
  struct Block
  {
    const void* at;
    size_t size;
    bool node;
    bool inElementBody;
  };
  std::vector<Block>* blocks = nullptr;
  // A copy that constants run beside the nodes copied (GlobalScope::Impl::constantsBody, with keepClosures): what other code
  // reaches of the declarations inside, the classes, the enumerations and the static variables, is what the nodes copied
  // have, and nothing of it is written; a `for constexpr` has a copy of each body it has.
  bool forConstants = false;
  static bool sharedByConstants(const Decl* d)
  {
    if (!d)
      return false;
    if (d->kind == NodeKind::VariableDecl)
      return (d->flags & (DF_Static | DF_ThreadLocal | DF_Extern)) && !(d->flags & DF_Typedef);
    return d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::FunctionDecl;
  }
private:
  bool ownTypesMade = false;
  int elementBodyDepth = 0; // copying a `for constexpr` body
  Arena& arena;
  std::unordered_map<Decl*, Decl*> decls; // declaration inside the copied part -> its copy
  // The functions and classes copied, by their kind and token, for rehomeKeptClosure (made when it is first needed; null
  // where two share a key).
  std::unordered_map<uint64_t, Decl*> copiedAt;
  bool copiedAtMade = false;
  std::vector<const Decl*> lambdaFunctions; // LambdaExpr::ownFunction of the nodes copied, where their closures are kept
  std::unordered_map<const ParenExpr*, ParenExpr*> holders; // ParenExpr::holds -> its copy, for the copied HeldExprs
  const Decl* root = nullptr;             // the function being copied
  const Decl* bodiless = nullptr;         // it too, where its body is left out (declaration)
  size_t nodes = 0;
};
