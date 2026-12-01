/* A header that includes itself, SDL3's SDL_x11toolkit.h (`#include "SDL_x11toolkit.h"` among its includes), which C
   finds beside it and its include guard makes nothing: the converted header, as another header beside it is, and the
   include goes. The converter looked for another file of the name, found none, and took the include for one of SDL's
   interface, by its name's prefix (the game's C libraries'): an import of "SDL_toolkit.h", which no include directory
   has. */
#include "SDL_toolkit.h"

int main(void)
{
  return toolkit_count() == 2 ? 0 : 1;
}
