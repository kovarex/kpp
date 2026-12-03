#include "internal.h"
#include "extra.h"

int twice(int x)
{
  return x * STEP;
}

int main(void)
{
  return twice(5) == 10 && BONUS == 3 ? 0 : 1;
}
