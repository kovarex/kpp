#include "counting.h"
#include "counting.h"

int main(void)
{
  counter c = {40};
  counter_next(&c);
  return counter_next(&c) == 42 ? 0 : 1;
}
