// cppinput: `std::conditional<sizeof(A) < sizeof(B), A, B>::type` is the trait's type as `std::conditional<Less, A, B>::type`
// is: a `<` after a parenthesis, a number or a `>` compares, and opens no template arguments, and what stands in
// parentheses closes none. Until 2026-12-22 these kept their `::type`, a member of the type itself (Eigen's
// CompressedStorage, TBB's flow_graph.h).
#include <cstddef>
#include <cstdio>
#include <limits>
#include <type_traits>

template <typename Index, typename StorageIndex>
struct Smaller
{
  typedef typename std::conditional<static_cast<std::size_t>((std::numeric_limits<Index>::max)()) <
                                        static_cast<std::size_t>((std::numeric_limits<StorageIndex>::max)()),
                                    Index, StorageIndex>::type type;
};
template <typename A, typename B>
struct Aligned
{
  using type = typename std::conditional<alignof(A) < alignof(B), B, A>::type;
};
template <int N, typename A, typename B>
using Few = typename std::conditional<3 < N, A, typename std::conditional<(N > 1), B, char>::type>::type;
template <typename A, typename B>
using Sized = typename std::conditional<std::integral_constant<int, sizeof(A)>::value < 4, A, std::make_unsigned<B>>::type;

int main()
{
  const int smaller = int(sizeof(Smaller<long long, int>::type)), other = int(sizeof(Smaller<short, int>::type));
  const int aligned = int(sizeof(Aligned<short, double>::type));
  const int many = int(sizeof(Few<4, double, int>)), two = int(sizeof(Few<2, double, int>)), one = int(sizeof(Few<1, double, int>));
  const int sized = int(sizeof(Sized<short, int>)), made = int(sizeof(Sized<int, short>::type));
  printf("%d %d %d %d %d %d %d %d\n", smaller, other, aligned, many, two, one, sized, made);
  return 0;
}
