// cppinput: an object macro whose text is a choice in parentheses, `(a ? b : c)`, is a value, made a constant as any
// other: Blender's MEM_guardedalloc.h defines MEM_MIN_CPP_ALIGNMENT so, which its allocators' static_asserts and checks
// name (MIN_CPP_ALIGNMENT here). Its `?` and `:` made it a TODO line, so that each use was "not declared". A choice in a
// choice is one too (BLOCK_LIMIT), and so is one among a struct's members (Header::SLOTS).
#include "alloc.h"

struct Header
{
  size_t size;
  Header *next;
#define SLOTS (sizeof(size_t) > 4 ? 4 : 2)
  int slots[SLOTS];
};

static_assert(MIN_CPP_ALIGNMENT <= alignof(Header), "bad alignment of Header");
static_assert(MIN_CPP_ALIGNMENT <= sizeof(Header), "bad size of Header");

size_t aligned_size(size_t size, size_t alignment)
{
  if (alignment <= MIN_CPP_ALIGNMENT)
    return size;
  return (size + alignment - 1) / alignment * alignment;
}

int main()
{
  int checks = 0;
  if (MIN_CPP_ALIGNMENT == 8)
    checks += 1;
  if (aligned_size(10, 4) == 10 && aligned_size(10, 16) == 16)
    checks += 2;
  if (BLOCK_LIMIT * 2 == 256)
    checks += 4;
  if (sizeof(Header) == 16 + 4 * sizeof(int))
    checks += 8;
  return checks == 15 ? 0 : 1;
}
