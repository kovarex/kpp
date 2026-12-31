# String

A sequence of bytes (UTF-8 code units, not checked), stored contiguously and always followed by a
zero byte, so `c_str()` is free. Like a Vector of `char` with text operations. One type: no
character-type, traits or allocator parameters.

Short strings (up to an implementation-defined length, at least 15 bytes) are stored inside the
String object itself without allocating; longer ones in a heap block.

## Invalidation

Iterators are `char*`. Pointers and references into a String (including `c_str()` and `data()`)
are invalidated by every operation that changes the String (assignment, append, insert, erase,
resize, reserve, shrink_to_fit, clear, push_back, pop_back, swap, being moved from) and by its destruction; they
stay valid across calls of const functions. *Note*: moving a String may leave its characters in
place in the source object (short strings), so pointers into a moved-from String do not follow
the move.

## Positions and npos

Indices are sizes (`ContainerSize`, common.md). Searches return the index of the match, or `npos`, the largest size
(2^64 - 1), as C++'s npos is the largest value of its size type: a search result compares with npos and with sizes as
in C++ (`min(s.find(x), s.size())` is the size when x is absent, and `s.find(x) < s.size()` is false), and as a count
npos (or any count past the end) means "to the end". Stored in an `int` it is -1 and in a `size_t` it is `SIZE_MAX`,
as C++'s are.

## Members

Construction: `String()` (empty), from a zero-terminated `const char*`, from `(const char*, count)`,
from a `[first, last)` pair of `const char*` or of any other input iterators, each element converted to char
(`String(bytes.begin(), bytes.end())` of a Vector<u8>), `(count, c)` (count copies of c), from a StringView,
`(other, pos, count)` and `(other, pos)` (up to count bytes of other from pos, all the rest without count;
OutOfRange when pos > other.size()), and from a list of chars (`{'a', 'b'}`; `String{5, 'a'}` has those two, where
`String(5, 'a')` has five). `"text"s` is a String of the literal's bytes, its zeros too (C++'s
`operator""s`, found with no `using namespace std::literals`, which kpp has none of).
Copy and move as in common.md. Assigning a char (`s = c`) makes it the whole text, one byte, as `assign(1, c)`, and
a list of chars makes them the whole text: `s = {};` empties it.

Access:
- `size()`, `length()`, `empty()`, `capacity()` (bytes that fit without allocating).
- `operator[](i)` for i in [0, size()]; index size() reads the terminating zero (writing it
  anything else is undefined). `at(i)`: throws OutOfRange when i is not in [0, size()).
- `front()`, `back()` (not empty), `data()`, `c_str()`: the bytes, zero-terminated, valid also
  for an empty String.
- `begin()`, `end()`; `rbegin()`, `rend()`: the bytes from the last to the first.

Changing (each keeps the zero terminator; appending is amortized O(added bytes) through geometric
growth; a text argument may point into this String). append, insert at an index, erase at an
index, replace and assign return the String (`return s.append(x);`, `s.append(a).append(b)`); the
forms that take a position return a position:
- `append(text)`, `append(text, count)`, `append(first, last)` (the bytes of a pointer range, or what other input
  iterators give; `insert` and `assign` the same),
  `append(count, c)`, `append(other, index, count)` (count bytes of other from index, fewer when
  other ends first), `push_back(c)`, `out << x` (any text piece, text.md; String has no `+=`).
- `insert(index, text)`, `insert(index, count, c)`, `insert(position, first, last)`: throws OutOfRange
  when index > size() (the string unchanged); index size() appends. O(size() + inserted).
  `insert(position, c)` returns the new character's position.
- `erase(index, count)`: removes count bytes from index (to the end when count is negative or
  reaches past it). Throws OutOfRange when index > size(). `erase()` removes all of them. `erase(position)`,
  `erase(first, last)` with pointers, which return where the byte after the removed ones is now.
- `replace(index, count, text)`, `replace(index, count, text, n)`: erase then insert; the text may be part of
  the string (it is the text as it was before the call). `replace(index, count, n, c)` (n copies of c),
  `replace(first, last, text)` with pointers, `replace(index, count, other, index2, n)` (up to n bytes
  of other from index2; OutOfRange when index2 > other.size()).
- `resize(n)`, `resize(n, c)`: cut to n bytes, or append zero bytes / copies of c.
- `reserve(n)`: afterwards `capacity() >= n`; `shrink_to_fit()`: the capacity down to the size (a short
  text moves into the String itself, as an empty String holds one), the text unchanged; `clear()`:
  empty, capacity stays; `pop_back()`.
