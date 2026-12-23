#pragma once
// Compile-time values and what literals, operators and conversions make of them (design.md,
// "Compile-time evaluation: one interpreter"). The type checker's evaluator and the code
// generator's compute with these, so that the two cannot disagree on a constant.
#include "InlineVector.hpp"
#include "lexer.hpp"
#include "TypeTable.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The way to a part of a compile-time value from the whole, outermost first: an Object's parts are indexed (bases, then data
// members, or elements).
using ConstPath = InlineVector<size_t, 6>;

// What an Address or a MemberPointer value names. Made once and shared, never changed.
struct ConstTarget
{
  bool operator==(const ConstTarget&) const = default;

  // Address: a variable of static storage (a global, a static member, a static local) or a
  // function. MemberPointer: a non-static data member or member function.
  Decl* decl = nullptr;
  // Address: the class template instance decl is a member of (`Table<int>::rows`, a member
  // function of `Box<float>`), null for a member of a class that is no template and for anything
  // else. MemberPointer: the class it points into, always (`Point` of `&Point::y`). Address
  // without a decl or storage: the closure type of a lambda with nothing in its brackets, whose
  // function it is (a lambda as a pointer to function, the code generator's lambdaThunk), or a
  // class object given as a template argument (TypeTable::objectValue), whose address it is
  // (`name.text` of `template<Text name>`: an lvalue, one object for each value, [temp.param] 8).
  const Ty* owner = nullptr;
  // A function template's own arguments (`&convert<int>`), parameter to argument; the function of a lambda written
  // outside any function, the arguments of the template instance that made its closure, none if no instance did.
  std::vector<std::pair<Decl*, const Ty*>> args;
  // Address of a variable: the part of its value it points at, as an Object's parts are indexed
  // (bases, then data members, or elements), outermost first; empty for the whole variable. The
  // last index may be one past an array's end.
  ConstPath path;
  // Address: one of the evaluation's own objects (a local, a parameter, a temporary) by its serial,
  // decl then null. Only the interpreter reads one: an evaluation whose result holds it is no
  // constant.
  uint64_t storage = 0;
};

#include "ConstValue.hpp"

// The bytes a narrow string literal token stands for (escapes, raw strings, u8), its prefix, its
// quotes and a suffix after them (`"text"sv`) left out; false for a wide one (L, u, U) or one it cannot read.
bool decodeNarrowString(std::string_view spelling, std::string& out);

// The code units of the string literal whose adjacent tokens begin at one, without its terminating zero: the one reader of
// the checker, the compile-time evaluator and the code generator.
struct StringLiteralUnits
{
  size_t size() const { return this->unit->bits == 8 ? this->narrow.size() : this->wide.size(); }

  const Ty* unit = nullptr;   // char, char8_t, char16_t, char32_t or wchar_t
  std::string narrow;         // the units of 8 bits
  std::vector<uint32_t> wide; // those of 16 or 32
};
// Its units' type: by the prefix of whichever of its tokens has one (`"%" L"d"` is wide, [lex.string]).
const Ty* stringLiteralUnit(TypeTable& types, std::string_view text, const std::vector<Token>& tokens, uint32_t first);
// nullopt for a literal that cannot be read, why then the escape that is none (no digits, `\N{...}`) or is more than one of
// its characters holds.
std::optional<StringLiteralUnits> stringLiteralUnits(TypeTable& types, std::string_view text, const std::vector<Token>& tokens, uint32_t first,
                                                     std::string* why = nullptr);

enum class ConstMode : uint8_t
{
  // A context needs the constant (a template argument, an array bound, static_assert, if
  // constexpr): a signed overflow fails it, as in C++.
  Required,
  // The code generator folding a run-time expression: signed arithmetic wraps, as the emitted
  // code's does, and a shift count is taken modulo the width, as at run time; what the
  // emitted code leaves undefined (a division by zero) is no constant.
  Fold,
};

