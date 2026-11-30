// main.cpp gives LEVEL before level.h, whose default C++ skips here, and step.h, which level.h includes, reads its
// 0: STEP is 2 here, where the converter's preprocessing of level.h has 1, and main.cpp's #if line takes the first
// function. helper.cpp includes level.h without LEVEL, where STEP is 1.
#define LEVEL 0
#include "level.h"
#if LEVEL == 0 && STEP == 2
int chosen()
{
  return 0;
}
#else
int chosen()
{
  return 1;
}
#endif

int main()
{
  return chosen() == 0 && stepOf() == 1 ? 0 : 1;
}
