// cppinput: a lambda's requires clauses, the one before its parameters and the one after them, have their names converted
// as any other code: the standard's traits and concepts, a data member and a type of the class around the lambda (the one
// before the parameters was a parse error, so that the file converted without its declarations)
#include <concepts>
#include <cstdint>
#include <cstdio>
#include <type_traits>

template <typename T> concept Small = sizeof(T) <= 4;

struct Limits
{
  using Value = int32_t;
  static constexpr size_t most = 4;

  int count(int64_t given) const
  {
    auto exact = [](auto x) requires std::is_same_v<decltype(x), Value> { return static_cast<int>(x); };
    auto within = []<typename T> requires std::integral<T> && (sizeof(T) <= most) (T x) { return static_cast<int>(x) + 1; };
    return exact(static_cast<int32_t>(given)) + within(static_cast<uint8_t>(given));
  }
};

int main()
{
  auto both = []<typename T> requires Small<T> (T x) requires (!std::is_signed_v<T>) { return x; };
  auto last = [](const std::integral auto &x) noexcept -> int requires (sizeof(x) == 2) { return x; };
  printf("%d %u %d\n", Limits{}.count(5), both(7u), last(static_cast<short>(3)));
}
