#pragma once

namespace lib
{
int floatBits();
int integerBits();

// A header's, the program's: no file's own.
template <typename T>
struct Shared;

template <>
struct Shared<int> { static constexpr int value = 3; };
}
