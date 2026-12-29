#include "scale.h"

int scaled(const int FAR *values, int count)
{
  int sum = 0, i;
  for (i = 0; i < count; ++i)
    sum += TEXT(values[i]);
  return sum;
}
