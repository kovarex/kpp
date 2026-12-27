#pragma once
// Part of the resolver: GlobalScopeImpl.hpp includes it inside namespace resolver_detail.

// What the place of a written type takes (Walker::checkNamesType).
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

  // The place of what a pointer written here points to, an array's element, a function's result.
  TypePlace part() const { return TypePlace{Type, this->why}; }
};
