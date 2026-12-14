// A header that defines its include's WIDTH again in a function's body, the text its includers see after it.
#pragma once

#include "limits.h"

inline int wide_width()
{
#undef WIDTH
#define WIDTH 20
  return WIDTH;
}
