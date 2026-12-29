#pragma once
// The syntax tree's declaration nodes (Ast.hpp includes it, after Node.hpp).
#include "Node.hpp"
#include "Types.hpp"

// --- Declarations ---

enum DeclFlags : uint32_t
{
  DF_Static = 1 << 0, DF_Virtual = 1 << 1, DF_Inline = 1 << 2, DF_Constexpr = 1 << 3,
  DF_Explicit = 1 << 4, DF_Friend = 1 << 5, DF_Extern = 1 << 6, DF_Mutable = 1 << 7,
  DF_Const = 1 << 8, DF_Override = 1 << 9, DF_Final = 1 << 10, DF_Pure = 1 << 11,
  DF_Default = 1 << 12, DF_Delete = 1 << 13, DF_Noexcept = 1 << 14, DF_ThreadLocal = 1 << 15,
  DF_Consteval = 1 << 16, DF_Implicit = 1 << 17, DF_Variadic = 1 << 18, DF_RefQual = 1 << 19,
  DF_Volatile = 1 << 20, DF_Typedef = 1 << 21, DF_Export = 1 << 22, DF_BothConst = 1 << 23,
  DF_Accumulate = 1 << 24, DF_Register = 1 << 25, DF_Operator = 1 << 26, DF_Constructor = 1 << 27,
  DF_Destructor = 1 << 28, DF_Conversion = 1 << 29, DF_Specialization = 1 << 30,
  DF_ExternC = 1u << 31, // Declared inside extern "C": C linkage, unmangled name.
};

enum class Access : uint8_t { Default, Public, Protected, Private };

struct Scope;
struct Ty;
struct ParsedFile;
constexpr uint8_t ATTR_NoInline = 1, ATTR_ForceInline = 2, ATTR_VectorCall = 4, ATTR_Draft = 8; // Decl::attributes, from [[...]] / resolver
constexpr uint8_t ATTR_Specialized = 16; // a class template that has specialisations (the resolver's finishIndex)
constexpr uint8_t ATTR_InstanceCopy = 32; // an instantiation's own copy of a function (InstanceCopier::function)
constexpr uint8_t ATTR_Packed = 64; // [[packed]] or GCC's packed on a class: its members without padding, alignment 1 (C's #pragma
                                    // pack: ClassDecl::pack); GCC's on a data member: that member at alignment 1 (Layout's alignPadding)
constexpr uint16_t ATTR_NoDiscard = 256;  // [[nodiscard]] on a function, class or enumeration: a call's result discarded is a warning (Walker::checkDiscarded)
constexpr uint16_t ATTR_NoUniqueAddress = 1024; // [[no_unique_address]] on a data member: an empty one takes no storage (Emitter::buildStruct)
constexpr uint16_t ATTR_Deprecated = 512; // [[deprecated]], [[deprecated("why")]]: a call of the function is a warning (ParsedFile::deprecations has why)
constexpr uint16_t ATTR_ForeignVtable = 2048; // [[foreign_vtable]] on a class: an outside ABI (COM) fixes its vtable: no destructor in it, no delete, inherited (design.md 23b)
constexpr uint16_t ATTR_NoReturn = 4096; // [[noreturn]] on a function: it never returns (it throws, aborts or exits); a call of it ends a path (Walker::checkFunctionEnd)
constexpr uint16_t ATTR_C = 16384; // [[c]] on an enum written in kpp: C's rules, its enumerators in the scope around and converting to integers (design.md 8.4, "[[c]]")
constexpr uint16_t ATTR_MaybeUnused = 8192; // [[maybe_unused]] on a variable, parameter, data member or function: nothing need use it (Walker::checkUnusedNames)
// [[__kpp_startup]] on a function the parser writes (a test's, a generator's or a suite's registration, parser.cpp parseTest): run
// at startup in its place among the globals' constructors (Emitter::ctorsText), a whole function a compile server adds and removes.
constexpr uint16_t ATTR_Startup = 32768;
constexpr uint8_t ATTR_MemberSpecialization = 128; // `template<> R UpdateBuffer::f()` through an alias of a class template's instance (finishIndex)
// Decl::audience (design.md 15): the program's (nothing written, or a file's: Decl::filePrivate), a code package's (its
// directory and those under it), a library's (its files; the program's files are one) or that of a list of functions and
// classes (Decl::audienceList).
constexpr uint8_t AUDIENCE_Program = 0, AUDIENCE_Package = 1, AUDIENCE_Library = 2, AUDIENCE_List = 4;
// Decl::labelAudience (design.md 15): a class's member under `private(file):`, `private(package):`, `private(library):` or
// `private(Belt::drop, Crane):`, which the code of that audience may name beside its class's.
constexpr uint8_t AUDIENCE_File = 3;
constexpr uint8_t BUILTIN_EnumCount = 1, BUILTIN_EnumValues = 2, BUILTIN_EnumStr = 3, BUILTIN_EnumFromStr = 4, BUILTIN_EnumEnumeratorName = 5, BUILTIN_EnumIsValid = 6; // Decl::builtin: generated enum members

