// cppinput: a function of <cmath>'s name that C++ finds in the program, through a using-directive that a header writes in a namespace: the call stays bare, and one beside a using-declaration of std's is the library's
#include "shared.h"
#include <cstdio>

namespace app::render {

float setup(const int2 extent)
{
  float left = 1, right = 3, bottom = 5, top = 2;
  return length(abs(float2(left - right, bottom - top)) / float2(extent));
}

float root(float x) { return sqrt(x) + floor(x); }

float library(float x)
{
  using std::sqrt;
  return sqrt(x) + std::floor(x);
}

}

/* (outside the namespace the directive reaches nothing) */
double plain(double x) { return sqrt(x) + floor(x); }

int main()
{
  printf("%g %g %g %g\n", app::render::setup(app::int2(2, 3)), app::render::root(4), app::render::library(4), plain(9));
  return 0;
}
