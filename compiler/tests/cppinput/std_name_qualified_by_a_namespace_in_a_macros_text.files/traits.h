// The library's namespace, entered and named through macros, has the library's enable_if_t through a using-declaration
// (Imath's ImathTypeTraits.h), and the macros below name it qualified with that namespace.
#pragma once
#include <type_traits>

#define LIB_NS Lib_1_0
#define LIB_ENTER namespace LIB_NS {
#define LIB_EXIT }

LIB_ENTER

using std::enable_if_t;

#define LIB_ONLY_IF(condition, value) static_cast<LIB_NS::enable_if_t<(condition), int>>(value)
#define LIB_INT LIB_NS::enable_if_t<true, int>

template <class T> struct is_small
{
  static constexpr bool value = sizeof(T) <= 4;
};

LIB_EXIT
