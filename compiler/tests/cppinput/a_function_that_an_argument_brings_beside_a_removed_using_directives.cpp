// cppinput: a call of an unqualified name takes the functions that its arguments' namespaces and classes have beside
// those that a using-directive finds ([basic.lookup.argdep]), and a name written with a namespace takes none of them.
// So the name of a call for which an argument brings one, or may, stays as it is written, and a private
// using-declaration of the directive's functions stands where the directive does. Until 2026-12-28 each was written
// with the directive's namespace: `size(shapes::Box{4})` was lib::size(int), by the class's conversion, silently.
#include <cstdio>

namespace lib
{
int size(int) { return 1; }
template<typename T> int kind(const T&) { return 2; }
int wide(int) { return 3; }
}

namespace shapes
{
struct Box
{
  int width;
  operator int() const { return width; }
};
int size(const Box& box) { return box.width * 10; }
int kind(const Box&) { return 20; }
struct Line
{
  int length;
  operator int() const { return length; }
  friend int size(const Line& line) { return line.length * 100; }
};
}

struct Plain
{
  operator int() const { return 5; }
};

using namespace lib;

template<typename T> int sizeOf(const T& value) { return size(value); }
#define SIZE(value) size(value)

int main()
{
  shapes::Box box{4};
  shapes::Line line{3};
  if (size(box) != 40 || size(line) != 300 || size(7) != 1)
    return 1;
  if (kind(box) != 20 || kind(line) != 2)
    return 2;
  if (sizeOf(box) != 40 || sizeOf(line) != 300 || sizeOf(7) != 1)
    return 3;
  if (SIZE(box) != 40 || SIZE(line) != 300 || SIZE(7) != 1)
    return 4;
  // (Plain's namespace is the global one, which has no function of these names; no argument has a wide)
  return size(Plain()) == 1 && wide(box) == 3 ? 0 : 5;
}
