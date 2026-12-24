/* The C side of tpde_win64_calls.kpp: checks the arguments kpp passes by their positions, reads a variadic call's
   values with va_arg, and calls the C-callable functions kpp defines as clang's C does. A check returns 0, or the
   number of the first argument (or call) that was not what was passed. */
#include <stdarg.h>

typedef struct { long long a, b, c; } Wide;

long long kppTakeEight(int a, double b, long long c, float d, int e, double f, long long g, float h);
Wide kppMakeWide(long long base);
double kppSpill(double a, double b, double c, double d, double e, double f, double g, double h);

int specTakeEight(int a, double b, long long c, float d, int e, double f, long long g, float h)
{
  if (a != 1) return 1;
  if (b != 2.5) return 2;
  if (c != 3) return 3;
  if (d != 4.5f) return 4;
  if (e != 5) return 5;
  if (f != 6.5) return 6;
  if (g != 7) return 7;
  if (h != 8.5f) return 8;
  return 0;
}

double specReadVarargs(int pairs, ...)
{
  va_list arguments;
  va_start(arguments, pairs);
  double sum = 0;
  for (int i = 0; i < pairs; ++i)
  {
    int count = va_arg(arguments, int);
    double value = va_arg(arguments, double);
    sum = sum * 10 + count * value;
  }
  va_end(arguments);
  return sum;
}

int specCallKpp(void)
{
  if (kppTakeEight(1, 2.5, 3, 4.5f, 5, 6.5, 7, 8.5f) != 12345678)
    return 1;
  Wide wide = kppMakeWide(40);
  if (wide.a != 40 || wide.b != 41 || wide.c != 42)
    return 2;
  if (kppSpill(1, 2, 3, 4, 5, 6, 7, 8) != 36)
    return 3;
  return 0;
}
