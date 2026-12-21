# Text: numbers as text and the formatting pieces

Text output (design.md §14) puts a text together from pieces, one after another, with nothing parsed:
`print("Hello ", name, " you are ", age, " years old")`, `out << value << ", "`. Every type that can be
a piece has `void appendTo(String& out) const`, which writes its text at the end of `out`. This page
specifies the texts of numbers and the formatting pieces, which choose another text for a value. The
pieces are what converted printf specifiers become. The one text that is parsed is a pattern known only when the
program runs (Run-time formats, below).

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
  `withSign(fixed(1.25, 1))` is `+1.2`. `withSpace(piece)`: the same with a space (C's ` ` flag).
- `minDigits(x, digits)`: an integer with zeros after its sign up to `digits` digits, as an integer conversion's
  precision (`%.4d`): `minDigits(-5, 3)` is `-005`. With 0 digits the number 0 is no text, as in C; a negative count is
  none given.
- `withPrefix(hex(x))`, of `hexUpper(x)` and `octal(x)` too: C's `#` flag, `0x` or `0X` before the digits of a value that
  is not 0, a `0` before octal ones: `withPrefix(hex(255))` is `0xff`, `withPrefix(hex(0))` `0`, `withPrefix(octal(8))`
  `010`.
- `alignRight(x, width)`, `alignRight(x, width, fill)`, `alignLeft(...)`: the text of any piece `x`
  in `width` characters, `fill` (a space by default) before it or after it (`%5d`, `%8s`, `%-8s`).
  A negative width is that many characters aligned left, as printf's `*` width taken from an
  argument: `alignRight(7, -4)` is `7   ` (`printf("%*d", -4, 7)`). The width counts the bytes of the text, as C's, and
  of a char16_t text (`const char16_t*`, counted's and wideChar's of one) its UTF-16 code units, as Unreal's printf
  counts its TCHARs: `alignRight(u"é", 3)` is two spaces and `é`, `alignRight("é", 3)` one.
- `zeroPadded(x, width)`: the text of `x` zero-padded to `width` after its sign (C's `0` flag):
  `zeroPadded(-5, 4)` is `-005`, `zeroPadded(withSign(3), 4)` `+003`. An infinity or a NaN is padded with spaces
  before it, as the flag does: `zeroPadded(fixed(-inf, 2), 8)` is `    -inf`. The zeros follow a prefix too:
  `zeroPadded(withPrefix(hex(31)), 6)` is `0x001f` (`%#06x`). A negative width aligns left with spaces (`%0*d`).
- `address(p)`: a pointer as 16 uppercase hexadecimal digits, no prefix, as MSVC's `%p`. It and
  `pointer(p)` are the only ways to print a pointer, but a pointer to C text (a char, wchar_t, char16_t or char32_t
  one): any other pointer is no piece by itself.
- `counted(text, n)`: at most n characters of a C text (`const char*`, `const wchar_t*`, `const char16_t*` or
  `const char32_t*`), fewer where its zero comes first, all of it for a negative n, as C's `%.*s`; a wide, UTF-16 or
  UTF-32 text's n code units as UTF-8, as its pointer's piece. A null text stops at a release_assert, as a C text piece
  does.
- `wideChar(x)`: one char16_t, char32_t or wchar_t as UTF-8, as C's `%lc`: a zero is no text, and a unit that is no
  character by itself (a surrogate) U+FFFD.

These are what a converted {fmt} field becomes where printf has no specifier for it:

- `binary(x)`, `binary(x, digits)`: an integer in base 2, zero-padded to `digits`, as `hex` writes base 16 (`{:b}`,
  `{:08b}`): `binary(5)` is `101`, `binary(5, 8)` `00000101`. A negative value is the bits of its own type, as
  `hex`'s: `binary(-1)` of an `i8` is `11111111`, where {fmt} writes `-1`.
- `pointer(p)`: a pointer as {fmt} writes one (`{}` of a `void*`, `fmt::ptr(p)`): `0x` and its lowercase
  hexadecimal digits from the first that is not 0, on every platform: `0x7ffd5e8c0a10`, `0x0` for null.
- `alignRightColumns(x, width)`, `alignRightColumns(x, width, fill)`, `alignLeftColumns(...)`: the text of any piece
  `x` in `width` display columns, as {fmt} counts a field's width (`{:>6}`, `{:<6}`): a wide character (East Asian wide
  or fullwidth, and the emoji {fmt} counts so) two columns, any other code point one, a byte that begins no valid
  sequence one (its UTF-8 read as `codePoints` reads it): `alignRightColumns("café", 6)` is `  café`, where
  `alignRight` counts its five bytes. A text wider than the field is not cut. The fill is a `char`, or a `StringView`
  of one code point of several bytes, one column, as {fmt} takes one (`{:\xe2\x80\x87>3}`, a figure space):
  `alignRightColumns(7, 3, "\xe2\x80\x87")` is two figure spaces and `7`.
- `codePoints(text, n)`: at most n code points of a text (a String, a StringView, a C text), as {fmt} 11's precision
  cuts a string (`{:.50s}`): `codePoints("h\xc3\xa9llo", 2)` is `h\xc3\xa9` (`hé`). Its UTF-8 is read as {fmt}
  reads it: a byte that begins no valid sequence (a continuation byte, a sequence cut short, an overlong form, a
  surrogate, a value past U+10FFFF) is one code point. A negative n throws `InvalidArgument`, as {fmt} throws for a
  negative precision; a null C text stops at a release_assert, as a C text piece does.
- `columns(text, n)`: the longest start of a text within n display columns, as {fmt} 12's precision cuts a string,
  each code point's columns as `alignRightColumns` counts them: `columns("日本語", 3)` is `日`. A negative n throws
  `InvalidArgument`; a null C text stops at a release_assert.
- `join(range, separator)`: the elements of a range, each the piece it is, with the separator between them, as
  `fmt::join`: `join(version, ".")` of a Vector holding 1, 2 and 3 is `1.2.3`. `join(range, separator,
  makePiece)`: each element the piece `makePiece(element)` makes, as a {fmt} field's options apply to each element
  of a join (`{:>3}` is `join(row, " ", [](const auto& x) { return alignRight(x, 3); })`). The range is read when
  the text is written, as any piece's object is.
- `utcTime(seconds, pattern)`: a time in UTC, as `fmt::gmtime(t)` with a field of strftime's fields writes it (time.md,
  Calendar time).

