#pragma once
// The table of canonical types (Ty.hpp): every type made once and shared, so that type equality is
// pointer equality, from any number of threads.
#include "Ty.hpp"
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// A debugger's spelling of types, for the names of debug information's types and functions (Codegen/DebugInfo.cpp), in force on
// a thread while a DebuggerSpelling::Scope lasts: TypeTable::toString then writes an empty parameter pack at the end of a
// class's arguments as nothing, with no comma before it (`ThreadArguments<Loader*>`, not `ThreadArguments<Loader*, >`), and a
// specialisation's class with the arguments the program names it by, where the spelling can tell them, in place of its mark
// (`SharedState<void>`, not `SharedState/spec64aaeb75_0`); a pack before another argument keeps its brackets, which tell two
// instances apart. The IR's names, which tell every two types apart, never take it.
struct DebuggerSpelling
{
  // Instance t of a specialisation: its arguments as its primary template's, in brackets (`<void>`, `<Loader*>`); empty
  // when they are not known (the mark stays).
  virtual std::string specialisationArguments(const Ty* t) const = 0;
  // A specialisation in the path of what is declared in it (a member's, a closure's): its arguments, in brackets, when the
  // specialisation names them all (a full one's); else empty.
  virtual std::string specialisationWritten(const Decl* spec) const = 0;

  struct Scope
  {
    explicit Scope(const DebuggerSpelling* spelling) : saved(current) { current = spelling; }
    ~Scope() { current = saved; }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    const DebuggerSpelling* saved;
  };
  static inline thread_local const DebuggerSpelling* current = nullptr;

protected:
  ~DebuggerSpelling() = default;
};

// A template's parameters by their places (`#1`, `#2`), in force on a thread while a ParameterPlaces lasts: TypeTable::toString then
// writes one so in place of its name, which another declaration of the template may give it (GlobalScope::signatureMark).
struct ParameterPlaces
{
  explicit ParameterPlaces(Span<Decl*> params) : params(params), saved(current) { current = this; }
  ~ParameterPlaces() { current = saved; }
  ParameterPlaces(const ParameterPlaces&) = delete;
  ParameterPlaces& operator=(const ParameterPlaces&) = delete;
  // d's place, from 1; 0 for what is no parameter of the template, and where no places are in force.
  static size_t of(const Decl* d)
  {
    for (size_t i = 0; current && i < current->params.size(); ++i)
      if (current->params[i] == d)
        return i + 1;
    return 0;
  }

private:
  Span<Decl*> params;
  const ParameterPlaces* saved;
  static inline thread_local const ParameterPlaces* current = nullptr;
};

class TypeTable
{
public:
  TypeTable();
  ~TypeTable();

  const Ty* voidType() const { return void_; }
  const Ty* boolType() const { return bool_; }
  const Ty* nullptrType() const { return nullptr_; }
  const Ty* unknown() const { return unknown_; }
  // The type of an argument that names several functions, or a function template, while the function that its call runs is chosen: the
  // k-th of the call's (GlobalScope::Impl::FunctionSet). To all else its type is not known; it is no part of another type, nor recorded.
  const Ty* functionSet(uint32_t k);
  // An argument of a concept that does not form for the arguments known around it, `Sized<typename T::Own>` of a T without an Own: an
  // atomic constraint of the concept that names its parameter is not satisfied, one that does not is judged ([temp.constr.atomic] 3). To
  // all else its type is not known.
  const Ty* refused() const { return refused_; }
  const Ty* autoType() const { return auto_; }
  // `decltype(auto)`: a placeholder whose deduced type is the expression's decltype as it is
  // (references kept), where `auto` decays it. Kind Auto, count = 1.
  const Ty* decltypeAutoType() const { return decltypeAuto_; }
  const Ty* intType(uint8_t bits = 32, bool isUnsigned = false);
  const Ty* charType(uint8_t bits = 8, bool isUnsigned = false);
  const Ty* floatType(uint8_t bits = 64);
  // C's `long` and `unsigned long` (design.md, "Types"): distinct from int and long long as in
  // C++, and as wide as the target's C long (32 bits on Windows, 64 on LP64 targets).
  const Ty* longType(bool isUnsigned = false);
  // The target's C data model: long and wchar_t 64 and 32 bits wide (lp64: Linux, FreeBSD, macOS),
  // else 32 and 16 (Windows); wchar_t unsigned on Windows and on Linux's AArch64 (wcharUnsigned).
  void setDataModel(bool lp64, bool wcharUnsigned = false)
  {
    this->cLongBits = lp64 ? 64 : 32;
    this->cWcharBits = lp64 ? 32 : 16;
    this->cWcharUnsigned = !lp64 || wcharUnsigned;
  }
  uint8_t longBits() const { return this->cLongBits; }
  uint8_t wcharBits() const { return this->cWcharBits; }
  // wchar_t: a type of its own (count = 1), never char16_t or char32_t, which have its size and on
  // Windows its sign too: as wide as the target's C wchar_t, unsigned where that is 16 bits.
  const Ty* wcharType();
  // The integer conversion rank ([conv.rank]): long long above long above int above short above
  // the 8-bit types; 0 for a type that is no integer.
  static int integerRank(const Ty* t);
  // The type an arithmetic type t (unqualified) promotes to ([conv.prom]): bool, the character types
  // and the integers narrower than int to int, but char32_t to unsigned int, as int cannot hold its
  // values; any other type (a wider integer, a floating one) is itself. Not an enumeration's: the
  // caller promotes its underlying type.
  const Ty* promoted(const Ty* t);
  // The usual arithmetic conversions ([expr.arith.conv]) of two promoted arithmetic types.
  const Ty* usualArithmetic(const Ty* a, const Ty* b);
  const Ty* sizeType() { return intType(64, true); }
  const Ty* ptrdiffType() { return intType(64, false); }

