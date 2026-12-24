#include <cstddef>

typedef struct Head {
  size_t size;
} Head;

#define LABEL_SIZE /* it's */ sizeof("it's Head")
#define LABEL_SIZE_PLUS(n) /* it's */ (sizeof("it's Head") + (n))

size_t first_label_size()
{
  return LABEL_SIZE;
}

size_t first_label_size_plus(size_t n)
{
  return LABEL_SIZE_PLUS(n);
}
