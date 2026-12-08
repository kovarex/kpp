/* A system header's macro that C has in two texts of one constant, as the library's files include its headers:
   FreeBSD's INT_MAX is clang's limits.h's `__INT_MAX__` after <limits.h>, and sys/limits.h's `__INT_MAX` in the
   section of <sys/param.h>, which includes that file alone; where <limits.h> came first, sys/param.h's include of
   sys/limits.h reads nothing, its guard defined, and C keeps `__INT_MAX__`. system-macros.py says so, `same INT_MAX
   __INT_MAX__` after the section's #define (clang compiles the two as one constant, 0x7fffffff and 2147483647, ints),
   and the converter takes one for the other. Until 2026-12-08 a use of INT_MAX after a header it converts once, which
   C preprocesses otherwise here (table.h, after sockets.h), was an error: "which C has `__INT_MAX` here, ..., and the
   converter `__INT_MAX__`" (OpenSSL's bio_lib.c on FreeBSD, whose bio_local.h includes <sys/param.h> through
   sockets.h, then lhash.h, which includes <limits.h> through types.h). Here <stddef.h> stands in for <sys/param.h>,
   which the case's program would not find on Windows: the converted program builds and runs where the tests run. */
#include "types.h"
#include "sockets.h"
#include "table.h"

int fits(long long length)
{
  return length <= INT_MAX;
}

int main(void)
{
  return fits(TABLE_SIZE) && !fits(2147483648LL) ? 0 : 1;
}
