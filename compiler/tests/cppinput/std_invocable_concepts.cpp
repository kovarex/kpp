// cppinput: std::invocable, std::regular_invocable and std::predicate convert to the library's std::Invocable,
// std::RegularInvocable and std::Predicate, as Blender's BLI_index_mask.hh names std::invocable in the concepts of
// IndexMask::foreach_index, where it kept its name and was undeclared (2,393 errors of kpp's check of Blender's
// conversion, each a foreach_index call whose constraint could not be evaluated)
#include <concepts>
#include <cstdint>

template<typename Fn> concept IndexFn = std::invocable<Fn, int64_t>;
template<typename Fn> concept IndexPosFn = std::invocable<Fn, int64_t, int64_t>;
template<typename Fn> concept ForeachIndexFn = IndexFn<Fn> || IndexPosFn<Fn>;

template<ForeachIndexFn Fn> int64_t foreach_index(int64_t count, Fn &&fn)
{
  int64_t sum = 0;
  for (int64_t i = 0; i < count; i++) {
    if constexpr (IndexPosFn<Fn>) {
      sum += fn(i * 10, i);
    }
    else {
      sum += fn(i);
    }
  }
  return sum;
}

template<std::regular_invocable<int> F> int twice(F f) { return f(1) + f(2); }

template<typename F> bool holds(F f) requires std::predicate<F, int> { return f(3); }

int main()
{
  int64_t a = foreach_index(4, [](int64_t i) { return i; });
  int64_t b = foreach_index(4, [](int64_t i, int64_t pos) { return i + pos; });
  int c = twice([](int x) { return x * 5; });
  bool d = holds([](int x) { return x > 2; });
  return a == 6 && b == 66 && c == 15 && d ? 0 : 1;
}
