// cppinput: a header named .hh (Blender's 2,765 headers: BLI_vector.hh, ...) is converted and written as a .h or .hpp
// header is, given among the extensions to convert (`--ext .cpp,.hh`): until 2026-12-07 the converter read it and
// wrote nothing of it, without a word, and the program lacked its declarations
#include "shape.hh"

int main()
{
  Square square(3);
  return square.area() == 9 ? 0 : 1;
}
