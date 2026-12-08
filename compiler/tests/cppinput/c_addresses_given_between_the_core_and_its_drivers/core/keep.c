#include <stddef.h>
#include "handle.h"

static HANDLE *kept = NULL;

HANDLE *handle_keep(HANDLE *handle)
{
  kept = handle;
  return handle;
}

int handle_take(HANDLE **out)
{
  *out = kept;
  return kept != NULL;
}

int handle_peek(const HANDLE **out)
{
  *out = kept;
  return kept != NULL;
}

const HANDLES core_handles = {handle_take};
