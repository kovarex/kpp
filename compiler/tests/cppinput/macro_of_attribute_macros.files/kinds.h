#pragma once
#include "attributes.h"

// Another header's, over two lines, as abseil's cord_internal.h has it.
#define NO_SANITIZE \
  NO_SANITIZE_ADDRESS NO_SANITIZE_MEMORY

namespace lib
{
enum Kind { SUBSTRING = 1, FLAT = 3 };

NO_SANITIZE inline int flat() { return FLAT; }
}
