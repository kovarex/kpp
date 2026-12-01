#ifndef A_WINDOW_H
#define A_WINDOW_H

#include "../core.h"

struct DriverData
{
  int width;
  int height;
  enum
  {
    A_SMALL = 1,
    A_LARGE = 2
  } size;
};

#endif
