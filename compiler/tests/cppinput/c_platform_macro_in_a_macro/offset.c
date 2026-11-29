#include "offset.h"

int offset(void)
{
#ifdef _WIN32
  return 1;
#else
  return 2;
#endif
}
