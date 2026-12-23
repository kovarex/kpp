// An #include of a file whose extension is no header's and not among those given (--ext), `noise.inc`, which holds a table: the
// line went without a word until 2026-12-23, and only the link missed the table (OpenImageIO's bluenoise.inc).
#include <cstdio>

namespace tables
{
extern const int noise[4];
#include "noise.inc"
}

int main()
{
  printf("%d\n", tables::noise[2]);
  return 0;
}
