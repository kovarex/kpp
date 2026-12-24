// A namespace's type that a using-declaration in the namespace around it names, as Blender's BLI_index_mask.hh has
// IndexMaskSegment.
#pragma once

#include <variant>

namespace blender {
struct Range {
  int v = 1;
};

namespace index_mask {
struct Segment {
  int v = 7;
};

inline std::variant<Range, Segment> make()
{
  return Segment{};
}
}  // namespace index_mask

using index_mask::Segment;
}  // namespace blender
