// cppinput: a C library's own macros under names that the conversion writes as the game's or Windows' macros, a number, an
// expression and one with a comma, keep the library's meaning, in the header that defines them and in the files that read
// it. trio's FORMAT_STRING, a number, was the only one the conversion told apart, written out at its uses; zlib's FAR is
// nothing, as Windows' is.
#include "scale.h"

#define FORMAT_STRING 4
#define LOG(value) (lines += 1, (value))

static int lines;

static int kind(int of)
{
  switch (of)
  {
    case FORMAT_STRING: return 1;
    case NEAR: return 2;
    default: return 0;
  }
}

int main(void)
{
  const int values[2] = {5, NEAR};
  int logged = LOG(5);
  if (logged != 5 || lines != 1)
    return 1;
  if (kind(4) != 1 || kind(3) != 2)
    return 2;
  return scaled(values, 2) == 16 ? 0 : 3;
}
