// Eigen's StlFunctors.h: C++14's adaptors before C++17, where C++ has them; it includes nothing, its includers having
// included macros.h first
#pragma once
#if LIB_CXXVER < 17
inline int pick(int) { return 1; }
#endif
inline int pick(long) { return 2; }
#if LIB_CXXVER >= 20
inline int version() { return 20; }
#else
inline int version() { return 14; }
#endif
