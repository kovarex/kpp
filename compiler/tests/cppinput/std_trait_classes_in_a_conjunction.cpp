// cppinput: std::is_enum, std::is_convertible and std::negation named as classes, conjunction_v's arguments, convert to the
// library's IsEnum, IsConvertible and Negation, where they lost their std:: and were undeclared (OpenTTD's
// core/enum_type.hpp, whose is_scoped_enum_v the requires clauses of its WindowNumber and drop-down lists name)
#include <type_traits>

template <class T> constexpr bool is_scoped_enum_v = std::conjunction_v<std::is_enum<T>, std::negation<std::is_convertible<T, int>>>;

enum class Colour : unsigned char
{
  Red,
  Green,
};

struct Wrapped
{
  operator int() const { return 2; }
};

template <typename T> requires is_scoped_enum_v<T>
int Index(T value)
{
  return static_cast<int>(value);
}

int main()
{
  static_assert(is_scoped_enum_v<Colour> && !is_scoped_enum_v<int> && !is_scoped_enum_v<Wrapped>);
  static_assert(std::is_convertible<Wrapped, int>::value && std::negation<std::is_enum<int>>::value);
  return Index(Colour::Green) == 1 ? 0 : 1;
}
