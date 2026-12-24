#pragma once

// Eigen's role: another library with a Matrix of its own, opened at file scope by its own header
namespace la {
template<int N> struct Matrix {
  double values[N];
};
}  // namespace la

using namespace la;
