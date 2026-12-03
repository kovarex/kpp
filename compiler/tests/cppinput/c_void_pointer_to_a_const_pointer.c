/* A void* given to a const pointer, `struct T * const p = v;` (curl's connect.c: `struct sockaddr_in6 * const sa6 = (void
   *)&addr->sa_addr;`, and ftp.c twice): the cast written before it is to the pointer's type, the declaration's const
   left out, as a cast's value has no qualifier of its own. It was `(const sockaddr_in6*)`, a pointer to const, which
   converts to the declaration's pointer to non-const only with a cast (3 errors in curl). A pointer to a const pointer
   is spelled `T* const*`, the const where C has it. */
#include <stdlib.h>

struct item
{
  int value;
};

int main(void)
{
  struct item storage = {5};
  struct item *items[1] = {&storage};
  void *raw = &storage;
  void *rows = items;
  struct item * const one = raw;
  struct item * const *all = rows;
  const struct item * const read = raw;
  return one->value == 5 && (*all)->value == 5 && read->value == 5 ? 0 : 1;
}
