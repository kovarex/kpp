// cppinput: the standard's core concepts (std::integral, std::same_as, std::derived_from, std::signed_integral,
// std::unsigned_integral, std::floating_point) convert to the library's std::Integral and the others, as OpenTTD's
// pool_type.hpp and tilearea_wrapper.h name them, where they kept their names and were undeclared
#include <concepts>
#include <cstdint>

struct PoolID
{
  int32_t value = 0;
  constexpr auto operator+(const std::integral auto &val) const { return this->value + val; }
};

template <typename T>
concept TileIterator = requires(T iter) { { *iter } -> std::same_as<int32_t>; };

struct Iter
{
  int32_t at = 3;
  int32_t operator*() const { return this->at; }
};

struct Base {};
struct Derived : Base {};

template <std::derived_from<Base> T> constexpr int Depth() { return 1; }
template <std::signed_integral T> constexpr int Sign(T) { return -1; }
template <std::unsigned_integral T> constexpr int Sign(T) { return 1; }
template <std::floating_point T> constexpr int Sign(T) { return 0; }

int main()
{
  PoolID id{4};
  return id + 1 == 5 && TileIterator<Iter> && Depth<Derived>() == 1 && Sign(-2) == -1 && Sign(2u) == 1 && Sign(2.0) == 0 ? 0 : 1;
}
