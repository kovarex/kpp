#include "front.h"

namespace front {
short volume = 3;
int Known()
{
  Range range;
  return volume + range.to + Scaled(1) + Half(4) + LIMIT + int(Level::DEEP) + Box<int>{4}.size() * 250 + Weigh(1L);
}
}  // namespace front
