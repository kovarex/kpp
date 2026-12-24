#include "top.h"

using high::high_impl::make_unique;

static int boxed(int value)
{
  auto box = make_unique<int>(value);
  return *box;
}

namespace high::high_impl
{
  static float backAgain(uint32_t bits) { return bit_cast<float>(bits); }
}

static uint32_t bitsInMain(float f) { return bit_cast<uint32_t>(f) + bit_cast<uint32_t>(f); }

int main()
{
  using higher::bit_cast;
  uint32_t one = bit_cast<uint32_t>(1.0f);
  if (low::bitsOf(1.0f) != one || high::high_impl::bitsHere(1.0f) != one || high::bitsAbove(1.0f) != one)
    return 1;
  if (higher::bit_cast<float>(one) != 1.0f || high::high_impl::backAgain(one) != 1.0f || boxed(5) != 5)
    return 2;
  if (bitsAtTop(1.0f) != one || bitsInMain(1.0f) != one + one)
    return 4;
  low::low_impl::Pair x{1, 2}, y{3, 4};
  high::high_impl::swap(x, y);
  return x.a == 103 && y.b == 2 ? 0 : 3;
}
