# Standard library conformance

The specification of the library is docs/stdlib/ (self-contained: it started from the C++
standard library's guarantees, which converted code relies on, and writes them out). This file
lists where the implementation in stdlib/ does not meet that specification yet. Each item is a bug
to fix, or, if the rule should change instead, a decision to record in the specification and in
design.md. Behaviour that differs silently comes first; API that is missing (a call then fails to
compile, loudly) last. State of 2026-10-29.

## Behaviour that differs

**isTriviallyDestructible of a polymorphic class** (the compiler's trait, 2026-11-09): false for a class
with a virtual function, its own or a base's, where std::is_trivially_destructible_v is true when its
destructor is implicit or defaulted: kpp makes that destructor virtual (design.md 23b), and no virtual
destructor is trivial, as for `virtual ~X() = default` in C++. A class marked [[foreign_vtable]] keeps
C++'s answer. Optional of such a class keeps its value as an object (classes/polymorphic_class_destructor_is_not_trivial).

**conjunction and disjunction instantiate every B::value** (core/TypeTraits.kpp, 2026-11-22): they are folds,
`(B::value && ...)`, where std::conjunction stops at the first false B and leaves the rest uninstantiated, so a later
B whose ::value is ill-formed is an error here and none in C++. The value is the same.

**`::operator new` in an optimized build** (core/Sizes.kpp, 2026-11-06): it is malloc, which an
optimizer may remove when the block does not escape, and its BadAlloc with it: `::operator new(huge)`
whose block nothing keeps returns where C++ (which never elides a call of operator new by name)
throws bad_alloc (library/global_operator_new_and_delete keeps the block).

**A program's replacement of `::operator new`** (core/Sizes.kpp, 2026-11-06): the containers and
strings allocate with malloc, never through the global allocation functions, so a program that
replaces them sees its new-expressions' memory only, where std's allocator calls them for every
container.

**The terminate handler** (core/Error.kpp, 2026-11-04): an exception that ends the program (nobody
catches it, or it leaves a noexcept function) prints its type and message on stderr first, and only
then calls the handler setTerminate installed, where C++'s terminate calls the handler alone (its
default one is what reports). The handler is kpp's own on every target, one for the program as the
standard's is, called by the exception runtime through `kpp_terminate_handler`. A C++ library built
with MSVC that a program links still uses the UCRT's handler (set_terminate, per thread), which
kpp's setTerminate does not install.

**std's noexcept functions not all noexcept yet** (2026-11-25): common.md's "What throws nothing" lists
the ones that are; std's others (Map's, List's and Deque's begin, end, size and empty, String's find and
compare of a String, starts_with ...) are not marked yet, so `noexcept(...)` of a call answers false where
C++'s answers true, and a call of one has an unwind edge. Optional's operator* and operator-> stay unmarked
on purpose: they assert that a value is there, a failed assert throws inside a test, and an exception
leaving a noexcept function would end the test run.