struct Decl : Node
{
  std::atomic<struct Dependencies*> typeDependencies{nullptr}; // What computing cachedType read (the resolver's, owned by it).

  ParsedFile* file = nullptr; // The file this declaration was parsed from.
  // The fields of four bytes and less together after the span, the pointers last: no padding before parent, in every
  // declaration node.
  Span<Decl*> templateParams; // TemplateParamDecl*. Non-empty for templates.
  uint32_t flags = 0;
  // How much deeper computing cachedType nested (the resolver's Nesting, packed: packNesting), stored before cachedType.
  std::atomic<uint32_t> typeNeeded{0};
  uint32_t endToken = 0;      // One past the declaration's last token (set when the parser finishes it).
  // Which element of a `for constexpr` this declaration's copy of the body is for (copyElementBodies): it tells apart the
  // names of what each element has its own of. 0: none.
  uint32_t elementMark = 0;
  uint16_t attributes = 0;    // ATTR_* bits.
  Access access = Access::Default;
  bool isTemplate = false;    // `template<...>` was present (possibly empty for specializations).
  uint8_t builtin = 0;        // BUILTIN_*: a member the compiler generates (no body/initializer in the AST).
  bool filePrivate = false;   // `private` at file scope (design.md 15): a name its own file alone sees.
  // `private(package)`, `private(library)`, `private(Inserter::update, Belt)` at namespace scope (design.md 15): AUDIENCE_*,
  // the name's audience when it is neither its file (filePrivate) nor the program.
  uint8_t audience = 0;
  // A class's member under an access label with an audience (design.md 15), its access Private: AUDIENCE_File,
  // AUDIENCE_Package, AUDIENCE_Library or AUDIENCE_List, the code that may name it beside its class's and its friends'; 0
  // for none.
  uint8_t labelAudience = 0;
  // `when (condition) declaration;` (design.md 19): the declaration exists only while the constant
  // condition holds. whenKnown is the walk's answer (as IfStmt::constexprKnown): -1 not evaluated,
  // 0 false (no storage, nothing checked or emitted), 1 true; each instance's copy has its own.
  int8_t whenKnown = -1;
  // What the walk found the condition to be, over every element of the `for constexpr` loops around it (whenKnown is the
  // last element's): 1 true for some, 2 false for some, 0 not decided (the language server's inactive code).
  uint8_t whenSeen = 0;
  // The list of functions and classes that audience or labelAudience is, AUDIENCE_List: its number from 1 in
  // ParsedFile::audienceLists. 0: none.
  uint16_t audienceList = 0;
  // One that a copy of the code declares, an instantiation's, a constant's or a `for constexpr` element's (InstanceCopier): what
  // computing its cachedType reads is the asker's, the walk of the copy (declaredTypeOf); it has no typeDependencies.
  bool inCopy = false;
  Decl* parent = nullptr;     // Lexically enclosing declaration, set by the parser.
  Scope* ownScope = nullptr;  // Set by the resolver for namespaces, classes and enums.
  std::atomic<const Ty*> cachedType{nullptr}; // Declared type, filled lazily by the type checker (non-dependent only).
  Expr* when = nullptr;
};

