#pragma once
namespace eigen
{
namespace internal
{
template <typename T> struct integer { typedef T type; };
template <typename T> auto range(T x, T y)
{
  typedef typename make_unsigned<T>::type U;
  return U(y) - U(x);
}
enum class Kind : unsigned char { None };
template <typename T> int width(T)
{
  typedef typename make_unsigned<typename integer<T>::type>::type U;
  typedef typename underlying_type<Kind>::type Under;
  return int(sizeof(U)) * int(sizeof(Under)) * (true_type::value ? 1 : 100);
}
}
template <typename T> int range(T x) { return typename internal::make_unsigned<T>::type(x); }
}
namespace own
{
template <typename T> struct make_unsigned { typedef char type; };
template <typename T> int width(T) { return int(sizeof(typename make_unsigned<T>::type)); }
}
