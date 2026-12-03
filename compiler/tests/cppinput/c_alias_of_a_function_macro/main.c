#include "limiting.h"

/* (a file's own alias, as a header's) */
#define TWICE(x) ((x) * 2)
#define DOUBLED TWICE

int main(void)
{
  int high = LIMIT_32(7, 0, 5);
  int low = LIMIT_INT(-3, 0, 5);
  int twice = DOUBLED(4);
  return high == 5 && low == 0 && twice == 8 ? 0 : 1;
}