struct LambdaExpr;
struct NamespaceDecl : Decl
{
  uint32_t name = UINT32_MAX;
  Span<Decl*> decls;
  bool isInline = false;
  QualifiedName nested;
  // The namespace as this block's file sees it (ParsedFile::namespaceViews): where the names its declarations write are looked
  // up from (lexicalScopeOf), set by the resolver's index.
  Scope* view = nullptr;
};
struct TemplateParamDecl : Decl
{
  uint32_t name = UINT32_MAX;
  bool isType = true;
  bool isPack = false;
  bool forItsClass = false; // of a member's definition outside its class template, for that class's own (noteOutOfLineParams)
  Type* valueType = nullptr;
  Node* defaultArg = nullptr;
  Span<Decl*> innerParams;
  Decl* of = nullptr; // The template it is a parameter of (parent is what that one is declared in), set by the parser.
};
// The position among a function template's parameters that its written argument number i is for: a pack takes every one from
// its own position on, also where other parameters follow it ([temp.arg.explicit] 4: `all<i32, bool>()` of `template<typename...
// Ts, typename F = Call<Ts...>>`). The number of the parameters where there is none for it.
inline size_t paramOfWritten(Span<Decl*> params, size_t i)
{
  for (size_t k = 0; k < params.size(); ++k)
    if (k == i || (params[k]->kind == NodeKind::TemplateParamDecl && static_cast<const TemplateParamDecl*>(params[k])->isPack))
      return k;
  return params.size();
}
struct ClassDecl : Decl
{
  struct Base { Type* type; Access access; bool isVirtual; bool isPack; };

