// cppinput: a #define in a function's body between a `goto` and its label (Blender's bmesh_polygon_edgenet.cc, whose `#define
// EDGE_IS_NEW BM_ELEM_SELECT_UV` stands behind a `goto finally;`): its constant goes to the start of the body, where the jump
// does not pass its initialization, which C++ and kpp make an error. One that no jump passes stays where it is, and so does one
// in a block that the label is not in.
#include <cstdio>

enum Flag
{
  Internal = 4,
  Select = 8,
};

namespace mesh
{
int count(int n)
{
  int sum = 0;
#define FIRST 1
  if (n == FIRST)
    goto finally;

#define IN_ARRAY Internal
/* Named by the one above it. */
#define IS_NEW (IN_ARRAY | Select)
  {
#define STEP 2
    for (int i = 0; i < n; i += STEP)
      sum += IS_NEW;
#undef STEP
  }
  sum += IN_ARRAY;

finally:
  return sum + 100;
}

int plain(int n)
{
#define HALF 2
again:
  if (n > 10)
  {
    n /= HALF;
    goto again;
  }
  return n;
}
}

int main()
{
  const int one = mesh::count(1), five = mesh::count(5), half = mesh::plain(50);
  printf("%d %d %d\n", one, five, half);
  return one == 100 && five == 140 && half == 6 ? 0 : 1;
}
