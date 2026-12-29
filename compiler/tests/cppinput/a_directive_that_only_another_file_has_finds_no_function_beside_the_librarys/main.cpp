#include <algorithm>
#include "maths.h"
using namespace std;
struct Render { int width = 4, height = 3; };
int drawn(int a, int b);
namespace strokes
{
int scale(const Render* re)
{
  using namespace lib;
  return max(re->width, re->height);
}
}
int main()
{
  Render re;
  return strokes::scale(&re) == 4 && drawn(1, 2) == 20 ? 0 : 1;
}
