#include "core.h"

#define provider_init legacy_provider_init

int core_bio_new(int x)
{
  return x * 2;
}

int provider_init(void *ctx, int x)
{
  return *(int *)ctx * x;
}
