// std's is_swappable and its kin, rank, extent, front_inserter, move_if_noexcept, assume_aligned, contiguous_iterator_tag
// and add_pointer are the library's (Blender's libraries, 2026-12-22: "is not declared").
#include <cstdio>
#include <deque>
#include <iterator>
#include <memory>
#include <type_traits>
#include <utility>

template <typename Outer, std::size_t N = std::extent<Outer>::value>
struct Wrapper
{
  std::remove_extent_t<Outer> array[N];
};

template <typename T>
struct Table
{
  static constexpr bool noexcept_swap = std::is_nothrow_swappable<T>::value && std::is_nothrow_swappable_with<T&, T&>::value;
  static constexpr bool swaps = std::is_swappable<T>::value && std::is_swappable_with<T&, T&>::value;
};

struct Fixed
{
  Fixed() = default;
  Fixed(const Fixed&) = delete;
  Fixed& operator=(const Fixed&) = delete;
};

template <typename It>
struct Span
{
  typedef std::conditional_t<std::is_pointer<It>::value, std::contiguous_iterator_tag, std::random_access_iterator_tag> iterator_category;
};

template <typename T>
int referred(T& value)
{
  typename std::add_pointer<T&>::type p = std::assume_aligned<alignof(T)>(&value);
  std::add_pointer_t<T> q = p;
  return *q;
}

template <typename Container>
void put(std::front_insert_iterator<Container> out, int x)
{
  *out++ = x;
}

int main()
{
  printf("%d %d %d\n", int(std::rank_v<int[2][3]>), int(std::rank<int>::value), int(std::extent_v<int[2][3], 1>));
  printf("%d %d %d %d\n", int(Table<int>::noexcept_swap), int(Table<int>::swaps), int(Table<Fixed>::noexcept_swap), int(Table<Fixed>::swaps));
  printf("%d %d %d\n", int(std::is_swappable_v<Fixed>), int(std::is_nothrow_swappable_v<int*>), int(std::is_swappable_with_v<int&, int&>));
  Wrapper<int[5]> wrapper{};
  printf("%d\n", int(sizeof(wrapper.array) / sizeof(int)));
  std::deque<int> numbers = {3};
  put(std::front_inserter(numbers), 2);
  *std::front_inserter(numbers) = 1;
  for (int x : numbers)
    printf("%d ", x);
  printf("\n");
  int five = 5;
  int copy = std::move_if_noexcept(five);
  printf("%d %d\n", copy, referred(five));
  printf("%d\n", int(std::is_same_v<Span<int*>::iterator_category, std::contiguous_iterator_tag>));
  return 0;
}