- `assign(text, count)`, `assign(first, last)` (the bytes of a pointer range), `assign(text)`,
  `assign(other)`, `assign(count, c)`, `assign(other, index, count)` (up to count bytes of other from
  index; OutOfRange when index > other.size()): replace the contents (text may point into this String).

Searching (each returns an index or npos; `from` is where the search starts):
- `find(text, from)`, `find(c, from)`, `find(text, from, n)` (the n bytes at text): first occurrence at
  or after from. An empty text is found at from when from <= size().
- `rfind(text, from)`, `rfind(c, from)`, `rfind(text, from, n)` (the n bytes at text): the last occurrence
  starting at or before from (anywhere when from is npos or omitted). `find_first_of(set)`,
  `find_first_not_of(set)`, `find_last_of(set)`, `find_last_not_of(set)`: first/last byte that is (not) in
  set, a String's bytes (zero bytes too) or a C text's; `find_first_not_of(c)`, `find_last_not_of(c)`:
  first/last byte other than c; each takes a `from` too (set or c), as C++'s pos: the last ones search at
  or before it; and `(set, from, n)`, the set of the n bytes at set.
- `startsWith(prefix)`, `endsWith(suffix)` (kpp additions), and C++20's `starts_with(x)` and
  `ends_with(x)` of a text (a String, a StringView, a literal) or a char; StringView has the same.

Producing new strings:
- `substr(start, count)`: count bytes from start (all the rest when count is negative or runs
  past the end). Throws OutOfRange when start > size(); start == size() gives an empty String.
- `a + b` for any two of String, `const char*` (at least one String) and char.
- `copy(dest, count, pos = 0)`: copies up to count bytes from pos into dest (as many as there are)
  and returns the number copied; no terminating zero. Throws OutOfRange when pos > size(). StringView
  has the same.

`compare(other)`: negative, zero or positive as this string orders before, equal to or after
other by `<`. `compare(pos, count, other)`: the substring [pos, pos + count), count
clamped to what there is, compared so; OutOfRange when pos > size(). `compare(pos, count, text, n)` with
the n bytes at text, `compare(pos, count, other, pos2, n)` with up to n bytes of other from pos2
(OutOfRange when pos2 > other.size()). `swap(other)`: exchanges the contents.

Comparison: `==`, `!=` byte-wise with the same length; `<` byte-wise lexicographic (as unsigned
bytes), a proper prefix before the longer string; `<=>` orders the same way and gives `>`, `<=`
and `>=` (common.md). Comparison with a `const char*` treats it as its zero-terminated text, on
either side. A StringView compares the same way. String's own comparisons take a String (or an object of a class
derived from String) as it is, as C++'s function templates do: an object of another class that converts to a String
is compared by that class's own operators, and a StringView by StringView's.

Hashing: `hashOf(string)` depends on every byte.

