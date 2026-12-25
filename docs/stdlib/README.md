# kpp standard library specification

This directory specifies the kpp standard library: what every type and function does, what it
guarantees and what it costs. It is meant to be complete on its own. It started from the
guarantees of the C++ standard library, because programs converted from C++ rely on them, but it
does not refer to the C++ standard or any other outside text: where kpp behaves like C++, that
behaviour is written out here in full. When kpp deliberately differs, the difference is stated
here as the rule, and marked as a difference from C++ so that converted code can be checked.

Where the implementation (stdlib/) does not meet this specification yet, docs/stdlib-conformance.md
lists it. The specification wins: such a gap is a bug to fix, not a change of the rule.

Every name these pages specify is in `std` (docs/design.md 16): a program writes `std::Vector<int>`,
`std::sort(v)`, `std::filesystem::path`. The pages write them bare, inside std, as a class's own page
writes its members. A bare `Vector` in a program is an error ("'Vector' is not declared; did you mean
std::Vector?"), and a program's own Vector is another class. Not in std: C's names (stdlib/clib/:
`malloc`, `INT_MAX`, the C tags), the allocation functions (`operator new`) and the compiler's built-in
types. A lower-case `std::` name in parentheses (std::tuple, std::thread) is C++'s, and the page's
class is what that converts to.

Files:
- [Common rules](common.md): sizes, element requirements, invalidation, complexity, errors.
- [Vector](vector.md), [String](string.md), [UTF-8](utf8.md): validating, decoding and encoding UTF-8 text
- [Map, Set, MultiMap, MultiSet](map.md), [FastMap, FastSet](fastmap.md)
- [HashMap, HashSet, HashMultiMap, HashMultiSet](hashmap.md)
- [Deque, Queue, Stack](deque.md), [List, ForwardList](list.md), [PriorityQueue](priorityqueue.md)
- [Algorithms](algorithms.md): sorting and searching ranges, by iterators and over a whole range
  (std::ranges' algorithms).
- [UniquePtr, UniqueArray](uniqueptr.md), [SharedPtr, WeakPtr, EnableSharedFromThis](sharedptr.md)
- [Optional](optional.md), [Function](function.md), [Any](any.md): one value of any copyable type (std::any)
- [Variant](variant.md): one value of one of a template's types, where no typed union can be declared (std::variant)
- [Tuple](tuple.md): Tuple, get, tie, makeTuple, forwardAsTuple, apply, tupleCat, TupleSize, IndexSequence, Pair's
  piecewise constructor (std::tuple and its helpers).
- [Thread](thread.md): threads, Thread::Id, thisThread, happensBefore, mutexes, locks and condition variables
  (std::thread, std::mutex, std::unique_lock, std::condition_variable, std::condition_variable_any).
- [Atomic](atomic.md): values that threads share without locks; AtomicFlag; AtomicRef<T>; Atomic<SharedPtr<T>>.
- [Limits](limits.md): the properties of the arithmetic types (std::numeric_limits), Endian (std::endian) and the
  mathematical constants, Numbers (std::numbers).
- [Complex](complex.md): complex numbers of f32 or f64 parts, their arithmetic and functions (std::complex).
- [Random numbers](random.md): engines and distributions (std::mt19937, std::uniform_real_distribution).
- [Time](time.md): Duration, TimePoint, SteadyClock, SystemClock (std::chrono).
- [The system's version](osversion.md): osAtLeast(MacOS(10, 15)), for `__builtin_available`.
- [Views](views.md): Subrange, iotaView, transformView, reverseView, takeView, filterView (std::views,
  std::ranges::subrange).
- [Span](span.md): a view of contiguous elements, of a fixed extent or any length (std::span), and
  Array (std::array).
- [Bitset](bitset.md): a fixed number of bits (std::bitset).
- [Filesystem](filesystem.md): paths, files and directories (std::filesystem), and the error codes
  they report with (std::error_code, std::errc, std::system_error).
- [Enum names](enumnames.md): an enum value's name in snake_case or kebab-case, made at compile time (snakeName,
  kebabName, fromSnakeName, fromKebabName, snakeCase, kebabCase).
- [Text](text.md): numbers as text (std::to_string), the formatting pieces (hex, fixed,
  significant, alignRight, zeroPadded, address, ...; design.md 14), and run-time formats, a pattern known only when
  the program runs (formatRuntime, fmt::format(fmt::runtime(pattern), ...)).
- [Streams](streams.md): InStream, OutStream, file and string streams, cout and cin, with C++'s formatting state
  and manipulators (std::istream, std::ostream, std::fstream, std::stringstream, `<iomanip>`).
- [Regex](regex.md): regular expressions in ECMAScript's grammar over bytes (std::regex, std::regex_search,
  std::smatch, std::sregex_iterator, std::regex_replace).

Not specified yet: the rest of text output (print, Text, `<<` to a String), futures and async, and the C library wrappers
beyond one rule: every C function the library declares has the type its C header gives it (the UCRT's for the C
runtime, windows.h's for Win32), so that a program importing that header declares the same function the same way. The
C runtime's are global, as in C (`FILE*` streams, `char*` from strchr, strrchr and strstr); the Win32 ones are in
namespace std::win32 (stdlib/core/Win32.kpp), called qualified, with windows.h's struct and union tags declared and
the library's own storage of their layout cast to them. Checked by library/c_declarations_as_in_c_headers and
interop/library_win32_declarations_as_in_windows_h.

Changing a rule here is a design decision (docs/design.md section 4): it needs to be explicit,
recorded with its date and reason, and listed as a difference from C++ if it is one.
