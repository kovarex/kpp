#include "types.h"

/* (static functions of the names b.c defines too, of other parameters: set_q, and null_final, which this file declares
   through its type's alias first) */
static int set_q(A *a, const char *q)
{
  a->q = q;
  return 1;
}

int a_set(A *a, const PARAM *p)
{
  return set_q(a, p->data);
}

static final_fn null_final;
static int null_final(void *ctx, unsigned char *out, unsigned long *outl, unsigned long outsize)
{
  *outl = outsize;
  out[0] = (unsigned char)outsize;
  return ((NULL_CTX *)ctx)->nothing == 0;
}

int a_final(void *ctx, unsigned char *out)
{
  unsigned long outl = 0;
  return null_final(ctx, out, &outl, 4) && outl == 4;
}
