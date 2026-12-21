#include "Box.h"

template <typename T, typename U = long long>
class Box;

int small();

int main()
{
  Box<char*> box;
  return box.size() == 8 && small() == 2 ? 0 : 1;
}
