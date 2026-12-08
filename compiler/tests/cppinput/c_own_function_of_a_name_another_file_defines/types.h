#ifndef TYPES_H
#define TYPES_H

typedef struct param_st
{
  void *data;
} PARAM;
typedef struct a_st
{
  const char *q;
} A;
typedef struct b_st
{
  const char *q;
  int n;
} B;
typedef struct null_ctx_st
{
  unsigned char nothing;
} NULL_CTX;
typedef int final_fn(void *ctx, unsigned char *out, unsigned long *outl, unsigned long outsize);

int a_set(A *a, const PARAM *p);
int b_set(B *b, const PARAM *p);
int a_final(void *ctx, unsigned char *out);
int b_final(void *ctx, unsigned char *out);

#endif
