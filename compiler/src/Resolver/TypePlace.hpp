#pragma once
// Part of the resolver: GlobalScopeImpl.hpp includes it inside namespace resolver_detail.

// What a written type is for: a type alone, the type of an object, or a part of a compound type. Not every type may be each of them
// (Impl::fitsRole; [basic.types.general] 9, [expr.new] 1, [dcl.ptr] 4, [dcl.ref] 5, [dcl.array] 4, [dcl.fct] 5 and 11, [dcl.mptr] 4).
enum class TypeRole : uint8_t
{
  Alone,       // an alias's, a template's argument, a function's parameter (void too, docs/design.md 8.5), ...: any type
  Object,      // a variable's or a data member's: not void, no function
  New,         // what `new` makes: not void, no reference, no function
  Pointee,     // what a pointer points to: no reference
  Referenced,  // what a reference refers to: not void
  Element,     // an array's element: not void, no reference, function or array without a length
  Result,      // a function's result: no array or function
  Member,      // a member that a member pointer points to: not void, no reference
  MemberClass, // the class whose member it is
};

// What the place of a written type takes (Walker::checkNamesType, Walker::checkRole).
struct TypePlace
{
  enum Takes : uint8_t
  {
    Type,    // a type
    Deduced, // a class template without its arguments too, which an initializer gives it (`Box b(1)`, `new Box(1)`)
    Operand, // a value too: sizeof's operand, which the parser read as a type (`sizeof(limit)`), or alignas's, read as a value (`alignas(T)`)
    Any,     // any name: a template's argument, which the parameter it is for tells (Walker::checkArgumentKinds)
  };

  Takes takes = Type;
  const char* why = nullptr; // what the error says of a base, an alias or a result (null: a declaration's, how `a * b;` reads)
  TypeRole role = TypeRole::Alone;

  // The place of what a pointer written here points to, an array's element, a function's result.
  TypePlace part(TypeRole part) const { return TypePlace{Type, this->why, part}; }
  // This place for a type of another role.
  TypePlace as(TypeRole other) const { return TypePlace{this->takes, this->why, other}; }
};
