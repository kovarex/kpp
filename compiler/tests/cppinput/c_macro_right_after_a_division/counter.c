#include "division.h"

#define TWICE(x) ((x) * 2)

int add(int a)
{
  if (a > 100/TWICE(1)) {
    a = 1;
  }
  static int sum = 0;
  sum += a;
  return sum;
}
