#include "box/side.h"
#include "internal/side.h"

int box_fits(int side)
{
  return side <= BOX_MAX_SIDE;
}

int box_area(int side)
{
  return box_fits(side) ? BOX_AREA(side) : BOX_TOO_LARGE;
}
