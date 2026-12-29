#pragma once
// The syntax tree's expression nodes (Ast.hpp includes it, after Node.hpp).
#include "Types.hpp"

// --- Expressions ---

struct Expr : Node { const Ty* ty = nullptr; }; // ty: filled by the type checker.
struct NameExpr : Expr { QualifiedName name; Decl* resolved = nullptr; };
// The type that n names, a type's name written where an expression may be (`Item()`, `members(Item)`): where n stands and what
// a walk found there, by which a class that a function declares is found from a context without the function's locals.
inline NamedType typeNamedBy(const NameExpr* n)
{
  NamedType named{};
  named.kind = NodeKind::NamedType;
  named.token = n->token;
  named.name = n->name;
  named.resolved = n->resolved;
  return named;
}
// keyword for true/false/nullptr; file: the one it was parsed from, whose tokens spell it (an
// expression may be evaluated in another file's context: a default argument, a template's)
struct LiteralExpr : Expr { TokenKind literalKind; Kw keyword; ParsedFile* file = nullptr; };
// form: 0 C++'s `this`, the pointer; under --this-reference (design.md 23d) 1 the object, which the parser
// writes as an implicit `*this` around it (a UnaryExpr, implicitThis), and 2 `&this`, the pointer written so.
struct ThisExpr : Expr { uint8_t form = 0; };
struct CallExpr : Expr
{
  Expr* callee;
  Span<Expr*> args;
  // A string literal with a suffix of the program's (`"abc"_x`, the parser's userLiteral) is `operator""_x<"abc">()` or
  // `operator""_x("abc", 3)` (C++20 [lex.ext] 5), as the operators the name finds say: the parser writes the nodes of
  // both, the name's template argument and the call's two arguments, and their counts say which one the call is
  // (GlobalScope::Impl::chooseLiteralForm). 0: no such call; 1: its form not chosen yet; 2: chosen.
  uint8_t literalForms = 0;
  // Written `(f)(x)` or `(&f)(x)`, which the walk made `f(x)` (Walker::parenthesisedFunctionCallee): a call without
  // argument-dependent lookup ([basic.lookup.argdep] 1).
  bool parenthesisedCallee = false;
  // Walked under all the arguments of its instance (the copy an instance's walk types): what its names are there. Not so in
  // code typed once for all its instances (a variable template's initializer, a constraint, a template argument), whose walk
  // knows none of them: the evaluator asks anew under them (GlobalScope::Impl::constCall).
  bool ofInstance = false;
  // The deduced template arguments of the called function template or generic lambda, in parameter order, as the type
  // checker's last walk of the call recorded them (Walker::recordTemplateArgs): a list that never changes, since other threads
  // may type the same call, so whoever reads it takes it once. (Until 2026-12-23 8 at most: a call of a template with more
  // parameters was refused by code generation.)
  Span<const Ty*> templateArgs() const { return deducedArgs ? *deducedArgs : Span<const Ty*>{}; }
  const Span<const Ty*>* deducedArgs = nullptr;
  // The class instance whose member or hidden friend the callee is, where the walk chose it among the functions of several
  // instances of one class template (`using Base<Ts>::size...;` over Base<i32> and Base<f64>, the friends of
  // Compatible<i32>::mixin and Compatible<i64>::mixin): the base the using-declaration names (the function's own class
  // or one derived from it), the friend's class. Null where the object, the qualifier or the arguments give it.
  const Ty* calleeClass = nullptr;
  // A call of an object of a class (`box(2)`): the operator() its walk chose, as an operator's callee is recorded, for
  // its access (an instance's copy has its own walk's).
  FunctionDecl* callOperator = nullptr;
};
// indexFirst: written `2[a]`, the walk swapped them: args[0] is evaluated first. callee: the class's operator[] the walk
// chose (`box[1]`), as an operator's is recorded, for its access.
struct IndexExpr : Expr { Expr* base; Span<Expr*> args; bool indexFirst = false; FunctionDecl* callee = nullptr; };
// dynamicMember: `object.[m]`, the member a reflection descriptor names (design.md 8.3); member is then empty.
// objectQualifiers: what the walk that typed it added to the member's type from its object's (1 const, 2 volatile), which
// decltype of it leaves out: an unparenthesized member access is the member's declared type ([dcl.type.decltype] 1.3).
struct MemberExpr : Expr { Expr* base; QualifiedName member; P op; uint8_t objectQualifiers = 0; Decl* resolved = nullptr; Expr* dynamicMember = nullptr; };
// What the checker decided an operator calls (design.md 24: decisions are made once), written by the
// walk that types the node, so per instance on an instance's own copy. Undecided: no walk decided it
// (a template's dependent operand, a node codegen made). Builtin: no operator function, the built-in
// operator (on the operands' scalar conversions for a class). Function: callee, a member of the left
// operand's class when calleeMember. Rewritten: a comparison C++ rewrites (`a != b` as `!(a == b)`,
// reversed operands, `<=>`) with callee, an operator== or operator<=> (null: a struct's implicit ==, design.md 31);
// rewrittenReversed: given the operands the other way round (`id != n` as `!(n == id)`, `m < two` as `0 < (two <=> m)`,
// `O1 == P0` as `P0 == O1`).
enum class OperatorCall : uint8_t { Undecided, Builtin, Function, Rewritten };
// ofOffsetof: the `&` of what the parser reads offsetof(T, member) as: the place of the member itself, one that is a
// reference too (where it is stored, not what it refers to), and never a class's own operator&.
struct UnaryExpr : Expr { Expr* operand; uint32_t op; bool isKeyword : 1; bool postfix : 1; bool implicitThis : 1 = false; bool ofOffsetof : 1 = false; OperatorCall call = OperatorCall::Undecided; bool calleeMember = false; uint8_t hadElements = 0; FunctionDecl* callee = nullptr; };
// called: `(o.*p)(args)`, `(q->*p)(args)`, a .* or ->* that is a call's callee, the one use C++ allows the access of a
// member function ([expr.mptr.oper] 6; the parser's).
struct BinaryExpr : Expr { Expr* lhs; Expr* rhs; uint32_t op; bool isKeyword; OperatorCall call = OperatorCall::Undecided; bool calleeMember : 1 = false; bool called : 1 = false; bool rewrittenReversed : 1 = false; FunctionDecl* callee = nullptr; };
struct ConditionalExpr : Expr { Expr* cond; Expr* then; Expr* else_; }; // then == null for Elvis.
struct CastExpr : Expr { Type* type; Expr* operand; };
struct NamedCastExpr : Expr { Kw castKind; Type* type; Expr* operand; };
struct SizeofExpr : Expr { Kw sizeofKind; Type* type = nullptr; Expr* operand = nullptr; bool isPack = false; };
// `caller` as a default argument: the compiler fills in the call site. `part`: written inside a default argument's
// expression (`u32 line = caller.line()`, what Unreal's `__builtin_LINE()` default converts to), a CallerLocation of
// the call site there too.
struct CallerExpr : Expr
{
  bool part = false;
};
// A parameter's default argument where a call matched by type (design.md 32) gives none but gives one after it: the
// walk's rewrite of `f(a, c)` for `f(A a, B b = B(), C c = C())` as `f(a, <b's default>, c)`, evaluated at the call as
// a default argument left out at the end is. param: the parameter's index; ty: its type.
struct DefaultArgumentExpr : Expr { uint32_t param = 0; };
// One element of a pack expansion among a call's arguments, where a match by type (design.md 32) moved the elements
// apart: `Build(forward<A>(a)...)` given (MapPosition, BuildMode) as `Build(<a's element 0>, <default>, <a's element 1>)`.
// pattern: the expansion's (a forward, move or name of the parameter pack, evaluated once); index: the element; ty: its type.
struct PackElementExpr : Expr { Expr* pattern = nullptr; uint32_t index = 0; };
// nameof(x): the last name of x as a string literal, text (of `p.[m]`, the member's, which the walk of each element writes:
// UINT32_MAX until then). Without an operand: `__func__`'s, or text's spelling (the parser's `__kpp_text X`, design.md
// 8.7). GCC's and clang's `__PRETTY_FUNCTION__` in a function's body: pretty is the function whose body it is in (in a lambda's
// body, lambda is that lambda, and nestedLambda says it is in another lambda's body of the same function), text clang's for
// the instance walked, which the walk writes (Walker::prettyFunctionText): UINT32_MAX until then, and where clang's text is
// out of the walk's reach (an error there). Each is typed as the lvalue it is, `const char(&)[N]`.
struct NameofExpr : Expr
{
  Expr* operand;
  uint32_t text = UINT32_MAX;
  bool nestedLambda = false;
  const struct FunctionDecl* pretty = nullptr;
  const struct LambdaExpr* lambda = nullptr;
};
// noexcept(e), the operator: whether e cannot throw (its operand is not evaluated). value is the
// walk's answer (GlobalScope::canThrow): 1 true, 0 false, -1 not decided (a template's own walk).
struct NoexceptExpr : Expr { Expr* operand; int8_t value = -1; };
// parenthesized: `new T[n]()`, value-initialized (scalars zero), unlike `new T[n]`.
// allocator, deallocator: the operator new the type checker chose (Walker::chooseAllocation), the class's own or a global one that
// the program declares, called with the size and the placement arguments, and the operator delete that gives the memory back when
// the object's initialization throws, the class's own first, whichever operator new gave it (null: the library's free, or nothing
// for a placement form without its operator delete); null allocator: malloc, or the placement at an address.
// keepsBlock: nothing gives the memory back, though no placement argument is given: the class declares operator delete, but no
// usual one ([expr.new] 28).
// sizedDeallocation: the class's usual operator delete takes the size after the pointer, for which an array has its length before its
// elements, whichever operator new gave its memory (delete[] reads it there).
struct NewExpr : Expr
{
  Type* type;
  Span<Expr*> placement;
  Span<Expr*> args;
  bool braced = false;
  bool global = false;
  bool parenthesized = false;
  bool sizedDeallocation = false;
  bool keepsBlock = false;
  // alignedAllocation: the allocator takes std::align_val_t after the size (the type aligned to more than 16 bytes, C++17's
  // aligned form, [expr.new] 19); alignedDeallocation: the usual deallocator takes it last ([expr.delete] 10)
  bool alignedAllocation = false;
  bool alignedDeallocation = false;
  FunctionDecl* allocator = nullptr;
  FunctionDecl* deallocator = nullptr;
  // A global operator new that is a template, and the placement operator delete matching it: their template arguments, in
  // their parameters' order (the type checker's deduction, Walker::chooseGlobalAllocation)
  Span<const Ty*> allocatorArgs;
  Span<const Ty*> deallocatorArgs;
  // The array made, where type is not written `T[n]`: an array's type by another name (`using Row = i32[3]; new Row`), or `T[]`, of as
  // many elements as its values give.
  const Ty* array = nullptr;
};
// deallocator: the class's own operator delete the type checker chose (null: free, `::delete p`'s too).
// sizedDeallocation: the class's usual operator delete takes the size, for which an array has its length before its elements, also
// where `::delete[] p` does not call it (NewExpr::sizedDeallocation).
// alignedDeallocation: it takes std::align_val_t last (an object aligned to more than 16 bytes, [expr.delete] 10).
struct DeleteExpr : Expr { Expr* operand; bool isArray; bool global; bool sizedDeallocation = false; bool alignedDeallocation = false; FunctionDecl* deallocator = nullptr; };
struct LambdaCapture
{
  uint32_t symbol = UINT32_MAX; // Captured variable (UINT32_MAX for `this`).
  bool byRef = false;
  bool isThis = false;
  Expr* init = nullptr;         // Init-capture `[x = expr]`.
  Decl* decl = nullptr;         // Init-capture: the variable it declares (a VariableDecl of type auto).
  Decl* variable = nullptr;     // `[x]`, `[&x]`: the variable around the lambda it names, as the walk found it.
  bool isPack = false;          // `[...w = v * 2]` (C++20): init, the pattern's expansion, is a pack of them.
  // `[args...]`, `[&args...]`: every element of a parameter pack. Without the `...` a capture of a pack is one element,
  // the lambda a part of a pack expansion's pattern (`[&args] { return args * 10; }...`: a closure per element, each
  // holding its own, [temp.variadic] 5); until 2026-12-02 the parser dropped the `...`, and both captured every element.
  bool expandsPack = false;
};
struct LambdaExpr : Expr
{
  Span<Decl*> params;
  Stmt* body;
  Type* returnType = nullptr;
  Span<Decl*> templateParams;
  Span<LambdaCapture> captures;
  uint8_t defaultCapture = 0; // 0 none, 1 by copy (=), 2 by reference (&)
  Decl* closure = nullptr;    // Synthetic ClassDecl giving this lambda an identity and a name.
  bool isMutable = false;     // `mutable`: its captures by copy may change (else they are const in its body)
  bool isNoexcept = false;    // `noexcept`, `noexcept(cond)`: its call operator's (FunctionDecl::noexceptCondition)
  Expr* noexceptCondition = nullptr;
  Expr* requiresClause = nullptr; // its call operator's constraint, the clause after the template parameters and the one after the parameters
  // One that no function is around but for a class's of its own (a global's or a static member's initializer, a data member's
  // default, a base clause, an array's bound, a default argument): the function its body's declarations and its init-captures
  // belong to (a FunctionDecl the parser makes, standing for its call operator: its name the closure's, its parameters and body
  // the lambda's, in no scope), as those of a lambda written in a function belong to that function. Null for any other.
  Decl* ownFunction = nullptr;
  // A copy of a generic lambda for one instance of its call operator whose code declares a class or an enumeration, and each lambda
  // written in such a copy: the function that stands for that instance (GlobalScope::Impl::indexLambdaCopy), which what the copy
  // declares belongs to, so that its names find the copy's classes. Null for any other.
  Decl* instanceFunction = nullptr;
  // One in the pattern of a pack expansion or of a fold whose code declares a class or an enumeration, or that is generic or holds
  // a generic lambda, whose call operator's instances are typed and emitted apart from the pattern: a copy for each element, by the
  // mark that tells its closure type from the others' (Walker::closureMark, Ty::value), the first (of mark 0) the lambda as it is
  // written, which the others are made of. The walk of the pattern for an element gives this one that copy's parameters, return
  // type, body and captures (GlobalScope::Impl::takeElementCopy): what it declares is the element's own, as its closure is. Null for
  // any other. (Read by the threads that type or emit what is given such a closure while the walk adds the copies of later elements.)
  struct ElementCopy
  {
    int64_t mark = 0;
    LambdaExpr* lambda = nullptr;
    std::atomic<ElementCopy*> next{nullptr};
  };
  ElementCopy* elementCopies = nullptr;

