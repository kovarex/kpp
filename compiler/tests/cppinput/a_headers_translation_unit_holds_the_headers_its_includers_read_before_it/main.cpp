// cppinput: a header's translation unit holds the headers that every file including it reads before it: there the
// header's `distance` is the type of namespace geo that precision.h declares, as C++ finds it before the `distance` of
// std that geom.h's `using namespace std;` brings, though the header includes neither (Freestyle's
// geometry/SweepLine.h, whose `real`, Freestyle's typedef, was written std::real once real was a name of std's to the
// converter: 7 errors of Blender's conversion). Here, at the global scope, `distance` is std's.
#include "builder.h"

struct Edge
{
  int id;
};

int main()
{
  Edge edge = {1};
  geo::Intersection<Edge> hit(&edge, 0.25);
  vector<int> ids = {1, 2, 3};
  bool found = hit.parameter() == 0.25 && geo::twice(hit.at) == 0.5 && hit.edge->id == 1;
  return found && distance(ids.begin(), ids.end()) == 3 ? 0 : 1;
}
