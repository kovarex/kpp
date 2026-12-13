#include <cmath>
#include <utility>

#include "eval.h"

double cube(double a) { return -a; }
double twice(double a) { return a * 3.0; }

// Blender's expr_pylike_eval.cc: in the namespace, never reading debug_shared.h
namespace lib {
double both(double a) { return a + 2000.0; }

UnaryFunc function_named(bool root) { return root ? UnaryFunc(sqrt) : UnaryFunc(tan); }

double tangent_of(int x) { return tan(x) + both(1.0f); }

double scaled(double square) { return square * 2.0; }

double cubed(double x)
{
  using lib::math::cube;
  return cube(x);
}

double doubled(double x) { return twice(x); }

enum class Shape { square = 4, cube = 8 };
int shape_sum() { return int(Shape::square) + int(Shape::cube); }

double bound()
{
  auto [tan, sqrt] = std::pair<double, double>(1.0, 2.0);
  return tan * 10.0 + sqrt;
}

double first_of(const double *values)
{
  if (const double *tan = values) {
    return *tan;
  }
  return [sqrt = 2.0]() { return sqrt; }();
}
}  // namespace lib
