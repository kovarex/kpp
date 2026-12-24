#pragma once
// Every node a declaration list reaches (each once): its declarations, their types, statements and
// expressions, the names' template arguments, lambdas' closures. For changing what every node of a
// file holds in place: a compile server's kept file points its nodes at a new version's tokens
// (docs/compile-speed.md, "What an edit builds again"), and a node it misses keeps the old version's (a literal
// reads its value from its token: until 2026-12-12 an edit above a `requires (sizeof(T) >= 8)` partial specialization
// read another number as the 8, silently). It follows what InstanceCopier copies (instance.cpp), plus what a copy
// shares with the declaration copied (a variable's alignas, a requires clause, a placeholder's concept) and the
// declarations only a file's top level has (namespaces, imports, deduction guides).
#include "Ast.hpp"
#include <functional>
#include <string>
#include <unordered_set>

void forEachNode(Span<Decl*> decls, const std::function<void(Node*)>& each);
void forEachNode(Node* root, const std::function<void(Node*)>& each);
// As forEachNode from root, where a node prune returns true for is visited and what lies under it is not (a local
// class's members, which are walked as their own functions).
void forEachNodeExcept(Node* root, const std::function<void(Node*)>& each, const std::function<bool(Node*)>& prune);
// Every node of a function's definition, which an edit of it replaces: its body's, and a constructor's member initializers'
// (their arguments, their names' template arguments), which are a part of its body ([dcl.fct.def.general] 1).
void forEachDefinitionNode(const FunctionDecl* f, const std::function<void(Node*)>& each);
// Every declaration in a class or an enumeration, its enumerators and what the types declared in it declare too (a friend among them, whose
// class or function is no part of it): what comes and goes with one that an edit puts in or takes out whole.
void forEachMember(const Decl* type, const std::function<void(Decl*)>& each);

// The statements from s down to target, target last, through statements alone (a block's, a branch's, a loop's or switch's
// body, a try's); false, path as it was, when target is not among them (in a lambda).
bool statementPath(Stmt* s, Stmt* target, std::vector<Stmt*>& path, int depth = 0);

// Whether d is a parameter pack: a function's, or one that a lambda's capture holds by an initializer (`[...w = v]`).
bool isParameterPack(const Decl* d);

// Whether n expands the packs that it names, whatever pattern it is a part of: an expansion, a fold, `sizeof...`, a pack of parameters.
bool expandsItsPacks(const Node* n);

// Whether v is a local variable that its declaration makes const: its value may be a constant, which code outside its function reads.
bool isConstantLocal(const VariableDecl* v);

// The name that e is, alone or under `&` (address: that expression, null without one), through the parentheses around either; null for any
// other expression.
NameExpr* nameWithin(Expr* e, Expr*& address);
// The same of a name that its walk found to be a function's.
NameExpr* functionNamed(Expr* e, Expr*& address);

// The names (NameExpr, NamedType) that a lambda, a requires-expression or any other expression or type has as the pattern it
// is, or as a part of the one it is written in (`([&] { use<Ts>(args); }(), ...)`, `(requires(Ts x) { x.f(); } && ...)`,
// `(typeid(Ts), ...)`): of a lambda those of its parameters, initializers and body, but for what the pattern declares itself
// and for what an expansion or a fold in it expands and `sizeof...` counts.
void forEachPatternName(Node* pattern, const std::function<void(Node*)>& each);
// The names, each with a token of its and the node that has it (a constructor for the name of a member initializer), that written has
// outside the pattern of every `...` in it (expandsItsPacks; a pack of bases, member initializers or using-declarations): where no
// parameter pack may be named ([temp.variadic] 5). But for nameof's, whose operand is a name alone, and for those of the declarations in
// it, each of which is asked on its own.
void forEachUnexpandedName(Node* written, const std::function<void(const QualifiedName&, uint32_t, const Node*)>& each);
// How often such a lambda's body names the parameter pack d: as a part of that pattern, where the name is the element the lambda
// is made for, and in all, what a `sizeof...` counts aside.
struct PackNames
{
  size_t alone = 0;
  size_t all = 0;
};
PackNames packNamesIn(LambdaExpr* lambda, const Decl* d);

// What root is written as, as a text that two spellings of one thing share and two things do not: its nodes in their order,
// but for parentheses, and its names, which named adds (with the arguments it sees to itself, whose walk it takes out by
// returning them). A parameter that root declares is given to declared first. A written type, name or literal that told (where
// given) knows, for which it adds a text and returns true, is what that says, however it is written.
std::string writtenText(Node* root, const std::function<void(const QualifiedName&, std::string&, std::unordered_set<const Node*>&)>& named,
                        const std::function<void(uint32_t)>& declared, const std::function<bool(Node*, std::string&)>& told = {});

// Sets QualifiedName::requiresThis on the bare names of a file under --this-reference (its parser's last step).
void markRequiredThis(Span<Decl*> decls);

// Sets QualifiedName::laterMembers on the bare names of a file under --this-pointer that stand in a class outside the
// contexts it is complete in ([class.mem.general] 7: a function's body and what it initializes, a default argument, a
// default member initializer, a noexcept-specifier): in an alias, a declared type, a static member's initializer, a static
// assertion, an enumerator, a default template argument, a nested class's base (its parser's last step).
void markLaterMembers(Span<Decl*> decls);

// The token indexes a node holds (its first token, a declaration's end, an assert's text, ...),
// each passed to remap and replaced by what it returns.
void remapNodeTokens(Node* n, const std::function<uint32_t(uint32_t)>& remap);
