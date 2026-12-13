// A namespace's or a class's alias of a fixed-width integer type under its own name, Eigen's numext (Meta.h's
// typedefs of std's uint16_t and the others as numext's, named `numext::uint16_t` and `Eigen::numext::int32_t` where
// they are used): the alias keeps its name, which those uses qualify, and its type is kpp's of the name. `::size_t`
// after a keyword (`typedef ::size_t`) is the global type, kpp's of the name too.
#include <cstddef>
#include <cstdint>

namespace numext
{
typedef std::uint8_t uint8_t;
typedef std::int32_t int32_t;
using uint16_t = std::uint16_t;
typedef ::size_t size_t;
}

struct Pixel
{
  typedef std::uint8_t uint8_t;
  uint8_t red = 1;
};

int sum(numext::uint8_t a, numext::size_t b)
{
  using numext::int32_t;
  int32_t c = 2;
  std::uint8_t d = 1;
  return a + int(b) + c + d;
}

int main()
{
  Pixel p;
  numext::uint16_t w = 65535;
  Pixel::uint8_t r = 255;
  return sum(3, 4) + p.red + int(w) + r - 10 - 1 - 65535 - 255;
}
