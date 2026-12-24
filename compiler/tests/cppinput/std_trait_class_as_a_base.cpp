// cppinput: a std trait class named as a base of a class (Imath's ImathTypeTraits.h, `template <class T> struct
// is_float_like : public std::is_floating_point<T> {};`) is the library's BoolConstant of the trait's value where kpp has no
// class form of the trait, and the trait class where it has one (std::IsEnum); its `{}` is the class's body. Until
// 2026-12-19 the `{}` was taken for a value of the trait and removed with it, leaving `struct is_float_like : public
// std::isFloatingPoint<T> ;`: no class, and each `is_float_like<T>` named "not a template" (42 errors of Imath's check)
#include <type_traits>

template <class T>
struct is_float_like : public std::is_floating_point<T> {};

template <class T>
struct is_int_like : std::is_integral<T>
{
};

template <class T>
struct is_enum_like : public std::is_enum<T> {};

struct Empty
{
};

struct Marked : Empty, std::is_floating_point<double>
{
  int tag = 3;
};

enum class Colour
{
  Red,
};

int main()
{
  static_assert(is_float_like<float>::value && !is_float_like<int>::value);
  static_assert(is_int_like<long>::value && !is_int_like<double>::value);
  static_assert(is_enum_like<Colour>::value && !is_enum_like<int>::value);
  Marked marked;
  return marked.value && marked.tag == 3 && is_float_like<double>() && !is_int_like<float>{} ? 0 : 1;
}
