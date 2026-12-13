// Blender's listbase.cc: `#define SORT_IMPL_LINKTYPE Link`, the node type of the list sort it includes, DNA_listBase.h's
// struct Link; Bullet's btSoftBody.h has an enumerator Link in a class's enumeration (`struct eFeature { enum _ { None,
// Node, Link, Face, Tetra, END }; }`), which a name outside the class does not find, as it does not find a scoped
// enumeration's enumerator. A macro naming a type is that type's alias, beside such values of its name:
// written a constant (`const auto SORT_IMPL_LINKTYPE = Link;`), each of its uses as a type was an error.
struct Link
{
  Link *next;
  int value;
};

struct Feature
{
  enum _
  {
    None,
    Link,
    Face
  };
};

enum class Kind
{
  Node,
  Link
};

#define SORT_IMPL_LINKTYPE Link

static int sum(SORT_IMPL_LINKTYPE *first)
{
  int n = 0;
  for (SORT_IMPL_LINKTYPE *l = first; l; l = l->next)
    n += l->value;
  return n;
}

int main()
{
  Link second = {nullptr, 2};
  Link first = {&second, 1};
  return sum(&first) == 3 && int(Feature::Link) == 1 && Kind::Link != Kind::Node ? 0 : 1;
}
