#include "point.h"
float widest(float x)
{
  Point p = {x, 5};
  return max(p, max(Point{1, 2}, Point{3, 1})).x;
}
