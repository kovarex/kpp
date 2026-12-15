// Anonymous std::variant types whose alternatives a using-declaration names: `std::variant<Range, Segment>` in
// blender::multi_eval, where mask.h's `using index_mask::Segment;` in blender has blender::index_mask's Segment found,
// is a variant of blender::index_mask::Segment, the union of make's variant, written in blender::index_mask (as
// Blender's BLI_multi_eval_varray.hh has `std::variant<IndexRange, IndexMaskSegment>`, which was a union of its own,
// of a global IndexMaskSegment that the program does not declare). In outer, a variant written before `using
// a::Thing;` is one of the global Thing, as is other.cpp's, and one after it of outer::a's.
#include <cstdio>
#include <variant>

#include "mask.h"
#include "thing.h"

namespace blender::multi_eval {
static int value()
{
  const std::variant<Range, Segment> segment = index_mask::make();
  return std::get<Segment>(segment).v;
}
}  // namespace blender::multi_eval

namespace outer {
namespace a {
struct Thing {
  int v = 7;
};
}  // namespace a

std::variant<Thing, char> early;

using a::Thing;

std::variant<Thing, char> late;
}  // namespace outer

int main()
{
  printf("%d %d %d %d\n", blender::multi_eval::value(), std::get<Thing>(outer::early).v,
         std::get<outer::a::Thing>(outer::late).v, read_other());
  return 0;
}