**A path is wide text on every target** (core/Filesystem.kpp, 2026-11-04): off Windows std's
`filesystem::path::value_type` is char and its native string the path's bytes; kpp's stays wchar_t
(UTF-32 there), converted to UTF-8 at each system call. A name's bytes that are not UTF-8 are kept
as U+DC80 to U+DCFF and given back as the same bytes (so `wstring()` of such a path has lone
surrogates, where libstdc++'s conversion would throw). docs/stdlib/filesystem.md. The converter
writes a `native()` given to a parameter of a narrow string (std::string_view, std::string) as
`string()`, the same bytes (OpenTTD's `FS2OTTD(entry.path().filename().native())` off Windows;
cppinput path_native_as_a_narrow_string). So the file streams take a wide name on every target, std's
`const path::value_type*` form, which C++ has where its path is wide (Windows): io/README.md.

**Sizes are unsigned** (core/Sizes.kpp; kovarex 2026-11-01: "all the sizes should be
unsigned"). Every size, count, capacity, length, index and position is a `ContainerSize`, unsigned
and as wide as std's `size_t`: `u64`, the one width (common.md; design.md, "Container sizes are
u64", with kovarex's rule and H's measurement of u32 against u64). From 2026-11-01 until that
decision the sizes were u32, and `kpp --config sizeBits=64` made them u64; the switch is gone and
the option is an error. String is 32 bytes. What stays signed is what can be negative: differences
of positions (`difference_type`, iterator subtraction), iterator offsets, comparison results. The
only deviation left is the limit (common.md): maxContainerSize for every element type, where std's
max_size() depends on it.

`npos` is the largest size, as std's is the largest size_t. A container holds at most one less,
`maxContainerSize`, where std's max_size() is far larger. Past it, every path throws LengthError
with MSVC's message ("vector too long", "string too long", "map/set too long", "list too long",
"unordered_map/set too long", "deque too long"), as std throws length_error past max_size(). It
throws before an element or byte is copied, and the container is left as it was. A negative count
converted to a size is past it, as in C++.

A block malloc cannot give throws BadAlloc, as std's operator new does. Each path gets the check
it needs:
- a size plus what is added to it goes through sizeSum, which never forms a wrapping sum;
- a count from outside the container (strlen, a pointer range, distance) goes through
  checkedSize: LengthError when negative or past the limit;
- doubling stops at maxContainerSize (grownCapacity);
- HashMap and HashSet have at most a power of two of slots, half the size range (2^63), which
  hold 3/4 as many entries;
- Deque's map has at most maxContainerSize / blockSize() blocks.

`OutStream << const char*` writes a longer C string in pieces, and String's find and rfind of a
longer needle return npos.

The unsigned traps in the library's own code, fixed with the change and specified in
library/unsigned_size_traps:
- backward searches stop at 0 instead of testing `i >= 0` (String's, StringView's and WString's
  rfind; WString's find_last_of; Bitset's to_string; PriorityQueue's heapify);
- `length - count` is not formed when count is the larger (WString's find with a longer needle);
- a negative count no longer means "to the end": npos does, as any count past the end
  (substr, erase, append of a part);
- Deque's erase of a range at the front counts down to 0, and an empty range is tested before
  the subtraction;
- PriorityQueue's siftDown loops while a child exists, so `2 * i + 1` cannot wrap;
- compare() results stay int (WString's `<=>` had turned its result unsigned, where `c < 0`
  never holds);
- with u64 sizes no wider type is left to widen a sum into, so String's append compares count with
  the room left instead of forming `length + count`, WString's `reserve(npos)` throws instead of
  wrapping `needed + 1` to 0 (library/size_limits_growth), and HashMap's load checks divide the
  slot count instead of multiplying the entry count.

The index forms that are kpp's own (Vector's `insert(index, value)` and `erase(index)`, String's
`erase(index)`) take an index of any integer type, so that a literal 0 is the index and not a null
position (with a ContainerSize parameter the call was ambiguous).

Until 2026-11-01 the sizes were int, and before that day's checks they wrapped silently:
- String::append's `length + count` passed its capacity check when it wrapped, and the copy
  wrote past the block;
- doubling and `count + 1` went negative, malloc's null was written through;
- WString's `reserve(2^31 - 1)` returned without reserving;
- `(int)strlen` and `int(last - first)` truncated.

The edges are specified in library/size_limits_string, size_limits_vector and size_limits_growth.
stableSort throws BadAlloc when malloc cannot give its buffer. std's stable_sort falls back to
sorting in place instead; that fallback comes when a use needs it.

**Optional** (docs/stdlib/optional.md): not in the specification, kept from the game's own
Optional until nothing uses them: get(), set(), clear(), operator~, emptyValue().

**throw_with_nested** (core/Error.kpp): throws its argument without the exception being handled
attached to it: there is no std::nested_exception to attach it to (nor rethrow_if_nested, which no
converted code uses; currentException can capture it since 2026-11-06). Its one user is
UnitTest++'s Test::HandleDesync, which only needs the RuntimeError it throws. 2026-10-29.

**toString of a floating value is its shortest round-trip text, not `%f`** (docs/stdlib/text.md,
2026-11-01, kovarex: design.md 14). std::to_string(0.1) is `0.100000`; toString(0.1) is `0.1`, and
toString(0.1 + 0.2) `0.30000000000000004`. The conversion is to write `fixed(x, 6)` for a converted
std::to_string of a floating value, C++'s text exactly, with the printf rewrite (design.md 14); until
then the game's 7 functions that do so (all debug drawing and a debug preset file) print the
shortest text.

**format's `{}` of a floating value is that same text, not std::format's**: std::format and to_chars
choose the shorter of the positional and the exponent form (`1e+15`, `123456789012345680`); kpp's is
positional up to an exponent of 16 (`1000000000000000`, `1.2345678901234568e+17`), as toString's,
one text for every way a value is written (docs/stdlib/text.md; kovarex, 2026-11-16: it stays). The
differential test stdlib-g2/text1 lists it.

**String and WString have no `+=`; `<<` appends** (docs/stdlib/text.md, 2026-11-01, kovarex:
design.md 14). The converter writes a std::string's `+=` as `<<`: an integer that C++ appends as one
char as `char(x)`, C text as `StringView(x)`. Not silent: a `+=` left on a String fails to compile.

**A StringView converts implicitly to a String** (core/String.kpp's `implicit String(StringView)`, where C++'s string
takes a string_view only explicitly): a conditional of a String and a StringView is ambiguous, an error as C++'s of any
two classes converting to each other ([expr.cond] 4.3), where C++'s is the string_view; `crashlog ?
std::StringView(path) : directory()` names the type meant. Until 2026-12-05 the conditional was silently a String, a
temporary that a StringView outlived in OpenTTD's screenshot path. A WString and a WStringView the same.

## Missing types and API

None of the members specified in docs/stdlib/ are missing (2026-10-29). Map, Set, MultiMap and
MultiSet build an emplaced entry in its node since 2026-10-29 (BuildingRenderer's
`std::map<RailWithDirection, RailNode>`, whose MinHeap base deletes its copy), HashMap and HashSet
since 2026-11-07 (spec library/hash_map_emplace_builds_the_entry_in_its_node).

Not in the library (time.md has what replaces each): the C++20 calendar and time zones of
`<chrono>` (year_month_day, weekday, the other calendar types and their `/` syntax, time_zone,
zoned_time, utc_clock, tai_clock, gps_clock, clock_cast): kpp's calendar is CivilTime with
toCivilTime and fromCivilTime, in UTC, without leap seconds; FileClock converts with to_sys and
from_sys. The duration literals (`10ms`, `2h`): a duration is written `Milliseconds(10)`. The string literal
suffixes of the string types kpp has none of (`u8"text"s`, `u"text"s`, `U"text"s`, and `sv` of any literal but a
narrow or a wide one) are compile errors: `"text"s`, `L"text"s`, `"text"sv` and `L"text"sv` are String, WString,
StringView and WStringView (string.md).

Not in the library yet, which Unreal Engine's Core names (2026-11-22; the converter writes them without std::, so
they are undeclared): setlocale and the class form is_convertible. align_val_t, is_assignable(_v), invoke_result_t,
remove_all_extents_t, atomic_fetch_or, atomic_fetch_and and the class form is_constructible have come since, and
is_aggregate_v (std::isAggregate) on 2026-11-29, and the built-in `__is_pod` (std::isPod, with isTrivial and
isStandardLayout) on 2026-11-30. The type traits that converted code named and lacked until then are the compiler's (isLvalueReference,
isRvalueReference, isVolatile, isObject, isScalar, isEmpty, isDefaultConstructible), with AddVolatile, CommonType (std::common_type_t, a program's specialization of std::common_type not consulted), conjunction,
disjunction, addressOf and launder in core/.

IndexSequence (std::index_sequence, tuple.md) is a class of its own, of i32 constants, where C++'s index_sequence is
an integer_sequence of size_t: a function template that takes an `IntegerSequence<T, I...>` deduces nothing from an
IndexSequence (an error), and `IndexSequence<...>::size()` is an i32 (2026-12-01).

`<charconv>` has fromChars and toChars of an integer alone (std::from_chars, 2026-12-01, and std::to_chars, 2026-12-02;
string.md): from_chars and to_chars of a floating value and chars_format are not in the library (a converted call to
them is an error).

std::bind and std::placeholders are not in the library. The converter writes a bind as a lambda that does what its
call wrapper does (2026-12-04, OpenTTD's gfxinit.cpp, `QueueOnMainThread(std::bind(&RealChangeBlitter,
replacement_blitter.name))`, until then "'std::bind' is not declared"): `[bound0 = f, bound1 = a, ...](auto&& arg1, ...,
auto&&...) mutable -> decltype(auto) { return std::invoke(bound0, bound1, ..., std::forward<decltype(arg1)>(arg1), ...);
}`, the callable and the bound arguments copied where the bind is and given to it as lvalues, a call's arguments where
std::placeholders::_1, _2, ... stand, its other arguments not used (cppinput std_bind_is_a_lambda). A bind whose
arguments hold another bind, std::ref or std::cref (which bind gives as references) or a placeholder inside an
expression stays as written, an error.

Any (std::any, any.md; 2026-12-01) has no constructor of `in_place_type<T>` and no emplace or makeAny of an
initializer list: `makeAny<T>(args...)` and `emplace<T>(args...)` make the value in place (a converted
`std::any(std::in_place_type<T>, ...)` is an error, "'std::in_place_type' is not declared").

std::ranges (algorithms.md, "Over a whole range", 2026-12-02): only find, findIf, findIfNot, count, countIf, allOf,
anyOf, noneOf, forEach, minElement, maxElement, minmax, equal, lowerBound, upperBound, equalRange, binarySearch, sort,
stableSort, reverse, fill, replace, replaceIf, copy, copyIf, transform, distance and next are in it, each over a whole
range (but distance(first, last) and next(it, n, bound)): another std::ranges name is undeclared, and an iterator form
(`std::ranges::find(first, last, value)`) fits no overload. They are functions, not C++'s function objects. A range
may end in a sentinel, but std's iterator forms take two iterators of one type, and a program's own type is never a
borrowed range (std::ranges::enable_borrowed_range is not asked: an algorithm gives Dangling for a temporary of it).
Of std::views, iota, transform, reverse, take and filter (views.md).
std::ranges::view_interface and viewable_range are ViewInterface and ViewableRange (views.md, 2026-12-02): ViewInterface
gives no data() and no C++23 cbegin() and cend(), its view[n] takes an i64 (C++'s the range's difference type), and its
size() is the difference of the view's end and begin, signed, as C++20 has it (C++23's LWG 3646, which MSVC's library
applies to C++20 too, makes it unsigned). A range's kind (ForwardRange and the others, algorithms.md) is its iterator's
iterator_category: C++20's iterator_concept is not asked. SizedSentinelFor does not check that the two differences are
of the iterator's difference type, and C++'s disable_sized_sentinel_for is not in the library.

No owning_view (C++20's, P2415; views.md, 2026-12-02): a view of a temporary container (`transformView(f())`,
`f() | transformView(g)`, `reverseView(f())` of a Vector f returns) is an error, where C++ moves the container into
the view. Until 2026-12-02 the view held a pointer to the temporary, and to a temporary Span or StringView too, which a
view now holds by value as C++'s does.

`<regex>` is Regex (regex.md, 2026-12-02), which came with a second user, OpenTTD; cxxopts' five fixed patterns stay
hand-written matchers in the game's conversion overrides. It has ECMAScript's
grammar alone: basic, extended, awk, grep and egrep are not declared. It is not a template: its iterators are
`const char*` (a String's, a StringView's and a C string's), and there is no wregex, regex_traits or locale (imbue).
`[.name.]` and `[=name=]` take a single byte, not a POSIX name for one (libstdc++'s `[.hyphen.]`). A SubMatch compares
with a SubMatch, a String and a C string, not a single char, and is no Pair (its first, second and matched are its own
members). Groups and lookaheads nest at most 250 deep (error_space), where C++ sets no limit.

## Stronger than C++, by decision

**HashMap and HashSet iterators survive growth for dereferencing** (docs/stdlib/hashmap.md,
2026-10-29). std::unordered_map keeps pointers and references valid across a rehash, not
iterators, but MSVC's and libstdc++'s iterators are its nodes and the game relies on that:
NoiseProgramBuilder::compileExpression keeps the iterator `try_emplace` returned while the
expression's compile inserts its subexpressions into the same map, then assigns through it. A
stable table's iterator holds its entry's node (library/hash_map_iterator_after_growth). Moving or
comparing an iterator from before the growth stays invalid, as does any FastHashMap iterator.

## Conforming

Vector (invalidation, growth, relocation with move constructors, aliasing-safe push_back),
String (storage, terminator, searches, comparison), Map/Set/MultiMap/MultiSet (red-black tree,
invalidation, complexity, return values of insert/erase/emplace/try_emplace, comparator parameter
with stateful and transparent comparators), FastMap/FastSet
(as specified, including their weaker invalidation rules), sort and stableSort, lowerBound and
upperBound, PriorityQueue, nthElement (introselect), the checked accessors (`at()` of every container, String's `substr`
and `erase` throw OutOfRange), HashMap/HashSet (entries in nodes, std's interface, hasher and key equality parameters), HashMultiMap/HashMultiSet (each key's
entries in a list of nodes, std's interface) and
FastHashMap/FastHashSet (as specified), Deque/Queue/Stack (blocks; references survive pushes and
pops at both ends), List, SharedPtr/WeakPtr/EnableSharedFromThis (atomic counts, deletion as the
created type, shared_from_this throwing BadWeakPtr, atomic access), UniquePtr (conversions from UniquePtr<Derived>), UniqueArray (one pointer, its arrays laid out as
`new T[n]` makes them; until 2026-10-29 it was 16 bytes, a pointer and its own count, where
std::unique_ptr<T[]> is 8, which broke the game's size static_asserts), Function (heap copy of the callable,
BadFunctionCall on an empty call), Atomic (every size from 1 to 8 bytes moved as bits, so bool,
float, double and enums are exact; Atomic<SharedPtr<T>>). Until 2026-10-28 Atomic of a 1- or 2-byte
type wrote 4 bytes (overwriting the fields after it) and Atomic<float>/<double> converted the value
to an integer; both were silent. RecursiveMutex (re-entrant for its owning thread; until 2026-10-28 it was
Mutex itself, which deadlocks when re-entered). Optional (the value in a union's storage since 2026-10-29: an
empty Optional constructs no T, so T needs no default constructor; until then it held a
default-constructed T). Thread, Thread::Id, thisThread, the mutexes, locks
and ConditionVariable as docs/stdlib/thread.md specifies them (2026-10-29: Thread took only a
callable and joined in its destructor, join and detach did nothing when not joinable, the timed
waits returned a bool and Future's waitFor could report a timeout early on a spurious wake-up).
A deferred async's function runs once when several threads get() its SharedFutures at once (until
2026-10-30 two could both take it and the second called it empty, silently on a good run:
library/shared_future_deferred_runs_once_across_threads; the game's PlanetGeneration suite stopped
about 1 run in 10).
