#pragma once

// Blender's BLI_math_base.hh: functions of any type that a source file's locals of their names hide
namespace lib::math {
template<typename T> T min(T a, T b) { return a < b ? a : b; }
template<typename T> T max(T a, T b) { return a < b ? b : a; }
}  // namespace lib::math
