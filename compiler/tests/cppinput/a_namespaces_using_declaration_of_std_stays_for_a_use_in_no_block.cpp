// cppinput: a namespace that has std's swap by a using-declaration beside a function of its own, `using std::swap; void swap();`, and names both where no block is around the use, in an alias's decltype: absl's way to ask whether a type can be swapped. The using-declaration stays there, as kpp finds both by it. Until 2026-12-30 it went, and the traits were false for every type that has no swap of its own, silently
#include <cstdio>
#include <type_traits>
#include <utility>

namespace lib
{
namespace swap_internal
{
using std::swap;
void swap();

template <class T>
using SwappedAs = decltype(swap(std::declval<T&>(), std::declval<T&>()));
template <class T, class IsNoexcept = std::integral_constant<bool, noexcept(swap(std::declval<T&>(), std::declval<T&>()))>>
using QuietlyAs = typename std::enable_if<IsNoexcept::value>::type;

template <class T, class = void>
struct Swaps : std::false_type {};
template <class T>
struct Swaps<T, std::void_t<SwappedAs<T>>> : std::true_type {};
template <class T, class = void>
struct SwapsQuietly : std::false_type {};
template <class T>
struct SwapsQuietly<T, std::void_t<QuietlyAs<T>>> : std::true_type {};

template <class T>
void Swap(T& a, T& b)
{
  swap(a, b);
}
}
using swap_internal::Swap;
}

namespace shop
{
struct Fixed
{
  const int price = 1;
};
struct Loud
{
  int value;
};
void swap(Loud& a, Loud& b)
{
  a.value = b.value = 7;
}
}

int main()
{
  int a = 1, b = 2;
  lib::Swap(a, b);
  shop::Loud c{1}, d{2};
  lib::Swap(c, d);
  printf("%d %d %d %d\n", a, b, c.value, d.value);
  if (!lib::swap_internal::Swaps<int>::value || lib::swap_internal::Swaps<shop::Fixed>::value || !lib::swap_internal::Swaps<shop::Loud>::value)
    return 1;
  if (!lib::swap_internal::SwapsQuietly<int>::value || lib::swap_internal::SwapsQuietly<shop::Loud>::value)
    return 2;
  return a == 2 && b == 1 && c.value == 7 && d.value == 7 ? 0 : 3;
}
