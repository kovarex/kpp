// main.cpp's using-declaration is not this file's: `std::variant<Thing, char>` in outer is a variant of the global
// Thing here, as main.cpp's early one.
#include <variant>

#include "thing.h"

namespace outer {
std::variant<Thing, char> fourth;
}  // namespace outer

int read_other()
{
  return std::get<Thing>(outer::fourth).v;
}
