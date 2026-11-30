/* A system header whose macros depend on one of the library's (system-macros-PLATFORM.txt's `depends`: the header's
   #if lines test it), included where another system header has defined that macro: the value is the system's, which
   the C build has there too, not one the library gave it, so the header's macros are as the file has them (curl's
   tftp.c includes <arpa/inet.h> after curl_setup.h has included <netinet/in.h>, whose INADDR_LOOPBACK, defined
   `#ifndef INADDR_LOOPBACK`, socketpair.c defines too, after its includes). A #define of the library's before such an
   #include is an error (c_system_header_errors). */
#include <stdio.h>
#include <stdlib.h>

#ifndef FOPEN_MAX
#  define FOPEN_MAX 8
#endif

#if FOPEN_MAX > 8
#  define MANY 1
#else
#  define MANY 0
#endif

int main(void)
{
  return MANY ? 0 : 1;
}
