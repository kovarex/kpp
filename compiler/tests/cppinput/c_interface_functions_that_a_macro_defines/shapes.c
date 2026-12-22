#include "shapes.h"

static int triangle_perimeter(int side)
{
  return 3 * side;
}

static int square_perimeter(int side)
{
  return 4 * side;
}

/* NAME_shape and NAME_known are the file's, and no interface declares NAME_sides. */
#define IMPLEMENT_SHAPE(name, count) \
  static const SHAPE name##_shape = { count, name##_perimeter }; \
  static int name##_known(void) { return name##_shape.sides != 0; } \
  const SHAPE *shape_##name(void) { return &name##_shape; } \
  int name##_sides(void) { return name##_known() ? name##_shape.sides : -1; }

IMPLEMENT_SHAPE(triangle, 3)
IMPLEMENT_SHAPE(square, 4)

/* A function that returns one. */
#define IMPLEMENT_GET(type, of, member) \
  static int type##_##member##_calls = 0; \
  int (*type##_##member(const of *from))(int) { ++type##_##member##_calls; return from->member; }

IMPLEMENT_GET(shape, SHAPE, perimeter)

/* One whose body follows the macro's use. */
#define COUNT_OF(name) extern int name##_count(void)

COUNT_OF(shapes)
{
  return 2;
}

/* A macro without parameters. */
#define IMPLEMENT_SIDES \
  static const int all_sides = 7; \
  int shapes_sides(void) { return all_sides; }

IMPLEMENT_SIDES

int shape_measured(const SHAPE *shape, int side, const ruler *by)
{
  return shape->perimeter(side) / (by ? by->unit : 1);
}
