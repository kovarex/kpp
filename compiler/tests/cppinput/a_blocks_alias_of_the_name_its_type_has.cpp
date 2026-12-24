// cppinput: a block's alias, typedef, variable or parameter that takes the name its own type has, `using Fraction =
// Fraction<T>;`, after a using-directive that the conversion replaces by qualified names: C++ declares it after its type,
// so the name in the type is what the directive finds, and is qualified; the uses after it are the local's. Blender's
// test of blenlib's rotation types has one.
#include <cstdio>

namespace lib::math
{
template<typename T> struct Fraction
{
  T top, bottom;
  static Fraction half() { return Fraction{T(1), T(2)}; }
  T value() const { return top / bottom; }
};
struct Plain
{
  int x = 7;
};
struct Other
{
  int x = 8;
};
}

namespace lib::tests
{
using namespace lib::math;

static int taken(Other Other) { return Other.x * 2; }

static float run()
{
  using T = float;
  using Fraction = Fraction<T>;
  typedef Plain Plain;
  Fraction half = Fraction::half();
  Plain plain;
  Other Other;
  Other.x += 1;
  auto more = [](const Plain& Plain) { return Plain.x; };
  return half.value() + plain.x + taken(Other) + more(plain);
}
}

int main()
{
  printf("%.1f\n", double(lib::tests::run()));
  return 0;
}
