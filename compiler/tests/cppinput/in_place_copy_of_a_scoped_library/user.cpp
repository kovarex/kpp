// A user of the library, which includes its header: its names are the library's (rects::rects_area).
#include "rects.h"

int userArea(int w, int height)
{
  rects_rect rect;
  rect.w = w;
  return rects_area(&rect, (rects_byte)height);
}