  Kw keyword = Kw::struct_;
  // A class declared in a function body, an anonymous one or a specialization: its number in its file in the parser's
  // order, which its name in the code carries with the file's tag (numberInFile in Ast.hpp, `f::Local@6c1f0e2a_3`), not
  // its place: a compile server keeps the code of what an edit above it only moved. UINT32_MAX: no number (in the
  // padding after keyword: no larger a ClassDecl).
  uint32_t number = UINT32_MAX;
  QualifiedName name; // Empty for anonymous.
  Span<Base> bases;
  Span<Decl*> members;
  bool isDefinition = false;
  bool isFinal = false;
  bool isClassConst = false;
  bool isClosure = false;         // Synthetic class standing for a lambda's closure type.
  uint8_t pack = 0;               // The #pragma pack(n) in force at its definition (C), its [[packed(n)]] (kpp); 0 for none.
  bool gnuPacked = false;         // packed by GCC's attribute (ATTR_Packed too): off Windows its bit fields are GCC's (Layout)
  // A C typedef's own alignment, GCC's aligned attribute on it (MinGW-w64's setjmp.h: `typedef __attribute__((aligned(16)))
  // struct _SETJMP_FLOAT128 { ... } SETJMP_FLOAT128;`): the class of the typedef's name the parser derives from the struct
  // (alignedTypedefOfItsStruct), its alignment the attribute's. Its layout must be C's typedef's (Layout's buildStruct).
  bool typedefAlignment = false;
  bool friendByName = false;      // A friend declaration without the keyword, `friend Belt;`: its name is found as any type's is.
  Expr* alignment = nullptr;      // `struct alignas(16) X`: the alignment written.
  // `template<class T> requires Small<T> struct S<T>`: a partial specialization matches only where it
  // holds ([temp.spec.partial.match] 2), and it takes part in the constraints' subsumption.
  Expr* requiresClause = nullptr;
  // An imported C struct or union whose body the import could not read in full (a member in a
  // construct the C parser does not read): the parser's message and the symbol of the token it
  // stopped at. A use that needs its layout is an error (codegen's classDef), never a layout without
  // the member (FreeBSD's mcontext_t without its mc_fpstate was 288 bytes, not 800).
  const char* importError = nullptr;
  uint32_t importErrorAt = UINT32_MAX;
  // How many patterns it is written in whose copies are not made yet: the generic lambdas in whose parameters, types or body it
  // stands, and the bodies of `for constexpr` (the parser's notePattern). A copy for an instance of the lambda, or for an element of
  // the loop, has one fewer (InstanceCopier::leavePattern). Above 0 it depends on what the pattern leaves unbound, as a class that a
  // template's body declares (TypeTable's declaredInTemplateBody). (In the padding after importErrorAt.)
  uint32_t patterns = 0;
  LambdaExpr* lambda = nullptr;   // The lambda, for closures.
  // A class template declared in a class template (`Heap<V, Tag>::IteratorBase<Value>`): the
  // parameters its instances are made with, the enclosing template's then its own (set by the
  // resolver when it indexes the class; empty for any other class).
  Span<Decl*> instanceParams;
  // `union enum` (design.md 8.5): a tag and one live alternative. The parser desugars it to the
  // members below; the compiler adds the tag-aware operations.
  bool isTypedUnion = false;
  Decl* tagEnum = nullptr;        // the nested kpp enum `Tag` naming the alternatives (unscoped: `Property::Integer`)
  Decl* tagField = nullptr;       // the tag data member (`__tag`; the generated `tag()` returns it)
  Span<Decl*> alternatives;       // the storage member of each alternative, in tag order (inside an anonymous union)
  // `union enum U : u16 inline(N)`: an alternative larger than N bytes is kept on the heap, its
  // storage member holding the address (design.md 8.5, "inline(N)"); null: every one inline.
  Expr* inlineLimit = nullptr;
  // The members a false `when` dropped in this configuration (design.md 19): not members, but names
  // a lookup in the class stops at (Scope::absent); a data member's constructor initializers are
  // dropped with it (absentMemberInit).
  Span<Decl*> absentMembers;
  // Whether the class defines a friend function (a hidden friend, which argument-dependent lookup
  // finds): 0 not looked at yet, 1 none, 2 some. The resolver's (hiddenFriendsOf), decided once.
  std::atomic<int8_t> hiddenFriendState{0};
  // The class a `flags` declaration stands for (design.md 27, the parser's spliceFlags): each flag's name and
  // bit in the order written, a second name of a bit (`C = A`) marked alias. Empty for any other class.
  struct Flag { uint32_t name; uint8_t bit; bool alias; };
  Span<Flag> flagBits;
};
// A union enum's alternative written as an anonymous struct (`{Close, struct { Browsing browsing; }}`, design.md 8.5):
// the parser declares it in the union as the struct `__Alt_Close`, a name nobody writes, which messages, the IR and the
// debugger show as the alternative's (`U::Close`). Returns that alternative's name for such a struct's own name, else
// an empty view.
constexpr std::string_view alternativeStructPrefix = "__Alt_";
inline std::string_view alternativeStructShown(const Decl* d, std::string_view name)
{
  if (!d || d->kind != NodeKind::ClassDecl || !d->parent || d->parent->kind != NodeKind::ClassDecl ||
      !static_cast<const ClassDecl*>(d->parent)->isTypedUnion || !name.starts_with(alternativeStructPrefix))
    return std::string_view();
  return name.substr(alternativeStructPrefix.size());
}
struct EnumeratorDecl : Decl { uint32_t name; Expr* value = nullptr; };
struct EnumDecl : Decl
{
  QualifiedName name;
  bool isClass = false;
  bool isDefinition = false;
  uint32_t number = UINT32_MAX; // as ClassDecl::number: one declared in a function body, or an anonymous one
  Type* underlying = nullptr;
  Span<Decl*> enumerators;
  Span<Decl*> members; // kpp: methods inside enums.
  bool isKpp = false;  // kpp enum (values in their own brace block): count, values, str(), exhaustive switch.
  bool isExplicitType = false; // `using X = explicit u16;` (design.md 33): arithmetic and comparisons with its own type only.
  uint32_t patterns = 0;       // as ClassDecl::patterns
};
// inheritedDefault: defaultValue is another declaration's of the function, which walks it (mergeDefaultArguments).
// nameInParentheses: written `T(x)`, which C++ reads as `T x` where x names no type and as an unnamed parameter of the
// function type T(x) where it does: the walk refuses the second (walkParam). In the padding after inheritedDefault.
struct ParamDecl : Decl { Type* type; uint32_t name = UINT32_MAX; Expr* defaultValue = nullptr; bool isPack = false; bool inheritedDefault = false; bool nameInParentheses = false; };
struct FunctionDecl : Decl
{
  // braced: `m{a, b}`, args the list's elements (`m{{3, 4}}`'s one element a list); designated: `m{.x = 1}`, braced too,
  // its one argument the list itself, whose designators name m's members (in `m{{.x = 1}}` that list is m's argument).
  // base: the class itself, of an initializer that code generation makes for the base whose constructor a class inherits.
  struct CtorInit { QualifiedName member; Span<Expr*> args; bool braced; bool isPack; bool designated = false; const Ty* base = nullptr; };