  const Ty* pointer(const Ty* pointee);
  const Ty* lref(const Ty* t);
  const Ty* rref(const Ty* t);
  // zeroBound: `T[0]`, a bound of 0 written (count 0), another type than `T[]` (Ty::isZeroBound).
  const Ty* array(const Ty* element, uint32_t count, bool zeroBound = false);
  // An array of element with like's bound, whatever that is: `const T[0]` from `T[0]`, `const T[N]` from `T[N]`.
  const Ty* arrayLike(const Ty* like, const Ty* element) { return withParts(like, element, like->args); }
  // `T (&array)[N]` in a template: an array whose bound is the constant parameter N (decl), until
  // N is known; dependent.
  const Ty* dependentArray(const Ty* element, Decl* boundParam);
  // `T[i32(sizeof(T))]` in a template's own terms, whose bound is known once T is. bound: the unknown type, or what stands for it
  // where patterns are compared (Impl::withComputedNamed).
  const Ty* computedArray(const Ty* element, const Ty* bound);
  // cConvention: the function passes a class by value as its target's C does, not as kpp does (a
  // pointer to a copy): a C function's type that takes or returns one, and such a function type a C
  // header spells (GlobalScope::Impl::withCConvention). Another type than kpp's of the same signature
  // (count = 1), so that no pointer of the one converts to the other, where a call through it would
  // pass the class as the function does not take it. It prints as `extern C int32(S8)` (no quotes: a
  // type's printed form is part of LLVM's quoted names).
  // noexcept: part of the type (C++17): `void() noexcept` is another type than `void()`, printed so, which
  // keeps two instances and overloads apart in LLVM's names. noexceptParam: the `N` of a pattern's
  // `noexcept(N)`, dependent until N is bound.
  // memberQualifiers: `void() const`, `void() &&` and the like, what a pointer to a member function's
  // type says of the function (MemberConst and the others below): `R (K::*)()` and `R (K::*)() const`
  // are two types, and neither converts to the other.
  enum : uint8_t { MemberConst = 1, MemberVolatile = 2, MemberLValue = 4, MemberRValue = 8 };
  const Ty* function(const Ty* result, Span<const Ty*> params, bool variadic, bool cConvention = false, bool isNoexcept = false, Decl* noexceptParam = nullptr,
                     uint8_t memberQualifiers = 0);
  // Another function type with what `like` says besides its result and parameters.
  const Ty* functionLike(const Ty* like, const Ty* result, Span<const Ty*> params);
  // Function type t, noexcept or not: `void()` and `void() noexcept` from each other.
  const Ty* withNoexcept(const Ty* t, bool isNoexcept);
  // Function type t with these member qualifiers.
  const Ty* withMemberQualifiers(const Ty* t, uint8_t memberQualifiers);
  const Ty* classType(Decl* decl, Span<const Ty*> args);
  // A brace list argument `{a, b}` as overload resolution sees it: InitializerList<element>, but
  // a type of its own, since it deduces only an InitializerList<P> parameter (C++: any other
  // parameter is a non-deduced context) where an InitializerList object deduces any. inner: a
  // pack of each element's type (a class the list initializes takes them one by one), or null
  // when one is not known. designators: the member each element names (`{.x = 1, .y = 2}`), UINT32_MAX
  // for one naming none, as BraceInitExpr has them; none for a list naming none. A part of the type,
  // which designatorsOf reads.
  const Ty* braceList(Decl* initializerList, const Ty* element, Span<const Ty*> elements = {}, Span<uint32_t> designators = {});
  // The members brace list `list` names (braceList's designators): a pack of values, one per element,
  // each the member's symbol, -1 for an element naming none; null for a list naming none.
  static const Ty* designatorsOf(const Ty* list);
  // `{}`: a brace list known to have no elements (an empty pack of them, its element type unknown:
  // it deduces nothing).
  const Ty* emptyBraceList(Decl* initializerList);
  // args: for an enum declared in a class template, the enclosing instance's arguments
  // (`Flag<A>::Enum` is not `Flag<B>::Enum`); none otherwise.
  const Ty* enumType(Decl* decl, Span<const Ty*> args = {});
  const Ty* param(Decl* decl);
  const Ty* param(Decl* decl, Span<const Ty*> args); // `Container<T>`: a template template parameter applied to arguments
  const Ty* dependentMember(const Ty* of, uint32_t symbol); // `T::Unit`
  const Ty* dependentMember(const Ty* of, uint32_t symbol, Span<const Ty*> args); // `T::template With<U>`
  const Ty* memberTemplate(const Ty* of, uint32_t symbol); // the template With itself, of `Take<T::template With>`
  // A built-in type trait of a dependent type, `std::RemoveReference<T>` (symbol the trait's name): the trait applied when
  // the type is substituted, as `typename std::remove_reference<T>::type` is in C++, never the type itself.
  const Ty* dependentTrait(const Ty* of, uint32_t symbol);
  const Ty* valueType(const Ty* of, int64_t value); // a non-type template argument
  // A floating value as a non-type template argument (C++20, [temp.arg.nontype]): valueType's value is its bits in
  // its own type, a float's 32 (zero-extended), a double's 64, so that two arguments are one exactly when they are
  // the same bits ([temp.type] 2.3, as clang compares them): 0.5 and 0.50 one instance, -0.0 and 0.0 two, a NaN one
  // with a NaN of its own bits only.
  static int64_t floatBits(double value, uint8_t bits);
  static double floatOfBits(int64_t raw, uint8_t bits);
  // A function as one (`template<float (*func)(float, float)>`): decl = the function; a static member function of a class
  // template, with its class's instance (Ty::functionInstance), so that each instance's function is an argument of its own; a
  // function template's instance (`&size<i16>`), with the template's own arguments (Ty::functionArguments): decl the template,
  // whatever explicit specialization gives the instance its body.
  const Ty* functionValue(const Ty* of, Decl* function, const Ty* instance = nullptr, Span<const Ty*> own = {});
  // A class object as one (`scaled<Fixed{3, 14}>`, C++20's class-type parameter): inner the class,
  // args each part's value as ConstValue's Object has them (its bases, then its data members, each a
  // value, a part of a class type an object value too); count 1 (isObjectValue).
  const Ty* objectValue(const Ty* of, Span<const Ty*> parts);
  const Ty* member(const Ty* memberType, Decl* decl, const Ty* cls); // a data member as a value (`for constexpr (auto m : members(T))`)
  // instance: a hash of the enclosing instantiation's arguments, so that a lambda written in a
  // template is a different type (with its own closure and function) in each instantiation.
  // element: for a lambda in a pack expansion's pattern, 1 + the index of the element it is made for (count), a
  // closure per element ([temp.variadic] 5), whose capture of the pack without `...` holds that element; 0 otherwise.
  // unbound: made where a template's parameter in scope is bound to nothing (Walker::inGenericTemplate), so a dependent type.
  const Ty* lambda(const Ty* result, Span<const Ty*> params, Decl* closure = nullptr, int64_t instance = 0, uint32_t element = 0, bool unbound = false);
  const Ty* memberPointer(const Ty* member, const Ty* cls); // args[0] = the class (may be a parameter), decl = its declaration
  const Ty* pack(Span<const Ty*> elements);
  // The expansion, among arguments, of a pattern whose packs are not bound (Ty::isExpansion), which may be a value that is not
  // known (`Nums<i32(sizeof(Ts))...>`), a pack of elements itself; and the pattern of an expansion, any other type itself.
  const Ty* expansion(const Ty* pattern);
  const Ty* patternOf(const Ty* t);
  // The element at index of a pack parameter that is not bound but has count elements, as the packs tell that one expansion expands
  // beside it (`Both<Ts, Us>...` of a member template with Us, in an instance of Holder<Ts...>), and all of them as a pack.
  const Ty* element(Decl* pack, uint32_t index, uint32_t count);
  const Ty* elements(Decl* pack, uint32_t count);
  // t with another inner type and other arguments, all else (its kind, declaration, qualifiers) as it has it.
  const Ty* withParts(const Ty* t, const Ty* inner, Span<const Ty*> args);
  const Ty* vectorType(const Ty* element, uint32_t count); // SIMD vector: <count x element>
  // Same type with qualifiers added (references and functions ignore them).
  const Ty* qualified(const Ty* t, bool isConst, bool isVolatile);
  const Ty* unqualified(const Ty* t);
  // Whether pointer from converts to pointer to by a qualification conversion ([conv.qual]), from != to:
  // the two similar (the same pointer and array levels down to one type), each level of to as cv as
  // from's at least, and every level above one that differs const in to. An array's cv is its
  // elements' ([basic.type.qualifier] 3), so `int (*)[2]` converts to `const int (*)[2]`, and an array
  // of a bound to one of unknown bound (C++20).
  bool qualificationConverts(const Ty* from, const Ty* to);
  // Whether a and b are alike but for the cv of each level of pointers, pointers to members and arrays ([conv.qual] 2: `i32**`
  // and `const i32* const*`, `f32[4]` and `const f32[4]`, whose const is its elements', an array of a bound and one of none),
  // which qualification conversions bring to one type.
  bool similar(const Ty* a, const Ty* b);
  // Whether a reference to an object of type to refers to one of type from itself, neither a class ([dcl.init.ref] 4,
  // reference-compatible): the same type or a similar one, no less cv than from (`const i32* const&` to an `i32*`). A reference
  // to any other type refers to a temporary converted from it.
  bool referenceCompatible(const Ty* from, const Ty* to);

