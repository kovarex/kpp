// Freestyle's geometry/SweepLine.h: it names `distance`, precision.h's type, and includes nothing that declares it: the
// file that includes it includes geom.h before it, which does.
#pragma once

namespace geo
{
template <class Edge>
class Intersection
{
public:
  Intersection(Edge *edge, distance at) : edge(edge), at(at) {}

  distance parameter() const { return at; }

  Edge *edge;
  distance at;
};
}
