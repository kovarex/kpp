#pragma once
namespace geo
{
  struct Index { int a = 1; int sum() const { return a * 2; } };
  inline int area(const Index& i) { return i.a * 10; }
  namespace inner { inline int scale(int v) { return v * 3; } struct Box { int size = 5; }; }
}
