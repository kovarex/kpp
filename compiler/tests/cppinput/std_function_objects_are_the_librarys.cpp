// cppinput: the standard library's arithmetic, logical and bitwise function objects, less_equal and greater_equal are
// the library's Plus ... BitNot, LessEqual and GreaterEqual, named with their arguments or without them (`plus<>()`,
// `logical_or()`): Blender's array_utils reduces with `plus<>()`, `logical_or()` and `logical_and<>()`, which the
// conversion wrote bare ("'plus' is not declared"); greater_equal and less_equal of a NaN are false, as the operators are
#include <functional>
#include <limits>
#include <numeric>
#include <vector>

int main()
{
  std::vector<int> values = {1, 2, 3, 4};
  std::vector<bool> flags = {false, true, false};
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const bool sums = std::accumulate(values.begin(), values.end(), 0, std::plus<>()) == 10 &&
                    std::accumulate(values.begin(), values.end(), 1, std::multiplies<int>()) == 24;
  const bool logic = std::accumulate(flags.begin(), flags.end(), false, std::logical_or()) &&
                     !std::accumulate(flags.begin(), flags.end(), true, std::logical_and<>()) && !std::logical_not<bool>()(true);
  const bool arithmetic = std::minus<int>()(1, 2) == -1 && std::divides<double>()(1, 4) == 0.25 &&
                          std::modulus<int>()(-7, 3) == -1 && std::negate<int>()(5) == -5;
  const bool bits = std::bit_and<unsigned>()(12, 10) == 8 && std::bit_or<unsigned>()(12, 10) == 14 &&
                    std::bit_xor<unsigned>()(12, 10) == 6 && std::bit_not<unsigned char>()(1) == 254;
  const bool order = std::less_equal<>()(2, 2) && !std::greater_equal<double>()(nan, 1.0) && !std::less_equal<double>()(nan, 1.0);
  return sums && logic && arithmetic && bits && order ? 0 : 1;
}
