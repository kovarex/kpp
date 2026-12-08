#include "types.h"

static int set_q(B *b, const char *q)
{
  b->q = q;
  b->n++;
  return 1;
}

int b_set(B *b, const PARAM *p)
{
  return set_q(b, p->data);
}

static int null_final(unsigned char *md, NULL_CTX *ctx)
{
  md[1] = 7;
  return ctx->nothing == 0;
}

int b_final(void *ctx, unsigned char *out)
{
  return null_final(out, ctx);
}
