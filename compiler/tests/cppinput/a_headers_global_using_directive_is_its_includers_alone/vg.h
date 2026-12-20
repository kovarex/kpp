#pragma once

// ThorVG's thorvg.h: the library's types and functions in its namespace
namespace vg {
struct Matrix {
  float e11, e12, e21, e22;
};

enum class Result { Success, Failed };

inline int scale(int value) { return value * 10; }
inline Matrix identity() { return Matrix{1.0f, 0.0f, 0.0f, 1.0f}; }
}  // namespace vg
