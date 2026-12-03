#include "setup.h"

static int sent = 0;

int send_it(int size)
{
  sent += size;
  return size;
}

int main(void)
{
#ifndef ONCE_DONE
  return 1;
#else
  swrite(SEND_SIZE);
  if (sent != 3)
    return 2;
  return CHUNK == 5 ? 0 : 3;
#endif
}
