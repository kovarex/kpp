/* clang's limits.h defines INT_MAX, UINT_MAX and LONG_MAX by its predefines, __INT_MAX__ and __LONG_MAX__, after the C
   runtime's limits.h, with MinGW-w64's headers as with MSVC's, and a library's system-macros-windows.txt has them so
   (OpenSSL's: its bio_lib.c tests `#if LONG_MAX > SIZE_MAX`, its ml_kem.c `#if UINT_MAX < UINT32_MAX`). The converter's
   C view of Windows, clang-cl's, had not the two predefines, and an #if of the limits failed the conversion: "an #if
   tests __LONG_MAX__, which nothing the conversion reads defines". They are clang-cl's for x64 now: a long of 32 bits
   on Windows, and of 64 on Linux and FreeBSD, whose views have their clang's. */
#include <limits.h>

#if (defined(_WIN32) && LONG_MAX == 0x7fffffffL) || (!defined(_WIN32) && LONG_MAX == 0x7fffffffffffffffL)
#define LONG_OF_THE_PLATFORM 1
#else
#define LONG_OF_THE_PLATFORM 0
#endif

#if UINT_MAX == 0xffffffffu && INT_MAX == 0x7fffffff
#define INT_OF_32_BITS 1
#else
#define INT_OF_32_BITS 0
#endif

int main(void)
{
  return LONG_OF_THE_PLATFORM && INT_OF_32_BITS ? 0 : 1;
}
