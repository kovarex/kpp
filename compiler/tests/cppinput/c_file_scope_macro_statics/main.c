#include <stddef.h>
#include "loader.h"

#define LOADER_FUNCTION(name) static Operation name = NULL;
LOADER_FUNCTIONS()
#undef LOADER_FUNCTION

static int adjust(int x)
{
  return x * 2;
}

#define COUNTER(name)     \
  static int name(void)   \
  {                       \
    static int calls = 0; \
    return ++calls;       \
  }

COUNTER(next)

int loaded_scale(int x)
{
#define LOCAL_STATIC(name) static int name = 3;
  LOCAL_STATIC(offset)
  scale = adjust;
  return scale(x) + offset;
}

int main(void)
{
  shift = adjust;
  next();
  return loaded_scale(2) + shift(3) - 13 + next() - 2 + other_total() - 5;
}
