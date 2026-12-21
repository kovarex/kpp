// The std traits' classes where a type stands (a template's argument, an alias, `::type`), negation_v and the
// in-place tags' values: each as C++ has it.
#include <cstdio>
#include <type_traits>
#include <utility>
#include <ratio>

template <class T>
using IsNumber = std::disjunction<std::is_integral<T>, std::is_floating_point<T>>;

template <class T, class U>
constexpr bool bothPointers = std::conjunction<std::is_pointer<T>, std::is_pointer<U>>::value;

template <class R, class F>
constexpr bool returns = std::disjunction<std::is_invocable_r<R, F>, std::is_void<R>>::value;

template <class T>
using Signed = typename std::is_signed<T>::type;

int one() { return 1; }

struct Box {
  int value = 0;
  template <class T>
  Box(std::in_place_type_t<T>, int v) : value(v + int(sizeof(T))) {}
  Box(std::in_place_t, int v) : value(-v) {}
};

int main() {
  bool numbers = IsNumber<int>::value && IsNumber<double>::value && !IsNumber<int *>::value;
  bool pointers = bothPointers<int *, char *> && !bothPointers<int *, int>;
  bool invocable = returns<long, int (*)()> && !returns<int *, int (*)()>;
  bool sign = Signed<int>::value && !Signed<unsigned>::value;
  bool negated = std::negation_v<std::is_pointer<int>> && !std::negation_v<std::is_unsigned<unsigned>>;
  Box typed(std::in_place_type<long long>, 2);
  Box plain(std::in_place, 5);
  long long femto = std::femto::den, pico = std::pico::den, atto = std::atto::den;
  std::printf("%d %d %d %d %d %d %d %lld %lld %lld\n", numbers, pointers, invocable, sign, negated, typed.value, plain.value,
              femto, pico, atto);
  return numbers && pointers && invocable && sign && negated && typed.value == 10 && plain.value == -5 &&
                 femto == 1000000000000000LL && pico == 1000000000000LL && atto == 1000000000000000000LL
             ? 0
             : 1;
}
