// C++ looks a bare call's name up in the files of its translation unit alone; kpp in the whole program, where a function
// that another file declares in a namespace around the call hides the global one that C++ calls: others.h's
// lib::widthOf(double) took widthOf(3), silently. Such a call is written with the scope C++ finds its function in.
#include "lib.h"
#include <cmath>
#include <cstring>
#include <stdlib.h>
int sizeOf(int value);
namespace lib
{
int heightOf(int value) { return value + 3; }
template <class T> int widthOfAny(T value) { return ::widthOf(int(value)); }
int Handle::check() const { return widthOf(value); } // in a member function defined out of its class
struct Measured
{
  deep::Shape shape;
  int area;
  explicit Measured(int size) : shape{size}, area(areaOf(shape)) {} // deep's, which only the argument finds
};
// (no using-declaration has a place in these, but the argument's declaration says its class: the first is of the friend,
// before the template, and stays as it is; the second of the global one, before deep's, which the argument finds too)
struct Marked
{
  int hash, mark;
  Marked(const Name& name, const deep::Shape& shape) : hash(hashOf(name)), mark(markOf(shape)) {}
};
int check()
{
  if (std::strcmp(nameOf(Kind::Large), "large") != 0)
    return 1;
  if (std::strcmp(nameOf(Handle(1)), "handle") != 0) // found by its argument: bare, below a using-declaration
    return 2;
  if (widthOf(3) != 4 || widthOf(widthOf(3)) != 5)
    return 3;
  if (Handle(5).check() != 6 || widthOfAny(2.5) != 3)
    return 4;
  if (abs(-3) != 3) // C's
    return 5;
  if (cosh(0.0) != 1) // C's, which the library has too
    return 15;
  if (sizeOf(3) != 7) // the static function of the name is its own file's: left as written
    return 6;
  Box box{3};
  if (volumeOf(box) != 8 || Measured(3).area != 9) // the global one, which the argument finds too, and deep's
    return 11;
  if (Marked(Name{3}, deep::Shape{3}).hash != 10 || Marked(Name{3}, deep::Shape{3}).mark != 11)
    return 12;
  if (divideOf(3) != 14) // calc's, by the directive, beside which others.h declares lib's
    return 13;
  auto widthOf = [](int value) { return value * 2; }; // a local variable's name
  return widthOf(3) == 6 ? 0 : 7;
}
namespace inner
{
int check()
{
  if (depthOf(3) != 5)
    return 8;
  using namespace deep;
  using namespace flat;
  deep::Shape shape{3};
  if (spanOf(shape) != 12 || lineOf(3) != 13) // two namespaces' functions, and one beside others.h's global one
    return 14;
  return heightOf(3) == 6 ? 0 : 9; // lib's, before which others.h declares inner's
}
}
}
int main()
{
  if (lib::otherWidth() != 101)
    return 10;
  int result = lib::check();
  return result ? result : lib::inner::check();
}
