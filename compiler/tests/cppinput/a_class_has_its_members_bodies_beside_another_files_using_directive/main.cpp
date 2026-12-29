// lib.cpp's using-directive brings unit's names to the global level for lib.cpp alone: Reporter.cpp's bodies are of its own
// Reporter's members, whose class they go into. (A conversion that gives every file the names of lib.cpp's directive finds two
// Reporters there and leaves the bodies outside.)
#include "Reporter.h"

int main()
{
  Reporter r(40);
  return unit::runAll(r) == 42 && Reporter::count() == 3 ? 0 : 1;
}
