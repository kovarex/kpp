#pragma once

namespace LIBRARY_SPACE
{
  inline int failed = 0;
  inline int LIBRARY_ID(first) = LIBRARY_CAST(int)(2.5);
  LIBRARY_CHECKED LIBRARY_INLINE int limit() { return LIBRARY_LIMIT; }
  LIBRARY_TEMPLATE(typename T) LIBRARY_CHECKED T twice(T v)
  {
    LIBRARY_COUNT(v < 100);
    return v + v;
  }
  inline int nameSize() { return LIBRARY_CAST(int)(sizeof(LIBRARY_NAME " of")); }
  inline int big() { return LIBRARY_IS_BIG ? 1 : 2; }
#if LIBRARY_ENABLED
  inline int enabled() { return 7; }
#endif

  LIBRARY_TEMPLATE(typename T)
  struct Box
  {
    LIBRARY_CHECKED explicit Box(T v) : value(v) {}
    LIBRARY_CHECKED int size() const { return LIBRARY_CAST(int)(sizeof(T)) + LIBRARY_LIMIT; }
    T value;
  };
}
