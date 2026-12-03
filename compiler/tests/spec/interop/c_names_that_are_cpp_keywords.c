/* The C side of c_names_that_are_cpp_keywords.kpp: the members where C lays them out. */
#include "c_names_that_are_cpp_keywords.h"

int describe(const Visual *visual)
{
  return visual->depth * 1000 + visual->class * 100 + visual->new * 10 + (visual->virtual == (const void *)visual) +
         (int)(visual->mask >> 8);
}