Numbers from strings (core/StringConvert.kpp), std's functions with std's parameters:
`stoi`, `stol`, `stoul`, `stoll`, `stoull` take `(str, size_t* idx = nullptr, int base = 10)`,
`stof`, `stod`, `stold` take `(str, size_t* idx = nullptr)`. Each converts as the C runtime's
strto* function does (leading whitespace skipped, a sign, `0x` for base 16 or 0); idx, when not
null, gets the index of the first byte not converted. No conversion throws InvalidArgument
("invalid stoi argument"), a value the type cannot hold (the C runtime's ERANGE) throws OutOfRange
("stoi argument out of range"), the C++ runtime's messages; idx is then left as it was. long is
int's size, as MSVC's.

`fromChars(first, last, value, base = 10)` (std::from_chars of an integer, core/StringConvert.kpp) reads an
integer of any integer type but bool from the characters `[first, last)` without throwing: a `-` for a signed type,
then digits of the base (2 to 36; after 9 the letters, of either case) and nothing else (no whitespace, `+` or
`0x`). It returns a `FromCharsResult` (std::from_chars_result: `ptr`, `ec`, and `==`): ptr is the first character
after the digits and ec `Errc()`, and value the number; with no digit ptr is first and ec `Errc::invalid_argument`;
with a number the type cannot hold ptr is after the digits and ec `Errc::result_out_of_range`. value changes only
with `Errc()`. A base outside 2 to 36 asserts.

`toChars(first, last, value, base = 10)` (std::to_chars of an integer, core/StringConvert.kpp) writes an integer of
any integer type but bool into the characters `[first, last)`: a `-` when it is negative, then its digits in the base
(2 to 36; after 9 the lower-case letters), without leading zeros (zero is `0`) and without a terminating zero. It
returns a `ToCharsResult` (std::to_chars_result: `ptr`, `ec`, and `==`): ptr is one past the last character written
and ec `Errc()`; when the characters do not fit, ptr is last, ec `Errc::value_too_large`, and nothing is written (C++
leaves what is written then unspecified). A base outside 2 to 36 asserts.

# WString

A sequence of `wchar_t` (UTF-16 code units on Windows, not checked), what `std::wstring` converts
to: the text the Windows API takes and gives (`CreateFileW`, command lines, paths). Always followed
by a zero unit, so `c_str()` is free; stored in a heap block (no short-string storage). Indices
are sizes and searches return an index or `npos` (the largest size), as for String; iterators are `wchar_t*`,
invalidated as String's are.

Members, as String's of the same name but in units of wchar_t:
- Construction: `WString()`, from a zero-terminated `const wchar_t*` (implicit), from
  `(const wchar_t*, count)`, from a `[first, last)` pair of `const wchar_t*`, `(count, c)`, from a
  WStringView (implicit, as String's of a StringView), from a list of wchar_t; copy and move; assignment
  from a WString, a `const wchar_t*` or a list of wchar_t (`w = {};` empties it). `L"text"s` is a WString of the
  literal's units.
- Access: `size()`, `length()`, `empty()`, `operator[](i)`, `at(i)` (throws OutOfRange), `front()`,
  `back()`, `data()`, `c_str()`, `begin()`, `end()`, `rbegin()`, `rend()`. `data()` and `c_str()`
  are never null: an empty WString's point at its terminator.
- Changing: `append(text, count)`, `append(text)`, `append(other)`, `append(count, c)` (each
  returns the WString), `push_back(c)`, `pop_back()`, `<<` (a WString, a `const wchar_t*` or a
  wchar_t; no `+=`, as String), `resize(n)`, `resize(n, c)`, `reserve(n)`, `clear()`, `erase(index, count)` (returns
  the WString). A text argument may point into this WString.
- Searching: `find(text, from)`, `find(c, from)` (text: a WString or a `const wchar_t*`),
  `find(text, from, count)` (the first count units of a `const wchar_t*`),
  `rfind(c, from)`, `find_first_of(set, from)`, `find_last_of(set)`, `find_last_of(c)`.
- `substr(start, count)`: as String's. `a + b` for any two of WString, `const wchar_t*` (at least
  one WString) and wchar_t.
- `compare(other)`, `==`, `!=`, `<`, `>`, `<=`, `>=`, `<=>`: unit by unit, a proper prefix before the longer string;
  the operators with a `const wchar_t*` too, on either side. They take a WString (or an object of a class derived from
  WString) as it is, as String's do: a WStringView is compared by WStringView's.
- `hashOf(text)`, std::hash's: the same for a WStringView of the same units.

`toWString(number)` (std::to_wstring) writes a number as String's toString does: i32, u32, long, unsigned long, i64,
u64 and double. Conversions between WString and UTF-8 Strings are not part of WString: Filesystem's path makes them,
and a program may have its own.

## StringView

std::string_view's interface: a borrowed slice of bytes (`data()`, `size()`), not owning them and not
zero-terminated, valid while what it was made from is. From nothing (no bytes: `data()` is null), a
`const char*` (its zero-terminated text; a null pointer gives an empty view), `(text, count)`, a
`[first, last)` pair of `const char*` (the bytes between them, as String's pair) or a String;
`String(view)` copies it. `"text"sv` is a view of the literal's bytes, its zeros too (C++'s
`operator""sv`, as `"text"s` above). Member types as common.md's, with `iterator` and `const_iterator`
`const char*`; `npos`, the largest size. Each of String and StringView converting implicitly to the other
(C++'s string_view converts to a string only explicitly), a conditional of the two is ambiguous, an error as
C++'s of two such classes ([expr.cond] 4.3): `crashlog ? std::StringView(path) : directory()` names the type
meant (a WString and a WStringView the same).

- `size()`, `length()`, `empty()`, `max_size()`, `data()`; `[i]`, `front()`, `back()` (references to the
  bytes; not on an empty view); `at(i)` (OutOfRange outside [0, size())); `begin()`, `end()`, `cbegin()`,
  `cend()`, `rbegin()`, `rend()`, `crbegin()`, `crend()`.
- `remove_prefix(n)`, `remove_suffix(n)` (n at most size()), kpp's `removePrefix`, `removeSuffix`;
  `swap(other)`.
- `substr(start = 0, count = npos)`, a view of up to count bytes; OutOfRange when start > size().
  `copy(dest, count, pos = 0)` as String's.
- `find(x, from = 0)`, `rfind(x, from = npos)`, `find_first_of`, `find_last_of`, `find_first_not_of`,
  `find_last_not_of`, each of a view, a char, or `(text, from, count)`, the count bytes at text: the
  position, or npos. A forward search starts at from, and finds nothing past the end, an empty needle at
  from up to size(); a backward one looks at from and before it. The `_of` forms take a set of bytes.
- `contains(x)`, `starts_with(x)`, `ends_with(x)` of a view or a char; kpp's `startsWith`, `endsWith`.
- `compare(other)`, `compare(pos, count, other)`, `compare(pos, count, other, otherPos, otherCount =
  npos)`, `compare(pos, count, text, otherCount)`: as String's.
- `==`, `<=>` and what they give, as String's; `hashOf(view)` is the hash of a String of the same text.

## WStringView

std::wstring_view's interface: StringView's (above) in units of wchar_t, a borrowed slice of a WString,
a wide C text or any other wchar_t storage (core/WStringView.kpp). From nothing (no units: `data()` is
null), a zero-terminated `const wchar_t*` (implicit; a null pointer gives an empty view), `(text, count)`,
a `[first, last)` pair of `const wchar_t*` or a WString (implicit); `WString(view)` copies it (implicit, as
String's of a StringView). `L"text"sv` is a view of the literal's units, its zeros too. Member types as
StringView's with `const wchar_t*` iterators; `npos`, the largest size.

Members: StringView's of the same names and forms, a unit where StringView takes a char and a
`const wchar_t*` where it takes a `const char*`: `size()` to `crend()`, `remove_prefix`, `remove_suffix`
(kpp's `removePrefix`, `removeSuffix`), `swap`, `substr`, `copy`, `find`, `rfind`, the four `_of` forms,
`contains`, `starts_with`, `ends_with` (kpp's `startsWith`, `endsWith`), the four `compare` forms, `==` and
`<=>` and what they give. Comparisons go unit by unit, as WString's, a proper prefix before the longer view.
A view is no text piece (it has no `appendTo`, as WString has none). `hashOf(view)` is the hash of a WString of
the same units, as std::hash's of a wstring_view and a wstring are equal.

## CharTraits

`CharTraits<C>` (std::char_traits): the operations on a character type that C++'s strings and streams are
written over, for code that names them; String, WString and the views take none (core/CharTraits.kpp). C is
`char`, `wchar_t`, `char8_t`, `char16_t` or `char32_t`; another type is an error. Its members are static, and
each can be called in a constant expression:

- `char_type`: C. `int_type`: a type that holds every value of C and `eof()`: `i32` (C's int) for char,
  wint_t for wchar_t (`u16` on Windows, `u32` on Linux, `i32` on macOS, iOS and FreeBSD), `u32` for char8_t
  and char32_t, `u16` for char16_t. `comparison_category`: `strong_ordering`.
- `assign(c, d)` sets the character c to d. `eq(a, b)` is `a == b`, `lt(a, b)` is `a < b` of a char's
  unsigned char values ('a' before '\xe9') and of the other types' values.
- `compare(a, b, n)`: the first n characters at a and b, in order: negative when, at the first that differ,
  a's comes first by lt, positive when b's does, 0 when none differ.
- `length(s)`: the number of characters before the first `C()` at s.
- `find(s, n, c)`: a pointer to the first of the n characters at s that equals c, or null.
- `move(to, from, n)` writes the n characters at from to to, as if through a copy of them (the two may
  overlap), `copy(to, from, n)` the same of characters that do not overlap them, and `assign(s, n, c)` c to
  each of the n characters at s; each returns its first argument.
- `to_int_type(c)`: c as an int_type: a char's unsigned char value (`to_int_type('\xff')` is 255), and a
  char16_t's `0xffff` as `0xfffd`'s (U+FFFD), so that no char, char8_t or char16_t gives `eof()`.
  `to_char_type(i)`: i as a C, which gives back the character of `to_int_type(c)`. `eq_int_type(i, j)`:
  `i == j`.
- `eof()`: the int_type that marks the end of input: -1 for char, WEOF for wchar_t (`0xffff` on Windows,
  `0xffffffff` on Linux, -1 on the others), int_type's greatest value for char8_t, char16_t and char32_t.
  `not_eof(i)`: i, or 0 when i is `eof()`.

*Differences from C++*: `off_type`, `pos_type` and `state_type`, the types of C++'s streams, are not
provided.
