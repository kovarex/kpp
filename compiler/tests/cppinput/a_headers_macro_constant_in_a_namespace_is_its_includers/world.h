// Another header's macro of the same text, in its own namespace, after a declaration that the conversion removes on the
// line before the namespace (Blender's filelist_intern.hh: `struct BlendHandle;`, then `namespace blender {` and
// `#define FILEDIR_NBR_ENTRIES_UNSET -1`).
#pragma once

struct Handle;
namespace blender {

#ifndef MAX_MTEX
#  define MAX_MTEX 18
#endif
#define WORLD_UNSET -1

struct World
{
  int textures[MAX_MTEX];
  int state = WORLD_UNSET;
};

}  // namespace blender
