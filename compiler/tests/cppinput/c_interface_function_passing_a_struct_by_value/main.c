#include "stream.h"

static int readFrom(void *source, int size)
{
  return *(int *)source + size;
}

static int closeIt(void *source)
{
  (void)source;
  return 0;
}

int main(void)
{
  int value = 19;
  stream_callbacks callbacks = {readFrom, closeIt, 2, 2};
  return stream_open(&value, callbacks) == 42 ? 0 : 1;
}
