#include "box/side.h"

int main(void)
{
  return box_area(3) == 9 && box_area(BOX_MAX_SIDE + 1) == -7 ? 0 : 1;
}
