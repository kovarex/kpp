/* A C library's #include "config.h" finds the file in its include directories in their order (overrides/includes.txt,
   build.kpp's include()), after the includer's directory, as its C build does: native/config.h, this build's, and not
   config.h at the library's root, the configuration of another of its builds, which an include directory after it
   would find. The converter looked under each root of the conversion and the directory above it first: SDL3's
   src/SDL_internal.h found Factorio's build_config_linux/SDL_build_config.h, an input whose directory that is, before
   kpp-native's sdl-linux/SDL_build_config.h, which leaves out Wayland and PipeWire. */
#include "config.h"

int main(void)
{
  return FEATURE;
}
