// cppinput: a program's own isnan, isinf and isfinite whose result is a template's instance, `Mask<T> isnan(const Array<T>& x)`,
// written out or by a macro that has the name in parentheses (Eigen's GlobalFunctions.h), keep their names: until 2026-12-23 each
// was declared `std::isnan`, inside the program's namespace
#include <cmath>
#include <cstdio>

namespace vectors
{
template<typename T>
struct Array
{
  T first, second;
};
template<typename T>
struct Mask
{
  bool first, second;
};
template<typename T>
Mask<T> isnan(const Array<T>& x)
{
  return Mask<T>{std::isnan(x.first), std::isnan(x.second)};
}
#define DECLARE_OF_ARRAYS(NAME)                               \
  template<typename T>                                        \
  inline Mask<T>(NAME)(const Array<T>& x)                     \
  {                                                           \
    return Mask<T>{std::NAME(x.first), std::NAME(x.second)};  \
  }
DECLARE_OF_ARRAYS(isinf)
DECLARE_OF_ARRAYS(isfinite)
}

template<typename T>
int countOf(const vectors::Mask<T>& mask)
{
  return (mask.first ? 1 : 0) + (mask.second ? 1 : 0);
}

int main()
{
  double zero = 0;
  const vectors::Array<double> values = {1.0, 1.0 / zero};
  const vectors::Array<double> others = {zero / zero, 2.0};
  int found = countOf(isnan(others)) * 100 + countOf(isinf(values)) * 10 + countOf(isfinite(values));
  printf("%d %d\n", found, countOf(vectors::isnan(values)));
  return 0;
}
