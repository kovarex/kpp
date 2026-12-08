// A header's macro constant whose name a source file gives another text: it stays in its namespace, where the source
// file's constant, private to it, does not clash with it.
#pragma once

namespace blender::limits {

#define MAX_ITEMS 4

inline int capacity() { return MAX_ITEMS; }

}  // namespace blender::limits
