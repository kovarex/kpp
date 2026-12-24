#include "fmt.h"
#include "vgShape.h"

int shape_value()
{
  Shape shape;
  Matrix m = shape.transform;
  return int(trace(m)) + scale(3) + shape.scaled(4) + (shape.result == Result::Success ? 100 : 0);
}

int width_value() { return width(1) + widest(); }
