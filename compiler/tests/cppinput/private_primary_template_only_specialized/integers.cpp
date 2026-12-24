#include "traits.h"

namespace lib
{
namespace
{
template <typename I>
struct Traits;

template <>
struct Traits<int> { static constexpr int bits = 32; };

template <>
struct Traits<long long> { static constexpr int bits = 64; };
}

int integerBits() { return Traits<int>::bits + Traits<long long>::bits; }
}
