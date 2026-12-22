#pragma once
#include <string>
#include <vector>

namespace shapes {
struct Square
{
  int side = 3;
};
inline int Twice(int x) { return 2 * x; }
}

namespace colors {
enum Color { None, Red, Blue };
inline Color Blend(Color a, Color b) { return Color(int(a) | int(b)); }
}
