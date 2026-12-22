// cppinput: a struct that a macro's text defines is a class in kpp by the rule of any struct (design.md "struct and
// class"): with a virtual function of its own, with a base that has one, found by its name from the use's namespaces
// outwards, and with a private member. `public:` comes first and a base written without an access is public. Blender's
// depsgraph defines a struct for each of its components so. One of a plain base stays a struct.
namespace graph
{
struct Node
{
  virtual ~Node() {}
  virtual int cost() const { return 1; }
};
struct Plain
{
  int weight = 5;
};

#define DECLARE_NODE(name) \
  struct name##Node : public Node { \
    static int count() { return 2; } \
    int size = 3; \
  }

#define DECLARE_COST_NODE(name, value) \
  struct name##Node : Node { \
    int cost() const override \
    { \
      return value; /* a struct's virtual function */ \
    } \
  }

#define DECLARE_PLAIN(name) \
  struct name##Plain : Plain { \
    const char* text = "struct virtual"; \
  }

#define DECLARE_COUNTER(name) \
  struct name##Counter { \
    int next() { return ++at; } \
  private: \
    int at = 0; \
  }

namespace nodes
{
DECLARE_NODE(Pose);
DECLARE_COST_NODE(Shading, 7);
}
DECLARE_COST_NODE(Transform, 20);
DECLARE_PLAIN(Light);
DECLARE_COUNTER(Frame);

int cost(const Node& node) { return node.cost(); }
}

int main()
{
  graph::nodes::PoseNode pose;
  graph::nodes::ShadingNode shading;
  graph::TransformNode transform;
  if (graph::cost(pose) + graph::cost(shading) + graph::cost(transform) != 28)
    return 1;
  if (pose.size + graph::nodes::PoseNode::count() != 5)
    return 2;
  graph::LightPlain light;
  if (light.weight != 5 || light.text[7] != 'v')
    return 3;
  graph::FrameCounter counter;
  counter.next();
  return counter.next() == 2 ? 0 : 4;
}
