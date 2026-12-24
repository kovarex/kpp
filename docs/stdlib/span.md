# Span<T, Extent>

What `std::span` converts to: a view of contiguous elements, a pointer and a count. A Span does
not own its elements; they must outlive it, and adding to or removing from the Vector it views
invalidates it as it invalidates the Vector's pointers. `Span<const T>` views elements it may not
change.

`Extent` is the count when it is fixed (`std::span<T, 3>` is `Span<T, 3>`), or `dynamicExtent`
(std::dynamic_extent, the default) for a span whose count is known only when the program runs.
`Span<T, N>::extent` is N.

Members:
- `Span()`: views nothing (a fixed extent's count stays its extent).
- `Span(T* items, ContainerSize count)`, `Span(T* first, T* last)`: those elements.
- From a Vector, an Array, a plain array (`T[N]`), a Subrange of pointers or an InitializerList whose elements are T's
  or T's less qualified (U as const U; C++'s `is_convertible_v<U(*)[], T(*)[]>`, so never a derived class's, which a
  Span of a base would step through at the base's size; an InitializerList's elements are const, so only a Span of
  const elements views them): implicit for a span of any length; for a fixed extent, explicit from a Vector, a
  Subrange or an InitializerList (whose count must be the extent), and only from an Array or a plain array of that
  count.
- From a String's characters (a Span of char or const char) or a const String's or a StringView's (a Span of const
  char), as std::span's constructor of a contiguous range takes a std::string's and a std::string_view's: implicit for
  a span of any length, explicit for a fixed extent, whose count the text's must be.
- From an object of a program's own class of contiguous elements, one whose `data()` is a pointer, whose `begin()` is
  a pointer to the same elements, and which has `end()` and `size()`, by the same rule of its elements: implicit for a
  span of any length, explicit for a fixed extent, whose count the size must be. From a temporary object only a Span
  of const elements, which views it as long as the temporary lives.
- From another Span (of U as const U, by the same rule, or of another extent): implicit when the
  count is sure to fit (to any length, or between the same fixed extent), explicit from a span of
  any length to a fixed extent.
- Deduction, as std::span's guides: `Span(vector)` is a `Span<T>` (`Span<const T>` of a const
  Vector), `Span(list)` of an InitializerList a `Span<const T>`, `Span(array)` of an Array or a
  plain array a `Span<T, N>`, `Span(p, count)` and `Span(first, last)` a `Span<T>`, `Span(text)` of a String a
  `Span<char>`, of a const String or a StringView a `Span<const char>`, `Span(object)` of a program's own class of
  contiguous elements a Span of what its `data()` points to.
- `size()`, `size_bytes()`, `empty()`; `operator[](i)`, `data()`, `begin()`, `end()` (pointers),
  `rbegin()`, `rend()` (from the last element to the first), `front()`, `back()`. Accessing an
  element out of range is a program error, not checked.
- `subspan(offset, count)`, `subspan(offset)`, `first(count)`, `last(count)`: Spans of any length
  over a part; a count of `dynamicExtent` is the rest from offset, as `subspan(offset)`.
- `element_type`, `value_type`: T; `size_type`: ContainerSize; `iterator`, `pointer`: T*.

*Differences from C++*: the elements of a program's own class are contiguous when its iterator is a pointer,
never by an iterator class's `iterator_concept`; the count is a ContainerSize (common.md); a Span of a fixed
extent stores its count like any other (two words where C++ makes it one); the subspan, first and last that
take their counts as template arguments are not provided.

# Array<T, N>

std::array: N elements of T in place, an aggregate (`Array<int, 3> a = {1, 2, 3}`, the rest
value-initialized as a C array's; `Array a = {1, 2, 3}` deduces both). `size()`, `max_size()`, `empty()`;
`[i]`, `at(i)` (OutOfRange outside [0, N)), `front()`, `back()`, `data()`; `begin()`, `end()` (pointers),
`cbegin()`, `cend()`, `rbegin()`, `rend()`, `crbegin()`, `crend()`; `fill(value)`, `swap(other)`, `swap(a,
b)`; `==`, `<=>` and what they give, by the elements in order. Tuple-like (tuple.md). `Array<T, 0>` has no
storage: `begin() == end()`, `at` always throws, `[]`, `front()` and `back()` must not be called.
`toArray(cArray)`, `toArray({a, b, c})` (std::to_array): an Array of the elements, copied, or moved from an
rvalue array, each copy- or move-constructed in its place as std::to_array's is (an element type with no default
constructor or no assignment, a const member, works too).
