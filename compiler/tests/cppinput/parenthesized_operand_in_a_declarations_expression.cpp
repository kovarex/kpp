// cppinput: a parenthesized name called in an expression of a declaration outside a function body is an operand, not
// the declarator name in parentheses that C's `int (lua_gettop)(lua_State* L);` writes: a trailing return type's
// `decltype(Forward<CallableType>(Callable)())` (Unreal's Async, Core/Public/Async/Async.h), a noexcept operand, and an
// initializer after `=` at namespace scope. The converter unwrapped each (`Forward<CallableType>Callable()`, a parse
// error): the first two since 2026-12-03, the last always.
template <typename T>
T&& Forward(T& t)
{
  return static_cast<T&&>(t);
}

template <typename T>
struct Future
{
  T value;
};

template <typename CallableType>
auto Async(CallableType&& Callable) noexcept(noexcept(Forward<CallableType>(Callable)())) -> Future<decltype(Forward<CallableType>(Callable)())>
{
  return Future<decltype(Forward<CallableType>(Callable)())>{Forward<CallableType>(Callable)()};
}

struct Maker
{
  int seed;
  int operator()() const { return seed * 2; }
};

template <typename T>
Maker Make(T seed)
{
  return Maker{seed};
}

int seed = 21;
int doubled = Make<int>(seed)();

int main()
{
  Future<int> future = Async([] { return 3; });
  return future.value == 3 && doubled == 42 ? 0 : 1;
}
