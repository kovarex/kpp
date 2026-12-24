// cppinput: what a file declares for `long double` beside `double` is one declaration in kpp, whose `long double` is `double`:
// the one for `double` stays, wherever each stands (Eigen's NumTraits, mini and maxi, abseil's `uint128::operator long
// double() const`, lemon's Tolerance, yaml-cpp's convert). Until 2026-12-22 both were written: a second specialization was
// ignored without a word, or LLVM refused two functions of one name.
#include <cstdio>

template <typename T>
struct Traits
{
  static int kind() { return 0; }
};
template <>
struct Traits<long double>
{
  static int kind() { return 3; }
};
template <>
struct Traits<float>
{
  static int kind() { return 1; }
};
template <> struct Traits< double > { static int kind() { return 2; } };

template <typename T, int N>
struct Map
{
  enum { value = N };
};
template <int N>
struct Map<double, N>
{
  enum { value = N * 10 };
};
template <int N>
struct Map<long double, N>
{
  enum { value = N * 100 };
};

template <typename T>
struct Tolerance
{
  static T epsilon() { return def; }
  static T def;
};
template <typename T> T Tolerance<T>::def = 1;
template <> double Tolerance<double>::def = 1.5;
template <> long double Tolerance<long double>::def = 2.5;

template <typename T>
int size_of(const T &x)
{
  return int(x);
}
template <>
inline int size_of(const long double &x)
{
  return int(x) + 100;
}
template <>
inline int size_of(const double &x)
{
  return int(x) + 10;
}

class Wide
{
public:
  explicit Wide(double value) : value(value) {}
  explicit Wide(long double value) : value(double(value) + 1) {}
  explicit operator double() const;
  explicit operator long double() const;
  void set(long double given);
  void set(double given);
  static double twice(double x) { return x * 2; }
  static long double twice(long double x) { return x * 3; }
  double value;
};
Wide::operator long double() const { return value + 1000; }
Wide::operator double() const { return value; }
void Wide::set(long double given) { value = double(given) + 1000; }
void Wide::set(double given) { value = given; }

inline double half(double x);
inline long double half(long double x);
inline long double half(long double x) { return x / 4; }
inline double half(double x) { return x / 2; }

int main()
{
  Wide wide(2.0);
  wide.set(4.0);
  printf("%d %d %d\n", Traits<float>::kind(), Traits<double>::kind(), int(Map<double, 2>::value));
  printf("%g %g\n", Tolerance<double>::epsilon(), Tolerance<float>::epsilon());
  printf("%d %g %g %g\n", size_of(2.0), double(wide), Wide::twice(1.5), half(5.0));
  return 0;
}
