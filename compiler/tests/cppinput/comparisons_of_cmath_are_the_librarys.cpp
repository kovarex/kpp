// cppinput: <cmath>'s comparisons, functions of std's in C++ and macros of C's: the library's, `std::isless`, and beside functions of the
// program's of their names both, by using-declarations (ceres' Jet). Until 2026-12-31 kpp had none of them.
#include <cmath>
#include <limits>
namespace jets
{
struct Jet { double a; };
using std::isless;
using std::isunordered;
inline bool isless(const Jet& x, const Jet& y) { return isless(x.a, y.a); }
template<class T> bool smaller(const T& x, const T& y) { return isless(x, y) && !isunordered(1.0, 2.0); }
}
template<class T> bool ordered(T x, T y) { using std::isgreaterequal; return isgreaterequal(x, y) || std::islessequal(x, y); }
int main()
{
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const bool plain = std::isgreater(2.0, 1.0) && std::islessgreater(1.0f, 2.0f) && !std::islessgreater(1, 1) && std::isless(1, 1.5);
  const bool unordered = std::isunordered(nan, 1.0) && !ordered(nan, 1.0) && ordered(1.0, 1.0);
  return plain && unordered && jets::smaller(jets::Jet{1}, jets::Jet{2}) && !jets::smaller(2.0, 1.0) ? 0 : 1;
}
