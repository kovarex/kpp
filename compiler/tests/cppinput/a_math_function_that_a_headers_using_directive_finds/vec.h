#pragma once
#include <cmath>

namespace app {

template<typename T, int N> struct VecBase {
  T x, y;
  VecBase(T a, T b) : x(a), y(b) {}
  template<typename U> explicit VecBase(const VecBase<U, N> &o) : x(T(o.x)), y(T(o.y)) {}
  friend VecBase operator/(const VecBase &a, const VecBase &b) { return VecBase(a.x / b.x, a.y / b.y); }
};

using float2 = VecBase<float, 2>;
using int2 = VecBase<int, 2>;

namespace math {

template<typename T, int N> inline VecBase<T, N> abs(const VecBase<T, N> &a)
{
  return VecBase<T, N>(a.x < 0 ? -a.x : a.x, a.y < 0 ? -a.y : a.y);
}

template<typename T, int N> inline T length(const VecBase<T, N> &a) { return a.x + a.y; }

/* (another result than the C library's, which shows the function called) */
inline float sqrt(float a) { return a * 1000; }
inline float floor(float a) { return a + 100; }

}

}
