/* A macro whose body is statements is used as one without a `;` after it, as C pastes its text: SDL_gpu.c's
   `#define CHECK_COMMAND_BUFFER if (...) { ...; return; }` in `if (debug) { CHECK_COMMAND_BUFFER }`, SDL_stretch.c's
   BILINEAR___START, whose declarations open a function, and SDL_triangle.c's TRIANGLE_BEGIN_LOOP and
   TRIANGLE_END_LOOP, whose braces open and close the loops around a block; also after a case's or a goto's label. The
   parse read the name and what followed it as one statement ("expected ';' after expression"), or as a declaration of
   the next name. */
#include <stdbool.h>

struct Buffer
{
  bool submitted;
  int value;
};

#define CHECK_SUBMITTED                  \
  if (buffer->submitted) {               \
    return -1;                           \
  }

#define CHECK_POSITIVE                   \
  if (buffer->value < 0)                 \
    return -2;

#define SCALE_START                      \
  int i;                                 \
  int total = 0;                         \
  int step = buffer->value + 1;

#define LOOP_BEGIN                       \
  {                                      \
    int x;                               \
    for (x = 0; x < 3; x++) {            \
      int cell = x * step;

#define LOOP_END                         \
    }                                    \
  }

static int scaled(struct Buffer *buffer, bool debug)
{
  SCALE_START
  if (debug) {
    CHECK_SUBMITTED
    CHECK_POSITIVE
  }
  for (i = 0; i < 2; i++)
    CHECK_POSITIVE
  LOOP_BEGIN
  {
    total += cell;
  }
  LOOP_END
  return total;
}

static int checked(struct Buffer *buffer, int mode)
{
  switch (mode) {
    case 0:
      CHECK_SUBMITTED
    case 1:
      CHECK_POSITIVE
      break;
    default:
      goto done;
  }
  return 0;
done:
  CHECK_POSITIVE
  return 1;
}

int main(void)
{
  struct Buffer buffer = {false, 2};
  struct Buffer submitted = {true, 2};
  struct Buffer negative = {false, -1};
  if (scaled(&buffer, true) != 9 || scaled(&submitted, true) != -1 || scaled(&submitted, false) != 9)
    return 1;
  if (checked(&submitted, 0) != -1 || checked(&negative, 1) != -2 || checked(&buffer, 0) != 0 || checked(&negative, 2) != -2 ||
      checked(&buffer, 2) != 1)
    return 3;
  return scaled(&negative, false) + 2;
}
