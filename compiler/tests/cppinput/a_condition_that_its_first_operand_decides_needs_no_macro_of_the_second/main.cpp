// An operand of an #if's && or || that the one before it decides is not evaluated ([cpp.cond] 11, [expr.log.and] 1): that
// its function-like macro is one of a header which the including files include first (Eigen's
// `defined(EIGEN_VECTORIZE_AVX) && EIGEN_CLANG_STRICT_LESS_THAN(8, 0, 0)`) changes nothing. It was "the converter cannot
// evaluate" such a line.
#include "version.h"
#include "products.h"

#include <cstdio>

int main()
{
  printf("%d %d\n", width(), products(6));
  return 0;
}
