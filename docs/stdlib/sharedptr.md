# SharedPtr<T>, WeakPtr<T>, EnableSharedFromThis<T>

## SharedPtr

Shared ownership of one object on the heap. Every SharedPtr that shares the object counts as one
owner; when the last owner goes (destroyed, assigned, reset or released), the object is deleted.
The owners and the weak references (below) are counted in a control block, which the first owner
creates.

- The object is deleted as the type it was given as: `SharedPtr<Base> p(new Derived())` and
  `SharedPtr<Base> p(SharedPtr<Derived>(new Derived()))` delete a Derived even when Base has no
  virtual destructor. One given with a deleter goes to that deleter in place of being deleted.
- Two SharedPtrs share ownership only when one was made from the other (copy, conversion,
  `WeakPtr::lock`, `shared_from_this`). Two SharedPtrs each made from the same raw pointer both
  own it and delete it twice: the program is wrong.
- Thread safety: the counts change atomically. Different SharedPtr and WeakPtr objects that share
  one object may be copied, assigned and destroyed on different threads at the same time; the
  object is deleted exactly once and the control block freed exactly once. One SharedPtr object
  used from several threads at once, with at least one of them changing it, is a data race, as
  for any other object.
- A `SharedPtr<T[]>` (or `SharedPtr<T[N]>`) owns an array made with `new[]`, deleted with `delete[]`: its pointers are
  to an element, `element_type*`, and `p[i]` is an element.

Members:
- `SharedPtr()`, `SharedPtr(nullptr)`: no object, `use_count()` 0.
- `explicit SharedPtr(U* object)`, when a U* converts to T*: owns object (made with new, deleted as a
  U), or nothing for null.
- `SharedPtr(U* object, D deleter)`, when a U* converts to T* and deleter(object) is a call: owns
  object, which the last owner gives to the deleter (a function, a lambda, a function object), held
  with the owners. A null object is owned as well (`use_count()` is 1) and goes to the deleter.
  `SharedPtr(nullptr, deleter)`: the deleter is called with nullptr. Where there is no memory for the
  control block, the object goes to the deleter and the failure is thrown on.
- copy and move; a copy adds an owner, a move takes the other's place and leaves it empty.
- From `SharedPtr<U>` (copy or move) when a U* converts to T* (U derives from T, or T is const U):
  the same owners.
- From `UniquePtr<U>&&` when a U* converts to T*: owns what the UniquePtr owned, which is left
  empty. A `SharedPtr<T[]>` from a `UniqueArray<T>&&` the same.
- `SharedPtr(other, object)`, other a `SharedPtr<U>` (copy or move): holds object and shares
  other's owners (std::shared_ptr's aliasing constructor), which keep alive, and in the end delete,
  what they own, not object: a member or a base of it, or the object cast. From an empty other it
  owns nothing but holds object.
- `operator=` from SharedPtr (copy, move) and nullptr; `reset()`, `release()`: give up this
  owner; `reset(U* object)` and `reset(U* object, D deleter)`: then own object, as the constructors do.
- `get()`, `*`, `->`, `explicit operator bool`, `!`; `==`, `!=`, `<` compare the pointers (and
  with nullptr).
- `use_count()` / `useCount()`: the number of owners, 0 when empty. With other threads changing the
  owners the value can be out of date when it is read.
- `swap(other)`.
- `element_type`: T, or the element of an array T. For an array the constructors and `reset` take a pointer to its
  element type, not to a class deriving from it.

`makeShared<T>(args...)`: a SharedPtr owning a new T made of the arguments, forwarded, in a block of its own with the
global placement new (std::make_shared's `::new (pv) T(args...)`), and destroyed and given back the same way: T's own
operator new and operator delete are never called, not when its constructor throws either
(library/make_shared_never_calls_the_classs_operator_new). A `SharedPtr(new T(...))` deletes its object with `delete`.
`makeShared<T[]>(n)`: a SharedPtr<T[]> owning n elements, value-initialized; C++'s forms with a value for the elements and
of a T[N] are missing.

`staticPointerCast<T>(p)`, `dynamicPointerCast<T>(p)`, `constPointerCast<T>(p)` and `reinterpretPointerCast<T>(p)`
(std::static_pointer_cast ...): a SharedPtr<T> to p's object, its pointer cast as static_cast, dynamic_cast, const_cast or
reinterpret_cast casts it, sharing p's owners: copied from p, or taken from a p moved in, which is left empty.
dynamicPointerCast's is empty where the dynamic_cast gives null, and a p moved in then keeps its owner.

## WeakPtr

A reference to an object owned by SharedPtrs that does not own it: the object can be deleted
while WeakPtrs to it remain. The control block lives while a SharedPtr or a WeakPtr uses it.

Members: `WeakPtr()`, from `SharedPtr<T>`, copy, move, assignment from all three; `reset()`;
`expired()`: true when no owner is left; `use_count()`; `lock()`: a SharedPtr that shares
ownership if the object still lives, an empty one otherwise. `lock()` is atomic: it never returns
an owner of an object that another thread is deleting.

## EnableSharedFromThis

A base class for objects that need a SharedPtr to themselves: `struct Session :
EnableSharedFromThis<Session>`. When a SharedPtr takes ownership of an object that derives from
it (`makeShared`, `SharedPtr(U*)`, `reset(U*)`, each with a deleter too, or from a UniquePtr) and the object has no living
owner yet, the object records that SharedPtr's ownership (as a weak reference). Then:

- `shared_from_this()` / `sharedFromThis()`: a SharedPtr<T> sharing that ownership; a const
  object gives SharedPtr<const T>. If no SharedPtr owns the object (it was made on the stack, with
  new and not given to a SharedPtr, or its owners are gone), it throws BadWeakPtr.
- `weak_from_this()` / `weakFromThis()`: a WeakPtr<T> to it, empty when no SharedPtr owns it.
- Copying or assigning an object copies nothing of this: the copy is not owned until a SharedPtr
  takes it.
- A class derived from one that derives from EnableSharedFromThis<Base> works the same way;
  `shared_from_this()` then gives SharedPtr<Base>.

`BadWeakPtr`: an Exception, what shared_from_this() throws.

## Atomic access

`atomicLoad(&p)`, `atomicStore(&p, q)` and `atomicExchange(&p, q)` read, write and exchange the
SharedPtr p as one indivisible step with respect to each other (and to the other calls of these
functions on p): `atomicLoad` returns a copy sharing ownership, `atomicExchange` the SharedPtr p
held before. They are not lock-free (`atomicIsLockFree(&p)` is false): each takes one of sixteen
locks, picked by p's address. A plain read or write of p is not synchronised with them. An object
whose last owner is replaced is deleted after the lock is released. For a SharedPtr that is only
ever used this way, `Atomic<SharedPtr<T>>` (atomic.md) says so in its type.
