#include "list.h"

DEFINE_STEP(first);

int main(void)
{
  return first_step(0) + first_step(3) - 6;
}
