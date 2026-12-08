// A header's macro constants inside its namespace (Blender's BKE_node.hh: `#define NODE_CLASS_INPUT 0` in namespace
// blender::bke), and one that another header defines too, with the same text (Blender's DNA_light_types.h and
// DNA_world_types.h, each `#define MAX_MTEX 18` in namespace blender).
#pragma once

namespace blender::bke {

#define NODE_CLASS_INPUT 0
#define NODE_CLASS_OUTPUT 1
#define NODE_LABEL "node"

#ifndef MAX_MTEX
#  define MAX_MTEX 18
#endif

struct NodeType
{
  int nclass = NODE_CLASS_INPUT;
};

}  // namespace blender::bke
