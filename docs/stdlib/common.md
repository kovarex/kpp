# Common rules

These rules hold for every container and algorithm unless its own page says otherwise.

## Sizes and positions

Sizes, counts, capacities, lengths, indices and positions are `ContainerSize`: unsigned, as C++'s
`size_t`, so `size() - 1` on an empty container is the largest size here as there, and a negative
`int` passed as a count becomes a huge one. It is `u64`, as wide as `size_t` (stdlib/core/Sizes.kpp;
design.md, "Container sizes are u64": one width, so that there is one String and one Vector).
`npos` is its largest value; a container holds at most one less, `maxContainerSize` (2^64 - 2), which
`max_size()` of every container and of String gives. A size past that throws LengthError (C++'s
length_error past max_size()), and memory that cannot be had throws BadAlloc, as does a count whose
bytes a `size_t` cannot count.

What stays signed is what can be negative: a difference of positions (`difference_type`,
`ptrdiff_t`, an iterator's `-`), an iterator's offset, and a comparison's result (`compare`).

*Difference from C++*: the limit. std's max_size() depends on the element (MSVC's vector: PTRDIFF_MAX
/ sizeof(T)), and a count past it throws length_error; here the limit is maxContainerSize for every
element type, and a count of elements whose bytes no allocation can hold throws BadAlloc.

## Allocation functions

`::operator new(n)` and `operator new[](n)` give a block of n bytes (at least one), and throw
BadAlloc when it cannot be had; `::operator delete(p)` and `operator delete[](p)`, with or without
the size after p, give it back, nothing for null; new[] is new, a sized one the unsized one, delete[]
delete. Their non-throwing forms take a `const nothrow_t&` after the size (and the alignment), `nothrow`
being the one a program gives (`new (std::nothrow) T`): each gives what its throwing form gives and null
where that throws, and its operator delete gives it back. A program may replace any of them, and new
and delete then call them (design.md, "Allocation functions"); `new (std::nothrow) T` calls the
non-throwing ones in every program, and is null where they give null. *Difference from C++*: the
library's containers and strings allocate with malloc, never through them, so a replacement does not
see their memory.

