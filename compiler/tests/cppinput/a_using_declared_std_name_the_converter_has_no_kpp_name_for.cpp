// cppinput: a namespace's using-declaration of a std name that the converter has no kpp name for (`using std::midpoint;`) goes, and the uses of the name are the library's, `std::midpoint`, or left to their arguments in a template, beside the program's own functions of the name; the name of a function declared after `decltype(auto)` is no use of the using-declaration's (ceres' jet.h: `'midpoint' is not declared`, `decltype(auto) ::fmax(...)`)
#include <cmath>
#include <cstdio>
#include <numeric>
namespace jets
{
struct Jet
{
  double a;
};
using std::fmax;
using std::isnan;
using std::midpoint;
inline Jet midpoint(const Jet& x, const Jet& y)
{
  return Jet{midpoint(x.a, y.a)};
}
inline bool isnan(const Jet& x)
{
  return isnan(x.a);
}
template <typename L, typename R>
  requires requires(const L& x, const R& y) { x.a + y.a; }
inline decltype(auto) fmax(const L& x, const R& y)
{
  if (isnan(x) || isnan(y))
    return isnan(x) ? Jet{y.a} : Jet{x.a};
  return Jet{midpoint(x, y).a * 2};
}
template <typename T>
T middle(T a, T b)
{
  return midpoint(a, b);
}
double largest(double a, double b)
{
  return fmax(a, b);
}
} // namespace jets
int main()
{
  const jets::Jet sum = fmax(jets::Jet{1}, jets::Jet{3});
  const jets::Jet between = jets::middle(jets::Jet{1}, jets::Jet{2});
  const double number = jets::middle(2.0, 4.0), more = jets::largest(1.0, 2.0);
  printf("%g %g %g %g\n", sum.a, between.a, number, more);
  return 0;
}
