// cppinput: a declarator's name and bounds in parentheses, `BoundVert *(r_internal[3])`, are its name and bounds, as in
// C++, where the parentheses change nothing: an array of three pointers, a parameter of Blender's bmesh_bevel.cc
// find_face_internal_boundverts and mesh_bevel.cc's copy of it. Until 2026-12-15 the conversion's parse lost at the
// parentheses, "expected ')' after parameters", and so did kpp's; kpp reads them as C++ does.
#include <cstdio>

struct BoundVert
{
  int index;
};

static int find_internal(const BoundVert *bv, BoundVert *(r_internal[3]))
{
  r_internal[0] = const_cast<BoundVert *>(bv);
  r_internal[1] = nullptr;
  return 1;
}

int main()
{
  BoundVert v{3};
  BoundVert *(found[3]) = {nullptr, nullptr, nullptr};
  int n = find_internal(&v, found);
  printf("%d %d\n", n, found[0]->index);
  return n == 1 && found[0]->index == 3 && found[1] == nullptr ? 0 : 1;
}
