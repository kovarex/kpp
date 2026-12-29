#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
namespace lib
{
  using ::std::string;
  using ::std::int64_t;
  using std::size_t;
  using ::uint8_t;
  using std::memcpy;
  inline namespace v1 { using ::std::int16_t; }
  struct Item { int64_t wide; size_t count; uint8_t small; string name; };
}
namespace math
{
  using std::sqrt;
  using std::abs;
  using std::max;
}
