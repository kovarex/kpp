// C++ looks a bare name up in the files of its translation unit alone, kpp in the whole program: a function that a source
// file defines and no other file declares hid, in the others, the function they call from a namespace farther out, and was
// one of the overloads they call where theirs is in the same namespace, silently. It is the file's own, written private,
// where another file spells its name.
#include <climits>
#define LIB_WITH_SPARES
#include "serializer.h"
#include <utility>
namespace lib
{
int widthOf(double value) { return int(value) + 1; }
int joined()
{
  using namespace inner;
  return widthOf(3); // not vectors.cpp's lib::inner::widthOf(int)
}
int depthOf(double value) { return int(value) + 2; }
int joinedInItsNamespace() { return depthOf(3); } // not shapes.cpp's lib::depthOf(int)
int lanesOf(int value) { return value + 7; }
namespace inner
{
int lanes() { return lanesOf(1); } // not vectors.cpp's lib::inner::lanesOf<int>
}
}
int depthOf(double value) { return int(value) + 3; }
int openedOf(int value) { return value + 4; }
int describe(int value) { return value + 5; }
int roundedOf(int value) { return value + 6; }
DECLARED_BY_A_MACRO(cornersOf); // shapes.cpp's, which stays global, as these do
DECLARED_IN_PAIRS(edgesOf, facesOf)
int main()
{
  if (lib::inner::Serializer<int>::size(5) != 1 || lib::inner::Serializer<long long>::size(5) != 1)
    return 1;
  if (lib::joined() != 4 || lib::joinedInItsNamespace() != 5 || depthOf(3) != 6 || lib::inner::lanes() != 8)
    return 2;
  if (openedOf(lib::Handle(1)) != 4001 || openedOf(1) != 5) // a friend of a header's class stays global
    return 3;
  int partOf(int value); // a declaration in a block is of the function that another file defines, which stays global
  if (partOf(1) != 2001 || cornersOf() != 5000 || edgesOf() + facesOf() != 13000 || describe(1) != 6 || roundedOf(1) != 7)
    return 4;
  if (sparesOf(1) != 8001 || lib::bitsOf(1) != 9001) // declared in code that the conversion skips, these stay global too
    return 5;
  if (lib::vectors() != 32 + 64 + 101 + 1 + 2 + 2 || lib::shapes() != 26 + 48 + 21 + 3000 + 1000)
    return 6;
  int a = 1, b = 2;
  std::swap(a, b);
  return a == 2 && b == 1 ? 0 : 7;
}
