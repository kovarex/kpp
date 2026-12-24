#pragma once
#include <type_traits>

// cppinput: a library's using-declarations of std's traits in a namespace of its own, of names the converter had no kpp
// name for, and the code naming them qualified by that namespace: toml11's namespace cxx, which declares remove_cvref_t,
// conjunction and disjunction so, with `syntax_cache<cxx::remove_cvref_t<F>> make_cache(F&& f)` and `struct is_x :
// cxx::disjunction<...> {}`; TBB's `using std::disjunction;` in tbb::detail's inline namespace d0, with
// `internal_swap(table, tbb::detail::disjunction<pocs_type, is_equal_type>())`; and Eigen's `using std::ssize; return
// ssize(std::forward<T>(x));`. They are the library's RemoveCvRef, Conjunction, Disjunction and ssize; until 2026-12-20
// the using-declarations went and the qualified uses stayed as written, "'cxx::remove_cvref_t' is not declared" (about
// 120 errors of kpp's check of Blender's conversion, 41 of them "no make_cache takes (lambda)"), and the bare ssize
// call was the one argument-dependent lookup found, std::ssize of a library container and none of another type.

namespace toml
{
inline namespace toml11_4_4_0
{
namespace cxx
{
using std::remove_cvref;
using std::remove_cvref_t;
using std::conjunction;
using std::disjunction;
using std::negation;
} // cxx
} // toml11_4_4_0
} // toml
