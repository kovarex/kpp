#include "division.h"

#ifdef _WIN32
#define PARTS(x) ((x) * 5)
#else
#define PARTS(x) ((x) * 2)
#endif

int part(int all)
{
  return all/PARTS(1);
}
