/* Linux's and FreeBSD's configuration, which Windows' build does not read: left out of its conversion, with its
   #include of a header Windows' build does not find. */
#include <sys/un.h>
#define PLATFORM_VALUE 2
struct address
{
  int family;
  char path[108];
};
