// A header's macro constants inside its namespace that name others of its constants, or NULL (Blender's
// ED_transform.hh: `#define P_MIRROR_DUMMY (P_MIRROR | (1 << 1))` in namespace blender::ed::transform, and
// UI_interface_icons.hh's `#define UI_NO_ICON_OVERLAY_TEXT NULL` in namespace blender::ui), which other namespaces name.
#pragma once

#include <cstddef>

namespace blender::transform {

#define P_MIRROR (1 << 0)
#define P_MIRROR_DUMMY (P_MIRROR | (1 << 1))
#define P_SNAP (1 << 6)
#define P_GEO_SNAP (P_SNAP | (1 << 7))
#define P_NO_OVERLAY_TEXT NULL

int properties_register(int flags);
int overlay_length(const char *text);

}  // namespace blender::transform
