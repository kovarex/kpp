#pragma once
#include <limits>
struct Half { int bits; };
namespace std
{
template <> struct numeric_limits<Half> { static constexpr int digits = 11; };
}
