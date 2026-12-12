// A class and a function of an unnamed namespace inside a named one are that namespace's to the code around them
// ([namespace.unnamed] 1: its using-directive), closer than a removed using-directive's namespace that declares the
// same names: `Circle` and `scale()` in lib's code, in a namespace inside lib too, are lib's unnamed ones, not other's.
// The converter took the unnamed namespace for a scope of its own, `lib::::`, whose names lib's code did not see, and
// wrote other's (`other::Circle circle;`): lib::run() returned 87 where C++'s returns 5, without a word.
namespace other {
struct Circle {
  int radius = 7;
};
inline int scale()
{
  return 10;
}
}  // namespace other

using namespace other;

namespace lib {
namespace {
struct Circle {
  int radius = 1;
};
int scale()
{
  return 2;
}
}  // namespace

namespace inner {
int area()
{
  Circle circle;
  return circle.radius * scale();
}
}  // namespace inner

int run()
{
  Circle circle;
  return circle.radius + scale() + inner::area();
}
}  // namespace lib

int main()
{
  return lib::run() == 5 ? 0 : 1;
}
