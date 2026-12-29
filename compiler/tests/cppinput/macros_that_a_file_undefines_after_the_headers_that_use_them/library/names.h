// names.h: the library's helper macros, which library.h undefines at its end.
#pragma once
#define LIBRARY_JOIN_(a, b) a##b
#define LIBRARY_JOIN(a, b) LIBRARY_JOIN_(a, b)
#define LIBRARY_CHECKED [[nodiscard]]
#define LIBRARY_INLINE inline
#define LIBRARY_TEMPLATE(...) template<__VA_ARGS__>
#define LIBRARY_COUNT(expr) \
  do \
  { \
    if (!(expr)) \
      ++library::failed; \
  } while (0)
#define LIBRARY_LIMIT 12
#define LIBRARY_NAME "box"
#define LIBRARY_IS_BIG (LIBRARY_LIMIT > 10)
#define LIBRARY_SPACE library
#define LIBRARY_CAST(T) static_cast<T>
#define LIBRARY_ID(name) LIBRARY_JOIN(name, _id)
#define LIBRARY_ENABLED 1
