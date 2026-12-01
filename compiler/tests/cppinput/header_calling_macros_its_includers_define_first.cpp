// A header calling function-like macros that it neither defines nor includes: every source file that includes it has
// read the headers defining them first, and C++ compiles its text with them. OpenTTD's Squirrel: sqobject.h calls
// squirrel.h's ISREFCOUNTED, every .cpp file including squirrel.h before it through sqpcheader.h; sqclosure.h, which
// eight .cpp files include after sqvm.h, calls sqvm.h's _ss and sqobject.h's INIT_CHAIN. Converted once, a header
// gets the macros it calls (and those their text calls) that every source file reaching it has read to the end of
// their header before including it first, each defined once in the program and never #undefined. A macro a source
// file defines after including the header (twice, in other.cpp) is none of its: helper.h calls the function.
#include "pch.h"
#include "vm.h"
#include "closure.h"
#include "helper.h"

int sharedCount(VM* vm);
int otherTwice(int value);

int main()
{
  Obj counted(8);
  Obj plain(1);
  counted.addRef();
  plain.addRef();
  VM vm;
  vm.shared = 5;
  Closure closure(&vm);
  bool objects = counted.refs == 1 && plain.refs == 0 && counted.raw == 0;
  bool closures = closure.shared == 5 && closure.counted(counted) && !closure.counted(plain) && sharedCount(&vm) == 6;
  return objects && closures && quadruple(1) == 4 && otherTwice(3) == 106 ? 0 : 1;
}
