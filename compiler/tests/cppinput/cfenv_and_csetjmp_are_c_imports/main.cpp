// C++'s <cfenv> and <csetjmp> are C's fenv.h and setjmp.h, C imports as C's other headers are: Blender's
// expr_pylike_eval.cc asks for the exceptions its arithmetic raised (`fetestexcept(FE_DIVBYZERO | FE_INVALID)`),
// OpenImageIO's jpeg_pvt.h keeps a jmp_buf. Until 2026-12-22 both includes were removed as headers the conversion does
// not know, and their names were not declared.
#include "error_manager.h"
#include <cfenv>

enum class Result { Fine, DivisionByZero, Invalid };

static Result divide(double a, double b, double& quotient)
{
  feclearexcept(FE_ALL_EXCEPT);
  volatile double divisor = b;
  quotient = a / divisor;
  int flags = std::fetestexcept(FE_DIVBYZERO | FE_INVALID);
  if (flags)
    return (flags & FE_INVALID) ? Result::Invalid : Result::DivisionByZero;
  return Result::Fine;
}

int main()
{
  double quotient = 0;
  if (divide(6, 3, quotient) != Result::Fine || quotient != 2)
    return 1;
  if (divide(1, 0, quotient) != Result::DivisionByZero)
    return 2;
  if (divide(0, 0, quotient) != Result::Invalid)
    return 3;
  ErrorManager manager;
  if (sizeof(manager.returnPoint) < sizeof(void*) || manager.errors != 0)
    return 4;
  return 0;
}
