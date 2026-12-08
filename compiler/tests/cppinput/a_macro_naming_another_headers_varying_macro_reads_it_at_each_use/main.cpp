// cppinput: an object macro whose text names another header's macro whose text can be no constant (Blender's
// UI_view2d.hh, `#define UI_TIME_SCRUB_MARGIN_Y (23 * UI_SCALE_FAC)`, DNA_theme_types.h's UI_SCALE_FAC `((void)0,
// U.scale_factor)`, the preferences' scale, which the user changes while Blender runs) is written out at its uses, and
// so is one that names it in turn: the preprocessor reads the scale at each use. They were constants, `const auto
// UI_TIME_SCRUB_MARGIN_Y = (23 * ((void)0, U.scale_factor));`, which read the scale once, as the program started, before
// the preferences were read.
#include "view.h"

UserDef U;

float margins() { return UI_TIME_SCRUB_MARGIN_Y + UI_TIME_CACHE_MARGIN_Y; }

// The file's own such macro, which it #undefs after its uses (Blender's interface.cc, PREVIEW_TILE_PAD).
#define TILE_PAD (0.25f * UI_SCALE_FAC)
float tile_pad() { return TILE_PAD; }
#undef TILE_PAD

int main()
{
  U.scale_factor = 1.0f;
  float small = margins();
  U.scale_factor = 2.0f;
  float large = margins();
  return small * 2 == large && large > 46 && tile_pad() == 0.5f && UI_HALF(UI_MARKER_LINE) == 1 ? 0 : 1;
}