  // Reference and top-level qualifier removal, as for `auto` deduction.
  const Ty* decay(const Ty* t);
  // The type a typed union's value picks its alternative by (design.md 8.5): its own, references and const
  // removed, and a function's pointer (no alternative is a function, and a function as a value is its
  // address, as `auto` takes it and std::variant's converting constructor does).
  const Ty* typedUnionValueType(const Ty* t);
  // Reference removal only.
  const Ty* stripRef(const Ty* t) const { return t && t->isReference() ? t->inner : t; }

  bool isDependent(const Ty* t) const;
  // Whether d, a class or an enumeration, is as the body of a template declares it, not the copy that an instance's body has: its members
  // or its values may name the template's parameters, which the template's own walk leaves unbound.
  static bool declaredInTemplateBody(const Decl* d);
  // Whether t is dependent on another template parameter than those of bound.
  bool isDependentBeside(const Ty* t, Span<Decl*> bound) const;
  // Whether t, a class or an enumeration, is a class template's instance or nested in one. It has arguments, or none where the
  // template's parameters are all packs that are empty there (`Row<>`, `Row<>::In`, `Row<>::Dir`): that t->args is empty does
  // not say that t is no instance, nor that its arguments are not known. (The template itself, given to a template template
  // parameter, is the same type; it is an argument there, never the type of anything.)
  static bool ofInstance(const Ty* t);
  // qualified: classes and enums with the namespaces and classes they are declared in, and a
  // local class with its number in its file (DebugInfoRenderer::LineInfo and
  // DebugVisualizationRenderer::LineInfo are two classes): what the code generator's IR names
  // are made of, which must tell every two types apart.
  std::string toString(const Ty* t, const SymbolTable* symbols, bool qualified = false) const;
  // `qualifiednameof(T)` (design.md 8.3): t as kpp source names it from anywhere, with its namespaces and enclosing
  // classes (`ActionData::BuildParameters`, `std::Vector<i32>`, `const RidingState::Direction*`). Empty, with why
  // set, for a type that has no such name (a class local to a function, a lambda's closure, an anonymous struct
  // alternative, a class nested in a class template, a function type).
  // aliasOf: a template's instance's alias to write in place of the template and its arguments (`EntityID` for
  // ID<EntityPrototype>), empty for none (GlobalScope::aliasNameOf).
  std::string sourceName(const Ty* t, const SymbolTable& symbols, std::string& why,
                         const std::function<std::string(const Ty*)>& aliasOf = {}) const;
  // The namespaces and classes d is declared in as sourceName writes them, each followed by `::` (`RidingState::`), empty
  // at the top level; empty with why set when d is declared where no name reaches it from outside (a function, a class
  // template, an unnamed class).
  static std::string enclosingSourcePath(const Decl* d, const SymbolTable& symbols, std::string& why);
  // A namespace's name as code names it, every part of a nested namespace definition (`namespace UE::Logging::Private`
  // is UE::Logging::Private, the one declaration holding the three: its `name` is the first alone); empty for an
  // unnamed one.
  static std::string namespaceName(const Decl* ns, const SymbolTable& symbols);
  size_t size() const;
  // The types made that mention no unknown one: the report's count, the same at every thread count.
  // (A lookup another thread has not finished yet answers unknown for a moment, and a type made of
  // that answer, `IntrusiveListImplementation<<unknown>, ...>` while UnitGroup's bases are resolved,
  // was made in some runs only: the count of all of them differed between -j 8 and -j 32.)
  size_t sizeWithoutUnknown(unsigned threads = 1) const;
  // Every class type with template arguments made so far, from the from-th on (in the order they
  // were made: an index into a list kept as they are interned, not a walk of every type).
  std::vector<const Ty*> classInstances(size_t from = 0);
  // The class template's instance t is looked into: a name in it, its bases, its layout. That is where C++ instantiates the class,
  // which has to be complete there, with the declarations of its members and its static_asserts ([temp.inst] 2, 3); a type that
  // only names it (`Node<T>* next;`, an argument of another's) does not. Likewise an instance's enumeration, whose members are
  // declarations as a class's are (design.md 8.4). Many ask, most of them again. True: this thread leaves it, for one of the three
  // reasons below, and nobody has looked into it yet (GlobalScope::Impl::lookInto). Until 2026-12-29 the instance whose pack, its
  // one parameter, is empty was none here, as it has no arguments: nothing checked the declarations and the static_asserts of
  // `Row<>`, SILENT.
  bool lookInto(const Ty* t)
  {
    return (t->kind == TyKind::Class || t->kind == TyKind::Enum) && !std::atomic_ref<uint8_t>(t->lookedInto).load(std::memory_order_relaxed) &&
           !lookIntoFirst(t);
  }
  static bool isLookedInto(const Ty* t) { return std::atomic_ref<uint8_t>(t->lookedInto).load(std::memory_order_relaxed) == 1; }
  // Those looked into so far, without qualifiers, from the from-th on, in the order they first were.
  std::vector<const Ty*> instancesLookedInto(size_t from = 0);
  // The instance's enumeration that this thread describes for a debugger (Emitter::debugTypeNodes), without qualifiers. That is no use
  // of it, as one that only pointers name is described too: lookInto leaves it.
  static const Ty*& described();
  // Whether this thread walks an expansion's pattern with its packs whole, for what that leaves in the nodes
  // (Walker::walkExpansionPattern): the classes it makes are none that the program names, neither the View<A, B> of `View<Ts>...` nor,
  // where the packs are empty, any class of the pattern. lookInto leaves them.
  static bool& patternWhole();
  // Whether this thread asks for a check of the compiler's own, which C++ does not make: what a value's conversion uses that the
  // code does not name (Walker::noteConversion), whether a division truncates (Walker::checkFlow). The walk has looked into each
  // class that C++ needs complete there by then, and the class of a reference that is only given on is none: lookInto leaves what
  // the check asks.
  static bool& checkAlone();
private:
  const Ty* intern(const Ty& t);
  bool lookIntoFirst(const Ty* t); // (whether anyone has looked into it now)
  struct Impl;
  Impl* impl;
  uint8_t cLongBits = 32;
  // wchar_t, and the units of L"..." and L'x': the target's C wchar_t (unsigned 16 bits, UTF-16, on
  // Windows; a signed 32-bit int, UTF-32, as glibc on x86-64, FreeBSD and macOS have it, unsigned in
  // glibc on AArch64: docs/design.md, "Targets and hosts").
  uint8_t cWcharBits = 16;
  bool cWcharUnsigned = true;
  const Ty* void_;
  const Ty* bool_;
  const Ty* nullptr_;
  const Ty* unknown_;
  const Ty* refused_;
  const Ty* auto_;
  const Ty* decltypeAuto_;
  const Ty* ints_[2][4]; // (intType's: signed and unsigned, of 8, 16, 32 and 64 bits)
};
