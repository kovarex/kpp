/* The C library of c_macro_alias_of_a_variable.kpp: specResolve is a stub until its first call, which puts the real
   function in its place, as libepoxy's dispatch does. */
#include "c_macro_alias_of_a_variable.h"

int specCalls = 0;
int specFirst = 1, specSecond = 2;

static int twice(int x)
{
  ++specCalls;
  return x * 2;
}

static int resolveTwice(int x)
{
  specResolve = twice;
  return 100 + specResolve(x);
}

int (*specResolve)(int) = resolveTwice;
