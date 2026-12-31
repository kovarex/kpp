# Atomic<T>

A value that threads read and write without a lock of their own: every operation on an
`Atomic<T>` happens as one indivisible step. An operation given no memory order is sequentially
consistent: all of them, on every Atomic, appear in one order that every thread agrees on, and an
operation by one thread that reads a value written by another also sees everything that thread did
before the write. One given a weaker order promises what C++ promises of it.

## Atomic<T> for small T

T is any type of 1, 2, 4 or 8 bytes that is copied by copying its bytes: the integer types and
bool, `float` and `double`, enumerations, pointers, and small structs such as a time point or a
pair of 32-bit integers. Another size does not compile. The value is aligned to its size; the
operations move it as its bytes and never convert it (an `Atomic<double>` holds 0.75 exactly). All
of them are lock-free.

Members:
- `Atomic()`: the value is `T()`. `Atomic(value)`. Not copyable or movable.
- `load()`, and the conversion to T: the value. `store(value)`, and `= value`.
- `exchange(value)`: stores value, returns the value before.
- `compareExchange(expected, desired)` / `compare_exchange_strong` / `compare_exchange_weak`: when
  the value's bytes equal expected's, stores desired and returns true; otherwise returns false and
  sets expected to the value. It never fails spuriously.
- Integers: `fetchAdd(delta)` / `fetch_add`, `fetchSub(delta)` / `fetch_sub`, returning the value
  before; `++`, `--` (prefix returns the new value, postfix the old), `+=`, `-=` (returning the new
  value). The arithmetic wraps around for every integer type, signed ones too.
- Integers (not bool): `fetchAnd(mask)` / `fetch_and`, `fetchOr` / `fetch_or`, `fetchXor` /
  `fetch_xor`, returning the value before; `&=`, `|=`, `^=` returning the new value. Each is one
  atomic read-modify-write instruction where the processor has one (on x86-64, `lock and`, `lock or`,
  `lock xor` when the value before is not used, and a compare-exchange loop when it is).
- Floating point: `fetchAdd`, `fetchSub`, `+=`, `-=` as for integers, each one indivisible.
- Pointers (`Atomic<T*>`): `fetchAdd(n)` / `fetch_add`, `fetchSub(n)` / `fetch_sub`, `++`, `--`,
  `+=`, `-=` move the pointer by n elements of T, as pointer arithmetic does.
