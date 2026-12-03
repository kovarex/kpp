#include <stdlib.h>
#include "lib_internal.h"

void *lib_calloc(size_t count, size_t size)
{
  return calloc(count, size);
}

int lib_value(void)
{
  return 42;
}

int main(void)
{
  int *cells = (int *)lib_calloc(4, sizeof(int));
  int result = cells[3] + lib_value() - 42;
  free(cells);
  return result;
}
