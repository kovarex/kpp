#pragma once

#include <cstddef>

// Blender's MEM_guardedalloc.h: the alignment of a block that operator new(size_t) gives, or of a pointer if that is less
#define MIN_CPP_ALIGNMENT \
  (__STDCPP_DEFAULT_NEW_ALIGNMENT__ < alignof(void *) ? __STDCPP_DEFAULT_NEW_ALIGNMENT__ : alignof(void *))

// (a choice in a choice)
#define BLOCK_LIMIT (sizeof(void *) < 8 ? 32 : sizeof(long) < 8 ? 64 : 128)

size_t aligned_size(size_t size, size_t alignment);
