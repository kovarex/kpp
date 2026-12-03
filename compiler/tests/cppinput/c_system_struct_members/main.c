/* What C converts where kpp asks for a cast, of a system header's struct's or union's member, whose type the converter
   knows by the `declare` lines of system-macros-PLATFORM.txt (system-macros.py writes the definitions of the structs and
   unions the library's code names, and of the types their members name, as kpp's C import reads the headers): an int
   given to a member whose type is a system header's enumeration (SDL3's `paspec.format = format;`, whose pa_sample_spec
   is PulseAudio's, its format a pa_sample_format_t), a member given to the library's enumeration (the rem of stdlib.h's
   div_t, a typedef of a struct without a tag) and a void* member given to an object pointer (sys/uio.h's iov_base). Each
   was a kpp error: kpp, as C++, converts none of them without a cast. _GNU_SOURCE, which SDL3 defines before its system
   headers too, gives glibc's fcntl.h its struct f_owner_ex, whose type member is an enum __pid_type; sys/epoll.h's
   epoll_event has the union epoll_data_t, whose ptr is a void*. */
#define _GNU_SOURCE
#include <stdio.h>
#if defined(__linux__)
#include <fcntl.h>
#include <stdlib.h>
#include <sys/epoll.h>
#include <sys/uio.h>
#endif

enum parity
{
  PARITY_EVEN,
  PARITY_ODD
};

int main(void)
{
  enum parity result = PARITY_EVEN;
#if defined(__linux__)
  {
    struct f_owner_ex owner;
    int kind = F_OWNER_PID;
    char text[] = "odd";
    struct iovec piece;
    struct epoll_event event;
    div_t half = div(7, 2);
    char *back;
    char *again;
    owner.type = kind;
    owner.pid = 0;
    piece.iov_base = text;
    piece.iov_len = 3;
    back = piece.iov_base;
    event.events = 0;
    event.data.ptr = back;
    again = event.data.ptr;
    result = half.rem;
    if (owner.type != F_OWNER_PID || again[0] != 'o' || result != PARITY_ODD)
      return 2;
  }
#else
  result = PARITY_ODD;
#endif
  printf("%d\n", (int)result);
  return result == PARITY_ODD ? 0 : 1;
}
