#pragma once
#include <memory>
#include <type_traits>

// cppinput: a library's `using std::NAME;` in a namespace of its own makes NAME a member of that namespace, which its
// code names qualified: toml11's `namespace cxx { using std::enable_if_t; using std::negation; }` and its
// `cxx::enable_if_t<cxx::negation<...>::value, std::nullptr_t> = nullptr` template parameters, nlohmann json's
// `detail::enable_if_t`, from inside an inline namespace (toml11's toml11_4_4_0, json's json_abi_v3_11_3) or from
// outside it. Each such qualified use is converted as if `std::NAME` were written, as the bare uses are; until
// 2026-12-08 they stayed as written, `cxx::enable_if_t`, while the using-declaration went ("'cxx::enable_if_t' is not
// declared", 230 of kpp's check of Blender in toml11 and json). A namespace's own declaration of the name stays its own.
namespace lib
{
inline namespace v1
{
namespace cxx
{
using std::enable_if_t;
using std::make_unique;
using std::negation;
} // namespace cxx

namespace detail
{
using std::enable_if_t;

template<typename T>
int make_unique(T x) { return int(x) + 100; }
} // namespace detail
} // namespace v1
} // namespace lib
