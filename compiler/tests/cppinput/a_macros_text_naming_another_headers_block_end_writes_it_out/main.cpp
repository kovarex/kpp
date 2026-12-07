// cppinput: a macro whose text names another header's macro whose text can be no constant, among other tokens (Blender's
// DEG_depsgraph_query.hh, `#define DEG_OBJECT_ITER_END ITER_END; } ((void)0)`, BLI_iterator.hh's end of the blocks
// ITER_BEGIN opens), is written out at its uses with that macro's text in its place, as the preprocessor rescans it.
// The name stayed in the text written out, `ITER_END; } ((void)0);`, where it broke the parse of the function and of
// what followed it (61 uses in 29 files of Blender's conversion: object.cc, object_select.cc, pose_select.cc, ...).
#include "query.h"

void objects_begin(Iterator *iter, int end)
{
  iter->current = 0;
  iter->end = end;
  iter->valid = end > 0;
}

void objects_next(Iterator *iter)
{
  iter->current++;
  iter->valid = iter->current < iter->end;
}

int sum(const Settings &settings)
{
  int total = 0;
  OBJECT_ITER_BEGIN (&settings, object) {
    total += object + data_.offset;
  }
  OBJECT_ITER_END;
  return total;
}

int after() { return 1; }

int main()
{
  Settings settings = {4, 10};
  return sum(settings) + after() == 47 ? 0 : 1;
}
