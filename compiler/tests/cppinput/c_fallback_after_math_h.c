/* A C library's fallback for a name a C runtime header defines: vorbis's os.h tests `#ifndef M_PI` after
   math.h, whose M_PI is a double (glibc's and FreeBSD's by default, Windows' with _USE_MATH_DEFINES, which
   the game's build defines), and defines a float, which no C build of vorbis takes. The C mode's
   `#include <math.h>` defines math.h's constants, so these tests are answered as C answers them. The
   conversion took the fallbacks: M_SQRT1_2 was the float 0.70710677 (the check returned 2). */
#define _USE_MATH_DEFINES
#include <math.h>

#ifndef M_PI
#  define M_PI (3.1415926536f)
#endif
#if !defined(M_SQRT1_2)
#  define M_SQRT1_2 (0.70710678f)
#endif

int main(void)
{
  double half = M_SQRT1_2;
  if (sizeof(M_PI) != sizeof(double) || M_PI != 3.14159265358979323846)
    return 1;
  if (sizeof(M_SQRT1_2) != sizeof(double) || half != 0.70710678118654752440)
    return 2;
  return 0;
}
