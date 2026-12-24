// A macro whose text names what the place of its #define does not see, and its uses do, is written out at them, as the
// preprocessor rescans it there: the enumerators of a namespace that begins below it, those of a scoped enumeration, a
// constant that a using-directive finds, a macro of a header that only its includers include (Blender's transform.cc
// `#define T_PROP_EDIT_ALL (T_PROP_EDIT | T_PROP_CONNECTED | T_PROP_PROJECTED)`, gpencil_defines.hh's
// GPENCIL_RENDER_FORMAT, UI_view2d.hh's UI_TIME_CACHE_MARGIN_Y), and another name for a variable with a comment after it
// (undo_system.cc's undo_stack). Until 2026-12-22 each was a constant of the program, "'T_PROP_EDIT' is not declared". One
// whose names its place sees stays a constant.
#include <cstdio>
#include "scale.h"
#include "view.h"

UserDef U = {1.0f, 4};
int slots();
namespace lib::ed::transform {
int flags(int f);
float margins();
}

int main()
{
  using namespace lib::ed::transform;
  printf("%g %g %d\n", MARGIN, CACHE_MARGIN * 6, CELLS);
  U.scale = 2;
  printf("%g %g %g\n", MARGIN, CACHE_MARGIN * 6, margins() - CACHE_MARGIN);
  printf("%d %d %d %d %d\n", flags(3), flags(11), flags(9), flags(0), slots());
  return 0;
}
