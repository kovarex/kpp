#include "internal.h"
#include "pool.h"

int pool_size(void)
{
  return api_is_error(-1) ? 4 : 0;
}
