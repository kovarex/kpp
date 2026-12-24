// cppinput: the namespace that a using-declaration's qualifier names, `using limits::most;`, and the one that a using-directive in
// a function names may be found through a using-directive around them, which the conversion removes: they are written with it
// (Unreal's PCGFilterByIndexTest.cpp)
namespace filter
{
  namespace limits
  {
    constexpr int most = 40;
    constexpr int least = 2;
    struct Range { int low = 1; int high = 9; };
  }
  namespace names { inline int length(int of) { return of * 2; } }
}
using namespace filter;

int checked(int value)
{
  using limits::most;
  using limits::least, limits::Range;
  using Bounds = limits::Range;
  Range range;
  Bounds bounds;
  return value > most ? most : value < least ? least : range.high + bounds.low;
}
int measured(int value)
{
  using namespace names;
  return length(value);
}
namespace tests
{
  using limits::least;
  using namespace names;
  int both() { return least + length(4); }
}
int main()
{
  if (checked(50) != 40 || checked(1) != 2 || checked(20) != 10)
    return 1;
  return measured(6) == 12 && tests::both() == 10 ? 0 : 2;
}
