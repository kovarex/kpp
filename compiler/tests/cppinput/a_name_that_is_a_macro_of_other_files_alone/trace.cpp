#include "trace.h"
#include "prefetch.h"

#define debug(x)
#define shared static inline

shared int twice(int value)
{
  debug(value);
  return value * 2;
}

int traced(int value)
{
  pf(&value, 1);
  return twice(value) + 1;
}
