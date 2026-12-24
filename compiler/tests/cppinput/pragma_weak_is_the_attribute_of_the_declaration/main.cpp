// cppinput: `#pragma weak NAME` says GCC's weak attribute of the function or variable it names, wherever that is declared: it
// is written at the declaration, `extern "C" __attribute__((weak)) int pool_trim(int bytes);`. One that a dropped `#if` holds
// says nothing, nor does one of a C library's function that the program does not declare. (oneTBB asks for the functions of
// four other libraries with it and does without those that the link does not find.)
#include "pool.h"
#include <cstdio>
#include <cstdlib>

#pragma weak pool_size
#pragma weak pool_count
#  pragma weak pool_trim
#pragma weak pool_limit
#pragma weak getenv
#if 0
#pragma weak pool_name
#endif

extern "C"
{
int pool_trim(int bytes);
extern int pool_limit;
const char *pool_name(void);
}

#define LINK(function) {#function, (Handler)(void *)(&function)}
static const Link links[] = {LINK(pool_size), LINK(pool_trim)};

int main()
{
  for (const Link &link : links)
    printf("%s %s\n", link.name, link.handler ? "found" : "missing");
  if (pool_size)
    printf("size %d\n", pool_size());
  if (&pool_trim)
    printf("trim %d\n", pool_trim(3));
  printf("%s %d %d\n", pool_name(), &pool_count ? pool_count : -1, &pool_limit != nullptr ? pool_limit : -1);
  return 0;
}
