// Included by level.h, and including it back. Its #if line reads LEVEL, which it does not set: undefined where the
// converter preprocesses it alone, 1 where level.h gives its default, and 0 where main.cpp gives LEVEL first.
#pragma once
#include "level.h"
#if defined(LEVEL) && LEVEL == 0
#define STEP 2
#else
#define STEP 1
#endif

int stepOf();
