#include "dsa_local.h"

int dsa_reduce(unsigned int x)
{
  return (int)reduce_once(x);
}
