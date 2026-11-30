// cppinput: a file that has a scoped library's interface header written in place (in-place-includes.txt) has its own
// copy of the library, as imgui_draw.cpp has stb_truetype.h, static to it (STBTT_STATIC) and allocating through
// imgui, where the game's fontstash library is that header too, and FontStashFactorio.cpp calls it. The copy's names
// are the file's own, not the library's (rects::), and, declared by it, not the program's in the other files:
// user.cpp's call is still the library's.
#define RECTS_SCALE 10
#define RECTS_STATIC
#define RECTS_IMPLEMENTATION
#include "rects.h"

int userArea(int w, int height);

int main()
{
  rects_rect rect;
  rect.w = 3;
  rects_byte two = 2;
  if (rects_area(&rect, two) != 60) // this file's copy, its RECTS_SCALE 10
    return 1;
  return userArea(3, 2) == 6 ? 0 : 2; // the library's
}
