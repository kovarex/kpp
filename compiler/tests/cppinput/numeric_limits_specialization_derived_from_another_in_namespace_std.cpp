// cppinput: a specialization of numeric_limits derived from another one of it, both in the program's namespace std
// (Eigen's Half.h: `class numeric_limits<const Eigen::half> : public numeric_limits<Eigen::half> {};`): the base,
// named bare, is std's too and is written as the library's Limits.
#include <limits>

namespace geometry
{
struct Half
{
  unsigned short bits = 0;
};

template <typename = void>
struct HalfLimitsImpl
{
  static constexpr bool is_specialized = true;
  static constexpr int digits = 11;
  static Half max() { return Half{0x7bff}; }
};
}

namespace std
{
template <>
class numeric_limits<geometry::Half> : public geometry::HalfLimitsImpl<> {};
template <>
class numeric_limits<const geometry::Half> : public numeric_limits<geometry::Half> {};
template <>
class numeric_limits<volatile geometry::Half> : public numeric_limits<geometry::Half> {};
}

template <typename T>
int digitsOf() { return std::numeric_limits<T>::digits; }

int main()
{
  int failures = 0;
  if (digitsOf<geometry::Half>() != 11 || digitsOf<const geometry::Half>() != 11) ++failures;
  if (std::numeric_limits<volatile geometry::Half>::max().bits != 0x7bff) ++failures;
  return failures;
}
