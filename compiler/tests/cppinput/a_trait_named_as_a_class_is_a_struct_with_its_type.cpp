// cppinput: a trait of std's that gives a type, named as the class it is and not by its `::type`, is a struct with a member
// `type`: as a base (abseil's ForwardT and Elem) and through an alias (Eigen's conj_expr_if, json's value_return_type). The
// library's trait is the type itself: until 2026-12-22 `ForwardT<T>::type` was no member, or the chosen type's own `type`,
// silently (Plain, Own).
#include <cstdio>
#include <tuple>
#include <type_traits>

struct Given
{
  using type = char;
  int x;
};

template <typename T>
struct ForwardT : std::conditional<(sizeof(T) <= 4), T, T&&> {};

template <typename Tuple, size_t I>
struct Elem;
template <typename... B>
struct Row {};
template <typename... B, size_t I>
struct Elem<Row<B...>, I>
    : std::tuple_element<I, std::tuple<B...>> {};

template <typename T>
struct Bare : public std::remove_cv<T>
{
  static const int size = 3;
};

struct Own : std::conditional<true, Given, int>{};
using Plain = std::conditional<true, Given, int>;

template <bool C, typename T>
using conj_expr_if = std::conditional<!C, const T&, T*>;

class Values
{
  template <typename T>
  using Returned = std::conditional<sizeof(T) == 1, Given, typename std::decay<T>::type>;

public:
  template <typename T>
  static typename Returned<T>::type make(T value)
  {
    return typename Returned<T>::type{value};
  }
};

template <typename Function, typename... Args>
struct Caller;
template <typename R, typename... Args>
struct Caller<R(Args...)>
{
  using Invoker = R (*)(typename ForwardT<Args>::type...);
  Invoker invoker;
};

int small(int a, char b)
{
  return a - b;
}

int main()
{
  const int forwarded = std::is_same<ForwardT<int>::type, int>::value + 2 * std::is_same<ForwardT<double>::type, double&&>::value;
  const int elements = std::is_same<Elem<Row<char, double>, 1>::type, double>::value + 2 * std::is_same<Elem<Row<Given, int>, 0>::type, Given>::value;
  const int bare = std::is_same<Bare<const volatile long>::type, long>::value + 2 * Bare<int>::size;
  printf("%d %d %d\n", forwarded, elements, bare);
  const bool ofBase = std::is_same<Own::type, Given>::value, ofAlias = std::is_same<Plain::type, Given>::value;
  const int chosen = std::is_same<conj_expr_if<true, int>::type, int*>::value + 2 * std::is_same<conj_expr_if<false, int>::type, const int&>::value;
  printf("%d %d\n", ofBase + 2 * ofAlias, chosen);
  Given made = Values::make('a');
  double kept = Values::make(2.5);
  printf("%d %g\n", made.x, kept);
  Caller<int(int, char)> caller{small};
  Caller<int(int, Row<int>, double)> other{nullptr};
  Elem<Row<int, Given>, 0>::type first = 7;
  printf("%d %d %d\n", caller.invoker(9, 2), other.invoker == nullptr, first);
  return 0;
}
