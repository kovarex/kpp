// cppinput: an object macro written out at its uses (FAIL_HOOK, another name for a function whose name a local of the
// program has too, which makes the macro's text a value that may vary to the conversion) is written out where another
// macro's text calls it, as the preprocessor rescans that macro's expansion. Blender's bmesh_error.hh has `#define
// _BMESH_DUMMY_ABORT abort`, which BMESH_ASSERT's text calls, and rna_rna.cc a `bool abort`: the expansions kept
// `_BMESH_DUMMY_ABORT()` as it was written, a name not declared.
#include "error.h"

int failures = 0;

namespace blender {

void fail() { ++failures; }

int count_set(const bool *flags, int n)
{
  // (a local of the hook's name, as rna_rna.cc's)
  bool fail = false;
  int set = 0;
  for (int i = 0; i < n; ++i)
  {
    fail = fail || !flags[i];
    set += flags[i] ? 1 : 0;
  }
  return fail ? -set : set;
}

int check()
{
  bool flags[] = {true, false, true};
  int set = count_set(flags, 3);
  CHECK_THAT(set == -2);
  CHECK_THAT(set == 2);
  return failures;
}

}  // namespace blender

int main() { return blender::check() == 1 ? 0 : 1; }
