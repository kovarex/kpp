// cppinput: a header's macro constant defined in a namespace is every includer's, in their own namespaces and outside
// any, as the preprocessor makes it: it is written before its namespace, as one at the header's top level would be,
// where no file of the conversion gives the name another text (Blender's BKE_node.hh, `#define NODE_CLASS_INPUT 0` in
// namespace blender::bke, named in material.cc's namespace blender and in the shader nodes' own namespaces; it was
// blender::bke's constant, which those do not see: 1,046 "not declared" errors of kpp's check of Blender's conversion).
// One of several texts stays in its namespace, as before.
#include "limits.h"
#include "node.h"
#include "world.h"

int tool_capacity();

namespace blender::nodes {

int output_class() { return NODE_CLASS_OUTPUT; }

}  // namespace blender::nodes

int main()
{
  blender::bke::NodeType type;
  blender::World world = {};
  int sizes = int(sizeof(world.textures) / sizeof(world.textures[0])) + MAX_MTEX + (world.state == WORLD_UNSET ? 0 : 1);
  return type.nclass == NODE_CLASS_INPUT && blender::nodes::output_class() == 1 && NODE_LABEL[0] == 'n' && sizes == 36 &&
                 blender::limits::capacity() == 4 && tool_capacity() == 8
             ? 0
             : 1;
}
