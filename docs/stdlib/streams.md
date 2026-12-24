# Streams: InStream, OutStream, file and string streams

What C++'s iostreams convert to (`std::istream`, `std::ostream`, `std::ifstream`, `std::ofstream`, `std::fstream`,
`std::stringstream`, `std::cout`, `std::cin`, the manipulators of `<ios>` and `<iomanip>`): a small library of streams
of bytes that reads and writes text as std's do in the C locale. Formatting is what C++ code sets on a stream, and a
program written in kpp prints with `std::println` and `std::Text` instead (design.md 14). There are no locales, no
stream buffers (`std::streambuf`, `rdbuf(buffer)`), no wide streams, no `std::valarray`: a program that names one does
not compile.

## The classes

- `Ios` (std::ios_base, std::ios, std::basic_ios): a stream's state and formatting. Every stream is one.
- `InStream` (std::istream): reads, from a source a derived class gives.
- `OutStream` (std::ostream): writes, to a sink a derived class gives.
- `IoStream` (std::iostream): both. kpp has no virtual bases, so an IoStream has two Ios bases, which share one state
  and one formatting; IoStream names each of Ios's members once, so `s.fail()` is no ambiguous call. *Difference from
  C++*: an IoStream converts to neither `Ios&` (it has two), only to `InStream&`, `OutStream&` and `IoStream&`.
- `InFileStream`, `OutFileStream`, `FileStream` (std::ifstream, std::ofstream, std::fstream): a file read, written,
  or both, through C's stdio.
- `StringStream`, `InStringStream`, `OutStringStream` (std::stringstream, std::istringstream, std::ostringstream): a
  String read and written, only read, only written.
- `cout`, `cerr`, `clog` (OutStreams over C's stdout and stderr) and `cin` (an InStream over stdin).
- `IstreambufIterator<char>` (std::istreambuf_iterator): an input iterator over the bytes of an InStream.
- `IstreamIterator<T>` (std::istream_iterator): an input iterator over the values `stream >> value` reads, the first read
  when it is made of a stream; one made of none is the end, which an iterator becomes when a read fails.
- `OstreamIterator<T>` (std::ostream_iterator): an output iterator over an OutStream, which `stream << value` writes each
  value given to it with, then the delimiter: `OstreamIterator<i32>(stream, ", ")`.
- `StreamSize`, `StreamOff` and `StreamPos` (std::streamsize, std::streamoff, std::streampos): a count of bytes, an
  offset, and a place in a stream.

A stream class template of char (`std::basic_ostream<char>`, `std::basic_ifstream<char, std::char_traits<char>>`) is
the class above of its name; one of another character type is none.

A derived class of its own (a log, a socket) gives an OutStream its sink by defining `void writeBytes(const char*
data, ContainerSize count)` (and, where it has them, `bool flushBytes()` and `StreamPos seekWrite(StreamOff, SeekDir)`),
and an InStream its source by `i32 nextByte()` and `i32 peekByte()` (the next byte, -1 at the end; the first moves past
it), with `readBytes`, `ungetByte` and `seekRead` where it has them. A sink that cannot take the bytes sets badbit.

## State

A stream's state is a set of three flags, `IoState`: `Ios::badbit` (the source or sink failed), `Ios::failbit` (an
operation failed: nothing read, a value out of range, a file that did not open) and `Ios::eofbit` (a read met the
end); `Ios::goodbit` is the empty set. `good()` is the empty set, `eof()` the end, `fail()` failbit or badbit, `bad()`
badbit; the truth value and `!` are `!fail()` and `fail()`, so a stream that only met the end is true. `rdstate()`,
`setstate(state)` (adds) and `clear(state = goodbit)` (sets). The state is the stream's own: what its operations met,
not what its file's flags say.

Every input and output function starts as C++'s sentry does: a stream that is not good fails (it sets failbit) and
reads or writes nothing; the tied stream (`tie()`) is flushed first. Formatted input (`>>`) then skips whitespace (' ',
'\t', '\n', '\v', '\f', '\r') when skipws is set; the end met there sets eofbit and failbit, and the value is left as
it was. A formatted output (`<<`) of a stream with unitbuf flushes after it.

## Formatting

`flags()` (and `flags(f)`, which sets them), `setf(f)` (adds), `setf(f, mask)` (sets those of mask), `unsetf(mask)`,
`width()`, `precision()`, `fill()` (each with a setter that returns the old value), `copyfmt(other)` (flags, width,
precision, fill, tie). `FormatFlags`: `Ios::boolalpha`, `dec`, `fixed`, `hex`, `internal`, `left`, `oct`, `right`,
`scientific`, `showbase`, `showpoint`, `showpos`, `skipws`, `unitbuf`, `uppercase`, and the groups `basefield` (dec
oct hex), `adjustfield` (left right internal), `floatfield` (fixed scientific). A stream starts with dec and skipws,
width 0, precision 6 and fill ' '. Each set's bits are libstdc++'s (`flags().bits()`).