  // The lambda that a closure type of the mark is of: the copy of that element where each has its own, else this one.
  LambdaExpr* ofElement(int64_t mark)
  {
    for (const ElementCopy* each = elementCopies; each; each = each->next.load(std::memory_order_acquire))
      if (each->mark == mark)
        return each->lambda;
    return this;
  }

  // The parameters, return type, conditions, body and captures of a copy of this lambda, and what they belong to.
  void takeCode(const LambdaExpr& copy)
  {
    params = copy.params;
    captures = copy.captures;
    body = copy.body;
    returnType = copy.returnType;
    noexceptCondition = copy.noexceptCondition;
    requiresClause = copy.requiresClause;
    instanceFunction = copy.instanceFunction;
  }
};
// designators: the member named per argument (`.x = 1`), UINT32_MAX for none; empty when no argument has one.
// indexes: in the C the converter reads, the element's index per argument (C's `[N] = value`), null for none; empty when
// no argument has one.
// text: the arguments a call gives a Text parameter (design.md 14), packed by the type checker, the Text built from them.
// direct: braces that initialize directly, whose one value may convert by an explicit conversion function: a declaration's without
// a `=`, `T x{v}` (VariableDecl::bracedInit), a lambda's `[x{v}]`, and those after a member's name in a list, `.x{v}` (`.x = {v}`
// initializes a copy).
struct BraceInitExpr : Expr { Span<Expr*> args; Span<uint32_t> designators; Span<Expr*> indexes; bool text = false; bool direct = false; };
struct ThrowExpr : Expr { Expr* operand; };
struct FunctionalCastExpr : Expr { Type* type; Span<Expr*> args; bool braced; };
// operandType and operandDecl are filled by the type checker: the type named, or the variable the
// parser read as a type name (`typeid(q)`).
struct TypeidExpr : Expr { Node* operand; const Ty* operandType = nullptr; Decl* operandDecl = nullptr; bool qualifiedName = false; }; // qualifiedName: `qualifiednameof(x)`, a string literal (design.md 8.3)
// call: what the walk that typed it found the operators of its steps (`E1 op E2`) to be, as a BinaryExpr's: Builtin, each of
// them the built-in one; Function, one calls an operator function, mixed where another does not.
// noElement: 1 where the walk found no element for its pattern lhs, 2 for its pattern rhs; the other operand is what it gives.
// hadElements (an expansion's too, UnaryExpr, whose type is a pack of none where it has no element): 1 where some element of the
// expansions and loops around it had some here, gathered as IfStmt::constexprSeen is.
struct FoldExpr : Expr { Expr* lhs; Expr* rhs; uint32_t op; OperatorCall call = OperatorCall::Undecided; bool mixed = false; uint8_t noElement = 0; uint8_t hadElements = 0; };
// requires(params) { requirements; }: true when every requirement is well-typed for the types at
// hand. value: the answer of the walk that typed the node (again per instantiation), 1 or 0; -1 not
// decided: a template's own walk, code that no walk types (a default template argument, an array's
// bound), one node for every element of a pack, where whoever asks has it typed for the arguments at
// hand (GlobalScope::Impl::requirementsMet).
// resultConstraints: one per requirement, the type-constraint of a compound one (`{ t.size() } ->
// Integral`), null for none. noexceptRequired: one per requirement, 1 for a compound one written
// `{ t.size() } noexcept`, whose expression must not be potentially-throwing. nested: the nested
// requirements (`requires sizeof(T) <= 2;`), each a constraint that must hold.
struct RequiresExpr : Expr
{
  Span<Decl*> params;
  Span<Expr*> requirements;
  Span<Type*> typeRequirements;
  Span<Type*> resultConstraints;
  Span<uint8_t> noexceptRequired;
  Span<Expr*> nested;
  int8_t value = -1;
};
// holds: the left operand of `a ?: b` or `a?->b`, which the parser writes as a ConditionalExpr of this
// parenthesis: `(a) ? held : b` and `(a) ? held->b : default`. Evaluated once, as the condition, and
// each HeldExpr then is its value. (A parenthesis, so that whatever walks an expression walks it.)
struct ParenExpr : Expr { Expr* inner; bool holds = false; };
struct HeldExpr : Expr { ParenExpr* holder; };
struct DefaultValueExpr : Expr {}; // `a?->b` when a is not set: the default value of the type b has
struct ErrorExpr : Expr {};
