#pragma once

// (each file that includes this header includes version.h first)
#if defined(HAS_VECTORS) && (COMPILER_AT_LEAST(8, 0) || COMPILER_AT_LEAST((9), (1)))
inline int width() { return 8; }
#else
inline int width() { return 1; }
#endif

#if !defined(HAS_VECTORS) || COMPILER_AT_LEAST(13, 0)
inline int products(int count) { return count * width(); }
#else
inline int products(int count) { return count; }
#endif
