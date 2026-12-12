// A source file's namespace alias that another source file declares too has its file's name after it in kpp, where a
// name finds it: Blender's object_bake_simulation.cc declares `namespace bake = bke::bake;` in namespace blender and
// names it in `namespace ed::object::bake_simulation {`, a block of blender::ed::object too, where object_bake_api.cc
// declares a function bake. C++ finds the alias there, as here: a declaration that the translation unit does not see
// is none (ed_bake.h's namespace lib::ed::bake), and before `::` neither is a function (object.h's
// lib::ed::object::bake, which `bake(0)` calls). Seeing the block as lib::ed::object's too, the converter took either
// for a declaration that hides the alias and left `bake::BakePath` bare, which kpp found in lib::ed::bake (its program
// returned 1 without a word); before, it saw the block as lib::ed::object::sim's only and renamed `bake(0)` too.
#include "bke_bake.h"
#include "object.h"
#include "other.h"

namespace lib {
namespace bake = bke::bake;

namespace ed::object::sim {
int Depth()
{
  bake::BakePath path;
  return path.depth + bake(0);
}
}  // namespace ed::object::sim
}  // namespace lib

int main()
{
  return lib::ed::object::sim::Depth() == 3 && lib::Other() == 3 ? 0 : 1;
}
