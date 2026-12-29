// cppinput: what a program writes for `long double` beside a template that is defined for `double` is left out, as kpp's
// `long double` is its double: a specialization of a class, a variable or a function template or of a member of a class
// template was the double's, silently, where C++ has the template's own (or another specialization's, one that a trait of
// the C++ library decides too). One of a template that nothing else defines for a double stays.
// found by Blender (Eigen's `template <> struct random_float_impl<long double> : random_longdouble_impl<> {};`, whose run
// calls random_float_impl<double>::run: a random double of it called itself without an end)
#include <cstdio>
#include <type_traits>

template <typename Scalar> struct random_float {
  static Scalar run(int bits) { return Scalar(bits) / 2; }
};
struct random_long_double {
  static long double run(int bits) { return static_cast<long double>(random_float<double>::run(bits)); }
};
template <> struct random_float<long double> : random_long_double {};

template <typename T, typename = void> struct Name;
template <typename T> struct Name<T, typename std::enable_if<std::is_floating_point<T>::value>::type> {
  static const char *get() { return "floating"; }
  static int length;
};
template <typename T> int Name<T, typename std::enable_if<std::is_floating_point<T>::value>::type>::length = 8;
template <> struct Name<long double> {
  static const char *get();
  static int length;
};
const char *Name<long double>::get() { return "long double"; }
int Name<long double>::length = 11;

template <typename T> constexpr int digits = int(sizeof(T));
template <> constexpr int digits<long double> = 64;

template <typename T> int kind(const T &) { return 1; }
template <> int kind(const long double &) { return 2; }

template <typename T> struct Counter {
  static int step;
  static int next(T value) { return int(value) + step; }
  int size() const { return 3; }
};
template <typename T> int Counter<T>::step = 1;
template <> int Counter<long double>::step = 100;
template <> int Counter<long double>::size() const { return 4; }

template <typename T, int N> struct Power {
  static T of(T x) { return x * Power<T, N - 1>::of(x); }
};
template <typename T> struct Power<T, 0> {
  static T of(T) { return 1; }
};
template <int N> struct Power<long double, N> {
  static long double of(long double) { return -1; }
};

// (declared alone: what the program defines is these)
template <typename T, typename = void> struct Only;
template <> struct Only<float> {
  static int kind() { return 1; }
};
template <typename T> struct Only<T *, typename std::enable_if<std::is_floating_point<T>::value>::type> {
  static int kind() { return 5; }
};
template <> struct Only<long double> {
  static int kind() { return 2; }
};
template <typename T> int only(T);
template <> int only(long double) { return 3; }

int main()
{
  if (random_float<double>::run(5) != 2.5 || Name<double>::get()[0] != 'f' || Name<double>::length != 8)
    return 1;
  if (digits<double> != 8 || kind(2.0) != 1)
    return 2;
  if (Counter<double>::next(2.0) != 3 || Counter<double>().size() != 3 || Power<double, 2>::of(3.0) != 9)
    return 3;
  if (Only<float>::kind() != 1 || Only<long double>::kind() != 2 || Only<double *>::kind() != 5 || only<long double>(1.0L) != 3)
    return 4;
  printf("%g %s\n", random_float<double>::run(5), Name<double>::get());
  return 0;
}