Infinities and NaN are `inf`, `-inf` and `nan` in every floating piece, on every platform.

## Run-time formats

`formatRuntime(pattern, values...)` is the text of a pattern known only when the program runs, a translated text or
one a user types, its fields filled from the values after it: `formatRuntime(translated, name, count)` with
`"{1} von {0}"` writes the count first. The grammar and the texts are {fmt}'s (`fmt::format(fmt::runtime(pattern),
...)`), written out below. A literal pattern is no run-time format: its pieces are written as they are (`format`,
`print`). `formatRuntimeTo(out, pattern, values...)` writes the same text through the output iterator out a
character at a time and gives the iterator past the last one. A pattern that does not fit its values throws
`FormatError`, a `RuntimeError` whose `what()` is one of the messages below, at the first field that does not fit, in
the pattern's order; nothing is written then, through out either.

Values:
- An integer of any type, `bool`, `char`, `f32`, `f64`, an explicit type of one of them (`using ItemIndex = explicit
  u16;`), which is its value, a text (`String`, `StringView`, a char array, C text: a `const char*` or `char*`), a
  `void*`, `const void*` or `nullptr`, and a value of any other type that has `appendTo`, which is its text.
  `namedArgument("count", value)` names a value as well. A value of another type (a pointer to anything else, a struct
  without appendTo) does not compile, the error at the call, and an enumeration neither, as in {fmt}: the program
  passes its name, `e.str()`, or its number.
- A value is read when the text is written: a text or a piece is referred to, not copied.
- `appendFormatRuntime(out, pattern, arguments)` appends the text to a String from a `Span<const FormatArgument>`,
  each made by `formatArgument(value)`, for a call whose values are known only when it runs.

Fields: the text between fields is written as it is, `{{` and `}}` as one brace. A field is `{`, an id or none, then
`:` and its options or none, then `}`:
- No id is the next value, from the first; `{N}`, decimal digits without a leading zero (`{0}`, `{12}`), the Nth from
  0; `{name}`, a letter or `_` then letters, digits and `_`, the first value given that name. A width's or
  precision's `{}` (below) takes the next value as a field with no id does. One with no id after a numbered or named
  one throws "cannot switch from manual to automatic argument indexing", a numbered one after one with no id "cannot
  switch from automatic to manual argument indexing" (a named one may follow either). An id past the last value, or
  a name no value has, throws "argument not found".
- A `}` that is no field's end throws "unmatched '}' in format string"; a `{` that begins none of these forms, or
  digits not followed by `}` or `:`, "invalid format string"; a name not followed by `}` or `:` "missing '}' in
  format string"; options not followed by the field's `}`, a character or the pattern's end, "unknown format
  specifier".

Options, in this order, each at most once: `[[fill]align][sign][#][0][width][.precision][L][type]`. One out of this
order, a second one, or one the value does not take throws "invalid format specifier", and a character after the
type "unknown format specifier". Arithmetic values below are integers, bools, chars and floating values.
- align: `<` left, `>` right, `^` centered, the extra fill of an odd padding after the text. A fill before it is one
  character: its first byte and, where that byte is C0 to DF, E0 to EF or F0 to F7 in hexadecimal, the 1, 2 or 3
  bytes after it, unchecked; `{` throws "invalid fill character '{'", and a `}` ends the field. Without an align a
  number or pointer goes right, any other value left; the fill is a space.
- sign: `+` writes a `+` before a value that is not negative, a space a space, `-` nothing (as none): an integer of a
  signed type or a floating value only.
- `#`: an integer's `x` `X` `b` `B` and `o` digits have `0x`, `0X`, `0b`, `0B` and `0` before them (`0` alone has none
  in octal); a floating value always has its point, and `g`'s zeros at its end stay. Arithmetic values only.
