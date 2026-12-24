#include <cstddef>

// (Blender's mallocn_guarded_impl.cc: its MemHead and MemHeadAligned, which mallocn_lockfree_impl.cc defines too, and
// the macros of the file that name them)
typedef struct Head {
  size_t size;
  Head *next;
} Head;
typedef Head HeadAligned;

#define NEXT_OF(x) ((Head *)(((char *)x) - offsetof(Head, next)))
#define PADDING(alignment) ((size_t)alignment - (sizeof(HeadAligned) % (size_t)alignment))
#define HEAD_SIZE sizeof(Head)
#define BOTH_SIZES sizeof(Head) + sizeof(HeadAligned)

size_t first_padding(size_t alignment)
{
  return PADDING(alignment);
}

size_t first_both_sizes()
{
  return BOTH_SIZES;
}

size_t first_size_through_next(size_t size)
{
  Head head = {size, nullptr};
  return NEXT_OF(&head.next)->size + HEAD_SIZE;
}
