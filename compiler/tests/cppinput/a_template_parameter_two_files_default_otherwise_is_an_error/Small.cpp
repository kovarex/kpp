#include "Box.h"

// C++ gives this file's uses the default it declares, and Large.cpp's the other one: kpp's one Box has one default.
template <typename T, typename U = short>
class Box;

int small()
{
  Box<char*> box;
  return box.size();
}
