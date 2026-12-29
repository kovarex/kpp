// cppinput: std's names of errors (bad_cast, bad_variant_access), scans, shifts, for_each_n,
// lexicographical_compare_three_way and a ratio's arithmetic are the library's
#include <algorithm>
#include <compare>
#include <functional>
#include <iterator>
#include <numeric>
#include <ratio>
#include <type_traits>
#include <typeinfo>
#include <variant>
#include <vector>

struct Base
{
  virtual ~Base() = default;
};
struct Heir : Base
{
  int own = 5;
};
struct Other : Base
{
  int own = 6;
};

static int cast(Base& base)
{
  try
  {
    return dynamic_cast<Other&>(base).own;
  }
  catch (const std::bad_cast&)
  {
    return -1;
  }
}

static float number(const std::variant<int, float>& either)
{
  try
  {
    if (!std::holds_alternative<float>(either))
      throw std::bad_variant_access();
    return std::get<float>(either);
  }
  catch (const std::bad_variant_access&)
  {
    return -2.0f;
  }
}

static bool are(const std::vector<int>& values, const std::vector<int>& wanted)
{
  return values == wanted;
}

using Half = std::ratio<1, 2>;
using Third = std::ratio<1, 3>;
using Sum = std::ratio_add<Half, Third>;
using Difference = std::ratio_subtract<Half, Third>;
using Product = std::ratio_multiply<Half, Third>;
using Quotient = std::ratio_divide<Half, Third>;
static_assert(Sum::num == 5 && Sum::den == 6 && Difference::num == 1 && Difference::den == 6);
static_assert(Product::num == 1 && Product::den == 6 && Quotient::num == 3 && Quotient::den == 2);
static_assert(std::ratio_equal_v<Half, std::ratio<2, 4>> && std::ratio_not_equal_v<Half, Third> &&
              std::ratio_less_v<Third, Half>);
static_assert(std::ratio_less_equal_v<Half, Half> && std::ratio_greater_v<Half, Third> &&
              std::ratio_greater_equal_v<Half, Third>);
static_assert(std::sized_sentinel_for<std::vector<int>::iterator, std::vector<int>::iterator>);
static_assert(std::is_same_v<std::unwrap_ref_decay_t<std::reference_wrapper<int>>, int&>);

int main()
{
  Heir heir;
  Other other;
  if (cast(heir) != -1 || cast(other) != 6 || heir.own != 5)
    return 1;
  if (number(std::variant<int, float>(5)) != -2.0f || number(std::variant<int, float>(1.5f)) != 1.5f)
    return 2;
  const std::vector<int> v = {1, 2, 3, 4, 5};
  std::vector<int> out(5);
  const auto add = [](int a, int b) { return a + b; };
  const auto multiply = [](int a, int b) { return a * b; };
  const auto square = [](int x) { return x * x; };
  std::exclusive_scan(v.begin(), v.end(), out.begin(), 10);
  if (!are(out, {10, 11, 13, 16, 20}))
    return 3;
  std::exclusive_scan(v.begin(), v.end(), out.begin(), 2, multiply);
  if (!are(out, {2, 2, 4, 12, 48}))
    return 4;
  std::inclusive_scan(v.begin(), v.end(), out.begin());
  if (!are(out, {1, 3, 6, 10, 15}))
    return 5;
  std::inclusive_scan(v.begin(), v.end(), out.begin(), multiply, 3);
  if (!are(out, {3, 6, 18, 72, 360}))
    return 6;
  std::transform_exclusive_scan(v.begin(), v.end(), out.begin(), 1, add, square);
  if (!are(out, {1, 2, 6, 15, 31}))
    return 7;
  std::transform_inclusive_scan(v.begin(), v.end(), out.begin(), add, square, 1);
  if (!are(out, {2, 6, 15, 31, 56}))
    return 8;
  std::vector<int> shifted = v;
  shifted.erase(std::shift_left(shifted.begin(), shifted.end(), 2), shifted.end());
  if (!are(shifted, {3, 4, 5}))
    return 9;
  shifted = v;
  shifted.erase(shifted.begin(), std::shift_right(shifted.begin(), shifted.end(), 2));
  if (!are(shifted, {1, 2, 3}))
    return 10;
  int sum = 0;
  if (*std::for_each_n(v.begin(), 3, [&sum](int x) { sum += x; }) != 4 || sum != 6)
    return 11;
  const std::vector<int> bigger = {1, 2, 4};
  if (!(std::lexicographical_compare_three_way(v.begin(), v.end(), bigger.begin(), bigger.end()) < 0))
    return 12;
  return 0;
}
