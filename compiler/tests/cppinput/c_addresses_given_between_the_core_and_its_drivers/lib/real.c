#include <stdlib.h>
#include "../core/handle.h"

struct handle_st
{
  long id;
};

long handle_id(void)
{
  HANDLE *handle = malloc(sizeof(*handle));
  HANDLE *back = NULL;
  long id = -1;
  handle->id = 7;
  handle_keep(handle);
  if (handle_take(&back))
    id = back->id;
  free(handle);
  return id;
}
