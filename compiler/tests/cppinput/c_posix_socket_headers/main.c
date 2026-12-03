/* The POSIX headers of Unix sockets, network interfaces and TCP's options, which curl's connect.c and curl_addrinfo.c
   include off Windows: imported by their paths, as <sys/socket.h> and <netinet/in.h> are. The conversion removed
   <sys/un.h>, <net/if.h> and <linux/tcp.h> (<netinet/tcp.h> where curl_config.h has no HAVE_LINUX_TCP_H), which
   imported nothing: sockaddr_un, if_nametoindex and TCP_NODELAY were not declared. */
#ifdef _WIN32
#include <winsock2.h>

static int path_room(void)
{
  return 108;
}

static int unknown_interface(void)
{
  return 0;
}
#else
#include <sys/socket.h>
#include <sys/un.h>
#include <net/if.h>
#include <netinet/in.h>
#include <linux/tcp.h>

static int path_room(void)
{
  struct sockaddr_un address;
  address.sun_family = AF_UNIX;
  address.sun_path[0] = 0;
  return (int)sizeof(address.sun_path) + (TCP_NODELAY == 1 ? 0 : 1000);
}

static int unknown_interface(void)
{
  return (int)if_nametoindex("no-such-interface");
}
#endif

int main(void)
{
  if (path_room() < 100 || path_room() > 110)
    return 1;
  if (unknown_interface() != 0)
    return 2;
  return 0;
}
