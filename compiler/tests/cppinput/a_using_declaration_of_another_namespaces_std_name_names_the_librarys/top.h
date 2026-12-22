#pragma once
#include "high.h"

// (a header's own at file scope, which its includers have too)
using high::high_impl::bit_cast;

inline uint32_t bitsAtTop(float f) { return bit_cast<uint32_t>(f); }
