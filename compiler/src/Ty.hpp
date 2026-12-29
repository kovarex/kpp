#pragma once
// A canonical type (Ty) and its kinds. Every distinct type exists exactly once in the TypeTable, so type equality is
// pointer equality and two threads that build the same type (e.g. the same template
// instantiation) get the same object. Qualifiers are part of the type: `const int` and `int`
// are different Ty objects that share nothing but their kind.
#include "Ast/Ast.hpp"
#include <cstdint>
#include <string>

enum class TyKind : uint8_t
{
  Void,
  Bool,
  Char,    // bits = 8/16/32, isUnsigned; count = 1 marks wchar_t (TypeTable::wcharType): a type of its own beside
           // char16_t and char32_t, as wide and as signed as the target's C wchar_t
  Int,     // bits = 8/16/32/64, isUnsigned; count = 1 marks C's `long` (TypeTable::longType): a type of its
           // own beside int and long long, as wide as the target's C long
  Float,   // bits = 32/64
  Nullptr,
  Pointer, // inner
  LRef,    // inner
  RRef,    // inner
  Array,   // inner, count (0 = unknown bound, unless value = 1: a bound of 0 written, `T[0]`, the GNU extension clang takes, a
           // type of its own beside `T[]`: TypeTable::array's zeroBound); decl = the parameter N of a template's `T[N]`
           // (TypeTable::dependentArray), args[0] = a bound that its parameters compute (TypeTable::computedArray)
  Function,// inner = result, args = parameters, variadic; count: bit 0 C's calling convention, bit 1 noexcept,
           // bits 2 to 5 a member function's qualifiers (TypeTable::function);
           // decl = the bool template parameter N of `noexcept(N)`, a pattern (TypeTable::function)
  Class,   // decl = ClassDecl (definition if known), args = template arguments (empty for non-templates);
           // count = 1 marks a brace list argument (TypeTable::braceList), whose value then holds the members its
           // elements name, if any (`{.x = 1}`, TypeTable::designatorsOf)
  Enum,    // decl = EnumDecl
  Param,   // decl = TemplateParamDecl: dependent on a template parameter
  DependentMember, // inner = a dependent type, value = a member's symbol: `T::Unit`, resolved when T is substituted;
                   // count = 1 marks a type trait applied to it instead, value the trait's symbol: `std::RemoveReference<T>`,
                   // applied when T is substituted (TypeTable::dependentTrait)
  Lambda,  // inner = return type (null if unknown), args = parameters; decl = the LambdaExpr owner (unused); count: 1 +
           // the element of a pack expansion's pattern the closure is made for, 0 for none (TypeTable::lambda)
  MemberPointer, // inner = member type, decl = owning class decl (may be null)
  Auto,    // Placeholder inside a declared type, replaced by deduction.
  Pack,    // args = the types a parameter pack was deduced to.
  Value,   // A non-type template argument: inner = its type, value = the constant.
  Member,  // A data member as a compile-time value (reflection, design.md 8.3): decl = its VariableDecl,
           // inner = its type in the class's instantiation, args[0] = the class type.
  Vector,  // SIMD vector: inner = element type (Float or Int), count = lane count (e.g. 4 for <4 x float>)
  Unknown, // Could not be determined; reason is tracked in the statistics, not in the type. count > 0: an argument that names several
           // functions, or a function template, while its call's function is chosen (TypeTable::functionSet); value = 1: an argument
           // of a concept that does not form (TypeTable::refused)
};

struct Ty
{
  bool isReference() const { return kind == TyKind::LRef || kind == TyKind::RRef; }
  bool isArithmetic() const { return kind == TyKind::Bool || kind == TyKind::Char || kind == TyKind::Int || kind == TyKind::Float; }
  bool isScalar() const { return isArithmetic() || kind == TyKind::Enum || kind == TyKind::Pointer || kind == TyKind::MemberPointer || kind == TyKind::Nullptr; }
  bool isIntegral() const { return kind == TyKind::Bool || kind == TyKind::Char || kind == TyKind::Int || kind == TyKind::Enum; }
  bool isKnown() const { return kind != TyKind::Unknown; }
  bool isFunctionSet() const { return kind == TyKind::Unknown && count > 0; } // TypeTable::functionSet
  bool isRefused() const { return kind == TyKind::Unknown && value == 1; }    // TypeTable::refused
  bool isBraceList() const { return kind == TyKind::Class && count == 1; }
  bool isLong() const { return kind == TyKind::Int && count == 1; } // `long` or `unsigned long`
  bool isWchar() const { return kind == TyKind::Char && count == 1; } // wchar_t
  bool isCConvention() const { return kind == TyKind::Function && (count & 1); } // TypeTable::function's cConvention
  bool isNoexcept() const { return kind == TyKind::Function && (count & 2); }    // TypeTable::function's noexcept
  uint8_t memberQualifiers() const { return kind == TyKind::Function ? uint8_t(count >> 2) : uint8_t(0); } // TypeTable::function's
  bool isObjectValue() const { return kind == TyKind::Value && count == 1; }     // TypeTable::objectValue
  // A function as an argument (TypeTable::functionValue): the class template's instance whose static member it is, or null; and of
  // a function template's instance the template's own arguments, one for each of its parameters, a pack's a Pack.
  const Ty* functionInstance() const { return kind == TyKind::Value && (count & 2) && !args.empty() ? args[0] : nullptr; }
  Span<const Ty*> functionArguments() const
  {
    const uint32_t before = count & 2 ? 1 : 0;
    return kind == TyKind::Value && (count & 4) ? Span<const Ty*>{args.data + before, args.count - before} : Span<const Ty*>{};
  }
  bool isUnboundClosure() const { return kind == TyKind::Lambda && variadic; }   // TypeTable::lambda's unbound
  bool isZeroBound() const { return kind == TyKind::Array && value == 1; } // `T[0]` (TypeTable::array's zeroBound)
  // An array of no bound: `T[]` (not `T[0]`, nor one whose bound a template's parameters decide, `T[N]`, `T[i32(sizeof(T))]`).
  bool isUnboundedArray() const { return kind == TyKind::Array && count == 0 && value == 0 && !decl && args.empty(); }
  const Ty* computedBound() const { return kind == TyKind::Array && !args.empty() ? args[0] : nullptr; } // TypeTable::computedArray's
  bool isDependentTrait() const { return kind == TyKind::DependentMember && count == 1; } // TypeTable::dependentTrait
  bool isAppliedMember() const { return kind == TyKind::DependentMember && count == 2; } // `T::template With<U>`: args are its arguments
  bool isMemberTemplate() const { return kind == TyKind::DependentMember && count == 3; } // `Take<T::template With>`: TypeTable::memberTemplate
  // One element of a template's pack that is not bound, of known place and number (TypeTable::element): 1 + its place is count, value how
  // many the pack has.
  bool isElement() const { return kind == TyKind::Param && count != 0; }
  // The template parameter that this type itself names, beside those of inner and args: a parameter's own type, `T[N]`, `void () noexcept(N)`.
  Decl* namedParam() const { return kind == TyKind::Param || kind == TyKind::Array || kind == TyKind::Function ? decl : nullptr; }

