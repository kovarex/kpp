#ifndef ROUND_H
#define ROUND_H

#include <math.h>

/* x rounded to the nearest integer, as opus's float2int: SSE's conversion where GCC or clang has SSE (x86-64 Linux)
   and in MSVC's x64 build, which intrin.h declares it for, and C's floor elsewhere (Linux arm64). */
#if defined(__GNUC__) && defined(__SSE__)
# include <xmmintrin.h>
static __inline int to_int(float x) { return _mm_cvt_ss2si(_mm_set_ss(x)); }
#elif defined(_MSC_VER) && defined(_M_X64)
# include <intrin.h>
static __inline int to_int(float x) { return _mm_cvt_ss2si(_mm_set_ss(x)); }
#else
static __inline int to_int(float x) { return (int)floor(.5 + x); }
#endif

#endif
