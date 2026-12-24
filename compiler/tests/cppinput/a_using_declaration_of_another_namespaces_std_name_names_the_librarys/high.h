#pragma once
#include "low.h"

namespace high
{
  namespace high_impl
  {
    using low::low_impl::bit_cast;
    using low::low_impl::make_unique;
    // (a namespace that declares the name itself too: its function and std's, as the qualified name has them)
    using low::low_impl::swap;
    inline uint32_t bitsHere(float f) { return bit_cast<uint32_t>(f); }
  }
  inline uint32_t bitsAbove(float f) { return high_impl::bit_cast<uint32_t>(f); }
}
namespace higher
{
  using high::high_impl::bit_cast;
}
