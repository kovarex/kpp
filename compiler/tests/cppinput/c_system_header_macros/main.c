/* A C library's system headers as its C build finds them on each platform (overrides/system-macros-PLATFORM.txt,
   which programs/factorio/system-macros.py writes with the platform's clang and headers: clang's -dM of each
   header alone with the library's flags, for the names the library's #if lines test). An #include of one defines
   what the header defines there, from that line on, and __has_include asks whether the build finds a header.
   SDL3's headers choose by them: SDL_stdinc.h takes inttypes.h's PRIu32 where it has one, SDL_endian.h glibc's
   byte order from endian.h. The converter read no system header, so each such test was an error unless the
   library's undefined.txt listed the name, which then answered undefined, the build's answer on no platform. */

/* (before inttypes.h, which defines it: undefined here, as in the build) */
#ifdef PRIu32
#  define FORMAT_EARLY 1
#else
#  define FORMAT_EARLY 0
#endif

#include <stdint.h>
#include <inttypes.h>
#include <string.h>

#ifdef PRIu32
#  define FORMAT 1
#else
#  define FORMAT 0
#endif

/* glibc's endian.h on Linux, the order a value through two of its macros, and an import there (c-imports-linux.kpp:
   the converter imported the system headers it knew by name only, and the include went); Windows' build finds none */
#if __has_include(<endian.h>)
#  include <endian.h>
#  if __BYTE_ORDER == __LITTLE_ENDIAN
#    define ORDER 1234
#  else
#    define ORDER 4321
#  endif
#else
#  define ORDER 1234
#endif

/* glibc's name in an operand C does not evaluate on Windows, where _WIN32 answers: no question to undefined.txt there */
#if defined(_WIN32) || defined(__GLIBC__)
#  define RUNTIME_KNOWN 1
#else
#  define RUNTIME_KNOWN 0
#endif

/* a header the build finds that does not compile alone off ARM: found, as clang's __has_include finds it */
#if __has_include(<arm_neon.h>)
#  define NEON_HEADER 1
#else
#  define NEON_HEADER 0
#endif

/* clang's own macros, which no -dM prints and #ifdef finds */
#if defined(__FILE_NAME__) && defined(__has_builtin) && defined(__has_include)
#  define CLANG_MACROS 1
#else
#  define CLANG_MACROS 0
#endif

int main(void)
{
  uint32_t one = 1;
  unsigned char first;
  memcpy(&first, &one, 1);
  return !FORMAT_EARLY && FORMAT && (ORDER == 1234) == (first == 1) && RUNTIME_KNOWN && NEON_HEADER && CLANG_MACROS ? 0 : 1;
}
