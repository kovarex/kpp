#include "round.h"

int main(void)
{
  /* (no halves: SSE's conversion rounds them to even, the fallback's floor up) */
  return to_int(2.25f) == 2 && to_int(-1.75f) == -2 && to_int(1000.6f) == 1001 ? 0 : 1;
}
