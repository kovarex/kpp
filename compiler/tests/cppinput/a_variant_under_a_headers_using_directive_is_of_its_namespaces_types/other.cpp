// No translation unit of this file reads things.h: `std::variant<Thing, char>` in outer::a is a variant of the global
// Thing here, as the global namespace's.
#include <variant>

#include "thing.h"

namespace outer::a {
std::variant<Thing, char> fourth;
}  // namespace outer::a

int read_other()
{
  return std::get<Thing>(outer::a::fourth).v;
}
