// cppinput: a macro whose text is several other macros that are attributes, or nothing, before a declaration (abseil's
// `#define ABSL_CORD_INTERNAL_NO_SANITIZE ABSL_ATTRIBUTE_NO_SANITIZE_ADDRESS ABSL_ATTRIBUTE_NO_SANITIZE_MEMORY`, ceres'
// `#define CERES_DEPRECATED_EXPORT CERES_EXPORT CERES_DEPRECATED`) is written out at its uses, as one that is one
// attribute is. It was the constant `const auto NO_SANITIZE = NO_SANITIZE_ADDRESS NO_SANITIZE_MEMORY;`.
#include "kinds.h"

#define HIDDEN __attribute__((visibility("hidden")))
#define QUIET HIDDEN NO_SANITIZE
#define OLD_EXPORTED EXPORTED OLD
#define NOTHING EXPORTED EXPORTED

#define ONE 1
#define TWO (ONE + ONE) // (a constant, as before)

QUIET static int substring() { return lib::SUBSTRING; }

struct OLD_EXPORTED Old
{
  int value = 4;
};

NOTHING int two() { return TWO; }

int main()
{
  return lib::flat() == 3 && substring() == 1 && sizeof(Old) == 4 && two() == 2 ? 0 : 1;
}
