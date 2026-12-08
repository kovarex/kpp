// cppinput: a class template's forward declaration whose `template<...>` header is written over several lines goes with
// its header, from the line its `template` starts, as a header on one line does, wherever the declaration's own line
// starts. Blender's BLI_math_matrix_types.hh declares MatView and MutableMatView so above MatBase: until 2026-12-08 the
// removal took `struct MatView;` alone, and MatBase's definition took the two headers left as headers of its own, "MatBase
// takes 19 to 20 template arguments" (183 errors of kpp's check of Blender's conversion).
#include "matrix.h"

int main()
{
  MatBase<int> m{};
  m.values[1] = 3;
  MatView<int, 2, 2> view{&m};
  MutableMatView<int, 2, 2> mutable_view{&m};
  mutable_view.base->values[0] = 4;
  return view.base->values[0] + view.base->values[1] == 7 ? 0 : 1;
}
