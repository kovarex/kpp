/* Windows' configuration, which no other platform's build reads: left out of their conversions, and its #include of
   a header their builds do not find, and its test of a name nothing defines there, are no error of theirs (curl's
   config-win32.h includes <ws2tcpip.h> `#if !defined(UNIX_PATH_MAX)`, to declare its own sockaddr_un). */
#include <winsock2.h>
#ifndef ADDRESS_LENGTH
#  define ADDRESS_LENGTH 108
#endif
#define PLATFORM_VALUE 1
struct address
{
  int family;
  char path[ADDRESS_LENGTH];
};
