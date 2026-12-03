/* A header that includes level.h, whose #include C skips in main.c, as main.c included it before: LEVEL keeps
   main.c's 0 there, where the converter's preprocessing of the header alone has level.h's 1, and user_level returns
   1, a group C does not read in main.c. */
#ifndef USER_H
#define USER_H
#include "level.h"
#if LEVEL == 0
static int user_level(void)
{
  return 0;
}
#else
static int user_level(void)
{
  return 1;
}
#endif
#endif
