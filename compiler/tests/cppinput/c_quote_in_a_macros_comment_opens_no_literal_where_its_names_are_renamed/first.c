#include <stddef.h>

typedef struct first_ctx_st
{
  int bits;
} GEN_CTX;

#define LABEL_SIZE(n) /* it's */ (sizeof("it's GEN_CTX") + (n) * sizeof(GEN_CTX))

size_t first_label_size(void)
{
  return LABEL_SIZE(0);
}

size_t first_context_size(void)
{
  return LABEL_SIZE(1) - LABEL_SIZE(0);
}
