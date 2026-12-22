// cppinput: headers of a program that have the file name of a scoped library's interface header (--convert-library),
// which is in a directory of the library's include directory, as OpenSSL's openssl/types.h is. The program's own
// types.h and shape/types.h are converted with it, a name they declare is the program's (Size, which the library has
// too), and C's sys/types.h stays an import.
#include <sys/types.h>
#include <rects/types.h>
#include "types.h"

int sides();

int main()
{
  rects_rect rect;
  rect.w = WIDTH;
  off_t offset = 0;
  return offset == 0 && rects_area(&rect, sides()) == 6 ? 0 : 1;
}