- `0`: zeros between the sign or prefix and the digits, up to the width, for an arithmetic value only ("format
  specifier requires numeric argument"); after an align it changes nothing; an infinity or NaN is padded with spaces
  instead, a bool's `true` with zeros before it. With `L` the zeros go before the sign and prefix (`{:08L}` of -42 is
  `00000-42`).
- width: decimal digits (more than 2147483647 throws "number is too big") or a value's, `{}`, `{N}` or `{name}` as a
  field's id: an integer of any type from 0 to 2147483647 ("width/precision is out of range" outside it, "width/
  precision is not integer" for a value that is no integer, a bool or char too). The text is padded with the fill
  to at least that many columns: before it (right), after it (left), or half before and the rest after (centered).
- precision: `.` then the same, a floating value's digits or a text's columns (below); a floating value or a text
  only. A `.` that ends the pattern throws "invalid precision", one followed by neither digits nor `{` "invalid format
  string".
- `L`: the C locale's text, the same as without it but for `0`'s zeros. Arithmetic values only.
- type: an integer `d` (decimal, as none), `x` `X` (hexadecimal, lowercase or uppercase digits and prefix), `o`, `b`
  `B`, `c` (the char of the low 8 bits of its magnitude); a floating value `e` `E` `f` `F` `g` `G` `a` `A`, or none
  (below); a bool `s` or none, `true` or `false` as a text, or an integer type, 1 or 0 as an integer (not `c`); a char
  `c` or none, itself as a text, or an integer type, its value as an unsigned char (0 to 255) as an integer (`#` and
  `0` with no type or `c` throw "invalid format specifier for char" where the field is written); a text `s` or none;
  a pointer `p` or none and C text `p`: its address, `0x` and lowercase hexadecimal digits from the first that is not
  0 (`0x0` for null). C text without `p` that is null throws "string pointer is null". `?`, a char's or a text's
  quoted and escaped form, throws "the debug format '?' is not supported" where the field would be written, after
  any error before it. *Difference from {fmt}*, which writes that form.

Integers: the sign, the prefix, then the magnitude's digits in the type's base.

Floating values, an `f32` in its own precision and an `f64` in its own:
- An infinity is `inf`, a NaN `nan` (`INF` and `NAN` for an uppercase type), after `-` when its sign bit is set (a
  NaN too) or the sign option's character; it goes left without an align.
- No type and no precision: the shortest digits that read back as the same value of its own type, positional when
  the first digit's decimal exponent X is from -4 to 15 (an f32: to 6), else one digit, the point if more follow, the
  rest and `e`, the exponent's sign and at least two digits: `0.1`, `1e+16`, `123456789`, the f32 `1.0f / 3`
  `0.33333334`, `1e+07` the f32 1e7. A negative zero is `-0`.
- `e`: one digit, the point and P more (6 without a precision), then the exponent as above; `f`: the digits before
  the point, the point and P digits (6 without a precision); both leave the point out where P is 0, unless `#`. `g`,
  and none with a precision: P significant digits (6 without a precision, 1 for 0), the `e` form where X is below -4
  or at least P and positional otherwise, the zeros at the end and a point left alone removed unless `#`.
- Each is the exact binary value rounded to the digits written, a tie to even (as `fixed` and `scientific`).
- `a`: the f64 value (an f32 converted) in hexadecimal: `0x`, its first hexadecimal digit (1, or 0 for 0 and a
  subnormal value), the point and the fraction's digits without the zeros at its end (P digits with a precision,
  rounded half up, a carry going into the first digit: `{:.1a}` of 1.96875 is `0x2.0p+0`), `p`, the binary
  exponent's sign and decimal digits (`0x1p+0`, `0x0.0000000000001p-1022` for the least subnormal, `0x0p-1022` for 0).

Texts: a text's width and its precision count display columns. A character in U+1100 to U+115F, U+2329, U+232A,
U+2E80 to U+A4CF but U+303F, U+AC00 to U+D7A3, U+F900 to U+FAFF, U+FE10 to U+FE19, U+FE30 to U+FE6F, U+FF00 to
U+FF60, U+FFE0 to U+FFE6, U+1F300 to U+1F64F, U+1F900 to U+1F9FF, U+20000 to U+2FFFD or U+30000 to U+3FFFD is two
columns, any other one, and so is each byte that begins no valid UTF-8 sequence (a continuation byte, a sequence cut
short, an overlong form, a surrogate, a value past U+10FFFF). The precision keeps the longest start of the text whose
columns are at most P: `{:.3}` of `日本語` is `日`.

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
  no piece. `formatToN(out, n, pieces...)`: at most n characters of the text written so, as
  std::format_to_n writes a format's, giving a `FormatToNResult<It>`: `out`, the iterator past the
  last character written, and `size`, the whole text's size (more than n where it did not fit:
  `formatToN(buffer, 3, "abcdef")` writes `abc` and its size is 6); out and n are no pieces.
  `format(pattern, pieces...)`: each `{}` of the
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
