#include "lib.h"
const char* nameOf(lib::Kind kind) { return kind == lib::Kind::Small ? "small" : "large"; }
int widthOf(int value) { return value + 1; }
int depthOf(int value) { return value + 2; }
int sizeOf(int value) { return value + 4; }
int volumeOf(const Box& box) { return box.size + 5; }
int markOf(const deep::Shape& shape) { return shape.size + 8; }
namespace deep
{
int areaOf(const Shape& shape) { return shape.size + 6; }
int markOf(int value) { return value + 80; }
int spanOf(const Shape& shape) { return shape.size + 9; }
}
namespace flat
{
int spanOf(int value) { return value + 90; }
int lineOf(double value) { return int(value) + 10; }
}
namespace lib::calc { int divideOf(double value) { return int(value) + 11; } }