  // A member function's ref qualifier (DF_RefQual says it has one): RefQualifier::LValue `f() &`,
  // which an lvalue object calls, RValue `f() &&`, which an rvalue one does ([over.match.funcs] 4).
  // Two overloads of one parameter list differing in it are two functions.
  enum class RefQualifier : uint8_t { None, LValue, RValue };

  // Each field of four bytes follows a span, into its 4 bytes before the next pointer, and the bytes come last: no padding.
  Type* returnType = nullptr; // Null for constructors, destructors, conversion operators.
  QualifiedName name;
  Span<Decl*> params; // ParamDecl*
  // The token of the `explicit` or `implicit` written on it (UINT32_MAX: neither), where a message's fix points
  // (design.md 23e). `implicit(cond)` is kept as explicitCondition `!(cond)`, with DF_Implicit and DF_Explicit.
  uint32_t conversionMark = UINT32_MAX;
  Type* trailingReturn = nullptr;
  Stmt* body = nullptr;
  Span<CtorInit> ctorInits;
  // GCC's target attribute (`__attribute__((target("sse4.1,avx2")))`), the instruction sets the function's code may use:
  // its text interned, UINT32_MAX for none. The code generator gives them to the function as its LLVM features
  // (Emitter::targetFeatures).
  uint32_t target = UINT32_MAX;
  Expr* requiresClause = nullptr;
  Expr* condition = nullptr; // conditional(expr): calls compile to nothing while expr is false.
  Expr* explicitCondition = nullptr; // explicit(expr): explicit only while expr (a template parameter, usually) is true.
  Expr* noexceptCondition = nullptr; // noexcept(expr): noexcept only while expr is true (`noexcept(false)`, `noexcept(isNothrowMoveConstructible<T>)`).
  // override(expr), with DF_Override: overrides where expr is true, and nothing where it is false (`override(std::isBaseOf<Base, T>)`,
  // design.md 23b): each instance of its class template says which (saysVirtual, Impl::virtualIn).
  Expr* overrideCondition = nullptr;
  // `Pair<int, Mode> five(a, m);` at namespace scope: the names as expressions. The resolver makes
  // the declaration an object constructed from them when they are variables (design.md rule 2).
  Span<Expr*> objectArgs;
  // A function at file or class level with a body: the tag its lambdas' closures and the classes and enumerations numbered in it
  // are named by (the parser's beginNumbering: its file's tag and its header's tokens), each numbered in it, so that what another
  // function of the file gains or loses renumbers none of them; 0 for any other function.
  uint32_t numberingTag = 0;
  // An instantiation's own copy (ATTR_InstanceCopy): a hash of its arguments as printed, as a lambda
  // type's instance mark is, which the names of its local classes carry (TypeTable.cpp), so that two
  // instances' InnerSetupHelper are two names in every run.
  uint64_t instanceMark = 0;
  // A C header's asm label, the symbol the function links as (macOS's stdio.h: `FILE* freopen(...)
  // __asm("_freopen")`, glibc's __REDIRECT): its interned text, UINT32_MAX for none.
  uint32_t asmLabel = UINT32_MAX;
  // Test code (design.md 8.7): 1 a declaration, a test's own body or what the parser wrote around
  // it, 2 a test function's body, which starts with a __KppTestFrame.
  uint8_t testCode : 4 = 0;
  // `template<typename T> requires Small<T> int Box<T>::size() requires (...)`: how much of requiresClause the header of the
  // class writes, which is the class's constraint and none of the member's: 0 nothing, 1 all of it, 2 the left side of the
  // conjunction it is.
  uint8_t classRequires : 4 = 0;
  // GCC's returns_twice attribute on a C function (MinGW-w64's setjmp.h: `int __attribute__ ((__nothrow__,
  // __returns_twice__)) __intrinsic_setjmpex(jmp_buf _Buf, void *_Ctx);`): a call returns twice, as of the names clang
  // knows (codegen's returnsTwice).
  bool returnsTwice = false;
  // GCC's constructor attribute on the definition of a function of the program (`static __attribute__((constructor)) void
  // check()`): run at startup before its file's globals are built.
  bool constructorAttribute = false;
  // GCC's weak attribute (design.md 5, "GCC's `weak` attribute"): a declaration whose address is null where neither the program
  // nor the link has a definition; a definition that a C library's of the name replaces. On one declaration of a C function
  // it is every one's (checkCFunctionTypes).
  bool weak = false;
  bool runsAtStartup() const { return this->constructorAttribute || (this->attributes & ATTR_Startup) != 0; }
  // `Flow(); ... Flow::Flow() = default;`: a declaration in its class that a definition after it defaults, which the
  // index makes DF_Default too (GlobalScope::settleDefaulted), its body the implicit one's; but it is user-provided, as C++
  // has it ([dcl.fct.def.default] 5): never trivial, its exception specification its own (defaultedWhereDeclared).
  bool defaultedOutOfLine = false;
  // The `template<>` headers before its last header ([temp.expl.spec] 15, 16: an explicit specialization has one for each
  // instance of a class template that its qualifier names, and one more for a member template's), and whether what it
  // specializes is a member template: `template<> template<> int Box<int>::put(int)`, `template<> int Box<float>::put(int)` of a
  // Box<float> that is an explicit specialization itself (GlobalScope::Impl::attachOutOfLine).
  uint8_t outerSpecializations = 0;
  bool ofMemberTemplate = false;
  RefQualifier refQualifier = RefQualifier::None;
  // Whether a class or an enumeration is declared in its body, a constructor initializer or a default argument, in a lambda
  // there too (the parser's decl): the index looks in those alone for what it gives a scope (Impl::indexFunctionLocalTypes).
  bool declaresTypes = false;
  // Stands for a copy of a lambda's call operator (LambdaExpr::instanceFunction): written in what its parent is.
  bool lambdaInstance = false;
  // The lambda whose call operator it stands for (LambdaExpr::ownFunction, instanceFunction). Null for a function that is written.
  LambdaExpr* lambda = nullptr;
};
// Whether a member function says itself that it is virtual, in every instance of its class: `virtual` or `override`. One that says
// `override(condition)` alone is virtual only where it overrides, which its class's bases tell (Impl::virtualIn).
inline bool saysVirtual(const Decl* d)
{
  return (d->flags & DF_Virtual) || ((d->flags & DF_Override) && !static_cast<const FunctionDecl*>(d)->overrideCondition);
}
// Defaulted where it is declared (`Flow() = default;` in its class): not user-provided, so trivial where the implicit one
// would be, its exception specification the implicit one's. One that a definition after it defaults is user-provided
// (FunctionDecl::defaultedOutOfLine), though its body is the implicit one's too.
inline bool defaultedWhereDeclared(const FunctionDecl* f) { return (f->flags & DF_Default) && !f->defaultedOutOfLine; }
struct VariableDecl : Decl
{
  Type* type = nullptr; // Type of the first declarator; others share the base type with their own declarator.
  QualifiedName name;
  Expr* init = nullptr;
  bool bracedInit = false;
  bool parenthesizedInit = false; // An init-capture's `[x(v)]`, which initializes directly, as `[x{v}]` does.
  // A hidden `auto&& a = get<i>(e)` that a tuple-like structured binding names (the resolver's
  // tupleBindings); the binding's name node in the object's list points at it (resolved).
  bool tupleBinding = false;
  // A typed union's alternative of type void (`{Stop, void}`, design.md 8.5): no value, its storage an empty class of the
  // union's own (`__Void`), its descriptor's type (`a.type`) void.
  bool voidAlternative = false;
  // GCC's weak attribute, as FunctionDecl::weak.
  bool weak = false;
  // A static local's number in the function at file or class level it is written in, or another local's among those of its name there,
  // which its storage's name carries, not its place (Emitter::staticLocalName; Emitter::localName, for a constant that code outside
  // its function reads). UINT32_MAX: none.
  uint32_t number = UINT32_MAX;
  Expr* bitfield = nullptr;
  Span<Expr*> structuredBindings; // NameExpr* for `auto [a, b] = ...`
  Expr* alignment = nullptr; // alignas(N) on the variable or data member
  // A variable template's (`template<class T> requires Small<T> constexpr int v<T*> = 1;`): a partial
  // specialization matches only where it holds, and a use of the primary must satisfy it.
  Expr* requiresClause = nullptr;
};
// A class's, an enumeration's or a local variable's number (ClassDecl::number, EnumDecl::number,
// VariableDecl::number); UINT32_MAX for any other declaration. A class's or an enumeration's numbered in the body of a
// function at file or class level has NumberInFunction set: its number is in that function (FunctionDecl::numberingTag).
constexpr uint32_t NumberInFunction = 0x80000000u;
inline uint32_t numberOf(const Decl* d)
{
  switch (d->kind)
  {
    case NodeKind::ClassDecl: return static_cast<const ClassDecl*>(d)->number;
    case NodeKind::EnumDecl: return static_cast<const EnumDecl*>(d)->number;
    case NodeKind::VariableDecl: return static_cast<const VariableDecl*>(d)->number;
    default: return UINT32_MAX;
  }
}
inline void setNumber(Decl* d, uint32_t number)
{
  if (d->kind == NodeKind::ClassDecl)
    static_cast<ClassDecl*>(d)->number = number;
  else if (d->kind == NodeKind::EnumDecl)
    static_cast<EnumDecl*>(d)->number = number;
  else if (d->kind == NodeKind::VariableDecl)
    static_cast<VariableDecl*>(d)->number = number;
}
// A constructor's initializer of a data member of cls (its definition) that a false `when` dropped:
// it exists exactly when the member does (design.md 19), so it does not either.
inline bool absentMemberInit(const ClassDecl* cls, const FunctionDecl::CtorInit& init)
{
  if (!cls || cls->absentMembers.empty() || init.member.parts.size() != 1 || init.member.global)
    return false;
  uint32_t name = init.member.parts[0].symbol;
  bool absent = false;
  for (const Decl* a : cls->absentMembers)
    absent = absent || (a->kind == NodeKind::VariableDecl && !static_cast<const VariableDecl*>(a)->name.empty() &&
                        static_cast<const VariableDecl*>(a)->name.last().symbol == name);
  if (absent) // (unless a member that exists has the name: `when (!c)`'s of `when (c)`'s)
    for (const Decl* m : cls->members)
      if (m->kind == NodeKind::VariableDecl && !static_cast<const VariableDecl*>(m)->name.empty() &&
          static_cast<const VariableDecl*>(m)->name.last().symbol == name)
        return false;
  return absent;
}
struct UsingAliasDecl : Decl { uint32_t name; Type* type; };
struct UsingDirectiveDecl : Decl { QualifiedName name; };
// isPack: `using Ts::operator()...;`, the name of each element of the pack Ts.
struct UsingNameDecl : Decl
{
  QualifiedName name;
  bool isEnum = false;
  bool isPack = false;
  // The using-declaration of the same last name before it in the same block, whose functions are overloads of its own there
  // ([namespace.udecl]).
  UsingNameDecl* besideInBlock = nullptr;
};
// Whether a class's `using X::Y;` inherits a base's constructors rather than naming a member: `using Base::Base;`, or
// its last name a base class's own (`using BaseType::TFutureBase;` in a class deriving from TFutureBase<ResultType>,
// Unreal's Future.h, BaseType its alias); such a declaration is no name in the class.
inline bool inheritsConstructors(const UsingNameDecl* u, const struct ClassDecl* cls);
struct StaticAssertDecl : Decl { Expr* cond; Expr* message = nullptr; };
// The template parameters a class's instances are made with: a nested class template's instanceParams, a template's own, or,
// for a class that is no template, those of the template it is nested in.
inline Span<Decl*> instanceParamsOf(Decl* cls)
{
  for (Decl* d = cls; d && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl); d = d->parent)
  {
    if (d->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(d)->instanceParams.empty())
      return static_cast<ClassDecl*>(d)->instanceParams;
    if (!d->templateParams.empty())
      return d->templateParams;
  }
  return {};
}
struct MacroDecl : Decl { uint32_t name; uint32_t endToken; };
struct ErrorDecl : Decl { uint32_t endToken; };
struct EmptyDecl : Decl {};
// `template<typename... Ts> Overload(Ts...) -> Overload<Ts...>;`: class template argument deduction
// from arguments of these parameter types gives target (DF_Explicit: not for copy-initialisation).
struct DeductionGuideDecl : Decl { QualifiedName name; Span<Decl*> params; Type* target = nullptr; Expr* requiresClause = nullptr; };
// An explicit instantiation ([temp.explicit]), which declares nothing. A class's, `template struct Registry<i32>;`: type names
// the instance, whose static data members are built at startup; a static data member's, `template i32 Registry<i32>::loaded;`:
// variable names it, type is the type written before it. A function's asks for nothing, as the whole program is compiled
// together and what is used is instantiated: neither.
struct ExplicitInstantiationDecl : Decl
{
  Type* type = nullptr;
  Expr* variable = nullptr; // (a NameExpr)
};
struct AsmDecl : Decl {};
struct FriendDecl : Decl { Type* type; Decl* decl; };
// extern "C" import "header.h"; (pathToken: the string token), or with isDefine `extern "C" define NAME;` or
// `extern "C" define NAME = value;` (pathToken: NAME, the value its tokens after `=` to endToken's `;`), design.md 5.
struct ImportDecl : Decl { uint32_t pathToken; bool isDefine = false; };

inline bool inheritsConstructors(const UsingNameDecl* u, const ClassDecl* cls)
{
  const QualifiedName& n = u->name;
  if (n.parts.size() < 2 || n.last().special != 0)
    return false;
  if (n.last().symbol == n.parts[n.parts.size() - 2].symbol)
    return true;
  if (cls)
    for (const ClassDecl::Base& b : cls->bases)
      if (b.type && b.type->kind == NodeKind::NamedType && !static_cast<const NamedType*>(b.type)->name.parts.empty() &&
          static_cast<const NamedType*>(b.type)->name.last().symbol == n.last().symbol)
        return true;
  return false;
}
