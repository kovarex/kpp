// cppinput: an #include of a file without an include guard inside a function's, an enumeration's or an initializer's
// braces: C++ reads the file's code there, and the conversion writes each file once, on its own. Refused: the function
// would go on without the code (in-place-includes.txt writes the file at the #include).
enum Kind
{
#define ENTRY(name, value) KIND_##name = value,
#include "entries.hpp"
#undef ENTRY
  KIND_END
};

const int values[] = {
#define ENTRY(name, value) value,
#include "entries.hpp"
#undef ENTRY
};

namespace sums
{
int total()
{
  int sum = 0;
#define ENTRY(name, value) sum += value;
#include "entries.hpp"
#undef ENTRY
#include "both.h"
#include "missing.inc"
  return sum;
}
}

int main() { return sums::total() == 103 && KIND_two == 2 && values[1] == 2 ? 0 : 1; }
