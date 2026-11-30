/* What a C library's system headers (overrides/system-macros-PLATFORM.txt) do not answer as its C build does is an
   error naming it (cppinput: NAME.expected-errors.txt): an #include of a header the build does not find, or of one
   it finds that does not compile alone, which no branch the build takes includes; an #include of a header whose
   macros depend on one the library defines before it otherwise than the build's flags (sdkddkver.h's NTDDI_VERSION,
   which windows.h gives, follows _WIN32_WINNT, which the game's build defines 0x0601); a test of
   __OPTIMIZE__, which the build defines in release and final (-O2) and not in debug (-O0), the conversion being one
   for the three; clang's __LINE__, whose value no #if computes; __has_include of a header the file does not name. */
#if !defined(__APPLE__)
#  include <endian.h>
#endif

#ifdef _MSC_VER
#  include <arm64intr.h>
#endif

#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#if NTDDI_VERSION >= 0x0A000000
int windows10 = 1;
#endif

#if !defined(__OPTIMIZE__)
#  pragma message("built without optimization")
#endif

#if __LINE__ > 0
int numbered = 1;
#endif

#if __has_include(<nothere.h>)
int there = 1;
#endif

int main(void)
{
  return 0;
}
