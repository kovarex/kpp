// A header's macros in a namespace whose values name another header's macros, or a built-in type in a cast: constants of
// the program, which the files that include the header name in other namespaces (Blender's UI_TOOLBAR_COLUMN, `(1.25f *
// ICON_DEFAULT_HEIGHT_TOOLBAR)`, and iTaSC's CONSTRAINT_ID_ALL, `((unsigned int)-1)`).
#pragma once
#include "symbols.h"
namespace app {
namespace ui {
#define SEPARATOR SYMBOL_DASH
#define COLUMN (1.25f * ICON_HEIGHT)
#define MARGIN (0.5f * ICON_LARGE)
#define ALL_IDS ((unsigned int)-1)
// (one that names what the namespace declares stays in it)
enum Side { LEFT_SIDE, RIGHT_SIDE };
#define DEFAULT_SIDE (RIGHT_SIDE)
float width();
}
}
