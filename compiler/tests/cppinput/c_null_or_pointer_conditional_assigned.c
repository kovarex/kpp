/* A conditional of NULL and a pointer has the pointer's type (C11 6.5.15), which C assigns to an object pointer without
   a cast where it is a void*: libbacktrace's dwarf_lookup_pc assigns `cond ? NULL : bsearch (...)` to its `struct
   unit_addrs *entry`. The conversion writes the cast, as it writes one for a void* call's value. */
#include <stddef.h>
#include <stdlib.h>

struct range
{
  int low;
  int high;
};

static int compare(const void* key, const void* entry)
{
  int value = *(const int*)key;
  const struct range* r = (const struct range*)entry;
  return value < r->low ? -1 : value >= r->high ? 1 : 0;
}

int main(void)
{
  struct range ranges[3] = {{0, 10}, {10, 20}, {20, 30}};
  int key = 15;
  size_t count = 3;
  struct range* found;
  found = (count == 0 ? NULL : bsearch(&key, ranges, count, sizeof(struct range), compare));
  struct range* none = count != 0 ? NULL : bsearch(&key, ranges, count, sizeof(struct range), compare);
  return found == &ranges[1] && none == NULL ? 0 : 1;
}
