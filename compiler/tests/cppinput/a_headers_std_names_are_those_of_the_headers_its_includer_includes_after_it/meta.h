// Eigen's util/Meta.h: the library's names for std's, in its namespace internal.
#pragma once
#include <type_traits>

namespace lib
{
namespace internal
{
using std::false_type;
using std::true_type;

template <bool Condition>
struct bool_constant;

template <>
struct bool_constant<true> : true_type
{
};

template <>
struct bool_constant<false> : false_type
{
};
}
}
