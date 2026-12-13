// cppinput: a structured binding's names, a condition's declaration and a lambda's init-capture are locals where a
// source file's using-directive that goes finds names of theirs too: `auto [min, max] = ...`, `if (const int *min =
// ...)` and `[max = 7]` stay themselves, in the declaration and at their uses. Until 2026-12-13 each was written as the
// directive's namespace's function, `auto [lib::math::min, lib::math::max]`, `return *lib::math::min;`,
// `[lib::math::max = 7]`, an error (Blender's `auto [min, max] = bounds;` beside blender::math's min and max).
#include <utility>

#include "bounds.h"

using namespace lib::math;

int first(const int *values)
{
  if (const int *min = values) {
    return *min;
  }
  return [max = 7]() { return max; }();
}

int main()
{
  auto [min, max] = std::pair<int, int>(3, 8);
  int five = 5;
  // the bindings, the condition's and the capture's, and a function of the directive's beside them
  return max - min == 5 && first(&five) == 5 && first(nullptr) == 7 && lib::math::min(4, 9) == 4 ? 0 : 1;
}
