#include <cstdio>

#define min(a, b) (((a) < (b)) ? (a) : (b))
#define max(a, b) (((a) > (b)) ? (a) : (b))

// Function names in parentheses, as Eigen and the standard library headers write min and max so that a macro of that name
// does not replace them: static, const and template members, out-of-class definitions, free and namespace functions, and
// the calls (`T (min)() const`, `T (Array<T>::first)() const`, `(array.min)()`).
struct Half
{
  int bits;
};

template<typename T> struct Limits;

template<> struct Limits<Half>
{
  static Half (min)() { return Half{1}; }
  static constexpr int (max)() { return 9; }
  static inline const int& (lowest)(const int& value) { return value; }
};

template<typename T>
struct Array
{
  T a, b;

  T (min)() const { return a < b ? a : b; }
  inline T (max)(int scale) const
  {
    return (a > b ? a : b) * scale;
  }
  template<typename U> T (sum)(U other) const;
  T (first)() const;
  const Array& (self)() const { return *this; }
};

template<typename T>
template<typename U>
T Array<T>::sum(U other) const
{
  return a + b + T(other);
}

template<typename T> T (Array<T>::first)() const
{
  return a;
}

template<typename T> inline T (min)(const T& x, const T& y)
{
  return y < x ? y : x;
}

namespace numext
{
  int (max)(int x, int y);
}

int (numext::max)(int x, int y)
{
  return x > y ? x : y;
}

int main()
{
  Array<int> array{3, 5};
  int ok = 0;
  ok += (Limits<Half>::min)().bits == 1;
  ok += (Limits<Half>::max)() == 9;
  ok += Limits<Half>::lowest(4) == 4;
  ok += (array.min)() == 3;
  ok += (array.max)(2) == 10;
  ok += array.sum(2.0) == 10;
  ok += (array.self)().b == 5;
  ok += (array.first)() == 3;
  ok += (min)(7, 6) == 6;
  ok += (numext::max)(7, 8) == 8;
  ok += min(1, 2) == 1;
  printf("%d\n", ok);
  return ok == 11 ? 0 : 1;
}
