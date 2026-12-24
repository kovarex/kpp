// A macro of nothing inside a declaration, an object-like one after a qualifier (Cycles' `const ccl_private void
// *fresnel_`, ccl_private nothing on the CPU) and a function-like one with its arguments (Vulkan Memory Allocator's
// `const VkMemoryRequirements* VMA_LEN_IF_NOT_NULL(allocationCount) pVkMemoryRequirements`), a header's or the file's
// own, whatever its case: the conversion's parse passes over it, so the function it declares is converted. Until
// 2026-12-14 the parse lost at the parameter, "expected parameter type" or "expected ')' after parameters", and the body
// was written as C++ wrote it: each `break;` that ends a case was kpp's error.
#include <cstdio>
#include "annotations.h"

#define assume_aligned(n)

int total(const int *VMA_LEN_IF_NOT_NULL(count) values, int count, const ccl_global Info *info)
{
  int sum = 0;
  for (int i = 0; i < count; ++i)
    switch (values[i])
    {
      case 1:
        sum += 10;
        break;
      default:
        sum += values[i];
        break;
    }
  return info->next ? sum : sum + info->count;
}

static int weighted(const ccl_private void *weights_, const ccl_private float *assume_aligned(16) scale, int kind)
{
  const ccl_private int *weights = static_cast<const int *>(weights_);
  int result = 0;
  switch (kind)
  {
    case 0:
      result = weights[0];
      break;
    case 1:
      result = int(weights[1] * *scale);
      break;
    default:
      result = -1;
      break;
  }
  return result;
}

int main()
{
  int values[3] = {1, 2, 3};
  Info info;
  info.count = 100;
  int weights[2] = {4, 5};
  float scale = 2.0f;
  int sum = total(values, 3, &info);
  int first = weighted(weights, &scale, 0), second = weighted(weights, &scale, 1), other = weighted(weights, &scale, 7);
  printf("%d %d %d %d\n", sum, first, second, other);
  return sum == 115 && first == 4 && second == 10 && other == -1 ? 0 : 1;
}
