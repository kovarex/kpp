// The macros are core.h's, which includes macros.h before this header (Eigen's Core and its Memory.h).
#ifndef LIB_CORE
#error "include core.h"
#endif

LIB_BEGIN

template <typename T>
void destroyAll(T* ptr, int size)
{
  while (size)
    ptr[--size].~T();
}

template <typename T>
T* copyAll(T* ptr, const T* src, int size)
{
  int i = 0;
  LIB_TRY {
    for (i = 0; i < size; ++i)
      ::new (ptr + i) T(*(src + i));
  }
  LIB_CATCH(...) {
    destroyAll(ptr, i);
    LIB_THROW;
  }
  return ptr;
}

inline int checked(int x)
{
  LIB_IF_FAST (sizeof(int) == 4) {
    if (x < 0)
      LIB_THROW_X(x);
  }
  return x + 1;
}

inline int after() { return 7; }

LIB_END
