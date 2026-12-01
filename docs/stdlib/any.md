# Any

One value of any copyable type, or none ("empty") (std::any). The value lives on the heap: an Any is two pointers,
and making a value allocates it, however small it is.

- The value's type is the decayed type D it was made as, as a by-value parameter's: without its reference and const,
  an array's a pointer to its first element and a function's a pointer to it. anyCast gives the value back as that
  type only: two types are two however alike their code or their names (an `i32` held is no `u32`, an `a::Foo*` no
  `b::Foo*`).
- An empty Any holds no value.
- A copy of an Any copies its value (T's copy constructor); a move takes the value without copying it and leaves the
  source empty.
- Giving the value up (`reset()`, an assignment, `emplace`, being destroyed) destroys it (T's destructor) and frees
  its memory.
- Nothing is thread-safe beyond what T is.

Members:
- `Any()`: empty. `Any(const Any& other)`: a copy of other's value, empty when other is. `Any(Any&& other)`
  (noexcept): other's value, other empty.
- `Any(T&& value)` for a value of any type but Any whose decayed type D can be copied (implicit: std::any's
  converting constructor): holds a D copied or moved from value.
- `= other` (copy or move), `= value` of any other type D can be copied: holds what the constructor of the same
  argument would; when making it throws, the Any keeps the value it had.
- `emplace<T>(args...)` for a T whose decayed type D can be copied: destroys the value held, if any, then holds a D
  made from args, and returns a reference to it; when making it throws, the Any is empty.
- `reset()` (noexcept): destroys the value held, if any; empty afterwards.
- `has_value()` / `hasValue()` (noexcept).
- `type()` (noexcept): the TypeInfo of the value's type (`typeid(D)`), `typeid(void)` when empty.
- `swap(other)` (noexcept): the two values are swapped, none of them copied or moved.
- `holding<T>()` (noexcept): anyCast's pointer form as a member, a `const T*` to the value when it is a T, else null.

`anyCast<T>(const Any* a)`, `anyCast<T>(Any* a)` (noexcept): a pointer to a's value when it is a T (T's const is the
pointer's: `anyCast<const i32>(&a)` points at the i32 held), null when it is of another type, when a is empty and when
a is null. `anyCast<T>(const Any& a)`, `anyCast<T>(Any& a)`: a's value as a T, a copy, or a reference to the value held
when T is a reference (`anyCast<String&>(a) << " more"` changes it); BadAnyCast when a holds no value of T without its
reference and const. `anyCast<T>(Any&& a)`: the same, the value moved out when T is no reference.

`makeAny<T>(args...)`: an Any holding a T made from args (std::make_any). `BadAnyCast`: a BadCast (std::bad_any_cast),
what anyCast throws; its what() is "bad any_cast".
