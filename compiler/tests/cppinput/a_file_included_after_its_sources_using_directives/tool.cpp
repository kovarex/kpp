// cppinput: a file that a source file includes after its own using-directives and using-declarations: its names are found through them, as C++'s translation unit has it
// Unreal's sources include their tests and generated code (`*.inl`) so. Another file, which this translation unit never reads,
// declares a function that a directive finds and a class that a using-declaration names.
#include "geo.h"
#include "early.hpp"
using namespace geo;
using geo::inner::Box;
int own(const Index& i) { return area(i); }
#include "tests.hpp"
using namespace geo::inner;
#include "last.hpp"
int other();
int main()
{
  return own(Index()) == 10 && testArea() == 12 && testBox() == 5 && testScale() == 21 && early() == 4 && other() == 700 ? 0 : 1;
}
