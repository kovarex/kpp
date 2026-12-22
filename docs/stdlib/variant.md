# Variant

One value, of one of a list of types (std::variant): `Variant<Span<T>, const T*>`. A program writes a typed union for it
(`union enum`, design.md 8.5), whose alternatives have names and which a `switch` reads. A Variant is for the
alternatives that no typed union can be declared for: a template's or a pack's types. The converter writes one for such
a std::variant alone, and for a std::variant whose alternatives are an instance of such a template's (Blender's
`Vector<std::variant<IndexRange, Span<int64_t>>>`, passed to a function template of `Vector<std::variant<IndexRange,
Span<T>>, N>&`); every other std::variant becomes a typed union.

- Alternative I is the I-th type of `Variant<Ts...>`. The value lives in the Variant, whose size is the largest
  alternative's and the index's.
- A Variant holds one alternative, or none ("valueless") after a throw while another alternative took the place of the
  one held.
- Its copies and moves copy and move the alternative held (a source moved from keeps its alternative), and are trivial
  where every alternative's are. It is not copied where an alternative is not.
- A type that is an alternative twice is reached by its index alone.

Members:
- `Variant()`: alternative 0, value-initialized, where it has a default constructor.
- `Variant(value)` (implicit) and `= value`: the alternative of value's type, without its reference and const (an
  array's a pointer to its first element); where none has that type, the one alternative that value converts to
  implicitly (never a bool from another type). A value that several alternatives take is an error, where C++ takes the
  best conversion: write `emplace<T>(value)`.
- `= other`, `= value`: the alternative held takes the value by its own assignment when it is the same one. Otherwise it
  is destroyed and the other built in its place, by way of a temporary where making it can throw and moving it cannot:
  such a throw leaves the Variant as it was.
- `index()`: the index of the alternative held, `usize(-1)` of none; `valueless_by_exception()`; `size`, the number of
  alternatives (`variantSize<V>`).
- `holds<T>()`; `get<T>()` and `get<I>()`, a reference to the alternative (from an rvalue an rvalue reference):
  BadVariantAccess when another is held; `getIf<T>()`, a pointer to it, null when another is held.
- `emplace<T>(args...)`, `emplace<I>(args...)`: destroys the value held, then builds the alternative from args; a
  reference to it. None is held when the building throws.
- `swap(other)`: by three moves.
- `==`: the same alternative, and its values equal, or none in both. `<=>`: by the alternative's index (none before every
  other), then by the values.

The functions: `holdsAlternative<T>(v)`, `get<T>(v)`, `get<I>(v)`, `getIf<T>(&v)`, `getIf<I>(&v)` (null for a null
pointer), and `visit(visitor, v)`: the visitor called with the alternative held, as v was passed (an rvalue's as an
rvalue), its result visit's. The visitor gives one type for every alternative; BadVariantAccess when v holds none. They
take the converter's typed unions too. `Monostate`: an alternative of no value. `BadVariantAccess`: an Exception (its
what() is "bad variant access").
