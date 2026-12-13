// cppinput: a header's line that every #include of it drops, C++ reading it otherwise there than the converter,
// which preprocesses it once, alone, where its #include lines have no one value of what they read otherwise (a.cpp's
// LIB_CXXVER 20, main.cpp's 23): refused, as the conversion would have pick(int), which C++ compiles in no file, and
// which pick(1) calls in kpp (each #include alone, dropping a top-level declaration, which kpp has for every file, is
// no difference: headerDifference).
#define LIB_CXXVER 23
#include "functors.h"

int a();

int main()
{
  return pick(1) == 2 && a() == 2 ? 0 : 1;
}
