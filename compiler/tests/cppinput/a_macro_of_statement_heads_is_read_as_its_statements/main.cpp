// cppinput: an object-like macro that is the heads of a statement, a `for` and an `if` (Blender's
// particle_edit_utildefines.h, `#define LOOP_POINTS for (p = 0, point = edit->points; p < edit->totpoint; p++,
// point++)`, used as `LOOP_POINTS { ... }`, and LOOP_VISIBLE_POINTS, LOOP_POINTS with an `if` after it), is written out
// in the text before the conversion reads it, so that its parse reads the loops: the name was a name to it, the parse
// was lost at the `{` after it, and the declarations after that were no longer read in their namespace (count's static
// was written private there, which kpp had at a file's top level only until 2026-12-13): 326 of the parse errors of
// Blender's conversion.
#include "loops.h"

namespace blender {

static int visible_sum(const Edit *edit)
{
  POINT_P;
  int sum = 0;
  LOOP_VISIBLE_POINTS {
    sum += point->value;
  }
  return sum;
}

static int count(const Edit *edit)
{
  POINT_P;
  int n = 0;
  LOOP_POINTS {
    n++;
  }
  return n;
}

}  // namespace blender

int main()
{
  Point points[3] = {{0, 1}, {POINT_HIDE, 10}, {0, 100}};
  Edit edit = {points, 3};
  return blender::visible_sum(&edit) == 101 && blender::count(&edit) == 3 ? 0 : 1;
}
