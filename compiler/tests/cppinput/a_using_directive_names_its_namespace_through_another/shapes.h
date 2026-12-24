#pragma once
namespace lib
{
  namespace shapes
  {
    struct Point { int x = 0; int y = 0; };
    inline int areaOf(const Point& point) { return point.x * point.y; }
    namespace corners { struct Corner { int angle = 90; }; }
  }
  namespace units { inline int scale() { return 10; } }
  struct Board { shapes::Point at; };
}
namespace shapes { struct Other { int none = 0; }; }
namespace passing { using namespace lib; }
int fromOther();
