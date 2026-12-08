#include "own.h"

int own_twice(int x)
{
  return own_helper(x);
}

static int own_helper(int x)
{
  return x * 2;
}
