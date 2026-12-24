#pragma once
// The syntax tree's type nodes (Ast.hpp includes it, after Node.hpp).
#include "Node.hpp"

// --- Types ---

struct Type : Node {};
struct NamedType : Type
{
  QualifiedName name;
  bool typename_ = false;
  bool elaborated = false; // written `class X` / `struct X` / `union X`: declares X where nothing named X is visible
  // The operand of sizeof or alignof, `sizeof(prefixes)`, or the name under its subscripts, `sizeof(nums[1])`: C++ reads
  // it by what the name is, so a variable's name is the variable there (convertType), and nowhere else.
  bool sizeofOperand = false;
  Decl* resolved = nullptr;
};
// ofC: written in an imported C header, whose `long double` is C's (GlobalScope::storesCLongDouble).
struct BuiltinType : Type { Kw keyword; uint8_t longCount = 0; bool isUnsigned = false, isSigned = false, ofC = false; };
struct PointerType : Type { Type* pointee; };
struct LRefType : Type { Type* referenced; };
struct RRefType : Type { Type* referenced; };
struct ConstType : Type { Type* inner; bool isVolatile = false; bool isConst = true; }; // `volatile T` alone: isConst false
// asIndex: in a template argument list, the same tokens read as an index (`Take<table[2]>`), for
// the resolver to take when the parameter is a constant (`Kind<T[N]>` is an array type).
struct ArrayType : Type { Type* element; Expr* size; Expr* asIndex = nullptr; };
// asCall: in a template argument list, the same tokens read as a call (`Frac<gcd(N, M)>`), for
// the resolver to take when the parameter is a constant.
// (isExternC: written inside `extern "C"`, so of C's calling convention, [dcl.link] 5)
struct FunctionType : Type { Type* result; Span<Decl*> params; bool isConst = false, isVolatile = false, isNoexcept = false, isVariadic = false, isExternC = false; uint8_t refQualifier = 0 /* FunctionDecl::RefQualifier */; Expr* asCall = nullptr; Expr* noexceptCondition = nullptr; };
// file: the file it is written in, whose tokens type its expression again under an instance's
// arguments where the context has none (a qualified name's template arguments, as a lookup reads them).
struct DecltypeType : Type { Expr* expr; bool isAuto = false; const struct ParsedFile* file = nullptr; };
// The qualifier of a qualified name as a type: `Vec<int>` of `Vec<int>::iterator`, made in written, or the `decltype(x)` of
// `decltype(x)::iterator`.
inline Type* writtenQualifier(const QualifiedName& name, uint32_t token, NamedType& written)
{
  if (name.parts.size() < 2)
    return name.typeQualifier;
  written.kind = NodeKind::NamedType;
  written.token = token;
  written.name = name;
  written.name.parts.count -= 1;
  return &written;
}
// constraint: a constrained placeholder's concept (`Integral auto`, `SameAs<int> auto`), null for none.
struct AutoType : Type { bool isDecltypeAuto = false; struct NamedType* constraint = nullptr; };
struct MemberPointerType : Type { Type* classType; Type* pointee; };
struct PackType : Type { Type* pattern; };
