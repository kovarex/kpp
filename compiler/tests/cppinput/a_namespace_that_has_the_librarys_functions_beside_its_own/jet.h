#pragma once
#include <cmath>

// (ceres' jets: functions for a number and for a jet, called by templates of either)
namespace jets
{
using std::abs;
using std::sqrt;
struct Jet
{
  double a;
  Jet(double value) : a(value) {}
};
inline Jet abs(const Jet& f) { return Jet(abs(f.a) + 9); }
inline Jet sqrt(const Jet& f) { return Jet(sqrt(f.a) + 2000); }
inline Jet operator+(const Jet& x, const Jet& y) { return Jet(x.a + y.a); }
template<typename T>
T norm(const T& x)
{
  return sqrt(abs(x)) + T(0);
}
template<typename T>
T root(const T& x)
{
  using jets::sqrt;
  return sqrt(x);
}
}
