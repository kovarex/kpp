#include "lib.h"

static CTX the_ctx;

int ctx_update(CTX *c, const void *data, unsigned long len)
{
  c->n += (int)len;
  return ((const char *)data)[0] == 'a' || ((const char *)data)[0] == 'd';
}

void *get_data(void)
{
  return &the_ctx;
}

int ctx_n(void)
{
  return the_ctx.n;
}
