// cppinput: a using-directive that names its namespace through another one, `using namespace lib;` and in a later block `using
// namespace units;`, is of lib::units (Unreal's IntrinsicTriangulationMesh.cpp, whose FSurfacePoint is found so)
#include "shapes.h"
using namespace lib;

namespace tracing
{
  using namespace units;
  using namespace lib::shapes;
  using namespace corners;
  int areaAt(const Board& board, const Point& scaled)
  {
    Corner corner;
    return areaOf(board.at) * scale() + scaled.x + corner.angle;
  }
}
namespace
{
  using namespace units;
  int doubled() { return scale() * 2; }
}
int inFunction()
{
  using namespace units;
  return scale() + 1;
}
int main()
{
  Board board;
  board.at.x = 3;
  board.at.y = 4;
  lib::shapes::Point scaled;
  scaled.x = 5;
  if (tracing::areaAt(board, scaled) != 215)
    return 1;
  return doubled() == 20 && inFunction() == 11 && fromOther() == 10 ? 0 : 2;
}
