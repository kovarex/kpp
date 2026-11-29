#include "totals.h"

stream_sum stream_add(stream_sum sum, int value)
{
  sum.count += 1;
  sum.total += value;
  return sum;
}
