#include "shapes.h"

using namespace Engine;

bool Geometry::Config::operator==(const Geometry::Config& other) const
{
  return size == other.size && distance == other.distance;
}

bool Geometry::Config::operator!=(const Geometry::Config& other) const
{
  return !operator==(other);
}

bool Attribute::operator==(const Attribute& other) const { return ((other.id == id)); }
bool Attribute::operator!=(const Attribute& other) const { return ((other.id != id)); }

bool Handle::operator==(const Attribute& other) const { return id == other.id; }
bool Handle::operator!=(const Attribute& other) const { return id != other.id; }

Numbers::Iterator& Numbers::Iterator::operator++()
{
  ++at;
  return *this;
}

bool Numbers::Iterator::operator!=(const Iterator& other) const
{
  return at != other.at;
}

namespace Engine
{
Countdown::Iterator& Countdown::Iterator::operator++()
{
  --left;
  return *this;
}

bool Countdown::Iterator::operator!=(End) const
{
  return left > 0;
}

bool operator==(const Key& a, const Key& b)
{
  if (a.hash == b.hash)
  {
    return true;
  }
  return a.hash == -b.hash;
}

bool operator!=(const Key& a, const Key& b)
{
  return !(a == b);
}
}
