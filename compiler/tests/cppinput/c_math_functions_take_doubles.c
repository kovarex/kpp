/* C's math functions take doubles: a float argument is converted, and the double function runs (sqrt of a
   float is a double), where kpp's library has C++'s float overloads too (std::sqrt's, and acos, fma, fdim,
   scalbn... beside C's in clib/CMath.kpp). The converted calls are C's: bare, each float argument converted to
   double, in the file's text and in its macros' expansions. A float overload would show in the bits. */
#include <math.h>
#include <string.h>

#define LENGTH(x, y) sqrt((x) * (x) + (y) * (y))
#define ANGLE(x) acos(x)
#define HALF(x) ((x) * 0.5f)
/* (vorbis's os.h on Windows: the macro takes its argument as it is, a float sum here) */
#define rint(x) (floor((x) + 0.5f))

typedef float real;

static unsigned long long bitsOf(double value)
{
  unsigned long long bits;
  memcpy(&bits, &value, sizeof(bits));
  return bits;
}

/* a double that no float is: what the double function gives (a float overload's result is a float) */
static int doubleOnly(double value)
{
  return (double)(float)value != value;
}

int main(void)
{
  float a = 1.1f, b = 3.3f, c = 0.7f, q = 16777215.0f;
  real r = 0.3f;
  if (bitsOf(sqrt(a) + sqrt(b) + sqrt(c)) != 0x400d9dd1266896b7ULL)
    return 1;
  if (bitsOf(LENGTH(a, b)) != 0x400bd3fa9c1959e0ULL)
    return 2;
  if (bitsOf(fma(a, b, c)) != 0x401151eb86147ae0ULL)
    return 3;
  if (bitsOf(scalbn(a, 200)) != 0x4c719999a0000000ULL)
    return 4;
  if (bitsOf(fdim(b, a)) != 0x4001999990000000ULL)
    return 5;
  if (!doubleOnly(acos(c / 2)) || !doubleOnly(ANGLE(c / 2)) || !doubleOnly(acos(HALF(c) * 0.5f)) || !doubleOnly(tan(r > 0.5f ? r : c)))
    return 6;
  if (fabs(atan(1) * 4 - 3.141592653589793) > 1e-15)
    return 7;
  if (rint(q) != 16777216.0)
    return 8;
  return 0;
}
