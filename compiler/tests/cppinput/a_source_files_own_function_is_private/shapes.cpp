#include "lib.h"
#include "described.h"
#include <algorithm>
namespace own
{
struct Shape { int sides; };
// Those that a header of this file, or the library, finds by an argument stay global.
int describe(const Shape& shape) { return shape.sides + 10; }
int roundedOf(const Shape& shape) { return shape.sides + 20; }
int swaps = 0;
void swap(Shape& a, Shape& b)
{
  int sides = a.sides;
  a.sides = b.sides;
  b.sides = sides;
  ++swaps;
}
int swapped()
{
  Shape shapes[2] = {{1}, {2}};
  std::iter_swap(shapes, shapes + 1);
  return shapes[0].sides * 10 + swaps;
}
}
int depthOf(int value) { return value + 1000; }
int partOf(int value) { return value + 2000; }
int cornersOf() { return 5000; }
int edgesOf() { return 6000; }
int facesOf() { return 7000; }
int sparesOf(int value) { return value + 8000; }
namespace lib
{
int bitsOf(int value) noexcept { return value + 9000; }
int depthOf(int value) { return value + 3000; }
int openedOf(const Handle& handle) { return handle.value + 4000; }
int shapes()
{
  return describedTwice(own::Shape{3}) + roundedTwice(own::Shape{4}) + own::swapped() + depthOf(0) + ::depthOf(0);
}
}
