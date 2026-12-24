#include "scale.h"
#include "view.h"
#include "formats.h"

int disallowed = 3;

#define ALL_RESTRICTIONS (T_NO_MIRROR | T_NO_CONSTRAINT)
#define PROP_ALL (T_PROP | ALL_RESTRICTIONS)
#define undo_stack disallowed /* passed in as a variable always. */

namespace lib::ed::transform {

enum { T_NO_MIRROR = 1, T_NO_CONSTRAINT = 2, T_PROP = 8 };

#define T_FIRST T_NO_MIRROR
#define T_MASK (T_PROP | 1)

struct Modes
{
  static constexpr int kAll = 7;
#define MODES_ALL (kAll * 2)
  int all() const { return MODES_ALL + PROP_ALL; }
};

int flags(int f)
{
  switch (f) {
    case ALL_RESTRICTIONS:
      return 1;
    case PROP_ALL:
      return 2;
    case T_MASK:
      return 3;
    default:
      return T_FIRST + 9;
  }
}

float margins() { return CACHE_MARGIN + CELLS; }

}

using namespace lib::gpu;
#define SLOTS (SLOT_LAST + 1)
using lib::gpu::SLOT_FIRST;
#define SECOND_SLOT (SLOT_FIRST + 1)

int slots() { return SLOTS * 10 + SECOND_SLOT * 100 + bytes(Format::RENDER_FORMAT) + bytes(DEPTH_FORMAT) + undo_stack; }
