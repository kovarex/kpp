#include "setup.h"

int main(void)
{
  struct address a;
  a.family = PLATFORM_VALUE;
  a.path[0] = 0;
#ifdef _WIN32
  return a.family == 1 && sizeof(a.path) == 108 ? 0 : 1;
#else
  return a.family == 2 && sizeof(a.path) == 108 ? 0 : 1;
#endif
}
