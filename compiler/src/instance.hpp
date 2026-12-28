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
  // copy that keeps the types where the nodes hold what their walk made of its own (keepTypes).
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

  // A class or an enumeration that a function's or a lambda's body declares, with what it declares.
  Decl* localType(const Decl* d)
  {
    Decl* copy = decl(d);
    fixReferences(copy);
    return copy;
  }

  // One type on its own (a requires-expression's type requirement, probed on its copy).
  Type* typeAlone(const Type* t)
  {
    Type* copy = type(t);
    fixReferences(copy);
    return copy;
  }

  // A generic lambda's parameters, return type and body for one instantiation of its call
  // operator. The captures and the closure stay the lambda's own, so that the copy's body names
  // the variables the closure was laid out with.
  LambdaExpr* lambdaInstance(const LambdaExpr* l);
  // A lambda in the pattern of an expansion or a fold for one of its elements: its parameters, return type and body, and its
  // captures, whose variables have that element's types. The closure stays, whose types tell the elements apart.
  LambdaExpr* elementLambda(const LambdaExpr* l);

  // The copy of a declaration copied so far (a parameter, a local), or the original when it was not
  // part of the copy.
  Decl* copyOf(Decl* d) const
  {
    auto it = decls.find(d);
    return it == decls.end() ? d : it->second;
  }

  // What was copied is a pattern (a generic lambda, the body of a `for constexpr`), and the copy is that of one of its instances or
  // elements, which leaves nothing of it unbound: its classes and enumerations depend on that pattern no more (ClassDecl::patterns).
  void leavePattern() const
  {
    forEachCopied([](Decl* d)
    {
      if (d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->patterns > 0)
        --static_cast<ClassDecl*>(d)->patterns;
      else if (d->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(d)->patterns > 0)
        --static_cast<EnumDecl*>(d)->patterns;
    });
  }

  // Each declaration copied, by its copy.
  template<typename Use>
  void forEachCopied(const Use& use) const
  {
    for (const auto& [original, copy] : decls)
      if (copy != original)
        use(copy);
  }

  size_t nodesCopied() const { return nodes; }
  // The copies made of lambdas written outside any function (LambdaExpr::ownFunction), and whether what was copied declares a class,
  // an enumeration or a `for constexpr`'s variable (in a function's or a lambda's body): what the index has to do for a copy
  // (GlobalScope::Impl::indexCopy, indexLambdaCopy).
  std::vector<LambdaExpr*> outsideLambdas;
  bool declaresTypes = false;
  // Whether it declares a local constant and holds a lambda, which may read it by its name in the program (Emitter::localName).
  bool declaresConstants = false, holdsLambda = false;
  // With keepClosures: each static local and each constant copied, by its copy. It is one variable, which code outside its function
  // (a member function of a class kept, a lambda) names by its first declaration (GlobalScope::sharedLocalOf).
  std::vector<std::pair<VariableDecl*, VariableDecl*>> sharedLocals;
  // With keepClosures: each variable copied, by its copy. It is the one that the classes kept name (Walker::typeVariable).
  using Variables = std::unordered_map<const VariableDecl*, VariableDecl*>;
  Variables originals;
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
  // What l, whose fields are those of the lambda it is made of, has of its own: its call operator's code; its captures too.
  void operatorCode(LambdaExpr& l);
  void lambdaCode(LambdaExpr& l);
  void fixReferences(Node* n);
public:
  // The copy keeps the types that the code declares, which are those of the nodes copied: its lambdas' closures (and generic
  // lambdas' template parameters), its classes and enumerations, those in its lambdas' bodies too. A private copy of an
  // instantiation, made for re-typing it in place; that of a function that is no template, typed before the walk of its file
  // reaches it (for its `auto` return, or for a constant that calls it); that of a typed copy of an initializer, for its check.
  // Each belongs to what it is written in as before, and other threads may read it: nothing here writes to it, and the copy's
  // walk leaves what a class or an enumeration declares to the one that types it where it is written (Walker::localTypesKept).
  bool keepClosures = false;
  // The copy keeps what the walk that typed the nodes copied wrote into them (each expression's type and a declaration's,
  // the calls' template arguments and the instance whose function a call chose, the operators and range functions chosen,
  // `if constexpr` and `when` decided), so that it is typed without a walk of its own: a private copy of an instantiation's
  // typed body (GlobalScope::privateInstance). Not the type of a declaration in a `for constexpr` body, which each element's
  // walk gives it. It cannot where the nodes hold what that walk made of its own: a tuple-like binding's hidden variables, a
  // call's arguments arranged by type (DefaultArgumentExpr, PackElementExpr), which only the copy's own walk makes again
  // (function gives such a copy up).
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
  std::unordered_map<const ParenExpr*, ParenExpr*> holders; // ParenExpr::holds -> its copy, for the copied HeldExprs
  std::unordered_map<const ForConstexprStmt*, ForConstexprStmt*> loops; // with keepClosures: a `for constexpr` -> its copy
  const Decl* root = nullptr;             // the function being copied
  const Decl* bodiless = nullptr;         // it too, where its body is left out (declaration)
  size_t nodes = 0;
};
