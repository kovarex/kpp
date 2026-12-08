// cppinput: a macro that a header defines where it is undefined, `#ifndef`, which an includer has from a system header
// with other digits of the same floating value, is the same macro to the conversion, which converts the header once,
// preprocessed alone (glibc's math.h's M_1_PI, `0.31830988618379067154`, which Blender's <cmath> defines, and Blender's
// BLI_math_constants.hh's own, `0.318309886183790671538`, one double): the converter refused the includer's uses of it
// (a line of its code that uses a macro C++ has otherwise there than the converter).
#include <fakemath.h>
#include "angles.h"

double inverse();

int main()
{
  return inverse() == INVERSE_PI && twice(INVERSE_PI) * 3.14159 > 1.99999 && twice(INVERSE_PI) * 3.14159 < 2 ? 0 : 1;
}
