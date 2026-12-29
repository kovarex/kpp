// cppinput: std's names that a namespace of the program's has by a using-declaration, `using std::NAME;`, `using
// ::std::NAME;` or `using ::int64_t;`, a number type's or a C function's too, qualified with that namespace, from the
// global one (`::lib::string`) or by another using-declaration (`using lib::int64_t;`): the library's (until 2026-12-29
// a number type's declaration was written `using i64;`, a parse error, and `lib::int64_t`, `math::sqrt` and the names
// of a source file's own namespace stayed, "not declared"). An unnamed namespace's are found bare in the whole file.
#include "types.h"
#include <fstream>
#include <sstream>
#include <vector>

namespace
{
  using std::vector;
}
namespace text
{
  using std::string;
  namespace inner { using ::std::uint16_t; }
}
namespace text { string twice(const string& one) { return one + one; } }

lib::int64_t total = 5000000000;
vector<text::string> names{"x", "yy"};

template <typename T>
struct Holds { T value; };

static text::inner::uint16_t cut(int value) { return static_cast<text::inner::uint16_t>(value); }

int main()
{
  lib::Item item{lib::int64_t(1) << 40, lib::size_t(3), lib::uint8_t(300), "n"};
  Holds<lib::int16_t> held{lib::int16_t(70000)};
  Holds< ::lib::uint8_t> other{::lib::uint8_t(257)};
  using lib::int64_t;
  int64_t local = static_cast<lib::int64_t>(total) + (lib::int64_t)2;
  char copy[4] = {};
  lib::memcpy(copy, "abc", 4);
  bool right = item.wide == 1099511627776 && item.count == 3 && item.small == 44 && held.value == 4464 && other.value == 1;
  right = right && local == 5000000002 && sizeof(lib::int64_t) == 8 && copy[2] == 'c' && cut(65537) == 1;
  right = right && names.size() == 2 && text::twice(names[1]) == "yyyy" && ::text::string("a") == "a";
  right = right && math::sqrt(2.25) == 1.5 && math::abs(-1.5) == 1.5 && math::max(3, 4) == 4;
  std::istringstream in("q");
  right = right && in.get() == 'q' && in.peek() == std::istream::traits_type::eof() &&
          in.get() == std::ifstream::traits_type::eof();
  return right ? 0 : 1;
}
