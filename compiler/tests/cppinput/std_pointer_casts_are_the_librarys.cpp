// cppinput: std::static_pointer_cast, dynamic_pointer_cast, const_pointer_cast and reinterpret_pointer_cast are the
// library's staticPointerCast ... reinterpretPointerCast, in a condition's declaration, in a template's return and with a
// member named on the result, as Blender's audaspace, Cycles' octree and BLI_memory_cache use them, which the conversion
// wrote bare ("'dynamic_pointer_cast' is not declared")
#include <memory>

class Node
{
public:
  virtual ~Node() = default;
  int depth = 1;
};

class Leaf : public Node
{
public:
  int weight() const { return 7; }
};

template<typename T> std::shared_ptr<const T> lookup(const std::shared_ptr<const Node> &node)
{
  return std::dynamic_pointer_cast<const T>(node);
}

int main()
{
  std::shared_ptr<Node> node = std::make_shared<Leaf>();
  int found = 0;
  if (auto leaf = std::dynamic_pointer_cast<Leaf>(node)) {
    found = leaf->weight();
  }
  const bool cast = found == 7 && std::static_pointer_cast<Leaf>(node)->weight() == 7 && lookup<Leaf>(node) != nullptr;
  const bool owners = node.use_count() == 1;
  std::shared_ptr<const Node> constant = node;
  const bool unconst = std::const_pointer_cast<Node>(constant)->depth == 1 &&
                       std::reinterpret_pointer_cast<char>(node).get() == reinterpret_cast<char *>(node.get());
  return cast && owners && unconst ? 0 : 1;
}
