#include "counting.h"

int counter_next(counter *c)
{
  return ++c->value;
}
