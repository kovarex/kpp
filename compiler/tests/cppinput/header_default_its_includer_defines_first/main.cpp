// main.cpp gives LEVEL before level.h, whose default C++ skips here: LEVEL stays 0. The converter preprocessed level.h
// once, without LEVEL, and main.cpp's #if lines went on with the header's 1: levelChosen returned 1, and so did this
// program. The second #include is one C++ skips (#pragma once), as is user.h's of level.h: LEVEL stays 0 after it too,
// where user.h preprocessed alone has level.h's 1, which main.cpp went on with.
#define LEVEL 0
#include "level.h"
#include "level.h"
#include "user.h"
#if LEVEL == 0
int levelChosen()
{
  return 0;
}
#else
int levelChosen()
{
  return 1;
}
#endif

int main()
{
  if (LEVEL != 0 || levelChosen() != 0)
    return 1;
  return helperLevel() == 1 && userLevel() == 1 ? 0 : 2;
}
