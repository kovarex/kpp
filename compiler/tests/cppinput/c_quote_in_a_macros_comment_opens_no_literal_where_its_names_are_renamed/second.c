#include <stddef.h>

typedef struct second_ctx_st
{
  long bits;
  long more;
} GEN_CTX;

size_t second_context_size(void)
{
  return sizeof(GEN_CTX);
}
