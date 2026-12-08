#pragma once
#include "traits.h"
#include <memory>
#include <type_traits>

namespace lib
{
inline namespace v1
{
template<typename T, cxx::enable_if_t<cxx::negation<std::is_same<T, bool>>::value, int> = 0>
int widen(T x) { return int(x) * 2; }

namespace detail
{
template<typename T, enable_if_t<std::is_integral<T>::value, int> = 0>
int twice(T x) { return int(x) + int(x); }
} // namespace detail

template<typename T>
std::unique_ptr<T> boxed(T x) { return cxx::make_unique<T>(x); }

inline int own(int x) { return detail::make_unique(x); }
} // namespace v1
} // namespace lib
