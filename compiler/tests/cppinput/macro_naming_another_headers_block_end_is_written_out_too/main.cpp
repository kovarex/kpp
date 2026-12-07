// cppinput: a macro that is the name of another header's macro whose text can be no constant (Blender's BKE_layer.hh
// `#define FOREACH_SELECTED_BASE_END ITER_END`, BLI_iterator.hh's end of the blocks ITER_BEGIN opens) is written out at
// its uses as that one is, in each file that includes it. Until 2026-12-07 its header had `const auto
// FOREACH_SELECTED_BASE_END = } ...;` and its name stood after each loop of its includers, whose parse it broke (17
// files of Blender's conversion).
#include "layer.h"

void layer_begin(Iterator *iter, int end)
{
  iter->current = 0;
  iter->end = end;
  iter->valid = end > 0;
}

void layer_next(Iterator *iter)
{
  iter->current++;
  iter->valid = iter->current < iter->end;
}

int sum(int count)
{
  int total = 0;
  FOREACH_LAYER_BEGIN (count, layer) {
    total += layer;
  }
  FOREACH_LAYER_END;
  return total;
}

int main() { return sum(4) == 6 ? 0 : 1; }
