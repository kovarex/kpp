#pragma once
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace math
{
inline float sqrt(float v) { return v + 100; }
inline int floor(int v) { return v + 1000; }
}
template<typename T>
inline T abs(const T a)
{
  return a < T(0) ? T(-a + 50) : a;
}
// (C's own function, declared by the program itself, is no other one beside it: its call stays as it is)
extern "C" int snprintf(char* text, size_t size, const char* format, ...);
namespace far_away
{
inline int near(int v) { return abs(v); }
inline double near(double v) { return abs(v); }
}
