#pragma once
#include <algorithm>
#include <cmath>

namespace lib
{
using std::abs;
using std::max;
using std::lower_bound;
struct Vec
{
  double x;
};
inline int max(int a, int b) { return (a > b ? a : b) + 100; }
inline Vec max(Vec a, Vec b) { return a.x > b.x ? a : b; }
inline Vec abs(Vec v) { return Vec{std::abs(v.x) + 10}; }
inline int lower_bound(int v) { return v + 7; }
struct Box
{
  Vec v;
  double reach() const { return abs(v).x + abs(-2.5) + max(1.5, 4.0) + max(v, Vec{3}).x; }
};
namespace in { using lib::max; }
}
namespace short_name = lib;