Manipulators: `boolalpha`, `noboolalpha`, `showbase`, `noshowbase`, `showpoint`, `noshowpoint`, `showpos`,
`noshowpos`, `skipws`, `noskipws`, `uppercase`, `nouppercase`, `unitbuf`, `nounitbuf`, `internal`, `left`, `right`,
`dec`, `hex`, `oct`, `fixed`, `scientific`, `hexfloat` (fixed and scientific), `defaultfloat` (neither), each a function
of `Ios&` that `<<` and `>>` take (`out << hex`), as is a program's own (`OutStream& tab(OutStream&)`); `setw(n)`,
`setprecision(n)`, `setfill(c)`, `setbase(8, 10 or 16; another none)`, `setiosflags(f)`, `resetiosflags(f)`; `endl`
(a newline, then a flush), `ends` (a NUL), `flush`, and `ws` for input. `hex`, `fixed` and `scientific` are objects
that are also the text pieces `hex(x)`, `fixed(x, decimals)` and `scientific(x, digits)` ([text](text.md)).

## Output

`<<` writes, as std::ostream's inserters do:
- `const char*` (a null one sets badbit), String, StringView, char, and `u8` and `i8` as the character each holds,
  within the width: the fill before it, or after it when left is set.
- An integer (`i16` to `u64`, `long`, `unsigned long`): with dec its sign and digits, `+` before a positive value of a
  signed type with showpos; with oct or hex the bits of its own type (`-1` of an i16 is `ffff`), after `0` or `0x`
  with showbase (none for 0), in capitals with uppercase. A bool is `1` and `0`, as a long, or `true` and `false`
  with boolalpha.
- A floating value (`f32` as its `f64`): C's `%g` at the precision (a negative one as 6, 0 as 1); `%f` with fixed,
  `%e` with scientific, `%a` without the precision with both (glibc's form, the mantissa's trailing zeros dropped:
  `0x1.9p+3`); showpos `+`, showpoint `#`, uppercase the capital conversion but `%f`'s. An infinity and a NaN are `inf`
  and `nan` with their sign (and `+` with showpos), `INF` and `NAN` with uppercase but under fixed. Each is the same on
  every target.
- A pointer (`const void*`): its address in hexadecimal after `0x`, whatever the stream's base and case; a null one
  `0`. `nullptr` is `nullptr`.
- A `Bitset<N>`: its bits as text, bit N - 1 first. An `ErrorCode`: its category's name, `:` and its value
  (`generic:2`). A `filesystem::path`: quoted.
- `quoted(text, delimiter = '"', escape = '\\')` of a String, a StringView or C text: the text between two delimiters,
  the escape before each delimiter and each escape in it, all of it one text within the width.
- `in.rdbuf()`: the rest of the stream `in`, copied byte by byte, which leaves `in`'s state as it was (as a stream
  buffer's reads do); nothing copied sets failbit. (`rdbuf()` is this one use: it gives no stream buffer.)

A temporary stream may stand before the `<<` or the `>>`, `InStringStream(text) >> hex >> number`: the operator does to it
what it does to a stream that has a name, and gives the temporary again.

A number within the width takes the fill before it, after it with left, and after its sign or its `0x` with internal.
The width applies to that one output and is then 0. `put(c)` and `write(data, count)` write bytes as they are;
`flush()`; `tellp()` (-1 for a stream that failed) and `seekp(pos)`, `seekp(offset, dir)` (`Ios::beg`, `cur`, `end`; a
place the sink has not, or a stream that failed, sets failbit).

## Input

`>>` reads, as std::istream's extractors do with the C locale:
- An integer: an optional sign, then digits in the stream's base; with no base set (`setbase(0)`) the prefix decides
  (`0x` 16, `0` 8, else 10), and with hex a `0x` is read too. No digit gives 0 and failbit. A value past the type's
  range gives the type's limit nearer to it and failbit; an `i16` and an `i32` are read as an `i64` and then checked
  against their own range. An unsigned type takes a `-` as C's strtoul does (`-1` is its largest value).
- A floating value: a sign, digits, a point and digits, an exponent (`e` or `E`, a sign, digits), read as far as they
  fit that form, then converted by C's strtod (strtof for `f32`): text it does not read whole (`1e`, `.`) gives 0 and
  failbit, a value past the range the type's largest, signed, and failbit. `inf`, `nan` and hexadecimal are not read.
