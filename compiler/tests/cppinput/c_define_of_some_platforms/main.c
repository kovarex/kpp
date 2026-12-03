/* A C library's define of some platforms only, after their names and a colon in its defines.txt (`linux
   freebsd: HAVE_CONFIG_H`), as build.kpp's define(NAME, Platform::Linux) gives it: curl's build defines
   HAVE_CONFIG_H on Linux and FreeBSD, where curl_setup.h includes curl_config.h, and takes config-win32.h on
   Windows. Each platform's conversion has its own defines, and the merge makes one program of them; a value
   with a colon in it is no list of platforms (`SEPARATOR=':'`). The converter took each such line for one
   define named by all of it, so HAVE_CONFIG_H and LEVEL were defined nowhere (an error: the #if tests LEVEL). */
#ifdef HAVE_CONFIG_H
#  include "config_posix.h"
#else
#  include "config_windows.h"
#endif

#ifdef _WIN32
#  define EXPECTED 1
#else
#  define EXPECTED 2
#endif

#if LEVEL == CONFIGURED + 2 && SEPARATOR == ':'
#  define LEVEL_OK 1
#else
#  define LEVEL_OK 0
#endif

int main(void)
{
  return CONFIGURED == EXPECTED && LEVEL_OK ? 0 : 1;
}
