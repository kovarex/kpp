#include "prefixed.h"

#ifdef PREFIX
#error the prefix header
#endif

int prefixed_without(void)
{
  return 3;
}
