// cppinput: a macro's name in the parentheses of a statement `T(LIMIT);`, whose text is a value, is no variable that C++ declares there: an object made and dropped, as `T(5);` is; and in those of `const T name(M_PI_2);` it is no parameter's type (Blender's test of its rotations, `AngleCartesian(M_PI_2);`: "C++ declares a variable M_PI_2 here")
#include <climits>
#include <cmath>
#include <cstdio>
#define LIMIT 5
#define TITLE "eleven"
int made = 0;
struct Angle
{
  double value;
  explicit Angle(double v) : value(v) { ++made; }
  explicit Angle(const char *text) : value(text[0]) { made += 10; }
};
const Angle QUARTER(M_PI_2);
const Angle MOST(LIMIT);

int count()
{
  Angle(LIMIT);
  Angle(M_PI_2);
  Angle(M_SQRT1_2);
  Angle(INT_MAX);
  Angle(TITLE);
  return made;
}

int main()
{
  const int before = made, after = count();
  printf("%d %d %.4f %g\n", before, after, QUARTER.value, MOST.value);
  return 0;
}
