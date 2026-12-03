/* A system header's function-like macros where the library's code calls them, which no file the converter reads
   defines (OpenSSL's BIO_reset(b), glibc's FD_SET(fd, set)): written out there as C expands them, as the library's
   system-macros-PLATFORM.txt has them (the names its code calls, which system-macros.py lists too), each platform's
   (stdint.h's UINT64_C pastes UL on Linux, ULL on Windows), and as kpp's C import reads the header, whose
   declarations the code compiles against (glibc's fd_set has its member fds_bits there, with _GNU_SOURCE, and
   __fds_bits in the library's C build). One whose header declares a function of the name too is the function's call
   (`functions`: glibc's isdigit, whose macro reads its locale's table), and an object-like system macro in a body is
   written out too, but for a plain constant, which the C import declares (glibc's __NFDBITS, `(8 * (int) sizeof
   (__fd_mask))`, is written out in __FD_ELT, and __S_IFMT, 0170000, kept in S_ISDIR). A call that is a type is that
   type for the parse too: OpenSSL's `STACK_OF(X509) *chain`, a parameter's (a parse error) and a local's (a
   multiplication), is `struct stack_st_X509 *chain`. (The test machines have no OpenSSL: its STACK_OF is given to
   stddef.h in the case's system headers, a struct of the case's own.) They were names nothing declares, kept as
   written, and the conversion left out <sys/select.h>, which imported nothing. */
#include <stddef.h>
#include <stdint.h>
#include <ctype.h>
#if defined(__linux__)
#include <sys/select.h>
#include <sys/stat.h>
#endif

struct stack_st_item
{
  int count;
};

static int counted(const STACK_OF(item) *stack)
{
  return stack->count;
}

int main(void)
{
  struct stack_st_item one = {3};
  STACK_OF(item) *stack = &one;
  uint64_t big = UINT64_C(0x123456789);
  if (counted(stack) != 3 || big >> 32 != 1 || (uint32_t)big != 0x23456789u || !isdigit('7') || isdigit('x'))
    return 1;
#if defined(__linux__)
  {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(3, &set);
    FD_SET(70, &set);
    if (!FD_ISSET(3, &set) || FD_ISSET(4, &set) || !FD_ISSET(70, &set))
      return 2;
  }
  {
    struct stat info;
    if (stat(".", &info) != 0 || !S_ISDIR(info.st_mode) || S_ISREG(info.st_mode))
      return 3;
  }
#endif
  return 0;
}