  TyKind kind;
  uint8_t bits = 0;
  bool isUnsigned = false;
  bool isConst = false;
  bool isVolatile = false;
  bool variadic = false;
  // A class template's instance: how many instances it is below through their bases, the deepest seen
  // (GlobalScope::Impl::directBases). No part of the type's identity. Written from several threads, through atomic_ref.
  mutable uint16_t instanceBases = 0;
  uint32_t count = 0;
  // Whether the type depends on a template parameter, with none bound (TypeTable::isDependent): 0 not worked out yet, 1 no,
  // 2 yes. No part of the type's identity. Written from several threads, through atomic_ref.
  mutable uint8_t dependence = 0;
  // Whether something has looked into this instance of a class template (TypeTable::lookInto): 0 nothing yet, 1 yes, 2 it is no
  // instance. No part of the type's identity. Written from several threads, through atomic_ref.
  mutable uint8_t lookedInto = 0;
  // In a list of arguments (a class's, a template template parameter's, a function type's parameters): the expansion of a pattern
  // whose packs are not bound, the `Opt<Ts>...` of `Row<Opt<Ts>...>`, which stands for an argument per element: the pattern with
  // this mark (TypeTable::expansion). A pack's parameter has it, as `Ts...` (TypeTable::param); without it, it is an element of the
  // pack, what the pack's name is in an expansion's pattern: `Row<Pair<Ts, Row<Ts...>>...>` holds both.
  bool isExpansion = false;
  // Whether an unknown type is anywhere in the type (GlobalScope::Impl::mentionsUnknown): 0 not worked out yet, 1 none, 2 one is;
  // and in the next two bits the same where a draft counts as one. No part of the type's identity. Written from several threads,
  // through atomic_ref.
  mutable uint8_t unknownIn = 0;
  // A class: whether its bases, and theirs, come to an end (GlobalScope::Impl::basesEnd, BasesEnd): 0 not worked out yet. No part of
  // the type's identity. Written from several threads, through atomic_ref.
  mutable uint8_t basesEnd = 0;
  // A class: 1 once its own base clause is found to depend on it (GlobalScope::Impl::clauseAsksItself), which stays. No part of the
  // type's identity. Written from several threads, through atomic_ref.
  mutable uint8_t asksItself = 0;
  int64_t value = 0; // Value kinds; a brace list's designators (TypeTable::designatorsOf)
  const Ty* inner = nullptr;
  Span<const Ty*> args;
  Decl* decl = nullptr;
  // The types made from this one, kept once the table has made them (TypeTable::pointer, lref, rref, qualified with
  // const alone, unqualified): the next ask is a load, where interning hashed the type and looked it up again (half of
  // the interning's time in the game's debug build went to these). Null until made. No part of the type's identity.
  // Written from several threads, through atomic_ref; a copy of the type holds none (they are the original's, and the
  // copy reads none of them while another thread may write one).
  struct Derived
  {
    Derived() = default;
    Derived(const Derived&) {}
    Derived& operator=(const Derived&) { return *this; }

    const Ty* pointer = nullptr;
    const Ty* lref = nullptr;
    const Ty* rref = nullptr;
    const Ty* constQualified = nullptr;
    const Ty* unqualified = nullptr;
    // A class: its direct bases as they are kept (GlobalScope::Impl::DirectBases), null until then and once an edit forgets them. Each
    // lookup in a class asks for them, on every thread, and a lock, though shared, has all of them write one line of memory in turns.
    const void* bases = nullptr;
  };
  mutable Derived derived;
};

// Whether v is one of first ... last, values of the integer type t (`case first ... last:`) as the compiler holds them, in
// 64 bits: an unsigned 64-bit type's from 2^63 on are negative there. (A null t: a signed one's.)
inline bool inValueRange(const Ty* t, int64_t first, int64_t last, int64_t v)
{
  return t && t->isUnsigned ? uint64_t(first) <= uint64_t(v) && uint64_t(v) <= uint64_t(last) : first <= v && v <= last;
}
