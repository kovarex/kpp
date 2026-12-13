#pragma once
#include "lib_math.h"

// Blender's draw_debug_shared.hh: opens the math functions in the whole namespace, for its includers
namespace lib {
using namespace lib::math;

inline double area(double radius) { return 3.0 * square(radius); }
}  // namespace lib
