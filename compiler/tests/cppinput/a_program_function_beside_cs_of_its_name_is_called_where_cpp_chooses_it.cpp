// cppinput: GCC's <cmath> declares C's functions alone at the global level, `sqrt(double)` and `abs(int)`, and there they are candidates beside the program's: a template of OpenTTD's kind takes what C's does not take as it is, and a directive's `sqrt(float)` the floats alone. Until 2026-12-29 `sqrt(9.0)` was math's, silently, 109 for 3
#include <cmath>
#include <cstdlib>
#include "own_math.h"
using namespace math;

int main()
{
  float f = 4;
  double d = 9;
  if (sqrt(f) != 104 || sqrt(d) != 3)
    return 1;
  if (floor(3) != 1003 || floor(2.5) != 2)
    return 2;
  short s = -3;
  long long l = -5;
  if (abs(-1) != 1 || abs(-2.5) != 52.5 || abs(s) != 47 + 6 || abs(l) != 55)
    return 3;
  char text[8];
  if (snprintf(text, sizeof(text), "%d", 125) != 3 || text[2] != '5')
    return 4;
  return far_away::near(-1) == 1 && far_away::near(-2.5) == 52.5 ? 0 : 5;
}
