// cppinput: #include lines inside a function's braces whose files have macros alone, or declarations behind an include
// guard or `#pragma once`: the function loses no code with them. Nor does a file of declarations in a namespace.
#include "once.h"

int once() { return 5; }

namespace sums
{
int guarded() { return 6; }

extern "C++"
{
#include "names.h"
}

int total()
{
#include "guarded.h"
#include "numbers.h"
#include "once.h"
  return FIRST + SECOND + once() + guarded() + named();
}
}

int main() { return sums::total() == 21 ? 0 : 1; }
