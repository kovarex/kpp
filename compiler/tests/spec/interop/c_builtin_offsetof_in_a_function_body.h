/* offsetof (stddef.h's __builtin_offsetof) in a header's inline functions, as winnt.h's NtCurrentTeb reads its TEB's
 * Self through FIELD_OFFSET: a member, a nested member's path with an array element, and __builtin_offsetof itself. */
#include <stddef.h>

struct spec_offset_inner
{
  char tag;
  int values[4];
};

struct spec_offset_outer
{
  char first;
  double second;
  struct spec_offset_inner inner;
};

static inline size_t spec_offset_of_second(void)
{
  return offsetof(struct spec_offset_outer, second);
}

static inline size_t spec_offset_of_value(void)
{
  return offsetof(struct spec_offset_outer, inner.values[2]);
}

static inline int spec_offset_read(const struct spec_offset_outer* outer)
{
  return *(const int*)((const char*)outer + __builtin_offsetof(struct spec_offset_outer, inner.values[1]));
}
