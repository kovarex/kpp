#include <cstddef>

// (Blender's mallocn_lockfree_impl.cc: a MemHead and MemHeadAligned of its own)
typedef struct Head {
  int flags;
  size_t size;
  Head *next;
} Head;
typedef Head HeadAligned;

#define NEXT_OF(x) ((Head *)(((char *)x) - offsetof(Head, next)))
#define PADDING(alignment) ((size_t)alignment - (sizeof(HeadAligned) % (size_t)alignment))
#define HEAD_SIZE sizeof(Head)
#define BOTH_SIZES sizeof(Head) + sizeof(HeadAligned)

size_t second_padding(size_t alignment)
{
  return PADDING(alignment);
}

size_t second_both_sizes()
{
  return BOTH_SIZES;
}

size_t second_size_through_next(size_t size)
{
  Head head = {1, size, nullptr};
  return NEXT_OF(&head.next)->size + HEAD_SIZE;
}
