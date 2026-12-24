#pragma once

namespace linalg {
template<typename T, int N> struct Matrix {
  T v[N * N];
  int size() const { return N * N; }
};

#define MAKE_TYPEDEFS(Type, TypeSuffix, Size, SizeSuffix) \
  typedef Matrix<Type, Size> Matrix##SizeSuffix##TypeSuffix;
#define MAKE_TYPEDEFS_ALL_SIZES(Type, TypeSuffix) \
  MAKE_TYPEDEFS(Type, TypeSuffix, 2, 2) \
  MAKE_TYPEDEFS(Type, TypeSuffix, 3, 3)

MAKE_TYPEDEFS_ALL_SIZES(double, d)
MAKE_TYPEDEFS_ALL_SIZES(int, i)
#if 0
MAKE_TYPEDEFS_ALL_SIZES(float, f)
#endif

#undef MAKE_TYPEDEFS_ALL_SIZES
#undef MAKE_TYPEDEFS

#define PLAIN(Name) typedef Matrix<float, 4> Name;
PLAIN(Matrix4f)
#undef PLAIN

namespace {
#define SCALE(Name, Factor) \
  inline int Name(int x) { return x * Factor; }
SCALE(twice, 2)
}  // namespace
}  // namespace linalg
