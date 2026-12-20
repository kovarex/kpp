#pragma once

namespace ei {
template<typename T, int N> struct Vec {
  T v[N] = {};
  struct It {
    int i;
  };
  static Vec Zero() { return Vec(); }
  static Vec Filled(T value)
  {
    Vec result;
    for (int k = 0; k < N; ++k)
      result.v[k] = value;
    return result;
  }
  T sum() const
  {
    T total = 0;
    for (int k = 0; k < N; ++k)
      total += v[k];
    return total;
  }
};

#define MAKE_TYPEDEF(Type, TypeSuffix, Size) typedef Vec<Type, Size> Vec##Size##TypeSuffix;
MAKE_TYPEDEF(double, d, 3)
MAKE_TYPEDEF(int, i, 2)
#undef MAKE_TYPEDEF
}  // namespace ei
