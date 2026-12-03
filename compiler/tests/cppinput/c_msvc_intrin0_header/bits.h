#ifndef BITS_H
#define BITS_H

#include <limits.h>

/* The index of the highest set bit: MSVC's _BitScanReverse, which intrin0.h declares (the part of intrin.h that
   MSVC's own headers include since Visual Studio 2017: opus's celt/ecintrin.h includes it where _MSC_VER >= 1910),
   and GCC's __builtin_clz elsewhere. */
#if defined(_MSC_VER) && (_MSC_VER >= 1910)
# include <intrin0.h>
static __inline int highest_bit(unsigned long x)
{
  unsigned long index;
  _BitScanReverse(&index, x);
  return (int)index;
}
#else
static __inline int highest_bit(unsigned long x)
{
  return (int)sizeof(unsigned) * CHAR_BIT - 1 - __builtin_clz((unsigned)x);
}
#endif

#endif
