// Anonymous std::variant types whose alternatives a header's using-directive finds: `std::variant<Thing, char>` in
// outer::a, which things.h's `using namespace b;` has find outer::b's Thing (as if declared in outer, before the global
// Thing), is a variant of outer::b::Thing, the same spelling in outer::d (`using namespace c;`) one of outer::c::Thing,
// and in the global namespace one of the global Thing: three unions, and `std::variant<b::Thing, char>` written in
// outer is outer::a's. In other.cpp, which no translation unit reads things.h before, outer::a's is the global Thing's.
// The three were one union of the global Thing, without an error: without read_b the conversion printed 9 9 9 where
// C++ prints 7 8 9.
#include <cstdio>
#include <variant>

#include "thing.h"
#include "things.h"

namespace outer::a {
std::variant<Thing, char> first;
}  // namespace outer::a

namespace outer::d {
std::variant<Thing, char> second;
}  // namespace outer::d

std::variant<Thing, char> third;

namespace outer {
static int read_b(const std::variant<b::Thing, char> &value)
{
  return std::get<b::Thing>(value).v;
}
}  // namespace outer

int main()
{
  printf("%d %d %d %d %d\n", std::get<outer::b::Thing>(outer::a::first).v,
         std::get<outer::c::Thing>(outer::d::second).v, std::get<Thing>(third).v, outer::read_b(outer::a::first),
         read_other());
  return 0;
}
