#pragma once
// Every node a declaration list reaches (each once): its declarations, their types, statements and
// expressions, the names' template arguments, lambdas' closures. For changing what every node of a
// file holds in place: a compile server's kept file points its nodes at a new version's tokens
// (docs/compile-speed.md, "What an edit builds again"). It follows what InstanceCopier copies (instance.cpp), plus the
// declarations only a file's top level has (namespaces, imports).
#include "Ast.hpp"
#include <functional>

void forEachNode(Span<Decl*> decls, const std::function<void(Node*)>& each);
void forEachNode(Node* root, const std::function<void(Node*)>& each);
// As forEachNode from root, where a node prune returns true for is visited and what lies under it is not (a local
// class's members, which are walked as their own functions).
void forEachNodeExcept(Node* root, const std::function<void(Node*)>& each, const std::function<bool(Node*)>& prune);

// Sets QualifiedName::requiresThis on the bare names of a file under --this-reference (its parser's last step).
void markRequiredThis(Span<Decl*> decls);

// The token indexes a node holds (its first token, a declaration's end, an assert's text, ...),
// each passed to remap and replaced by what it returns.
void remapNodeTokens(Node* n, const std::function<uint32_t(uint32_t)>& remap);