// What the code generator lends the checker's evaluator when it asks for a constant
// (GlobalScope::evaluate): its arithmetic mode (Fold: signed arithmetic wraps, as the emitted code
// does), the integer type it stores an enumeration in, and its layouts (exact: bit fields, empty
// bases), which are what `sizeof`, `alignof` and `offsetof` are there.
struct ConstHooks
{
  ConstMode mode = ConstMode::Fold;
  std::function<const Ty*(const Ty*)> underlying;
  std::function<std::optional<int64_t>(const Ty*, bool alignment)> layout;
  // The byte offset of data member m (a VariableDecl) in an object of class t, which may declare it
  // in a base; nullopt when t has no such member.
  std::function<std::optional<int64_t>(const Ty* t, Decl* m)> offset;
  // Each function body the evaluation runs (the definition it is written in, and a template instance's
  // copy it runs: GlobalScope's constInstanceBody): the code generator's text then depends on that body,
  // and an incremental build emits it again after an edit of it; an instance's errors count as an
  // emitted function's do, as C++ instantiates a function a constant evaluation calls.
  std::function<void(const FunctionDecl*)> ran;
  // Each constant's initializer the evaluation reads (a namespace's or a class's constant, by its definition: GlobalScope's
  // constValueOfDecl): the code generator's text then depends on it as on a body it ran, and an incremental build emits it
  // again after an edit of the initializer. So for an enumerator of a class template's instance whose written value it takes, which
  // is typed for the instance.
  std::function<void(const Decl*)> read;
  // Each variable template's value the evaluation takes (GlobalScope's variableInstanceValue, computed or kept): the
  // definition the arguments pick (the primary or a specialisation), the arguments of its parameters (and of the classes'
  // around a member template), and the value. The code generator's text then holds that value, which an edit of what
  // computing it read can change (a name it looked up, a class's member list, a layout) with no walk of the code holding it
  // having read any of that (where code only names `isSmall<Holder>`, its walk takes its type): a compile server's build
  // looks it up again (GlobalScope::keptVariableTemplateValue), and computes an object's again (variableTemplateValueFor).
  std::function<void(VariableDecl* source, const std::vector<std::pair<Decl*, const Ty*>>& args, const ConstValue& value)> variable;
  // Each built-in trait's value the evaluation takes (GlobalScope's traitValue, computed or kept: `isNothrowDefaultConstructible<
  // After>`, and the traits computing it asks, nothrowDefaultConstruction of each member's type): its name, its arguments and
  // the value. As a variable template's, the code generator's text then holds that value, which an edit of what computing it
  // read can change (a class's member list, a member's type, a constructor's noexcept) with no walk of the code holding it
  // having read any of that: a compile server's build looks it up again (GlobalScope::keptTraitValue).
  std::function<void(std::string_view name, const std::vector<const Ty*>& args, bool value)> trait;
  // Each copy of a template instance's code, no function's, that the evaluation uses (GlobalScope's Impl::useCopy): a default
  // argument that it evaluates for a call (the parameter of the instance's copy), an initializer of an instance's variable that it
  // reads (InitializerRead), a generic lambda's body that it runs for a call's arguments: what is wrong in it counts then, as in
  // an instance's function that the evaluation runs (ran).
  std::function<void(const void* copy)> used;
  // What is evaluated is the data of a global or of a static local that needs no constant expression (none constexpr): there a
  // pointer cast to another type is a value (ConstValue's Cast), in place before any startup code runs, as g++ and clang++
  // have it.
  bool data = false;
};

// The operator of a unary or binary expression (its op and isKeyword), `and`, `not` and `bitor`
// written as words included.
std::optional<P> constOperator(uint32_t op, bool isKeyword);
// Whether a binary operator computes a value of scalars (an assignment, a member pointer access
// does not).
bool isConstBinaryOperator(P op);

#include "ConstArith.hpp"