- Every operation also takes C++'s memory-order arguments (`load(order)`, `store(value, order)`,
  `exchange`, `compareExchange` and `compare_exchange_strong`/`_weak` with one order or a success
  and a failure order, `fetchAdd` ... `fetchXor` and `fetch_add` ... `fetch_xor`, `wait`):
  `MemoryOrder` (also `memory_order`) relaxed, consume, acquire, release, acq_rel, seq_cst, and the
  constants `memory_order_relaxed` ... `memory_order_seq_cst`. Each operation is done in the order it
  is given, consume as acquire; a constant order costs nothing in an optimized build (the same
  instruction as C++'s), and one chosen at run time picks among the instructions. A compare-exchange
  given one order fails in acquire for acq_rel, relaxed for release, and that order otherwise. An
  order C++ gives an operation none of (a load's release or acq_rel, a store's acquire, consume or
  acq_rel, a failure's release or acq_rel) is sequentially consistent. `wait` is sequentially
  consistent whatever its order.
- `== value`, `!= value`, on either side, and of two Atomics: comparisons of the loaded values.
- `is_lock_free()`: true.
- `wait(old)`: blocks while the value's bytes equal old's; returns at once when they differ.
  `notifyOne()` / `notify_one`, `notifyAll()` / `notify_all`: wake the threads waiting on this
  Atomic, which return when a store has changed the value (a waiter may also wake when nothing
  changed and then waits on; notifyOne may wake more than one). Waiting blocks in a lock and
  condition variable chosen by the Atomic's address, not lock-free.

## AtomicFlag

A flag that is set and tested in one step (std::atomic_flag), clear when it is made (`AtomicFlag flag;`, or `= {}` as
C++'s ATOMIC_FLAG_INIT). Not copyable.

- `testAndSet(order)` / `test_and_set`: sets it, returns whether it was set. `clear(order)`: clears it. `test(order)`:
  whether it is set. Without an order each is sequentially consistent.
- `wait(old, order)`, `notifyOne()` / `notify_one`, `notifyAll()` / `notify_all`: as Atomic's.

## AtomicRef<T>

The operations of `Atomic<T>` on a T that lives elsewhere (C++'s `atomic_ref`): a field of a struct, an element
of an array, a local that threads share for a while. T is what `Atomic<T>` takes, and every operation is
lock-free. While an AtomicRef to an object is in use, every access to the object that may race with it goes
through an AtomicRef (or an Atomic) too.

- `AtomicRef(T& object)`: the object must be aligned to `required_alignment`, which is `sizeof(T)`; a debug
  build asserts it. A struct of two `i32` is aligned to 4 where it is declared, so it needs `alignas(8)`.
- A copy refers to the same object; an AtomicRef is not assignable from another (`= value` stores).
- The members of `Atomic<T>` for small T, each `const` (they change the object, not the AtomicRef), with the
  same memory orders: `load`, `store`, `= value`, the conversion to T, `exchange`, `compareExchange` and
  `compare_exchange_strong`/`_weak`, the arithmetic and bitwise operations of its kind of T, `==`, `wait`,
  `notifyOne`/`notify_one`, `notifyAll`/`notify_all`, `is_lock_free()`.
- `address()`: the object. `required_alignment`, `is_always_lock_free` (true), `value_type`, `difference_type`.
- An AtomicRef works on the object as an `Atomic<T>` at its address does: AtomicRefs to one object, and an
  Atomic there, wait for and notify each other.

## Atomic<SharedPtr<T>>

A SharedPtr that threads load and store as a whole (the reference counts of SharedPtr are atomic
already; this makes replacing which object it points to atomic too). Each operation takes a lock
held by the Atomic, so it is not lock-free; `is_lock_free()` is false.

Members: `Atomic()` (empty), `Atomic(SharedPtr<T>)`; `load()` and the conversion to SharedPtr<T>
(a copy, sharing ownership); `store(p)` and `= p`; `exchange(p)`: the SharedPtr held before;
`compareExchange(expected, desired)` / `compare_exchange_strong` / `compare_exchange_weak`: true
and desired stored when the value holds the same object with the same ownership as expected,
otherwise false and expected set to the value. An object whose last owner is replaced is deleted
after the lock is released. Each but the conversions also takes a memory order (a compare-exchange one for both or
one for success and one for failure), which changes nothing: it takes the lock.

The free functions on a plain SharedPtr (`atomicLoad`, `atomicStore`, `atomicExchange`) are in
sharedptr.md. On an `Atomic<T>*` (C++'s `std::atomic_load`, `atomic_fetch_or` ...): `atomicLoad(a)`, `atomicStore(a,
value)`, `atomicExchange(a, value)`, `atomicFetchAdd(a, delta)`, `atomicFetchSub`, `atomicFetchAnd(a, mask)`,
`atomicFetchOr`, `atomicFetchXor`, each the member of that name, returning what it returns; `atomicCompareExchange(a,
&expected, desired)`, the member's too. T is the Atomic's alone: `atomicStore(&count, 1)` of an `Atomic<u32>`. Each takes
a memory order last (atomicCompareExchange two, of success and of failure), as C++'s `_explicit` functions do.

`atomicThreadFence(order)` / `atomic_thread_fence` and `atomicSignalFence(order)` /
`atomic_signal_fence`: a fence in that order (none for relaxed); a signal fence orders accesses only
against the same thread (what the compiler may move, not the processor).

*Differences from C++*: an order C++ leaves undefined for an operation is sequentially consistent,
`compare_exchange_weak` never fails spuriously, `Atomic<SharedPtr<T>>` takes its lock whatever the
order, and there is no Atomic of a type larger than 8 bytes other than SharedPtr, nor an AtomicRef of one.
An AtomicRef of an object not aligned to `required_alignment` is an assertion failure in a debug build.
