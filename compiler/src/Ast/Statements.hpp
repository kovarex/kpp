#pragma once
// The syntax tree's statement nodes (Ast.hpp includes it, after Node.hpp).
#include "Node.hpp"

// --- Statements ---

struct Stmt : Node {};
struct BlockStmt : Stmt
{
  Span<Stmt*> stmts;
  uint32_t endToken = 0; // Its closing brace, where its objects are destroyed; 0 in a block the parser made up.
  // An implicit else (design.md 7.4): the statements after an `if constexpr` whose branch always leaves, which the
  // parser made into the branch that does not; endToken is then the enclosing block's `}` or the next case label.
  bool implicitElse = false;
  // The parser made no `for constexpr` in it, at any depth: codegen need not look for one (Emitter::containsForConstexpr).
  bool noForConstexpr = false;
};
struct ExprStmt : Stmt { Expr* expr; };
struct DeclStmt : Stmt { Span<Decl*> decls; };
struct IfStmt : Stmt
{
  Stmt* init = nullptr; Node* cond; Stmt* then; Stmt* else_ = nullptr; bool isConstexpr = false; int8_t constexprKnown = -1; /* -1 = not evaluated, 0 = false branch, 1 = true branch */
  // `if consteval` (1) and `if !consteval` (2), C++23, no condition: the first branch runs in a
  // compile-time evaluation (the second for `!`), the other one in the program, the only one emitted.
  uint8_t ifConsteval = 0;
  // The branches the walk took, over every element of the `for constexpr` loops around it (constexprKnown is the last
  // element's): 1 the first, 2 the else branch, 0 not decided (the language server's inactive code).
  uint8_t constexprSeen = 0;
};
struct AssertStmt : Stmt { Expr* cond; uint32_t startToken, endToken; bool release = false; uint8_t testKind = 0; bool checksCall = false; bool hasMessage = false; bool compares = false; uint32_t compareOp = 0; }; // tokens of the expression text // assert(cond); release_assert(cond); testKind 1 check(cond), 2 require(cond) in a test; hasMessage: assert's or release_assert's `cond || std::__kppAssertMessage(pieces...)`
struct ForStmt : Stmt { Stmt* init = nullptr; Node* cond = nullptr; Expr* step = nullptr; Stmt* body; };
// begin, end: the functions the loop calls on a class range, as the checker chose them (design.md 24),
// members of its class (or a base) when rangeMembers, else free functions taking the range; null when
// the walk decided none (an array, a dependent range, no such function).
struct RangeForStmt : Stmt { Decl* var; Expr* range; Stmt* body; FunctionDecl* begin = nullptr; FunctionDecl* end = nullptr; bool rangeMembers = false; };
// `for constexpr (typename T : types<A, B>) body`, `for constexpr (int i : {1, 2, 4}) body`: var is a
// TemplateParamDecl (a type, or a value with valueType), list a `types<...>` NamedType, a brace list of
// constants or an expression naming a list; the body is instantiated once per element (design.md 8.2).
// elementBodies: one copy of body per element, when it declares what each element has its own of (a local class or enum, a
// static or thread_local variable) or holds a lambda: GlobalScope::Impl::copyElementBodies; elementMark: the copy this loop
// itself is in; bodiesKept: they are copies of another loop's, with the closures, the classes and the enumerations of those
// (InstanceCopier::keepClosures).
// innerLoops: the loops like it that those copies hold, as many in each, the first copy's first.
// listed: the walk that checked this code knew the elements, and so walked the body for each: code generation takes no other loop,
// whose static_asserts nothing has asked and whose body has no copies. In a loop without copies body's nodes hold what the last
// element's walk found (types, the functions the calls choose), and a constant runs a copy of the code whose loops have a body for
// each element (Impl::constantsBody).
// noElement, hadElements: as FoldExpr's.
struct ForConstexprStmt : Stmt { Decl* var; Node* list; Stmt* body; Span<Stmt*> elementBodies; Span<ForConstexprStmt*> innerLoops; uint32_t elementMark = 0; bool listed = false; bool bodiesKept = false; bool noElement = false; uint8_t hadElements = 0; };
// f->elementBodies as other threads see them: all, or none yet (and then no innerLoops either). One that copies the code that the
// loop is in, or looks among the statements around a member function of a class of the loop's body for what they declare, reads them
// while the loop's walk makes them.
inline Span<Stmt*> elementBodiesOf(const ForConstexprStmt* f)
{
  Span<Stmt*> bodies;
  bodies.count = std::atomic_ref<uint32_t>(const_cast<ForConstexprStmt*>(f)->elementBodies.count).load(std::memory_order_acquire);
  if (bodies.count)
    bodies.data = f->elementBodies.data;
  return bodies;
}
inline void setElementBodies(ForConstexprStmt* f, Span<Stmt*> bodies, Span<ForConstexprStmt*> innerLoops)
{
  f->innerLoops = innerLoops;
  f->elementBodies.data = bodies.data;
  std::atomic_ref<uint32_t>(f->elementBodies.count).store(bodies.count, std::memory_order_release);
}
struct WhileStmt : Stmt { Node* cond; Stmt* body; };
struct DoStmt : Stmt { Stmt* body; Expr* cond; };
// cRules: a switch of C or C++ text (an imported C header's inline function, the C++ a conversion reads): labels side by
// side share statements and a case runs on into the next, as C's do, whatever kpp code's rule (design.md "No implicit
// fallthrough").
struct SwitchStmt : Stmt { Stmt* init = nullptr; Node* cond; Stmt* body; bool cRules = false; };
// moreValues: `case A, B, C:`'s values after the first (design.md "No implicit fallthrough", kovarex 2026-11-08): one
// label of several values, its statements theirs. rangeEnd: `case A ... B:`'s last value, a label of every value from A to
// B, as GCC and clang have it and C2y (inValueRange).
struct CaseStmt : Stmt { Expr* value; Expr* rangeEnd = nullptr; Span<Expr*> moreValues; };
struct DefaultStmt : Stmt {};
struct ReturnStmt : Stmt { Expr* value = nullptr; };
struct BreakStmt : Stmt {};
struct ContinueStmt : Stmt {};
struct FallthroughStmt : Stmt {};
struct GotoStmt : Stmt { uint32_t label; };
struct LabelStmt : Stmt { uint32_t label; };
// constructorTry: a constructor's function-try-block, whose try also holds the member initializers
// (codegen's tryBody) and whose handlers end in a rethrow (the parser's).
struct TryStmt : Stmt { struct Handler { Decl* param; Stmt* body; }; Stmt* body; Span<Handler> handlers; bool constructorTry = false; };
struct EmptyStmt : Stmt {};
// GCC's asm statement (2026-12-01, SDL3's cpuid, xgetbv and pause): `asm volatile ("template" : outputs : inputs :
// clobbers)` after asm, __asm or __asm__, gnu, with its template (a string literal, the adjacent ones joined as C joins
// them), its operands, each `[name] "constraint" (expression)` (name UINT32_MAX for none), and its clobbers; basic for one
// without a colon, whose template names no operands (GCC's basic asm). Code generation builds it as clang does
// (asmStatement). Not gnu: MSVC's `__asm { ... }` or `__asm mov eax, 1`, which the parser skips and code generation refuses.
struct LiteralExpr;
struct AsmStmt : Stmt
{
  struct Operand
  {
    uint32_t name = UINT32_MAX;
    LiteralExpr* constraint = nullptr;
    Expr* expr = nullptr;
  };
  LiteralExpr* templ = nullptr;
  Span<Operand> outputs, inputs;
  Span<LiteralExpr*> clobbers;
  bool gnu = false, basic = false, isVolatile = false, isGoto = false;
};
struct ErrorStmt : Stmt { uint32_t endToken; };
struct MacroStmt : Stmt { uint32_t name; };
