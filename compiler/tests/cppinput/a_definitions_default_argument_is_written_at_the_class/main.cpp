#include "world.h"
int ticked(World& world);
int main()
{
  World world;
  if (ticked(world) != 10 + 2 + 294 + 4 + 6 + 12 + 5 + 21)
    return 1;
  if (world.run(4, true) != 40 || world.total != 7 || shared(2, 2, 1) != 5)
    return 2;
  return world.one("a", 1, 1) == 98 ? 0 : 3;
}
