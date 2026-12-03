/* main.c configures each header otherwise than the converter's one preprocessing of it, without its macros: each is
   refused, as its conversion, the same for every file, would differ from what C makes of it here, and so is each use
   here of a macro C has otherwise after an #include, directly or through a macro of main.c's (STEP_TEXT). SCALE and
   LEVEL are main.c's own: its uses here are its own values, as in C. */
#define FAST
#include "step.h"
#define SCALE 3
#include "scale.h"
#define NO_HEIGHT
#include "shape.h"
#define LEVEL 0
#include "level.h"
#include "user.h"

#define STEP_TEXT STEP_NAME

int main(void)
{
  struct shape s = {SCALE};
  if (STEP != 2 || scaled(1) != 3 || s.w != 3 || user_level() != LEVEL)
    return 1;
  return STEP_TEXT[0] == 'f' ? 0 : 2;
}
