#include <stddef.h>
#include "loader.h"

#define LOADER_FUNCTION(name) static Operation name = NULL;
LOADER_FUNCTIONS()
#undef LOADER_FUNCTION

static int adjust(int x)
{
  return x + 1;
}

int other_total(void)
{
  scale = adjust;
  shift = adjust;
  return scale(1) + shift(2);
}
