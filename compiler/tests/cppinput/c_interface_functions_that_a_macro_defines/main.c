#include "shapes.h"
#include <stddef.h>

int square_sides(void);

int main(void)
{
  if (shape_triangle()->perimeter(2) + shape_perimeter(shape_square())(3) != 18)
    return 1;
  if (square_sides() != 4 || shapes_count() != 2 || shapes_sides() != 7)
    return 2;
  return shape_measured(shape_square(), 3, NULL) == 12 ? 0 : 3;
}
