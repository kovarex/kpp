// cppinput: an object-like macro that a source file defines in a namespace's block and names there alone (Blender's bmesh
// operators, each with an EDGE_MARK of its own in namespace blender) is that file's own, as no other file sees its macros:
// its constant is private in the block (design.md 15), where another file's of the name does not clash with it. So is one
// written after the enumeration or the initializer it stands in, and one of an anonymous namespace, whose braces go. One
// in a function's body stays the function's.
namespace mesh
{
#define EDGE_MARK 4 // (other.cpp's is 7)
#define FACE_NEW (EDGE_MARK | 1)

int otherMarks();

enum Kind
{
  Kind_Vert,
  Kind_Edge,
#define KIND_COUNT 2
};

static const int weights[] = {
    1,
#define WEIGHTS_OFFSET 1
    20,
};

namespace
{
#define STEP 3
int step(int x) { return x + STEP; }
}

int marks()
{
#define BASE 100
  return EDGE_MARK * 1000 + FACE_NEW * 100 + KIND_COUNT + weights[WEIGHTS_OFFSET] + step(BASE);
}

namespace tools
{
#define COST_MAX 6
int cost() { return COST_MAX + EDGE_MARK; }
}
}

int main()
{
  if (mesh::marks() != 4625 || mesh::tools::cost() != 10)
    return 1;
  return mesh::otherMarks() == 45 ? 0 : 2;
}
