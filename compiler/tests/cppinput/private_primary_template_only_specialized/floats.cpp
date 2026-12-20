// cppinput: a class template an anonymous namespace declares and only specializes (abseil's charconv.cc, `template
// <typename FloatType> struct FloatTraits;` and a `template <> struct FloatTraits<double>`) is private to its file, and
// its specializations its own, unmarked (design.md 15). The primary was not: "Traits is not a template" at each use.
// Another source file's of the same name is its own.
#include "traits.h"

namespace lib
{
namespace
{
template <typename F>
struct Traits;

template <>
struct Traits<double> { static constexpr int bits = 53; };

template <>
struct Traits<float> { static constexpr int bits = 24; };

// (declared again)
template <typename F>
struct Traits;

template <typename F>
struct Traits<F*> { static constexpr int bits = Traits<F>::bits + 1; };

template <typename F>
int bitsOf() { return Traits<F>::bits; }
}

int floatBits() { return bitsOf<double>() + bitsOf<float>() + bitsOf<float*>(); }
}

int main()
{
  return lib::floatBits() == 102 && lib::integerBits() == 96 && lib::Shared<int>::value == 3 ? 0 : 1;
}
