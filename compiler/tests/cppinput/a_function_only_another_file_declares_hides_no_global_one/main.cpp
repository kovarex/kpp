// C++ looks a bare call's name up in the files of its translation unit alone; kpp in the whole program, where a function
// that another file declares in a namespace around the call hides the global one that C++ calls: other.cpp's
// lib::widthOf(double) took widthOf(3), silently. Such a call is written with the scope C++ finds its function in.
#include "lib.h"
#include <cstring>
#include <stdlib.h>
int sizeOf(int value);
namespace lib
{
int heightOf(int value) { return value + 3; }
template <class T> int widthOfAny(T value) { return ::widthOf(int(value)); }
int Handle::check() const { return widthOf(value); } // in a member function defined out of its class
int check()
{
  if (std::strcmp(nameOf(Kind::Large), "large") != 0)
    return 1;
  if (std::strcmp(nameOf(Handle(1)), "handle") != 0) // found by its argument: left as written
    return 2;
  if (widthOf(3) != 4 || widthOf(widthOf(3)) != 5)
    return 3;
  if (Handle(5).check() != 6 || widthOfAny(2.5) != 3)
    return 4;
  if (abs(-3) != 3) // C's
    return 5;
  if (sizeOf(3) != 7) // the static function of the name is its own file's: left as written
    return 6;
  auto widthOf = [](int value) { return value * 2; }; // a local variable's name
  return widthOf(3) == 6 ? 0 : 7;
}
namespace inner
{
int check()
{
  if (depthOf(3) != 5)
    return 8;
  return heightOf(3) == 6 ? 0 : 9; // lib's, before which other.cpp declares inner's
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
