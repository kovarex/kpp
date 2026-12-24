#include "items.h"
#include <cstdio>

namespace lib
{

const int step = 4;

}

int main()
{
  int sum = 0;
  for (const Item *item = lib::axis_items; item->name; ++item)
    sum += 1 + item->value;
  printf("%d %d %d %d %d\n", sum, lib::plane_items[0].value, lib::red_color, lib::green_color, lib::limit);
  printf("%d %d\n", lib::stepped(), lib::step);
  return 0;
}
