# Text: numbers as text and the formatting pieces

Text output (design.md §14) puts a text together from pieces, one after another, with nothing parsed:
`print("Hello ", name, " you are ", age, " years old")`, `out << value << ", "`. Every type that can be
a piece has `void appendTo(String& out) const`, which writes its text at the end of `out`. This page
specifies the texts of numbers and the formatting pieces, which choose another text for a value. The
pieces are what converted printf specifiers become.

## Numbers

- An integer is its decimal digits, with a `-` before a negative one: `toString(-42)` is `-42`.
- `bool` is `true` or `false`.
- A floating value, `double` or `float`, is the shortest text that reads back to the same value of its own type: all
  its information, nothing lost. `0.1` is `0.1`, `0.1 + 0.2` is `0.30000000000000004`, `1.0 / 3` is
  `0.3333333333333333`, and the float `1.0f / 3` is `0.33333334`. With those N significant digits and the decimal
  exponent X of the first one, the form is an exponent (as C's `%e`) when X is below -4 (`1.5e-07`) or at least 16 and
  at least N (`1e+16`, `1e+21`, `1.2345678901234568e+17`), and positional otherwise (`100`, `-2.75`, `16777216`,
  `1000000000000000` for 1e15, the 17 digits `63522638825431704` as `%.17g` writes them, the float `1.5e10f` as its
  exact digits `15000000512`): C's `%.Ng`, positional below 1e16. A negative zero is `-0`; infinities are `inf` and
  `-inf`, and NaN is `nan`, on every platform.

**Difference from C++:** `std::to_string` of a floating value is `%f`, six decimals (`0.100000`). The converter writes
it as `toString(fixed(x, 6))`, which is that text exactly.

## Formatting pieces

Each is a small value whose `appendTo` writes the text described (design.md 14). None cuts a longer text. Each is what
a converted printf specifier becomes.

- `hex(x)`, `hex(x, digits)`, `hexUpper(x)`, `hexUpper(x, digits)`: an integer in hexadecimal,
  lowercase or uppercase, zero-padded to `digits`. A negative value is the bits of its own type:
  `hex(-1)` of an `int` is `ffffffff`, of a `long long` `ffffffffffffffff`, of a `short` `ffff`.
  (C's `%x`, `%08x`, `%llx`, `%X`.)
- `octal(x)`, `octal(x, digits)`: the same in base 8 (`%o`): `octal(0644)` is `644`.
- `fixed(x, decimals)`: a floating value with `decimals` digits after the point, rounded to the
  nearest and a tie to even, as C's `%.Nf`: `fixed(3.14159, 2)` is `3.14`, `fixed(2.5, 0)` is `2`,
  `fixed(0.1, 20)` is `0.10000000000000000555`.
- `significant(x, digits)`: `digits` significant digits with trailing zeros removed, an exponent
  below 1e-4 and from 1e(digits), as `%.Ng`: `significant(1234567.0, 6)` is `1.23457e+06`,
  `significant(100.0, 6)` is `100`. C's `%g` is `significant(x, 6)`.
- `scientific(x, digits)`: one digit, the point, `digits` more and an exponent of at least two
  digits, as `%.Ne`: `scientific(1234.5, 2)` is `1.23e+03`.
- `withSign(piece)`: the piece's text with a `+` before it unless it starts with `-` (C's `+` flag):
  `withSign(fixed(1.25, 1))` is `+1.2`.
- `alignRight(x, width)`, `alignRight(x, width, fill)`, `alignLeft(...)`: the text of any piece `x`
  in `width` characters, `fill` (a space by default) before it or after it (`%5d`, `%8s`, `%-8s`).
  A negative width is that many characters aligned left, as printf's `*` width taken from an
  argument: `alignRight(7, -4)` is `7   ` (`printf("%*d", -4, 7)`).
- `zeroPadded(x, width)`: the text of `x` zero-padded to `width` after its sign (C's `0` flag):
  `zeroPadded(-5, 4)` is `-005`, `zeroPadded(withSign(3), 4)` `+003`. An infinity or a NaN is padded with spaces
  before it, as the flag does: `zeroPadded(fixed(-inf, 2), 8)` is `    -inf`.
- `address(p)`: a pointer as 16 uppercase hexadecimal digits, no prefix, as MSVC's `%p`. It and
  `pointer(p)` are the only ways to print a pointer, but a pointer to C text (a char, wchar_t, char16_t or char32_t
  one): any other pointer is no piece by itself.
- `counted(text, n)`: at most n characters of a C text (`const char*`, `const wchar_t*`, `const char16_t*` or
  `const char32_t*`), fewer where its zero comes first, all of it for a negative n, as C's `%.*s`; a wide, UTF-16 or
  UTF-32 text's n code units as UTF-8, as its pointer's piece. A null text stops at a release_assert, as a C text piece
  does.

These are what a converted {fmt} field becomes where printf has no specifier for it:

- `binary(x)`, `binary(x, digits)`: an integer in base 2, zero-padded to `digits`, as `hex` writes base 16 (`{:b}`,
  `{:08b}`): `binary(5)` is `101`, `binary(5, 8)` `00000101`. A negative value is the bits of its own type, as
  `hex`'s: `binary(-1)` of an `i8` is `11111111`, where {fmt} writes `-1`.
- `pointer(p)`: a pointer as {fmt} writes one (`{}` of a `void*`, `fmt::ptr(p)`): `0x` and its lowercase
  hexadecimal digits from the first that is not 0, on every platform: `0x7ffd5e8c0a10`, `0x0` for null.
- `codePoints(text, n)`: at most n code points of a text (a String, a StringView, a C text), as {fmt}'s precision
  cuts a string (`{:.50s}`): `codePoints("h\xc3\xa9llo", 2)` is `h\xc3\xa9` (`hé`). Its UTF-8 is read as {fmt}
  reads it: a byte that begins no valid sequence (a continuation byte, a sequence cut short, an overlong form, a
  surrogate, a value past U+10FFFF) is one code point. A negative n throws `InvalidArgument`, as {fmt} throws for a
  negative precision; a null C text stops at a release_assert, as a C text piece does.
- `join(range, separator)`: the elements of a range, each the piece it is, with the separator between them, as
  `fmt::join`: `join(version, ".")` of a Vector holding 1, 2 and 3 is `1.2.3`. `join(range, separator,
  makePiece)`: each element the piece `makePiece(element)` makes, as a {fmt} field's options apply to each element
  of a join (`{:>3}` is `join(row, " ", [](const auto& x) { return alignRight(x, 3); })`). The range is read when
  the text is written, as any piece's object is.
- `utcTime(seconds, pattern)`: a time in UTC, as `fmt::gmtime(t)` with a field of strftime's fields writes it (time.md,
  Calendar time).

Infinities and NaN are `inf`, `-inf` and `nan` in every floating piece, on every platform.

## Appending and printing

- `out << x << y`: appends the pieces' texts to a String and returns it. It is String's only append
  of a text: String has no `+=` (design.md 14). On a temporary String it returns the String:
  `String(name) << '_'` (C++'s `std::string(name) += '_'`).
- `print(pieces...)`, `println(pieces...)` (a newline after): the text on standard output.
  `print(stream, pieces...)`, `println(stream, pieces...)`: on a C stream (`stderr`, a file `fopen`
  opened), as C++23's `std::print(FILE*, ...)`; the stream is no piece.
  `toString(pieces...)`: the text as a String. `formatTo(out, pieces...)`: the text written through
  the output iterator out a character at a time, as std::format_to writes a format's
  (`formatTo(backInserter(log), "id ", id)`), giving the iterator past the last character; out is
  no piece. `format(pattern, pieces...)`: each `{}` of the
  pattern replaced by the next piece, the pattern checked when compiling (a `{` without its `}`
  is an error), and so is a call whose pieces are not one per `{}` (`format("{} has {}", name)`:
  "FormatString does not take 1 piece: it throws LogicError("format: 2 {} for 1 piece")"); `{{`
  and `}}` are no escapes: a text with braces of its own is written in pieces.
- `a + b`, one side a String or a StringView, or both C text (string literals, char arrays, char
  pointers): a new String of both texts (`"names." + kind.str()`). A null char pointer stops at a
  release_assert.
- C text is a piece: a `const char*` or `char*` appends its text, to its first zero, as a string literal does; a null
  one stops at a release_assert. `address(p)` is its address.
- **A piece refers to its object; it is read when the text is written**, after every argument of
  the call is evaluated, as std::format reads its arguments (by reference), and unlike printf's
  copies. `println(cache.hits, " ", cache.get())`, where get() increments the mutable `hits`, prints
  the count after that get(): 3, not 2, after two earlier calls (compiler/tests/spec/classes/
  const_and_mutable). To print the value before the call, read it into a local first. C++ leaves
  the order of a call's arguments unspecified, so code relying on printf's copy for this was
  already unspecified.
