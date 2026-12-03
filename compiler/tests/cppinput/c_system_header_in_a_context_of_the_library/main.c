/* A C library that defines a macro which a system header's #if lines test before it includes the header: SDL3's
   SDL_internal.h, which each of its files includes first, defines _GNU_SOURCE, which glibc's features.h reads. Its
   system headers' file (overrides/system-macros-PLATFORM.txt, as programs/factorio/system-macros.py writes it) has a
   section of the header for each such context its files include it in (`with` the library's values there), and an
   #include defines the macros of the section whose values the library has there. The header's one section, for the
   build's flags, was taken and the #include was an error (c_system_header_errors: the library's _WIN32_WINNT before
   windows.h, which the file has no section for). */
#define _GNU_SOURCE
#include <string.h>

/* glibc's features.h defines __USE_GNU where _GNU_SOURCE is: GNU's own functions and names; Windows' has none */
#ifdef __USE_GNU
#  define GNU 1
#else
#  define GNU 0
#endif

#if defined(_WIN32)
#  define EXPECTED 0
#else
#  define EXPECTED 1
#endif

int main(void)
{
  return GNU == EXPECTED ? 0 : 1;
}
