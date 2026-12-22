// C's functions named with `std::` in a macro's text are written bare, as a file's own uses of them are: kpp has C's
// library without a namespace. (OpenImageIO's dassert.h, `std::fprintf(stderr, ...)` in each assertion: until 2026-12-22
// the uses kept `std::fprintf`, which is not declared.)
#include "check.h"

int main()
{
  char text[32];
  int three = 3;
  CHECK(WRITE_TO(text, three) == 9);
  CHECK(SAME(text, "three = 3"));
  CHECK(LENGTH(text) == 9);
  CHECK(ROOT(4.0) == 2.0);
  std::strcpy(text, "bare");
  CHECK(std::strcmp(text, "bare") == 0);
  return 0;
}
