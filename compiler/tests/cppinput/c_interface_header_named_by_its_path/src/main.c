/* A C library's interface header that has the name of another header of the library: SDL3's include/SDL3/SDL_dialog.h,
   its interface, kept as C and imported, and src/dialog/SDL_dialog.h, which its dialog drivers include and which declares
   the function each of them defines, the library's own code. c-headers.txt named the interface by its name only, and
   the converter took both for it: the drivers' header stayed C, and their `#include "SDL_dialog.h"` and
   `#include "../SDL_dialog.h"` were imports of a header that no include directory has. A line of c-headers.txt that
   gives a path is the interface header of that path's end (include/thing/dialog.h); the other header of its name is
   converted, as any header of the library is. */
#include <thing/dialog.h>

int main(void)
{
  return thing_dialog_count() == 2 ? 0 : 1;
}
