// cppinput: a constant that a source file defines without `extern` or `static` is its own in C++ where no declaration says
// otherwise, and the converter writes it private when another file has the name. A header's macro that declares it `extern`
// says otherwise: `#define DEF_ITEMS(id) extern const Item id[];`, one macro in another, a list of macros, a macro of the
// word alone. (Blender's RNA_enum_types.hh declares 218 tables of enum items so: each was written private, and nothing
// defined it for the other files.)
#include "items.h"

namespace lib
{

const Item axis_items[] = {{0, "X"}, {1, "Y"}, {2, nullptr}};
const Item plane_items[] = {{5, "XY"}, {6, nullptr}};
const int red_color = 10;
const int green_color = 20;
const int limit = 100;
const int step = 3;

int stepped() { return limit + step; }

}
