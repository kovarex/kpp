/* Arguments that C's macro, which has their text, takes otherwise than the function that a scoped library's scope has for
   it: each is an error, and one whose macro evaluates a call another number of times, or after another call, a line of the
   report. */
#include <box.h>

#define USER_LEFT(count) BOX_MAX(--count, 0)

static int area(void) { return 7; }

int main(void)
{
  int width = 1, height = 2, depth = 3;
  int most = BOX_MAX(width++, height);
  int half = BOX_HALF(width + height);
  int size = (int)BOX_SIZE(depth = 4);
  BOX_SET_BOTH(width, height, width + 1);
  BOX_SET_BOTH(width, height, depth + 1);
  most += BOX_NOTE_BOTH(height++, height);
  most += BOX_NOTE_BOTH(width++, height) + BOX_NOTE_BOTH(area(), area());
  most += USER_LEFT(depth);
  most += BOX_MAX(area(), 3) + BOX_HALF(area()) + BOX_HALF((width + 1)) + BOX_MAX(width + 1, height) + BOX_TWICE(width++);
  return most + half + size;
}
