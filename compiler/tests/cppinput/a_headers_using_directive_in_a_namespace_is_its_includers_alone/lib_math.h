#pragma once
#include <cmath>

// Blender's BLI_math_base.hh: functions of any type named as the C library's
namespace lib::math {
template<typename T> inline T sqrt(const T &a) { return std::sqrt(a); }
template<typename T> inline T tan(const T &a) { return std::tan(a); }
template<typename T> inline T both(const T &a) { return a + 1000; }
template<typename T> inline T square(const T &a) { return a * a; }
template<typename T> inline T cube(const T &a) { return a * a * a; }
template<typename T> inline T twice(const T &a) { return a + a; }
}  // namespace lib::math
