// cppinput: a default argument that a function's definition gives and its declaration in a header does not, where another
// function of the name takes a call without it: C++ gives such a call in another file to that function (world.other(1) is 1000
// here), and kpp's one function has its default arguments in every file: the call was other(i32, i32 = 7), silently. An
// error of the conversion
#include "world.h"
int ticked(World& world);
int main()
{
  World world;
  return world.other(1) == 1000 && world.run(1) == 1 && shared(1) == 100 && ticked(world) == 8 + 10 + 4 ? 0 : 1;
}
