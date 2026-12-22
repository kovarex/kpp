// cppinput: a header that includes nothing and uses the macros its includers define before they include it (Eigen's
// Visitor.h: `if EIGEN_PREDICT_FALSE (done) return;`), where the conversion's parse cannot read them: written out with
// the definition that every #include of the header has.
#include "core.h"
#include <cstdio>

int main()
{
  printf("%d %d %d\n", largest(3, 4), clamped(12), clamped(-1));
  return largest(3, 4) == 4 && clamped(12) == 10 && clamped(-1) == 0 ? 0 : 1;
}