- A bool: an integer, 0 false and 1 true (another true and failbit); with boolalpha the words `true` and `false`.
- A char (and `u8`, `i8`): the next byte; the end sets eofbit and failbit.
- A String: the bytes up to the next whitespace, at most width() of them when it is set (then 0); none sets failbit.
- `quoted(string)` and a `filesystem::path`: the text that `quoted` wrote, its whitespace too, or a word as a String's where
  the first byte is not the delimiter. A text without its closing delimiter is read to the end, which sets failbit.
- A pointer (`void*&`): hexadecimal digits, after a `0x` or without one, whatever the stream's base; a failed read gives a
  null pointer.
Meeting the end while reading a value sets eofbit, which is no failure when the value was read.

Unformatted input (no whitespace skipped; `gcount()` is how many bytes the last one read): `get()` (the next byte, -1
at the end, which sets eofbit and failbit), `get(c)`, `get(buffer, n, delimiter = '\n')` (up to n - 1 bytes before the
delimiter, which stays, and a NUL; none read sets failbit), `getline(buffer, n, delimiter = '\n')` (the delimiter read
and not stored; a line of n - 1 bytes or more before it sets failbit), `ignore(n = 1, delimiter = -1)` (skips up to n
bytes, through the delimiter; n `Limits<StreamSize>::max()` has no limit; the end sets eofbit only), `peek()` (the next
byte, not read; the end sets eofbit), `read(buffer, n)` (fewer sets eofbit and failbit), `putback(c)` and `unget()` (one
byte back; eofbit cleared first; a source that cannot sets badbit), `tellg()` (-1 for a stream that is not good, which
fails), `seekg(pos)`, `seekg(offset, dir)` (eofbit cleared first; a place the source has not sets failbit).
`getline(stream, line, delimiter = '\n')` reads a line into a String: the delimiter read and not stored, the end before
any byte sets failbit, the end after a last line without a delimiter eofbit only; a stream that is not good leaves line
as it was.

## File streams

A file stream opens a file by a narrow name (a `const char*` or a String: its bytes, as fopen takes them), by a wide
one (`const wchar_t*`: its UTF-16 on Windows, its UTF-8 elsewhere; a name with no UTF-8 form opens nothing) or by a
`filesystem::path` (its wide text, so the file its system calls name: [filesystem](filesystem.md)), in an
`OpenMode` (`Ios::in`, `out`, `app`, `ate`, `trunc`, `binary`): an InFileStream adds in, an OutFileStream out, a
FileStream takes it as given (in and out by default). The mode opens the file as C's fopen does (out and out|trunc
`w`, app and out|app `a`, in `r`, in|out `r+`, in|out|trunc `w+`, in|app and in|out|app `a+`; another set opens nothing
and sets failbit), and ate goes to the end once it is open. A stream with a file open fails at a second open and keeps
its file; a file that opens clears the state. `is_open()`, `close()` (keeps the state; fails for a stream with no file
or a file that did not take what was written). A FileStream has one place for reading and writing, as C's FILE has.

There is no text mode, on any platform: a file is its bytes, `Ios::binary` or not. An OutFileStream writes `"\n"` as
the one byte 0a, also on Windows. *Difference from C++*: getline (both) with the newline as its delimiter drops a `\r`
right before it, so the lines of a CRLF file come without it on every platform; a `\r` anywhere else stays. A read at
the end asks the file again after `clear()`, so a file that grew goes on.

## String streams

A string stream is made from a String (and a mode) or from a mode alone: a StringStream's mode is in and out unless one
is given, an InStringStream's always has in and an OutStringStream's always has out. An InStringStream is an InStream
only and an OutStringStream an OutStream only, as C++'s istringstream and ostringstream are an istream and an ostream
only, so a function overloaded for both (`check(InStream&)` and `check(OutStream&)`) takes either, and each converts to
`Ios&`. `str()` is its text, `str(text)` starts it over, `view()` is a StringView of it. Reading starts at the text's
beginning; writing does too, overwriting it (`StringStream s("abc"); s << "X";` holds "Xbc"), unless the mode has ate
or app, then at its end. The places of reading and writing are two, each from 0 to the text's size; a seek outside
that sets failbit. putback of a byte other than the one before replaces it where the mode has out. getline keeps a
`\r` (a String has no lines of a file).

## Standard streams

`cout` and `cerr`, `clog` write through C's stdout and stderr, and `cin` reads stdin, always in step with printf and the
rest of C's stdio (`Ios::sync_with_stdio(false)` changes nothing and returns true). cin, cerr and clog are tied to
cout, which is flushed before each of their operations; cerr has unitbuf.
