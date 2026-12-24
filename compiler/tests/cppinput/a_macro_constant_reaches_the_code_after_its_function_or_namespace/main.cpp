// cppinput: a macro constant is the rest of its file's, and its includers', as the preprocessor makes it, also where it
// is defined in a function's body or names other constants: it is written before its namespace, as one at the file's top
// level would be (Blender's shader nodes' SOCK_*_ID, node_declare's locals, and its header constants P_MIRROR_DUMMY and
// UI_NO_ICON_OVERLAY_TEXT, which stayed in their namespaces: 98 "not declared" errors of kpp's check of Blender's
// conversion).
#include "transform.h"

int node_total();

namespace blender::transform {

int properties_register(int flags) { return flags; }
int overlay_length(const char *text) { return text ? 1 : 0; }

}  // namespace blender::transform

namespace blender::mesh {

int extrude_flags() { return transform::properties_register(P_MIRROR_DUMMY | P_GEO_SNAP); }

}  // namespace blender::mesh

int main()
{
  int flags = blender::mesh::extrude_flags();
  int overlay = blender::transform::overlay_length(P_NO_OVERLAY_TEXT);
  return flags == (3 | 64 | 128) && overlay == 0 && node_total() == 9 + 8 + 1 ? 0 : 1;
}