`Allocator<T>` (std::allocator, stdlib/core/Allocator.kpp) is the default allocator, for a program that keeps memory of
its own: `allocate(n)` gives storage for n objects of T, not made yet, from `::operator new` (for a T aligned to more
than malloc's 16 bytes, a block of T's alignment, as a container's are), and throws BadAlloc when n objects' bytes do
not fit in a usize (C++'s bad_array_new_length, a bad_alloc); `deallocate(p, n)` gives back what `allocate(n)` gave.
An allocator of one type converts to one of another, and two are equal. The library's containers take none: they
have no allocator parameter (each container's page).

`AllocatorTraits<A>` (std::allocator_traits, stdlib/core/AllocatorTraits.kpp) is what a class written over an
allocator asks of it, with C++'s member names: each member is A's own where A declares it, otherwise C++'s default
(`pointer` value_type*, `size_type` usize, `difference_type` i64, the three `propagate_on_container_*` false,
`is_always_equal` whether A is empty, `rebind_alloc<T>` A's `rebind<T>::other`, otherwise the template A is an instance
of with T for its first argument); `allocate` (with a hint where A takes one), `deallocate`, `max_size` and
`select_on_container_copy_construction` are A's where it has them, `construct` and `destroy` A's, otherwise constructAt
and destroyAt.

Every element a container holds, and every element stableSort sets aside, is at an address of its
type's alignment, as std::allocator's are: the blocks and nodes for a type aligned to more than
malloc's 16 bytes (`struct alignas(64)`) are taken with that alignment, as a new-expression of the
type takes one (_aligned_malloc on Windows, aligned_alloc elsewhere), and given back as they were
taken.

The library builds every element it holds, in a container, an Optional, or through constructAt and the uninitialized
algorithms, with the global placement new (`::new (p) T(...)`, std::construct_at's, which allocator_traits::construct
calls): an element class's own operator new is never called, so a class that declares a placement operator new, or
deletes it, is held as any other (library/containers_build_elements_with_the_global_placement_new).

## Element requirements

An element type needs a destructor and a move constructor; operations that copy elements (copying
a container, `push_back(const T&)`) need a copy constructor, and operations that make new
elements from nothing (`resize(n)`, `map[key]` for a new key) a default constructor. The
exceptions are the operations that construct an element in its place and never move it after,
which need no move constructor: those of Map and HashMap that say so (operator[], emplace,
try_emplace).

When a container has to put an existing element somewhere else (growing, shifting, rebalancing),
it **relocates** it: it constructs the element at the new place with the move constructor from the
old one, then destroys the old one. No other operation is used to move elements: assignment
operators are only used where a page says so. A type that keeps its own address in itself, or has
handed it out, can fix that in its move constructor.

The library's own code calls the library's functions: a program's function named like one of them (`move`, `forward`,
`find`) in the namespace of its elements is never called in its place. What the library does look for in that
namespace is what a program gives for its own types: `swap(a, b)`, `hashOf(value)`, `begin(range)` and `end(range)`,
and any other that a page says it calls.

Ordered containers and sorting compare with a **comparator**: a function object `comp` with
`comp(a, b)` meaning "a is less than b". It is `Less<T>` unless given, which is `a < b`
(`operator<`). It must be a strict weak ordering: irreflexive, transitive, and with
incomparability transitive. Two values are **equivalent** when neither is less than the other.
Hash containers use a **hasher**, `Hash<T>` unless given, which calls the `hashOf(value)`
overload for the type, and a **key equality**, `EqualTo<T>` unless given, which is `a == b`;
equal values must have equal hashes. A container keeps a copy of its comparator (or hasher and
key equality), made when the container is constructed and copied along with it, so comparators
that carry state work.

The function objects: `Less<T>` (`a < b`), `Greater<T>` (`b < a`), `LessEqual<T>` (`a <= b`), `GreaterEqual<T>`
(`a >= b`), `EqualTo<T>` (`a == b`), `NotEqualTo<T>` (`a != b`), `Hash<T>` (`hashOf(a)`) and `Identity` (std::identity:
its argument as it is, as the same reference). `Less<>`, `Greater<>`, `LessEqual<>`, `GreaterEqual<>`, `EqualTo<>` and
`NotEqualTo<>` (T left at its default, void) take operands of any two types and are **transparent**: they declare a
member type `is_transparent`. When an ordered container's comparator is transparent (any comparator that
declares `is_transparent`; `isTransparent<C>` tells), its lookups (find, contains, count,
lowerBound, upperBound, equal_range) take a key of any type the comparator accepts and compare it
as it is; otherwise a key of another type is converted to the key type once, before the search.

The arithmetic, logical and bitwise function objects (std::plus ... std::bit_not): `Plus<T>` (`a + b`), `Minus<T>`,
`Multiplies<T>`, `Divides<T>`, `Modulus<T>` (`a % b`), `Negate<T>` (`-a`), `BitAnd<T>` (`a & b`), `BitOr<T>`,
`BitXor<T>` and `BitNot<T>` (`~a`) give a T, the result converted to T (`Plus<i8>()(100, 100)` is -56); `LogicalAnd<T>`
(`a && b`), `LogicalOr<T>` and `LogicalNot<T>` (`!a`) give a bool. With T left at void each takes operands of any types,
gives what its operator gives for them, as it is, and is transparent.

## Member types

Every container names its types as members: `value_type` (the element), `size_type` (`ContainerSize`),
`difference_type` (`ptrdiff_t`), `reference` and `const_reference`, `pointer` and `const_pointer`,
`iterator` and `const_iterator`, and, where the container has `rbegin()`, `reverse_iterator` and
`const_reverse_iterator`. The maps and sets also have `key_type` and, for maps, `mapped_type`;
the ordered ones `key_compare`, the hash ones `hasher` and `key_equal`. A view (StringView) has
const element types for `reference` and `pointer`.

A const container hands out no mutable element, as C++'s: its `begin()`, `end()`, `find()` and the
other positions are `const_iterator`s (whose `*it` is const), and `front()`, `back()`, `[]` and
`at()` return const references. A mutable container's positions are `iterator`s, which convert
implicitly to `const_iterator`s (they compare equal to the same position, and `erase`, `insert`
with a hint and `splice` take either). A set's elements are its keys: its `iterator` is a
`const_iterator` as well.

## Iterators, pointers and references

An iterator, pointer or reference is **invalidated** by an operation when using it afterwards
(dereferencing, comparing, stepping) is undefined. Each container page has a table saying which
operations invalidate what. "End" means the iterator returned by `end()`.

Iterators of every container here are at least *forward*: `*it`, `it->member`, `++it`, `it++`,
`==`, `!=`. *Bidirectional* iterators also have `--it` and `it--`. *Random access* iterators are
pointers (`T*`) with all pointer arithmetic. Every container (and String, StringView, WString,
Span) has `cbegin()` and `cend()`, which are `begin()` and `end()` of it as const, and those with
`rbegin()` have `crbegin()` and `crend()` the same way. The free forms, as std::begin and the rest:
`begin(c)`, `end(c)`, `cbegin(c)`, `cend(c)`, `rbegin(c)`, `rend(c)`, `size(c)`, `ssize(c)` of a
container or a built-in array (`T (&)[N]`: pointers, and N), `empty(c)` and `data(c)` of a container.

## Complexity

Complexities count element operations (constructions, destructions, assignments, comparisons,
hash computations) and allocations, as a function of the container's size n. *Amortized* O(f)
means that any sequence of k such operations costs O(k f) in total, although one of them may cost
more.

## Errors

Calling a function outside its preconditions (an index past the end, `front()` on an empty
container, `*end()`, an iterator of another container) is undefined behaviour. The exceptions are
the checked accessors, which say so on their page (`at()` throws OutOfRange for an index or key
that is not there).

A debug build (`config::debug`) checks the commonest of them with `assert`: `operator[]` past the end of Vector,
Array, Span, String (whose `s[s.size()]` is its terminator, as C++'s), StringView and Deque; `front()`, `back()` and
their pops on an empty Vector, String, StringView, Deque, List or ForwardList; `*` of an empty Optional. A failure is
`assertion failed: index < this.length` at the library's line, through the program's `kpp_assert_failed` (a test
fails). A release build checks none of it. Vector's and Array's iterators are pointers, so `*end()` of them is not
checked.

`terminate()` (std::terminate) calls the handler setTerminate installed, then ends the program by abort, as the default
handler does; a handler that returns ends it so too.

## Comparison

The sequences (Vector, Deque, List, ForwardList, Array, String, StringView, WString), the ordered
containers (Map, Set, MultiMap, MultiSet, FastMap, FastSet), Pair and Tuple compare with `==` and
`<=>`:
- `a == b`: the same number of elements, equal one by one in order by `==`. `a != b` is its
  negation.
- `a <=> b`: lexicographically. The first pair of elements that differ decides, by their `<=>`
  where they have one and by `<` otherwise (less when `x < y`, greater when `y < x`, else
  equivalent); when one runs out first, it is the lesser. `a < b` is `(a <=> b) < 0`, and so are
  `>`, `<=` and `>=`, so a class whose `<=>` is defaulted can have such a member.

The hash containers (HashMap, HashSet, FastHashMap, FastHashSet) compare with `==` only: the same
size, and every entry of one is in the other (a HashMap's with an equal value), in any order.
Optional's comparisons are on its page.

`isEq(order)`, `isNeq`, `isLt`, `isLteq`, `isGt` and `isGteq` (std::is_eq, is_neq, is_lt, is_lteq, is_gt, is_gteq) say of
what a `<=>` gave what `order == 0`, `!= 0`, `< 0`, `<= 0`, `> 0` and `>= 0` say; an unordered result is only isNeq.

## Copies and moves of containers

Copying a container copies every element (O(n)); the copy is independent of the original.
Moving a container takes its elements in O(1) without touching them; the source is left empty
and usable. Iterators, pointers and references into a moved-from container stay valid and refer
to the same elements, now in the destination (except a String's characters held in place, see
string.md, and end iterators of node-based containers, which belong to the container object).
Swapping two containers exchanges their contents in O(1) with the same rule. Each class with a
member `swap(other)` (the containers, String, Optional, Pair, the smart pointers, Thread, UniqueLock,
SharedLock, filesystem::path) has a free `swap(a, b)` that calls it, as C++'s std has, noexcept as the
member is: more specialized than the generic `swap<T>`, so a program's own `template<typename T> void
swap(T&, T&)` beside it leaves `swap(vectorA, vectorB)` the container's, not ambiguous. The generic one takes a T that
its move constructor and move assignment can move, and two arrays of one length swap element by element, as C++'s do.

## What throws nothing

Where std's functions are noexcept, kpp's are, so the noexcept operator and the isNothrow* traits
answer as C++'s (`noexcept(T(move(x)))` is T's move constructor's answer):
- move, forward, declval, asConst and isConstantEvaluated always.
- `swap(a, b)` when T's move construction and move assignment throw nothing; `exchange(slot, v)`
  when T's move construction and the assignment from v do.
- A container's `swap(other)`: a sequence's (Vector, Deque, List, ForwardList), String's,
  StringView's, FastMap's, FastSet's and the smart pointers' always; Map's, Set's, MultiMap's and
  MultiSet's when the comparator's copy construction and copy assignment throw nothing, HashMap's and
  HashSet's when the hasher's and the key equality's do; Array's, Optional's and Pair's when the elements' move construction
  and move assignment do, PriorityQueue's when its container's and comparator's do.
- A container's move constructor and move assignment (none allocates): always, but Map's, Set's,
  MultiMap's and MultiSet's when the comparator's copy construction (for the constructor) or copy
  assignment (for the assignment) throws nothing, HashMap's and HashSet's when the hasher's and the key
  equality's do. So a Vector of containers grows by moving them (vector.md). std leaves these to the
  implementation (MSVC's STL allocates in a list's, a map's and a deque's move constructor).
- A Tuple's move assignment when each element's does (a reference element's: the assignment of what
  it refers to, a copy for an lvalue reference).
- Accessors and empty states, the calls a program makes most: String's and WString's default constructor, size,
  length, capacity, empty, c_str, data and begin/end (String's cbegin/cend, operator== of two Strings too);
  StringView's default constructor and the one from a String, size, length, data, empty, begin/end, cbegin/cend,
  max_size and operator==; UniquePtr's default, nullptr and pointer constructors, get, operator->, operator bool,
  release and reset (DefaultDelete's constructors); SharedPtr's get, operator* and operator->; Optional's default and
  nullopt constructors, hasValue/has_value, operator bool and reset; Function's default and nullptr constructors and
  operator bool; ReferenceWrapper's constructor, get and conversion, ref and cref; Vector's default
  constructor, size, capacity, data, empty, begin/end and clear; Limits' max, min, lowest, epsilon, round_error and
  denorm_min; TypeInfo's name and hashCode; filesystem::path's default constructor. A call of one takes no part in its
  caller's unwinding. Not those whose precondition an assert checks, though std's are noexcept or not: operator[],
  front, back, Optional's operator* and operator-> (a failed assert throws inside a test, and leaving a noexcept
  function would end the test run, stdlib-conformance.md).

## Type traits

The compiler answers the library's traits (std::isSame, isConstructible, isTriviallyDestructible ...), each the
std::is_X_v of its name, among them isLvalueReference, isRvalueReference, isVolatile (an array of volatile elements is
volatile, a reference is not), isObject (no reference, function or void), isScalar (arithmetic, enumeration, pointer,
member pointer, nullptr), isEmpty (a class with no data member, no virtual function and only empty bases; a closure
without captures) and isDefaultConstructible (isConstructible<T>; kpp keeps a class's implicit default constructor
beside its others, design.md 29), and the transformation RemoveAllExtents (std::remove_all_extents_t: every array
level's element). Also isAggregate (std::is_aggregate_v, C++20's [dcl.init.aggr] 1: an array, or a class or union with
no constructor declared or inherited, no private or protected data member, no virtual function of its own or of a base
and no private or protected base; a struct with constructors is none, though it keeps its member-wise construction,
design.md 30). And isTrivial (std::is_trivial_v, [class.prop] 2: trivially copyable with a trivial default
constructor; a class with only other constructors is trivial, as it keeps its implicit default one, design.md 29),
isStandardLayout (std::is_standard_layout_v, [class.prop] 3) and isPod (std::is_pod_v, deprecated in C++20 but there:
trivial and standard layout; the converter writes clang's `__is_pod(T)` as std::isPod). And isUnion (a class declared
`union`, no `union enum`), isDestructible (a reference, a scalar, or a class whose destructor, an implicit one's
bases' and members' too, is neither deleted nor kept from the code outside it), isNothrowDestructible,
hasVirtualDestructor (a class with a virtual function has one, design.md 23b), hasUniqueObjectRepresentations
(trivially copyable, with neither padding nor a float in it, so that equal values are equal bytes) and
isTriviallyConstructible<T, Args...> (no constant, an error, for a class built member by member from given values).
core/TypeTraits.kpp has isScopedEnum (an enumeration that does not convert to an integer), isCompound, isBoundedArray,
isUnboundedArray, isNothrowConvertible, isNothrowConstructible, isNothrowAssignable and core/Function.kpp
isNothrowInvocable and isNothrowInvocableR: the trait without Nothrow, and no function the conversion, construction,
assignment or call makes may throw. core/TypeTraits.kpp has
each boolean trait's class form, named as the trait in UpperCamelCase (IsIntegral, IsPointer, IsBaseOf<Base, Derived>,
IsInvocable<F, Args...>, IsInvocableR<R, F, Args...>, IsConstructible, IsEnum, IsConvertible, IsAssignable, ...:
std::is_integral and the rest): a class of its own derived from BoolConstant of the trait's value, as C++'s is from
std::bool_constant, so a partial specialization deduces T from it and a call given one picks a template's `f(U)`
over `f(TrueType)` (IsSame and IsConst: derived from FalseType, and from TrueType by a partial specialization). Also Negation
(std::negation: `!B::value` so), negation (std::negation_v: `!B::value`), isAssignable and IsAssignable (std::is_assignable_v and std::is_assignable: whether `declval<T>() =
declval<U>()` is well-formed, a requires-expression), InvokeResult (std::invoke_result_t: invoke's result type),
AddVolatile, conjunction and disjunction (std::conjunction_v, disjunction_v), Conjunction and Disjunction
(std::conjunction and std::disjunction, the classes: derived from the first B whose `::value` is false, for Disjunction
true, or from the last B, as C++'s are, the B after it not instantiated) and CommonType (std::common_type_t: `c ?
a : b`'s type, decayed) with its class CommonTypeOf (std::common_type), which has no Type where there is none and which a
program specializes for its own classes, `struct std::CommonTypeOf<Angle, f64> { using Type = Angle; };`;
AddLvalueReference and AddRvalueReference (std::add_lvalue_reference_t, std::add_rvalue_reference_t: of void, and of a
function type with `const` or `&` behind it, that type itself); rank and extent, with their classes Rank and Extent
(std::rank_v, std::extent_v<T, I>: the number of an array type's dimensions, and the length of its dimension I, 0 for
one without a length); isSwappable<T>,
isSwappableWith<T, U>, isNothrowSwappable and isNothrowSwappableWith, with their classes (std::is_swappable_v and its kin:
whether `swap(a, b)` compiles, the swap being the library's or one of the types' namespaces, and whether it may throw);
core/UtilityExt.kpp addressOf (std::addressof: past a class's unary operator&), launder, moveIfNoexcept
(std::move_if_noexcept: `move(x)`, but a const T& where T's move constructor may throw and T can be copied) and
assumeAligned (std::assume_aligned: the pointer as it is, kpp's optimizer making no use of the promise).
core/Concepts.kpp has the concepts ConvertibleTo and EqualityComparable (std::convertible_to: isConvertible<From, To>;
std::equality_comparable: `a == b` and `a != b` well-formed), which a type-constraint names (`{ a.base() } ->
std::ConvertibleTo<i64>`, `template <std::EqualityComparable T>`), so they are concepts: a type-constraint names no
variable template. Also SameAs, DerivedFrom, Integral, SignedIntegral, UnsignedIntegral and FloatingPoint
(std::same_as, derived_from, integral, signed_integral, unsigned_integral, floating_point), defined as C++ defines
them, so that one subsumes another as there (a template taking a SignedIntegral is chosen over one taking an Integral
for an i32): SameAs is isSame both ways; DerivedFrom<D, B> a public base B of D, or D itself, a class; Integral
isIntegral (bool and the character types, a const one too, no reference); SignedIntegral an Integral that isSigned,
UnsignedIntegral one that is not (bool is one); FloatingPoint isFloatingPoint. Invocable, RegularInvocable and Predicate
(std::invocable, regular_invocable, predicate): Invocable<F, Args...> is isInvocable (F called with Args as invoke
calls it), RegularInvocable is Invocable (each subsumes the other, as in C++), Predicate a RegularInvocable whose
result converts to bool. MakeSigned (std::make_signed_t, [meta.trans.sign]) of an unsigned integer type is the signed
one of its size (MakeSigned<u32> is i32), of a signed one itself, of a character type or an enumeration the signed
integer type of its size, keeping const and volatile; of bool, a class or a float no type. MakeUnsigned
(std::make_unsigned_t) is the same with unsigned types. TypeIdentity (std::type_identity_t) is T itself, where no argument
deduces T: a parameter of it takes its T from the other parameters or the template's arguments.

The predicates have no class of their own: C++'s `std::is_integral<T>` as an argument of std::conjunction, disjunction
or negation, or before `::` (`::type`), is `BoolConstant<isIntegral<T>>`, with its `::value`, `::type` and conversion to
bool, so two predicates true of their arguments are one type there, TrueType. The in-place tags are InPlaceType<T> and InPlaceIndex<I> (std::in_place_type_t,
std::in_place_index_t), whose values are inPlaceType<T> and inPlaceIndex<I> (std::in_place_type, std::in_place_index),
and InPlaceTag with its value inPlace (std::in_place_t, std::in_place; Optional's).
