// cppinput: a header's function-like macro that is nothing (Blender's PRF_scope without Tracy, UNUSED_VARS_NDEBUG in a
// debug build) goes where its includers use it, as the preprocessor makes it, with the `;` after it. Until 2026-12-07 a
// header's such macro was left out, and its uses stayed calls of a name nothing declares (900 errors of kpp's check of
// Blender's conversion).
#include "profile.h"
#include <cassert>

namespace blender {
int draw(int count)
{
  PRF_scope(ProfileCategory::Draw);
  PRF_scope_with_name("Draw", ProfileCategory::Draw);
  int drawn = count * 2;
  assert(drawn >= 0);
  UNUSED_VARS_NDEBUG(drawn);
  return count - 3;
}
}  // namespace blender

int main() { return blender::draw(3); }
