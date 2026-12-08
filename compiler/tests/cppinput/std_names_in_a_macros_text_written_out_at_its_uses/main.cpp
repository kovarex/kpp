// cppinput: a macro's text written out at its uses has the library's names converted as code has them: `std::vector`,
// and a name written bare that the place of the use finds as the library's, through a header's using-declaration
// (Cycles' util/unique_ptr.h says `using std::unique_ptr;` and `using std::make_unique;` in namespace ccl). Its graph/
// node.h's NODE_DECLARE, `static unique_ptr<Node> create(const NodeType *type);`, and NODE_DEFINE, `return
// make_unique<structname>();`: until 2026-12-08 written bare, "'unique_ptr' is not declared" (577 errors of kpp's check
// of Blender's conversion, with make_unique, string and Freestyle's endl).
#include "node.h"

namespace ccl {

struct ImageNode : Node {
  NODE_DECLARE
};

NODE_DEFINE(ImageNode)

}  // namespace ccl

int main()
{
  auto node = ccl::ImageNode::create(ccl::ImageNode::get_node_type());
  ccl::ImageNode image;
  image.names.push_back(ccl::ImageNode::get_node_type()->name);
  return node->value == 0 && image.names[0] == "ImageNode" ? 0 : 1;
}
