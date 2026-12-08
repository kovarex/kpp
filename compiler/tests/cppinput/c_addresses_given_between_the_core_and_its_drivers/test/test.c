#include <stddef.h>
#include "../core/handle.h"

struct handle_st
{
  int dummy;
  int value;
};

long handle_id(void);

int test_run(void)
{
  HANDLE mine = {0, 42};
  HANDLE *back = NULL;
  const HANDLE *peeked = NULL;
  if (handle_keep(&mine) != &mine)
    return 1;
  if (!handle_take(&back) || back->value != 42)
    return 2;
  if (!handle_peek(&peeked) || peeked->value != 42)
    return 3;
  back = NULL;
  if (!core_handles.take(&back) || back != &mine)
    return 4;
  return handle_id() == 7 ? 0 : 5;
}
