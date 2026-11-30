/* A C library whose config names its files (its sources.txt: SDL3's, the files each platform's build compiles), each a
   root of its conversion: its include directories (overrides/includes.txt) are below the library's directory, the
   directory below `libraries` that holds its files, as they are for one whose root is its directory. The converter
   took them below the roots that are directories only, so it had none, and found an #include under a root's
   directory: SDL3's src/SDL_internal.h's `#include "SDL_build_config.h"` found build_config_linux/SDL_build_config.h,
   where kpp-native's sdl-linux/SDL_build_config.h, in its first include directory, includes it and leaves out Wayland
   and PipeWire. */
#include "config.h"

#ifdef WAYLAND
#  define DRIVERS 2
#else
#  define DRIVERS 1
#endif

int main(void)
{
  return DRIVERS == 1 && X11 ? 0 : 1;
}
