// cppinput: a class template of namespace std whose `<` stands on a line of its own, as ceres's jet_traits.h writes
// its base classes: the list's last `0>>`, which closes two others, is no shift after a comparison (until 2026-12-22
// it was taken for the right side of one and written `(0>>`, a parse error).
#include <type_traits>

template <int... I>
struct Values {};
template <typename... T>
struct Ranks { using type = Values<int(sizeof(T))...>; };
template <typename... T>
using Ranks_t = typename Ranks<T...>::type;
template <typename V, int N>
struct Remove { using type = V; };
template <typename V, int N>
using Remove_t = typename Remove<V, N>::type;
template <typename V>
constexpr bool allEqual_v = true;

template <typename... Types>
// the traits
struct Compatible : std::integral_constant
<
    bool,
    sizeof...(Types) != 0 &&
    // the ranks
    allEqual_v<Remove_t<Ranks_t<Types...>, 0>>
>
// the end
{};

int main()
{
  int width = 64, mip = 2, size = 5;
  return Compatible<int>::value && size < width >> mip ? 0 : 1;
}
