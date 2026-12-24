#include <cstddef>

typedef struct Head {
  int flags;
} Head;

size_t second_head_size()
{
  return sizeof(Head);
}
