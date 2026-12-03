// cppinput: a scoped library's interface header among the inputs of a C++ conversion (--convert-library), as
// imgui_draw.cpp's directory has the stb_rect_pack.h that the game's stb_rect_pack library is: not written, its
// names the library's and written qualified (rects::rects_area), and its macros seen by its includers, as in C++:
// RECTS_VERSION here, and in imgui_draw.cpp STB_RECT_PACK_VERSION, which keeps stb_truetype.h's own packer out.
#include "rects.h"

#ifndef RECTS_VERSION
static int area(rects_rect* rect, int height) { return 0; } // a fallback, which the library's macro leaves out
#else
static int area(rects_rect* rect, int height) { return rects_area(rect, height); }
#endif

int main()
{
  rects_rect rect;
  rect.w = 3;
  return area(&rect, 2) == 6 ? 0 : 1;
}
