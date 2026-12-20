#pragma once
#include "cxx.h"
#include <utility>

namespace toml
{
inline namespace toml11_4_4_0
{
template<typename F>
struct syntax_cache
{
    explicit syntax_cache(F f) : f_(std::move(f)) {}
    int get() const { return f_(2); }
    F f_;
};

template<typename F>
syntax_cache<cxx::remove_cvref_t<F>> make_cache(F&& f)
{
    return syntax_cache<cxx::remove_cvref_t<F>>(std::forward<F>(f));
}

template<typename T>
struct is_number : cxx::disjunction<std::is_same<T, int>, std::is_same<T, double>> {};

template<typename T, typename U>
constexpr bool both_numbers = cxx::conjunction<is_number<T>, is_number<U>, cxx::negation<std::is_same<T, bool>>>::value;

using plain = typename cxx::remove_cvref<const int&>::type;
} // toml11_4_4_0
} // toml
