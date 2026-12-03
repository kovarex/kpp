#include "stream.h"
#include "totals.h"

/* The interface declares it: C linkage, as C code calls it. */
int stream_open(void *source, stream_callbacks callbacks)
{
  stream_sum sum = {0, 0};
  sum = stream_add(sum, callbacks.read(source, callbacks.extra) * callbacks.scale);
  sum = stream_add(sum, callbacks.close(source));
  return sum.count == 2 ? sum.total : -1;
}
